#pragma once
#include <math.h>
#include "hall_scanner.h"

// Full travel saturates at the key's captured maximum or an earlier shared cap.
inline __attribute__((always_inline)) uint16_t hallFullTravelEnd(uint16_t firm, uint16_t cap) {
  return firm < cap ? firm : cap;
}

// Shared by bounded scanner expression processing and core-0 diagnostics.
inline __attribute__((always_inline)) uint16_t hallPressure16(uint16_t travel16,
    HallPressureMode mode, uint16_t damper_start, uint16_t full_end = 65535u,
    uint16_t damper_end = 65535u) {
  if (mode == HallPressureMode::Off) return 0;
  const uint16_t start = mode == HallPressureMode::FullRange ? 0 : damper_start;
  const uint16_t end = mode == HallPressureMode::FullRange ? full_end : damper_end;
  if (end <= start || travel16 <= start) return 0;
  if (travel16 >= end) return 65535u;
  const uint32_t span = end-start;
  return (static_cast<uint32_t>(travel16-start)*65535u+span/2u)/span;
}

// Straight lines between the curve's points: a bounded binary search (at most
// five steps for 32 points), then one division. Runs when a pressure value is
// sent, not every frame.
inline __attribute__((always_inline)) uint16_t hallPressureCurve16(uint16_t input, const HallPressureCurve& curve) {
  if (curve.count < 2) return input;
  uint8_t low = 0, high = curve.count - 1u;
  while (high - low > 1u) {
    const uint8_t mid = static_cast<uint8_t>((low + high) >> 1);
    if (input < curve.input[mid]) high = mid; else low = mid;
  }
  const uint32_t span = curve.input[high] - curve.input[low];
  const uint32_t rise = curve.output[high] - curve.output[low];
  return static_cast<uint16_t>(curve.output[low] + ((static_cast<uint32_t>(input - curve.input[low]) * rise + span / 2u) / span));
}

// Per-frame Q16 coefficient for a smoothing time constant (0 = none). Core 0 only.
inline uint32_t hallPressureSmoothingAlpha(uint32_t time_us) {
  if (!time_us) return 65536u;
  const float alpha = 1.f - expf(-static_cast<float>(kHallNominalFramePeriodUs) / static_cast<float>(time_us));
  const long q16 = lroundf(alpha * 65536.f);
  return q16 < 1 ? 1u : q16 > 65536 ? 65536u : static_cast<uint32_t>(q16);
}

// Sensor smoothing. A one-pole low-pass on a held key's linear pressure, run
// every scanner frame before the response curve: it removes Hall noise and
// keeps resolution below one ADC count. State is Q16; alpha is Q16 with 65536
// meaning no smoothing. This is the only noise filter on pressure; the audio
// engines separately ramp the 8 ms sent steps (src/synth/pressure_step.h).
inline __attribute__((always_inline)) uint32_t hallPressureSmooth(uint32_t state_q16, uint16_t input, uint32_t alpha_q16) {
  const int64_t difference = (static_cast<int64_t>(input) << 16) - static_cast<int64_t>(state_q16);
  return static_cast<uint32_t>(static_cast<int64_t>(state_q16) + ((difference * alpha_q16) >> 16));
}
inline __attribute__((always_inline)) uint16_t hallPressureSmoothed16(uint32_t state_q16) {
  const uint32_t rounded = (state_q16 >> 16) + ((state_q16 >> 15) & 1u);
  return rounded > 65535u ? 65535u : static_cast<uint16_t>(rounded);
}

// Raw damper movement remains usable above the physical-travel LUT ceiling.
inline __attribute__((always_inline)) uint16_t hallDamperEndAdc(uint16_t firm, uint16_t scale) {
  return (static_cast<uint32_t>(firm)*scale + 32767u)/65535u;
}
inline __attribute__((always_inline)) uint16_t hallDamperRawPressure16(uint16_t raw, uint16_t baseline,
    int8_t polarity, uint16_t start, uint16_t end) {
  if (end <= start || end-start < 32) return 0;
  int32_t delta = polarity < 0 ? static_cast<int32_t>(baseline)-raw : static_cast<int32_t>(raw)-baseline;
  if (delta <= start) return 0;
  if (delta >= end) return 65535;
  const uint32_t span = end-start;
  return (static_cast<uint32_t>(delta-start)*65535u+span/2)/span;
}
