#pragma once
#include <cstddef>
#include <cstdint>
namespace Sampler {
inline bool upperSram(const void* memory,size_t bytes){
 const auto at=reinterpret_cast<uintptr_t>(memory);
 return at>=0x20040000u&&at<=0x20080000u&&bytes<=0x20080000u-at;
}
// Muted setup only. Hold lower first-fit holes while searching upper SRAM.
// Shrink a crossing block into a prefix, but never grow a small lower hole:
// pinned I2S/card buffers can prevent that growth despite ample upper SRAM.
// Eight probes bound setup work; sampler's >=54 KiB blocks need at most five
// lower candidates within the entire 256 KiB lower group. Release all probes.
template<class Allocate,class Resize,class Release>
void* upperSramArena(size_t bytes,Allocate allocate,Resize resize,Release release){
 if(!bytes||bytes>0x40000u)return nullptr;
 void* held[8]={};unsigned count=0;void* result=nullptr;
 while(count<8){
  auto* candidate=allocate(bytes);if(!candidate)break;
  if(upperSram(candidate,bytes)){result=candidate;break;}
  const auto at=reinterpret_cast<uintptr_t>(candidate);
  if(at<0x20000000u||at>=0x20040000u){release(candidate);break;}
  const size_t prefixBytes=0x20040000u-at;
  if(prefixBytes<=bytes){if(auto* prefix=resize(candidate,prefixBytes))candidate=prefix;}
  held[count++]=candidate;
 }
 while(count)release(held[--count]);
 return result;
}
}
