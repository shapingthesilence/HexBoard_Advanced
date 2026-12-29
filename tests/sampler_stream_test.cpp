#include "sampler_directory_fixture.h"
#include "audio_worker.h"
#include "../src/sampler/stream_cache.h"
#include "../firmware/audio/HexBoard_Audio/src/synth/sampler_engine.h"
#include "../firmware/audio/HexBoard_Audio/src/synth/sampler_reader.h"
#include <cassert>
#include <cstdlib>
#include <fstream>
#include <vector>
#include <memory>
#include <iostream>
#include <string>
namespace {unsigned allocations=0,outstanding=0,published=0;}
#include "../firmware/audio/HexBoard_Audio/src/synth/synth_memory.h"
void* SynthMemory::allocate(size_t size){++::allocations;auto* p=malloc(size);::outstanding+=p!=nullptr;return p;}
void* SynthMemory::allocateWith(size_t size,uint32_t){return SynthMemory::allocate(size);}
void SynthMemory::release(void* p){if(p){--::outstanding;free(p);}}
MusicalSpi::Event press(unsigned key){MusicalSpi::Event e;e.kind=MusicalSpi::On;e.id=key+1;e.generation=1;e.reserved=key+1;e.velocity=127;e.value=MusicalSpi::logHzForMidi(69);return e;}
int main(int argc,char** argv){
  AudioWorker secondCore(SamplerEngine::worker);
 const uint8_t check[]={'1','2','3','4','5','6','7','8','9'};assert(Sampler::pageCrc32(check,9)==0xcbf43926u&&Sampler::pageCrc32(check,0)==0);
 assert(argc==2);const std::string path=std::string(argv[1])+"/stream.hbs";
 { // A sound that fits the cache is read to its end behind its starts; a larger one stops at its starts.
  for(const bool fits:{true,false}){
   std::ifstream input(fits?std::string(argv[1])+"/stream-fits.hbs":path,std::ios::binary);std::vector<uint8_t> bytes((std::istreambuf_iterator<char>(input)),{});auto directory=std::make_unique<DirectoryFixture>(bytes);const auto& d=*directory;
   const unsigned base=128+d.header.assets*48+d.header.levels*16+d.header.zones*Sampler::kZoneBytes;
   auto cache=std::make_unique<Sampler::StreamCache>();std::vector<uint8_t> pool(Sampler::kStreamSlots*Sampler::kStreamPage);std::vector<uint16_t> lookup(d.header.pages),indices(d.header.pages);std::vector<uint32_t> marks(d.header.pages);std::vector<Sampler::StreamCache::Head> heads(120);
   assert(d.header.streaming&&(d.header.pages<=Sampler::kStreamSlots)==fits);
   assert(cache->configure(d,bytes.data()+base,pool.data(),lookup.data(),marks.data(),indices.data(),heads.data(),Sampler::kStreamSlots,1));
   cache->epoch=1;uint32_t page;uint64_t ticket;unsigned reads=0;
   const auto read=[&]{assert(cache->complete(ticket,bytes.data()+d.header.metadata+page*Sampler::kStreamPage));++reads;};
   while(reads<cache->headSlots){assert(cache->begin(page,ticket));read();}
   assert(reads<d.header.pages&&!cache->whole());
   if(!fits){assert(!cache->begin(page,ticket));continue;}
   // A note that needs a page goes ahead of the fill.
   const uint32_t last=d.header.pages-1;assert(!cache->resident(last));cache->want(last,0);
   assert(cache->begin(page,ticket)&&page==last);read();cache->requestCount=0;
   while(cache->begin(page,ticket))read();
   assert(reads==d.header.pages&&cache->whole()&&!cache->evictions);
   for(uint32_t n=0;n<d.header.pages;++n)assert(cache->resident(n));
  }
 }
 { // Page ownership, publication, split fetches and late completions.
  std::ifstream input(path,std::ios::binary);std::vector<uint8_t> bytes((std::istreambuf_iterator<char>(input)),{});auto directory=std::make_unique<DirectoryFixture>(bytes);const auto& d=*directory;assert(d.header.streaming&&d.assets[0].mode==3&&d.assets[0].loopEnd<d.assets[0].frames);
  auto cache=std::make_unique<Sampler::StreamCache>();std::vector<uint8_t> pool(Sampler::kStreamSlots*Sampler::kStreamPage);std::vector<uint16_t> lookup(d.header.pages),indices(d.header.pages);std::vector<uint32_t> marks(d.header.pages);std::vector<Sampler::StreamCache::Head> heads(120);
  const unsigned base=128+d.header.assets*48+d.header.levels*16+d.header.zones*Sampler::kZoneBytes;
  assert(cache->configure(d,bytes.data()+base,pool.data(),lookup.data(),marks.data(),indices.data(),heads.data(),Sampler::kStreamSlots,1));
  int16_t out[40];assert(!cache->fetch(0,0,40,out));cache->epoch=1;cache->want(0,0);cache->want(0,1);assert(cache->requestCount==1);uint32_t page;uint64_t ticket;
  assert(cache->begin(page,ticket)&&page==0);assert(!cache->fetch(0,0,40,out));cache->cancel();assert(!cache->complete(ticket,bytes.data()+d.header.metadata));
  auto publish=[](void* destination,const void* source,unsigned n){++published;memcpy(destination,source,n);};
  assert(cache->begin(page,ticket));assert(cache->complete(ticket,bytes.data()+d.header.metadata,publish));assert(published==1);assert(cache->fetch(0,0,40,out)&&!memcmp(out,bytes.data()+d.header.metadata,sizeof(out)));
  assert(!cache->fetch(0,2040,40,out));cache->want(1,0);assert(cache->begin(page,ticket)&&page==1);assert(cache->complete(ticket,bytes.data()+d.header.metadata+4096));assert(cache->fetch(0,2040,40,out)&&!memcmp(out,bytes.data()+d.header.metadata+4080,sizeof(out)));
  // A pipelined SD read owns its unpublished slot while playback replans.
  // An obsolete request may complete safely; no second read can reuse it.
  cache->want(30,-2);assert(cache->begin(page,ticket)&&page==30);
  auto idle=std::make_unique<Sampler::Renderer>();cache->plan(*idle);
  uint32_t nextPage;uint64_t nextTicket;assert(cache->reading&&!cache->begin(nextPage,nextTicket));
  assert(cache->complete(ticket,bytes.data()+d.header.metadata+30*4096)&&cache->resident(30));
  cache->want(2,-2);assert(cache->begin(page,ticket)&&page==2);auto corrupted=std::vector<uint8_t>(4096,0);assert(!cache->complete(ticket,corrupted.data(),publish)&&published==1&&cache->failed&&cache->crcErrors==1&&!cache->resident(2));
  // Four velocity layers at 30 roots must leave >=2 MiB for runtime pages.
  // Each head covers the top of a three-semitone zone, +2 bend and 25 cents.
  auto h=d.header;h.assets=h.levels=h.zones=120;auto dense=std::make_unique<DirectoryFixture>(h);
  for(unsigned i=0;i<120;++i){dense->assets[i]=d.assets[0];dense->assets[i].mode=0;dense->assets[i].firstLevel=i;dense->levels[i]=d.levels[0];dense->zones[i]=d.zones[0];dense->zones[i].asset=i;dense->zones[i].high=dense->assets[i].root+int32_t(1.5/12*(1<<24));}
  cache=std::make_unique<Sampler::StreamCache>();assert(cache->configure(*dense,bytes.data()+base,pool.data(),lookup.data(),marks.data(),indices.data(),heads.data(),Sampler::kStreamSlots,2));
  const unsigned minimum=unsigned(std::ceil(Sampler::kRate*.25*std::exp2(3.75/12))+Sampler::kTaps)*2;
  assert(cache->heads[0].count*4096>=minimum&&cache->headSlots+cache->reserveSlots()<=Sampler::kStreamSlots);
  // A higher rate across the same layers needs more starts than the old
  // 6 MiB pool could admit with its refill reserve.
  for(unsigned i=0;i<120;++i)dense->zones[i].high=dense->assets[i].root+(1<<24);
  cache=std::make_unique<Sampler::StreamCache>();
  assert(!cache->configure(*dense,bytes.data()+base,pool.data(),lookup.data(),marks.data(),indices.data(),heads.data(),1536,3));
  cache=std::make_unique<Sampler::StreamCache>();
  assert(cache->configure(*dense,bytes.data()+base,pool.data(),lookup.data(),marks.data(),indices.data(),heads.data(),Sampler::kStreamSlots,4));
 }
 SamplerReader::testDelay(2);assert(SamplerEngine::begin(path.c_str()));assert(SamplerEngine::loading().streaming&&SamplerEngine::loading().phase==1);const auto lifetime=SamplerEngine::lifetimeStatus();const unsigned count=allocations;
 SamplerEngine::service(); // A default head page is already in flight.
 SamplerEngine::event(press(15));
 for(unsigned i=0;i<10000&&!SamplerEngine::held();++i){SamplerEngine::service();SamplerEngine::render();}
 assert(SamplerEngine::held()==1&&SamplerEngine::loading().readyAssets==1&&SamplerEngine::loading().phase==1);
 for(unsigned i=0;i<20000&&SamplerEngine::loading().phase==1;++i)SamplerEngine::service();assert(SamplerEngine::loading().phase==2);
 for(unsigned i=0;i<15;++i)SamplerEngine::event(press(i));assert(SamplerEngine::held()==16);
 MusicalSpi::Event bend;bend.kind=MusicalSpi::Bend;bend.value=2*65536;SamplerEngine::event(bend);
 double energy=0;
 for(unsigned b=0;b<3300;++b){
  for(unsigned s=0;s<9;++s)SamplerEngine::service();const auto* out=SamplerEngine::render();assert(out);for(unsigned n=0;n<Sampler::kBlock*2;++n){assert(std::abs(int64_t(out[n]))<=2147483647);energy+=double(out[n])*out[n];}
  if(b==1800){ // Release an interior sustain loop: follow its recorded tail.
   auto release=press(0);release.kind=MusicalSpi::Off;SamplerEngine::event(release);
  }
 }
 auto stats=SamplerEngine::telemetry();assert(energy>1e18&&stats.notes==16&&stats.heldPeak==16&&!stats.starved&&!stats.rejected&&!stats.queueOverflows&&!stats.crcErrors&&stats.evictions>0&&stats.readBytes>Sampler::kStreamSlots*Sampler::kStreamPage&&allocations==count);
 SamplerEngine::pause();SamplerEngine::resume();for(unsigned i=0;i<9;++i)SamplerEngine::service();SamplerEngine::render();assert(!SamplerEngine::telemetry().starved);
 SamplerEngine::panic();assert(!SamplerEngine::held());
 SamplerEngine::pause();assert(SamplerEngine::replaceInstrument(2,(std::string(argv[1])+"/stream-bad.hbs").c_str()));SamplerEngine::resume();SamplerEngine::event(press(0));
 for(unsigned i=0;i<2000&&SamplerEngine::loading().phase==1;++i)SamplerEngine::service();assert(SamplerEngine::loading().phase==3&&!SamplerEngine::held()&&SamplerEngine::telemetry().crcErrors==1);
 auto after=SamplerEngine::lifetimeStatus();assert(after.arenas==lifetime.arenas&&after.kernelBuilds==lifetime.kernelBuilds&&after.stops==lifetime.stops);
 assert(SamplerEngine::replaceInstrument(3,path.c_str()));SamplerReader::testFailAfter(0);for(unsigned i=0;i<20&&SamplerEngine::loading().phase==1;++i)SamplerEngine::service();assert(SamplerEngine::loading().phase==3);SamplerReader::testFailAfter(-1);
 assert(SamplerEngine::replaceInstrument(4,(std::string(argv[1])+"/stream-voices.hbs").c_str()));assert(SamplerEngine::loading().voiceLimit==2);
 for(unsigned i=0;i<20000&&SamplerEngine::loading().phase==1;++i)SamplerEngine::service();assert(SamplerEngine::loading().phase==2&&SamplerEngine::loading().voiceLimit==2);
 SamplerEngine::event(press(0));SamplerEngine::event(press(1));SamplerEngine::event(press(2));assert(SamplerEngine::held()==2);
 SamplerEngine::stop();assert(!outstanding);
 { // Stereo cache fetches preserve interleaving across page boundaries.
  const auto stereoPath=std::string(argv[1])+"/stream-stereo.hbs";std::ifstream input(stereoPath,std::ios::binary);std::vector<uint8_t> bytes((std::istreambuf_iterator<char>(input)),{});auto d=std::make_unique<DirectoryFixture>(bytes);assert(d->assets[0].channels==2);
  auto c=std::make_unique<Sampler::StreamCache>();std::vector<uint8_t> pool(Sampler::kStreamSlots*4096);std::vector<uint16_t> map(d->header.pages),ids(d->header.pages);std::vector<uint32_t> epochs(d->header.pages);std::vector<Sampler::StreamCache::Head> heads(d->header.assets);unsigned base=128+d->header.assets*48+d->header.levels*16+d->header.zones*48;assert(c->configure(*d,bytes.data()+base,pool.data(),map.data(),epochs.data(),ids.data(),heads.data(),Sampler::kStreamSlots,2));c->epoch=1;
  for(unsigned p=0;p<2;++p){c->want(p,0);uint32_t page;uint64_t ticket;assert(c->begin(page,ticket)&&c->complete(ticket,bytes.data()+d->header.metadata+page*4096));}int16_t stereo[80];assert(c->fetch(0,1020,40,stereo)&&!memcmp(stereo,bytes.data()+d->header.metadata+4080,sizeof(stereo)));
  assert(SamplerEngine::begin(stereoPath.c_str()));for(unsigned i=0;i<20000&&SamplerEngine::loading().phase==1;++i)SamplerEngine::service();assert(SamplerEngine::loading().phase==2);const unsigned before=allocations;
  for(unsigned i=0;i<16;++i)SamplerEngine::event(press(i));SamplerEngine::event(bend);double energy=0;
  for(unsigned b=0;b<3300;++b){for(unsigned n=0;n<9;++n)SamplerEngine::service();const auto* out=SamplerEngine::render();for(unsigned n=0;n<Sampler::kBlock;++n){energy+=double(out[n*2])*out[n*2];assert(std::abs(int64_t(out[n*2])+out[n*2+1])<150000);}}
  const auto t=SamplerEngine::telemetry();assert(energy>1e18&&t.heldPeak==16&&t.readBytes>Sampler::kStreamSlots*4096&&!t.starved&&!t.rejected&&!t.crcErrors&&!t.queueOverflows&&allocations==before);
 }
 SamplerEngine::stop();assert(!outstanding);
 // A paged flash bank smaller than the streaming reserve keeps every page
 // it reads, while only loading the pinned start before becoming ready.
 const std::string small=std::string(argv[1])+"/paged-small.hbs",flash="/@flash"+small;
 SamplerReader::testDelay(0);assert(SamplerEngine::begin(flash.c_str()));
 for(unsigned i=0;i<1000&&SamplerEngine::loading().phase==1;++i)SamplerEngine::service();
 const auto warm=SamplerEngine::telemetry();
 assert(SamplerEngine::loading().phase==2&&warm.headPages==warm.pageReads&&warm.headPages<warm.cachePages);
 assert(warm.cachePages==warm.payloadPages&&warm.pcmBytes==warm.cachePages*Sampler::kStreamPage);
 SamplerEngine::event(press(0));
 assert(SamplerEngine::held()==1);
 for(unsigned b=0;b<1000;++b){for(unsigned s=0;s<4;++s)SamplerEngine::service();assert(SamplerEngine::render());}
 const auto steady=SamplerEngine::telemetry();
 assert(steady.notes==1&&!steady.starved&&!steady.evictions&&steady.pageReads==steady.payloadPages);
 assert(SamplerEngine::replaceInstrument(8194,small.c_str()));
 SamplerEngine::invalidateInstrument(small.c_str(),false);
 assert(SamplerEngine::loading().phase==1);
 SamplerEngine::invalidateInstrument(small.c_str(),true);
 assert(SamplerEngine::loading().phase==0&&!SamplerEngine::telemetry().pcmBytes);
 SamplerEngine::stop();assert(!outstanding);
 // A directory larger than the request queue must load without enqueueing
 // every background recording at once.
 const std::string large=std::string(argv[1])+"/stream-large.hbs";
 assert(SamplerEngine::begin(large.c_str()));
 for(unsigned i=0;i<8000&&SamplerEngine::loading().phase==1;++i)SamplerEngine::service();
 assert(SamplerEngine::loading().phase==2&&SamplerEngine::loading().readyAssets==1800);
 assert(SamplerEngine::telemetry().headPages==1800&&!SamplerEngine::telemetry().queueOverflows);
 auto last=press(0);last.value=MusicalSpi::logHzForMidi(114);last.velocity=60;
 SamplerEngine::event(last);
 assert(SamplerEngine::held()==1);
 assert(SamplerEngine::render());
 assert(!SamplerEngine::telemetry().starved);
 SamplerEngine::stop();assert(!outstanding);
 const std::string poly=std::string(argv[1])+"/stream-poly.hbs";
 assert(SamplerEngine::begin(poly.c_str()));
 for(unsigned i=0;i<8000&&SamplerEngine::loading().phase==1;++i)SamplerEngine::service();
 assert(SamplerEngine::loading().phase==2&&SamplerEngine::loading().voiceLimit==Sampler::kHeld);
 auto playable=[&](unsigned id,unsigned note){auto e=press(id);e.value=MusicalSpi::logHzForMidi(note);return e;};
 for(unsigned i=0;i<Sampler::kHeld;++i)SamplerEngine::event(playable(i,60+i));
 for(unsigned block=0;block<480;++block){
  if(block==205){
   for(unsigned i=0;i<Sampler::kTails;++i){
    auto off=playable(i,60+i);off.kind=MusicalSpi::Off;SamplerEngine::event(off);
    SamplerEngine::event(playable(Sampler::kHeld+i,60+Sampler::kHeld+i));
   }
  }
  for(unsigned tick=0;tick<32;++tick)SamplerEngine::service();
  assert(SamplerEngine::render());
 }
 const auto capacity=SamplerEngine::telemetry();
 assert(capacity.heldPeak==Sampler::kHeld&&capacity.activePeak==Sampler::kVoices&&!capacity.rejected&&!capacity.starved&&!capacity.queueOverflows);
 SamplerEngine::stop();assert(!outstanding);
 std::cout<<"Streaming sampler: >16 MiB bank, 16 independent voices, +2 bend, SFZ sustain release/tail, demand heads, page-sized flash cache, eviction, delayed I/O, stale/CRC/read failure, retained engine and allocation-free playback passed.\n";
}
