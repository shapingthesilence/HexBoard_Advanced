#pragma once
// Natural bow: a stick-slip friction junction (Excitation mode between one
// half and three quarters; the original bow in bow.h is the Clean bow).
//
// The string loop is linear and this junction is homogeneous: scaling bow
// velocity, stick limit and curve width together scales the whole motion. So
// bow velocity sets loudness, and character is set separately by two ratios:
//   rho = stick limit / bow velocity  (grip; brightness, then roughness)
//   w   = curve width / bow velocity  (softness of the friction curve)
// A pressure index from force (and a little from slow bowing) moves rho
// continuously from the clean Helmholtz minimum toward the raucous edge, and
// grip jitter plus slip-only rosin noise add roughness smoothly near the top.
// Below the lift force the bow fades out without changing character. After
// note-on the grip rises from the clean minimum, so attacks form cleanly.
#include "bow.h"
#include <algorithm>
#include <cmath>
#include <stdint.h>
// Everything below runs inside the Physical render kernel, which executes from
// SRAM; force inlining so no helper is left behind in flash.
#define NATURAL_BOW_INLINE __attribute__((always_inline)) inline
namespace NaturalBow {
constexpr float kSpeedFloor=.009f*.35f,kSpeedRange=.12f*.35f; // bow velocity, ring units
constexpr float kRhoLow=1,kRhoHigh=8;       // grip at no pressure / full pressure (low strings)
constexpr float kDynamic=.35f/.8f;          // sliding / sticking friction
constexpr float kW=.15f,kWTexture=.3f;      // curve width; Bow texture softens it
constexpr float kSlowBoost=.3f;             // slow bow presses harder, fast bow lighter
constexpr float kPressureMax=1.15f;         // only a slow bow pushes grip past kRhoHigh (to ~10)
constexpr float kJitterMax=.6f,kJitterStart=.45f,kNoiseMax=.1f,kRoughTexture=.35f;
constexpr float kPitchRef=160;              // grip shrinks above this pitch (~f^-1.25)
constexpr float kLift=.2f;                  // force control below which the bow fades
constexpr float kAttackPerBlock=128/(200*44.1f); // grip ramp after note-on: 200 ms
constexpr float kRoomLimit=.75f;            // same per-point room as the Clean bow
// The small drive keeps steady bowing clear of the room limit. Output level is
// restored after the model (block-rate drive level), so the model's own noise
// and the signal scale together.
constexpr float kOutputGain=10.f;

// Working state, held in locals for one block. Between blocks it lives in the
// voice's StringBow::State (the Physical workspace has no room for more):
// force = last junction output, phase = attack (+2 while slipping),
// grain = rough noise, noiseLow = grip ratio, random = generator.
struct State { bool slipping=false; float rough=0,attack=0,rho=0,last=0; uint32_t random=0x2545f491u; };
NATURAL_BOW_INLINE State load(const StringBow::State& b){
  State s;s.slipping=b.phase>=2;s.attack=s.slipping?b.phase-2:b.phase;
  s.rough=b.grain;s.rho=b.noiseLow;s.last=b.force;s.random=b.random;return s;
}
NATURAL_BOW_INLINE void store(StringBow::State& b,const State& s){
  b.phase=s.slipping?s.attack+2:s.attack;b.grain=s.rough;b.noiseLow=s.rho;b.force=s.last;b.random=s.random;
}
// Note-on or a change of bow: grip ramps from the clean minimum again. Zero is
// also a valid Clean bow phase, so either bow can start from this state.
NATURAL_BOW_INLINE void begin(StringBow::State& b){b.phase=0;b.grain=0;b.noiseLow=0;}
struct Block { float vb,vbStep,rho,rhoStep,jitter,noise,w; bool rough; };

NATURAL_BOW_INLINE float lift(float control){const float l=std::min(1.f,control*(1/kLift));return l*l*(3-2*l);}
NATURAL_BOW_INLINE float pressure(float control,float speed){return std::clamp(control*(1+kSlowBoost*(1-2*speed)),0.f,kPressureMax);}
NATURAL_BOW_INLINE float velocity(float force,float speed){return lift(std::sqrt(std::max(0.f,force)))*(kSpeedFloor+kSpeedRange*speed);}

// Block-rate preparation. force is the squared Bow force control, as stored by
// the kernel; force0/speed0 are the block-start values and force1/speed1 the
// block-end values. Bow velocity and grip ramp per sample across the block.
NATURAL_BOW_INLINE Block prepare(State& s,float force0,float force1,float speed0,float speed1,float texture,float hz){
  Block b;
  const float control=std::sqrt(std::max(0.f,force1)),x=pressure(control,speed1);
  const float r=kPitchRef/std::max(hz,1.f),comp=r<1?r*std::sqrt(std::sqrt(r)):1;
  s.attack=std::min(1.f,s.attack+kAttackPerBlock);
  const float target=kRhoLow+(kRhoHigh-kRhoLow)*x*x*comp*s.attack;
  if(s.rho<=0)s.rho=target;
  b.rho=s.rho;b.rhoStep=(target-s.rho)*(1.f/128);s.rho=target;
  b.vb=velocity(force0,speed0);b.vbStep=(velocity(force1,speed1)-b.vb)*(1.f/128);
  const float e=std::clamp((std::min(x,1.f)-kJitterStart)*(1/(1-kJitterStart)),0.f,1.f),rough=e*e*(3-2*e);
  b.jitter=(kJitterMax*rough+kRoughTexture*texture)*s.attack;
  b.noise=kNoiseMax*rough+kRoughTexture*texture;
  b.w=kW+kWTexture*texture*texture;
  b.rough=b.jitter>1e-4f||b.noise>1e-4f;
  return b;
}

// Low-passed rosin noise, refreshed every fourth sample. The response matches
// four samples of a .35 one-pole, and the input keeps the same variance
// (one-pole variance a/(2-a) for white input of unit variance).
constexpr float kNoiseResponse=1-(1-.35f)*(1-.35f)*(1-.35f)*(1-.35f);
constexpr float kNoiseInput=.5498f; // sqrt((.35/1.65)/(a/(2-a))), a=kNoiseResponse
NATURAL_BOW_INLINE void noise(State& s){
  s.random=s.random*1664525u+1013904223u;
  s.rough+=kNoiseResponse*(kNoiseInput*float(int32_t(s.random))*4.656613e-10f-s.rough);
}
// One sample. history is the incoming string velocity at the bow; vb and rho
// are this sample's bow velocity and grip. Sticking costs a multiply, a
// subtract, an absolute value and a compare; slipping adds one square root.
template<bool rough> NATURAL_BOW_INLINE float step(State& s,float history,float vb,float rho,const Block& c,float room){
  const float relative=vb-history,m=std::abs(relative);
  float limit=rho*vb;
  if constexpr(rough)limit+=limit*c.jitter*s.rough;
  float friction=relative;
  if(s.slipping||m>limit){
    // m - slip = limit*(k + (1-k)*v0/(v0+slip))  ->  slip^2 + B slip + C = 0
    const float dynamic=limit*kDynamic,v0=c.w*vb;
    const float B=v0-m+dynamic,C=v0*(limit-m),disc=B*B-4*C;
    const float slip=disc>0?.5f*(std::sqrt(disc)-B):0;
    s.slipping=slip>0;
    if(s.slipping){
      float f=m-slip;
      if constexpr(rough)f+=c.noise*dynamic*s.rough;
      friction=relative<0?-f:f;
    }
  }
  return std::clamp(friction,-room,room);
}
}
