#pragma once
#include <algorithm>
#include <cmath>
#include <stdint.h>
#include "sample_exciter.h"
#include "protocol.h"

namespace StringImpact {
constexpr float sampleRate=44100.f, pi=3.14159265358979323846f;
struct Material {
  unsigned duration=40;
  float pole=0, resonance=0, a=0, b=0, ringGain=0, restitution=.65f;
};
// Shared immutable 17-point coefficient tables replace event-time transcendental
// work. Linear interpolation gives continuous macros with tiny SRAM/flash cost.
struct HardPoint { float duration,pole,cosine,sine,restitution; };
struct RingPoint { float radius,gain,tail; };
constexpr HardPoint hardPoints[17]={
  {176.000000000f,0.773788620f,0.991790014f,0.127877162f,0.300000000f},
  {138.930265478f,0.765649395f,0.991167059f,0.132619234f,0.336250000f},
  {109.668287875f,0.741741809f,0.989162214f,0.146826815f,0.372500000f},
  {86.569570165f,0.703543224f,0.985368488f,0.170437502f,0.408750000f},
  {68.335985030f,0.653347179f,0.979111156f,0.203325708f,0.445000000f},
  {53.942821261f,0.594035591f,0.969454667f,0.245270562f,0.481250000f},
  {42.581195900f,0.528805693f,0.955215308f,0.295911668f,0.517500000f},
  {33.612595743f,0.460887563f,0.934982555f,0.354693700f,0.553750000f},
  {26.532993466f,0.393286523f,0.907152711f,0.420801567f,0.590000000f},
  {20.944521740f,0.328577902f,0.869978956f,0.493088851f,0.626250000f},
  {16.533113441f,0.268771273f,0.821642179f,0.570003622f,0.662500000f},
  {13.050851361f,0.215249700f,0.760346775f,0.649517345f,0.698750000f},
  {10.302035479f,0.168778636f,0.684444862f,0.729064628f,0.735000000f},
  {8.132184796f,0.129570937f,0.630426997f,0.776248543f,0.771250000f},
  {6.419355640f,0.097389680f,0.715866849f,0.698236818f,0.807500000f},
  {5.067288541f,0.071669353f,0.791724252f,0.610878636f,0.843750000f},
  {3.999998536f,0.051637980f,0.856983795f,0.515343356f,0.880000000f}
};
constexpr RingPoint ringPoints[17]={
  {0.992469915f,0.000000000f,1102.500000000f},
  {0.995475121f,0.001125000f,1598.625000000f},
  {0.996765850f,0.002250000f,2094.750000000f},
  {0.997483645f,0.003375000f,2590.875000000f},
  {0.997940693f,0.004500000f,3087.000000000f},
  {0.998257233f,0.005625000f,3583.125000000f},
  {0.998489426f,0.006750000f,4079.250000000f},
  {0.998667022f,0.007875000f,4575.375000000f},
  {0.998807252f,0.009000000f,5071.500000000f},
  {0.998920786f,0.010125000f,5567.625000000f},
  {0.999014584f,0.011250000f,6063.750000000f},
  {0.999093382f,0.012375000f,6559.875000000f},
  {0.999160510f,0.013500000f,7056.000000000f},
  {0.999218384f,0.014625000f,7552.125000000f},
  {0.999268792f,0.015750000f,8048.250000000f},
  {0.999313092f,0.016875000f,8544.375000000f},
  {0.999352332f,0.018000000f,9040.500000000f}
};
inline float lerp(float a,float b,float x) { return a+x*(b-a); }
inline Material resolve(float hardness,float resonance) {
  const float h=std::clamp(hardness,0.f,1.f)*16, r=std::clamp(resonance,0.f,1.f)*16;
  const unsigned hi=std::min(15u,unsigned(h)),ri=std::min(15u,unsigned(r));
  const float hf=h-hi,rf=r-ri;
  const auto &x=hardPoints[hi],&y=hardPoints[hi+1];
  const auto &u=ringPoints[ri],&v=ringPoints[ri+1];
  Material m;
  m.duration=unsigned(std::round(lerp(x.duration,y.duration,hf)));
  m.pole=lerp(x.pole,y.pole,hf); m.resonance=resonance;
  const float radius=lerp(u.radius,v.radius,rf);
  m.a=2*radius*lerp(x.cosine,y.cosine,hf);m.b=radius*radius;
  m.ringGain=lerp(u.gain,v.gain,rf)*lerp(x.sine,y.sine,hf);
  m.restitution=lerp(x.restitution,y.restitution,hf);
  return m;
}
struct Pulse { unsigned age=0, length=0, contactSamples=0, wait=0, shape=0; bool looping=false,exitAfterWrap=false;unsigned sampleEnd=0;unsigned sampleIndex=0,sampleRemainder=0,sampleCachedIndex=~0u; float sampleValue=0,sampleStep=0,direct=0, amplitude=0, inverseContactSamples=0, pole=0, filter=0, displacement=0, displacementRest=0, displacementValue=0, displacementStep=0, displacementPole=0, displacementGain=0, front=.25f, back=.75f; };
struct State {
  Pulse pulses[2];
  float y1=0,y2=0,a=0,b=0,ringGain=0,front=.25f,back=.75f;
  unsigned tail=0;
};
inline void begin(State& s,const Material& m,float velocity,float strength,float position,float period=sampleRate/220,float loopRatio=1,bool mainStrike=true) {
  auto& p=s.pulses[s.pulses[0].length==0 ? 0 : s.pulses[1].length==0 ? 1 : s.pulses[0].age>s.pulses[1].age ? 0 : 1];
  p={}; p.contactSamples=std::max(4u,unsigned(std::round(std::min(m.duration*(1-.25f*velocity),.35f*period))));
  p.inverseContactSamples=1.f/p.contactSamples;
  p.pole=m.pole*(1-.12f*velocity);
  const float omega=2*pi/period;
  const float filterComp=std::sqrt(1+p.pole*p.pole-2*p.pole*std::cos(omega))/(1-p.pole);
  const float positionComp=std::min(3.f,.9f/std::max(.2f,std::sin(pi*position*loopRatio)));
  const float energy=std::clamp(velocity,0.f,1.f)*strength*filterComp*positionComp;
  // Integrate the finite contact into a short, leaky displacement response.
  // Its area is calibrated independently of the narrow audible transient.
  // This avoids the weak fundamental / large click of a short velocity impulse.
  // Repeated collisions retain the shared pulse/material ring, without this
  // extra note-on body emphasis or its longer processing tail.
  const float response=std::max(.2f*period,.7f*p.contactSamples);
  p.displacementPole=std::exp(-1/response);
  p.displacementGain=mainStrike ? 2.25f*energy/(.53333333f*p.contactSamples) : 0;
  p.length=p.contactSamples+(mainStrike ? unsigned(std::ceil(5*response)) : 32u);
  p.amplitude=.10f*energy*std::sqrt(8.f/p.contactSamples)*(1-.22f*m.resonance);
  p.front=(1-position)*.5f; p.back=(1+position)*.5f;
  // One aggregate ringing object per voice. Retarget only at impacts, where
  // the new attack masks the transition. Attenuate old state on material edits
  // to avoid pumping energy when poles move; never reset an overlapping tail.
  if(s.tail && (s.a!=m.a || s.b!=m.b)) { s.y1*=.5f; s.y2*=.5f; }
  // One aggregate striker follows the latest collision. Its transient masks
  // the spatial retarget; sharing injection avoids a second four-tap write.
  s.front=p.front; s.back=p.back;
  s.a=m.a; s.b=m.b; s.ringGain=m.ringGain;
  s.y1+=.42f*energy*std::sqrt(8.f/p.contactSamples)*(1-.22f*m.resonance)*m.ringGain*(.7f+.3f*velocity);
  s.tail=m.resonance>0 ? unsigned(sampleRate*(.025f+.18f*m.resonance)) : s.tail;
}
// Only a scrape needs a different contact waveform. The other attacks
// prepare the existing filter, displacement and two pulse slots at onset.
inline void beginNote(State& s,const Material& material,float velocity,float position,float period,float loopRatio,unsigned mode) {
  Material m=material;
  if(mode==MusicalSpi::kFelt){
    // A harder blow compresses the felt and lets more of the tap through.
    m.duration=std::max(m.duration,unsigned(std::min(176.f,(.32f-.12f*velocity)*period)));
    m.pole=std::max(m.pole,.88f-.16f*velocity);
    m.ringGain*=.25f+.35f*velocity;
  }else if(mode==MusicalSpi::kScrape){
    // Leave room for the four ridges even with a hard striker.
    m.duration=80u+m.duration/2;
  }else if(mode==MusicalSpi::kPluck){
    // A pick releases the string quickly. Suppress the struck object's
    // ring and let displacement carry the note after the pick slips off.
    m.duration=std::max(4u,m.duration/3);
    m.ringGain*=.15f;
  }
  const bool twice=mode==MusicalSpi::kDoubleStrike;
  begin(s,m,velocity,twice?.78f:1.f,position,period,loopRatio);
  auto& first=s.pulses[0];
  if(mode==MusicalSpi::kPluck){
    first.amplitude*=-.35f;
    first.displacementGain*=1.1f;
  }else if(mode==MusicalSpi::kScrape){
    if(first.contactSamples>=16)first.shape=3;
  }else if(twice){
    // Let the second tap land slightly farther up the string. Avoid
    // retargeting the first tap's resonator before the second is heard.
    m.ringGain=0;
    begin(s,m,velocity,.56f,std::min(position+.035f,.95f),period,loopRatio);
    s.pulses[1].wait=unsigned(std::clamp(353.f+.65f*period,397.f,882.f));
    s.front=first.front;s.back=first.back;s.ringGain=material.ringGain;
  }
}
// Recorded excitation retains the PCM spectrum and has no material oscillator.
inline void beginSample(Pulse& p,const SampleExciter::Buffer& sample,float velocity,float position,float period) {
  p={};p.shape=4;p.looping=sample.loop.mode!=0;
  const float response=std::max(.2f*period,44.1f);
  const float pole=std::exp(-1/response);
  p.displacementPole=pole*pole*pole*pole;
  p.length=unsigned(std::ceil(sample.length*(44100.f/16000)))+unsigned(std::ceil(5*response));
  p.sampleEnd=sample.length+unsigned(std::ceil(5*response*(16000.f/44100)));
  const float energy=velocity*sample.gain;
  p.amplitude=.32f*energy;
  p.displacementGain=(1-p.displacementPole)*2.f*energy;
  p.front=(1-position)*.5f;p.back=(1+position)*.5f;
}
inline void releaseSample(Pulse& p,const SampleExciter::Buffer& sample){
  if(!p.looping||sample.loop.mode!=1)return;
  // If release falls inside the prepared seam, finish this wrap once. The
  // next pass uses the original waveform through the loop end into its tail.
  if(p.sampleIndex>=unsigned(sample.loop.end-sample.loop.crossfade))p.exitAfterWrap=true;
  else p.looping=false;
}
inline float pulse(Pulse& p,const SampleExciter::Reader* reader=nullptr) {
  if(!p.length) return 0;
  if(p.wait) { --p.wait;return 0; }
  if(p.shape==4){
    if(p.sampleCachedIndex!=p.sampleIndex){p.sampleValue=reader?reader->sample(p.sampleIndex,p.sampleRemainder):0;p.sampleStep=reader?reader->step(p.sampleIndex):0;p.sampleCachedIndex=p.sampleIndex;}
    const float x=p.sampleValue;p.sampleValue+=p.sampleStep;
    p.sampleRemainder+=16000;if(p.sampleRemainder>=44100){p.sampleRemainder-=44100;++p.sampleIndex;
      if(p.looping && reader && p.sampleIndex==reader->loopEnd){p.sampleIndex=reader->loopResume;if(p.exitAfterWrap)p.looping=false;}
      if(p.sampleEnd&&!p.looping&&p.sampleIndex>=p.sampleEnd)p.length=0;}
    p.filter=x;p.direct=x*p.amplitude; // PCM bypasses the procedural material filter.
    // The waveform supplies texture; a bounded envelope supplies initial body.
    // Process the latter at quarter rate, without rectified DC filling the loop.
    if((p.age&3)==0){
      p.displacement=p.displacementPole*p.displacement+std::abs(p.filter)*p.displacementGain;
      // Remove steady pressure from the added energy branch, not the sample.
      // A 20 Hz leak at quarter rate preserves attacks without a DC rail.
      p.displacementRest+=.0113343f*(p.displacement-p.displacementRest);
      p.displacementStep=(p.displacement-p.displacementRest-p.displacementValue)*.25f;
    }
    p.displacementValue+=p.displacementStep;
    ++p.age;if(!p.sampleEnd&&p.age>=p.length)p.length=0;
    return p.filter*p.amplitude+p.displacementValue;
  }
  float shape=0;
  if(p.age<p.contactSamples) {
    const float x=(p.age+.5f)*p.inverseContactSamples;
    const float t=x*(1-x); // Smooth quartic bell, zero slope at both ends.
    // Slight asymmetry avoids deep spectral nulls at particular high notes.
    shape=16*t*t*(1.5f-x);
    if(p.shape==3) { // Four ridges in one finite scrape, with unchanged support.
      const float phase=x*4-unsigned(x*4);
      const float ridge=phase*(1-phase);
      // Four separate teeth with the original bell’s mean area (8/15).
      shape=16.f*ridge*ridge*(1.5f-x);
    }
  }
  p.filter=shape+p.pole*(p.filter-shape);
  if(p.displacementGain>0) p.displacement=p.displacementPole*p.displacement+p.filter*p.displacementGain;
  if(++p.age==p.length) { p.length=0; }
  return p.filter*p.amplitude+p.displacement;
}
inline float ring(State& s) {
  if(!s.tail) return 0;
  const float y=s.a*s.y1-s.b*s.y2;
  s.y2=s.y1; s.y1=y;
  if(!--s.tail) s.y1=s.y2=0;
  return y;
}
inline float random(uint32_t& seed) {
  seed^=seed<<13; seed^=seed>>17; seed^=seed<<5;
  return float(seed>>8)/16777216.f;
}
inline unsigned wait(uint32_t& seed,float rate,float randomness,float& drift) {
  drift=.65f*drift+.35f*(2*random(seed)-1);
  const float factor=1+randomness*(.65f*drift+.35f*(2*random(seed)-1));
  return unsigned(std::max(353.f,sampleRate/rate*factor));
}
}
