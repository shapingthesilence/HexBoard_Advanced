#include "threshold_strike.h"
#include <pico.h>
#include "led_animation.h"
#include "led_power.h"

#include "../calibration/calibration.h"
#include "../calibration/linearization_lut.h"
#include "../config/hardware.h"
#include "midi_output.h"
#include "key_controls.h"
#include "main_storage.h"
#include <LittleFS.h>
#include <hardware/timer.h>
#include "board_link.h"
#include <stddef.h>
#include <stdio.h>
#include <string.h>

#include "console_output.h"
#if defined(ARDUINO_ARCH_RP2040)
#define Serial ConsoleOutput::stream()
#endif

namespace {

using namespace HexBoardHardware;

static constexpr uint8_t kVelocityCurveMax = 8;
static constexpr uint32_t kVelocityProfileMagic = 0x324C4556;  // "VEL2"
static constexpr uint16_t kVelocityProfileVersion = 11;
// Versions 8 (8-point curves, no handles), 9 (one engine's thresholds and
// pressure) and 10 (three-point pressure curves) are still read, so boards keep
// their tuning across these updates.
// TEMPORARY: remove all three once every board has saved version 11.
static constexpr uint16_t kVelocityProfileLegacyVersion = 8;
static constexpr uint16_t kVelocityProfilePreviousVersion = 9;
static constexpr uint16_t kVelocityProfileThreePointVersion = 10;
static constexpr uint32_t kManualCurveMinSpeed = kHallCurveMinSpeed;
static constexpr uint32_t kManualCurveMaxSpeed = kHallCurveMaxSpeed;
static constexpr uint32_t kManualCurveMinGapSpeed = kHallCurveSpeedGap;
static const char kVelocityProfilePathFormat[] = "/hexboard-velprofile-%u-v2.bin";
static const char kVelocityProfileTempPathFormat[] = "/hexboard-velprofile-%u-v2.tmp";

struct __attribute__((packed)) StoredResponseCurve {
  uint8_t count;
  uint32_t speed_um_s[kHallResponseCurvePointMax];
  uint8_t velocity[kHallResponseCurvePointMax];
};
struct __attribute__((packed)) StoredHandles {
  uint8_t count;
  uint32_t speed_um_s[ThresholdStrike::kResponseHandleMax];
  uint8_t velocity[ThresholdStrike::kResponseHandleMax];
  int8_t bend[ThresholdStrike::kResponseHandleMax];
};
// Version 10's three-point pressure curves: the outputs at a quarter, half and
// three quarters of the range. Version 11 writes these straight and ignores them.
static constexpr uint16_t kStraightKnots[3] = {16384, 32768, 49151};
// A fresh board's pressure curves, Threshold Strike's then Fixed Velocity's: board
// B's on 2026-12-15. The handles are the points and bends Sync draws; the board
// plays them in 16 and 15 points, as Sync's densePressure gives them.
struct DefaultPressure {
  uint8_t count, handle_count;
  uint16_t input[16], output[16];
  uint16_t handle_input[5], handle_output[5];
  int8_t bend[5];
};
static constexpr DefaultPressure kDefaultPressure[2] = {
  {16, 2,
   {0, 6480, 12959, 23039, 28079, 33119, 37039, 40959, 44847, 48735, 51759, 54783, 57807, 60831, 63183, 65535},
   {0, 2265, 4878, 9850, 12879, 16385, 19516, 23084, 27150, 31867, 36093, 40920, 46488, 52979, 58824, 65535},
   {0, 65535}, {0, 65535}, {0, 28}},
  {15, 5,
   {0, 16384, 32768, 37376, 41983, 45567, 49151, 51455, 53759, 56063, 58367, 60159, 61951, 63743, 65535},
   {0, 2191, 7967, 11353, 15586, 19691, 24789, 29116, 33805, 38902, 44463, 49151, 54196, 59641, 65535},
   {0, 16384, 32768, 49151, 65535}, {0, 2191, 7967, 24789, 65535}, {0, 0, 0, 11, 8}}};
void straightKnots(uint16_t* knots) { for (uint8_t i = 0; i < 3; ++i) knots[i] = kStraightKnots[i]; }
// Each engine's own thresholds and pressure range. The engine in use keeps its
// settings in the live config; the other engine's wait here and in the profile.
// Each engine's pressure curve is kept in g_pressure.
struct __attribute__((packed)) EngineSettings {
  uint16_t low_travel16, high_travel16, release_travel16;
  uint8_t pressure_mode;
  uint16_t pressure_start_travel16, retired_curve16[3], pressure_full_end16, pressure_damper_end16;
};
EngineSettings settingsOf(const ThresholdStrike::Config& c) {
  EngineSettings s{};
  s.low_travel16 = c.low_travel16; s.high_travel16 = c.high_travel16; s.release_travel16 = c.release_travel16;
  s.pressure_mode = static_cast<uint8_t>(c.pressure_mode); s.pressure_start_travel16 = c.pressure_start_travel16;
  straightKnots(s.retired_curve16);
  s.pressure_full_end16 = c.pressure_full_end16; s.pressure_damper_end16 = c.pressure_damper_end16;
  return s;
}
void useSettings(ThresholdStrike::Config& c, const EngineSettings& s) {
  c.low_travel16 = s.low_travel16; c.high_travel16 = s.high_travel16; c.release_travel16 = s.release_travel16;
  c.pressure_mode = static_cast<HallPressureMode>(s.pressure_mode); c.pressure_start_travel16 = s.pressure_start_travel16;
  c.pressure_full_end16 = s.pressure_full_end16; c.pressure_damper_end16 = s.pressure_damper_end16;
}
uint8_t engineSlot(VelocityEngine kind) { return offeredVelocityEngine(kind) == VelocityEngine::Fixed ? 1u : 0u; }
VelocityEngine otherEngine(VelocityEngine kind) { return engineSlot(kind) ? VelocityEngine::Threshold : VelocityEngine::Fixed; }
// As `velocity use` names it.
const char* engineWord(VelocityEngine kind) { return engineSlot(kind) ? "fixed" : "threshold"; }
// A fresh board's settings for each engine: board B's on 2026-12-15.
EngineSettings defaultSettings(VelocityEngine kind) {
  ThresholdStrike::Config c;
  if (engineSlot(kind)) {
    c.low_travel16 = 1250; c.high_travel16 = 1758; c.release_travel16 = 744;
    c.pressure_mode = defaultPressureMode(VelocityEngine::Fixed);
    c.pressure_full_end16 = 60609;
  }
  return settingsOf(c);
}
EngineSettings g_engines[2] = {defaultSettings(VelocityEngine::Threshold), defaultSettings(VelocityEngine::Fixed)};

// Each engine's pressure curve, Threshold Strike's then Fixed Velocity's.
struct PressureSlot {
  HallPressureCurve curve;
  ThresholdStrike::PressureHandles handles;
};
// A curve through three points at a quarter, half and three quarters of the
// range, as version 10 held it: those points, straight between, as handles.
void pressureFromKnots(PressureSlot& out, const uint16_t* knots) {
  out = {};
  const bool straight = knots[0] == kStraightKnots[0] && knots[1] == kStraightKnots[1] && knots[2] == kStraightKnots[2];
  const bool rising = knots[0] <= knots[1] && knots[1] <= knots[2];
  const uint16_t input[5] = {0, 16384, 32768, 49151, 65535};
  const uint16_t output[5] = {0, knots[0], knots[1], knots[2], 65535};
  for (uint8_t i = 0; i < 5; ++i) {
    if ((straight || !rising) && i > 0 && i < 4) continue;
    out.curve.input[out.curve.count] = out.handles.input[out.curve.count] = input[i];
    out.curve.output[out.curve.count] = out.handles.output[out.curve.count] = output[i];
    ++out.curve.count;
  }
  out.handles.count = out.curve.count;
}
// An engine's pressure curve on a fresh board (slot 0 Threshold Strike, 1 Fixed
// Velocity). Filled in place: a slot is too large to return on core 0's stack.
void defaultPressure(PressureSlot& slot, uint8_t engine) {
  const DefaultPressure& d = kDefaultPressure[engine];
  slot = {};
  slot.curve.count = d.count;
  for (uint8_t i = 0; i < d.count; ++i) { slot.curve.input[i] = d.input[i]; slot.curve.output[i] = d.output[i]; }
  slot.handles.count = d.handle_count;
  for (uint8_t i = 0; i < d.handle_count; ++i) {
    slot.handles.input[i] = d.handle_input[i]; slot.handles.output[i] = d.handle_output[i]; slot.handles.bend[i] = d.bend[i];
  }
}
PressureSlot g_pressure[2];

void storeCurve(StoredResponseCurve& out, const HallResponseCurve& source) {
  out.count = source.count;
  for (uint8_t i=0; i<kHallResponseCurvePointMax; ++i) { out.speed_um_s[i]=source.speed_um_s[i]; out.velocity[i]=source.velocity[i]; }
}
void restoreCurve(HallResponseCurve& out, const StoredResponseCurve& source) {
  out = {};
  out.count = source.count;
  for (uint8_t i=0; i<kHallResponseCurvePointMax; ++i) { out.speed_um_s[i]=source.speed_um_s[i]; out.velocity[i]=source.velocity[i]; }
}
void storeHandles(StoredHandles& out, const ThresholdStrike::ResponseHandles& source) {
  out.count = source.count;
  for (uint8_t i=0; i<ThresholdStrike::kResponseHandleMax; ++i) { out.speed_um_s[i]=source.speed_um_s[i]; out.velocity[i]=source.velocity[i]; out.bend[i]=source.bend[i]; }
}
void restoreHandles(ThresholdStrike::ResponseHandles& out, const StoredHandles& source) {
  out = {};
  out.count = source.count;
  for (uint8_t i=0; i<ThresholdStrike::kResponseHandleMax; ++i) { out.speed_um_s[i]=source.speed_um_s[i]; out.velocity[i]=source.velocity[i]; out.bend[i]=source.bend[i]; }
}
struct __attribute__((packed)) StoredPressureCurve {
  uint8_t count;
  uint16_t input[kHallPressureCurvePointMax];
  uint16_t output[kHallPressureCurvePointMax];
};
struct __attribute__((packed)) StoredPressureHandles {
  uint8_t count;
  uint16_t input[ThresholdStrike::kPressureHandleMax];
  uint16_t output[ThresholdStrike::kPressureHandleMax];
  int8_t bend[ThresholdStrike::kPressureHandleMax];
};
void storePressure(StoredPressureCurve& curve, StoredPressureHandles& handles, const PressureSlot& slot) {
  curve.count = slot.curve.count; handles.count = slot.handles.count;
  for (uint8_t i = 0; i < kHallPressureCurvePointMax; ++i) { curve.input[i] = slot.curve.input[i]; curve.output[i] = slot.curve.output[i]; }
  for (uint8_t i = 0; i < ThresholdStrike::kPressureHandleMax; ++i) {
    handles.input[i] = slot.handles.input[i]; handles.output[i] = slot.handles.output[i]; handles.bend[i] = slot.handles.bend[i];
  }
}
void restorePressure(PressureSlot& slot, const StoredPressureCurve& curve, const StoredPressureHandles& handles) {
  slot = {};
  slot.curve.count = curve.count; slot.handles.count = handles.count;
  for (uint8_t i = 0; i < kHallPressureCurvePointMax; ++i) { slot.curve.input[i] = curve.input[i]; slot.curve.output[i] = curve.output[i]; }
  for (uint8_t i = 0; i < ThresholdStrike::kPressureHandleMax; ++i) {
    slot.handles.input[i] = handles.input[i]; slot.handles.output[i] = handles.output[i]; slot.handles.bend[i] = handles.bend[i];
  }
}

struct __attribute__((packed)) VelocityProfileBlob {
  uint32_t magic;
  uint16_t version;
  uint8_t profile;
  uint8_t point_count;
  uint8_t samples_per_point;
  uint8_t curve_mode;
  uint16_t low_travel16;
  uint16_t high_travel16;
  uint16_t release_travel16;
  uint32_t hard_speed_um_s;
  uint32_t soft_speed_um_s;
  uint8_t curve;
  uint8_t min_velocity;
  uint8_t max_velocity;
  uint8_t pressure_mode;
  uint16_t pressure_start_travel16;
  uint32_t point_speed_um_s[ThresholdStrike::kManualCurvePointMax];
  StoredResponseCurve note_on;
  StoredResponseCurve note_off;
  uint16_t pressure_full_end16;
  uint16_t pressure_damper_end16;
  uint16_t retired_curve16[3];  // Version 10's pressure curve; straight from version 11.
  uint8_t engine_kind, engine_window, engine_fixed, engine_curve;
  uint32_t engine_soft_speed, engine_hard_speed;
  uint16_t engine_soft_distance, engine_hard_distance, engine_soft_peak, engine_hard_peak, engine_drop;
  uint32_t engine_pulse_us;
  StoredHandles handles_on;
  StoredHandles handles_off;
  // The engine not in use: its thresholds and pressure range.
  EngineSettings other_engine;
  // Each engine's pressure curve and its handles: Threshold Strike's, then Fixed Velocity's.
  StoredPressureCurve pressure_curve[2];
  StoredPressureHandles pressure_handles[2];
  uint32_t crc32;
};
// Versions 9 and 10 are version 11 cut short: the same bytes up to other_engine
// (9) or pressure_curve (10), then that version's CRC.
static constexpr size_t kPreviousProfileBody = offsetof(VelocityProfileBlob, other_engine);
static constexpr size_t kThreePointProfileBody = offsetof(VelocityProfileBlob, pressure_curve);

// Version 8's layout, read once and converted. TEMPORARY with kVelocityProfileLegacyVersion.
struct __attribute__((packed)) LegacyResponseCurve {
  uint8_t count;
  uint32_t speed_um_s[8];
  uint8_t velocity[8];
};
struct __attribute__((packed)) LegacyVelocityProfileBlob {
  uint32_t magic;
  uint16_t version;
  uint8_t profile, point_count, samples_per_point, curve_mode;
  uint16_t low_travel16, high_travel16, release_travel16;
  uint32_t hard_speed_um_s, soft_speed_um_s;
  uint8_t curve, min_velocity, max_velocity, pressure_mode;
  uint16_t pressure_start_travel16;
  uint32_t point_speed_um_s[ThresholdStrike::kManualCurvePointMax];
  LegacyResponseCurve note_on;
  LegacyResponseCurve note_off;
  uint16_t pressure_full_end16, pressure_damper_end16;
  uint16_t pressure_curve16[3];
  uint8_t engine_kind, engine_window, engine_fixed, engine_curve;
  uint32_t engine_soft_speed, engine_hard_speed;
  uint16_t engine_soft_distance, engine_hard_distance, engine_soft_peak, engine_hard_peak, engine_drop;
  uint32_t engine_pulse_us;
  uint32_t crc32;
};
// The file's size tells the versions apart.
static_assert(sizeof(LegacyVelocityProfileBlob) != sizeof(struct VelocityProfileBlob) &&
              sizeof(LegacyVelocityProfileBlob) != kPreviousProfileBody + sizeof(uint32_t) &&
              sizeof(LegacyVelocityProfileBlob) != kThreePointProfileBody + sizeof(uint32_t), "file size tells the versions apart");

VelocityEngineConfig readEngine(const VelocityProfileBlob& blob) {
  VelocityEngineConfig engine;
  engine.kind=static_cast<VelocityEngine>(blob.engine_kind);engine.window=blob.engine_window;
  engine.fixed_velocity=blob.engine_fixed;engine.curve=blob.engine_curve;
  engine.soft_speed=blob.engine_soft_speed;engine.hard_speed=blob.engine_hard_speed;
  engine.soft_distance=blob.engine_soft_distance;engine.hard_distance=blob.engine_hard_distance;
  engine.soft_peak=blob.engine_soft_peak;engine.hard_peak=blob.engine_hard_peak;
  engine.gesture_drop=blob.engine_drop;engine.pulse_us=blob.engine_pulse_us;
  return engine;
}
void writeEngine(VelocityProfileBlob& blob, const VelocityEngineConfig& engine) {
  blob.engine_kind=static_cast<uint8_t>(engine.kind);blob.engine_window=engine.window;
  blob.engine_fixed=engine.fixed_velocity;blob.engine_curve=engine.curve;
  blob.engine_soft_speed=engine.soft_speed;blob.engine_hard_speed=engine.hard_speed;
  blob.engine_soft_distance=engine.soft_distance;blob.engine_hard_distance=engine.hard_distance;
  blob.engine_soft_peak=engine.soft_peak;blob.engine_hard_peak=engine.hard_peak;
  blob.engine_drop=engine.gesture_drop;blob.engine_pulse_us=engine.pulse_us;
}

static_assert(offsetof(VelocityProfileBlob, crc32) == sizeof(VelocityProfileBlob) - sizeof(uint32_t),
              "CRC must remain the final velocity profile blob field");

struct ManualCurveState {
  bool valid = false;
  bool saved = false;
  bool profile_exists = false;
  uint8_t active_profile = 0;
  uint8_t point_count = ThresholdStrike::kManualCurvePointMin;
  uint8_t samples_per_point = 3;
  uint32_t point_speed_um_s[ThresholdStrike::kManualCurvePointMax] = {};
};

struct ManualCalState {
  bool active = false;
  uint8_t point_index = 0;
  uint8_t sample_count = 0;
  uint64_t sample_sum_speed = 0;
  uint32_t last_sample_speed_um_s = 0;
  uint32_t last_average_speed_um_s = 0;
  const char* status = "idle";
};

ThresholdStrike::Config g_config;
ThresholdStrike::Snapshot g_snapshot;
ManualCurveState g_manual;
ManualCalState g_manual_cal;
// The attack curve guided calibration replaces, kept until it finishes so a
// cancel brings back the curve the player had.
struct GuidedBackup {
  bool held = false;
  HallResponseCurve curve;
  ThresholdStrike::ResponseHandles handles;
  ThresholdStrike::CurveMode mode = ThresholdStrike::CurveMode::Parametric;
  bool valid = false;
  uint8_t point_count = 0;
  uint32_t point_speed_um_s[ThresholdStrike::kManualCurvePointMax] = {};
};
GuidedBackup g_guided_backup;
HallResponseCurve g_note_on, g_note_off;
ThresholdStrike::ResponseHandles g_handles_on, g_handles_off;
// A curve arriving over several commands. Core 0 only.
struct StagedCurve {
  bool open = false;
  uint8_t expected = 0;
  HallResponseCurve curve;
  ThresholdStrike::ResponseHandles handles;
};
StagedCurve g_staged[2];
// Profile records are too large for core 0's stack; one static copy serves every load and save.
VelocityProfileBlob g_profile_blob;
LegacyVelocityProfileBlob g_legacy_blob;
uint32_t g_published_calibration_revision = 0xFFFFFFFFu;
bool g_storage_ready = false;

uint32_t crc32Update(uint32_t crc, uint8_t data) {
  crc ^= data;
  for (uint8_t bit = 0; bit < 8; ++bit) {
    crc = (crc & 1u) ? ((crc >> 1) ^ 0xEDB88320u) : (crc >> 1);
  }
  return crc;
}

uint32_t crcOf(const void* data, size_t size) {
  uint32_t crc = 0xFFFFFFFFu;
  const uint8_t* bytes = reinterpret_cast<const uint8_t*>(data);
  for (size_t i = 0; i < size; ++i) crc = crc32Update(crc, bytes[i]);
  return crc ^ 0xFFFFFFFFu;
}
template<typename T> uint32_t computeProfileCrc(const T& blob) { return crcOf(&blob, sizeof(T) - sizeof(uint32_t)); }

bool ensureStorageReady() {
  if (!g_storage_ready) {
    g_storage_ready = LittleFS.begin();
  }
  return g_storage_ready;
}

uint32_t clampManualSpeed(uint32_t speed) {
  return speed < kManualCurveMinSpeed ? kManualCurveMinSpeed :
      speed > kManualCurveMaxSpeed ? kManualCurveMaxSpeed : speed;
}

uint8_t clampPointCount(uint8_t point_count) {
  if (point_count < ThresholdStrike::kManualCurvePointMin) {
    return ThresholdStrike::kManualCurvePointMin;
  }
  if (point_count > ThresholdStrike::kManualCurvePointMax) {
    return ThresholdStrike::kManualCurvePointMax;
  }
  return point_count;
}

uint8_t clampSamplesPerPoint(uint8_t samples) {
  if (samples < ThresholdStrike::kManualCurveSamplesMin) {
    return ThresholdStrike::kManualCurveSamplesMin;
  }
  if (samples > ThresholdStrike::kManualCurveSamplesMax) {
    return ThresholdStrike::kManualCurveSamplesMax;
  }
  return samples;
}

uint8_t clampProfile(uint8_t profile) {
  if (profile >= ThresholdStrike::kVelocityProfileCount) {
    return ThresholdStrike::kVelocityProfileCount - 1u;
  }
  return profile;
}

HallPressureMode sanitizePressureMode(HallPressureMode mode) {
  if (mode == HallPressureMode::FullRange || mode == HallPressureMode::Damper) {
    return mode;
  }
  return HallPressureMode::Off;
}

HallPressureMode pressureModeFromByte(uint8_t mode) {
  if (mode == static_cast<uint8_t>(HallPressureMode::FullRange)) {
    return HallPressureMode::FullRange;
  }
  if (mode == static_cast<uint8_t>(HallPressureMode::Damper)) {
    return HallPressureMode::Damper;
  }
  return HallPressureMode::Off;
}

const char* pressureModeName(HallPressureMode mode) {
  switch (sanitizePressureMode(mode)) {
    case HallPressureMode::FullRange:
      return "full";
    case HallPressureMode::Damper:
      return "damper";
    case HallPressureMode::Off:
    default:
      return "off";
  }
}

void profilePath(uint8_t profile, bool temp, char* out, size_t out_size) {
  profile = clampProfile(profile);
  snprintf(out, out_size, temp ? kVelocityProfileTempPathFormat : kVelocityProfilePathFormat,
           static_cast<unsigned>(profile + 1u));
}

uint8_t velocityForPoint(uint8_t index, uint8_t point_count) {
  const uint32_t velocity_range = g_config.max_velocity - g_config.min_velocity;
  if (point_count <= 1u) {
    return g_config.min_velocity;
  }
  return static_cast<uint8_t>(
    g_config.min_velocity +
    ((static_cast<uint32_t>(index) * velocity_range + ((point_count - 1u) / 2u)) / (point_count - 1u))
  );
}

void sanitizeManualPoints() {
  g_manual.point_count = clampPointCount(g_manual.point_count);
  g_manual.samples_per_point = clampSamplesPerPoint(g_manual.samples_per_point);
  // Reserve space for all later points before enforcing the ascending order.
  for (uint8_t i = 0; i < g_manual.point_count; ++i) {
    const uint32_t ceiling = kManualCurveMaxSpeed -
        (g_manual.point_count - 1u - i) * kManualCurveMinGapSpeed;
    uint32_t speed = clampManualSpeed(g_manual.point_speed_um_s[i]);
    if (speed > ceiling) speed = ceiling;
    if (i && speed < g_manual.point_speed_um_s[i-1] + kManualCurveMinGapSpeed)
      speed = g_manual.point_speed_um_s[i-1] + kManualCurveMinGapSpeed;
    g_manual.point_speed_um_s[i] = speed;
  }
}

void respaceManualPoints(uint8_t point_count) {
  point_count = clampPointCount(point_count);
  uint32_t soft = clampManualSpeed(g_manual.point_speed_um_s[0] ?
      g_manual.point_speed_um_s[0] : g_config.soft_speed_um_s);
  const uint32_t gap = (point_count - 1u) * kManualCurveMinGapSpeed;
  if (soft > kManualCurveMaxSpeed - gap) soft = kManualCurveMaxSpeed - gap;
  uint32_t hard = clampManualSpeed(g_manual.point_speed_um_s[g_manual.point_count-1] ?
      g_manual.point_speed_um_s[g_manual.point_count-1] : g_config.hard_speed_um_s);
  if (hard < soft + gap) hard = soft + gap;
  for (uint8_t i = 0; i < ThresholdStrike::kManualCurvePointMax; ++i)
    g_manual.point_speed_um_s[i] = i < point_count ?
        soft + (static_cast<uint64_t>(hard-soft)*i + (point_count-1u)/2u)/(point_count-1u) : hard;
  g_manual.point_count = point_count;
}

void refreshManualCurve() {
  sanitizeManualPoints();
  g_manual.valid = true;
}

void setDefaultManualCurve() {
  g_manual = {};
  g_manual.point_count = ThresholdStrike::kManualCurvePointMin;
  g_manual.samples_per_point = 3;
  g_manual.point_speed_um_s[0] = g_config.soft_speed_um_s;
  g_manual.point_speed_um_s[g_manual.point_count - 1u] = g_config.hard_speed_um_s;
  respaceManualPoints(g_manual.point_count);
  refreshManualCurve();
  g_manual.profile_exists = false;
}

ThresholdStrike::Config sanitizeConfig(ThresholdStrike::Config config) {
  if (!validVelocityEngine(config.engine)) config.engine = {};
  config.engine.kind = offeredVelocityEngine(config.engine.kind);
  if (config.low_travel16 == 65535) config.low_travel16 = 65534;
  if (config.high_travel16 <= config.low_travel16) config.high_travel16 = config.low_travel16 + 1u;
  if (config.release_travel16 > config.low_travel16) {
    config.release_travel16 = config.low_travel16;
  }
  config.soft_speed_um_s = clampManualSpeed(config.soft_speed_um_s);
  config.hard_speed_um_s = clampManualSpeed(config.hard_speed_um_s);
  if (config.soft_speed_um_s >= config.hard_speed_um_s) {
    config.soft_speed_um_s = config.hard_speed_um_s > 1u ? config.hard_speed_um_s - 1u : 1u;
    config.hard_speed_um_s = config.soft_speed_um_s + 1u;
  }
  if (config.curve > kVelocityCurveMax) {
    config.curve = kVelocityCurveMax;
  }
  if (config.curve_mode != ThresholdStrike::CurveMode::Parametric &&
      config.curve_mode != ThresholdStrike::CurveMode::Manual) {
    config.curve_mode = ThresholdStrike::CurveMode::Parametric;
  }
  config.pressure_mode = config.engine.kind == VelocityEngine::Gesture ? HallPressureMode::Off : sanitizePressureMode(config.pressure_mode);
  if (!config.pressure_full_end16) config.pressure_full_end16 = 65535;
  if (config.pressure_start_travel16 >= 65535u) config.pressure_start_travel16 = kHallDefaultDamperStartTravel16;
  if (!config.pressure_damper_end16) config.pressure_damper_end16 = 65535;
  if (config.min_velocity < 1u) {
    config.min_velocity = 1u;
  }
  if (config.max_velocity < config.min_velocity) {
    config.max_velocity = config.min_velocity;
  }
  return config;
}

// Fills the one static record publishConfig sends: it is too large for core 0's stack.
void scannerConfigFrom(const ThresholdStrike::Config& config, HallVelocityConfig& scanner_config) {
  // Every field is set below; only the guided-curve points are optional.
  scanner_config.manual_point_count = 0;
  scanner_config.engine = config.engine;
  scanner_config.note_on = g_note_on;
  scanner_config.note_off = g_note_off;
  scanner_config.low_travel16 = config.low_travel16;
  scanner_config.high_travel16 = config.high_travel16;
  scanner_config.release_travel16 = config.release_travel16;
  scanner_config.hard_speed_um_s = config.hard_speed_um_s;
  scanner_config.soft_speed_um_s = config.soft_speed_um_s;
  scanner_config.curve = config.curve;
  scanner_config.curve_mode = HallVelocityCurveMode::Parametric;
  scanner_config.pressure_curve = g_pressure[engineSlot(config.engine.kind)].curve;
  scanner_config.pressure_mode = config.pressure_mode;
  scanner_config.damper_start_travel16 = config.pressure_start_travel16;
  scanner_config.pressure_full_end16 = config.pressure_full_end16;
  scanner_config.pressure_damper_end16 = config.pressure_damper_end16;
  scanner_config.damper_start_adc = HallLinearization::travel16ToAdcDelta(config.pressure_start_travel16);
  scanner_config.min_velocity = config.min_velocity;
  scanner_config.max_velocity = config.max_velocity;
  if (config.curve_mode == ThresholdStrike::CurveMode::Manual && g_manual.valid) {
    scanner_config.curve_mode = HallVelocityCurveMode::Manual;
    scanner_config.manual_point_count = g_manual.point_count;
    scanner_config.soft_speed_um_s = g_manual.point_speed_um_s[0];
    scanner_config.hard_speed_um_s = g_manual.point_speed_um_s[g_manual.point_count - 1u];
    for (uint8_t i = 0; i < kHallVelocityManualPointMax; ++i) {
      scanner_config.manual_speed_um_s[i] = i < g_manual.point_count
                                           ? g_manual.point_speed_um_s[i]
                                           : scanner_config.hard_speed_um_s;
    }
  }
}

bool configsEqual(const ThresholdStrike::Config& a, const ThresholdStrike::Config& b) {
  if (!equalVelocityEngine(a.engine,b.engine)) return false;
  return a.low_travel16 == b.low_travel16 &&
         a.high_travel16 == b.high_travel16 &&
         a.release_travel16 == b.release_travel16 &&
         a.hard_speed_um_s == b.hard_speed_um_s &&
         a.soft_speed_um_s == b.soft_speed_um_s &&
         a.curve == b.curve &&
         a.curve_mode == b.curve_mode &&
         a.pressure_mode == b.pressure_mode &&
         a.pressure_start_travel16 == b.pressure_start_travel16 &&
         a.pressure_full_end16 == b.pressure_full_end16 &&
         a.pressure_damper_end16 == b.pressure_damper_end16 &&
         a.min_velocity == b.min_velocity &&
         a.max_velocity == b.max_velocity;
}

void publishConfig() {
  static HallVelocityConfig scanner_config;
  scannerConfigFrom(g_config, scanner_config);
  HallScannerRuntime::configureVelocity(scanner_config);
}

void fillProfileBlob(VelocityProfileBlob& blob, uint8_t profile) {
  memset(&blob, 0, sizeof(blob));
  const ThresholdStrike::Config config = sanitizeConfig(g_config);
  writeEngine(blob, config.engine);
  blob.magic = kVelocityProfileMagic;
  blob.version = kVelocityProfileVersion;
  blob.profile = clampProfile(profile);
  blob.point_count = g_manual.point_count;
  blob.samples_per_point = g_manual.samples_per_point;
  blob.curve_mode = static_cast<uint8_t>(config.curve_mode);
  blob.low_travel16 = config.low_travel16;
  blob.high_travel16 = config.high_travel16;
  blob.release_travel16 = config.release_travel16;
  blob.hard_speed_um_s = config.hard_speed_um_s;
  blob.soft_speed_um_s = config.soft_speed_um_s;
  blob.curve = config.curve;
  blob.min_velocity = config.min_velocity;
  blob.max_velocity = config.max_velocity;
  blob.pressure_mode = static_cast<uint8_t>(sanitizePressureMode(config.pressure_mode));
  blob.pressure_start_travel16 = config.pressure_start_travel16;
  for (uint8_t i = 0; i < ThresholdStrike::kManualCurvePointMax; ++i) {
    blob.point_speed_um_s[i] = g_manual.point_speed_um_s[i];
  }
  straightKnots(blob.retired_curve16);
  blob.pressure_full_end16 = config.pressure_full_end16;
  blob.pressure_damper_end16 = config.pressure_damper_end16;
  storeCurve(blob.note_on, g_note_on);
  storeCurve(blob.note_off, g_note_off);
  storeHandles(blob.handles_on, g_handles_on);
  storeHandles(blob.handles_off, g_handles_off);
  blob.other_engine = g_engines[engineSlot(otherEngine(config.engine.kind))];
  for (uint8_t e = 0; e < 2; ++e) storePressure(blob.pressure_curve[e], blob.pressure_handles[e], g_pressure[e]);
  blob.crc32 = computeProfileCrc(blob);
}

bool validResponseCurve(const HallResponseCurve& c) { return hallResponseCurveValid(c); }
bool validStoredCurve(const StoredResponseCurve& stored) {
  static HallResponseCurve curve;
  restoreCurve(curve, stored);
  return validResponseCurve(curve);
}
bool validStoredHandles(const StoredHandles& stored) {
  static ThresholdStrike::ResponseHandles handles;
  restoreHandles(handles, stored);
  return ThresholdStrike::validResponseHandles(handles);
}
// The points a curve of up to 8 points was set from: itself, unbent.
void handlesFromCurve(ThresholdStrike::ResponseHandles& out, const HallResponseCurve& curve) {
  out = {};
  if (curve.count > ThresholdStrike::kResponseHandleMax) return;
  out.count = curve.count;
  for (uint8_t i = 0; i < curve.count; ++i) { out.speed_um_s[i] = curve.speed_um_s[i]; out.velocity[i] = curve.velocity[i]; }
}
void clearAttackCurve() { g_note_on = {}; g_handles_on = {}; }
bool validStoredPressure(const StoredPressureCurve& curve, const StoredPressureHandles& handles) {
  static PressureSlot slot;
  restorePressure(slot, curve, handles);
  return slot.curve.count >= 2 && hallPressureCurveValid(slot.curve) && ThresholdStrike::validPressureHandles(slot.handles);
}

// Settings that come back unchanged through sanitizeConfig.
bool validSettings(const EngineSettings& s) {
  if (s.pressure_mode > static_cast<uint8_t>(HallPressureMode::Damper)) return false;
  ThresholdStrike::Config c;
  useSettings(c, s);
  const EngineSettings back = settingsOf(sanitizeConfig(c));
  return !memcmp(&back, &s, sizeof(s));
}

bool profileBlobLooksValid(const VelocityProfileBlob& blob, uint8_t requested_profile) {
  if (!validVelocityEngine(readEngine(blob)) || !validSettings(blob.other_engine)) return false;
  for (uint8_t e = 0; e < 2; ++e) if (!validStoredPressure(blob.pressure_curve[e], blob.pressure_handles[e])) return false;
  if (!validStoredCurve(blob.note_on) || !validStoredCurve(blob.note_off) ||
      !validStoredHandles(blob.handles_on) || !validStoredHandles(blob.handles_off) ||
      blob.magic != kVelocityProfileMagic ||
      blob.version != kVelocityProfileVersion ||
      blob.profile != clampProfile(requested_profile) ||
      blob.point_count < ThresholdStrike::kManualCurvePointMin ||
      blob.point_count > ThresholdStrike::kManualCurvePointMax ||
      blob.samples_per_point < ThresholdStrike::kManualCurveSamplesMin ||
      blob.samples_per_point > ThresholdStrike::kManualCurveSamplesMax ||
      blob.pressure_mode > static_cast<uint8_t>(HallPressureMode::Damper) ||
      blob.crc32 != computeProfileCrc(blob)) {
    return false;
  }

  ThresholdStrike::Config config;
  config.engine = readEngine(blob);
  config.low_travel16 = blob.low_travel16;
  config.high_travel16 = blob.high_travel16;
  config.release_travel16 = blob.release_travel16;
  config.hard_speed_um_s = blob.hard_speed_um_s;
  config.soft_speed_um_s = blob.soft_speed_um_s;
  config.curve = blob.curve;
  config.curve_mode = blob.curve_mode == static_cast<uint8_t>(ThresholdStrike::CurveMode::Manual)
                        ? ThresholdStrike::CurveMode::Manual
                        : ThresholdStrike::CurveMode::Parametric;
  config.pressure_full_end16 = blob.pressure_full_end16;
  config.pressure_damper_end16 = blob.pressure_damper_end16;
  config.pressure_mode = pressureModeFromByte(blob.pressure_mode);
  config.pressure_start_travel16 = blob.pressure_start_travel16;
  config.min_velocity = blob.min_velocity;
  config.max_velocity = blob.max_velocity;
  config = sanitizeConfig(config);
  if (config.pressure_full_end16 != blob.pressure_full_end16 ||
      config.pressure_damper_end16 != blob.pressure_damper_end16 ||
      config.low_travel16 != blob.low_travel16 ||
      config.high_travel16 != blob.high_travel16 ||
      config.release_travel16 != blob.release_travel16 ||
      config.hard_speed_um_s != blob.hard_speed_um_s ||
      config.soft_speed_um_s != blob.soft_speed_um_s ||
      config.curve != blob.curve ||
      config.min_velocity != blob.min_velocity ||
      config.max_velocity != blob.max_velocity) {
    return false;
  }

  for (uint8_t i = 0; i < blob.point_count; ++i) {
    if (blob.point_speed_um_s[i] < kManualCurveMinSpeed || blob.point_speed_um_s[i] > kManualCurveMaxSpeed) {
      return false;
    }
    if (i > 0 && blob.point_speed_um_s[i] < blob.point_speed_um_s[i - 1u] + kManualCurveMinGapSpeed) {
      return false;
    }
  }
  return true;
}

// A version 8 record as version 10: the same settings, each curve its own handles.
void convertLegacyProfile(VelocityProfileBlob& out, const LegacyVelocityProfileBlob& in) {
  memset(&out, 0, sizeof(out));
  out.magic = in.magic; out.version = kVelocityProfileVersion; out.profile = in.profile;
  out.point_count = in.point_count; out.samples_per_point = in.samples_per_point; out.curve_mode = in.curve_mode;
  out.low_travel16 = in.low_travel16; out.high_travel16 = in.high_travel16; out.release_travel16 = in.release_travel16;
  out.hard_speed_um_s = in.hard_speed_um_s; out.soft_speed_um_s = in.soft_speed_um_s;
  out.curve = in.curve; out.min_velocity = in.min_velocity; out.max_velocity = in.max_velocity;
  out.pressure_mode = in.pressure_mode; out.pressure_start_travel16 = in.pressure_start_travel16;
  for (uint8_t i = 0; i < ThresholdStrike::kManualCurvePointMax; ++i) out.point_speed_um_s[i] = in.point_speed_um_s[i];
  const LegacyResponseCurve* from[2] = {&in.note_on, &in.note_off};
  StoredResponseCurve* to[2] = {&out.note_on, &out.note_off};
  StoredHandles* handles[2] = {&out.handles_on, &out.handles_off};
  for (uint8_t c = 0; c < 2; ++c) {
    to[c]->count = from[c]->count <= 8 ? from[c]->count : 0;
    handles[c]->count = to[c]->count;
    for (uint8_t i = 0; i < 8; ++i) {
      to[c]->speed_um_s[i] = handles[c]->speed_um_s[i] = from[c]->speed_um_s[i];
      to[c]->velocity[i] = handles[c]->velocity[i] = from[c]->velocity[i];
    }
  }
  out.pressure_full_end16 = in.pressure_full_end16; out.pressure_damper_end16 = in.pressure_damper_end16;
  for (uint8_t i = 0; i < 3; ++i) out.retired_curve16[i] = in.pressure_curve16[i];
  out.engine_kind = in.engine_kind; out.engine_window = in.engine_window; out.engine_fixed = in.engine_fixed; out.engine_curve = in.engine_curve;
  out.engine_soft_speed = in.engine_soft_speed; out.engine_hard_speed = in.engine_hard_speed;
  out.engine_soft_distance = in.engine_soft_distance; out.engine_hard_distance = in.engine_hard_distance;
  out.engine_soft_peak = in.engine_soft_peak; out.engine_hard_peak = in.engine_hard_peak; out.engine_drop = in.engine_drop;
  out.engine_pulse_us = in.engine_pulse_us;
  // Version 8 held one engine's settings; the other engine starts from a fresh board's.
  out.other_engine = defaultSettings(otherEngine(static_cast<VelocityEngine>(in.engine_kind)));
}

// A version 10 record (or older, converted to it) as version 11: each engine's
// three-point pressure curve becomes its points and handles. Versions 8 and 9
// held one engine: the other (`other_fresh`) gets a fresh board's curve.
void pressureFromThreePoints(VelocityProfileBlob& blob, bool other_fresh = false) {
  static PressureSlot slot;
  const uint8_t live = engineSlot(static_cast<VelocityEngine>(blob.engine_kind));
  pressureFromKnots(slot, blob.retired_curve16);
  storePressure(blob.pressure_curve[live], blob.pressure_handles[live], slot);
  if (other_fresh) defaultPressure(slot, 1u - live);
  else pressureFromKnots(slot, blob.other_engine.retired_curve16);
  storePressure(blob.pressure_curve[1u - live], blob.pressure_handles[1u - live], slot);
  straightKnots(blob.retired_curve16);
  straightKnots(blob.other_engine.retired_curve16);
  blob.version = kVelocityProfileVersion;
  blob.crc32 = computeProfileCrc(blob);
}

bool readProfileBlob(uint8_t profile, VelocityProfileBlob& blob) {
  if (!ensureStorageReady()) {
    return false;
  }

  char path[40];
  profilePath(profile, false, path, sizeof(path));
  File file = LittleFS.open(path, "r");
  if (!file) {
    return false;
  }
  bool ok = false;
  uint32_t previous_crc = 0;
  // A shorter version's body and CRC: the same bytes as version 11 up to `body`.
  const auto readPrefix = [&](size_t body, uint16_t version) {
    return file.size() == body + sizeof(uint32_t) &&
           file.read(reinterpret_cast<uint8_t*>(&blob), body) == body &&
           file.read(reinterpret_cast<uint8_t*>(&previous_crc), sizeof(previous_crc)) == sizeof(previous_crc) &&
           blob.magic == kVelocityProfileMagic && blob.version == version && previous_crc == crcOf(&blob, body);
  };
  if (file.size() == sizeof(blob)) {
    ok = file.read(reinterpret_cast<uint8_t*>(&blob), sizeof(blob)) == sizeof(blob) &&
         profileBlobLooksValid(blob, profile);
  } else if (readPrefix(kThreePointProfileBody, kVelocityProfileThreePointVersion)) {
    pressureFromThreePoints(blob);
    ok = profileBlobLooksValid(blob, profile);
  } else if (readPrefix(kPreviousProfileBody, kVelocityProfilePreviousVersion)) {
    // Version 9 held one engine's settings; the other engine starts from a fresh board's.
    blob.other_engine = defaultSettings(otherEngine(static_cast<VelocityEngine>(blob.engine_kind)));
    pressureFromThreePoints(blob, true);
    ok = profileBlobLooksValid(blob, profile);
  } else if (file.size() == sizeof(g_legacy_blob) &&
             file.read(reinterpret_cast<uint8_t*>(&g_legacy_blob), sizeof(g_legacy_blob)) == sizeof(g_legacy_blob) &&
             g_legacy_blob.magic == kVelocityProfileMagic && g_legacy_blob.version == kVelocityProfileLegacyVersion &&
             g_legacy_blob.crc32 == computeProfileCrc(g_legacy_blob)) {
    convertLegacyProfile(blob, g_legacy_blob);
    pressureFromThreePoints(blob, true);
    ok = profileBlobLooksValid(blob, profile);
  }
  file.close();
  return ok;
}

// A profile holds every engine's settings; the engine that was playing keeps playing.
void applyProfileBlob(const VelocityProfileBlob& blob) {
  const VelocityEngine playing = g_config.engine.kind;
  restoreCurve(g_note_on, blob.note_on);
  restoreCurve(g_note_off, blob.note_off);
  restoreHandles(g_handles_on, blob.handles_on);
  restoreHandles(g_handles_off, blob.handles_off);
  ThresholdStrike::Config config;
  config.engine = readEngine(blob);
  config.low_travel16 = blob.low_travel16;
  config.high_travel16 = blob.high_travel16;
  config.release_travel16 = blob.release_travel16;
  config.hard_speed_um_s = blob.hard_speed_um_s;
  config.soft_speed_um_s = blob.soft_speed_um_s;
  config.curve = blob.curve;
  config.curve_mode = blob.curve_mode == static_cast<uint8_t>(ThresholdStrike::CurveMode::Manual)
                        ? ThresholdStrike::CurveMode::Manual
                        : ThresholdStrike::CurveMode::Parametric;
  config.pressure_full_end16 = blob.pressure_full_end16;
  config.pressure_damper_end16 = blob.pressure_damper_end16;
  config.pressure_mode = pressureModeFromByte(blob.pressure_mode);
  config.pressure_start_travel16 = blob.pressure_start_travel16;
  config.min_velocity = blob.min_velocity;
  config.max_velocity = blob.max_velocity;
  g_config = sanitizeConfig(config);
  for (uint8_t e = 0; e < 2; ++e) restorePressure(g_pressure[e], blob.pressure_curve[e], blob.pressure_handles[e]);
  g_engines[engineSlot(otherEngine(g_config.engine.kind))] = blob.other_engine;
  g_config = ThresholdStrike::configForEngine(playing);
  g_manual.active_profile = clampProfile(blob.profile);
  g_manual.point_count = blob.point_count;
  g_manual.samples_per_point = blob.samples_per_point;
  for (uint8_t i = 0; i < ThresholdStrike::kManualCurvePointMax; ++i) {
    g_manual.point_speed_um_s[i] = blob.point_speed_um_s[i] == 0 ? g_manual.point_speed_um_s[i] : blob.point_speed_um_s[i];
  }
  refreshManualCurve();
  g_manual.profile_exists = true;
  g_manual.saved = true;
}

bool profileFileExists(uint8_t profile) {
  if (!ensureStorageReady()) {
    return false;
  }
  char path[40];
  profilePath(profile, false, path, sizeof(path));
  return LittleFS.exists(path);
}

// Rare: only after a calibration revision changes.
void __attribute__((noinline)) publishCalibration(uint32_t revision) {
  g_published_calibration_revision = revision;

  const CalibrationSummary summary = Calibration::summary();
  HallVelocityCalibration calibration;
  calibration.calibrated = summary.calibrated && !summary.active;
  calibration.valid_keys = summary.valid_keys;

  if (calibration.calibrated) {
    for (uint16_t key = 0; key < kMainKeyCount; ++key) {
      const KeyCalibration& source = Calibration::key(key);
      calibration.keys[key].baseline = source.baseline;
      calibration.keys[key].firm_raw_delta = source.firm_raw_delta;
      calibration.keys[key].firm_travel16 = source.firm_endpoint;
      calibration.keys[key].polarity = source.polarity < 0 ? -1 : 1;
      calibration.keys[key].valid = source.valid;
    }
  }

  HallScannerRuntime::setVelocityCalibration(calibration);
}

void __not_in_flash_func(publishCalibrationIfNeeded)() {
  const uint32_t revision = Calibration::revision();
  if (revision != g_published_calibration_revision) publishCalibration(revision);
}

void __not_in_flash_func(updateSnapshotDiagnostics)() {
  g_snapshot.diagnostics = HallScannerRuntime::velocityDiagnostics();
  g_snapshot.calibrated = g_snapshot.diagnostics.calibrated;
  g_snapshot.processed_frames = g_snapshot.diagnostics.processed_frames;
  g_snapshot.skipped_frames = g_snapshot.diagnostics.skipped_frames;
  g_snapshot.trigger_count = g_snapshot.diagnostics.trigger_count;
}

bool manualReportDirty=false;
void recordManualCalibrationSample(const HallVelocityEvent& event) {
  if (event.engine != 0 || !g_manual_cal.active ||
      event.type != HallVelocityEventType::NoteOn ||
      g_manual_cal.point_index >= g_manual.point_count) {
    return;
  }

  const uint32_t speed = clampManualSpeed(event.measurement);
  g_manual_cal.last_sample_speed_um_s = speed;
  g_manual_cal.sample_sum_speed += speed;
  ++g_manual_cal.sample_count;
  g_manual_cal.status = "sampling";

  manualReportDirty=true;

  if (g_manual_cal.sample_count < g_manual.samples_per_point) {
    return;
  }

  const uint32_t average = (g_manual_cal.sample_sum_speed + (g_manual.samples_per_point / 2u)) /
                           g_manual.samples_per_point;
  g_manual.point_speed_um_s[g_manual_cal.point_index] = average;
  g_manual_cal.last_average_speed_um_s = average;

  manualReportDirty=true;

  ++g_manual_cal.point_index;
  g_manual_cal.sample_count = 0;
  g_manual_cal.sample_sum_speed = 0;

  if (g_manual_cal.point_index >= g_manual.point_count) {
    g_manual_cal.active = false;
    g_manual_cal.status = "done";
    g_guided_backup.held = false;
    refreshManualCurve();
    g_config.curve_mode = ThresholdStrike::CurveMode::Manual;
    g_manual.saved = false;
    publishConfig();
    manualReportDirty=true;
    return;
  }

  g_manual_cal.status = (g_manual_cal.point_index + 1u >= g_manual.point_count) ? "hardest" : "next";
}

HallVelocityEvent reports[32];
unsigned reportHead=0,reportTail=0,reportCount=0;
uint32_t reportDrops=0;
void queueReport(const HallVelocityEvent& e) {
  if(reportCount==32){++reportDrops;return;}
  reports[reportHead]=e;reportHead=(reportHead+1)%32;++reportCount;
}
void reportEvent(const HallVelocityEvent& event) {
  if(event.type==HallVelocityEventType::NoteOff) {
    Serial.print("velocity_off,");
    Serial.print(event.key_id);
    Serial.print(",");
    Serial.print(event.frame_id);
    Serial.print(",");
    Serial.print(event.travel16);
    Serial.print(","); Serial.print(event.velocity);
    Serial.print(","); Serial.print(event.cross_us);
    Serial.print(","); Serial.print(event.low_t_us);
    Serial.print(","); Serial.print(event.high_t_us);
    Serial.print(","); Serial.print(event.flags);
    Serial.print(","); Serial.println(event.measurement);
    return;
  }
  if (event.engine) {
    Serial.print("engine,");Serial.print(event.key_id);
    Serial.print(",");Serial.print(event.velocity);
    Serial.print(",");Serial.print(event.engine);
    Serial.print(",");Serial.print(event.measurement);
    Serial.print(",");Serial.print(event.duration_us);
    Serial.print(",");Serial.print(event.travel16);
    Serial.print(",");Serial.println(event.frame_id);
    return;
  }
  Serial.print("velocity,");
  Serial.print(event.key_id);
  Serial.print(",");
  Serial.print(event.velocity);
  Serial.print(",");
  Serial.print(event.cross_us);
  Serial.print(",");
  Serial.print(event.low_t_us);
  Serial.print(",");
  Serial.print(event.high_t_us);
  Serial.print(",");
  Serial.print(event.travel16);
  Serial.print(",");
  Serial.print(event.frame_id);
  Serial.print(",");
  Serial.print(event.flags);
  Serial.print(","); Serial.println(event.measurement);
}
bool outputMuted=false;
void publishEvent(const HallVelocityEvent& event) {
  const uint32_t now = millis();
  if(event.type == HallVelocityEventType::NoteOn || event.type == HallVelocityEventType::NoteOff)
    LedPower::idle.activity(now);
  // A key an on-screen tool has borrowed (the sound editor's key controls) is
  // not a note: its press goes to the tool and nothing here hears it. A note
  // the key was already sounding keeps its pressure and release.
  const bool control=KeyControls::gate.take(event,MidiOutput::holds(event.key_id));
  // Muted output still releases a key MIDI output owns, so nothing sticks.
  if(!control&&(!outputMuted||event.type==HallVelocityEventType::Reset||
     (event.type==HallVelocityEventType::NoteOff&&MidiOutput::holds(event.key_id)))){
    MidiOutput::handleVelocityEvent(event);
    LedAnimation::engine.event(event, now);
#if defined(ARDUINO_ARCH_RP2040)
    BoardLink::publish(event);
#endif
  }

  if (event.type == HallVelocityEventType::Reset) {
    g_snapshot.last_key = -1;
    g_snapshot.last_velocity = 0;
    g_snapshot.last_pressure16 = 0;
    return;
  }

  if (event.type == HallVelocityEventType::Pressure) {
    g_snapshot.last_key = static_cast<int16_t>(event.key_id);
    g_snapshot.last_pressure16 = event.travel16;
    g_snapshot.last_frame_id = event.frame_id;
    ++g_snapshot.pressure_events;
    return;
  }

  if (event.type == HallVelocityEventType::NoteOff) {
    g_snapshot.last_key = static_cast<int16_t>(event.key_id);
    g_snapshot.last_pressure16 = 0;
    g_snapshot.last_frame_id = event.frame_id;
    queueReport(event);
    return;
  }

  if (event.type != HallVelocityEventType::NoteOn) {
    return;
  }

  recordManualCalibrationSample(event);

  g_snapshot.last_key = static_cast<int16_t>(event.key_id);
  g_snapshot.last_velocity = event.velocity;
  g_snapshot.last_travel16 = event.travel16;
  g_snapshot.last_pressure16 = 0;
  g_snapshot.last_cross_us = event.cross_us;
  g_snapshot.last_low_t_us = event.low_t_us;
  g_snapshot.last_high_t_us = event.high_t_us;
  g_snapshot.last_frame_id = event.frame_id;
  g_snapshot.last_flags = event.flags;

  queueReport(event);
}

void (*eventObserver)(const HallVelocityEvent&) = nullptr;

// Urgent job: the empty-queue check runs between every scheduler job.
void __not_in_flash_func(drainEvents)() {
  HallVelocityEvent event;
  const uint32_t start=time_us_32();
  for(unsigned n=0;n<16 && HallScannerRuntime::popVelocityEvent(event);++n) {
    publishEvent(event);
    if (eventObserver) eventObserver(event);
    if(time_us_32()-start>=80) break;
  }
}

}  // namespace

namespace ThresholdStrike {
void setOutputMuted(bool muted){outputMuted=muted;}
bool muted(){return outputMuted;}
void setEventObserver(void (*observer)(const HallVelocityEvent&)) { eventObserver = observer; }

void begin() {
  g_engines[0] = defaultSettings(VelocityEngine::Threshold);
  g_engines[1] = defaultSettings(VelocityEngine::Fixed);
  defaultPressure(g_pressure[0], 0);
  defaultPressure(g_pressure[1], 1);
  restoreDefaults(VelocityEngine::Threshold);
  g_manual.saved = false;
  if (readProfileBlob(g_manual.active_profile, g_profile_blob)) {
    applyProfileBlob(g_profile_blob);
  }
  reset();
  publishConfig();
  publishCalibrationIfNeeded();
}

void service() {
  serviceEvents();
  serviceDiagnostics();
}
void __not_in_flash_func(serviceEvents)() { drainEvents(); }
// Serial reports are rare and stay in flash; the per-frame checks do not.
void __attribute__((noinline)) drainDiagnosticReports() {
  if(reportCount){const auto event=reports[reportTail];reportTail=(reportTail+1)%32;--reportCount;reportEvent(event);}
  if(manualReportDirty){manualReportDirty=false;Serial.print("velcal,progress,point=");Serial.print(g_manual_cal.point_index+1);Serial.print(",samples=");Serial.print(g_manual_cal.sample_count);Serial.print(",status=");Serial.println(g_manual_cal.status);}
}

void __not_in_flash_func(serviceDiagnostics)() {
  publishCalibrationIfNeeded();
  updateSnapshotDiagnostics();
  if(reportCount||manualReportDirty)drainDiagnosticReports();
}

void reset() {
  HallScannerRuntime::resetVelocity();
  HallVelocityEvent event;
  while (HallScannerRuntime::popVelocityEvent(event)) {
    // Never discard an out-of-band reset without releasing output ownership.
    if (event.type == HallVelocityEventType::Reset) {
      MidiOutput::handleVelocityEvent(event);
  LedAnimation::engine.event(event, millis());
    }
  }

  g_snapshot = {};
  g_snapshot.last_key = -1;
  updateSnapshotDiagnostics();
}

void configure(const Config& config) {
  Config sanitized = sanitizeConfig(config);
  const bool switching = sanitized.engine.kind != g_config.engine.kind;
  // Switching engines alone, to that engine's own settings, changes no setting:
  // a profile keeps every engine's, so they stay as saved as they were. A sound
  // chooses its engine on every load, the startup sound's included.
  const bool only_switching = switching && configsEqual(sanitized, configForEngine(sanitized.engine.kind));
  // Leaving an engine keeps its thresholds and pressure for when it returns
  // (configForEngine gives the config that brings the new engine's back).
  if (switching) g_engines[engineSlot(g_config.engine.kind)] = settingsOf(g_config);
  if (configsEqual(g_config, sanitized)) {
    return;
  }
  g_config = sanitized;
  refreshManualCurve();
  if (!only_switching) g_manual.saved = false;
  publishConfig();
}

Config config() {
  return g_config;
}

Snapshot snapshot() {
  updateSnapshotDiagnostics();
  return g_snapshot;
}

ManualCurveSnapshot manualCurve() {
  ManualCurveSnapshot out;
  out.mode = g_config.curve_mode;
  out.valid = g_manual.valid;
  out.calibrating = g_manual_cal.active;
  out.saved = g_manual.saved;
  out.profile_exists = g_manual.profile_exists;
  out.active_profile = g_manual.active_profile;
  out.point_count = g_manual.point_count;
  out.samples_per_point = g_manual.samples_per_point;
  out.active_point = g_manual_cal.point_index;
  out.active_samples = g_manual_cal.sample_count;
  if (g_manual_cal.active && g_manual_cal.point_index < g_manual.point_count) {
    out.target_velocity = velocityForPoint(g_manual_cal.point_index, g_manual.point_count);
    out.presses_left = g_manual.samples_per_point > g_manual_cal.sample_count
                         ? static_cast<uint8_t>(g_manual.samples_per_point - g_manual_cal.sample_count)
                         : 0;
  }
  out.last_sample_speed_um_s = g_manual_cal.last_sample_speed_um_s;
  out.last_average_speed_um_s = g_manual_cal.last_average_speed_um_s;
  out.status = g_manual_cal.status;
  for (uint8_t i = 0; i < kManualCurvePointMax; ++i) {
    out.point_speed_um_s[i] = g_manual.point_speed_um_s[i];
  }
  return out;
}

void setCurveMode(CurveMode mode) {
  const bool had_xy = g_note_on.count != 0;
  if (mode != CurveMode::Parametric && mode != CurveMode::Manual) {
    mode = CurveMode::Parametric;
  }
  if (g_config.curve_mode == mode && !had_xy) {
    return;
  }
  clearAttackCurve();
  g_config.curve_mode = mode;
  g_manual.saved = false;
  publishConfig();
}

void setManualPointCount(uint8_t point_count) {
  const bool had_xy = g_note_on.count != 0;
  point_count = clampPointCount(point_count);
  if (g_manual.point_count == point_count && !had_xy) {
    return;
  }
  clearAttackCurve();
  respaceManualPoints(point_count);
  g_manual.point_count = point_count;
  g_manual_cal.active = false;
  g_manual_cal.status = "idle";
  refreshManualCurve();
  g_manual.saved = false;
  publishConfig();
}

void setManualSamplesPerPoint(uint8_t samples_per_point) {
  samples_per_point = clampSamplesPerPoint(samples_per_point);
  if (g_manual.samples_per_point == samples_per_point) {
    return;
  }
  g_manual.samples_per_point = samples_per_point;
  g_manual_cal.active = false;
  g_manual_cal.status = "idle";
  g_manual.saved = false;
}

void setManualPointSpeed(uint8_t index, uint32_t speed) {
  const bool had_xy = g_note_on.count != 0;
  if (index >= kManualCurvePointMax) {
    return;
  }
  speed = clampManualSpeed(speed);
  if (g_manual.point_speed_um_s[index] == speed && !had_xy) {
    return;
  }
  clearAttackCurve();
  g_manual.point_speed_um_s[index] = speed;
  refreshManualCurve();
  g_manual.saved = false;
  publishConfig();
}

bool setManualCurve(uint8_t count, const uint32_t* points) {
  if (!points || count < kManualCurvePointMin || count > kManualCurvePointMax) return false;
  for (uint8_t i = 0; i < count; ++i) {
    if (points[i] < kManualCurveMinSpeed || points[i] > kManualCurveMaxSpeed ||
        (i > 0 && points[i] < points[i - 1u] + kManualCurveMinGapSpeed)) return false;
  }
  clearAttackCurve();
  g_manual.point_count = count;
  for (uint8_t i = 0; i < count; ++i) g_manual.point_speed_um_s[i] = points[i];
  g_manual_cal.active = false;
  g_manual_cal.status = "idle";
  g_config.curve_mode = CurveMode::Manual;
  refreshManualCurve();
  g_manual.saved = false;
  publishConfig();
  return true;
}

const HallResponseCurve& responseCurve(bool note_off) { return note_off ? g_note_off : g_note_on; }
const ResponseHandles& responseHandles(bool note_off) { return note_off ? g_handles_off : g_handles_on; }

bool validResponseHandles(const ResponseHandles& h) {
  if (h.count == 0) return true;
  if (h.count < kHallResponseCurvePointMin || h.count > kResponseHandleMax) return false;
  for (uint8_t i = 0; i < h.count; ++i) {
    if (h.speed_um_s[i] < kManualCurveMinSpeed || h.speed_um_s[i] > kManualCurveMaxSpeed || h.velocity[i] < 1 || h.velocity[i] > 127 ||
        h.bend[i] < -100 || h.bend[i] > 100 ||
        (i && (h.speed_um_s[i] < h.speed_um_s[i-1] + kManualCurveMinGapSpeed || h.velocity[i] < h.velocity[i-1]))) return false;
  }
  return true;
}

// Plays `curve` (already valid and non-empty) and keeps `handles` for Sync.
void applyResponseCurve(bool note_off, const HallResponseCurve& curve, const ResponseHandles& handles) {
  if (note_off) { g_note_off = curve; g_handles_off = handles; }
  else {
    g_note_on = curve;
    g_handles_on = handles;
    // Guided calibration starts from the drawn points.
    if (handles.count) {
      g_manual.point_count = handles.count;
      for (uint8_t i = 0; i < handles.count; ++i) g_manual.point_speed_um_s[i] = handles.speed_um_s[i];
    }
    g_config.curve_mode = CurveMode::Manual;
    refreshManualCurve();
  }
  g_manual_cal.active = false;
  g_manual.saved = false;
  publishConfig();
}

bool setResponseCurve(bool note_off, const HallResponseCurve& curve) {
  if (!curve.count || curve.count > kResponseHandleMax || !validResponseCurve(curve)) return false;
  static ResponseHandles handles;
  handlesFromCurve(handles, curve);
  applyResponseCurve(note_off, curve, handles);
  return true;
}

bool beginResponseCurve(bool note_off, uint8_t count) {
  StagedCurve& staged = g_staged[note_off];
  staged.open = false;
  if (count < kHallResponseCurvePointMin || count > kHallResponseCurvePointMax) return false;
  staged.curve = {};
  staged.handles = {};
  staged.expected = count;
  staged.open = true;
  return true;
}

bool addResponsePoint(bool note_off, uint32_t speed_um_s, uint8_t velocity) {
  StagedCurve& staged = g_staged[note_off];
  if (!staged.open || staged.curve.count >= staged.expected) { staged.open = false; return false; }
  staged.curve.speed_um_s[staged.curve.count] = speed_um_s;
  staged.curve.velocity[staged.curve.count] = velocity;
  ++staged.curve.count;
  return true;
}

bool stageResponseHandles(bool note_off, const ResponseHandles& handles) {
  StagedCurve& staged = g_staged[note_off];
  if (!staged.open || !validResponseHandles(handles)) { staged.open = false; return false; }
  staged.handles = handles;
  return true;
}

bool commitResponseCurve(bool note_off) {
  StagedCurve& staged = g_staged[note_off];
  const bool complete = staged.open && staged.curve.count == staged.expected && validResponseCurve(staged.curve);
  staged.open = false;
  if (!complete) return false;
  applyResponseCurve(note_off, staged.curve, staged.handles);
  return true;
}

bool validPressureHandles(const PressureHandles& h) {
  if (h.count == 0) return true;
  if (h.count < 2 || h.count > kPressureHandleMax) return false;
  if (h.input[0] != 0 || h.output[0] != 0 || h.input[h.count - 1] != 65535u || h.output[h.count - 1] != 65535u) return false;
  for (uint8_t i = 0; i < h.count; ++i) {
    if (h.bend[i] < -100 || h.bend[i] > 100 || (i && (h.input[i] <= h.input[i - 1] || h.output[i] < h.output[i - 1]))) return false;
  }
  return true;
}
const HallPressureCurve& pressureCurve() { return g_pressure[engineSlot(g_config.engine.kind)].curve; }
const PressureHandles& pressureHandles() { return g_pressure[engineSlot(g_config.engine.kind)].handles; }

namespace {
// Plays `curve` (already valid, with points) for the engine in use and keeps `handles` for Sync.
void applyPressureCurve(const HallPressureCurve& curve, const PressureHandles& handles) {
  PressureSlot& slot = g_pressure[engineSlot(g_config.engine.kind)];
  slot.curve = curve;
  slot.handles = handles;
  if (!handles.count && curve.count <= kPressureHandleMax) {
    // Up to 8 points are their own handles.
    slot.handles.count = curve.count;
    for (uint8_t i = 0; i < curve.count; ++i) { slot.handles.input[i] = curve.input[i]; slot.handles.output[i] = curve.output[i]; }
  }
  g_manual.saved = false;
  publishConfig();
}
}  // namespace

bool setPressureCurve(const HallPressureCurve& curve) {
  if (curve.count < 2 || curve.count > kPressureHandleMax || !hallPressureCurveValid(curve)) return false;
  static const PressureHandles none;
  applyPressureCurve(curve, none);
  return true;
}

namespace {
// A pressure curve arriving over several commands. Core 0 only.
struct StagedPressure {
  bool open = false;
  uint8_t expected = 0;
  HallPressureCurve curve;
  PressureHandles handles;
};
StagedPressure g_staged_pressure;
}  // namespace

bool beginPressureCurve(uint8_t count) {
  StagedPressure& staged = g_staged_pressure;
  staged.open = false;
  if (count < 2 || count > kHallPressureCurvePointMax) return false;
  staged.curve = {};
  staged.handles = {};
  staged.expected = count;
  staged.open = true;
  return true;
}

bool addPressurePoint(uint16_t input, uint16_t output) {
  StagedPressure& staged = g_staged_pressure;
  if (!staged.open || staged.curve.count >= staged.expected) { staged.open = false; return false; }
  staged.curve.input[staged.curve.count] = input;
  staged.curve.output[staged.curve.count] = output;
  ++staged.curve.count;
  return true;
}

bool stagePressureHandles(const PressureHandles& handles) {
  StagedPressure& staged = g_staged_pressure;
  if (!staged.open || !validPressureHandles(handles)) { staged.open = false; return false; }
  staged.handles = handles;
  return true;
}

bool commitPressureCurve() {
  StagedPressure& staged = g_staged_pressure;
  const bool complete = staged.open && staged.curve.count == staged.expected && hallPressureCurveValid(staged.curve);
  staged.open = false;
  if (!complete) return false;
  applyPressureCurve(staged.curve, staged.handles);
  return true;
}

Config configForEngine(VelocityEngine kind) {
  kind = offeredVelocityEngine(kind);
  Config config = g_config;
  g_engines[engineSlot(config.engine.kind)] = settingsOf(config);
  useSettings(config, g_engines[engineSlot(kind)]);
  config.engine.kind = kind;
  return config;
}

void restoreDefaults(VelocityEngine kind) {
  kind = offeredVelocityEngine(kind);
  const VelocityEngine playing = g_config.engine.kind;
  // Board B's curves on 2026-12-15, attack then release. Its 4 points and bends
  // are the handles; the board plays them as Sync draws them, on a logarithmic
  // speed axis, in 15 and 9 points (Sync's denseCurve). Speeds in µm/s.
  static constexpr uint8_t kHandles = 4;
  static const uint32_t handle_speed[2][kHandles] = {{11600, 115340, 245875, 992860}, {22189, 86948, 168622, 350028}};
  static const uint8_t handle_velocity[2][kHandles] = {{1, 48, 89, 127}, {1, 35, 64, 127}};
  static const int8_t handle_bend[2][kHandles] = {{0, 21, 0, -21}, {0, 8, 5, 12}};
  static const uint8_t played_count[2] = {15, 9};
  static const uint32_t played_speed[2][15] = {
    {11600,23993,42224,115340,142704,176560,208355,245875,270490,286427,333668,396189,494084,700397,992860},
    {22189,35864,47838,62130,86948,121084,168622,266169,350028}};
  static const uint8_t played_velocity[2][15] = {
    {1,9,18,48,60,71,80,89,95,97,104,110,116,122,127},
    {1,11,17,24,35,48,64,96,127}};
  g_manual_cal.active = false;
  g_manual_cal.status = "idle";
  // The engine in use files its settings away first, so the other engine's are kept.
  Config config = configForEngine(kind);
  if (kind == VelocityEngine::Threshold) {
    // Threshold Strike's settings include the velocity curves; Fixed Velocity's do not.
    const uint8_t profile = g_manual.active_profile;
    const bool exists = g_manual.profile_exists;
    setDefaultManualCurve();
    g_manual.active_profile = profile;
    g_manual.profile_exists = exists;
    config = Config{};
    HallResponseCurve* curves[2] = {&g_note_on, &g_note_off};
    ResponseHandles* handles[2] = {&g_handles_on, &g_handles_off};
    for (uint8_t c = 0; c < 2; ++c) {
      *curves[c] = {}; *handles[c] = {};
      curves[c]->count = played_count[c]; handles[c]->count = kHandles;
      for (uint8_t i = 0; i < played_count[c]; ++i) { curves[c]->speed_um_s[i] = played_speed[c][i]; curves[c]->velocity[i] = played_velocity[c][i]; }
      for (uint8_t i = 0; i < kHandles; ++i) {
        handles[c]->speed_um_s[i] = handle_speed[c][i]; handles[c]->velocity[i] = handle_velocity[c][i]; handles[c]->bend[i] = handle_bend[c][i];
      }
    }
    g_manual.point_count = kHandles;
    for (uint8_t i = 0; i < kHandles; ++i) g_manual.point_speed_um_s[i] = handle_speed[0][i];
    refreshManualCurve();
  }
  const uint8_t fixed_velocity = config.engine.fixed_velocity;
  config.engine = VelocityEngineConfig{};
  config.engine.kind = kind;
  // Fixed Velocity's level is its own setting: Threshold Strike's reset leaves it.
  if (kind == VelocityEngine::Threshold) config.engine.fixed_velocity = fixed_velocity;
  useSettings(config, defaultSettings(kind));
  defaultPressure(g_pressure[engineSlot(kind)], engineSlot(kind));
  g_config = sanitizeConfig(config);
  // The other engine's reset leaves the engine that plays.
  if (kind != playing) g_config = configForEngine(playing);
  g_manual.saved = false;
  publishConfig();
}

void startManualCalibration() {
  if (!g_manual_cal.active) {
    GuidedBackup& b = g_guided_backup;
    b.held = true; b.curve = g_note_on; b.handles = g_handles_on; b.mode = g_config.curve_mode;
    b.valid = g_manual.valid; b.point_count = g_manual.point_count;
    for (uint8_t i = 0; i < kManualCurvePointMax; ++i) b.point_speed_um_s[i] = g_manual.point_speed_um_s[i];
  }
  clearAttackCurve();
  g_manual.point_count = clampPointCount(g_manual.point_count);
  g_manual.samples_per_point = clampSamplesPerPoint(g_manual.samples_per_point);
  g_manual_cal.active = true;
  g_manual_cal.point_index = 0;
  g_manual_cal.sample_count = 0;
  g_manual_cal.sample_sum_speed = 0;
  g_manual_cal.last_sample_speed_um_s = 0;
  g_manual_cal.last_average_speed_um_s = 0;
  g_manual_cal.status = "softest";
  Serial.print("velcal,start,points=");
  Serial.print(g_manual.point_count);
  Serial.print(",samples=");
  Serial.println(g_manual.samples_per_point);
}

void cancelManualCalibration() {
  // A guided calibration left unfinished gives back the attack curve it replaced.
  if (g_manual_cal.active && g_guided_backup.held) {
    const GuidedBackup& b = g_guided_backup;
    g_note_on = b.curve; g_handles_on = b.handles; g_config.curve_mode = b.mode;
    g_manual.valid = b.valid; g_manual.point_count = b.point_count;
    for (uint8_t i = 0; i < kManualCurvePointMax; ++i) g_manual.point_speed_um_s[i] = b.point_speed_um_s[i];
    publishConfig();
  }
  g_guided_backup.held = false;
  g_manual_cal.active = false;
  g_manual_cal.sample_count = 0;
  g_manual_cal.sample_sum_speed = 0;
  g_manual_cal.status = "idle";
  Serial.println("velcal,cancel");
}

void setActiveProfile(uint8_t profile) {
  profile = clampProfile(profile);
  if (g_manual.active_profile == profile) {
    return;
  }
  g_manual.active_profile = profile;
  g_manual.profile_exists = profileFileExists(profile);
  g_manual.saved = false;
}

uint8_t activeProfile() {
  return g_manual.active_profile;
}

bool profileExists(uint8_t profile) {
  return profileFileExists(profile);
}

bool saveProfile(uint8_t profile) {
  if (!ensureStorageReady()) {
    return false;
  }
  profile = clampProfile(profile);
  refreshManualCurve();

  VelocityProfileBlob& blob = g_profile_blob;
  fillProfileBlob(blob, profile);

  char path[40];
  char temp_path[40];
  profilePath(profile, false, path, sizeof(path));
  profilePath(profile, true, temp_path, sizeof(temp_path));

  MainStorage::remove(temp_path);
  File file = MainStorage::create(temp_path);
  if (!file) {
    return false;
  }
  const bool written = file.write(reinterpret_cast<const uint8_t*>(&blob), sizeof(blob)) == sizeof(blob);
  file.close();
  if (!written) {
    MainStorage::remove(temp_path);
    return false;
  }
  if (!MainStorage::rename(temp_path, path)) {
    MainStorage::remove(temp_path);
    return false;
  }
  g_manual.active_profile = profile;
  g_manual.profile_exists = true;
  g_manual.saved = true;
  return true;
}

bool loadProfile(uint8_t profile) {
  profile = clampProfile(profile);
  if (readProfileBlob(profile, g_profile_blob)) {
    applyProfileBlob(g_profile_blob);
    g_manual.profile_exists = true;
    publishConfig();
    return true;
  }
  return false;
}

bool eraseProfile(uint8_t profile) {
  if (!ensureStorageReady()) {
    return false;
  }
  profile = clampProfile(profile);
  char path[40];
  char temp_path[40];
  profilePath(profile, false, path, sizeof(path));
  profilePath(profile, true, temp_path, sizeof(temp_path));
  MainStorage::remove(temp_path);
  const bool ok = !LittleFS.exists(path) || MainStorage::remove(path);
  if (ok && g_manual.active_profile == profile) {
    g_manual.profile_exists = false;
    g_manual.saved = false;
  }
  return ok;
}

bool saveManualCurve() {
  return saveProfile(g_manual.active_profile);
}

bool loadManualCurve() {
  return loadProfile(g_manual.active_profile);
}

bool eraseManualCurve() {
  return eraseProfile(g_manual.active_profile);
}

void printStatus(Stream& out) {
  const Config c = config();
  const Snapshot s = snapshot();
  const ManualCurveSnapshot m = manualCurve();
  out.print("velocity,status,calibrated=");
  out.print(s.calibrated ? 1 : 0);
  out.print(",frames=");
  out.print(s.processed_frames);
  out.print(",skipped=");
  out.print(s.skipped_frames);
  out.print(",triggers=");
  out.print(s.trigger_count);
  out.print(",low=");
  out.print(c.low_travel16);
  out.print(",high=");
  out.print(c.high_travel16);
  out.print(",release=");
  out.print(c.release_travel16);
  out.print(",hard_speed_um_s=");
  out.print(c.hard_speed_um_s);
  out.print(",soft_speed_um_s=");
  out.print(c.soft_speed_um_s);
  out.print(",curve=");
  out.print(c.curve);
  out.print(",mode=");
  out.print(c.curve_mode == CurveMode::Manual ? "manual" : "param");
  out.print(",pressure=");
  out.print(pressureModeName(c.pressure_mode));
  const EngineChoice& choice = engineChoice();
  out.print(",engine=");
  out.print(engineWord(c.engine.kind));
  out.print(",sound_engine=");
  out.print(engineWord(choice.sound));
  out.print(",engine_choice=");
  out.print(choice.player == kEachSound ? "sound" : engineWord(static_cast<VelocityEngine>(choice.player)));
  out.print(",profile=");
  out.print(static_cast<unsigned>(m.active_profile + 1u));
  out.print(",profile_exists=");
  out.print(m.profile_exists ? 1 : 0);
  out.print(",manual_valid=");
  out.print(m.valid ? 1 : 0);
  out.print(",manual_saved=");
  out.print(m.saved ? 1 : 0);
  out.print(",manual_points=");
  out.print(m.point_count);
  out.print(",manual_samples=");
  out.print(m.samples_per_point);
  out.print(",manual_status=");
  out.print(m.status);
  out.print(",manual_point=");
  out.print(static_cast<unsigned>(m.active_point + 1u));
  out.print(",manual_sample=");
  out.print(m.active_samples);
  out.print(",manual_target_vel=");
  out.print(m.target_velocity);
  out.print(",manual_left=");
  out.print(m.presses_left);
  out.print(",manual_last_speed_um_s=");
  out.print(m.last_sample_speed_um_s);
  out.print(",manual_avg_speed_um_s=");
  out.print(m.last_average_speed_um_s);
  out.print(",last_key=");
  out.print(s.last_key);
  out.print(",last_vel=");
  out.print(s.last_velocity);
  out.print(",last_pressure=");
  out.print(s.last_pressure16);
  out.print(",pressure_events=");
  out.print(s.pressure_events);
  out.print(",scanner_pressure_events=");
  out.print(s.diagnostics.pressure_count);
  out.print(",cross_us=");
  out.print(s.last_cross_us);
  out.print(",flags=");
  out.print(s.last_flags);
  out.print(",event_depth=");
  out.print(s.diagnostics.event_depth);
  out.print(",event_max_depth=");
  out.print(s.diagnostics.event_max_depth);
  out.print(",dropped_events=");
  out.println(s.diagnostics.dropped_events);
}

}  // namespace ThresholdStrike
