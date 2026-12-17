#pragma once
#include <stdint.h>

namespace PowerBudget {
// 67 mA board + half of the measured 125 mA OLED maximum + 38 mA speaker.
constexpr unsigned kSystemReserveMa = 168;
constexpr unsigned kChargeInputMv = 4500;
constexpr unsigned kChargeEfficiencyPct = 80;
constexpr unsigned kCellMarginMv = 100;
constexpr unsigned kMaxModeledCellMv = 4250 + kCellMarginMv;
constexpr unsigned kMaxChargeCellMa = 2000;
constexpr unsigned kMinChargeCellMa = 250;
constexpr unsigned kBatteryLoadMa = 2000; // Total at the boosted 5 V rail.
// USB sweep: 98–99 mA black rail and 11.3–11.5 mA per full-scale channel.
// Round up the rail allowance and use 12 mA per channel for the limiter.
constexpr unsigned kLedChannelMa = 12;
constexpr unsigned ledIdleMa(unsigned pixels){return (4*pixels+4)/5;}

constexpr unsigned chargeReserveMa(unsigned cellMa) {
  // Round the worst-case source current up to the next 25 mA.
  constexpr unsigned step = 25 * kChargeInputMv * kChargeEfficiencyPct;
  return (cellMa * kMaxModeledCellMv * 100 + step - 1) / step * 25;
}
// The lowest grant audio turns into charging: 250 mA into the cell, the
// smallest setting of the charge-current network, at the top of the cell range.
constexpr unsigned kMinChargeInputMa = chargeReserveMa(kMinChargeCellMa);
static_assert(kMinChargeInputMa == 325, "Minimum charge input");
constexpr unsigned standbyInputMa(unsigned sourceMa) {
  return sourceMa > kSystemReserveMa ? sourceMa - kSystemReserveMa : 0;
}
constexpr unsigned standbyReserveMa(unsigned sourceMa) {
  const unsigned ceiling = standbyInputMa(sourceMa);
  const unsigned cellLimit = chargeReserveMa(kMaxChargeCellMa);
  return ceiling < cellLimit ? ceiling : cellLimit;
}
}  // namespace PowerBudget
