#pragma once
#include "sample_protocol.h"
#include <cstdint>
#include <cstring>
namespace SerialAssetProtocol {
constexpr uint32_t kMagic=0x31414248,kAck=0x43414248; // HBA1 / HBAC
constexpr unsigned kPayload=4096,kHeader=16,kCapacity=kHeader+kPayload+4,kReply=24;
inline uint32_t u32(const uint8_t* p){return uint32_t(p[0])|uint32_t(p[1])<<8|uint32_t(p[2])<<16|uint32_t(p[3])<<24;}
inline void put(uint8_t* p,uint32_t v){for(unsigned i=0;i<4;++i)p[i]=v>>(i*8);}
inline unsigned length(const uint8_t* p){return unsigned(p[12])|unsigned(p[13])<<8;}
inline uint32_t crc(const uint8_t* p,unsigned n){uint32_t c=~0u;while(n--)c=SampleProtocol::byte(c,*p++);return ~c;}
inline bool header(const uint8_t* p,uint32_t token,unsigned kind){return u32(p)==kMagic&&u32(p+4)==token&&token&&length(p)&&length(p)<=kPayload&&p[14]==kind&&!p[15];}
inline bool valid(const uint8_t* p,unsigned n,uint32_t token,unsigned kind){return n>=kHeader+4&&header(p,token,kind)&&n==kHeader+length(p)+4&&u32(p+n-4)==crc(p,n-4);}
inline void reply(uint8_t* p,uint32_t token,uint32_t offset,unsigned status,uint32_t freeHeap=0){put(p,kAck);put(p+4,token);put(p+8,offset);put(p+12,status);put(p+16,freeHeap);put(p+20,crc(p,20));}
}
