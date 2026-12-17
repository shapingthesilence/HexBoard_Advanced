#pragma once
#include "format.h"

namespace Sampler::PianoAccents {
constexpr unsigned kRate=22050,kHeaderBytes=24,kClipBytes=12,kMaxClips=24,kMaxBytes=128*1024;
constexpr uint32_t kMagic=0x31414248; // HBA1
enum Kind:uint8_t { PedalDown,PedalUp,KeyReturn,StringRelease };
struct Clip {uint32_t offset=0;uint16_t frames=0;Kind kind=PedalDown;uint8_t root=0;};
struct Bank {
  uint32_t bytes=0,pianoCrc=0,checksum=0;
  unsigned count=0;
  Clip clips[kMaxClips];
  bool decode(const uint8_t* header,unsigned n,uint32_t size){
    if(n<kHeaderBytes||u32(header)!=kMagic||u32(header+4)!=size||size>kMaxBytes||
       size%512||u16(header+18)!=kRate||u32(header+20))return false;
    bytes=size;pianoCrc=u32(header+8);checksum=u32(header+12);count=u16(header+16);
    const unsigned start=kHeaderBytes+count*kClipBytes;
    if(!count||count>kMaxClips||start>n||start>=bytes)return false;
    uint32_t end=start;
    unsigned kinds=0;
    for(unsigned i=0;i<count;++i){
      const auto* p=header+kHeaderBytes+i*kClipBytes;
      auto& clip=clips[i];
      if(p[6]>StringRelease||p[7]>127||u32(p+8))return false;
      clip={u32(p),u16(p+4),Kind(p[6]),p[7]};
      if(clip.offset!=end||clip.frames<4||clip.frames>kRate/2)return false;
      end+=2u*clip.frames;
      if(end>bytes)return false;
      kinds|=1u<<clip.kind;
    }
    return kinds==15&&aligned(end)==bytes;
  }
};
}
