#pragma once

#include "audio_tuning.h"
#include <algorithm>
#include <cmath>

namespace SamplerEffects {
// Parallel two-pole modes on the dry piano bus. Allocate centres from actual
// strikes, with a quiet upper-octave response where the tuning has a match.
// The count and processing cost stay bounded for scales of any cardinality.
struct PianoResonance {
  static constexpr unsigned kModes=12, kBlock=128;
  static constexpr float kMinimum=6.f,kMaximum=11.f;
  struct Mode {
    float pitch=0, cosine=0, sine=0, real=0, imaginary=0;
    uint32_t age=0;
    bool primary=false;
  } modes[kModes];
  float retired[2]={}, peak=0,currentMix=1;
  bool opened=false,ringing=false;

  static float centre(float pitch){
    if(pitch<kMinimum)pitch+=std::ceil(kMinimum-pitch);
    if(pitch>kMaximum)pitch-=std::ceil(pitch-kMaximum);
    return pitch;
  }
  void clear(){*this={};}
  void silence(){const float saved=peak,mix=currentMix;clear();peak=saved;currentMix=mix;}
  void retire(unsigned i){
    auto& mode=modes[i];
    retired[i&1]+=mode.real*level(mode);
    mode={};
  }
  static float level(const Mode& mode){return mode.primary?.065f:.032f;}
  static void coefficients(Mode& mode,float pitch){
    mode.pitch=pitch;
    const float x=(6.283185307f/44100)*std::exp2(pitch), x2=x*x;
    // The highest centre is below 2.7 kHz. The small-angle series stays
    // within float precision here and keeps tuning math in the SRAM path.
    mode.cosine=1+x2*(-.5f+x2*(1.f/24+x2*(-1.f/720+x2/40320)));
    mode.sine=x*(1+x2*(-1.f/6+x2*(1.f/120+x2*(-1.f/5040+x2/362880))));
  }
  void select(float pitch,uint32_t age,bool primary,bool exact){
    if(!pitch)return;
    if(exact)for(auto& mode:modes)if(mode.pitch&&mode.age==age&&mode.primary==primary){
      if(mode.pitch!=pitch)coefficients(mode,pitch);
      return;
    }
    int candidate=-1;
    for(unsigned i=0;i<kModes;++i){
      auto& mode=modes[i];
      if(mode.pitch&&std::abs(mode.pitch-pitch)<.00001f){
        if(int32_t(age-mode.age)>0)mode.age=age;
        return;
      }
      if(candidate>=0&&!modes[candidate].pitch)continue;
      if(!mode.pitch||(primary&&(!mode.primary||int32_t(age-mode.age)>0)&&
         (candidate<0||(modes[candidate].primary&&!mode.primary)||
          (modes[candidate].primary==mode.primary&&int32_t(mode.age-modes[candidate].age)<0))))candidate=i;
    }
    if(candidate<0)return;
    retire(unsigned(candidate));
    auto& mode=modes[candidate];
    mode.age=age;mode.primary=primary;coefficients(mode,pitch);
  }
  void strike(const SynthTuning::Grid& grid,float pitch,uint32_t age,bool exact=false,bool gridReady=true){
    // Main has already mapped the fundamental. In particular, a held note
    // keeps this frequency while the next scale is being transferred.
    const float log=centre(pitch);
    select(log,age,true,exact);
    if(!gridReady||log+1>kMaximum)return;
    const float target=exact?grid.nearest(log)+1:log+1;
    const float octave=grid.nearest(target);
    if(std::abs(octave-target)<.035f)select(exact?log+1:octave,age,false,exact);
  }
  unsigned count()const{unsigned n=0;for(const auto& mode:modes)n+=mode.pitch!=0;return n;}
  // Solo replaces the dry block with the modes alone. The caller lifts the
  // dampers for the bank so the audition needs no pedal.
  void process(float* stereo,uint16_t pedal,float mix=1,bool solo=false){
    if(!pedal&&!ringing&&!retired[0]&&!retired[1]){currentMix=mix;if(solo)std::fill_n(stereo,2*kBlock,0.f);return;}
    if(!currentMix&&!mix){if(solo)std::fill_n(stereo,2*kBlock,0.f);return;}
    const float nextMix=std::abs(mix-currentMix)<.0001f?mix:currentMix+.25f*(mix-currentMix);
    const float mixStep=(nextMix-currentMix)/kBlock;
    const float lift=pedal*(1.f/65535);
    const float radius=.99825f+lift*.00164f;
    const float excitation=lift*lift*.00016f;
    float drive[kBlock];
    for(unsigned n=0;n<kBlock;++n)drive[n]=(stereo[2*n]+stereo[2*n+1])*excitation;
    if(solo)std::fill_n(stereo,2*kBlock,0.f);
    ringing=false;
    for(unsigned i=0;i<kModes;++i){
      auto& mode=modes[i];
      if(!mode.pitch)continue;
      const float c=radius*mode.cosine,s=radius*mode.sine,base=level(mode),step=base*mixStep;
      float amount=base*currentMix;
      float x=mode.real,y=mode.imaginary;
      for(unsigned n=0;n<kBlock;++n){
        const float next=c*x-s*y+drive[n];
        y=s*x+c*y;x=next;
        stereo[2*n+(i&1)]+=amount*x;
        amount+=step;
      }
      peak=std::max(peak,amount*std::abs(x));
      if(!nextMix||std::abs(x)+std::abs(y)<.000003f)x=y=0;
      mode.real=x;mode.imaginary=y;ringing|=x!=0||y!=0;
    }
    if(retired[0]||retired[1]){
      for(unsigned n=0;n<kBlock;++n){
        const float fade=(1-float(n+1)/kBlock)*(currentMix+mixStep*n);
        stereo[2*n]+=fade*retired[0];stereo[2*n+1]+=fade*retired[1];
      }
      retired[0]=retired[1]=0;
    }
    currentMix=nextMix;
  }
};
}
