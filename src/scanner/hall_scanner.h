#pragma once
#include "velocity_engine.h"
#include "velocity_response.h"

#include <stdint.h>
#include "../config/hardware.h"

static constexpr uint8_t kHallVelocityManualPointMax = 8;
static constexpr uint16_t kHallDefaultDamperStartTravel16 = 55705;

enum class HallVelocityCurveMode : uint8_t {
  Parametric = 0,
  Manual = 1
};

enum class HallPressureMode : uint8_t {
  Off = 0,
  FullRange = 1,
  Damper = 2
};

inline HallPressureMode defaultPressureMode(VelocityEngine kind) {
  return kind == VelocityEngine::Threshold ? HallPressureMode::Damper
       : kind == VelocityEngine::Gesture ? HallPressureMode::Off
       : HallPressureMode::FullRange;
}

struct HallScanFrame {
  uint32_t frame_id = 0;
  uint32_t t_us = 0;
  uint32_t scan_us = 0;
  uint32_t frame_period_us = 0;
  uint32_t frame_period_min_us = 0;
  uint32_t frame_period_max_us = 0;
  uint32_t frame_period_jitter_us = 0;
  uint32_t frame_period_samples = 0;
  uint32_t timing_epoch = 0;
  uint32_t window_frames = 0;
  uint32_t window_settle_overruns = 0;
  uint32_t window_invalid_frames = 0;
  uint32_t window_scan_max_us = 0;
  uint16_t window_process_step_max_us = 0;
  uint16_t window_adc_step_max_us = 0;
  uint16_t window_settle_slack_min_us = 0;
  uint32_t process_us = 0;
  uint16_t valid_count = 0;
  uint16_t processed_count = 0;
  uint16_t moving_count = 0;
  uint16_t min_raw = 0;
  uint16_t max_raw = 0;
  uint16_t max_process_step_us = 0;
  uint16_t max_adc_step_us = 0;
  uint16_t min_settle_slack_us = 0;
  uint16_t settle_overruns = 0;
  uint32_t step_t_us[HexBoardHardware::kHallColumnSteps] = {};
  uint16_t raw[HexBoardHardware::kMainKeyCount] = {};
};

struct HallScannerTimingConfig {
  uint16_t settle_us = HexBoardHardware::kHallSettleUs;
};

struct HallScannerQueueDiagnostics {
  uint8_t current_depth = 0;
  uint8_t max_depth = 0;
  uint32_t pushed_frames = 0;
  uint32_t popped_frames = 0;
  uint32_t dropped_frames = 0;
  uint32_t frame_gaps = 0;
};

struct HallResponseCurve {
  uint8_t count = 0; // Zero selects parametric/manual attack (or zero release velocity).
  uint32_t speed_um_s[kHallResponseCurvePointMax] = {};
  uint8_t velocity[kHallResponseCurvePointMax] = {};
};
// Empty, or 4-32 points rising in speed (0.1 mm/s apart) with velocity never falling.
inline bool hallResponseCurveValid(const HallResponseCurve& c) {
  if (c.count == 0) return true;
  if (c.count < kHallResponseCurvePointMin || c.count > kHallResponseCurvePointMax) return false;
  for (uint8_t i = 0; i < c.count; ++i) {
    if (c.speed_um_s[i] < kHallCurveMinSpeed || c.speed_um_s[i] > kHallCurveMaxSpeed || c.velocity[i] < 1 || c.velocity[i] > 127 ||
        (i && (c.speed_um_s[i] < c.speed_um_s[i-1] + kHallCurveSpeedGap || c.velocity[i] < c.velocity[i-1]))) return false;
  }
  return true;
}

// The pressure response: 2-32 points joined by straight lines, from no pressure
// at the start of the range (0, 0) to full at its end (65535, 65535), input
// rising and output never falling. Sync draws it from points and bends, as it
// draws the velocity curves, and sends this table. Empty plays linear pressure.
static constexpr uint8_t kHallPressureCurvePointMax = 32;
struct HallPressureCurve {
  uint8_t count = 0;
  uint16_t input[kHallPressureCurvePointMax] = {};
  uint16_t output[kHallPressureCurvePointMax] = {};
};
inline bool hallPressureCurveValid(const HallPressureCurve& c) {
  if (c.count == 0) return true;
  if (c.count < 2 || c.count > kHallPressureCurvePointMax) return false;
  if (c.input[0] != 0 || c.output[0] != 0 || c.input[c.count-1] != 65535u || c.output[c.count-1] != 65535u) return false;
  for (uint8_t i = 1; i < c.count; ++i) if (c.input[i] <= c.input[i-1] || c.output[i] < c.output[i-1]) return false;
  return true;
}

struct HallVelocityConfig {
  VelocityEngineConfig engine;
  HallResponseCurve note_on;
  HallResponseCurve note_off;
  uint16_t low_travel16 = 7864;
  uint16_t high_travel16 = 45874;
  uint16_t release_travel16 = 3277;
  uint32_t attack_speed_numerator = 2320000000u;
  uint32_t release_speed_numerator = 2600000000u;
  uint32_t hard_speed_um_s = 1288889;
  uint32_t soft_speed_um_s = 58000;
  uint8_t curve = 2;
  HallVelocityCurveMode curve_mode = HallVelocityCurveMode::Parametric;
  uint8_t min_velocity = 1;
  uint8_t max_velocity = 127;
  HallPressureMode pressure_mode = HallPressureMode::Off;
  uint16_t damper_start_travel16 = kHallDefaultDamperStartTravel16;
  HallPressureCurve pressure_curve;
  uint16_t pressure_full_end16 = 65535;
  uint16_t pressure_damper_end16 = 65535; // Fraction of per-key raw firm movement.
  uint16_t damper_start_adc = 965;
  uint8_t manual_point_count = 0;
  uint32_t manual_speed_um_s[kHallVelocityManualPointMax] = {};
};

struct HallVelocityCalibrationKey {
  uint16_t baseline = 0;
  int8_t polarity = 1;
  bool valid = false;
  uint16_t firm_raw_delta = 0;
  uint16_t firm_travel16 = 0; // Calibrated maximum pressed distance.
};

struct HallVelocityCalibration {
  bool calibrated = false;
  uint16_t valid_keys = 0;
  HallVelocityCalibrationKey keys[HexBoardHardware::kMainKeyCount] = {};
};

enum class HallVelocityEventType : uint8_t {
  None = 0,
  NoteOn = 1,
  NoteOff = 2,
  Pressure = 3,
  Reset = 4  // Release all output notes; discard events from older generations.
};

struct HallVelocityEvent {
  uint8_t engine = 0;
  uint32_t measurement = 0;
  uint32_t duration_us = 0;
  HallVelocityEventType type = HallVelocityEventType::None;
  uint32_t generation = 0;
  uint32_t frame_id = 0;
  uint16_t key_id = 0;
  uint8_t velocity = 0;
  uint16_t travel16 = 0;
  uint32_t cross_us = 0;
  uint32_t low_t_us = 0;
  uint32_t high_t_us = 0;
  uint8_t flags = 0;
};

// The scanner's frame period with the checked-in 30 us settle. Smoothing times
// convert to a per-frame coefficient with it (settle edits are diagnostic).
constexpr uint32_t kHallNominalFramePeriodUs = 893;
constexpr uint32_t kHallPressureSmoothingMaxUs = 100000;
constexpr uint16_t kHallPressureThresholdMax16 = 6554;  // 10% of full pressure.
// Fixed sensor smoothing: 12 ms, chosen by playing
// with the developer tuner, and a threshold of about one ADC count of a median
// key's damper range. Not a player setting and not saved; serial
// `velocity pressure_smoothing` overrides it until restart for development.
constexpr uint32_t kHallPressureSmoothingUs = 12000;
constexpr uint32_t kHallPressureSmoothingAlphaQ16 = 4700;  // hallPressureSmoothingAlpha(12000)
constexpr uint16_t kHallPressureThreshold16 = 192;
// Landing window: for this long after a hold
// starts, pressure follows the deepest point reached instead of the sensor
// filter, so the strike's own depth arrives with the note. Frames of 893 us;
// 0 turns it off. Serial `velocity pressure_landing` overrides it until restart.
constexpr uint8_t kHallPressureLandingFrames = 67;  // 60 ms
constexpr uint8_t kHallPressureLandingMaxFrames = 224;  // 200 ms
// While the first value of a hold is still climbing by more than this per
// frame, it waits: the first value sent is the landing, not its first touch.
constexpr uint16_t kHallPressureLandingRise16 = 328;  // 0.5%
// Sensor smoothing for held-key pressure (see pressure_mapping.h). Alpha is the
// per-frame one-pole coefficient in Q16 (65536 = no smoothing); threshold is the
// smallest change in smoothed linear pressure (0-65535, before the curve) sent.
struct HallPressureSmoothing {
  uint32_t alpha_q16 = kHallPressureSmoothingAlphaQ16;
  uint16_t threshold16 = kHallPressureThreshold16;
  uint8_t landing_frames = kHallPressureLandingFrames;
};

// One frame of the watched key's pressure path, for the tuning view. Input and
// smoothed are linear pressure before the response curve; sent is the last
// value published (after the curve), or 0 while none is outstanding.
struct HallPressureTrace {
  uint32_t frame_id = 0;
  uint16_t key_id = 0;
  uint16_t raw = 0;
  uint16_t input16 = 0;
  uint16_t smoothed16 = 0;
  uint16_t sent16 = 0;
  bool active = false;
};

struct HallVelocityDiagnostics {
  bool calibrated = false;
  uint32_t processed_frames = 0;
  uint32_t skipped_frames = 0;
  uint32_t trigger_count = 0;
  uint32_t pressure_count = 0;
  uint32_t dropped_events = 0;
  uint8_t event_depth = 0;
  uint8_t event_max_depth = 0;
};

namespace HallScannerRuntime {

struct IdentityDiagnostics {
  bool ready = false;
  uint16_t lookup_mismatches = 0, input_mismatches = 0;
  uint16_t stored_mask = 0, expected_mask = 0;
  uint32_t adc_cs = 0, adc_fcs = 0, adc_div = 0;
  uint32_t adc_resets = 0, last_reset_us = 0;
  bool adc_reset_pending = false;
  uint32_t automatic_resets = 0, last_fault = 0;
};
// Read-only core-0 check of initialization-only state and live ADC registers.
// CS/FCS are instantaneous samples, not a coherent acquisition snapshot.
IdentityDiagnostics identityDiagnostics();
// Explicit diagnostic operation; core 1 resets only ADC hardware at a boundary.
void requestAdcReset();

// All APIs except begin/loop are core-0-only and must not be called reentrantly.
// Settings latch after the previous frame finishes processing. Changes reset
// the event generation; held keys must return to release before retriggering.

void begin();
void loop();
bool copyLatestFrame(HallScanFrame& out);
void enableFrameQueue();
bool popQueuedFrame(HallScanFrame& out);
HallScannerQueueDiagnostics queueDiagnostics();
void configureVelocity(const HallVelocityConfig& config);
void setVelocityCalibration(const HallVelocityCalibration& calibration);
void resetVelocity();
// Latches at the next frame boundary without releasing notes or resetting keys.
void setPressureSmoothing(const HallPressureSmoothing& smoothing);
// Core 1 records one key per frame; core 0 drains. A key outside 0..132 stops
// it. The first watch claims 4 KiB; false when that fails.
bool watchPressure(int16_t key);
int16_t watchedPressure();
bool popPressureTrace(HallPressureTrace& out);
uint32_t droppedPressureTraces();
bool popVelocityEvent(HallVelocityEvent& out);
HallVelocityDiagnostics velocityDiagnostics();
bool isReady();
const char* backendName();
HallScannerTimingConfig timingConfig();
void setSettleUs(uint16_t us);
// Returns the requested epoch; a published frame acknowledges it at a boundary.
uint32_t resetTimingStats();

}  // namespace HallScannerRuntime
