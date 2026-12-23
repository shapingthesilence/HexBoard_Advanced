#pragma once
#include "modulation.h"
#include <algorithm>
#include <cmath>
#include <cstdint>

// Mod Spring: a control-rate modulation source. A selected input drives a
// weighted, damped spring, and the spring's displacement is the source's
// value, about -1..1 (a bouncy spring overshoots). The settings belong to the
// sound's rack (SynthFx::kSpringRow), so every engine and the rack itself read
// the same spring. Pressure is per note; Rock and Shake move every note and
// the rack together.
namespace ModSpring {
constexpr float kStep=512.f/44100.f,kOnset=.05f,kKnee=.02f,kPressureGain=2.f;
// Pressure is per note. Rock (how fast the board rocks left or right) and
// Shake (how hard it is shaken up and down) are global, bipolar and zero at
// rest.
enum Input : uint8_t { Pressure, Rock, Shake, InputCount };
// Which side of rest the spring may reach.
enum Direction : uint8_t { Both, Positive, Negative, DirectionCount };
constexpr uint16_t kDefaultReturn=23200,kDefaultWeight=16384,kDefaultBounce=0;
inline float seconds(float v){return .03f+2.97f*v*v;}
// Return at its maximum holds the spring: Pressure for as long as the key is
// held, Rock and Shake until the board moves the other way.
inline bool holds(float v){return v>=.9995f;}
// Weight sets how quickly the spring answers; Bounce lowers its damping from
// critical (no overshoot) to a ringing 0.15.
inline float hertz(float weight){return 20*std::exp2(-3.3f*weight);}
inline float damping(float bounce){return std::exp(-1.9f*bounce);}
struct Config {
 unsigned input=Pressure,direction=Both;float returnValue=kDefaultReturn/65535.f,a1=0,a2=0,b0=1;
 void resolve(unsigned inputChoice,unsigned directionChoice,uint16_t returnWord,uint16_t weight,uint16_t bounce){
  input=inputChoice<InputCount?inputChoice:Pressure;direction=directionChoice<DirectionCount?directionChoice:Both;returnValue=returnWord/65535.f;
  // Pole pair of the damped spring at the control rate; unity gain at rest.
  const float w=6.283185307f*hertz(weight/65535.f)*kStep,z=damping(bounce/65535.f),r=std::exp(-z*w);
  a1=2*r*std::cos(w*std::sqrt(std::max(0.f,1-z*z)));a2=r*r;b0=1-a1+a2;
 }
};
struct State {
 // 32 bytes per voice: an unseeded spring has no input source. Pressure uses
 // center as its slowly following reference; motion uses it as the kick
 // follower.
 float input=0,center=0,held=0,y1=0,y2=0,age=0,value=0;unsigned inputSource=99;
 // Motion inputs are absolute (zero at rest), so a note started mid-gesture
 // swings into it through the spring rather than learning it as the reference.
 void seed(const Config& c,float x){
  input=center=held=c.input==Pressure?x:0;y1=y2=age=value=0;inputSource=c.input;
 }
 // Control-rate work stays in XIP; inlining it into an SRAM render hook
 // consumes heap required by the I2S driver for no per-sample benefit.
 // x is the selected input; call every kStep seconds.
 __attribute__((noinline)) float advance(const Config& c,float x,bool released=false){
  constexpr float dt=kStep;
  if(inputSource!=c.input)seed(c,x);
  // Letting go of a key releases the spring from where it was held: the
  // note-off pressure reset is never a gesture, so the spring relaxes home.
  if(c.input==Pressure){if(released)x=held;else held=x;}
  const float ret=c.returnValue;
  input+=(x-input)*dt/(.01f+dt);
  const float release=dt/(seconds(ret)/2.302585093f+dt);
  float gesture;
  if(c.input==Pressure){
   // The strike's own follow-through is the reference, not a gesture. A held
   // spring (Return at maximum) stays absolute, as plain aftertouch.
   if(age<kOnset){age+=dt;if(!holds(ret))input=center=x;}
   gesture=input-center;
   if(!holds(ret))center+=gesture*release;
   if(std::abs(gesture)<1e-6f){gesture=0;if(!holds(ret))center=input;}
   gesture*=kPressureGain;
  }else{
   // Kick: follow a movement outward at once, including a reversal, then ease
   // back over Return once the board slows.
   if(input>=0?input>=center:input<=center)center=input;else if(!holds(ret))center+=(input-center)*release;
   gesture=center;
  }
  float target=std::clamp(gesture,-1.f,1.f);
  if(std::abs(target)<1e-6f)target=0;
  if((c.direction==Positive&&target<0)||(c.direction==Negative&&target>0))target=0;
  // Soft knee: resting-hand tremor stays still, deliberate travel is linear.
  target*=std::abs(target)/(std::abs(target)+kKnee);
  float y=c.a1*y1-c.a2*y2+c.b0*target;
  y=std::clamp(y,-1.75f,1.75f);
  if(target==0&&std::abs(y)<1e-6f&&std::abs(y1)<1e-6f)y=0;
  y2=y1;y1=y;value=std::abs(y)<1e-6f?0:y;
  return value;
 }
};
}

// Physical Strings' own pitch offset and its Mod Spring routes, kept in the
// modulation settings block after the eighteen envelope/LFO words: Pitch,
// then Pitch's depth from each of the ten sources (velocity, pressure,
// release velocity, tilt X, tilt Y, envelope, LFO, joystick, expression, Mod
// Spring), then Mod Spring's depth to each of the 33 parameters. Signed words
// are centred on kNeutral; 0 and 65535 are -1 and +1.
namespace PhysicalPitch {
constexpr unsigned kOffset=18,kSources=10,kSpringSource=9,kParameters=33;
constexpr unsigned kPitch=kOffset,kRoutes=kPitch+1,kSpringRoutes=kRoutes+kSources,kWords=1+kSources+kParameters;
constexpr unsigned kSecondSource=10,kSourceCount=12;
constexpr unsigned kSecondMod=kOffset+kWords,kSecondRoutes=kSecondMod+18;
constexpr unsigned kSecondPitch=kSecondRoutes+2*kParameters;
// How Pitch's sources and the second envelope and LFO are read: the depths
// above fill their words, so their Modulation ranges follow them, two bits
// each, eight to a word. Zero is the source as it comes. The first sources'
// depths to the parameters hold their own ranges (Modulation::depthWord).
constexpr unsigned kRanges=kSecondPitch+2,kRangeCount=2*kParameters+kSourceCount,kRangeWords=(kRangeCount+7)/8;
// Keep the original 158 settings and every existing range index stable.
constexpr unsigned kCoarse=kRanges+kRangeWords,kCoarseRoutes=kCoarse+1;
constexpr unsigned kCoarseRanges=kCoarseRoutes+kSourceCount;
// The last three words occupied padding in the previous matrix transaction.
constexpr unsigned kTouchNode=kCoarseRanges+2, kPartner=kTouchNode+1, kPickup=kPartner+1;
constexpr unsigned kPartnerTune=kPickup+1, kPartnerMix=kPartnerTune+1,
    kPartnerTone=kPartnerMix+1, kSurface=kPartnerTone+1, kDetailRoutes=kSurface+1;
// Tune, balance, tone and surface each use twelve depths and two range words.
constexpr unsigned kDetailStride=kSourceCount+2,kDetailCount=9;

// Two custom bodies of eight (frequency in eighths of Hz, level | decay<<8) pairs.
constexpr unsigned kContour=kDetailRoutes+8*kDetailStride, kCustomBody=kContour+1,
    kBodyModes=kCustomBody+1, kContourRoutes=kBodyModes+32, kKeyRoutes=kContourRoutes+kDetailStride;
// Append a column without shifting existing settings or matrix addresses.
constexpr unsigned kKeyRows=kParameters+2+kDetailCount, kKeyRanges=kKeyRoutes+kKeyRows,
    kExtensions=kKeyRanges+(kKeyRows+7)/8;
// Each added voice control owns its base, 13 depths and two range words.
enum Extension : unsigned { PairAM, PairRing, PairFeed, PairPoint, Regeneration, Sweep, PairPitch, PairPan, PairWidth, ExtensionCount };
constexpr unsigned kExtSources=Modulation::kPhysicalSources+1,kExtStride=1+kExtSources+2;
// One lone word (kPartnerAlone) sits before Pan.
constexpr unsigned extension(unsigned id){return kExtensions+id*kExtStride+(id>=PairPan);}
// 0: String's Offset and Fine move both strings. 1: only the main string.
constexpr unsigned kPartnerAlone=extension(PairPan)-1;
// How far apart the strings sit: 100 together, 200 String left and Partner
// right, 0 the other way round. Its depths and ranges follow it.
constexpr unsigned kPartnerPan=extension(PairPan),kPanCentre=100;
// PairWidth spreads the partner alone. At 0 it is heard at one point, as in
// every sound saved before.
constexpr unsigned kSettings=extension(ExtensionCount);
static_assert(kPartnerPan==kPartnerAlone+1);
inline bool extensionActive(const uint16_t* settings,unsigned row){
  return row==Regeneration||row==Sweep||settings[kPartner]!=0;
}
inline bool validExtension(unsigned id,unsigned value){
  if(id==kPartnerAlone)return value<=1;
  if(id==kPartnerPan)return value<=2*kPanCentre;
  const unsigned col=(id-kExtensions-(id>kPartnerPan))%kExtStride;
  if(col<=kExtSources)return true;
  for(unsigned i=0;i<8;++i){
    const unsigned source=(col-kExtSources-1)*8+i,range=value>>(2*i)&3;
    if(range&&(source>=kExtSources||range>=Modulation::RangeCount||!Modulation::ranged(Modulation::fromPhysical(source))))return false;
  }
  return true;
}
constexpr bool keyTarget(unsigned row){return row<kParameters+6||row==kKeyRows-1;}
inline unsigned keyRange(const uint16_t* settings,unsigned row){
  return settings[kKeyRanges+row/8]>>(2*(row%8))&3;
}
// Keep the first eight rows and both stored resonance banks in place.
constexpr unsigned detailStart(unsigned row){return row==8?kContourRoutes:kDetailRoutes+row*kDetailStride;}
constexpr unsigned kRatioBase=256; // 1..16 numerator and denominator, zero based nibbles.
constexpr bool ratio(unsigned mode){return mode>=kRatioBase&&mode<kRatioBase+256;}
constexpr unsigned kSemitones=24;
inline unsigned coarseRange(const uint16_t* settings,unsigned source){
  return settings[kCoarseRanges+source/8]>>(2*(source%8))&3;
}
inline bool validCoarseRanges(unsigned word,unsigned value){
  for(unsigned i=0;i<8;++i){
    unsigned source=8*word+i,range=value>>(2*i)&3;
    if(range&&(source>=kSourceCount||range>=Modulation::RangeCount||!Modulation::ranged(Modulation::fromPhysical(source))))return false;
  }
  return true;
}
constexpr unsigned secondRangeIndex(unsigned target,unsigned source){return 2*target+source;}
constexpr unsigned pitchRangeIndex(unsigned source){return 2*kParameters+source;}
inline unsigned storedRange(const uint16_t* settings,unsigned index){return settings[kRanges+index/8]>>(2*(index%8))&3;}
inline bool validRanges(unsigned word,unsigned value){
  for(unsigned i=0;i<8;++i){
    const unsigned range=value>>(2*i)&3,index=8*word+i;if(!range)continue;
    if(range>=Modulation::RangeCount||index>=kRangeCount||(index>=2*kParameters&&!Modulation::ranged(Modulation::fromPhysical(index-2*kParameters))))return false;
  }
  return true;
}
constexpr unsigned pitchRouteWord(unsigned source){return source<kSources?kRoutes+source:kSecondPitch+source-kSecondSource;}
constexpr unsigned secondRouteWord(unsigned target,unsigned source){return kSecondRoutes+2*target+source;}
constexpr uint16_t kNeutral=32768;
constexpr float kCents=200;
inline float signedWord(uint16_t v){return std::max(-1.f,(int(v)-32768)/32767.f);}
// A settings depth as the depth word every other connection stores.
inline int32_t connectionWord(uint16_t v,unsigned range=Modulation::SourceRange){return Modulation::depthWord(int32_t(std::lround(signedWord(v)*Modulation::kDepthLimit)),range);}
}
