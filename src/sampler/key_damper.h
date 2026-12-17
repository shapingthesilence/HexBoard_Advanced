#pragma once
#include <cstdint>

namespace Sampler {
// Key depression from rest, in hundredths of a millimeter.
constexpr unsigned kDamperContactMm100=240, kDamperSeatedMm100=80;
// Inline so per-frame damper tracking on core 0 stays in SRAM.
__attribute__((always_inline)) constexpr uint16_t keyDamperLift(unsigned depth){
  if(depth>=kDamperContactMm100)return 65535;
  if(depth<=kDamperSeatedMm100)return 0;
  return (depth-kDamperSeatedMm100)*65535/(kDamperContactMm100-kDamperSeatedMm100);
}
}
