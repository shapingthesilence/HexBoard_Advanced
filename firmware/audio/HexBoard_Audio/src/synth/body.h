#pragma once
// Eight damped oscillators shared by all strings. Complex rotation keeps
// each pole inside the unit circle even when the user retunes the body.
#include <algorithm>
#include <cmath>
#include <cstdint>
namespace StringBody {
struct Mode {float x=0,y=0,c=0,s=0,g=0;};
struct State {
  uint16_t resolved[4]={};Mode modes[8];
  float mix=0,targetMix=0,peak=0,low=0;uint32_t blocks=0;
  void reset(){*this={};}
  void clear(){low=mix=0;for(auto& m:modes)m.x=m.y=0;}
  bool custom=false;
  uint16_t shape[32]={};
  void resolve(const uint16_t* values,const uint16_t* words=nullptr){
    const bool changed=custom!=(words!=nullptr)||(words&&!std::equal(words,words+32,shape));
    if(changed){
      custom=words!=nullptr;
      if(words)for(unsigned i=0;i<32;++i)shape[i]=words[i];
    }
    if(!changed&&std::equal(values,values+4,resolved))return;
    // A moving mix leaves the eight pole frequencies and radii unchanged.
    const bool mixOnly=!changed&&(resolved[0]||modes[0].g)&&std::equal(values+1,values+4,resolved+1);
    std::copy(values,values+4,resolved);
    targetMix=values[0]/65535.f;
    if(mixOnly)return;
    constexpr float banks[][8]={
      {105,196,284,399,538,688,1043,2100},
      {176,269,408,588,870,1242,1598,2364},
      {294,445,673,934,1309,1747,2392,3187},
      {146.83f,220,293.66f,440,587.33f,880,1174.66f,1320},
      {146.83f,174.61f,196,220,261.63f,293.66f,349.23f,440},
      {294,367,440,514,587,661,734,881}};
    // The original six selector centres are the exact morph anchors.
    const float position=std::clamp(values[2]*(6.f/65536)-.5f,0.f,5.f);
    const unsigned bank=unsigned(position), next=std::min(bank+1,5u);
    const float mixBank=custom?values[2]/65535.f:position-bank;
    const float scale=std::exp2(1-values[1]/32768.f);
    const float seconds=.10f*std::exp2(values[3]/11500.f);
    for(unsigned j=0;j<8;j++){
      auto& m=modes[j];
      float hz=banks[bank][j]+mixBank*(banks[next][j]-banks[bank][j]);
      float level=1, decay=1;
      if(custom){
        const auto* p=shape+2*j;
        const auto blend=[mixBank](float x,float y){return x+mixBank*(y-x);};
        hz=std::max(20.f,blend(p[0],p[16])*.125f);
        level=blend(p[1]&255,p[17]&255)/128;
        decay=std::max(.0625f,blend(p[1]>>8,p[17]>>8)/128);
      }
      const float f=hz*scale,w=f*(6.2831853f/44100);
      const float radius=std::exp(-6.907755f*(1+f/3100)/(44100*seconds*decay));
      m.c=radius*std::cos(w);m.s=radius*std::sin(w);
      m.g=level*.15f*std::sqrt(1-radius)*(1+.1f*j);
    }
  }
  bool begin(){
    if(!targetMix&&mix<.0001f){if(mix)clear();return false;}
    ++blocks;mix+=.2f*(targetMix-mix);return true;
  }
  float step(float input){
    low+=.013f*(input-low);
    float out=0;
    for(auto& m:modes){
      const float next=m.c*m.x-m.s*m.y+(input-low);
      m.y=m.s*m.x+m.c*m.y;m.x=next;
      out+=m.y*m.g;
    }
    // Soft limit the wet return on a sustained note exactly on a mode.
    out/=1+std::abs(out);
    peak=std::max(peak,std::abs(out));return out-.5f*input;
  }
};
}
