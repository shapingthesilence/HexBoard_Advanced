#pragma once
// In-memory Sketchbook for host tests of its callers (menu, web protocol, power).
#include <cstring>
#include "../src/app/sketchbook.h"
#include "../src/app/synth_output.h"

namespace SketchbookFake {
inline Sketchbook::Info ideas[8];
inline unsigned count=0;
inline uint16_t playing=0,card=0,nextId=1;
inline bool loop=false,canWrite=true,indexReady=true,loading=false,holding=false;
inline const char* notice="";
inline unsigned keeps=0,rerolls=0,earliers=0,closes=0,standbys=0,recalls=0;inline int rerollDirection=0;
inline Sketchbook::Keep keepResult=Sketchbook::Keep::Kept;
inline SketchbookCore::WordList words[2],staged[2];
inline bool staging=false;
inline SketchbookCore::Event events[40];
inline unsigned eventCount=0;
inline uint32_t position=0;
inline SketchbookCore::Tape tape;
inline uint32_t heard=0;
// Each idea's own sound, and the sound the last play() used in its place.
inline SynthOutput::SoundChoice sounds[8],playedWith;
inline void add(const char* name,bool pending=false,uint8_t instrument=4){
  if(count>=8)return;
  memmove(ideas+1,ideas,count*sizeof(Sketchbook::Info));memmove(sounds+1,sounds,count*sizeof(sounds[0]));sounds[0]={};
  Sketchbook::Info& e=ideas[0];e=Sketchbook::Info{};
  e.id=nextId++;e.events=uint16_t(eventCount);e.durationMs=4200;e.serial=e.id;e.instrument=instrument;e.pending=pending;
  strncpy(e.name,name,sizeof(e.name)-1);strcpy(e.sound,"Warm Pad");strcpy(e.tuning,"12-EDO");
  ++count;
}
inline void reset(){
  count=0;playing=card=0;nextId=1;loop=false;canWrite=indexReady=true;keeps=rerolls=earliers=closes=standbys=recalls=0;
  keepResult=Sketchbook::Keep::Kept;staging=false;position=0;eventCount=0;tape=SketchbookCore::Tape{};heard=0;
  loading=holding=false;notice="";playedWith={};
  for(auto& sound:sounds)sound={};
  SketchbookCore::defaultWords(words[0],words[1]);
}
}

namespace Sketchbook {
void begin(){}
void serviceUrgent(){}
void service(){}
void standby(){++SketchbookFake::standbys;SketchbookFake::playing=0;}
bool saveQuietIdea(uint32_t){return false;}
bool requestSave(uint16_t id){
  const int i=indexOf(id);
  if(i<0||!SketchbookFake::ideas[i].pending)return false;
  SketchbookFake::ideas[i].pending=SketchbookFake::ideas[i].saveFailed=false;return true;
}
void setupChanged(){stop();}
void soundStopped(){stop();}
Keep keep(uint32_t){
  ++SketchbookFake::keeps;
  if(SketchbookFake::keepResult==Keep::Kept){SketchbookFake::add("Misty Heron",true);SketchbookFake::card=SketchbookFake::ideas[0].id;}
  return SketchbookFake::keepResult;
}
bool reroll(int direction){++SketchbookFake::rerolls;SketchbookFake::rerollDirection=direction;return SketchbookFake::card!=0;}
bool earlier(){++SketchbookFake::earliers;return SketchbookFake::card!=0;}
bool earlierReturns(){return SketchbookFake::card&&SketchbookFake::earliers%(SketchbookCore::kEarlierSteps+1)==SketchbookCore::kEarlierSteps;}
void cardClosed(){++SketchbookFake::closes;SketchbookFake::card=0;}
uint16_t cardId(){return SketchbookFake::card;}
bool ready(){return SketchbookFake::indexReady;}
unsigned count(){return SketchbookFake::count;}
uint32_t revision(){return SketchbookFake::count+1;}
bool info(unsigned index,Info& out){if(index>=SketchbookFake::count)return false;out=SketchbookFake::ideas[index];return true;}
int indexOf(uint16_t id){for(unsigned i=0;i<SketchbookFake::count;++i)if(SketchbookFake::ideas[i].id==id)return int(i);return -1;}
bool roll(uint16_t id,SketchbookCore::Roll& out){out=SketchbookCore::Roll{};if(indexOf(id)<0)return false;out.count=1;out.notes[0]={0,255,128,200};return true;}
bool play(uint16_t id,bool loop,const SynthOutput::SoundChoice* sound){
  if(indexOf(id)<0)return false;SketchbookFake::playing=id;SketchbookFake::loop=loop;SketchbookFake::playedWith=sound?*sound:SynthOutput::SoundChoice{};return true;
}
void stop(){SketchbookFake::playing=0;}
uint16_t playingId(){return SketchbookFake::playing;}
bool loading(){return SketchbookFake::playing&&SketchbookFake::loading;}
void holdSetup(bool hold){SketchbookFake::holding=hold;}
const char* takeNotice(){const char* n=SketchbookFake::notice;SketchbookFake::notice="";return n;}
bool looping(){return SketchbookFake::loop;}
void setLooping(bool loop){SketchbookFake::loop=loop;}
uint32_t position(){return SketchbookFake::position;}
const char* recall(uint16_t id){++SketchbookFake::recalls;return indexOf(id)<0?"Idea not found":"";}
bool remove(uint16_t id){
  const int i=indexOf(id);if(i<0)return false;
  memmove(SketchbookFake::ideas+i,SketchbookFake::ideas+i+1,(SketchbookFake::count-unsigned(i)-1)*sizeof(Info));
  memmove(SketchbookFake::sounds+i,SketchbookFake::sounds+i+1,(SketchbookFake::count-unsigned(i)-1)*sizeof(SketchbookFake::sounds[0]));--SketchbookFake::count;
  if(SketchbookFake::playing==id)SketchbookFake::playing=0;
  return true;
}
bool sound(uint16_t id,SynthOutput::SoundChoice& out){const int i=indexOf(id);out=i<0?SynthOutput::SoundChoice{}:SketchbookFake::sounds[i];return bool(out);}
bool setSound(uint16_t id,const SynthOutput::SoundChoice& sound,const char* name,uint8_t engine){
  const int i=indexOf(id);if(i<0||!sound)return false;
  SketchbookFake::sounds[i]=sound;strncpy(SketchbookFake::ideas[i].sound,name,SketchbookCore::kTextBytes-1);SketchbookFake::ideas[i].instrument=engine;return true;
}
bool rename(uint16_t id,const char* name){
  const int i=indexOf(id);if(i<0||!SketchbookCore::validName(name))return false;
  for(unsigned k=0;k<SketchbookFake::count;++k)if(int(k)!=i&&SketchbookCore::sameName(SketchbookFake::ideas[k].name,name))return false;
  strncpy(SketchbookFake::ideas[i].name,name,SketchbookCore::kNameBytes-1);return true;
}
bool readEvents(uint16_t id,unsigned first,SketchbookCore::Event* out,unsigned capacity,unsigned& n,unsigned& total){
  if(indexOf(id)<0)return false;
  total=SketchbookFake::eventCount;n=0;
  while(n<capacity&&first+n<total){out[n]=SketchbookFake::events[first+n];++n;}
  return true;
}
const SketchbookCore::WordList& words(unsigned list){return SketchbookFake::words[list?1:0];}
bool beginWords(){SketchbookFake::staging=true;SketchbookFake::staged[0].count=SketchbookFake::staged[1].count=0;return true;}
bool addWords(unsigned list,const char* text,unsigned n){
  if(!SketchbookFake::staging||list>1)return false;
  unsigned i=0;
  while(i<n){
    while(i<n&&text[i]==' ')++i;
    const unsigned start=i;while(i<n&&text[i]!=' ')++i;
    if(i>start&&SketchbookCore::addWord(SketchbookFake::staged[list],text+start,i-start)!=SketchbookCore::WordError::None)return false;
  }
  return true;
}
bool commitWords(){
  if(!SketchbookFake::staging||!SketchbookFake::staged[0].count||!SketchbookFake::staged[1].count)return false;
  SketchbookFake::words[0]=SketchbookFake::staged[0];SketchbookFake::words[1]=SketchbookFake::staged[1];SketchbookFake::staging=false;return true;
}
bool writable(){return SketchbookFake::canWrite;}
uint32_t freeKiB(){return 1200;}
void tape(uint32_t,SketchbookCore::Tape& out){out=SketchbookFake::tape;}
uint32_t heard(){return SketchbookFake::heard;}
void printStatus(Stream&){}
void printIdeas(Stream&){}
void demo(uint32_t){}
}
