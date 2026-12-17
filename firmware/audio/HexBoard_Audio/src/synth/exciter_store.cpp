#include "exciter_store.h"
#include "sample_exciter.h"
#include "../storage/audio_assets.h"
#include "../synth/asset_writer.h"
#include <cstdio>
namespace {
using namespace AudioAssets;
auto& writer=AudioAssets::upload();
Disk* output=nullptr;ExciterStore::CacheReader cachedReader=nullptr;
SampleProtocol::Identity selected;
unsigned cachedFrames=0;uint32_t cachedCrc=0;Medium cachedMedium=Medium::Card;bool haveCached=false;
constexpr const char* incoming="/exciters/.incoming.pcm";
void pathFor(unsigned frames,uint32_t crc,char (&path)[48]){snprintf(path,sizeof(path),"/exciters/%08lx-%u.pcm",static_cast<unsigned long>(crc),frames);}
bool expired(uint32_t deadline){return deadline&&int32_t(micros()-deadline)>=0;}
bool verifyFile(AudioAssets::File& file,unsigned bytes,uint32_t checksum,void (*refill)(),uint32_t deadline){
 uint8_t data[256];uint32_t crc=~0u;
 while(bytes&&!expired(deadline)){
  const unsigned n=std::min<unsigned>(sizeof(data),bytes);
  if(file.read(data,n)!=int(n))return false;
  for(unsigned i=0;i<n;++i)crc=SampleProtocol::byte(crc,data[i]);
  bytes-=n;if(refill)refill();
 }
 return !bytes&&~crc==checksum&&!expired(deadline);
}
AudioAssets::File find(unsigned frames,uint32_t crc,bool verify=false,void (*refill)()=nullptr,uint32_t deadline=0){
 char path[48];pathFor(frames,crc,path);
 const unsigned first=haveCached&&cachedFrames==frames&&cachedCrc==crc?unsigned(cachedMedium):0;
 for(unsigned i=0;i<2&&!expired(deadline);++i){
  const auto medium=Medium(first^i);auto& disk=AudioAssets::disk(medium);
  if(!disk.begin())continue;
  auto file=disk.open(path);
  if(!file||file.size()!=frames*2||(verify&&!verifyFile(file,frames*2,crc,refill,deadline)))continue;
  cachedFrames=frames;cachedCrc=crc;cachedMedium=medium;haveCached=true;return file;
 }
 return {};
}
bool begin(unsigned frames,uint32_t crc,Medium medium){
 if(!AudioAssets::claim(Owner::Exciter))return false;writer.abort();output=nullptr;
 if(!frames){if(crc)AudioAssets::release(Owner::Exciter);return crc==0;}
 auto& disk=AudioAssets::disk(medium);if(!disk.begin()||(!disk.exists("/exciters")&&!disk.mkdir("/exciters")))return false;
 if(disk.exists(incoming)&&!disk.remove(incoming))return false;
 if(disk.freeBytes()<uint64_t(frames)*2+8192)return false;
 if(!writer.begin(disk.open(incoming,O_RDWR|O_CREAT|O_EXCL),frames*2,crc))return false;
 output=&disk;return true;
}
bool commit(){
 if(!output){AudioAssets::release(Owner::Exciter);return !writer.expected;}
 if(!writer.finish()){writer.abort();return false;}
 char path[48];pathFor(writer.expected/2,writer.checksum,path);cachedFrames=writer.expected/2;cachedCrc=writer.checksum;cachedMedium=output->medium();haveCached=true;
 // Identical immutable assets are reusable. Verify the old file before
 // keeping it; a corrupt old identity is never accepted by its name alone.
 if(output->exists(path)){
  auto old=output->open(path);
  if(!old||old.size()!=writer.expected||!verifyFile(old,writer.expected,writer.checksum,nullptr,0))return false;
  old.close();
  const bool ok=output->remove(incoming);AudioAssets::release(Owner::Exciter);return ok;
 }
 const bool ok=output->rename(incoming,path);AudioAssets::release(Owner::Exciter);return ok;
}
}
namespace ExciterStore {
void reader(CacheReader reader){cachedReader=reader;}
bool verify(SampleProtocol::Identity asset,void (*refill)(),uint32_t deadlineUs){
 return asset.valid(SampleProtocol::kFrames)&&(asset.empty()||bool(find(asset.frames,asset.crc,true,refill,deadlineUs)));
}
void select(SampleProtocol::Identity asset){selected=asset;}
bool readSelected(int16_t* target,unsigned capacity,unsigned& frames,uint32_t& checksum,void (*refill)()){
 if(selected.frames>capacity)return false;frames=selected.frames;checksum=selected.crc;
 if(!frames)return checksum==0;
 auto file=find(frames,checksum);if(!file)return false;
 for(unsigned at=0;at<frames*2;){const unsigned n=std::min(256u,frames*2-at);if(file.read(reinterpret_cast<uint8_t*>(target)+at,n)!=int(n))return false;at+=n;if(refill)refill();}
 return SampleProtocol::checksum(target,frames)==checksum;
}
bool loadSelected(void (*refill)()){
 auto& pcm=SampleExciter::buffer();
 if(!pcm.begin(selected.frames,selected.crc))return false;
 if(selected.empty())return pcm.commit();
 auto file=find(selected.frames,selected.crc);if(!file)return false;
 uint8_t bytes[256];unsigned at=0;
 const unsigned size=unsigned(selected.frames)*2;
 while(at<size){
  const unsigned n=std::min(256u,size-at);if(file.read(bytes,n)!=int(n))return false;
  for(unsigned i=0;i<n;i+=4){uint32_t packed=uint32_t(bytes[i])|(uint32_t(bytes[i+1])<<8);if(i+2<n)packed|=uint32_t(bytes[i+2])<<16|uint32_t(bytes[i+3])<<24;if(!pcm.write((at+i)/2,packed))return false;}
  at+=n;if(refill)refill();
 }
 return pcm.commit();
}
bool cacheBuffer(void (*refill)()){
 const auto& pcm=SampleExciter::buffer();if(!pcm.length)return true;
 if(!begin(pcm.length,pcm.expectedCrc,Medium::Card)){AudioAssets::release(Owner::Exciter);return false;}
 for(unsigned at=0;at<pcm.length*2;){const unsigned n=std::min(256u,pcm.length*2-at);if(!writer.append(at,reinterpret_cast<const uint8_t*>(pcm.frames)+at,n))return false;at+=n;if(refill)refill();}
 return commit();
}
AudioUpdateProtocol::Result command(const AudioUpdateProtocol::Frame& r,AudioUpdateProtocol::Frame& reply,void (*refill)()){
 using namespace AudioUpdateProtocol;
 if(r.op==kExciterBegin){if(r.arg0>SampleProtocol::kFrames||r.length!=1||r.data[0]>1)return BadSize;if(begin(r.arg0,r.arg1,Medium(r.data[0])))return Ok;AudioAssets::release(Owner::Exciter);return NotReady;}
 if((r.op==kExciterData||r.op==kExciterCommit||r.op==kExciterAbort)&&AudioAssets::owner()!=Owner::Exciter)return NotReady;
 if(r.op==kExciterData){AudioAssets::renew();if(!r.length||!writer.append(r.arg0,r.data,r.length))return BadOffset;reply.arg0=writer.received;return Ok;}
 if(r.op==kExciterCommit){if(r.length)return BadSize;const bool ok=commit();if(!ok){writer.abort();if(output)output->remove(incoming);output=nullptr;AudioAssets::release(Owner::Exciter);}return ok?Ok:BadCrc;}
 if(r.op==kExciterAbort){writer.abort();if(output)output->remove(incoming);output=nullptr;AudioAssets::release(Owner::Exciter);return Ok;}
 if(r.op==kExciterLoad){
  if(r.arg0>SampleProtocol::kFrames||r.length>1||(r.length&&r.data[0]!=1))return BadSize;
  const SampleProtocol::Identity asset{uint16_t(r.arg0),r.arg1};
  if(!asset.valid(SampleProtocol::kFrames))return BadSize;
  if(!asset.empty()&&!find(asset.frames,asset.crc,r.length,refill))return NotReady;
  select(asset);return Ok;
 }
 if(r.op==kExciterRead){
  uint32_t frames,count;if(r.length!=8)return BadSize;memcpy(&frames,r.data,4);memcpy(&count,r.data+4,4);
  if(frames>SampleProtocol::kFrames||!count||count>sizeof(reply.data)||r.arg0>frames*2||count>frames*2-r.arg0)return BadSize;
  if(cachedReader&&cachedReader(frames,r.arg1,r.arg0,reply.data,count)){reply.length=count;return Ok;}
  auto f=find(frames,r.arg1);if(!f||!f.seek(r.arg0)||f.read(reply.data,count)!=int(count))return NotReady;
  reply.length=count;return Ok;
 }
 return BadFrame;
}
}
