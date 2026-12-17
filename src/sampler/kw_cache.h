#pragma once
#include "format.h"
#include "kw_piano.h"
#include <algorithm>
namespace Sampler {
constexpr const char* kPianoCachePath="/sampler/kw-compact-v1.kwp";
constexpr uint32_t kPianoCacheMagic=0x3150574b;
struct PianoCacheEntry {uint32_t frames=0,offset=0,crc=0;};
inline void put32(uint8_t* p,uint32_t n){for(unsigned i=0;i<4;++i)p[i]=n>>(8*i);}
inline void encodePianoCache(uint8_t* header,const PianoCacheEntry* entries,uint32_t total){
 memset(header,0,512);put32(header,kPianoCacheMagic);put32(header+4,1);put32(header+8,kPianoCount);put32(header+12,total);put32(header+20,kRate);
 for(unsigned i=0;i<kPianoCount;++i){auto* p=header+32+i*32;put32(p,kPianoSamples[i].root);put32(p+4,entries[i].frames);put32(p+8,entries[i].offset);put32(p+12,entries[i].crc);put32(p+16,kPianoSamples[i].crc);put32(p+20,kPianoSamples[i].loopStart);put32(p+24,kPianoSamples[i].loopEnd);}
 put32(header+16,crc32(header,512));
}
inline bool decodePianoCache(const uint8_t* header,uint32_t size,PianoCacheEntry* entries){
 if(u32(header)!=kPianoCacheMagic||u32(header+4)!=1||u32(header+8)!=kPianoCount||u32(header+12)!=size||u32(header+20)!=kRate||u32(header+24)||u32(header+28))return false;
 uint8_t checked[512];memcpy(checked,header,512);memset(checked+16,0,4);if(crc32(checked,512)!=u32(header+16))return false;
 for(unsigned n=32+kPianoCount*32;n<512;++n)if(header[n])return false;
 uint32_t previous=512,pcm=0;
 for(unsigned i=0;i<kPianoCount;++i){const auto* p=header+32+i*32;auto& e=entries[i];e={u32(p+4),u32(p+8),u32(p+12)};const auto& source=kPianoSamples[i];
  if(u32(p)!=source.root||u32(p+16)!=source.crc||u32(p+20)!=source.loopStart||u32(p+24)!=source.loopEnd||u32(p+28)||e.frames<4||e.frames>kRate*30||e.offset!=previous||(source.loopEnd&&e.frames!=source.loopEnd)||source.loopStart>=e.frames||uint64_t(e.offset)+e.frames*2>size)return false;
  previous=aligned(e.offset+e.frames*2);pcm+=e.frames*2;
 }
 return previous==size&&pcm<=uint32_t(5.5*1024*1024);
}
}
