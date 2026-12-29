#pragma once
#include <cstdint>
#include <cstring>
namespace Sampler {
constexpr unsigned kPerformanceBytes=184,kPerformanceWords=56;
// After the performance record, an instrument may keep how Dynamic JI moves its
// notes: main's settings as they are, and a CRC-32.
constexpr unsigned kJiSettingsBytes=24,kJiBytes=kJiSettingsBytes+4;
// The sound's effects rack (rack_record.h), when the header says it has one.
constexpr unsigned kRackBytes=256;
struct PatchPerformance {bool present=false;uint8_t velocity=0;uint32_t words[kPerformanceWords]={};bool hasJi=false;uint8_t ji[kJiSettingsBytes]={};};
inline void defaultPerformanceBytes(uint8_t* bytes,uint8_t velocity=0){
 memset(bytes,0,kPerformanceBytes);bytes[0]=1;bytes[1]=velocity;
 const uint16_t values[24]={0,0,2,0,1,65,0,0,0,0,0,90,0,32768,0,0,1,1200,0,16,1,0,2,0};
 for(unsigned i=0;i<24;++i){bytes[4+i*2]=values[i];bytes[5+i*2]=values[i]>>8;}
 const uint32_t step=1|(100<<2)|(100<<9)|(1<<16);for(unsigned i=0;i<32;++i)for(unsigned n=0;n<4;++n)bytes[52+i*4+n]=step>>(n*8);
 // Caller adds the record CRC after encoding; keeps this independent of format.h.
}
inline bool decodePerformance(const uint8_t* bytes,PatchPerformance& out){
 if(bytes[0]!=1||bytes[1]>4||bytes[2]||bytes[3])return false;
 // The caller verifies this record's CRC alongside the containing metadata.
 const uint32_t maximum[24]={1,5,5,2,4,100,75,1,1,1,1,127,1,65535,2,1,1,2400,1,32,1,1,5,0};
 out={};out.present=true;out.velocity=bytes[1];
 for(unsigned i=0;i<24;++i){const auto value=uint32_t(bytes[4+i*2])|uint32_t(bytes[5+i*2])<<8;if(value>maximum[i])return false;out.words[i]=value;}
 if(!out.words[4]||out.words[5]<5||!out.words[11]||out.words[17]<400||!out.words[19])return false;
 for(unsigned i=0;i<32;++i){const auto* p=bytes+52+i*4;const uint32_t v=uint32_t(p[0])|uint32_t(p[1])<<8|uint32_t(p[2])<<16|uint32_t(p[3])<<24;const unsigned vel=(v>>2)&127,prob=(v>>9)&127,rat=(v>>16)&7;if(v&~0x7ffffu||vel>127||prob>100||rat<1||rat>4||((v&2)&&rat!=1))return false;out.words[i+24]=v;}
 return true;
}
}
