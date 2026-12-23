#pragma once
#include <algorithm>
#include <cstdint>
#include <cstring>
#include <cmath>
#include "fx_rack.h"
#include "modulators.h"
#include "modulation.h"

// Wavetable instrument patch: normalized U16 parameters, two envelope/LFO
// source configurations in the shared Modulators layout (Modulators::
// Config::resolve), and sparse source -> parameter routes. Shared by audio,
// main and Sync over the generic engine transport.
namespace WavetableSynth {
enum Parameter : uint8_t {
  Frame, FrameSpread, Unison, Detune, Width, WarpMode, WarpAmount, WarpBias, Brightness,
  Noise, Transient, TransientShape, Sub, SubReserved, SubShape,
  Cutoff, Resonance, FilterMode, KeyTrack, FilterStereo,
  AmpAttack, AmpDecay, AmpSustain, AmpRelease,
  Resonator, ResonatorMix, ResonatorTune, ResonatorDecay,
  Level, Osc2Frame, EdgeBlend, PhaseMode, TableLow, TableHigh,
  AmpAttackCurve, AmpDecayCurve, AmpReleaseCurve,
  Coarse, Fine, SubCoarse, SubFine,
  Osc2Shape, Osc2Level, Osc2Coarse, Osc2Fine, PhaseMod,
  CarrierReserved, CarrierRatioNum, CarrierRatioDen, SubRatioNum, SubRatioDen,
  Osc2Reserved, Osc2RatioNum, Osc2RatioDen,
  UnisonMode, BeatRate, FilterGain, UnisonReserved2, UnisonReserved3, UnisonReserved4,
  BodyLevel, NaturalTuned, BodyMotion, BodyAir,
  Partial1Reserved, Partial1Interval, Partial1Num, Partial1Den, Partial1Level, Partial1Decay, Partial1Pan,
  Partial2Reserved, Partial2Interval, Partial2Num, Partial2Den, Partial2Level, Partial2Decay, Partial2Pan,
  Partial3Reserved, Partial3Interval, Partial3Num, Partial3Den, Partial3Level, Partial3Decay, Partial3Pan,
  Partial4Reserved, Partial4Interval, Partial4Num, Partial4Den, Partial4Level, Partial4Decay, Partial4Pan,
  AttackFrames, AttackCrcLow, AttackCrcHigh, AttackPitch, AttackPlayback,
  DriveMode, Drive, FilterBypass,
  Osc1Level, AmpVelocity,
  // Drawn curves: a node count (and the start, see curveCount), then eight nodes of x, y and the bend of the
  // segment that ends there.
  WarpCurve, WarpCurveLast = WarpCurve + 24, DriveCurve, DriveCurveLast = DriveCurve + 24,
  // Schema 19: which part of the attack recording plays and how. Start and
  // length are fractions of the recording; the fades are fractions of the part
  // that plays, in the order it plays; Reverse plays that part backwards. The
  // defaults play the whole recording as stored. The reserved word stays zero
  // (six words keep the stored record's later fields aligned).
  AttackStart, AttackLength, AttackFadeIn, AttackFadeOut, AttackReverse, AttackGain,
  ParameterCount
};
constexpr unsigned kCurveNodes = 8, kCurveWords = 1 + 3 * kCurveNodes;
static_assert(WarpCurveLast - WarpCurve + 1 == kCurveWords && AttackStart == DriveCurve + kCurveWords && ParameterCount == AttackStart + 6, "Curve and attack words");
constexpr uint16_t kDefaultOsc1Level = 65535, kDefaultAmpVelocity = 65535;
constexpr unsigned kParameters = ParameterCount, kModSettings = Modulators::kSettings;
constexpr unsigned kLegacyRoutes = 16;
// Route slots a sound can hold: storage, not the limit players meet, which is
// the DSP estimate. Every slot costs static SRAM on both processors and two
// bytes of the audio engine's workspace. Room for everything the estimate
// could admit (317 slots) left the audio engine a heap page short whenever a
// sound had an attack sample, so Wavetable often failed to start.
constexpr unsigned kRoutes=64;
// Sources follow Physical Strings ordering, extended with a second envelope/LFO.
// SourceCount remains the unused marker in stored sounds.
using Modulation::Source;
using Modulation::Velocity;using Modulation::Pressure;using Modulation::ReleaseVelocity;using Modulation::TiltX;using Modulation::TiltY;
using Modulation::Envelope1;using Modulation::Lfo1;using Modulation::Envelope2;using Modulation::Lfo2;using Modulation::Joystick;using Modulation::Pedal;
using Modulation::SourceCount;using Modulation::Spring;using Modulation::KeyTracking;using Modulation::SourceEnd;
// Note pitch in octaves relative to A4, read as a place in the MIDI range: 0 at
// note 0, 1 at note 127, however the tuning divides its period.
inline float keyTracking(float pitch){return std::clamp((69.f+12.f*pitch)*(1.f/127.f),0.f,1.f);}
constexpr const char* kNames[kParameters] = {
  "frame", "spread", "unison", "detune", "width", "warp", "warp_amount", "warp_bias", "brightness",
  "noise", "transient", "transient_shape", "sub", "sub_reserved", "sub_shape",
  "cutoff", "resonance", "filter_mode", "keytrack", "filter_stereo",
  "attack", "decay", "sustain", "release",
  "resonator", "resonator_mix", "resonator_tune", "resonator_decay",
  "level", "osc2_frame", "edge_blend", "phase_mode", "table_low", "table_high",
  "attack_curve", "decay_curve", "release_curve",
  "coarse", "fine", "sub_coarse", "sub_fine",
  "osc2_shape", "osc2_level", "osc2_coarse", "osc2_fine", "phase_mod",
  "carrier_reserved", "carrier_ratio_num", "carrier_ratio_den", "sub_ratio_num", "sub_ratio_den",
  "osc2_reserved", "osc2_ratio_num", "osc2_ratio_den",
  "unison_mode", "beat_rate", "filter_gain", "unison_reserved2", "unison_reserved3", "unison_reserved4",
  "body_level", "natural_tuned", "body_motion", "body_air",
  "partial1_reserved", "partial1_interval", "partial1_num", "partial1_den", "partial1_level", "partial1_decay", "partial1_pan",
  "partial2_reserved", "partial2_interval", "partial2_num", "partial2_den", "partial2_level", "partial2_decay", "partial2_pan",
  "partial3_reserved", "partial3_interval", "partial3_num", "partial3_den", "partial3_level", "partial3_decay", "partial3_pan",
  "partial4_reserved", "partial4_interval", "partial4_num", "partial4_den", "partial4_level", "partial4_decay", "partial4_pan",
  "attack_frames", "attack_crc_low", "attack_crc_high", "attack_pitch", "attack_playback",
  "drive_mode", "drive", "filter_bypass", "osc1_level", "amp_velocity"};
// Every pitched layer is a ratio of the played note plus a cents offset, so a
// sound keeps its intervals in every tuning. Reserved words held the retired
// interval units and unison stack (schema 11) and stay zero.
enum UnisonChoice : uint8_t { UnisonCents, UnisonBeats };
enum BodyMovement : uint8_t { BodyContinuous, BodySnapped, BodyCrossfade, BodyLevels };
constexpr unsigned kPartials=4,kPartialWords=7;
inline bool partial(unsigned id){return id>=Partial1Reserved&&id<AttackFrames;}
inline unsigned partialField(unsigned id){return (id-Partial1Reserved)%kPartialWords;}
inline bool curveWord(unsigned id){return id>=WarpCurve&&id<AttackStart;}
inline bool attackSetting(unsigned id){return id>=AttackStart&&id<=AttackGain;}
inline bool reserved(unsigned id){return id==SubReserved||id==CarrierReserved||id==Osc2Reserved||(id>=UnisonReserved2&&id<=UnisonReserved4)||(partial(id)&&partialField(id)==0);}
inline bool ratioWord(unsigned id){return id==CarrierRatioNum||id==CarrierRatioDen||id==SubRatioNum||id==SubRatioDen||id==Osc2RatioNum||id==Osc2RatioDen||(partial(id)&&(partialField(id)==2||partialField(id)==3));}
// Discrete selectors choose the nearest option (0 .. options-1).
constexpr unsigned options(unsigned id) {
  return id==AttackReverse ? 2 : id==BodyMotion ? 4 : id==UnisonMode ? 2 : id == Unison ? 7 : id == WarpMode ? 8 : id == DriveMode ? 5 : id == FilterBypass ? 2 : id == AttackPlayback ? 2 : id == TransientShape ? 4 : id == SubShape ? 4 :
         id == PhaseMode ? 3 : id == FilterMode ? 8 : id == Resonator ? 4 : id == Osc2Shape ? 6 : 0;
}
constexpr bool discrete(unsigned id) { return options(id) != 0; }
// Filter modes in the order the selector offers them: low-pass, notch, bell,
// band-pass, hollow, high shelf, low shelf, high-pass.
enum FilterChoice : uint8_t { FilterLow, FilterBand, FilterHigh, FilterNotch, FilterBell, FilterHollow, FilterHighShelf, FilterLowShelf };
#if defined(__arm__) && defined(ARDUINO)
__attribute__((section(".time_critical.wavetable_filter_slots")))
#endif
inline constexpr uint8_t filterFromSlot[] = {0, 3, 4, 1, 5, 6, 7, 2};
constexpr unsigned filterToSlot[] = {0, 3, 7, 1, 2, 4, 5, 6};
// Bell and shelf amount: 12 dB of boost or cut around 32768. The default is
// the +9.5 dB the bell had before the amount could be set.
constexpr uint16_t kFilterGainCentre = 32768, kDefaultFilterGain = 58735;
constexpr float kFilterGainOctaves = 2.f;
inline float filterGain(float normalized) { return std::exp2(kFilterGainOctaves * std::clamp(2 * normalized - 1, -1.f, 1.f)); }
constexpr uint16_t kOsc2IndependentTable = 65533, kOsc2LinkedTable = 65534;
inline unsigned option(unsigned id, uint16_t value) {
  // Original five normalized shapes keep their selector words.
  if (id == Osc2Shape) return (value == kOsc2LinkedTable || value == kOsc2IndependentTable) ? 5 : (unsigned(value) * 4 + 32767) / 65535;
  const unsigned n = options(id);
  const unsigned slot = n < 2 ? 0 : (unsigned(value) * (n - 1) + 32767) / 65535;
  return id == FilterMode ? filterFromSlot[slot] : slot;
}
inline uint16_t optionValue(unsigned id, unsigned choice) {
  const unsigned n = options(id);
  if (choice >= n || n < 2) return 0;
  if (id == Osc2Shape) return choice == 5 ? kOsc2LinkedTable : uint16_t(choice * 65535u / 4);
  const unsigned slot = id == FilterMode ? filterToSlot[choice] : choice;
  return uint16_t(slot * 65535u / (n - 1));
}
// Bend, Squeeze, Mirror and Custom remap the phase through a curve by Warp
// amount; Duty (shown as PWM) and Sync have their own kernels. Schema 14 had
// None, Fold, Poly, Duty and Sync.
enum WarpChoice : uint8_t { WarpNone, WarpBendUp, WarpBendDown, WarpSqueeze, WarpMirror, WarpDuty, WarpSync, WarpCustom };
constexpr bool warpCurved(unsigned warp) { return (warp >= WarpBendUp && warp <= WarpMirror) || warp == WarpCustom; }
enum SubChoice : uint8_t { SubSine, SubTriangle, SubSquare, SubSaw };
// An open low-pass at or below Q 0.5 is bypassed: the first sixth of the
// resonance scale.
constexpr uint16_t kOpenResonance = 10486, kDefaultResonance = 27446;
// Stereo filter offset: 32768 is centred; full scale moves the right cutoff one
// octave up and the left one octave down (reversed below centre).
constexpr float kFilterStereoOctaves = 1.f;
// Per-voice drive ahead of the filter: pre-gain 2^(4 Drive), level-matched.
enum DriveChoice : uint8_t { DriveOff, DriveSoft, DriveHard, DriveFold, DriveCustom };
enum ResonatorChoice : uint8_t { ResonatorOff, ResonatorBell, ResonatorMarimba, ResonatorCustom };
enum Osc2Choice : uint8_t { Osc2Sine, Osc2Triangle, Osc2Saw, Osc2Square, Osc2Noise, Osc2Table };

// A bypassed route keeps its depth and its modifiers but moves nothing and
// costs nothing, so a player can compare the sound with and without it.
struct Route {
  uint32_t source:4;
  uint32_t destination:8;
  int32_t depth:18;
  uint32_t bypassed:1;
  uint32_t reserved:1;
  constexpr Route(unsigned source=SourceCount,unsigned destination=0,int32_t depth=0,bool bypassed=false)
      : source(source), destination(destination), depth(depth), bypassed(bypassed), reserved(0) {}
};
static_assert(SourceEnd<=16 && kParameters<=256 && sizeof(Route)==4);
// A route that moves its destination.
inline bool routeActive(const Route& r){return r.source!=SourceCount&&r.depth&&!r.bypassed;}
// Modulation matrix (schema 17). A modifier scales one route's depth by
// another source, read straight or through one of the sound's drawn curves:
// at depth d > 0 the route keeps 1 - d + d*c of its depth (the source opens
// it), at d < 0 it keeps 1 - |d|*c (the source closes it), where c is the
// curved source. Depth 0, or no modifier, leaves the route as it is. Several
// modifiers on one route multiply. Curves shape a bipolar source's size and
// keep its sign.
//
// A modifier's connection is a voice route (0 .. kRoutes - 1) or a connection
// in the sound's FX rack (kRackConnection + target * SynthFx::kSources +
// source). The rack runs once a block on the global sources, so its modifiers
// read only those: tilt, LFO 1 and LFO 2 (the rack's free-running copies),
// joystick, pedal and Mod Spring. Input gain is applied in each voice, so its modifiers run there and
// may read any source.
constexpr unsigned kModifiers=16,kMatrixCurves=4;
constexpr unsigned kRackConnection=64,kConnections=kRackConnection+SynthFx::kTargets*SynthFx::kSources;
constexpr unsigned kRackInputTarget=unsigned(SynthFx::target(SynthFx::kShared*SynthFx::kParameters+SynthFx::kInputGain));
struct Modifier {
  uint32_t route:6;      // Low bits of the connection.
  uint32_t source:4;     // SourceCount when unused.
  uint32_t curve:3;      // 0 linear, else Patch::curves[curve - 1].
  uint32_t page:2;       // High bits of the connection.
  uint32_t reserved:1;
  int32_t depth:16;      // -32767..32767 is -1..1.
  constexpr Modifier(unsigned connection=0,unsigned source=SourceCount,unsigned curve=0,int32_t depth=0)
      : route(connection&63), source(source), curve(curve), page(connection>>6), reserved(0), depth(depth) {}
};
constexpr int32_t kModifierUnity=32767;
static_assert(sizeof(Modifier)==4 && kRoutes==kRackConnection && kConnections<=256 && kMatrixCurves<8);
constexpr unsigned connection(const Modifier& m){return m.route|m.page<<6;}
// The rack's index for a global source, or -1: one nibble per source, so the
// audio render reads no lookup table from flash.
constexpr uint64_t kRackSources=0xfff5f436f2f10fffull;
constexpr int rackSource(unsigned source){const unsigned v=source<16?unsigned(kRackSources>>(4*source))&15:15;return v==15?-1:int(v);}
static_assert(rackSource(TiltX)==0&&rackSource(TiltY)==1&&rackSource(Lfo1)==2&&rackSource(Joystick)==3&&rackSource(Pedal)==4&&
              rackSource(Spring)==int(SynthFx::kSpringSource)&&rackSource(Lfo2)==int(SynthFx::kLfo2Source)&&rackSource(Velocity)<0&&rackSource(Envelope2)<0&&rackSource(KeyTracking)<0,"Rack sources");
struct Patch {
  uint16_t parameters[kParameters] = {};
  uint16_t mod[2][kModSettings] = {};
  Route routes[kRoutes];
  Modifier modifiers[kModifiers];
  uint16_t curves[kMatrixCurves][kCurveWords] = {};
  // Schema 18: how each route reads its source, packed two routes a byte, low
  // nibble first: linearly (0) or through one of the matrix curves (1..4),
  // plus kReadings times its Modulation::Range. Sounds stored before ranges
  // hold only curves, which read the same.
  uint8_t routeCurves[kRoutes / 2] = {};
};
constexpr unsigned kReadings=kMatrixCurves+1;
static_assert(kReadings*Modulation::RangeCount<=16,"A curve and a range share a nibble");
inline unsigned routeReading(const Patch& p,unsigned i){return p.routeCurves[i/2]>>(4*(i&1))&15;}
inline unsigned routeCurve(const Patch& p,unsigned i){return routeReading(p,i)%kReadings;}
inline unsigned routeRange(const Patch& p,unsigned i){return routeReading(p,i)/kReadings;}
inline void setRouteReading(Patch& p,unsigned i,unsigned curve,unsigned range){uint8_t& b=p.routeCurves[i/2];const unsigned shift=4*(i&1);b=uint8_t((b&~(15u<<shift))|((curve+kReadings*range)&15)<<shift);}
inline bool modulatable(unsigned id,unsigned){return (id<TableLow||(id>=Coarse&&id<kParameters))&&!discrete(id)&&!ratioWord(id)&&!reserved(id)&&!curveWord(id)&&!(id>=AttackFrames&&id<=AttackPitch)&&!attackSetting(id);}
// A drawn curve starts at x = 0 and its last node ends it at x = 1. Its first
// word is the node count with the height it starts from above it, in 4095ths:
// zero in every curve drawn before the start could move. Each segment bends like an envelope segment (Modulators::curve). Words arrive one
// at a time while a curve is edited, so any node positions are accepted: a
// node left of the one before it is read at that node's x.
constexpr unsigned curveCount(const uint16_t* w){return w[0]&15u;}
constexpr float curveStart(const uint16_t* w){return float(w[0]>>4)*(1.f/4095.f);}
inline bool validCurve(const uint16_t* w){return curveCount(w)>=1&&curveCount(w)<=kCurveNodes;}
inline void straightCurve(uint16_t* w){for(unsigned i=0;i<kCurveWords;++i)w[i]=0;w[0]=1;w[1]=w[2]=65535;w[3]=Modulators::kLinear;}
// The four curves a sound's matrix starts with, as Sync presets them: Late,
// Early, S-curve and Threshold. Physical Strings' matrix starts with the same.
constexpr uint16_t kPresetCurves[kMatrixCurves][10]={{1,65535,65535,55705},{1,65535,65535,9831},
  {2,32768,32768,52428,65535,65535,13108},{3,29491,0,32768,36044,65535,32768,65535,65535,32768}};
inline void presetCurve(unsigned n,uint16_t* w){for(unsigned i=0;i<kCurveWords;++i)w[i]=i<10?kPresetCurves[n][i]:0;}
// y for x in 0..1.
inline float curveAt(const uint16_t* w,float x){
  float x0=0,y0=curveStart(w);const unsigned count=curveCount(w);
  for(unsigned i=0;i<count;++i){
    const float x1=i+1==count?1.f:std::max(x0,w[1+3*i]/65535.f),y1=w[2+3*i]/65535.f;
    if(x<=x1||i+1==count){const float span=x1-x0,t=span>0?std::clamp((x-x0)/span,0.f,1.f):1.f;return y0+(y1-y0)*Modulators::curve(t,Modulators::bend(w[3+3*i]));}
    x0=x1;y0=y1;
  }
  return x;
}
// A drawn curve with each stretch's end and bend factor worked out, for
// evaluating many times a block (the matrix): the same result as curveAt
// without an exponential per call. k is 0 for a straight stretch.
struct PreparedCurve { uint8_t count=1; float start=0, x[kCurveNodes]={1}, y[kCurveNodes]={1}, k[kCurveNodes]={}; };
inline void prepareCurve(PreparedCurve& c,const uint16_t* w){
  c.count=uint8_t(std::clamp<unsigned>(curveCount(w),1,kCurveNodes));c.start=curveStart(w);float x0=0;
  for(unsigned i=0;i<c.count;++i){
    const float x1=i+1==c.count?1.f:std::max(x0,w[1+3*i]/65535.f),b=Modulators::bend(w[3+3*i]);
    c.x[i]=x1;c.y[i]=w[2+3*i]/65535.f;c.k[i]=b==0?0.f:std::exp(4.f*b);x0=x1;
  }
}
inline float curveAt(const PreparedCurve& c,float x){
  float x0=0,y0=c.start;
  for(unsigned i=0;i<c.count;++i){
    const float x1=c.x[i],y1=c.y[i];
    if(x<=x1||i+1==c.count){const float span=x1-x0,t=span>0?std::clamp((x-x0)/span,0.f,1.f):1.f;return y0+(y1-y0)*(c.k[i]==0?t:t/(t+c.k[i]*(1.f-t)));}
    x0=x1;y0=y1;
  }
  return x;
}
inline bool validModSetting(unsigned id,unsigned v){return Modulators::validSetting(id,v);}
inline bool validModifier(const Modifier& m){
  if(m.reserved)return false;
  if(m.source==SourceCount)return !connection(m)&&!m.curve&&!m.depth;
  const unsigned c=connection(m);
  return m.source<SourceEnd&&m.curve<=kMatrixCurves&&m.depth>=-kModifierUnity&&c<kConnections&&
         (c<kRackConnection||(c-kRackConnection)/SynthFx::kSources==kRackInputTarget||rackSource(m.source)>=0);
}
using Modulation::curvedSource;
// The factor a modifier applies to its route's depth, for a source value read
// through its curve (curveOf gives curve n's value at x, for n >= 1).
template<class Curve> inline float modifierScale(const Modifier& m,float source,Curve curveOf){
  const float c=curvedSource(m.curve,source,curveOf),d=m.depth*(1.f/kModifierUnity);
  return 1.f+d*(c-(d>0?1.f:0.f));
}
inline float modifierScale(const Patch& p,const Modifier& m,float source){
  return modifierScale(m,source,[&](unsigned n,float x){return curveAt(p.curves[n-1],x);});
}
// The attack descriptor keeps the PCM word count in the low 14 bits. The
// upper bits describe how to interpret the same immutable PCM byte stream.
enum AttackEncoding : uint8_t { AttackMono16, AttackMono32, AttackStereo32 };
// At most 16,382 words: 512 ms mono or 256 ms stereo at 32 kHz (the 14-bit count's
// largest even value). 16 kHz Mono16 attacks from before 32 kHz keep their 4,096.
constexpr unsigned kAttackWords=16382, kLegacyAttackWords=4096, kAttackRate=32000, kLegacyAttackRate=16000;
inline unsigned attackWords(const Patch& p){return p.parameters[AttackFrames]&0x3fff;}
inline unsigned attackEncoding(const Patch& p){return p.parameters[AttackFrames]>>14;}
inline bool attackStereo(const Patch& p){return attackEncoding(p)==AttackStereo32;}
inline unsigned attackRate(const Patch& p){return attackEncoding(p)==AttackMono16?kLegacyAttackRate:kAttackRate;}
inline unsigned attackFrameCount(const Patch& p){return attackWords(p)/(attackStereo(p)?2:1);}
// The part of a recording of `frames` frames that plays: its first frame and
// how many, at least two.
struct AttackRegion {unsigned start=0,frames=0;};
inline AttackRegion attackRegion(const uint16_t* parameters,unsigned frames){
  if(frames<2)return {0,frames};
  unsigned start=unsigned(uint64_t(parameters[AttackStart])*frames/65536u);
  if(start>frames-2)start=frames-2;
  unsigned count=unsigned((uint64_t(parameters[AttackLength])*frames+65535u)/65536u);
  count=std::clamp(count,2u,frames-start);
  return {start,count};
}
// Attack fades: eighths of a recording frame each (the whole knob is 256 ms
// at 32 kHz), clamped to the part that plays. A time, so changing Length
// keeps them, and any whole frame count is exact.
constexpr unsigned kAttackFadeSteps=8;
inline float attackFadeFrames(uint16_t word){return float(word)*(1.f/kAttackFadeSteps);}
// Attack gain: a signed trim on the recording, 1/1024 dB per step (0: as
// recorded, ±32 dB). Fine enough that a recording shared between sounds plays
// each at the level its own clip was prepared at.
constexpr float kAttackGainDbStep=1.f/1024.f;
inline float attackGainDb(uint16_t word){return float(int16_t(word))*kAttackGainDbStep;}
inline uint32_t attackCrc(const Patch& p){return uint32_t(p.parameters[AttackCrcLow])|uint32_t(p.parameters[AttackCrcHigh])<<16;}
// An attack sample is taken to be recorded at middle C. Attack pitch offsets
// its playback by up to three octaves either way (32768 is none): without key
// tracking that is all that moves it, and with key tracking it also follows
// the played note from that root. The built-in pick, mallet and breath follow from their own
// pitch.
constexpr float kAttackRootHz=261.625565f,kAttackPitchOctaves=3.f;
constexpr float kBuiltInAttackRootHz[3]={220.f,900.f,220.f};
constexpr uint16_t kAttackPitchCentre=32768;
inline float attackPitchOctaves(uint16_t word){return std::clamp((float(word)-float(kAttackPitchCentre))/32767.f,-1.f,1.f)*kAttackPitchOctaves;}
inline float attackPitchRatio(uint16_t word){return std::exp2(attackPitchOctaves(word));}
inline uint16_t attackPitchWord(float octaves){return uint16_t(std::lround(float(kAttackPitchCentre)+std::clamp(octaves/kAttackPitchOctaves,-1.f,1.f)*32767.f));}
inline bool valid(const Patch& p) {
  const unsigned count=attackWords(p),encoding=attackEncoding(p);
  if(encoding>AttackStereo32||count>(encoding==AttackMono16?kLegacyAttackWords:kAttackWords)||
     (attackStereo(p)&&(count&1))||(count&&attackFrameCount(p)<2)||
     (!count&&(encoding||attackCrc(p)||option(TransientShape,p.parameters[TransientShape])==3)))return false;
  for(unsigned i=0;i<kParameters;++i)if((ratioWord(i)&&!p.parameters[i])||(reserved(i)&&p.parameters[i]))return false;
  // A drive curve keeps silence silent: raised at zero it would buzz between
  // plus and minus its start on every crossing.
  if(!validCurve(p.parameters+WarpCurve)||!validCurve(p.parameters+DriveCurve)||p.parameters[DriveCurve]>>4)return false;
  for(const auto& mod:p.mod)for(unsigned i=0;i<kModSettings;++i)if(!validModSetting(i,mod[i]))return false;
  // A modifier scales a route in use (bypassed or not), or any rack connection.
  for(const auto& m:p.modifiers){
    if(!validModifier(m))return false;
    if(m.source!=SourceCount&&connection(m)<kRoutes&&(p.routes[m.route].source==SourceCount||!p.routes[m.route].depth))return false;
  }
  for(const auto* curve:p.curves)if(!validCurve(curve))return false;
  for (unsigned i = 0; i < kRoutes; ++i) {
    const auto& r = p.routes[i];
    if(r.reserved)return false;
    if (r.source == SourceCount) { if (r.depth||r.bypassed||routeReading(p,i)) return false; continue; }
    if (routeRange(p,i) >= Modulation::RangeCount || (routeRange(p,i) && !Modulation::ranged(r.source))) return false;
    if (r.source >= SourceEnd || !modulatable(r.destination,r.source) || r.depth < -65536 || r.depth > 65536) return false;
  }
  return true;
}
inline void clearRouteCurves(Patch& p){std::fill_n(p.routeCurves,kRoutes/2,uint8_t(0));}
inline uint32_t tableCrc(const Patch& p){return uint32_t(p.parameters[TableLow])|uint32_t(p.parameters[TableHigh])<<16;}
// Word layout on the generic Engine* transport (EngineBegin id kEngine), shared
// by Sync, main and audio. Editable words: parameters, Mod 1 and Mod 2
// settings, then the matrix: each modifier is two words, (connection & 63) |
// source << 6 | curve << 10 | (connection >> 6) << 13 and depth + 32768,
// followed by the drawn curves. Each route is two words: source << 8 |
// destination | bypassed << 12 | curve << 13 | range << 16, depth + 65536. An unused route
// is SourceCount << 8 with depth 0; an unused modifier is SourceCount << 6, 32768.
constexpr unsigned kEngine = 7, kSchema = 19;
constexpr unsigned kMatrixBase = kParameters + 2 * kModSettings, kCurveBase = kMatrixBase + 2 * kModifiers;
constexpr unsigned kEdits = kCurveBase + kMatrixCurves * kCurveWords, kWords = kEdits + 2 * kRoutes;
constexpr uint32_t modifierKey(unsigned connection, unsigned source, unsigned curve) { return (connection & 63) | source << 6 | curve << 10 | (connection >> 6) << 13; }
constexpr unsigned kLegacyWords=kEdits+2*kLegacyRoutes;
inline unsigned routeExtent(const Patch& p){
  for(unsigned count=kRoutes;count>kLegacyRoutes;--count)if(p.routes[count-1].source!=SourceCount)return count;
  return kLegacyRoutes;
}
inline unsigned wordCount(const Patch& p){return kEdits+2*routeExtent(p);}
constexpr uint32_t routeKey(unsigned source, unsigned destination, bool bypassed = false, unsigned curve = 0, unsigned range = 0) { return source << 8 | destination | uint32_t(bypassed) << 12 | (curve & 7) << 13 | (range & 3) << 16; }
// The parts of a route key: how a route reads its source rides above the rest.
// The audio link carries the low 16 bits and the range apart (EngineRoute).
constexpr unsigned kRouteKeyEnd = 1u << 18;
constexpr unsigned keyCurve(uint32_t key) { return key >> 13 & 7; }
constexpr unsigned keyRange(uint32_t key) { return key >> 16 & 3; }
constexpr uint32_t withKeyCurve(uint32_t key, unsigned curve) { return (key & ~(7u << 13)) | (curve & 7) << 13; }
constexpr uint32_t withKeyRange(uint32_t key, unsigned range) { return (key & ~(3u << 16)) | (range & 3) << 16; }
constexpr bool validReading(uint32_t key) { return key < kRouteKeyEnd && keyCurve(key) <= kMatrixCurves && keyRange(key) < Modulation::RangeCount; }
inline uint32_t word(const Patch& p, unsigned id) {
  if (id < kParameters) return p.parameters[id];
  if (id < kMatrixBase) return p.mod[(id - kParameters) / kModSettings][(id - kParameters) % kModSettings];
  if (id < kCurveBase) { const Modifier& m = p.modifiers[(id - kMatrixBase) / 2];
    return (id - kMatrixBase) % 2 ? uint32_t(m.depth + 32768) : modifierKey(connection(m), m.source, m.curve); }
  if (id < kEdits) return p.curves[(id - kCurveBase) / kCurveWords][(id - kCurveBase) % kCurveWords];
  const Route& r = p.routes[(id - kEdits) / 2];
  return (id - kEdits) % 2 ? uint32_t(r.depth + 65536) : routeKey(r.source, r.destination, r.bypassed, routeCurve(p, (id - kEdits) / 2), routeRange(p, (id - kEdits) / 2));
}
inline bool setRoute(Patch& p, unsigned index, uint32_t key, int32_t depth) {
  const unsigned source=key>>8&15,destination=key&255,curve=keyCurve(key),range=keyRange(key);const bool bypassed=key>>12&1;
  if(index>=kRoutes||!validReading(key)||source>=SourceEnd||depth < -65536||depth>65536||(range&&!Modulation::ranged(source))||
     (source==SourceCount?(depth||destination||bypassed||curve):!modulatable(destination,source)))return false;
  p.routes[index]={source,destination,depth,bypassed};setRouteReading(p,index,curve,range);
  // A route set to nothing frees its slot, and its modifiers go with it, so a
  // connection made there later starts plain; bypassing keeps both. Every copy
  // of the patch (Sync, main and audio) applies the same edit.
  if(!depth)for(auto& m:p.modifiers)if(m.source!=SourceCount&&connection(m)==index)m=Modifier{};
  return true;
}
// A saved sound keeps what plays. Bypass is a check while editing: saving
// leaves out a bypassed route and its modifiers, and any modifier whose rack
// connection has no depth (one Sync holds bypassed, or one removed).
// rackDepth(target, source) is the rack connection's depth.
template<class RackDepth> inline void bakeBypass(Patch& p,RackDepth rackDepth){
  for(unsigned i=0;i<kRoutes;++i)if(p.routes[i].bypassed)setRoute(p,i,routeKey(SourceCount,0),0);
  for(auto& m:p.modifiers){
    const unsigned c=connection(m);
    if(m.source!=SourceCount&&c>=kRackConnection&&!rackDepth((c-kRackConnection)/SynthFx::kSources,(c-kRackConnection)%SynthFx::kSources))m=Modifier{};
  }
}
// Edits change one word and keep the patch valid; routes use setRoute.
inline bool setWord(Patch& p, unsigned id, uint32_t value) {
  if (id < kParameters) { if (value > 65535 || (ratioWord(id)&&!value) || (reserved(id)&&value)) return false; p.parameters[id] = uint16_t(value); return true; }
  if (id < kMatrixBase) { const unsigned m = (id - kParameters) / kModSettings, i = (id - kParameters) % kModSettings;
    if (value > 65535 || !validModSetting(i, value)) return false; p.mod[m][i] = uint16_t(value); return true; }
  // A modifier's key and depth arrive separately; valid() checks the pair.
  if (id < kCurveBase) {
    if (value > 65535) return false;
    Modifier& m = p.modifiers[(id - kMatrixBase) / 2];
    if ((id - kMatrixBase) % 2) { if (!value) return false; m.depth = int32_t(value) - 32768; return true; }
    if (value >> 15 || ((value >> 6) & 15) >= SourceEnd || (value >> 10 & 7) > kMatrixCurves) return false;
    m.route = value & 63; m.source = (value >> 6) & 15; m.curve = (value >> 10) & 7; m.page = value >> 13; return true;
  }
  if (id < kEdits) { if (value > 65535) return false; p.curves[(id - kCurveBase) / kCurveWords][(id - kCurveBase) % kCurveWords] = uint16_t(value); return true; }
  if (id >= kWords) return false;
  const unsigned index = (id - kEdits) / 2;
  // A route is written key first. Depth is applied to the stored key, so a
  // complete transfer validates the final pair rather than each half.
  if ((id - kEdits) % 2 == 0) { if ((value >> 8 & 15) >= SourceEnd || !validReading(value)) return false; p.routes[index].source = (value >> 8) & 15; p.routes[index].destination = uint8_t(value & 255); p.routes[index].bypassed = value >> 12 & 1; setRouteReading(p, index, keyCurve(value), keyRange(value)); }
  else if (value > 131072) return false;
  else p.routes[index].depth = int32_t(value) - 65536;
  return true;
}
// Staged load: every word in order, validated as a whole before commit, so an
// incomplete or rejected transfer leaves the previous patch untouched.
struct Transfer {
  Patch patch; unsigned received = 0, expected = kWords; bool uploading = false;
  bool begin(unsigned words=kWords) {
    received=0;expected=words;
    uploading=words>=kLegacyWords&&words<=kWords&&(words-kEdits)%2==0;
    if(uploading){
      memset(patch.parameters,0,sizeof(patch.parameters));
      memset(patch.mod,0,sizeof(patch.mod));
      std::fill_n(patch.routes,kRoutes,Route{});
      std::fill_n(patch.modifiers,kModifiers,Modifier{});
      memset(patch.curves,0,sizeof(patch.curves));
      clearRouteCurves(patch);
    }
    return uploading;
  }
  bool write(unsigned at, uint32_t value) { if (!uploading || at != received || at >= expected || !setWord(patch, at, value)) { uploading = false; return false; } ++received; return true; }
  bool complete() { const bool ok = uploading && received == expected && valid(patch); uploading = false; return ok; }
};
// Times use Modulators::seconds: 0 = instant, else 1 ms * e^(9.9 v).
inline Patch initial() {
  Patch p; p.parameters[AttackPitch]=kAttackPitchCentre;
  p.parameters[Osc1Level]=kDefaultOsc1Level;
  p.parameters[AmpVelocity]=kDefaultAmpVelocity;
  const uint16_t v[] = {
    22000, 8000, optionValue(Unison, 2), 23600, 65535, optionValue(WarpMode, WarpNone), 0, 65535, 65535,
    0, 0, 0, 0, 0, 0,
    65535, kDefaultResonance, 0, 0, 32768,
    10650, 37740, 52428, 37740,
    optionValue(Resonator, ResonatorOff), 26000, 0, 40000,
    46000, 0, 65535, 0, 0, 0,
    Modulators::kLinear, Modulators::kLinear, Modulators::kLinear,
    32768, 32768, 32768, 32768,
    0, 0, 32768, 32768, 0};
  memcpy(p.parameters, v, sizeof(v));
  p.parameters[FilterGain]=kDefaultFilterGain;
  p.parameters[AttackLength]=65535;
  straightCurve(p.parameters+WarpCurve);straightCurve(p.parameters+DriveCurve);
  // A new sound's modifier curves start as Sync's four presets. Sounds from
  // before keep their straight curves.
  for(unsigned c=0;c<kMatrixCurves;++c)presetCurve(c,p.curves[c]);
  p.parameters[CarrierRatioNum]=p.parameters[CarrierRatioDen]=1;
  p.parameters[SubRatioNum]=1;p.parameters[SubRatioDen]=2;
  p.parameters[Osc2RatioNum]=p.parameters[Osc2RatioDen]=1;
  p.parameters[BeatRate]=16384;
  p.parameters[BodyLevel]=21845;p.parameters[NaturalTuned]=65535;p.parameters[BodyAir]=26000;
  const uint16_t nums[4]={1,689,1351,8933},dens[4]={1,250,250,1000};
  const uint16_t weights[4]={19661,22937,14418,8519},decays[4]={65535,45875,29491,18350},pans[4]={27852,42925,17367,53411};
  for(unsigned j=0;j<kPartials;++j){auto* at=p.parameters+Partial1Reserved+j*kPartialWords;at[0]=0;at[1]=32768;at[2]=nums[j];at[3]=dens[j];at[4]=weights[j];at[5]=decays[j];at[6]=pans[j];}
  // Physical's default envelope/LFO shape: gentle swell, 0.5 Hz sine.
  const uint16_t mod[kModSettings] = {30000, 42000, 32768, 40000, 0, 0, 32768, 0, 26000, 0, 65535, 0, 0, 0, 0, 0, 32768, 32768};
  memcpy(p.mod[0], mod, sizeof(mod)); memcpy(p.mod[1], mod, sizeof(mod));
  p.routes[0] = {Pressure, Frame, 26000};       // Hall pressure scans the table.
  p.routes[1] = {Velocity, Cutoff, 0};
  return p;
}
}
