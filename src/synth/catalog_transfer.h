#pragma once
#include "protocol.h"
#include <cstring>
// A four-entry catalog page travels in spare live reply slots. Requests and
// chunks are fenced by a ticket; no storage bytes enter the musical event queue.
namespace CatalogTransfer {
constexpr unsigned kBytes=144,kChunkBytes=12,kChunks=kBytes/kChunkBytes;
__attribute__((always_inline)) inline MusicalSpi::Event chunk(uint32_t ticket,unsigned part,const uint8_t* bytes){
  MusicalSpi::Event e;e.kind=MusicalSpi::CatalogData;e.generation=ticket;e.velocity=part;
  memcpy(&e.timestamp_us,bytes,4);memcpy(&e.value,bytes+4,4);memcpy(&e.id,bytes+8,2);memcpy(&e.pressure,bytes+10,2);return e;
}
struct Receiver {
  uint32_t ticket=0;unsigned received=0;bool failed=false;uint8_t bytes[kBytes]={};
  void begin(uint32_t value){ticket=value;received=0;failed=false;}
  bool complete()const{return failed||received==((1u<<kChunks)-1);}
  __attribute__((always_inline)) void accept(const MusicalSpi::Event& e){
    if(!ticket||e.kind!=MusicalSpi::CatalogData||e.generation!=ticket||e.velocity>kChunks)return;
    if(e.velocity==kChunks){failed=true;return;}
    auto* p=bytes+e.velocity*kChunkBytes;
    memcpy(p,&e.timestamp_us,4);memcpy(p+4,&e.value,4);memcpy(p+8,&e.id,2);memcpy(p+10,&e.pressure,2);
    received|=1u<<e.velocity;
  }
};
}
