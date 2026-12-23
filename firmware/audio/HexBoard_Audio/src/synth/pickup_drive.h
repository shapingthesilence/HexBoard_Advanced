#pragma once
#include <cmath>
#include <cstdint>
#include <cstring>
#include <algorithm>
#include "hot_path.h"

// Per-string stereo signal, after pickup width and direct sound, before summing.
// One reference per eight frames. Only the cubic shapes need its reciprocal.
namespace PickupDrive {
// Positive IEEE sample magnitudes sort in unsigned bit order.
__attribute__((always_inline)) inline uint32_t magnitude(float x){
  uint32_t bits;memcpy(&bits,&x,sizeof(bits));return bits&0x7fffffffu;
}
struct State {
  float peak=0,dc[2]={},mix=0;
  unsigned model=0;
};
__attribute__((always_inline)) inline float limit(float x,float low,float high){
  return x<low?low:x>high?high:x;
}
__attribute__((always_inline)) inline float soft(float x){
  x=limit(x,-1.5f,1.5f);
  return x*(1-(4.f/27)*x*x);
}
// A compact branch tree stays in the resident code image, with no indirect
// dispatch or duplicated unrolled loops for the six shapes.
#if defined(__GNUC__) && !defined(__clang__)
#pragma GCC push_options
#pragma GCC optimize ("O2","no-jump-tables","no-unroll-loops")
#endif
template<unsigned N>
HB_PHYSICAL_PART("pickup_drive") __attribute__((noinline,flatten)) void process(State& s,float* l,float* r,unsigned model,float target){
  static_assert(N%8==0);
  // Pass through dry at a character change. Never carry rectifier DC into Bias.
  if(s.model!=model){
    if(s.mix>0)target=0;
    else{s.model=model;s.dc[0]=s.dc[1]=0;}
  }
  const float step=(target-s.mix)/N;
  // Keep the followers in registers across the stereo loop.
  float dc[2]={s.dc[0],s.dc[1]};
  for(unsigned i=0;i<N;i+=8){
    float p=s.peak*.998002f;if(p<.002f)p=.002f;
    uint32_t peak=magnitude(p);
    for(unsigned j=i;j<i+8;++j)peak=std::max(peak,std::max(magnitude(l[j]),magnitude(r[j])));
    memcpy(&p,&peak,sizeof(p));
    s.peak=p;
    const float d=s.mix+4*step;
    auto apply=[&](auto shape) __attribute__((always_inline)){
      float mix=s.mix;
      for(unsigned j=i;j<i+8;++j){
        mix+=step;
        l[j]+=mix*(shape(l[j],0)-l[j]);
        r[j]+=mix*(shape(r[j],1)-r[j]);
      }
    };
    auto blockDC=[&](float y,unsigned c) __attribute__((always_inline)){
      dc[c]+=.002f*(y-dc[c]);
      return limit(y-dc[c],-p,p);
    };
    switch(s.model){
      case 6:{const float k=(1+2*d)/p;apply([&](float x,unsigned) __attribute__((always_inline)){return .68f*p*soft(k*x);});break;}
      case 7:apply([&](float x,unsigned) __attribute__((always_inline)){return .52f*limit(x*(1+5*d),-p,p);});break;
      case 8:apply([&](float x,unsigned) __attribute__((always_inline)){
        const float y=p-std::abs(std::abs(x)*(1+2*d)-p);
        return .95f*(x<0?-y:y);
      });break;
      case 9:{const float k=6/p;apply([&](float x,unsigned c) __attribute__((always_inline)){
        return blockDC(x<0?.23f*p*soft(k*x):1.45f*x,c);
      });break;}
      case 10:apply([&](float x,unsigned c) __attribute__((always_inline)){return blockDC(2*std::abs(x),c);});break;
      default:apply([&](float x,unsigned) __attribute__((always_inline)){
        const float y=limit((std::abs(x)-.22f*p)*6,0.f,.72f*p);
        return x<0?-y:y;
      });break;
    }
    s.mix+=8*step;
  }
  s.dc[0]=dc[0];s.dc[1]=dc[1];s.mix=target;
  if(!target){s.peak=0;s.dc[0]=s.dc[1]=0;s.model=0;}
}
#if defined(__GNUC__) && !defined(__clang__)
#pragma GCC pop_options
#endif
}
