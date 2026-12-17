#pragma once
#include <stdint.h>

// Curves use micrometers/second: 1000 units = 1 mm/s. Travel16 spans 4 mm.
static constexpr uint32_t kHallCurveMinSpeed = 1;
static constexpr uint32_t kHallCurveMaxSpeed = 4000000;
static constexpr uint32_t kHallCurveSpeedGap = 100; // 0.1 mm/s between points.
// A response curve is a table of up to 32 points joined by straight lines in
// speed. Sync draws a curve from 4-8 points on a logarithmic speed axis and
// sends it as this denser table, so the board never computes a logarithm.
static constexpr uint8_t kHallResponseCurvePointMin = 4;
static constexpr uint8_t kHallResponseCurvePointMax = 32;

// Core 0 precomputes distance * 1e6 for the frame-latched scanner config.
inline uint32_t hallSpeedNumerator(uint16_t distance16) {
  return (static_cast<uint64_t>(distance16) * 4000000000ull + 32767u) / 65535u;
}
inline __attribute__((always_inline)) uint32_t hallAverageSpeed(uint32_t numerator, uint32_t elapsed_us) {
  // Sub-microsecond crossing intervals round to zero; a positive span saturates.
  return elapsed_us ? numerator / elapsed_us : (numerator ? UINT32_MAX : 0);
}
