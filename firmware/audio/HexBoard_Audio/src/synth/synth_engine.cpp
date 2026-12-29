#include "synth_engine.h"
#include "engine_memory.h"
#include "physical_engine.h"
#include "wavetable_engine.h"
#include "sampler_engine.h"
#include "modulators.h"
#include "rack.h"
#include "render_job.h"
#include "synth_memory.h"
#ifndef HEXBOARD_HOST_TEST
#include "../app/wavetable_bench.h"
#include "exciter_store.h"
#endif

namespace {
bool initialized = false;
SynthEngine::Sound selected = SynthEngine::Sound::None;
SynthEngine::Telemetry last;  // The engine that last stopped, for the bench.
// Wavetable plays through the shared rack; the rack reads its LFOs and matrix.
void wavetableLfo(Modulators::Config& config){config.resolve(WavetableEngine::patch().mod[0]);}
void wavetableLfo2(Modulators::Config& config){config.resolve(WavetableEngine::patch().mod[1]);}
// Rack diagnostics live with the rack; engine telemetry reports them.
void mergeRack(SynthEngine::Telemetry& result){
  if(!SynthRack::ready())return;
  const auto t=SynthRack::telemetry();result.fxBlocks=t.fxBlocks;result.fxInputPeak=t.fxInputPeak;for(unsigned i=0;i<SynthFx::kEffects;++i)result.fxPeaks[i]=t.fxPeaks[i];
  result.rejected+=t.rejected;result.fxOrder=MusicalSpi::fxOrder(SynthRack::active());
}
}

namespace SynthEngine {
static_assert(WavetableEngine::kBlockFrames==SynthRack::kBlock&&PhysicalEngine::kBlockFrames==SynthRack::kBlock,"The rack processes whole blocks");
void worker() {
#ifndef HEXBOARD_HOST_TEST
  if(WavetableBench::worker())return; // Diagnostic kernel bench owns core 1.
#endif
  SynthRender::job.worker();
}
bool ready() { return initialized; }
Sound sound() { return selected; }
const char* name() {
  switch (selected) {
    case Sound::Sampler:return "sampler";
    case Sound::Wavetable:return "wavetable";
    case Sound::Physical: return "physical";
    default: return "none";
  }
}
uint32_t allocationCount() { return SynthMemory::allocations(); }
Preparation preparation() { return PhysicalEngine::preparation(); }
Telemetry telemetry() {
  if(!initialized)return last;
  Telemetry result;
  if(selected==Sound::Wavetable){const auto t=WavetableEngine::telemetry();result.heldLimit=WavetableEngine::heldLimit();result.voiceSlots=WavetableEngine::kVoices;result.heldPeak=t.heldPeak;result.activePeak=t.activePeak;result.rejected+=t.rejected;result.stagePeakUs=t.renderMaxUs;result.mixAtPeakUs=t.mixMaxUs;result.limitedBlocks=t.limitedBlocks;result.limiterMinimumGain=t.limiterMinimumGain;mergeRack(result);return result;}
  if(selected==Sound::Sampler){const auto t=SamplerEngine::telemetry();result.heldLimit=t.heldLimit;result.voiceSlots=t.voiceSlots;result.heldPeak=t.heldPeak;result.activePeak=t.activePeak;result.rejected=t.rejected;result.sampleBlocks=t.notes;mergeRack(result);return result;}
  PhysicalEngine::telemetry(result);
  result.workspaceBytes=EngineMemory::capacity();
  result.overlayCodeBytes=EngineMemory::codeBytes();
  result.workspaceUsedBytes=EngineMemory::usedBytes();
  mergeRack(result);
  return result;
}
void stop() {
  if(initialized)last=telemetry(); // Preserve completed-run diagnostics before reuse.
  if(selected==Sound::Sampler){SynthRack::end();SamplerEngine::stop();}  // The rack lets go of the room before its engine frees it.
  else if(selected==Sound::Wavetable){WavetableEngine::stop();SynthRack::end();}
  else PhysicalEngine::stop();
  initialized=false;
  EngineMemory::end();
}
void memoryForNextPrepare(unsigned taps){PhysicalEngine::memoryForNextBegin(taps);}
void effectsForNextPrepare(unsigned mask){PhysicalEngine::effectsForNextBegin(mask);}
bool prepare(Sound sound, void (*refill)()) {
  if (sound != Sound::Physical && sound != Sound::Sampler && sound != Sound::Wavetable) return false;
  stop();
  selected = sound;last = {};
  // Only the selected engine's code is copied in.
  EngineMemory::begin(sound == Sound::Physical ? EngineMemory::Code::Physical
                     : sound == Sound::Wavetable ? EngineMemory::Code::Wavetable : EngineMemory::Code::Sampler);
  if(sound==Sound::Sampler){
    initialized=SamplerEngine::begin();
    // Sampler plays through the rack too. Its page cache takes the external RAM
    // the Delay's lines would, and it has no LFOs of its own for the rack to read.
    if(initialized){if(!SynthRack::begin({},nullptr,false,SamplerEngine::room()))initialized=false;else SynthRack::start();}
    if(!initialized){SynthRack::end();SamplerEngine::stop();}
  }else if(sound==Sound::Wavetable){
#ifndef HEXBOARD_HOST_TEST
    WavetableEngine::attackLoader(ExciterStore::readSelected);ExciterStore::reader(WavetableEngine::readAttack);
#endif
    initialized=WavetableEngine::begin(refill);
    // The rack owns its state and delay lines. No allocations while rendering.
    if(initialized&&!SynthRack::begin({wavetableLfo,nullptr,WavetableEngine::rackScale,WavetableEngine::rackLfo,wavetableLfo2})){WavetableEngine::stop();initialized=false;}
    if(initialized)SynthRack::start();
  }else initialized=PhysicalEngine::begin(refill);
  if(!initialized)EngineMemory::end();
  return initialized;
}
unsigned heldVoices() {
  if(selected==Sound::Sampler)return SamplerEngine::held();
  if(selected==Sound::Wavetable)return WavetableEngine::held();
  return PhysicalEngine::held();
}
void panic() {
  if(selected==Sound::Sampler){SamplerEngine::panic();SynthRack::panic();}
  else if(selected==Sound::Wavetable){WavetableEngine::panic();SynthRack::panic();}
  else PhysicalEngine::panic();
}
void resetForPreset(){
 panic();if(!initialized)return;
 if(selected==Sound::Sampler){SynthRack::reset();MusicalSpi::Event e;e.kind=MusicalSpi::Bend;SamplerEngine::event(e);return;}
 if(selected==Sound::Wavetable){
  // The new patch starts from an empty rack; its own follows it.
  SynthRack::reset();MusicalSpi::Event e;e.kind=MusicalSpi::Bend;WavetableEngine::event(e);return;
 }
 PhysicalEngine::resetForPreset();
}
void event(const MusicalSpi::Event& e) {
  if(e.kind==MusicalSpi::LfoTempo){Modulators::setTempoRate(e.value*.001f);if(e.pressure)SynthRack::tempo(e.pressure);return;}
  if(e.kind==MusicalSpi::OutputGain)return;  // Retired: the speaker drive follows the volume on this board.
  if(selected==Sound::Sampler){if(initialized&&SynthRack::event(e))return;SamplerEngine::event(e);return;}
  if(selected==Sound::Wavetable){
    if(!initialized||SynthRack::event(e))return;
    WavetableEngine::event(e);return;
  }
  PhysicalEngine::event(e);
}
const int32_t* render() {
  // An empty rack is skipped whole: a sound with no rack effects plays as it did before the rack came.
  if(selected==Sound::Sampler){const unsigned use=SynthRack::samplerUse();return use?SamplerEngine::render(static_cast<SamplerEngine::Rack>(SynthRack::process),SynthRack::samplerInputGain(),SynthRack::outputGain(),use==2):SamplerEngine::render();}
  if(selected==Sound::Wavetable)return WavetableEngine::render(static_cast<WavetableEngine::Rack>(SynthRack::process),SynthRack::outputGain());
  return PhysicalEngine::render();
}
}
