#include "linearization_lut.h"

#include <stddef.h>
#include <pico.h>
#if defined(ARDUINO_ARCH_RP2040)
#define HEXBOARD_LUT_RAM __attribute__((section(".time_critical.hexboard_travel_lut")))
#else
#define HEXBOARD_LUT_RAM
#endif

namespace {

struct LutPoint {
  uint16_t delta;
  uint16_t travel16;
};

// Initial global profile.
// Values are median rest-relative ADC deltas from five measured keys at 0.2 mm steps.
// The bottom damper region starts near 3.4 mm; the last 0.4 mm is provisional.
// SRAM: per-frame damper tracking reads it on core 0 without XIP.
static const LutPoint kDeltaToTravel[] HEXBOARD_LUT_RAM = {
  {0u, 0u},        // 0.0 mm
  {18u, 3277u},    // 0.2 mm
  {38u, 6554u},    // 0.4 mm
  {58u, 9830u},    // 0.6 mm
  {82u, 13107u},   // 0.8 mm
  {109u, 16384u},  // 1.0 mm
  {139u, 19660u},  // 1.2 mm
  {173u, 22937u},  // 1.4 mm
  {212u, 26214u},  // 1.6 mm
  {256u, 29491u},  // 1.8 mm
  {305u, 32768u},  // 2.0 mm
  {360u, 36044u},  // 2.2 mm
  {427u, 39321u},  // 2.4 mm
  {498u, 42598u},  // 2.6 mm
  {590u, 45874u},  // 2.8 mm
  {687u, 49151u},  // 3.0 mm
  {818u, 52428u},  // 3.2 mm
  {965u, 55705u},  // 3.4 mm, approximate damper start
  {1126u, 58982u}, // 3.6 mm
  {1262u, 62258u}, // 3.8 mm
  {1319u, 65535u}, // 4.0 mm, provisional firm-bottom value
};

static constexpr size_t kPointCount = sizeof(kDeltaToTravel) / sizeof(kDeltaToTravel[0]);
static constexpr uint16_t kFullTravelMm100 = 400u;
static constexpr uint16_t kDamperStartDelta = 965u;
static constexpr uint16_t kDamperStartTravel = 55705u;

uint16_t __not_in_flash_func(interpolateTravel)(uint16_t delta, const LutPoint& lo, const LutPoint& hi) {
  const uint16_t delta_span = static_cast<uint16_t>(hi.delta - lo.delta);
  if (delta_span == 0) {
    return hi.travel16;
  }

  const uint32_t pos = static_cast<uint32_t>(delta - lo.delta);
  const uint32_t travel_span = static_cast<uint32_t>(hi.travel16 - lo.travel16);
  return static_cast<uint16_t>(lo.travel16 + ((pos * travel_span + (delta_span / 2u)) / delta_span));
}

}  // namespace

namespace HallLinearization {

const char* profileName() {
  return "hexcal_median_v1";
}

uint16_t travel16ToAdcDelta(uint16_t travel) {
  for (size_t i=1; i<kPointCount; ++i) if (travel <= kDeltaToTravel[i].travel16) {
    const auto& lo = kDeltaToTravel[i-1]; const auto& hi = kDeltaToTravel[i];
    const uint32_t span = hi.travel16-lo.travel16;
    return lo.delta + ((static_cast<uint32_t>(travel-lo.travel16)*(hi.delta-lo.delta)+span/2)/span);
  }
  return kDeltaToTravel[kPointCount-1].delta;
}
uint16_t __not_in_flash_func(adcDeltaToTravel16)(uint16_t delta) {
  if (delta <= kDeltaToTravel[0].delta) {
    return kDeltaToTravel[0].travel16;
  }

  for (size_t i = 1; i < kPointCount; ++i) {
    if (delta <= kDeltaToTravel[i].delta) {
      return interpolateTravel(delta, kDeltaToTravel[i - 1u], kDeltaToTravel[i]);
    }
  }

  return kDeltaToTravel[kPointCount - 1u].travel16;
}

uint16_t __not_in_flash_func(travel16ToMm100)(uint16_t travel16) {
  return static_cast<uint16_t>(
    (static_cast<uint32_t>(travel16) * kFullTravelMm100 + 32767u) / 65535u
  );
}

uint16_t adcDeltaToMm100(uint16_t delta) {
  return travel16ToMm100(adcDeltaToTravel16(delta));
}

uint16_t damperStartDeltaAdc() {
  return kDamperStartDelta;
}

uint16_t damperStartTravel16() {
  return kDamperStartTravel;
}

}  // namespace HallLinearization
