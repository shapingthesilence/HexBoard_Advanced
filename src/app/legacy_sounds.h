#pragma once
#include <cmath>
#include <initializer_list>
#include <memory>
#include <new>
#include "sound_file.h"
#include "../update/protocol.h"

// TEMPORARY. Reads sounds saved before the sectioned format (sound_file.h):
// Wavetable schemas 9 to 19, Physical Strings from before and after Mod Spring,
// and five FX racks. They were raw copies of the structures of their day, told
// apart by size. Once every board in use has had its sounds updated (Sync's
// Update HexBoard sounds), delete this file, its two callers (readMetadata in
// preset_job.h and loadSnapshot in synth_output.cpp), and preset job action 9.
namespace LegacySounds {
constexpr uint32_t kVersion=7;  // The header version these files carry.
// The structures below are frozen as files hold them. These still match the
// live ones; when one no longer does, copy the old one here.
// The rack as these files hold it (schema 22): eight slots, fourteen value
// rows, twenty targets and seven sources. The delay's rows came later; a sound
// read from here gets their defaults.
struct FxRackV22 {
  uint8_t order[8];
  uint16_t values[14][MusicalSpi::kFxParameters];
  int32_t routes[20][7];
  uint16_t steps[MusicalSpi::kVolumeSteps];
};
// A rack of that day with nothing set: today's defaults for the rows it had.
constexpr FxRackV22 emptyRackV22(){
  FxRackV22 old{};const MusicalSpi::FxRack now{};
  for(unsigned i=0;i<14;++i)for(unsigned j=0;j<MusicalSpi::kFxParameters;++j)old.values[i][j]=now.values[i][j];
  for(unsigned i=0;i<MusicalSpi::kVolumeSteps;++i)old.steps[i]=now.steps[i];
  return old;
}
inline constexpr FxRackV22 kEmptyRackV22=emptyRackV22();
// Built in place: main core 0's stack has no room for a rack-sized temporary.
inline void currentRack(MusicalSpi::FxRack& f,const FxRackV22& old){
  new(&f) MusicalSpi::FxRack{};
  for(unsigned i=0;i<8;++i)f.order[i]=old.order[i];
  for(unsigned i=0;i<14;++i)for(unsigned j=0;j<MusicalSpi::kFxParameters;++j)f.values[i][j]=old.values[i][j];
  for(unsigned t=0;t<20;++t)for(unsigned source=0;source<7;++source)f.routes[t][source]=old.routes[t][source];
  for(unsigned i=0;i<MusicalSpi::kVolumeSteps;++i)f.steps[i]=old.steps[i];
}
static_assert(sizeof(WavetableSynth::Patch)==940&&WavetableSynth::kParameters==158&&WavetableSynth::kRoutes==64&&WavetableSynth::kModifiers==16&&WavetableSynth::kMatrixCurves==4&&WavetableSynth::kModSettings==18,"Stored Wavetable patch");
static_assert(sizeof(FxRackV22)==712&&SynthFx::kSources==7&&MusicalSpi::kPhysicalParameters==33&&PhysicalPitch::kCoarse==158&&Arpeggio::kWords==56,"Stored rack and Physical Strings settings");
static_assert(sizeof(SynthOutput::SampleState)==24&&sizeof(MonoSynth::Config)==4,"Stored sample and mono settings");
// ThresholdStrike::Config as these files hold it, with the three-point pressure
// curve it carried then. A sound recalls only its velocity engine now.
struct VelocityV7 {
  VelocityEngineConfig engine;
  uint16_t low_travel16,high_travel16,release_travel16;
  uint32_t hard_speed_um_s,soft_speed_um_s;
  uint8_t curve;ThresholdStrike::CurveMode curve_mode;HallPressureMode pressure_mode;
  uint16_t pressure_start_travel16,pressure_curve16[3],pressure_full_end16,pressure_damper_end16;
  uint8_t min_velocity,max_velocity;
  ThresholdStrike::Config current()const{
    ThresholdStrike::Config c;c.engine=engine;
    c.low_travel16=low_travel16;c.high_travel16=high_travel16;c.release_travel16=release_travel16;
    c.hard_speed_um_s=hard_speed_um_s;c.soft_speed_um_s=soft_speed_um_s;c.curve=curve;c.curve_mode=curve_mode;c.pressure_mode=pressure_mode;
    c.pressure_start_travel16=pressure_start_travel16;c.pressure_full_end16=pressure_full_end16;c.pressure_damper_end16=pressure_damper_end16;
    c.min_velocity=min_velocity;c.max_velocity=max_velocity;return c;
  }
};
static_assert(sizeof(VelocityV7)==64,"Stored velocity settings");
// The block that held a Juno or DX7 patch: only its engine id was still used.
struct EngineRoute {uint16_t destination;int32_t depth;};
template<unsigned Routes> struct EngineBlock {uint16_t parameters[148],settings[16];EngineRoute routes[Routes];uint8_t engine;};
// The rack as stored before schema 19: six slots and seven value rows, with
// decay on a linear 0.2 to 8 s knob and the room following it below a second.
struct FxRackV18 {
  uint8_t order[6];
  uint16_t values[7][MusicalSpi::kFxParameters];
  int32_t routes[16][5];
  uint16_t steps[MusicalSpi::kVolumeSteps];
};
// Schema 19: seven slots, nine value rows and sixteen targets, with filter
// resonance linear from Q 0.5.
struct FxRackV19 {
  uint8_t order[7];
  uint16_t values[9][MusicalSpi::kFxParameters];
  int32_t routes[16][5];
  uint16_t steps[MusicalSpi::kVolumeSteps];
};
// Schema 21: six sources, before LFO 2.
struct FxRackV21 {
  uint8_t order[8];
  uint16_t values[14][MusicalSpi::kFxParameters];
  int32_t routes[20][6];
  uint16_t steps[MusicalSpi::kVolumeSteps];
};
// Schema 20: twelve value rows and five sources, with first-order EQ shelves.
struct FxRackV20 {
  uint8_t order[8];
  uint16_t values[12][MusicalSpi::kFxParameters];
  int32_t routes[20][5];
  uint16_t steps[MusicalSpi::kVolumeSteps];
};
// Each upgrade rebuilds the rack in place: stored sounds are upgraded on main
// core 0, whose stack has no room for a rack-sized temporary.
inline void upgradeFx(FxRackV22& f,const FxRackV21& old) {
  f=kEmptyRackV22;
  for(unsigned i=0;i<8;++i)f.order[i]=old.order[i];
  for(unsigned i=0;i<14;++i)for(unsigned j=0;j<MusicalSpi::kFxParameters;++j)f.values[i][j]=old.values[i][j];
  // Sources keep their order; LFO 2 starts unrouted.
  for(unsigned t=0;t<20;++t)for(unsigned s=0;s<6;++s)f.routes[t][s]=old.routes[t][s];
  for(unsigned i=0;i<MusicalSpi::kVolumeSteps;++i)f.steps[i]=old.steps[i];
}
inline void upgradeFx(FxRackV22& f,const FxRackV20& old) {
  f=kEmptyRackV22;
  for(unsigned i=0;i<8;++i)f.order[i]=old.order[i];
  for(unsigned i=0;i<12;++i)for(unsigned j=0;j<MusicalSpi::kFxParameters;++j)f.values[i][j]=old.values[i][j];
  // Sources keep their order; Mod Spring starts unrouted.
  for(unsigned t=0;t<20;++t)for(unsigned s=0;s<5;++s)f.routes[t][s]=old.routes[t][s];
  for(unsigned i=0;i<MusicalSpi::kVolumeSteps;++i)f.steps[i]=old.steps[i];
}
inline void upgradeFx(FxRackV22& f,const FxRackV19& old) {
  f=kEmptyRackV22;
  for(unsigned i=0;i<7;++i)f.order[i]=old.order[i];
  for(unsigned i=0;i<9;++i)for(unsigned j=0;j<MusicalSpi::kFxParameters;++j)f.values[i][j]=old.values[i][j];
  // Targets keep their order; the new ones start unrouted.
  for(unsigned t=0;t<16;++t)for(unsigned s=0;s<5;++s)f.routes[t][s]=old.routes[t][s];
  for(unsigned i=0;i<MusicalSpi::kVolumeSteps;++i)f.steps[i]=old.steps[i];
  f.values[5][1]=uint16_t(std::lround(65535.f*SynthFx::filterResonanceFromLinear(old.values[5][1]/65535.f)));
  f.values[7][2]=uint16_t(std::lround(65535.f*SynthFx::eqBellFromMid(old.values[7][2]/65535.f)));
}
inline void upgradeFx(FxRackV22& f,const FxRackV18& old) {
  f=kEmptyRackV22;
  for(unsigned i=0;i<6;++i)f.order[i]=old.order[i];
  // Schema 18 had no EQ or shared row: rows from 7 keep today's defaults.
  for(unsigned i=0;i<7;++i)for(unsigned j=0;j<MusicalSpi::kFxParameters;++j)f.values[i][j]=old.values[i][j];
  for(unsigned t=0;t<16;++t)for(unsigned s=0;s<5;++s)f.routes[t][s]=old.routes[t][s];
  for(unsigned i=0;i<MusicalSpi::kVolumeSteps;++i)f.steps[i]=old.steps[i];
  const float seconds=.2f+7.8f*old.values[1][1]/65535.f;
  const float decay=std::log2(seconds/SynthFx::kRoomShortest)/SynthFx::kRoomDecayOctaves;
  f.values[1][1]=uint16_t(std::lround(65535.f*(decay<0?0:decay>1?1:decay)));
  f.values[SynthFx::kShared][SynthFx::kRoomSize]=uint16_t(std::lround(65535.f*(SynthFx::roomSize(seconds)-SynthFx::kRoomMinimumSize)/(1-SynthFx::kRoomMinimumSize)));
  f.values[5][1]=uint16_t(std::lround(65535.f*SynthFx::filterResonanceFromLinear(old.values[5][1]/65535.f)));
}
// Physical Strings sounds stored before Mod Spring kept a Pitch Spring in 24
// settings words: Source, Amount, Return, Bounce, eighteen route depths onto
// Amount and Return, Weight and Direction. Its bend becomes a Mod Spring
// route onto Pitch at the old Amount, and its response moves to the rack.
// The routes onto Amount and Return have no counterpart and are dropped.
constexpr unsigned kModSettingsV7=42;
template<size_t N,class Rack> inline void upgradeModSettings(const uint16_t* old,uint16_t (&next)[N],Rack& rack){
  for(unsigned i=0;i<N;++i)next[i]=i<Modulators::kSettings?old[i]:MusicalSpi::defaultModSetting(i);
  const uint16_t amount=old[19];
  if(amount==PhysicalPitch::kNeutral)return;
  next[PhysicalPitch::kRoutes+PhysicalPitch::kSpringSource]=amount;
  auto* spring=rack.values[SynthFx::kSpringRow];
  spring[SynthFx::kSpringInput]=old[18]>=32768?ModSpring::Rock:ModSpring::Pressure;
  spring[SynthFx::kSpringReturn]=old[20];spring[SynthFx::kSpringBounce]=old[21];spring[SynthFx::kSpringWeight]=old[40];
  // Direction named the side of the tuned pitch; the spring's own side is the
  // other one when the bend is downward.
  const unsigned side=(unsigned(old[41])*2+32767)/65535;const bool down=amount<PhysicalPitch::kNeutral;
  rack.values[SynthFx::kEqRow4][SynthFx::kSpringDirection]=side==0?ModSpring::Both:(side==1)!=down?ModSpring::Positive:ModSpring::Negative;
}

struct StartupRecord {
  uint16_t values[MusicalSpi::kPhysicalParameters];
  int32_t routes[MusicalSpi::kPhysicalParameters*3],tilt[MusicalSpi::kTiltRoutes];
  uint16_t settings[PhysicalPitch::kCoarse];
  int32_t modulation[MusicalSpi::kModRoutes];
  FxRackV22 effects;
  SynthOutput::SampleState sample;
  VelocityV7 velocity;
};
// The retired voice test's result.
struct StoredVoiceTest {uint32_t signature=0,peakUs=0;uint8_t voices=8,revision=4;bool qualified=false;};
struct EngineStartupRecord {
  EngineBlock<32> patch;
  StartupRecord physical;
  StoredVoiceTest budget;
};
struct ExtendedStartupRecord {
 EngineStartupRecord base;int32_t controllers[MusicalSpi::kPhysicalParameters*2]={};
};
struct MonoStartupRecord { ExtendedStartupRecord base;MonoSynth::Config mono;};
// Sounds stored with an earlier rack are shorter by that rack's growth
// (schema 18: six slots and seven value rows; 19: seven slots and nine rows;
// 20: twelve rows and five sources; 21: six sources, before LFO 2). Wavetable
// sounds hold nothing else that changed: the rack is rebuilt in place and what
// follows it moves up.
constexpr unsigned kRackGrowth=sizeof(FxRackV22)-sizeof(FxRackV18);
constexpr unsigned kRackGrowth19=sizeof(FxRackV22)-sizeof(FxRackV19);
constexpr unsigned kRackGrowth20=sizeof(FxRackV22)-sizeof(FxRackV20);
constexpr unsigned kRackGrowth21=sizeof(FxRackV22)-sizeof(FxRackV21);
static_assert(sizeof(FxRackV18)==416&&sizeof(FxRackV19)==432&&sizeof(FxRackV20)==536&&sizeof(FxRackV21)==632&&
              kRackGrowth%8==0&&kRackGrowth19%8==0&&kRackGrowth20%8==0&&kRackGrowth21%8==0,"Stored rack layouts keep the alignment of what follows");
// stored: bytes the record holds; growth: how much shorter its rack is than
// the current one.
struct OldRack {FxRackV18 old18;FxRackV19 old19;FxRackV20 old20;FxRackV21 old21;};
bool growRack(void* record,unsigned rackOffset,unsigned stored,unsigned growth){
 if(growth!=kRackGrowth&&growth!=kRackGrowth19&&growth!=kRackGrowth20&&growth!=kRackGrowth21)return false;
 // On the heap for the moment it takes: too large for core 0's stack.
 std::unique_ptr<OldRack> work(new(std::nothrow) OldRack);if(!work)return false;auto& [old18,old19,old20,old21]=*work;
 auto* bytes=static_cast<uint8_t*>(record);const unsigned old=sizeof(FxRackV22)-growth;
 if(growth==kRackGrowth)memcpy(&old18,bytes+rackOffset,sizeof(old18));
 else if(growth==kRackGrowth19)memcpy(&old19,bytes+rackOffset,sizeof(old19));
 else if(growth==kRackGrowth20)memcpy(&old20,bytes+rackOffset,sizeof(old20));
 else memcpy(&old21,bytes+rackOffset,sizeof(old21));
 memmove(bytes+rackOffset+sizeof(FxRackV22),bytes+rackOffset+old,stored-rackOffset-old);
 auto& rack=*reinterpret_cast<FxRackV22*>(bytes+rackOffset);
 if(growth==kRackGrowth)upgradeFx(rack,old18);
 else if(growth==kRackGrowth19)upgradeFx(rack,old19);
 else if(growth==kRackGrowth20)upgradeFx(rack,old20);
 else upgradeFx(rack,old21);
 return true;
}
// Physical Strings sounds stored before Mod Spring: seven engine-block
// sources, a Pitch Spring in 42 modulation settings, and one of the
// three earlier racks. These mirror the stored layout field for field.
template<class Rack> struct StartupRecordV7 {
  uint16_t values[MusicalSpi::kPhysicalParameters];
  int32_t routes[MusicalSpi::kPhysicalParameters*3],tilt[MusicalSpi::kTiltRoutes];
  uint16_t settings[kModSettingsV7];
  int32_t modulation[MusicalSpi::kModRoutes];
  Rack effects;
  SynthOutput::SampleState sample;
  VelocityV7 velocity;
};
template<class Rack> struct EngineRecordV7 {EngineBlock<28> patch;StartupRecordV7<Rack> physical;StoredVoiceTest budget;};
template<class Rack> struct ExtendedRecordV7 {EngineRecordV7<Rack> base;int32_t controllers[MusicalSpi::kPhysicalParameters*2];};
template<class Rack> struct MonoRecordV7 {ExtendedRecordV7<Rack> base;MonoSynth::Config mono;};
// Sounds stored before connections had ranges lack the settings' last words.
// Those stored before LFO 2 reached the rack have the six-source rack too, and
// those with one Physical LFO and envelope even fewer settings.
constexpr unsigned kRangeGrowth=2*PhysicalPitch::kRangeWords;
constexpr unsigned kSingleModGrowth=2*(PhysicalPitch::kCoarse-MusicalSpi::kSingleModSettings);
constexpr unsigned kSingleModSize=sizeof(MonoStartupRecord)-kSingleModGrowth-kRackGrowth21;
constexpr unsigned kMonoUnrangedSize=sizeof(MonoStartupRecord)-kRangeGrowth;
constexpr unsigned kMonoRack21Size=kMonoUnrangedSize-kRackGrowth21;
static_assert(alignof(MonoStartupRecord)==4&&kRangeGrowth%4==0&&kSingleModGrowth%4==0,"What follows the settings moves by exactly what they grew");
constexpr unsigned kMonoRackOffset=offsetof(MonoStartupRecord,base)+offsetof(ExtendedStartupRecord,base)+offsetof(EngineStartupRecord,physical)+offsetof(StartupRecord,effects);
constexpr unsigned kMonoGrowth18=sizeof(MonoStartupRecord)-sizeof(MonoRecordV7<FxRackV18>);
constexpr unsigned kMonoGrowth19=sizeof(MonoStartupRecord)-sizeof(MonoRecordV7<FxRackV19>);
constexpr unsigned kMonoGrowth20=sizeof(MonoStartupRecord)-sizeof(MonoRecordV7<FxRackV20>);
constexpr unsigned kMonoLegacySizes[]={kMonoUnrangedSize,kMonoRack21Size,kSingleModSize,
  sizeof(MonoStartupRecord)-kMonoGrowth18,sizeof(MonoStartupRecord)-kMonoGrowth19,sizeof(MonoStartupRecord)-kMonoGrowth20};
constexpr bool monoLegacySize(unsigned stored){for(unsigned size:kMonoLegacySizes)if(stored==size)return true;return false;}
constexpr bool monoSizesDistinct(){
 unsigned i=0;for(unsigned a:kMonoLegacySizes){if(a==sizeof(MonoStartupRecord))return false;unsigned j=0;for(unsigned b:kMonoLegacySizes){if(i!=j&&a==b)return false;++j;}++i;}
 return true;
}
static_assert(monoSizesDistinct(),"Stored Physical sizes stay distinct");
// record holds the stored bytes at its start. The copy of them lives on the
// heap for the upgrade: it is too large for core 0's stack.
template<class Rack> bool upgradeMonoFrom(MonoStartupRecord& record){
 std::unique_ptr<MonoRecordV7<Rack>> old(new(std::nothrow) MonoRecordV7<Rack>);if(!old)return false;
 memcpy(static_cast<void*>(old.get()),&record,sizeof(*old));
 auto& e=record.base.base;const auto& o=old->base.base;
 e.patch.engine=o.patch.engine;
 auto& p=e.physical;const auto& q=o.physical;
 memcpy(p.values,q.values,sizeof(p.values));memcpy(p.routes,q.routes,sizeof(p.routes));memcpy(p.tilt,q.tilt,sizeof(p.tilt));memcpy(p.modulation,q.modulation,sizeof(p.modulation));
 upgradeFx(p.effects,q.effects);upgradeModSettings(q.settings,p.settings,p.effects);
 p.sample=q.sample;p.velocity=q.velocity;e.budget=o.budget;
 memcpy(record.base.controllers,old->base.controllers,sizeof(record.base.controllers));record.mono=old->mono;
 return true;
}
// Opens the settings a record stored without, at their defaults.
void growSettings(MonoStartupRecord& record,unsigned stored,unsigned had){
 constexpr unsigned at=offsetof(MonoStartupRecord,base)+offsetof(ExtendedStartupRecord,base)+offsetof(EngineStartupRecord,physical)+offsetof(StartupRecord,settings);
 auto* bytes=reinterpret_cast<uint8_t*>(&record);
 memmove(bytes+at+2*PhysicalPitch::kCoarse,bytes+at+2*had,stored-at-2*had);
 auto& settings=record.base.base.physical.settings;
 for(unsigned i=had;i<PhysicalPitch::kCoarse;++i)settings[i]=MusicalSpi::defaultModSetting(i);
}
bool upgradeMono(MonoStartupRecord& record,unsigned stored){
 const unsigned growth=sizeof(MonoStartupRecord)-stored;
 if(stored==kMonoUnrangedSize||stored==kMonoRack21Size){
  growSettings(record,stored,PhysicalPitch::kRanges);
  return stored==kMonoUnrangedSize||growRack(&record,kMonoRackOffset,stored+kRangeGrowth,kRackGrowth21);
 }
 if(stored==kSingleModSize){
  growSettings(record,stored,MusicalSpi::kSingleModSettings);
  return growRack(&record,kMonoRackOffset,stored+kSingleModGrowth,kRackGrowth21);
 }
 return growth==kMonoGrowth20?upgradeMonoFrom<FxRackV20>(record):growth==kMonoGrowth19?upgradeMonoFrom<FxRackV19>(record):
        growth==kMonoGrowth18?upgradeMonoFrom<FxRackV18>(record):false;
}

namespace Retired {
using namespace WavetableSynth;
// Schema 11 gave each pitched layer a unit (cents, ratio, tuning steps or
// tuning periods) and offered an interval stack as a third unison mode. Recall
// keeps those sounds as ratio + cents: cents and ratios are exact, periods
// become octave ratios and steps become 100-cent steps. Stacks become cents
// detune, and routes to the stack interval are cleared.
inline void retireIntervalUnits(Patch& p){
  uint16_t* w=p.parameters;
  const auto convert=[w](unsigned unitId,unsigned amountId,unsigned numId,unsigned denId){
    const unsigned unit=(unsigned(w[unitId])*3+32767)/65535;
    const float offset=std::clamp((float(w[amountId])-32768.f)/32767.f,-1.f,1.f);
    if(unit==0||unit==2){w[numId]=w[denId]=1;}
    if(unit==2){const float cents=std::clamp(std::round(32.f*offset)*100.f,-2400.f,2400.f);w[amountId]=uint16_t(std::lround(32768.f+cents/2400.f*32767.f));}
    if(unit==3){const int n=int(std::lround(2.f*offset));w[numId]=uint16_t(n>0?1u<<n:1u);w[denId]=uint16_t(n<0?1u<<-n:1u);w[amountId]=32768;}
    w[unitId]=0;
  };
  convert(CarrierReserved,Coarse,CarrierRatioNum,CarrierRatioDen);
  convert(SubReserved,SubCoarse,SubRatioNum,SubRatioDen);
  convert(Osc2Reserved,Osc2Coarse,Osc2RatioNum,Osc2RatioDen);
  for(unsigned j=0;j<kPartials;++j){const unsigned at=Partial1Reserved+j*kPartialWords;convert(at,at+1,at+2,at+3);}
  w[UnisonMode]=(unsigned(w[UnisonMode])*2+32767)/65535==UnisonBeats?optionValue(UnisonMode,UnisonBeats):0;
  for(unsigned id=FilterGain;id<=UnisonReserved4;++id)w[id]=0;  // FilterGain's word held the stack's first setting.
  for(auto& r:p.routes)if(r.source!=SourceCount&&(reserved(r.destination)||r.destination==FilterGain))r=Route{};
}
// Schema 12 stored the attack's root as 20 Hz to 2 kHz, used only by Follow
// note. Recall keeps the sound: the same root becomes an offset from middle C
// (or from a built-in attack's own pitch), and Fixed attacks stay unshifted.
inline void retireAttackRoot(Patch& p){
  uint16_t* w=p.parameters;
  const unsigned shape=option(TransientShape,w[TransientShape]);
  const float rootHz=20.f*std::exp2(float(w[AttackPitch])*(6.64385619f/65535.f));
  const float reference=shape<3?kBuiltInAttackRootHz[shape]:kAttackRootHz;
  w[AttackPitch]=option(AttackPlayback,w[AttackPlayback])?attackPitchWord(std::log2(reference/rootHz)):kAttackPitchCentre;
}
// Schema 13 chose among seven filters, with a fixed +9.5 dB bell and a
// "bright shelf" that turned the lows down 12 dB. Recall keeps both sounds:
// the bell at the same amount, the shelf as a low shelf at -12 dB.
inline void retireFixedFilterShapes(Patch& p){
  static constexpr uint8_t fromSlot[]={FilterLow,FilterNotch,FilterBell,FilterBand,FilterHollow,FilterHighShelf,FilterHigh};
  uint16_t* w=p.parameters;
  unsigned mode=fromSlot[(unsigned(w[FilterMode])*6+32767)/65535];
  w[FilterGain]=kDefaultFilterGain;
  if(mode==FilterHighShelf){mode=FilterLowShelf;w[FilterGain]=1;}
  w[FilterMode]=optionValue(FilterMode,mode);
}
// Schema 14 had Fold and Poly warps, which are gone (the sound keeps its
// settings with Warp off); two sub shapes; four drive modes; and resonance
// linear from Q 0.5. Its record was also 50 words shorter: the curves are new.
inline void retireFoldAndPoly(Patch& p){
  uint16_t* w=p.parameters;
  static constexpr uint8_t warps[]={WarpNone,WarpNone,WarpNone,WarpDuty,WarpSync};
  w[WarpMode]=optionValue(WarpMode,warps[(unsigned(w[WarpMode])*4+32767)/65535]);
  w[SubShape]=optionValue(SubShape,w[SubShape]>32767?SubTriangle:SubSine);
  w[DriveMode]=optionValue(DriveMode,(unsigned(w[DriveMode])*3+32767)/65535);
  const float q=.5f+7.5f*w[Resonance]/65535.f,r=std::log2(q/.3f)/4.736966f;
  w[Resonance]=uint16_t(std::lround(65535.f*std::clamp(r,0.f,1.f)));
  straightCurve(w+WarpCurve);straightCurve(w+DriveCurve);
}
// Schema 16 had no modulation matrix: no modifiers, and straight curves.
// Schema 17 routes read their sources linearly.
inline void clearMatrix(Patch& p){std::fill_n(p.modifiers,kModifiers,Modifier{});for(auto* curve:p.curves)straightCurve(curve);clearRouteCurves(p);}
// Sounds from before schema 19 play the whole recording: the words open at their defaults.
inline void openAttackSettings(uint16_t* parameters){
  parameters[AttackStart]=0;parameters[AttackLength]=65535;parameters[AttackFadeIn]=0;parameters[AttackFadeOut]=0;parameters[AttackReverse]=0;parameters[AttackGain]=0;
}
}
using namespace Retired;
constexpr unsigned kWavetableSchema=19;
struct WavetablePresetRecord {
 uint32_t schema=kWavetableSchema;
 WavetableSynth::Patch patch;
 FxRackV22 effects;
 VelocityV7 velocity;
 MonoSynth::Config mono;
};
// Schema 16 records end the patch at its routes: the matrix is new in 17.
constexpr unsigned kWavetableMatrixOffset=offsetof(WavetablePresetRecord,patch)+offsetof(WavetableSynth::Patch,modifiers);
constexpr unsigned kWavetableMatrixBytes=offsetof(WavetablePresetRecord,effects)-kWavetableMatrixOffset;
constexpr unsigned kWavetableV16Size=sizeof(WavetablePresetRecord)-kWavetableMatrixBytes;
constexpr unsigned kWavetableV16EffectsOffset=kWavetableMatrixOffset;
static_assert(offsetof(WavetableSynth::Patch,modifiers)+sizeof(WavetableSynth::Patch::modifiers)+sizeof(WavetableSynth::Patch::curves)+sizeof(WavetableSynth::Patch::routeCurves)==sizeof(WavetableSynth::Patch)&&
              offsetof(WavetablePresetRecord,effects)-offsetof(WavetablePresetRecord,patch)==sizeof(WavetableSynth::Patch),
              "The matrix ends the wavetable patch, directly before the rack.");
// Schema 17 records end the patch at the matrix curves: route curves are new in 18.
constexpr unsigned kWavetableRouteCurveBytes=sizeof(WavetableSynth::Patch::routeCurves);
constexpr unsigned kWavetableV17Size=sizeof(WavetablePresetRecord)-kWavetableRouteCurveBytes;
constexpr unsigned kWavetableV17EffectsOffset=offsetof(WavetablePresetRecord,effects)-kWavetableRouteCurveBytes;
// Earlier records are shorter in up to three places, in this order:
// schema 9 ended its parameters at FilterBypass (two words fewer); every
// schema before 15 lacks the two drawn curves after AmpVelocity; and the rack
// was schema 18 until Wavetable schema 14, which had rack schema 19. Each
// shorter part is opened up in place and what follows moves along.
constexpr unsigned kWavetableV9Words=100,kWavetableV14Words=102;
constexpr unsigned kWavetableV9End=offsetof(WavetablePresetRecord,patch)+kWavetableV9Words*sizeof(uint16_t);
constexpr unsigned kWavetableV14End=offsetof(WavetablePresetRecord,patch)+kWavetableV14Words*sizeof(uint16_t);
constexpr unsigned kWavetableCurveBytes=2*WavetableSynth::kCurveWords*sizeof(uint16_t);
// Schema 15 with rack schema 20 differs only by the rack.
struct WavetableRouteV15 {uint8_t source,destination;int32_t depth;};
constexpr unsigned kWavetableRouteOffset=offsetof(WavetablePresetRecord,patch)+offsetof(WavetableSynth::Patch,routes);
constexpr unsigned kWavetableV15RackOffset=kWavetableRouteOffset+WavetableSynth::kLegacyRoutes*sizeof(WavetableRouteV15);
constexpr unsigned kWavetableRouteGrowth=kWavetableV16EffectsOffset-kWavetableV15RackOffset;
constexpr unsigned kWavetableV15FullSize=kWavetableV16Size-kWavetableRouteGrowth;
constexpr unsigned kWavetableV15Size=kWavetableV15FullSize-kRackGrowth20;
constexpr unsigned kWavetableV14Size=kWavetableV15FullSize-kWavetableCurveBytes-kRackGrowth19;
constexpr unsigned kWavetableV18RackSize=kWavetableV15FullSize-kWavetableCurveBytes-kRackGrowth;
constexpr unsigned kWavetableV9Size=kWavetableV18RackSize-4;
static_assert(WavetableSynth::Osc1Level==kWavetableV9Words&&WavetableSynth::WarpCurve==kWavetableV14Words&&kWavetableCurveBytes%4==0&&
              offsetof(WavetableSynth::Patch,mod)==WavetableSynth::kParameters*sizeof(uint16_t),
              "Update the native wavetable migration when changing the patch layout.");
// Schema 10 attacks are 16 kHz mono; schema 11 kept interval units and stacks;
// schema 12 stored the attack's root in Hz instead of a pitch offset; schema
// 13 had fixed bell and shelf filters; schema 14 had Fold and Poly warps, two
// sub shapes, four drive modes and linear resonance.
// Schemas 15 to 17 were also stored with the six-source rack (rack schema
// 21, before LFO 2): sizes below by kRackGrowth21.
constexpr unsigned kWavetableRack21Size=kWavetableV17Size-kRackGrowth21;
bool upgradeWavetableRecordTo16(WavetablePresetRecord& record,unsigned& size){
 const unsigned originalSchema=record.schema;
 if(originalSchema==15&&size==kWavetableV15FullSize-kRackGrowth21){
  if(!growRack(&record,kWavetableV15RackOffset,size,kRackGrowth21))return false;
  size=kWavetableV15FullSize;
 }
 if(originalSchema==15&&size==kWavetableV15Size){
  if(!growRack(&record,kWavetableV15RackOffset,size,kRackGrowth20))return false;
  size=kWavetableV15FullSize;
 }
 const unsigned attack=record.patch.parameters[WavetableSynth::AttackFrames],schema=record.schema;
 auto* bytes=reinterpret_cast<uint8_t*>(&record);
 if(size!=kWavetableV15FullSize){
 if(size==kWavetableV9Size){
  if(schema!=9||attack>WavetableSynth::kLegacyAttackWords)return false;
  memmove(bytes+kWavetableV14End,bytes+kWavetableV9End,size-kWavetableV9End);size+=4;
  record.patch.parameters[WavetableSynth::Osc1Level]=WavetableSynth::kDefaultOsc1Level;
  record.patch.parameters[WavetableSynth::AmpVelocity]=WavetableSynth::kDefaultAmpVelocity;
 }else if(size==kWavetableV18RackSize){if(schema<10||schema>13||(schema==10&&attack>WavetableSynth::kLegacyAttackWords))return false;}
 else if(size!=kWavetableV14Size||schema!=14)return false;
 memmove(bytes+kWavetableV14End+kWavetableCurveBytes,bytes+kWavetableV14End,size-kWavetableV14End);size+=kWavetableCurveBytes;
 if(!growRack(&record,kWavetableV15RackOffset,size,kWavetableV15FullSize-size))return false;
 }else if(schema!=15)return false;
 WavetableRouteV15 old[WavetableSynth::kLegacyRoutes];
 memcpy(old,bytes+kWavetableRouteOffset,sizeof(old));
 memmove(bytes+kWavetableV16EffectsOffset,bytes+kWavetableV15RackOffset,kWavetableV15FullSize-kWavetableV15RackOffset);
 std::fill_n(record.patch.routes,WavetableSynth::kRoutes,WavetableSynth::Route{});
 for(unsigned i=0;i<WavetableSynth::kLegacyRoutes;++i){
  if(old[i].source>=WavetableSynth::SourceEnd||old[i].depth < -65536||old[i].depth>65536)return false;
  record.patch.routes[i]={old[i].source,old[i].destination,old[i].depth};
 }
 if(schema<=11)retireIntervalUnits(record.patch);
 if(schema<=12)retireAttackRoot(record.patch);
 if(schema<=13)retireFixedFilterShapes(record.patch);
 if(schema<=14)retireFoldAndPoly(record.patch);
 record.schema=16;size=kWavetableV16Size;
 return true;
}
// Schema 16 lacked the matrix. Every older record is first brought to the
// schema 16 layout, then the matrix is opened up before the rack. Schema 17
// lacked route curves: they open up before the rack, every route linear.
bool upgradeWavetableLayout(WavetablePresetRecord& record,unsigned size){
 if(size==sizeof(record))return record.schema==kWavetableSchema||record.schema==18;
 if(record.schema==17&&(size==kWavetableV17Size||size==kWavetableRack21Size)){
  if(size==kWavetableRack21Size&&!growRack(&record,kWavetableV17EffectsOffset,size,kRackGrowth21))return false;
  auto* bytes=reinterpret_cast<uint8_t*>(&record);
  memmove(bytes+offsetof(WavetablePresetRecord,effects),bytes+kWavetableV17EffectsOffset,sizeof(record)-offsetof(WavetablePresetRecord,effects));
  WavetableSynth::clearRouteCurves(record.patch);record.schema=kWavetableSchema;
  return true;
 }
 if(size==kWavetableV16Size-kRackGrowth21&&record.schema==16){
  if(!growRack(&record,kWavetableV16EffectsOffset,size,kRackGrowth21))return false;
  size=kWavetableV16Size;
 }
 if(size!=kWavetableV16Size&&!upgradeWavetableRecordTo16(record,size))return false;
 if(size==kWavetableV16Size&&record.schema!=16)return false;
 auto* bytes=reinterpret_cast<uint8_t*>(&record);
 memmove(bytes+offsetof(WavetablePresetRecord,effects),bytes+kWavetableV16EffectsOffset,kWavetableV16Size-kWavetableV16EffectsOffset);
 clearMatrix(record.patch);
 record.schema=kWavetableSchema;
 return true;
}
// Schema 19 adds six attack words after the parameters (AttackStart..
// AttackGain). Every earlier record has its parameters (100, 102 or 152
// words) followed by the rest of the record. Opening a 12-byte gap there,
// before anything else, gives each earlier layout exactly the size the steps
// above expect, and those steps carry the gap to where the words belong.
constexpr unsigned kAttackSettingBytes=(WavetableSynth::AttackGain-WavetableSynth::AttackStart+1)*sizeof(uint16_t);
static_assert(kAttackSettingBytes==12&&offsetof(WavetablePresetRecord,patch)==4,"The attack words keep the record's later fields aligned");
constexpr unsigned wavetableParameterWords(unsigned schema){return schema==9?100:schema<15?102:152;}
// Opens the gap in `bytes` holding `size` stored bytes; returns the new size, 0 if it is not an earlier record.
inline unsigned openAttackGap(uint8_t* bytes,unsigned size,unsigned capacity){
 uint32_t schema;memcpy(&schema,bytes,4);
 if(schema<9||schema>=kWavetableSchema||size+kAttackSettingBytes>capacity)return 0;
 const unsigned at=4+wavetableParameterWords(schema)*sizeof(uint16_t);if(size<at)return 0;
 memmove(bytes+at+kAttackSettingBytes,bytes+at,size-at);memset(bytes+at,0,kAttackSettingBytes);
 return size+kAttackSettingBytes;
}
// A record already in the schema 19 layout (an earlier one after openAttackGap).
bool upgradeWavetableRecord(WavetablePresetRecord& record,unsigned size){
 const unsigned original=record.schema;
 if(original==kWavetableSchema)return size==sizeof(record);
 if(!upgradeWavetableLayout(record,size))return false;
 openAttackSettings(record.patch.parameters);record.schema=kWavetableSchema;
 return true;
}
struct CatalogPerformance {
 uint32_t words[Arpeggio::kWords]={};
 void capture(const Arpeggio::Config& config){
  for(unsigned i=0;i<Arpeggio::kWords;++i)words[i]=Arpeggio::word(config,i);
 }
 bool decode(Arpeggio::Config& config)const{
  for(unsigned i=0;i<Arpeggio::kWords;++i){Arpeggio::setWord(config,i,words[i]);if(Arpeggio::word(config,i)!=words[i])return false;}
  return Arpeggio::valid(config);
 }
};
template<class Record> struct StoredSound {Record sound;CatalogPerformance performance;};
// Last in a file: its Dynamic JI settings. The two bytes Share comma later took
// were zero, so it reads as off.
struct DynamicJiSection {uint32_t magic=0x494a4448;DynamicTuning::SoundSettings settings;uint32_t check=0;};
static_assert(sizeof(DynamicJiSection)==32,"Dynamic JI section layout");
inline bool valid(const DynamicJiSection& j){return j.magic==DynamicJiSection{}.magic&&j.check==AudioUpdateProtocol::crc32(&j,offsetof(DynamicJiSection,check))&&DynamicTuning::valid(j.settings);}
// Before it in a Wavetable file: the names of its table and attack.
struct WavetableAssetNames {uint32_t magic=0x4e415748,tableCrc=0,attackCrc=0;char table[40]={},attack[40]={};uint32_t check=0;};
static_assert(sizeof(WavetableAssetNames)==96,"Asset names layout");
inline bool valid(const WavetableAssetNames& n){return n.magic==WavetableAssetNames{}.magic&&!n.table[39]&&!n.attack[39]&&n.check==AudioUpdateProtocol::crc32(&n,offsetof(WavetableAssetNames,check));}
inline void copyNames(const WavetableAssetNames& n,SynthOutput::AssetNames& out){if(valid(n)){out.tableCrc=n.tableCrc;out.attackCrc=n.attackCrc;memcpy(out.table,n.table,40);memcpy(out.attack,n.attack,40);}}
// Where a Wavetable file of this many bytes keeps its names; 0 if it has none.
inline unsigned namesAt(unsigned size){constexpr unsigned at=sizeof(StoredSound<WavetablePresetRecord>);return size==at+sizeof(WavetableAssetNames)||size==at+sizeof(WavetableAssetNames)+sizeof(DynamicJiSection)?at:0;}
struct StoredPhysical : StoredSound<MonoStartupRecord> {DynamicJiSection ji;};
struct StoredWavetable : StoredSound<WavetablePresetRecord> {WavetableAssetNames names;DynamicJiSection ji;};
// A Physical sound saved whole before connections had ranges.
constexpr unsigned kMonoUnrangedJiSize=kMonoUnrangedSize+sizeof(CatalogPerformance)+sizeof(DynamicJiSection);
static_assert(sizeof(CatalogPerformance)!=kRangeGrowth&&sizeof(DynamicJiSection)>kRangeGrowth&&sizeof(CatalogPerformance)+sizeof(DynamicJiSection)!=kRangeGrowth,"A stored size names one layout");

// The performance after a record of `size` bytes, current or one of `earlier`;
// patchBytes is then the record's own size.
inline bool readPerformance(const uint8_t* bytes,unsigned size,unsigned current,std::initializer_list<unsigned> earlier,unsigned& patchBytes,Arpeggio::Config& out){
 patchBytes=size;
 bool found=size==current+sizeof(CatalogPerformance);if(found)patchBytes=current;
 for(const unsigned known:earlier)if(size==known+sizeof(CatalogPerformance)){patchBytes=known;found=true;}
 if(!found)return true;
 CatalogPerformance p;memcpy(&p,bytes+patchBytes,sizeof(p));return p.decode(out);
}
// A whole stored sound, brought to today's. s is freshly made; the caller
// still checks valid(). The work is on the heap: too large for core 0's stack.
inline bool read(const uint8_t* bytes,unsigned size,SoundFile::Wavetable& s){
 std::unique_ptr<StoredWavetable> work(new(std::nothrow) StoredWavetable);if(!work||size<4||size>sizeof(*work))return false;
 auto* data=reinterpret_cast<uint8_t*>(work.get());memcpy(data,bytes,size);
 constexpr unsigned whole=sizeof(StoredSound<WavetablePresetRecord>);
 if(size==sizeof(StoredWavetable)){if(valid(work->ji))s.ji=work->ji.settings;size-=sizeof(DynamicJiSection);}
 if(size==whole+sizeof(WavetableAssetNames)){
  copyNames(work->names,s.names);
  size=whole;
 }
 // An earlier record opens its attack words first; every size below is then schema 19's.
 if(size!=whole&&size!=sizeof(WavetablePresetRecord)&&!(size=openAttackGap(data,size,sizeof(*work))))return false;
 unsigned patchBytes;
 if(!readPerformance(data,size,sizeof(WavetablePresetRecord),{kWavetableV17Size,kWavetableRack21Size,kWavetableV16Size-kRackGrowth21,kWavetableV15FullSize-kRackGrowth21},patchBytes,s.performance)||
    !upgradeWavetableRecord(work->sound,patchBytes))return false;
 s.patch=work->sound.patch;currentRack(s.effects,work->sound.effects);s.velocity=work->sound.velocity.current();s.mono=work->sound.mono;s.mono.poly=MonoSynth::PolyOff;return true;
}
inline bool read(const uint8_t* bytes,unsigned size,SoundFile::Physical& s){
 std::unique_ptr<StoredPhysical> work(new(std::nothrow) StoredPhysical);if(!work||size>sizeof(*work))return false;
 auto* data=reinterpret_cast<uint8_t*>(work.get());memcpy(data,bytes,size);
 if(size==sizeof(StoredPhysical)||size==kMonoUnrangedJiSize){
  DynamicJiSection j;memcpy(&j,data+size-sizeof(j),sizeof(j));if(valid(j))s.ji=j.settings;size-=sizeof(j);
 }
 unsigned patchBytes;
 if(!readPerformance(data,size,sizeof(MonoStartupRecord),{kSingleModSize,kMonoRack21Size,kMonoUnrangedSize},patchBytes,s.performance)||
    (patchBytes!=sizeof(MonoStartupRecord)&&!upgradeMono(work->sound,patchBytes)))return false;
 const auto& r=work->sound;const auto& p=r.base.base.physical;if(r.base.base.patch.engine!=2)return false;
 memcpy(s.values,p.values,sizeof(s.values));memcpy(s.routes,p.routes,sizeof(s.routes));memcpy(s.tilt,p.tilt,sizeof(s.tilt));memcpy(s.settings,p.settings,sizeof(p.settings));
 for(unsigned i=PhysicalPitch::kCoarse;i<MusicalSpi::kModSettings;++i)s.settings[i]=MusicalSpi::defaultModSetting(i);
 memcpy(s.modulation,p.modulation,sizeof(s.modulation));memcpy(s.controllers,r.base.controllers,sizeof(s.controllers));
 currentRack(s.effects,p.effects);s.sample=p.sample;s.velocity=p.velocity.current();s.mono=r.mono;s.mono.poly=MonoSynth::PolyOff;return true;
}
}
