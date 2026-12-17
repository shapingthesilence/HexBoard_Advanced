#pragma once
#include <algorithm>
#include <cmath>
#include <cstdint>
namespace Sampler {
// Wire units: milliseconds, cents, Hz/100 and normalized U16. One bounded
// control evaluation per voice/block; no oscillator/envelope sample loop.
constexpr unsigned kMotionBytes=64;
struct Motion {
 float delay=0,attack=.005f,hold=0,decay=.15f,sustain=1,release=.3f;
 float pitch=0,filter=0,vibratoRate=5,vibratoDepth=0,vibratoDelay=0,vibratoFade=0;
 float lfoRate=5,lfoDelay=0,lfoFade=0,lfoPitch=0,lfoFilter=0,lfoVolume=0;
 float volHoldKey=0,volDecayKey=0,modHoldKey=0,modDecayKey=0;
 uint8_t source=0,shape=0;
 bool active()const{return pitch||filter||vibratoDepth||lfoPitch||lfoFilter||lfoVolume;}
 float pitchBound()const{return std::abs(pitch)+vibratoDepth+std::abs(lfoPitch);}
};
inline bool decodeMotion(const uint8_t* p,Motion& m){
 auto u=[](const uint8_t* b){return uint16_t(b[0])|(uint16_t(b[1])<<8);};
 if(p[0]!=1||p[1]>3||p[2]>1||p[3])return false;
 for(unsigned i=48;i<64;++i)if(p[i])return false;
 m={};m.source=p[1];m.shape=p[2];
 float* times[]={&m.delay,&m.attack,&m.hold,&m.decay,&m.release,&m.vibratoDelay,&m.vibratoFade,&m.lfoDelay,&m.lfoFade};
 constexpr unsigned offsets[]={4,6,8,10,14,24,26,30,32};
 for(unsigned i=0;i<9;++i){const unsigned n=u(p+offsets[i]);if(n>20000)return false;*times[i]=n/1000.f;}
 m.sustain=u(p+12)/65535.f;m.pitch=int16_t(u(p+16));m.filter=int16_t(u(p+18));m.vibratoRate=u(p+20)/100.f;m.vibratoDepth=u(p+22);m.lfoRate=u(p+28)/100.f;m.lfoPitch=int16_t(u(p+34));m.lfoFilter=int16_t(u(p+36));m.lfoVolume=int16_t(u(p+38))/100.f;
 m.volHoldKey=int16_t(u(p+40));m.volDecayKey=int16_t(u(p+42));m.modHoldKey=int16_t(u(p+44));m.modDecayKey=int16_t(u(p+46));
 return std::abs(m.pitch)<=12000&&std::abs(m.filter)<=12000&&m.vibratoRate<=20&&m.vibratoDepth<=200&&m.lfoRate<=20&&std::abs(m.lfoPitch)<=1200&&std::abs(m.lfoFilter)<=12000&&std::abs(m.lfoVolume)<=24&&std::abs(m.volHoldKey)<=1200&&std::abs(m.volDecayKey)<=1200&&std::abs(m.modHoldKey)<=1200&&std::abs(m.modDecayKey)<=1200;
}
inline float keyTime(float seconds,float cents,float midi){if(seconds<=0)return 0;return cents?std::clamp(seconds*exp2f(std::clamp((60-midi)*cents/1200,-32.f,32.f)),0.f,20.f):seconds;}
inline float motionEnvelope(const Motion& m,float time,float midi){
 time-=m.delay;if(time<0)return 0;
 if(m.attack>0&&time<m.attack)return time/m.attack;time-=m.attack;
 const float hold=keyTime(m.hold,m.modHoldKey,midi);if(time<hold)return 1;time-=hold;
 const float decay=keyTime(m.decay,m.modDecayKey,midi);return decay>0&&time<decay?1-(1-m.sustain)*time/decay:m.sustain;
}
inline float motionWave(float time,float rate,float delay,float fade,unsigned shape){
 time-=delay;if(time<=0||rate<=0)return 0;
 const float phase=time*rate,amplitude=fade>0?std::min(1.f,time/fade):1;
 return amplitude*(shape?4*std::abs((phase+.25f)-std::floor(phase+.75f))-1:sinf(6.28318530718f*phase));
}
struct MotionValue {float pitch=0,filter=0,gain=1;};
inline MotionValue evaluateMotion(const Motion& m,float time,float midi,float pressure,float velocity,float released=-1,float releasedValue=0){
 const float envelope=released<0?motionEnvelope(m,time,midi):releasedValue*std::max(0.f,1-(time-released)/std::max(.000001f,m.release));
 const float depth=m.source==1?envelope:m.source==2?pressure:m.source==3?velocity:1;
 const float vibrato=motionWave(time,m.vibratoRate,m.vibratoDelay,m.vibratoFade,m.shape)*m.vibratoDepth*depth;
 const float lfo=motionWave(time,m.lfoRate,m.lfoDelay,m.lfoFade,m.shape);
 return {envelope*m.pitch+vibrato+lfo*m.lfoPitch,envelope*m.filter+lfo*m.lfoFilter,exp2f(m.lfoVolume*lfo/6.020599913f)};
}
}
