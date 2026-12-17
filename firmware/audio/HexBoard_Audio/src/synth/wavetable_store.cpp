#include "wavetable_store.h"
#include "basic_shapes.h"
#include <cstring>
#if defined(ARDUINO_ARCH_RP2040)
#include "../storage/audio_assets.h"
#include <cstdio>
#endif
#include "synth_memory.h"
namespace {
static_assert(sizeof(kBasicShapes)==WavetableAsset::kBytes,"Invalid Basic Shapes bank size");
enum class Medium { Flash, Card, Littlefs, Psram };
unsigned destination=0,resolvedMedium=0;uint32_t resolvedCrc=0;
Medium medium=Medium::Flash;
uint8_t* cached=nullptr;
uint8_t* staging=nullptr;
uint32_t received=0,expected=0,selection=0,cachedCrc=0;
uint8_t* recallPayload=nullptr;
uint32_t recallCrc=0;
bool recallReady=false;

bool readMemory(const uint8_t* bytes,uint32_t crc,uint8_t* payload,void (*refill)()) {
  return WavetableAsset::readBank([&](uint8_t* out,size_t count) {
    memcpy(out,bytes,count);bytes+=count;return true;
  },crc,payload,refill);
}
#if defined(ARDUINO_ARCH_RP2040)
constexpr const char* kDirectory="/wavetables";
constexpr const char* kIncoming="/wavetables/.incoming.hwt";
void pathFor(uint32_t crc,char (&path)[32]) { snprintf(path,sizeof(path),"/wavetables/%08lx.hwt",static_cast<unsigned long>(crc)); }
bool readFile(const char* path,uint32_t crc,uint8_t* payload,void (*refill)(),unsigned medium=0) {
  auto file=AudioAssets::disk(AudioAssets::Medium(medium)).open(path);
  if (!file) return false;
  const bool valid=file.size()==WavetableAsset::kBytes && WavetableAsset::readBank([&](uint8_t* out,size_t count) {
    return file.read(out,count)==int(count);
  },crc,payload,refill);
  file.close();
  return valid;
}
bool readCard(uint32_t crc,uint8_t* payload,void (*refill)()) {
  char path[32];pathFor(crc,path);
  const unsigned first=resolvedCrc==crc?resolvedMedium:0;
  for(unsigned i=0;i<2;++i){const unsigned m=first^i;if(AudioAssets::disk(AudioAssets::Medium(m)).begin()&&readFile(path,crc,payload,refill,m)){resolvedCrc=crc;resolvedMedium=m;return true;}}return false;
}
bool publish(uint32_t crc,const uint8_t* bytes) {
  auto& store=AudioAssets::disk(AudioAssets::Medium(destination));
  if (!store.begin() || (!store.exists(kDirectory) && !store.mkdir(kDirectory))) return false;
  char path[32];pathFor(crc,path);
  // Identity names are immutable. Reuse an already verified file on retry.
  if (store.exists(path)) return readFile(path,crc,nullptr,nullptr,destination);
  if (store.exists(kIncoming) && !store.remove(kIncoming)) return false;
  if(store.freeBytes()<WavetableAsset::kBytes+8192)return false;
  auto file=store.open(kIncoming,O_WRONLY|O_CREAT|O_EXCL);
  if (!file) return false;
  const bool complete=file.write(bytes,WavetableAsset::kBytes)==WavetableAsset::kBytes;
  file.flush();file.close();
  if (complete && readFile(kIncoming,crc,nullptr,nullptr,destination) && store.rename(kIncoming,path)) return true;
  store.remove(kIncoming);
  return false;
}
#endif
bool readDurable(uint32_t crc,uint8_t* payload,void (*refill)()) {
  if(!crc)return readMemory(kBasicShapes,0,payload,refill);
#if defined(ARDUINO_ARCH_RP2040)
  return readCard(crc,payload,refill);
#else
  return false;
#endif
}
bool readSelected(uint8_t* payload,void (*refill)()) {
  switch (medium) {
    case Medium::Flash: return readMemory(kBasicShapes,0,payload,refill);
    case Medium::Psram: return cached && readMemory(cached,selection,payload,refill);
    case Medium::Littlefs:
#if defined(ARDUINO_ARCH_RP2040)
      {char path[32];pathFor(selection,path);return AudioAssets::disk(AudioAssets::Medium::Flash).begin()&&readFile(path,selection,payload,refill,1);}
#else
      return false;
#endif
    case Medium::Card:
#if defined(ARDUINO_ARCH_RP2040)
      return readCard(selection,payload,refill);
#else
      return false;
#endif
  }
  return false;
}
}
namespace WavetableStore {
bool checkDurable(uint32_t crc,bool select,void (*refill)()) {
  static bool basicVerified=false;
  if (!crc) {
    if (!basicVerified) basicVerified=readMemory(kBasicShapes,0,nullptr,refill);
    if (!basicVerified) return false;
  } else if(!readDurable(crc,nullptr,refill))return false;
  if (select) {selection=crc;medium=crc?(resolvedMedium?Medium::Littlefs:Medium::Card):Medium::Flash;}
  return true;
}
void discardRecall(){SynthMemory::release(recallPayload);recallPayload=nullptr;recallReady=false;}
bool stageRecall(uint32_t crc,bool resident,void (*refill)()) {
  discardRecall();
  if(resident){
    if(!checkDurable(crc,false,refill))return false;
  }else{
    recallPayload=static_cast<uint8_t*>(SynthMemory::allocateWith(WavetableAsset::kPayload,1));
    if(!recallPayload)return false;
    if(!readDurable(crc,recallPayload,refill)){discardRecall();return false;}
  }
  recallCrc=crc;recallReady=true;return true;
}
bool applyRecall(uint32_t crc,uint8_t* payload,void (*refill)()) {
  if(!recallReady||recallCrc!=crc||(payload&&!recallPayload))return false;
  if(payload){
    for(size_t at=0;at<WavetableAsset::kPayload;at+=4096){
      const size_t bytes=WavetableAsset::kPayload-at;
      memcpy(payload+at,recallPayload+at,bytes<4096?bytes:4096);
      if(refill)refill();
    }
  }
  selection=crc;medium=crc?(resolvedMedium?Medium::Littlefs:Medium::Card):Medium::Flash;
  discardRecall();return true;
}
bool validateSelected(uint32_t crc,void (*refill)()) {
  if (crc!=selection) return false;
  if (medium==Medium::Flash) return checkDurable(0,false,refill);
  return medium==Medium::Psram ? cached!=nullptr : readSelected(nullptr,refill);
}
bool loadSelected(uint8_t* payload,void (*refill)()) { return readSelected(payload,refill); }
uint32_t selectedCrc(){return selection;}
const char* selectedMedia(){return medium==Medium::Flash?"builtin":medium==Medium::Littlefs?"littlefs":medium==Medium::Card?"sd":"psram";}
void abort(){SynthMemory::release(staging);staging=nullptr;received=expected=0;
#if defined(ARDUINO_ARCH_RP2040)
 AudioAssets::release(AudioAssets::Owner::Table);
#endif
}
void clear(){abort();discardRecall();SynthMemory::release(cached);cached=nullptr;selection=cachedCrc=0;medium=Medium::Flash;}
AudioUpdateProtocol::Result command(const AudioUpdateProtocol::Frame& in,AudioUpdateProtocol::Frame& out){
 using namespace AudioUpdateProtocol;
 switch(in.op){
  case TableBegin:
   if(in.arg0!=WavetableAsset::kBytes||in.length>1||(in.length&&in.data[0]>1))return BadSize;
   destination=in.length?in.data[0]:0;
#if defined(ARDUINO_ARCH_RP2040)
   if(AudioAssets::owner()!=AudioAssets::Owner::None&&AudioAssets::owner()!=AudioAssets::Owner::Table)return NotReady;
#endif
   abort();
#if defined(ARDUINO_ARCH_RP2040)
   if(!AudioAssets::claim(AudioAssets::Owner::Table))return NotReady;
#endif
staging=static_cast<uint8_t*>(SynthMemory::allocateWith(in.arg0,1));if(!staging)return NoMemory;expected=in.arg1;return Ok;
  case TableData:
#if defined(ARDUINO_ARCH_RP2040)
   if(AudioAssets::owner()!=AudioAssets::Owner::Table)return NotReady;AudioAssets::renew();
#endif
   if(!staging)return NotReady;
   if(!in.length||in.length>sizeof(in.data)||in.arg0>WavetableAsset::kBytes||in.length>WavetableAsset::kBytes-in.arg0)return BadSize;
   // A lost acknowledgement can repeat a chunk, never silently overwrite it.
   if(in.arg0<received){if(in.arg0+in.length>received||memcmp(staging+in.arg0,in.data,in.length))return BadOffset;}
   else {if(in.arg0!=received)return BadOffset;memcpy(staging+received,in.data,in.length);received+=in.length;}
   out.arg0=received;return Ok;
  case TableCommit: {
   if(in.arg0>1||in.arg1||in.length)return BadSize;
   if(!staging||received!=WavetableAsset::kBytes)return NotReady;
   if(WavetableAsset::checksum(staging,received)!=expected||!WavetableAsset::valid(staging,received)){abort();return BadCrc;}
   const uint32_t crc=WavetableAsset::u32(staging+12);
   bool stored=false;
#if defined(ARDUINO_ARCH_RP2040)
   stored=publish(crc,staging);if(stored){resolvedCrc=crc;resolvedMedium=destination;}
   if(!stored){abort();return NotReady;}
#endif
   if(in.arg0){abort();out.arg0=crc;return stored?Ok:NotReady;}
   SynthMemory::release(cached);
   cached=stored?nullptr:staging;cachedCrc=stored?0:crc;
   medium=stored?(destination?Medium::Littlefs:Medium::Card):Medium::Psram;selection=crc;
   if(stored)SynthMemory::release(staging);
   staging=nullptr;received=expected=0;
#if defined(ARDUINO_ARCH_RP2040)
   AudioAssets::release(AudioAssets::Owner::Table);
#endif
   out.arg0=selection;out.arg1=stored;return Ok;
  }
  case TableAbort:abort();return Ok;
  case TableSelect:
   if(in.length||staging)return NotReady;
   if(!in.arg0)medium=Medium::Flash;
   else if(cached&&cachedCrc==in.arg0)medium=Medium::Psram;
#if defined(ARDUINO_ARCH_RP2040)
   else if(readCard(in.arg0,nullptr,nullptr))medium=resolvedMedium?Medium::Littlefs:Medium::Card;
#endif
   else return NotReady;
   selection=in.arg0;out.arg0=selection;return Ok;
  default:return BadFrame;
 }
}
}
