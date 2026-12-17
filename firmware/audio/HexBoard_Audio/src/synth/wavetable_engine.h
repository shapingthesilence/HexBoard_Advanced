#pragma once
#include "protocol.h"
#include "wavetable_patch.h"
#include "audio_format.h"
#include <cstdint>

// Wavetable instrument: eight held voices plus two release tails, rendered on
// both audio cores. Shares the sampler's dual-core job, the shared lookahead
// limiter, Physical Strings' envelope/LFO modulators and the rack's stereo TPT
// filter.
namespace WavetableEngine {
constexpr float kMinimumHz=1.f, kMaximumHz=18000.f;
constexpr unsigned kHeld = 8, kVoices = 10, kCopies = 7, kFrames = 16, kBlockFrames = SynthAudio::kBlockFrames;
using AttackLoader=bool (*)(int16_t*,unsigned,unsigned&,uint32_t&,void (*)());
void attackLoader(AttackLoader); // Storage owner supplies immutable PCM during muted preparation.
bool readAttack(unsigned frames,uint32_t crc,unsigned offset,uint8_t*,unsigned bytes);
// Four frames of the resident table from `first`, each as 32 signed bytes: main's editor draws them.
bool readShape(uint32_t crc,unsigned first,uint8_t* bytes);
// An attack's peaks, MusicalSpi::kAttackShapeColumns of them, for the pickers'
// picture: a built-in (shape 0-2) or the resident recording (3) as it was
// recorded, before its fades. Edit-time only: one pass over the recording.
bool readAttackShape(unsigned shape,unsigned descriptor,uint32_t crc,uint8_t* bytes);
bool reloadAttack(void (*refill)()=nullptr); // Workers idle, old notes cleared.
void bakeAttack(); // Core 0 between blocks: the held sound's attack fades into the playing copy.
struct BakeTiming {uint32_t lastUs=0,maxUs=0,frames=0,count=0;};
extern BakeTiming bakeTiming; // Bench: the last bake's cost (audio bake).
bool begin(void (*refill)() = nullptr); // Core 0, renderer stopped: allocate and prepare tables.
void stop();           // Core 0, output stopped, workers idle.
bool ready();
bool stageTable(uint32_t crc,void (*refill)()); // Core 0, old table remains in SRAM.
bool resumeTable(uint32_t crc,void (*refill)()); // Core 0, rendering paused.
void panic();
void worker();         // Audio core 1.
void event(const MusicalSpi::Event& event);
using Rack = void (*)(float* left,float* right,unsigned frames);
// Stereo signed 24-bit samples in 32-bit words. outputGain is the rack's
// output gain, applied after the rack and the dry sub.
const int32_t* render(Rack rack = nullptr, float outputGain = 1);
// The rack's hooks for the matrix: per-connection scale factors from the
// global sources (false when no modifier is on a rack connection), and
// the LFOs those modifiers read (bit 0 LFO 1, bit 1 LFO 2).
bool rackScale(float (&scale)[SynthFx::kTargets][SynthFx::kSources], const Modulation::Sources& sources);
unsigned rackLfo();
unsigned held();
unsigned heldLimit();
// Patch edits apply at the next block; persists across stop/begin.
WavetableSynth::Patch& patch();
struct Telemetry {
  uint32_t notes = 0, rejected = 0, steals = 0, shed = 0, heldPeak = 0, activePeak = 0, blocks = 0;
  uint32_t renderMaxUs = 0, core0MaxUs = 0, core1MaxUs = 0, mixMaxUs = 0, levelChanges = 0, limitedBlocks = 0;
  uint32_t tuningRevision = 0, tuningSteps = 12, attackFrames=0, attackCrc=0;
  uint32_t tableBytes = 0, workBytes = 0, prepareMs = 0; float limiterMinimumGain = 1;
};
Telemetry telemetry();
#ifdef HEXBOARD_HOST_TEST
void simulateRenderUs(uint32_t us);  // Host renders are fast: drive the overload governor.
#endif
}
