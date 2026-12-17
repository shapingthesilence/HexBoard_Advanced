#pragma once
#include <array>
#include <cmath>
#ifdef HEXBOARD_HOST_TEST
#include "../../../../../src/sampler/piano_accents.h"
#else
#include "../sampler/piano_accents.h"
#endif

namespace SamplerEffects {
struct PianoAccentPlayer {
  using Kind=Sampler::PianoAccents::Kind;
  static constexpr unsigned kBlock=128;
  struct Trigger {const Sampler::PianoAccents::Clip* clip=nullptr;float gain=0;uint32_t step=32768;};
  struct Voice {Trigger trigger;uint32_t position=0;};
  Sampler::PianoAccents::Bank bank;
  const uint8_t* data=nullptr;
  std::array<Trigger,6> pending{};
  std::array<Voice,6> voices{};
  uint32_t starts[4]={};
  unsigned pedalVariation[2]={};
  bool pedalKnown=false,pedalOpen=false;

  void silence(){pending={};voices={};pedalKnown=false;}

  void request(Kind kind,float key,float gain){
    if(!data||gain<=0)return;
    const auto* first=bank.clips;
    const Sampler::PianoAccents::Clip* best=nullptr;
    if(kind<=Kind::PedalUp){
      unsigned count=0;
      for(unsigned i=0;i<bank.count;++i)count+=first[i].kind==kind;
      if(!count)return;
      unsigned choice=pedalVariation[kind]++%count;
      for(unsigned i=0;i<bank.count;++i)if(first[i].kind==kind&&!choice--){best=first+i;break;}
    }else{
      for(unsigned i=0;i<bank.count;++i)
        if(first[i].kind==kind&&(!best||std::abs(first[i].root-key)<std::abs(best->root-key)))best=first+i;
    }
    if(!best)return;
    const unsigned begin=kind<=Kind::KeyReturn?kind:4;
    const unsigned end=begin+(kind<Kind::KeyReturn?1:2);
    int slot=-1;
    for(unsigned i=begin;i<end;++i){
      if(voices[i].trigger.clip)continue;
      if(!pending[i].clip){slot=int(i);break;}
      if(pending[i].gain<gain&&(slot<0||pending[i].gain<pending[slot].gain))slot=int(i);
    }
    if(slot<0)return;
    const float ratio=kind==Kind::StringRelease?std::exp2(std::clamp((key-best->root)/12,-1.f,1.f)):1;
    pending[slot]={best,gain,uint32_t(32768*ratio)};
  }
  void pedal(uint16_t position,float gain=1){
    if(!pedalKnown){pedalOpen=position>=53248;pedalKnown=true;return;}
    if(!pedalOpen&&position>=53248){pedalOpen=true;request(Kind::PedalDown,0,gain);}
    else if(pedalOpen&&position<=12288){pedalOpen=false;request(Kind::PedalUp,0,gain);}
  }

  void process(float* stereo){
    if(!data)return;
    for(unsigned i=0;i<voices.size();++i){
      auto& voice=voices[i];
      if(!voice.trigger.clip&&pending[i].clip){voice={pending[i],0};++starts[pending[i].clip->kind];}
      pending[i]={};
      const auto* clip=voice.trigger.clip;
      if(!clip)continue;
      const uint32_t step=voice.trigger.step,end=uint32_t(clip->frames-1)<<16;
      const unsigned frames=std::min<unsigned>(kBlock,(end-1-voice.position)/step+1);
      const unsigned start=voice.position>>16;
      const unsigned available=((voice.position+(frames-1)*step)>>16)-start+2;
      int16_t window[kBlock+2];
      const auto* source=reinterpret_cast<const volatile int16_t*>(data+clip->offset)+start;
      for(unsigned n=0;n<available;++n)window[n]=source[n];
      const float gain=voice.trigger.gain/32768.f;
      uint32_t position=voice.position&65535;
      for(unsigned n=0;n<frames;++n){
        const unsigned at=position>>16;
        const float fraction=(position&65535)*(1.f/65536);
        const float value=(window[at]+(window[at+1]-window[at])*fraction)*gain;
        stereo[2*n]+=value;stereo[2*n+1]+=value;
        position+=step;
      }
      voice.position+=frames*step;
      if(voice.position>=end)voice={};
    }
  }
};
}
