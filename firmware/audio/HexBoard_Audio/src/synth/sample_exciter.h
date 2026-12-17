#pragma once
#include "protocol.h"
#include "engine_memory.h"
#include <algorithm>
#include <cstring>
#include "synth_memory.h"
namespace SampleExciter {
struct Buffer {
 int16_t* frames=nullptr;int16_t* seam=nullptr;SampleProtocol::Loop loop;unsigned length=0,received=0,expectedLength=0;
 uint32_t crc=~0u,expectedCrc=0;bool enabled=false;float gain=1,direct=1;
 bool initialize(){frames=static_cast<int16_t*>(SynthMemory::allocateWith(SampleProtocol::kFrames*sizeof(int16_t),1));seam=static_cast<int16_t*>(SynthMemory::allocateWith(SampleProtocol::kCrossfadeFrames*sizeof(int16_t),1));if(!frames||!seam){release();return false;}return true;}
 void release(){SynthMemory::release(frames);SynthMemory::release(seam);frames=seam=nullptr;length=0;loop={};}
 bool begin(unsigned size,uint32_t checksum){if(!frames||size>SampleProtocol::kFrames)return false;length=received=0;loop={};expectedLength=size;expectedCrc=checksum;crc=~0u;return true;}
 bool write(unsigned at,int32_t packed){if(!frames||at!=received||at>=expectedLength)return false;for(unsigned j=0;j<2&&received<expectedLength;++j){const auto value=int16_t(uint32_t(packed)>>(16*j));frames[received++]=value;crc=SampleProtocol::word(crc,value);}return true;}
 bool commit(){if(received!=expectedLength||~crc!=expectedCrc)return false;length=received;return true;}
 bool configureLoop(const SampleProtocol::Loop& next){
  if(!SampleProtocol::validLoop(next,length)||(next.crossfade&&!seam))return false;
  loop=next;const float inverse=loop.crossfade>1?1.f/(loop.crossfade-1):0;
  for(unsigned i=0;i<loop.crossfade;++i){const float mix=float(i)*inverse;const float a=frames[loop.end-loop.crossfade+i],b=frames[loop.start+i];seam[i]=int16_t(a+mix*(b-a));}
  return true;
 }
 float sample(float phase)const{const unsigned at=unsigned(phase);if(at>=length)return 0;const float a=frames[at]/32768.f,b=at+1<length?frames[at+1]/32768.f:0;return a+(b-a)*(phase-at);}
};
// A 128-frame audio block advances at most 47 PCM frames. Stage contiguous
// data in per-object SRAM before rendering; the sample loop never reads PSRAM.
struct Reader {
 static constexpr unsigned capacity=64,window=49; // 47 possible advances plus interpolation/end guards.
 float frames[capacity]={};unsigned start=0,count=0,loopEnd=0,loopResume=0;
 void prepare(const Buffer& b,unsigned at,bool looping=false,bool exitAfterWrap=false){
  start=at;loopEnd=looping?b.loop.end:0;loopResume=b.loop.start+b.loop.crossfade;
  int16_t packed[capacity];
  if(!looping){count=at<b.length?std::min(window,b.length-at):0;if(count)std::memcpy(packed,b.frames+at,count*sizeof(int16_t));}
  else{
   count=window;unsigned filled=0,pos=at;bool seamActive=true;
   while(filled<count){
    if(seamActive&&pos==b.loop.end){pos=loopResume;if(exitAfterWrap)seamActive=false;}
    if(pos>=b.length){std::memset(packed+filled,0,(count-filled)*sizeof(int16_t));break;}
    const bool fade=seamActive&&b.loop.crossfade&&pos>=unsigned(b.loop.end-b.loop.crossfade);
    const unsigned limit=!seamActive?b.length:fade?b.loop.end:b.loop.end-b.loop.crossfade;
    const unsigned n=std::min(count-filled,limit-pos);
    const int16_t* source=fade?b.seam+(pos-(b.loop.end-b.loop.crossfade)):b.frames+pos;
    std::memcpy(packed+filled,source,n*sizeof(int16_t));filled+=n;pos+=n;
   }
  }
  for(unsigned i=0;i<count;++i)frames[i]=packed[i]/32768.f;
 }
 inline unsigned offset(unsigned at)const{return at>=start?at-start:loopEnd?loopEnd-start+at-loopResume:capacity;}
 inline float step(unsigned at)const{const unsigned i=offset(at);if(i>=count)return 0;return ((i+1<count?frames[i+1]:0)-frames[i])*(16000.f/44100.f);}
 inline float sample(unsigned at,unsigned remainder)const{const unsigned i=offset(at);if(i>=count)return 0;const float a=frames[i],b=i+1<count?frames[i+1]:0;return a+(b-a)*(remainder/44100.f);}

};
inline Buffer& buffer(){return EngineMemory::view<Buffer, EngineMemory::kSampleOffset>();}
inline bool reset(){EngineMemory::construct<Buffer, EngineMemory::kSampleOffset, EngineMemory::kSampleBytes>();return buffer().initialize();}
}
