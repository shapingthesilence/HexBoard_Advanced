#pragma once
#include <cstdint>
#include <cstddef>
#include <cstring>
// Prepared audio data only. Sync owns decoding/resampling/spectral preparation.
// Same geometry as the built-in bank; imported tables add no render-time work.
// HWT2: 18 band-limited copies half an octave apart, the brightest holding
// 362 harmonics (256 * sqrt 2) so notes below C3 keep their top octave. Every
// copy is a power of two long, at least 2.8 times its top harmonic, and the
// darkest copies hold 64 samples so low Brightness reads them cleanly
//.
namespace WavetableAsset {
constexpr uint32_t kMagic=0x32545748,kVersion=2; // HWT2
constexpr unsigned kFrames=16,kLevels=18,kHeader=32;
constexpr unsigned kBits[kLevels]={10,10,10,9,9,8,8,7,7,6,6,6,6,6,6,6,6,6};
constexpr float kTopHarmonic=362.038672f; // The brightest copy's top harmonic.
constexpr size_t samples(){size_t n=0;for(auto b:kBits)n+=((1u<<b)+1)*kFrames;return n;}
constexpr size_t kPayload=samples()*2,kBytes=kHeader+kPayload;
inline uint32_t u32(const uint8_t* p){return uint32_t(p[0])|uint32_t(p[1])<<8|uint32_t(p[2])<<16|uint32_t(p[3])<<24;}
inline uint32_t extendChecksum(uint32_t crc,const void* bytes,size_t count) {
  constexpr uint32_t table[16]={0,0x1db71064,0x3b6e20c8,0x26d930ac,0x76dc4190,0x6b6b51f4,0x4db26158,0x5005713c,
      0xedb88320,0xf00f9344,0xd6d6a3e8,0xcb61b38c,0x9b64c2b0,0x86d3d2d4,0xa00ae278,0xbdbdf21c};
  auto* at=static_cast<const uint8_t*>(bytes);
  while (count--) {
    crc^=*at++;
    crc=(crc>>4)^table[crc&15];
    crc=(crc>>4)^table[crc&15];
  }
  return crc;
}
inline uint32_t checksum(const void* bytes,size_t count) { return ~extendChecksum(~0u,bytes,count); }

// Read from flash, SD or a pending transfer. Verify-only reads use a sector
// buffer. Playback preparation writes straight into the final SRAM bank.
template<class Read>
bool readBank(Read read,uint32_t expected,uint8_t* payload,void (*refill)()=nullptr) {
  uint8_t header[kHeader];
  if (!read(header,sizeof(header)) || u32(header)!=kMagic || u32(header+4)!=kVersion || u32(header+8)!=kPayload ||
      !u32(header+12) || (expected && u32(header+12)!=expected) ||
      u32(header+16)!=kFrames || u32(header+20)!=kLevels || u32(header+24) || u32(header+28)) return false;
  uint8_t scratch[512];
  uint32_t crc=~0u;
  size_t at=0;
  for (auto bits:kBits) {
    const size_t stride=((1u<<bits)+1)*2;
    for (unsigned frame=0;frame<kFrames;++frame) {
      uint8_t first[2]={};
      for (size_t offset=0;offset<stride;) {
        const size_t count=stride-offset>sizeof(scratch)?sizeof(scratch):stride-offset;
        auto* block=payload?payload+at:scratch;
        if (!read(block,count)) return false;
        if (!offset) { first[0]=block[0];first[1]=block[1]; }
        offset+=count;at+=count;
        if (offset==stride && (first[0]!=block[count-2] || first[1]!=block[count-1])) return false;
        crc=extendChecksum(crc,block,count);
        if (refill) refill();
      }
    }
  }
  return ~crc==u32(header+12);
}
inline bool valid(const uint8_t* data,size_t bytes) {
  if (!data || bytes!=kBytes) return false;
  return readBank([&](uint8_t* out,size_t count) {
    std::memcpy(out,data,count);data+=count;return true;
  },0,nullptr);
}
}
