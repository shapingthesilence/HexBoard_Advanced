#pragma once
#include <stddef.h>
#include <stdint.h>
#include "../synth/protocol.h"
#include "audio_format.h"
#include "engine_telemetry.h"
#include "physical_engine.h"

namespace SynthEngine {
// The audio processor's instruments. One is prepared at a time; this loads
// its code and routes preparation, events and rendering to it.
enum class Sound : uint8_t { None, Physical = 6, Sampler, Wavetable };
constexpr unsigned kSampleRate = SynthAudio::kSampleRate, kBlockFrames = SynthAudio::kBlockFrames;
// Core 0, output stopped. refill keeps the output fed during long loads.
bool prepare(Sound sound, void (*refill)() = nullptr);
using Preparation = PhysicalEngine::Preparation;  // Physical Strings' start, timed.
Preparation preparation();
void memoryForNextPrepare(unsigned taps);
void effectsForNextPrepare(unsigned mask); // diagnostic budget: clip/reverb/LFO/chorus/echo, bit 5 PSRAM
// Core 0 only, after the output adapter stops submitting render blocks.
void stop();
bool ready();
Sound sound();
const char* name();
// One block: stereo, signed 24 bits in 32-bit I2S words. Null until prepared.
const int32_t* render();
void event(const MusicalSpi::Event& event);
void panic();
void resetForPreset(); // Silent reuse of allocated voices/FX before full replacement.
unsigned heldVoices();
void worker(); // Audio core 1, or a host worker thread; one bounded job per call.
uint32_t allocationCount();
Telemetry telemetry();
}
