#pragma once
#if __has_include("mod_spring.h")
#include "mod_spring.h"
#else
#include "../../../../../src/synth/mod_spring.h"
#endif

// The sound's one Mod Spring on the audio processor. The rack resolves the
// settings whenever its values change and advances the motion spring (Rock or
// Shake) every fourth block; with Pressure each voice keeps its own state
// and advances it with this configuration. Core 0 writes between blocks.
namespace ModSpring {
struct Shared {
  Config config;
  State state;      // Motion spring, one for every voice and the rack.
  float motion=0;   // Rock or Shake from main, -1..1, whichever the sound follows.
  uint8_t block=0;
};
inline Shared shared;
inline bool perNote(){return shared.config.input==Pressure;}
// Every fourth block, offset by voice so the springs do not all land together.
inline bool due(unsigned voice){return ((shared.block+voice)&3)==0;}
}
