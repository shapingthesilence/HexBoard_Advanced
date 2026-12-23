#include "dynamic_tuning.h"
#include "sketchbook.h"
#include <LittleFS.h>
#include <algorithm>
#include <memory>
#include <new>
#include "led_diagnostics.h"
#include "midi_output.h"
#include "main_scheduler.h"
#include "main_storage.h"
#include "performance.h"
#include "power_control.h"
#include "sketch_setup.h"
#include "synth_output.h"
#include "user_settings.h"
#include "web_control.h"

static_assert(SynthOutput::kIdeaSoundBytes==SketchbookCore::kSoundBytes,"An idea file admits any captured sound");

namespace {
using namespace SketchbookCore;
constexpr const char* kDirectory="/sketch";
constexpr const char* kTemporary="/sketch/tmp.hsk";
constexpr const char* kWordsPath="/sketch/words.txt";
constexpr const char* kWordsTemporary="/sketch/words.tmp";
constexpr unsigned kMaxPending=4;
constexpr uint32_t kWriteQuietMs=1500,kMinFreeBytes=64*1024,kRippleMs=700,kPreGlowMs=150,kLoopGapMs=300;

Capture capture;
WordList adjectives,nouns;
WordList* stagedWords=nullptr; // [2] while Sync edits the lists.
Random rng;

// sound: an unsaved sound's copy, owned by its place in the list (dropSound()).
struct Pending { Header header;Roll roll;Range range;uint32_t closeAt=0;uint8_t* sound=nullptr;unsigned soundBytes=0;uint32_t failedAt=0;uint8_t failures=0; };
Pending pending[kMaxPending];unsigned pendingCount=0;
Sketchbook::Info ideas[kMaxIdeas];unsigned ideaCount=0;
uint32_t ideaRevision=1,freeBytes=0;
bool indexReady=false,scanning=false,storageOk=false;Dir scanDir;
uint16_t nextId=1;uint32_t nextSerial=1;
uint16_t requestedSave=0;
uint16_t card=0;bool cardOpen=false;
// A sound the player gave a stored idea, written by service() outside the menu's frames.
struct SoundEdit { uint16_t id=0;uint8_t engine=0;SynthOutput::SoundChoice choice;char name[kTextBytes]={}; };
SoundEdit soundEdit;const char* ownNotice="";

// Playback.
std::unique_ptr<Event[]> playback;
unsigned playbackCount=0,cursor=0;uint32_t playbackDuration=0,startMs=0;
uint16_t playing=0;bool loopPlayback=false,restarting=false;
// Playback waits for the idea's sound, tuning and layout (SketchSetup). The menu
// holds them while it shows the Sketchbook; otherwise they are restored when playback ends.
bool preparing=false,menuHolds=false;
struct Voice { uint8_t key=0xff; };
Voice voices[SynthOutput::kSketchVoices];
uint8_t ghostHeld[kKeys];

// LED ghost and keep ripple.
uint8_t levels[kKeys];uint32_t rippleAt=0;bool rippling=false,overlayOn=false;uint32_t ledAt=0;

// Telemetry.
uint32_t saves=0,saveFailures=0,saveMaxUs=0,lastSaveUs=0,captured=0,stackAfterSave=~0u;

Roll cachedRoll;uint16_t cachedRollId=0;
// Names in use, newest first, as references: bit 7 marks a pending idea.
static_assert(kMaxIdeas<128&&kMaxPending<128,"Name references fit seven bits");
uint8_t nameOrder[kMaxIdeas+kMaxPending];

// Core 0 runs on about 3.6 KiB of scratch Y, directly above the musical SPI
// frames and core 1's stack. LittleFS and flash programming run below these
// calls, so their large work areas stay static (core 0 only, not reentrant).
Header fileHeader;          // Pending idea header with its CRC.
Header loaded;              // A stored idea's header: play, rename, recall, roll, scan.
Event chunk[64];            // Shared file buffer for saves and metadata edits.
Extract walk;               // Event source for writes, reads and measuring.
Pending savedPending;       // earlier(): restore point.
NameTrail trail;            // reroll(): the names offered for the card `trailCard`.
EarlierSteps steps;         // earlier(): how far back the open card's idea reaches.
uint16_t trailCard=0;
RollWork rollWork;          // buildRoll's open notes (about 4 KiB).
const Pending blankPending{};

bool storage(){
  if(!storageOk){LittleFS.setConfig(LittleFSConfig().setAutoFormat(false));storageOk=LittleFS.begin();}
  return storageOk;
}
bool directory(){return storage()&&(LittleFS.exists(kDirectory)||(MainStorage::willWrite(),LittleFS.mkdir(kDirectory)));}
void refreshFree(){
  FSInfo fs;
  freeBytes=storage()&&LittleFS.info(fs)&&fs.totalBytes>fs.usedBytes?fs.totalBytes-fs.usedBytes:0;
}

void observe(const HallVelocityEvent& e,const HexBoardContent::Key* key){
  const uint32_t now=millis();
  if(e.type==HallVelocityEventType::Reset){capture.releaseAll(now);return;}
  if(e.key_id>=kKeys)return;
  if(e.type==HallVelocityEventType::NoteOn){
    if(!key||!key->count)return;
    uint16_t pitches[kTones];unsigned tones=0;
    for(unsigned t=0;t<key->count&&t<kTones;++t){const double p=double(key->tones[t].pitch);if(p>=0&&p<=127)pitches[tones++]=pitchQ9(p);}
    if(tones&&capture.on(now,e.key_id,e.velocity,pitches,tones,UserSettings::get().sketchGap*UserSettings::kSketchGapStepMs))++captured;
  }else if(e.type==HallVelocityEventType::NoteOff)capture.off(now,e.key_id,e.velocity);
  else if(e.type==HallVelocityEventType::Pressure)capture.pressure(now,e.key_id,e.travel16);
}
void repin(){
  if(!pendingCount){capture.pin(false);return;}
  uint32_t oldest=pending[0].range.begin;for(unsigned i=1;i<pendingCount;++i)if(pending[i].range.begin<oldest)oldest=pending[i].range.begin;
  capture.pin(true,oldest);
}
// Event source for buildRoll over a pending range.
void measure(Pending& p){
  walk.begin(capture,p.range,p.closeAt);Event e;
  while(walk.next(e)){}
  p.header.events=uint16_t(walk.count());p.header.durationMs=walk.duration()?walk.duration():1;
  buildRoll([&](bool reset,Event& out){if(reset){walk.begin(capture,p.range,p.closeAt);return false;}return walk.next(out);},p.header.durationMs,p.roll,rollWork);
  p.header.rollCount=p.roll.count;memcpy(p.header.roll,p.roll.notes,sizeof(p.roll.notes));
}
Sketchbook::Info infoFor(const Header& h,bool isPending){
  Sketchbook::Info i;i.id=h.id;i.events=h.events;i.durationMs=h.durationMs;i.serial=h.serial;
  memcpy(i.name,h.name,sizeof(i.name));memcpy(i.sound,h.sound,sizeof(i.sound));memcpy(i.tuning,h.tuning,sizeof(i.tuning));
  i.notesOnly=!(h.flags&(kSoundChoice|kSoundPatch));
  i.instrument=h.instrument;i.pending=isPending;i.patch=(h.flags&kSoundPatch)!=0;return i;
}
void insertIndex(const Sketchbook::Info& info){
  if(ideaCount>=kMaxIdeas)return;
  unsigned at=0;while(at<ideaCount&&ideas[at].serial>info.serial)++at;
  memmove(&ideas[at+1],&ideas[at],(ideaCount-at)*sizeof(ideas[0]));ideas[at]=info;++ideaCount;
  if(info.id>=nextId)nextId=uint16_t(info.id+1);if(info.serial>=nextSerial)nextSerial=info.serial+1;
}
int findIndex(uint16_t id){for(unsigned i=0;i<ideaCount;++i)if(ideas[i].id==id)return int(i);return -1;}
int findPending(uint16_t id){for(unsigned i=0;i<pendingCount;++i)if(pending[i].header.id==id)return int(i);return -1;}
void dropSound(Pending& p){delete[] p.sound;p.sound=nullptr;p.soundBytes=0;p.header.flags&=uint8_t(~kSoundPatch);}
unsigned collectNames(uint16_t skip);
void dropPending(unsigned i){
  dropSound(pending[i]);
  memmove(&pending[i],&pending[i+1],(pendingCount-i-1)*sizeof(Pending));--pendingCount;
  if(pendingCount)collectNames(0);
  repin();++ideaRevision;
}
// Header only; the CRC is checked when an idea is read in full.
bool readHeader(File& f,Header& h){
  return f&&f.read(reinterpret_cast<uint8_t*>(&h),sizeof(h))==sizeof(h)&&validHeader(h,f.size());
}
bool readHeader(const char* path,Header& h){
  File f=LittleFS.open(path,"r");
  const bool ok=readHeader(f,h);
  f.close();return ok;
}
bool scanStep(){
  if(indexReady)return true;
  if(!scanning){
    if(!directory()){indexReady=true;return true;}
    scanDir=LittleFS.openDir(kDirectory);scanning=true;
  }
  if(!scanDir.next()){scanDir=Dir();scanning=false;indexReady=true;return true;}
  if(!scanDir.isFile())return false;
  const String name=scanDir.fileName();
  if(name.length()!=9||!name.endsWith(".hsk"))return false;
  char path[24];snprintf(path,sizeof(path),"%s/%s",kDirectory,name.c_str());
  if(readHeader(path,loaded)&&findIndex(loaded.id)<0){
    char expected[24];fileName(loaded.id,expected);
    if(!strcmp(expected,path))insertIndex(infoFor(loaded,false));
  }
  return false;
}
void scanAll(){while(!scanStep()){}}
unsigned collectNames(uint16_t skip){
  // Newest first across pending and stored ideas.
  unsigned n=0,a=0,b=pendingCount;
  while(a<ideaCount||b>0){
    const bool usePending=b>0&&(a>=ideaCount||pending[b-1].header.serial>ideas[a].serial);
    uint8_t ref;uint16_t id;
    if(usePending){--b;ref=uint8_t(0x80|b);id=pending[b].header.id;}else{ref=uint8_t(a);id=ideas[a].id;++a;}
    if(id!=skip&&n<kMaxIdeas+kMaxPending)nameOrder[n++]=ref;
  }
  return n;
}
const char* orderedName(unsigned i){const uint8_t ref=nameOrder[i];return ref&0x80?pending[ref&0x7f].header.name:ideas[ref].name;}
bool chooseName(Header& h,const char* avoid){
  NameSet used;used.count=collectNames(h.id);used.lookup=orderedName;char name[kNameBytes];
  const bool found=pickName(adjectives,nouns,used,avoid,rng,name);
  collectNames(0); // Restore the full display order after excluding this name.
  if(!found)return false;
  memcpy(h.name,name,kNameBytes);return true;
}
const char* engineName(MusicalSpi::Instrument i){
  switch(i){case MusicalSpi::Instrument::Physical:return "SkyBow";
    case MusicalSpi::Instrument::Sampler:return "EmberTape";case MusicalSpi::Instrument::Wavetable:return "LunaWave";default:return "Synth";}
}
void copyText(char* out,const char* in,unsigned capacity){unsigned n=0;while(n+1<capacity&&in[n]){const char c=in[n];out[n]=c>=32&&c<127?c:' ';++n;}out[n]=0;}
void describeSetup(Header& h){
  const auto instrument=SynthOutput::selectedInstrument();h.instrument=uint8_t(instrument);
  // What was heard: a Sketchbook preview, a sound being tried in the sound
  // browser (a sampler instrument tried there is already the selected one), or
  // the player's own sound.
  const auto tried=SynthOutput::previewedPreset();
  // Another idea's own sound is no preset to name: this idea takes its own copy.
  auto choice=tried?tried:SketchSetup::sound();if(choice.medium==SynthOutput::kIdeaSound)choice={};
  // A preset played with other voices or glide is kept as it sounded.
  if(choice&&!tried&&choice.medium!=3&&choice.matches(SynthOutput::selectedPreset())&&SynthOutput::glideChanged())choice={};
  static_assert(sizeof(choice)<=sizeof(h.soundChoice),"Sound choice fits the idea header");
  const char* sound=engineName(instrument);SynthOutput::PresetLabel label;
  if(choice){memcpy(h.soundChoice,&choice,sizeof(choice));h.flags|=kSoundChoice;
    if(tried&&*SynthOutput::previewedPresetName())sound=SynthOutput::previewedPresetName();
    else if(choice.medium!=3){label=SynthOutput::presetLabel(choice.slot);if(label.name[0])sound=label.name;}}
  copyText(h.sound,sound,sizeof(h.sound));
  WebControl::Setup setup;
  if(WebControl::activeSetup(setup)){
    memcpy(h.tuningId,setup.tuning,16);memcpy(h.layoutId,setup.layout,16);memcpy(h.scaleId,setup.scale,16);
    h.keyDegree=setup.key;h.colorMode=setup.color;h.scaleLock=setup.lock;h.setupFlags=uint8_t(kSetupContent|transposeLow(setup.transpose));h.ji=transposeHigh(setup.transpose);
    copyText(h.tuning,setup.tuningName,sizeof(h.tuning));
  }
  h.ji|=uint8_t(kJiRecorded|(DynamicTuning::enabled()?kJiOn:0));h.jiRatios=DynamicTuning::ratios();
}
// An unsaved sound is kept with the idea. Without room for it the idea is kept
// all the same, and plays on the player's sound.
void keepPatch(Pending& p){
  if(p.header.flags&kSoundChoice)return;
  unsigned bytes=0;auto sound=SynthOutput::captureSound(bytes);
  if(!sound||bytes>kSoundBytes)return;
  const uint32_t signature=SynthOutput::soundSignature();
  memcpy(p.header.soundChoice,&signature,sizeof(signature));
  p.sound=sound.release();p.soundBytes=bytes;p.header.flags|=kSoundPatch;
}
void giveSound(Header& h,const SoundEdit& e){
  memset(h.soundChoice,0,sizeof(h.soundChoice));memcpy(h.soundChoice,&e.choice,sizeof(e.choice));h.flags=uint8_t((h.flags|kSoundChoice)&~kSoundPatch);
  h.instrument=e.engine;copyText(h.sound,e.name[0]?e.name:engineName(MusicalSpi::Instrument(e.engine)),sizeof(h.sound));
}
bool enoughSpace(uint32_t bytes){
  refreshFree();
  return freeBytes>=bytes+kMinFreeBytes;
}
enum class Publication { Create, Replace };
template<class Body> bool publishIdea(Publication mode,const Header& h,uint32_t started,Body body){
  char path[24];fileName(h.id,path);
  MainStorage::remove(kTemporary);File f=MainStorage::create(kTemporary);
  bool ok=f&&f.write(reinterpret_cast<const uint8_t*>(&h),sizeof(h))==sizeof(h);
  if(ok)ok=body(f);
  f.close();
  // Core 0 is the sole writer. Only an edit of a validated idea can replace it.
  if(ok&&mode==Publication::Create&&LittleFS.exists(path))ok=false;
  if(ok)ok=MainStorage::rename(kTemporary,path);
  if(!ok)MainStorage::remove(kTemporary);
  lastSaveUs=micros()-started;if(lastSaveUs>saveMaxUs)saveMaxUs=lastSaveUs;
  if(ok){++saves;refreshFree();}else ++saveFailures;
  const uint32_t free=MainScheduler::stackFree();if(free<stackAfterSave)stackAfterSave=free;
  return ok;
}
bool writePending(unsigned i){
  Pending& p=pending[i];
  if(!directory())return false;
  const uint32_t started=micros();
  Header& h=fileHeader;h=p.header;h.headerBytes=sizeof(Header);
  uint32_t crc=headerCrc(h);Event e;
  walk.begin(capture,p.range,p.closeAt);
  while(walk.next(e))crc=crc32(&e,sizeof(e),crc);
  h.crc=~crc;
  const bool ok=publishIdea(Publication::Create,h,started,[&](File& f){
    walk.begin(capture,p.range,p.closeAt);
    const auto* bytes=reinterpret_cast<const uint8_t*>(chunk);
    unsigned n=0;
    while(walk.next(chunk[n])){
      if(++n==sizeof(chunk)/sizeof(chunk[0])){if(f.write(bytes,sizeof(chunk))!=sizeof(chunk))return false;n=0;}
    }
    if(n&&f.write(bytes,n*sizeof(Event))!=n*sizeof(Event))return false;
    return !(h.flags&kSoundPatch)||(p.sound&&f.write(p.sound,p.soundBytes)==p.soundBytes);
  });
  if(!ok)return false;
  insertIndex(infoFor(p.header,false));dropPending(i);return true;
}
// An idea's own sound, for the preset loader: from RAM until the idea is written.
unsigned soundSize(uint16_t id,uint8_t& engine){
  const int p=findPending(id);const Header* h=&loaded;unsigned bytes=0;
  if(p>=0){h=&pending[p].header;bytes=pending[p].soundBytes;}
  else{
    char path[24];fileName(id,path);File f=storage()?LittleFS.open(path,"r"):File();
    if(readHeader(f,loaded)&&loaded.id==id)bytes=unsigned(f.size()-eventsEnd(loaded));
    f.close();
  }
  engine=h->instrument;return bytes&&(h->flags&kSoundPatch)?bytes:0;
}
bool readSound(uint16_t id,unsigned offset,uint8_t* out,unsigned n){
  const int p=findPending(id);
  if(p>=0){const auto& idea=pending[p];if(offset>idea.soundBytes||n>idea.soundBytes-offset)return false;memcpy(out,idea.sound+offset,n);return true;}
  const int s=findIndex(id);if(s<0)return false;
  char path[24];fileName(id,path);File f=LittleFS.open(path,"r");
  const bool ok=f&&f.seek(sizeof(Header)+size_t(ideas[s].events)*sizeof(Event)+offset)&&f.read(out,n)==n;
  f.close();return ok;
}
// Playback needs random access to the events. Its sound is read separately.
bool loadStored(uint16_t id,Header& h,std::unique_ptr<Event[]>& events){
  char path[24];fileName(id,path);
  File f=LittleFS.open(path,"r");
  bool ok=readHeader(f,h)&&h.id==id;
  if(ok&&h.events){
    events.reset(new(std::nothrow) Event[h.events]);
    ok=events&&f.read(reinterpret_cast<uint8_t*>(events.get()),h.events*sizeof(Event))==h.events*sizeof(Event);
  }
  f.close();
  if(ok)ok=~crc32(events.get(),h.events*sizeof(Event),headerCrc(h))==h.crc;
  return ok;
}
// Validate before writing. Reading the events twice keeps the output sequential
// and avoids allocating an event array and a second copy of the embedded sound.
template<class Edit> bool rewriteStored(uint16_t id,Edit edit){
  char path[24];fileName(id,path);
  File source=LittleFS.open(path,"r");
  Header& h=loaded;
  if(!readHeader(source,h)||h.id!=id)return false;
  const size_t eventBytes=h.events*sizeof(Event);
  uint32_t original=headerCrc(h);
  edit(h);
  uint32_t revised=headerCrc(h);
  auto* bytes=reinterpret_cast<uint8_t*>(chunk);
  for(size_t left=eventBytes;left;){
    const size_t n=std::min(left,sizeof(chunk));
    if(source.read(bytes,n)!=n)return false;
    original=crc32(bytes,n,original);
    revised=crc32(bytes,n,revised);
    left-=n;
  }
  if(~original!=h.crc||!source.seek(sizeof(Header)))return false;
  h.crc=~revised;
  // The patch has its own checksum. A rename preserves it byte for byte,
  // while choosing a preset intentionally drops it.
  const size_t payload=(h.flags&kSoundPatch)?source.size()-sizeof(Header):eventBytes;
  return publishIdea(Publication::Replace,h,micros(),[&](File& out){
    for(size_t left=payload;left;){
      const size_t n=std::min(left,sizeof(chunk));
      if(source.read(bytes,n)!=n||out.write(bytes,n)!=n)return false;
      left-=n;
    }
    source.close();
    return true;
  });
}
// The index already shows the new sound; a failed write puts the stored one back.
bool applySoundEdit(){
  const uint16_t id=soundEdit.id;soundEdit.id=0;
  const int s=findIndex(id);if(s<0)return true;
  if(rewriteStored(id,[](Header& h){giveSound(h,soundEdit);}))return true;
  char path[24];fileName(id,path);
  if(readHeader(path,loaded)){ideas[s]=infoFor(loaded,false);++ideaRevision;}
  return false;
}
bool loadIdea(uint16_t id,Header& h){
  const int p=findPending(id);
  if(p>=0){
    h=pending[p].header;walk.begin(capture,pending[p].range,pending[p].closeAt);unsigned n=0;
    playback.reset(new(std::nothrow) Event[h.events]);
    if(!playback)return false;
    while(n<h.events&&walk.next(playback[n]))++n;
    h.events=uint16_t(n);return true;
  }
  return storage()&&loadStored(id,h,playback);
}
void wantFor(const Header& h){
  auto& want=SketchSetup::want();want=SketchSetup::Want{};
  if(h.flags&kSoundChoice)memcpy(&want.sound,h.soundChoice,sizeof(want.sound));
  else if(h.flags&kSoundPatch){
    want.sound.slot=h.id;want.sound.medium=SynthOutput::kIdeaSound;
    memcpy(&want.patch.signature,h.soundChoice,sizeof(want.patch.signature));want.patch.engine=h.instrument;
  }
  if(soundEdit.id==h.id){want.sound=soundEdit.choice;want.patch={};} // Given by the player, not yet written.
  if(h.setupFlags&kSetupContent){
    memcpy(want.content.tuning,h.tuningId,16);memcpy(want.content.layout,h.layoutId,16);memcpy(want.content.scale,h.scaleId,16);
    want.content.key=h.keyDegree;want.content.color=h.colorMode;want.content.lock=h.scaleLock;want.content.transpose=int16_t(setupTranspose(h.setupFlags,h.ji));want.hasContent=true;
  }
  if(h.ji&kJiRecorded){want.hasJi=true;want.jiOn=(h.ji&kJiOn)!=0;want.jiRatios=h.jiRatios;}
}
void releaseVoices(){
  for(unsigned v=0;v<SynthOutput::kSketchVoices;++v)if(voices[v].key!=0xff){SynthOutput::sketchOff(v);voices[v].key=0xff;}
  memset(ghostHeld,0,sizeof(ghostHeld));
}
void dispatch(const Event& e){
  const unsigned key=e.key;if(key>=kKeys)return;
  if(e.kind()==On){
    if(ghostHeld[key]<255)++ghostHeld[key];
    for(unsigned v=0;v<SynthOutput::kSketchVoices;++v)if(voices[v].key==0xff){
      if(SynthOutput::sketchOn(v,e.value/512.0,e.velocity?e.velocity:1,0,key,time_us_32()))voices[v].key=uint8_t(key);
      return;
    }
  }else if(e.kind()==Off){
    ghostHeld[key]=0;
    for(unsigned v=0;v<SynthOutput::kSketchVoices;++v)if(voices[v].key==key){SynthOutput::sketchOff(v);voices[v].key=0xff;}
  }else if(e.kind()==Pressure){
    for(unsigned v=0;v<SynthOutput::kSketchVoices;++v)if(voices[v].key==key)SynthOutput::sketchPressure(v,e.value);
  }
}
void ghost(uint32_t now){
  memset(levels,0,sizeof(levels));bool active=false;
  if(rippling){
    const uint32_t t=now-rippleAt;
    if(t>=kRippleMs)rippling=false;
    else{
      active=true;const int front=int(t*300/500)-20;const unsigned fade=(kRippleMs-t)*256/kRippleMs;
      for(unsigned i=0;i<kKeys;++i){const int d=int(LedDiagnostics::keyRadius(i))-front,a=d<0?-d:d;if(a<40)levels[i]=uint8_t(unsigned(40-a)*255/40*fade/256);}
    }
  }
  if(playing&&!preparing){
    active=true;
    const uint32_t t=restarting?0:now-startMs;
    for(unsigned i=0;i<kKeys;++i)if(ghostHeld[i]&&levels[i]<220)levels[i]=220;
    for(unsigned c=cursor,n=0;c<playbackCount&&n<32;++c,++n){
      const auto& e=playback[c];if(e.time()>t+kPreGlowMs)break;
      if(e.kind()!=On||e.key>=kKeys)continue;
      const unsigned ahead=e.time()>t?e.time()-t:0,level=(kPreGlowMs-ahead)*140/kPreGlowMs;
      if(levels[e.key]<level)levels[e.key]=uint8_t(level);
    }
  }
  if(active!=overlayOn||active){LedDiagnostics::setOverlay(active?levels:nullptr);overlayOn=active;}
}
}

namespace Sketchbook {
void begin(){
  capture.reset();defaultWords(adjectives,nouns);
  refreshFree();
  rng.state^=micros()*2654435761u;if(!rng.state)rng.state=1;
  if(storage()&&LittleFS.exists(kWordsPath)){
    File f=LittleFS.open(kWordsPath,"r");
    if(f&&f.size()<kWordsFileBytes){
      char* text=new(std::nothrow) char[kWordsFileBytes];
      if(text){const unsigned n=unsigned(f.read(reinterpret_cast<uint8_t*>(text),f.size()));
        WordList* lists=new(std::nothrow) WordList[2];
        if(lists&&parseWordsFile(text,n,lists[0],lists[1])){adjectives=lists[0];nouns=lists[1];}
        delete[] lists;delete[] text;}
    }
    f.close();
  }
  for(auto& v:voices)v.key=0xff;
  SynthOutput::setIdeaSounds({soundSize,readSound});
  MidiOutput::setKeyObserver(observe);
}
void serviceUrgent(){
  if(!playing||preparing)return;
  const uint32_t now=millis();
  if(restarting){if(int32_t(now-startMs)<0)return;restarting=false;cursor=0;}
  const uint32_t t=now-startMs;
  for(unsigned n=0;n<8&&playing&&cursor<playbackCount&&playback[cursor].time()<=t;++n)dispatch(playback[cursor++]);
  if(playing&&cursor>=playbackCount&&t>=playbackDuration){
    releaseVoices();
    if(loopPlayback){startMs=now+kLoopGapMs;restarting=true;}
    else playing=0;
  }
}
void service(){
  const uint32_t now=millis();
  SketchSetup::service(now);
  if(preparing&&!SketchSetup::loading(now)){preparing=false;startMs=millis();cursor=0;}
  if(!playing&&!menuHolds&&SketchSetup::held())SketchSetup::restore(now);
  if(!playing&&playback)playback.reset();
  if(!indexReady)scanStep();
  else if(requestedSave){
    // Keep the filesystem stack outside the menu. Explicit saves allow held keys.
    const int i=findPending(requestedSave);requestedSave=0;
    if(i>=0){
      if(!writable())ownNotice="Storage busy. Retry.";
      else if(writePending(unsigned(i)))ownNotice="Idea saved";
      else{pending[i].failures=3;++ideaRevision;ownNotice="Save failed";}
    }
  }
  else if(soundEdit.id&&writable()&&!applySoundEdit())ownNotice="Sound not saved";
  if(now-ledAt>=16||(!rippling&&!playing&&overlayOn)){ledAt=now;ghost(now);}
}
bool saveQuietIdea(uint32_t now){
  if(requestedSave||!pendingCount||!indexReady||elapsed(now,capture.lastEventMs())<kWriteQuietMs)return false;
  // One write per quiet visit. Bound retries on a persistently failing disk.
  for(unsigned i=0;i<pendingCount;++i){
    auto& p=pending[i];
    if((cardOpen&&p.header.id==card)||p.failures>=3)continue;
    if(p.failures&&now-p.failedAt<(p.failures==1?5000u:60000u))continue;
    if(!writePending(i)){++p.failures;p.failedAt=millis();++ideaRevision;}
    return true;
  }
  return false;
}
bool requestSave(uint16_t id){
  if(requestedSave||findPending(id)<0||(cardOpen&&card==id))return false;
  requestedSave=id;return true;
}
void setupChanged(){capture.clearTape();if(!preparing)stop();}
void soundStopped(){if(!preparing)stop();}
void standby(){
  stop();cardOpen=false;requestedSave=0;SketchSetup::reset();
  if(!indexReady)scanAll();
  // A failed write keeps the idea in RAM for a later attempt (USB standby).
  for(unsigned i=0;i<pendingCount;)if(!writePending(i)){pending[i++].failures=3;++ideaRevision;}
  if(soundEdit.id&&storage())applySoundEdit();
}
Keep keep(uint32_t now){
  if(!indexReady)scanAll();
  if(!storage())return Keep::Full;
  Range r=capture.phrase(0);
  if(r.empty())return Keep::Nothing;
  if(pendingCount>=kMaxPending)return Keep::Busy;
  if(ideaCount+pendingCount>=kMaxIdeas||!enoughSpace((pendingCount+1)*(sizeof(Header)+kIdeaEvents*sizeof(Event)+kSoundBytes)))return Keep::Full;
  if(cardOpen)cardClosed();
  Pending& p=pending[pendingCount];p=blankPending;
  p.range=r;p.closeAt=now;
  p.header.headerBytes=sizeof(Header);
  // An unknown version or a damaged header is absent from the index.
  // Bound the search even if a damaged directory contains extra files.
  for(unsigned tries=0;;++tries){
    if(tries>kMaxIdeas)return Keep::Full;
    if(!nextId)nextId=1;
    char path[24];fileName(nextId,path);
    if(findIndex(nextId)<0&&findPending(nextId)<0&&!LittleFS.exists(path))break;
    ++nextId;
  }
  p.header.id=nextId++;p.header.serial=nextSerial++;
  describeSetup(p.header);measure(p);
  if(!p.header.events)return Keep::Nothing;
  ++pendingCount;
  if(!chooseName(p.header,nullptr)){--pendingCount;collectNames(0);return Keep::Busy;}
  keepPatch(p);repin();card=p.header.id;cardOpen=true;rippleAt=now;rippling=true;ledAt=0;++ideaRevision;
  steps.begin(p.range.begin);
  return Keep::Kept;
}
bool reroll(int direction){
  const int i=findPending(card);if(!cardOpen||i<0)return false;
  char* name=pending[i].header.name;
  if(trailCard!=card){trailCard=card;trail.begin(name);}
  const bool forward=direction>=0;
  if(!trail.step(forward,name)){
    char before[kNameBytes];memcpy(before,name,kNameBytes);
    if(!chooseName(pending[i].header,before))return false;
    trail.extend(forward,name);
  }
  ++ideaRevision;return true;
}
bool earlier(){
  const int i=findPending(card);if(!cardOpen||i<0)return false;
  Pending& p=pending[i];uint32_t begin=steps.next(capture,p.range.begin);
  if(begin==p.range.begin)return false; // The latest phrase, with nothing before it.
  savedPending=p;p.range.begin=begin;measure(p);
  // Past the 1,536-event limit a phrase further back adds nothing: return to the latest.
  if(begin<savedPending.range.begin&&p.header.events==savedPending.header.events){
    begin=steps.first;
    if(begin==savedPending.range.begin){p=savedPending;return false;}
    p.range.begin=begin;measure(p);
  }
  steps.moved(begin);
  repin();if(cachedRollId==card)cachedRollId=0;++ideaRevision;return true;
}
bool earlierReturns(){const int i=findPending(card);return cardOpen&&i>=0&&steps.returns(capture,pending[i].range.begin);}
void cardClosed(){cardOpen=false;}
uint16_t cardId(){return cardOpen?card:0;}
bool ready(){return indexReady;}
unsigned count(){return ideaCount+pendingCount;}
uint32_t revision(){return ideaRevision;}
bool info(unsigned i,Info& out){
  if(i>=count())return false;
  // A later idea can reach disk while an older one waits to retry.
  if(!pendingCount){out=ideas[i];return true;}
  const uint8_t ref=nameOrder[i];
  if(ref&0x80){
    const auto& p=pending[ref&0x7f];
    out=infoFor(p.header,true);out.saveFailed=p.failures!=0;
  }else out=ideas[ref];
  return true;
}
int indexOf(uint16_t id){
  if(!pendingCount)return findIndex(id);
  const unsigned n=count();
  for(unsigned i=0;i<n;++i){
    const uint8_t ref=nameOrder[i];
    if((ref&0x80?pending[ref&0x7f].header.id:ideas[ref].id)==id)return int(i);
  }
  return -1;
}
bool roll(uint16_t id,Roll& out){
  const int p=findPending(id);
  if(p>=0){out=pending[p].roll;return true;}
  if(cachedRollId!=id){
    char path[24];fileName(id,path);
    if(!storage()||!readHeader(path,loaded))return false;
    cachedRoll.count=loaded.rollCount;memcpy(cachedRoll.notes,loaded.roll,sizeof(loaded.roll));cachedRollId=id;
  }
  out=cachedRoll;return true;
}
bool play(uint16_t id,bool loop,const SynthOutput::SoundChoice* sound){
  stop();
  playback.reset();
  if(!loadIdea(id,loaded)||!loaded.events){playback.reset();playbackCount=0;return false;}
  playbackCount=loaded.events;playbackDuration=loaded.durationMs;cursor=0;loopPlayback=loop;restarting=false;
  const uint32_t now=millis();wantFor(loaded);if(sound){SketchSetup::want().sound=*sound;SketchSetup::want().patch={};}SketchSetup::prepare(now);
  startMs=now;playing=id;preparing=SketchSetup::loading(now);return true;
}
void stop(){if(playing){playing=0;restarting=preparing=false;releaseVoices();}}
bool loading(){return playing&&preparing;}
void holdSetup(bool hold){menuHolds=hold;}
const char* takeNotice(){
  if(*ownNotice){const char* n=ownNotice;ownNotice="";return n;}
  return SketchSetup::takeNotice();
}
uint16_t playingId(){return playing;}
bool looping(){return loopPlayback;}
void setLooping(bool loop){loopPlayback=loop;}
uint32_t position(){if(!playing||preparing||restarting)return 0;const uint32_t t=millis()-startMs;return t>playbackDuration?playbackDuration:t;}
const char* recall(uint16_t id){
  Header& h=loaded;const int p=findPending(id);
  if(p>=0)h=pending[p].header;
  else{char path[24];fileName(id,path);if(!storage()||!readHeader(path,h))return "Idea not found";}
  const uint32_t now=millis();
  if(!SketchSetup::keepable(now))return "Synth busy. Retry."; // A load still reads the request.
  wantFor(h);return SketchSetup::keep(now);
}
// Ideas and words do not depend on the sound, so the Sketchbook's own sound preview does not block them.
bool writable(){return storage()&&PowerControl::storageAvailable();}
bool remove(uint16_t id){
  const int p=findPending(id),s=p<0?findIndex(id):-1;
  if(p<0&&(s<0||!writable()))return false; // Keys may be held: the player chose this write.
  if(playing==id)stop();
  if(soundEdit.id==id)soundEdit.id=0;
  if(p>=0){dropPending(unsigned(p));if(card==id)cardOpen=false;return true;}
  char path[24];fileName(id,path);
  if(!MainStorage::remove(path))return false;
  memmove(&ideas[s],&ideas[s+1],(ideaCount-s-1)*sizeof(ideas[0]));--ideaCount;
  if(pendingCount)collectNames(0);
  if(cachedRollId==id)cachedRollId=0;
  ++ideaRevision;refreshFree();
  return true;
}
bool rename(uint16_t id,const char* name){
  if(!validName(name))return false;
  for(unsigned i=0;i<ideaCount;++i)if(ideas[i].id!=id&&sameName(ideas[i].name,name))return false;
  for(unsigned i=0;i<pendingCount;++i)if(pending[i].header.id!=id&&sameName(pending[i].header.name,name))return false;
  const int p=findPending(id);
  if(p>=0){memset(pending[p].header.name,0,kNameBytes);strncpy(pending[p].header.name,name,kNameBytes-1);++ideaRevision;return true;}
  const int s=findIndex(id);if(s<0)return false;
  if(!rewriteStored(id,[&](Header& h){memset(h.name,0,kNameBytes);strncpy(h.name,name,kNameBytes-1);}))return false;
  memcpy(ideas[s].name,loaded.name,kNameBytes);++ideaRevision;return true;
}
bool sound(uint16_t id,SynthOutput::SoundChoice& out){
  out={};
  if(soundEdit.id==id){out=soundEdit.choice;return true;}
  const int p=findPending(id);const Header* h=&loaded;
  if(p>=0)h=&pending[p].header;
  else{char path[24];fileName(id,path);if(!storage()||!readHeader(path,loaded))return false;}
  if(!(h->flags&kSoundChoice))return false;
  memcpy(&out,h->soundChoice,sizeof(out));return bool(out);
}
bool setSound(uint16_t id,const SynthOutput::SoundChoice& choice,const char* name,uint8_t engine){
  const int p=findPending(id);
  if(!choice||(p<0&&findIndex(id)<0)||(soundEdit.id&&soundEdit.id!=id))return false;
  SoundEdit e;e.id=id;e.choice=choice;e.engine=engine;copyText(e.name,name?name:"",sizeof(e.name));
  if(p>=0){giveSound(pending[p].header,e);dropSound(pending[p]);++ideaRevision;return true;}
  soundEdit=e;
  // The list shows the new sound at once; the file follows from service().
  const int s=findIndex(id);copyText(ideas[s].sound,e.name[0]?e.name:engineName(MusicalSpi::Instrument(engine)),sizeof(ideas[s].sound));
  ideas[s].instrument=engine;ideas[s].patch=ideas[s].notesOnly=false;++ideaRevision;return true;
}
bool readEvents(uint16_t id,unsigned first,Event* out,unsigned capacity,unsigned& n,unsigned& total){
  n=0;total=0;const int p=findPending(id);
  if(p>=0){
    walk.begin(capture,pending[p].range,pending[p].closeAt);Event e;unsigned at=0;
    while(walk.next(e)){if(at>=first&&n<capacity)out[n++]=e;++at;}
    total=at;return true;
  }
  char path[24];fileName(id,path);
  if(!storage()||!readHeader(path,loaded))return false;
  total=loaded.events;if(first>=total)return true;
  const unsigned want=total-first<capacity?total-first:capacity;
  File f=LittleFS.open(path,"r");
  const bool ok=f&&f.seek(sizeof(Header)+first*sizeof(Event))&&f.read(reinterpret_cast<uint8_t*>(out),want*sizeof(Event))==want*sizeof(Event);
  f.close();if(ok)n=want;return ok;
}
const WordList& words(unsigned list){return list?nouns:adjectives;}
bool beginWords(){
  if(!stagedWords)stagedWords=new(std::nothrow) WordList[2];
  if(!stagedWords)return false;
  stagedWords[0].count=stagedWords[1].count=0;return true;
}
bool addWords(unsigned list,const char* text,unsigned n){
  if(!stagedWords||list>1)return false;
  unsigned i=0;
  while(i<n){
    while(i<n&&text[i]==' ')++i;
    const unsigned start=i;while(i<n&&text[i]!=' ')++i;
    if(i>start&&addWord(stagedWords[list],text+start,i-start)!=WordError::None)return false;
  }
  return true;
}
bool commitWords(){
  if(!stagedWords||!stagedWords[0].count||!stagedWords[1].count||!directory())return false;
  char* text=new(std::nothrow) char[kWordsFileBytes];if(!text)return false;
  const unsigned n=formatWordsFile(stagedWords[0],stagedWords[1],text,kWordsFileBytes);
  bool ok=n>0;
  if(ok)ok=MainStorage::publish(kWordsPath,kWordsTemporary,text,n);
  delete[] text;
  if(ok){adjectives=stagedWords[0];nouns=stagedWords[1];delete[] stagedWords;stagedWords=nullptr;refreshFree();}
  return ok;
}
uint32_t freeKiB(){return freeBytes/1024;}
void printIdeas(Stream& out){
  for(unsigned i=0;i<count();++i){Info e;if(!info(i,e))break;
    out.print("sketch_idea,id=");out.print(e.id);out.print(",name=");out.print(e.name);out.print(",ms=");out.print(e.durationMs);
    out.print(",events=");out.print(e.events);out.print(",sound=");out.print(e.sound);out.print(",tuning=");out.print(e.tuning);
    out.print(",own_sound=");out.print(e.patch?1:0);out.print(",pending=");out.println(e.pending?1:0);}
}
void tape(uint32_t now,Tape& out){buildTape(capture,now,out);}
uint32_t heard(){return capture.heard();}
void demo(uint32_t now){
  static const uint8_t notes[]={60,64,67,72,67,64,62,65,69,74,69,65};
  const uint32_t base=now-2400;
  for(unsigned i=0;i<sizeof(notes);++i){
    const uint32_t at=base+i*180;const uint16_t pitch=pitchQ9(notes[i]);const unsigned key=50+i;
    capture.on(at,key,70+i*4,&pitch,1);capture.pressure(at+60,key,20000);capture.off(at+160,key,30);
  }
}
void printStatus(Stream& out){
  out.print("sketch,ideas=");out.print(ideaCount);out.print(",pending=");out.print(pendingCount);
  out.print(",index_ready=");out.print(indexReady?1:0);out.print(",captured=");out.print(captured);
  out.print(",capture_head=");out.print(capture.head());out.print(",capture_dropped=");out.print(capture.dropped());
  out.print(",playing=");out.print(playing);out.print(",loading=");out.print(preparing?1:0);
  out.print(",setup_held=");out.print(SketchSetup::held()?1:0);out.print(",saves=");out.print(saves);out.print(",save_failures=");out.print(saveFailures);
  out.print(",save_us=");out.print(lastSaveUs);out.print(",save_max_us=");out.print(saveMaxUs);
  out.print(",adjectives=");out.print(adjectives.count);out.print(",nouns=");out.print(nouns.count);
  out.print(",free_kib=");out.print(freeKiB());
  out.print(",stack_free=");out.print(MainScheduler::stackFree());out.print(",stack_after_save=");out.println(stackAfterSave==~0u?0:stackAfterSave);
}
}
