#pragma once
#include <stdint.h>
#include <string.h>
namespace LinkProtocol {
constexpr unsigned size=24;
enum Kind : uint8_t { Grant=1, Event=2, Idle=3, Reset=4 };
struct Message {
  Kind kind=Idle; uint8_t node=0,event=0,key=0,velocity=0;
  uint16_t pressure=0;uint32_t epoch=0,sequence=0,capture=0;
};
inline uint16_t crc(const uint8_t* p,unsigned n) {
  uint16_t v=0xffff;
  while(n--){v^=uint16_t(*p++)<<8;for(unsigned b=0;b<8;++b)v=v&0x8000?(v<<1)^0x1021:v<<1;}
  return v;
}
inline void put(uint8_t* b,uint32_t n){for(unsigned i=0;i<4;++i)b[i]=n>>(8*i);}
inline uint32_t get(const uint8_t* b){return uint32_t(b[0])|uint32_t(b[1])<<8|uint32_t(b[2])<<16|uint32_t(b[3])<<24;}
inline void encode(const Message& m,uint8_t* b) {
  b[0]=0xb7;b[1]=0x4c;b[2]=1;b[3]=m.kind;b[4]=m.node;b[5]=m.event;b[6]=m.key;b[7]=m.velocity;
  b[8]=m.pressure;b[9]=m.pressure>>8;put(b+10,m.epoch);put(b+14,m.sequence);put(b+18,m.capture);
  const uint16_t c=crc(b,22);b[22]=c;b[23]=c>>8;
}
inline bool decode(const uint8_t* b,Message& m) {
  if(b[0]!=0xb7||b[1]!=0x4c||b[2]!=1||b[3]<Grant||b[3]>Reset||b[4]>1||crc(b,22)!=(uint16_t(b[22])|uint16_t(b[23])<<8))return false;
  m={Kind(b[3]),b[4],b[5],b[6],b[7],uint16_t(uint16_t(b[8])|uint16_t(b[9])<<8),get(b+10),get(b+14),get(b+18)};
  if(m.kind==Event && (m.event<1||m.event>3||m.key>=133||m.velocity>127))return false;
  return true;
}
struct Receiver {
  uint32_t epoch=0,sequence=0;
  enum Result { Invalid,Duplicate,Changed,Accepted };
  Result accept(const Message& m) {
    if(m.node!=1 || (m.kind!=Reset && m.kind!=Event))return Invalid;
    if(m.epoch!=epoch) {
      if(m.kind!=Reset || !m.epoch)return Invalid;
      epoch=m.epoch;sequence=m.sequence;return Changed;
    }
    if(int32_t(m.sequence-sequence)<=0)return Duplicate;
    if(m.sequence!=sequence+1)return Invalid;
    sequence=m.sequence;return m.kind==Reset?Changed:Accepted;
  }
};
}
