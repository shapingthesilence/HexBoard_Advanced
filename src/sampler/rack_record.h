#pragma once
#include "format.h"
#include "../synth/protocol.h"
#include <cstdint>
#include <cstring>

// A sound's effects rack in its file: header flag 16, one record of
// kRackBytes after the motion records, with its own checksum so it can be
// rewritten in place.
//   0  'R'   1  version   2  connections   3  0
//   4  order, 8 effect ids, 0 after the last
//  12  values, 16 rows of four 16-bit words
// 140  steps, 16 words
// 172  connections, 9 of {control id, source id, 0, 0, 32-bit depth}: the ids a synth sound file uses
// 244  0   252  CRC-32 of everything before it
namespace Sampler {
constexpr unsigned kRackVersion=1,kRackConnections=9;
static_assert(MusicalSpi::kFxCount==8&&MusicalSpi::kFxRows==16&&MusicalSpi::kFxParameters==4&&MusicalSpi::kVolumeSteps==16,"The rack record's layout is fixed");
static_assert(12+16*4*2+16*2+kRackConnections*8+8+4==kRackBytes,"The rack record's layout is fixed");

inline void encodeRack(const MusicalSpi::FxRack& rack,uint8_t* out){
  std::memset(out,0,kRackBytes);out[0]='R';out[1]=kRackVersion;
  std::memcpy(out+4,rack.order,8);
  for(unsigned i=0;i<64;++i){const uint16_t v=rack.values[i/4][i%4];out[12+2*i]=uint8_t(v);out[13+2*i]=uint8_t(v>>8);}
  for(unsigned i=0;i<16;++i){out[140+2*i]=uint8_t(rack.steps[i]);out[141+2*i]=uint8_t(rack.steps[i]>>8);}
  unsigned count=0;
  for(unsigned t=0;t<SynthFx::kTargets&&count<kRackConnections;++t)for(unsigned s=0;s<SynthFx::kSources&&count<kRackConnections;++s){
    const int32_t depth=rack.routes[t][s];if(!depth)continue;
    uint8_t* e=out+172+8*count++;e[0]=uint8_t(SynthFx::kTargetIds[t]);e[1]=uint8_t(SynthFx::sourceOf(s));
    for(unsigned n=0;n<4;++n)e[4+n]=uint8_t(uint32_t(depth)>>(8*n));
  }
  out[2]=uint8_t(count);
  const uint32_t crc=crc32(out,kRackBytes-4);for(unsigned n=0;n<4;++n)out[kRackBytes-4+n]=uint8_t(crc>>(8*n));
}
// How many connections a rack has; one with more than the record holds cannot be stored whole.
inline unsigned rackConnections(const MusicalSpi::FxRack& rack){
  unsigned count=0;for(unsigned t=0;t<SynthFx::kTargets;++t)for(unsigned s=0;s<SynthFx::kSources;++s)count+=rack.routes[t][s]!=0;return count;
}
// False for a record this firmware cannot play: damaged, a later version, or values out of range.
// A connection to a control or source this firmware does not have is left out; the rest load.
inline bool decodeRack(const uint8_t* in,MusicalSpi::FxRack& rack){
  if(in[0]!='R'||in[1]!=kRackVersion||in[2]>kRackConnections||in[3]||crc32(in,kRackBytes-4)!=u32(in+kRackBytes-4))return false;
  MusicalSpi::FxRack next;
  std::memcpy(next.order,in+4,8);
  for(unsigned i=0;i<64;++i)next.values[i/4][i%4]=u16(in+12+2*i);
  for(unsigned i=0;i<16;++i)next.steps[i]=u16(in+140+2*i);
  std::memset(next.routes,0,sizeof(next.routes));
  for(unsigned i=0;i<in[2];++i){
    const uint8_t* e=in+172+8*i;const int t=SynthFx::target(e[0]);int source=-1;
    for(unsigned s=0;s<SynthFx::kSources;++s)if(unsigned(SynthFx::sourceOf(s))==e[1])source=int(s);
    if(t>=0&&source>=0)next.routes[t][source]=int32_t(u32(e+4));
  }
  if(!MusicalSpi::validFxOrder(MusicalSpi::fxOrder(next))||!MusicalSpi::validFxValues(next)||
     !SynthFx::validRoutes([&](unsigned t,unsigned s){return next.routes[t][s];}))return false;
  rack=next;return true;
}
}
