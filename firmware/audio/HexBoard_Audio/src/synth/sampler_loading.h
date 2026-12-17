#pragma once
#include <cassert>
#include "sampler_engine.h"
#ifdef HEXBOARD_HOST_TEST
#include "../../../../../src/sampler/renderer.h"
#include "../../../../../src/sampler/wav.h"
#else
#include "../sampler/renderer.h"
#include "../sampler/wav.h"
#endif

namespace SamplerLoading {
struct Job {
 uint32_t offset,bytes,loaded,crc,expected,frames;
 uint16_t file,asset;uint8_t block,bits,channels,carryCount,carry[8];bool done;
};
struct Pending {MusicalSpi::Event event;int zone=-1;uint32_t order=0,requestedMs=0;bool retuned=false;};
struct State {
 Job* jobs=nullptr;
 unsigned jobCapacity=0;
 Pending pending[Sampler::kVoices];
 bool ready[Sampler::kAssets]={};
 unsigned count=0,current=0,defaultJob=0,background=0;bool reading=false;
 uint32_t order=0,began=0;
 SamplerEngine::Loading status;
 Job& addJob(){assert(count<jobCapacity);auto& job=*new(jobs+count++) Job{};job.crc=~0u;return job;}
 void cancel(uint16_t id,uint32_t generation){for(auto& p:pending)if(p.zone>=0&&p.event.id==id&&p.event.generation==generation){p.zone=-1;++status.canceled;--status.pending;}}
 void clear(){for(auto& p:pending)if(p.zone>=0){p.zone=-1;++status.canceled;--status.pending;}}
 unsigned pendingCount()const{return status.pending;}
 // A note's zone/round-robin choice is captured once, before I/O. Retuning
 // while pending changes pitch but cannot silently select a different root.
 bool capture(const MusicalSpi::Event& event,int zone,uint32_t now){
  for(auto& p:pending)if(p.zone>=0&&p.event.id==event.id){p.zone=-1;++status.canceled;--status.pending;}
  for(auto& p:pending)if(p.zone<0){p={event,zone,++order,now};++status.delayed;++status.pending;return true;}
  return false;
 }
 unsigned choose(const Sampler::Directory& d){
  const Pending* oldest=nullptr;
  for(const auto& p:pending)if(p.zone>=0&&!ready[d.zones[p.zone].asset]&&(!oldest||int32_t(p.order-oldest->order)<0))oldest=&p;
  if(oldest){const auto& asset=d.assets[d.zones[oldest->zone].asset];for(unsigned j=asset.firstLevel;j<asset.firstLevel+asset.levels;++j)if(!jobs[j].done)return j;}
  if(defaultJob<count&&!jobs[defaultJob].done)return defaultJob;
  while(background<count&&jobs[background].done)++background;return background;
 }
 void started(uint32_t now){if(status.phase==1)++status.earlyNotes;if(!status.firstNoteMs)status.firstNoteMs=now-began;}
 void admit(Sampler::Renderer& renderer,uint32_t now){
  while(renderer.held()<renderer.heldLimit){Pending* oldest=nullptr;
   for(auto& p:pending)if(p.zone>=0&&ready[renderer.source.directory->zones[p.zone].asset]&&(!oldest||int32_t(p.order-oldest->order)<0))oldest=&p;
   if(!oldest)break;const auto e=oldest->event;const int zone=oldest->zone;oldest->zone=-1;--status.pending;
   const unsigned key=MusicalSpi::samplerKey(e);
   if(renderer.on(e.id,e.generation,e.value,e.velocity,e.pressure,key,zone,e.reserved&MusicalSpi::kPianoKeyTracking?key:65535,oldest->retuned)){started(now);status.waitMaxMs=std::max(status.waitMaxMs,now-oldest->requestedMs);}
  }
 }
};
}
