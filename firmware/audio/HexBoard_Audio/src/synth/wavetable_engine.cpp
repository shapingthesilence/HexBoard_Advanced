#if defined(ARDUINO_ARCH_RP2040) && defined(__GNUC__)
#pragma GCC optimize("O3")
#endif
#include "wavetable_engine.h"
#include "audio_tuning.h"
#include "hot_path.h"
#include "mod_spring_shared.h"
#include "pressure_step_shared.h"
#include "modulators.h"
#include "output_limiter.h"
#include "rack_filter.h"
#include "rack_input_gain.h"
#include "failure_probe.h"
#include "wavetable_dsp.h"
#include "wavetable_store.h"
#include "wavetable_pitch.h"
#include "wavetable_body.h"
#include "attack_bake.h"
#include <algorithm>
#include "render_job.h"
#ifdef HEXBOARD_HOST_TEST
#include "../../../../../src/synth/voice_selection.h"
#include "../../../../../src/synth/voice_steal.h"
#else
#include "voice_selection.h"
#include "voice_steal.h"
#endif
#include <cassert>
#include <cmath>
#include <cstring>
#include <new>
#ifdef HEXBOARD_HOST_TEST
#include <chrono>
#else
#include <Arduino.h>
#endif
#include "synth_memory.h"

// Placement: renderVoice, renderCore and mixOutput (with every kernel inlined
// via flatten) live in the shared engine kernel slot, copied to SRAM while the
// wavetable is selected. From flash, the ~40 KiB loop thrashed the 16 KiB XIP
// cache on both cores (68% deadline peaks against a 6.5% mean).
#define WAVETABLE_HOT HB_WAVETABLE_HOT __attribute__((noinline, flatten))
// Signal flow per voice: unison wavetable copies (+ warp/sync, level choice)
// + Osc 2/noise/transient -> optional tuned body -> optional drive
// -> stereo TPT filter (can be switched off)
// -> voice level -> voice bus. A sub oscillator bypasses filter and
// the rack on a dry bus. After both cores join: the shared rack, dry sum,
// then the shared one-block lookahead limiter.
namespace {
using namespace WavetableDsp;
using namespace WavetableSynth;
using WavetableEngine::kCopies; using WavetableEngine::kVoices; using WavetableEngine::kFrames;
constexpr unsigned kBlock = WavetableEngine::kBlockFrames, kLevels = WavetableAsset::kLevels, kSineBits = 10;
constexpr float kTop = WavetableAsset::kTopHarmonic;
// Keep a zero interpolation endpoint after each built-in attack reaches
// silence. The pick and mallet envelopes are below one PCM step by the end
// of their spans; breath explicitly ends after 40 ms (1,764 frames).
constexpr unsigned kPickFrames=1824,kMalletFrames=704,kBreathFrames=1792;
constexpr unsigned kTransientLengths[]={kPickFrames,kMalletFrames,kBreathFrames};
constexpr unsigned kTransientOffsets[]={0,kPickFrames,kPickFrames+kMalletFrames};
constexpr unsigned kTransientSamples=kPickFrames+kMalletFrames+kBreathFrames;
constexpr float kRate = 44100.f, kDt = kBlock / kRate, kLimitHz = 24000.f;
// Pressure arrives as 8 ms steps; PressureStep ramps them once per block,
// as slowly as the sound asks (PressureStep::soundStep), before they reach any destination.
constexpr float kVoiceGain = .6f;  // Each voice into the rack at full Level.
// An open low-pass at or below Q 0.5 (the resonance scale's first sixth) is bypassed.
constexpr float kOpenResonance = WavetableSynth::kOpenResonance / 65535.f;
// Unison copies read one table level. It follows the played note, not the
// sharpest copy: 50 cents of detune only moves a copy's top harmonics from
// 24 kHz to 24.7 kHz (aliases at 19.4 kHz), while following the sharpest copy
// dropped the whole voice a level darker partway up the Detune knob.
const float kUnisonGuard = std::exp2(-50.f / 1200.f);   // Aliases of content below 24 kHz land above 20.1 kHz.

uint32_t clockUs() {
#ifdef HEXBOARD_HOST_TEST
  return uint32_t(std::chrono::duration_cast<std::chrono::microseconds>(std::chrono::steady_clock::now().time_since_epoch()).count());
#else
  return time_us_32();
#endif
}

struct TableLevel { const int16_t* data = nullptr; uint32_t stride = 0, bits = 0; };
// Sync level matching: windowed sync is quieter than the plain table by an
// amount that depends on the frame's shape and the slave ratio (a saw at
// ratio 1 loses 9.6 dB). Tables are measured once when loaded.
constexpr unsigned kSyncRatios = 29;                 // Slave ratio 1..8 in quarter steps.
constexpr float kSyncBoostLimit = 4.f;               // At most +12 dB.
struct Voice {
  uint16_t id = 0; uint32_t generation = 0, age = 0, seed = 1;
  bool active = false, held = false, sustained = false, fresh = false;
  int32_t logPitch=0;float pitch = 0, velocity = 0, pressure = 0, pressureTarget = 0, release = 0;
  bool pressureFresh = false;  // The first value after note-on applies at once.
  MonoSynth::Glide glide;
  Modulators::State amp, mod[2];
  ModSpring::State spring;  // This note's Mod Spring, when it follows Pressure.
  float gain = 0, tableGain = 0, subGain = 0, outputGain = 0, frame = 0, spread = 0, level = 0, peak = 0;
  float cachedPitch=NAN,baseLog=0,keyTrackLog=0,cachedDetune=NAN,cachedWidth=NAN,detuneFactors[kCopies]={};unsigned cachedCopies=0;
  uint32_t levelChanges=0,warpFixed=0;float warpDepth=0;unsigned warpMode=WarpNone;
  int previousLevel = -1;
  UnisonCopy copies[kCopies];
  RackFilter::State filter; bool filtering = false;
  // Left/right targets and the right channel's ramp position; filter.current is the left one.
  RackFilter::Coefficients filterTarget,filterTargetRight,filterRight;float filterCutoff=NAN,filterResonance=NAN,filterOffset=NAN,filterAmount=NAN;unsigned filterMode=0;bool filterSplit=false;
  WavetableDsp::Shaper drive;unsigned driveMode=DriveOff;
  WavetableBody::State body; WavetableDsp::Transient transient;
  bool stereoAttack = false;
  float attackBaseStep = 65536.f, attackGate = 1.f, attackGain = 1.f;
  unsigned resonatorMode=ResonatorOff,bodyMotion=BodyContinuous;
  uint32_t noise = 1, subPhase = 0;
  VoiceSteal::Fade steal;  // Fading out for the note waiting in this slot.
  uint32_t subIncrement = 0, osc2Phase = 0, osc2Increment = 0, osc2Noise = 1;
  float osc2Frame = 0, osc2LogPitch = 0, osc2Gain = 0, phaseDepth = 0, lastPhaseOffset = 0;
};
struct Runtime {
  void* allocation = nullptr;void* workAllocation=nullptr; size_t bytes = 0, tableBytes = 0;
  TableLevel levels[kLevels];
  float energy[kLevels][kFrames] = {};                // Mean square of each stored frame.
  float syncShare[kFrames][kSyncRatios] = {};          // Windowed-sync share of the frame's energy.
  int16_t* transients = nullptr; int16_t* sine = nullptr;int16_t* attack=nullptr;unsigned attackLength=0;uint32_t attackCrc=0;
  // The recording as stored (PSRAM): attack plays a copy with the sound's
  // fades baked in, rebuilt from this when they change.
  int16_t* attackSource=nullptr;AttackBake::State attackBake;
  float attackPitch=1.f,attackRootInverse=1.f/WavetableSynth::kAttackRootHz; // Pitch offset as a ratio; 1 / the attack's root.
  uint16_t attackPitchWord=0,attackShapeWord=0;
  // The warp mode and both drawn curves the tables were last built from, and
  // the warp curve's steepest stretch.
  uint16_t curveKey[1+2*WavetableSynth::kCurveWords]={};float warpSlope=0;
  Voice voices[kVoices];
  VoiceSteal::Pending pending[kVoices];  // Notes waiting for a stolen slot's fade.
  Modulators::Config ampConfig, modConfig[2];
  float bus[2][3][kBlock] = {};          // per core: left, right, dry
  float scratch[2][3][kBlock] = {};      // per core voice: left, right, mono exciter
  uint32_t phaseOffsets[2][kBlock] = {};
  int32_t output[kBlock * 2] = {};
  uint16_t resolved[7 + 2 * WavetableSynth::kModSettings] = {}; bool configured = false;
  SynthLimiter::Lookahead<kBlock> limiter;
  float base[kParameters]={};bool routed[kParameters]={},springRouted=false;
  uint16_t activeRoutes[kRoutes]={};
  unsigned activeRouteCount=0;
  // Each core's evaluated parameters. Unrouted entries always equal base, so
  // a voice rewrites only the routed ones (routedIds); core 0 recopies base
  // between blocks when the patch or the routed set changes.
  float values[2][kParameters]={};
  uint8_t routedIds[kParameters]={};unsigned routedIdCount=0;
  // Matrix modifiers in use, grouped by active route: those of activeRoutes[i]
  // are activeModifiers[modifierStart[i] .. modifierStart[i + 1]).
  uint8_t activeModifiers[WavetableSynth::kModifiers]={},modifierStart[kRoutes+1]={};
  // Modifiers on rack connections, applied by the rack once a block.
  // Each one's modifier, rack connection (target * kSources + source) and
  // global source index, worked out when the patch changes.
  uint8_t rackModifiers[WavetableSynth::kModifiers]={},rackCells[WavetableSynth::kModifiers]={};
  unsigned rackModifierCount=0,rackLfo=0;  // rackLfo: bit 0 LFO 1, bit 1 LFO 2.
  // Modifiers on input gain, which each voice applies: the modifier and the
  // rack source it scales.
  uint8_t inputModifiers[WavetableSynth::kModifiers]={},inputSources[WavetableSynth::kModifiers]={};unsigned inputModifierCount=0;
  // The matrix curves, prepared when their words change.
  WavetableSynth::PreparedCurve matrixCurves[WavetableSynth::kMatrixCurves];
  uint16_t matrixCurveWords[WavetableSynth::kMatrixCurves][WavetableSynth::kCurveWords]={};
  static_assert(kParameters<=256,"routed parameter ids are bytes");
  Modulators::Clock clocks[2];
  float bend = 0, tilt[2] = {}, joystick = 0, pedal = 1; bool sustain = false;
  float outputGain = -1;                 // Level, ramped across each block; negative before the first.
  MonoSynth::Config mono;
  MonoSynth::PolyGlide<kVoices> polyGlide;
  bool monoPrevious = false; uint8_t monoVoice = 0;  // The slot of the last mono note, whose pitch a glide leaves from.
  uint32_t ageCounter = 0;
  uint32_t tableCrc=0;bool tableReady=true;
  WavetableEngine::Telemetry stats;
  uint32_t coreUs[2] = {};
  unsigned hotBlocks = 0;  // Consecutive renders over kHotUs (overload governor).
  // This block's sounding voices for each core, dealt alternately so the two
  // counts differ by at most one (core 1 takes the odd one).
  uint8_t lanes[2][(kVoices + 1) / 2] = {}, laneCount[2] = {};
};
Runtime* runtime = nullptr;
WavetableEngine::Telemetry previous;
WavetableSynth::Patch storedPatch = WavetableSynth::initial();
// Staged Engine* load; commits whole. Engine* events reach it only while the
// Wavetable is selected, so it lives in the Wavetable image.
HB_WAVETABLE_DATA WavetableSynth::Transfer transfer;
WavetableEngine::AttackLoader loadAttack=nullptr;


// ---------------------------------------------------------------- tables
bool buildTables(Runtime& r, void (*refill)()) {
  auto* at = static_cast<int16_t*>(r.allocation);
  for (unsigned level = 0; level < kLevels; ++level) {
    const unsigned bits = WavetableAsset::kBits[level];
    const unsigned stride = (1u << bits) + 1;
    r.levels[level] = {at, stride, bits};
    at += stride * WavetableEngine::kFrames;
  }
  return WavetableStore::loadSelected(static_cast<uint8_t*>(r.allocation),refill);
}
void measureTables(Runtime& r, void (*refill)()) {
  for (unsigned level = 0; level < kLevels; ++level) {
    const auto& t = r.levels[level]; const unsigned n = 1u << t.bits;
    for (unsigned frame = 0; frame < kFrames; ++frame) {
      const int16_t* at = t.data + t.stride * frame; float sum = 0;
      for (unsigned i = 0; i < n; ++i) { const float x = at[i] * kPcmScale; sum += x * x; }
      r.energy[level][frame] = sum / n;
    }
    if (refill) refill();
  }
  constexpr unsigned points = 512;
  for (unsigned i = 0; i < kSyncRatios; ++i) {
    const float ratio = 1.f + .25f * i;
    // The level a low note would read at this ratio with a full alias guard.
    const unsigned level = std::min(unsigned(std::ceil(2.f * std::log2(ratio) - 1e-4f)), kLevels - 1);
    const auto& t = r.levels[level]; const uint32_t ratioQ16 = uint32_t(ratio * 65536.f), shift = 32 - t.bits;
    for (unsigned frame = 0; frame < kFrames; ++frame) {
      const int16_t* at = t.data + t.stride * frame; float sum = 0;
      for (unsigned k = 0; k < points; ++k) {
        const uint32_t phase = k * (0x100000000ull / points);
        const float x = float(tap(at, uint32_t((uint64_t(phase) * ratioQ16) >> 16), shift)) * (kTapScale * kPcmScale) * unitWindow(phase);
        sum += x * x;
      }
      const float plain = r.energy[level][frame];
      r.syncShare[frame][i] = plain > 1e-9f ? sum / (points * plain) : 1.f;
    }
    if (refill) refill();
  }
}
// Gain that returns windowed sync to the level of the unwarped table: the
// plain level's energy over the energy of the level sync reads, and the
// window's share at this ratio.
float syncGain(const Runtime& r, float frame, float ratio, float plainLevel, float syncLevel) {
  const unsigned f = std::min(unsigned(frame), kFrames - 2); const float ft = std::clamp(frame - f, 0.f, 1.f);
  auto energy = [&](float level) {
    const unsigned l = std::min(unsigned(level), kLevels - 2); const float lt = std::clamp(level - l, 0.f, 1.f);
    const float a = r.energy[l][f] + ft * (r.energy[l][f + 1] - r.energy[l][f]), b = r.energy[l + 1][f] + ft * (r.energy[l + 1][f + 1] - r.energy[l + 1][f]);
    return a + lt * (b - a);
  };
  const float position = std::clamp((ratio - 1.f) * 4.f, 0.f, float(kSyncRatios - 1));
  const unsigned i = std::min(unsigned(position), kSyncRatios - 2); const float it = position - i;
  const float a = r.syncShare[f][i] + ft * (r.syncShare[f + 1][i] - r.syncShare[f][i]), b = r.syncShare[f][i + 1] + ft * (r.syncShare[f + 1][i + 1] - r.syncShare[f][i + 1]);
  const float heard = energy(syncLevel) * (a + it * (b - a));
  if (heard < 1e-9f) return 1.f;
  return std::clamp(std::sqrt(energy(plainLevel) / heard), 1.f / kSyncBoostLimit, kSyncBoostLimit);
}
void buildSources(Runtime& r, void (*refill)()) {
  for (unsigned i = 0; i <= (1u << kSineBits); ++i) r.sine[i] = int16_t(std::lrint(32000.f * std::sin(6.2831853f * i / (1u << kSineBits))));
  uint32_t random = 0x2545F491u;
  auto noise = [&]() { random ^= random << 13; random ^= random >> 17; random ^= random << 5; return float(int32_t(random)) * (1.f / 2147483648.f); };
  float smooth = 0;
  static_assert(kPickFrames>=kMalletFrames&&kPickFrames>=kBreathFrames);
  for (unsigned i = 0; i < kPickFrames; ++i) {
    if (refill && (i & 255) == 0) refill();
    const float t = i / kRate;
    r.transients[i] = int16_t(29000.f * noise() * std::exp(-t / .004f));                                       // pick
    if(i<kMalletFrames)r.transients[kTransientOffsets[1]+i]=int16_t(29000.f*std::exp(-t/.0015f)*std::sin(6.2831853f*900.f*t));
    smooth += .25f * (noise() - smooth);
    if(i<kBreathFrames)r.transients[kTransientOffsets[2]+i]=int16_t(t<.04f?52000.f*smooth*std::sin(3.14159265f*t/.04f):0.f);
  }
}

// ---------------------------------------------------------------- voices
// The sound's drawn curve n. One copy for every modifier and route that reads
// through one: the kernel's SRAM comes out of the engine's memory.
WAVETABLE_HOT __attribute__((noinline)) float matrixCurve(unsigned n,float x){return curveAt(runtime->matrixCurves[n-1],x);}
const float* evaluate(Runtime& r,unsigned core,const Modulation::Sources& sources){
  float* values=r.values[core];
  for(unsigned k=0;k<r.routedIdCount;++k){const unsigned id=r.routedIds[k];values[id]=r.base[id];}
  for(unsigned i=0;i<r.activeRouteCount;++i){
    const auto& route=storedPatch.routes[r.activeRoutes[i]];
    float amount=route.depth/65536.f;
    for(unsigned k=r.modifierStart[i];k<r.modifierStart[i+1];++k){
      const auto& m=storedPatch.modifiers[r.activeModifiers[k]];
      amount*=modifierScale(m,sources.value[m.source],matrixCurve);
    }
    const unsigned reading=WavetableSynth::routeReading(storedPatch,r.activeRoutes[i]);
    values[route.destination]+=amount*Modulation::read(sources,route.source,reading/WavetableSynth::kReadings,reading%WavetableSynth::kReadings,
                                                       matrixCurve);
  }
  for(unsigned k=0;k<r.routedIdCount;++k){const unsigned id=r.routedIds[k];values[id]=std::clamp(values[id],0.f,1.f);}
  return values;
}
template<bool Blend, bool Moving> void renderMode(unsigned mode, Voice& v, unsigned copies, UnisonShared& u,
                                                  float* L, float* R, unsigned frames, const uint32_t* offsets) {
  switch (mode) {
    case WarpBendUp: case WarpBendDown: case WarpSqueeze: case WarpMirror: case WarpCustom:
      renderUnison<Blend, PhaseCurve, Moving>(v.copies, copies, u, L, R, frames, offsets); break;
    case WarpDuty: renderUnison<Blend, PhaseDuty, Moving>(v.copies, copies, u, L, R, frames, offsets); break;
    case WarpSync: renderUnison<Blend, PhaseSync, Moving>(v.copies, copies, u, L, R, frames, offsets); break;
    default: renderUnison<Blend, PhasePlain, Moving>(v.copies, copies, u, L, R, frames, offsets); break;
  }
}
// Split only at frame boundaries. Every inner loop retains constant pointers
// and local ramps, with no extra table reads or frame lookup per sample.
WAVETABLE_HOT void renderFrames(Voice& v,unsigned copies,unsigned mode,bool blend,UnisonShared& u,
                               const TableLevel& A,const TableLevel& B,const float* starts,const float* ends,
                               float* L,float* R,const uint32_t* offsets){
  for(unsigned offset=0;offset<kBlock;){
    unsigned count=kBlock-offset;
    for(unsigned c=0;c<copies;++c){
      auto& copy=v.copies[c];const float step=(ends[c]-starts[c])/kBlock;
      const float position=std::clamp(starts[c]+step*offset,0.f,float(kFrames-1));
      int pair=int(std::floor(position));
      if(step<0&&position==float(pair))--pair;
      pair=std::clamp(pair,0,int(kFrames-2));
      copy.morph=std::clamp(position-pair,0.f,1.f);copy.morphStep=step;
      copy.a=A.data+A.stride*pair;copy.b=copy.a+A.stride;copy.da=B.data+B.stride*pair;copy.db=copy.da+B.stride;
      if(step!=0){const float distance=step>0?1.f-copy.morph:copy.morph;
        count=std::min(count,std::max(1u,unsigned(std::ceil(distance/std::fabs(step)))));}
    }
    if (offsets) {
      if (blend) renderMode<true, true>(mode,v,copies,u,L+offset,R+offset,count,offsets+offset);
      else renderMode<false, true>(mode,v,copies,u,L+offset,R+offset,count,offsets+offset);
    } else {
      if (blend) renderMode<true, false>(mode,v,copies,u,L+offset,R+offset,count,nullptr);
      else renderMode<false, false>(mode,v,copies,u,L+offset,R+offset,count,nullptr);
    }
    offset+=count;
  }
}
// Makeup keeps a loud driven note near its clean level; quiet tails rise.
inline float driveMakeup(float pre) { return 1.f / std::sqrt(std::sqrt(pre)); }
// The correction for a rising unit jump at phase 0: t is the phase and dt the
// phase step, both in cycles.
inline float subStep(float t, float dt) {
  if (t < dt) { const float x = t / dt; return x + x - x * x - 1.f; }
  if (t > 1.f - dt) { const float x = (t - 1.f) / dt; return x * x + x + x + 1.f; }
  return 0.f;
}
// Tables for the drawn or preset warp curve and the drawn drive curve, built
// when the patch changes. They are static so Wavetable's heap, which has
// little to spare, stays as it was.
// Rebuilt by configure() whenever a runtime starts; Wavetable image.
HB_WAVETABLE_DATA float warpCurve[WavetableDsp::kCurveSegments + 1];
HB_WAVETABLE_DATA WavetableDsp::DriveTable drawnDrive;
constexpr float kPhaseScale = 4294967296.f;
uint32_t phaseIncrement(float hz) { return uint32_t(hz / kRate * kPhaseScale); }
int32_t rampIncrement(uint32_t& current, uint32_t next, bool fresh) {
  const int32_t step = fresh ? 0 : (int32_t(next) - int32_t(current)) / int32_t(kBlock);
  if (!step) current = next;
  return step;
}
float polyBlep(float phase, float dt) {
  if (phase < dt) {
    const float x = phase / dt;
    return x + x - x * x - 1.f;
  }
  if (phase > 1.f - dt) {
    const float x = (phase - 1.f) / dt;
    return x * x + x + x + 1.f;
  }
  return 0;
}
template<bool Table> WAVETABLE_HOT float renderOsc2(Runtime& r, Voice& v, unsigned shape, float hz, float gain, float depth,
                               float* bus, uint32_t* offsets, float frame, float spectralLevel) {
  const auto next = phaseIncrement(hz);
  const bool starting = v.osc2Increment == 0;
  const uint32_t step = uint32_t(rampIncrement(v.osc2Increment, next, v.fresh || starting));
  const float gainStep = (gain - v.osc2Gain) / kBlock;
  const float depthStep = (depth - v.phaseDepth) / kBlock;
  float level = v.osc2Gain, pm = v.phaseDepth, previous = v.lastPhaseOffset, maxDelta = 0;
  // Start the saw on its rising zero crossing, half a cycle before the wrap.
  uint32_t phase = starting && shape == Osc2Saw ? 0x80000000u : v.osc2Phase;
  uint32_t increment = v.osc2Increment, noise = v.osc2Noise;
  const TableLevel* spectral = nullptr;
  float levelBlend = 0;
  float position = v.fresh ? frame : v.osc2Frame;
  const float frameStep = (frame-position)/kBlock;
  if constexpr (Table) {
    spectral = &r.levels[unsigned(spectralLevel)];
    levelBlend = spectralLevel-unsigned(spectralLevel);
  }
  for (unsigned n = 0; n < kBlock; ++n) {
    const float t = float(phase) / kPhaseScale;
    float sample;
    if constexpr (Table) {
      const float at = std::clamp(position,0.f,float(kFrames-1));
      const unsigned pair = std::min(unsigned(at),kFrames-2);
      const auto* first = spectral->data + pair*spectral->stride;
      float value = morphPair(first,first+spectral->stride,phase,32-spectral->bits,at-pair);
      if (levelBlend > 0) {
        const auto& nextLevel = spectral[1];
        const auto* dark = nextLevel.data + pair*nextLevel.stride;
        value += levelBlend*(morphPair(dark,dark+nextLevel.stride,phase,32-nextLevel.bits,at-pair)-value);
      }
      sample = value*(kTapScale*kPcmScale);
      position += frameStep;
    } else switch (shape) {
      case Osc2Triangle: sample = 1.f - 4.f * std::abs(t - .5f); break;
      case Osc2Saw: sample = 2.f * t - 1.f - polyBlep(t, float(increment) / kPhaseScale); break;
      case Osc2Square: {
        const float dt = float(increment) / kPhaseScale;
        sample = (t < .5f ? 1.f : -1.f) + polyBlep(t, dt) - polyBlep(t < .5f ? t + .5f : t - .5f, dt);
        break;
      }
      case Osc2Noise:
        noise ^= noise << 13; noise ^= noise >> 17; noise ^= noise << 5;
        sample = float(int32_t(noise)) * (1.f / 2147483648.f);
        break;
      default: sample = float(tap(r.sine, phase, 32 - kSineBits)) * (kTapScale / 32000.f); break;
    }
    const float offset = std::clamp(sample, -1.f, 1.f) * pm;
    offsets[n] = uint32_t(int32_t(offset * 1073741824.f)) << 2;
    maxDelta = std::max(maxDelta, std::abs(offset - previous));
    previous = offset;
    bus[n] += sample * level;
    phase += increment;
    increment += step;
    level += gainStep;
    pm += depthStep;
  }
  v.osc2Phase = phase; v.osc2Increment = increment; v.osc2Noise = noise;
  v.osc2Gain = gain; v.phaseDepth = depth; v.lastPhaseOffset = previous;
  return maxDelta * kRate;
}
void tuneResonator(Voice& v,unsigned mode,float noteLog,const float* values);
inline uint32_t hashWord(uint32_t h,uint32_t word){return (h^word)*16777619u;}
inline uint32_t hashValue(uint32_t h,float value){uint32_t bits;memcpy(&bits,&value,sizeof(bits));return hashWord(h,bits);}
// The modes' tuning, decay, pan and level depend on the note's pitch, the tuning
// and the body settings. They are worked out again only when one of those
// changes (the key); the attack's feed and air move with the note's age every
// block. Pitch motion on the carrier (Fine, Coarse) does not retune the body.
void prepareResonator(Voice& v,unsigned mode,float noteLog,const float* values) {
  const auto& patch=storedPatch;const unsigned movement=v.bodyMotion;const bool custom=mode==ResonatorCustom;
  uint32_t key=hashWord(2166136261u,mode*8u+movement);key=hashWord(key,AudioTuning::revision);
  for(const float x:{noteLog,values[NaturalTuned],values[ResonatorTune],values[ResonatorDecay]})key=hashValue(key,x);
  if(custom)for(unsigned j=0;j<4;++j){const unsigned at=Partial1Reserved+j*kPartialWords;
    key=hashWord(hashWord(key,patch.parameters[at+2]),patch.parameters[at+3]);
    for(const unsigned field:{1u,4u,5u,6u})key=hashValue(key,values[at+field]);
  }
  key|=1u;  // Zero means "not tuned" (a new or resting body).
  if(key!=v.body.key){v.body.key=key;tuneResonator(v,mode,noteLog,values);}
  const float attackFeed = std::exp(-v.body.age / .018f);
  const float attackAir = 1.1f * std::exp(-v.body.age / .02f);
  for(auto& m:v.body.modes){
    const auto& pole=m.poles[0];const float squared=pole.c*pole.c+pole.s*pole.s,radius=std::sqrt(squared);
    m.feed=1.5f*(1.f-radius)+std::min(.003f,pole.hz*(1.5f/kRate))*attackFeed;
    m.air=std::sqrt(std::max(0.f,1.f-squared))*(.5f*values[BodyAir]+attackAir);
  }
}
void tuneResonator(Voice& v,unsigned mode,float noteLog,const float* values) {
  const auto& patch=storedPatch;const unsigned movement=v.bodyMotion;
  static constexpr float bell[4]={1.f,2.756f,5.404f,8.933f},wood[4]={1.f,3.984f,10.67f,20.f};
  static constexpr float bellDecay[4]={1.f,.7f,.45f,.28f},woodDecay[4]={1.f,.35f,.16f,.09f};
  static constexpr float bellGain[4]={.3f,.35f,.22f,.13f},woodGain[4]={.38f,.32f,.2f,.1f};
  static constexpr float pans[4]={-.15f,.31f,-.47f,.63f};
  float weights[4],sum=0;const bool custom=mode==ResonatorCustom;
  const float tune=values[NaturalTuned],position=values[ResonatorTune]*3.f*AudioTuning::grid.period,t60=.12f*std::exp2(5.f*values[ResonatorDecay]);
  for(unsigned j=0;j<4;++j){const unsigned at=Partial1Reserved+j*kPartialWords;
    weights[j]=custom?values[at+4]:(mode==ResonatorMarimba?woodGain[j]:bellGain[j]);
    if(movement==BodyLevels){const float distance=float(j)-values[ResonatorTune]*3.f;weights[j]*=.12f+1.4f*std::exp(-.8f*distance*distance);}
    sum+=weights[j];
  }
  const float norm=sum>1e-6f?1.f/sum:0.f;
  for(unsigned j=0;j<4;++j){auto& m=v.body.modes[j];const unsigned at=Partial1Reserved+j*kPartialWords;
    const float natural=custom?WavetablePitch::logPitch(noteLog,values[at+1],patch.parameters[at+2],patch.parameters[at+3]):noteLog+std::log2(mode==ResonatorMarimba?wood[j]:bell[j]);
    float frequency=natural;
    if(movement==BodyContinuous||movement==BodyLevels)frequency+=tune*(AudioTuning::grid.nearest(natural)-natural)+(movement==BodyContinuous?position:0.f);
    else frequency+=position;
    float mix=0,other=frequency;
    if(movement==BodySnapped)frequency+=tune*(AudioTuning::grid.nearest(frequency)-frequency);
    if(movement==BodyCrossfade){const auto point=AudioTuning::grid.locate(frequency);WavetableBody::endpoints(m,point.low,point.high);other=frequency+tune*(point.high-frequency);frequency+=tune*(point.low-frequency);mix=point.fraction;}
    const float seconds=std::max(.012f,t60*(custom?std::max(.015f,values[at+5]):mode==ResonatorMarimba?woodDecay[j]:bellDecay[j]));
    const float hz=std::exp2(std::clamp(frequency,-2.f,14.2877124f));
    const float taper=std::clamp((18000.f-hz)/2000.f,0.f,1.f);
    const float radius = WavetableBody::poleRadius(seconds);
    WavetableBody::prepare(m.poles[0],std::min(hz,18000.f),seconds,radius);
    float otherTaper = 0;
    if (movement == BodyCrossfade) {
      const float otherHz = std::exp2(std::clamp(other,-2.f,14.2877124f));
      WavetableBody::prepare(m.poles[1],std::min(otherHz,18000.f),seconds,radius);
      otherTaper = std::clamp((18000.f-otherHz)/2000.f,0.f,1.f);
    }
    const float pan=custom?2.f*values[at+6]-1.f:pans[j];m.left=std::sqrt(1.f-pan);m.right=std::sqrt(1.f+pan);
    m.target[0]=weights[j]*norm*(1.f-mix)*taper;m.target[1]=weights[j]*norm*mix*otherTaper;
  }
}

WAVETABLE_HOT void renderVoice(Runtime& r, Voice& v, unsigned core) {
  const Patch& p = storedPatch;
  const bool held = v.held || v.sustained;
  PressureStep::follow(v.pressure, v.pressureTarget, PressureStep::soundStep);
  for(unsigned m=0;m<2;++m)v.mod[m].advance(r.modConfig[m],kDt,r.clocks[m].phase,held,&r.clocks[m].steps);
  // Mod Spring: a Pressure spring is this note's own, advanced every fourth
  // block; a motion spring is the rack's, shared by every note.
  float spring = 0;
  if (r.springRouted||RackInputGain::controls.reads(SynthFx::kSpringSource)) {
    if (!ModSpring::perNote()) spring = ModSpring::shared.state.value;
    else { if (ModSpring::due(unsigned(&v - r.voices))) v.spring.advance(ModSpring::shared.config, v.pressure, !v.held); spring = v.spring.value; }
  }
  const Modulation::Sources sources{{v.velocity, v.pressure, v.release, r.tilt[0], r.tilt[1], v.mod[0].env, v.mod[0].lfo, v.mod[1].env, v.mod[1].lfo, r.joystick, r.pedal, 0, spring, keyTracking(v.pitch)},
                                    {v.mod[0].level, v.mod[1].level}, {r.modConfig[0].unipolar, r.modConfig[1].unipolar}};
  const float* values=evaluate(r,core,sources);
  auto at = [&](unsigned id) { return values[id]; };
  auto amp=r.ampConfig;
  if(r.routed[AmpAttack])amp.attack=Modulators::seconds(uint16_t(at(AmpAttack)*65535));
  if(r.routed[AmpDecay])amp.decay=Modulators::seconds(uint16_t(at(AmpDecay)*65535));
  if(r.routed[AmpSustain])amp.sustain=at(AmpSustain);
  if(r.routed[AmpRelease])amp.release=Modulators::seconds(uint16_t(at(AmpRelease)*65535));
  v.amp.advance(amp,kDt,0,held);
  const float pitch=v.pitch+v.glide.advance()+r.bend*(1.f/12.f);
  if (pitch != v.cachedPitch) {
    const float hz = std::clamp(440.f * std::exp2(pitch), WavetableEngine::kMinimumHz, WavetableEngine::kMaximumHz);
    v.baseLog = std::log2(hz);
    v.keyTrackLog = std::log2(hz / 261.63f);
    v.cachedPitch = pitch;
  }
  const float baseLog = v.baseLog;
  const float carrierLog=WavetablePitch::logPitch(baseLog,at(Coarse),p.parameters[CarrierRatioNum],p.parameters[CarrierRatioDen],at(Fine));
  const float carrierHz=std::exp2(carrierLog);
  const bool fresh = v.fresh;
  const unsigned copies=option(Unison,p.parameters[Unison])+1;
  const float detune=at(Detune)*50.f,width=at(Width),spread=at(FrameSpread)*4.f;

  const bool detuneChanged=copies!=v.cachedCopies||detune!=v.cachedDetune;
  if(detuneChanged)for(unsigned c=0;c<copies;++c){const float pos=copies==1?0.f:2.f*c/(copies-1)-1.f;v.detuneFactors[c]=std::exp2(pos*detune/1200.f);}

  // Phase warp and the level bias it requires (Classic accumulator range).
  const unsigned warpMode = option(WarpMode, p.parameters[WarpMode]);
  UnisonShared u; float expansion = 1;
  const float amount = at(WarpAmount) * 127.f;
  const bool resetWarp=fresh||v.warpMode!=warpMode;v.warpMode=warpMode;
  constexpr float q24=16777216.f;
  if(warpMode==WarpSync){
    const uint32_t target=uint32_t((1.f+7.f*at(WarpAmount))*q24);
    const uint32_t start=resetWarp?target:v.warpFixed;
    u.warpStepQ24=(int32_t(target)-int32_t(start))/int32_t(kBlock);
    u.ratioQ24=start;expansion=float(std::max(start,target))/q24;
  }else if(warpMode==WarpDuty){
    const float target=amount/512.f,start=resetWarp?target:v.warpDepth;
    u.warpStep=(target-start)/kBlock;
    u.duty=start;expansion=1.f+32.f*std::max(start,target);
  }else if(warpCurved(warpMode)){
    // The curve's steepest stretch says how far it can raise the harmonics.
    const float target=at(WarpAmount),start=resetWarp?target:v.warpDepth;
    u.warpStep=(target-start)/kBlock;
    u.curve=warpCurve;u.curveDepth=start;expansion=1.f+r.warpSlope*std::max(start,target);
  }
  if (expansion != 1.f) expansion = std::pow(expansion, at(WarpBias));

  float* L = r.scratch[core][0]; float* R = r.scratch[core][1]; float* M = r.scratch[core][2];
  std::fill_n(L, kBlock, 0.f); std::fill_n(R, kBlock, 0.f); std::fill_n(M, kBlock, 0.f);
  // Level is the output gain after the rack and sub (mixOutput). A source that
  // modulates it per note scales that voice here instead.
  const float levelGain = kVoiceGain * at(WavetableSynth::Level) * at(WavetableSynth::Level);
  const float velocity = v.velocity + (1.f - v.velocity) * (1.f - at(AmpVelocity));
  const float velocityGain = .3f + .7f * velocity;
  const float amplitude = v.amp.env * velocityGain;
  const float osc2 = at(Osc2Level), depth = at(PhaseMod);
  const bool phaseMod = depth > 0 || v.phaseDepth > 0;
  auto* offsets = r.phaseOffsets[core];
  float phaseBandwidth = 0;
  if (osc2 > 0 || v.osc2Gain > 0 || phaseMod) {
    const unsigned shape = option(Osc2Shape,p.parameters[Osc2Shape]);
    const float osc2Log = WavetablePitch::logPitch(baseLog,at(Osc2Coarse),p.parameters[Osc2RatioNum],p.parameters[Osc2RatioDen],at(Osc2Fine));
    const float hz = std::exp2(osc2Log);
    const float gain = amplitude*osc2*osc2;
    if (shape == Osc2Table) {
      // Both neighboring levels must be safe at either end of the pitch ramp.
      const float safe = 1.f+2.f*(std::max(osc2Log,v.osc2LogPitch)+std::log2(kTop/kLimitHz));
      const float spectral = std::clamp(std::max(safe,(1.f-at(Brightness))*(kLevels-1)),0.f,float(kLevels-1));
      const unsigned frameParam = p.parameters[Osc2Shape] == kOsc2IndependentTable ? Osc2Frame : Frame;
      const float targetFrame = at(frameParam)*(kFrames-1);
      phaseBandwidth = renderOsc2<true>(r,v,shape,hz,gain,depth,M,offsets,targetFrame,spectral);
      v.osc2Frame = targetFrame;
    } else
      phaseBandwidth = renderOsc2<false>(r,v,shape,hz,gain,depth,M,offsets,0,0);
    v.osc2LogPitch = osc2Log;
  }
  bool moving = phaseMod;
  float fastest=carrierHz;float copyHz[kCopies];
  const unsigned unisonMode=option(UnisonMode,p.parameters[UnisonMode]);
  for(unsigned c=0;c<copies;++c){
    if(unisonMode==UnisonBeats)copyHz[c]=std::clamp(carrierHz+(float(c)-.5f*(copies-1))*WavetablePitch::beatHz(at(BeatRate)),.25f,WavetableEngine::kMaximumHz);
    else copyHz[c]=std::min(carrierHz*v.detuneFactors[c],WavetableEngine::kMaximumHz);
    fastest=std::max(fastest,copyHz[c]);
  }
  for (unsigned c = 0; c < copies; ++c) {
    auto& copy = v.copies[c];
    const auto next = phaseIncrement(copyHz[c]);
    copy.incrementStep = rampIncrement(copy.increment, next, fresh || c >= v.cachedCopies);
    if (copy.incrementStep) {
      moving = true;
      fastest = std::max(fastest, float(copy.increment) * (kRate / kPhaseScale));
    }
  }
  if (moving && !phaseMod) std::fill_n(offsets, kBlock, 0u);

  // Level: copies share one level. Pitch picks the brightest alias-safe level;
  // Brightness below its maximum adds a continuous darker level blend.
  const float levelHz = std::max(carrierHz, fastest * kUnisonGuard);
  const float pitchLevel = std::clamp(std::ceil(2.f * std::log2(kTop * (levelHz + phaseBandwidth) * expansion / kLimitHz) - 1e-4f),0.f,float(kLevels-1));
  const float brightness = at(Brightness);
  float level = pitchLevel;
  float plainLevel = std::clamp(2.f * std::log2(kTop * (levelHz + phaseBandwidth) / kLimitHz), 0.f, float(kLevels - 1));
  // Brightness is a harmonic count that follows pitch: 2^(8b) harmonics, from
  // a sine at 0 to all 256 at full, so timbre stays even across the keyboard.
  if (brightness < .999f) { level = std::max(level, float(kLevels - 1) * (1.f - brightness)); plainLevel = std::max(plainLevel, float(kLevels - 1) * (1.f - brightness)); }
  level = std::min(level, float(kLevels - 1));
  if (fresh) { v.level = level; v.previousLevel = int(std::floor(level)); }
  // One adjacent level pair per block: a larger move would restart the next
  // pair from its other end and jump the spectrum. Stop on the shared level
  // instead. Pitch safety still wins, so darker levels are never delayed.
  else { const float base = std::floor(v.level), low = v.level == base ? base - 1.f : base; level = std::max(std::clamp(level, low, base + 1.f), pitchLevel); }
  if(v.previousLevel!=int(std::floor(level)))++v.levelChanges;
  v.level = std::max(v.level, pitchLevel);
  unsigned from, to; bool blend = true;
  if (level == std::floor(level) && v.level == std::floor(v.level)) {
    from = unsigned(std::max(float(v.previousLevel),pitchLevel)); to = unsigned(level);
    if (from == to) blend = false;                                   // Steady level.
    else { u.blend = {0.f, 1.f / kBlock}; }  // Pitch step: one-block crossfade.
  } else {                                                           // Brightness: continuous blend.
    from = unsigned(std::min(std::floor(std::min(level, v.level)), float(kLevels - 2))); to = from + 1;
    u.blend.value = std::clamp(v.level - from, 0.f, 1.f); u.blend.step = (std::clamp(level - from, 0.f, 1.f) - u.blend.value) / kBlock;
  }
  const TableLevel& A = r.levels[from]; const TableLevel& B = r.levels[to];
  u.shift = 32 - A.bits; u.darkShift = 32 - B.bits;
  v.level = level; v.previousLevel = int(std::floor(level));

  // Unison copies: detune, pan, frame spread; frame position ramps per block.
  const float frame=at(Frame)*(kFrames-1),start=v.fresh?frame:v.frame;
  const float startSpread=v.fresh?spread:v.spread;v.frame=frame;v.spread=spread;
  float starts[kCopies],ends[kCopies];
  const bool panChanged=copies!=v.cachedCopies||width!=v.cachedWidth;
  const float edgeBlend=at(EdgeBlend);float weights[kCopies],power=0;
  for(unsigned c=0;c<copies;++c){const float pos=copies==1?0.f:2.f*c/(copies-1)-1.f;weights[c]=1.f-(1.f-edgeBlend)*std::fabs(pos);power+=weights[c]*weights[c];}
  if(power<1e-8f){power=float(copies);for(unsigned c=0;c<copies;++c)weights[c]=1;}
  const float norm=1.f/std::sqrt(power);
  const float startCenter=copies==1?start:std::clamp(start,startSpread,float(kFrames-1)-startSpread);
  const float endCenter=copies==1?frame:std::clamp(frame,spread,float(kFrames-1)-spread);
  for(unsigned c=0;c<copies;++c){
    auto& copy=v.copies[c];const float pos=copies==1?0.f:2.f*c/(copies-1)-1.f;
    const float weight=weights[c]*norm;if(v.fresh)copy.weight=weight;copy.weightStep=(weight-copy.weight)/kBlock;
    starts[c]=startCenter+pos*startSpread;ends[c]=endCenter+pos*spread;
    if(panChanged){const float pan=.5f+.5f*pos*width;copy.left=std::sqrt(1.f-pan)*1.41421356f;copy.right=std::sqrt(pan)*1.41421356f;}
  }
  v.cachedCopies=copies;v.cachedDetune=detune;v.cachedWidth=width;
  // Voice level follows the body/filter, so it also controls stored tails.
  const float target = amplitude * kPcmScale;
  const float osc1 = at(Osc1Level), carrierTarget = target * osc1 * osc1;
  // Sync is level-matched to the plain table at the centre frame.
  const float tableTarget = warpMode == WarpSync ? carrierTarget * syncGain(r, endCenter, 1.f + 7.f * at(WarpAmount), plainLevel, level) : carrierTarget;
  u.gain = {v.tableGain, (tableTarget - v.tableGain) / kBlock}; v.tableGain = tableTarget;

  renderFrames(v,copies,warpMode,blend,u,A,B,starts,ends,L,R,moving?offsets:nullptr);
  v.warpFixed=u.ratioQ24;v.warpDepth=warpCurved(warpMode)?u.curveDepth:u.duty;

  // Noise shares the amp ramp; transient and noise excite the resonator.
  const float noise = at(Noise); const float gainScale = 32768.f;   // u.gain carries kPcmScale
  if (noise > 0) {
    float g = v.gain * gainScale * noise * noise, dg = (target - v.gain) * gainScale * noise * noise / kBlock; uint32_t n = v.noise;
    for (unsigned k = 0; k < kBlock; ++k) { n ^= n << 13; n ^= n >> 17; n ^= n << 5; M[k] += float(int32_t(n)) * (1.f / 2147483648.f) * g; g += dg; }
    v.noise = n;
  }
  if(v.transient.length>1){
    const uint32_t end=(v.transient.length-1)<<16;
    if(v.transient.position<end){
      const float transientLevel = at(WavetableSynth::Transient);
      const float ratio=r.attackPitch*(option(AttackPlayback,p.parameters[AttackPlayback])?carrierHz*r.attackRootInverse:1.f);
      v.transient.rate=std::max<uint32_t>(1,uint32_t(v.attackBaseStep*ratio));
      if(!held)v.attackGate*=.864942f;
      float attackTarget=kPcmScale*transientLevel*transientLevel*velocityGain*v.attackGate*v.attackGain;
      v.transient.gainStep=(attackTarget-v.transient.gain)/kBlock;
      if(transientLevel>0||v.transient.gain>1e-8f){
        if(v.stereoAttack){if(v.transient.reverse)renderTransient<true,true>(v.transient,L,kBlock,R);else renderTransient<true>(v.transient,L,kBlock,R);}
        else if(v.transient.reverse)renderTransient<false,true>(v.transient,M,kBlock);
        else renderTransient(v.transient,M,kBlock);
      }else v.transient.position=uint32_t(std::min<uint64_t>(end,uint64_t(v.transient.position)+uint64_t(v.transient.rate)*kBlock));
    }
  }
  const unsigned requested=option(WavetableSynth::Resonator,p.parameters[WavetableSynth::Resonator]),movement=option(BodyMotion,p.parameters[BodyMotion]);
  if(fresh){v.resonatorMode=requested;v.bodyMotion=movement;v.body.noise=v.seed|1u;}
  const unsigned resonator=v.resonatorMode;
  const bool switching=requested!=resonator||movement!=v.bodyMotion;
  const float bodyMix=resonator!=ResonatorOff&&!switching?at(ResonatorMix):0.f;
  // A body at Mix 0 (and not fading out) is inaudible: the voice mixes as with
  // no resonator, and the body rests.
  if(resonator!=ResonatorOff&&(bodyMix>0||v.body.mix>0)){
    for(unsigned k=0;k<kBlock;++k){const float layer=M[k];M[k]+=.5f*(L[k]+R[k]);L[k]+=layer;R[k]+=layer;}
    prepareResonator(v,resonator,baseLog,values);
    const float gain=std::exp2(at(BodyLevel)*(18.f/6.020599913f));
    if(v.bodyMotion==BodyCrossfade)WavetableBody::render<true>(v.body,M,L,R,kBlock,bodyMix,gain);
    else WavetableBody::render<false>(v.body,M,L,R,kBlock,bodyMix,gain);
  }else{
    for(unsigned k=0;k<kBlock;++k){L[k]+=M[k];R[k]+=M[k];}
    if(resonator!=ResonatorOff)WavetableBody::rest(v.body,kBlock);
  }
  if(switching){v.resonatorMode=requested;v.bodyMotion=movement;v.body={};v.body.noise=v.seed|1u;}

  // Drive: per voice ahead of the filter, so playing harder and the amp
  // envelope move the distortion. Makeup holds the level near the clean voice.
  const unsigned driveMode = option(DriveMode, p.parameters[DriveMode]);
  if (driveMode != v.driveMode || fresh) {
    v.driveMode = driveMode; v.drive = {};
    if (driveMode == DriveFold) resetDrive<ShapeFold>(v.drive); else if (driveMode == DriveHard) resetDrive<ShapeHard>(v.drive);
    else if (driveMode == DriveCustom) resetDrive<ShapeCustom>(v.drive); else resetDrive<ShapeSoft>(v.drive);
    v.drive.pre.value = std::exp2(4.f * at(Drive)); v.drive.post.value = driveMakeup(v.drive.pre.value);
  }
  if (driveMode != DriveOff) {
    const float pre = std::exp2(4.f * at(Drive)), post = driveMakeup(pre);
    v.drive.pre.step = (pre - v.drive.pre.value) / kBlock; v.drive.post.step = (post - v.drive.post.value) / kBlock;
    if (driveMode == DriveFold) renderDrive<ShapeFold>(v.drive, L, R, kBlock);
    else if (driveMode == DriveHard) renderDrive<ShapeHard>(v.drive, L, R, kBlock);
    else if (driveMode == DriveCustom) renderDrive<ShapeCustom>(v.drive, L, R, kBlock);
    else renderDrive<ShapeSoft>(v.drive, L, R, kBlock);
    v.drive.pre.value = pre; v.drive.post.value = post;
  }

  // Stereo filter: the rack's TPT state-variable filter, bypassed while open
  // or switched off.
  const unsigned mode = option(FilterMode, p.parameters[FilterMode]);
  const float cutoff = at(Cutoff) + at(KeyTrack) * v.keyTrackLog / 9.813781f;
  // Stereo offset in normalized cutoff: right rises and left falls by the same amount.
  const float offset = (at(FilterStereo) - .5f) * (2.f * kFilterStereoOctaves / 9.813781f);
  const float resonance = at(Resonance);
  const bool open = option(FilterBypass, p.parameters[FilterBypass]) || (mode == 0 && cutoff - std::fabs(offset) >= .999f && resonance < kOpenResonance);
  if (!open || v.filtering) {
    // Only the bell and the shelves have an amount.
    const float amount = mode == FilterBell || mode >= FilterHighShelf ? at(FilterGain) : .5f;
    if(cutoff!=v.filterCutoff||resonance!=v.filterResonance||mode!=v.filterMode||offset!=v.filterOffset||amount!=v.filterAmount){
      const float gain=filterGain(amount);
      v.filterTarget=RackFilter::resolve(cutoff-offset,resonance,1.f,mode,gain);
      v.filterTargetRight=offset?RackFilter::resolve(cutoff+offset,resonance,1.f,mode,gain):v.filterTarget;
      v.filterCutoff=cutoff;v.filterResonance=resonance;v.filterMode=mode;v.filterOffset=offset;v.filterAmount=amount;
    }
    // Each side ramps its own coefficients across the block, so offset and
    // cutoff modulation never step. The shared path runs while both sides agree.
    const bool split=offset!=0;
    if(!split&&!v.filterSplit){
      v.filter.process(kBlock, v.filterTarget, [&](unsigned i, unsigned ch) { return ch ? R[i] : L[i]; }, [&](unsigned i, unsigned ch, float y) { (ch ? R : L)[i] = y; });
    }else{
      auto left=v.filter.current,right=v.filterRight;
      const auto leftStep=RackFilter::State::slope(left,v.filterTarget,kBlock),rightStep=RackFilter::State::slope(right,v.filterTargetRight,kBlock);
      const int leftMode=RackFilter::State::mode(left,v.filterTarget),rightMode=RackFilter::State::mode(right,v.filterTargetRight);
      for(unsigned i=0;i<kBlock;++i){
        RackFilter::State::advance(left,leftStep);RackFilter::State::advance(right,rightStep);
        L[i]=v.filter.step(0,left,leftMode,L[i]);R[i]=v.filter.step(1,right,rightMode,R[i]);
      }
      v.filter.current=v.filterTarget;
    }
    v.filterRight=v.filterTargetRight;v.filterSplit=split;
    v.filtering = !open;
    if (!v.filtering) { v.filter.clear(); v.filterRight={}; v.filterSplit=false; }
  }
  float peak = 0; float* bl = r.bus[core][0]; float* br = r.bus[core][1];
  float inputScale[SynthFx::kSources];
  if(r.inputModifierCount){
    std::fill_n(inputScale,SynthFx::kSources,1.f);
    for(unsigned k=0;k<r.inputModifierCount;++k){
      const auto& m=storedPatch.modifiers[r.inputModifiers[k]];
      inputScale[r.inputSources[k]]*=modifierScale(m,sources.value[m.source],matrixCurve);
    }
  }
  const float wetGain=levelGain*RackInputGain::controls.gain(sources,r.inputModifierCount?inputScale:nullptr);
  float outputGain = fresh ? wetGain : v.outputGain; const float outputStep = (wetGain - outputGain) / kBlock;
  if (v.steal.active())
    for (unsigned k = 0; k < kBlock; ++k) { outputGain += outputStep; const float g = outputGain * v.steal.gain(k); L[k] *= g; R[k] *= g; bl[k] += L[k]; br[k] += R[k]; peak = std::max(peak, std::fabs(L[k]) + std::fabs(R[k])); }
  else
    for (unsigned k = 0; k < kBlock; ++k) { outputGain += outputStep; L[k] *= outputGain; R[k] *= outputGain; bl[k] += L[k]; br[k] += R[k]; peak = std::max(peak, std::fabs(L[k]) + std::fabs(R[k])); }
  v.outputGain = wetGain;

  // Clean sub: sine or triangle one or two octaves down, dry bus.
  const float sub = at(Sub);
  // A stolen voice's clean sub follows the fade at block rate.
  const float subTarget = amplitude * levelGain * sub * sub * v.steal.gain(kBlock - 1);
  if (sub > 0 || v.subGain > 0) {
    float* dry = r.bus[core][2];
    const float subHz = std::exp2(WavetablePitch::logPitch(baseLog,at(SubCoarse),p.parameters[SubRatioNum],p.parameters[SubRatioDen],at(SubFine)));
    const uint32_t step = uint32_t(rampIncrement(v.subIncrement, phaseIncrement(subHz), fresh || !v.subIncrement));
    uint32_t inc = v.subIncrement;
    float g = v.subGain * kPcmScale, dg = (subTarget - v.subGain) * kPcmScale / kBlock; uint32_t ph = v.subPhase;
    const unsigned subShape = option(SubShape, p.parameters[SubShape]);
    if (subShape == SubSine) {
      for (unsigned k = 0; k < kBlock; ++k) { dry[k] += float(tap(r.sine, ph, 32 - kSineBits)) * kTapScale * g; ph += inc; inc += step; g += dg; }
    } else if (subShape == SubTriangle) {
      for (unsigned k = 0; k < kBlock; ++k) { const int32_t s = int32_t(ph); dry[k] += (float(s < 0 ? ~s : s) * (4.f / 4294967296.f) - 1.f) * 32768.f * g; ph += inc; inc += step; g += dg; }
    } else {
      // Square and saw: each jump is rounded over the two samples around it,
      // which keeps a sub's aliasing down without a table.
      const bool saw = subShape == SubSaw;
      for (unsigned k = 0; k < kBlock; ++k) {
        const float t = float(ph) * (1.f / 4294967296.f), dt = float(inc) * (1.f / 4294967296.f);
        float s = saw ? 2.f * t - 1.f - subStep(t, dt) : (t < .5f ? 1.f : -1.f) + subStep(t, dt) - subStep(t < .5f ? t + .5f : t - .5f, dt);
        dry[k] += s * 32768.f * g; ph += inc; inc += step; g += dg;
      }
    }
    v.subPhase = ph; v.subIncrement = inc; v.subGain = subTarget; peak = std::max(peak, subTarget);
  }
  v.gain = target; v.fresh = false; v.peak = peak;
  v.steal.advance(kBlock);
  if (!held && v.amp.stage == Modulators::State::Done && peak < 1e-5f) v.active = false;
}

WAVETABLE_HOT void renderCore(unsigned core) {
  Runtime& r = *runtime;
  for (auto& lane : r.bus[core]) std::fill_n(lane, kBlock, 0.f);
  for (unsigned n = 0; n < r.laneCount[core]; ++n) renderVoice(r, r.voices[r.lanes[core][n]], core);
}

int find(uint16_t id, uint32_t generation) {
  for (unsigned i = 0; i < WavetableEngine::kVoices; ++i) { const auto& v = runtime->voices[i]; if (v.active && v.id == id && v.generation == generation) return int(i); }
  return -1;
}
void releaseVoice(Voice& v) { v.amp.off(); v.mod[0].off(); v.mod[1].off(); }
float relativePitch(int32_t logPitch) {
  return float(double(logPitch) / MusicalSpi::kPitchScale - MusicalSpi::kLog2A4Hz);
}
bool supportedPitch(int32_t value,float bend){
  const double pitch=double(value)/MusicalSpi::kPitchScale+bend/12.;
  return pitch>=std::log2(double(WavetableEngine::kMinimumHz))-1./MusicalSpi::kPitchScale&&pitch<=std::log2(double(WavetableEngine::kMaximumHz))+1./MusicalSpi::kPitchScale;
}
// The incoming sound's attack, for the steal fade: an attack layer or
// built-in transient sounds at once.
float stealAttack() {
  const Patch& p = storedPatch;
  return p.parameters[WavetableSynth::Transient] ? 0.f : Modulators::seconds(p.parameters[AmpAttack]);
}
constexpr float kInaudible = 1e-4f;  // A voice quieter than this can stop at once.
void startNote(unsigned slot, const MusicalSpi::Event& e, MonoSynth::Glide glide = {});
void startPolyNote(unsigned slot, const MusicalSpi::Event& e) {
  Runtime& r = *runtime; MonoSynth::Glide glide; float from; const float pitch = relativePitch(e.value);
  if (r.polyGlide.start(slot, pitch, r.mono, from)) glide.start(from, pitch, r.mono, kDt);
  startNote(slot, e, glide);
}
void monoNoteOn(const MusicalSpi::Event& e);
void noteOn(const MusicalSpi::Event& e) {
  Runtime& r = *runtime;
  if(!r.tableReady){++r.stats.rejected;return;}
  bool waiting=false;for(const auto& p:r.pending)waiting|=p.matches(e.id,e.generation);
  if (!e.id || !e.generation || !e.velocity || e.velocity>127 || !supportedPitch(e.value,r.bend) || find(e.id, e.generation) >= 0 || waiting) { ++r.stats.rejected; return; }
  if (r.mono.mode() != MonoSynth::Poly) { monoNoteOn(e); return; }
  const bool full=WavetableEngine::held()>=WavetableEngine::kHeld;
  // A slot whose note is waiting for a fade counts as that note.
  const int slot=SynthVoices::choose(kVoices,[&](unsigned i){const auto& v=r.voices[i];const auto& p=r.pending[i];
    if(p.waiting)return SynthVoices::Candidate{p.released?SynthVoices::Releasing:SynthVoices::Held,p.age,0.f};
    return SynthVoices::Candidate{!v.active?SynthVoices::Free:v.held?SynthVoices::Held:v.sustained?SynthVoices::Sustained:SynthVoices::Releasing,v.age,v.peak};
  },full?SynthVoices::Sustained:SynthVoices::Free);
  if(slot<0){++r.stats.rejected;return;}
  r.polyGlide.arrive(r.stats.blocks,kDt,r.mono,[&](unsigned i){const auto& v=r.voices[i];return MonoSynth::PolyGlide<kVoices>::Note{v.id!=0,v.active&&v.held,v.age,v.pitch+v.glide.offset};});
  Voice& old=r.voices[slot];auto& pending=r.pending[slot];
  // Poly steals fade the sounding voice out first.
  if(pending.waiting||(old.active&&old.peak>=kInaudible)){
    ++r.stats.steals;
    if(!pending.waiting){old.held=old.sustained=false;old.steal.begin(VoiceSteal::fadeFrames(stealAttack()));}
    else ++r.stats.rejected;  // The note that was waiting gives way.
    pending.begin(e,++r.ageCounter);
    return;
  }
  if(old.active)++r.stats.steals;
  startPolyNote(unsigned(slot),e);
}
// Mono: one note sounds, and the one it replaces (held, or a release tail)
// fades out in its own slot while the new one starts at once in a free one. A
// glide leaves from the pitch the old note had reached.
void monoNoteOn(const MusicalSpi::Event& e) {
  Runtime& r = *runtime; const Voice& last = r.voices[r.monoVoice];
  MonoSynth::Glide glide;
  if (r.monoPrevious && (last.held || r.mono.always())) glide.start(last.pitch + last.glide.offset, relativePitch(e.value), r.mono, kDt);
  for (auto& v : r.voices) {
    if (!v.active || v.steal.active()) continue;
    ++r.stats.steals; v.held = v.sustained = false;
    if (v.peak < kInaudible) v.active = false; else v.steal.begin(VoiceSteal::fadeFrames(stealAttack()));
  }
  // A fade is at most three blocks and there are ten slots: only a burst faster than
  // anyone plays finds none free, and takes the fade nearest its end.
  unsigned slot = 0, left = ~0u;
  for (unsigned i = 0; i < kVoices; ++i) {
    const auto& v = r.voices[i]; const unsigned frames = v.active ? unsigned(v.steal.total - v.steal.done) + 1u : i == r.monoVoice;
    if (frames < left) { left = frames; slot = i; }
  }
  startNote(slot, e, glide); r.monoPrevious = true; r.monoVoice = uint8_t(slot);
}
void startNote(unsigned slot, const MusicalSpi::Event& e, MonoSynth::Glide glide) {
  Runtime& r = *runtime;
  r.pending[slot].clear();
  Voice& v = r.voices[slot];
  const float pitch = relativePitch(e.value);
  v = Voice{};
  v.id = e.id; v.generation = e.generation; v.active = v.held = v.fresh = true; v.age = ++r.ageCounter;
  v.logPitch=e.value;v.pitch = pitch;v.glide = glide;
  v.velocity = e.velocity / 127.f; v.pressure = v.pressureTarget = e.pressure / 65535.f; v.pressureFresh = true;
  v.seed = 0x9E3779B9u * v.age; v.noise = v.seed | 1u;v.osc2Noise = (v.seed ^ 0x576AD92Cu) | 1u;
  v.amp.start(r.ampConfig, v.seed); v.mod[0].start(r.modConfig[0], v.seed ^ 0x51ED27u); v.mod[1].start(r.modConfig[1], v.seed ^ 0xA5A5A5u);
  const unsigned phaseMode=option(WavetableSynth::PhaseMode,storedPatch.parameters[WavetableSynth::PhaseMode]);
  const unsigned count=option(Unison,storedPatch.parameters[Unison])+1;
  for(unsigned c=0;c<kCopies;++c)v.copies[c].phase=phaseMode==1?0:phaseMode==2?uint32_t(uint64_t(c)*0x100000000ull/count):c?v.seed*(2*c+1):0;
  const unsigned shape = option(TransientShape, storedPatch.parameters[TransientShape]);
  v.transient.gain=0;
  if(shape==3){const bool ready=r.attackLength==attackWords(storedPatch)&&r.attackCrc==WavetableSynth::attackCrc(storedPatch);
    v.stereoAttack=attackStereo(storedPatch);
    v.attackBaseStep=65536.f*float(WavetableSynth::attackRate(storedPatch))/kRate;
    // The part of the recording that plays and its direction (schema 19); its
    // fades are baked into r.attack (bakeAttack).
    const auto region=WavetableSynth::attackRegion(storedPatch.parameters,ready?attackFrameCount(storedPatch):0);
    v.transient.pcm=ready?r.attack+region.start*(v.stereoAttack?2:1):nullptr;v.transient.length=ready?region.frames:0;
    v.transient.rate=uint32_t(v.attackBaseStep);
    v.transient.reverse=option(WavetableSynth::AttackReverse,storedPatch.parameters[WavetableSynth::AttackReverse])==1;
    v.attackGain=std::exp2(WavetableSynth::attackGainDb(storedPatch.parameters[WavetableSynth::AttackGain])*(1.f/6.020599913f));
  }else{v.attackGain=1.f;v.transient.pcm=r.transients+kTransientOffsets[shape];v.transient.length=kTransientLengths[shape];v.transient.rate=1u<<16;v.transient.reverse=false;}
  ++r.stats.notes;
  uint32_t heldCount = 0, activeCount = 0; for (const auto& x : r.voices) { heldCount += x.active && (x.held || x.sustained); activeCount += x.active; }
  r.stats.heldPeak = std::max(r.stats.heldPeak, heldCount); r.stats.activePeak = std::max(r.stats.activePeak, activeCount);
}
// A note waiting for a stolen slot starts once the old voice has faded. Note
// intake, like event dispatch, so it stays out of line and in flash.
#if defined(ARDUINO_ARCH_RP2040)
__attribute__((noinline))
#endif
void serviceSteals(Runtime& r) {
  // A tail the governor faded out is done.
  for (unsigned i = 0; i < kVoices; ++i) { auto& v = r.voices[i]; if (v.active && v.steal.finished() && !r.pending[i].waiting) { v.active = false; v.steal.clear(); } }
  for (unsigned i = 0; i < kVoices; ++i) {
    auto& p = r.pending[i]; if (!p.waiting) continue;
    auto& v = r.voices[i]; if (v.active && !v.steal.finished()) continue;
    v.active = false;
    const auto on = p.on; const bool released = p.released; const auto off = p.releaseEvent(); p.clear();
    if (!r.tableReady || !supportedPitch(on.value, r.bend)) { ++r.stats.rejected; continue; }
    startPolyNote(i, on); if (released) WavetableEngine::event(off);
  }
}
// Overload governor. When renders stay near the block period, the queue that
// feeds the DAC drains and the output crackles. Fade the quietest released
// tail instead (VoiceSteal's fade, two blocks), one at a time; held and
// pedal-held notes are never shed.
constexpr uint32_t kHotUs = 2500;
#ifdef HEXBOARD_HOST_TEST
uint32_t simulatedUs = 0;
#endif
constexpr unsigned kHotBlocks = 4, kShedFrames = 2 * WavetableEngine::kBlockFrames;
#if defined(ARDUINO_ARCH_RP2040)
__attribute__((noinline))
#endif
// Runs only after kHotBlocks hot renders in a row: a normal block pays one
// compare (render() counts the hot blocks).
void governor(Runtime& r) {
  Voice* quietest = nullptr;
  for (auto& v : r.voices) {
    if (v.steal.active()) return;  // One fade at a time.
    if (v.active && !v.held && !v.sustained && (!quietest || v.peak < quietest->peak)) quietest = &v;
  }
  if (!quietest) return;
  quietest->steal.begin(kShedFrames); ++r.stats.shed; r.hotBlocks = 0;
}
// Control rate: the warp curve as phase offsets and the drive curve with its
// integral, from the patch's warp mode and drawn nodes.
#if defined(ARDUINO_ARCH_RP2040)
__attribute__((noinline))
#endif
void buildCurves(Runtime& r,const WavetableSynth::Patch& p) {
  const unsigned warp=option(WarpMode,p.parameters[WarpMode]);float slope=0;
  for(unsigned i=0;i<=kCurveSegments;++i){
    const float x=float(i)/kCurveSegments,u=1.f-x;float y=x;
    if(warp==WarpBendUp)y=1.f-u*u*u;else if(warp==WarpBendDown)y=x*x*x;
    else if(warp==WarpSqueeze)y=x<.5f?4.f*x*x*x:1.f-4.f*u*u*u;
    else if(warp==WarpMirror)y=1.f-std::fabs(2.f*x-1.f);
    else if(warp==WarpCustom)y=curveAt(p.parameters+WarpCurve,x);
    warpCurve[i]=std::clamp(y-x,-.999f,.999f);
    if(i)slope=std::max(slope,std::fabs(warpCurve[i]-warpCurve[i-1])*kCurveSegments);
    drawnDrive.y[i]=curveAt(p.parameters+DriveCurve,x);
    drawnDrive.area[i]=i?drawnDrive.area[i-1]+(drawnDrive.y[i-1]+drawnDrive.y[i])*(.5f/kCurveSegments):0.f;
  }
  r.warpSlope=slope;WavetableDsp::driveTable=&drawnDrive;
}
void resolveConfigs(Runtime& r) {
  const Patch& p = storedPatch;
  uint16_t curveKey[1+2*kCurveWords];curveKey[0]=p.parameters[WarpMode];memcpy(curveKey+1,p.parameters+WarpCurve,2*kCurveWords*sizeof(uint16_t));
  if(!r.configured||memcmp(curveKey,r.curveKey,sizeof(curveKey))){memcpy(r.curveKey,curveKey,sizeof(curveKey));buildCurves(r,p);}
  const auto pitch=p.parameters[AttackPitch],shapeWord=p.parameters[TransientShape];
  if(!r.configured||pitch!=r.attackPitchWord||shapeWord!=r.attackShapeWord){
    r.attackPitchWord=pitch;r.attackShapeWord=shapeWord;
    r.attackPitch=WavetableSynth::attackPitchRatio(pitch);
    const unsigned shape=option(TransientShape,shapeWord);
    r.attackRootInverse=1.f/(shape<3?WavetableSynth::kBuiltInAttackRootHz[shape]:WavetableSynth::kAttackRootHz);
  }
  uint16_t words[7 + 2 * kModSettings]; for (unsigned i = 0; i < 4; ++i) words[i] = p.parameters[AmpAttack + i];
  for (unsigned i = 0; i < 3; ++i) words[4 + i] = p.parameters[AmpAttackCurve + i];
  memcpy(words + 7, p.mod[0], sizeof(p.mod[0])); memcpy(words + 7 + kModSettings, p.mod[1], sizeof(p.mod[1]));
  if (r.configured && !memcmp(words, r.resolved, sizeof(words))) return;
  memcpy(r.resolved, words, sizeof(words)); r.configured = true;
  const uint16_t amp[kModSettings] = {p.parameters[AmpAttack], p.parameters[AmpDecay], p.parameters[AmpSustain], p.parameters[AmpRelease], 0, 0, p.parameters[AmpAttackCurve], 0, 0, 0, 65535, 0, 0, 0, 0, 0, p.parameters[AmpDecayCurve], p.parameters[AmpReleaseCurve]};
  r.ampConfig.resolve(amp); r.modConfig[0].resolve(p.mod[0]); r.modConfig[1].resolve(p.mod[1]);
}
WAVETABLE_HOT void mixOutput(Runtime& r,WavetableEngine::Rack rack,float level) {
  for (unsigned lane = 0; lane < 3; ++lane) for (unsigned k = 0; k < kBlock; ++k) r.bus[0][lane][k] += r.bus[1][lane][k];
  if(rack)rack(r.bus[0][0],r.bus[0][1],kBlock); // Clean sub joins after the rack.
  float gain=r.outputGain<0?level:r.outputGain;const float step=(level-gain)/kBlock;r.outputGain=level;
  for(unsigned k=0;k<kBlock;++k){gain+=step;r.bus[0][0][k]=(r.bus[0][0][k]+r.bus[0][2][k])*gain;r.bus[0][1][k]=(r.bus[0][1][k]+r.bus[0][2][k])*gain;}
  r.limiter.process(kBlock,[&](unsigned n,unsigned c){return r.bus[0][c][n];},[&](unsigned n,unsigned c,float value){r.output[n*2+c]=SynthLimiter::wide(value);});
}
}  // namespace

namespace WavetableEngine {

WavetableSynth::Patch& patch() { return storedPatch; }
bool ready() { return runtime != nullptr; }
bool stageTable(uint32_t crc,void (*refill)()) {
  return runtime&&WavetableStore::stageRecall(crc,runtime->tableCrc==crc,refill);
}
bool resumeTable(uint32_t crc,void (*refill)()) {
  assert(SynthRender::job.idle());
  if(!runtime)return false;
  auto& r=*runtime;
  const bool same=r.tableCrc==crc;
  if(!WavetableStore::applyRecall(crc,same?nullptr:static_cast<uint8_t*>(r.allocation),refill)&&!same)return false;
  WavetableStore::discardRecall();
  if(!same)measureTables(r,refill);
  r.tableCrc=crc;r.tableReady=WavetableSynth::tableCrc(storedPatch)==crc;
  return true;
}
unsigned held() { unsigned n = 0; if (runtime) { for (const auto& v : runtime->voices) n += v.active && (v.held || v.sustained); for (const auto& p : runtime->pending) n += p.held(); } return n; }
unsigned heldLimit() { return runtime && runtime->mono.mode() != MonoSynth::Poly ? 1 : kHeld; }

void attackLoader(AttackLoader loader){loadAttack=loader;}
bool readAttack(unsigned frames,uint32_t crc,unsigned offset,uint8_t* bytes,unsigned count){
 if(!runtime||runtime->attackLength!=frames||runtime->attackCrc!=crc||offset>frames*2||count>frames*2-offset)return false;
 assert(SynthRender::job.idle());std::memcpy(bytes,reinterpret_cast<const uint8_t*>(runtime->attackSource?runtime->attackSource:runtime->attack)+offset,count);return true;
}
// The brightest level, averaged down to 32 points a cycle. The bank is only
// read here, as the render workers read it.
static_assert(MusicalSpi::kShapeTable==kFrames&&MusicalSpi::kShapeFrames*MusicalSpi::kShapeSamples<=144,"A shape reply is one catalog page");
bool readShape(uint32_t crc,unsigned first,uint8_t* bytes){
 if(!runtime||!runtime->tableReady||runtime->tableCrc!=crc||first+MusicalSpi::kShapeFrames>kFrames)return false;
 const TableLevel& level=runtime->levels[0];const unsigned span=(1u<<level.bits)/MusicalSpi::kShapeSamples;
 for(unsigned f=0;f<MusicalSpi::kShapeFrames;++f){
  const int16_t* frame=level.data+(first+f)*level.stride;
  for(unsigned i=0;i<MusicalSpi::kShapeSamples;++i){
   int32_t sum=0;for(unsigned k=0;k<span;++k)sum+=frame[i*span+k];
   bytes[f*MusicalSpi::kShapeSamples+i]=uint8_t(int8_t(sum/int32_t(span*256)));
  }
 }
 return true;
}
static_assert(MusicalSpi::kAttackShapeColumns<=144,"An attack picture is one catalog page");
bool readAttackShape(unsigned shape,unsigned descriptor,uint32_t crc,uint8_t* bytes){
 if(!runtime||shape>3)return false;
 const Runtime& r=*runtime;const int16_t* pcm;unsigned words,channels=1;
 if(shape<3){pcm=r.transients+kTransientOffsets[shape];words=kTransientLengths[shape];}
 else{
  words=descriptor&0x3fff;channels=(descriptor>>14)==AttackStereo32?2:1;
  if(!r.attackLength||r.attackLength!=words||r.attackCrc!=crc||words<channels)return false;
  pcm=r.attackSource?r.attackSource:r.attack;
 }
 assert(SynthRender::job.idle());
 const unsigned frames=words/channels;
 for(unsigned c=0;c<MusicalSpi::kAttackShapeColumns;++c){
  const unsigned from=c*frames/MusicalSpi::kAttackShapeColumns,to=std::max(from+1,(c+1)*frames/MusicalSpi::kAttackShapeColumns);
  int peak=0;
  for(unsigned i=from*channels;i<to*channels&&i<words;++i){const int v=pcm[i]<0?-int(pcm[i]):int(pcm[i]);if(v>peak)peak=v;}
  bytes[c]=uint8_t(std::min(255,(peak*255+16384)>>15));
 }
 return true;
}
bool reloadAttack(void (*refill)()){
  assert(SynthRender::job.idle());if(!runtime)return false;
  auto& r=*runtime;panic();unsigned frames=0;uint32_t crc=0;
  r.attackLength=0;r.attackCrc=0;
  if(loadAttack&&!loadAttack(r.attack,kAttackWords,frames,crc,refill)){FailureProbe::note(5);return false;}
  if(frames>kAttackWords||SampleProtocol::checksum(r.attack,frames)!=crc){FailureProbe::note(6);return false;}
  r.attackLength=frames;r.attackCrc=crc;
  AttackBake::reset(r.attackBake);if(r.attackSource)std::memcpy(r.attackSource,r.attack,frames*sizeof(int16_t));
  bakeAttack();return true;
}
// Bakes the held sound's attack fades into the playing copy: on load, and
// when a setting changes while editing (core 0, between blocks). A change
// costs its fade spans; the whole recording at most (~3 ms), editing only.
void bakeAttack(){
  if(!runtime||!runtime->attackSource)return;auto& r=*runtime;
  if(!r.attackLength||r.attackLength!=attackWords(storedPatch)||r.attackCrc!=WavetableSynth::attackCrc(storedPatch))return;
  const unsigned channels=attackStereo(storedPatch)?2:1;
  const auto region=WavetableSynth::attackRegion(storedPatch.parameters,r.attackLength/channels);
  const uint32_t began=clockUs();
  const unsigned frames=AttackBake::bake(r.attackBake,r.attack,r.attackSource,channels,{region.start,region.frames,storedPatch.parameters[WavetableSynth::AttackFadeIn],
      storedPatch.parameters[WavetableSynth::AttackFadeOut],option(WavetableSynth::AttackReverse,storedPatch.parameters[WavetableSynth::AttackReverse])==1});
  if(frames){const uint32_t us=clockUs()-began;bakeTiming.lastUs=us;bakeTiming.maxUs=std::max(bakeTiming.maxUs,us);bakeTiming.frames=frames;++bakeTiming.count;}
}
BakeTiming bakeTiming;
bool begin(void (*refill)()) {
  if (runtime) return true;
  const uint32_t began = clockUs();
  static_assert(kFrames==WavetableAsset::kFrames,"Wavetable frame count mismatch");
  constexpr size_t tableBytes = WavetableAsset::kPayload;
  const size_t sourceBytes = (kTransientSamples + kAttackWords + (1u << kSineBits) + 1) * sizeof(int16_t);
  const size_t bytes = tableBytes + ((sourceBytes + 15) & ~size_t(15));
  // The table needs the largest contiguous span. Take it before the smaller
  // allocations can split a free span around the still-live I2S buffers.
  FailureProbe::clear();
  void* table = SynthMemory::allocate(tableBytes);
  if (!table) { FailureProbe::note(1); return false; }
  void* memory = SynthMemory::allocate(sizeof(Runtime));
  FailureProbe::mark(1);
  if (!memory) { FailureProbe::note(2); SynthMemory::release(table); return false; }
  FailureProbe::mark(2);
  runtime = new (memory) Runtime{};
  Runtime& r = *runtime;
  r.allocation=table;
  r.workAllocation=SynthMemory::allocate(bytes-tableBytes);
  if (!r.workAllocation) { FailureProbe::note(3); stop(); return false; }
  FailureProbe::mark(3);
  r.bytes = bytes; r.tableBytes = tableBytes;r.tableCrc=WavetableStore::selectedCrc();r.tableReady=WavetableSynth::tableCrc(storedPatch)==r.tableCrc;
  auto* base = static_cast<uint8_t*>(r.workAllocation);
  r.transients = reinterpret_cast<int16_t*>(base); r.attack=r.transients+kTransientSamples; r.sine = r.attack + kAttackWords;
  // Without it the sound plays its recording unfaded.
  r.attackSource=static_cast<int16_t*>(SynthMemory::allocateWith(kAttackWords*sizeof(int16_t),1));
  if (!buildTables(r, refill)) { FailureProbe::note(4); stop(); return false; }
  measureTables(r, refill);
  if(!reloadAttack(refill)){stop();return false;}
  FailureProbe::mark(6);
  buildSources(r, refill);
  resolveConfigs(r);for(unsigned m=0;m<2;++m)r.clocks[m].reset(0x2545F491u+m*0x9E3779B9u);
  r.stats.tableBytes = uint32_t(tableBytes); r.stats.workBytes = uint32_t(bytes - tableBytes + sizeof(Runtime));
  r.stats.prepareMs = (clockUs() - began) / 1000;
  assert(SynthRender::job.idle());
  return true;
}
void stop() {
  assert(SynthRender::job.idle());
  if (!runtime) return;
  previous=telemetry();
  void* allocation = runtime->allocation;void* workAllocation=runtime->workAllocation; void* memory = runtime;void* source=runtime->attackSource;
  runtime->~Runtime(); runtime = nullptr;
  if(allocation)SynthMemory::release(allocation);
  if(workAllocation)SynthMemory::release(workAllocation);
  if(source)SynthMemory::release(source);
  SynthMemory::release(memory);
}
void panic() {
  assert(SynthRender::job.idle());if(!runtime)return;auto& r=*runtime;
  for(auto& v:r.voices)v=Voice{};for(auto& p:r.pending)p.clear();
  std::fill_n(r.output,kBlock*2,0);r.limiter.clear();r.sustain=false;r.monoPrevious=false;r.monoVoice=0;r.polyGlide.clear();
}
// Generic Engine* transport. Events apply on core 0 between blocks, so edits
// take effect at the next block; a route's key is in pressure, its range in velocity.
bool patchEvent(const MusicalSpi::Event& e) {
  using namespace WavetableSynth;
  switch (e.kind) {
    case MusicalSpi::EngineBegin: return e.id==kEngine&&transfer.begin(e.value?unsigned(e.value):kWords);
    case MusicalSpi::EngineWord: return transfer.write(e.id, uint32_t(e.value));
    case MusicalSpi::EngineCommit:
      if(!transfer.complete())return false;
      if(runtime&&tableCrc(transfer.patch)!=runtime->tableCrc){runtime->tableReady=false;panic();return false;}
      storedPatch=transfer.patch;if(runtime)runtime->tableReady=true;bakeAttack();return true;
    case MusicalSpi::EngineEdit: { if (e.id >= kEdits) return false; if(transfer.uploading)return false; auto& next=transfer.patch; next=storedPatch; if (!setWord(next, e.id, uint32_t(e.value)) || !valid(next) || (runtime&&tableCrc(next)!=WavetableStore::selectedCrc())) return false; storedPatch = next; if(attackSetting(e.id))bakeAttack(); return true; }
    case MusicalSpi::EngineRoute: { if(transfer.uploading)return false; auto& next=transfer.patch; next=storedPatch; if (!setRoute(next, e.id, e.pressure | uint32_t(e.velocity) << 16, e.value)) return false; storedPatch = next; return true; }
    default: return false;
  }
}
void event(const MusicalSpi::Event& e) {
  if(e.kind>=MusicalSpi::TuningBegin&&e.kind<=MusicalSpi::TuningCommit){
    if(!AudioTuning::receive(e)&&runtime)++runtime->stats.rejected;
    return;
  }
  if (e.kind >= MusicalSpi::EngineBegin && e.kind <= MusicalSpi::EngineRoute) {
    if (!patchEvent(e) && runtime) ++runtime->stats.rejected;
    return;
  }
  if (!runtime) return;
  Runtime& r = *runtime;
  if (e.kind == MusicalSpi::Off || e.kind == MusicalSpi::Pressure || e.kind == MusicalSpi::Retune)
    for (auto& p : r.pending) if (p.absorb(e)) return;
  switch (e.kind) {
    case MusicalSpi::MonoConfig: {
      MonoSynth::Config next;
      if (!MonoSynth::Config::read(e.id, e.value, next)) { ++r.stats.rejected; break; }
      if (next.mode() != r.mono.mode()) panic();
      r.mono = next;
      break;
    }
    case MusicalSpi::On: noteOn(e); break;
    case MusicalSpi::Off: { const int i = find(e.id, e.generation); if (i < 0 || !r.voices[i].held) break; Voice& v = r.voices[i]; v.held = false; v.release = e.velocity / 127.f;
      if (r.sustain) v.sustained = true; else releaseVoice(v); break; }
    case MusicalSpi::Pressure: { const int i = find(e.id, e.generation); if (i < 0 || !r.voices[i].held) break; auto& v = r.voices[i];
      v.pressureTarget = e.pressure / 65535.f; if (v.pressureFresh || e.reserved == MusicalSpi::kLandingPressure) { v.pressure = v.pressureTarget; v.pressureFresh = v.pressureFresh && !e.pressure; } break; }  // A landing skips the step ramp; the zero sent with a note-on is not one.
    case MusicalSpi::Legato: {
      const int i = find(e.id, e.generation);
      if (r.mono.mode() != MonoSynth::Legato || i < 0 || !r.voices[i].held ||
          !supportedPitch(e.value, r.bend)) { ++r.stats.rejected; break; }
      auto& v = r.voices[i];
      const float pitch = relativePitch(e.value);
      v.glide.start(v.pitch + v.glide.offset, pitch, r.mono, kDt);
      v.logPitch = e.value;
      v.pitch = pitch;
      v.pressureTarget = e.pressure / 65535.f;
      if (r.mono.followVelocity()) v.velocity = e.velocity / 127.f;
      break;
    }
    // Held notes and release tails alike; a nonzero pressure glides (Dynamic JI).
    case MusicalSpi::Retune: { const int i = find(e.id, e.generation); if(i>=0){if(supportedPitch(e.value,r.bend)){auto& v=r.voices[i];const float to=relativePitch(e.value);MonoSynth::retune(v.glide,v.pitch,to,e.pressure,kDt);v.logPitch=e.value;v.pitch=to;}else ++r.stats.rejected;} break; }
    case MusicalSpi::Bend: {
      const float bend=e.value/65536.f;bool valid=std::fabs(bend)<=2;
      for(const auto& v:r.voices)if(v.active)valid&=supportedPitch(v.logPitch,bend);
      if(valid)r.bend=bend;else ++r.stats.rejected;break;
    }
    case MusicalSpi::Tilt: r.tilt[0] = e.value / 32767.f; r.tilt[1] = (int(e.pressure) - 32767) / 32767.f; break;
    case MusicalSpi::PerformanceInput:
      r.joystick = e.value / 32767.f; r.pedal = e.pressure / 65535.f;
      if (r.sustain && !e.id) for (auto& v : r.voices) if (v.active && v.sustained) { v.sustained = false; releaseVoice(v); }
      r.sustain = e.id != 0; break;
    case MusicalSpi::Panic: panic(); break;
    default: break;
  }
}
void worker() { SynthRender::job.worker(); }
void renderWorker() {
  const uint32_t began = clockUs(); renderCore(1); runtime->coreUs[1] = clockUs() - began;
}
const int32_t* render(Rack rack, float outputGain) {
  if (!runtime) return nullptr;
  Runtime& r = *runtime; const uint32_t began = clockUs();
  serviceSteals(r);
  resolveConfigs(r);
  bool changed=false;
  for(unsigned id=0;id<kParameters;++id){const float value=storedPatch.parameters[id]/65535.f;changed|=value!=r.base[id];r.base[id]=value;}
  bool routed[kParameters]={};r.springRouted=false;r.activeRouteCount=0;bool routeCurved=false;
  for(unsigned i=0;i<kRoutes;++i){
    const auto& route=storedPatch.routes[i];
    if(!routeActive(route))continue;
    routeCurved|=WavetableSynth::routeCurve(storedPatch,i)!=0;
    r.activeRoutes[r.activeRouteCount++]=i;
    routed[route.destination]=true;r.springRouted|=route.source==Spring;
  }
  for(unsigned id=0;id<kParameters;++id)changed|=routed[id]!=r.routed[id];
  {
    uint8_t live[WavetableSynth::kModifiers];unsigned liveCount=0,count=0;
    r.rackModifierCount=0;r.rackLfo=0;r.inputModifierCount=0;
    for(unsigned m=0;m<WavetableSynth::kModifiers;++m){
      const auto& mod=storedPatch.modifiers[m];if(mod.source==SourceCount||!mod.depth)continue;
      live[liveCount++]=uint8_t(m);
      const unsigned cell=connection(mod)-WavetableSynth::kRackConnection;
      if(connection(mod)>=WavetableSynth::kRackConnection&&cell/SynthFx::kSources==WavetableSynth::kRackInputTarget){
        const unsigned k=r.inputModifierCount++;r.inputModifiers[k]=uint8_t(m);r.inputSources[k]=uint8_t(cell%SynthFx::kSources);r.springRouted|=mod.source==Spring;
      }else if(connection(mod)>=WavetableSynth::kRackConnection){
        const unsigned k=r.rackModifierCount++;r.rackModifiers[k]=uint8_t(m);r.rackLfo|=(mod.source==Lfo1?1u:0u)|(mod.source==Lfo2?2u:0u);
        r.rackCells[k]=uint8_t(connection(mod)-WavetableSynth::kRackConnection);
      }
    }
    for(unsigned i=0;i<r.activeRouteCount;++i){
      r.modifierStart[i]=uint8_t(count);
      for(unsigned k=0;k<liveCount;++k){const auto& mod=storedPatch.modifiers[live[k]];if(connection(mod)==r.activeRoutes[i]){r.activeModifiers[count++]=live[k];r.springRouted|=mod.source==Spring;}}
    }
    r.modifierStart[r.activeRouteCount]=uint8_t(count);
    if(liveCount||routeCurved)for(unsigned c=0;c<WavetableSynth::kMatrixCurves;++c){
      bool moved=false;for(unsigned i=0;i<WavetableSynth::kCurveWords;++i)moved|=r.matrixCurveWords[c][i]!=storedPatch.curves[c][i];
      if(moved){for(unsigned i=0;i<WavetableSynth::kCurveWords;++i)r.matrixCurveWords[c][i]=storedPatch.curves[c][i];prepareCurve(r.matrixCurves[c],storedPatch.curves[c]);}
    }
  }
  if(changed){
    r.routedIdCount=0;
    for(unsigned id=0;id<kParameters;++id){r.routed[id]=routed[id];if(routed[id])r.routedIds[r.routedIdCount++]=uint8_t(id);}
    for(auto* values:r.values)std::copy_n(r.base,kParameters,values);
  }
  for(unsigned m=0;m<2;++m)r.clocks[m].advance(r.modConfig[m],kDt);
  r.laneCount[0]=r.laneCount[1]=0;
  for(unsigned i=0,dealt=0;i<kVoices;++i)if(r.voices[i].active){const unsigned core=1-(dealt++&1);r.lanes[core][r.laneCount[core]++]=uint8_t(i);}
  SynthRender::job.start(renderWorker);
  renderCore(0); r.coreUs[0] = clockUs() - began;
  SynthRender::job.join();
  const uint32_t mixBegan = clockUs();
  for(auto& v:r.voices){r.stats.levelChanges+=v.levelChanges;v.levelChanges=0;}
  mixOutput(r,rack,outputGain);
  const uint32_t end = clockUs();
#ifdef HEXBOARD_HOST_TEST
  const uint32_t renderUs = simulatedUs ? simulatedUs : end - began;
#else
  const uint32_t renderUs = end - began;
#endif
  if (renderUs < kHotUs) r.hotBlocks = 0;
  else if (++r.hotBlocks >= kHotBlocks) governor(r);
  auto& s = r.stats; ++s.blocks;
  s.renderMaxUs = std::max(s.renderMaxUs, end - began); s.mixMaxUs = std::max(s.mixMaxUs, end - mixBegan);
  s.core0MaxUs = std::max(s.core0MaxUs, r.coreUs[0]); s.core1MaxUs = std::max(s.core1MaxUs, r.coreUs[1]);
  return r.output;
}
// The rack calls both from its block on core 0, so they run from SRAM.
WAVETABLE_HOT bool rackScale(float (&scale)[SynthFx::kTargets][SynthFx::kSources],const Modulation::Sources& sources){
  if(!runtime||!runtime->rackModifierCount)return false;
  Runtime& r=*runtime;
  for(auto& row:scale)for(auto& v:row)v=1;
  for(unsigned k=0;k<r.rackModifierCount;++k){
    const auto& m=storedPatch.modifiers[r.rackModifiers[k]];const unsigned c=r.rackCells[k];
    scale[c/SynthFx::kSources][c%SynthFx::kSources]*=modifierScale(m,sources.value[m.source],matrixCurve);
  }
  return true;
}
WAVETABLE_HOT unsigned rackLfo(){return runtime?runtime->rackLfo:0u;}
#ifdef HEXBOARD_HOST_TEST
void simulateRenderUs(uint32_t us) { simulatedUs = us; }
#endif
Telemetry telemetry() {
  if (!runtime) return previous;
  auto t = runtime->stats; t.tuningRevision=AudioTuning::revision; t.tuningSteps=AudioTuning::grid.count;t.attackFrames=runtime->attackLength;t.attackCrc=runtime->attackCrc; t.limitedBlocks = runtime->limiter.limiter.limitedBlocks; t.limiterMinimumGain = runtime->limiter.limiter.minimumGain; return t;
}
}  // namespace WavetableEngine
