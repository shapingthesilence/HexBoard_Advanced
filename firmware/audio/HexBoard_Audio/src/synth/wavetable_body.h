#pragma once
#include <cmath>
#include <cstdint>

// Prepared four-mode stereo body. All tuning/preset decisions are block-rate;
// the sample kernel owns only excitation, bounded rotations, ramps and mixing.
namespace WavetableBody {
constexpr unsigned kModes=4;
struct Pole{float c=0,s=0,re=0,im=0,hz=-1,seconds=-1;};
struct Mode{
 Pole poles[2];float low=-100,high=-100;
 float feed=0,air=0,left=1,right=1,gain[2]={},target[2]={};
};
// key: the pitch and settings the modes were tuned for (the engine's hash).
struct State{Mode modes[kModes];float previous=0,mix=0,level=1,age=0;uint32_t noise=1,key=0;};
inline void silence(Mode& m){for(auto& p:m.poles){p.re=p.im=0;}m.gain[0]=m.gain[1]=0;}
// A body at Mix 0 contributes nothing; its modes are cleared so a later rise
// in Mix starts from silence rather than stale energy.
inline void rest(State& state,unsigned frames){for(auto& m:state.modes)silence(m);state.previous=0;state.key=0;state.age+=frames/44100.f;}
inline float poleRadius(float seconds){ return std::exp(-6.9077553f/(44100.f*seconds)); }
inline void prepare(Pole& p,float hz,float seconds,float r){
 if(p.hz==hz&&p.seconds==seconds)return;
 const float w=6.2831853f*hz/44100.f;
 p.c=r*std::cos(w);p.s=r*std::sin(w);p.hz=hz;p.seconds=seconds;
}
// Preserve a live tuned mode when it becomes the adjacent bank's endpoint.
inline void endpoints(Mode& m,float low,float high){
 if(low==m.low&&high==m.high)return;
 if(low==m.high){m.poles[0]=m.poles[1];m.poles[1]={};m.gain[0]=m.gain[1];m.gain[1]=0;}
 else if(high==m.low){m.poles[1]=m.poles[0];m.poles[0]={};m.gain[1]=m.gain[0];m.gain[0]=0;}
 m.low=low;m.high=high;
}
template<bool Crossfade> inline void render(State& state,const float* __restrict input,float* __restrict l,float* __restrict r,unsigned count,float mixTarget,float levelTarget){
 Pole poles[kModes][Crossfade?2:1];float feed[kModes],air[kModes],left[kModes],right[kModes],g[kModes][Crossfade?2:1],step[kModes][Crossfade?2:1];
 for(unsigned j=0;j<kModes;++j){auto& m=state.modes[j];feed[j]=m.feed;air[j]=m.air;left[j]=m.left;right[j]=m.right;
  for(unsigned b=0;b<(Crossfade?2u:1u);++b){poles[j][b]=m.poles[b];g[j][b]=m.gain[b];step[j][b]=(m.target[b]-m.gain[b])/count;}}
 float previous=state.previous,mix=state.mix,level=state.level;const float dm=(mixTarget-mix)/count,dl=(levelTarget-level)/count;uint32_t noise=state.noise;
 for(unsigned i=0;i<count;++i){
  const float mono=input[i],x=mono+1.8f*(mono-previous);previous=mono;
  noise^=noise<<13;noise^=noise>>17;noise^=noise<<5;const float grit=mono*float(int32_t(noise))*(1.f/2147483648.f);
  float wetL=0,wetR=0;
  for(unsigned j=0;j<kModes;++j){float y=0;const float excitation=feed[j]*x+air[j]*grit;
   for(unsigned b=0;b<(Crossfade?2u:1u);++b){auto& p=poles[j][b];const float re=p.c*p.re-p.s*p.im+excitation;p.im=p.s*p.re+p.c*p.im;p.re=re;g[j][b]+=step[j][b];y+=2.f*re*g[j][b];}
   wetL+=y*left[j];wetR+=y*right[j];}
  mix+=dm;level+=dl;l[i]+=(wetL*level-l[i])*mix;r[i]+=(wetR*level-r[i])*mix;
 }
 for(unsigned j=0;j<kModes;++j)for(unsigned b=0;b<(Crossfade?2u:1u);++b){state.modes[j].poles[b]=poles[j][b];state.modes[j].gain[b]=state.modes[j].target[b];}
 state.previous=previous;state.noise=noise;state.mix=mixTarget;state.level=levelTarget;state.age+=count/44100.f;
}
}
