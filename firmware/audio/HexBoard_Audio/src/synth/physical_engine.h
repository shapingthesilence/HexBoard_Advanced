#pragma once
#include <cstdint>
#include "protocol.h"
#include "audio_format.h"
#include "engine_telemetry.h"

// Physical Strings: eight held notes and two release tails, one string each,
// half on each audio core, through the string Body, the shared rack and the
// shared limiter. SynthEngine selects it; EngineMemory holds its code and
// workspace while it is selected.
namespace PhysicalEngine {
constexpr unsigned kBlockFrames = SynthAudio::kBlockFrames, kSampleRate = SynthAudio::kSampleRate;
constexpr unsigned kHeldVoices = 8, kVoiceSlots = 10;
// Core 0, output stopped, Physical's code loaded. False leaves nothing allocated.
bool begin(void (*refill)() = nullptr);
void stop();
bool ready();
void panic();
void resetForPreset();  // Silent: default sound and empty rack, strings and memory kept.
void event(const MusicalSpi::Event& event);
// One block: stereo, signed 24 bits in 32-bit I2S words. Null until begun.
const int32_t* render();
unsigned held();
struct Preparation { uint32_t setupUs=0,warmupUs=0,finalizeUs=0,warmupBlocks=0,warmupAllocations=0; };
Preparation preparation();
void telemetry(SynthEngine::Telemetry& result);
// Bench settings for the next begin: taps on a long PSRAM ring, and effects
// placed in the rack from the start (one bit per effect id-1).
void memoryForNextBegin(unsigned taps);
void effectsForNextBegin(unsigned mask);
#ifdef HEXBOARD_HOST_TEST
// The output stage alone: a planar stereo block through the Body, rack and limiter.
const int32_t* outputForTest(float* samples);
#endif
}
