#pragma once

#include <Arduino.h>
#include <stdint.h>
#include "../scanner/hall_scanner.h"

namespace ThresholdStrike {
// Core-0 musical drain is separate from calibration/snapshot background work.
void serviceEvents();
void serviceDiagnostics();
// Core-0 musical delivery gate for guided Hall capture and explicit saves;
// scanning and diagnostic snapshots continue. Resets still release ownership, and
// so does the note off of a key that sounded before the mute (a save started with
// keys held leaves no note stuck). No persistence.
void setOutputMuted(bool muted);
bool muted();

static constexpr uint8_t kManualCurvePointMin = 4;
static constexpr uint8_t kManualCurvePointMax = 8;
static constexpr uint8_t kManualCurveSamplesMin = 1;
static constexpr uint8_t kManualCurveSamplesMax = 8;
static constexpr uint8_t kVelocityProfileCount = 8;

enum class CurveMode : uint8_t {
  Parametric = 0,
  Manual = 1
};

// Defaults are board B's calibration on 2026-12-15, the best tuned so far.
struct Config {
  VelocityEngineConfig engine;
  uint16_t low_travel16 = 7864;
  uint16_t high_travel16 = 45875;
  uint16_t release_travel16 = 3277;
  uint32_t hard_speed_um_s = 1288889;
  uint32_t soft_speed_um_s = 58000;
  uint8_t curve = 2;
  CurveMode curve_mode = CurveMode::Manual;
  HallPressureMode pressure_mode = HallPressureMode::Damper;
  uint16_t pressure_start_travel16 = 57343;
  // The pressure curve is not here: each engine keeps its own (pressureCurve()).
  uint16_t pressure_full_end16 = 59801;
  uint16_t pressure_damper_end16 = 65535; // Fraction of per-key raw firm movement.
  uint8_t min_velocity = 1;
  uint8_t max_velocity = 127;
};

struct Snapshot {
  bool calibrated = false;
  uint32_t processed_frames = 0;
  uint32_t skipped_frames = 0;
  uint32_t trigger_count = 0;
  int16_t last_key = -1;
  uint8_t last_velocity = 0;
  uint16_t last_travel16 = 0;
  uint16_t last_pressure16 = 0;
  uint32_t last_cross_us = 0;
  uint32_t last_low_t_us = 0;
  uint32_t last_high_t_us = 0;
  uint32_t last_frame_id = 0;
  uint8_t last_flags = 0;
  uint32_t pressure_events = 0;
  HallVelocityDiagnostics diagnostics = {};
};

struct ManualCurveSnapshot {
  CurveMode mode = CurveMode::Parametric;
  bool valid = false;
  bool calibrating = false;
  bool saved = false;
  bool profile_exists = false;
  uint8_t active_profile = 0;
  uint8_t point_count = kManualCurvePointMin;
  uint8_t samples_per_point = 3;
  uint8_t active_point = 0;
  uint8_t active_samples = 0;
  uint8_t target_velocity = 0;
  uint8_t presses_left = 0;
  uint32_t last_sample_speed_um_s = 0;
  uint32_t last_average_speed_um_s = 0;
  uint32_t point_speed_um_s[kManualCurvePointMax] = {};
  const char* status = "idle";
};

void begin();
void service();
// Core-0 observer sees already-drained events; never consumes scanner queues.
void setEventObserver(void (*observer)(const HallVelocityEvent&));
void reset();
void configure(const Config& config);
Config config();
// Give an engine a fresh board's settings: its thresholds, pressure range and
// pressure curve (and for Threshold Strike its velocity curves). The other
// engine's settings, and the engine that plays, are kept.
void restoreDefaults(VelocityEngine kind);
// The config for playing with an engine: each engine keeps its own thresholds
// and pressure range (and its pressure curve, outside the config), so switching
// away and back returns them. Everything else (velocity curves, velocity range,
// fixed velocity) is shared.
Config configForEngine(VelocityEngine kind);
// Which engine plays. Each sound names one; the player may instead choose one
// engine for every sound (kEachSound plays each sound's own). A profile only
// keeps each engine's settings, so loading one never changes which plays.
constexpr uint8_t kEachSound = 0xff;
struct EngineChoice { uint8_t player = kEachSound; VelocityEngine sound = VelocityEngine::Threshold; };
inline EngineChoice& engineChoice() { static EngineChoice choice; return choice; }
inline VelocityEngine playingFor(VelocityEngine sound) {
  const uint8_t player = engineChoice().player;
  return offeredVelocityEngine(player == kEachSound ? sound : static_cast<VelocityEngine>(player));
}
// The sound's engine, as it loads or is edited; it plays unless the player chose one.
inline void useSoundEngine(VelocityEngine kind) {
  engineChoice().sound = offeredVelocityEngine(kind);
  configure(configForEngine(playingFor(kind)));
}
// The player's choice: kEachSound, or an engine every sound plays.
inline void choosePlayerEngine(uint8_t player) {
  engineChoice().player = player;
  configure(configForEngine(playingFor(engineChoice().sound)));
}
// The config a sound saves: its own engine, whatever plays (it recalls only that).
inline Config soundConfig() { return configForEngine(engineChoice().sound); }
Snapshot snapshot();
ManualCurveSnapshot manualCurve();
void setCurveMode(CurveMode mode);
void setManualPointCount(uint8_t point_count);
void setManualSamplesPerPoint(uint8_t samples_per_point);
void setManualPointSpeed(uint8_t index, uint32_t speed_um_s);
bool setManualCurve(uint8_t count, const uint32_t* points);
// The 4-8 points and bends a curve was drawn from. The board plays the curve;
// it keeps these only so Sync can show and edit them again. Bends are -100..100,
// each shaping the stretch that ends at its point (the first point's is unused).
static constexpr uint8_t kResponseHandleMax = 8;
struct ResponseHandles {
  uint8_t count = 0;
  uint32_t speed_um_s[kResponseHandleMax] = {};
  uint8_t velocity[kResponseHandleMax] = {};
  int8_t bend[kResponseHandleMax] = {};
};
bool validResponseHandles(const ResponseHandles& handles);
const HallResponseCurve& responseCurve(bool note_off);
const ResponseHandles& responseHandles(bool note_off);
// Sets a curve of up to 8 points directly; they become its handles.
bool setResponseCurve(bool note_off, const HallResponseCurve& curve);
// A curve too long for one command: begin with its point count, add points over
// several commands (and optionally its handles), then commit. Nothing plays the
// staged curve until a complete, valid commit; a new begin discards it.
bool beginResponseCurve(bool note_off, uint8_t count);
bool addResponsePoint(bool note_off, uint32_t speed_um_s, uint8_t velocity);
bool stageResponseHandles(bool note_off, const ResponseHandles& handles);
bool commitResponseCurve(bool note_off);
// The pressure curve of the engine in use, and the 2-8 points and bends Sync
// drew it from. Each engine keeps its own, with its thresholds and pressure
// range. As with the velocity curves, the board plays the curve and keeps the
// handles only so Sync can show and edit them again; bends are -100..100, each
// shaping the stretch that ends at its point (the first point's is unused).
static constexpr uint8_t kPressureHandleMax = 8;
struct PressureHandles {
  uint8_t count = 0;
  uint16_t input[kPressureHandleMax] = {};
  uint16_t output[kPressureHandleMax] = {};
  int8_t bend[kPressureHandleMax] = {};
};
bool validPressureHandles(const PressureHandles& handles);
const HallPressureCurve& pressureCurve();
const PressureHandles& pressureHandles();
// Sets a curve of up to 8 points directly; they become its handles.
bool setPressureCurve(const HallPressureCurve& curve);
// A curve too long for one command, as for the velocity curves: begin with its
// point count, add points over several commands (and its handles), then commit.
bool beginPressureCurve(uint8_t count);
bool addPressurePoint(uint16_t input, uint16_t output);
bool stagePressureHandles(const PressureHandles& handles);
bool commitPressureCurve();
void startManualCalibration();
void cancelManualCalibration();
void setActiveProfile(uint8_t profile);
uint8_t activeProfile();
bool profileExists(uint8_t profile);
bool saveProfile(uint8_t profile);
bool loadProfile(uint8_t profile);
bool eraseProfile(uint8_t profile);
bool saveManualCurve();
bool loadManualCurve();
bool eraseManualCurve();
void printStatus(Stream& out);

}  // namespace ThresholdStrike
