// The stored sound format (src/app/sound_file.h): what it promises about
// sounds saved by other firmware, older or newer, and about damaged files.
#include "../src/app/audio_update.h"
#include <cassert>
#include <iostream>
#include <map>
#include "release_files.h"
#include "../src/app/led_animation.h"
#include "../src/app/synth_output.cpp"
namespace {
// Frozen on-disk and wire positions. A round trip alone cannot detect a
// reader and writer that renumber the same control together.
template<class T, size_t N> constexpr bool consecutive(const T (&ids)[N], unsigned first=0){
  for(unsigned i=0;i<N;++i)if(unsigned(ids[i])!=first+i)return false;
  return true;
}
static_assert(unsigned(MusicalSpi::Instrument::Physical)==2 && unsigned(MusicalSpi::Instrument::Sampler)==6 &&
              unsigned(MusicalSpi::Instrument::Wavetable)==7 && unsigned(MusicalSpi::Instrument::None)==255);
static_assert(consecutive<UserSettings::Sound::Medium>({UserSettings::Sound::Unset,UserSettings::Sound::Flash,
  UserSettings::Sound::Card,UserSettings::Sound::Sampler,UserSettings::Sound::Snapshot}));
namespace PhysicalParameterIds {
  using namespace MusicalSpi;
  constexpr PhysicalParameter ids[]={
    Decay, Loss, Hardness, ReleaseTime, ExcitationPosition, PickupPosition, Stiffness, OutputLevel,
    ContactMode, Clearance, ContactMass, Gravity, StrikerResonance, ContactDamping,
    RightPickupPosition, StereoWidth, ContactStrength, MarbleRate, MarbleCenter, MarbleSpread,
    TimingRandomness, ExcitationMode, BowForce, BowSpeed, MarbleHardness, MarbleResonance, Drive,
    DriveCharacter, Irregularity, Preparation, PreparationPosition, ContactStart, SampleDirect
  };
  static_assert(consecutive(ids));
}
namespace ParameterIds {
  using namespace WavetableSynth;
  constexpr Parameter controls[]={
    Frame, FrameSpread, Unison, Detune, Width, WarpMode, WarpAmount, WarpBias, Brightness, Noise,
    Transient, TransientShape, Sub, SubReserved, SubShape, Cutoff, Resonance, FilterMode, KeyTrack,
    FilterStereo, AmpAttack, AmpDecay, AmpSustain, AmpRelease, Resonator, ResonatorMix,
    ResonatorTune, ResonatorDecay, Level, Osc2Frame, EdgeBlend, PhaseMode, TableLow, TableHigh,
    AmpAttackCurve, AmpDecayCurve, AmpReleaseCurve, Coarse, Fine, SubCoarse, SubFine, Osc2Shape,
    Osc2Level, Osc2Coarse, Osc2Fine, PhaseMod, CarrierReserved, CarrierRatioNum, CarrierRatioDen,
    SubRatioNum, SubRatioDen, Osc2Reserved, Osc2RatioNum, Osc2RatioDen, UnisonMode, BeatRate,
    FilterGain, UnisonReserved2, UnisonReserved3, UnisonReserved4, BodyLevel, NaturalTuned,
    BodyMotion, BodyAir, Partial1Reserved, Partial1Interval, Partial1Num, Partial1Den,
    Partial1Level, Partial1Decay, Partial1Pan, Partial2Reserved, Partial2Interval, Partial2Num,
    Partial2Den, Partial2Level, Partial2Decay, Partial2Pan, Partial3Reserved, Partial3Interval,
    Partial3Num, Partial3Den, Partial3Level, Partial3Decay, Partial3Pan, Partial4Reserved,
    Partial4Interval, Partial4Num, Partial4Den, Partial4Level, Partial4Decay, Partial4Pan,
    AttackFrames, AttackCrcLow, AttackCrcHigh, AttackPitch, AttackPlayback, DriveMode, Drive,
    FilterBypass, Osc1Level, AmpVelocity
  };
  static_assert(consecutive(controls));
  static_assert(WarpCurve==102 && WarpCurveLast==126 && DriveCurve==127 && DriveCurveLast==151);
  constexpr Parameter attack[]={
    AttackStart, AttackLength, AttackFadeIn, AttackFadeOut, AttackReverse, AttackGain
  };
  static_assert(consecutive(attack,152));
}
namespace SourceIds {
  using namespace Modulation;
  constexpr Source ids[]={
    Velocity, Pressure, ReleaseVelocity, TiltX, TiltY, Envelope1, Lfo1, Envelope2, Lfo2, Modulation::Joystick,
    Pedal, SourceCount, Spring, KeyTracking
  };
  static_assert(consecutive(ids));
}
namespace RangeIds {
  using namespace Modulation;
  constexpr Range ids[]={
    SourceRange, Bipolar, Unipolar
  };
  static_assert(consecutive(ids));
}
namespace SettingIds {
  using namespace Arpeggio;
  constexpr Setting ids[]={
    Enabled, Mode, Division, Timing, Range, Gate, Swing, Latch, Restart, Quantize, VelocityMode,
    Velocity, PressureMode, Pressure, Destination, FormerClock, FormerFollow, Bpm10, PeriodMode, Length,
    VolumeSync, LfoSync, LfoDivision, Reserved
  };
  static_assert(consecutive(ids));
}
// Choices stored by number in sounds, preferences, the pedal record and profiles.
namespace ChoiceIds {
  static_assert(consecutive<DynamicJI::Movement>({DynamicJI::Movement::AttackOnly,DynamicJI::Movement::Settle,DynamicJI::Movement::Choir}));
  static_assert(consecutive<DynamicJI::Drift>({DynamicJI::Drift::Free,DynamicJI::Drift::Gentle,DynamicJI::Drift::Medium,DynamicJI::Drift::Strong,DynamicJI::Drift::ResetInSilence}));
  static_assert(consecutive<DynamicJI::Leader>({DynamicJI::Leader::WholeChord,DynamicJI::Leader::LowestNote,DynamicJI::Leader::FirstNote}));
  static_assert(consecutive<DynamicTuning::Source>({DynamicTuning::JoystickMod,DynamicTuning::TiltX,DynamicTuning::TiltY,DynamicTuning::Expression}));
  static_assert(consecutive<DynamicTuning::Target>({DynamicTuning::PurityTarget,DynamicTuning::GlideTarget}));
  static_assert(consecutive<MonoSynth::Mode>({MonoSynth::Poly,MonoSynth::Retrigger,MonoSynth::Legato}));
  static_assert(consecutive<MonoSynth::Priority>({MonoSynth::Last,MonoSynth::Low,MonoSynth::High}));
  static_assert(consecutive<MonoSynth::PolyFrom>({MonoSynth::PolyOff,MonoSynth::PolyLast,MonoSynth::PolyNearest}));
  static_assert(consecutive<ModSpring::Input>({ModSpring::Pressure,ModSpring::Rock,ModSpring::Shake}));
  static_assert(consecutive<ModSpring::Direction>({ModSpring::Both,ModSpring::Positive,ModSpring::Negative}));
  static_assert(consecutive<PerformanceControls::Pedal>({PerformanceControls::Off,PerformanceControls::Sustain,PerformanceControls::Expression}));
  static_assert(consecutive<LedAnimation::Mode>({LedAnimation::Mode::Off,LedAnimation::Mode::Glow,LedAnimation::Mode::Splash}));
  static_assert(consecutive<HallPressureMode>({HallPressureMode::Off,HallPressureMode::FullRange,HallPressureMode::Damper}));
  static_assert(consecutive<VelocityEngine>({VelocityEngine::Threshold,VelocityEngine::Expressive,VelocityEngine::Distance,VelocityEngine::Gesture,VelocityEngine::Fixed}));
  // Power preferences are places in these lists: add choices only with a new record version.
  template<size_t N> constexpr bool same(const uint8_t (&a)[N],const uint8_t (&b)[N]){for(size_t i=0;i<N;++i)if(a[i]!=b[i])return false;return true;}
  static_assert(same(LedPower::kSleepMinutes,{1,2,5,10,15,30,60,0}));
  static_assert(same(BatteryPolicy::kChargeLimits,{80,85,90,95,100}));
  static_assert(same(BatteryPolicy::kSaverLevels,{0,5,10,15,20,25,30}));
}
using namespace SoundFile;
template<class S> std::vector<uint8_t> bytesOf(S& s){std::vector<uint8_t> b(write(s,nullptr));assert(write(s,b.data())==b.size()&&b.size()<=kMaxBytes);return b;}
using Parts=std::vector<std::pair<Tag,std::vector<uint8_t>>>;
Parts split(const std::vector<uint8_t>& b){Parts p;assert(sections(b.data(),unsigned(b.size()),[&](const Section& s){p.push_back({s.tag,{s.bytes,s.bytes+s.size}});}));return p;}
std::vector<uint8_t> join(const Parts& p){std::vector<uint8_t> b;for(const auto& [tag,data]:p){Writer w(nullptr);w.section(tag,data.data(),unsigned(data.size()));const size_t at=b.size();b.resize(at+w.size());Writer(b.data()+at).section(tag,data.data(),unsigned(data.size()));}return b;}
Wavetable wave(){
  using namespace WavetableSynth;Wavetable s;s.patch=initial();auto& p=s.patch;
  p.parameters[Cutoff]=12345;p.parameters[AttackGain]=777;p.mod[1][8]=4321;p.curves[2][2]=999;
  p.routes[0]=Route{};p.routes[5]={Velocity,Cutoff,-30000};setRouteReading(p,5,2,Modulation::Bipolar);
  p.modifiers[3]=Modifier(5,Pressure,1,20000);p.modifiers[7]=Modifier(kRackConnection+11*SynthFx::kSources+4,Modulation::TiltX,0,-5000);
  s.effects.order[0]=5;s.effects.values[13][1]=222;s.effects.routes[11][4]=-30000;s.effects.steps[15]=31;
  s.velocity.engine.kind=VelocityEngine::Expressive;s.velocity.max_velocity=99;s.mono={uint8_t(MonoSynth::Legato),MonoSynth::PolyNearest,321};
  s.performance.values[Arpeggio::Bpm10]=987;s.performance.steps[31].velocity=55;s.ji.purity=42;s.ji.routes[7]=-900;s.ji.shareComma=1;
  s.names.tableCrc=7;strcpy(s.names.table,"Glass");assert(s.valid());return s;
}
Physical strings(){
  Physical s;assert(!read(nullptr,0,s)); // Nothing to read: refused, with every default in place.
  using namespace PhysicalPitch;
  s.values[5]=1111;setDepth(s,5,1,{40000,0});setDepth(s,5,3,{-20000,0});setDepth(s,14,6,{30000,Modulation::Unipolar});setDepth(s,22,8,{65536,0});
  setDepth(s,2,kSpringSource,{-9000,0});setDepth(s,6,11,{8000,Modulation::Bipolar});setDepth(s,kPitchControl,0,{1234,Modulation::Bipolar});setDepth(s,kPitchControl,10,{-4321,0});
  s.settings[kPitch]=40000;s.settings[kSecondMod+8]=2468;s.sample.length=64000;s.sample.crc=0xfedcba98;s.sample.enabled=true;s.sample.gain=1000;s.sample.loop={100,9000,64,2};
  assert(s.routes[5*3+1]==40000&&s.tilt[5*2]==-20000&&Modulation::wordRange(s.modulation[14*2+1])==Modulation::Unipolar&&s.controllers[22*2+1]==65536);
  assert(s.settings[kSpringRoutes+2]==kNeutral-9000&&s.settings[secondRouteWord(6,1)]==kNeutral+8000&&storedRange(s.settings,secondRangeIndex(6,1))==Modulation::Bipolar&&storedRange(s.settings,pitchRangeIndex(0))==Modulation::Bipolar);
  assert(s.valid(64000));return s;
}
template<class S> S loaded(const std::vector<uint8_t>& b){S s;assert(read(b.data(),unsigned(b.size()),s));return s;}
}
int main(){
  // A reader and writer renumbered together would still round-trip.
  constexpr Tag version8[]={
    Tag::Parameters,Tag::AssetNames,Tag::Modulator1,Tag::Modulator2,Tag::Routes,
    Tag::Modifiers,Tag::Curves,Tag::Connections,Tag::Pitch,Tag::Sample,
    Tag::RackOrder,Tag::RackValues,Tag::RackSteps,Tag::RackConnections,
    Tag::Velocity,Tag::Mono,Tag::Performance,Tag::PerformanceSteps,Tag::DynamicJi
  };
  for(unsigned i=0;i<std::size(version8);++i)assert(unsigned(version8[i])==i+1);
  // Saving what was loaded gives the same file, for both engines.
  auto w=wave();const auto waveBytes=bytesOf(w);auto again=loaded<Wavetable>(waveBytes);assert(again.valid()&&bytesOf(again)==waveBytes);
  assert(again.patch.routes[5].depth==-30000&&WavetableSynth::routeRange(again.patch,5)==Modulation::Bipolar&&WavetableSynth::connection(again.patch.modifiers[7])==WavetableSynth::connection(w.patch.modifiers[7])&&!strcmp(again.names.table,"Glass"));
  auto p=strings();const auto stringBytes=bytesOf(p);auto back=loaded<Physical>(stringBytes);assert(back.valid(64000)&&bytesOf(back)==stringBytes&&!memcmp(back.settings,p.settings,sizeof(p.settings)));

  {using namespace PhysicalPitch;
   auto tuned=p;assert(tuned.settings[kCoarse]==kSemitones);
   tuned.settings[kTouchNode]=2;tuned.settings[kPartner]=3;tuned.settings[kPickup]=1;tuned.settings[kSurface]=188;tuned.settings[kPartnerTune]=3111;
   tuned.settings[kPartner]=289;
   tuned.settings[detailStart(0)+1]=34000;
   tuned.settings[detailStart(7)+11]=42000;
   tuned.settings[kContour-1]=Modulation::Bipolar<<6;
   tuned.settings[kContour]=40000;tuned.settings[kCustomBody]=1;
   tuned.settings[kBodyModes]=1760;tuned.settings[kContourRoutes-1]=0x9080;
   tuned.settings[kContourRoutes+5]=46500;tuned.settings[kKeyRoutes-1]=Modulation::Bipolar<<6;
   tuned.settings[kKeyRoutes+43]=51400;tuned.settings[kExtensions-1]=Modulation::Bipolar<<6;
   tuned.settings[extension(PairFeed)]=26000;
   tuned.settings[extension(Sweep)]=16500;tuned.settings[extension(Sweep)+7]=45000;
   tuned.settings[extension(PairPitch)]=29200;tuned.settings[extension(PairPitch)+12]=35200;
   tuned.settings[extension(Regeneration)+9]=60000;tuned.settings[kPartnerAlone-1]=Modulation::Bipolar;tuned.settings[kPartnerAlone]=1;tuned.settings[kPartnerPan]=160;tuned.settings[kPartnerPan+7]=45000;tuned.settings[517]=Modulation::Bipolar;tuned.settings[519]=40000;tuned.settings[523]=21000;tuned.settings[kSettings-2]=Modulation::Bipolar;
   tuned.settings[kCoarse]=36;setDepth(tuned,kCoarseControl,11,{-12000,Modulation::Bipolar});
   auto result=loaded<Physical>(bytesOf(tuned));
   assert(result.valid(64000)&&!memcmp(result.settings,tuned.settings,sizeof(tuned.settings)));
  }
  // Release 1.0's own files load as the same sounds.
  {auto s=loaded<Wavetable>(releaseFile("lunawave-sound.bin"));assert(s.valid()&&bytesOf(s)==waveBytes);}
  {auto s=loaded<Physical>(releaseFile("skybow-sound.bin"));assert(s.valid(64000)&&bytesOf(s)==stringBytes);}

  // Reject lossy replacement, while leaving the same files playable.
  const auto writable=[](const auto& bytes,auto& state){
    return read(bytes.data(),unsigned(bytes.size()),state,ReadMode::Replace);
  };
  assert(writable(waveBytes,again)&&writable(stringBytes,back));
  for(auto tag:{Tag::Parameters,Tag::Velocity,Tag::Performance,Tag::DynamicJi,Tag::Modulator1}){
    auto parts=split(waveBytes);
    for(auto& part:parts)if(part.first==tag)part.second.resize(part.second.size()+4);
    assert(!writable(join(parts),again));
  }
  {auto parts=split(stringBytes);parts.push_back({Tag(999),{1,2}});assert(!writable(join(parts),back));}
  // A sound from before a setting, a section or a whole feature existed: what it
  // lacks keeps its default, and the rest is untouched.
  {auto parts=split(waveBytes);for(auto& [tag,data]:parts){if(tag==Tag::Parameters)data.resize(2*WavetableSynth::AttackGain);if(tag==Tag::Velocity)data.resize(4*5);if(tag==Tag::RackValues)data.resize(8*13);if(tag==Tag::Performance)data.resize(4*4);if(tag==Tag::DynamicJi)data.resize(4*13);}
   assert(writable(join(parts),again));
   const auto s=loaded<Wavetable>(join(parts));const Sound fresh;
   assert(s.valid()&&s.patch.parameters[WavetableSynth::AttackGain]==0&&s.patch.parameters[WavetableSynth::Cutoff]==12345&&s.effects.values[13][1]==fresh.effects.values[13][1]);
   assert(s.velocity.engine.kind==VelocityEngine::Expressive&&s.velocity.max_velocity==fresh.velocity.max_velocity&&s.performance.values[Arpeggio::Bpm10]==fresh.performance.values[Arpeggio::Bpm10]&&s.performance.steps[31].velocity==55&&s.ji.purity==42&&s.ji.routes[7]==-900&&!s.ji.shareComma);}
  // A glide time from before Poly notes could glide leaves them as they were.
  {auto parts=split(waveBytes);for(auto& [tag,data]:parts)if(tag==Tag::Mono){assert(data.size()==12);data.resize(8);data[0]=0;}
   const auto s=loaded<Wavetable>(join(parts));assert(s.valid()&&s.mono.glideMs==321&&!s.mono.polyGlide());assert(again.mono.poly==MonoSynth::PolyNearest);}
  {Parts only;for(auto& part:split(waveBytes))if(part.first==Tag::Parameters)only.push_back(part);
   const auto s=loaded<Wavetable>(join(only));assert(s.valid()&&s.patch.parameters[WavetableSynth::Cutoff]==12345&&!s.effects.order[0]&&s.ji==DynamicTuning::SoundSettings{});for(const auto& r:s.patch.routes)assert(r.source==WavetableSynth::SourceCount);}
  // A sound from newer firmware: longer sections, unknown ones and connections
  // this firmware does not have are left out, and the rest loads.
  {auto parts=split(waveBytes);for(auto& [tag,data]:parts){if(tag==Tag::Parameters||tag==Tag::DynamicJi)data.resize(data.size()+12,0x55);
     if(tag==Tag::RackConnections){const RackEntry e{uint8_t(250),0,{},9};const auto* b=reinterpret_cast<const uint8_t*>(&e);data.insert(data.end(),b,b+sizeof(e));}
     if(tag==Tag::Routes){RouteEntry e{6,15,uint8_t(WavetableSynth::Cutoff),0,0,{},5};const auto* b=reinterpret_cast<const uint8_t*>(&e);data.insert(data.end(),b,b+sizeof(e));}
     if(tag==Tag::Modifiers){ModifierEntry e{9,Modulation::Pressure,0,0,6,0,100};const auto* b=reinterpret_cast<const uint8_t*>(&e);data.insert(data.end(),b,b+sizeof(e));}}
   parts.insert(parts.begin(),{Tag(999),{1,2,3,4,5}});auto s=loaded<Wavetable>(join(parts));assert(s.valid()&&bytesOf(s)==waveBytes);}
  {auto parts=split(stringBytes);for(auto& [tag,data]:parts)if(tag==Tag::Connections)for(const ConnectionEntry e:{ConnectionEntry{200,0,0,0,5},ConnectionEntry{3,15,0,0,5}}){const auto* b=reinterpret_cast<const uint8_t*>(&e);data.insert(data.end(),b,b+sizeof(e));}
   assert(!writable(join(parts),back));
   auto s=loaded<Physical>(join(parts));assert(s.valid(64000)&&bytesOf(s)==stringBytes);}
  // The order of sections does not matter.
  {auto parts=split(waveBytes);std::reverse(parts.begin(),parts.end());auto s=loaded<Wavetable>(join(parts));assert(bytesOf(s)==waveBytes);}

  // Damaged: sections that run past the end, or no controls at all.
  for(size_t n=0;n<waveBytes.size();++n){Wavetable s;const std::vector<uint8_t> cut(waveBytes.begin(),waveBytes.begin()+long(n));if(read(cut.data(),unsigned(n),s))for(const auto& part:split(cut))assert(part.second.size());}
  {auto bad=waveBytes;bad[2]=0xff;bad[3]=0xff;Wavetable s;assert(!read(bad.data(),unsigned(bad.size()),s));Physical q;assert(!read(bad.data(),unsigned(bad.size()),q));}
  // One section found by headers alone, as the asset report reads files.
  {unsigned at=0,size=0,reads=0;const auto header=[&](unsigned offset,uint8_t* to,unsigned n){++reads;memcpy(to,waveBytes.data()+offset,n);return true;};
   assert(find(header,unsigned(waveBytes.size()),Tag::AssetNames,at,size)&&size==sizeof(SynthOutput::AssetNames)&&reads==2&&!strcmp(reinterpret_cast<const char*>(waveBytes.data()+at+8),"Glass"));
   assert(!find(header,unsigned(waveBytes.size()),Tag::Pitch,at,size));}
  // The bound holds with every connection in use.
  {Physical full=strings();
   assert(full.matrix.empty());
   auto* m=full.matrix.words;
   for(unsigned i=0;i<4;++i)WavetableSynth::straightCurve(m+PhysicalMatrix::kCurveBase+25*i);
   m[0]=1024+23*12+5;m[48]=23*12+6;m[49]=1+2*16;m[50]=uint16_t(-20000);
   const auto saved=bytesOf(full);auto restored=loaded<Physical>(saved);
   assert(restored.matrix.valid()&&bytesOf(restored)==saved);
   m[1]=m[0];assert(!full.matrix.valid());m[1]=0;
   m[49]=15;assert(!full.matrix.valid());m[49]=1;
   m[48]=PhysicalMatrix::kRack+1;assert(!full.matrix.valid());m[49]=3;assert(full.matrix.valid());
   for(unsigned c=0;c<33;++c)for(unsigned s=0;s<12;++s)setDepth(full,c,s,{100,0});for(unsigned s=0;s<12;++s)setDepth(full,kPitchControl,s,{100,0});for(auto& row:full.effects.routes)for(auto& v:row)v=1;assert(write(full,nullptr)<=kMaxBytes);}
  {Wavetable full=wave();for(auto& r:full.patch.routes)r={Modulation::Velocity,WavetableSynth::Cutoff,1};for(unsigned i=0;i<16;++i)full.patch.modifiers[i]=WavetableSynth::Modifier(i,Modulation::Pressure,0,1);for(auto& row:full.effects.routes)for(auto& v:row)v=1;assert(write(full,nullptr)<=kMaxBytes);}
  std::cout<<"Sound files keep everything, fill in what older ones lack, skip what newer ones add and refuse damage ("<<waveBytes.size()<<" and "<<stringBytes.size()<<" bytes)\n";
}
