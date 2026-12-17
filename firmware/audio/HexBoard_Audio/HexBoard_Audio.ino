#include "src/app/audio_bringup.h"

#if !defined(PICO_RP2350) || !PICO_RP2350 || !__PICO_RP2350A
#error "Audio service firmware requires the RP2350A target"
#endif

void setup() { AudioBringup::begin(); }
void loop() { AudioBringup::loop(); }

#include "src/synth/synth_engine.h"
// Core 0 keeps its whole stack for events and storage. Give DSP core 1 its own 8 KiB.
bool core1_separate_stack = true;
bool core1_disable_systick = true;
void setup1() {}
void loop1() { SynthEngine::worker(); }
