#pragma once
#include <Arduino.h>

// Charger GPIO, bounded bench controls, and leased automatic charging.
namespace BatteryWake {
constexpr uint32_t kCurrentSettleMs = 20;
constexpr uint32_t kPulseMs = 500;
constexpr uint32_t kRecoveryCooldownMs = 30000;
constexpr uint32_t kLeaseMs = 30000;
bool active();
bool automaticActive();
bool recoveryPulsing();
void authorize(unsigned mode);
void automaticService(bool valid, uint16_t mv, bool gaugeMissing);
void begin();
void stop();
void status(Stream& out);
void charge(bool high, Stream& out);
void chargeMa(uint16_t ma, Stream& out);
void service(Stream& out);
void pulse(Stream& out);
}
