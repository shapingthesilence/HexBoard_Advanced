#include "sampler_store.h"
#include "sampler_engine.h"
#include "../sampler/format.h"
#include "../sampler/piano_accents.h"
#include "../sampler/settings.h"
#include "../sampler/library.h"
#include "../update/library_query.h"
#include "../app/audio_output_test.h"
#include "../config/hardware.h"
#include <Arduino.h>
#include <SPI.h>
#include "../storage/audio_assets.h"
#include "asset_writer.h"
#include <algorithm>
namespace {
auto& upload=AudioAssets::upload();
auto& file=upload.file;
AudioAssets::Disk* storage=&AudioAssets::disk(AudioAssets::Medium::Card);
auto& store(){return *storage;}
uint32_t expected=0,received=0,checksum=0,crc=~0u,lastAt=~0u,lastSize=0,lastCrc=0;
constexpr const char* temporary="/sampler/incoming.tmp";
char active[SamplerLibrary::kPathBytes]="/sampler/active.hbs",backup[SamplerLibrary::kPathBytes+16]="/sampler/previous.hbs";bool textFile=false,accentFile=false;
bool recalledPath=false;
bool mount(){using namespace HexBoardAudioHardware;return store().begin()&&Sampler::recoverSettings(store(),O_RDONLY,O_RDWR);}
}
namespace SamplerStore {
bool checkSource(unsigned selector, Source& source, uint32_t deadlineUs) {
  const bool selected=selector==MusicalSpi::kSelectedSampler;
  source.id=selected?SamplerEngine::selectedInstrument():selector;
  if(file||!SamplerLibrary::validSource(source.id))return false;storage=&AudioAssets::disk(source.id>=SamplerLibrary::kFlashSource?AudioAssets::Medium::Flash:AudioAssets::Medium::Card);if(!store().begin())return false;
  if(source.id==1)return SamplerEngine::checkPianoSource(deadlineUs);
  if(selected)snprintf(source.path,sizeof(source.path),"%s",SamplerEngine::selectedPath());
  else if(!SamplerLibrary::sourcePath(store(),source.id%SamplerLibrary::kFlashSource,source.path,sizeof(source.path)))return false;
  AudioAssets::File input=store().open(source.path+(!strncmp(source.path,"/@flash",7)?7:0),FILE_READ);
  uint8_t bytes[1024];Sampler::Header header;
  if(!input||input.read(bytes,Sampler::kHeaderBytes)!=Sampler::kHeaderBytes||
     !Sampler::decodeHeader(bytes,header)||input.size()!=header.total)return false;
  uint32_t crc=~0u;
  for(unsigned left=header.metadata-Sampler::kHeaderBytes;left;){
    AudioOutputTest::refill();
    if(int32_t(micros()-deadlineUs)>=0)return false;
    const unsigned count=std::min(left,unsigned(sizeof(bytes)));
    if(input.read(bytes,count)!=int(count))return false;
    crc=Sampler::crcStep(crc,bytes,count);left-=count;
  }
  if(~crc!=header.metadataCrc)return false;
  if(source.id>=SamplerLibrary::kFlashSource&&strncmp(source.path,"/@flash",7)){char path[SamplerLibrary::kPathBytes];snprintf(path,sizeof(path),"/@flash%s",source.path);snprintf(source.path,sizeof(source.path),"%s",path);}
  return true;
}
AudioUpdateProtocol::Result readCatalog(const AudioUpdateProtocol::Frame& incoming,AudioUpdateProtocol::Frame& reply){
  if(file)return AudioUpdateProtocol::NotReady;
  auto request=incoming;storage=&AudioAssets::disk(request.arg0>=SamplerLibrary::kFlashSource?AudioAssets::Medium::Flash:AudioAssets::Medium::Card);request.arg0%=SamplerLibrary::kFlashSource;
  using namespace AudioUpdateProtocol;
  // Browsing is read-only. Journal repair belongs to settings/instrument
  // maintenance and must not nest its buffers or writes inside live rendering.
  struct Reading {Reading(){SamplerEngine::pause(false);}~Reading(){SamplerEngine::resume(false);}} reading;
    if(request.arg0>=LibraryQuery::kSamplerFolders){
      if(request.length||request.arg1!=4||request.arg0>=LibraryQuery::kFolderNames)return BadSize;
      if(file||!store().begin())return NotReady;
      reply.arg0=request.arg0;reply.length=LibraryQuery::kBytes;memset(reply.data,0,reply.length);
      uint32_t mask=0;
      if(request.arg0==LibraryQuery::kSamplerFolders){
        SamplerLibrary::folderPage(store(),0,SamplerLibrary::kFolders,[&](unsigned slot,const char* path){
          mask|=uint32_t(1)<<slot;
          const uint32_t key=LibraryQuery::folderKey(!strcmp(path,"/sampler/instruments")?"Card instruments":strrchr(path,'/')+1);
          memcpy(reply.data+5+slot*sizeof(key),&key,sizeof(key));
        });
      }else{
        const unsigned first=(request.arg0-LibraryQuery::kSamplerMasks)*SamplerLibrary::kSlots;
        SamplerLibrary::sourcePage(store(),first,SamplerLibrary::kSlots,[&](unsigned slot,AudioAssets::File&,const char*){mask|=uint32_t(1)<<(slot-first);});
      }
      memcpy(reply.data,&mask,sizeof(mask));
      if(request.arg0==LibraryQuery::kSamplerFolders)reply.data[4]=store().exists("/sampler/active.hbs");
      return Ok;
    }
    if(request.length||request.arg0>=SamplerLibrary::kDirectory+SamplerLibrary::kSlots||!request.arg1||request.arg1>4||request.arg0%32+request.arg1>SamplerLibrary::kSlots)return BadSize;
    if(file||!store().begin())return NotReady;
    reply.arg0=incoming.arg0;reply.length=request.arg1*SamplerLibrary::kWireBytes;memset(reply.data,0,reply.length);
    if(request.arg0>=SamplerLibrary::kDirectory){
      const unsigned first=request.arg0-SamplerLibrary::kDirectory;
      SamplerLibrary::folderPage(store(),first,request.arg1,[&](unsigned slot,const char* path){auto* entry=reply.data+(slot-first)*SamplerLibrary::kWireBytes;const char* name=!strcmp(path,"/sampler/instruments")?"Card instruments":strrchr(path,'/')+1;memcpy(entry,name,std::min(size_t(32),strlen(name)));entry[33]=2;});
    }else SamplerLibrary::sourcePage(store(),request.arg0,request.arg1,[&](unsigned slot,AudioAssets::File& input,const char* path){
      uint8_t bytes[Sampler::kHeaderBytes];Sampler::Header header;if(input.read(bytes,sizeof(bytes))!=sizeof(bytes)||!Sampler::decodeHeader(bytes,header)||input.size()!=header.total)return;
      auto* entry=reply.data+(slot-request.arg0)*SamplerLibrary::kWireBytes;const char* name=strrchr(path,'/')+1;memcpy(entry,name,std::min(size_t(32),strlen(name)-4));for(unsigned n=0;n<4;++n)entry[32+n]=header.total>>(8*n);
    });return Ok;
}
AudioUpdateProtocol::Result command(const AudioUpdateProtocol::Frame& request,AudioUpdateProtocol::Frame& reply){
  using namespace AudioUpdateProtocol;
  if(request.op==AssetCatalog)return readCatalog(request,reply);
  if(!file&&request.op!=AssetBegin&&request.op!=AssetLibraryBegin){const unsigned source=request.op==AssetSource?request.arg0:SamplerEngine::selectedInstrument();storage=&AudioAssets::disk(source>=SamplerLibrary::kFlashSource?AudioAssets::Medium::Flash:AudioAssets::Medium::Card);}
  // The music lease has ended. Keep the sampler/output arena alive while
  // stopped card operations temporarily render silence; always resume on error.
  struct Maintenance {Maintenance(){SamplerEngine::pause();}~Maintenance(){SamplerEngine::resume();}} maintenance;
  if(request.op==AssetSource){
    if(!SamplerLibrary::validSource(request.arg0)||request.arg1||request.length>=SamplerLibrary::kPathBytes)return BadSize;
    if(file)return NotReady;
    const bool named=request.arg0%SamplerLibrary::kFlashSource>=SamplerLibrary::kFirstStored;
    const bool flash=request.arg0>=SamplerLibrary::kFlashSource;
    char path[SamplerLibrary::kPathBytes]={};
    if(request.length){
      if(!named||memchr(request.data,0,request.length))return BadSize;
      memcpy(path,request.data,request.length);
      if(!SamplerLibrary::instrumentPath(path))return BadSize;
    }
    const bool resident=SamplerEngine::ready();
    if(resident&&SamplerEngine::selectedInstrument()==request.arg0&&SamplerEngine::loading().phase!=0&&SamplerEngine::loading().phase!=3&&
       (request.length||!recalledPath)){
      const auto* previous=SamplerEngine::selectedPath()+(flash?7:0);
      if(!request.length||!strcmp(path,previous)){
        if(named){reply.length=strlen(previous);memcpy(reply.data,previous,reply.length);}
        reply.arg0=request.arg0;reply.arg1=1;return Ok;
      }
    }
    if(!resident&&AudioOutputTest::active())return NotReady;
    if(named){if(!mount()||(!request.length&&!SamplerLibrary::sourcePath(store(),request.arg0%SamplerLibrary::kFlashSource,path,sizeof(path))))return NotReady;AudioAssets::File input=store().open(path,FILE_READ);uint8_t bytes[Sampler::kHeaderBytes];Sampler::Header header;
      if(!input)return NotReady;if(input.read(bytes,sizeof(bytes))!=sizeof(bytes)||!Sampler::decodeHeader(bytes,header)||input.size()!=header.total)return BadCrc;}
    if(resident){if(!SamplerEngine::replaceInstrument(request.arg0,path))return NotReady;reply.arg1=2;}
    else SamplerEngine::selectInstrument(request.arg0,path);
    recalledPath=request.length!=0;
    if(named){reply.length=strlen(path);memcpy(reply.data,path,reply.length);}
    reply.arg0=request.arg0;return Ok;
  }
  if(request.op==AssetSettings){
    const bool staged=AudioOutputTest::awaitingActivation();
    if(request.arg0>1||request.arg1||request.length!=(request.arg0?Sampler::kHeaderBytes:0)||file||SamplerEngine::pianoSelected()||
       (staged?request.arg0||!store().begin():!mount()))return BadSize;
    const char* path=SamplerEngine::selectedPath()+(SamplerEngine::selectedInstrument()>=SamplerLibrary::kFlashSource?7:0);
    if(request.arg0){if(!Sampler::writeSettings(store(),path,request.data,O_RDONLY,O_RDWR,O_WRONLY|O_CREAT|O_TRUNC))return VerifyFailed;if(!SamplerEngine::updateSettings(request.data))return BadCrc;}
    AudioAssets::File input=store().open(path,FILE_READ);Sampler::Header checked;if(!input||input.read(reply.data,Sampler::kHeaderBytes)!=Sampler::kHeaderBytes||!Sampler::decodeHeader(reply.data,checked))return BadCrc;
    reply.length=Sampler::kHeaderBytes;return Ok;
  }
  if(request.op==AssetPerformance){
    if(request.length||request.arg0||request.arg1||file||!(AudioOutputTest::awaitingActivation()?store().begin():mount()))return NotReady;
    if(SamplerEngine::pianoSelected()){Sampler::defaultPerformanceBytes(reply.data);const auto crc=Sampler::crc32(reply.data,Sampler::kPerformanceBytes-4);for(unsigned i=0;i<4;++i)reply.data[180+i]=crc>>(8*i);reply.length=Sampler::kPerformanceBytes;return Ok;}
    AudioAssets::File input=store().open(SamplerEngine::selectedPath()+(SamplerEngine::selectedInstrument()>=SamplerLibrary::kFlashSource?7:0),FILE_READ);uint8_t bytes[Sampler::kHeaderBytes];Sampler::Header header;
    if(!input||input.read(bytes,sizeof(bytes))!=sizeof(bytes)||!Sampler::decodeHeader(bytes,header)||input.size()!=header.total)return BadCrc;
    if(!header.hasPerformance){reply.length=0;return Ok;}
    const uint32_t at=Sampler::kHeaderBytes+header.assets*Sampler::kAssetBytes+header.levels*Sampler::kLevelBytes+header.zones*Sampler::kZoneBytes+header.pages*4;
    Sampler::PatchPerformance performance;
    if(!input.seek(at)||input.read(reply.data,Sampler::kPerformanceBytes)!=Sampler::kPerformanceBytes||Sampler::crc32(reply.data,Sampler::kPerformanceBytes-4)!=Sampler::u32(reply.data+Sampler::kPerformanceBytes-4)||!Sampler::decodePerformance(reply.data,performance))return BadCrc;
    reply.length=Sampler::kPerformanceBytes;
    if(header.hasJi){if(input.read(reply.data+reply.length,Sampler::kJiBytes)!=Sampler::kJiBytes||!Sampler::decodeJi(reply.data+reply.length,performance))return BadCrc;reply.length+=Sampler::kJiBytes;}
    return Ok;
  }
  if(request.op==kAssetRack){
    if(request.length||request.arg0||request.arg1||file||!(AudioOutputTest::awaitingActivation()?store().begin():mount()))return NotReady;
    reply.length=0;if(SamplerEngine::pianoSelected())return Ok;
    AudioAssets::File input=store().open(SamplerEngine::selectedPath()+(SamplerEngine::selectedInstrument()>=SamplerLibrary::kFlashSource?7:0),FILE_READ);uint8_t bytes[Sampler::kHeaderBytes];Sampler::Header header;
    if(!input||input.read(bytes,sizeof(bytes))!=sizeof(bytes)||!Sampler::decodeHeader(bytes,header)||input.size()!=header.total)return BadCrc;
    if(!header.hasRack)return Ok;
    const uint32_t at=Sampler::kHeaderBytes+header.assets*Sampler::kAssetBytes+header.levels*Sampler::kLevelBytes+header.zones*Sampler::kZoneBytes+header.pages*4+
      (header.hasPerformance?Sampler::kPerformanceBytes:0)+(header.hasJi?Sampler::kJiBytes:0)+(header.hasMotion?(header.zones+1)*Sampler::kMotionBytes:0);
    static_assert(Sampler::kRackBytes<=sizeof(reply.data),"The rack record fits one reply");
    if(!input.seek(at)||input.read(reply.data,Sampler::kRackBytes)!=Sampler::kRackBytes||Sampler::crc32(reply.data,Sampler::kRackBytes-4)!=Sampler::u32(reply.data+Sampler::kRackBytes-4))return BadCrc;
    reply.length=Sampler::kRackBytes;return Ok;
  }
  if(request.op==AssetLibraryManage){
    if(request.arg1>1)return BadSize;storage=&AudioAssets::disk(request.arg1?AudioAssets::Medium::Flash:AudioAssets::Medium::Card);
    if(file||!mount())return NotReady;
    if(request.arg0>2||request.length<4)return BadSize;const auto* lengths=request.data;unsigned total=4;for(unsigned i=0;i<4;++i){if(lengths[i]>SamplerLibrary::kNameBytes)return BadSize;total+=lengths[i];}if(total!=request.length)return BadSize;
    char parts[4][SamplerLibrary::kNameBytes+1]={};unsigned at=4;for(unsigned i=0;i<4;++i){memcpy(parts[i],request.data+at,lengths[i]);at+=lengths[i];if(strlen(parts[i])!=lengths[i])return BadSize;}
    char from[SamplerLibrary::kPathBytes],to[SamplerLibrary::kPathBytes];if(request.arg0==2){if(!SamplerLibrary::component(parts[0])||lengths[1]||lengths[2]||lengths[3])return BadSize;snprintf(from,sizeof(from),"/sampler/instruments/%s",parts[0]);return store().rmdir(from)?Ok:VerifyFailed;}
    if(!SamplerLibrary::namedPath(parts[0],parts[1],from,sizeof(from)))return BadSize;
    const bool flash=storage->medium()==AudioAssets::Medium::Flash;
    if(request.arg0==1){if(!store().remove(from))return VerifyFailed;SamplerEngine::invalidateInstrument(from,flash);return Ok;}
    if(!SamplerLibrary::namedPath(parts[2],parts[3],to,sizeof(to))||!store().exists(from)||store().exists(to))return VerifyFailed;
    char directory[SamplerLibrary::kPathBytes];snprintf(directory,sizeof(directory),"/sampler/instruments/%s",parts[2]);if(!store().exists(directory)&&!store().mkdir(directory))return NotReady;
    if(!store().rename(from,to))return VerifyFailed;SamplerEngine::invalidateInstrument(from,flash);return Ok;
  }
  if(request.op==AssetColors){
    // Stopped metadata query: at most 32 physical keys, RGB + presence flag.
    if(request.length||request.arg0>=133||!request.arg1||request.arg1>32||request.arg0+request.arg1>133)return BadSize;
    if(SamplerEngine::pianoSelected()){reply.length=request.arg1*4;memset(reply.data,0,reply.length);reply.arg1=1;return Ok;} // Keep the normal pitched-layout palette.
    if(SamplerEngine::readColors(request.arg0,request.arg1,reply.data)){reply.length=request.arg1*4;return Ok;}
    if(!mount())return NotReady;AudioAssets::File input=store().open(SamplerEngine::selectedPath()+(SamplerEngine::selectedInstrument()>=SamplerLibrary::kFlashSource?7:0),FILE_READ);if(!input)return NotReady;
    uint8_t bytes[Sampler::kHeaderBytes];Sampler::Header header;
    if(input.read(bytes,sizeof(bytes))!=sizeof(bytes)||!Sampler::decodeHeader(bytes,header)||input.size()!=header.total)return BadCrc;
    reply.length=request.arg1*4;memset(reply.data,0,reply.length);
    const uint32_t zones=Sampler::kHeaderBytes+header.assets*Sampler::kAssetBytes+header.levels*Sampler::kLevelBytes;
    for(unsigned i=0;i<header.zones;++i){Sampler::Zone zone;if(!input.seek(zones+i*Sampler::kZoneBytes)||input.read(bytes,Sampler::kZoneBytes)!=int(Sampler::kZoneBytes)||!Sampler::decodeZone(bytes,zone))return BadCrc;
      if(zone.key>=request.arg0&&zone.key<request.arg0+request.arg1){auto* color=reply.data+(zone.key-request.arg0)*4;color[3]|=2;if(zone.colorAssigned){memcpy(color,zone.color,3);color[3]|=1;}}}
    return Ok;
  }
  if(request.op==AssetAbort){if(AudioAssets::owner()!=AudioAssets::Owner::Sampler)return NotReady;upload.abort();store().remove(temporary);AudioAssets::release(AudioAssets::Owner::Sampler);received=expected=0;return Ok;}
  if(request.op==AssetBegin||request.op==AssetLibraryBegin){
    if(AudioAssets::owner()!=AudioAssets::Owner::None&&AudioAssets::owner()!=AudioAssets::Owner::Sampler)return NotReady;upload.abort();AudioAssets::release(AudioAssets::Owner::Sampler);received=expected=0;lastAt=~0u;
    textFile=accentFile=false;
    char folder[SamplerLibrary::kNameBytes+1]={},name[SamplerLibrary::kNameBytes+1]={};
    if(request.op==AssetLibraryBegin){
      if(request.length<3||request.data[0]>3||!request.data[1]||request.data[1]>SamplerLibrary::kNameBytes||!request.data[2]||request.data[2]>SamplerLibrary::kNameBytes||request.length!=3+request.data[1]+request.data[2])return BadSize;
      memcpy(folder,request.data+3,request.data[1]);memcpy(name,request.data+3+request.data[1],request.data[2]);textFile=(request.data[0]&1)!=0;storage=&AudioAssets::disk(request.data[0]&2?AudioAssets::Medium::Flash:AudioAssets::Medium::Card);if(strlen(folder)!=request.data[1]||strlen(name)!=request.data[2])return BadSize;
      accentFile=SamplerLibrary::accentFile(name);
      if(textFile&&accentFile)return BadSize;
      if(!SamplerLibrary::namedPath(folder,name,active,sizeof(active))||(!textFile&&!accentFile&&!SamplerLibrary::sampleFile(name)))return BadSize;snprintf(backup,sizeof(backup),"%s.previous",active);
    }else{if(request.length>1||(request.length&&request.data[0]>1))return BadSize;storage=&AudioAssets::disk(request.length&&request.data[0]?AudioAssets::Medium::Flash:AudioAssets::Medium::Card);strcpy(active,"/sampler/active.hbs");strcpy(backup,"/sampler/previous.hbs");}
    if(textFile?(!request.arg0||request.arg0>65536):(request.arg0<512||request.arg0>Sampler::kMaximumFileBytes||(request.arg0&511)))return BadSize;
    if(accentFile&&request.arg0>Sampler::PianoAccents::kMaxBytes)return BadSize;
    if(!mount()||(!store().exists("/sampler")&&!store().mkdir("/sampler")))return NotReady;
    if(request.op==AssetLibraryBegin){if(!store().exists("/sampler/instruments")&&!store().mkdir("/sampler/instruments"))return NotReady;char directory[SamplerLibrary::kPathBytes];snprintf(directory,sizeof(directory),"/sampler/instruments/%s",folder);if(!store().exists(directory)&&!store().mkdir(directory))return NotReady;if(store().exists(active))return VerifyFailed;}
    if(store().exists(temporary)&&!store().remove(temporary))return VerifyFailed;
    if(store().freeBytes()<uint64_t(request.arg0)+8192)return NoMemory;
    if(!upload.begin(store().open(temporary,O_RDWR|O_CREAT|O_EXCL),request.arg0,request.arg1))return NotReady;
    if(!AudioAssets::claim(AudioAssets::Owner::Sampler)){upload.abort();return NotReady;}
    if(request.op==AssetBegin)SamplerEngine::selectInstrument(storage->medium()==AudioAssets::Medium::Flash?SamplerLibrary::kFlashSource:0,"/sampler/active.hbs");
    expected=request.arg0;checksum=request.arg1;crc=~0u;reply.arg0=0;return Ok;
  }
  if(AudioAssets::owner()!=AudioAssets::Owner::Sampler||!file||!expected)return NotReady;
  AudioAssets::renew();
  if(request.op==AssetData){
    if(!request.length||request.length>256)return BadSize;
    if(!upload.append(request.arg0,request.data,request.length))return BadOffset;
    received=upload.received;reply.arg0=received;return Ok;
  }
  if(request.op==AssetCommit){
    if(request.length||received!=expected)return BadSize;
    if(!upload.finish())return BadCrc;expected=0;AudioAssets::release(AudioAssets::Owner::Sampler);
    char checked[SamplerLibrary::kPathBytes+8];snprintf(checked,sizeof(checked),"%s%s",storage->medium()==AudioAssets::Medium::Flash?"/@flash":"",temporary);
    if(accentFile){
      char parent[SamplerLibrary::kPathBytes];strcpy(parent,active);parent[strlen(parent)-1]='s';
      auto input=store().open(parent,FILE_READ);uint8_t bytes[Sampler::kHeaderBytes];Sampler::Header header;
      if(!input||input.read(bytes,sizeof(bytes))!=sizeof(bytes)||!Sampler::decodeHeader(bytes,header)||!header.pianoDamper||input.size()!=header.total)return BadCrc;
      input.close();
      if(!SamplerEngine::validateAccents(checked,header.payloadCrc))return BadCrc;
    }else if(!textFile&&!SamplerEngine::validate(checked))return BadCrc;
    // Preserve a previous complete version. A failed final rename restores it;
    // temporary files never become selectable assets.
    if(store().exists(backup)&&!store().remove(backup))return VerifyFailed;
    const bool previous=store().exists(active);if(previous&&!store().rename(active,backup))return VerifyFailed;
    if(!store().rename(temporary,active)){if(previous)store().rename(backup,active);return VerifyFailed;}
    SamplerEngine::invalidateInstrument(active,storage->medium()==AudioAssets::Medium::Flash);reply.arg0=received;return Ok;
  }
  return BadFrame;
}
}
