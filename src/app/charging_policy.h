#pragma once
#include "../update/power_budget.h"
#include "../update/automatic_charge.h"

namespace ChargingPolicy {
constexpr unsigned automaticInputMa(unsigned source, unsigned ledMa) {
  const unsigned loadBudget = PowerBudget::standbyInputMa(source);
  const unsigned remaining = loadBudget > ledMa ? loadBudget - ledMa : 0;
  const unsigned cap = PowerBudget::standbyReserveMa(source);
  const unsigned available = remaining < cap ? remaining : cap;
  return available / AutomaticCharge::kStepMa * AutomaticCharge::kStepMa;
}
}  // namespace ChargingPolicy
