#pragma once
#include "../update/battery_status.h"
#include "../update/automatic_charge.h"
#include "../update/listening_levels.h"
#include <stdint.h>
#include <stddef.h>
#include <cmath>
#include <type_traits>
#include <new>
#include "../update/protocol.h"
#include "../sampler/library.h"
#include "../sampler/limits.h"
#include "../update/library_query.h"
#include "sample_protocol.h"
#include "mono.h"
#include "fx_rack.h"
#include "wavetable_patch.h"
#include "physical_matrix.h"
#include "tuning_grid.h"
#include "modulators.h"
#include "mod_spring.h"
#include "../musical/pitch.h"

namespace MusicalSpi {
// Bounds of the generic Engine* transport, which carries the wavetable's patch.
constexpr unsigned kEngineWords=WavetableSynth::kWords;
constexpr unsigned kEngineEdits=WavetableSynth::kEdits;
constexpr unsigned kEngineRoutes=WavetableSynth::kRoutes;
constexpr uint32_t kMagic = 0x4b4d4248; // HBMK: retunes glide and reach release tails
constexpr uint32_t kClockHz = 8000000;
constexpr uint32_t kLeaseMs = 250;
// A flash write stops main's core 0 for longer than the lease can: 80-270 ms
// for the settings (measured), more for a worn sector. LeaseHold, sent just
// before one, stretches the lease until the next frame.
constexpr uint32_t kLeaseHoldMs = 2000;
inline bool leaseExpired(uint32_t now,uint32_t activity,uint32_t lease=kLeaseMs){return int32_t(now-activity)>int32_t(lease);}
enum Kind : uint8_t { On = 1, Off = 2, Pressure = 3, Panic = 4,
                      Retune = 5, Bend = 6, Parameter = 7, Route = 8,
                      PresetBegin = 9, PresetCommit = 10, FxOrder = 11, FxParameter = 12, FxBegin = 13, FxCommit = 14, Tilt = 15, TiltRoute = 16, JoystickInput = 17, ModSetting = 18, ModRoute = 19, FxStep = 20, SampleBegin = 21, SampleData = 22, SampleCommit = 23, SampleConfig = 24, SampleLoop = 25, EngineBegin=26, EngineWord=27, EngineCommit=28, EngineEdit=29, EngineRoute=30, VoiceLimit=31, PlaybackReady=32, BatteryInput=33, ChargeBudget=34, PerformanceInput=35, ControllerRoute=36, MonoConfig=37, Legato=38, FxRoute=39, Metronome=40, SamplerProgress=41, OutputGain=42, CatalogRequest=43, CatalogData=44 };
// Keep retired IDs 0, 1, 3 and the former Juno (4) and DX7 (5) reserved for
// wire and preset compatibility.
enum class Instrument : uint8_t { Physical = 2, Sampler = 6, Wavetable = 7, None = 255 };
constexpr bool knownInstrument(unsigned id) {
  return id == unsigned(Instrument::Physical) || id == unsigned(Instrument::Sampler) || id == unsigned(Instrument::Wavetable);
}
constexpr Kind Quiesce = Kind(45), Quiesced = Kind(46), Activate = Kind(47);
constexpr Kind TuningBegin=Kind(48),TuningData=Kind(49),TuningCommit=Kind(50);
constexpr Kind AttackRequest=Kind(51);
// Mod Spring motion: value is the signed rocking rate or shake, +/-32767,
// whichever the sound's spring follows.
constexpr Kind Rock=Kind(52);
// Physical actuator update. On/Off with the tracking bit carry an exact
// strike/release snapshot in the same field as KeyDamper's lift.
constexpr Kind KeyDamper=Kind(53);
// Master output fade on the audio board: value is the duration in ms, ending
// in held silence; zero restores full level. Used before battery shutdown.
constexpr Kind OutputFade=Kind(54);
// A picture of the resident wavetable for the on-board sound editor: four
// frames from id, each kShapeSamples signed bytes averaged across the
// brightest level's cycle, returned as CatalogData. value is the table's CRC.
constexpr Kind ShapeRequest=Kind(55);
constexpr unsigned kShapeFrames=4,kShapeSamples=32,kShapeTable=16;
// The performance clock. value is the LFOs' synced rate in millihertz (zero
// resumes each patch's rate); pressure is the tempo in tenths of a BPM, for
// the delay's divisions (zero leaves the last tempo).
constexpr Kind LfoTempo=Kind(56);
constexpr Kind FxRoutePair=Kind(57), ModSettingsPair=Kind(58), ModRoutePair=Kind(59);
// Names of the tables (kind 1) or attack samples (kind 2) in one medium's
// asset index, for the on-board pickers (asset_index.h), returned as
// CatalogData: three rows from id. velocity = medium | kind << 1. A nonzero
// value is a CRC32 to find instead (pressure its attack descriptor): the page
// then starts at that asset, or is empty when it is not listed.
constexpr Kind AssetRequest=Kind(60);
// A picture of an attack for the on-board pickers: kAttackShapeColumns peaks
// (0..255 of full scale, both channels) across the whole recording, returned
// as CatalogData. id is the attack shape: 0-2 the built-ins, 3 the resident
// recording, named by value (its CRC32) and pressure (its descriptor).
constexpr Kind AttackShapeRequest=Kind(61), MatrixWords=Kind(62);
// Always a frame's first event: main is about to go quiet, for kLeaseHoldMs at most.
constexpr Kind LeaseHold=Kind(63);
constexpr unsigned kAttackShapeColumns=128;
constexpr int32_t kOutputFadeMaxMs=10000;
constexpr uint16_t kPianoKeyTracking=512;
constexpr uint8_t kPresetRecall = 1; // Quiesce before reading the target preset.
constexpr unsigned kSelectedSampler = SamplerLibrary::kCapacity + SamplerLibrary::kFirstStored;
inline bool warmInstrument(Instrument sound) {
  return knownInstrument(unsigned(sound));
}
inline bool presetInstrument(Instrument sound) { return warmInstrument(sound)&&sound!=Instrument::Sampler; }
inline bool warmPair(Instrument from, Instrument to) {
  return from != to && warmInstrument(from) && warmInstrument(to);
}
inline bool warmSelector(Instrument sound, uint32_t value) {
  if (sound == Instrument::Wavetable) return true;
  if (sound == Instrument::Sampler) return value==kSelectedSampler||SamplerLibrary::validSource(value);
  return warmInstrument(sound)&&!value;
}
constexpr unsigned exciterCapacity(Instrument sound) {
  if (sound==Instrument::Wavetable) return WavetableSynth::kAttackWords;
  return sound==Instrument::Physical ? SampleProtocol::kFrames : 0;
}
constexpr uint16_t kPreviewNoteId=533; // Beyond the 133 x four physical tone IDs.
constexpr uint16_t kTimingNoteId=534;
// In a Pressure event's `reserved`: part of the note's landing, the depth its
// strike arrives at: its first real pressure and
// any deeper value in the next kLandingMs. It travels with a note's priority
// instead of a continuous control's pacing, and engines take it across one
// block instead of through their step ramp.
constexpr uint16_t kLandingPressure=1;
constexpr uint32_t kLandingMs=60;  // The scanner's landing window (kHallPressureLandingFrames).
constexpr int32_t kBendLimitQ16 = 2 * 65536;
// Absolute pitch: signed Q8.24 log2(Hz), independent of MIDI note identity.
// One step = 1200/16777216 cents. The bounded wire range is 2^-16..2^16 Hz;
// individual engines impose their measured frequency limits.
constexpr int32_t kPitchScale = 1 << 24;
constexpr int32_t kLogHzLimitQ24 = 16 * kPitchScale;
constexpr double kLog2A4Hz = 8.78135971352466;
inline int32_t logHzForMidi(double note) { return MusicalPitch::logHzForMidi(note); }
inline int32_t logHzForHz(double hz) { return int32_t(std::round(std::log2(hz) * kPitchScale)); }
inline double hzForLogPitch(int32_t value) { return std::exp2(double(value) / kPitchScale); }
constexpr unsigned kPhysicalParameters = 33, kPhysicalSources = 3;
// Musical bass admission uses captured tuning plus global bend. Transient
// A Pitch Spring bend never steals another player's note.
constexpr double kPhysicalBassLogHz = 4.906890595608519;
inline bool physicalBass(double logHz,float bend=0){return logHz+double(bend)/12<kPhysicalBassLogHz;}
enum PhysicalParameter : uint8_t { Decay, Loss, Hardness, ReleaseTime,
                                  ExcitationPosition, PickupPosition, Stiffness, OutputLevel, ContactMode, Clearance, ContactMass, Gravity, StrikerResonance, ContactDamping, RightPickupPosition, StereoWidth, ContactStrength, MarbleRate, MarbleCenter, MarbleSpread, TimingRandomness, ExcitationMode, BowForce, BowSpeed, MarbleHardness, MarbleResonance, Drive, DriveCharacter, Irregularity, Preparation, PreparationPosition, ContactStart, SampleDirect };
// Exact values in the non-bow half of the existing discrete selector.
// Every other non-bow value retains the original strike. PCM takes priority.
constexpr uint16_t kFelt=0x5301, kDoubleStrike=0x5302, kScrape=0x5303, kPluck=0x5304;
// Additional contact models share the Natural bow image, controls and budget.
constexpr uint16_t kPlectrum=0xb501, kBrush=0xb502;
constexpr uint16_t kTremolo=0xb510,kReed=0xb511,kJet=0xb512,kEbow=0xb513;
// Exact selectors in the existing discrete DriveCharacter word. All other
// words select Bridge in the same three shape bins, including both midpoint encodings.
constexpr uint16_t kBridgeWarm=0xd501,kPickupWarm=kBridgeWarm+3,kPickupFuzz=kPickupWarm+5;
constexpr unsigned stringDriveModel(unsigned word){
  return word>=kBridgeWarm && word<=kPickupFuzz ? 3+word-kBridgeWarm : 3+(word*2+32767)/65535;
}
// value: On/Retune=Q8.24 log2(Hz), Bend=semitones, Route=normalized signed depth,
// Parameter=normalized U16. All are distinguished by the event kind.
// Retune pressure is a glide time in ms (0: lands at once, as before); a
// retune reaches a released note's tail as well as a held note.
constexpr uint16_t kPhysicalDefaults[kPhysicalParameters] = {56000, 9000, 36000, 24000, 24000, 12000, 14000, 21845, 0, 65535, 30000, 18000, 10000, 18000, 50000, 32768, 32768, 0, 32768, 22000, 16000, 0, 12000, 30000, 36000, 10000, 0, 0, 0, 0, 48000, 0, 65535};
constexpr int32_t kPhysicalRoutes[kPhysicalParameters][kPhysicalSources] = {
  {0, 0, 0}, {0, 0, 0}, {0, 0, 0}, {0, 0, -20800},
  {0, 0, 0}, {0, 42000, 0}, {0, 0, 0}, {0, 0, 0},
  {0, 0, 0}, {0, -50000, 0}, {0, 0, 0}, {0, 0, 0}, {0, 0, 0}, {0, 0, 0}, {0, -20000, 0}, {0, 0, 0}, {0, 0, 0}, {0, 0, 0}, {0, 0, 0}, {0, 0, 0}, {0, 0, 0}, {0, 0, 0}, {0, 0, 0}, {0, 0, 0}};
// Nonmodulatable rows are permanently zero; omit their redundant route events.
constexpr unsigned kPhysicalPresetEvents=2+4*kPhysicalParameters-12;
constexpr unsigned kControlBudget=214, kQueueCapacity=kControlBudget+32;
constexpr unsigned kTiltRoutes=2*kPhysicalParameters, kTiltPresetEvents=2+kTiltRoutes;
static_assert(kPhysicalPresetEvents<=kControlBudget,"Keep musical transition reserve");
// The controls Sync's editor leaves out for an exciter and Contact mode, a bit
// each. Their connections wait: they neither play nor cost anything until the
// control is back. Sync's idleControl (physicalRoutes.ts) lists the same ones.
constexpr uint64_t controlBits(){return 0;}
template<class... Ids> constexpr uint64_t controlBits(unsigned id,Ids... rest){return uint64_t{1}<<id|controlBits(rest...);}
constexpr unsigned contactMode(uint16_t word){return (word*8u+65535)/131070;}  // Off, Bounce, Rattle, Mute, Marbles.
constexpr uint64_t idleControls(bool bow,bool sample,unsigned contact,bool paired=false){
  return (paired?0:controlBits(PreparationPosition))|
         (bow?controlBits(Hardness,StrikerResonance,SampleDirect):
          controlBits(BowForce,BowSpeed)|(sample?controlBits(Hardness,StrikerResonance):controlBits(SampleDirect)))|
         (contact==4?0:controlBits(MarbleRate,MarbleCenter,MarbleSpread,TimingRandomness,MarbleHardness,MarbleResonance))|
         (contact&&contact<4?0:controlBits(Clearance,ContactMass,Gravity,ContactDamping))|
         (contact==3?controlBits(Gravity,ContactDamping):0)|(contact?0:controlBits(ContactStrength));
}
constexpr bool discreteParameter(unsigned id) { return id==OutputLevel || id==ContactMode || id==ExcitationMode || id==DriveCharacter || id==ContactStart; }
// Level is set in whole steps by its knob, but every source can move it.
constexpr bool routable(unsigned id) { return !discreteParameter(id) || id==OutputLevel; }
constexpr unsigned kSingleModSettings=PhysicalPitch::kSecondMod, kModSettings=PhysicalPitch::kSettings, kModRoutes=2*kPhysicalParameters;
static_assert(PhysicalPitch::kOffset==Modulators::kSettings&&PhysicalPitch::kParameters==kPhysicalParameters,"Pitch words follow the envelope and LFO");
// Envelope: attack, decay, sustain, release, delay, hold, attack curve, loop.
// LFO: rate, shape, retrigger, phase, delay, fade, unipolar, smoothing.
// Then decay and release curves. See Modulators (src/synth/modulators.h).
// Then Pitch, its ten route depths and Mod Spring's 33, the second envelope
// and LFO with their depths, and the ranges of those depths (see PhysicalPitch).
constexpr uint16_t kModDefaults[kSingleModSettings]={14000,30000,42000,34000,0,0,32768,0,30000,0,65535,0,0,0,0,0,32768,32768,32768,32768,32768,32768,32768,32768,32768,32768,32768,32768,32768,32768,32768,32768,32768,32768,32768,32768,32768,32768,32768,32768,32768,32768,32768,32768,32768,32768,32768,32768,32768,32768,32768,32768,32768,32768,32768,32768,32768,32768,32768,32768,32768,32768};
inline uint16_t defaultModSetting(unsigned id){
  if(id>=PhysicalPitch::kExtensions){
    using namespace PhysicalPitch;
    if(id==extension(PairRing)||id==extension(PairPitch))return 32768;
    if(id==extension(PairPoint))return 22937;
    if(id==kPartnerAlone)return 0;
    if(id==kPartnerPan)return kPanCentre;
    const unsigned col=(id-kExtensions-(id>kPartnerPan))%kExtStride;
    return col&&col<=kExtSources?kNeutral:0;
  }
  if(id>=PhysicalPitch::kKeyRoutes)return id<PhysicalPitch::kKeyRanges?PhysicalPitch::kNeutral:0;
  if(id>=PhysicalPitch::kContourRoutes)return id<PhysicalPitch::kContourRoutes+PhysicalPitch::kSourceCount?PhysicalPitch::kNeutral:0;
  if(id>=PhysicalPitch::kContour)return 0;
  if(id>=PhysicalPitch::kDetailRoutes)return (id-PhysicalPitch::kDetailRoutes)%PhysicalPitch::kDetailStride<PhysicalPitch::kSourceCount?PhysicalPitch::kNeutral:0;
  if(id==PhysicalPitch::kPartnerTune)return 2400;
  if(id==PhysicalPitch::kPartnerMix||id==PhysicalPitch::kPartnerTone)return 50;
  if(id<kSingleModSettings)return kModDefaults[id];
  if(id<PhysicalPitch::kSecondRoutes)return kModDefaults[id-PhysicalPitch::kSecondMod];
  if(id==PhysicalPitch::kCoarse)return PhysicalPitch::kSemitones;
  if(id>=PhysicalPitch::kCoarseRoutes&&id<PhysicalPitch::kCoarseRanges)return PhysicalPitch::kNeutral;
  if(id>=PhysicalPitch::kRanges)return 0;
  return PhysicalPitch::kNeutral;
}
inline bool validModSetting(unsigned id,int32_t value){
  using namespace PhysicalPitch;
  if(value<0||value>65535||id>=kModSettings)return false;
  if(id<Modulators::kSettings)return Modulators::validSetting(id,unsigned(value));
  if(id>=kSecondMod&&id<kSecondRoutes)return Modulators::validSetting(id-kSecondMod,unsigned(value));
  if(id>=kExtensions)return validExtension(id,unsigned(value));
  if(id>=kKeyRoutes){
    const auto allowed=[](unsigned row){return row<kKeyRows&&keyTarget(row)&&
        (row>=kPhysicalParameters||routable(row));};
    if(id<kKeyRanges)return allowed(id-kKeyRoutes)||value==kNeutral;
    for(unsigned i=0;i<8;++i){
      unsigned range=(value>>(2*i))&3;
      if(range&&(range>=Modulation::RangeCount||!allowed(8*(id-kKeyRanges)+i)))return false;
    }
    return true;
  }
  if(id>=kContourRoutes)return id<kContourRoutes+kSourceCount||validCoarseRanges(id-kContourRoutes-kSourceCount,unsigned(value));
  if(id>=kContour)return id!=kCustomBody||value<=1;
  if(id>=kDetailRoutes){
    const unsigned col=(id-kDetailRoutes)%kDetailStride;
    if(id>=detailStart(4)&&col<kSourceCount&&!PhysicalMatrix::globalSource(col))return value==kNeutral;
    return col<kSourceCount||validCoarseRanges(col-kSourceCount,unsigned(value));
  }
  if(id==kSurface)return value<=200;
  if(id==kPartnerTone||id==kPartnerMix)return value<=100;
  if(id==kPartnerTune)return value<=4800;
  if(id==kTouchNode)return value<=7;
  if(id==kPartner)return value<=4||ratio(value);
  if(id==kPickup)return value<=3;
  if(id==kCoarse)return unsigned(value)<=2*kSemitones;
  if(id>=kCoarseRanges)return validCoarseRanges(id-kCoarseRanges,unsigned(value));
  if(id>=kCoarseRoutes)return true;
  if(id>=kRanges)return validRanges(id-kRanges,unsigned(value));
  if(id>=kSecondPitch||id<kSpringRoutes)return true;
  const bool secondRoute=id>=kSecondRoutes;
  const unsigned target=secondRoute?(id-kSecondRoutes)/2:id-kSpringRoutes;
  return routable(target)||value==kNeutral;
}
// A complete modulation load is one transaction: begin, every setting and
// route that can differ from neutral, commit. Selectors never take a route,
// so those words stay neutral on both sides and are not sent.
inline bool modRouteSent(unsigned id){return routable(id);}
inline bool modSettingSent(unsigned id){return id<PhysicalPitch::kSpringRoutes||routable(id-PhysicalPitch::kSpringRoutes);}
constexpr unsigned kModPresetEvents=2+(PhysicalPitch::kContour+1)/2+(kModRoutes-8)/2;
// Physical Strings' depths are Modulation depth words, grouped on the wire and
// in stored sounds as they were added: source is the Physical source id.
inline bool validPhysicalRoute(unsigned id,unsigned source,int32_t word){
  if(id>=kPhysicalParameters||source>=9||!Modulation::validWord(word,Modulation::fromPhysical(source)))return false;
  return !word||routable(id);
}
inline bool validModRoute(unsigned id,unsigned source,int32_t word){return source<2&&validPhysicalRoute(id,source+5,word);}
inline bool validControllerRoute(unsigned id,unsigned source,int32_t word){return source<2&&validPhysicalRoute(id,source+7,word);}
// Four words per event leave the entire musical transition reserve intact.
constexpr unsigned kMatrixStart=(kModSettings+3)&~3u;
constexpr unsigned kMatrixEvents=2+(kMatrixStart+PhysicalMatrix::kWords)/4+(kModRoutes-8)/2;
static_assert(kMatrixEvents<=kControlBudget && kPhysicalParameters+1==PhysicalMatrix::kRack/PhysicalMatrix::kColumns);
inline bool validMatrixWord(unsigned i,unsigned v){
  return i<kModSettings?validModSetting(i,v):i<kMatrixStart?v==0:i<kMatrixStart+PhysicalMatrix::kWords;
}
static_assert(kModPresetEvents<=kControlBudget,"Modulation transaction must retain musical reserve");
inline float ringStretch(float value){return std::max(0.f,5.f*value-4.f);}
inline float releaseSeconds(float value) {
  return value<=.8f ? .03f+.7125f*value : .6f*std::exp(14.978661f*(value-.8f));
}
constexpr unsigned kFxCount=SynthFx::kSlots, kFxRows=SynthFx::kRows, kFxParameters=4;
// The transaction sends each value row as one FxParameter event: velocity 1,
// id the row, value its first two words (low, high), pressure the third and
// reserved the fourth. With velocity 0 the event sets one value (id is
// row * 4 + parameter). FxRoute with id kFxClearRoutes zeroes the staged
// routes, then each FxRoutePair carries two adjacent depths (the last pair of
// an odd count carries one, its second depth 0). Even a fully routed rack fits
// in one configuration batch with room for note transitions.
constexpr unsigned kVolumeSteps=16,kFxClearRoutes=0xffff,kFxPresetEvents=4+kFxRows+kVolumeSteps;
constexpr unsigned kFxRoutePairs=(SynthFx::kSources+1)/2;
static_assert(kFxPresetEvents+SynthFx::kTargets*kFxRoutePairs<kControlBudget,
              "FX transaction must retain musical reserve");
constexpr uint16_t kFilterDefaultResonance=10196;  // Q 0.5, the former floor.
struct FxRack {
  uint8_t order[kFxCount]={};
  uint16_t values[kFxRows][kFxParameters]={{20000,16000,0,0},
    {SynthFx::kRoomDefaults[0],SynthFx::kRoomDefaults[1],SynthFx::kRoomDefaults[2],SynthFx::kRoomDefaults[3]},
    {26214,35000,6000,47},{18000,22000,18000,0},{0,32768,32768,18000},{65535,kFilterDefaultResonance,65535,0},{32768,52000,0,32768},
    {SynthFx::kEqDefaults1[0],SynthFx::kEqDefaults1[1],SynthFx::kEqDefaults1[2],SynthFx::kEqDefaults1[3]},{SynthFx::kInputUnity,65535,SynthFx::kTiltBipolar,SynthFx::kTiltBipolar},
    {SynthFx::kCrusherDefaults[0],SynthFx::kCrusherDefaults[1],SynthFx::kCrusherDefaults[2],SynthFx::kCrusherDefaults[3]},
    {SynthFx::kEqDefaults2[0],SynthFx::kEqDefaults2[1],SynthFx::kEqDefaults2[2],SynthFx::kEqDefaults2[3]},
    {SynthFx::kEqDefaults3[0],SynthFx::kEqDefaults3[1],SynthFx::kEqDefaults3[2],SynthFx::kEqDefaults3[3]},
    {SynthFx::kEqDefaults4[0],SynthFx::kEqDefaults4[1],SynthFx::kEqDefaults4[2],SynthFx::kEqDefaults4[3]},
    {SynthFx::kSpringDefaults[0],SynthFx::kSpringDefaults[1],SynthFx::kSpringDefaults[2],SynthFx::kSpringDefaults[3]},
    {SynthFx::kDelayDefaults[0],SynthFx::kDelayDefaults[1],SynthFx::kDelayDefaults[2],SynthFx::kDelayDefaults[3]},
    {SynthFx::kDelayDefaults2[0],SynthFx::kDelayDefaults2[1],SynthFx::kDelayDefaults2[2],SynthFx::kDelayDefaults2[3]}};
  int32_t routes[SynthFx::kTargets][SynthFx::kSources]={};
  uint16_t steps[kVolumeSteps]={65535,0,65535,0,65535,0,65535,0,65535,0,65535,0,65535,0,65535,0};
};
// The order packs one slot per four bits, first slot lowest.
inline uint32_t fxOrder(const FxRack& f) { uint32_t bits=0;for(unsigned i=0;i<kFxCount;++i)bits|=uint32_t(f.order[i])<<(SynthFx::kOrderBits*i);return bits; }
constexpr uint32_t fxOrderBits(unsigned a=0,unsigned b=0,unsigned c=0,unsigned d=0,unsigned e=0,unsigned f=0,unsigned g=0,unsigned h=0) {
  return a|b<<4|c<<8|d<<12|e<<16|f<<20|g<<24|uint32_t(h)<<28;
}
inline bool validFxOrder(uint32_t bits) { unsigned seen=0;bool ended=false;for(unsigned i=0;i<kFxCount;++i){unsigned id=(bits>>(SynthFx::kOrderBits*i))&15;if(id>SynthFx::kEffects || (id && (ended || (seen&(1<<id)))))return false;if(!id)ended=true;seen|=1<<id;}return true; }
// Discrete values: distortion character, step pattern, filter mode, ensemble
// voices (0: two, 1: four), the two tilt polarities, the bypass bits, Mod
// Spring's input and direction, and the delay's Sync switch and mode.
inline bool validFxValues(const FxRack& f) { return f.values[SynthFx::kEqRow4][SynthFx::kBypass]<(1u<<SynthFx::kEffects)&&f.values[SynthFx::kEqRow4][SynthFx::kSpringDirection]<ModSpring::DirectionCount&&f.values[SynthFx::kSpringRow][SynthFx::kSpringInput]<ModSpring::InputCount&&f.values[0][2]<=4&&f.values[2][3]<=127&&f.values[5][3]<=2&&f.values[6][2]<=1&&f.values[SynthFx::kShared][SynthFx::kTiltX]<=SynthFx::kTiltNegative&&f.values[SynthFx::kShared][SynthFx::kTiltY]<=SynthFx::kTiltNegative&&f.values[SynthFx::kDelayRow2][SynthFx::kDelaySync]<=1&&f.values[SynthFx::kDelayRow2][SynthFx::kDelayMode]<SynthFx::kDelayModes; }
struct Event {
  uint32_t generation = 0, timestamp_us = 0;
  int32_t value = 0;
  uint16_t id = 0, pressure = 0;
  uint8_t kind = 0, velocity = 0;
  uint16_t reserved = 0;
};
inline Event fxRowEvent(const FxRack& f,unsigned row){Event e;e.kind=FxParameter;e.velocity=1;e.id=uint16_t(row);e.value=int32_t(uint32_t(f.values[row][0])|uint32_t(f.values[row][1])<<16);e.pressure=f.values[row][2];e.reserved=f.values[row][3];return e;}
inline void fxValuesApply(FxRack& f,const Event& e){
  if(!e.velocity){f.values[e.id/kFxParameters][e.id%kFxParameters]=uint16_t(e.value);return;}
  auto* v=f.values[e.id];v[0]=uint16_t(uint32_t(e.value));v[1]=uint16_t(uint32_t(e.value)>>16);v[2]=e.pressure;v[3]=e.reserved;
}
inline unsigned samplerKey(const Event& e){const unsigned key=e.reserved&~kPianoKeyTracking;return key?(key-1)%133:65535;}
constexpr unsigned kFrameEvents=8;
struct Frame {
  uint32_t magic = kMagic, session = 0, sequence = 0;
  uint16_t count = 0, fault = 0;
  Event events[kFrameEvents];
  uint32_t controlPeriodUs = 0, crc = 0;
};
static_assert(sizeof(Event) == 20 && sizeof(Frame) == 184, "SPI layout changed");
inline void seal(Frame& f) { f.crc = AudioUpdateProtocol::crc32(&f, offsetof(Frame, crc)); }
inline bool valid(const Frame& f) {
  if (f.magic != kMagic || f.count > kFrameEvents || (f.controlPeriodUs && f.controlPeriodUs!=5000 && f.controlPeriodUs!=10000 && f.controlPeriodUs!=20000) ||
      f.crc != AudioUpdateProtocol::crc32(&f, offsetof(Frame, crc))) return false;
  for (unsigned i = 0; i < f.count; ++i) {
    const auto& e = f.events[i];
    const bool pianoKey=(e.kind==On||e.kind==Off)&&e.reserved>kPianoKeyTracking&&e.reserved<=kPianoKeyTracking+133;
    const bool noteKey=(e.kind==On&&e.reserved<=266)||pianoKey;
    if ((e.reserved && !(noteKey||(e.kind==SamplerProgress&&e.reserved==1)||e.kind==FxParameter||(e.kind==Pressure&&e.reserved==kLandingPressure))) || e.kind < On || e.kind > LeaseHold || e.velocity > 127) return false;
    if(pianoKey&&(!e.id||!e.generation))return false;
    if(e.kind==KeyDamper&&(!e.id||e.id>133||e.generation||e.value||e.velocity))return false;
    if(e.kind>=TuningBegin&&e.kind<=TuningCommit){
      if(!e.generation||e.pressure||e.velocity)return false;
      if(e.kind==TuningBegin){const float root=SynthTuning::number(uint32_t(e.value)),period=SynthTuning::number(e.timestamp_us);if(!e.id||e.id>SynthTuning::kMaxSteps||!std::isfinite(root)||std::fabs(root)>256||!std::isfinite(period)||period<=0)return false;}
      else if(e.kind==TuningData){if(e.id>=SynthTuning::kMaxSteps||e.timestamp_us||!std::isfinite(SynthTuning::number(uint32_t(e.value))))return false;}
      else if(e.id||e.timestamp_us)return false;
    }
    if (e.kind==Quiesce && (f.count!=1 || f.controlPeriodUs || e.timestamp_us ||
        !knownInstrument(e.id) || !warmSelector(Instrument(e.id),uint32_t(e.value)) ||
        !SampleProtocol::Identity{e.pressure,e.generation}.valid(e.velocity?0:exciterCapacity(Instrument(e.id))) ||
        (Instrument(e.id)==Instrument::Wavetable&&e.pressure==1) ||
        (e.velocity && (e.velocity!=kPresetRecall || (Instrument(e.id)!=Instrument::Sampler &&
         (!presetInstrument(Instrument(e.id)) || e.value)))))) return false;
    if ((e.kind==Quiesced || e.kind==Activate) && (e.id || e.generation || e.timestamp_us || e.value ||
        e.pressure || e.velocity>(e.kind==Quiesced?1:0) || (e.kind==Quiesced)!=(f.controlPeriodUs!=0))) return false;
    if(e.kind==AttackRequest&&(!e.generation||!e.velocity||e.velocity>64||e.pressure<2||e.pressure>WavetableSynth::kAttackWords||e.id>e.pressure||e.velocity>e.pressure-e.id||e.timestamp_us))return false;
    if(e.kind==CatalogRequest&&(!e.generation||!LibraryQuery::valid(e.id)||e.timestamp_us||e.value||e.pressure||e.velocity))return false;
    if(e.kind==AssetRequest&&(!e.generation||(e.velocity&1)>1||(e.velocity>>1)<1||(e.velocity>>1)>2||e.id>=384||e.timestamp_us||(!e.value&&e.pressure)))return false;
    if(e.kind==AttackShapeRequest&&(!e.generation||e.id>3||e.timestamp_us||e.velocity||
       (e.id<3?(e.value||e.pressure):((e.pressure&0x3fff)<2||(e.pressure&0x3fff)>WavetableSynth::kAttackWords))))return false;
    if(e.kind==ShapeRequest&&(!e.generation||e.id>kShapeTable-kShapeFrames||e.id%kShapeFrames||e.timestamp_us||e.pressure||e.velocity))return false;
    if(e.kind==CatalogData&&(!e.generation||e.velocity>12||(e.velocity==12&&(e.id||e.pressure||e.timestamp_us||e.value<=0||e.value>255))))return false;
    if(e.kind==OutputGain&&(e.id||e.generation||e.pressure||e.velocity||e.value<0||e.value>12))return false;
    if(e.kind==LeaseHold&&(&e!=f.events||e.id||e.generation||e.pressure||e.velocity||e.timestamp_us||e.value))return false;
    if(e.kind==LfoTempo&&(e.id||e.generation||(e.pressure&&(e.pressure<400||e.pressure>2400))||e.velocity||e.timestamp_us||e.value<0||e.value>50000))return false;
    if(e.kind==OutputFade&&(e.id||e.generation||e.pressure||e.velocity||e.timestamp_us||e.value<0||e.value>kOutputFadeMaxMs))return false;
    if(e.kind==SamplerProgress&&(e.timestamp_us>3||e.pressure>(e.reserved?Sampler::kAssets:Sampler::kResidentAssets)||e.id>e.pressure||e.velocity>Sampler::kHeld||e.value<0||uint32_t(e.value)>e.generation||e.generation>0x40000000u||(e.timestamp_us==2&&(e.id!=e.pressure||!e.id||!e.velocity))))return false;
    if(e.kind==SamplerProgress&&((!e.timestamp_us&&(e.id||e.pressure||e.velocity||e.value||e.generation))||((e.timestamp_us==1||e.timestamp_us==3)&&(!e.pressure||!e.velocity||e.velocity>4))||(e.timestamp_us==2&&uint32_t(e.value)!=e.generation)))return false;
    if(e.kind>=SampleBegin && e.kind<=SampleLoop && (e.generation||(e.kind!=SampleLoop&&e.velocity)||(e.pressure&&e.kind!=SampleConfig)))return false;
    if(e.kind>=EngineBegin && e.kind<=EngineCommit && (e.generation || e.pressure || e.velocity || (e.kind==EngineBegin ? (e.id!=WavetableSynth::kEngine||(e.value&&(e.id!=WavetableSynth::kEngine||e.value<int(WavetableSynth::kLegacyWords)||e.value>int(WavetableSynth::kWords)||(e.value-WavetableSynth::kEdits)%2))) : e.kind==EngineWord ? (e.id>=kEngineWords||e.value<0||e.value>=int(WavetableSynth::kRouteKeyEnd)) : (e.id||e.value))))return false;
    if(e.kind==ChargeBudget&&((e.id&&!ListeningLevels::valid(e.id))||e.generation||e.pressure||e.velocity||!AutomaticCharge::valid(e.value)))return false;
    // BatteryInput carries the gauge's signed CRATE in pressure and both codec levels in id.
    if(e.kind==BatteryInput&&((e.id&&!ListeningLevels::valid(e.id))||e.generation||e.velocity||!BatteryStatus::valid(uint32_t(e.value))))return false;
    if(e.kind==PlaybackReady&&(e.id||e.pressure||e.velocity>1||
        (!e.velocity&&(e.timestamp_us||e.generation))||(!e.generation&&e.value)))return false;
    if(e.kind==VoiceLimit)return false;  // Retired with the Juno/DX7 expanded voice counts.
    if(e.kind==EngineEdit&&(e.id>=kEngineEdits||e.value<0||e.value>65535||e.generation||e.pressure||e.velocity))return false;
    if(e.kind==EngineRoute&&(e.id>=kEngineRoutes||e.value<-65536||e.value>65536||e.generation||e.velocity>=Modulation::RangeCount))return false;
    if(e.kind==SampleLoop && !SampleProtocol::validLoop({e.id,uint16_t(e.value),uint16_t(uint32_t(e.value)>>16),e.velocity},SampleProtocol::kFrames))return false;
    if(e.kind==SampleBegin && e.id>SampleProtocol::kFrames)return false;
    if(e.kind==SampleData && e.id>=SampleProtocol::kFrames)return false;
    if(e.kind==SampleCommit && (e.id||e.value))return false;
    if(e.kind==SampleConfig && (e.id>1||e.value<0||e.value>65535||e.velocity))return false;
    if(e.kind==FxRoute && (e.id==kFxClearRoutes ? e.velocity||e.generation||e.pressure||e.value : e.id>=SynthFx::kTargets || e.velocity>=SynthFx::kSources || e.generation || e.pressure || !Modulation::validWord(e.value,SynthFx::sourceOf(e.velocity))))return false;
    if(e.kind==FxRoutePair && (e.id>=SynthFx::kTargets||e.velocity>=kFxRoutePairs||e.pressure||e.timestamp_us||
        !Modulation::validWord(e.value,SynthFx::sourceOf(2*e.velocity))||e.generation>uint32_t(Modulation::kWordLimit+65536)||
        (2*e.velocity+1>=SynthFx::kSources?e.generation!=65536:!Modulation::validWord(int32_t(e.generation)-65536,SynthFx::sourceOf(2*e.velocity+1)))))return false;
    if(e.kind==FxStep && (e.id>=kVolumeSteps || e.generation || e.value<0 || e.value>65535))return false;
    if(e.kind==MatrixWords&&(e.pressure||e.velocity||e.timestamp_us||e.id%4||
       !validMatrixWord(e.id,uint16_t(e.value))||!validMatrixWord(e.id+1,uint32_t(e.value)>>16)||
       !validMatrixWord(e.id+2,uint16_t(e.generation))||!validMatrixWord(e.id+3,e.generation>>16)))return false;
    if(e.kind==ModSettingsPair&&(e.generation||e.pressure||e.velocity||e.timestamp_us||e.id%2||
       !validModSetting(e.id,uint32_t(e.value)&65535)||!validMatrixWord(e.id+1,uint32_t(e.value)>>16)))return false;
    if(e.kind==ModSetting && (e.generation || !validModSetting(e.id,e.value)))return false;
    if(e.kind==ModRoutePair&&(e.generation>uint32_t(Modulation::kWordLimit+65536)||e.pressure||e.velocity||e.timestamp_us||
       !validModRoute(e.id,0,e.value)||!validModRoute(e.id,1,int32_t(e.generation)-65536)))return false;
    if(e.kind==ModRoute && (e.generation || !validModRoute(e.id,e.velocity,e.value)))return false;
    if (e.kind == On || e.kind == Off || e.kind == Pressure || e.kind == Retune || e.kind == Legato) {
      if (!e.id || e.id > kTimingNoteId || !e.generation ||
          (e.id==kTimingNoteId&&(e.kind!=On&&e.kind!=Off))) return false;
    }
    if ((e.kind == On || e.kind == Retune || e.kind == Legato) &&
        (e.value < -kLogHzLimitQ24 || e.value > kLogHzLimitQ24)) return false;
    if ((e.kind == On||e.kind == Legato) && !e.velocity) return false;
    if (e.kind == Bend && (e.id || e.generation || e.value < -kBendLimitQ16 || e.value > kBendLimitQ16)) return false;
    if (e.kind == Parameter && (e.id >= kPhysicalParameters || e.generation || e.value < 0 || e.value > 65535)) return false;
    if (e.kind == Route && (e.id >= kPhysicalParameters || e.generation || e.velocity >= kPhysicalSources || !validPhysicalRoute(e.id, e.velocity, e.value))) return false;
    // Metronome: velocity is gain, id 0/1 is regular/accent pitch.
    if(e.kind==Metronome&&(e.id>1||e.generation||e.pressure||e.value))return false;
    // Sustain can include a 16-bit pedal position plus one. Zero is the switch event.
    if(e.kind==PerformanceInput && (e.id>1 || e.generation || e.velocity>2 || (e.timestamp_us&&(e.velocity!=1||e.timestamp_us>65536)) || e.value< -32767 || e.value>32767))return false;
    if(MonoSynth::Config mono;e.kind==MonoConfig && (e.generation||e.pressure||e.velocity||!MonoSynth::Config::read(e.id,e.value,mono)))return false;
    if(e.kind==ControllerRoute && (e.generation || e.pressure || !validControllerRoute(e.id,e.velocity,e.value)))return false;
    if(e.kind==JoystickInput && (e.id>4095 || e.pressure>4095 || e.velocity>1 || (uint32_t(e.value)&0xf000f000u)))return false;
    if(e.kind==Tilt && (e.id || e.generation || e.value < -32767 || e.value > 32767 || e.pressure>65534))return false;
    if(e.kind==Rock && (e.id || e.generation || e.velocity || e.pressure || e.value < -32767 || e.value > 32767))return false;
    if(e.kind==TiltRoute && (e.id>=kPhysicalParameters || e.generation || e.velocity>1 || !validPhysicalRoute(e.id,e.velocity+3,e.value)))return false;
    if(e.kind==FxOrder && (e.id || e.generation || !validFxOrder(uint32_t(e.value))))return false;
    if(e.kind==FxParameter && (e.generation || (e.velocity ? e.velocity!=1||e.id>=kFxRows : e.id>=kFxRows*kFxParameters||e.value<0||e.value>65535||e.reserved)))return false;
    if((e.kind==FxBegin || e.kind==FxCommit) && (e.id || e.generation || e.value))return false;
    if ((e.kind == PresetBegin || e.kind == PresetCommit) && (e.id || e.generation || e.value)) return false;
  }
  return true;
}
// Core-0-only queue. Pressure is expendable; transition overflow flushes the
// queue and schedules panic, never silently loses a release behind note-ons.
struct TimedEvent { Event event; uint32_t receivedUs=0; };
// Rare note-edge prioritization is bounded; ordinary FIFO and coalescing stay
// O(1)/bounded scans. Preset/FX/configuration fences preserve causal ordering.
template<bool timed=false,unsigned capacity=kQueueCapacity,unsigned controlLimit=kControlBudget>
struct EventQueue {
  using Stored=std::conditional_t<timed,TimedEvent,Event>;
  Stored events[capacity];
  unsigned read=0,count=0,transitions=0;
  uint32_t overflows=0,coalesced=0;
  static Event& value(Stored& s){if constexpr(timed)return s.event;else return s;}
  void assign(unsigned index,const Event& e,uint32_t receivedUs){value(events[index])=e;if constexpr(timed)events[index].receivedUs=receivedUs;}
  static bool transition(const Event& e){return e.kind==On||e.kind==Off||e.kind==Panic||e.kind==Legato||(e.kind==Pressure&&e.reserved==kLandingPressure);}
  void clear(){read=count=transitions=0;}
  void panic(){clear();Event e;e.kind=Panic;assign(0,e,0);count=transitions=1;}
  void erase(unsigned offset){if(transition(value(events[(read+offset)%capacity])))--transitions;for(unsigned i=offset+1;i<count;++i)events[(read+i-1)%capacity]=events[(read+i)%capacity];--count;}
  // A pre-reserved configuration transaction emits unique fields in order.
  // Searching the pending queue to coalesce each field is unnecessary O(n^2).
  bool pushOrdered(const Event& e,uint32_t receivedUs=0){
    if(e.kind!=Parameter && e.kind!=Route && e.kind!=TiltRoute && e.kind!=ModSetting && e.kind!=MatrixWords && e.kind!=ModSettingsPair && e.kind!=ModRoute && e.kind!=ModRoutePair && e.kind!=ControllerRoute && e.kind!=PresetBegin && e.kind!=PresetCommit && e.kind!=FxBegin && e.kind!=FxParameter && e.kind!=FxOrder && e.kind!=FxCommit && e.kind!=FxStep && e.kind!=FxRoute && e.kind!=FxRoutePair && e.kind!=SampleBegin && e.kind!=SampleData && e.kind!=SampleCommit && e.kind!=SampleConfig && e.kind!=SampleLoop && e.kind!=EngineBegin && e.kind!=EngineWord && e.kind!=EngineCommit && e.kind!=EngineEdit && e.kind!=EngineRoute && e.kind!=TuningBegin && e.kind!=TuningData && e.kind!=TuningCommit)return false;
    if(count>=controlLimit)return false;
    assign((read+count++)%capacity,e,receivedUs);return true;
  }
  bool push(const Event& e,uint32_t receivedUs=0){
    if(e.kind==Panic){clear();assign(0,e,receivedUs);count=transitions=1;return true;}
    if(e.kind==Off)for(unsigned i=count;i;--i){const auto& old=value(events[(read+i-1)%capacity]);if(old.kind==Pressure&&old.id==e.id&&old.generation==e.generation){erase(i-1);++coalesced;}} // A retune still reaches the tail.
    if((e.kind>=Retune&&e.kind!=Legato)||e.kind==Pressure){
      for(unsigned i=count;e.kind!=PresetBegin&&e.kind!=PresetCommit&&e.kind!=FxBegin&&e.kind!=FxCommit&&e.kind!=EngineBegin&&e.kind!=EngineCommit&&e.kind!=TuningBegin&&e.kind!=TuningCommit&&i;--i){
        unsigned index=(read+i-1)%capacity;auto& old=value(events[index]);
        if((e.kind==PerformanceInput&&old.kind==PerformanceInput&&e.id!=old.id)||old.kind==On||old.kind==Off||old.kind==Panic||old.kind==Legato||old.kind==MonoConfig||old.kind==PresetBegin||old.kind==PresetCommit||old.kind==FxBegin||old.kind==FxCommit||old.kind==EngineBegin||old.kind==EngineCommit||old.kind==TuningBegin||old.kind==TuningCommit)break;
        if(old.kind==e.kind&&old.id==e.id&&old.generation==e.generation&&((e.kind!=Route&&e.kind!=TiltRoute&&e.kind!=ModRoute&&e.kind!=ControllerRoute&&e.kind!=FxRoute&&e.kind!=FxParameter)||old.velocity==e.velocity)){const uint16_t glide=e.kind==Retune?std::max(old.pressure,e.pressure):e.pressure;const bool was=transition(old);assign(index,e,receivedUs);value(events[index]).pressure=glide;if(was)value(events[index]).reserved=kLandingPressure;else transitions+=transition(e);/* A landing stays one when a later value merges into it. */++coalesced;return true;} // Drift return merged into a new reading keeps its glide.
      }
      if(count>=controlLimit&&!transition(e))return false;
    }
    if(count==capacity){++overflows;panic();return false;}
    assign((read+count++)%capacity,e,receivedUs);transitions+=transition(e);return true;
  }
  unsigned priorityOffset(){
    if(!transitions)return 0;
    for(unsigned i=0;i<count;++i){const auto& queued=value(events[(read+i)%capacity]);const auto kind=queued.kind;
      if(transition(queued))return i;
      if(kind!=Pressure&&kind!=Retune&&kind!=Bend&&kind!=Tilt&&kind!=Rock&&kind!=KeyDamper)break;
    }
    return 0;
  }
  bool pop(Event& e,uint32_t* receivedUs=nullptr){if(!count)return false;const auto& s=events[read];e=value(events[read]);if(transition(e))--transitions;if constexpr(timed){if(receivedUs)*receivedUs=s.receivedUs;}read=(read+1)%capacity;--count;return true;}
  bool popPriority(Event& e,uint32_t* receivedUs=nullptr){if(!count)return false;unsigned offset=priorityOffset();if(!offset)return pop(e,receivedUs);unsigned index=(read+offset)%capacity;e=value(events[index]);if constexpr(timed){if(receivedUs)*receivedUs=events[index].receivedUs;}erase(offset);return true;}
  uint8_t nextKind(){return count?value(events[(read+priorityOffset())%capacity]).kind:0;}
};
using Queue=EventQueue<>;
using TimedQueue=EventQueue<true,192,160>;
}
