#pragma once
#include "renderer.h"
#include <array>
#include <limits>
#include <atomic>
#include <cstring>

// One immutable published page pool. Core 0 mutates metadata only between
// render jobs; both render workers fetch read-only pages into their SRAM windows.
namespace Sampler {
constexpr unsigned kStreamRequests=1024;
// Page validation is sustained real-time work. Keep its byte table and loop in
// SRAM (the audio processor's Sampler image) instead of making two flash-table lookups for every PCM byte. The wire
// checksum remains the same IEEE CRC32 used by the metadata/exporter.
#if defined(ARDUINO_ARCH_RP2040)
__attribute__((noinline,optimize("O3"),section(".hb_sampler_code.page_crc")))
#endif
inline uint32_t pageCrc32(const uint8_t* bytes,unsigned size){
 static constexpr auto table
#if defined(ARDUINO_ARCH_RP2040)
 __attribute__((section(".hb_sampler_data.crc"),aligned(16)))
#endif
 =[]{std::array<uint32_t,256> values{};for(unsigned i=0;i<256;++i){uint32_t c=i;for(unsigned n=0;n<8;++n)c=(c>>1)^((c&1)?0xedb88320u:0);values[i]=c;}return values;}();
 uint32_t crc=~0u;for(unsigned n=0;n<size;++n)crc=table[uint8_t(crc)^bytes[n]]^(crc>>8);return ~crc;
}
struct StreamCache {
 struct Slot {uint32_t stamp=0;uint16_t page=65535;bool valid=false,head=false;};
 static_assert(sizeof(Slot)==8,"Keep the slot map in SRAM");
 struct Request {uint32_t page=0;float deadline=0;};
 struct Head {
  uint16_t first=0,seamFirst=0;
  uint8_t count=0,seamCount=0,loaded=0;
  unsigned total()const{return count+seamCount;}
  unsigned page(unsigned n)const{return n<count?first+n:seamFirst+n-count;}
 };
 const Directory* directory=nullptr;const uint8_t* checksums=nullptr;uint8_t* pcm=nullptr;
 uint16_t* lookup=nullptr;uint32_t* marks=nullptr;uint16_t* indices=nullptr;
 Slot slots[kStreamSlots];Request requests[kStreamRequests];Head* heads=nullptr;
 unsigned slotCount=0,headSlots=0,requestCount=0,loadingSlot=0,background=0,fill=0;
 unsigned warmedPages=0,warmedAssets=0,lastReadyAsset=kAssets;
 uint32_t epoch=0,generation=0,requestSequence=0,reads=0,bytesRead=0,crcErrors=0,evictions=0,overflows=0;
 mutable std::atomic<uint32_t> missedPage{~0u};mutable uint32_t missedEpoch=0,missedRequested=0,missedNeeded=0;mutable float missedDeadline=0;
 void miss(uint32_t page)const{uint32_t empty=~0u;if(!missedPage.compare_exchange_strong(empty,page))return;missedEpoch=epoch;for(unsigned n=0;n<requestCount;++n)if(requests[n].page==page){missedRequested=1;missedDeadline=requests[n].deadline;}for(unsigned n=0;n<slotCount;++n)missedNeeded+=slots[n].head||slots[n].stamp==epoch;}
 uint64_t ticket=0;bool reading=false,failed=false;
 static unsigned attackPages(unsigned channels,float rate){
  return (unsigned(std::ceil(kRate*(.25f/channels)*std::clamp(rate,1.f,2.f))+kTaps)*channels*2+kStreamPage-1)/kStreamPage;
 }
 bool configure(const Directory& d,const uint8_t* crc,uint8_t* pool,uint16_t* map,uint32_t* epochs,uint16_t* ids,Head* starts,unsigned capacity,uint32_t identity,void(*refill)()=nullptr){
  if(!d.header.streaming||!capacity||capacity>kStreamSlots||!identity)return false;
  directory=&d;checksums=crc;pcm=pool;lookup=map;marks=epochs;indices=ids;heads=starts;slotCount=capacity;generation=identity;
  for(unsigned at=0;at<d.header.pages;){
   const unsigned count=std::min<unsigned>(512,d.header.pages-at);
   std::memset(lookup+at,0xff,count*sizeof(*lookup));std::memset(marks+at,0,count*sizeof(*marks));
   at+=count;if(refill)refill();
  }
  for(unsigned i=0;i<d.header.assets;++i){new(heads+i) Head{};if(refill&&i%64==63)refill();}
  // Accumulate the largest attack per recording in one pass over the map.
  for(unsigned z=0;z<d.header.zones;++z){
   const auto& zone=d.zones[z];const auto& a=d.assets[zone.asset];auto& h=heads[zone.asset];
   const float rate=exp2f((zone.fixed?0.f:float(int64_t(zone.high)-a.root)/(1<<24)*zone.keyTrack+2.25f/12)+zone.tuning()+(d.header.hasMotion?d.motionFor(z).pitchBound()/1200:0));
   h.count=std::max<unsigned>(h.count,attackPages(a.channels,rate));
   if(refill&&z%16==15)refill();
  }
  for(unsigned i=0;i<d.header.assets;++i){const auto& a=d.assets[i];const auto& l=d.levels[a.firstLevel];auto& h=heads[i];h.first=(l.offset-d.header.metadata)/kStreamPage;
   const unsigned frameBytes=a.channels*2;
   h.count=std::min<unsigned>((l.frames*frameBytes+kStreamPage-1)/kStreamPage,h.count?h.count:attackPages(a.channels,2));
   // A loop that starts at frame zero wraps negative interpolation taps to
   // its end on the very first note. Warm that history with the attack.
   if((a.mode==1||a.mode==3)&&a.loopStart==0){
    h.seamFirst=h.first+std::max<unsigned>(h.count,(a.loopEnd-std::min<unsigned>(a.loopEnd,kTaps))*frameBytes/kStreamPage);
    const unsigned seamEnd=h.first+(a.loopEnd*frameBytes+kStreamPage-1)/kStreamPage;
    if(seamEnd>h.seamFirst)h.seamCount=seamEnd-h.seamFirst;
   }
   if(headSlots+h.total()>capacity)return false;
   // Pinned slots store their recording index in place of an eviction stamp.
   for(unsigned n=0;n<h.total();++n){auto& s=slots[headSlots];s.page=h.page(n);s.head=true;s.stamp=i;lookup[s.page]=headSlots++;}
   if(refill&&i%16==15)refill();
  }
  return slotCount>=d.header.pages||headSlots+reserveSlots()<=slotCount;
 }
 bool resident(uint32_t page)const{return page<directory->header.pages&&lookup[page]<slotCount&&slots[lookup[page]].valid&&slots[lookup[page]].page==page;}
 bool fetch(unsigned level,uint32_t first,unsigned frames,int16_t* out)const{
  if(level>=directory->header.levels||uint64_t(first)+frames>directory->levels[level].frames)return false;
  if(level>=directory->header.assets)return false;const unsigned channels=directory->assets[level].channels;
  uint32_t at=directory->levels[level].offset-directory->header.metadata+first*channels*2;unsigned left=frames*channels*2;auto* dest=reinterpret_cast<uint8_t*>(out);
  while(left){const unsigned page=at/kStreamPage,offset=at%kStreamPage,n=std::min(left,kStreamPage-offset);if(!resident(page)){miss(page);return false;}memcpy(dest,pcm+lookup[page]*kStreamPage+offset,n);dest+=n;left-=n;at+=n;}return true;
 }
 void want(uint32_t page,float deadline){
  if(page>=directory->header.pages)return;
  if(lookup[page]<slotCount){auto& slot=slots[lookup[page]];if(!slot.head)slot.stamp=epoch;if(slot.valid)return;}
  if(marks[page]==epoch){requests[indices[page]].deadline=std::min(requests[indices[page]].deadline,deadline);return;}
  if(requestCount==kStreamRequests){++overflows;return;}marks[page]=epoch;indices[page]=requestCount;requests[requestCount++]={page,deadline};
 }
 void range(const Asset& a,uint32_t first,uint32_t end,float origin,float rate,float delay=0){
  if(first>=end||first>=a.frames)return;end=std::min(end,a.frames);const auto& l=directory->levels[a.firstLevel];const unsigned base=(l.offset-directory->header.metadata)/kStreamPage;
  const float secondsPerFrame=1.f/(kRate*rate);
  const unsigned frameBytes=a.channels*2;
  for(unsigned p=first*frameBytes/kStreamPage;p<=(end*frameBytes-1)/kStreamPage;++p){const unsigned page=base+p;
   // Most look-ahead is already cached. Avoid deadline arithmetic (especially
   // software double division) on the common resident-page path.
   if(lookup[page]<slotCount){auto& slot=slots[lookup[page]];if(!slot.head)slot.stamp=epoch;if(slot.valid)continue;}
   want(page,delay+std::max(0.f,float(p*kStreamPage/frameBytes)-origin)*secondsPerFrame);
  }
 }
 void plan(const Renderer& renderer,const uint16_t* urgent=nullptr,unsigned urgentCount=0,unsigned defaultAsset=0){
  if(failed)return;if(++epoch==0){std::fill_n(marks,directory->header.pages,0u);for(unsigned i=headSlots;i<slotCount;++i)slots[i].stamp=0;epoch=1;}requestCount=0;
  const unsigned readers=std::max(1u,renderer.active());
  for(const auto& v:renderer.voices)if(v.id){const auto& zone=directory->zones[v.zone];const auto& a=directory->assets[zone.asset];double position=v.position;
   const float rate=std::clamp(exp2f(float((v.pitch-double(a.root)/(1<<24))*zone.keyTrack+(zone.fixed?0:renderer.bend/12)+zone.tuning()+renderer.motion(v).pitchBound()/1200)),.000001f,2.f);const bool loop=renderer.looping(v,a);
   if(loop&&position>=a.loopEnd)position=a.loopStart+std::fmod(position-a.loopStart,a.loopEnd-a.loopStart);
   const uint32_t begin=position>kTaps?uint32_t(position)-kTaps:0;
   const uint32_t fairFrames=uint32_t(uint64_t(slotCount-headSlots)*kStreamPage*7/(10*readers*a.channels*2));
   const uint32_t fullHorizon=kRate+kTaps;
   const uint32_t horizon=slotCount>=directory->header.pages?fullHorizon:std::min(fullHorizon,std::max<uint32_t>(kTaps+1,fairFrames));
   if(loop){if(a.mode==3)range(a,begin,std::min<uint32_t>(a.frames,uint32_t(position)+horizon),position,rate);const uint32_t end=std::min<uint32_t>(a.loopEnd,uint32_t(position)+horizon);range(a,begin,end,position,rate);
    const uint32_t before=a.loopEnd>position?uint32_t(a.loopEnd-position):0;
    if(horizon>before){const uint32_t remainder=std::min<uint32_t>(a.loopEnd-a.loopStart,horizon-before);range(a,a.loopStart,a.loopStart+remainder,a.loopStart,rate,float(before/(kRate*rate)));}
   }else range(a,begin,std::min<uint32_t>(a.frames,uint32_t(std::min(position,double(a.frames)))+horizon),position,rate);
   if(v.looped&&position<a.loopStart+kTaps&&a.loopEnd)range(a,a.loopEnd>kTaps?a.loopEnd-kTaps:0,a.loopEnd,a.loopEnd,rate);
  }
  // All heads are pinned. A pressed note goes ahead of background warming,
  // while pages due within the next block keep their playback deadline.
  for(unsigned i=0;i<urgentCount;++i){const auto& h=heads[urgent[i]];if(h.loaded!=h.total())for(unsigned n=0;n<h.total();++n)want(h.page(n),float(kBlock)/kRate);}
  const auto& first=heads[defaultAsset];if(first.loaded!=first.total())for(unsigned n=0;n<first.total();++n)want(first.page(n),.1f);
 }
 bool begin(uint32_t& page,uint64_t& identity){
  if(reading||failed)return false;int best=-1;float deadline=std::numeric_limits<float>::infinity();
  for(unsigned n=0;n<requestCount;++n)if(!resident(requests[n].page)&&requests[n].deadline<deadline){best=n;deadline=requests[n].deadline;}
  if(best<0){
   while(background<headSlots&&slots[background].valid)++background;
   if(background<headSlots)page=slots[background].page;
   else{
    // A sound that fits the cache whole is read to its end once its starts
    // are in, so that nothing is left on the card while it plays. Notes that
    // need a page sooner still go first.
    if(slotCount<directory->header.pages)return false;
    while(fill<directory->header.pages&&resident(fill))++fill;
    if(fill==directory->header.pages)return false;
    page=fill;
   }
  }else page=requests[best].page;
  unsigned slot=lookup[page];
  if(slot>=slotCount){uint32_t oldest=~0u;slot=slotCount;for(unsigned n=headSlots;n<slotCount;++n){const auto& candidate=slots[n];if(!candidate.valid||(candidate.stamp!=epoch&&candidate.stamp<oldest)){slot=n;oldest=candidate.stamp;if(!candidate.valid)break;}}
   if(slot==slotCount)return false;auto& s=slots[slot];if(s.page<directory->header.pages){lookup[s.page]=65535;if(s.valid)++evictions;}s={epoch,uint16_t(page),false,false};lookup[page]=slot;
  }
  loadingSlot=slot;reading=true;ticket=(uint64_t(generation)<<32)|++requestSequence;identity=ticket;return true;
 }
 bool complete(uint64_t identity,const uint8_t* data,void(*copy)(void*,const void*,unsigned)=nullptr){
  if(!reading||identity!=ticket)return false;reading=false;auto& s=slots[loadingSlot];
  if(pageCrc32(data,kStreamPage)!=u32(checksums+s.page*4)){failed=true;++crcErrors;return false;}
  if(copy)copy(pcm+loadingSlot*kStreamPage,data,kStreamPage);else memcpy(pcm+loadingSlot*kStreamPage,data,kStreamPage);s.valid=true;++reads;bytesRead+=kStreamPage;
  lastReadyAsset=kAssets;
  if(s.head){
   ++warmedPages;
   auto& h=heads[s.stamp];
   if(++h.loaded==h.total()){lastReadyAsset=s.stamp;++warmedAssets;}
  }else s.stamp=epoch;
  return true;
 }
 void cancel(){if(reading){auto& s=slots[loadingSlot];s.valid=false;if(!s.head){lookup[s.page]=65535;s={};}reading=false;++requestSequence;}}
 unsigned reserveSlots()const{for(unsigned a=0;a<directory->header.assets;++a)if(directory->assets[a].mode==3&&directory->assets[a].loopEnd<directory->assets[a].frames)return 1024;return 512;}
 unsigned readyAssets()const{return warmedAssets;}
 // True once a sound that fits the cache has been read to its end.
 bool whole()const{return directory&&slotCount>=directory->header.pages&&fill>=directory->header.pages;}
 uint32_t loadedHeads()const{return warmedPages*kStreamPage;}
};
}
