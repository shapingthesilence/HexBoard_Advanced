#pragma once
#include <stdint.h>
#include "../update/power_budget.h"
namespace ChargeCurrent {
// The charge current this board sets for a PWM duty, and the reverse.
inline float estimateMa(uint16_t duty) {
  const float conductance = 1.0f/18000 + 1.0f/7500 + 1.0f/2700;
  const float node = (0.998f/18000 + (3.3f*duty/4095)/7500) / conductance;
  return (0.998f-node)/18000 * (40000/0.998f) * 1000;
}
inline uint16_t dutyForMa(uint16_t ma) {
  const float zero = estimateMa(0), full = estimateMa(4095);
  if (ma >= zero) return 0;
  if (ma <= full) return 4095;
  return uint16_t((zero-ma)*4095/(zero-full) + 0.999f); // Round toward lower current.
}
inline uint16_t cellMa(unsigned inputMa, uint16_t cellMv) {
  if (cellMv < 2800 || cellMv > 4250) return 0;
  // Keep the USB voltage/efficiency envelope below measured bench conditions.
  // Allow for the cell rising between fuel-gauge updates.
  uint32_t ma = uint32_t(inputMa) *
    PowerBudget::kChargeInputMv * PowerBudget::kChargeEfficiencyPct /
    (uint32_t(cellMv + PowerBudget::kCellMarginMv) * 100);
  const unsigned limit = PowerBudget::kMaxChargeCellMa;
  if (ma > limit) ma = limit;
  ma = ma/50*50;
  return ma >= PowerBudget::kMinChargeCellMa ? ma : 0;
}
inline uint16_t standbyMa(uint16_t sourceMa, uint16_t cellMv) {
  return cellMa(PowerBudget::standbyReserveMa(sourceMa),cellMv);
}
}
