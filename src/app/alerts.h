#pragma once
#include <cstdint>

// The error pop-up: anything on core 0 calls Alerts::post(code), and the
// display shows the code's two lines and its number over any page for a few
// seconds. Players quote the numbers, so they are permanent: add new ones at
// the end of a group or in a new one, and never reuse or renumber.
namespace Alerts {
enum Code : uint8_t {
  None = 0,
  // The synth stopped by itself and stays off: 10 + SynthRecovery::Cause.
  SynthStopped = 10,
  // The same, and it plays again: 20 + SynthRecovery::Cause.
  SynthRestarted = 20,
};
struct Entry { uint8_t code; const char* title; const char* detail; }; // At most 17 characters each.
inline constexpr Entry kEntries[] = {
  {11, "Synth stopped", "Audio link lost"},
  {12, "Synth stopped", "Output short"},
  {13, "Synth stopped", "Too hot"},
  {14, "Synth stopped", "Output power lost"},
  {15, "Synth stopped", "Audio chip lost"},
  {16, "Synth stopped", "Audio error"},
  {17, "Synth stopped", "Sound load failed"},
  {21, "Synth restarted", "Audio link lost"},
  {22, "Synth restarted", "Output short"},
  {23, "Synth restarted", "Too hot"},
  {24, "Synth restarted", "Output power lost"},
  {25, "Synth restarted", "Audio chip lost"},
  {26, "Synth restarted", "Audio error"},
  {27, "Synth restarted", "Sound load failed"},
};
inline const Entry& entry(uint8_t code) {
  static constexpr Entry unknown{0, "Error", ""};
  for (const auto& e : kEntries) if (e.code == code) return e;
  return unknown;
}
// The latest one; a new serial for each post, the same code again included.
struct State { uint8_t code = None, serial = 0; };
inline State latest;
inline void post(uint8_t code) { latest.code = code; ++latest.serial; }
}
