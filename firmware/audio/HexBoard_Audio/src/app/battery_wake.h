#pragma once
#include <Arduino.h>

// Charger GPIO, bounded bench controls, and leased automatic charging.
namespace BatteryWake {
constexpr uint32_t kCurrentSettleMs = 20;
constexpr uint32_t kPulseMs = 500;
// A protector does not always close on its first pulse, so they repeat. The gap
// leaves BatteryMonitor time to tell a woken cell from charged capacitors.
constexpr uint32_t kRecoveryCooldownMs = 15000;
constexpr uint32_t kLeaseMs = 30000;
bool active();
bool automaticActive();
bool recoveryPulsing();
void authorize(unsigned mode);
void automaticService(bool valid, uint16_t mv, bool needsWake);
void begin();
void stop();
void status(Stream& out);
void charge(bool high, Stream& out);
void chargeMa(uint16_t ma, Stream& out);
void service(Stream& out);
void pulse(Stream& out);
}
