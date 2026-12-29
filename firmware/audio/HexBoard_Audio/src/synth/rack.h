#pragma once
#include "protocol.h"
#include "modulators.h"
#include "rack_filter.h"
#include "mod_spring_shared.h"
#include "pressure_step_shared.h"
#include "volume_steps.h"
#include "reverb.h"
#include "ensemble.h"
#include "rack_delay.h"
#include <cstddef>
#include <cstdint>
#include "audio_format.h"
#include "delay_line.h"

// Shared ordered FX rack: Distortion, Reverb, Volume Steps, Chorus, Filter,
// Ensemble, EQ, Bitcrusher and Delay, behind an input gain and with global-source
// routing. The rack also carries the output gain the engines apply after it. Physical Strings and wavetable use the
// same instance and code; the selected engine supplies its policy through
// Host. All allocation happens in begin()/end() while output is stopped; the
// rack owns its reverb and chorus delay lines for every engine, and the
// delay's lines in external RAM.
namespace SynthRack {
constexpr unsigned kBlock = SynthAudio::kBlockFrames;
struct Host {
  // Global LFO 1 source configuration; null leaves the LFO source at zero.
  void (*lfo)(Modulators::Config&) = nullptr;
  // Called whenever the active rack changes.
  void (*configured)(const MusicalSpi::FxRack&) = nullptr;
  // Per-block scale for each connection (Wavetable's matrix); false or null
  // leaves every connection at its depth.
  bool (*scale)(float (&)[SynthFx::kTargets][SynthFx::kSources], const Modulation::Sources& sources) = nullptr;
  // The LFOs the scale reads (bit 0 LFO 1, bit 1 LFO 2), so they run with no
  // LFO connection.
  unsigned (*scaleLfo)() = nullptr;
  // Global LFO 2 configuration; null leaves LFO 2 at zero.
  void (*lfo2)(Modulators::Config&) = nullptr;
};
struct Telemetry {
  uint32_t fxBlocks = 0, rejected = 0; float fxInputPeak = 0, fxPeaks[SynthFx::kEffects] = {};
};
struct State {
  Host host;
  MusicalSpi::FxRack activeFx, stagedFx, pendingFx;
  bool fxStaging = false, fxPending = false;
  float rackGain = 1, outputGain = 1, chorusPhase = 0, fxSmoothed[MusicalSpi::kFxRows][MusicalSpi::kFxParameters] = {};
  float eq[2][8] = {};     // Per channel: two states for each of the four bands.
  float crush[2][2] = {};  // Per channel: the held sample and the hold phase.
  // What every connection in the rack reads. It runs once for all the notes,
  // so only the global sources are ever filled in (SynthFx::sourceOf).
  Modulation::Sources sources;
  float lfoPhase = 0, lfo2Phase = 0; Modulators::State lfo, lfo2;
  RackFilter::State filter; VolumeSteps::State volumeSteps;
  SynthReverb::State reverb;
  RackDelay::State delay;
  SynthDelay::Line* chorus[2] = {};
  float* ensembleRing = nullptr; float ensemblePhase[4] = {};
  SynthEnsemble::Ensemble<2> ensemble2; SynthEnsemble::Ensemble<4> ensemble4;
  // The chorus's dry copy, or the delay's past: the two never share a run.
  union { Fixed::Sample fxDry[kBlock * 2] = {}; float delayWet[kBlock * 2]; };
  Fixed::Sample chorusMod[kBlock] = {};
  Telemetry stats;
  bool ownsMemory = false, borrowsRoom = false;
};
// memory: optional caller-owned storage of at least sizeof(State) (Physical's
// fixed effects slot). Otherwise the rack allocates its own state.
// delayLines: whether the Delay gets its lines in external RAM. An engine that
// needs that memory for itself (Sampler's page cache) starts the rack without
// them: a Delay in the order then passes its input through.
// room: a reverb network the engine already holds (Sampler's Room). The rack's
// Reverb then plays through it instead of a second one; the engine leaves it
// alone while reverbActive().
bool begin(const Host& host, State* memory = nullptr, bool delayLines = true, SynthReverb::State* room = nullptr);
void end();
bool ready();
// What Sampler's output stage does with this block. 0: pass it by, because
// nothing is in the order, no change is fading in or out and the output gain is
// at unity, so the block would come back untouched. 1: process it. 2: process
// it, and the rack's Reverb is playing through the borrowed room.
// It lives in Sampler's image: the rack's own image keeps its size, and with
// it the place of every image that follows the rack.
unsigned samplerUse();
// The rack's input gain for Sampler's joined bus. The other engines apply it to
// each voice from the voice's own sources; Sampler has the global ones only.
float samplerInputGain();
// Fx* events stage and commit the rack (returns true when consumed). Tilt,
// PerformanceInput and Rock (Mod Spring's motion) update the global sources
// and return false so the engine still receives them.
bool event(const MusicalSpi::Event& e);
void reset();         // Preset change: default rack, no tails.
void panic();         // Silence every effect tail; keeps the active rack.
// After the engine is installed: apply the active rack to the host. mask is a
// diagnostic initial order, one bit per effect id-1.
void start(unsigned mask = 0);
// Planar stereo block in place (left then right), len == kBlock.
void process(Fixed::Sample* samples, unsigned len);
// The same for an engine's float bus: converted at the rack and back.
void process(float* left, float* right, unsigned frames);
const MusicalSpi::FxRack& active();
// The active rack's output gain: the engine's output stage applies it after
// the rack (and after Wavetable's dry sub), ahead of the limiter.
float outputGain();
Telemetry telemetry();
// Runs of channel-independent effects split left/right across both audio
// cores (default). Off keeps the whole rack on core 0, for A/B measurement.
void split(bool enabled);
// The performance clock's tempo in tenths of a BPM, for the delay's divisions.
void tempo(unsigned bpm10);
}
