#pragma once
#include <cmath>
#include <cstdint>
#include "modulation.h"
namespace SynthFx {
constexpr unsigned kSlots=8,kRows=14,kParameters=4,kSources=7,kTargets=20;
// Effects 1-4 use rows 0-3. Value row 4 remains Body EQ; filter (5) is row 5,
// ensemble (6) row 6, EQ (7) row 7 and bitcrusher (8) row 9. Row 8 holds what
// every sound has whatever its rack contains: input gain, room size and the
// tilt sources' polarity. Rows 10 and 11 continue the EQ and end with the
// output gain and Pressure's smoothing; row 12 holds the shelves' Q, the bypass switches and Mod
// Spring's direction, and row 13 the rest of Mod Spring. Public source IDs
// match Physical Strings: tilt X/Y, LFO 1, joystick modulation, expression,
// Mod Spring and LFO 2.
constexpr unsigned kEnsemble=6,kEq=7,kCrusher=8,kEffects=8;
constexpr unsigned kOrderBits=4;  // One slot of the packed order.
constexpr unsigned kShared=8,kInputGain=0,kRoomSize=1,kTiltX=2,kTiltY=3;
constexpr unsigned kCrusherRow=9,kEqRow2=10,kEqRow3=11,kEqRow4=12,kSpringRow=13;
// Row 12: low and high shelf Q, one bypass bit per effect (bit id - 1) and
// Mod Spring's direction. Row 13: Mod Spring's input, return, weight and
// bounce (see mod_spring.h).
constexpr unsigned kEqLowQ=0,kEqHighQ=1,kBypass=2,kSpringDirection=3;
constexpr unsigned kSpringInput=0,kSpringReturn=1,kSpringWeight=2,kSpringBounce=3;
constexpr bool bypassed(unsigned mask,unsigned id){return id&&((mask>>(id-1))&1);}
// 22: LFO 2 as the seventh source.
// 21: a bypass switch on every effect, Q on both EQ shelves (now second
// order) and Mod Spring as the sixth source, with its settings.
// 20: bitcrusher, a four-band EQ with its corners and widths, input gain as a
// modulation target, an output gain after the rack, and filter resonance on
// an exponential scale from Q 0.3.
// 19: decay runs 50 ms to 8 s on an exponential knob, Room size is its own
// value, and the rack gained EQ, input gain and tilt polarity.
constexpr unsigned kRoomSchema=22;
// Amount, decay, tone and width. The original rack default maps to the
// same feedback and damping in the new controls.
constexpr uint16_t kRoomDefaults[kParameters]={24000,48589,35535,65535};
constexpr float kRoomShortest=.05f,kRoomLongest=8.f,kRoomDecayOctaves=7.321928f;
inline float roomDecay(float normalized){return kRoomShortest*std::exp2(kRoomDecayOctaves*normalized);}
// Room size scales every delay in the network: 10% is a small box, 100% the
// full room.
constexpr float kRoomMinimumSize=.1f;
constexpr float roomScale(float normalized){return kRoomMinimumSize+(1-kRoomMinimumSize)*(normalized<0?0:normalized>1?1:normalized);}
// The sampler's room and sounds saved before Room size existed: below one
// second the room shrinks with the decay time.
constexpr float kRoomFullSizeSeconds=1.f,kRoomFollowMinimum=.2f;
constexpr float roomSize(float seconds){return seconds>=kRoomFullSizeSeconds?1.f:seconds<=kRoomFollowMinimum*kRoomFullSizeSeconds?kRoomFollowMinimum:seconds/kRoomFullSizeSeconds;}
// Input gain ahead of the first effect and output gain after the last, ahead
// of the limiter: silence at 0, unity at kGainUnity and +12 dB at full scale,
// on a cubic taper. Input gain is a modulation target, so it is worked out
// from the normalized (and possibly modulated) value; output gain is not.
constexpr uint16_t kGainUnity=41285,kInputUnity=kGainUnity;
constexpr float kGainUnityNormalized=float(kGainUnity)/65535.f;
constexpr float gainOf(float normalized){return normalized==kGainUnityNormalized?1.f:4.f*normalized*normalized*normalized;}
constexpr float inputGain(unsigned word){return gainOf(float(word)*(1.f/65535.f));}
constexpr unsigned kOutputRow=kEqRow3,kOutputGain=2;
// How slowly held pressure moves this sound (PressureStep::seconds): 0, which
// every sound before it holds, is the quickest.
constexpr unsigned kPressureRow=kEqRow3,kPressureSmoothing=3;
// Tilt polarity: both ways around neutral, either way as a rise from zero, or
// one side only.
constexpr unsigned kTiltBipolar=0,kTiltEitherWay=1,kTiltPositive=2,kTiltNegative=3;
constexpr int32_t tiltPolarity(int32_t value,unsigned mode){return mode==kTiltEitherWay?(value<0?-value:value):mode==kTiltPositive?(value>0?value:0):mode==kTiltNegative?(value<0?-value:0):value;}
// EQ: a low shelf (40 to 800 Hz, Q 0.3 to 2), two bells (40 Hz to 16 kHz, Q
// 0.3 to 8) and a high shelf (1 to 16 kHz, Q 0.3 to 2); each gain is 12 dB
// either way around 32768. Row 7 holds low gain, bell 1 gain, bell 1
// frequency and high gain, as it did when the corners were fixed; row 10 low
// corner, high corner, bell 1 Q and bell 2 gain; row 11 bell 2 frequency and
// Q; row 12 the shelves' Q.
constexpr float kEqGainOctaves=2.f;
inline float eqGain(float normalized){return std::exp2(kEqGainOctaves*(2*normalized-1));}
inline float eqBellHz(float normalized){return 40.f*std::exp2(8.643856f*normalized);}
// Before schema 20 the only bell spanned 200 Hz to 8 kHz; its stored word is
// moved onto the wider span at the same frequency.
constexpr float eqBellFromMid(float normalized){return (2.321928f+5.321928f*normalized)/8.643856f;}
inline float eqLowHz(float normalized){return 40.f*std::exp2(4.321928f*normalized);}
inline float eqHighHz(float normalized){return 1000.f*std::exp2(4.f*normalized);}
inline float eqQ(float normalized){return .3f*std::exp2(4.736966f*normalized);}
// A shelf above Q 0.71 overshoots at its corner: a bump beside a boost, a dip
// beside a cut.
inline float eqShelfQ(float normalized){return .3f*std::exp2(2.736966f*normalized);}
constexpr uint16_t kEqShelfQDefault=29618;  // Q 0.71: the steepest shelf with no overshoot.
// Defaults: every band flat, the bells at 500 Hz and 1.5 kHz with the corners
// and width the three-band EQ had fixed (200 Hz, 4 kHz, Q 0.9).
constexpr uint16_t kEqDefaults1[kParameters]={32768,32768,27626,32768},kEqDefaults2[kParameters]={35208,32768,21928,32768},kEqDefaults3[kParameters]={39643,21928,kGainUnity,0},kEqDefaults4[kParameters]={kEqShelfQDefault,kEqShelfQDefault,0,0};
// Mod Spring: Pressure, a 0.4 s return, a quick weight and no bounce.
constexpr uint16_t kSpringDefaults[kParameters]={0,23200,16384,0};
// Filter resonance: Q from 0.3 to 8 on an exponential scale (it was 0.5 to 8,
// linear, before schema 20).
constexpr float kFilterLowestQ=.3f,kFilterQOctaves=4.736966f;
inline float filterQ(float normalized){return kFilterLowestQ*std::exp2(kFilterQOctaves*(normalized<0?0:normalized>1?1:normalized));}
inline float filterResonanceFromLinear(float normalized){const float q=.5f+7.5f*normalized,r=std::log2(q/kFilterLowestQ)/kFilterQOctaves;return r<0?0:r>1?1:r;}
// Bitcrusher: bit depth 1 to 16 and sample rate 500 Hz to 44.1 kHz, both
// continuous, then mix.
inline float crusherBits(float normalized){return 1.f+15.f*normalized;}
inline float crusherHz(float normalized){return 500.f*std::exp2(6.462707f*normalized);}
constexpr uint16_t kCrusherDefaults[kParameters]={30583,45254,65535,0};  // 8 bits, 11 kHz, fully wet.
// Distortion. Drive is 0 to 48 dB of gain ahead of the shaper. Once a signal
// is clipping, more drive adds harmonics but little level, so the shaped
// signal is turned down by an amount that rises with the first octaves of
// Drive and levels off at kDistortionTrimOctaves (9 dB): the control changes
// character more than loudness. Output (value 3) then trims it by up to 18 dB
// either way; a stored 0 is unity, which is what sounds saved before the
// control existed hold.
constexpr unsigned kDistortionOutput=3;
constexpr uint16_t kDistortionUnity=32768;
constexpr float kDistortionDriveOctaves=8.f,kDistortionTrimOctaves=1.5f,kDistortionOutputOctaves=3.f;
// Both take the normalized Drive value; exp2 keeps them on the audio
// processor's SRAM-resident math.
inline float distortionDrive(float normalized){return std::exp2(kDistortionDriveOctaves*normalized);}
inline float distortionTrim(float normalized){return std::exp2(-kDistortionTrimOctaves*(1.f-std::exp2(-.5f*kDistortionDriveOctaves*normalized)));}
inline float distortionOutput(unsigned word){return word?std::exp2((float(word)-float(kDistortionUnity))*(kDistortionOutputOctaves/32767.f)):1.f;}
constexpr unsigned kSourceIds[kSources]={3,4,6,7,8,9,11};
// The same as Modulation sources, one nibble each so the render reads no table
// from flash. A route is a Modulation depth word: its depth and its range.
constexpr Modulation::Source sourceOf(unsigned index){return Modulation::Source(0x8ca9643u>>(4*index)&15);}
constexpr bool sourcesAgree(){for(unsigned i=0;i<kSources;++i)if(sourceOf(i)!=Modulation::fromPhysical(kSourceIds[i]))return false;return true;}
static_assert(sourcesAgree(),"Rack sources");
constexpr unsigned kSpringSource=5;  // Index of Mod Spring among the rack's sources.
constexpr unsigned kLfoSource=2,kLfo2Source=6;  // LFO 1 and LFO 2.
// The first sixteen keep their places from earlier schemas; input gain and the
// bitcrusher's three values follow.
constexpr unsigned kTargetIds[kTargets]={0,1,4,5,6,8,9,10,12,13,14,20,21,22,24,25,32,36,37,38};
constexpr unsigned valueRow(unsigned effect){return effect==kCrusher?kCrusherRow:effect>=5?effect:effect-1;}
constexpr int target(unsigned parameter){for(unsigned i=0;i<kTargets;++i)if(kTargetIds[i]==parameter)return int(i);return -1;}
// route(target, source) is a connection's depth word.
template<class Route> bool validRoutes(Route route){
 for(unsigned t=0;t<kTargets;++t)for(unsigned s=0;s<kSources;++s)if(!Modulation::validWord(route(t,s),sourceOf(s)))return false;
 return true;
}
}
