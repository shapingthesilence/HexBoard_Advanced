#include "pressure_mapping.h"
#include "hall_scanner.h"

#include <Arduino.h>
#include <atomic>
#include <new>
#include <hardware/adc.h>
#include <hardware/sync.h>
#include <hardware/resets.h>
#include <hardware/gpio.h>
#include <hardware/timer.h>
#include <pico/platform.h>
#include "../calibration/linearization_lut.h"
#include "../config/hardware.h"
#include "key_map.h"
#include "latest_snapshot.h"

namespace {

using namespace HexBoardHardware;
using namespace HexBoardKeyMap;

static constexpr uint16_t kUnsetSlackUs = 0xFFFFu;
static constexpr uint16_t kInvalidKeyId = 0xFFFFu;
static constexpr uint16_t kMovingRawDelta = 4;
static constexpr uint16_t kMinRuntimeSettleUs = 5;
static constexpr uint16_t kMaxRuntimeSettleUs = 1000;
static constexpr uint8_t kFrameQueueCapacity = 8;
static constexpr uint16_t kAdcDeltaLutSize = 4096;
static constexpr uint8_t kVelocityEventCapacity = 160;
static constexpr uint8_t kVelocityFlagOneSegment = 0x01;
static constexpr uint8_t kVelocityFlagFastClamp = 0x02;
static constexpr uint8_t kVelocityFlagSlowClamp = 0x04;
static constexpr uint8_t kVelocityCurveMax = 8;
static constexpr uint32_t kPressureMinIntervalUs = 8000;
// While a hold's landing window is open only deeper values are sent, and they
// may follow each other every third frame: a strike that lands in two stages
// reaches the sound as it happens.
static constexpr uint32_t kPressureLandingIntervalUs = 2600;
static constexpr uint16_t kPressureTraceCapacity = 256;  // About 230 ms of frames.

std::atomic<uint16_t> g_runtime_settle_us{kHallSettleUs};
std::atomic<uint32_t> g_timing_epoch{0};
std::atomic<bool> g_adc_reset_requested{false}, g_adc_stopped{false};
std::atomic<uint32_t> g_adc_resets{0}, g_adc_reset_us{0};
std::atomic<uint32_t> g_adc_auto_resets{0}, g_adc_last_fault{0};

struct KeyProcessState {
  // ADC data and validity share a word: one load/store per diagnostic sample.
  uint32_t sample = 0;
};

enum class VelocityKeyState : uint8_t {
  AwaitRelease,
  Idle,
  Armed,
  Down
};

struct VelocityKeyProcessState {
  VelocityEngineState alternate;
  VelocityKeyState state = VelocityKeyState::Idle;
  uint8_t landing_frames = 0;  // Left of this hold's landing window.
  uint16_t previous_travel16 = 0;
  uint32_t previous_t_us = 0;
  uint32_t low_t_us = 0;
  uint16_t last_pressure16 = 0;
  uint32_t last_pressure_t_us = 0;
  uint32_t smoothed_q16 = 0;  // Sensor-smoothed linear pressure.
  uint16_t pressure_input16 = 0;  // Latest unsmoothed linear pressure.
  uint16_t last_linear16 = 0;  // Smoothed linear pressure behind last_pressure16.
  bool have_previous = false;
  bool pressure_sent = false;
  bool pressure_smoothing = false;  // smoothed_q16 follows this hold.
  bool releasing = false;
  uint32_t release_start_us = 0;
};

LatestSnapshot<HallVelocityConfig> g_config_mailbox;
LatestSnapshot<HallVelocityCalibration> g_calibration_mailbox;
std::atomic<bool> g_velocity_reset_requested{false};
// Smoothing is not part of the velocity config: it latches without a restart,
// so the player can tune it while holding a key.
std::atomic<uint32_t> g_pressure_alpha_request{kHallPressureSmoothingAlphaQ16};
std::atomic<uint16_t> g_pressure_threshold_request{kHallPressureThreshold16};
uint32_t g_pressure_alpha_q16 = kHallPressureSmoothingAlphaQ16;  // Core 1 only, latched per frame.
uint16_t g_pressure_threshold16 = kHallPressureThreshold16;
std::atomic<uint8_t> g_pressure_landing_request{kHallPressureLandingFrames};
uint8_t g_pressure_landing_frames = kHallPressureLandingFrames;
std::atomic<int16_t> g_pressure_watch{-1};
// Claimed by core 0 when a tool first watches a key, and kept until reboot:
// core 1 may still be writing the record it started.
HallPressureTrace* g_pressure_traces = nullptr;
uint16_t g_pressure_trace_head = 0, g_pressure_trace_tail = 0;
std::atomic<uint16_t> g_pressure_trace_count{0};
std::atomic<uint32_t> g_pressure_trace_dropped{0};

HallVelocityConfig g_velocity_config;
HallVelocityCalibration g_velocity_calibration;
uint16_t g_adc_delta_to_travel16[kAdcDeltaLutSize] = {};
bool g_velocity_lut_ready = false;
VelocityKeyProcessState g_velocity_keys[kMainKeyCount];
HallVelocityEvent g_velocity_events[kVelocityEventCapacity];
uint8_t g_velocity_event_head = 0;
uint8_t g_velocity_event_tail = 0;
std::atomic<uint8_t> g_velocity_event_count{0};
std::atomic<uint8_t> g_velocity_event_max_depth{0};
std::atomic<uint32_t> g_velocity_processed_frames{0};
std::atomic<uint32_t> g_velocity_skipped_frames{0};
std::atomic<uint32_t> g_velocity_trigger_count{0};
std::atomic<uint32_t> g_velocity_pressure_count{0};
std::atomic<uint32_t> g_velocity_dropped_events{0};
std::atomic<bool> g_velocity_calibrated{false};
// A generation change is an out-of-band all-notes-off notification: it cannot
// be lost when the event ring is full. Only core 1 advances the generation.
std::atomic<uint32_t> g_velocity_generation{0};
uint32_t g_velocity_consumer_generation = 0;
bool g_velocity_recovery_pending = false;  // Core 1 only.

uint16_t __not_in_flash_func(clampU16)(uint32_t value) {
  return value > 0xFFFFu ? 0xFFFFu : static_cast<uint16_t>(value);
}

void __not_in_flash_func(updateMax)(uint16_t& target, uint32_t value) {
  const uint16_t clamped = clampU16(value);
  if (clamped > target) {
    target = clamped;
  }
}

void __not_in_flash_func(copyScanFrame)(HallScanFrame& target, const HallScanFrame& source) {
  target.frame_id = source.frame_id;
  target.t_us = source.t_us;
  target.scan_us = source.scan_us;
  target.frame_period_us = source.frame_period_us;
  target.frame_period_min_us = source.frame_period_min_us;
  target.frame_period_max_us = source.frame_period_max_us;
  target.frame_period_jitter_us = source.frame_period_jitter_us;
  target.frame_period_samples = source.frame_period_samples;
  target.timing_epoch = source.timing_epoch;
  target.window_frames = source.window_frames;
  target.window_settle_overruns = source.window_settle_overruns;
  target.window_invalid_frames = source.window_invalid_frames;
  target.window_scan_max_us = source.window_scan_max_us;
  target.window_process_step_max_us = source.window_process_step_max_us;
  target.window_adc_step_max_us = source.window_adc_step_max_us;
  target.window_settle_slack_min_us = source.window_settle_slack_min_us;
  target.process_us = source.process_us;
  target.valid_count = source.valid_count;
  target.processed_count = source.processed_count;
  target.moving_count = source.moving_count;
  target.min_raw = source.min_raw;
  target.max_raw = source.max_raw;
  target.max_process_step_us = source.max_process_step_us;
  target.max_adc_step_us = source.max_adc_step_us;
  target.min_settle_slack_us = source.min_settle_slack_us;
  target.settle_overruns = source.settle_overruns;
  volatile uint32_t* const target_steps = target.step_t_us;
  const volatile uint32_t* const source_steps = source.step_t_us;
  for (uint8_t step = 0; step < kHallColumnSteps; ++step) {
    target_steps[step] = source_steps[step];
  }
  volatile uint16_t* const target_raw = target.raw;
  const volatile uint16_t* const source_raw = source.raw;
  for (uint16_t key = 0; key < kMainKeyCount; ++key) {
    target_raw[key] = source_raw[key];
  }
}

void __not_in_flash_func(resetKeyProcessState)(KeyProcessState& state) {
  state.sample = 0;
}

void __not_in_flash_func(clearStepSampleTimes)(uint32_t samples[kHallColumnSteps]) {
  volatile uint32_t* const target = samples;
  for (uint8_t step = 0; step < kHallColumnSteps; ++step) {
    target[step] = 0;
  }
}

void __not_in_flash_func(resetVelocityKeyState)(VelocityKeyProcessState& key) {
  key.alternate.reset();
  key.state = VelocityKeyState::AwaitRelease;
  key.previous_travel16 = 0;
  key.previous_t_us = 0;
  key.low_t_us = 0;
  key.last_pressure16 = 0;
  key.last_pressure_t_us = 0;
  key.smoothed_q16 = 0;
  key.pressure_input16 = 0;
  key.last_linear16 = 0;
  key.have_previous = false;
  key.pressure_sent = false;
  key.pressure_smoothing = false;
  key.releasing = false;
  key.release_start_us = 0;
}

void __not_in_flash_func(copyVelocityConfig)(HallVelocityConfig& target, const HallVelocityConfig& source) {
  target.engine = source.engine;
  // Only the points in use: the lookup never reads past a curve's count.
  target.note_on.count = source.note_on.count;
  target.note_off.count = source.note_off.count;
  for (uint8_t i = 0; i < source.note_on.count; ++i) {
    target.note_on.speed_um_s[i] = source.note_on.speed_um_s[i];
    target.note_on.velocity[i] = source.note_on.velocity[i];
  }
  for (uint8_t i = 0; i < source.note_off.count; ++i) {
    target.note_off.speed_um_s[i] = source.note_off.speed_um_s[i];
    target.note_off.velocity[i] = source.note_off.velocity[i];
  }
  target.low_travel16 = source.low_travel16;
  target.high_travel16 = source.high_travel16;
  target.release_travel16 = source.release_travel16;
  target.attack_speed_numerator = source.attack_speed_numerator;
  target.release_speed_numerator = source.release_speed_numerator;
  target.hard_speed_um_s = source.hard_speed_um_s;
  target.soft_speed_um_s = source.soft_speed_um_s;
  target.curve = source.curve;
  target.curve_mode = source.curve_mode;
  target.min_velocity = source.min_velocity;
  target.max_velocity = source.max_velocity;
  target.pressure_mode = source.pressure_mode;
  target.damper_start_travel16 = source.damper_start_travel16;
  target.pressure_curve.count = source.pressure_curve.count;
  for (uint8_t i = 0; i < source.pressure_curve.count; ++i) {
    target.pressure_curve.input[i] = source.pressure_curve.input[i];
    target.pressure_curve.output[i] = source.pressure_curve.output[i];
  }
  target.pressure_full_end16 = source.pressure_full_end16;
  target.pressure_damper_end16 = source.pressure_damper_end16;
  target.damper_start_adc = source.damper_start_adc;
  target.manual_point_count = source.manual_point_count;
  volatile uint32_t* const target_points = target.manual_speed_um_s;
  const volatile uint32_t* const source_points = source.manual_speed_um_s;
  for (uint8_t i = 0; i < kHallVelocityManualPointMax; ++i) {
    target_points[i] = source_points[i];
  }
}

void __not_in_flash_func(copyVelocityCalibration)(HallVelocityCalibration& target,
                                                  const HallVelocityCalibration& source) {
  target.calibrated = source.calibrated;
  target.valid_keys = source.valid_keys;
  for (uint16_t key = 0; key < kMainKeyCount; ++key) {
    target.keys[key].baseline = source.keys[key].baseline;
    target.keys[key].firm_raw_delta = source.keys[key].firm_raw_delta;
    target.keys[key].firm_travel16 = source.keys[key].firm_travel16;
    target.keys[key].polarity = source.keys[key].polarity;
    target.keys[key].valid = source.keys[key].valid;
  }
}

uint adcInputForGpio(uint8_t gpio) {
  return static_cast<uint>(gpio - __FIRSTANALOGGPIO);
}

uint16_t boundedSettleUs(uint16_t us) {
  if (us < kMinRuntimeSettleUs) {
    return kMinRuntimeSettleUs;
  }
  if (us > kMaxRuntimeSettleUs) {
    return kMaxRuntimeSettleUs;
  }
  return us;
}

void __not_in_flash_func(prepareFrameBase)(HallScanFrame& frame) {
  frame.frame_id = 0;
  frame.t_us = 0;
  frame.scan_us = 0;
  frame.frame_period_us = 0;
  frame.frame_period_min_us = 0;
  frame.frame_period_max_us = 0;
  frame.frame_period_jitter_us = 0;
  frame.frame_period_samples = 0;
  frame.process_us = 0;
  frame.valid_count = 0;
  frame.processed_count = 0;
  frame.moving_count = 0;
  frame.min_raw = 0xFFFFu;
  frame.max_raw = 0;
  frame.max_process_step_us = 0;
  frame.max_adc_step_us = 0;
  frame.min_settle_slack_us = kUnsetSlackUs;
  frame.settle_overruns = 0;
  // Every step timestamp is overwritten during acquisition before publication.
  // Avoid clearing an array here only to fill it again across the frame.
}

void sanitizeVelocityConfig(HallVelocityConfig& config) {
  if (!validVelocityEngine(config.engine)) config.engine = {};
  if (!hallPressureCurveValid(config.pressure_curve)) config.pressure_curve.count = 0;
  for (uint8_t off=0; off<2; ++off) {
    HallResponseCurve* curve = off ? &config.note_off : &config.note_on;
    if (!hallResponseCurveValid(*curve)) curve->count = 0;
  }
  if (config.low_travel16 == 65535) config.low_travel16 = 65534;
  if (config.high_travel16 <= config.low_travel16) config.high_travel16 = config.low_travel16 + 1u;
  if (config.release_travel16 > config.low_travel16) {
    config.release_travel16 = config.low_travel16;
  }
  if (config.soft_speed_um_s < kHallCurveMinSpeed) config.soft_speed_um_s = kHallCurveMinSpeed;
  if (config.soft_speed_um_s >= kHallCurveMaxSpeed) config.soft_speed_um_s = kHallCurveMaxSpeed-1;
  if (config.hard_speed_um_s <= config.soft_speed_um_s) config.hard_speed_um_s = config.soft_speed_um_s+1;
  if (config.hard_speed_um_s > kHallCurveMaxSpeed) config.hard_speed_um_s = kHallCurveMaxSpeed;
  if (config.curve > kVelocityCurveMax) {
    config.curve = kVelocityCurveMax;
  }
  if (config.curve_mode != HallVelocityCurveMode::Parametric &&
      config.curve_mode != HallVelocityCurveMode::Manual) {
    config.curve_mode = HallVelocityCurveMode::Parametric;
  }
  if (config.pressure_mode != HallPressureMode::Off &&
      config.pressure_mode != HallPressureMode::FullRange &&
      config.pressure_mode != HallPressureMode::Damper) {
    config.pressure_mode = HallPressureMode::Off;
  }
  if (config.damper_start_travel16 >= 65535u) {
    config.damper_start_travel16 = kHallDefaultDamperStartTravel16;
  }
  if (!config.pressure_full_end16) config.pressure_full_end16 = 65535;
  if (!config.pressure_damper_end16) config.pressure_damper_end16 = 65535;
  if (config.manual_point_count > kHallVelocityManualPointMax) {
    config.manual_point_count = kHallVelocityManualPointMax;
  }
  if (config.curve_mode == HallVelocityCurveMode::Manual) {
    if (config.manual_point_count < 2u) {
      config.curve_mode = HallVelocityCurveMode::Parametric;
    } else {
      for (uint8_t i = 0; i < config.manual_point_count; ++i) {
        if (config.manual_speed_um_s[i] < kHallCurveMinSpeed || config.manual_speed_um_s[i] > kHallCurveMaxSpeed ||
            (i && config.manual_speed_um_s[i] < config.manual_speed_um_s[i - 1u] + kHallCurveSpeedGap)) {
          config.curve_mode = HallVelocityCurveMode::Parametric;
          break;
        }
      }
    }
  }
  if (config.min_velocity < 1u) {
    config.min_velocity = 1u;
  }
  if (config.max_velocity < config.min_velocity) {
    config.max_velocity = config.min_velocity;
  }
}

void buildVelocityTravelLut() {
  if (g_velocity_lut_ready) {
    return;
  }
  for (uint16_t delta = 0; delta < kAdcDeltaLutSize; ++delta) {
    g_adc_delta_to_travel16[delta] = HallLinearization::adcDeltaToTravel16(delta);
  }
  g_velocity_lut_ready = true;
}

void __not_in_flash_func(resetVelocityKeyStates)() {
  for (uint16_t key = 0; key < kMainKeyCount; ++key) {
    resetVelocityKeyState(g_velocity_keys[key]);
  }
}

void __not_in_flash_func(resetVelocityDiagnostics)() {
  g_velocity_processed_frames.store(0, std::memory_order_relaxed);
  g_velocity_skipped_frames.store(0, std::memory_order_relaxed);
  g_velocity_trigger_count.store(0, std::memory_order_relaxed);
  g_velocity_pressure_count.store(0, std::memory_order_relaxed);
  g_velocity_dropped_events.store(0, std::memory_order_relaxed);
  g_velocity_event_max_depth.store(g_velocity_event_count.load(std::memory_order_acquire), std::memory_order_relaxed);
}

void __not_in_flash_func(recoverVelocityStream)() {
  resetVelocityKeyStates();
  g_velocity_recovery_pending = false;
  g_velocity_generation.fetch_add(1u, std::memory_order_release);
}

void __not_in_flash_func(updateVelocityEventMaxDepth)(uint8_t depth) {
  uint8_t current = g_velocity_event_max_depth.load(std::memory_order_relaxed);
  while (depth > current &&
         !g_velocity_event_max_depth.compare_exchange_weak(current, depth, std::memory_order_relaxed)) {
  }
}

void __not_in_flash_func(pushVelocityEvent)(HallVelocityEventType type,
                                            uint32_t frame_id,
                                            uint16_t key_id,
                                            uint8_t velocity,
                                            uint16_t travel16,
                                            uint32_t cross_us,
                                            uint32_t low_t_us,
                                            uint32_t high_t_us,
                                            uint8_t flags, uint8_t engine = 0, uint32_t measurement = 0, uint32_t duration = 0) {
  const uint8_t count = g_velocity_event_count.load(std::memory_order_acquire);
  if (g_velocity_recovery_pending || count >= kVelocityEventCapacity) {
    g_velocity_dropped_events.fetch_add(1u, std::memory_order_relaxed);
    // Pressure is replaceable. A lost transition requires explicit recovery.
    if (type != HallVelocityEventType::Pressure) {
      g_velocity_recovery_pending = true;
    }
    return;
  }

  HallVelocityEvent& event = g_velocity_events[g_velocity_event_head];
  event.engine = engine;
  event.measurement = measurement;
  event.duration_us = duration;
  event.type = type;
  event.generation = g_velocity_generation.load(std::memory_order_relaxed);
  event.frame_id = frame_id;
  event.key_id = key_id;
  event.velocity = velocity;
  event.travel16 = travel16;
  event.cross_us = cross_us;
  event.low_t_us = low_t_us;
  event.high_t_us = high_t_us;
  event.flags = flags;

  g_velocity_event_head = static_cast<uint8_t>((g_velocity_event_head + 1u) % kVelocityEventCapacity);
  const uint8_t depth = static_cast<uint8_t>(g_velocity_event_count.fetch_add(1u, std::memory_order_release) + 1u);
  updateVelocityEventMaxDepth(depth);
}

// Crossing distances are 16-bit. For ordinary scan intervals the rounded
// numerator fits in 32 bits, so use the RP2350 divider without a 64-bit divide.
// Long gaps retain the original wide calculation and identical rounding.
inline __attribute__((always_inline)) uint32_t __not_in_flash_func(crossingOffsetUs)(
    uint32_t dt_us, uint16_t distance, uint16_t span) {
  if (dt_us <= 65535u) {
    return (dt_us * distance + span / 2u) / span;
  }
  return static_cast<uint32_t>((static_cast<uint64_t>(dt_us) * distance + span / 2u) / span);
}

bool __not_in_flash_func(interpolateRising)(uint16_t previous_travel16,
                                            uint16_t current_travel16,
                                            uint32_t previous_t_us,
                                            uint32_t current_t_us,
                                            uint16_t threshold,
                                            uint32_t& out_t_us) {
  if (static_cast<int32_t>(current_t_us - previous_t_us) <= 0 ||
      current_travel16 <= previous_travel16 ||
      previous_travel16 >= threshold ||
      current_travel16 < threshold) {
    return false;
  }

  const uint32_t travel_delta = static_cast<uint32_t>(current_travel16 - previous_travel16);
  const uint32_t threshold_delta = static_cast<uint32_t>(threshold - previous_travel16);
  const uint32_t dt_us = current_t_us - previous_t_us;
  out_t_us = previous_t_us + crossingOffsetUs(dt_us, threshold_delta, travel_delta);
  return true;
}

bool __not_in_flash_func(interpolateFalling)(uint16_t previous, uint16_t current,
    uint32_t previous_us, uint32_t current_us, uint16_t threshold, uint32_t& out) {
  if (static_cast<int32_t>(current_us-previous_us) <= 0 || previous <= current ||
      previous < threshold || current >= threshold) return false;
  const uint32_t span = previous-current;
  out = previous_us + crossingOffsetUs(current_us-previous_us, previous-threshold, span);
  return true;
}

uint16_t __not_in_flash_func(applyVelocityCurve)(uint16_t x_q16, uint8_t curve) {
  if (curve == 0u) {
    return x_q16;
  }
  if (curve > kVelocityCurveMax) {
    curve = kVelocityCurveMax;
  }

  const uint32_t squared = ((static_cast<uint32_t>(x_q16) * x_q16) + 32767u) / 65535u;
  return static_cast<uint16_t>(
    (((static_cast<uint32_t>(kVelocityCurveMax - curve) * x_q16) +
      (static_cast<uint32_t>(curve) * squared) +
      (kVelocityCurveMax / 2u)) /
     kVelocityCurveMax)
  );
}

uint8_t __not_in_flash_func(manualPointVelocity)(uint8_t index,
                                                 uint8_t point_count,
                                                 uint8_t min_velocity,
                                                 uint8_t max_velocity) {
  if (point_count <= 1u) {
    return min_velocity;
  }

  const uint32_t velocity_range = static_cast<uint32_t>(max_velocity - min_velocity);
  return static_cast<uint8_t>(
    min_velocity +
    ((static_cast<uint32_t>(index) * velocity_range + ((point_count - 1u) / 2u)) /
     (point_count - 1u))
  );
}

uint8_t __not_in_flash_func(mapManualVelocity)(uint32_t speed, uint8_t minimum, uint8_t maximum) {
  const uint8_t count = g_velocity_config.manual_point_count;
  if (count < 2 || speed <= g_velocity_config.manual_speed_um_s[0]) return minimum;
  for (uint8_t i=1; i<count; ++i) {
    const uint32_t lo = g_velocity_config.manual_speed_um_s[i-1];
    const uint32_t hi = g_velocity_config.manual_speed_um_s[i];
    if (speed <= hi) {
      const uint8_t a = manualPointVelocity(i-1, count, minimum, maximum);
      const uint8_t b = manualPointVelocity(i, count, minimum, maximum);
      return a + ((speed-lo)*(b-a)+(hi-lo)/2)/(hi-lo);
    }
  }
  return maximum;
}

uint8_t __not_in_flash_func(mapResponseCurve)(const HallResponseCurve& curve, uint32_t speed) {
  if (curve.count < 2 || curve.count > kHallResponseCurvePointMax) return 0;
  if (speed <= curve.speed_um_s[0]) return curve.velocity[0];
  for (uint8_t i=1; i<curve.count; ++i) {
    if (speed <= curve.speed_um_s[i]) {
      const uint32_t span = curve.speed_um_s[i] - curve.speed_um_s[i-1];
      return curve.velocity[i-1] + ((speed-curve.speed_um_s[i-1]) *
          (curve.velocity[i]-curve.velocity[i-1]) + span/2) / span;
    }
  }
  return curve.velocity[curve.count-1];
}

uint8_t __not_in_flash_func(mapVelocity)(uint32_t speed, uint8_t& flags) {
  if (g_velocity_config.note_on.count) return mapResponseCurve(g_velocity_config.note_on, speed);
  const uint32_t soft = g_velocity_config.soft_speed_um_s;
  const uint32_t hard = g_velocity_config.hard_speed_um_s;
  const uint8_t minimum = g_velocity_config.min_velocity;
  const uint8_t maximum = g_velocity_config.max_velocity;
  if (speed >= hard) { flags |= kVelocityFlagFastClamp; return maximum; }
  if (speed <= soft) { flags |= kVelocityFlagSlowClamp; return minimum; }
  if (g_velocity_config.curve_mode == HallVelocityCurveMode::Manual)
    return mapManualVelocity(speed, minimum, maximum);
  const uint32_t span = hard-soft;
  const uint16_t normalized = ((static_cast<uint64_t>(speed-soft)*65535u)+span/2u)/span;
  const uint16_t shaped = applyVelocityCurve(normalized, g_velocity_config.curve);
  return minimum + ((static_cast<uint32_t>(shaped)*(maximum-minimum)+32767u)/65535u);
}

// These small per-key helpers stay in the caller's RAM code. Besides call cost,
// inlining lets the travel value stay in a register rather than an out-parameter
// stack slot on every sample. LUT, polarity and threshold semantics are intact.
inline __attribute__((always_inline)) bool __not_in_flash_func(travel16FromRaw)(uint16_t key_id, uint16_t raw, uint16_t& travel16) {
  travel16 = 0;
  if (!g_velocity_calibration.calibrated || key_id >= kMainKeyCount) {
    return false;
  }

  const HallVelocityCalibrationKey& c = g_velocity_calibration.keys[key_id];
  if (!c.valid) {
    return false;
  }

  int32_t raw_delta = static_cast<int32_t>(raw) - static_cast<int32_t>(c.baseline);
  if (c.polarity < 0) {
    raw_delta = -raw_delta;
  }
  if (raw_delta <= 0) {
    return true;
  }

  const uint16_t clamped_delta = raw_delta >= static_cast<int32_t>(kAdcDeltaLutSize)
                                   ? static_cast<uint16_t>(kAdcDeltaLutSize - 1u)
                                   : static_cast<uint16_t>(raw_delta);
  travel16 = g_adc_delta_to_travel16[clamped_delta];
  return true;
}

inline __attribute__((always_inline)) void __not_in_flash_func(updateVelocityPrevious)(VelocityKeyProcessState& key,
                                                 uint16_t travel16,
                                                 uint32_t t_us) {
  key.previous_travel16 = travel16;
  key.previous_t_us = t_us;
  key.have_previous = true;
}

void __not_in_flash_func(publishVelocity)(uint16_t key_id,
                                          uint16_t travel16,
                                          uint32_t low_t_us,
                                          uint32_t high_t_us,
                                          bool one_segment,
                                          uint32_t frame_id) {
  uint8_t flags = one_segment ? kVelocityFlagOneSegment : 0;
  const uint32_t cross_us = high_t_us - low_t_us;
  const uint32_t speed = hallAverageSpeed(g_velocity_config.attack_speed_numerator, cross_us);
  const uint8_t velocity = mapVelocity(speed, flags);

  g_velocity_trigger_count.fetch_add(1u, std::memory_order_relaxed);
  pushVelocityEvent(HallVelocityEventType::NoteOn,
                    frame_id,
                    key_id,
                    velocity,
                    travel16,
                    cross_us,
                    low_t_us,
                    high_t_us,
                    flags, 0, speed, cross_us);
}

// Linear pressure before the response curve: the domain the sensor filter
// works in, so its strength does not depend on the chosen curve.
uint16_t __not_in_flash_func(linearPressure16)(uint16_t key_id, uint16_t raw, uint16_t travel16) {
  if (g_velocity_config.pressure_mode == HallPressureMode::Damper) {
    const auto& c = g_velocity_calibration.keys[key_id];
    return hallDamperRawPressure16(raw, c.baseline, c.polarity,
        g_velocity_config.damper_start_adc, hallDamperEndAdc(c.firm_raw_delta, g_velocity_config.pressure_damper_end16));
  }
  return hallPressure16(travel16, g_velocity_config.pressure_mode, g_velocity_config.damper_start_travel16,
                        hallFullTravelEnd(g_velocity_calibration.keys[key_id].firm_travel16, g_velocity_config.pressure_full_end16), g_velocity_config.pressure_damper_end16);
}

uint16_t __not_in_flash_func(pressure16FromTravel)(uint16_t key_id, uint16_t raw, uint16_t travel16) {
  return hallPressureCurve16(linearPressure16(key_id, raw, travel16), g_velocity_config.pressure_curve);
}

uint16_t __not_in_flash_func(absDiffU16)(uint16_t a, uint16_t b) {
  return a >= b ? static_cast<uint16_t>(a - b) : static_cast<uint16_t>(b - a);
}

void __not_in_flash_func(publishPressure)(uint16_t key_id,
                                          uint16_t pressure16,
                                          uint32_t frame_id) {
  g_velocity_pressure_count.fetch_add(1u, std::memory_order_relaxed);
  pushVelocityEvent(HallVelocityEventType::Pressure, frame_id, key_id, 0, pressure16, 0, 0, 0, 0);
}

void __not_in_flash_func(clearPressureState)(VelocityKeyProcessState& key) {
  key.last_pressure16 = 0;
  key.last_pressure_t_us = 0;
  key.pressure_sent = false;
  key.pressure_smoothing = false;
  key.landing_frames = 0;
  key.smoothed_q16 = 0;
  key.pressure_input16 = 0;
  key.last_linear16 = 0;
}

void __not_in_flash_func(maybePublishPressure)(uint16_t key_id,
                                               VelocityKeyProcessState& key,
                                               uint16_t raw, uint16_t travel16,
                                               uint32_t sample_t_us,
                                               uint32_t frame_id) {
  if (g_velocity_config.pressure_mode == HallPressureMode::Off) {
    if (key.pressure_sent && key.last_pressure16 != 0u) {
      publishPressure(key_id, 0, frame_id);
    }
    clearPressureState(key);
    return;
  }

  // A hold starts from its first sample rather than ramping up from zero.
  // During its landing window the value is the deepest point reached, with no
  // filter delay: a strike lands in the damper within a few frames and may
  // bounce, and the filter would spread that over the note's first 50 ms.
  // After the window the sensor filter takes over from there, every frame.
  const uint16_t input16 = linearPressure16(key_id, raw, travel16);
  key.pressure_input16 = input16;
  if (!key.pressure_smoothing) {
    key.pressure_smoothing = true;
    key.smoothed_q16 = static_cast<uint32_t>(input16) << 16;
    key.landing_frames = g_pressure_landing_frames;
    if (key.landing_frames) return;  // The next frame says whether it is still climbing.
  } else if (key.landing_frames) {
    --key.landing_frames;
    const uint16_t deepest16 = static_cast<uint16_t>(key.smoothed_q16 >> 16);
    if (input16 > deepest16) key.smoothed_q16 = static_cast<uint32_t>(input16) << 16;
    // The first value sent is the landing itself, not the first touch of it:
    // a value sent on the way down would hold the 8 ms gate shut.
    if (!key.pressure_sent && key.landing_frames &&
        input16 > deepest16 && input16 - deepest16 > kHallPressureLandingRise16) return;
  } else {
    key.smoothed_q16 = hallPressureSmooth(key.smoothed_q16, input16, g_pressure_alpha_q16);
  }

  // Once a pressure value was sent, no update can pass the rate gate yet.
  if (key.pressure_sent &&
      (sample_t_us - key.last_pressure_t_us) < (key.landing_frames ? kPressureLandingIntervalUs : kPressureMinIntervalUs)) {
    return;
  }

  // The change threshold is linear too: it hides the same sensor noise
  // whatever the curve's slope where the key rests.
  const uint16_t linear16 = hallPressureSmoothed16(key.smoothed_q16);
  if (key.pressure_sent) {
    const uint16_t change = absDiffU16(linear16, key.last_linear16);
    if (change == 0u || change < g_pressure_threshold16) {
      return;
    }
  }
  const uint16_t pressure16 = hallPressureCurve16(linear16, g_velocity_config.pressure_curve);
  if (key.pressure_sent ? pressure16 == key.last_pressure16 : pressure16 == 0u) {
    if (key.pressure_sent) key.last_linear16 = linear16;  // A flat stretch of the curve.
    return;
  }
  key.last_linear16 = linear16;

  publishPressure(key_id, pressure16, frame_id);
  key.last_pressure16 = pressure16;
  key.last_pressure_t_us = sample_t_us;
  key.pressure_sent = true;
}

// Keep the full state machine out of the common resting path. Inlining the
// alternate engines and crossing interpolation into the scan loop forces
// register spills even on samples that cannot produce a transition.
__attribute__((noinline)) void __not_in_flash_func(processActiveVelocityKey)(uint16_t key_id,
                                             uint16_t raw, uint16_t travel16,
                                             uint32_t sample_t_us,
                                             uint32_t frame_id) {
  VelocityKeyProcessState& key = g_velocity_keys[key_id];
  if (g_velocity_config.engine.kind != VelocityEngine::Threshold) {
    const auto& config = g_velocity_config.engine;
    const auto result = key.alternate.step(travel16, sample_t_us, g_velocity_config.low_travel16,
        g_velocity_config.high_travel16, g_velocity_config.release_travel16, config);
    if (result.on) {
      uint8_t velocity = config.fixed_velocity;
      if (config.kind != VelocityEngine::Fixed) {
        const uint32_t soft = config.kind==VelocityEngine::Expressive ? config.soft_speed :
                              config.kind==VelocityEngine::Gesture ? config.soft_peak : config.soft_distance;
        const uint32_t hard = config.kind==VelocityEngine::Expressive ? config.hard_speed :
                              config.kind==VelocityEngine::Gesture ? config.hard_peak : config.hard_distance;
        velocity = mapEngineMagnitude(result.measurement, soft, hard, config.curve,
                                      g_velocity_config.min_velocity, g_velocity_config.max_velocity);
      }
      g_velocity_trigger_count.fetch_add(1u, std::memory_order_relaxed);
      pushVelocityEvent(HallVelocityEventType::NoteOn, frame_id, key_id, velocity, travel16, 0,
                        result.start_us, result.end_us, 0, static_cast<uint8_t>(config.kind),
                        result.measurement, result.duration_us);
      clearPressureState(key);
    }
    if (result.off) {
      if (key.pressure_sent && key.last_pressure16) publishPressure(key_id, 0, frame_id);
      const uint8_t velocity = config.kind == VelocityEngine::Fixed ? config.fixed_velocity :
          result.duration_us ? mapResponseCurve(g_velocity_config.note_off,
              hallAverageSpeed(g_velocity_config.release_speed_numerator, result.duration_us)) : 0;
      pushVelocityEvent(HallVelocityEventType::NoteOff, frame_id, key_id, velocity, travel16,
                        result.duration_us, result.start_us, result.end_us, result.duration_us ? 0 : 8,
                        static_cast<uint8_t>(config.kind),
                        result.duration_us ? hallAverageSpeed(g_velocity_config.release_speed_numerator, result.duration_us) : 0, result.duration_us);
      clearPressureState(key);
    } else if (key.alternate.phase == VelocityEngineState::Down) {
      maybePublishPressure(key_id, key, raw, travel16, sample_t_us, frame_id);
    }
    return;
  }
  if (!key.have_previous) {
    if (travel16 <= g_velocity_config.release_travel16) key.state = VelocityKeyState::Idle;
    updateVelocityPrevious(key, travel16, sample_t_us);
    return;
  }

  if (static_cast<int32_t>(sample_t_us - key.previous_t_us) <= 0) {
    updateVelocityPrevious(key, travel16, sample_t_us);
    return;
  }

  if (key.state == VelocityKeyState::Down && travel16 >= g_velocity_config.high_travel16
      && travel16 > g_velocity_config.release_travel16) {
    // Above End there can be no falling crossing or note-off. Keep held
    // pressure and history current without entering the transition machinery.
    // The release check matters when configured thresholds coincide.
    key.releasing = false;
    maybePublishPressure(key_id, key, raw, travel16, sample_t_us, frame_id);
    updateVelocityPrevious(key, travel16, sample_t_us);
    return;
  }

  // A held Threshold key only needs falling crossings and pressure. Rising
  // interpolation is used exclusively by Idle/Armed; avoid its call/setup
  // cost for every held key, especially in the final-column boundary slot.
  uint32_t low_t_us = 0;
  uint32_t high_t_us = 0;
  const bool seeking_on = key.state == VelocityKeyState::Idle || key.state == VelocityKeyState::Armed;
  const bool crossed_low = seeking_on && interpolateRising(key.previous_travel16,
                                             travel16,
                                             key.previous_t_us,
                                             sample_t_us,
                                             g_velocity_config.low_travel16,
                                             low_t_us);
  const bool crossed_high = seeking_on && interpolateRising(key.previous_travel16,
                                              travel16,
                                              key.previous_t_us,
                                              sample_t_us,
                                              g_velocity_config.high_travel16,
                                              high_t_us);

  switch (key.state) {
    case VelocityKeyState::AwaitRelease:
      if (travel16 <= g_velocity_config.release_travel16) {
        key.state = VelocityKeyState::Idle;
      }
      break;

    case VelocityKeyState::Idle:
      if (crossed_low) {
        key.low_t_us = low_t_us;
        key.state = VelocityKeyState::Armed;
        if (crossed_high) {
          publishVelocity(key_id, travel16, low_t_us, high_t_us, true, frame_id);
          key.state = VelocityKeyState::Down;
          clearPressureState(key);
          maybePublishPressure(key_id, key, raw, travel16, sample_t_us, frame_id);
        }
      }
      break;

    case VelocityKeyState::Armed:
      if (travel16 <= g_velocity_config.release_travel16) {
        key.state = VelocityKeyState::Idle;
        key.low_t_us = 0;
        clearPressureState(key);
        break;
      }
      if (crossed_high) {
        publishVelocity(key_id, travel16, key.low_t_us, high_t_us, false, frame_id);
        key.state = VelocityKeyState::Down;
        clearPressureState(key);
        maybePublishPressure(key_id, key, raw, travel16, sample_t_us, frame_id);
      }
      break;

    case VelocityKeyState::Down:
      // Restart on a new downward crossing after the key rises above End again.
      if (travel16 >= g_velocity_config.high_travel16) key.releasing = false;
      {
        uint32_t start_us = 0;
        if (interpolateFalling(key.previous_travel16, travel16,
                              key.previous_t_us, sample_t_us, g_velocity_config.high_travel16, start_us)) {
          key.releasing = true;
          key.release_start_us = start_us;
        }
      }
      if (travel16 <= g_velocity_config.release_travel16) {
        if (key.pressure_sent && key.last_pressure16 != 0u) {
          publishPressure(key_id, 0, frame_id);
        }
        uint32_t end_us = sample_t_us;
        interpolateFalling(key.previous_travel16, travel16,
                          key.previous_t_us, sample_t_us, g_velocity_config.release_travel16, end_us);
        const uint32_t elapsed = key.releasing ? end_us-key.release_start_us : 0;
        pushVelocityEvent(HallVelocityEventType::NoteOff, frame_id, key_id,
                          key.releasing ? mapResponseCurve(g_velocity_config.note_off,
                              hallAverageSpeed(g_velocity_config.release_speed_numerator, elapsed)) : 0,
                          travel16, elapsed, key.release_start_us, end_us, key.releasing ? 0 : 8, 0,
                          key.releasing ? hallAverageSpeed(g_velocity_config.release_speed_numerator, elapsed) : 0, elapsed);
        key.releasing = false;
        key.state = VelocityKeyState::Idle;
        key.low_t_us = 0;
        clearPressureState(key);
      } else {
        maybePublishPressure(key_id, key, raw, travel16, sample_t_us, frame_id);
      }
      break;
  }

  updateVelocityPrevious(key, travel16, sample_t_us);
}

inline __attribute__((always_inline)) void __not_in_flash_func(processVelocityKey)(uint16_t key_id,
                                             uint16_t raw,
                                             uint32_t sample_t_us,
                                             uint32_t frame_id) {
  uint16_t travel16 = 0;
  // Frame-boundary calibration/configuration changes already reset key states.
  if (!travel16FromRaw(key_id, raw, travel16)) return;

  VelocityKeyProcessState& key = g_velocity_keys[key_id];
  if (g_velocity_config.engine.kind == VelocityEngine::Threshold && key.have_previous
      && key.state == VelocityKeyState::Idle && travel16 < g_velocity_config.low_travel16) {
    updateVelocityPrevious(key, travel16, sample_t_us);
    return;
  }
  if (g_velocity_config.engine.kind != VelocityEngine::Threshold) {
    auto& alternate = key.alternate;
    const uint16_t threshold = g_velocity_config.engine.kind == VelocityEngine::Fixed
        ? g_velocity_config.high_travel16 : g_velocity_config.low_travel16;
    // Preserve the exact bounded history used by speed/window detectors, but
    // avoid constructing a transition result for an already-idle resting key.
    // Initialization, time rollback, crossings and held notes use the full path.
    if (alternate.count && alternate.phase == VelocityEngineState::Idle
        && travel16 < threshold && static_cast<int32_t>(sample_t_us - alternate.times[0]) > 0) {
      if (g_velocity_config.engine.kind == VelocityEngine::Fixed) alternate.rememberFixed(travel16, sample_t_us);
      else alternate.remember(travel16, sample_t_us);
      return;
    }
  }
  processActiveVelocityKey(key_id, raw, travel16, sample_t_us, frame_id);
}

void __not_in_flash_func(beginVelocityFrame)() {
  if (g_velocity_calibration.calibrated) {
    g_velocity_processed_frames.fetch_add(1u, std::memory_order_relaxed);
  } else {
    g_velocity_skipped_frames.fetch_add(1u, std::memory_order_relaxed);
  }
}

void __not_in_flash_func(pushPressureTrace)(const HallScanFrame& frame) {
  const int16_t key_id = g_pressure_watch.load(std::memory_order_acquire);  // After the records it fills.
  if (key_id < 0 || key_id >= static_cast<int16_t>(kMainKeyCount)) return;
  if (g_pressure_trace_count.load(std::memory_order_acquire) >= kPressureTraceCapacity) {
    g_pressure_trace_dropped.fetch_add(1u, std::memory_order_relaxed);
    return;
  }
  const VelocityKeyProcessState& key = g_velocity_keys[key_id];
  HallPressureTrace& trace = g_pressure_traces[g_pressure_trace_head];
  trace.frame_id = frame.frame_id;
  trace.key_id = static_cast<uint16_t>(key_id);
  trace.raw = frame.raw[key_id];
  trace.active = key.pressure_smoothing;
  trace.input16 = key.pressure_smoothing ? key.pressure_input16 : 0;
  trace.smoothed16 = key.pressure_smoothing ? hallPressureSmoothed16(key.smoothed_q16) : 0;
  trace.sent16 = key.pressure_sent ? key.last_pressure16 : 0;
  g_pressure_trace_head = static_cast<uint16_t>((g_pressure_trace_head + 1u) % kPressureTraceCapacity);
  g_pressure_trace_count.fetch_add(1u, std::memory_order_release);
}

void __not_in_flash_func(latchVelocityControl)() {
  g_pressure_alpha_q16 = g_pressure_alpha_request.load(std::memory_order_relaxed);
  g_pressure_threshold16 = g_pressure_threshold_request.load(std::memory_order_relaxed);
  g_pressure_landing_frames = g_pressure_landing_request.load(std::memory_order_relaxed);
  const bool requested_reset = g_velocity_reset_requested.exchange(false, std::memory_order_acq_rel);
  bool restart = requested_reset || g_velocity_recovery_pending;
  if (g_config_mailbox.acquireLatest()) {
    copyVelocityConfig(g_velocity_config, g_config_mailbox.readable());
    restart = true;
  }
  if (g_calibration_mailbox.acquireLatest()) {
    copyVelocityCalibration(g_velocity_calibration, g_calibration_mailbox.readable());
    g_velocity_calibrated.store(g_velocity_calibration.calibrated, std::memory_order_release);
    restart = true;
  }
  if (restart) {
    recoverVelocityStream();
  }
  if (requested_reset) {
    resetVelocityDiagnostics();
  }
}

// Acquire directly into the producer-owned snapshot slot. Only the frame
// boundary swaps ownership; core 0 can never see a partly acquired frame.
LatestSnapshot<HallScanFrame> g_frame_mailbox;
void __not_in_flash_func(publishFrame)();

struct FrameTiming {
  void __not_in_flash_func(reset)() {
    period_min_us_ = 0xFFFFFFFFu;
    period_max_us_ = 0;
    period_samples_ = 0;
    last_frame_start_us_ = 0;
    have_frame_start_ = false;
    frames_ = overruns_ = invalid_frames_ = scan_max_ = 0;
    process_max_ = adc_max_ = 0;
    slack_min_ = kUnsetSlackUs;
  }

  // Accumulate on the producer: core-0 snapshot polling may skip many frames.
  void __not_in_flash_func(finish)(HallScanFrame& frame) {
    if (timing_warm_ && frame.frame_period_samples) {
      ++frames_;
      overruns_ += frame.settle_overruns;
      if (frame.valid_count != kMainKeyCount || frame.processed_count != kMainKeyCount) ++invalid_frames_;
      if (frame.scan_us > scan_max_) scan_max_ = frame.scan_us;
      updateMax(process_max_, frame.max_process_step_us);
      updateMax(adc_max_, frame.max_adc_step_us);
      const uint16_t slack = frame.settle_overruns ? 0 : frame.min_settle_slack_us;
      if (slack < slack_min_) slack_min_ = slack;
    }
    frame.timing_epoch = epoch_;
    frame.window_frames = frames_;
    frame.window_settle_overruns = overruns_;
    frame.window_invalid_frames = invalid_frames_;
    frame.window_scan_max_us = scan_max_;
    frame.window_process_step_max_us = process_max_;
    frame.window_adc_step_max_us = adc_max_;
    frame.window_settle_slack_min_us = frames_ ? slack_min_ : 0;
  }

  void __not_in_flash_func(sample)(HallScanFrame& frame, uint32_t start_us) {
    if (!timing_started_) {
      timing_started_ = true;
      timing_start_us_ = start_us;
    }
    if (!timing_warm_ && start_us - timing_start_us_ >= 1000000u) {
      timing_warm_ = true;
      reset(); // Exclude the interval that crosses the warm-up boundary.
    }
    if (have_frame_start_ && timing_warm_) {
      const uint32_t period_us = start_us - last_frame_start_us_;
      if (period_us < period_min_us_) {
        period_min_us_ = period_us;
      }
      if (period_us > period_max_us_) {
        period_max_us_ = period_us;
      }
      ++period_samples_;

      frame.frame_period_us = period_us;
      frame.frame_period_min_us = period_min_us_;
      frame.frame_period_max_us = period_max_us_;
      frame.frame_period_jitter_us = period_max_us_ - period_min_us_;
      frame.frame_period_samples = period_samples_;
    }

    last_frame_start_us_ = start_us;
    have_frame_start_ = true;
  }

  bool timing_started_ = false;
  bool timing_warm_ = false;
  uint32_t timing_start_us_ = 0;
  bool have_frame_start_ = false;
  uint32_t last_frame_start_us_ = 0;
  uint32_t period_min_us_ = 0xFFFFFFFFu;
  uint32_t period_max_us_ = 0;
  uint32_t period_samples_ = 0;
  uint32_t epoch_ = 0;
  uint32_t frames_ = 0, overruns_ = 0, invalid_frames_ = 0, scan_max_ = 0;
  uint16_t process_max_ = 0, adc_max_ = 0, slack_min_ = kUnsetSlackUs;
};

HallScannerRuntime::IdentityDiagnostics inspectIdentity(
    const uint16_t keys[kHallColumnSteps][kHallAdcCount],
    const uint8_t inputs[kHallAdcCount], uint16_t mask) {
  HallScannerRuntime::IdentityDiagnostics result;
  result.ready = true;
  result.stored_mask = mask;
  HallStepMap map[kHallColumnSteps];
  buildHallStepMap(map);
  for (unsigned adc = 0; adc < kHallAdcCount; ++adc) {
    const auto input = adcInputForGpio(kHallAdcPins[adc]);
    result.expected_mask |= 1u << input;
    result.input_mismatches += inputs[adc] != input;
    for (unsigned step = 0; step < kHallColumnSteps; ++step) {
      uint16_t expected = kInvalidKeyId;
      hallAdcStepToKey(adc, step, map, expected);
      result.lookup_mismatches += keys[step][adc] != expected;
    }
  }
  return result;
}

class HallScanner {
public:
  HallScannerRuntime::IdentityDiagnostics identityDiagnostics() const {
    auto result = inspectIdentity(key_by_step_adc_, adc_input_, adc_round_robin_mask_);
    result.adc_cs = adc_hw->cs;
    result.adc_fcs = adc_hw->fcs;
    result.adc_div = adc_hw->div;
    result.adc_resets = g_adc_resets.load(std::memory_order_acquire);
    result.last_reset_us = g_adc_reset_us.load(std::memory_order_relaxed);
    result.adc_reset_pending = g_adc_reset_requested.load(std::memory_order_acquire);
    result.automatic_resets = g_adc_auto_resets.load(std::memory_order_relaxed);
    result.last_fault = g_adc_last_fault.load(std::memory_order_relaxed);
    return result;
  }
  bool begin(HallScanFrame& frame) {
    configureOutput(kPinHallLdoEnable, true);
    delay(kPowerRailSettleMs);

    configureOutput(kPinHallSrClear, true);
    configureOutput(kPinHallSrClock, false);
    configureOutput(kPinHallLatchClock, false);
    configureOutput(kPinHallOutputEnable, false);
    configureOutput(kPinHallSerialData, false);
    configureOptionalOutput(kPinScannerFramePulse);
    configureOptionalOutput(kPinScannerStepPulse);

    for (uint8_t adc = 0; adc < kHallAdcCount; ++adc) {
      adc_gpio_init(kHallAdcPins[adc]);
      adc_input_[adc] = adcInputForGpio(kHallAdcPins[adc]);
      adc_round_robin_mask_ |= 1u << adc_input_[adc];
    }
    initializeAdcHardware();
    if (g_adc_stopped.load(std::memory_order_acquire)) return false;

    buildFastLookup();
    buildVelocityTravelLut();
    for (uint16_t key = 0; key < kMainKeyCount; ++key) {
      resetKeyProcessState(key_state_[key]);
    }
    clearStepSampleTimes(step_sample_t_us_);

    resetShiftRegister();
    current_step_ = 0;
    pending_step_ = 0;
    pending_step_valid_ = false;
    pending_frame_start_us_ = time_us_32();
    prepareFrame(frame, pending_frame_start_us_);
    loadRuntimeConfig();
    settle_deadline_us_ = time_us_32() + settle_us_;
    initialized_ = true;
    return true;
  }

  void __not_in_flash_func(service)() {
    HallScanFrame* working_frame = &g_frame_mailbox.writable();
    if (!initialized_) {
      return;
    }

    const uint32_t process_start_us = time_us_32();
    const bool completed = processPendingStep(*working_frame);
    const uint32_t process_elapsed_us = time_us_32() - process_start_us;
    working_frame->process_us += process_elapsed_us;
    updateMax(working_frame->max_process_step_us, process_elapsed_us);

    if (completed) {
      finalizeFrame(*working_frame);
      pushPressureTrace(*working_frame);
      if (working_frame->valid_count == kMainKeyCount &&
          working_frame->processed_count == kMainKeyCount) publishFrame();
      if (g_adc_reset_requested.exchange(false, std::memory_order_acq_rel)) {
        const uint32_t started = time_us_32();
        initializeAdcHardware();
        g_adc_reset_us.store(time_us_32() - started, std::memory_order_relaxed);
        g_adc_resets.fetch_add(1u, std::memory_order_release);
        if (!initialized_) return;
        // Existing recovery releases captured notes and awaits real release.
        // Keep diagnostic/timing counters: this is not resetVelocity().
        g_velocity_recovery_pending = true;
      }
      // Finish processing the final old-frame column before changing controls.
      loadRuntimeConfig();
      settle_deadline_us_ = pending_frame_start_us_ + settle_us_;
      working_frame = &g_frame_mailbox.writable();
      prepareFrame(*working_frame, pending_frame_start_us_);
    }

    recordSettleHeadroom(*working_frame);
    busyWaitUntil(settle_deadline_us_);
    readCurrentStep(*working_frame);
    scheduleNextStep();
  }

private:
  void __not_in_flash_func(initializeAdcHardware)() {
    // Same reset/enable sequence as SDK adc_init(), kept in SRAM because this
    // explicit diagnostic can also run on the acquisition core at a boundary.
    reset_unreset_block_num_wait_blocking(RESET_ADC);
    hw_set_bits(&adc_hw->cs, ADC_CS_EN_BITS);
    unsigned polls = 256;
    while (!(adc_hw->cs & ADC_CS_READY_BITS) && --polls) {}
    if (!polls) {
      initialized_ = false;
      g_adc_last_fault.store(4, std::memory_order_relaxed);
      g_adc_stopped.store(true, std::memory_order_release);
      recoverVelocityStream();
      return;
    }
    adc_set_round_robin(0);
    adc_set_temp_sensor_enabled(false);
    adc_fifo_setup(true, false, 1, true, false);
    adc_set_round_robin(adc_round_robin_mask_);
    adc_select_input(adc_input_[0]);
  }
  void __not_in_flash_func(loadRuntimeConfig)() {
    settle_us_ = g_runtime_settle_us.load(std::memory_order_relaxed);
    latchVelocityControl();
  }

  void buildFastLookup() {
    HallStepMap step_map[kHallColumnSteps];
    buildHallStepMap(step_map);

    for (uint8_t step = 0; step < kHallColumnSteps; ++step) {
      for (uint8_t adc = 0; adc < kHallAdcCount; ++adc) {
        uint16_t key_id = kInvalidKeyId;
        key_by_step_adc_[step][adc] = hallAdcStepToKey(adc, step, step_map, key_id)
                                        ? key_id
                                        : kInvalidKeyId;
      }
    }
  }

  void __not_in_flash_func(prepareFrame)(HallScanFrame& frame, uint32_t start_us) {
    prepareFrameBase(frame);
    const uint32_t epoch = g_timing_epoch.load(std::memory_order_acquire);
    if (epoch != timing_.epoch_) {
      timing_.epoch_ = epoch;
      timing_.reset();
    }
    timing_.sample(frame, start_us);
    beginVelocityFrame();
    frame_start_us_ = start_us;
    setFramePulse(true);
  }

  void __not_in_flash_func(finalizeFrame)(HallScanFrame& frame) {
    const uint32_t now_us = time_us_32();
    frame.scan_us = now_us - frame_start_us_;
    frame.t_us = now_us;
    frame.frame_id = ++frame_counter_;
    if (frame.valid_count == 0) {
      frame.min_raw = 0;
    }
    if (frame.min_settle_slack_us == kUnsetSlackUs) {
      frame.min_settle_slack_us = 0;
    }
    timing_.finish(frame);
  }

  void __not_in_flash_func(recordSettleHeadroom)(HallScanFrame& frame) {
    const int32_t slack_us = static_cast<int32_t>(settle_deadline_us_ - time_us_32());
    if (slack_us < 0) {
      ++frame.settle_overruns;
      return;
    }

    const uint16_t clamped = slack_us > 0xFFFF ? 0xFFFFu : static_cast<uint16_t>(slack_us);
    if (frame.min_settle_slack_us == kUnsetSlackUs || clamped < frame.min_settle_slack_us) {
      frame.min_settle_slack_us = clamped;
    }
  }

  // Keep the bounded column hot path optimized for latency; controls remain
  // frame-latched and no scanner algorithm or timing gate changes here.
#if defined(__GNUC__) && !defined(__clang__)
  __attribute__((optimize("O3")))
#endif
  bool __not_in_flash_func(processPendingStep)(HallScanFrame& frame) {
    if (!pending_step_valid_) {
      return false;
    }

    const uint16_t* keys = key_by_step_adc_[pending_step_];
    const uint32_t sample_t_us = step_sample_t_us_[pending_step_];
    uint16_t processed = 0;
    uint16_t moving = 0;
    for (uint8_t adc = 0; pending_samples_valid_ && adc < kHallAdcCount; ++adc) {
      const uint16_t key_id = keys[adc];
      if (key_id == kInvalidKeyId) {
        continue;
      }

      moving += processKey(key_id, frame.raw[key_id], sample_t_us);
      ++processed;
    }
    // Publish diagnostic totals once per column. Key history needs only the
    // last raw value; velocity processing owns its own precise sample times.
    frame.processed_count += processed;
    frame.moving_count += moving;

    const bool completed = pending_step_ == (kHallColumnSteps - 1u);
    pending_step_valid_ = false;
    return completed;
  }

  inline __attribute__((always_inline)) bool __not_in_flash_func(processKey)(uint16_t key_id, uint16_t raw, uint32_t sample_t_us) {
    KeyProcessState& state = key_state_[key_id];
    const uint32_t previous = state.sample;
    const uint16_t previous_raw = previous;
    const bool seen = previous & 0x10000u;
    state.sample = uint32_t(raw) | 0x10000u;

    const int16_t delta = seen
                            ? static_cast<int16_t>(static_cast<int32_t>(raw) - static_cast<int32_t>(previous_raw))
                            : 0;
    const uint16_t abs_delta = delta < 0 ? static_cast<uint16_t>(-delta) : static_cast<uint16_t>(delta);
    processVelocityKey(key_id, raw, sample_t_us, frame_counter_ + 1u);
    return abs_delta >= kMovingRawDelta;
  }

#if defined(__GNUC__) && !defined(__clang__)
  __attribute__((optimize("O3")))
#endif
  void __not_in_flash_func(readCurrentStep)(HallScanFrame& frame) {
    const uint32_t adc_start_us = time_us_32();
    step_sample_t_us_[current_step_] = adc_start_us;
    frame.step_t_us[current_step_] = adc_start_us;

    setStepPulse(true);
    pending_samples_valid_ = readAdcInputs(frame, key_by_step_adc_[current_step_]);
    setStepPulse(false);
    if (current_step_ == 0) {
      setFramePulse(false);
    }

    updateMax(frame.max_adc_step_us, time_us_32() - adc_start_us);
  }

#if defined(__GNUC__) && !defined(__clang__)
  __attribute__((optimize("O3")))
#endif
  bool __not_in_flash_func(readAdcInputs)(HallScanFrame& frame, const uint16_t* keys) {
    constexpr uint32_t mask = ADC_CS_RROBIN_BITS | ADC_CS_START_MANY_BITS | ADC_CS_TS_EN_BITS | ADC_CS_EN_BITS | ADC_CS_READY_BITS;
    const uint32_t expected = (uint32_t(adc_round_robin_mask_) << ADC_CS_RROBIN_LSB) | ADC_CS_EN_BITS | ADC_CS_READY_BITS;
    uint32_t fault = 0;
    if ((adc_hw->cs & mask) != expected ||
        (adc_hw->fcs & (ADC_FCS_EN_BITS | ADC_FCS_OVER_BITS)) != ADC_FCS_EN_BITS) fault = 1;
    if (!fault) {
      // Flash maintenance parks this core through its maskable FIFO IRQ. Defer
      // that handshake only while ADC is free-running. Core 0 continues normally.
      const uint32_t interrupts = save_and_disable_interrupts();
      for (unsigned words=0; words<8 && !(adc_hw->fcs & ADC_FCS_EMPTY_BITS); ++words)
        (void)adc_hw->fifo;
      if (!(adc_hw->fcs & ADC_FCS_EMPTY_BITS)) fault = 1;
      if (!fault) {
        adc_select_input(adc_input_[0]);
        adc_run(true);
        for (unsigned i=0; i<kHallAdcCount; ++i) {
          unsigned polls=256;
          while ((adc_hw->fcs & ADC_FCS_EMPTY_BITS) && --polls) {}
          if (!polls) { fault=2; break; }
          const uint16_t raw = adc_fifo_get();
          const uint16_t key = keys[i];
          if ((raw & 0x8000u) || key >= kMainKeyCount) { fault=3; continue; }
          // Do this small amount of work in the gap before the next conversion,
          // rather than copying seven buffered readings after the burst ends.
          // The slot remains producer-owned; validity is committed only below.
          frame.raw[key] = raw;
          if (raw < frame.min_raw) frame.min_raw = raw;
          if (raw > frame.max_raw) frame.max_raw = raw;
        }
        // Stop before acknowledging any pending core-0 flash lockout request.
        // At most one in-flight conversion can finish while the core is parked.
        adc_run(false);
        if (adc_hw->fcs & ADC_FCS_OVER_BITS) fault=3;
        if (!fault && (adc_hw->cs & (mask & ~ADC_CS_READY_BITS)) != (expected & ~ADC_CS_READY_BITS)) fault=1;
      }
      restore_interrupts(interrupts);
    }
    if (!fault) { frame.valid_count += kHallAdcCount; return true; }
    const uint32_t started = time_us_32();
    initializeAdcHardware();
    g_adc_reset_us.store(time_us_32() - started, std::memory_order_relaxed);
    g_adc_resets.fetch_add(1u, std::memory_order_release);
    g_adc_auto_resets.fetch_add(1u, std::memory_order_relaxed);
    if (initialized_) g_adc_last_fault.store(fault, std::memory_order_relaxed);
    g_velocity_recovery_pending = initialized_;
    return false;
  }

  void __not_in_flash_func(scheduleNextStep)() {
    const bool wrap = current_step_ == (kHallColumnSteps - 1u);
    const uint8_t completed_step = current_step_;

    // Keep the qualified 47-us column cadence when an ADC read finishes early.
    // Anchor to this acquisition, never catch up after a maintenance pause.
    // The next column still receives its full settle interval after the latch.
    busyWaitUntil(step_sample_t_us_[current_step_] + 16u);
    advanceShiftRegister(wrap);
    current_step_ = wrap ? 0 : static_cast<uint8_t>(current_step_ + 1u);
    pending_step_ = completed_step;
    pending_step_valid_ = true;
    if (wrap) {
      pending_frame_start_us_ = time_us_32();
    }
    settle_deadline_us_ = time_us_32() + settle_us_;
  }

  void configureOutput(uint8_t pin, bool initial_value) {
    gpio_init(pin);
    gpio_put(pin, initial_value);
    gpio_set_dir(pin, GPIO_OUT);
  }

  void configureOptionalOutput(int8_t pin) {
    if (pin < 0) {
      return;
    }
    configureOutput(static_cast<uint8_t>(pin), false);
  }

  void __not_in_flash_func(busyWaitUntil)(uint32_t deadline_us) {
    while (static_cast<int32_t>(deadline_us - time_us_32()) > 0) {
      tight_loop_contents();
    }
  }

  void __not_in_flash_func(pulse)(uint8_t pin) {
    gpio_put(pin, true);
    if (kHallSrLatchPulseUs > 0) {
      busy_wait_us_32(kHallSrLatchPulseUs);
    }
    gpio_put(pin, false);
  }

  void __not_in_flash_func(shiftBit)(bool value) {
    gpio_put(kPinHallSrClock, false);
    gpio_put(kPinHallSerialData, value);
    gpio_put(kPinHallSrClock, true);
  }

  void resetShiftRegister() {
    gpio_put(kPinHallOutputEnable, true);
    gpio_put(kPinHallSrClear, false);
    busy_wait_us_32(1);
    gpio_put(kPinHallSrClear, true);
    gpio_put(kPinHallSrClock, false);
    gpio_put(kPinHallLatchClock, false);
    gpio_put(kPinHallSerialData, false);

    for (int8_t i = static_cast<int8_t>(kHallColumnSteps) - 1; i >= 0; --i) {
      shiftBit(i == 0);
    }
    pulse(kPinHallLatchClock);
    gpio_put(kPinHallOutputEnable, false);
  }

  void __not_in_flash_func(advanceShiftRegister)(bool wrap) {
    if (kHallDisableColumnsWhileShifting) {
      gpio_put(kPinHallOutputEnable, true);
    }
    shiftBit(wrap);
    pulse(kPinHallLatchClock);
    if (kHallDisableColumnsWhileShifting) {
      gpio_put(kPinHallOutputEnable, false);
    }
  }

  inline void __not_in_flash_func(setFramePulse)(bool value) {
    if (kPinScannerFramePulse >= 0) {
      gpio_put(static_cast<uint8_t>(kPinScannerFramePulse), value);
    }
  }

  inline void __not_in_flash_func(setStepPulse)(bool value) {
    if (kPinScannerStepPulse >= 0) {
      gpio_put(static_cast<uint8_t>(kPinScannerStepPulse), value);
    }
  }

  uint16_t key_by_step_adc_[kHallColumnSteps][kHallAdcCount] = {};
  uint16_t adc_round_robin_mask_ = 0;
  uint8_t adc_input_[kHallAdcCount] = {};
  KeyProcessState key_state_[kMainKeyCount] = {};
  uint32_t step_sample_t_us_[kHallColumnSteps] = {};
  uint32_t settle_deadline_us_ = 0;
  uint16_t settle_us_ = kHallSettleUs;
  uint32_t frame_start_us_ = 0;
  uint32_t pending_frame_start_us_ = 0;
  FrameTiming timing_;
  uint32_t frame_counter_ = 0;
  uint8_t current_step_ = 0;
  uint8_t pending_step_ = 0;
  bool pending_step_valid_ = false;
  bool pending_samples_valid_ = false;
  bool initialized_ = false;
};

HallScanner g_scanner;
HallScanFrame g_frame_queue[kFrameQueueCapacity];
std::atomic<uint8_t> g_queue_count{0};
std::atomic<uint8_t> g_queue_max_depth{0};
std::atomic<uint32_t> g_queue_pushed_frames{0};
std::atomic<uint32_t> g_queue_popped_frames{0};
std::atomic<uint32_t> g_queue_dropped_frames{0};
std::atomic<uint32_t> g_queue_frame_gaps{0};
// Native-word flag keeps the acquire on the SRAM publication path inline.
std::atomic<uint32_t> g_queue_enabled{0};
std::atomic<bool> g_ready{false};
uint8_t g_queue_head = 0;
uint8_t g_queue_tail = 0;
uint32_t g_last_popped_frame_id = 0;
bool g_have_popped_frame = false;

void __not_in_flash_func(updateQueueMaxDepth)(uint8_t depth) {
  uint8_t current = g_queue_max_depth.load(std::memory_order_relaxed);
  while (depth > current &&
         !g_queue_max_depth.compare_exchange_weak(current, depth, std::memory_order_relaxed)) {
  }
}

void __not_in_flash_func(pushQueuedFrame)(const HallScanFrame& frame) {
  if (!g_queue_enabled.load(std::memory_order_acquire)) {
    return;
  }

  const uint8_t count = g_queue_count.load(std::memory_order_acquire);
  if (count >= kFrameQueueCapacity) {
    g_queue_dropped_frames.fetch_add(1u, std::memory_order_relaxed);
    return;
  }

  copyScanFrame(g_frame_queue[g_queue_head], frame);
  g_queue_head = static_cast<uint8_t>((g_queue_head + 1u) % kFrameQueueCapacity);
  const uint8_t depth = static_cast<uint8_t>(g_queue_count.fetch_add(1u, std::memory_order_release) + 1u);
  g_queue_pushed_frames.fetch_add(1u, std::memory_order_relaxed);
  updateQueueMaxDepth(depth);
}

void __not_in_flash_func(publishFrame)() {
  const HallScanFrame& frame = g_frame_mailbox.writable();
  // The queue still reads the completed producer slot. Finish that read
  // before handing ownership to core 0; no full-frame mailbox copy is needed.
  pushQueuedFrame(frame);
  g_frame_mailbox.publish();
}

}  // namespace

namespace HallScannerRuntime {

void begin() {
  const bool ready = g_scanner.begin(g_frame_mailbox.writable());
  g_ready.store(ready, std::memory_order_release);
}

void __not_in_flash_func(loop)() {
  g_scanner.service();
}

bool __not_in_flash_func(copyLatestFrame)(HallScanFrame& out) {
  g_frame_mailbox.acquireLatest();
  if (!g_frame_mailbox.hasValue()) {
    return false;
  }
  copyScanFrame(out, g_frame_mailbox.readable()); // No XIP memcpy.
  return true;
}

void enableFrameQueue() {
  if (g_queue_enabled.load(std::memory_order_acquire)) {
    return;
  }

  g_queue_head = 0;
  g_queue_tail = 0;
  g_last_popped_frame_id = 0;
  g_have_popped_frame = false;
  g_queue_count.store(0, std::memory_order_relaxed);
  g_queue_max_depth.store(0, std::memory_order_relaxed);
  g_queue_pushed_frames.store(0, std::memory_order_relaxed);
  g_queue_popped_frames.store(0, std::memory_order_relaxed);
  g_queue_dropped_frames.store(0, std::memory_order_relaxed);
  g_queue_frame_gaps.store(0, std::memory_order_relaxed);
  g_queue_enabled.store(true, std::memory_order_release);
}

bool popQueuedFrame(HallScanFrame& out) {
  if (g_queue_count.load(std::memory_order_acquire) == 0u) {
    return false;
  }

  out = g_frame_queue[g_queue_tail];
  g_queue_tail = static_cast<uint8_t>((g_queue_tail + 1u) % kFrameQueueCapacity);
  g_queue_count.fetch_sub(1u, std::memory_order_release);
  g_queue_popped_frames.fetch_add(1u, std::memory_order_relaxed);

  const uint32_t frame_distance = out.frame_id - g_last_popped_frame_id;
  if (g_have_popped_frame && frame_distance > 1u) {
    g_queue_frame_gaps.fetch_add(frame_distance - 1u, std::memory_order_relaxed);
  }
  g_last_popped_frame_id = out.frame_id;
  g_have_popped_frame = true;
  return true;
}

HallScannerQueueDiagnostics queueDiagnostics() {
  HallScannerQueueDiagnostics diagnostics;
  diagnostics.current_depth = g_queue_count.load(std::memory_order_acquire);
  diagnostics.max_depth = g_queue_max_depth.load(std::memory_order_relaxed);
  diagnostics.pushed_frames = g_queue_pushed_frames.load(std::memory_order_relaxed);
  diagnostics.popped_frames = g_queue_popped_frames.load(std::memory_order_relaxed);
  diagnostics.dropped_frames = g_queue_dropped_frames.load(std::memory_order_relaxed);
  diagnostics.frame_gaps = g_queue_frame_gaps.load(std::memory_order_relaxed);
  return diagnostics;
}

void configureVelocity(const HallVelocityConfig& config) {
  // Built in the mailbox slot itself: a copy of this record is too large for core 0's stack.
  HallVelocityConfig& sanitized = g_config_mailbox.writable();
  sanitized = config;
  sanitizeVelocityConfig(sanitized);
  sanitized.attack_speed_numerator = hallSpeedNumerator(sanitized.high_travel16 - sanitized.low_travel16);
  sanitized.release_speed_numerator = hallSpeedNumerator(sanitized.high_travel16 - sanitized.release_travel16);
  sanitized.damper_start_adc = HallLinearization::travel16ToAdcDelta(sanitized.damper_start_travel16);

  g_config_mailbox.publish();
}

void setVelocityCalibration(const HallVelocityCalibration& calibration) {
  g_calibration_mailbox.writable() = calibration;
  g_calibration_mailbox.publish();
}

void resetVelocity() {
  g_velocity_reset_requested.store(true, std::memory_order_release);
}

void setPressureSmoothing(const HallPressureSmoothing& smoothing) {
  const uint32_t alpha = smoothing.alpha_q16 < 1u ? 1u : smoothing.alpha_q16 > 65536u ? 65536u : smoothing.alpha_q16;
  g_pressure_alpha_request.store(alpha, std::memory_order_relaxed);
  g_pressure_threshold_request.store(smoothing.threshold16, std::memory_order_relaxed);
  g_pressure_landing_request.store(smoothing.landing_frames > kHallPressureLandingMaxFrames
      ? kHallPressureLandingMaxFrames : smoothing.landing_frames, std::memory_order_relaxed);
}

bool watchPressure(int16_t key) {
  const int16_t watched = key >= 0 && key < static_cast<int16_t>(kMainKeyCount) ? key : -1;
  if (watched >= 0 && !g_pressure_traces && !(g_pressure_traces = new (std::nothrow) HallPressureTrace[kPressureTraceCapacity])) return false;
  // Records carry their key: core 1 may push one more of the previous key.
  if (g_pressure_watch.exchange(watched, std::memory_order_acq_rel) != watched)
    g_pressure_trace_dropped.store(0, std::memory_order_relaxed);
  return true;
}

int16_t watchedPressure() { return g_pressure_watch.load(std::memory_order_relaxed); }

bool popPressureTrace(HallPressureTrace& out) {
  if (g_pressure_trace_count.load(std::memory_order_acquire) == 0u) return false;
  out = g_pressure_traces[g_pressure_trace_tail];
  g_pressure_trace_tail = static_cast<uint16_t>((g_pressure_trace_tail + 1u) % kPressureTraceCapacity);
  g_pressure_trace_count.fetch_sub(1u, std::memory_order_release);
  return true;
}

uint32_t droppedPressureTraces() {
  return g_pressure_trace_dropped.load(std::memory_order_relaxed);
}

bool __not_in_flash_func(popVelocityEvent)(HallVelocityEvent& out) {
  // Bound stale-event cleanup even if the scanner is publishing concurrently.
  for (uint16_t attempt = 0; attempt <= kVelocityEventCapacity; ++attempt) {
    const uint32_t generation = g_velocity_generation.load(std::memory_order_acquire);
    if (generation != g_velocity_consumer_generation) {
      g_velocity_consumer_generation = generation;
      out = {};
      out.type = HallVelocityEventType::Reset;
      out.generation = generation;
      return true;
    }
    if (g_velocity_event_count.load(std::memory_order_acquire) == 0u) {
      return false;
    }
    out = g_velocity_events[g_velocity_event_tail];
    g_velocity_event_tail = static_cast<uint8_t>((g_velocity_event_tail + 1u) % kVelocityEventCapacity);
    g_velocity_event_count.fetch_sub(1u, std::memory_order_release);
    if (out.generation == g_velocity_consumer_generation &&
        out.generation == g_velocity_generation.load(std::memory_order_acquire)) {
      return true;
    }
  }
  return false;
}

HallVelocityDiagnostics __not_in_flash_func(velocityDiagnostics)() {
  HallVelocityDiagnostics diagnostics;
  diagnostics.calibrated = g_velocity_calibrated.load(std::memory_order_acquire);
  diagnostics.processed_frames = g_velocity_processed_frames.load(std::memory_order_relaxed);
  diagnostics.skipped_frames = g_velocity_skipped_frames.load(std::memory_order_relaxed);
  diagnostics.trigger_count = g_velocity_trigger_count.load(std::memory_order_relaxed);
  diagnostics.pressure_count = g_velocity_pressure_count.load(std::memory_order_relaxed);
  diagnostics.dropped_events = g_velocity_dropped_events.load(std::memory_order_relaxed);
  diagnostics.event_depth = g_velocity_event_count.load(std::memory_order_acquire);
  diagnostics.event_max_depth = g_velocity_event_max_depth.load(std::memory_order_relaxed);
  return diagnostics;
}

bool isReady() {
  return g_ready.load(std::memory_order_acquire) && !g_adc_stopped.load(std::memory_order_acquire);
}

IdentityDiagnostics identityDiagnostics() {
  // Acquire publishes initialization. The inspected arrays never change during
  // normal scanning; do not read mutable per-step state across the cores.
  if (!isReady()) { IdentityDiagnostics d; d.last_fault = g_adc_last_fault.load(); return d; }
  return g_scanner.identityDiagnostics();
}

void requestAdcReset() {
  g_adc_reset_requested.store(true, std::memory_order_release);
}

const char* backendName() {
  return "pipeline";
}

HallScannerTimingConfig timingConfig() {
  HallScannerTimingConfig config;
  config.settle_us = g_runtime_settle_us.load(std::memory_order_relaxed);
  return config;
}

void setSettleUs(uint16_t us) {
  g_runtime_settle_us.store(boundedSettleUs(us), std::memory_order_relaxed);
}

uint32_t resetTimingStats() {
  return g_timing_epoch.fetch_add(1u, std::memory_order_release) + 1u;
}

}  // namespace HallScannerRuntime
