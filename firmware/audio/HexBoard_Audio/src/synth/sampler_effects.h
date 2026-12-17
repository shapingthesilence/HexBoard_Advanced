#pragma once
#include "ensemble.h"
#include "saturation.h"
#include <algorithm>

namespace SamplerEffects {
struct Output {
 SynthEnsemble::Ensemble<2> ensemble;
 float ring[SynthEnsemble::kRingFrames]={},phase[2]={};
 float ensembleMix=0,driveMix=0;
 Output(){ensemble.ring=ring;ensemble.mask=SynthEnsemble::kRingFrames-1;}
 void clearEnsemble(){
  std::fill_n(ring,SynthEnsemble::kRingFrames,0.f);ensemble.write=0;
  phase[0]=phase[1]=0;ensembleMix=0;
 }
 void clear(){clearEnsemble();driveMix=0;}
 static float approach(float current,float goal){
  return std::abs(goal-current)<.001f?goal:current+.25f*(goal-current);
 }
 void widen(float* samples,unsigned frames,unsigned rate,float amount){
  ensembleMix=approach(ensembleMix,amount);
  if(!ensembleMix)return;
  // The two tap phases stay within one wrap of [-pi, pi]. A corrected
  // parabola is sufficient at this LFO rate and keeps the hot stage in SRAM.
  const auto lfo=[](float x){
   if(x>3.14159265f)x-=6.2831853f;
   const float y=x*(1.27323954f-.405284735f*std::abs(x));
   return y+.225f*(y*std::abs(y)-y);
  };
  SynthEnsemble::prepare(ensemble,phase,frames,rate,ensembleMix,1,1,lfo);
  SynthEnsemble::renderEnsemble<2,2>(ensemble,samples,samples+1,frames);
 }
 void saturate(float* samples,unsigned frames,float amount){
  driveMix=approach(driveMix,amount);
  if(!driveMix)return;
  const float drive=1+15*driveMix,compensation=(1+drive)/drive;
  for(unsigned i=0;i<frames*2;++i){
   const float in=samples[i],clipped=SynthSaturation::softClip(in*drive,compensation);
   samples[i]=in+driveMix*(clipped-in);
  }
 }
};
}
