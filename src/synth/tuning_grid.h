#pragma once
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstring>

// Main owns the selected tuning and publishes this prepared pitch grid.
// Audio only evaluates bounded interpolation/nearest-pitch math at block rate.
// The grid is runtime configuration, never part of a sound preset.
namespace SynthTuning {
constexpr unsigned kMaxSteps=1024;
inline uint32_t bits(float value){uint32_t word;std::memcpy(&word,&value,4);return word;}
inline float number(uint32_t word){float value;std::memcpy(&value,&word,4);return value;}
inline uint32_t hashWord(uint32_t hash,uint32_t word){for(unsigned i=0;i<4;++i){hash^=uint8_t(word>>(8*i));hash*=16777619u;}return hash;}
struct Grid {
 unsigned count=12;float root=8.78135971352466f,period=1.f;
 float pitch[kMaxSteps]={};
 Grid(){for(unsigned i=0;i<12;++i)pitch[i]=float(i)/12.f;}
 bool valid()const{
  if(!count||count>kMaxSteps||!std::isfinite(root)||std::fabs(root)>256||!std::isfinite(period)||period<=0||pitch[0]!=0)return false;
  for(unsigned i=0;i<count;++i)if(!std::isfinite(pitch[i])||pitch[i]<0||pitch[i]>=period||(i&&pitch[i]<=pitch[i-1]))return false;
  return true;
 }
 uint32_t checksum()const{uint32_t h=hashWord(2166136261u,count);h=hashWord(h,bits(root));h=hashWord(h,bits(period));for(unsigned i=0;i<count;++i)h=hashWord(h,bits(pitch[i]));return h;}
 struct Position{float low,high,cycle,fraction;unsigned degree;};
 Position locate(float logHz)const{
  float cycle=std::floor((logHz-root)/period);
  if(!std::isfinite(cycle))return {logHz,logHz,0,0,0};
  const float base=root+cycle*period,x=std::clamp(logHz-base,0.f,period);
  unsigned lo=0,hi=count;
  while(lo+1<hi){const unsigned mid=(lo+hi)/2;if(pitch[mid]<=x)lo=mid;else hi=mid;}
  const float a=pitch[lo],b=lo+1<count?pitch[lo+1]:period;
  return {base+a,base+b,cycle,std::clamp((x-a)/(b-a),0.f,1.f),lo};
 }
 float nearest(float logHz)const{const auto p=locate(logHz);return p.fraction<.5f?p.low:p.high;}
 float offset(float logHz,float steps)const{
  if(steps==0)return logHz;
  const auto p=locate(logHz);const float relative=p.fraction+steps;
  const int shift=int(std::floor(relative)),index=int(p.degree)+shift;
  int cycle=index/int(count),degree=index%int(count);if(degree<0){degree+=int(count);--cycle;}
  const float a=pitch[degree],b=unsigned(degree)+1<count?pitch[degree+1]:period;
  return root+(p.cycle+cycle)*period+a+(relative-shift)*(b-a);
 }
};
// A rejected or interrupted stream cannot replace the published grid.
struct Transfer{
 Grid grid;uint32_t revision=0;unsigned received=0;bool active=false;
 bool begin(unsigned count,float root,float period,uint32_t id){active=id&&count&&count<=kMaxSteps&&std::isfinite(root)&&std::fabs(root)<=256&&std::isfinite(period)&&period>0;if(!active)return false;grid.count=count;grid.root=root;grid.period=period;revision=id;received=0;return true;}
 bool write(unsigned at,float value,uint32_t id){if(!active||id!=revision||at!=received||at>=grid.count||!std::isfinite(value)){active=false;return false;}grid.pitch[received++]=value;return true;}
 bool complete(uint32_t hash,uint32_t id){const bool ok=active&&id==revision&&received==grid.count&&grid.valid()&&grid.checksum()==hash;active=false;return ok;}
};
}
