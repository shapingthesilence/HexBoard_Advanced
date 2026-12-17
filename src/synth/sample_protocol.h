#pragma once
#include <cstdint>
namespace SampleProtocol {
constexpr unsigned kFrames=64000,kRate=16000,kChunk=64;
struct Identity {
 uint16_t frames=0;
 uint32_t crc=0;
 constexpr bool empty()const{return !frames&&!crc;}
 constexpr bool valid(unsigned capacity)const{return frames?frames<=capacity:!crc;}
};
constexpr unsigned kCrossfadeFrames=3200,kMinimumLoopFrames=160;
struct Loop {uint16_t start=0,end=0,crossfade=0;uint8_t mode=0;}; // 0 one-shot, 1 exit on release, 2 loop through release.
inline bool validLoop(const Loop& l,unsigned length){return l.mode<=2 && (l.mode==0 ? !l.start&&!l.end&&!l.crossfade : l.end<=length && l.end>=l.start+kMinimumLoopFrames && l.crossfade<=kCrossfadeFrames && l.crossfade!=1 && 2u*l.crossfade<=unsigned(l.end-l.start));}
inline bool sameLoop(const Loop& a,const Loop& b){return a.start==b.start&&a.end==b.end&&a.crossfade==b.crossfade&&a.mode==b.mode;}
inline uint32_t byte(uint32_t crc,uint8_t value){crc^=value;for(unsigned i=0;i<8;++i)crc=(crc>>1)^(0xedb88320u&uint32_t(-int32_t(crc&1)));return crc;}
inline uint32_t word(uint32_t crc,int16_t value){return byte(byte(crc,uint8_t(value)),uint8_t(uint16_t(value)>>8));}
inline uint32_t checksum(const int16_t* data,unsigned length){uint32_t crc=~0u;for(unsigned i=0;i<length;++i)crc=word(crc,data[i]);return ~crc;}
}
