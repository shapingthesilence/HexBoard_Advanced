#include "speed.h"
#include "hot_path.h"
#include "physical_engine.h"
#include "physical_model.h"
#include "modulation_sources.h"
#include "output_limiter.h"
#include "body.h"
#include "rack.h"
#include "sample_exciter.h"
#ifndef HEXBOARD_HOST_TEST
#include "exciter_store.h"
#endif
#include "render_job.h"
#include "synth_memory.h"
#ifdef HEXBOARD_HOST_TEST
#include "../../../../../src/synth/voice_selection.h"
#include "../../../../../src/synth/voice_steal.h"
#else
#include "voice_selection.h"
#include "voice_steal.h"
#endif
#include <cmath>
#include <cstring>
#include <cassert>
#ifndef HEXBOARD_HOST_TEST
#include <pico.h>
#include <pico/time.h>
#endif

// Physical Strings as an instrument: which key owns which string, the events
// that play and shape them, and the output stage after the strings are mixed.
// The strings themselves are PhysicalModel.
namespace {
bool initialized = false;
// Every voice is one string, half on each core.
constexpr unsigned slots = PhysicalEngine::kVoiceSlots, split = (slots + 1) / 2;
unsigned nextSlot = 0;
struct Owner { uint16_t id = 0; uint32_t generation = 0, released = 0; bool held = false; double pitch = 0; uint32_t started=0; };
// Physical Strings' voice ownership lives in its image; prepare() resets it.
HB_PHYSICAL_DATA Owner owners[PhysicalEngine::kVoiceSlots];
bool sustainPedal=false;HB_PHYSICAL_DATA uint8_t sustained[PhysicalEngine::kVoiceSlots]={};
// Physical Strings notes waiting for a stolen slot to fade (VoiceSteal).
HB_PHYSICAL_DATA VoiceSteal::Pending stealPending[PhysicalModel::kObjects];
VoiceSteal::Pending* waitingFor(unsigned slot){return slot<PhysicalModel::kObjects?&stealPending[slot]:nullptr;}

MonoSynth::Config monoConfig;bool monoPrevious=false;double monoLastPitch=0;
HB_PHYSICAL_DATA MonoSynth::PolyGlide<PhysicalEngine::kVoiceSlots> polyGlide;uint32_t blocks=0;
unsigned heldLimit=PhysicalEngine::kHeldVoices;
uint32_t age = 0;
SynthEngine::Telemetry stats;
// Physical's output stage: its Body, the shared FX rack, then the shared
// lookahead limiter writes the wide DAC block, all in its fixed effects slot.
struct PhysicalOutput {
  SynthRack::State rack;
  StringBody::State body;
  SynthLimiter::Lookahead<PhysicalEngine::kBlockFrames> limiter;
  int32_t wide[PhysicalEngine::kBlockFrames*2]={};
};
PhysicalOutput* output=nullptr;
unsigned effectsMask=0;
// The rack's output gain follows its last effect, so turning a sound down
// there never changes how hard the effects are driven. It joins the export
// scale and moves a quarter of the way to its target each block. Each
// engine's own level stays with its voices, ahead of the rack.
float outputGain=1;
void physicalLfo(Modulators::Config& config){config=PhysicalModulation::config();}
void physicalLfo2(Modulators::Config& config){config=PhysicalModulation::workspace().secondControls;}
void physicalConfigured(const MusicalSpi::FxRack& rack){
  // Count the same active effects as the renderer, including after a live
  // bypass transition. Keep the existing three-effect quality threshold.
  const unsigned bypass=rack.values[SynthFx::kEqRow4][SynthFx::kBypass];
  unsigned count=0;
  for(auto id:rack.order)if(id && !SynthFx::bypassed(bypass,id))++count;
  PhysicalModel::effectsBusy(count>=3);
}
SynthRack::Host rackHost(){return {physicalLfo,physicalConfigured,PhysicalModulation::rackScale,PhysicalModulation::rackLfo,physicalLfo2};}
uint32_t clockUs();
unsigned memoryTaps=0, memoryWrite=0;
float* memoryRing=nullptr;
volatile int32_t memorySink=0;
constexpr unsigned memoryFrames=131072;
// Diagnostic PSRAM load: taps a long stereo ring the way a long delay would.
void memoryWork(const float* samples,unsigned len){
  if(!memoryRing||!memoryTaps)return;
  const uint32_t start=clockUs();float sum=0;
  float scratch[PhysicalEngine::kBlockFrames+1];
  // Long feedback delays can stage contiguous blocks in SRAM. Reuse the
  // adjacent interpolation sample instead of fetching it again each frame.
  for(unsigned ch=0;ch<2;++ch){float* ring=memoryRing+ch*memoryFrames;
    for(unsigned t=0;t<memoryTaps;++t){unsigned at=(memoryWrite-44100-t*(memoryFrames/(memoryTaps+1)))&(memoryFrames-1);
      unsigned first=std::min(len+1,memoryFrames-at);memcpy(scratch,ring+at,first*sizeof(float));
      if(first<len+1)memcpy(scratch+first,ring,(len+1-first)*sizeof(float));
      for(unsigned i=0;i<len;++i){sum+=scratch[i];sum+=scratch[i+1];}
    }
    unsigned first=std::min(len,memoryFrames-memoryWrite);memcpy(ring+memoryWrite,samples+ch*len,first*sizeof(float));
    if(first<len)memcpy(ring,samples+ch*len+first,(len-first)*sizeof(float));
  }
  memoryWrite=(memoryWrite+len)&(memoryFrames-1);
  memorySink=int32_t(sum*8388608.f);uint32_t us=clockUs()-start;stats.psramTotalUs+=us;stats.psramMaxUs=std::max(stats.psramMaxUs,us);++stats.psramBlocks;
}
#if defined(__GNUC__) && !defined(__clang__)
#pragma GCC push_options
#pragma GCC optimize ("O3")
#endif
// Physical's output stage: its Body, the shared FX rack, the output gain, then
// the shared lookahead limiter writes the wide DAC block.
// flatten keeps Body, limiter and export accessors inline, in SRAM with the loop.
HB_PHYSICAL_PART("output") __attribute__((flatten)) void physicalOutput(float* samples, uint32_t& bodyUs, uint32_t& rackUs) {
  constexpr unsigned len=PhysicalEngine::kBlockFrames;
  float* const left=samples;float* const right=samples+len;
  // Body precedes the ordered FX rack in the wide bus; no per-voice gain loss.
  const auto start=clockUs();
  if(output->body.begin())for(unsigned i=0;i<len;++i){
    const float wet=output->body.step(.5f*(left[i]+right[i]));
    const float dry=1-.25f*output->body.mix,amount=.75f*output->body.mix;
    left[i]=dry*left[i]+amount*wet;right[i]=dry*right[i]+amount*wet;
  }
  const auto beforeRack=clockUs();
  SynthRack::process(left,right,len);
  rackUs=clockUs()-beforeRack;
  bodyUs=beforeRack-start;
  memoryWork(samples,len);
  const float level=outputGain;
  output->limiter.process(len,[&](unsigned n,unsigned c){return samples[n+c*len]*level;},
    [&](unsigned n,unsigned c,float value){output->wide[2*n+c]=SynthLimiter::wide(value);});
}
#if defined(__GNUC__) && !defined(__clang__)
#pragma GCC pop_options
#endif

uint32_t clockUs() {
#ifndef HEXBOARD_HOST_TEST
  return time_us_32();
#else
  return 0;
#endif
}
struct EventTiming {
  uint32_t start = clockUs();
  ~EventTiming() { const uint32_t elapsed = clockUs() - start; if (elapsed > stats.maxEventUs) stats.maxEventUs = elapsed; }
};
bool supportedPitch(double pitch, float bend) {
  const double logHz = pitch + double(bend) / 12;
  return logHz >= std::log2(double(PhysicalModel::kMinimumHz)) - 1.0 / MusicalSpi::kPitchScale &&
         logHz <= std::log2(double(PhysicalModel::kMaximumHz)) + 1.0 / MusicalSpi::kPitchScale;
}
// Only the worker writes this. job.join publishes the completed duration.
uint32_t upperUs;
void renderUpperStrings() {
  const auto start=clockUs();
  PhysicalModel::render(split, slots, 1);
  upperUs=clockUs()-start;
}
// Only the selected exciter's Physical kernel image is resident. A patch that
// needs another one fades sounding voices, then silences them while it loads;
// a new note loads it at once. Core 0, between render jobs.
// Muted maintenance, outside the DSP graph (a render memory audit boundary).
__attribute__((noinline)) void replaceExciter() {
  const uint32_t began=clockUs();PhysicalEngine::panic();PhysicalModel::loadExciter();
  stats.exciterLoadUs=std::max(stats.exciterLoadUs,clockUs()-began);
}
void settleExciter(bool now) {
  if(PhysicalModel::exciterDue(PhysicalModel::anyAudible(),now))replaceExciter();
}
}  // namespace
namespace PhysicalEngine { void serviceSteals(); void panic(); }
namespace {
// One block of Physical Strings.
const int32_t* block() {
  const uint32_t profileStart=clockUs();
  PhysicalEngine::serviceSteals();
  settleExciter(false);
  if(PhysicalModulation::mask()){stats.modulationMask=PhysicalModulation::mask();++stats.modulationBlocks;}
  PhysicalModulation::beginBlock(float(PhysicalEngine::kBlockFrames)/PhysicalEngine::kSampleRate);
  // Use the most recently completed shared rack snapshot. This keeps
  // polyphonic expression out of the shared resonator and advances no LFO twice.
  uint16_t body[4];
  for(unsigned j=0;j<4;++j){
    const unsigned row=PhysicalModulation::kBodyRow+j;
    const float base=output->rack.activeFx.values[4][j];
    const float offset=PhysicalModulation::used(row)?
        PhysicalModulation::sum(row,~0u,output->rack.sources):0.f;
    body[j]=uint16_t(std::clamp(base+(j==1?-65535.f:65535.f)*offset,0.f,65535.f));
  }
  const auto* settings=PhysicalModulation::workspace().settings;
  output->body.resolve(body,settings[PhysicalPitch::kCustomBody]?settings+PhysicalPitch::kBodyModes:nullptr);
  const auto active=PhysicalModel::beginBlock();
  const uint32_t settledAt=clockUs();
  outputGain+=.25f*(SynthRack::outputGain()-outputGain);
  SynthRender::job.start(renderUpperStrings);
  const auto lowerStart=clockUs();
  PhysicalModel::render(0,split,0);
  const auto beforeJoin=clockUs();
  SynthRender::job.join();
  const uint32_t renderedAt=clockUs();
  uint32_t bodyUs,rackUs;
  physicalOutput(PhysicalModel::mix(),bodyUs,rackUs);
  const uint32_t finishedAt=clockUs(),elapsed=finishedAt-profileStart;
  const bool reduced=PhysicalModel::renderTime(elapsed);
  // Muted preparation calls block() directly, before the first public render.
  if(!blocks)return output->wide;
  stats.activePeak=std::max<uint32_t>(stats.activePeak,active);
  stats.sampleTierBlocks+=reduced;
  if(blocks==1 || elapsed>stats.stagePeakUs){
    stats.stagePeakUs=elapsed;
    stats.stagePeakBlock=blocks;
    stats.settleAtPeakUs=settledAt-profileStart;
    stats.physicsAtPeakUs=renderedAt-settledAt;
    stats.mixAtPeakUs=finishedAt-renderedAt;
    stats.lowerUs=beforeJoin-lowerStart;
    stats.upperUs=upperUs;
    stats.joinUs=renderedAt-beforeJoin;
    stats.bodyUs=bodyUs;
    stats.rackUs=rackUs;
  }
  return output->wide;
}
// A strike, or the release of a string that was struck.
void strike(unsigned slot, float velocity) {
  if(velocity>0)PhysicalModel::noteOn(slot,velocity);
  else if(PhysicalModel::voice(slot).velocity>0)PhysicalModel::noteOff(slot);
}
// The string's pitch, then the strike if there is one (NaN: a retune).
void wireNote(unsigned slot, double logHz, float velocity) {
  PhysicalModel::pitch(slot,float(logHz - MusicalSpi::kLog2A4Hz));
  if (!std::isnan(velocity)) strike(slot, velocity);
}
float physicalAmplitude(float level) { return 0.28f * powf(10.0f, (-12 + 36 * level) / 20); }
void applyPhysicalLevel() { PhysicalModel::level(physicalAmplitude(PhysicalModel::outputLevel())); }

// Allocate the extended delay for the selected register. Per-note modulation
// never changes voice ownership or steals another held string.
bool stringBass(double logHz,float bend){
 return MusicalSpi::physicalBass(logHz,bend+int(PhysicalModulation::workspace().settings[PhysicalPitch::kCoarse])-int(PhysicalPitch::kSemitones));
}
int bassSlot(int except=-1){
 int result=-1;
 for(unsigned i=0;i<slots;++i)if(int(i)!=except&&owners[i].id&&(owners[i].held||PhysicalModel::audible(i))&&stringBass(owners[i].pitch,stats.bendSemitones))
  if(result<0||(owners[i].held&&!owners[result].held)||(owners[i].held==owners[result].held&&int32_t(owners[i].started-owners[result].started)>0))result=i;
 return result;
}
void keepBass(int keep,bool fresh=false){
 for(unsigned i=0;i<slots;++i)if(int(i)!=keep&&owners[i].id&&stringBass(owners[i].pitch,stats.bendSemitones)){
  PhysicalModel::retireVoice(i);owners[i]={};sustained[i]=0;
 }
 PhysicalModel::bassVoice(keep,fresh);
}
}


namespace PhysicalEngine {
static Preparation prep;
Preparation preparation() { return prep; }
bool ready() { return initialized; }
void telemetry(SynthEngine::Telemetry& result) {
  const auto rejected=result.rejected;
  result=stats;result.rejected+=rejected;
  if(!initialized)return;
  if(output){result.limitedBlocks=output->limiter.limiter.limitedBlocks;result.limiterMinimumGain=output->limiter.limiter.minimumGain;result.limiterInputPeak=output->limiter.limiter.peak;}
  result.qualityTier=PhysicalModel::qualityTier();result.shedTails=PhysicalModel::shedTails();result.sampleBlocks=PhysicalModel::sampleBlocks();result.sampleFrames=SampleExciter::buffer().length;result.sampleCrc=result.sampleFrames?SampleExciter::buffer().expectedCrc:0;result.sampleEnabled=SampleExciter::buffer().enabled;
  result.contactCollisions=PhysicalModel::collisions();
  result.exciter=unsigned(PhysicalModel::exciter());result.exciterLoads=PhysicalModel::exciterLoads();
  result.bodyBlocks=output->body.blocks;result.bodyPeak=output->body.peak;result.pinHits=PhysicalModel::pinHits();result.wanderBlocks=PhysicalModel::wanderBlocks();
  result.modelBassLoans=PhysicalModel::bassTransfers();
  result.normalizationGain=PhysicalModel::normalizationGain();result.boundedSamples=PhysicalModel::boundedSamples();
}
void stop() {
  assert(SynthRender::job.idle());
  if(memoryRing){SynthMemory::release(memoryRing);memoryRing=nullptr;}
  if (!initialized) return;
  telemetry(stats); // Preserve completed-run diagnostics before reuse.
  SampleExciter::buffer().release();
  SynthRack::end();output=nullptr;
  PhysicalModel::end();
  initialized = false;
}
void memoryForNextBegin(unsigned taps){memoryTaps=std::min(taps,16u);}
void effectsForNextBegin(unsigned mask) { effectsMask=mask&63; }
bool begin(void (*refill)()) {
  const uint32_t began=clockUs();
  prep={};stats={};blocks=0;
  EngineMemory::construct<PhysicalOutput,EngineMemory::kEffectsOffset,EngineMemory::kEffectsBytes>();output=&EngineMemory::view<PhysicalOutput,EngineMemory::kEffectsOffset>();
  if(!SampleExciter::reset()){output=nullptr;return false;}
#ifndef HEXBOARD_HOST_TEST
  if(!ExciterStore::loadSelected(refill)){SampleExciter::buffer().release();output=nullptr;return false;}
#endif
  nextSlot = 0;
  for (auto& owner : owners) owner = {};memset(sustained,0,sizeof(sustained));for(auto& p:stealPending)p.clear();sustainPedal=false; age = 0;
  monoConfig={};monoPrevious=false;polyGlide.clear();
  heldLimit=kHeldVoices;
  stats.heldLimit=heldLimit;stats.voiceSlots=slots;
  // The strings' delay memory first, then the rack's reverb and chorus. Live
  // edits allocate nothing.
  if(!PhysicalModel::begin(split)){SampleExciter::buffer().release();output=nullptr;return false;}
  if (refill) refill();
  initialized = true;
  if(!SynthRack::begin(rackHost(),&output->rack)){stop();return false;}
  SynthRack::start(effectsMask);
  if(refill)refill();
  // Voices alternate left and right of centre; the string's two pickups
  // spread from there with Stereo width.
  for (unsigned i = 0; i < slots; ++i) PhysicalModel::pan(i, i % 2 ? 0.65f : 0.35f);
  applyPhysicalLevel();
  outputGain=SynthRack::outputGain();
  // Exercise one attack and release per string, muted, so the first played
  // note finds every path already run and nothing left to allocate.
  const uint32_t beforeWarmup=SynthMemory::allocations();
  const uint32_t warmupStarted=clockUs();
  prep.setupUs=warmupStarted-began;
  prep.warmupBlocks=slots*2;
  for (unsigned slot = 0; slot < slots; ++slot) {
    wireNote(slot, std::log2(261.6255653), .2f); block();if(refill)refill();
    strike(slot, 0); block();if(refill)refill();
  }
  const uint32_t warmupEnded=clockUs();
  prep.warmupUs=warmupEnded-warmupStarted;
  prep.warmupAllocations=SynthMemory::allocations()-beforeWarmup;
  stats.fxBlocks=0;stats.fxInputPeak=0;for(auto& peak:stats.fxPeaks)peak=0;
  if(memoryTaps) {
    memoryRing=static_cast<float*>(SynthMemory::allocateWith(memoryFrames*2*sizeof(float),SynthMemory::kExternalRam));
    if(!memoryRing){stop();return false;}
    memset(memoryRing,0,memoryFrames*2*sizeof(float));memoryWrite=0;
    stats.psramTaps=memoryTaps;stats.psramBytes=memoryFrames*2*sizeof(float);
  }
  panic();
  stats.modelMemoryBytes = PhysicalModel::memoryBytes();
  stats.modelDelayAllocations = PhysicalModel::delayAllocations();
  prep.finalizeUs=clockUs()-warmupEnded;
  return true;
}

unsigned held() { if(!initialized)return 0;unsigned count = 0; for (const auto& o : owners) count += o.held; for (const auto& p : stealPending) count += p.held(); return count; }
void panic() {
  monoPrevious=false;
  if (!initialized) return;
  polyGlide.clear(); // In the engine image: only while it is loaded.
  // Hard silence without freeing anything. New notes re-use the prepared
  // state; tails cannot survive a lost-link panic.
  PhysicalModel::silence();
  for (auto& owner : owners) owner = {};memset(sustained,0,sizeof(sustained));for(auto& p:stealPending)p.clear();sustainPedal=false;
  SynthRack::panic();
  output->body.clear();output->limiter.clear();
  PhysicalModel::panic();
}
void resetForPreset(){
 panic();if(!initialized)return;
 PhysicalModel::resetControls();SampleExciter::buffer().enabled=false;applyPhysicalLevel();
 SynthRack::reset();
}
void startNote(unsigned slot,const MusicalSpi::Event& e,double pitch);
void event(const MusicalSpi::Event& e) {
  if (!initialized) return;
  // Core 0 owns intake and calls this only between completed render jobs, so
  // every change below lands whole before the next block.
  EventTiming timing;
  if(e.kind==MusicalSpi::MonoConfig){
    MonoSynth::Config next;
    if(!MonoSynth::Config::read(e.id,e.value,next)){if(e.id)++stats.rejected;return;}
    if(next.mode()!=monoConfig.mode()){panic();monoPrevious=false;}monoConfig=next;PhysicalModel::mono(next.mode()!=0);stats.heldLimit=next.mode()?1:kHeldVoices;return;
  }
  // Engine patches belong to the wavetable; Physical Strings holds none.
  if(e.kind==MusicalSpi::EngineEdit||e.kind==MusicalSpi::EngineRoute||(e.kind>=MusicalSpi::EngineBegin&&e.kind<=MusicalSpi::EngineCommit)){++stats.rejected;return;}
  if(e.kind>=MusicalSpi::SampleBegin&&e.kind<=MusicalSpi::SampleLoop){
    auto& sample=SampleExciter::buffer();
    if(e.kind==MusicalSpi::SampleBegin)sample.begin(e.id,uint32_t(e.value));
    else if(e.kind==MusicalSpi::SampleData)sample.write(e.id,e.value);
    else if(e.kind==MusicalSpi::SampleCommit)sample.commit();
    else if(e.kind==MusicalSpi::SampleLoop){if(!sample.configureLoop({e.id,uint16_t(e.value),uint16_t(uint32_t(e.value)>>16),e.velocity}))++stats.rejected;}
    else {sample.enabled=e.id!=0;sample.gain=2.f*e.value/65535;sample.direct=e.pressure/65535.f;PhysicalModel::parameter(MusicalSpi::SampleDirect,sample.direct);}
    return;
  }
  if((e.kind>=MusicalSpi::FxOrder && e.kind<=MusicalSpi::FxCommit)||e.kind==MusicalSpi::FxStep||e.kind==MusicalSpi::FxRoute||e.kind==MusicalSpi::FxRoutePair) {
    SynthRack::event(e); // Engines without the rack ignore FX events.
    return;
  }
  if(e.kind==MusicalSpi::ControllerRoute){PhysicalModel::connect(e.id,e.velocity+7,e.value);return;}
  if(e.kind==MusicalSpi::PerformanceInput){
    SynthRack::event(e);
    PhysicalModel::controller(e.value/32767.f,e.pressure/65535.f);
    if(sustainPedal&&!e.id)for(unsigned i=0;i<slots;++i)if(sustained[i]){PhysicalModel::releaseVelocity(i,sustained[i]-1);strike(i,0);sustained[i]=0;}
    sustainPedal=e.id!=0;return;
  }
  if(e.kind==MusicalSpi::Tilt){SynthRack::event(e);PhysicalModel::motion(float(e.value)/32767,(int(e.pressure)-32767)/32767.f);return;}
  if(e.kind==MusicalSpi::Rock){SynthRack::event(e);return;}
  if(e.kind==MusicalSpi::MatrixWords){
    if(PhysicalModel::presetStaging()&&e.id%4==0&&e.id<MusicalSpi::kMatrixStart+PhysicalMatrix::kWords){
      auto& w=PhysicalModulation::workspace();
      for(unsigned j=0;j<4;++j){
        unsigned id=e.id+j;
        uint16_t v=uint16_t((j<2?uint32_t(e.value):e.generation)>>(16*(j&1)));
        if(id<MusicalSpi::kModSettings)PhysicalModel::modSetting(id,v);
        else if(id>=MusicalSpi::kMatrixStart){w.incoming.words[id-MusicalSpi::kMatrixStart]=v;w.dirty=true;}
      }
    }
    return;
  }
  if(e.kind==MusicalSpi::ModSettingsPair){
    if(PhysicalModel::presetStaging()){
      PhysicalModel::modSetting(e.id,uint32_t(e.value)&65535);
      PhysicalModel::modSetting(e.id+1,uint32_t(e.value)>>16);
    }
    return;
  }
  if(e.kind==MusicalSpi::ModSetting){PhysicalModel::modSetting(e.id,e.value);return;}
  if(e.kind==MusicalSpi::ModRoutePair){
    if(PhysicalModel::presetStaging()){
      PhysicalModel::connect(e.id,5,e.value);
      PhysicalModel::connect(e.id,6,int32_t(e.generation)-65536);
    }
    return;
  }
  if(e.kind==MusicalSpi::ModRoute){PhysicalModel::connect(e.id,e.velocity+5,e.value);return;}
  if(e.kind==MusicalSpi::TiltRoute){PhysicalModel::connect(e.id,e.velocity+3,e.value);return;}
  if (e.kind == MusicalSpi::Panic) { panic(); return; }
  if (e.kind == MusicalSpi::PresetBegin || e.kind == MusicalSpi::PresetCommit) {
     {
      if (e.kind == MusicalSpi::PresetBegin) PhysicalModel::beginPreset();
      else { PhysicalModel::commitPreset(); applyPhysicalLevel(); }
    }
    return;
  }
  if (e.kind == MusicalSpi::Parameter || e.kind == MusicalSpi::Route) {
    if (e.id >= MusicalSpi::kPhysicalParameters ||
        (e.kind == MusicalSpi::Parameter && (e.value < 0 || e.value > 65535)) ||
        (e.kind == MusicalSpi::Route && (e.velocity >= MusicalSpi::kPhysicalSources || !MusicalSpi::validPhysicalRoute(e.id, e.velocity, e.value)))) {
      ++stats.rejected; return;
    }
     {
      if (e.kind == MusicalSpi::Parameter) {
        PhysicalModel::parameter(e.id, float(e.value) / 65535);
        if (e.id == MusicalSpi::OutputLevel && !PhysicalModel::presetStaging()) applyPhysicalLevel();
      }
      else PhysicalModel::connect(e.id, e.velocity, e.value);
    }
    return;
  }
  if (e.kind == MusicalSpi::Bend) {
    const float bend = float(e.value) / 65536;
    if (bend < -2 || bend > 2) { ++stats.rejected; return; }
    for (unsigned i = 0; i < slots; ++i)
      if (owners[i].id && PhysicalModel::audible(i) && !supportedPitch(owners[i].pitch, bend)) {
        ++stats.rejected; return;
      }
    PhysicalModel::bend(bend/12);
    stats.bendSemitones = bend;keepBass(bassSlot()); ++stats.bends; return;
  }
  if((e.kind==MusicalSpi::Off||e.kind==MusicalSpi::Pressure||e.kind==MusicalSpi::Retune))
    for(auto& p:stealPending)if(p.absorb(e))return;
  int found = -1;
  for (unsigned i = 0; i < slots; ++i)
    if (owners[i].id == e.id && owners[i].generation == e.generation) found = i;
  if (e.kind == MusicalSpi::Off) {
    if (found >= 0 && owners[found].held) {
      if(sustainPedal){sustained[found]=e.velocity+1;owners[found].held=false;owners[found].released=++age;return;}
      PhysicalModel::releaseVelocity(found, e.velocity);
      strike(found,0);
      owners[found].held = false; owners[found].released = ++age;
    }
    return;
  }
  if (e.kind == MusicalSpi::Pressure) {
    if (found >= 0 && owners[found].held) {
      PhysicalModel::pressure(found, e.pressure, e.reserved == MusicalSpi::kLandingPressure);
      ++stats.pressures;
    }
    return;
  }
  if(e.kind==MusicalSpi::Legato){
    const double pitch=double(e.value)/MusicalSpi::kPitchScale;
    if(monoConfig.mode()!=MonoSynth::Legato||found<0||!owners[found].held||!supportedPitch(pitch,stats.bendSemitones)){++stats.rejected;return;}
    PhysicalModel::glide(found,owners[found].pitch+PhysicalModel::glideOffset(found),pitch,monoConfig,false);
    wireNote(found,pitch,NAN);owners[found].pitch=monoLastPitch=pitch;if(stringBass(pitch,stats.bendSemitones))keepBass(found);
    if(monoConfig.followVelocity())PhysicalModel::velocity(found,e.velocity/127.f);
    PhysicalModel::pressure(found,e.pressure);++stats.retunes;return;
  }
  if (e.kind == MusicalSpi::Retune) {
    const double pitch = double(e.value) / MusicalSpi::kPitchScale;
    // Held notes and release tails alike (Dynamic JI); a released owner keeps
    // its id until the slot is reused. A nonzero pressure glides.
    if (found < 0 || e.value < -MusicalSpi::kLogHzLimitQ24 || e.value > MusicalSpi::kLogHzLimitQ24 || !supportedPitch(pitch, stats.bendSemitones)) {
      ++stats.rejected; return;
    }
    PhysicalModel::retune(found,float(owners[found].pitch),float(pitch),e.pressure);
    wireNote(found, pitch, NAN); owners[found].pitch = pitch;if(owners[found].held&&stringBass(pitch,stats.bendSemitones))keepBass(found);if(monoConfig.mode())monoLastPitch=pitch; ++stats.retunes; return;
  }
  if (e.kind != MusicalSpi::On || found >= 0) return;
  for(const auto& p:stealPending)if(p.matches(e.id,e.generation)){++stats.rejected;return;}
  const double pitch = double(e.value) / MusicalSpi::kPitchScale;
  if (e.value < -MusicalSpi::kLogHzLimitQ24 || e.value > MusicalSpi::kLogHzLimitQ24 || !supportedPitch(pitch, stats.bendSemitones)) { ++stats.rejected; return; }
  settleExciter(true);
  const int bass=stringBass(pitch,stats.bendSemitones)?bassSlot():-1;
  if(!monoConfig.mode()&&held()>=heldLimit&&bass<0)return;
  int slot = monoConfig.mode()?0:bass;
  const bool chosen=slot<0;
  // Preserve alternating worker admission, then prefer a released tail over
  // pedal-held sound. Main still owns admission of physical held-note groups.
  // A slot whose note waits for a fade counts as that note.
  if(slot<0){
    slot=SynthVoices::choose(slots,[&](unsigned order){
      const unsigned logical=(nextSlot+order)%slots,i=logical%2*((slots+1)/2)+logical/2;
      const auto& o=owners[i];const auto* p=waitingFor(i);
      if(p&&p->waiting)return SynthVoices::Candidate{p->released?SynthVoices::Releasing:SynthVoices::Held,p->age};
      return SynthVoices::Candidate{!o.id?SynthVoices::Free:o.held?SynthVoices::Held:sustained[i]?SynthVoices::Sustained:SynthVoices::Releasing,o.released};
    },SynthVoices::Free,SynthVoices::Sustained);
    if(slot>=0){const unsigned logical=(nextSlot+unsigned(slot))%slots;slot=int(logical%2*((slots+1)/2)+logical/2);nextSlot=(logical+1)%slots;}
  }
  if (slot < 0) return;
  if(!monoConfig.mode())polyGlide.arrive(blocks,float(PhysicalEngine::kBlockFrames)/PhysicalEngine::kSampleRate,monoConfig,[&](unsigned i){const auto& o=owners[i];return MonoSynth::PolyGlide<PhysicalEngine::kVoiceSlots>::Note{i<slots&&o.id!=0,o.held,o.started,float(o.pitch)+PhysicalModel::glideOffset(i)};});
  // Poly Physical steals fade the sounding string out first (VoiceSteal).
  auto* pending=waitingFor(unsigned(slot));
  constexpr float kInaudible=1e-4f;
  if(pending&&chosen&&(pending->waiting||(PhysicalModel::audible(slot)&&PhysicalModel::voiceLevel(slot)>=kInaudible))){
    ++stats.steals;
    if(!pending->waiting){owners[slot].held=false;sustained[slot]=0;PhysicalModel::stealFade(slot,VoiceSteal::fadeFrames(PhysicalModel::attackSeconds()));}
    else ++stats.rejected;  // The note that was waiting gives way.
    pending->begin(e,++age);
    return;
  }
  if(pending&&pending->waiting){pending->clear();++stats.rejected;}
  if(owners[slot].id&&PhysicalModel::audible(slot))++stats.steals;
  startNote(unsigned(slot),e,pitch);
}
HB_PHYSICAL_HOT void startNote(unsigned slot,const MusicalSpi::Event& e,double pitch){
   {
    if(monoConfig.mode()){
      const bool overlap=owners[slot].held;
      if(monoPrevious&&(overlap||monoConfig.always()))PhysicalModel::glide(slot,monoLastPitch+PhysicalModel::glideOffset(slot),pitch,monoConfig,true);
      monoLastPitch=pitch;monoPrevious=true;
    }else if(float from;polyGlide.start(slot,float(pitch),monoConfig,from)){
      // One string at a time has the memory for the lowest notes; another
      // slides up from the lowest pitch it can hold.
      if(!stringBass(pitch,stats.bendSemitones))from=std::max(from,float(MusicalSpi::kPhysicalBassLogHz)-PhysicalModulation::workspace().coarse-stats.bendSemitones/12);
      PhysicalModel::glide(slot,from,float(pitch),monoConfig,true);
    }
    PhysicalModel::reuseVoice(slot);
  }
  sustained[slot]=0;
  owners[slot] = {e.id, e.generation, 0, true, pitch,++age};
  if(stringBass(pitch,stats.bendSemitones))keepBass(slot,true);
  stats.heldPeak=std::max<uint32_t>(stats.heldPeak,held());
  wireNote(slot, pitch, float(e.velocity) / 127);
}
// A Physical note waiting for a stolen slot starts once the old string has
// faded. Note intake, like event dispatch, so it stays out of line.
#if defined(ARDUINO_ARCH_RP2040)
HB_PHYSICAL_HOT __attribute__((noinline))
#endif
void serviceSteals(){
  for(unsigned i=0;i<std::min(slots,PhysicalModel::kObjects);++i){
    auto& p=stealPending[i];if(!p.waiting)continue;
    if(PhysicalModel::audible(i)&&!PhysicalModel::stealFinished(i))continue;
    const auto on=p.on;const bool released=p.released;const auto off=p.releaseEvent();p.clear();
    const double pitch=double(on.value)/MusicalSpi::kPitchScale;
    if(!supportedPitch(pitch,stats.bendSemitones)){++stats.rejected;continue;}
    settleExciter(true);startNote(i,on,pitch);
    if(released)PhysicalEngine::event(off);
  }
}

#ifdef HEXBOARD_HOST_TEST
const int32_t* outputForTest(float* samples){uint32_t bodyUs,rackUs;physicalOutput(samples,bodyUs,rackUs);return output->wide;}
#endif
const int32_t* render() { ++blocks;return initialized ? block() : nullptr; }
}
