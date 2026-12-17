#pragma once
#include "format.h"
#include <algorithm>

namespace Sampler {
// Bounded stopped-load WAV reader. No file/Arduino dependencies in the parser.
using ReadBytes=bool(*)(void*,uint32_t,void*,unsigned);
struct Wave {uint32_t offset=0,bytes=0,frames=0;uint16_t channels=0,bits=0,block=0;};
inline bool decodeWave(void* context,ReadBytes read,uint32_t size,Wave& result){
  uint8_t bytes[40];if(size<12||!read(context,0,bytes,12)||memcmp(bytes,"RIFF",4)||memcmp(bytes+8,"WAVE",4))return false;
  const uint64_t limit=uint64_t(u32(bytes+4))+8;if(limit>size||limit<12)return false;
  bool format=false,data=false;Wave wave;
  for(uint64_t at=12,chunk=0;at+8<=limit&&chunk<256;++chunk){
    if(!read(context,uint32_t(at),bytes,8))return false;
    const uint32_t length=u32(bytes+4);const uint64_t end=at+8+length;if(end>limit)return false;
    if(!memcmp(bytes,"fmt ",4)){
      if(format||length<16||!read(context,uint32_t(at+8),bytes,std::min<unsigned>(40,length)))return false;
      const unsigned kind=u16(bytes);wave.channels=u16(bytes+2);wave.block=u16(bytes+12);wave.bits=u16(bytes+14);
      if(u32(bytes+4)!=kRate||u32(bytes+8)!=kRate*wave.block||(wave.channels!=1&&wave.channels!=2)||(wave.bits!=16&&wave.bits!=24)||wave.block!=wave.channels*wave.bits/8)return false;
      if(kind==65534){static const uint8_t guid[16]={1,0,0,0,0,0,16,0,128,0,0,170,0,56,155,113};
        if(length<40||u16(bytes+16)!=22||u16(bytes+18)!=wave.bits||(u32(bytes+20)&&u32(bytes+20)!=(wave.channels==1?4u:3u))||memcmp(bytes+24,guid,16))return false;
      }else if(kind!=1)return false;
      format=true;
    }else if(!memcmp(bytes,"data",4)){if(data)return false;wave.offset=uint32_t(at+8);wave.bytes=length;data=true;}
    at=end+(length&1);
  }
  if(!format||!data||wave.bytes%wave.block||wave.bytes/wave.block<4)return false;
  wave.frames=wave.bytes/wave.block;result=wave;return true;
}
inline int32_t pcmValue(const uint8_t* p,unsigned bits){
  if(bits==16)return int16_t(u16(p));
  int32_t value=p[0]|(uint32_t(p[1])<<8)|(uint32_t(p[2])<<16);if(value&0x800000)value-=0x1000000;return value;
}
inline int16_t monoFrame(const uint8_t* p,const Wave& wave){
  int32_t sum=pcmValue(p,wave.bits);if(wave.channels==2)sum+=pcmValue(p+wave.bits/8,wave.bits);
  return int16_t(sum/int32_t(wave.channels*(wave.bits==24?256:1)));
}
}
