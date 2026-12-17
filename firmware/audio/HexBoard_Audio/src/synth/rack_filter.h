#pragma once
#include <algorithm>
#include <cmath>
#if __has_include("fx_rack.h")
#include "fx_rack.h"
#else
#include "../../../../../src/synth/fx_rack.h"
#endif
// Stereo TPT state-variable filter: two integrator states/channel, no delay
// buffers, and no transcendentals in the sample loop. Normalized band output
// has unity peak; resonance runs from Q 0.3 to 8 on an exponential scale
// (SynthFx::filterQ). Coefficients ramp every sample.
namespace RackFilter {
struct Coefficients {float a1=1,a2=0,a3=0,k=2,mix=0,low=1,band=0,high=0;};
// gain is the bell's level at the cutoff, or a shelf's above or below it.
inline Coefficients resolve(float cutoff,float resonance,float mix,unsigned mode,float gain=1){
 const float hz=20.f*std::exp2(9.813781f*std::clamp(cutoff,0.f,1.f));
 const float g=std::tan(3.141592654f*hz/44100.f);
 // A bell cut mirrors the boost of the same amount: its damping rises with
 // the cut, or the dip would be far narrower than the peak.
 const float k=(mode==4&&gain<1&&gain>0?1.f/gain:1.f)/SynthFx::filterQ(resonance);
 const float a1=1/(1+g*(g+k)),a2=g*a1;
 // Weights of low, normalized band and high. Their unity sum reconstructs x.
#if defined(__arm__) && defined(ARDUINO)
 __attribute__((section(".hb_rack_data.filter_response_weights")))  // Rack image (rack and wavetable filters).
#endif
 static constexpr float weights[][3] = {
   {1,0,0}, {0,1,0}, {0,0,1},
   {1,0,1},       // Notch at cutoff.
   {1,1,1},       // Bell: unity skirts, gain at the cutoff.
   {1,0,.25f},    // Hollow low-pass: null above cutoff, airy high shelf.
   {1,1,1},       // High shelf: gain above the cutoff.
   {1,1,1},       // Low shelf: gain below the cutoff.
 };
 const auto& w = weights[mode < 8 ? mode : 0];
 return {a1,a2,g*a2,k,mix,mode==7?gain:w[0],mode==4?gain:w[1],mode==6?gain:w[2]};
}
struct State {
 Coefficients current;float ic1[2]={},ic2[2]={};
 void clear(){*this={};}
 // Per-block ramp from current to target; incremental ramps replace eight
 // multiplies and a divide per frame.
 static Coefficients slope(const Coefficients& c,const Coefficients& target,unsigned frames){
  const float inverse=1.f/frames;
  return {(target.a1-c.a1)*inverse,(target.a2-c.a2)*inverse,(target.a3-c.a3)*inverse,(target.k-c.k)*inverse,(target.mix-c.mix)*inverse,(target.low-c.low)*inverse,(target.band-c.band)*inverse,(target.high-c.high)*inverse};
 }
 static void advance(Coefficients& c,const Coefficients& d){c.a1+=d.a1;c.a2+=d.a2;c.a3+=d.a3;c.k+=d.k;c.mix+=d.mix;c.low+=d.low;c.band+=d.band;c.high+=d.high;}
 // Stable modes skip the unused response branches; transitions crossfade.
 static int mode(const Coefficients& c,const Coefficients& target){if(c.low!=target.low||c.band!=target.band||c.high!=target.high)return -1;
  if(c.band==0 && c.high==0)return 0;
  if(c.low==0 && c.high==0)return 1;
  if(c.low==0 && c.band==0)return 2;
  return -1;}
 float step(unsigned ch,const Coefficients& c,int mode,float x){
  const float v3=x-ic2[ch],v1=c.a1*ic1[ch]+c.a2*v3,v2=ic2[ch]+c.a2*ic1[ch]+c.a3*v3;
  ic1[ch]=2*v1-ic1[ch];ic2[ch]=2*v2-ic2[ch];
  const float y=mode==0?v2:mode==1?c.k*v1:mode==2?x-c.k*v1-v2:c.low*v2+c.band*c.k*v1+c.high*(x-c.k*v1-v2);
  return x+c.mix*(y-x);
 }
 template<class Read,class Write> void process(unsigned frames,const Coefficients& target,Read read,Write write){
  auto c=current;const auto d=slope(c,target,frames);const int m=mode(c,target);
  for(unsigned i=0;i<frames;++i){advance(c,d);for(unsigned ch=0;ch<2;++ch)write(i,ch,step(ch,c,m,read(i,ch)));}
  current=target;
 }
 // One channel of process(), for the two audio cores. Both channels see the
 // same ramp; call finish(target) once both have run.
 template<class Read,class Write> void processChannel(unsigned ch,unsigned frames,const Coefficients& target,Read read,Write write){
  auto c=current;const auto d=slope(c,target,frames);const int m=mode(c,target);
  for(unsigned i=0;i<frames;++i){advance(c,d);write(i,step(ch,c,m,read(i)));}
 }
 void finish(const Coefficients& target){current=target;}
};
}
