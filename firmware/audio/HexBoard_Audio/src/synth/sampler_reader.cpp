#include "sampler_reader.h"
#include <cstring>
#include <algorithm>
#include "synth_memory.h"
#ifdef HEXBOARD_HOST_TEST
#include <cstdio>
#else
#include <Arduino.h>
#include <hardware/dma.h>
#include <cstdint>
// Exported by Arduino-Pico libpico; its optional SDK header is not in the Arduino include set.
extern "C" void xip_cache_invalidate_range(uintptr_t,uintptr_t);
#include <hardware/regs/addressmap.h>
#include "../storage/audio_assets.h"
#include "../app/audio_output_test.h"
#endif

namespace {
struct Extent {uint32_t offset,sector,count;};
struct Mapped {uint32_t bytes=0;unsigned first=0,count=0;
#ifdef HEXBOARD_HOST_TEST
 FILE* handle=nullptr;
#endif
};
// Resident: library checks and invalidation (SamplerEngine::invalidateInstrument)
// close and map files while another engine plays.
Mapped files[SamplerReader::kFiles];
Extent* extents=nullptr;
unsigned fileCount=0,extentCount=0;
// The transfer block is claimed from SRAM while a reader is mounted: 4 KiB
// that the engines which never stream keep as heap.
constexpr unsigned kBlockBytes=4096;
uint8_t* block=nullptr;
unsigned transferBytes=512;
const char* failure="none";
uint32_t completed=0,publishedDma=0;
bool busy=false;
bool flashMode=false;
#ifdef HEXBOARD_HOST_TEST
unsigned delayPolls=0,remainingPolls=0,currentFile=0;
uint32_t currentOffset=0;
int failAfter=-1;
#else
int publishDma=-1;
auto& filesystem=SamplerSD::disk.volume;
fs::File flashInput;
unsigned currentFile=0;uint32_t currentOffset=0;unsigned doneBytes=0,runBytes=0;
bool startRun(){
 const auto& m=files[currentFile];const uint32_t logical=(currentOffset+doneBytes)/512;
 unsigned low=0,high=m.count;while(low<high){const unsigned mid=(low+high)/2;if(extents[m.first+mid].offset<=logical)low=mid+1;else high=mid;}
 if(!low){failure="extent_missing";return false;}const auto& e=extents[m.first+low-1];if(logical-e.offset>=e.count){failure="extent_missing";return false;}
 const unsigned count=std::min<unsigned>((transferBytes-doneBytes)/512,e.count-(logical-e.offset));runBytes=count*512;
 if(!SamplerSD::disk.card.startAsync(e.sector+logical-e.offset,count)){failure="sdio_start";return false;}return true;
}
#endif
}
namespace SamplerReader {
bool startTransfer(unsigned id,uint32_t at);
const char* error(){return failure;}
uint32_t sectors(){return completed;}
uint32_t dmaPublications(){return publishedDma;}
const uint8_t* data(){return block;}
#ifndef HEXBOARD_HOST_TEST
__attribute__((noinline,optimize("O3"),section(".hb_sampler_code.publish")))
#endif
void copyPage(void* destination,const void* source,unsigned bytes){
#ifndef HEXBOARD_HOST_TEST
 const uintptr_t address=reinterpret_cast<uintptr_t>(destination);
 if(publishDma>=0&&bytes==4096&&!(address&15)&&address>=0x11000000u&&address+bytes<=0x12000000u){
  // The page is unpublished: discard old cache lines, write via the uncached
  // PSRAM alias, then invalidate before publishing to either render worker.
  const uintptr_t offset=address-XIP_BASE;
  xip_cache_invalidate_range(offset,bytes);
  auto cfg=dma_channel_get_default_config(publishDma);channel_config_set_transfer_data_size(&cfg,DMA_SIZE_32);channel_config_set_read_increment(&cfg,true);channel_config_set_write_increment(&cfg,true);channel_config_set_dreq(&cfg,DREQ_FORCE);channel_config_set_irq_quiet(&cfg,true);
  dma_channel_configure(publishDma,&cfg,reinterpret_cast<void*>(address+XIP_NOCACHE_NOALLOC_BASE-XIP_BASE),source,bytes/4,true);
  const uint32_t began=micros();bool ok=true;
  while(dma_channel_is_busy(publishDma))if(uint32_t(micros()-began)>1000){dma_channel_abort(publishDma);ok=false;break;}
  const uint32_t errors=DMA_CH0_CTRL_TRIG_READ_ERROR_BITS|DMA_CH0_CTRL_TRIG_WRITE_ERROR_BITS;
  if(dma_hw->ch[publishDma].ctrl_trig&errors){hw_set_bits(&dma_hw->ch[publishDma].ctrl_trig,errors);ok=false;}
  __dmb();xip_cache_invalidate_range(offset,bytes);
  if(ok){++publishedDma;return;}
 }
#endif
 memcpy(destination,source,bytes);
}

bool quiesce(){
#ifdef HEXBOARD_HOST_TEST
 busy=false;return true;
#else
 while(busy){const int result=poll();AudioOutputTest::refill();if(result<0)return false;}
 return flashMode||bool(SamplerSD::disk.card.type()&&SamplerSD::disk.card.syncDevice());
#endif
}
void close(){
#ifdef HEXBOARD_HOST_TEST
 for(auto& f:files){if(f.handle)fclose(f.handle);f={};}
#else
 if(busy&&!flashMode)SamplerSD::disk.card.abortAsync();flashInput.close();
 for(auto& f:files)f={};
 if(publishDma>=0){dma_channel_cleanup(publishDma);dma_channel_unclaim(publishDma);publishDma=-1;}
#endif
 SynthMemory::release(extents);extents=nullptr;SynthMemory::release(block);block=nullptr;fileCount=extentCount=0;busy=flashMode=false;
}
bool mount(bool flash){
 close();failure="none";completed=0;publishedDma=0;
 block=static_cast<uint8_t*>(SynthMemory::allocateWith(kBlockBytes,0));if(!block){failure="block_memory";return false;}
 flashMode=flash;
#ifdef HEXBOARD_HOST_TEST
 return true;
#else
 if(flash){
  if(!AudioAssets::disk(AudioAssets::Medium::Flash).begin()){failure="flash_mount";close();return false;}
 }else{
  extents=static_cast<Extent*>(SynthMemory::allocateWith(sizeof(Extent)*kExtents,1));if(!extents){failure="extent_memory";return false;}
  if(!SamplerSD::disk.begin()){failure="mount";close();return false;}
 }
 publishDma=dma_claim_unused_channel(false);if(publishDma>=0){dma_channel_set_irq0_enabled(publishDma,false);dma_channel_set_irq1_enabled(publishDma,false);}
 return true;
#endif
}
bool map(const char* path,unsigned& id){
 if(busy||fileCount>=kFiles){failure="file_limit";return false;}
 auto& m=files[fileCount];
#ifdef HEXBOARD_HOST_TEST
 if(flashMode&&(fileCount||strncmp(path,"/@flash/",8))){failure="flash_file_limit";return false;}
 m.handle=fopen(path+(flashMode?7:0),"rb");if(!m.handle){failure="file_open";return false;}
 if(fseek(m.handle,0,SEEK_END)){fclose(m.handle);m={};return false;}const auto n=ftell(m.handle);
 if(n<0||uint64_t(n)>0x40000000u){fclose(m.handle);m={};failure="file_size";return false;}m.bytes=uint32_t(n);
#else
 if(flashMode){
  if(fileCount||strncmp(path,"/@flash",7)){failure="flash_file_limit";return false;}
  flashInput=LittleFS.open(path+7,"r");if(!flashInput||flashInput.isDirectory()){failure="flash_open";return false;}
  m.bytes=flashInput.size();id=fileCount++;return true;
 }
 FsFile f=filesystem.open(path,O_RDONLY);if(!f||!f.isFile()||f.fileSize()>0x40000000u){failure="file_open";return false;}
 m.bytes=uint32_t(f.fileSize());m.first=extentCount;
 Sector_t first,last;
 if(f.isContiguous()&&f.contiguousRange(&first,&last)){
  if(extentCount>=kExtents||uint64_t(first)+(m.bytes+511)/512>0xffffffffu){failure="extent_limit";return false;}
  extents[extentCount++]={0,uint32_t(first),(m.bytes+511)/512};m.count=1;id=fileCount++;return true;
 }
 const uint32_t clusterBytes=filesystem.bytesPerCluster(),clusterSectors=filesystem.sectorsPerCluster();
 if(!clusterBytes||!clusterSectors){failure="cluster_size";return false;}
 // SdFat's cursor holds the cluster of position-1. Seek one byte into each
 // cluster to walk just the FAT chain, without reading a PCM sector per cluster.
 for(uint32_t at=0;at<m.bytes;at+=clusterBytes){
  AudioOutputTest::refill();
  if(!f.seekSet(at+1)||f.curCluster()<2){failure="file_chain";return false;}
  const uint64_t sector=uint64_t(filesystem.dataStartSector())+uint64_t(f.curCluster()-2)*clusterSectors;
  const uint32_t n=std::min(clusterSectors,(m.bytes-at+511)/512);
  if(sector+n>0xffffffffu){failure="sector_range";return false;}
  if(m.count&&extents[extentCount-1].sector+extents[extentCount-1].count==sector){extents[extentCount-1].count+=n;}
  else {if(extentCount>=kExtents){failure="fragmentation_limit";return false;}extents[extentCount++]={at/512,uint32_t(sector),n};++m.count;}
 }
#endif
 id=fileCount++;return true;
}
uint32_t size(unsigned id){return id<fileCount?files[id].bytes:0;}
bool setupRead(unsigned id,uint32_t at,void* bytes,unsigned count){
 if(busy||id>=fileCount||uint64_t(at)+count>files[id].bytes)return false;
#ifdef HEXBOARD_HOST_TEST
 return fseek(files[id].handle,at,SEEK_SET)==0&&fread(bytes,1,count,files[id].handle)==count;
#else
 auto* out=static_cast<uint8_t*>(bytes);
 if(flashMode){
  if(!flashInput.seek(at)){failure="flash_seek";return false;}
  while(count){
   const unsigned n=std::min<unsigned>(kBlockBytes,count);
   if(flashInput.read(out,n)!=int(n)){failure="flash_read";return false;}
   out+=n;count-=n;AudioOutputTest::refill();
  }
  return true;
 }
 while(count){if(!start(id,at&~511u,false))return false;int result;do{result=poll();AudioOutputTest::refill();}while(result==0);if(result<0)return false;
  const unsigned n=std::min<unsigned>(count,512-(at&511));memcpy(out,block+(at&511),n);out+=n;at+=n;count-=n;}
 return true;
#endif
}
bool start(unsigned id,uint32_t at,bool sequential){
 (void)sequential;transferBytes=512;return startTransfer(id,at);
}
bool startPage(unsigned id,uint32_t at){if(at&4095){failure="page_alignment";return false;}transferBytes=4096;return startTransfer(id,at);}
bool startTransfer(unsigned id,uint32_t at){
 if(busy||id>=fileCount||(at&511)||at>=files[id].bytes){failure="read_bounds";return false;}
 busy=true;
#ifdef HEXBOARD_HOST_TEST
 currentFile=id;currentOffset=at;remainingPolls=delayPolls;return true;
#else
 currentFile=id;currentOffset=at;doneBytes=0;if(!flashMode&&!startRun()){busy=false;return false;}return true;
#endif
}
int poll(){
 if(!busy)return -1;
#ifdef HEXBOARD_HOST_TEST
 if(remainingPolls){--remainingPolls;return 0;}
 if(failAfter>=0&&int(completed)>=failAfter){busy=false;failure="injected_read";return -1;}
 memset(block,0,kBlockBytes);const unsigned n=std::min<uint32_t>(transferBytes,files[currentFile].bytes-currentOffset);
 if(fseek(files[currentFile].handle,currentOffset,SEEK_SET)||fread(block,1,n,files[currentFile].handle)!=n){busy=false;failure="read";return -1;}
 busy=false;completed+=transferBytes/512;return 1;
#else
 if(flashMode){
  // LittleFS reads are synchronous. Yield to the output loop between slices
  // and publish the page only after its final slice and checksum.
  const unsigned n=std::min<uint32_t>(transferBytes,files[currentFile].bytes-currentOffset);
  if(!doneBytes&&flashInput.position()!=currentOffset&&!flashInput.seek(currentOffset)){busy=false;failure="flash_seek";return -1;}
  const unsigned slice=std::min(1024u,n-doneBytes);
  if(flashInput.read(block+doneBytes,slice)!=int(slice)){busy=false;failure="flash_read";return -1;}
  doneBytes+=slice;
  if(doneBytes<n)return 0;
  if(n<transferBytes)memset(block+n,0,transferBytes-n);
  busy=false;completed+=transferBytes/512;return 1;
 }
 const int result=SamplerSD::disk.card.pollAsync(block+doneBytes);if(result<0){busy=false;failure="sdio_read_crc_or_timeout";return -1;}if(!result)return 0;
 doneBytes+=runBytes;completed+=runBytes/512;if(doneBytes==transferBytes){busy=false;return 1;}
 if(!startRun()){busy=false;return -1;}return 0;
#endif
}
int finish(){return busy?0:1;}

#ifdef HEXBOARD_HOST_TEST
void testDelay(unsigned n){delayPolls=n;}
void testFailAfter(int n){failAfter=n;}
#endif
}
