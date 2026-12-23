#pragma once
#include <stdint.h>
#include "protocol.h"
#include "engine_memory.h"

namespace PhysicalModel {
// One full-period traveling-wave loop/object; displacement pickup samples
// counterpropagating waves. Position and dispersion do not allocate more rings.
constexpr unsigned kDelaySamples = 2048, kBassDelaySamples = 8192, kObjects = 10;
constexpr float kMinimumHz = 6.0f, kMaximumHz = 4200.0f;
// Core 0, output stopped: the workspace and the strings' delay memory. False
// when memory is short. split: the first string the second core renders.
bool begin(unsigned split = 5);
void end();
// The strings as voices. Core 0, between render jobs. pitch is log2 of the
// frequency over 440 Hz and reaches the string through about 10 ms of
// smoothing; a note takes the pitch its string already has.
void pitch(unsigned osc, float log);
void noteOn(unsigned osc, float velocity);
void noteOff(unsigned osc);
void velocity(unsigned osc, float value);  // A legato note changes it without a strike.
void pan(unsigned osc, float value);       // 0 left to 1 right.
void bend(float octaves);                  // Every string.
void level(float amplitude);               // Every string, ahead of the envelope.
bool audible(unsigned osc);
bool anyAudible();
void silence();                            // Every string off at once.
struct Voice { float velocity, pitch, logfreq, amp; uint32_t since, releaseFrames; bool held, audible; };
Voice voice(unsigned osc);                 // Diagnostics and tests.
// One core's share of a block: strings first up to last, into that core's bus.
void render(unsigned first, unsigned last, unsigned core);
// Both cores' buses summed: planar stereo, left then right. Ends the block.
float* mix();
#ifdef HEXBOARD_HOST_TEST
float sixthForTest(float x);
void renderForTest(unsigned osc);                    // One string's block, not mixed.
const float* mixForTest(unsigned osc, const float* left);  // That block's pan and transitions over a given left pickup.
#endif
uint32_t collisions();
void panic();
void resetControls(); // Explicit silent preset replacement; retains delay memory.
void mono(bool enabled);
float glideOffset(unsigned osc);
float pitchOffset(unsigned osc); // Pitch knob and its routes: log2 offset, read only between render jobs.
float springValue(unsigned osc); // Mod Spring as this note last saw it.
void glide(unsigned osc,float fromLog,float toLog,MonoSynth::Config config,bool fresh);
void retune(unsigned osc,float fromLog,float toLog,unsigned ms); // Dynamic JI.
void reuseVoice(unsigned osc); // Arm a one-block output transition before the next note starts.
void retireVoice(unsigned osc); // One output-only fade block, no old physics tail.
void modSetting(unsigned id,uint16_t value);
// One connection: a Physical source (Modulation::fromPhysical) up to
// expression and its depth word. The rest are settings.
void connect(unsigned id,unsigned source,int32_t word);
void motion(float x,float y);
void controller(float joystick,float expression);
void pressure(unsigned osc, uint16_t value, bool landing = false);
void releaseVelocity(unsigned osc, uint8_t velocity);
void parameter(unsigned id, float value);
void beginPreset();
void commitPreset();
bool presetStaging();
void effectsBusy(bool busy);
bool renderTime(uint32_t microseconds);  // True if the block used the reduced sample tier.
unsigned qualityTier();
uint32_t shedTails();
unsigned beginBlock(); // Prepare shared attenuation and report active voice slots.
// Kernel image for the selected exciter (see EngineMemory::PhysicalExciter).
// Core 0, between render jobs: exciterDue() fades sounding voices when the
// patch needs another image and reports when to silence them and load it.
EngineMemory::PhysicalExciter neededExciter();
EngineMemory::PhysicalExciter exciter();
bool exciterDue(bool audible,bool now=false); // now: a note is starting
void loadExciter();
uint32_t exciterLoads();
float normalizationGain();
float outputLevel(); // The Level knob, 0 to 1: output only, never feedback.
uint32_t pinHits();
uint32_t wanderBlocks();
uint32_t memoryBytes();
unsigned delayAllocations();
// Voice stealing (VoiceSteal): fade a sounding object out over frames; the
// slot's waiting note starts once stealFinished(). Core 0, between render jobs.
void stealFade(unsigned osc,unsigned frames);
bool stealFinished(unsigned osc);
float voiceLevel(unsigned osc);  // The object's last output peak.
float attackSeconds();           // The current exciter's attack, for the fade.
void bassVoice(int osc,bool fresh=false); // Called between render jobs.
int bassVoice();
uint32_t bassTransfers();
uint32_t boundedSamples();
uint32_t sampleBlocks();
}
