#include "hot_path.h"
#include "rack_input_gain.h"
#include "modulation_sources.h"
#include <cstring>
namespace {
auto& modulation=PhysicalModulation::workspace();
auto& voices=modulation.voices;
auto& controls=modulation.controls;
auto& connections=modulation.connections;
auto& active=modulation.activeDestinations;
auto& settings=modulation.settings;
auto& stagedSettings=modulation.stagedSettings;
auto& phase=modulation.phase;
auto& globalSteps=modulation.globalSteps;
auto& staging=modulation.staging;
void updateMasks(){
 active=0;modulation.directActive=false;modulation.parameterSources=0;
 for(unsigned i=0;i<MusicalSpi::kPhysicalParameters;++i){
  const unsigned used=connections.used[i];modulation.parameterSources|=used;
  if(!(used&PhysicalModulation::kGenerated))continue;
  if(i==MusicalSpi::SampleDirect)modulation.directActive=true;
  else active|=1u<<i;
 }
 modulation.sources=modulation.parameterSources|connections.used[PhysicalModulation::kPitchRow];
}
// The settings block holds the depths of Mod Spring, the second envelope and
// LFO, and everything that moves Pitch: put them beside the rest.
void resolve(){
  using namespace PhysicalPitch;
  controls.resolve(settings);auto& w=modulation;w.secondControls.resolve(settings+kSecondMod);
  w.pitch=signedWord(settings[kPitch]);
  for(unsigned s=0;s<kSourceCount;++s)connections.set(PhysicalModulation::kPitchRow,s,connectionWord(settings[pitchRouteWord(s)],storedRange(settings,pitchRangeIndex(s))));
  for(unsigned id=0;id<kParameters;++id){
    connections.set(id,kSpringSource,connectionWord(settings[kSpringRoutes+id]));
    for(unsigned s=0;s<2;++s)connections.set(id,kSecondSource+s,connectionWord(settings[secondRouteWord(id,s)],storedRange(settings,secondRangeIndex(id,s))));
  }
  updateMasks();
}
}
namespace PhysicalModulation {
void panic(){staging=false;for(auto& voice:voices)voice={};for(auto& voice:modulation.secondVoices)voice={};}
void reset(){EngineMemory::construct<Workspace, EngineMemory::kModulationOffset, EngineMemory::kModulationBytes>();for(unsigned i=0;i<MusicalSpi::kModSettings;++i)settings[i]=MusicalSpi::defaultModSetting(i);for(auto& voice:voices)voice={};phase=0;globalSteps.seed(0x6a09e667);staging=false;resolve();}
HB_PHYSICAL_HOT void beginBlock(float dt){if(any()||RackInputGain::controls.reads(SynthFx::kLfoSource))Modulators::advanceClock(controls,dt,phase,globalSteps);if(modulation.secondActive()||RackInputGain::controls.reads(SynthFx::kLfo2Source))modulation.secondClock.advance(modulation.secondControls,dt); }

void start(unsigned voice,uint32_t seed){if(voice<kVoices){voices[voice].start(controls,seed);modulation.secondVoices[voice].start(modulation.secondControls,seed^0xc2b2ae35u);}}
void off(unsigned voice){if(voice<kVoices){voices[voice].off();modulation.secondVoices[voice].off();}}
HB_PHYSICAL_HOT void advance(unsigned voice,float dt,bool held){if(voice>=kVoices)return;
 if(any()||RackInputGain::controls.reads(SynthFx::kLfoSource))voices[voice].advance(controls,dt,phase,held,&globalSteps);
 if(modulation.secondActive()||RackInputGain::controls.reads(SynthFx::kLfo2Source)){const auto& clock=modulation.secondClock;modulation.secondVoices[voice].advance(modulation.secondControls,dt,clock.phase,held,&clock.steps);}}
void setting(unsigned id,uint16_t value){if(!MusicalSpi::validModSetting(id,value))return;(staging?stagedSettings:settings)[id]=value;if(!staging)resolve();}
void connect(unsigned destination,unsigned source,int32_t word){if(destination>=MusicalSpi::kPhysicalParameters||source>=PhysicalPitch::kSpringSource)return;(staging?modulation.staged:connections).set(destination,source,word);if(!staging)updateMasks();}
void begin(){memcpy(stagedSettings,settings,sizeof(settings));modulation.staged=connections;staging=true;}
void commit(){if(staging){memcpy(settings,stagedSettings,sizeof(settings));connections=modulation.staged;resolve();}staging=false;}
}
