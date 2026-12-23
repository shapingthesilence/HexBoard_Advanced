#pragma once
#include <cstdint>
#include <cstring>
#include "alerts.h"

// The synth stopped without being asked to: what to tell the player, and
// whether to start it again. No hardware here; SynthOutput owns the one State.
namespace SynthRecovery {
// The numbers are part of Alerts' codes: append only.
enum class Cause : uint8_t { None, Link, Short, Heat, Power, Codec, Other, Load };
// audio_output_test.cpp's reasons. Anything the output did not name is the link:
// audio reports "running" or a lease end when only the exchange was lost.
inline Cause cause(const char* reason) {
  const auto is = [reason](const char* s) { return !strcmp(reason, s); };
  if (is("output_short")) return Cause::Short;
  if (is("output_overtemperature")) return Cause::Heat;
  if (is("output_power_or_protection") || is("route_power_timeout")) return Cause::Power;
  if (is("dac_lost") || is("headset_read") || is("route_drivers") || is("route_unmute") ||
      is("route_mute") || is("volume_write") || is("driver_config") || is("dac_enable")) return Cause::Codec;
  if (is("renderer_failed") || is("clock_config")) return Cause::Other;
  return Cause::Link;
}
// The output protected itself: only the player starts it again. The power
// flags also drop when a driver shuts itself down on a short.
inline bool protective(Cause c) { return c == Cause::Short || c == Cause::Heat || c == Cause::Power; }
// At most 21 characters, for the display.
inline const char* text(Cause c) {
  switch (c) {
    case Cause::Short: return "Synth off: short";
    case Cause::Heat: return "Synth off: too hot";
    case Cause::Power: return "Synth off: power";
    case Cause::Codec: return "Synth off: audio chip";
    case Cause::Link: return "Synth off: link lost";
    case Cause::Other: return "Synth off: audio";
    case Cause::Load: return "Synth off: load error";
    default: return "Synth off";
  }
}
constexpr unsigned kAttempts = 3;
constexpr uint32_t kDelayMs[kAttempts] = {300, 2000, 5000};
constexpr uint32_t kStableMs = 60000; // Playing this long forgets earlier attempts.
constexpr uint32_t kAskMs = 1000;     // An audio board that answers does so far sooner.

enum class Stage : uint8_t { Idle, Ask, Asking, Wait };
struct State {
  Stage stage = Stage::Idle;
  Cause cause = Cause::None;   // The latest unasked stop; kept for the status report.
  bool stopped = false;        // That stop still stands.
  bool restarting = false;     // The start now running is ours.
  uint8_t attempts = 0;
  uint32_t at = 0, playingSince = 0, stops = 0;
  char reason[32] = "none";

  void tell(uint8_t outcome) const { Alerts::post(uint8_t(outcome + uint8_t(cause))); }
  void fault(uint32_t now, Cause from = Cause::Link) {
    if (attempts && !restarting && playingSince && now - playingSince >= kStableMs) attempts = 0;
    ++stops; stopped = true; restarting = false; cause = from; playingSince = 0;
    strcpy(reason, from == Cause::Load ? "sound_load" : "link");
    stage = Stage::Ask; at = now;
  }
  // A sound's load, preview or restore ended with the synth off, and the player
  // had it on. A stop already being handled keeps its own cause.
  void loadFailed(uint32_t now) { if (stage == Stage::Idle) fault(now, Cause::Load); }
  // The audio board's own account, or null when it gave none.
  void answer(const char* named, uint32_t now) {
    if (named && *named) {
      const Cause c = SynthRecovery::cause(named);
      if (c != Cause::Link) { cause = c; strncpy(reason, named, sizeof(reason) - 1); reason[sizeof(reason) - 1] = 0; }
    }
    wait(now);
  }
  void wait(uint32_t now) {
    if (protective(cause) || attempts >= kAttempts) { stage = Stage::Idle; tell(Alerts::SynthStopped); return; }
    stage = Stage::Wait; at = now + kDelayMs[attempts];
  }
  // Other work took the audio link: start again only once it has been quiet.
  void defer(uint32_t now) {
    if (restarting) { restarting = false; wait(now); return; } // Our own start was cut short.
    if (stage == Stage::Asking || stage == Stage::Ask) wait(now);
    else if (stage == Stage::Wait) at = now + kDelayMs[attempts < kAttempts ? attempts : kAttempts - 1];
  }
  bool due(uint32_t now) const { return stage == Stage::Wait && int32_t(now - at) >= 0; }
  void starting() { ++attempts; restarting = true; stage = Stage::Idle; }
  // Every start's end, ours or the player's.
  void started(bool live, uint32_t now) {
    const bool ours = restarting;
    restarting = false;
    if (live) { if (ours && stopped) tell(Alerts::SynthRestarted); stopped = false; stage = Stage::Idle; playingSince = now ? now : 1; if (!ours) attempts = 0; }
    else if (ours && stopped) wait(now);
  }
  // Whether a sound job that ends with the synth off leaves it as the player had
  // it: a restore returns to what was there before the preview.
  bool expected(bool running, bool restore, bool ranBefore) const { return restore ? ranBefore : running || stopped; }
  // Someone asked for the synth to be off.
  void cancel() { stage = Stage::Idle; stopped = restarting = false; attempts = 0; }
};
}
