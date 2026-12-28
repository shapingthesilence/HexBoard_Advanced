#pragma once
#include <cmath>
#include <cstdint>
#include "modulation.h"
namespace SynthFx {
constexpr unsigned kSlots=8,kRows=16,kParameters=4,kSources=7,kTargets=24;
// Effects 1-4 use rows 0-3. Value row 4 remains Body EQ; filter (5) is row 5,
// ensemble (6) row 6, EQ (7) row 7 and bitcrusher (8) row 9. Row 8 holds what
// every sound has whatever its rack contains: input gain, room size and the
// tilt sources' polarity. Rows 10 and 11 continue the EQ and end with the
// output gain and Pressure's smoothing; row 12 holds the shelves' Q, the bypass switches and Mod
// Spring's direction, and row 13 the rest of Mod Spring. Rows 14 and 15 are
// the delay (9): any eight of the nine effects fit the rack. Public source IDs
// match Physical Strings: tilt X/Y, LFO 1, joystick modulation, expression,
// Mod Spring and LFO 2.
constexpr unsigned kEnsemble=6,kEq=7,kCrusher=8,kDelay=9,kEffects=9;
constexpr unsigned kOrderBits=4;  // One slot of the packed order.
constexpr unsigned kShared=8,kInputGain=0,kRoomSize=1,kTiltX=2,kTiltY=3;
constexpr unsigned kCrusherRow=9,kEqRow2=10,kEqRow3=11,kEqRow4=12,kSpringRow=13,kDelayRow=14,kDelayRow2=15;
// Row 12: low and high shelf Q, one bypass bit per effect (bit id - 1) and
// Mod Spring's direction. Row 13: Mod Spring's input, return, weight and
// bounce (see mod_spring.h).
constexpr unsigned kEqLowQ=0,kEqHighQ=1,kBypass=2,kSpringDirection=3;
constexpr unsigned kSpringInput=0,kSpringReturn=1,kSpringWeight=2,kSpringBounce=3;
constexpr bool bypassed(unsigned mask,unsigned id){return id&&((mask>>(id-1))&1);}
// 25: the delay's mode word is Ping-pong, a centred knob whose middle and ends
// are the three modes it held; the layout is 23's.
// 24: the delay's Ping-pong R, Offset and Right side, in row 15's spare words;
// the layout is 23's.
// 23: the delay, as the ninth effect, with two more value rows.
// 22: LFO 2 as the seventh source.
// 21: a bypass switch on every effect, Q on both EQ shelves (now second
// order) and Mod Spring as the sixth source, with its settings.
// 20: bitcrusher, a four-band EQ with its corners and widths, input gain as a
// modulation target, an output gain after the rack, and filter resonance on
// an exponential scale from Q 0.3.
// 19: decay runs 50 ms to 8 s on an exponential knob, Room size is its own
// value, and the rack gained EQ, input gain and tilt polarity.
constexpr unsigned kRoomSchema=25;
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
// Delay. Row 14 holds Time, Feedback, Mix and Tone; row 15 Sync (0 or 1) and
// three centred knobs. Time is 10 ms to 3 s on an exponential knob; with Sync on, the
// same knob picks a note length instead, its travel shared equally among the
// thirteen, and the delay takes that length from the tempo. All four of row
// 14 are modulation targets: a source on Time moves the time, or with Sync on
// steps through the note lengths.
// Each repeat returns at Feedback's level, up to kDelayFeedback. Tone at its
// centre leaves the repeats as they are; below it each repeat is darker (a
// low-pass from 20 kHz down to 500 Hz), above it thinner (a high-pass from
// 20 Hz up to 2 kHz).
// Each centred knob is stored about its middle (0 is the middle: the knob is
// the word with its top bit flipped), so earlier sounds have none. Ping-pong:
// left of centre the repeats bounce between the sides starting on the left,
// right of centre on the right, and the further it is turned the further they
// swing; in the middle each side repeats on its own. Offset: right of centre the right side is heard late,
// left of centre the left, by up to 30 ms; every repeat is that late. Skew:
// right of centre the right side's repeats take longer than the left's, left
// of centre the left's take longer; Time is the shorter side's. With Sync off
// it moves smoothly, up to twice as long (a small turn is an offset that
// builds with each repeat). With Sync on it steps the longer side through the
// next three note lengths after Time's.
constexpr unsigned kDelayTime=0,kDelayFeedbackValue=1,kDelayMix=2,kDelayTone=3,kDelaySync=0,kDelayPingPong=1,kDelayOffset=2,kDelaySkew=3;
constexpr float kDelayShortest=.01f,kDelayLongest=3.f,kDelayOctaves=8.228819f,kDelayFeedback=.97f;
inline float delaySeconds(float normalized){return kDelayShortest*std::exp2(kDelayOctaves*normalized);}
inline float delayLowHz(float tone){return tone>=.5f?20000.f:20000.f*std::exp2(-10.643856f*(.5f-tone));}
inline float delayHighHz(float tone){return tone<=.5f?20.f:20.f*std::exp2(13.287712f*(tone-.5f));}
constexpr float kDelayOffsetLongest=.03f;
constexpr unsigned kDelaySkewSteps=7,kDelaySkewNone=3;
constexpr unsigned delayKnob(unsigned word){return (word^0x8000u)&0xffffu;}
// A centred knob's turn: -1 fully left, 0 at the middle, 1 fully right.
constexpr float delayTurn(unsigned word){const int turn=int(delayKnob(word))-32768;return turn<=-32767?-1.f:float(turn)/32767.f;}
// Ping-pong was a choice up to firmware 1.0.10: stereo, from the left or from
// the right, stored as 0, 1 and 2. Those words keep their meanings as the
// middle and the two ends, so every earlier sound reads as it did and a sound
// at either end still opens on that firmware. A knob one or two steps right of
// the middle, whose words they would have been, stores the middle.
constexpr unsigned kDelayPingPongLeft=1,kDelayPingPongRight=2;
constexpr unsigned delayPingPongKnob(unsigned word){return word==kDelayPingPongLeft?0:word==kDelayPingPongRight?65535:delayKnob(word);}
constexpr unsigned delayPingPongWord(unsigned knob){
  const unsigned word=delayKnob(knob);
  return !knob?kDelayPingPongLeft:knob==65535?kDelayPingPongRight:word<=kDelayPingPongRight?0:word;
}
constexpr float delayPingPongTurn(unsigned word){return delayTurn(delayKnob(delayPingPongKnob(word)));}
static_assert(delayPingPongTurn(0)==0&&delayPingPongTurn(kDelayPingPongLeft)==-1&&delayPingPongTurn(kDelayPingPongRight)==1&&delayPingPongWord(32769)==0&&delayPingPongWord(32770)==0&&delayPingPongWord(32768)==0,"Ping-pong's stored words");
// The step (0 to 6; 3 is the same time on both sides) a Skew word picks with
// Sync on, and the word at the middle of a step's share of the knob.
constexpr unsigned delaySkewStep(unsigned word){return (delayKnob(word)*kDelaySkewSteps)>>16;}
constexpr uint16_t delaySkewStepWord(unsigned step){return uint16_t((((2*step+1)*65536u)/(2*kDelaySkewSteps))^0x8000u);}
static_assert(delaySkewStep(0)==kDelaySkewNone&&delaySkewStepWord(kDelaySkewNone)==0&&delaySkewStep(delaySkewStepWord(0))==0&&delaySkewStep(delaySkewStepWord(6))==6&&delayKnob(0x8000)==0,"Skew's steps");
// Note lengths in twenty-fourths of a beat: 1/32, 1/16 triplet, 1/16,
// 1/8 triplet, dotted 1/16, 1/8, 1/4 triplet, dotted 1/8, 1/4, 1/2 triplet,
// dotted 1/4, 1/2 and a whole bar of four. A length longer than the delay
// can hold at the tempo plays at half its length, and half again if need be.
constexpr unsigned kDelayDivisions=13;
constexpr uint8_t kDelayBeats24[kDelayDivisions]={3,4,6,8,9,12,16,18,24,32,36,48,96};
// The note length (1 to kDelayDivisions) a Time word picks with Sync on, and
// the word at the middle of a length's share of the knob.
constexpr unsigned delayDivision(unsigned word){return 1+(((word>65535?65535:word)*kDelayDivisions)>>16);}
constexpr uint16_t delayDivisionWord(unsigned division){return uint16_t(((2*division-1)*65536u)/(2*kDelayDivisions));}
static_assert(delayDivision(0)==1&&delayDivision(65535)==kDelayDivisions&&delayDivision(delayDivisionWord(9))==9,"Time's note lengths");
constexpr float delaySyncSeconds(unsigned division,unsigned bpm10){
  float seconds=float(kDelayBeats24[division-1])*25.f/float(bpm10<400?400:bpm10>2400?2400:bpm10);
  while(seconds>kDelayLongest)seconds*=.5f;
  return seconds;
}
// Skew's longer side. Synced, the note length that many places after Time's
// (the last, if there are no more); free, Time up to twice over, and never
// past the longest.
constexpr unsigned delaySkewDivision(unsigned division,unsigned skewWord){
  const unsigned step=delaySkewStep(skewWord),longer=division+(step>kDelaySkewNone?step-kDelaySkewNone:kDelaySkewNone-step);
  return longer>kDelayDivisions?kDelayDivisions:longer;
}
constexpr float delaySkewSeconds(float time,unsigned skewWord){
  const float turn=delayTurn(skewWord),longer=time*(1+turn*turn);
  return longer>kDelayLongest?kDelayLongest:longer;
}
// Which side Skew makes longer: the right, right of centre.
constexpr bool delaySkewRight(unsigned skewWord,bool synced){return synced?delaySkewStep(skewWord)>kDelaySkewNone:delayKnob(skewWord)>32768;}
// The four times a block needs: each line's, then the time at which each side
// is heard (its line's, or later by Offset). `division` is Time's note length
// with Sync on, or 0, when `time` is Time's knob.
inline void delayTimes(unsigned division,unsigned bpm10,float time,unsigned offsetWord,unsigned skewWord,float seconds[4]){
  const float shorter=division?delaySyncSeconds(division,bpm10):delaySeconds(time);
  const float longer=division?delaySyncSeconds(delaySkewDivision(division,skewWord),bpm10):delaySkewSeconds(shorter,skewWord);
  const bool right=delaySkewRight(skewWord,division!=0);
  seconds[0]=right?shorter:longer;seconds[1]=right?longer:shorter;
  const float offset=kDelayOffsetLongest*delayTurn(offsetWord);
  seconds[2]=seconds[0]+(offset<0?-offset:0);seconds[3]=seconds[1]+(offset>0?offset:0);
  for(unsigned k=2;k<4;++k)if(seconds[k]>kDelayLongest)seconds[k]=kDelayLongest;
}
constexpr uint16_t kDelayDefaults[kParameters]={39079,26000,16384,32768},kDelayDefaults2[kParameters]={0,0,0,0};  // 300 ms (a dotted eighth with Sync on), 38%, a quarter wet, flat, Sync off.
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
// bitcrusher's three values follow, then the delay's time, feedback, mix and
// tone. New targets go at the end: stored connections name a target by its
// value, and SkyBow's matrix by its place here (PhysicalMatrix). Each one adds
// 21 bytes to Sync's rack write, which must stay within the frame the board
// receives whole (web_control.cpp): there is room for two more.
constexpr unsigned kTargetIds[kTargets]={0,1,4,5,6,8,9,10,12,13,14,20,21,22,24,25,32,36,37,38,56,57,58,59};
constexpr unsigned valueRow(unsigned effect){return effect==kDelay?kDelayRow:effect==kCrusher?kCrusherRow:effect>=5?effect:effect-1;}
constexpr int target(unsigned parameter){for(unsigned i=0;i<kTargets;++i)if(kTargetIds[i]==parameter)return int(i);return -1;}
// route(target, source) is a connection's depth word.
template<class Route> bool validRoutes(Route route){
 for(unsigned t=0;t<kTargets;++t)for(unsigned s=0;s<kSources;++s)if(!Modulation::validWord(route(t,s),sourceOf(s)))return false;
 return true;
}
}
