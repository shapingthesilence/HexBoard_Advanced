#pragma once
#include <LittleFS.h>
#include <algorithm>
#include <memory>
#include <new>
#include "main_storage.h"
#include "../synth/sample_protocol.h"
#include "../update/preset_catalog.h"

// The startup sound when no preset holds it: a preset file's header, sections
// (sound_file.h) and recording, without a label. Explicit core-0 maintenance
// only. PCM and checksums stream, so the stack stays bounded even with a full
// four-second sample.
namespace StartupPatch {
using Header=PresetCatalog::SoundHeader;
constexpr const char* path="/synth-startup.bin";
constexpr const char* temporary="/synth-startup.tmp";
inline uint32_t checksum(const void* data,size_t bytes,uint32_t crc=~0u) {
  const auto* p=static_cast<const uint8_t*>(data);
  while(bytes--)crc=SampleProtocol::byte(crc,*p++);
  return crc;
}
// The whole file's header and checksum, before anything is replaced.
inline bool validate(Header& h,unsigned maxBytes,unsigned maxFrames) {
  File file=LittleFS.open(path,"r");
  if(!file || file.read(reinterpret_cast<uint8_t*>(&h),sizeof(h))!=sizeof(h) || h.magic!=Header{}.magic || !PresetCatalog::readable(h.version) || !h.metadata || h.metadata>maxBytes || h.frames>maxFrames || file.size()!=sizeof(h)+h.metadata+h.frames*2)return false;
  uint32_t crc=~0u;uint8_t chunk[128];
  for(unsigned left=h.metadata+h.frames*2;left;){const unsigned bytes=std::min(128u,left);if(file.read(chunk,bytes)!=bytes)return false;crc=checksum(chunk,bytes,crc);left-=bytes;}
  return ~crc==h.crc;
}
// begin(header, sections) reads and checks the sound and opens its recording.
template<class Begin,class Write,class Commit> bool load(unsigned maxBytes,unsigned maxFrames,Begin begin,Write write,Commit commit) {
  Header h;if(!validate(h,maxBytes,maxFrames))return false;
  std::unique_ptr<uint8_t[]> sections(new(std::nothrow) uint8_t[h.metadata]);
  File file=LittleFS.open(path,"r");
  if(!sections || !file || !file.seek(sizeof(h)) || file.read(sections.get(),h.metadata)!=h.metadata || !begin(h,sections.get()))return false;
  sections.reset();
  uint8_t chunk[128];
  for(unsigned at=0;at<h.frames*2;){const unsigned n=std::min<uint32_t>(128,h.frames*2-at);if(file.read(chunk,n)!=n||!write(at,chunk,n))return false;at+=n;}
  return commit();
}
template<class Read> bool save(const uint8_t* sections,unsigned bytes,unsigned frames,Read read) {
  if(!LittleFS.begin())return false;
  Header h;h.metadata=bytes;h.frames=frames;uint32_t crc=checksum(sections,bytes);uint8_t chunk[128];
  for(unsigned at=0;at<frames*2;){const unsigned n=std::min(128u,frames*2-at);if(!read(at,chunk,n))return false;crc=checksum(chunk,n,crc);at+=n;}h.crc=~crc;
  // Avoid wearing flash when the saved sound has not changed.
  Header prior;if(validate(prior,bytes,frames) && prior.version==h.version && prior.crc==h.crc && prior.frames==frames)return true;
  MainStorage::remove(temporary);File file=MainStorage::create(temporary);
  bool ok=file && file.write(reinterpret_cast<const uint8_t*>(&h),sizeof(h))==sizeof(h) && file.write(sections,bytes)==bytes;
  for(unsigned at=0;ok&&at<frames*2;){const unsigned n=std::min(128u,frames*2-at);ok=read(at,chunk,n)&&file.write(chunk,n)==n;at+=n;}
  file.close();
  if(ok)ok=MainStorage::rename(temporary,path);
  if(!ok)MainStorage::remove(temporary);
  return ok;
}
}
