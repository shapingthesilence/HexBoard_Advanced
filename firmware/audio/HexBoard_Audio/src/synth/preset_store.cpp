#include "preset_store.h"
#include "../update/preset_catalog.h"
#include "../update/library_query.h"
#include "../update/preset_sd_paths.h"
#include "sample_exciter.h"
#include "exciter_store.h"
#include "../app/audio_output_test.h"
#include "synth_engine.h"
#include "../config/hardware.h"
#include <Arduino.h>
#include <SPI.h>
#include "../storage/sampler_sd.h"
namespace {
constexpr unsigned kPublishVerifiedSample=4;
struct Verification {
 unsigned phase=0,at=0,start=0,metadata=0,frames=0;
 uint32_t crc=~0u,expected=0,metadataCrc=0,readUs=0,verifyUs=0;
 enum Error : uint8_t {None,Read,Metadata,PcmWrite,Payload,PcmCommit,Cache};
 Error error=None;
 void fail(Error reason){error=reason;phase=3;}
};
Verification verify;
SamplerSD::File file;uint32_t received=0,expected=0;unsigned writing=PresetCatalog::kCapacity;
PresetSdPaths::CatalogDisk<SamplerSD::Disk> disk{SD,FILE_READ,FILE_WRITE};
bool mount(){if(SD.begin())return true;disk.invalidate();return false;}
PresetCatalog::Directory directory;
// Rename/move/favorite: copy a stored sound behind a new label, locally and in
// bounded slices, then publish. Nothing is loaded into the synth.
struct Relabel {unsigned phase=0,to=0;uint32_t at=0,size=0;SamplerSD::File in;};
Relabel relabel;
void serviceRelabel(){
 uint8_t bytes[512];
 for(unsigned slice=0;slice<4&&relabel.phase==1;++slice){
  const unsigned n=std::min<uint32_t>(512u,relabel.size-relabel.at);
  if(n){if(!relabel.in.seek(relabel.at)||relabel.in.read(bytes,n)!=n||file.write(bytes,n)!=n){relabel.phase=3;break;}relabel.at+=n;continue;}
  relabel.in.close();file.flush();file.close();writing=PresetCatalog::kCapacity;
  // Main repairs the references before issuing a separate source deletion.
  relabel.phase=disk.promote(relabel.to,directory)?2:3;
 }
 if(relabel.phase==3){relabel.in.close();file.close();writing=PresetCatalog::kCapacity;}
}
}
namespace PresetStore {
[[gnu::noinline]] static AudioUpdateProtocol::Result probe(const AudioUpdateProtocol::Frame& r,AudioUpdateProtocol::Frame& reply){
 using namespace AudioUpdateProtocol;
 relabel.in.close();relabel={};file.close();writing=PresetCatalog::kCapacity;
 if(!mount())return NotReady;
 disk.nameFolders();
 if(!PresetCatalog::recover(disk,directory)||!PresetCatalog::load(disk,r.arg1/PresetCatalog::kPerEngine,directory))return NotReady;
 reply.arg0=PresetCatalog::kCapacity;return Ok;
}
bool readCatalog(unsigned id,uint8_t* bytes){
 return !file&&mount()&&LibraryQuery::native(disk,id,bytes);
}
void service(){
 if(relabel.phase==1)serviceRelabel();
 if(verify.phase!=1)return;
 // Local SD work: no main/audio round trip per verification sector. Silent
 // voices already released their sample readers before the file job began.
 uint8_t bytes[512];
 for(unsigned slice=0;slice<4&&verify.phase==1;++slice){
  const unsigned total=verify.metadata+verify.frames*2,n=std::min(512u,total-verify.at);
  const uint32_t readAt=micros();
  if(!file.seek(verify.start+verify.at)||file.read(bytes,n)!=n){verify.fail(Verification::Read);break;}
  const uint32_t verifyAt=micros();
  verify.readUs+=verifyAt-readAt;
  const unsigned meta=verify.at<verify.metadata?std::min(n,verify.metadata-verify.at):0;
  for(unsigned i=0;i<n;++i){verify.crc=SampleProtocol::byte(verify.crc,bytes[i]);if(verify.at+i+1==verify.metadata&&~verify.crc!=verify.metadataCrc){verify.fail(Verification::Metadata);break;}}
  if(verify.phase!=1)break;
  for(unsigned i=meta;i<n;i+=4){const unsigned at=(verify.at+i-verify.metadata)/2;int32_t packed=uint32_t(bytes[i])|(uint32_t(bytes[i+1])<<8);if(i+2<n)packed|=uint32_t(bytes[i+2])<<16|uint32_t(bytes[i+3])<<24;if(!SampleExciter::buffer().write(at,packed)){verify.fail(Verification::PcmWrite);break;}}
  if(verify.phase!=1)break;
  verify.verifyUs+=micros()-verifyAt;
  verify.at+=n;
  if(verify.at==total){
   if(~verify.crc!=verify.expected)verify.fail(Verification::Payload);
   else if(!SampleExciter::buffer().commit())verify.fail(Verification::PcmCommit);
   else verify.phase=kPublishVerifiedSample;
  }
 }
}
static AudioUpdateProtocol::Result prepared(AudioUpdateProtocol::Frame& reply){
 // Finish the cache write under an updater request. Its reply is armed
 // after publication, outside the background verification loop.
 if(verify.phase==kPublishVerifiedSample){
  if(ExciterStore::cacheBuffer(AudioOutputTest::refill))verify.phase=2;
  else verify.fail(Verification::Cache);
 }
 reply.arg0=verify.phase;reply.length=10;
 reply.data[0]=verify.metadata+verify.frames*2?verify.at*100/(verify.metadata+verify.frames*2):0;
 memcpy(reply.data+1,&verify.readUs,4);memcpy(reply.data+5,&verify.verifyUs,4);
 reply.data[9]=verify.error;
 return AudioUpdateProtocol::Ok;
}
// Keep the large label/path frame out of the publication call chain. SD waits
// can refill audio, whose rack and reverb also need the core-0 stack.
[[gnu::noinline]] static AudioUpdateProtocol::Result fileCommand(const AudioUpdateProtocol::Frame& r,AudioUpdateProtocol::Frame& reply){
 using namespace AudioUpdateProtocol;
 if(r.arg1>=PresetCatalog::kCapacity)return BadOffset;
 if(r.op==PresetPcmBegin||r.op==PresetPcmData||r.op==PresetPcmCommit){
  if(verify.phase==1||!SynthEngine::ready()||!EngineMemory::physicalOwned())return NotReady;
  auto& pcm=SampleExciter::buffer();
  if(r.op==PresetPcmBegin){uint32_t crc;if(r.length!=4||r.arg0>SampleProtocol::kFrames)return BadSize;memcpy(&crc,r.data,4);return pcm.begin(r.arg0,crc)?Ok:NotReady;}
  if(r.op==PresetPcmCommit)return !r.length&&pcm.commit()?Ok:BadCrc;
  if(!r.length||(r.length&1)||r.arg0>SampleProtocol::kFrames||r.length/2>SampleProtocol::kFrames-r.arg0)return BadSize;
  for(unsigned i=0;i<r.length;i+=4){int32_t packed=uint32_t(r.data[i])|(uint32_t(r.data[i+1])<<8);if(i+2<r.length)packed|=uint32_t(r.data[i+2])<<16|uint32_t(r.data[i+3])<<24;if(!pcm.write(r.arg0+i/2,packed))return BadOffset;}
  return Ok;
 }
 if(r.op==PresetPrepare){
  if(!file||writing<PresetCatalog::kCapacity||r.length!=12||!SynthEngine::ready()||!EngineMemory::physicalOwned())return NotReady;
  PresetCatalog::SoundPrefix prefix;uint32_t args[3];memcpy(args,r.data,12);
  if(!PresetCatalog::readPrefix([](unsigned offset,uint8_t* bytes,unsigned size){return file.seek(offset)&&file.read(bytes,size)==size;},file.size(),r.arg1,prefix))return BadSize;
  const auto& header=prefix.sound;
  const unsigned start=PresetCatalog::prefixSize(prefix.label)+sizeof(header);
  if(header.metadata<128||header.metadata>8192||(header.metadata&3)||header.frames!=args[1]||r.arg0!=start+header.metadata||header.frames>SampleProtocol::kFrames)return BadSize;
  if(!SampleExciter::buffer().begin(header.frames,args[0]))return NotReady;
  verify={};verify.phase=1;verify.start=start;verify.metadata=header.metadata;verify.frames=header.frames;verify.expected=header.crc;verify.metadataCrc=args[2];return Ok;
 }
 if(verify.phase==1&&r.op!=PresetClose)return NotReady;
 if(r.op==PresetClose){verify={};file.close();writing=PresetCatalog::kCapacity;return Ok;}
 if(r.op==PresetDirectory){
  if(!r.length||r.length>256||r.arg0>sizeof(directory)||r.length>sizeof(directory)-r.arg0)return BadSize;
  memcpy(reply.data,reinterpret_cast<const uint8_t*>(&directory)+r.arg0,r.length);reply.length=r.length;return Ok;
 }
 if(r.op==kPresetFindIdentity){
  PresetCatalog::Identity id;
  if(r.length!=sizeof(id)||r.arg1%PresetCatalog::kRows)return BadSize;
  memcpy(&id,r.data,sizeof(id));
  reply.arg0=PresetCatalog::findIdentity(disk,r.arg1,directory.folders[PresetCatalog::folder(r.arg1)].mask,id);
  return Ok;
 }
 if(r.op==PresetNames){
  const unsigned count=r.length/sizeof(PresetCatalog::Name);if(!count||count>3||r.length%sizeof(PresetCatalog::Name)||r.arg0>=32||count>32-r.arg0)return BadSize;
  for(unsigned i=0;i<count;++i){PresetCatalog::Name name;const unsigned row=r.arg0+i,id=PresetCatalog::base(r.arg1)+row;
   if(directory.folders[PresetCatalog::folder(id)].mask&(uint32_t(1)<<row)){
    // A sound the index lists but whose file is missing or unreadable keeps
    // its row under a numbered name, as on main flash, so one bad file never
    // hides the rest of its folder and the row can still be replaced or deleted.
    char path[disk.kSoundPath],tmp[disk.kSoundPath],bak[disk.kSoundPath];disk.sound(id,path,tmp,bak);
    PresetCatalog::Label label;bool read=false;
    if(path[0]){auto f=SD.open(path,FILE_READ);read=f&&f.read(reinterpret_cast<uint8_t*>(&label),sizeof(label))==sizeof(label);}
    if(read&&PresetCatalog::valid(label)&&PresetCatalog::group(label.engine)==id/PresetCatalog::kPerEngine){
     memcpy(name.name,label.name,sizeof(name.name));name.engine=label.engine;name.favorite=label.favorite;
    }else{snprintf(name.name,sizeof(name.name),"Preset %u",id+1);name.engine=PresetCatalog::engine(id);}
   }
   memcpy(reply.data+i*sizeof(name),&name,sizeof(name));
  }reply.length=r.length;return Ok;
 }
 if(r.op==PresetRelabel){
  // arg1 is the stored sound, arg0 its destination slot (same slot to rename in place).
  file.close();relabel.in.close();writing=PresetCatalog::kCapacity;relabel={};
  PresetCatalog::SoundPrefix next,old;
  if(r.length!=offsetof(PresetCatalog::SoundPrefix,sound)||r.arg0>=PresetCatalog::kCapacity||r.arg0/PresetCatalog::kPerEngine!=r.arg1/PresetCatalog::kPerEngine)return BadSize;
  memcpy(&next.label,r.data,sizeof(next.label));memcpy(&next.identity,r.data+sizeof(next.label),sizeof(next.identity));
  if(!PresetCatalog::valid(next.label)||!next.label.reserved||!next.label.name[0]||!PresetCatalog::valid(next.identity))return BadSize;
  if(!mount())return NotReady;
  char path[disk.kSoundPath],tmp[disk.kSoundPath],bak[disk.kSoundPath];disk.sound(r.arg1,path,tmp,bak);
  if(!path[0])return NotReady;
  relabel.in=SD.open(path,FILE_READ);
  if(!relabel.in||!PresetCatalog::readPrefix([](unsigned offset,uint8_t* bytes,unsigned size){return relabel.in.seek(offset)&&relabel.in.read(bytes,size)==size;},relabel.in.size(),r.arg1,old)||
     old.identity.id!=next.identity.id||old.label.engine!=next.label.engine){relabel.in.close();return VerifyFailed;}
  if(r.arg0!=r.arg1){disk.sound(r.arg0,path,tmp,bak);if(path[0]||SD.exists(bak)){relabel.in.close();return BadOffset;}}
  disk.temp(r.arg0,tmp);
  if(!PresetCatalog::begin(disk,r.arg0)||(SD.exists(tmp)&&!SD.remove(tmp))){relabel.in.close();return VerifyFailed;}
  file=SD.open(tmp,FILE_WRITE);if(!file||file.write(r.data,r.length)!=r.length){file.close();relabel.in.close();return VerifyFailed;}
  writing=r.arg0;relabel.to=r.arg0;relabel.size=relabel.in.size();relabel.at=PresetCatalog::prefixSize(old.label);relabel.phase=1;return Ok;
 }
 if(r.op==PresetRelabelState){reply.arg0=relabel.phase;reply.length=1;reply.data[0]=relabel.size?relabel.at*100/relabel.size:0;return Ok;}
 if(r.op==PresetOpen){
  file.close();writing=PresetCatalog::kCapacity;
  char path[disk.kSoundPath],tmp[disk.kSoundPath],bak[disk.kSoundPath];disk.sound(r.arg1,path,tmp,bak);
  if(!path[0])return NotReady;
  file=SD.open(path,FILE_READ);if(!file)return NotReady;reply.arg0=file.size();return Ok;
 }
 if(r.op==PresetRead){if(!file||writing<PresetCatalog::kCapacity||!r.length||r.length>256||r.arg0>file.size()||r.length>file.size()-r.arg0)return BadOffset;
  if(!file.seek(r.arg0)||file.read(reply.data,r.length)!=r.length)return VerifyFailed;reply.length=r.length;return Ok;}
 if(r.op==PresetBegin){
  file.close();writing=PresetCatalog::kCapacity;if(r.arg0<148||r.arg0>140000||r.length!=1||r.data[0]>1)return BadSize;
  if(!mount())return NotReady;
  char path[disk.kSoundPath],tmp[disk.kSoundPath],bak[disk.kSoundPath];disk.sound(r.arg1,path,tmp,bak);
  if(!r.data[0]&&disk.exists(path))return BadOffset;
  if(!PresetCatalog::begin(disk,r.arg1))return VerifyFailed;
  if(SD.exists(tmp)&&!SD.remove(tmp))return VerifyFailed;file=SD.open(tmp,FILE_WRITE);if(!file)return NotReady;
  writing=r.arg1;received=0;expected=r.arg0;return Ok;
 }
 if(r.op==PresetData){if(!file||writing!=r.arg1||r.arg0!=received||!r.length||r.length>expected-received)return BadOffset;
  if(file.write(r.data,r.length)!=r.length){file.close();writing=PresetCatalog::kCapacity;return VerifyFailed;}received+=r.length;reply.arg0=received;return Ok;}
 return BadFrame;
}
AudioUpdateProtocol::Result command(const AudioUpdateProtocol::Frame& r,AudioUpdateProtocol::Frame& reply){
 using namespace AudioUpdateProtocol;
 if(r.op==PresetPrepared)return r.arg1<PresetCatalog::kCapacity?prepared(reply):BadOffset;
 if(r.op!=PresetCommit&&r.op!=PresetDelete&&r.op!=PresetProbe)return fileCommand(r,reply);
 if(r.arg1>=PresetCatalog::kCapacity)return BadOffset;
 if(verify.phase==1)return NotReady;
 if(r.op==PresetProbe)return probe(r,reply);
 if(r.op==PresetDelete){file.close();writing=PresetCatalog::kCapacity;return disk.discard(r.arg1,directory)?Ok:VerifyFailed;}
 if(!file||writing!=r.arg1||received!=expected)return NotReady;
 file.flush();file.close();writing=PresetCatalog::kCapacity;
 return disk.promote(r.arg1,directory)?Ok:VerifyFailed;
}
}
