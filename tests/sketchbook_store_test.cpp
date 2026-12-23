// The Sketchbook's own storage (src/app/sketchbook.cpp): an idea kept with an
// unsaved sound carries its own copy of it, in RAM until the idea is written and
// in its file afterwards. Fakes stand in for the synth, the lights and the menu.
#include <cassert>
#include <cstdio>
#include <cstring>
#include <string>
#include "release_files.h"
#include <Arduino.h>
#include <LittleFS.h>
// The directory calls the shared file stub leaves out.
struct String : std::string {
  using std::string::string;String(const std::string& s):std::string(s){}
  bool endsWith(const char* tail)const{const size_t n=strlen(tail);return size()>=n&&!compare(size()-n,n,tail);}
};
struct FSInfo { size_t totalBytes=0,usedBytes=0; };
struct Dir {
  std::vector<std::string> names;size_t at=0;
  bool next(){if(at>=names.size())return false;++at;return true;}
  bool isFile()const{return true;}
  String fileName()const{return String(names[at-1]);}
};
struct BoardFS {
  TestFS& fs;
  void setConfig(const LittleFSConfig& c){fs.setConfig(c);}
  bool begin(){return fs.begin();}
  File open(const char* p,const char* m){return fs.open(p,m);}
  bool exists(const char* p){return fs.exists(p);}
  bool remove(const char* p){return fs.remove(p);}
  bool rename(const char* a,const char* b){return fs.rename(a,b);}
  bool mkdir(const char*){return true;}
  bool info(FSInfo& i){i.totalBytes=4u<<20;i.usedBytes=0;return true;}
  Dir openDir(const char* path){Dir d;const std::string root=std::string(path)+"/";for(const auto& f:fs.files)if(!f.first.compare(0,root.size(),root))d.names.push_back(f.first.substr(root.size()));return d;}
};
static TestFS& files=LittleFS;
static BoardFS boardFiles{LittleFS};
static uint32_t micros(){return fake_millis*1000;}
static uint32_t time_us_32(){return micros();}
#define LittleFS boardFiles
#include "../src/app/sketchbook.cpp"
#undef LittleFS

namespace {
void (*observer)(const HallVelocityEvent&,const HexBoardContent::Key*)=nullptr;
SynthOutput::IdeaSounds source;
SynthOutput::SoundChoice saved,tried,audible; // What the synth says is playing.
MusicalSpi::Instrument engine=MusicalSpi::Instrument::Wavetable;
std::string patch;uint32_t signature=0;
SketchSetup::Want request;bool writableNow=true;
}
namespace LedDiagnostics {void setOverlay(const uint8_t*){}uint8_t keyRadius(unsigned){return 0;}}
namespace MidiOutput {void setKeyObserver(KeyObserver o){observer=o;}}
namespace MainScheduler {uint32_t stackFree(){return 1000;}}
namespace PowerControl {bool storageAvailable(){return writableNow;}}
namespace DynamicTuning {bool enabled(){return false;}uint8_t ratios(){return 5;}}
namespace UserSettings {const Values& get(){static Values v;return v;}}
namespace WebControl {bool activeSetup(Setup&){return false;}}
namespace SynthOutput {
void setIdeaSounds(const IdeaSounds& s){source=s;}
std::unique_ptr<uint8_t[]> captureSound(unsigned& size){
  size=unsigned(patch.size());if(!size)return {};
  std::unique_ptr<uint8_t[]> out(new uint8_t[size]);memcpy(out.get(),patch.data(),size);return out;
}
uint32_t soundSignature(){return signature;}bool glideMoved=false;bool glideChanged(){return glideMoved;}
SoundChoice selectedPreset(){return saved;}MusicalSpi::Instrument selectedInstrument(){return engine;}
SoundChoice previewedPreset(){return tried;}
const char* previewedPresetName(){return "Tried";}
PresetLabel presetLabel(unsigned){return {};}
bool sketchOn(unsigned,double,uint8_t,uint16_t,uint16_t,uint32_t){return true;}
void sketchOff(unsigned){}
void sketchPressure(unsigned,uint16_t){}
}
namespace SketchSetup {
Want& want(){return request;}
void prepare(uint32_t){}
bool loading(uint32_t){return false;}
void service(uint32_t){}
bool held(){return false;}
void restore(uint32_t){}
bool keepable(uint32_t){return true;}
const char* keep(uint32_t){return "";}
SynthOutput::SoundChoice sound(){return audible?audible:saved;}
const char* takeNotice(){return "";}
void reset(){}
}

namespace {
void phrase(){
  fake_millis+=5000;HexBoardContent::Key key{};key.count=1;key.tones[0].pitch=60;
  HallVelocityEvent e;e.key_id=40;e.velocity=90;e.type=HallVelocityEventType::NoteOn;observer(e,&key);
  fake_millis+=300;e.type=HallVelocityEventType::NoteOff;observer(e,&key);
}
uint16_t keep(){phrase();assert(Sketchbook::keep(fake_millis)==Sketchbook::Keep::Kept);const uint16_t id=Sketchbook::cardId();Sketchbook::cardClosed();return id;}
void write(){fake_millis+=10000;assert(Sketchbook::saveQuietIdea(fake_millis));}
Sketchbook::Info info(uint16_t id){Sketchbook::Info i;assert(Sketchbook::info(unsigned(Sketchbook::indexOf(id)),i));return i;}
// The idea's own sound as the preset loader reads it, in its 256-byte slices.
std::string own(uint16_t id){
  uint8_t e=0;const unsigned bytes=source.size(id,e);std::string out(bytes,0);if(bytes)assert(e==uint8_t(engine));
  for(unsigned at=0;at<bytes;at+=256){const unsigned n=std::min(256u,bytes-at);assert(source.read(id,at,reinterpret_cast<uint8_t*>(&out[at]),n));}
  uint8_t past;assert(!source.read(id,bytes,&past,1)||!bytes);
  return out;
}
bool playsOwn(uint16_t id){
  assert(Sketchbook::play(id,false));Sketchbook::stop();
  return request.sound.medium==SynthOutput::kIdeaSound&&request.sound.slot==id&&request.patch.signature==signature&&request.patch.engine==uint8_t(engine);
}
std::string sound(unsigned seed,unsigned bytes){std::string s(bytes,0);for(unsigned i=0;i<bytes;++i)s[i]=char(seed+i*7+i/256);return s;}
}

int main(){
  // Unreadable files still own their names, including after a downgrade.
  SketchbookCore::Header future;
  future.id=1;future.headerBytes=sizeof(future);++future.version;
  strcpy(future.name,"Quiet Orchard");future.crc=~SketchbookCore::headerCrc(future);
  const auto* data=reinterpret_cast<const uint8_t*>(&future);
  files.files["/sketch/00001.hsk"].assign(data,data+sizeof(future));
  files.files["/sketch/00002.hsk"]={1,2};
  const auto originals=files.files;
  Sketchbook::begin();while(!Sketchbook::ready())Sketchbook::service();

  // A saved sound is remembered as that preset: nothing is copied.
  saved={5,1};patch=sound(1,2000);signature=0x1234;
  const uint16_t preset=keep();write();
  assert(preset==3);
  for(const auto& file:originals)assert(files.files.at(file.first)==file.second);
  assert(!info(preset).patch&&own(preset).empty()&&Sketchbook::play(preset,false)&&request.sound==saved&&!request.patch.signature);
  Sketchbook::stop();
  // Played with other glide or voices, it is kept as it sounded.
  SynthOutput::glideMoved=true;const uint16_t slid=keep();write();SynthOutput::glideMoved=false;
  assert(info(slid).patch&&own(slid)==patch&&playsOwn(slid));

  // An unsaved one travels with the idea, playable before the idea is written
  // and after, byte for byte.
  saved={};const std::string first=patch;
  const uint16_t edited=keep();
  assert(info(edited).pending&&info(edited).patch&&own(edited)==first&&playsOwn(edited));
  SynthOutput::SoundChoice choice;assert(!Sketchbook::sound(edited,choice)); // No preset to mark as its own.
  // Reaching back and naming leave it alone.
  patch=sound(2,3300);const uint32_t firstSignature=signature;signature=0x5678;
  const uint16_t later=keep();assert(own(later)==patch&&own(edited)==first);
  write();write();
  signature=firstSignature;assert(!info(edited).pending&&own(edited)==first&&playsOwn(edited));
  signature=0x5678;assert(own(later)==patch&&playsOwn(later));
  assert(Sketchbook::rename(edited,"Quiet Orchard")&&own(edited)==first&&info(edited).patch);
  SketchbookCore::Event events[8];unsigned n=0,total=0;assert(Sketchbook::readEvents(edited,0,events,8,n,total)&&n==2&&total==2);

  // Playing over an idea with its own sound and keeping that: a copy, not a
  // reference to an idea that may be deleted.
  audible={edited,SynthOutput::kIdeaSound};patch=first;
  const uint16_t over=keep();audible={};
  assert(info(over).patch&&own(over)==first);
  write();assert(Sketchbook::remove(edited)&&own(over)==first&&own(edited).empty());

  // Another sound given to the idea replaces its copy, in RAM and in the file.
  patch=sound(3,900);const uint16_t given=keep();const SynthOutput::SoundChoice other{9,1};
  assert(Sketchbook::setSound(given,other,"Glass",2)&&!info(given).patch&&own(given).empty());
  assert(Sketchbook::sound(given,choice)&&choice==other);write();
  assert(Sketchbook::setSound(over,other,"Glass",2));assert(Sketchbook::play(over,false)&&request.sound==other&&!request.patch.signature);Sketchbook::stop();
  Sketchbook::service();assert(own(over).empty()&&!info(over).patch&&Sketchbook::sound(over,choice)&&choice==other);

  // A sound that cannot be captured costs its copy, never the idea.
  patch.clear();const uint16_t bare=keep();assert(!info(bare).patch);write();
  assert(info(bare).notesOnly);assert(Sketchbook::play(bare,false)&&!request.sound);Sketchbook::stop();

  // A truncated file, or one with bytes it does not declare, is no idea.
  char path[24];SketchbookCore::fileName(later,path);auto& stored=files.files[path];const auto whole=stored;
  SketchbookCore::Header h;memcpy(&h,whole.data(),sizeof(h));
  assert(SketchbookCore::validHeader(h,whole.size())&&!SketchbookCore::validHeader(h,SketchbookCore::eventsEnd(h))&&
         !SketchbookCore::validHeader(h,SketchbookCore::eventsEnd(h)+SketchbookCore::kSoundBytes+1));
  h.flags&=uint8_t(~SketchbookCore::kSoundPatch);assert(!SketchbookCore::validHeader(h,whole.size()));

  // Power-off writes a pending idea with its sound.
  patch=sound(4,1234);const uint16_t last=keep();Sketchbook::standby();
  assert(!info(last).pending&&own(last)==patch);
  // Release 1.0's own file, put where this one was: its notes, names and sound.
  {
    SketchbookCore::fileName(last,path);auto& file=files.files.at(path);const auto today=file;
    file=releaseFile("idea.hsk");
    SketchbookCore::Header old;std::unique_ptr<SketchbookCore::Event[]> events;
    assert(loadStored(last,old,events)&&old.events==2&&events[0].kind()==SketchbookCore::On&&SketchbookCore::validName(old.name)&&own(last)==patch);
    file=today;
  }
  // A destination can also become occupied after capture.
  const auto late=keep();SketchbookCore::fileName(late,path);
  files.files[path]={42};write();
  assert(info(late).pending&&files.files.at(path)==std::vector<uint8_t>{42});
  files.remove(path);write();assert(!info(late).pending);
  // Two failures defer only this idea. The next one saves and stays first.
  const auto blocked=keep();SketchbookCore::fileName(blocked,path);
  files.failRenameDestination=path;write();
  assert(!Sketchbook::saveQuietIdea(fake_millis+4999));write();
  const auto newer=keep();write();
  assert(info(blocked).pending&&!info(newer).pending);
  assert(Sketchbook::indexOf(newer)==0&&Sketchbook::indexOf(blocked)==1);
  files.failRenameDestination.clear();fake_millis+=60000;
  assert(Sketchbook::saveQuietIdea(fake_millis)&&!info(blocked).pending);
  assert(Sketchbook::indexOf(newer)==0&&Sketchbook::indexOf(blocked)==1);
  const auto failed=keep();const auto otherIdea=keep();
  SketchbookCore::fileName(failed,path);files.failRenameDestination=path;
  write();write();write();fake_millis+=60000;write();
  fake_millis+=60000;assert(!Sketchbook::saveQuietIdea(fake_millis));
  assert(info(failed).pending);
  const auto atShutdown=keep();
  Sketchbook::standby();assert(!info(atShutdown).pending&&info(failed).pending&&!info(otherIdea).pending);
  writableNow=false;
  assert(info(failed).saveFailed&&Sketchbook::requestSave(failed));
  Sketchbook::service();assert(info(failed).pending&&!strcmp(Sketchbook::takeNotice(),"Storage busy. Retry."));
  writableNow=true;assert(Sketchbook::requestSave(failed));Sketchbook::service();
  assert(info(failed).saveFailed&&!strcmp(Sketchbook::takeNotice(),"Save failed"));
  files.failRenameDestination.clear();assert(Sketchbook::requestSave(failed));Sketchbook::service();
  assert(!info(failed).pending&&!Sketchbook::requestSave(failed)&&!strcmp(Sketchbook::takeNotice(),"Idea saved"));
  const auto fresh=keep();assert(!Sketchbook::saveQuietIdea(fake_millis));
  assert(Sketchbook::requestSave(fresh));Sketchbook::service();assert(!info(fresh).pending);
  // Maximum-size edit: a damaged last event and a failed publication must
  // both leave the file and its index entry alone.
  {
    using namespace SketchbookCore;
    fileName(fresh,path);
    auto& file=files.files.at(path);
    Header before;memcpy(&before,file.data(),sizeof(before));
    assert(before.flags&kSoundPatch);
    before.events=kIdeaEvents;
    file.resize(eventsEnd(before)+kSoundBytes);
    for(size_t i=sizeof(before);i<file.size();++i)file[i]=uint8_t(i*17+i/256);
    before.crc=~crc32(file.data()+sizeof(before),kIdeaEvents*sizeof(Event),headerCrc(before));
    memcpy(file.data(),&before,sizeof(before));
    const auto intact=file;
    file[eventsEnd(before)-1]^=1;
    const auto damaged=file;
    const auto writes=fake_fs_writes;
    assert(!Sketchbook::rename(fresh,"River Mist")&&file==damaged&&fake_fs_writes==writes);
    file=intact;files.failRenameDestination=path;
    assert(!Sketchbook::rename(fresh,"River Mist")&&file==intact&&!files.exists("/sketch/tmp.hsk"));
    assert(!strcmp(info(fresh).name,before.name));
    files.failRenameDestination.clear();
    const auto reads=fake_fs_reads;
    assert(Sketchbook::rename(fresh,"River Mist"));
    assert(fake_fs_reads-reads>=1+(intact.size()-sizeof(Header))/512);
    Header after;memcpy(&after,file.data(),sizeof(after));
    assert(!strcmp(after.name,"River Mist")&&file.size()==intact.size());
    assert(std::equal(file.begin()+sizeof(after),file.end(),intact.begin()+sizeof(after)));
    assert(after.crc==~crc32(file.data()+sizeof(after),kIdeaEvents*sizeof(Event),headerCrc(after)));
  }
  puts("Sketchbook storage: an unsaved sound stays with its idea");
}
