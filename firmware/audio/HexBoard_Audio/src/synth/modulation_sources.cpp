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
 auto& w=modulation;
 for(unsigned i=0;i<MusicalSpi::kPhysicalParameters;++i)if(w.idle>>i&1)connections.used[i]=0;
 for(unsigned i=0;i<PhysicalModulation::kRows;++i)w.dependencies[i]=connections.used[i];
 unsigned inputs=0;
 for(unsigned k=0;k<PhysicalMatrix::kModifiers;++k){
   const auto& link=w.links[k];
   if(!link.mod.depth)continue;
   const unsigned cell=PhysicalMatrix::voiceCell(link.cell),row=cell/PhysicalModulation::kColumns;
   const unsigned bit=1u<<link.source;
   if(!PhysicalMatrix::rackCell(link.cell)){
     if(connections.used[row]&(1u<<(cell%PhysicalModulation::kColumns)))w.dependencies[row]|=bit;
   }else if(w.inputMask&(1u<<k))inputs|=bit;
 }
 active=0;modulation.parameterSources=0;
 for(unsigned i=0;i<PhysicalModulation::kRows;++i){
  if(i>=PhysicalModulation::kBodyRow&&i<PhysicalModulation::kContourRow)continue;
  if(i==PhysicalModulation::kPitchRow||i==PhysicalModulation::kCoarseRow)continue;
  const unsigned used=w.dependencies[i];modulation.parameterSources|=used;
  if(!(used&PhysicalModulation::kGenerated))continue;
  active|=PhysicalModulation::destinationBit(i);
 }
 // Rebuild dependencies only when publishing connections. Tuning changes
 // the pickup geometry, and the bow mode selects the drive compensation.
 using namespace MusicalSpi;
 const auto& u=w.dependencies;
 auto& t=modulation.targets;
 t.tuning=u[Loss]|u[Decay]|u[ReleaseTime]|u[Stiffness]|u[PhysicalModulation::kContourRow]|
           u[PhysicalModulation::kDetailRow+3];  // Felt takes part of the string's length.
 t.pickups=t.tuning|u[PickupPosition]|u[RightPickupPosition]|u[StereoWidth];
 t.bow=u[ExcitationMode]|u[BowForce]|u[BowSpeed];
 t.drive=u[Drive]|u[DriveCharacter]|u[ExcitationMode];
 t.contact=u[ContactMode]|u[ContactStart]|u[ContactStrength]|u[Clearance]|u[Gravity]|
           u[ContactMass]|u[ContactDamping]|u[Hardness]|u[StrikerResonance]|u[MarbleRate]|
           u[MarbleCenter]|u[MarbleSpread]|u[MarbleHardness]|u[MarbleResonance]|u[TimingRandomness];
 w.pitchSources=w.dependencies[PhysicalModulation::kPitchRow]|w.dependencies[PhysicalModulation::kCoarseRow];
 modulation.sources=inputs|modulation.parameterSources|w.pitchSources;
}
// The settings block holds the depths of Mod Spring, the second envelope and
// LFO, and everything that moves Pitch: put them beside the rest.
void resolve(){
  using namespace PhysicalPitch;
  controls.resolve(settings);auto& w=modulation;w.secondControls.resolve(settings+kSecondMod);
  for(unsigned row=0;row<kDetailCount;++row){
    const unsigned start=detailStart(row);
    for(unsigned s=0;s<kSourceCount;++s){
      const unsigned range=settings[start+kSourceCount+s/8]>>(2*(s%8))&3;
      connections.set(PhysicalModulation::kDetailRow+row,s,
          row<3&&!settings[kPartner]?0:connectionWord(settings[start+s],range));
    }
  }
  static_assert(kKeyRows==PhysicalModulation::kExtensionRow);
  for(unsigned row=0;row<ExtensionCount;++row){
    const unsigned start=extension(row)+1;
    for(unsigned src=0;src<kExtSources;++src){
      const unsigned range=settings[start+kExtSources+src/8]>>(2*(src%8))&3;
      connections.set(PhysicalModulation::kExtensionRow+row,src,
          !extensionActive(settings,row)?0:connectionWord(settings[start+src],range));
    }
  }
  for(unsigned row=0;row<kKeyRows;++row){
    const bool partner=row>=PhysicalModulation::kDetailRow&&row<PhysicalModulation::kDetailRow+3;
    connections.set(row,Modulation::kPhysicalKey,partner&&!settings[kPartner]?0:
        connectionWord(settings[kKeyRoutes+row],keyRange(settings,row)));
  }
  w.pitch=signedWord(settings[kPitch]);
  w.coarse=(int(settings[kCoarse])-int(kSemitones))/12.f;
  w.staticPitch=w.coarse+w.pitch*(kCents/1200);
  for(unsigned s=0;s<kSourceCount;++s)connections.set(PhysicalModulation::kCoarseRow,s,connectionWord(settings[kCoarseRoutes+s],coarseRange(settings,s)));
  for(unsigned s=0;s<kSourceCount;++s)connections.set(PhysicalModulation::kPitchRow,s,connectionWord(settings[pitchRouteWord(s)],storedRange(settings,pitchRangeIndex(s))));
  for(unsigned id=0;id<kParameters;++id){
    connections.set(id,kSpringSource,connectionWord(settings[kSpringRoutes+id]));
    for(unsigned s=0;s<2;++s)connections.set(id,kSecondSource+s,connectionWord(settings[secondRouteWord(id,s)],storedRange(settings,secondRangeIndex(id,s))));
  }
  updateMasks();
}
}
namespace PhysicalModulation {
static void compileMatrix(Workspace& w){
  using PhysicalMatrix::kAssignments;using PhysicalMatrix::kModifiers;
  memset(w.shape,0,sizeof(w.shape));memset(w.head,0,sizeof(w.head));memset(w.shaped,0,sizeof(w.shaped));
  w.rackMask=w.inputMask=w.lfoMask=0;
  if(!w.incoming.valid())w.incoming={};
  for(unsigned i=0;i<4;++i)WavetableSynth::prepareCurve(w.curves[i],w.incoming.curve(i));
  for(unsigned i=0;i<kAssignments;++i)if(unsigned assignment=w.incoming.words[i]){
    unsigned cell=PhysicalMatrix::voiceCell(assignment&1023);
    w.shape[cell]=assignment>>10;
    w.shaped[cell/kColumns]|=1u<<(cell%kColumns);
  }
  for(unsigned i=kModifiers;i--;){
    const auto* m=w.incoming.modifier(i);auto& link=w.links[i];link={};
    if(!m[0]||!m[2])continue;
    const unsigned cell=m[0]-1,source=Modulation::fromPhysical(m[1]&15);
    link.cell=cell;link.source=m[1]&15;link.mod=WavetableSynth::Modifier(0,source,m[1]>>4,int16_t(m[2]));
    if(!PhysicalMatrix::rackCell(cell)){
      const unsigned voice=PhysicalMatrix::voiceCell(cell);
      link.next=w.head[voice];w.head[voice]=i+1;
      w.shaped[voice/kColumns]|=1u<<(voice%kColumns);
    }else if(PhysicalMatrix::rackIndex(cell)/SynthFx::kSources==WavetableSynth::kRackInputTarget)w.inputMask|=1u<<i;
    else{w.rackMask|=1u<<i;w.lfoMask|=source==Modulation::Lfo1?1:source==Modulation::Lfo2?2:0;}
  }
}
HB_PHYSICAL_HOT __attribute__((flatten)) __attribute__((noinline)) float curve(unsigned n,float x){
  return WavetableSynth::curveAt(modulation.curves[n-1],x);
}
inline __attribute__((always_inline)) float factor(const Workspace::Link& link,const Modulation::Sources& in){
  return WavetableSynth::modifierScale(link.mod,in.value[link.mod.source],curve);
}
HB_PHYSICAL_HOT __attribute__((flatten)) float shapedSum(unsigned row,unsigned bits,const Modulation::Sources& in){
  float total=0;
  for(;bits;bits&=bits-1){
    unsigned column=__builtin_ctz(bits),cell=row*kColumns+column;
    int32_t word=connections.words[row][column];
    float depth=Modulation::wordDepth(word)*(1.f/Modulation::kDepthLimit);
    for(unsigned k=modulation.head[cell];k;k=modulation.links[k-1].next)
      depth*=factor(modulation.links[k-1],in);
    float value=Modulation::read(in,Modulation::fromPhysical(column),Modulation::wordRange(word),modulation.shape[cell],curve);
    if(row==MusicalSpi::OutputLevel&&(kLevelGates>>column&1)&&Modulation::wordRange(word)!=Modulation::Bipolar)value-=1;
    total+=value*depth;
  }
  return total;
}
HB_PHYSICAL_HOT unsigned rackLfo(){
  unsigned mask=0;
  for(unsigned row=kBodyRow;row<kContourRow;++row)mask|=modulation.dependencies[row];
  return modulation.lfoMask | ((mask>>6)&1) | ((mask>>10)&2);
}
HB_PHYSICAL_HOT __attribute__((flatten)) bool rackScale(float (&scale)[SynthFx::kTargets][SynthFx::kSources],const Modulation::Sources& in){
  if(!modulation.rackMask)return false;
  for(auto& row:scale)for(auto& v:row)v=1;
  for(unsigned mask=modulation.rackMask;mask;mask&=mask-1){
    const auto& link=modulation.links[__builtin_ctz(mask)];
    unsigned c=PhysicalMatrix::rackIndex(link.cell);
    scale[c/SynthFx::kSources][c%SynthFx::kSources]*=factor(link,in);
  }
  return true;
}
HB_PHYSICAL_HOT __attribute__((flatten)) float inputGain(const Modulation::Sources& in){
  float scale[SynthFx::kSources];for(auto& v:scale)v=1;
  for(unsigned mask=modulation.inputMask;mask;mask&=mask-1){
    const auto& link=modulation.links[__builtin_ctz(mask)];
    scale[PhysicalMatrix::rackIndex(link.cell)%SynthFx::kSources]*=factor(link,in);
  }
  return RackInputGain::controls.gain(in,scale);
}
void panic(){staging=false;for(auto& voice:voices)voice={};for(auto& voice:modulation.secondVoices)voice={};}
void reset(){EngineMemory::construct<Workspace, EngineMemory::kModulationOffset, EngineMemory::kModulationBytes>();for(unsigned i=0;i<MusicalSpi::kModSettings;++i)settings[i]=MusicalSpi::defaultModSetting(i);for(auto& voice:voices)voice={};phase=0;globalSteps.seed(0x6a09e667);staging=false;resolve();}
HB_PHYSICAL_HOT void beginBlock(float dt){if(any()||RackInputGain::controls.reads(SynthFx::kLfoSource))Modulators::advanceClock(controls,dt,phase,globalSteps);if(modulation.secondActive()||RackInputGain::controls.reads(SynthFx::kLfo2Source))modulation.secondClock.advance(modulation.secondControls,dt); }

HB_PHYSICAL_HOT void start(unsigned voice,uint32_t seed){if(voice<kVoices){voices[voice].start(controls,seed);modulation.secondVoices[voice].start(modulation.secondControls,seed^0xc2b2ae35u);}}
void off(unsigned voice){if(voice<kVoices){voices[voice].off();modulation.secondVoices[voice].off();}}
HB_PHYSICAL_HOT void advance(unsigned voice,float dt,bool held){if(voice>=kVoices)return;
 if(any()||RackInputGain::controls.reads(SynthFx::kLfoSource))voices[voice].advance(controls,dt,phase,held,&globalSteps);
 if(modulation.secondActive()||RackInputGain::controls.reads(SynthFx::kLfo2Source)){const auto& clock=modulation.secondClock;modulation.secondVoices[voice].advance(modulation.secondControls,dt,clock.phase,held,&clock.steps);}}
void setting(unsigned id,uint16_t value){if(!MusicalSpi::validModSetting(id,value))return;(staging?stagedSettings:settings)[id]=value;if(!staging&&(id<PhysicalPitch::kContour||id>=PhysicalPitch::kContourRoutes))resolve();}
void connect(unsigned destination,unsigned source,int32_t word){if(destination>=MusicalSpi::kPhysicalParameters||source>=PhysicalPitch::kSpringSource)return;if(staging)modulation.staged[destination][source]=word;else{connections.set(destination,source,word);updateMasks();}}
bool rest(uint64_t idle){
  if(idle==modulation.idle)return false;
  const uint64_t back=modulation.idle&~idle;modulation.idle=idle;
  for(unsigned i=0;i<MusicalSpi::kPhysicalParameters;++i)if(back>>i&1)for(unsigned j=0;j<kColumns;++j)connections.set(i,j,connections.words[i][j]);
  updateMasks();return true;
}
void begin(){modulation.dirty=false;memcpy(stagedSettings,settings,sizeof(settings));for(unsigned i=0;i<MusicalSpi::kPhysicalParameters;++i)
 memcpy(modulation.staged[i],connections.words[i],sizeof(modulation.staged[i]));
 staging=true;}
void commit(){if(staging){memcpy(settings,stagedSettings,sizeof(settings));for(unsigned i=0;i<MusicalSpi::kPhysicalParameters;++i)
 for(unsigned j=0;j<PhysicalPitch::kSpringSource;++j)connections.set(i,j,modulation.staged[i][j]);
 if(modulation.dirty)compileMatrix(modulation);resolve();}staging=false;}
}
