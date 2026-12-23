#pragma once
#include "string_tools.h"

// Each voice owns its oscillator and feedback history. The short
// signed Jet history is read at the control stride, never from external RAM.
namespace StringTools {
struct Motion {
  float x=0,y=1,pressure=0,color=-1,air=0,flutter=0,flow=0,level=0;
  float previous=0,energy=0,mix=0,dc=0,low=0,env=0,gain=0,feedback=0,force=0,step=0;
  int8_t jet[128]={};
  unsigned write=0;
  float tip=0,depth=0,travel=0,direction=-1;
  int count=0;
};
struct Sustained {
  float pressure,color,loss,bright,trim,sine,cosine,filter,airRate,lag,interval,period,velocity;
  float inverseStride,freePressure,inversePressure,normalizedColor,edge,pickupScale,magneticGain,magneticTilt,feedbackMix;
  unsigned stride,delay;
  uint32_t seed;
  __attribute__((always_inline)) float noise(){
    seed^=seed<<13;seed^=seed>>17;seed^=seed<<5;
    return float(int32_t(seed))*4.656613e-10f;
  }
  __attribute__((always_inline)) void prepare(Kind kind,Motion& m,uint32_t random,float force,float speed,
                                              float hz,float length,float vel){
    seed=random|1;pressure=__builtin_sqrtf(std::max(0.f,force));
    if(kind==Tremolo){
      interval=44100/(4+16*speed);period=length;velocity=vel;
      return;
    }
    // Map the final pad + modulation value onto the original contact
    // response. Feedback starts at internal color .6, now at 40% travel.
    color=speed<=.4f ? 1.5f*speed : 1.f-(1.f-speed)*(2.f/3.f);
    if(m.color<0)m.color=color;
    stride=hz>1400?2:4;
    inverseStride=1.f/stride;
    freePressure=pressure*NaturalBow::lift(pressure);
    inversePressure=1.f/std::max(.0001f,freePressure);
    const float omega=6.283185307f*hz/44100;
    const float w=omega*stride,z=w*w;
    // Up to 1.2 radians. Renormalize each block to bound accumulated error.
    sine=w*(1+z*(-1.f/6+z*(1.f/120+z*(-1.f/5040+z/362880))));
    cosine=1+z*(-.5f+z*(1.f/24+z*(-1.f/720+z*(1.f/40320-z/3628800))));
    const float norm=1.5f-.5f*(m.x*m.x+m.y*m.y);m.x*=norm;m.y*=norm;
    loss=std::clamp(24.f/hz,.045f,.35f);
    bright=std::clamp((6100-hz)/2700,0.f,1.f);
    const float offset=(hz-830.f)/400.f;
    trim=1-.24f/(1+6*offset*offset);
    filter=std::clamp(5*w,.20f,.98f);
    airRate=std::clamp((.035f+1.9f*omega)*stride,.045f,.96f);
    lag=std::clamp(w*(1.2f+2*color),.004f,.98f);
    delay=std::clamp(unsigned(length*(.55f-.43f*color)/stride),1u,127u);
  }
  __attribute__((always_inline)) float pick(Motion& m,float history){
    m.x=.9998f*m.x+history+m.force;
    if(m.count<0){++m.count;return 0;}
    if(!m.count){
      if(pressure<.001f)return 0;
      m.direction=-m.direction;
      m.depth=.05f*pressure*(.35f+.65f*velocity)*(m.direction>0?1:.8f)*(1+.1f*noise());
      m.tip=m.x;m.travel=m.direction*m.depth*(1/.3f+.23f*period)/176;
    }
    m.tip+=m.travel;++m.count;
    const float f=(.3f*(m.tip-m.x-history)-.15f*history)/1.45f;
    if(f*m.direction>=m.depth||m.count>352){
      m.count-=int(interval*(1+.04f*noise()));return 0;
    }
    return f*m.direction>0?f:0;
  }
  __attribute__((always_inline)) static float saturate(float a){
    const float x=std::clamp(a,-3.f,3.f);
    return x*(27+x*x)/(27+9*x*x);
  }
  __attribute__((always_inline)) float freeForce(Kind kind,Motion& v,float h,float n,float slope){
    const float p=freePressure;
    if(p<.0001f)return 0;
    if(kind==Reed){
      const float d=.05f*p-h;
      const float opening=std::clamp(1-d/(.1f*p*(1.2f-.637f*color)),0.f,1.f);
      const float flow=opening*__builtin_sqrtf(std::abs(d)*.05f*p);
      v.feedback+=.65f*((d<0?-1.6f:1.6f)*flow-v.feedback);
      return v.feedback;
    }
    if(kind==Jet){
      const float delayed=v.jet[(v.write-delay)&127]*(1.f/4096);
      v.jet[v.write]=int8_t(std::clamp(h*4096,-127.f,127.f));v.write=(v.write+1)&127;
      const float jet=saturate(350*delayed*inversePressure+.3f+.06f*n)-.292f;
      v.feedback+=.85f*(jet-v.feedback);
      return .004f*p*v.feedback;
    }
    const float pickup=slope*pickupScale;
    v.dc+=.0005f*stride*(pickup-v.dc);
    const float a=pickup-v.dc,delta=a-v.feedback;v.feedback=a;
    v.low+=.7f*(a-v.low);
    v.env+=.004f*stride*(std::abs(a)-v.env);
    const float wanted=std::clamp(3-50*v.env*inversePressure,0.f,1.f);
    v.gain+=(wanted<v.gain?.002f:.0003f)*stride*(wanted-v.gain);
    return .68f*v.gain*p*(.08f*saturate(40*(v.low+.8f*color*(delta*4-v.low)))+.00001f*n);
  }
  __attribute__((always_inline)) float step(Kind kind,Motion& v,unsigned i,float h,float room){
    if(kind==Tremolo){
      const float f=pick(v,h);v.force=std::clamp(f,-room,room);return v.force;
    }
    // Interpolate the source, retaining full-rate passive string feedback.
    if(!(i&(stride-1))){
      const float x=v.x,y=v.y;
      v.x=x*cosine+y*sine;v.y=y*cosine-x*sine;
      // Update gesture coefficients at 5.5 kHz. The feedback, oscillator
      // and noise still track the faster source rate on high notes.
      if(!(i&7)){
        v.pressure+=(kind==Ebow?.0002f:kind==Jet?.0018f:.0035f)*8*(pressure-v.pressure);
        v.color+=.016f*(color-v.color);
        normalizedColor=std::min(v.color*(1.f/.9f),1.f);
        const float u=std::clamp((v.color-.9f)*10,0.f,1.f);
        edge=u*u*(3-2*u);
        const float travel=std::clamp((v.color-.6f)*(kind==Ebow?2.5f:1.f/.34f),0.f,1.f);
        v.mix=kind==Ebow?std::max(travel*travel,v.mix*(1-.00065f*8)):travel*travel*(3-2*travel);
        if(kind==Ebow){
          pickupScale=.5f/std::max(.015f,.68f*v.mix);
          magneticGain=.118f*v.pressure/(1+8*v.level);
          magneticTilt=bright*normalizedColor*normalizedColor*(.45f+.55f*v.pressure);
        }
        // Hold only the energy follower gain. Feedback itself still reads
        // the latest pickup at the oscillator rate.
        const float excess=std::max(0.f,(kind==Ebow?36.f:18.f)*v.energy-.65f);
        feedbackMix=.96f*v.mix/(1+8*excess*excess);
      }
      const float p=v.pressure,b=bright,c=normalizedColor;
      const float n=noise(),second=2*x*y,third=x*(3-4*x*x);
      v.air+=airRate*(n-v.air);
      float desired;
      if(kind==Reed){
        const float gap=std::clamp((.4f+.45f*p+.55f*c)*x-2*h,-.5f,.5f);
        v.flow+=filter*(gap-v.flow);v.flutter+=.0018f*stride*(n-v.flutter);
        const float bite=(.18f+.195f*c)*(.55f+.68f*p);
        desired=.092f*p*((.53f*x+1.05f*v.flow+b*trim*bite*third)*
          (1+(.025f+edge)*std::clamp(v.flutter*8,-.8f,.8f))+.07f*v.air+edge*.16f*n);
      }else if(kind==Jet){
        v.flow+=lag*(h-v.flow);
        const float air=(.25f+.15f*c+.7f*edge)*v.air;
        const float jet=(.05f+.82f*c)*(.6f+.6f*p)*second-3*v.flow+air;
        desired=.107f*p*((1-.38f*edge)*x+b*jet/(1+.4f*jet*jet)+.08f*n+edge*(air+.32f*n));
      }else{
        v.level+=.001f*stride*(std::abs(h)-v.level);
        desired=magneticGain*(x+magneticTilt*(.74f*second+.36f*third)
          +edge*(.6f*std::clamp(h*20,-1.f,1.f)+.28f*third));
      }
      float source=loss*desired;
      if(v.mix>.0001f){
        const float free=freeForce(kind,v,h,n,(h-v.previous)*inverseStride);
        // Keep the loose attack, easing back to the passive contact before
        // resonant feedback can swamp the note at high drive.
        v.energy+=.018f*stride*(std::abs(h)-v.energy);
        source+=feedbackMix*(free+(loss-.018f)*h-source);
      }
      v.previous=h;
      v.step=(source-v.force)*inverseStride;
    }
    v.force+=v.step;
    return std::clamp(v.force-loss*h,-room,room);
  }
};
}
