#pragma once
#include <Arduino.h>
#include "battery_policy.h"
namespace PowerControl {
void begin();
// Sleep, lights and Dynamic JI from the saved preferences: at start, and once
// they go back to their defaults.
void applyPreferences();
void service();
void status(Stream& out);
void manualChargeOverride();
// Auto-sleep length from LedPower::kSleepMinutes; 0 never sleeps.
bool setSleepMinutes(unsigned minutes);
// Enable default USB automatic charging; async grants expire after one second.
void startUsbCharging();

// Power page settings apply at once and share the user-settings save schedule.
const BatteryPolicy::Settings& settings();
void setSettings(const BatteryPolicy::Settings& settings);
bool settingsStored(); // Flash already holds the current settings.
bool poweringOff();      // A power-off or depleted shutdown is in progress.
bool storageAvailable(); // Admission for an explicit main flash write that does not record the sound.
bool flashAvailable(); // storageAvailable() and no sound preview held: settings and startup saves.
bool saveLabChoice(); // Writes pending settings from Sync's calibration lab, which blocks the background write while open.
bool saveSettings();   // Immediate write for bench use.
bool chargeHeld();     // The charge limit is withholding automatic charging.
bool batteryPowered(); // Running from the cell: USB has been absent for two seconds.

// Display-only state for DeviceMenu. A new serial asks for that notice's card;
// Drain is the battery losing charge quickly on USB: charging is stopped until
// USB is unplugged, and the card repeats.
// Shutdown stays until the board powers off or USB cancels it. PowerHold is a
// power-button hold on battery that has not reached the off threshold: `since`
// is when its display began, and it ends at since + kPowerHoldShowMs. PowerOff
// is a battery power-off in progress (button or auto sleep) and stays black
// after standby until USB returns or the board powers on; `locked` marks one
// that a completed hold started, whose collapse begins at once.
enum class Notice : uint8_t { None, Warning, Saver, Shutdown, PowerOff, PowerHold, Drain };
struct NoticeState { Notice kind = Notice::None; uint8_t serial = 0; uint32_t since = 0; bool locked = false; };
// A battery hold shows its progress after this much of the two-second press.
constexpr uint32_t kPowerHoldShowMs = 200;
constexpr uint32_t kPowerHoldProgressMs = 2000 - kPowerHoldShowMs;
NoticeState notice();
}
