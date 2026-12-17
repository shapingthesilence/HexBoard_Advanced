#pragma once
#include <Arduino.h>
#include "synth_output.h"
#include "web_control.h"

// Core 0. Sketchbook playback uses the sound, tuning, layout and scale an idea
// was kept with. They are previewed over the player's own setup like the sound
// and content browsers preview: restore() brings the player's setup back and
// keep() makes the idea's setup the player's. A stopped synth is started for the
// idea, on the player's sound if the idea's own cannot load. Writes nothing itself.
namespace SketchSetup {
struct Want {
  SynthOutput::SoundChoice sound;   // Empty: the idea has no sound to load; play the player's.
  // An unsaved sound the idea keeps its own copy of, as it was heard: playing
  // already, it needs no load. Signature 0: none.
  struct Patch { uint32_t signature=0;uint8_t engine=0; } patch;
  WebControl::Setup content;
  bool hasContent=false;            // False: play on the player's tuning and layout.
  // Dynamic JI's switch and its tuning's ratios as the idea was played, for playback
  // only. Its settings are the player's own or come with the sound, as when
  // playing. False: play with the player's.
  bool hasJi=false,jiOn=false;uint8_t jiRatios=0;
};
Want& want();                // The idea for prepare() or keep(), filled in place (core 0 only).
void prepare(uint32_t now);  // Start previewing want()'s setup.
bool loading(uint32_t now);  // Previews still loading (at most kLoadTimeoutMs).
void service(uint32_t now);  // Issues waiting requests and tracks loads.
bool held();                 // A preview stands over the player's setup.
void restore(uint32_t now);  // Bring the player's setup back.
bool keepable(uint32_t now); // No load in flight: want() may be refilled for keep().
const char* keep(uint32_t now); // Make want()'s setup the player's: "" when started, else a notice.
SynthOutput::SoundChoice sound(); // The audible sound, previewed or selected, with its identity once loaded.
const char* takeNotice();    // A preview that could not load, once.
void reset();                // Standby: drop the hold; power-up recalls the stored setup.
constexpr uint32_t kLoadTimeoutMs=20000,kSamplerTimeoutMs=15000;
}
