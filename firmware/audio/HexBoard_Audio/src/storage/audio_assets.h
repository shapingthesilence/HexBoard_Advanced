#pragma once
#include "sampler_sd.h"
#include <LittleFS.h>
#include <cstdint>
#include <cstring>
#include <utility>
#include "../synth/asset_writer.h"

// Stopped audio-core-0 storage only. SD retains its single native SDIO owner.
// Flash mounts without auto-format; provisioning is an explicit operation.
namespace AudioAssets {
enum class Medium : uint8_t { Card=0, Flash=1 };
class File {
  fs::File flash;
  SamplerSD::File card;
  bool onFlash=false;
 public:
  File()=default;
  explicit File(fs::File f):flash(std::move(f)),onFlash(true){}
  explicit File(SamplerSD::File f):card(std::move(f)){}
  File(File&&)=default;File& operator=(File&&)=default;
  explicit operator bool()const{return onFlash?bool(flash):bool(card);}
  bool isDirectory(){return onFlash?flash.isDirectory():card.isDirectory();}
  const char* name(){const char* p=onFlash?flash.name():card.name();const char* last=strrchr(p,'/');return last?last+1:p;}
  File openNextFile(){return onFlash?File(flash.openNextFile()):File(card.openNextFile());}
  int read(uint8_t* p,unsigned n){return onFlash?flash.read(p,n):card.read(p,n);}
  size_t write(const uint8_t* p,unsigned n){return onFlash?flash.write(p,n):card.write(p,n);}
  bool seek(uint32_t n){return onFlash?flash.seek(n):card.seek(n);}
  uint32_t size(){return onFlash?flash.size():card.size();}
  void flush(){if(onFlash)flash.flush();else card.flush();}
  void close(){if(onFlash)flash.close();else card.close();}
};
class Disk {
  Medium selected;
 public:
  explicit Disk(Medium m):selected(m){}
  Medium medium()const{return selected;}
  bool begin();
  File open(const char* p,int mode=O_RDONLY);
  bool exists(const char* p){return selected==Medium::Flash?LittleFS.exists(p):SD.exists(p);}
  bool mkdir(const char* p){return selected==Medium::Flash?LittleFS.mkdir(p):SD.mkdir(p);}
  bool remove(const char* p){return selected==Medium::Flash?LittleFS.remove(p):SD.remove(p);}
  bool rmdir(const char* p){return selected==Medium::Flash?LittleFS.rmdir(p):SD.rmdir(p);}
  bool rename(const char* a,const char* b){return selected==Medium::Flash?LittleFS.rename(a,b):SD.rename(a,b);}
  uint64_t freeBytes();
  uint64_t totalBytes();
};
Disk& disk(Medium m);
bool formatFlash();
enum class Owner : uint8_t { None, Sampler, Exciter, Table };
BufferedAssetWriter<File>& upload();
Owner owner();
bool claim(Owner);
void release(Owner);
void renew();
bool expired();

}
