#pragma once

#include <stdint.h>

namespace HallLinearization {

const char* profileName();
uint16_t travel16ToAdcDelta(uint16_t travel);
uint16_t adcDeltaToTravel16(uint16_t delta);
uint16_t travel16ToMm100(uint16_t travel16);
uint16_t adcDeltaToMm100(uint16_t delta);
uint16_t damperStartDeltaAdc();
uint16_t damperStartTravel16();

}  // namespace HallLinearization
