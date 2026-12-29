#include "speed.h"
#include "sampler_engine.h"
#include "reverb.h"
#include "sampler_effects.h"
#include "piano_accent_player.h"
#include "piano_resonance.h"
#include "engine_memory.h"
#include "output_limiter.h"
#ifdef HEXBOARD_HOST_TEST
#else
#endif
#include "sampler_loading.h"
#include "sampler_reader.h"
#ifdef HEXBOARD_HOST_TEST
#include "../../../../../src/sampler/renderer.h"
#include "../../../../../src/sampler/stream_cache.h"
#include "../../../../../src/sampler/wav.h"
#include "../../../../../src/sampler/kw_piano.h"
#include "../../../../../src/sampler/kw_cache.h"
#include "../../../../../src/sampler/library.h"
#else
#include "../sampler/renderer.h"
#include "../sampler/sram_placement.h"
#include "../sampler/stream_cache.h"
#include "../sampler/wav.h"
#include "../sampler/kw_piano.h"
#include "../sampler/kw_cache.h"
#include "../sampler/library.h"
#endif
#include "sampler_kernels.h"
#include "render_job.h"
#include <new>
#include <cstring>
#include <cstdlib>
#include <cassert>
#include <cstdio>
#ifdef HEXBOARD_HOST_TEST
#include <cstdio>
#include <chrono>
#else
#include <Arduino.h>
#include <psram.h>
#include "../storage/audio_assets.h"
#include "../app/audio_output_test.h"
#include <SPI.h>
#include "../config/hardware.h"
#include <pico.h>
#endif
#include "synth_memory.h"
namespace {
struct StreamState {
 Sampler::StreamCache cache;
 uint64_t ticket=0;unsigned file=0;uint32_t readingPage=0,readStart=0,readMaxUs=0,pollMaxUs=0,verifyMaxUs=0,planMaxUs=0,planned=~0u;
};
struct Runtime {
  void* allocation=nullptr;void* kernelAllocation=nullptr;void* motionMetadata=nullptr;
  void* directoryAllocation=nullptr;size_t directorySram=0;
  Sampler::Directory directory;
  Sampler::Renderer renderer;
  int16_t* pcm=nullptr;void* pcmAllocation=nullptr;int16_t* coefficients[Sampler::kBands+1]={};int16_t* derivative[Sampler::kBands+1]={};
  uint32_t* offsets=nullptr;
  int32_t output[Sampler::kBlock*2]={};
  SamplerEffects::Output effects;
  SamplerEffects::PianoResonance resonance;
  float pianoGain[Sampler::kPianoMixChannels]={};
  bool resonanceSolo=false;
  SamplerEffects::PianoAccentPlayer accents;
  void* accentStorage=nullptr;
  struct ResonancePitch {uint32_t age=0;float pitch=0;bool exact=false,deferred=false;};
  ResonancePitch resonancePitches[Sampler::kVoices];
  SynthLimiter::Lookahead<Sampler::kBlock> limiter;SynthReverb::State* reverb=nullptr;
  uint32_t renderBlocks=0,control=0,pcmBytes=0,loadMs=0,postMixMax=0,rackMax=0,stageMax=0,stage[2]={},coreMax[2]={};
  SamplerLoading::State* loading=nullptr;
  StreamState* stream=nullptr;void* streamMaps=nullptr;void* streamLookup=nullptr;
  bool content=false,kernelsReady=false;unsigned maintenance=0,readOnlyMaintenance=0;
};
void updatePianoMix(Runtime& r){
  for(unsigned i=0;i<Sampler::kPianoMixChannels;++i)r.pianoGain[i]=Sampler::pianoMixGain(r.directory.header.pianoMix[i]);
}
constexpr size_t alignDsp(size_t n){return (n+31)&~size_t(31);}
constexpr size_t coefficientStride=alignDsp((Sampler::kPhases+1)*Sampler::kTaps*sizeof(int16_t)),derivativeStride=alignDsp(Sampler::kPhases*Sampler::kTaps*sizeof(int16_t));
constexpr size_t runtimeBytes=sizeof(Runtime)+31;
constexpr size_t kernelBytes=(Sampler::kBands+1)*(coefficientStride+derivativeStride)+31;
constexpr size_t arenaBytes=runtimeBytes+kernelBytes;
Runtime* runtime=nullptr;

const char* lastError="not_loaded";
SamplerEngine::Telemetry previous;
SamplerEngine::Lifetime lifetime;
bool usePiano=false;unsigned selectedSource=0;char patchPath[SamplerLibrary::kPathBytes]="/sampler/active.hbs";
bool bypassPianoCache=false;
char library[240]={};
uint32_t clockUs(){
#ifdef HEXBOARD_HOST_TEST
return uint32_t(std::chrono::duration_cast<std::chrono::microseconds>(std::chrono::steady_clock::now().time_since_epoch()).count());
#else
return micros();
#endif
}
uint32_t clockMs(){
#ifdef HEXBOARD_HOST_TEST
return uint32_t(std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now().time_since_epoch()).count());
#else
return millis();
#endif
}
void upkeep(){
#ifndef HEXBOARD_HOST_TEST
 if(runtime&&(!runtime->content||runtime->maintenance))AudioOutputTest::refill();
#endif
}
class Input {
#ifdef HEXBOARD_HOST_TEST
  FILE* file=nullptr;
#else
  AudioAssets::File file;
#endif
 public:
  bool open(const char* path,bool mount=true){
#ifdef HEXBOARD_HOST_TEST
    (void)mount;file=fopen(path+(!strncmp(path,"/@flash/",8)?7:0),"rb");return file;
#else
    using namespace HexBoardAudioHardware;

    const bool flash=!strncmp(path,"/@flash",7);auto& disk=AudioAssets::disk(flash?AudioAssets::Medium::Flash:AudioAssets::Medium::Card);
    if(mount&&!disk.begin())return false;
    file=disk.open(path+(flash?7:0),FILE_READ);return bool(file);
#endif
  }
  uint32_t size(){
#ifdef HEXBOARD_HOST_TEST
    const long at=ftell(file);fseek(file,0,SEEK_END);const long n=ftell(file);fseek(file,at,SEEK_SET);return n<0?0:uint32_t(n);
#else
    return file.size();
#endif
  }
  bool read(uint32_t at,void* data,unsigned bytes){
#ifdef HEXBOARD_HOST_TEST
    return fseek(file,at,SEEK_SET)==0&&fread(data,1,bytes,file)==bytes;
#else
    return file.seek(at)&&file.read(static_cast<uint8_t*>(data),bytes)==int(bytes);
#endif
  }
  ~Input(){
#ifdef HEXBOARD_HOST_TEST
    if(file)fclose(file);
#else
    if(file)file.close();
#endif
  }
};
bool accentDirectory(Input& input,Sampler::PianoAccents::Bank& bank,uint32_t pianoCrc){
  using namespace Sampler::PianoAccents;
  uint8_t header[kHeaderBytes+kMaxClips*kClipBytes];
  const auto size=input.size();
  return size>=sizeof(header)&&input.read(0,header,sizeof(header))&&
         bank.decode(header,sizeof(header),size)&&bank.pianoCrc==pianoCrc;
}
bool accentData(Input& input,const Sampler::PianoAccents::Bank& bank,uint8_t* destination){
  uint8_t buffer[1024];uint32_t crc=~0u;
  for(unsigned at=Sampler::PianoAccents::kHeaderBytes;at<bank.bytes;){
    const unsigned n=std::min<unsigned>(sizeof(buffer),bank.bytes-at);
    auto* out=destination?destination+at:buffer;
    if(!input.read(at,out,n))return false;
    crc=Sampler::crcStep(crc,out,n);at+=n;upkeep();
  }
  return ~crc==bank.checksum;
}
void loadAccents(Runtime& r,const char* path){
  if(!r.directory.header.pianoDamper)return;
  const size_t size=strlen(path);
  if(size<4||size>=SamplerLibrary::kPathBytes||strcmp(path+size-4,".hbs"))return;
  char companion[SamplerLibrary::kPathBytes];memcpy(companion,path,size+1);companion[size-1]='a';
  Input input;
  if(!input.open(companion,false)||!accentDirectory(input,r.accents.bank,r.directory.header.payloadCrc))return;
  auto* samples=static_cast<uint8_t*>(SynthMemory::allocateWith(r.accents.bank.bytes,1));
  if(!samples)return;
  if(!accentData(input,r.accents.bank,samples)){SynthMemory::release(samples);return;}
  r.accentStorage=samples;r.accents.data=samples;
}
void clearAccents(Runtime& r){
  SynthMemory::release(r.accentStorage);r.accentStorage=nullptr;r.accents={};
}
#ifndef HEXBOARD_HOST_TEST
__attribute__((noinline,optimize("O3"),section(".hb_sampler_code.fetch")))
#endif
bool fetch(void* context,unsigned level,uint32_t at,unsigned frames,int16_t* destination){
  auto& r=*static_cast<Runtime*>(context);if(r.stream)return !r.stream->cache.failed&&r.stream->cache.fetch(level,at,frames,destination);if(level>=r.directory.header.levels||uint64_t(at)+frames>r.directory.levels[level].frames)return false;
  // Locate channels using immutable directory data. Each worker stages
  // its own caches before DSP; fetching never occurs in the sample loop.
  unsigned channels=0;for(unsigned a=0;a<r.directory.header.assets;++a){const auto& asset=r.directory.assets[a];if(level>=asset.firstLevel&&level<asset.firstLevel+asset.levels){channels=asset.channels;break;}}
  if(!channels)return false;memcpy(destination,reinterpret_cast<const uint8_t*>(r.pcm)+r.offsets[level]+at*channels*2,frames*channels*2);return true;
}
}
namespace SamplerEngine {
bool updateSettings(const uint8_t* bytes){
 Sampler::Header header;if(!Sampler::decodeHeader(bytes,header))return false;
 if(runtime&&runtime->content){auto& r=runtime->renderer;const auto& old=runtime->directory.header;
  if(old.heldVoices!=header.heldVoices||old.tailVoices!=header.tailVoices)r.panic();
  if(!old.ensemble&&header.ensemble&&!runtime->effects.ensembleMix)runtime->effects.clearEnsemble();
  runtime->directory.header=header;updatePianoMix(*runtime);const bool warming=runtime->loading&&runtime->loading->status.phase!=2;
  r.heldLimit=warming?std::min<unsigned>(4,header.heldVoices):header.heldVoices;r.activeLimit=r.heldLimit+(warming?std::min<unsigned>(2,header.tailVoices):header.tailVoices);
  if(runtime->loading)runtime->loading->status.voiceLimit=r.heldLimit;
 }return true;
}
bool ready(){return runtime;}
bool readColors(unsigned first,unsigned count,uint8_t* colors){
 if(!runtime||!runtime->content)return false;
 const auto& d=runtime->directory;
 memset(colors,0,count*4);
 for(unsigned i=0;i<d.header.zones;++i){const auto& zone=d.zones[i];
  if(zone.key>=first&&zone.key<first+count){auto* color=colors+(zone.key-first)*4;color[3]|=2;if(zone.colorAssigned){memcpy(color,zone.color,3);color[3]|=1;}}
 }
 return true;
}
void selectInstrument(unsigned source,const char* path){if(runtime||!SamplerLibrary::validSource(source)||(source>=2&&(!path||strlen(path)>=sizeof(patchPath))))return;selectedSource=source;usePiano=source==1;if(!usePiano){const char* local=source%SamplerLibrary::kFlashSource?path:"/sampler/active.hbs";snprintf(patchPath,sizeof(patchPath),"%s%s",source>=SamplerLibrary::kFlashSource&&strncmp(local,"/@flash",7)?"/@flash":"",local);}}
unsigned selectedInstrument(){return selectedSource;}
const char* selectedPath(){return patchPath;}
void selectPiano(bool enabled){selectInstrument(enabled?1:0);}
bool pianoSelected(){return usePiano;}
const char* error(){return lastError;}
unsigned held(){return runtime?runtime->renderer.held():0;}
Loading loading(){if(!runtime||!runtime->loading)return {};auto status=runtime->loading->status;status.pending=runtime->loading->pendingCount();return status;}
Telemetry telemetry(){
 if(!runtime)return previous;
 const auto& s=runtime->renderer.stats;
 Telemetry t{s.noteOns,s.noteOffs,s.rejected,s.starved,s.steals,s.heldPeak,s.activePeak,s.levelChanges};
 t.keyDamperUpdates=s.keyDamperUpdates;
 t.resonancePeak=runtime->resonance.peak;t.tuningSteps=AudioTuning::grid.count;t.tuningRevision=AudioTuning::revision;
 if(runtime->accents.data){t.accentClips=runtime->accents.bank.count;t.accentBytes=runtime->accents.bank.bytes;}
 std::copy_n(runtime->accents.starts,4,t.accentStarts);
 t.pcmBytes=runtime->pcmBytes;
 t.sramBytes=arenaBytes+runtime->directorySram+sizeof(SynthReverb::State)+SynthReverb::kStorageBytes;
 t.loadMs=runtime->loadMs;t.postMixMaxUs=runtime->postMixMax;t.rackMaxUs=runtime->rackMax;t.stageMax=runtime->stageMax;t.core0Max=runtime->coreMax[0];t.core1Max=runtime->coreMax[1];
 t.firstStarvedZone=s.firstStarvedZone;t.firstStarvedFrame=s.firstStarvedFrame;
 t.heldLimit=runtime->renderer.heldLimit;t.voiceSlots=runtime->renderer.activeLimit;
 if(const auto* stream=runtime->stream){
  const auto& cache=stream->cache;
  t.sramBytes+=sizeof(StreamState)+(runtime->streamLookup?runtime->directory.header.pages*2:0);
  t.pageReads=cache.reads;t.readBytes=cache.bytesRead;t.readMaxUs=stream->readMaxUs;
  t.crcErrors=cache.crcErrors;t.evictions=cache.evictions;t.queueOverflows=cache.overflows;
  t.pollMaxUs=stream->pollMaxUs;t.verifyMaxUs=stream->verifyMaxUs;t.planMaxUs=stream->planMaxUs;
  t.dmaPages=SamplerReader::dmaPublications();
  t.missedPage=cache.missedPage.load();t.missedEpoch=cache.missedEpoch;t.missedRequested=cache.missedRequested;
  t.missedNeeded=cache.missedNeeded;t.missedDeadlineMs=uint32_t(std::max(0.f,cache.missedDeadline)*1000);
  t.headPages=cache.headSlots;t.cachePages=cache.slotCount;t.payloadPages=runtime->directory.header.pages;
 }
 return t;
}
OutputGain outputGain(){return runtime?OutputGain{runtime->limiter.limiter.peak,runtime->limiter.limiter.minimumGain,runtime->limiter.limiter.limitedBlocks}:OutputGain{};}
Lifetime lifetimeStatus(){return lifetime;}
void clearContent(){
 assert(SynthRender::job.idle());if(!runtime){SamplerReader::close();return;}
 SynthMemory::release(runtime->motionMetadata);runtime->motionMetadata=nullptr;
 clearAccents(*runtime);
 runtime->content=false;runtime->renderer.panic();SamplerReader::close();upkeep();
 SynthMemory::release(runtime->streamLookup);runtime->streamLookup=nullptr;SynthMemory::release(runtime->streamMaps);runtime->streamMaps=nullptr;SynthMemory::release(runtime->stream);runtime->stream=nullptr;SynthMemory::release(runtime->loading);runtime->loading=nullptr;SynthMemory::release(runtime->pcmAllocation?runtime->pcmAllocation:runtime->pcm);runtime->pcmAllocation=nullptr;runtime->pcm=nullptr;upkeep();
 SynthMemory::release(runtime->directoryAllocation);runtime->directoryAllocation=nullptr;runtime->directorySram=0;runtime->offsets=nullptr;
 runtime->directory={};runtime->renderer.reset({});upkeep();runtime->limiter={};runtime->effects.clear();runtime->resonance.clear();runtime->resonanceSolo=false;runtime->reverb->clear();runtime->pcmBytes=runtime->loadMs=runtime->stageMax=runtime->postMixMax=runtime->rackMax=0;
 std::fill_n(runtime->stage,2,0);std::fill_n(runtime->coreMax,2,0);std::fill_n(runtime->output,Sampler::kBlock*2,0);
}
void stop(){assert(SynthRender::job.idle());previous=telemetry();clearContent();if(!runtime)return;void* allocation=runtime->allocation;void* kernels=runtime->kernelAllocation;auto* reverb=runtime->reverb;runtime->~Runtime();reverb->end();SynthMemory::release(reverb);SynthMemory::release(kernels);SynthMemory::release(allocation);runtime=nullptr;++lifetime.stops;}
void pause(bool silence){assert(SynthRender::job.idle());if(!runtime)return;if(!silence)++runtime->readOnlyMaintenance;if(runtime->maintenance++==0){SamplerReader::quiesce();if(runtime->loading)runtime->loading->reading=false;if(runtime->stream)runtime->stream->cache.cancel();}}
void resume(bool silence){if(!runtime||!runtime->maintenance)return;if(!silence&&runtime->readOnlyMaintenance)--runtime->readOnlyMaintenance;--runtime->maintenance;}
bool replaceInstrument(unsigned source,const char* path){
 if(!runtime||!SamplerLibrary::validSource(source)||(source>=2&&(!path||strlen(path)>=sizeof(patchPath))))return false;
 selectedSource=source;usePiano=source==1;if(!usePiano){const char* local=source%SamplerLibrary::kFlashSource?path:"/sampler/active.hbs";snprintf(patchPath,sizeof(patchPath),"%s%s",source>=SamplerLibrary::kFlashSource&&strncmp(local,"/@flash",7)?"/@flash":"",local);}
 return begin();
}
void invalidateInstrument(const char* path,bool flash){
 const bool selectedFlash=!strncmp(patchPath,"/@flash/",8);
 if(!runtime||usePiano||flash!=selectedFlash)return;
 const char* current=patchPath+(flash?7:0);
 const auto n=strlen(path);
 if(!strcmp(path,current)||(n>4&&strlen(current)==n&&!strcmp(path+n-4,".hba")&&!strncmp(path,current,n-4)))clearContent();
}
bool validateAccents(const char* path,uint32_t pianoCrc){
  Input input;Sampler::PianoAccents::Bank bank;
  return input.open(path,false)&&accentDirectory(input,bank,pianoCrc)&&accentData(input,bank,nullptr);
}
bool validate(const char* path){
  if(runtime&&!runtime->maintenance){lastError="stop_first";return false;}Input file;uint8_t headerBytes[Sampler::kHeaderBytes];Sampler::Header header;
  if(!file.open(path)||!file.read(0,headerBytes,sizeof(headerBytes))||!Sampler::decodeHeader(headerBytes,header)||file.size()!=header.total)return false;
  auto* bytes=static_cast<uint8_t*>(SynthMemory::allocateWith(header.metadata,1));auto* entries=SynthMemory::allocateWith(Sampler::Directory::entryBytes(header),1);
  if(!bytes||!entries){SynthMemory::release(bytes);SynthMemory::release(entries);return false;}
  Sampler::Directory directory;directory.bind(header,entries);
  bool valid=file.read(0,bytes,header.metadata)&&directory.decode(bytes,header.metadata);SynthMemory::release(bytes);uint8_t block[4096];uint32_t crc=~0u;
  for(uint32_t at=header.metadata;valid&&at<header.total;){const unsigned n=std::min<unsigned>(sizeof(block),header.total-at);valid=file.read(at,block,n);crc=Sampler::crcStep(crc,block,n);at+=n;}
  valid=valid&&~crc==header.payloadCrc;
  for(unsigned a=0;valid&&a<header.assets;++a){const auto& asset=directory.assets[a];for(unsigned n=0;valid&&n<asset.levels;++n){const auto& level=directory.levels[asset.firstLevel+n];const uint32_t size=level.frames*asset.channels*2;crc=~0u;
    for(uint32_t at=0;valid&&at<size;){const unsigned count=std::min<unsigned>(sizeof(block),size-at);valid=file.read(level.offset+at,block,count);crc=Sampler::crcStep(crc,block,count);at+=count;}valid=valid&&~crc==level.crc;
  }}SynthMemory::release(entries);return valid;
}
bool allocateRuntime(){
  if(runtime)return true;
  // Keep immutable interpolation kernels and hot voices in separate upper-SRAM
  // blocks. Engine/card transitions can leave enough SRAM in separate holes
  // without a single contiguous block large enough for both.
  auto allocate=[](size_t bytes){
#ifndef HEXBOARD_HOST_TEST
    return Sampler::upperSramArena(bytes,SynthMemory::allocate,SynthMemory::resize,SynthMemory::release);
#else
    return SynthMemory::allocate(bytes);
#endif
  };
  // Allocate the larger block first. A smaller kernel allocation can split
  // the only span that fits the voice state after pinned I2S/card buffers.
  auto* state=allocate(runtimeBytes);
  if(!state){lastError="runtime_memory";return false;}
  auto* kernels=allocate(kernelBytes);
  if(!kernels){SynthMemory::release(state);lastError="kernel_memory";return false;}
  // Shared reverb delay lines need only independent blocks of at most 16 KiB.
  auto* room=SynthMemory::allocate(sizeof(SynthReverb::State));
  if(!room){SynthMemory::release(kernels);SynthMemory::release(state);lastError="reverb_memory";return false;}
  const auto aligned=(reinterpret_cast<uintptr_t>(state)+31)&~uintptr_t(31);
  runtime=new(reinterpret_cast<void*>(aligned)) Runtime{};runtime->allocation=state;runtime->kernelAllocation=kernels;++lifetime.arenas;
  runtime->reverb=new(room) SynthReverb::State{};
  if(!runtime->reverb->begin()){stop();lastError="reverb_memory";return false;}
  auto* table=reinterpret_cast<uint8_t*>((reinterpret_cast<uintptr_t>(kernels)+31)&~uintptr_t(31));
  for(auto& bank:runtime->coefficients){bank=reinterpret_cast<int16_t*>(table);table+=coefficientStride;}
  for(auto& bank:runtime->derivative){bank=reinterpret_cast<int16_t*>(table);table+=derivativeStride;}
  return true;
}
namespace {
bool waveRead(void* context,uint32_t at,void* data,unsigned bytes){return static_cast<Input*>(context)->read(at,data,bytes);}
bool mappedRead(void* context,uint32_t at,void* data,unsigned bytes){return SamplerReader::setupRead(unsigned(reinterpret_cast<uintptr_t>(context)),at,data,bytes);}
bool allocateDirectory(const Sampler::Header& header){
 const size_t entries=Sampler::Directory::entryBytes(header);
 const size_t bytes=entries+(header.streaming?0:sizeof(uint32_t)*header.levels);
 auto* memory=SynthMemory::allocate(bytes);
 if(memory)runtime->directorySram=bytes;
 else memory=SynthMemory::allocateWith(bytes,1);
 if(!memory){lastError="directory_memory";return false;}
 runtime->directoryAllocation=memory;
 runtime->directory.bind(header,memory,upkeep);
 if(!header.streaming)runtime->offsets=reinterpret_cast<uint32_t*>(static_cast<uint8_t*>(memory)+entries);
 return true;
}
Sampler::Header pianoHeader(){
 Sampler::Header h;
 h.assets=h.levels=h.zones=Sampler::kPianoCount;
 return h;
}
bool allocateLoading(unsigned jobs){
 auto* bytes=static_cast<uint8_t*>(SynthMemory::allocateWith(sizeof(SamplerLoading::State)+sizeof(SamplerLoading::Job)*jobs,1));
 if(!bytes){lastError="loading_memory";return false;}
 // Default-initialize the state. addJob initializes only the jobs in use.
 runtime->loading=new(bytes) SamplerLoading::State;
 runtime->loading->jobCapacity=jobs;
 runtime->loading->jobs=reinterpret_cast<SamplerLoading::Job*>(bytes+sizeof(SamplerLoading::State));
 upkeep();runtime->loading->began=clockMs();return true;
}
bool allocatePcm(uint32_t bytes){
 if(bytes>uint32_t(5.5*1024*1024)){lastError="resident_budget";return false;}
 runtime->pcmBytes=bytes;runtime->pcm=static_cast<int16_t*>(SynthMemory::allocateWith(bytes,1));if(!runtime->pcm){lastError="psram_memory";return false;}return true;
}
void prepareRenderer(){
 runtime->renderer.reset({&runtime->directory,runtime,fetch});
 updatePianoMix(*runtime);runtime->resonance.currentMix=runtime->pianoGain[Sampler::SympatheticLevel];
 if(runtime->kernelsReady)return;
 const uint32_t began=clockUs();
 runtime->renderer.kernels.load(kSamplerKernels,runtime->coefficients,runtime->derivative,upkeep);
 lifetime.kernelPrepareUs=clockUs()-began;
 runtime->kernelsReady=true;
 ++lifetime.kernelBuilds;
}
void startLoading(uint32_t began){
 auto& s=*runtime->loading;const auto& header=runtime->directory.header;s.began=began;s.status.phase=1;s.status.totalAssets=header.assets;s.status.voiceLimit=std::min<unsigned>(4,header.heldVoices);
 prepareRenderer();
 runtime->content=true;++lifetime.instruments;runtime->renderer.heldLimit=s.status.voiceLimit;runtime->renderer.activeLimit=s.status.voiceLimit+std::min<unsigned>(2,header.tailVoices);lastError="none";previous={};
}
#ifndef HEXBOARD_HOST_TEST
bool searchPiano(const char* path,unsigned depth,unsigned& visited,char* output,unsigned capacity,uint32_t deadlineUs=0){
  if(depth>6||visited>=1024)return false;SamplerSD::File directory=SD.open(path,FILE_READ);if(!directory||!directory.isDirectory())return false;
  for(SamplerSD::File item=directory.openNextFile();item&&visited<1024;item=directory.openNextFile()){
    AudioOutputTest::refill();
    if(deadlineUs&&int32_t(micros()-deadlineUs)>=0)return false;
    ++visited;const char* name=item.name();const char* base=strrchr(name,'/');base=base?base+1:name;
    if(!strcmp(base,"A0vL.wav")){if(strlen(path)>=capacity)return false;strcpy(output,path);return true;}
    if(item.isDirectory()&&base[0]!='.'){
      char next[240];const int length=snprintf(next,sizeof(next),"%s%s%s",path,strcmp(path,"/")?"/":"",base);
      if(length>0&&unsigned(length)<sizeof(next)&&searchPiano(next,depth+1,visited,output,capacity,deadlineUs))return true;
    }
  }
  return false;
}
#endif
}
bool beginPiano(const char* sampleDirectory){
 if(!sampleDirectory&&!bypassPianoCache){
  bool exists=false;
#ifdef HEXBOARD_HOST_TEST
  if(FILE* test=fopen(Sampler::kPianoCachePath,"rb")){exists=true;fclose(test);}
#else
  using namespace HexBoardAudioHardware;exists=SD.begin()&&SD.exists(Sampler::kPianoCachePath);
#endif
  if(exists){if(beginPianoCache(Sampler::kPianoCachePath))return true;bypassPianoCache=true;}
 }
 clearContent();lastError="piano_open";const uint32_t began=clockMs();
 if(sampleDirectory){if(strlen(sampleDirectory)>=sizeof(library)){lastError="piano_path";return false;}strcpy(library,sampleDirectory);}
 else if(!discoverPiano(library,sizeof(library)))return false;
 if(!SamplerReader::mount()){lastError=SamplerReader::error();return false;}
 if(!allocateRuntime()||!allocateDirectory(pianoHeader())||!allocateLoading(Sampler::kPianoCount)){clearContent();return false;}
 auto& d=runtime->directory;auto& s=*runtime->loading;d.header.assets=d.header.levels=d.header.zones=Sampler::kPianoCount;
 d.header.attack=.003f;d.header.decay=.01f;d.header.sustain=1;d.header.release=.6f;d.header.cutoff=18000;d.header.pressure=.15f;strcpy(d.header.name,"KW compact / progressive");
 uint32_t bytes=0;
 for(unsigned i=0;i<Sampler::kPianoCount;++i){
  const auto& recording=Sampler::kPianoSamples[i];char path[280];snprintf(path,sizeof(path),"%s/%s",library,recording.name);unsigned file;Sampler::Wave w;
  if(!SamplerReader::map(path,file)||!Sampler::decodeWave(reinterpret_cast<void*>(uintptr_t(file)),mappedRead,SamplerReader::size(file),w)){lastError="piano_wav_or_map";clearContent();return false;}
  auto& a=d.assets[i];a.frames=recording.loopEnd?recording.loopEnd:w.frames;
  if(w.frames>Sampler::kRate*30||a.frames>w.frames||recording.loopStart>=a.frames){lastError="piano_loop";clearContent();return false;}
  a.root=MusicalSpi::logHzForMidi(recording.root);a.firstLevel=i;a.levels=1;a.channels=1;a.mode=recording.loopEnd?1:0;a.loopStart=recording.loopStart;a.loopEnd=recording.loopEnd;
  d.levels[i].frames=a.frames;runtime->offsets[i]=bytes;bytes+=a.frames*2;
  auto& z=d.zones[i];z.asset=i;z.cutoff=recording.cutoff;z.velocityLow=i<7?1:81;z.velocityHigh=i<7?80:127;const unsigned local=i%7;
  z.low=MusicalSpi::logHzForMidi(local?(Sampler::kPianoSamples[i-1].root+recording.root)*.5:20.5);
  z.high=MusicalSpi::logHzForMidi(local<6?(recording.root+Sampler::kPianoSamples[i+1].root)*.5:108.5)-1;
  auto& j=s.addJob();j.offset=w.offset;j.bytes=w.bytes;j.expected=recording.crc;j.file=file;j.asset=i;j.block=w.block;j.bits=w.bits;j.channels=w.channels;s.status.totalBytes+=w.bytes;
 }
 s.defaultJob=3; // Central soft root first; key demand overrides it at the next sector.
 if(!allocatePcm(bytes)){clearContent();return false;}startLoading(began);return true;
}
bool beginPianoCache(const char* path){
 clearContent();const uint32_t began=clockMs();unsigned file;uint8_t header[512];Sampler::PianoCacheEntry entries[Sampler::kPianoCount];
 if(!SamplerReader::mount()||!SamplerReader::map(path,file)||!SamplerReader::setupRead(file,0,header,512)||!Sampler::decodePianoCache(header,SamplerReader::size(file),entries)){lastError="piano_cache_header";clearContent();return false;}
 if(!allocateRuntime()||!allocateDirectory(pianoHeader())||!allocateLoading(Sampler::kPianoCount)){clearContent();return false;}auto& d=runtime->directory;auto& s=*runtime->loading;
 d.header.assets=d.header.levels=d.header.zones=Sampler::kPianoCount;d.header.attack=.003f;d.header.decay=.01f;d.header.sustain=1;d.header.release=.6f;d.header.cutoff=18000;d.header.pressure=.15f;strcpy(d.header.name,"KW compact / prepared PCM");
 uint32_t bytes=0;
 for(unsigned i=0;i<Sampler::kPianoCount;++i){const auto& recording=Sampler::kPianoSamples[i];const auto& entry=entries[i];auto& a=d.assets[i];a.frames=entry.frames;a.root=MusicalSpi::logHzForMidi(recording.root);a.firstLevel=i;a.levels=1;a.channels=1;a.mode=recording.loopEnd?1:0;a.loopStart=recording.loopStart;a.loopEnd=recording.loopEnd;
  d.levels[i]={entry.offset,entry.frames,entry.crc};runtime->offsets[i]=bytes;bytes+=entry.frames*2;
  auto& z=d.zones[i];z.asset=i;z.cutoff=recording.cutoff;z.velocityLow=i<7?1:81;z.velocityHigh=i<7?80:127;const unsigned local=i%7;z.low=MusicalSpi::logHzForMidi(local?(Sampler::kPianoSamples[i-1].root+recording.root)*.5:20.5);z.high=MusicalSpi::logHzForMidi(local<6?(recording.root+Sampler::kPianoSamples[i+1].root)*.5:108.5)-1;
  auto& j=s.addJob();j.offset=entry.offset;j.bytes=entry.frames*2;j.expected=entry.crc;j.file=file;j.asset=i;s.status.totalBytes+=j.bytes;
 }
 s.defaultJob=3;s.status.prepared=true;
 if(!allocatePcm(bytes)){clearContent();return false;}startLoading(began);return true;
}
bool savePianoCache(void(*stopOutput)(void*),void* context,const char* path){
 if(!path)path=Sampler::kPianoCachePath;
 if(!stopOutput||!runtime||!runtime->loading||runtime->loading->status.phase!=2||!usePiano||runtime->directory.header.assets!=Sampler::kPianoCount||runtime->renderer.active()||strlen(path)>220){lastError="cache_stop_and_finish_loading";return false;}
 assert(SynthRender::job.idle());
 struct Snapshot {int16_t* pcm;uint32_t frames[Sampler::kPianoCount],offsets[Sampler::kPianoCount];~Snapshot(){SynthMemory::release(pcm);}} captured{};
 captured.pcm=runtime->pcm;for(unsigned i=0;i<Sampler::kPianoCount;++i){captured.frames[i]=runtime->directory.assets[i].frames;captured.offsets[i]=runtime->offsets[i];}
 runtime->pcm=nullptr;stopOutput(context); // Stop I2S/free the engine before any filesystem writes or CRC scans.
 struct Workspace {uint8_t header[512],block[1024];Sampler::PianoCacheEntry entries[Sampler::kPianoCount];};
 struct Owner {Workspace* p;~Owner(){SynthMemory::release(p);}} owner{static_cast<Workspace*>(SynthMemory::allocate(sizeof(Workspace)))};
 if(!owner.p){lastError="cache_memory";return false;}auto& w=*owner.p;uint32_t total=512;
 for(unsigned i=0;i<Sampler::kPianoCount;++i){w.entries[i]={captured.frames[i],total,0};total=Sampler::aligned(total+captured.frames[i]*2);}
 char temporary[240],backup[240];snprintf(temporary,sizeof(temporary),"%s.incoming",path);snprintf(backup,sizeof(backup),"%s.previous",path);
#ifdef HEXBOARD_HOST_TEST
 const auto remove=[](const char* p){return std::remove(p)==0;};const auto rename=[](const char* a,const char* b){return std::rename(a,b)==0;};
 const auto exists=[](const char* p){FILE* f=fopen(p,"rb");if(!f)return false;fclose(f);return true;};
 struct Output {FILE* f=nullptr;~Output(){close();}bool open(const char* p){f=fopen(p,"wb");return f;}bool write(const void* p,unsigned n){return fwrite(p,1,n,f)==n;}bool rewind(){return fseek(f,0,SEEK_SET)==0;}void close(){if(f){fclose(f);f=nullptr;}}} output;
#else
 using namespace HexBoardAudioHardware;
 if(!SD.begin()||(!SD.exists("/sampler")&&!SD.mkdir("/sampler"))){lastError="cache_mount";return false;}
 const auto remove=[](const char* p){return SD.remove(p);};const auto rename=[](const char* a,const char* b){return SD.rename(a,b);};const auto exists=[](const char* p){return SD.exists(p);};
 struct Output {SamplerSD::File f;~Output(){if(f)close();}bool open(const char* p){f=SD.open(p,FILE_WRITE);return bool(f);}bool write(const void* p,unsigned n){return f.write(static_cast<const uint8_t*>(p),n)==n;}bool rewind(){return f.seek(0);}void close(){f.flush();f.close();}} output;
#endif
 if((exists(temporary)&&!remove(temporary))||!output.open(temporary)){lastError="cache_open";return false;}
 memset(w.header,0,512);if(!output.write(w.header,512)){lastError="cache_write";return false;}
 for(unsigned i=0;i<Sampler::kPianoCount;++i){const uint32_t bytes=captured.frames[i]*2;const auto* source=reinterpret_cast<const uint8_t*>(captured.pcm)+captured.offsets[i];uint32_t crc=~0u;
  for(uint32_t at=0;at<bytes;){const unsigned n=std::min<uint32_t>(sizeof(w.block),bytes-at);crc=Sampler::crcStep(crc,source+at,n);if(!output.write(source+at,n)){lastError="cache_write";return false;}at+=n;}
  w.entries[i].crc=~crc;const unsigned padding=Sampler::aligned(bytes)-bytes;memset(w.block,0,padding);if(padding&&!output.write(w.block,padding)){lastError="cache_padding";return false;}
 }
 Sampler::encodePianoCache(w.header,w.entries,total);
 if(!output.rewind()||!output.write(w.header,512)){lastError="cache_header_write";return false;}output.close();
 {Input check;if(!check.open(temporary,false)||check.size()!=total||!check.read(0,w.block,512)||memcmp(w.block,w.header,512)){lastError="cache_header_verify";return false;}
  for(const auto& entry:w.entries){uint32_t crc=~0u;for(uint32_t at=0;at<entry.frames*2;){const unsigned n=std::min<uint32_t>(sizeof(w.block),entry.frames*2-at);if(!check.read(entry.offset+at,w.block,n)){lastError="cache_readback";return false;}crc=Sampler::crcStep(crc,w.block,n);at+=n;}if(~crc!=entry.crc){lastError="cache_pcm_verify";return false;}}
 }
 if(exists(backup)&&!remove(backup)){lastError="cache_backup";return false;}
 const bool previous=exists(path);if(previous&&!rename(path,backup)){lastError="cache_backup";return false;}
 if(!rename(temporary,path)){if(previous)rename(backup,path);lastError="cache_publish";return false;}
 bypassPianoCache=false;lastError="none";return true;
}
unsigned allocatePagePool(unsigned pages){
 constexpr unsigned pageBytes=Sampler::kStreamPage,alignment=16;
 unsigned limit=std::min(pages,Sampler::kStreamSlots);
#ifndef HEXBOARD_HOST_TEST
 // Asset uploads and engine switches release this cache before allocating
 // their own PSRAM. The sampler can use the remaining span for PCM.
 const size_t largest=__psram_largest_free_block();
 if(largest<alignment)return 0;
 limit=std::min<size_t>(limit,(largest-(alignment-1))/pageBytes);
#endif
 if(!limit)return 0;
 const auto allocate=[](unsigned count){return SynthMemory::allocateWith(count*pageBytes+alignment-1,1);};
 auto* pool=allocate(limit);
 if(!pool){
  // The allocator may round a request up to a size class. Probe for the
  // largest allocation it will actually grant within the measured span.
  unsigned low=0,high=limit;
  while(high-low>1){
   const unsigned mid=(low+high)/2;
   if(auto* trial=allocate(mid)){SynthMemory::release(trial);low=mid;}
   else high=mid;
  }
  if(!low||!(pool=allocate(low)))return 0;
  limit=low;
 }
 runtime->pcmAllocation=pool;
 runtime->pcm=reinterpret_cast<int16_t*>((reinterpret_cast<uintptr_t>(pool)+alignment-1)&~uintptr_t(alignment-1));
 runtime->pcmBytes=limit*pageBytes;
 return limit;
}

bool begin(const char* path){
 if(!strcmp(path,"/sampler/active.hbs")){if(usePiano)return beginPiano();path=patchPath;}
 clearContent();const bool flash=!strncmp(path,"/@flash",7);const uint32_t began=clockMs();
 // A LittleFS open allocates file/cache state on the ordinary heap. Reserve
 // the large, contiguous upper-SRAM DSP blocks first so a temporary file
 // allocation cannot split that region during a cold sampler restart.
 if(flash&&!allocateRuntime()){clearContent();return false;}
 if(!SamplerReader::mount(flash)){lastError=SamplerReader::error();return false;}
 unsigned file;uint8_t bytes[Sampler::kHeaderBytes]={};Sampler::Header header;
 if(!SamplerReader::map(path,file)||!SamplerReader::setupRead(file,0,bytes,sizeof(bytes))||!Sampler::decodeHeader(bytes,header)||SamplerReader::size(file)!=header.total){lastError=Sampler::newerHeader(bytes)?"needs_newer_firmware":"invalid_header_or_map";clearContent();return false;}
 if(!allocateRuntime()||!allocateLoading(header.streaming?0:header.levels)){clearContent();return false;}
 const unsigned motionBytes=header.hasMotion?header.zones*Sampler::kMotionBytes:0;
 if(header.streaming){
  auto* memory=SynthMemory::allocate(sizeof(StreamState));
  if(!memory){lastError="stream_metadata_memory";clearContent();return false;}
  runtime->stream=new(memory) StreamState{};runtime->stream->file=file;upkeep();
  // Allocate the lasting maps first so freeing the decoded directory bytes
  // leaves one span for the PCM cache. Keep just one lookup table.
  runtime->streamLookup=SynthMemory::allocate(header.pages*2);
  runtime->streamMaps=SynthMemory::allocateWith(header.pages*(runtime->streamLookup?10:12)+motionBytes+header.assets*sizeof(Sampler::StreamCache::Head),1);
  if(!runtime->streamMaps){lastError="stream_map_memory";clearContent();return false;}
 }
 if(!allocateDirectory(header)){clearContent();return false;}
 auto* metadata=static_cast<uint8_t*>(SynthMemory::allocateWith(header.metadata,1));if(!metadata){lastError="metadata_memory";clearContent();return false;}
 const bool read=SamplerReader::setupRead(file,0,metadata,header.metadata);upkeep();
 const bool valid=read&&runtime->directory.decode(metadata,header.metadata,upkeep);upkeep();
 if(!valid){SynthMemory::release(metadata);lastError=runtime->directory.newer?"needs_newer_firmware":"invalid_directory";clearContent();return false;}
 if(header.streaming){
  auto& stream=*runtime->stream;
  auto* marks=static_cast<uint32_t*>(runtime->streamMaps);
  auto* checksums=reinterpret_cast<uint8_t*>(marks+header.pages);
  auto* indices=reinterpret_cast<uint16_t*>(checksums+header.pages*4);
  auto* lookup=runtime->streamLookup?static_cast<uint16_t*>(runtime->streamLookup):indices+header.pages;
  auto* motion=reinterpret_cast<uint8_t*>((runtime->streamLookup?indices:lookup)+header.pages);
  auto* heads=reinterpret_cast<Sampler::StreamCache::Head*>(motion+motionBytes);
  const unsigned base=Sampler::kHeaderBytes+header.assets*Sampler::kAssetBytes+header.levels*Sampler::kLevelBytes+header.zones*Sampler::kZoneBytes;
  // Large archives can have a 256 KiB CRC table in PSRAM. Keep I2S fed during
  // the copy and the cache's page-map initialization below.
  for(unsigned at=0;at<header.pages*4;){
   const unsigned count=std::min<unsigned>(2048,header.pages*4-at);
   memcpy(checksums+at,metadata+base+at,count);at+=count;upkeep();
  }
  if(motionBytes){
   for(unsigned at=0;at<motionBytes;at+=1024){
    memcpy(motion+at,runtime->directory.motionBytes+at,std::min(1024u,motionBytes-at));upkeep();
   }
   runtime->directory.motionBytes=motion;
  }
  SynthMemory::release(metadata);upkeep();loadAccents(*runtime,path);
  const auto configure=[&](){
    const unsigned slots=allocatePagePool(header.pages);
    if(!slots){lastError="stream_pcm_memory";return false;}
    if(stream.cache.configure(runtime->directory,checksums,reinterpret_cast<uint8_t*>(runtime->pcm),lookup,marks,indices,heads,slots,lifetime.instruments+1,upkeep))return true;
    lastError="stream_head_budget";return false;
  };
  if(!configure()){
    if(!runtime->accentStorage){clearContent();return false;}
    // Always keep the musical cache's minimum refill reserve. Retry the same
    // bank without optional one-shots if their allocation was the difference.
    clearAccents(*runtime);
    SynthMemory::release(runtime->pcmAllocation);runtime->pcmAllocation=nullptr;runtime->pcm=nullptr;
    stream.cache.~StreamCache();new(&stream.cache) Sampler::StreamCache{};upkeep();
    if(!configure()){clearContent();return false;}
    lastError="none";
  }
  upkeep();auto& s=*runtime->loading;s.status.streaming=true;s.status.totalBytes=stream.cache.headSlots*Sampler::kStreamPage;s.defaultJob=0;startLoading(began);return true;
 }
 if(header.hasMotion)runtime->motionMetadata=metadata;else SynthMemory::release(metadata);
 loadAccents(*runtime,path);
 auto& s=*runtime->loading;const auto& d=runtime->directory;uint64_t pcm=0;
 for(unsigned a=0;a<header.assets;++a){const auto& asset=d.assets[a];for(unsigned n=0;n<asset.levels;++n){const unsigned level=asset.firstLevel+n;const auto& l=d.levels[level];const uint32_t count=l.frames*asset.channels*2;
   runtime->offsets[level]=uint32_t(pcm);pcm+=count;if(pcm>uint32_t(5.5*1024*1024)){lastError="resident_budget";clearContent();return false;}
   auto& j=s.addJob();j.offset=l.offset;j.bytes=count;j.expected=l.crc;j.file=file;j.asset=a;s.status.totalBytes+=count;
   if(!(s.count%32))upkeep();
  }}
 if(!allocatePcm(uint32_t(pcm))){
  if(!runtime->accentStorage){clearContent();return false;}
  clearAccents(*runtime);
  if(!allocatePcm(uint32_t(pcm))){clearContent();return false;}
 }startLoading(began);
 // Flash files are fully read and closed before any note can play. SD retains
 // its asynchronous progressive audition and paged streaming path.
 if(flash){while(runtime&&runtime->loading->status.phase==1){service();upkeep();}return runtime&&runtime->loading->status.phase==2;}
 return true;
}
void service(){
 if(!runtime||!runtime->content||runtime->maintenance||!runtime->loading)return;assert(SynthRender::job.idle());auto& s=*runtime->loading;
 if(!runtime->stream&&s.status.phase==2){if(s.pendingCount())s.admit(runtime->renderer,clockMs());return;}
 if(s.status.phase!=1&&!(runtime->stream&&s.status.phase==2))return;const uint32_t started=clockUs();
 struct Measure {Loading& s;uint32_t began;~Measure(){s.serviceMaxUs=std::max(s.serviceMaxUs,clockUs()-began);}} measure{s.status,started};
 s.admit(runtime->renderer,clockMs());
 const auto failLoad=[&](const char* text){lastError=text;if(s.status.prepared)bypassPianoCache=true;s.status.phase=3;s.status.voiceLimit=4;s.clear();s.reading=false;SamplerReader::close();};
 if(runtime->stream){
  auto& stream=*runtime->stream;auto& cache=stream.cache;
  const auto queueRead=[&](){
   if(cache.begin(stream.readingPage,stream.ticket)){stream.readStart=clockUs();if(!SamplerReader::startPage(stream.file,runtime->directory.header.metadata+stream.readingPage*Sampler::kStreamPage)){cache.cancel();cache.failed=true;failLoad(SamplerReader::error());return false;}}
   return true;
  };
  if(cache.reading){const uint32_t polled=clockUs();const int result=SamplerReader::poll();stream.pollMaxUs=std::max(stream.pollMaxUs,clockUs()-polled);if(result<0){cache.cancel();cache.failed=true;failLoad(SamplerReader::error());return;}if(!result)return;
   stream.readMaxUs=std::max(stream.readMaxUs,clockUs()-stream.readStart);
   const uint32_t verified=clockUs();if(!cache.complete(stream.ticket,SamplerReader::data(),SamplerReader::copyPage)){failLoad("stream_page_crc");return;}
   stream.verifyMaxUs=std::max(stream.verifyMaxUs,clockUs()-verified);s.status.loadedBytes=cache.loadedHeads();s.status.readyAssets=cache.readyAssets();
   if(cache.lastReadyAsset<Sampler::kAssets)s.ready[cache.lastReadyAsset]=true;
   if(s.status.readyAssets&&!s.status.firstPlayableMs)s.status.firstPlayableMs=clockMs()-s.began;
   if(s.status.readyAssets==s.status.totalAssets&&s.status.phase==1){s.status.phase=2;s.status.voiceLimit=runtime->directory.header.heldVoices;runtime->renderer.heldLimit=s.status.voiceLimit;runtime->renderer.activeLimit=s.status.voiceLimit+runtime->directory.header.tailVoices;runtime->loadMs=clockMs()-s.began;}
   s.admit(runtime->renderer,clockMs());
   // Launch the next immutable-page read before rendering. SD DMA can then
   // overlap both workers and the room effect, instead of idling for a block.
   // Replan after refill when a press or release invalidated the old order.
   // The in-flight page completes; a stale background page cannot go next.
   if(stream.planned==runtime->control&&!queueRead())return;
#ifndef HEXBOARD_HOST_TEST
   AudioOutputTest::refill();
#endif
  }
  if(stream.planned!=runtime->control){stream.planned=runtime->control;
  uint16_t urgent[Sampler::kVoices];unsigned count=0;
  for(const auto& p:s.pending)if(p.zone>=0)urgent[count++]=runtime->directory.zones[p.zone].asset;
  const uint32_t planned=clockUs();cache.plan(runtime->renderer,urgent,count,s.defaultJob);stream.planMaxUs=std::max(stream.planMaxUs,clockUs()-planned);}
  queueRead();
  return;
 }
 if(s.reading){
  const int result=SamplerReader::poll();if(result<0){failLoad(SamplerReader::error());return;}if(!result)return;
  auto& j=s.jobs[s.current];const unsigned skip=(j.offset+j.loaded)&511,n=std::min<unsigned>(512-skip,j.bytes-j.loaded);const auto* input=SamplerReader::data()+skip;
  j.crc=Sampler::crcStep(j.crc,input,n);
  if(j.block){const Sampler::Wave wave{0,0,0,j.channels,j.bits,j.block};const auto& a=runtime->directory.assets[j.asset];auto* out=reinterpret_cast<int16_t*>(reinterpret_cast<uint8_t*>(runtime->pcm)+runtime->offsets[a.firstLevel]);
   for(unsigned b=0;b<n;++b){j.carry[j.carryCount++]=input[b];if(j.carryCount==j.block){if(j.frames<a.frames)out[j.frames]=Sampler::monoFrame(j.carry,wave);++j.frames;j.carryCount=0;}}
  }else{
   const auto& a=runtime->directory.assets[j.asset];unsigned level=a.firstLevel;uint32_t at=j.offset;
   while(level<a.firstLevel+a.levels&&runtime->directory.levels[level].offset!=at)++level;
   if(level>=a.firstLevel+a.levels){failLoad("level_mapping");return;}
   memcpy(reinterpret_cast<uint8_t*>(runtime->pcm)+runtime->offsets[level]+j.loaded,input,n);
  }
  j.loaded+=n;s.status.loadedBytes+=n;s.reading=false;
  if(j.loaded==j.bytes){
   if(~j.crc!=j.expected||j.carryCount){failLoad("loaded_pcm_crc");return;}j.done=true;bool complete=true;
   for(unsigned q=0;q<s.count;++q)if(s.jobs[q].asset==j.asset&&!s.jobs[q].done){complete=false;break;}
   if(complete&&!s.ready[j.asset]){s.ready[j.asset]=true;++s.status.readyAssets;if(s.status.readyAssets==1)s.status.firstPlayableMs=clockMs()-s.began;}
  }
 }
 if(s.status.readyAssets==s.status.totalAssets){const int finished=SamplerReader::finish();if(finished<0){failLoad(SamplerReader::error());return;}if(!finished)return;
  s.status.phase=2;s.status.voiceLimit=runtime->directory.header.heldVoices;runtime->renderer.heldLimit=s.status.voiceLimit;runtime->renderer.activeLimit=s.status.voiceLimit+runtime->directory.header.tailVoices;runtime->loadMs=clockMs()-s.began;SamplerReader::close();s.admit(runtime->renderer,clockMs());}
 else {s.admit(runtime->renderer,clockMs());s.current=s.choose(runtime->directory);if(s.current>=s.count){failLoad("load_progress");return;}auto& j=s.jobs[s.current];
  if(!SamplerReader::start(j.file,(j.offset+j.loaded)&~511u)){failLoad(SamplerReader::error());return;}s.reading=true;}
}
bool discoverPiano(char* directory,unsigned capacity){
  if((runtime&&runtime->content)||!directory||!capacity)return false;
#ifdef HEXBOARD_HOST_TEST
  return false;
#else
  using namespace HexBoardAudioHardware;
  if(!SD.begin()){lastError="piano_mount";return false;}
  unsigned visited=0;
  if(searchPiano("/sampler",0,visited,directory,capacity))return true;
  visited=0;if(searchPiano("/",0,visited,directory,capacity))return true;
  lastError="piano_originals_not_found";return false;
#endif
}
bool checkPianoSource(uint32_t deadlineUs){
#ifdef HEXBOARD_HOST_TEST
 (void)deadlineUs;return false;
#else
 if(!bypassPianoCache){
  Input cache;uint8_t header[512];Sampler::PianoCacheEntry entries[Sampler::kPianoCount];
  if(cache.open(Sampler::kPianoCachePath,false)&&cache.read(0,header,sizeof(header))&&
     Sampler::decodePianoCache(header,cache.size(),entries))return true;
 }
 char directory[sizeof(library)];unsigned visited=0;
 if(!searchPiano("/sampler",0,visited,directory,sizeof(directory),deadlineUs)){
  visited=0;
  if(!searchPiano("/",0,visited,directory,sizeof(directory),deadlineUs))return false;
 }
 for(const auto& recording:Sampler::kPianoSamples){
  AudioOutputTest::refill();
  if(int32_t(micros()-deadlineUs)>=0)return false;
  char path[280];snprintf(path,sizeof(path),"%s/%s",directory,recording.name);
  Input input;Sampler::Wave wave;
  if(!input.open(path,false)||!Sampler::decodeWave(&input,[](void* context,uint32_t at,void* bytes,unsigned count){
    return static_cast<Input*>(context)->read(at,bytes,count);
  },input.size(),wave))return false;
  const auto frames=recording.loopEnd?recording.loopEnd:wave.frames;
  if(wave.frames>Sampler::kRate*30||frames>wave.frames||recording.loopStart>=frames)return false;
 }
 return true;
#endif
}
bool preparePiano(const char* sampleDirectory){
  stop();lastError="piano_open";const uint32_t began=clockMs();
  if(sampleDirectory){if(strlen(sampleDirectory)>=sizeof(library)){lastError="piano_path";return false;}strcpy(library,sampleDirectory);}
  else if(!discoverPiano(library,sizeof(library)))return false;
  if(!allocateRuntime()||!allocateDirectory(pianoHeader())){stop();return false;}
  auto& d=runtime->directory;d.header.assets=d.header.levels=d.header.zones=Sampler::kPianoCount;
  d.header.attack=.003f;d.header.decay=.01f;d.header.sustain=1;d.header.release=.6f;d.header.cutoff=18000;d.header.pressure=.15f;
  strcpy(d.header.name,"KW compact / 7 roots x 2 layers");
  Sampler::Wave waves[Sampler::kPianoCount];uint32_t bytes=0;
  for(unsigned i=0;i<Sampler::kPianoCount;++i){const auto& recording=Sampler::kPianoSamples[i];char path[280];
    const int length=snprintf(path,sizeof(path),"%s/%s",library,recording.name);Input file;
    if(length<=0||unsigned(length)>=sizeof(path)||!file.open(path,false)||!Sampler::decodeWave(&file,waveRead,file.size(),waves[i])){lastError="piano_wav";stop();return false;}
    const auto& w=waves[i];if(w.frames>Sampler::kRate*30){lastError="piano_length";stop();return false;}auto& a=d.assets[i];a.frames=recording.loopEnd?recording.loopEnd:w.frames;
    if(a.frames>w.frames||recording.loopStart>=a.frames){lastError="piano_loop";stop();return false;}
    a.root=MusicalSpi::logHzForMidi(recording.root);a.firstLevel=i;a.levels=1;a.channels=1;a.mode=recording.loopEnd?1:0;a.loopStart=recording.loopStart;a.loopEnd=recording.loopEnd;
    d.levels[i].frames=a.frames;runtime->offsets[i]=bytes;bytes+=a.frames*2;
    auto& z=d.zones[i];z.asset=i;z.cutoff=recording.cutoff;z.velocityLow=i<7?1:81;z.velocityHigh=i<7?80:127;
    const unsigned local=i%7;const double low=local?(Sampler::kPianoSamples[i-1].root+recording.root)*.5:20.5;
    const double high=local<6?(recording.root+Sampler::kPianoSamples[i+1].root)*.5:108.5;
    z.low=MusicalSpi::logHzForMidi(low);z.high=MusicalSpi::logHzForMidi(high)-1;
  }
  if(bytes>uint32_t(5.5*1024*1024)){lastError="resident_budget";stop();return false;}
  runtime->pcmBytes=bytes;runtime->pcm=static_cast<int16_t*>(SynthMemory::allocateWith(bytes,1));
  if(!runtime->pcm){lastError="psram_memory";stop();return false;}
  for(unsigned i=0;i<Sampler::kPianoCount;++i){const auto& recording=Sampler::kPianoSamples[i];const auto& w=waves[i];char path[280];snprintf(path,sizeof(path),"%s/%s",library,recording.name);Input file;
    if(!file.open(path,false)){lastError="piano_reopen";stop();return false;}
    uint8_t block[3072];uint32_t crc=~0u;auto* destination=reinterpret_cast<int16_t*>(reinterpret_cast<uint8_t*>(runtime->pcm)+runtime->offsets[i]);
    for(uint32_t frame=0;frame<w.frames;){const unsigned frames=std::min<unsigned>(sizeof(block)/w.block,w.frames-frame),count=frames*w.block;
      if(!file.read(w.offset+frame*w.block,block,count)){lastError="piano_read";stop();return false;}
      crc=Sampler::crcStep(crc,block,count);
      for(unsigned n=0;n<frames&&frame+n<d.assets[i].frames;++n)destination[frame+n]=Sampler::monoFrame(block+n*w.block,w);
      frame+=frames;
    }
    if(~crc!=recording.crc){lastError="piano_source_crc";stop();return false;}
  }
  prepareRenderer();runtime->content=true;++lifetime.instruments;runtime->loadMs=clockMs()-began;previous={};lastError="none";return true;
}
bool prepare(const char* path){
  if(usePiano&&strcmp(path,"/sampler/active.hbs")==0)return preparePiano();
  stop();lastError="open_failed";const uint32_t began=clockMs();Input file;if(!file.open(path))return false;
  uint8_t headerBytes[Sampler::kHeaderBytes]={};Sampler::Header header;
  if(!file.read(0,headerBytes,sizeof(headerBytes))||!Sampler::decodeHeader(headerBytes,header)||file.size()!=header.total){lastError=Sampler::newerHeader(headerBytes)?"needs_newer_firmware":"invalid_header";return false;}
  if(header.streaming){lastError="use_streaming_begin";return false;}
  if(!allocateRuntime()||!allocateDirectory(header)){stop();return false;}
  auto* metadata=static_cast<uint8_t*>(SynthMemory::allocateWith(header.metadata,1));
  if(!metadata){lastError="metadata_memory";stop();return false;}
  const bool valid=file.read(0,metadata,header.metadata)&&runtime->directory.decode(metadata,header.metadata);if(valid&&header.hasMotion)runtime->motionMetadata=metadata;else SynthMemory::release(metadata);
  if(!valid){const bool newer=runtime->directory.newer;stop();lastError=newer?"needs_newer_firmware":"invalid_directory";return false;}
  uint64_t bytes=0;
  for(unsigned a=0;a<header.assets;++a){const auto& asset=runtime->directory.assets[a];for(unsigned n=0;n<asset.levels;++n){const unsigned l=asset.firstLevel+n;runtime->offsets[l]=uint32_t(bytes);bytes+=uint64_t(runtime->directory.levels[l].frames)*asset.channels*2;}}
  // Resident vertical slice. Reserve 1.5 MiB read-ahead + metadata/maintenance
  // space for the later streaming reader rather than consume the whole PSRAM.
  if(bytes>uint32_t(5.5*1024*1024)){lastError="resident_budget";stop();return false;}
  runtime->pcmBytes=uint32_t(bytes);runtime->pcm=static_cast<int16_t*>(SynthMemory::allocateWith(uint32_t(bytes),1));
  if(!runtime->pcm){lastError="psram_memory";stop();return false;}
  uint8_t block[4096];uint32_t payloadCrc=~0u;
  // Check the complete payload, including padding, before publishing any PCM.
  for(uint32_t at=header.metadata;at<header.total;){const unsigned n=std::min<unsigned>(sizeof(block),header.total-at);if(!file.read(at,block,n)){lastError="read_failed";stop();return false;}payloadCrc=Sampler::crcStep(payloadCrc,block,n);at+=n;}
  if(~payloadCrc!=header.payloadCrc){lastError="payload_crc";stop();return false;}
  for(unsigned a=0;a<header.assets;++a){const auto& asset=runtime->directory.assets[a];for(unsigned n=0;n<asset.levels;++n){const unsigned l=asset.firstLevel+n;const auto& level=runtime->directory.levels[l];const uint32_t size=level.frames*asset.channels*2;uint32_t crc=~0u;
    for(uint32_t at=0;at<size;){const unsigned count=std::min<unsigned>(sizeof(block),size-at);if(!file.read(level.offset+at,block,count)){lastError="pcm_read";stop();return false;}crc=Sampler::crcStep(crc,block,count);memcpy(reinterpret_cast<uint8_t*>(runtime->pcm)+runtime->offsets[l]+at,block,count);at+=count;}
    if(~crc!=level.crc){lastError="level_crc";stop();return false;}
  }}
  loadAccents(*runtime,path);
  prepareRenderer();runtime->content=true;++lifetime.instruments;runtime->loadMs=clockMs()-began;previous={};lastError="none";return true;
}
void panic(){if(runtime){runtime->renderer.panic();runtime->resonance.silence();runtime->accents.silence();runtime->reverb->clear();runtime->effects.clear();runtime->limiter.clear();if(runtime->loading)runtime->loading->clear();}}
void event(const MusicalSpi::Event& e){
  if(e.kind>=MusicalSpi::TuningBegin&&e.kind<=MusicalSpi::TuningCommit){
    if(!AudioTuning::receive(e)){if(runtime)++runtime->renderer.stats.rejected;}
    return;
  }
  if(runtime&&(!runtime->content||runtime->maintenance>runtime->readOnlyMaintenance))return;
  if(!runtime)return;if(e.kind==MusicalSpi::On||e.kind==MusicalSpi::Off||e.kind==MusicalSpi::Panic)++runtime->control;auto& r=runtime->renderer;
  const unsigned damperKey=e.reserved&MusicalSpi::kPianoKeyTracking?MusicalSpi::samplerKey(e):65535;
  if(damperKey<133)r.keyDamper(damperKey,e.pressure,e.timestamp_us);
  const uint16_t attackPressure=damperKey<133?0:e.pressure;
  if(runtime->loading){auto& s=*runtime->loading;
    if(e.kind==MusicalSpi::On){
      if(!e.id||!e.generation||!e.velocity||e.velocity>127||r.find(e.id,e.generation)>=0){++r.stats.rejected;return;}
      for(const auto& p:s.pending)if(p.zone>=0&&p.event.id==e.id&&p.event.generation==e.generation){++r.stats.rejected;return;}
      for(auto& p:s.pending)if(p.zone>=0&&p.event.id==e.id){p.zone=-1;++s.status.canceled;--s.status.pending;}
      const int zone=r.chooseZone(e.value,e.velocity,MusicalSpi::samplerKey(e));
      if(zone<0){++r.stats.rejected;return;}
      if(s.status.phase==3){++r.stats.rejected;return;}
      if(s.ready[r.source.directory->zones[zone].asset]&&r.held()<r.heldLimit){r.arrive();if(r.on(e.id,e.generation,e.value,e.velocity,attackPressure,65535,zone,damperKey))s.started(clockMs());}
      else if(s.status.phase==1){auto captured=e;captured.pressure=attackPressure;if(!s.capture(captured,zone,clockMs()))++r.stats.rejected;}
      else ++r.stats.rejected;
      return;
    }
    if(e.kind==MusicalSpi::Off)s.cancel(e.id,e.generation);
    if(e.kind==MusicalSpi::Retune||e.kind==MusicalSpi::Pressure)for(auto& p:s.pending)if(p.zone>=0&&p.event.id==e.id&&p.event.generation==e.generation){if(e.kind==MusicalSpi::Retune){p.event.value=e.value;p.retuned=true;}else p.event.pressure=e.pressure;}
  }
  switch(e.kind){
    case MusicalSpi::On:r.arrive();r.on(e.id,e.generation,e.value,e.velocity,attackPressure,MusicalSpi::samplerKey(e),-1,damperKey);break;
    case MusicalSpi::Off:{
      if(runtime->accents.data){const int i=r.find(e.id,e.generation);if(i>=0&&r.voices[i].held){const auto& v=r.voices[i];runtime->accents.request(Sampler::PianoAccents::KeyReturn,v.noteMidi,runtime->pianoGain[Sampler::KeyReturnLevel]*Sampler::keyReturnImpact(e.velocity,r.pedalPosition));}}
      r.off(e.id,e.generation,e.velocity);break;
    }
    case MusicalSpi::Pressure:r.pressure(e.id,e.generation,e.pressure,e.reserved==MusicalSpi::kLandingPressure);break;
    case MusicalSpi::KeyDamper:r.keyDamper(e.id-1,e.pressure,e.timestamp_us);break;
    case MusicalSpi::Retune:r.retune(e.id,e.generation,e.value,e.pressure);break;
    case MusicalSpi::PerformanceInput:r.pedal(e.id!=0,e.timestamp_us);runtime->accents.pedal(r.pedalPosition,runtime->pianoGain[Sampler::PedalLevel]);break;
    case MusicalSpi::Bend:r.bend=e.value/65536.f;break;
    case MusicalSpi::Parameter:{
      auto& d=runtime->directory;auto& p=d.header;const unsigned value=unsigned(e.value);
      if(e.id>=Sampler::kFirstPianoMixParameter&&e.id<=Sampler::kLastPianoMixParameter&&value<=Sampler::pianoMixMaximum(e.id-Sampler::kFirstPianoMixParameter)){
        const unsigned index=e.id-Sampler::kFirstPianoMixParameter;
        p.pianoMix[index]=uint8_t(value);runtime->pianoGain[index]=Sampler::pianoMixGain(value);break;
      }
      switch(e.id){
        case 0:if(value<=10000){p.attack=value/1000.f;for(unsigned i=0;i<d.header.zones;++i)d.zones[i].attack=p.attack;}break;
        case 1:if(value<=20000){p.decay=value/1000.f;for(unsigned i=0;i<d.header.zones;++i)d.zones[i].decay=p.decay;}break;
        case 2:p.sustain=value/65535.f;for(unsigned i=0;i<d.header.zones;++i)d.zones[i].sustain=p.sustain;break;
        case 3:if(value<=20000){p.release=value/1000.f;for(unsigned i=0;i<d.header.zones;++i)d.zones[i].release=p.release;}break;
        case 4:if(value>=40&&value<=20000)p.cutoff=value;break;
        case 5:p.resonance=.5f+value/65535.f*3.5f;break;
        case 6:p.pressure=value/65535.f;break;
        case 7:if(value>=5&&value<=20000)p.fastRelease=value/1000.f;break;
        case 8:p.releaseResponse=value/65535.f;break;
        case 9:p.releaseCurve=.25f+value/65535.f*3.75f;break;
        case 10:if(value>=5&&value<=20000)p.pedalRelease=value/1000.f;break;
        case 12:p.space=value/65535.f;break;
        case 13:if(value>=200&&value<=8000)p.roomDecay=value/1000.f;break;
        case 14:p.roomTone=value/65535.f;break;
        case 15:p.roomWidth=value/65535.f;break;
        case 11:p.pressureGain=value/65535.f;for(auto& voice:r.voices)if(voice.id)r.updateGain(voice);break;
        case Sampler::kEnsembleParameter:if(!p.ensemble&&value&&!runtime->effects.ensembleMix)runtime->effects.clearEnsemble();p.ensemble=value/65535.f;break;
        case Sampler::kDriveParameter:p.drive=value/65535.f;break;
        case Sampler::kGlideParameter:if(Sampler::Glide{uint16_t(value)}.valid())p.glide.word=uint16_t(value);break;
        case Sampler::kGlideOffParameter:p.glide.off=value!=0;break;
        case Sampler::kResonanceSoloParameter:if(value<=1)runtime->resonanceSolo=value;break;
        case Sampler::kVelocityCutoffParameter:if(value<=2*Sampler::kVelocityCutoffCents)p.velocityCutoff=int(value)-Sampler::kVelocityCutoffCents;break;
        case 16:case 17:case 18:{const float bend=std::clamp((int(value)-32768)/32767.f,-1.f,1.f);(e.id==16?p.attackShape:e.id==17?p.decayShape:p.releaseShape)=bend;break;}
      }break;
    }
    case MusicalSpi::Panic:panic();break;
    default:break;
  }
}
void worker(){SynthRender::job.worker();}
void renderWorker(){const uint32_t staged=clockUs();runtime->renderer.prepareBlock(1);runtime->stage[1]=clockUs()-staged;const uint32_t began=clockUs();runtime->renderer.render<1>();runtime->coreMax[1]=std::max(runtime->coreMax[1],clockUs()-began);}
void prepareResonance(Runtime& r){
  if(!r.directory.header.pianoDamper)return;
  const bool opened=(r.renderer.pedalPosition!=0||r.resonanceSolo)&&r.pianoGain[Sampler::SympatheticLevel]>0;
  const bool gridReady=!AudioTuning::transfer.active;
  if(opened)for(unsigned i=0;i<Sampler::kVoices;++i){
    const auto& v=r.renderer.voices[i];auto& previous=r.resonancePitches[i];
    const float pitch=float(v.pitch);
    if(v.id&&(!r.resonance.opened||v.age!=previous.age||pitch!=previous.pitch||v.exactPitch!=previous.exact||(gridReady&&previous.deferred))){
      r.resonance.strike(AudioTuning::grid,pitch,v.age,v.exactPitch,gridReady);
      previous={v.age,pitch,v.exactPitch,!gridReady};
    }
  }
  r.resonance.opened=opened;
}
void prepareAccents(Runtime& r){
  if(!r.accents.data)return;
  for(auto& v:r.renderer.voices){
    if(!v.id||v.releaseAccentPlayed||v.damperForce<.16f||!v.damperRate)continue;
    v.releaseAccentPlayed=true;
    const float pitch=69+12*(float(v.pitch)-float(MusicalSpi::kLog2A4Hz))+r.renderer.bend;
    r.accents.request(Sampler::PianoAccents::StringRelease,pitch,std::min(.8f*v.recentLevel,1.f)*r.pianoGain[Sampler::StringReleaseLevel]);
  }
}
// Joined output stage: core sum, room and the shared lookahead limiter. Kept
// in SRAM (the Sampler image): from flash it competed with SD page service for the XIP cache and
// first-load streaming could starve after another engine ran.
#if defined(ARDUINO_ARCH_RP2040)
__attribute__((noinline,optimize("O3"),flatten,section(".hb_sampler_code.output")))
#endif
void mixOutput(Runtime& r,SamplerEngine::Rack rack,float inputGain,float rackGain,bool rackRoom){
  auto* mixed=r.renderer.output[0];for(unsigned n=0;n<Sampler::kBlock*2;++n)mixed[n]+=r.renderer.output[1][n];
  const auto& h=r.directory.header;
  const bool solo=h.pianoDamper&&r.resonanceSolo;
  if(h.pianoDamper)r.resonance.process(mixed,solo?65535:r.renderer.pedalPosition,r.pianoGain[Sampler::SympatheticLevel],solo);
  // Accents keep their timing during a resonance solo, but are not heard.
  if(solo){float discarded[Sampler::kBlock*2]={};r.accents.process(discarded);}else r.accents.process(mixed);
  r.effects.widen(mixed,Sampler::kBlock,Sampler::kRate,h.ensemble);
  if(!rackRoom)r.reverb->process(mixed,Sampler::kBlock,h.space,h.roomDecay,h.roomTone,h.roomWidth);
  r.effects.saturate(mixed,Sampler::kBlock,h.drive);
  // The shared rack follows the sound's own effects on the joined bus: planar for the rack, and back.
  if(rack){
    float left[Sampler::kBlock],right[Sampler::kBlock];
    for(unsigned n=0;n<Sampler::kBlock;++n){left[n]=mixed[2*n]*inputGain;right[n]=mixed[2*n+1]*inputGain;}
    const uint32_t began=clockUs();
    rack(left,right,Sampler::kBlock);
    r.rackMax=std::max(r.rackMax,clockUs()-began);
    const float level=rackGain;
    for(unsigned n=0;n<Sampler::kBlock;++n){mixed[2*n]=left[n]*level;mixed[2*n+1]=right[n]*level;}
  }
  r.limiter.process(Sampler::kBlock,[&](unsigned n,unsigned c){return mixed[n*2+c];},[&](unsigned n,unsigned c,float value){r.output[n*2+c]=SynthLimiter::wide(value);});
}
SynthReverb::State* room(){return runtime?runtime->reverb:nullptr;}
const int32_t* render(Rack rack,float inputGain,float rackGain,bool rackRoom){
  if(!runtime)return nullptr;if(!runtime->content||runtime->maintenance>runtime->readOnlyMaintenance){std::fill_n(runtime->output,Sampler::kBlock*2,0);return runtime->output;}
  // 23.2 ms planner cadence against >=500 ms of read-ahead. New note/release
  // ownership changes still force a plan at the next available page boundary.
  if((++runtime->renderBlocks&7)==0)++runtime->control;
  runtime->renderer.serviceSteals();
  prepareResonance(*runtime);SynthRender::job.start(renderWorker);
  const uint32_t staged=clockUs();runtime->renderer.prepareBlock(0);runtime->stage[0]=clockUs()-staged;const uint32_t began=clockUs();runtime->renderer.render<0>();runtime->coreMax[0]=std::max(runtime->coreMax[0],clockUs()-began);
  SynthRender::job.join();runtime->stageMax=std::max(runtime->stageMax,std::max(runtime->stage[0],runtime->stage[1]));runtime->renderer.finishBlock();
  const uint32_t post=clockUs();prepareAccents(*runtime);mixOutput(*runtime,rack,inputGain,rackGain,rackRoom);runtime->postMixMax=std::max(runtime->postMixMax,clockUs()-post);
  return runtime->output;
}
}
