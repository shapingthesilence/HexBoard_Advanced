#include <cassert>
#include <iostream>
#include <vector>
#include "../src/app/startup_patch.h"
namespace {
std::vector<uint8_t> sections(uint8_t seed,unsigned size=600){std::vector<uint8_t> b(size);for(unsigned i=0;i<size;++i)b[i]=uint8_t(seed+i*7);return b;}
bool save(const std::vector<uint8_t>& s,const std::vector<int16_t>& pcm){return StartupPatch::save(s.data(),unsigned(s.size()),unsigned(pcm.size()),[&](unsigned at,uint8_t* to,unsigned n){memcpy(to,reinterpret_cast<const uint8_t*>(pcm.data())+at,n);return true;});}
struct Loaded {std::vector<uint8_t> sections;std::vector<int16_t> pcm;uint32_t version=0;bool accept=true;};
bool load(Loaded& out,unsigned maxFrames=64000){
  return StartupPatch::load(4096,maxFrames,[&](const StartupPatch::Header& h,const uint8_t* b){out.version=h.version;if(!out.accept)return false;out.sections.assign(b,b+h.metadata);out.pcm.assign(h.frames,-1);return true;},
    [&](unsigned at,const uint8_t* b,unsigned n){memcpy(reinterpret_cast<uint8_t*>(out.pcm.data())+at,b,n);return true;},[]{return true;});
}
}
int main(){
  const auto first=sections(3);std::vector<int16_t> pcm(64000);for(unsigned i=0;i<pcm.size();++i)pcm[i]=int16_t(i*117);
  Loaded got;assert(!load(got));
  assert(save(first,pcm)&&load(got)&&got.sections==first&&got.pcm==pcm&&got.version==PresetCatalog::kSoundVersion);
  auto& file=LittleFS.files[StartupPatch::path];const auto good=file;
  // Saving the same sound again writes nothing.
  const auto writes=fake_fs_writes;assert(save(first,pcm)&&file==good&&fake_fs_writes==writes);
  // Damage anywhere, a short file, an unknown version or more than fits: refused before anything is replaced.
  for(size_t offset:{size_t(0),size_t(4),sizeof(StartupPatch::Header),good.size()-1}){file=good;file[offset]^=0x40;got={};assert(!load(got)&&got.sections.empty());}
  file=good;file.pop_back();got={};assert(!load(got)&&got.sections.empty());
  file=good;assert(!load(got,63999)&&got.sections.empty());
  // A sound that does not read as one leaves its recording alone.
  got.accept=false;assert(!load(got)&&got.pcm.empty());got.accept=true;
  // The structures before the sections keep their version, for their own reader.
  file[4]=7;assert(load(got)&&got.version==7);file=good;
  // An interrupted save leaves the last one.
  const auto second=sections(9);LittleFS.renameAllowed=false;assert(!save(second,{})&&file==good&&!LittleFS.exists(StartupPatch::temporary));LittleFS.renameAllowed=true;
  assert(save(second,{})&&load(got)&&got.sections==second&&got.pcm.empty());
  std::cout<<"Startup sound: streamed recording, checks before replacement and interrupted saves passed\n";
}
