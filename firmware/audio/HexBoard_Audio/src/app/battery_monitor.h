#pragma once
#include <stdint.h>
namespace BatteryMonitor {
void begin();
void service();
bool busy();
void cancel(); // Yield the shared bus before DAC or explicit diagnostic transactions.
uint32_t packed();
int16_t rate(); // Fresh MAX17048 CRATE bits, or BatteryStatus::kRateUnknown.
}
