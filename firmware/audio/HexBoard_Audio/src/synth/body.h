#pragma once
#include <algorithm>
#include <cmath>
#include <cstdint>
namespace StringBody {
// Shared formant EQ. Four peaking bands process mid; their spectral delta is
// added to both channels, preserving the original stereo side signal.
struct Mode {float y1=0,y2=0,a=0,b=0,g=1,c=0,d=0,targetA=0,targetB=0,targetG=1,targetC=0,targetD=0;};
struct State {
  uint16_t resolved[4]={};bool configured=false;
  Mode modes[4];float mix=0,targetMix=0,peak=0;uint32_t blocks=0;
  void reset(){*this={};}
  void clear(){mix=0;for(auto& m:modes)m.y1=m.y2=0;}
  void resolve(const uint16_t* values){
    if(configured&&std::equal(values,values+4,resolved))return;
    std::copy(values,values+4,resolved);configured=true;
    targetMix=values[0]/65535.f;
    const float size=values[1]/65535.f,material=values[2]/65535.f,focus=values[3]/65535.f;
    const float shift=std::exp2(2*(.5f-size));
    constexpr float wood[4]={230,620,1550,3900},metal[4]={350,950,2400,6200};
    constexpr float woodDb[4]={10,-9,8,-7},metalDb[4]={8,-10,12,-9};
    for(unsigned i=0;i<4;++i){
      const float frequency=std::clamp(shift*(wood[i]+material*(metal[i]-wood[i])),80.f,15000.f);
      const float db=woodDb[i]+material*(metalDb[i]-woodDb[i]);
      const float q=.65f+4.35f*focus*focus;
      const float A=std::pow(10.f,db/40),omega=6.28318530718f*frequency/44100;
      const float alpha=std::sin(omega)/(2*q),cosine=std::cos(omega),den=1+alpha/A;
      auto& m=modes[i];m.targetG=(1+alpha*A)/den;m.targetC=-2*cosine/den;m.targetD=(1-alpha*A)/den;
      m.targetA=2*cosine/den;m.targetB=-(1-alpha/A)/den;
      if(blocks==0){m.a=m.targetA;m.b=m.targetB;m.g=m.targetG;m.c=m.targetC;m.d=m.targetD;}
    }
  }
  bool begin(){
    if(targetMix==0&&mix<.0001f){clear();return false;}
    ++blocks;mix+=.2f*(targetMix-mix);
    for(auto& m:modes){m.a+=.15f*(m.targetA-m.a);m.b+=.15f*(m.targetB-m.b);m.g+=.15f*(m.targetG-m.g);m.c+=.15f*(m.targetC-m.c);m.d+=.15f*(m.targetD-m.d);if(std::abs(m.y1)+std::abs(m.y2)<1e-16f)m.y1=m.y2=0;}
    return true;
  }
  inline float step(float x){
    const float original=x;
    for(auto& m:modes){const float y=m.g*x+m.y1;m.y1=m.c*x+m.a*y+m.y2;m.y2=m.d*x+m.b*y;x=y;}
    const float delta=x-original;peak=std::max(peak,std::abs(delta));return delta;
  }
};
}
