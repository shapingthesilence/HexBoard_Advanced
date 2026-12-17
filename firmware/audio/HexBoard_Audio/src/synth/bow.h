#pragma once
#include <algorithm>
#include <cmath>
#include <stdint.h>
namespace StringBow {
// Stribeck friction: high sticking friction, falling sliding friction. An
// immutable table avoids divisions/powers in the sample loop. No particles.
constexpr float friction[33]={
0.000000000f,0.121183432f,0.221453287f,0.288234190f,0.320000000f,0.323191516f,0.307200000f,0.280679771f,0.250000000f,0.219167658f,0.190362879f,0.164558072f,0.142011834f,0.122603106f,0.106035503f,0.091952922f,0.080000000f,0.069850492f,0.061217983f,0.053857439f,0.047562426f,0.042160572f,0.037508658f,0.033487938f,0.030000000f,0.026963206f,0.024309715f,0.021983020f,0.019935920f,0.018128873f,0.016528641f,0.015107198f,0.013840830f};
inline float curve(float slip) {
  const float x=std::min(32.f,std::abs(slip)*8);
  const unsigned i=std::min(31u,unsigned(x));
  const float f=friction[i]+(x-i)*(friction[i+1]-friction[i]);
  return slip<0 ? -f : f;
}
struct State { float force=0,phase=0,grain=0,noiseLow=0; uint32_t random=0x9e3779b9u; };
struct Coefficients {
  float linear,cubic,scrape,friction,slip,response,grain,noise,grainResponse=.02f,noiseResponse=.4f;
  Coefficients(float speed,float force) {
    const float slow=std::max(0.f,1-2*speed),fast=std::max(0.f,2*speed-1);
    const float middle=1-slow-fast,grip=.7f*force;
    linear=(1-grip)*1.5f*middle;cubic=(1-grip)*(slow-.5f*middle);
    scrape=(1-grip)*fast;friction=3*grip;slip=.5f+6*speed;
    response=.45f+.5f*speed;grain=1.2f*slow;noise=.06f*fast;
  }
};
inline float step(State& s,float localVelocity,const Coefficients& c,float force,float increment) {
  // Pitch-guided contact cycle; prepared shape coefficients are block-rate.
  s.phase+=increment;if(s.phase>=1)s.phase-=1;
  const float motion=s.phase<.5f ? 4*s.phase-1 : 3-4*s.phase;
  const float contact=motion*(c.linear+c.cubic*motion*motion)+c.scrape*std::clamp(4*motion,-1.f,1.f)+c.friction*curve(motion*c.slip-.15f*localVelocity);
  s.random^=s.random<<13;s.random^=s.random>>17;s.random^=s.random<<5;
  const float noise=float(s.random>>8)*(2.f/16777216.f)-1;
  s.grain+=c.grainResponse*(noise-s.grain);s.noiseLow+=c.noiseResponse*(noise-s.noiseLow);
  const float target=.043f*force*(contact*(1+c.grain*s.grain)+c.noise*(noise-s.noiseLow));
  s.force+=c.response*(target-s.force);
  return s.force;
}
inline float step(State& s,float localVelocity,float speed,float force,float increment) {
  return step(s,localVelocity,Coefficients(speed,force),force,increment);
}
}
