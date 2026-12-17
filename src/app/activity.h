#pragma once
#include <stdint.h>

// What is occupying the instrument right now. Each module names the entries
// that exclude its own work, so every admission check and every busy notice
// reads the same facts. Core 0 only.
namespace Activity {
// In notice order: the lowest set bit is the one a player is told about.
enum : uint16_t {
  PoweringOff  = 1u << 0,  // Power-off or battery shutdown in progress.
  KeyWizard    = 1u << 1,  // On-device key calibration.
  KeyCapture   = 1u << 2,  // Hall calibration capture, from the device or Sync.
  Lab          = 1u << 3,  // Sync calibration lab.
  SyncSession  = 1u << 4,  // Sync holds a delegated session.
  SyncTransfer = 1u << 5,  // A Sync transfer, preview batch or library read.
  SettingsSave = 1u << 6,  // An explicit settings save is queued.
  ContentWork  = 1u << 7,  // A tuning, layout or scale is loading or resolving.
  SamplerWork  = 1u << 8,  // Sampler library refresh, selection or load.
  PresetJob    = 1u << 9,  // A preset load, save or catalog read.
  SynthSwitch  = 1u << 10, // An engine start, stop or switch is queued.
  PresetEdit   = 1u << 11, // Sync is editing the preset library.
  Preview      = 1u << 12, // A sound preview is held over the player's sound.
};
// Sync and library work, which excludes calibration, saves and synth maintenance.
constexpr uint16_t kLibrary = Lab | SyncSession | SyncTransfer | SettingsSave | ContentWork | SamplerWork;
uint16_t active();
inline bool idle(uint16_t blocking) { return !(active() & blocking); }
// OLED text, at most 21 characters, for the lowest set bit; "" for none.
const char* notice(uint16_t activities);
}
