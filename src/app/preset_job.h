static_assert(PresetCatalog::readable(LegacySounds::kVersion),"Files from before the sections still load");
// Included inside SynthOutput. File payload and bridge transfers advance in
// slices of up to 256 bytes; the storage owner publishes the catalog.
namespace {
uint32_t catalogMicros(){
#if defined(ARDUINO_ARCH_RP2040)
 return micros();
#else
 return millis()*1000;
#endif
}
constexpr uint32_t kLegacySelection=0x48505232;
struct StartupSelection {
 uint32_t magic=0x48505233;uint8_t medium=kFlashMedium,reserved=0;uint16_t slot=0;
 PresetCatalog::Identity id;uint32_t crc=0;
};
constexpr const char* selectionPath="/preset-startup.ref",*selectionTmp="/preset-startup.tmp";
bool readStartupSelection(StartupSelection& selected){
 File file=LittleFS.open(selectionPath,"r");
 if(!file)return false;
 constexpr unsigned prefix=offsetof(StartupSelection,id),legacySize=prefix+4;
 if(file.size()==legacySize){
  uint32_t crc;
  if(file.read(reinterpret_cast<uint8_t*>(&selected),prefix)!=prefix||selected.magic!=kLegacySelection||
     file.read(reinterpret_cast<uint8_t*>(&crc),4)!=4||crc!=~StartupPatch::checksum(&selected,prefix))return false;
  selected.id={};
 }else if(file.size()!=sizeof(selected)||file.read(reinterpret_cast<uint8_t*>(&selected),sizeof(selected))!=sizeof(selected)||
          selected.magic!=StartupSelection{}.magic||selected.crc!=~StartupPatch::checksum(&selected,offsetof(StartupSelection,crc)))return false;
 return selected.slot<PresetCatalog::kCapacity&&selected.medium>=1&&selected.medium<=2;
}
bool catalogBootRestore=false;
enum class Recall : uint8_t { Select, Preview, Restore, RestoreStored, Timing };
Recall catalogRecall=Recall::Select;
SoundChoice selectedChoice;
IdeaSounds ideaSounds,profileSounds;uint16_t catalogIdea=0; // The idea whose own sound is loading.
const IdeaSounds& ownSounds(uint16_t id){return id>=kProfileSounds?profileSounds:ideaSounds;}
SoundChoice previewChoice; // What the held audition's last preview loaded.
// What choosing that preview applies: what a selection of it would have.
char previewName[24]={};MusicalSpi::Instrument previewEngine;uint32_t previewSignature=0;
ThresholdStrike::Config previewVelocity;
Arpeggio::Config recalledPerformance; // The arpeggiator the last recall loaded.
char selectedName[24]={}; // selectedChoice's saved name.
MusicalSpi::Instrument selectedEngine;
uint32_t selectedSignature=0;MonoSynth::Config selectedGlide;
PresetJob catalogState;
// Enabled only by the muted serial benchmark. No timing work on the scanner
// or extra asset storage is needed for a recall.
struct PresetTiming {
 uint32_t started=0,open=0,read=0,verify=0,asset=0,assetStarted=0,resumeStarted=0;
 uint32_t audioRead=0,audioVerify=0;
 uint32_t ready=0,note=0,generation=0,ack=0,age=0;
 unsigned failedStep=0,audioPhase=0,audioError=0;
 bool active=false;
} presetTiming;
struct TimingSlice {
 uint32_t* total;
 uint32_t began;
 explicit TimingSlice(uint32_t& value):total(presetTiming.active?&value:nullptr),began(total?catalogMicros():0){}
 ~TimingSlice(){if(total)*total+=catalogMicros()-began;}
};
using CachedPresetName=PresetCatalog::Name;
CachedPresetName catalogLabels[PresetCatalog::kRows];
void cacheLabel(unsigned row,const PresetLabel& label){memcpy(catalogLabels[row].name,label.name,76);catalogLabels[row].engine=label.engine;catalogLabels[row].favorite=label.favorite;}

PresetCatalog::Directory catalogDirectory;
LibraryBrowser::Page catalogNames;
unsigned catalogCachedBase=PresetCatalog::kCapacity,catalogCachedMedium=kAnyMedium;
struct CatalogDisk {
 static constexpr unsigned kSoundPath=40;
 File open(const char* p,const char* mode){return *mode=='w'?MainStorage::create(p):LittleFS.open(p,mode);}
 bool exists(const char* p){return LittleFS.exists(p);}bool remove(const char* p){return MainStorage::remove(p);}bool rename(const char* a,const char* b){return MainStorage::rename(a,b);}
 bool ensure(unsigned id){
#if defined(ARDUINO_ARCH_RP2040)
  MainStorage::willWrite();
  char path[40];if(!LittleFS.exists("/preset-sounds")&&!LittleFS.mkdir("/preset-sounds"))return false;
  snprintf(path,sizeof(path),"/preset-sounds/%u",id/PresetCatalog::kPerEngine);if(!LittleFS.exists(path)&&!LittleFS.mkdir(path))return false;
  snprintf(path,sizeof(path),"/preset-sounds/%u/%u",id/PresetCatalog::kPerEngine,PresetCatalog::folder(id));if(!LittleFS.exists(path)&&!LittleFS.mkdir(path))return false;
#else
  (void)id;
#endif
  return true;
 }
 void sound(unsigned id,char* path,char* tmp,char* bak){snprintf(path,40,"/preset-sounds/%u/%u/%u.hbp",id/PresetCatalog::kPerEngine,PresetCatalog::folder(id),id%32);snprintf(tmp,40,"/preset-sounds/%u/%u/%u.tmp",id/PresetCatalog::kPerEngine,PresetCatalog::folder(id),id%32);snprintf(bak,40,"/preset-sounds/%u/%u/%u.bak",id/PresetCatalog::kPerEngine,PresetCatalog::folder(id),id%32);}
 void index(unsigned group,char* path,char* tmp,char* bak){snprintf(path,40,"/preset-catalog-%u.idx",group);snprintf(tmp,40,"/preset-catalog-%u.tmp",group);snprintf(bak,40,"/preset-catalog-%u.bak",group);}
 const char* identityRoot()const{return "/preset-sounds";}
 void journal(char* path,char* tmp){strcpy(path,"/preset-catalog.journal");strcpy(tmp,"/preset-catalog.intent");}
} catalogDisk;
PresetLabel catalogSavingLabel;
PresetCatalog::IdentityRecord catalogIdentity;
PresetCatalog::Identity catalogRequestedId;
unsigned catalogLookupFolder=0,catalogPrefix=0;
unsigned catalogDest=0;File catalogOut;char catalogDestPath[40];

// Shared favorites: one CRC-checked file in main flash for every engine and
// medium. Each sound label carries the same flag; this list is the quick folder.
// Read and written in place to keep the favorites file off core 0's stack.
constexpr uint32_t kLegacyFavoritesMagic=0x48504656,kFavoritesMagic=0x48504657;
struct FavoriteFile {uint32_t magic=kFavoritesMagic,count=0;PresetFavorite entries[kPresetFavorites];uint32_t crc=0;};
constexpr const char* favoritesPath="/preset-favorites.bin",*favoritesTmp="/preset-favorites.tmp";
FavoriteFile favorites;bool favoritesLoaded=false;
uint32_t favoritesCrc(const FavoriteFile& f){return StartupPatch::checksum(&f,offsetof(FavoriteFile,crc));}
void clearFavorites(){memset(static_cast<void*>(&favorites),0,sizeof(favorites));favorites.magic=kFavoritesMagic;}
void loadFavorites(){
 if(favoritesLoaded||!LittleFS.begin())return;favoritesLoaded=true;File file=LittleFS.open(favoritesPath,"r");
 constexpr unsigned prefix=offsetof(FavoriteFile,entries),entryBytes=offsetof(PresetFavorite,id);
 if(file&&file.size()==prefix+kPresetFavorites*entryBytes+4){
  clearFavorites();
  if(file.read(reinterpret_cast<uint8_t*>(&favorites),prefix)!=prefix||favorites.magic!=kLegacyFavoritesMagic||favorites.count>kPresetFavorites){clearFavorites();return;}
  uint32_t crc=StartupPatch::checksum(&favorites,prefix),stored;
  for(auto& entry:favorites.entries){
   if(file.read(reinterpret_cast<uint8_t*>(&entry),entryBytes)!=entryBytes){clearFavorites();return;}
   crc=StartupPatch::checksum(&entry,entryBytes,crc);
  }
  if(file.read(reinterpret_cast<uint8_t*>(&stored),4)!=4||stored!=crc)clearFavorites();
  return;
 }
 const bool ok=file&&file.size()==sizeof(favorites)&&file.read(reinterpret_cast<uint8_t*>(&favorites),sizeof(favorites))==sizeof(favorites)&&favorites.magic==kFavoritesMagic&&favorites.count<=kPresetFavorites&&favorites.crc==favoritesCrc(favorites);
 if(!ok)clearFavorites();
}
int favoriteIndex(unsigned medium,unsigned slot,const PresetCatalog::Identity& id){
 loadFavorites();
 int legacy=-1;
 for(unsigned i=0;i<favorites.count;++i){
  const auto& entry=favorites.entries[i];
  if(entry.medium!=medium)continue;
  if(id&&entry.id==id)return i;
  if(!entry.id&&entry.slot==slot)legacy=i;
 }
 return legacy;
}
bool saveFavorites(){
 favorites.magic=kFavoritesMagic;favorites.crc=favoritesCrc(favorites);if(!LittleFS.begin()){favoritesLoaded=false;return false;}
 MainStorage::remove(favoritesTmp);File f=MainStorage::create(favoritesTmp);const bool ok=f&&f.write(reinterpret_cast<const uint8_t*>(&favorites),sizeof(favorites))==sizeof(favorites);f.close();
 if(!ok||!MainStorage::rename(favoritesTmp,favoritesPath)){MainStorage::remove(favoritesTmp);favoritesLoaded=false;return false;}return true;
}
bool favoriteRoom(unsigned medium,unsigned slot,const PresetLabel& label,const PresetCatalog::Identity& id){return !label.favorite||favoriteIndex(medium,slot,id)>=0||favorites.count<kPresetFavorites;}
// After a sound is published or deleted, keep its entry in step with its label.
bool syncFavorite(unsigned medium,unsigned from,unsigned to,const PresetLabel* label,const PresetCatalog::Identity& id){
 int at=favoriteIndex(medium,from,id);
 if(!favoritesLoaded)return false;
 if(at<0&&to!=from)at=favoriteIndex(medium,to,id); // The references may already have been repaired.
 if(!label||!label->favorite){
  if(at<0)return true;for(unsigned i=at;i+1<favorites.count;++i)favorites.entries[i]=favorites.entries[i+1];memset(static_cast<void*>(&favorites.entries[--favorites.count]),0,sizeof(PresetFavorite));return saveFavorites();
 }
 PresetFavorite entry;entry.slot=to;entry.medium=medium;entry.engine=label->engine;memcpy(entry.name,label->name,sizeof(entry.name));entry.name[75]=0;entry.id=id;
 if(at>=0){if(!memcmp(&favorites.entries[at],&entry,sizeof(entry)))return true;favorites.entries[at]=entry;}
 else{if(favorites.count>=kPresetFavorites)return false;favorites.entries[favorites.count++]=entry;}
 return saveFavorites();
}

// The sound being loaded or saved, and its sections as the file holds them.
std::unique_ptr<SoundFile::Physical> catalogPhysical;std::unique_ptr<SoundFile::Wavetable> catalogWavetable;
std::unique_ptr<uint8_t[]> catalogBytes;
SoundFile::Sound& catalogSound(){return catalogWavetable?static_cast<SoundFile::Sound&>(*catalogWavetable):*catalogPhysical;}
AssetNames pickedNames,stagedNames; // Those a picker chose; the held sound's during a staged save.
bool stagedPerformanceSet=false;
Arpeggio::Config stagedPerformance;
bool stagedJiSet=false;DynamicTuning::SoundSettings stagedJi;
int stagedVelocity=-1;
bool catalogIsWavetable(){return PresetCatalog::engine(catalogState.slot)==WavetableSynth::kEngine;}
void dropCatalogSound(){catalogPhysical.reset();catalogWavetable.reset();catalogBytes.reset();}
bool allocateCatalogSound(){
 dropCatalogSound();
 if(catalogIsWavetable()){catalogWavetable.reset(new(std::nothrow) SoundFile::Wavetable);return bool(catalogWavetable);}
 catalogPhysical.reset(new(std::nothrow) SoundFile::Physical);return bool(catalogPhysical);
}
// A table or attack recording that is not on the board: play Basic Shapes and
// no recording instead, keeping the sound's own words in pendingFallback.
bool fallBackCatalogAssets(AudioUpdateProtocol::TableCheck mode){
 using namespace WavetableSynth;
 auto& p=catalogWavetable->patch;AssetFallback f;
#if defined(ARDUINO_ARCH_RP2040) || defined(HEXBOARD_PRESET_TEST_SD)
 const uint32_t table=tableCrc(p);
 if(table&&!AudioUpdate::checkWavetable(table,mode)){f.table=true;f.tableCrc=table;p.parameters[TableLow]=p.parameters[TableHigh]=0;}
 if(!AudioUpdate::checkWavetable(tableCrc(p),mode))return false;
 if(attackWords(p)&&!SampleStorage::select(attackWords(p),attackCrc(p),true)){
  f.attack=true;f.attackFrames=p.parameters[AttackFrames];f.attackCrc=attackCrc(p);f.attackShape=p.parameters[TransientShape];f.attackLevel=p.parameters[Transient];
  p.parameters[AttackFrames]=p.parameters[AttackCrcLow]=p.parameters[AttackCrcHigh]=0;
  if(option(TransientShape,p.parameters[TransientShape])==3){p.parameters[TransientShape]=optionValue(TransientShape,0);p.parameters[Transient]=0;}
 }
 if(!SampleStorage::select(attackWords(p),attackCrc(p),true))return false;
#else
 (void)mode;if(tableCrc(p)){f.table=true;f.tableCrc=tableCrc(p);p.parameters[TableLow]=p.parameters[TableHigh]=0;}
#endif
 if(!valid(p))return false;
 pendingFallback=f;return true;
}
uint8_t checkCatalogAssets(AudioUpdateProtocol::TableCheck mode){
 const auto& patch=catalogWavetable->patch;
#if defined(ARDUINO_ARCH_RP2040) || defined(HEXBOARD_PRESET_TEST_SD)
 if(!AudioUpdate::checkWavetable(WavetableSynth::tableCrc(patch),mode))return kTableUnavailable;
 if(!SampleStorage::select(WavetableSynth::attackWords(patch),WavetableSynth::attackCrc(patch),true))return kAttackUnavailable;
#else
 (void)mode;if(WavetableSynth::tableCrc(patch))return kTableUnavailable;
#endif
 return 0;
}
PresetCatalog::SoundHeader catalogHeader;
File catalogFile;
bool catalogExpected=false; // The player had the synth on when this job began.
constexpr unsigned kRestoreRetries=2;
unsigned catalogRetries=0;   // Of a restore whose table or attack did not check out.
bool catalogResume=false,catalogSuccess=true,catalogLocalSample=false,catalogReplace=true;
bool catalogWarmRecall=false,catalogEnginePrepared=false,catalogPcmReuse=false;
// Where a job stands. Each step runs in bounded slices of servicePresetJob().
namespace CatalogStep {enum : unsigned {Idle=0,Open=1,ReadNames=2,
 Checksum=3,Create=4,Write=5,                       // Saving.
 ReadHeader=6,Verify=7,LoadRecording=8,PrepareRecording=10, // Loading, from flash or on the card.
 AwaitEngine=12,RelabelFlash=13,RelabelCard=14,AwaitStagedPcm=15,AwaitRecall=16,FindIdentity=17,CheckReplacement=18};}
unsigned catalogStep=CatalogStep::Idle,catalogAt=0,catalogTotal=0;
uint32_t catalogCrc=~0u,catalogPcmCrc=~0u,catalogStarted=0;
char catalogPath[40],catalogTmp[40];
bool labelValid(const PresetLabel& p){return PresetCatalog::valid(p);}
void sealLabel(PresetLabel& p){PresetCatalog::seal(p);}
bool remoteAt(unsigned slot,unsigned op,unsigned offset,uint8_t* bytes,unsigned& n,uint32_t& result){
#if defined(ARDUINO_ARCH_RP2040) || defined(HEXBOARD_PRESET_TEST_SD)
 return AudioUpdate::presetFile(op,slot,offset,bytes,n,result);
#else
 (void)slot;(void)op;(void)offset;(void)bytes;(void)n;(void)result;return false;
#endif
}
bool remote(unsigned op,unsigned offset,uint8_t* bytes,unsigned& n,uint32_t& result){return remoteAt(catalogState.slot,op,offset,bytes,n,result);}
bool readDirectory(unsigned medium,unsigned slot){
 if(medium==kFlashMedium)return PresetCatalog::load(catalogDisk,slot/PresetCatalog::kPerEngine,catalogDirectory);
 for(unsigned at=0;at<sizeof(catalogDirectory);at+=256){
  unsigned n=256;uint32_t result=0;
  if(!remoteAt(slot,AudioUpdateProtocol::PresetDirectory,at,reinterpret_cast<uint8_t*>(&catalogDirectory)+at,n,result)||n!=256)return false;
 }
 for(const auto& folder:catalogDirectory.folders)if(!PresetCatalog::valid(folder))return false;
 return true;
}
bool slotOccupied(unsigned slot){return catalogDirectory.folders[PresetCatalog::folder(slot)].mask&(uint32_t(1)<<(slot%PresetCatalog::kRows));}
bool deleteCatalogSlot(unsigned medium,unsigned slot){
 if(medium==kCardMedium){unsigned n=0;uint32_t result=0;return remoteAt(slot,AudioUpdateProtocol::PresetDelete,0,nullptr,n,result);}
 char path[40],tmp[40],bak[40];catalogDisk.sound(slot,path,tmp,bak);
 return PresetCatalog::begin(catalogDisk,slot)&&(!LittleFS.exists(path)||MainStorage::remove(path))&&PresetCatalog::publish(catalogDisk,slot,catalogDirectory);
}
// Reads a stored sound's prefix, then what more(read) asks for, and closes it.
template<class More> bool readStored(unsigned medium,unsigned slot,PresetCatalog::SoundPrefix& prefix,More more){
 if(medium==kCardMedium){
  using namespace AudioUpdateProtocol;
  unsigned n=0;uint32_t size=0,result=0;
  if(!remoteAt(slot,PresetOpen,0,nullptr,n,size))return false;
  const auto read=[&](unsigned offset,uint8_t* bytes,unsigned count){
   unsigned length=count;uint32_t ignored=0;return remoteAt(slot,PresetRead,offset,bytes,length,ignored)&&length==count;
  };
  const bool ok=PresetCatalog::readPrefix(read,size,slot,prefix)&&more(read);
  n=0;
  return remoteAt(slot,PresetClose,0,nullptr,n,result)&&ok;
 }
 char path[40],tmp[40],bak[40];catalogDisk.sound(slot,path,tmp,bak);
 auto file=LittleFS.open(path,"r");if(!file)return false;
 const auto read=[&](unsigned offset,uint8_t* bytes,unsigned count){return file.seek(offset)&&file.read(bytes,count)==count;};
 return PresetCatalog::readPrefix(read,file.size(),slot,prefix)&&more(read);
}
bool readStoredPreset(unsigned medium,unsigned slot,PresetCatalog::SoundPrefix& prefix){return readStored(medium,slot,prefix,[](const auto&){return true;});}
void catalogClose(){if(catalogState.medium==kCardMedium){unsigned n=0;uint32_t result=0;remote(24,0,nullptr,n,result);}else{catalogFile.close();catalogOut.close();}}
bool catalogRead(unsigned offset,uint8_t* bytes,unsigned n){
 TimingSlice timer(presetTiming.read);
 if(catalogState.medium==kCardMedium){uint32_t result=0;const unsigned wanted=n;return remote(20,offset,bytes,n,result)&&n==wanted;}
 if(catalogState.medium==kIdeaSound)return ownSounds(catalogIdea).read(catalogIdea,offset,bytes,n);
 return catalogFile.seek(offset)&&catalogFile.read(bytes,n)==n;
}
bool catalogFromIdea(){return catalogState.medium==kIdeaSound;}
SoundChoice catalogChoice(){if(catalogFromIdea())return {catalogIdea,kIdeaSound,{}};return {catalogState.slot,catalogState.medium,catalogIdentity.id};}
PresetCatalog::Identity newCatalogIdentity(){
 PresetCatalog::Identity id;
#if defined(ARDUINO_ARCH_RP2040)
 for(auto& word:id.words)word=rp2040.hwrand32();
#else
 static uint32_t counter=0;
 id.words[3]=++counter;
#endif
 id.words[0]|=0x80000000u; // Separate persisted random IDs from legacy fingerprints.
 return id;
}
// Staged saves (actions 7 create, 8 replace) write the applied settings with a
// sample described here and streamed from USB; main's sample buffer is untouched.
SoundFile::Physical stagedHeld;std::unique_ptr<WavetableSynth::Patch> stagedWavetable;
MusicalSpi::Instrument stagedInstrument;
bool presetStaged=false,catalogStaged=false;uint32_t stagedUntil=0;SampleState stagedSample;
struct Audition {
 bool held=false,wasRunning=false,pcmOverwritten=false;
 unsigned sampler=0;
 SampleState sample;
 SamplerEdits samplerEdits;
 SoundChoice original;
 DynamicTuning::SoundSettings ji,storedJi; // The held sound's, as played and as stored, restored with it.
 // The player's arpeggiator and tempo: a preview plays with the sound's, as a selection would.
 Arpeggio::Config performance;
} audition;
static bool assetChange=false; // requestWavetableAssets: the audition is the editor's own.
// The arpeggiator a recall plays with, applied once keys and a held arpeggio are
// released. A selection always starts it afresh; for a preview or a restore the
// same settings leave a held arpeggio playing into the next sound.
void applyPerformance(const Arpeggio::Config& next,bool fresh=false){
 Arpeggio::Config now;if(!DeviceMenu::pendingPresetPerformance(now))now=Performance::config();
 bool same=!fresh;for(unsigned i=0;same&&i<Arpeggio::kWords;++i)same=Arpeggio::word(now,i)==Arpeggio::word(next,i);
 if(same)return;
 Performance::clear();DeviceMenu::deferPresetPerformance(next);
}
void catalogFinish(bool ok){
 if(!ok&&presetTiming.active)presetTiming.failedStep=catalogStep;
 catalogClose();dropCatalogSound();catalogStep=CatalogStep::Idle;catalogWarmRecall=false;
 if(!ok){if(!running)invalidateAudioEngine();catalogCachedBase=PresetCatalog::kCapacity;catalogNames={};}
 if(!ok&&!catalogState.error)catalogState.error=1;
 catalogState.elapsedMs=millis()-catalogStarted;catalogState.phase=ok?kPresetDone:kPresetFailed;catalogState.progress=ok?100:catalogState.progress;
 if(catalogState.action==kLoadPreset&&!assetChange)++soundReplaced; // A recall, whichever kind, put another sound in the engine.
 // What the recalled sound plays without: from its file, or kept with a held sound being restored.
 if(ok&&catalogState.action==kLoadPreset){
  const auto f=assetChange?pendingFallback:catalogRecall==Recall::Restore?stagedFallback:pendingFallback;
  if(assetChange||catalogRecall!=Recall::Timing){assetFallback=f;assetFallback.serial=soundReplaced;}
 }
 pendingFallback={};
 if(assetChange){if(ok)nameAssets(pickedNames);assetChange=false;audition={};stagedWavetable.reset();}
 if(catalogState.action==kLoadPreset&&!assetChange)previewChoice=ok&&catalogRecall==Recall::Preview?catalogChoice():SoundChoice{};
 if(previewChoice&&catalogRecall==Recall::Preview){
  previewEngine=instrument;previewSignature=patchSignature();
  snprintf(previewName,sizeof(previewName),"%s",catalogSavingLabel.name);
 }
 if(ok&&catalogState.action==kLoadPreset&&catalogRecall==Recall::Select){
  const bool stored=!catalogFromIdea(); // An idea's own sound is the player's now, but no preset.
  selectedChoice=stored?catalogChoice():SoundChoice{};selectedEngine=instrument;selectedSignature=patchSignature();selectedGlide=monoConfig;
  snprintf(selectedName,sizeof(selectedName),"%s",catalogSavingLabel.name);
  if(stored&&!catalogBootRestore)UserSettings::rememberSound(selectedChoice.medium,selectedChoice.slot,selectedChoice.id);
 }
 if(ok&&catalogRecall==Recall::Timing&&presetTiming.active)presetTiming.ready=catalogMicros()-presetTiming.started;
 if(catalogRecall==Recall::Restore||catalogRecall==Recall::RestoreStored){
  DeviceMenu::deferPresetVelocity(stagedHeld.velocity);
  // An asset change is the editor's own sound and leaves the arpeggiator alone.
  if(audition.held)applyPerformance(audition.performance);
 }
 // Key events that occurred during the load are deliberately not replayed.
 // Existing held MIDI keys retain their normal outgoing MIDI ownership.
 presetInputBlocked=false;presetEditDeadline=0;
 if(catalogBootRestore){catalogBootRestore=false;if(!ok){auto response=ThresholdStrike::config();const bool recalled=loadStartup(response);if(recalled)ThresholdStrike::useSoundEngine(response.engine.kind);requestStart(recalled?selectedInstrument():MusicalSpi::Instrument::Physical);}}
 // Refused, timed out or unreadable: start what is loaded rather than leave the player with silence.
 if(!ok&&catalogExpected&&!running&&!pending())recovery.loadFailed(millis());
 catalogExpected=false;
}
void catalogResumeSound(bool ok){
 catalogClose();catalogSuccess=ok;
 if(presetTiming.active)presetTiming.resumeStarted=catalogMicros();
 if(catalogResume||(ok&&catalogState.action==kLoadPreset)){
  presetWarm=true;
  const bool restoringSampler=ok&&catalogRecall==Recall::Restore&&instrument==MusicalSpi::Instrument::Sampler;
  if(!(restoringSampler?requestSamplerStart(audition.sampler,true):requestStart(selectedInstrument()))){catalogFinish(false);return;}
  if(catalogWarmRecall)pendingPresetStart=catalogEnginePrepared?PresetStart::Prepared:PresetStart::Retained;
  catalogStep=CatalogStep::AwaitEngine;catalogState.progress=95;
 }else catalogFinish(ok);
}
void catalogReject(){
 if(catalogResume&&!catalogEnginePrepared&&(catalogWarmRecall||catalogIsWavetable()))catalogResumeSound(false);
 else catalogFinish(false);
}
void setCatalogSlot(unsigned slot){
 catalogState.slot=slot;
 const unsigned base=PresetCatalog::base(slot);
 if(catalogCachedBase!=base||catalogCachedMedium!=catalogState.medium){for(auto& label:catalogLabels)label={};catalogNames={};}
 catalogCachedBase=base;catalogCachedMedium=catalogState.medium;
 catalogState.mask=catalogDirectory.folders[PresetCatalog::folder(slot)].mask;
 char unused[40];catalogDisk.sound(slot,catalogPath,catalogTmp,unused);
}
void findCatalogChoice(){
 catalogClose();
 if(!catalogRequestedId){catalogReject();return;}
 catalogStep=CatalogStep::FindIdentity;
}
void openCatalogChoice(){
 TimingSlice timer(presetTiming.open);
 if(!slotOccupied(catalogState.slot)){findCatalogChoice();return;}
 if(catalogState.medium==kCardMedium){
  unsigned n=0;uint32_t result=0;
  if(!remote(AudioUpdateProtocol::PresetOpen,0,nullptr,n,result)){findCatalogChoice();return;}
  catalogTotal=result;
 }else{
  catalogFile=LittleFS.open(catalogPath,"r");
  if(!catalogFile){findCatalogChoice();return;}
  catalogTotal=catalogFile.size();
 }
 catalogStep=CatalogStep::ReadHeader;
}
// Live sound <-> record. Loads and saves use these; a staged save also holds the
// live sound here while another sound is written, then restores it.
void captureRecord(SoundFile::Physical& r){
 modelState(r.values,r.routes);tiltState(r.tilt);modulationState(r.settings,r.modulation);r.matrix=physicalMatrix;controllerState(r.controllers);
 r.effects=fx;r.mono=monoConfig;r.velocity=ThresholdStrike::soundConfig();DeviceMenu::pendingPresetVelocity(r.velocity);
 r.sample=sampleInfo;r.sample.ready=false;if(!r.sample.enabled||r.values[21]>32767)r.sample={};
}
void restoreRecord(const SoundFile::Physical& r,bool velocity=true){
 clearKeys();instrument=MusicalSpi::Instrument::Physical;monoConfig=r.mono;fx=r.effects;
 memcpy(parameters,r.values,sizeof(parameters));memcpy(routes,r.routes,sizeof(routes));memcpy(tiltRoutes,r.tilt,sizeof(tiltRoutes));physicalMatrix=r.matrix;memcpy(modSettings,r.settings,sizeof(modSettings));memcpy(modRoutes,r.modulation,sizeof(modRoutes));memcpy(controllerRoutes,r.controllers,sizeof(controllerRoutes));
 // A model switch while keys are held must not reconfigure the Hall engine.
 // The OLED's existing deferred-response path applies it after release.
 if(velocity)DeviceMenu::deferPresetVelocity(r.velocity);
}
unsigned catalogPcmStart=0;
// Writes the record's sections into catalogBytes, for a file or an idea.
constexpr unsigned kIdeaPrefix=sizeof(PresetLabel)+sizeof(PresetCatalog::SoundHeader);
bool writeCatalogSections(unsigned frames,unsigned prefix=0){
 const auto write=[](uint8_t* out){return catalogWavetable?SoundFile::write(*catalogWavetable,out):SoundFile::write(*catalogPhysical,out);};
 catalogHeader={};catalogHeader.metadata=write(nullptr);catalogHeader.frames=frames;
 catalogBytes.reset(new(std::nothrow) uint8_t[prefix+catalogHeader.metadata]);if(!catalogBytes)return false;
 write(catalogBytes.get()+prefix);return true;
}
enum class CaptureTarget { Preset, Idea };
bool captureCatalog(CaptureTarget target){
 const bool durable=target==CaptureTarget::Preset;
 if(!allocateCatalogSound())return false;
 unsigned frames=0;
 if(catalogWavetable){
  auto& r=*catalogWavetable;r.patch=wavetable;r.effects=fx;r.mono=monoConfig;r.velocity=ThresholdStrike::soundConfig();DeviceMenu::pendingPresetVelocity(r.velocity);
  // Saved as it sounds: bypassed connections are left out.
  WavetableSynth::bakeBypass(r.patch,[&](unsigned t,unsigned s){return r.effects.routes[t][s];});
 }else captureRecord(*catalogPhysical);
 auto& sound=catalogSound();sound.performance=catalogStaged&&stagedPerformanceSet?stagedPerformance:Performance::config();
 sound.hasJi=!catalogStaged||stagedJiSet;if(sound.hasJi)sound.ji=catalogStaged?stagedJi:DynamicTuning::sound();
 if(catalogStaged&&stagedVelocity>=0)sound.velocity=ThresholdStrike::configForEngine(VelocityEngine(stagedVelocity));
 if(catalogWavetable){
  auto& r=*catalogWavetable;if(!r.valid())return false;
  if(durable){catalogState.error=checkCatalogAssets(AudioUpdateProtocol::TableCheck::Durable);if(catalogState.error)return false;}
  // Played without a missing asset: saved with its own words, so installing the asset restores it.
  if(!catalogStaged)restoreOwnAssets(r.patch);
  // With the names its assets go by, for a later notice if one goes missing.
  const AssetNames held=assetNames();
  if(held.tableCrc==WavetableSynth::tableCrc(r.patch)){r.names.tableCrc=held.tableCrc;memcpy(r.names.table,held.table,40);}
  if(held.attackCrc==WavetableSynth::attackCrc(r.patch)){r.names.attackCrc=held.attackCrc;memcpy(r.names.attack,held.attack,40);}
 }else{
  auto& sample=catalogPhysical->sample;
  if(catalogStaged){sample=stagedSample;sample.ready=sample.uploading=false;if(!sample.enabled||parameters[21]>32767)sample={};}
  frames=sample.length;if(!catalogPhysical->valid(frames))return false;
 }
 return writeCatalogSections(frames,durable?0:kIdeaPrefix);
}
void startCatalogWrite(){
 if(!favoriteRoom(catalogState.medium,catalogState.slot,catalogSavingLabel,catalogIdentity.id)){catalogState.error=4;catalogReject();return;}
 cacheLabel(catalogState.slot%PresetCatalog::kRows,catalogSavingLabel);
 if(!captureCatalog(CaptureTarget::Preset)){catalogResumeSound(false);return;}catalogCrc=~0u;catalogAt=0;catalogStep=CatalogStep::Checksum;return;
}
// The loaded record from catalogBytes, checked.
bool readCatalogSections(SoundFile::ReadMode mode=SoundFile::ReadMode::Play){
 const unsigned size=catalogHeader.metadata;const auto* bytes=catalogBytes.get();
 const auto read=[&](auto& sound){return catalogHeader.version==LegacySounds::kVersion?LegacySounds::read(bytes,size,sound):SoundFile::read(bytes,size,sound,mode);};
 if(catalogWavetable)return read(*catalogWavetable)&&catalogWavetable->valid();
 if(!read(*catalogPhysical))return false;
 if(catalogFromIdea())catalogHeader.frames=catalogPhysical->sample.length; // On the board, not in the idea.
 return catalogPhysical->valid(catalogHeader.frames);
}
void commitCatalog(){
 const auto& sound=catalogSound();
 DynamicTuning::recall(sound.ji);recalledPerformance=sound.performance;
 const bool recallVelocity=catalogRecall==Recall::Select||catalogRecall==Recall::Preview;
 // A preview plays as the selection would: its arpeggiator, tempo and the
 // steps and LFOs that follow the tempo. Restoring the audition gives back the player's.
 if(catalogRecall==Recall::Select||catalogRecall==Recall::Preview)applyPerformance(sound.performance,catalogRecall==Recall::Select);
 if(catalogRecall==Recall::Preview)previewVelocity=sound.velocity;
 if(catalogWavetable){
  const auto& r=*catalogWavetable;clearKeys();instrument=MusicalSpi::Instrument::Wavetable;
  wavetable=r.patch;fx=r.effects;monoConfig=r.mono;
  nameAssets(r.names); // Those it was saved with.
  if(recallVelocity)DeviceMenu::deferPresetVelocity(r.velocity);
  return;
 }
 restoreRecord(*catalogPhysical,recallVelocity);
 sampleInfo=catalogPhysical->sample;if(!sampleInfo.enabled||parameters[21]>32767)sampleInfo={};
 sampleReceived=sampleInfo.length;sampleExpectedCrc=sampleInfo.crc;sampleSync=0;sampleConfigPending=sampleLoopPending=true;
}
// CRC-32 of A||B from crc(A), crc(B) and B's length (zlib's GF(2) method), so a
// streamed sample's own checksum completes the file checksum before it arrives.
uint32_t gf2Times(const uint32_t* m,uint32_t v){uint32_t sum=0;for(unsigned i=0;v;v>>=1,++i)if(v&1)sum^=m[i];return sum;}
void gf2Square(uint32_t* square,const uint32_t* m){for(unsigned n=0;n<32;++n)square[n]=gf2Times(m,m[n]);}
uint32_t crcCombine(uint32_t a,uint32_t b,uint32_t length){
 if(!length)return a;uint32_t even[32],odd[32];odd[0]=0xedb88320u;for(unsigned n=1,row=1;n<32;++n,row<<=1)odd[n]=row;
 gf2Square(even,odd);gf2Square(odd,even);
 for(;;){gf2Square(even,odd);if(length&1)a=gf2Times(even,a);length>>=1;if(!length)break;gf2Square(odd,even);if(length&1)a=gf2Times(odd,a);length>>=1;if(!length)break;}
 return a^b;
}
bool prepareCatalogAudio(){
#if defined(ARDUINO_ARCH_RP2040)
 const unsigned target=unsigned(MusicalSpi::Instrument::Physical),voices=catalogPhysical->mono.mode()?1:8;
 if(!audioEngineResident||residentEngine!=target||residentVoices!=voices){
  // SD File buffers must not pin a heap fragment across the cold engine's
  // large contiguous delay-pool allocation. Reopen and revalidate afterward.
  if(catalogState.medium==kCardMedium){unsigned n=0;uint32_t result=0;if(!remote(24,0,nullptr,n,result))return false;}
  if(catalogWarmRecall){
   catalogEnginePrepared=AudioUpdate::warmEngine(target,0,switchPrepareUs);
   catalogWarmRecall=catalogEnginePrepared;
  }
  if(!catalogEnginePrepared){
   AudioUpdate::diagnostic("engine stop",Serial);
   AudioUpdate::diagnostic("charge off",Serial);BoardBringup::setDacReleased(true);AudioUpdate::diagnostic("engine physical-live",Serial);
  }
  audioEngineResident=true;residentEngine=target;residentVoices=voices;
  if(catalogState.medium==kCardMedium){unsigned n=0;uint32_t result=0;if(!remote(19,0,nullptr,n,result)||result!=catalogTotal)return false;}
 }
 presetWarmEngine=target;presetWarmVoices=voices;return true;
#else
 return false;
#endif
}
bool rememberCatalog(SoundChoice choice){
 if(running||!LittleFS.begin())return false;
 StartupSelection selected;selected.medium=choice.medium;selected.slot=choice.slot;selected.id=choice.id;
 selected.crc=~StartupPatch::checksum(&selected,offsetof(StartupSelection,crc));
 StartupSelection previous;
 if(readStartupSelection(previous)&&previous.magic==selected.magic&&previous.medium==selected.medium&&previous.slot==selected.slot&&previous.id==selected.id)return true;
 MainStorage::remove(selectionTmp);File file=MainStorage::create(selectionTmp);const bool ok=file&&file.write(reinterpret_cast<uint8_t*>(&selected),sizeof(selected))==sizeof(selected);file.close();
 if(!ok||!MainStorage::rename(selectionTmp,selectionPath)){MainStorage::remove(selectionTmp);return false;}return true;
}
// A save can use the existing same-slot relabel journal. Only a matching
// published identity and label can repair the index after a restart.
const char* relabelPath(unsigned medium);
bool favoriteJournal=false;
void commitWrite(){
 unsigned n=0;uint32_t result=0;bool ok;
 if(catalogState.medium==kCardMedium)ok=remote(23,0,nullptr,n,result);else{catalogFile.close();ok=MainStorage::rename(catalogTmp,catalogPath)&&PresetCatalog::publish(catalogDisk,catalogState.slot,catalogDirectory);}
 if(ok&&favoriteJournal){
  const unsigned slot=catalogState.slot,medium=catalogState.medium;
  if(!syncFavorite(medium,slot,slot,&catalogSavingLabel,catalogIdentity.id)||!MainStorage::remove(relabelPath(medium))){
   catalogState.error=kFavoritePending;
   catalogCachedBase=PresetCatalog::kCapacity;catalogNames={}; // Force recovery on the next browse.
  }
 }
 if(ok){catalogState.mask|=uint32_t(1)<<(catalogState.slot%PresetCatalog::kRows);auto& folder=catalogDirectory.folders[PresetCatalog::folder(catalogState.slot)];folder.mask=catalogState.mask;memcpy(folder.name,catalogSavingLabel.folder,sizeof(folder.name));PresetCatalog::seal(folder);}
 if(ok&&catalogState.action!=kUpdatePreset&&!catalogStaged)DynamicTuning::stored(catalogSound().ji);
 if(ok&&catalogState.action!=kUpdatePreset&&selectedChoice.matches(catalogChoice()))selectedChoice={};
 catalogResumeSound(ok);
}
// Loaded from its old file, the record goes back in today's format: the same
// label, identity and recording. The sound being played is left alone.
void updateStored(){
 catalogClose();sampleReadyOnAudio=false;if(catalogHeader.frames)invalidateAudioEngine();
 if(catalogHeader.version!=LegacySounds::kVersion){catalogResumeSound(true);return;}
 catalogSavingLabel.reserved=PresetCatalog::kIdentityVersion;sealLabel(catalogSavingLabel);
 if(!writeCatalogSections(catalogHeader.frames)){catalogReject();return;}
 catalogCrc=~0u;catalogAt=0;catalogStep=CatalogStep::Checksum;
}
void cacheCatalogStartup(){
 if(catalogState.action==kUpdatePreset){updateStored();return;}
 catalogClose();
 if(catalogRecall==Recall::Select&&!catalogBootRestore&&catalogSavingLabel.favorite&&favoriteIndex(catalogState.medium,catalogState.slot,catalogIdentity.id)>=0&&
    !syncFavorite(catalogState.medium,catalogState.slot,catalogState.slot,&catalogSavingLabel,catalogIdentity.id)){catalogReject();return;}
 commitCatalog();catalogState.progress=90;
 catalogResumeSound(true);
}
// One relabel intent per medium. The slot journal publishes a complete copy;
// this intent stays until the references and removal of the old slot are durable.
struct RelabelIntent {uint16_t from=0,to=0;uint32_t labelCrc=0;PresetCatalog::Identity id;uint32_t crc=0;};
const char* relabelPath(unsigned medium){return medium==kCardMedium?"/preset-relabel-sd.journal":"/preset-relabel-flash.journal";}
uint32_t relabelCrc(const RelabelIntent& intent){return ~StartupPatch::checksum(&intent,offsetof(RelabelIntent,crc));}
bool beginRelabel(unsigned medium,RelabelIntent intent){
 constexpr const char* temporary="/preset-relabel.tmp";
 if(!LittleFS.begin()||LittleFS.exists(relabelPath(medium)))return false;
 intent.crc=relabelCrc(intent);
 auto file=MainStorage::create(temporary);
 const bool written=file&&file.write(reinterpret_cast<const uint8_t*>(&intent),sizeof(intent))==sizeof(intent);
 file.close();
 return written&&MainStorage::rename(temporary,relabelPath(medium));
}
bool prepareFavoriteJournal(){
 const uint16_t slot=catalogState.slot;const unsigned medium=catalogState.medium;
 const int at=favoriteIndex(medium,slot,catalogIdentity.id);
 if(!favoritesLoaded)return false;
 favoriteJournal=catalogSavingLabel.favorite?(at<0||favorites.entries[at].slot!=slot||
   favorites.entries[at].id!=catalogIdentity.id||strncmp(favorites.entries[at].name,catalogSavingLabel.name,sizeof(catalogSavingLabel.name))):at>=0;
 return !favoriteJournal||beginRelabel(medium,{slot,slot,catalogSavingLabel.crc,catalogIdentity.id});
}
bool completeRelabel(unsigned medium,const RelabelIntent& intent,const PresetLabel& label){
 if(intent.id&&intent.from!=intent.to&&slotOccupied(intent.from)){
  PresetCatalog::SoundPrefix source;
  if(!readStoredPreset(medium,intent.from,source)||source.identity.id!=intent.id)return false;
 }
 if(!syncFavorite(medium,intent.from,intent.to,&label,intent.id))return false;
 StartupSelection selected;
 if(readStartupSelection(selected)&&selected.medium==medium&&
    (selected.id?selected.id==intent.id:selected.slot==intent.from)&&
    !rememberCatalog({intent.to,uint8_t(medium),intent.id}))return false;
 if(intent.from!=intent.to){
  if(slotOccupied(intent.from)&&!deleteCatalogSlot(medium,intent.from))return false;
  if(selectedChoice.matches({intent.from,uint8_t(medium),intent.id}))selectedChoice.slot=intent.to;
 }
 return MainStorage::remove(relabelPath(medium));
}
bool recoverRelabel(unsigned medium){
 if(!LittleFS.begin())return false;
 const char* path=relabelPath(medium);
 if(!LittleFS.exists(path))return true;
 RelabelIntent intent;
 auto file=LittleFS.open(path,"r");
 if(!file)return false;
 constexpr unsigned legacyPrefix=offsetof(RelabelIntent,id);
 if(file.size()==legacyPrefix+4){
  if(file.read(reinterpret_cast<uint8_t*>(&intent),legacyPrefix)!=legacyPrefix||
     file.read(reinterpret_cast<uint8_t*>(&intent.crc),4)!=4||
     intent.crc!=~StartupPatch::checksum(&intent,legacyPrefix))return false;
 }else if(file.size()!=sizeof(intent)||file.read(reinterpret_cast<uint8_t*>(&intent),sizeof(intent))!=sizeof(intent)||intent.crc!=relabelCrc(intent))return false;
 if(intent.from>=PresetCatalog::kCapacity||intent.to>=PresetCatalog::kCapacity||
    intent.from/PresetCatalog::kPerEngine!=intent.to/PresetCatalog::kPerEngine)return false;
 file.close();
 if(medium==kCardMedium){unsigned n=0;uint32_t result=0;if(!remoteAt(intent.from,AudioUpdateProtocol::PresetProbe,0,nullptr,n,result))return false;}
 else if(!PresetCatalog::recover(catalogDisk,catalogDirectory))return false;
 if(!readDirectory(medium,intent.to))return false;
 if(!slotOccupied(intent.to))return MainStorage::remove(path); // Copy was never published.
 PresetCatalog::SoundPrefix destination;
 if(!readStoredPreset(medium,intent.to,destination))return false;
 if(destination.label.crc!=intent.labelCrc||(intent.id&&destination.identity.id!=intent.id))return MainStorage::remove(path);
 return completeRelabel(medium,intent,destination.label);
}
void finishRelabel(bool ok){
 const unsigned from=catalogState.slot;catalogClose();
 if(ok){
  const RelabelIntent intent{uint16_t(from),uint16_t(catalogDest),catalogSavingLabel.crc,catalogIdentity.id};
  ok=completeRelabel(catalogState.medium,intent,catalogSavingLabel);
  if(ok)catalogState.slot=catalogDest;
 }
 // The next browse re-reads the directory and names for either folder.
 catalogCachedBase=PresetCatalog::kCapacity;catalogNames={};
 catalogResumeSound(ok);
}


}
PresetJob presetJobState(){auto state=catalogState;if(state.phase==kPresetWorking)state.elapsedMs=millis()-catalogStarted;state.awaiting=catalogStep==CatalogStep::AwaitStagedPcm;return state;}
PresetLabel presetLabel(unsigned slot){PresetLabel label;if(slot<PresetCatalog::kCapacity&&PresetCatalog::base(slot)==catalogCachedBase){const auto& cached=catalogLabels[slot%PresetCatalog::kRows];memcpy(label.name,cached.name,sizeof(label.name));label.engine=cached.engine;label.favorite=cached.favorite;memcpy(label.folder,catalogDirectory.folders[PresetCatalog::folder(slot)].name,sizeof(label.folder));sealLabel(label);}return label;}
unsigned presetFavoriteCount(){loadFavorites();return favorites.count;}
PresetFavorite presetFavorite(unsigned index){loadFavorites();return index<favorites.count?favorites.entries[index]:PresetFavorite{};}
PresetCatalog::Folder presetFolder(unsigned row){return row<PresetCatalog::kFolders?catalogDirectory.folders[row]:PresetCatalog::Folder{};}

static bool requestCatalog(unsigned action,unsigned slot,unsigned medium,const PresetLabel* label,bool replace,Recall recall,PresetCatalog::Identity id={}){
 if(action>kUpdatePreset||((action==kSaveStagedNew||action==kReplaceStaged)&&!presetStaged)||slot>=PresetCatalog::kCapacity||(medium>2&&medium!=kIdeaSound)||catalogState.phase==kPresetWorking||presetTiming.active||
    pending()||sampleInfo.uploading||attackUpload.active||advancedBusy())return false;
 const unsigned saveEngine=wavetableSelected()?WavetableSynth::kEngine:unsigned(MusicalSpi::Instrument::Physical);
 if((action==kReplacePreset||action==kSaveNewPreset||action==kSaveStagedNew||action==kReplaceStaged)&&(instrument==MusicalSpi::Instrument::Sampler||!label||!label->name[0]||slot/PresetCatalog::kPerEngine!=PresetCatalog::group(saveEngine)))return false;
 if(action==kRelabelPreset&&(!label||!label->name[0]))return false;
 if(action==kBrowsePresets&&catalogNames.total==32&&catalogNames.complete()&&catalogCachedBase==PresetCatalog::base(slot)&&(medium==kAnyMedium||medium==catalogCachedMedium)){
  catalogState={};catalogState.phase=kPresetDone;catalogState.action=kBrowsePresets;catalogState.slot=slot;catalogState.medium=catalogCachedMedium;catalogState.progress=100;catalogState.mask=catalogDirectory.folders[PresetCatalog::folder(slot)].mask;return true;
 }
 catalogRecall=recall;catalogReplace=replace;catalogStaged=action==kSaveStagedNew||action==kReplaceStaged;catalogState={};catalogState.phase=kPresetWorking;catalogState.action=action;catalogState.slot=slot;catalogState.medium=medium;
 catalogRequestedId=id;catalogIdentity={};catalogLookupFolder=0;
 catalogState.heapMin=0xffffffffu;catalogStarted=millis();catalogAt=0;catalogLocalSample=false;catalogPcmCrc=~0u;sampleReadyOnAudio=action!=kLoadPreset&&audioEngineResident&&sampleSync==~0u;catalogResume=running;catalogRetries=0;
 catalogExpected=recovery.expected(running,recall==Recall::Restore||recall==Recall::RestoreStored,audition.wasRunning);
 presetWarmEngine=unsigned(instrument);presetWarmVoices=wavetableSelected()?residentVoices:heldLimit(instrument);
 presetInputBlocked=true;catalogWarmRecall=catalogEnginePrepared=false;catalogStep=CatalogStep::Open;
#if defined(ARDUINO_ARCH_RP2040)
 if(action==kLoadPreset&&MusicalSpi::warmInstrument(instrument)&&playable()){
  const auto target=recall==Recall::Restore?stagedInstrument:MusicalSpi::Instrument(PresetCatalog::engine(slot));
  beginHandoff(target,target==MusicalSpi::Instrument::Sampler?audition.sampler:0,true);catalogStep=CatalogStep::AwaitRecall;
 }else
#endif
 if(running){panic();requestStop();}
 // A relabel keeps the stored sound's engine; flash and SD re-read it from the file.
 if(label){catalogSavingLabel=*label;catalogSavingLabel.engine=action==kRelabelPreset?PresetCatalog::engine(slot):saveEngine;catalogSavingLabel.reserved=PresetCatalog::kIdentityVersion;sealLabel(catalogSavingLabel);}
 return true;
}
void setIdeaSounds(const IdeaSounds& source){ideaSounds=source;}
void setProfileSounds(const IdeaSounds& source){profileSounds=source;}
static bool requestIdeaSound(uint16_t idea,Recall recall){
 uint8_t engine=0;
 const auto& sounds=ownSounds(idea);
 if(!sounds.size||!sounds.size(idea,engine)||!PresetCatalog::validEngine(engine))return false;
 // The slot only names the engine; the folder the menu shows keeps its rows.
 const uint32_t mask=catalogState.mask;
 if(!requestCatalog(kLoadPreset,PresetCatalog::group(engine)*PresetCatalog::kPerEngine,kIdeaSound,nullptr,true,recall))return false;
 catalogIdea=idea;catalogState.mask=mask;return true;
}
static_assert(sizeof(PresetLabel)+sizeof(PresetCatalog::SoundHeader)+SoundFile::kMaxBytes<=kIdeaSoundBytes,"An idea holds any sound");
std::unique_ptr<uint8_t[]> captureSound(unsigned& size){
 size=0;
 if(catalogState.phase==kPresetWorking||presetStaged||assetChange||sampleInfo.uploading||(instrument!=MusicalSpi::Instrument::Physical&&!wavetableSelected()))return {};
 const unsigned engine=wavetableSelected()?WavetableSynth::kEngine:unsigned(MusicalSpi::Instrument::Physical);
 const auto job=catalogState; // Callers read the last job's state.
 catalogState.slot=uint16_t(PresetCatalog::group(engine)*PresetCatalog::kPerEngine);catalogStaged=false;
 std::unique_ptr<uint8_t[]> bytes;
 if(captureCatalog(CaptureTarget::Idea)){
  catalogHeader.frames=0; // The recording is named by its length and CRC32.
  bytes=std::move(catalogBytes);
  catalogHeader.crc=~StartupPatch::checksum(bytes.get()+kIdeaPrefix,catalogHeader.metadata);
  auto& label=catalogSavingLabel;label={};label.engine=uint8_t(engine);snprintf(label.name,sizeof(label.name),"%s",loadedPresetName());sealLabel(label);
  memcpy(bytes.get(),&label,sizeof(label));memcpy(bytes.get()+sizeof(label),&catalogHeader,sizeof(catalogHeader));
  size=kIdeaPrefix+catalogHeader.metadata;
 }
 dropCatalogSound();catalogState=job;
 return bytes;
}
bool requestPresetJob(unsigned action,unsigned slot,unsigned medium,const PresetLabel* label,bool replace){
 return !audition.held&&requestCatalog(action,slot,medium,label,replace,Recall::Select);
}
bool requestPresetTiming(unsigned slot,unsigned medium){
#if defined(ARDUINO_ARCH_RP2040)
 if(presetTiming.active||!playable()||medium<1||medium>2||audition.held||!MusicalSpi::knownInstrument(PresetCatalog::engine(slot)))return false;
 const uint32_t began=catalogMicros();
 if(!requestCatalog(kLoadPreset,slot,medium,nullptr,true,Recall::Timing))return false;
 presetTiming={};presetTiming.started=began;presetTiming.active=true;
 return true;
#else
 (void)slot;(void)medium;return false;
#endif
}
SoundChoice selectedPreset(){
#if defined(ARDUINO_ARCH_RP2040)
 if(instrument==MusicalSpi::Instrument::Sampler&&running)return {uint16_t(SamplerLibrary::selected()),3};
#endif
 if(!selectedChoice||instrument!=selectedEngine)return {};
 return selectedSignature==patchSignature()?selectedChoice:SoundChoice{};
}
bool glideChanged(){return supportsMono(instrument)&&!(monoConfig==selectedGlide);}
const char* selectedPresetName(){const auto choice=selectedPreset();return choice&&choice.medium!=kSamplerMedium?selectedName:"";}
const char* loadedPresetName(){return selectedChoice&&instrument==selectedEngine?selectedName:"";}
bool auditionHeld(){return audition.held;}
bool restoringSamplerAudition(){return catalogState.phase==kPresetWorking&&catalogRecall==Recall::Restore;}
static bool beginAudition(){
 if(audition.held)return true;
 if(presetStaged||presetEditDeadline||catalogState.phase==kPresetWorking||pending()||advancedBusy()||sampleInfo.uploading)return false;
 if(wavetableSelected()){
  stagedWavetable.reset(new(std::nothrow) WavetableSynth::Patch(wavetable));if(!stagedWavetable)return false;
 }
 captureRecord(stagedHeld);stagedInstrument=instrument;audition.held=true;audition.wasRunning=running||faultStopped();audition.sample=sampleInfo;audition.ji=DynamicTuning::sound();audition.storedJi=DynamicTuning::storedSound();
 if(!DeviceMenu::pendingPresetPerformance(audition.performance))audition.performance=Performance::config();
 stagedFallback=fallbackActive()?assetFallback:AssetFallback{};
 if(instrument==MusicalSpi::Instrument::Physical&&
    stagedHeld.sample.length==audition.sample.length)audition.original=selectedPreset();
#if defined(ARDUINO_ARCH_RP2040)
 audition.sampler=SamplerLibrary::selected();audition.samplerEdits=samplerEdits;
#endif
 return true;
}
void releaseAudition(){audition={};stagedWavetable.reset();previewChoice={};}
SoundChoice previewedPreset(){return audition.held?previewChoice:SoundChoice{};}
// A table or attack chosen in the on-board editor: the sound is held as an
// audition and restored with the new asset words, so the change fades through
// a warm handoff like a recall and a missing asset leaves the sound as it was.
// It is the same sound, still in the editor: no new sound serial.
bool assetChanging(){return assetChange;}
bool requestWavetableAssets(uint32_t table,unsigned attackDescriptor,uint32_t attackCrc){
 using namespace WavetableSynth;
 if(!wavetableSelected()||!running||assetChange||audition.held||presetStaged||presetEditDeadline||catalogState.phase==kPresetWorking||pending()||advancedBusy()||sampleInfo.uploading||attackUpload.active)return false;
 // Choosing the missing asset again keeps playing without it; any other choice replaces it.
 AssetFallback f=fallbackActive()?assetFallback:AssetFallback{};const AssetFallback was=f;
 if(f.table&&table==f.tableCrc)table=tableCrc(wavetable);else f.table=false;
 if(f.attack&&attackDescriptor==f.attackFrames&&attackCrc==f.attackCrc){attackDescriptor=wavetable.parameters[AttackFrames];attackCrc=WavetableSynth::attackCrc(wavetable);}else f.attack=false;
 Patch next=wavetable;
 next.parameters[TableLow]=uint16_t(table);next.parameters[TableHigh]=uint16_t(table>>16);
 next.parameters[AttackFrames]=uint16_t(attackDescriptor);next.parameters[AttackCrcLow]=uint16_t(attackCrc);next.parameters[AttackCrcHigh]=uint16_t(attackCrc>>16);
 // A new recording plays as the custom attack; without one, a custom attack
 // falls back to the click. A recording held while a built-in plays stays unused.
 const bool newAttack=attackDescriptor!=wavetable.parameters[AttackFrames]||attackCrc!=WavetableSynth::attackCrc(wavetable);
 if(attackDescriptor&&newAttack)next.parameters[TransientShape]=optionValue(TransientShape,3);
 // A recording in place of a missing one plays at the level the sound had.
 if(was.attack&&!f.attack&&!next.parameters[Transient])next.parameters[Transient]=was.attackLevel;
 else if(option(TransientShape,next.parameters[TransientShape])==3)next.parameters[TransientShape]=optionValue(TransientShape,0);
 if(!valid(next)||!wavetableFits(next,fx))return false;
 if(!memcmp(next.parameters,wavetable.parameters,sizeof(next.parameters))){f.serial=soundReplaced;assetFallback=f;return true;}
 stagedWavetable.reset(new(std::nothrow) Patch(next));if(!stagedWavetable)return false;
 pendingFallback=f;
 // The picker's names for what it chose, from the rows it read.
 pickedNames=assetNames();
 {AssetName a;if(tableCrc(next)!=pickedNames.tableCrc){pickedNames.tableCrc=tableCrc(next);pickedNames.table[0]=0;if(cachedAssetName(1,tableCrc(next),0,a))memcpy(pickedNames.table,a.name,sizeof(a.name));}
  if(WavetableSynth::attackCrc(next)!=pickedNames.attackCrc){pickedNames.attackCrc=WavetableSynth::attackCrc(next);pickedNames.attack[0]=0;if(cachedAssetName(2,WavetableSynth::attackCrc(next),next.parameters[AttackFrames],a))memcpy(pickedNames.attack,a.name,sizeof(a.name));}}
 captureRecord(stagedHeld);stagedInstrument=instrument;audition.held=true;audition.wasRunning=running||faultStopped();audition.sample=sampleInfo;audition.ji=DynamicTuning::sound();audition.storedJi=DynamicTuning::storedSound();
 assetChange=true;
 if(!requestCatalog(kLoadPreset,PresetCatalog::group(kEngine)*PresetCatalog::kPerEngine,1,nullptr,true,Recall::Restore)){assetChange=false;releaseAudition();return false;}
 return true;
}
bool restoreAudition(){
 if(!audition.held)return false;
 if(audition.pcmOverwritten&&audition.original)
  return requestCatalog(kLoadPreset,audition.original.slot,audition.original.medium,nullptr,true,Recall::RestoreStored,audition.original.id);
 return requestCatalog(kLoadPreset,PresetCatalog::group(unsigned(stagedInstrument))*PresetCatalog::kPerEngine,1,nullptr,true,Recall::Restore);
}
bool requestPresetPreview(SoundChoice choice){
 const bool alreadyHeld=audition.held;
 if(!choice||!beginAudition())return false;
 previewChoice={};
 const bool started=choice.medium==kSamplerMedium?requestSamplerStart(choice.slot,true):choice.medium==kIdeaSound?requestIdeaSound(choice.slot,Recall::Preview):requestCatalog(kLoadPreset,choice.slot,choice.medium,nullptr,true,Recall::Preview,choice.id);
 if(!started&&!alreadyHeld)releaseAudition();
 return started;
}
bool requestPresetSelection(SoundChoice choice){
 if(choice.medium==kIdeaSound)return requestIdeaSound(choice.slot,Recall::Select);
 if(!choice||(choice.medium!=kSamplerMedium&&!MusicalSpi::knownInstrument(PresetCatalog::engine(choice.slot))))return false;
 return choice.medium==kSamplerMedium?requestSamplerStart(choice.slot,true):requestCatalog(kLoadPreset,choice.slot,choice.medium,nullptr,true,Recall::Select,choice.id);
}
bool confirmPresetPreview(SoundChoice choice){
 if(choice.medium==kSamplerMedium||!audition.held||!previewChoice||!previewChoice.matches(choice)||catalogState.phase==kPresetWorking||pending()||!playable()||
    instrument!=previewEngine||patchSignature()!=previewSignature)return false;
 // What a selection's recall applies beyond the sound already playing: the
 // preview already set its arpeggiator. Velocity waits for released keys, as after any recall.
 selectedChoice=previewChoice;selectedEngine=instrument;selectedSignature=previewSignature;selectedGlide=monoConfig;
 snprintf(selectedName,sizeof(selectedName),"%s",previewName);
 UserSettings::rememberSound(selectedChoice.medium,selectedChoice.slot,selectedChoice.id);
 DeviceMenu::deferPresetVelocity(previewVelocity);
 releaseAudition();
 return true;
}
const char* previewedPresetName(){return previewedPreset()?previewName:"";}
bool confirmSamplerPreview(SoundChoice choice){
#if defined(ARDUINO_ARCH_RP2040)
 if(choice.medium!=kSamplerMedium||!playable()||instrument!=MusicalSpi::Instrument::Sampler||SamplerLibrary::selected()!=choice.slot||!SamplerLibrary::confirmPreview())return false;
 SamplerLibrary::rememberSelection(choice.slot);
 return true;
#else
 (void)choice;
 return false;
#endif
}
bool readFlashPresetCatalog(unsigned id,uint8_t* bytes){return LittleFS.begin()&&LibraryQuery::native(catalogDisk,id,bytes);}
bool beginPresetStaging(){
 if(audition.held||presetStaged||running||pending()||catalogState.phase==kPresetWorking||sampleInfo.uploading||advancedBusy())return false;
 stagedWavetable.reset(new(std::nothrow) WavetableSynth::Patch(wavetable));if(!stagedWavetable)return false;
 stagedInstrument=instrument;
 captureRecord(stagedHeld);stagedNames=heldNames;presetStaged=true;presetInputBlocked=true;stagedUntil=millis()+30000;return true;
}
void endPresetStaging(){
 if(!presetStaged)return;if(catalogStep)catalogFinish(false);
 restoreRecord(stagedHeld);wavetable=*stagedWavetable;stagedWavetable.reset();instrument=stagedInstrument;heldNames=stagedNames;
 presetStaged=false;catalogStaged=false;presetInputBlocked=false;
}
bool presetStaging(){return presetStaged;}
bool requestStagedPreset(bool replace,unsigned slot,unsigned medium,const PresetLabel& label,const SampleState& sample,const Arpeggio::Config* performance,int velocity,const DynamicTuning::SoundSettings* ji){
 if(!presetStaged||(wavetableSelected()&&(sample.enabled||sample.length)))return false;
 stagedSample=sample;stagedPerformanceSet=performance!=nullptr;if(performance)stagedPerformance=*performance;stagedVelocity=velocity;stagedJiSet=ji!=nullptr;if(ji)stagedJi=*ji;
 stagedUntil=millis()+30000;return requestPresetJob(replace?kReplaceStaged:kSaveStagedNew,slot,medium,&label,replace);
}
bool writeStagedPcm(unsigned offset,const int16_t* values,unsigned count){
 if(catalogStep!=CatalogStep::AwaitStagedPcm||!count||count>128||catalogPcmStart+offset*2!=catalogAt||catalogAt+count*2>catalogTotal)return false;
 uint8_t bytes[256];for(unsigned i=0;i<count;++i){bytes[i*2]=uint8_t(values[i]);bytes[i*2+1]=uint8_t(uint16_t(values[i])>>8);}
 unsigned n=count*2;uint32_t result=0;const bool ok=catalogState.medium==kCardMedium?remote(22,catalogAt,bytes,n,result):(MainStorage::willWrite(),catalogFile.write(bytes,n)==n);
 if(!ok){catalogFinish(false);return false;}
 catalogPcmCrc=StartupPatch::checksum(bytes,count*2,catalogPcmCrc);catalogAt+=count*2;catalogState.progress=30+uint64_t(catalogAt)*60/catalogTotal;stagedUntil=millis()+30000;
 if(catalogAt==catalogTotal){if(~catalogPcmCrc!=catalogPhysical->sample.crc){catalogFinish(false);return false;}commitWrite();}
 return true;
}
void cancelPresetJob(){
 catalogFile.close();catalogOut.close();dropCatalogSound();catalogStep=CatalogStep::Idle;catalogWarmRecall=false;catalogState.phase=kPresetFailed;catalogBootRestore=false;presetInputBlocked=false;presetEditDeadline=0;sampleReadyOnAudio=false;
 startupSampler=false;
#if defined(ARDUINO_ARCH_RP2040)
 samplerPreference=-1;
#endif
}
bool restorePresetReference(){
 const auto& sound=UserSettings::get().sound;
 // The profile's own sound, if one was playing; its preset, if that cannot be read.
 if(const uint8_t profile=UserSettings::get().profileSound;profile&&requestIdeaSound(uint16_t(kProfileSounds+profile-1),Recall::Select)){catalogBootRestore=true;return true;}
 SoundChoice choice;
 if(sound.medium==UserSettings::Sound::Flash||sound.medium==UserSettings::Sound::Card)choice={sound.slot,sound.medium,sound.id};
 else if(sound.medium==UserSettings::Sound::Unset){
  StartupSelection previous;if(!LittleFS.begin()||!readStartupSelection(previous))return false;
  choice={previous.slot,previous.medium,previous.id};
 }else return false;
 if(!requestPresetSelection(choice))return false;catalogBootRestore=true;return true;
}
void servicePresetJob(){
 if(presetStaged&&int32_t(millis()-stagedUntil)>=0)endPresetStaging(); // Abandoned by its Web session.
 if(!catalogStep)return;const uint32_t started=catalogMicros();
#if defined(ARDUINO_ARCH_RP2040)
 // An idle-input frame uses the same SPI bus. Let it finish between file
 // slices instead of resetting it on every maintenance command.
 if(!running&&!pending()&&Joystick::busy())return;
 const uint32_t freeHeap=std::max(0,rp2040.getFreeHeap());catalogState.heapMin=std::min(catalogState.heapMin,freeHeap);
#endif
 auto run=[](){
  if(millis()-catalogStarted>45000){catalogFinish(false);return;}
#if defined(ARDUINO_ARCH_RP2040)
  if(catalogStep==CatalogStep::AwaitRecall){
   const uint32_t elapsed=time_us_32()-switchStartedUs;
   if(handoff==Handoff::Complete){
    switchHandoffUs=elapsed;switchPrepareUs=0;
    stop();catalogWarmRecall=true;
   }else if(handoff==Handoff::Rejected){
    handoff=Handoff::None;catalogFinish(false);return;
   }else if(running&&elapsed<250000)return;
   else{
    invalidateAudioEngine();
    if(running)requestStop();
   }
   catalogStep=CatalogStep::Open;return;
  }
#endif
  if(catalogStep==CatalogStep::Open){if(running||pending()||int32_t(millis()-presetLeaseUntil)<0)return;
   if(catalogRecall==Recall::Restore){
    if(stagedWavetable){
     // Staging waits for the start that resumes the engine. A synth that was off stays
     // off, so its table is selected now, or audio would refuse the next start.
     const bool retain=audition.wasRunning&&catalogWarmRecall&&audioEngineResident&&residentEngine==WavetableSynth::kEngine;
#if defined(ARDUINO_ARCH_RP2040) || defined(HEXBOARD_PRESET_TEST_SD)
     if(!AudioUpdate::checkWavetable(WavetableSynth::tableCrc(*stagedWavetable),retain?AudioUpdateProtocol::TableCheck::StageDurable:AudioUpdateProtocol::TableCheck::SelectDurable)){
      if(catalogRetries<kRestoreRetries){++catalogRetries;return;} // The player's sound was just playing: one lost reply is no reason to drop it.
      catalogState.error=kTableUnavailable;catalogReject();return;
     }
#endif
     if(!SampleStorage::select(WavetableSynth::attackWords(*stagedWavetable),WavetableSynth::attackCrc(*stagedWavetable))){
      if(catalogRetries<kRestoreRetries){++catalogRetries;return;}
      catalogState.error=kAttackUnavailable;catalogReject();return;
     }
     wavetable=*stagedWavetable;
    }
    sampleInfo=audition.sample;sampleReceived=sampleInfo.length;sampleExpectedCrc=sampleInfo.crc;
    restoreRecord(stagedHeld,false);instrument=stagedInstrument;DynamicTuning::recall(audition.storedJi,audition.ji);
    sampleReadyOnAudio=false;
    if(audition.wasRunning)catalogResumeSound(true);else{cancelRecovery();catalogFinish(true);} // Off, as the player had it.
    return;
   }
   if(catalogFromIdea()){
    uint8_t engine=0;catalogTotal=ownSounds(catalogIdea).size(catalogIdea,engine);
    if(!catalogTotal||engine!=PresetCatalog::engine(catalogState.slot)||!allocateCatalogSound()){catalogReject();return;}
    catalogStep=CatalogStep::ReadHeader;return;
   }
   const uint32_t indexAt=presetTiming.active?catalogMicros():0;
   unsigned n=0;uint32_t result=0;const auto requested=catalogState.medium;
   if(requested!=kFlashMedium&&recoverRelabel(2)&&remote(AudioUpdateProtocol::PresetProbe,0,nullptr,n,result))catalogState.medium=kCardMedium;
   else {if(requested==kCardMedium){catalogReject();return;}catalogState.medium=kFlashMedium;if(!recoverRelabel(1)||!PresetCatalog::recover(catalogDisk,catalogDirectory)){catalogReject();return;}}
   // Recovering an interrupted move may have advanced the startup reference
   // after the boot recall was queued. The new slot is in the same engine group.
   if(catalogBootRestore&&UserSettings::get().sound.medium==UserSettings::Sound::Unset){
    StartupSelection selected;if(!readStartupSelection(selected)){catalogReject();return;}catalogState.slot=selected.slot;catalogRequestedId=selected.id;
   }
   if(!readDirectory(catalogState.medium,catalogState.slot)){catalogReject();return;}
   if(presetTiming.active)presetTiming.open+=catalogMicros()-indexAt;
   if(catalogState.action==kSaveNewPreset||catalogState.action==kSaveStagedNew){
    const int f=PresetCatalog::findFolder(catalogDirectory,catalogSavingLabel.folder);
    const int row=f<0?-1:PresetCatalog::vacant(catalogDirectory.folders[f].mask);
    if(row<0){catalogState.error=f<0?3:2;catalogReject();return;}
    catalogState.slot=catalogState.slot/PresetCatalog::kPerEngine*PresetCatalog::kPerEngine+f*PresetCatalog::kRows+row;
   }
   setCatalogSlot(catalogState.slot);
   if(catalogState.action==kRelabelPreset){ // Rename, move or (un)favorite without loading the sound.
    const unsigned from=catalogState.slot;const auto& source=catalogDirectory.folders[PresetCatalog::folder(from)];catalogDest=from;
    if(!slotOccupied(from)){catalogFinish(false);return;}
    if(strcmp(source.name,catalogSavingLabel.folder)){
     const int f=PresetCatalog::findFolder(catalogDirectory,catalogSavingLabel.folder),row=f<0?-1:PresetCatalog::vacant(catalogDirectory.folders[f].mask);
     if(row<0){catalogState.error=f<0?3:2;catalogFinish(false);return;}
     catalogDest=from/PresetCatalog::kPerEngine*PresetCatalog::kPerEngine+f*PresetCatalog::kRows+row;
    }
    PresetCatalog::SoundPrefix old;
    if(!readStoredPreset(catalogState.medium,from,old)){catalogFinish(false);return;}
    catalogIdentity=old.identity;
    if(!favoriteRoom(catalogState.medium,from,catalogSavingLabel,catalogIdentity.id)){catalogState.error=4;catalogFinish(false);return;}
    catalogSavingLabel.engine=old.label.engine;sealLabel(catalogSavingLabel);
    if(!beginRelabel(catalogState.medium,{uint16_t(from),uint16_t(catalogDest),catalogSavingLabel.crc,catalogIdentity.id})){catalogFinish(false);return;}
    if(catalogState.medium==kCardMedium){
     PresetCatalog::SoundPrefix prefix{catalogSavingLabel,catalogIdentity,{}};
     n=PresetCatalog::prefixSize(catalogSavingLabel);
     if(!remote(AudioUpdateProtocol::PresetRelabel,catalogDest,reinterpret_cast<uint8_t*>(&prefix),n,result)){catalogFinish(false);return;}
     catalogStep=CatalogStep::RelabelCard;return;
    }
    catalogFile=LittleFS.open(catalogPath,"r");catalogTotal=catalogFile.size();
    char unused[40];
    catalogDisk.sound(catalogDest,catalogDestPath,catalogTmp,unused);
    if(!catalogFile||catalogTotal<sizeof(PresetLabel)||(catalogDest!=from&&LittleFS.exists(catalogDestPath))||
       !PresetCatalog::begin(catalogDisk,catalogDest)){catalogFinish(false);return;}
    MainStorage::remove(catalogTmp);catalogOut=MainStorage::create(catalogTmp);
    if(!catalogOut||catalogOut.write(reinterpret_cast<const uint8_t*>(&catalogSavingLabel),sizeof(PresetLabel))!=sizeof(PresetLabel)||
       catalogOut.write(reinterpret_cast<const uint8_t*>(&catalogIdentity),sizeof(catalogIdentity))!=sizeof(catalogIdentity)){catalogFinish(false);return;}
    catalogAt=PresetCatalog::prefixSize(old.label);catalogStep=CatalogStep::RelabelFlash;return;
   }
   if(catalogState.action==kBrowsePresets||catalogState.action==kRefreshPresets){catalogStep=CatalogStep::ReadNames;catalogNames={};catalogNames.reset(32);return;}
   if(catalogState.action==kDeletePreset){
    PresetCatalog::SoundPrefix old;
    if(slotOccupied(catalogState.slot)&&readStoredPreset(catalogState.medium,catalogState.slot,old))catalogIdentity=old.identity;
    StartupSelection selected;
    if(readStartupSelection(selected)&&!selected.id&&selected.medium==catalogState.medium&&selected.slot==catalogState.slot&&
       !(catalogIdentity.id?rememberCatalog(catalogChoice()):MainStorage::remove(selectionPath))){catalogReject();return;}
    bool ok=deleteCatalogSlot(catalogState.medium,catalogState.slot);
    if(ok)ok=syncFavorite(catalogState.medium,catalogState.slot,catalogState.slot,nullptr,catalogIdentity.id);
    if(ok){
     if(selectedChoice.matches(catalogChoice()))selectedChoice={};
     catalogState.mask&=~(uint32_t(1)<<(catalogState.slot%PresetCatalog::kRows));catalogLabels[catalogState.slot%PresetCatalog::kRows]={};auto& folder=catalogDirectory.folders[PresetCatalog::folder(catalogState.slot)];folder.mask=catalogState.mask;PresetCatalog::seal(folder);
    }catalogResumeSound(ok);return;
   }
   if(catalogState.action==kReplacePreset||catalogState.action==kSaveNewPreset||catalogStaged){
    auto& folder=catalogDirectory.folders[PresetCatalog::folder(catalogState.slot)];
    if((folder.mask&&strcmp(folder.name,catalogSavingLabel.folder))||(!catalogReplace&&(catalogState.mask&(uint32_t(1)<<(catalogState.slot%PresetCatalog::kRows))))){catalogReject();return;}
    if(slotOccupied(catalogState.slot)){
     if(!allocateCatalogSound()){catalogReject();return;}
     openCatalogChoice();return;
    }
    catalogIdentity=PresetCatalog::record(newCatalogIdentity());
    startCatalogWrite();return;
   }
   if(!allocateCatalogSound()){catalogReject();return;}
   openCatalogChoice();return;
  }
  if(catalogStep==CatalogStep::ReadNames){ // Index only: never read sample PCM while browsing.
   const int pending=catalogNames.next();if(pending<0){catalogResumeSound(true);return;}const unsigned next=pending;
   if(catalogState.medium==kCardMedium){
    const unsigned count=std::min(3u,PresetCatalog::kRows-next),wanted=count*sizeof(CachedPresetName);unsigned n=wanted;uint32_t result=0;
    if(!remote(32,next,reinterpret_cast<uint8_t*>(catalogLabels+next),n,result)||n!=wanted){catalogFinish(false);return;}
    for(unsigned row=next;row<next+count;++row)catalogNames.publish(row);catalogState.progress=(next+count)*90/PresetCatalog::kRows;return;
   }
   const unsigned row=next,slot=catalogCachedBase+row;catalogState.progress=(row+1)*90/PresetCatalog::kRows;
   if(!(catalogState.mask&(uint32_t(1)<<row))){catalogLabels[row]={};catalogNames.publish(row);return;}
   PresetLabel label;bool ok=false;
   if(catalogState.medium==kCardMedium){auto selected=catalogState.slot;catalogState.slot=slot;unsigned n=0;uint32_t result=0;ok=remote(19,0,nullptr,n,result)&&catalogRead(0,reinterpret_cast<uint8_t*>(&label),sizeof(label));catalogClose();catalogState.slot=selected;}
   else {char path[40],tmp[40],bak[40];catalogDisk.sound(slot,path,tmp,bak);File f=LittleFS.open(path,"r");ok=f&&f.read(reinterpret_cast<uint8_t*>(&label),sizeof(label))==sizeof(label);}
   if(!ok||!labelValid(label)){label={};snprintf(label.name,sizeof(label.name),"Preset %u",slot+1);}cacheLabel(row,label);catalogNames.publish(row);return;
  }
  if(catalogStep==CatalogStep::Checksum){ // Incremental checksum, including active PCM only.
   const unsigned metadata=catalogHeader.metadata,total=metadata;
   const unsigned n=std::min(256u,total-catalogAt);const unsigned m=catalogAt<metadata?std::min(n,metadata-catalogAt):0;
   if(m)catalogCrc=StartupPatch::checksum(catalogBytes.get()+catalogAt,m,catalogCrc);
   catalogAt+=n;catalogState.progress=5+catalogAt*20/total;
   if(catalogAt==total){catalogHeader.crc=catalogHeader.frames?crcCombine(~catalogCrc,catalogPhysical->sample.crc,catalogHeader.frames*2):~catalogCrc;catalogStep=CatalogStep::Create;}return;
  }
  if(catalogStep==CatalogStep::Create){
   if(!prepareFavoriteJournal()){catalogReject();return;}
   catalogPrefix=PresetCatalog::prefixSize(catalogSavingLabel);
   catalogTotal=catalogPrefix+sizeof(catalogHeader)+catalogHeader.metadata+catalogHeader.frames*2;unsigned n=0;uint32_t result=0;
   // An unindexed destination may belong to newer firmware.
   const bool replacing=catalogReplace&&catalogState.action!=kSaveNewPreset&&catalogState.action!=kSaveStagedNew&&slotOccupied(catalogState.slot);
   if(catalogState.medium==kCardMedium){uint8_t replace=replacing;n=1;if(!remote(21,catalogTotal,&replace,n,result)){catalogReject();return;}}
   else {if((!replacing&&LittleFS.exists(catalogPath))||!PresetCatalog::begin(catalogDisk,catalogState.slot)){catalogReject();return;}MainStorage::remove(catalogTmp);catalogFile=MainStorage::create(catalogTmp);if(!catalogFile){catalogReject();return;}}
   catalogAt=0;catalogPcmStart=catalogPrefix+sizeof(catalogHeader)+catalogHeader.metadata;catalogStep=CatalogStep::Write;return;
  }
  if(catalogStep==CatalogStep::Write){
   uint8_t bytes[256];unsigned n=std::min(256u,(catalogStaged&&catalogHeader.frames?catalogPcmStart:catalogTotal)-catalogAt);
   // Copy across segment boundaries without building a full preset in SRAM.
   const unsigned ends[]={sizeof(PresetLabel),catalogPrefix,catalogPrefix+unsigned(sizeof(catalogHeader)),catalogPcmStart,catalogTotal};
   const uint8_t* parts[]={reinterpret_cast<uint8_t*>(&catalogSavingLabel),reinterpret_cast<uint8_t*>(&catalogIdentity),reinterpret_cast<uint8_t*>(&catalogHeader),catalogBytes.get(),nullptr};
   for(unsigned i=0,left=n,at=catalogAt,out=0;i<5&&left;++i){const unsigned base=i?ends[i-1]:0;if(at>=ends[i])continue;const unsigned count=std::min(left,ends[i]-at);if(!parts[i]){const auto& sample=catalogPhysical->sample;if(!SampleStorage::read(sample.length,sample.crc,at-base,bytes+out,count)){catalogReject();return;}}else memcpy(bytes+out,parts[i]+at-base,count);left-=count;out+=count;at+=count;}
   const unsigned sentBytes=n;uint32_t result=0;bool ok=catalogState.medium==kCardMedium?remote(22,catalogAt,bytes,n,result):(MainStorage::willWrite(),catalogFile.write(bytes,n)==n);
   if(!ok){catalogReject();return;}catalogAt+=sentBytes;catalogState.progress=25+catalogAt*65/catalogTotal;
   if(catalogStaged&&catalogHeader.frames&&catalogAt==catalogPcmStart){catalogPcmCrc=~0u;catalogStep=CatalogStep::AwaitStagedPcm;stagedUntil=millis()+30000;return;} // Await streamed PCM.
   if(catalogAt==catalogTotal)commitWrite();return;
  }
  if(catalogStep==CatalogStep::ReadHeader){
   PresetCatalog::SoundPrefix prefix;
   const uint32_t readBefore=presetTiming.read,began=presetTiming.active?catalogMicros():0;
   const bool valid=PresetCatalog::readPrefix(catalogRead,catalogTotal,catalogState.slot,prefix)&&
                    (!catalogRequestedId||catalogRequestedId==prefix.identity.id);
   if(presetTiming.active)presetTiming.verify+=(catalogMicros()-began)-(presetTiming.read-readBefore);
   if(!valid){findCatalogChoice();return;}
   const bool replacing=catalogState.action==kReplacePreset||catalogState.action==kReplaceStaged;
   if(!replacing)catalogSavingLabel=prefix.label;
   catalogIdentity=prefix.identity;catalogHeader=prefix.sound;
   catalogPrefix=PresetCatalog::prefixSize(prefix.label);
   if(!catalogHeader.metadata||catalogHeader.metadata>SoundFile::kMaxBytes||catalogHeader.frames>(catalogIsWavetable()?0:SampleProtocol::kFrames)){catalogReject();return;}
   catalogBytes.reset(new(std::nothrow) uint8_t[catalogHeader.metadata]);if(!catalogBytes){catalogReject();return;}
   if(replacing){catalogAt=0;catalogStep=CatalogStep::CheckReplacement;return;}
   if(!catalogFromIdea())cacheLabel(catalogState.slot%PresetCatalog::kRows,catalogSavingLabel);
   if(catalogRecall==Recall::Preview&&catalogHeader.frames&&audition.sample.length&&!audition.original){catalogState.error=kPreviewNeedsPcm;catalogReject();return;}
#if defined(ARDUINO_ARCH_RP2040)
   catalogLocalSample=catalogState.medium==kCardMedium&&catalogHeader.frames>0;
#endif
   catalogAt=0;catalogCrc=~0u;catalogStep=CatalogStep::Verify;return;
  }
  if(catalogStep==CatalogStep::CheckReplacement){
   // Read only metadata, one transport slice at a time. Never touch the
   // recording, live sound or index until the destination is understood.
   const unsigned n=std::min<unsigned>(256u,catalogHeader.metadata-catalogAt);
   if(!catalogRead(catalogPrefix+sizeof(catalogHeader)+catalogAt,catalogBytes.get()+catalogAt,n)){catalogReject();return;}
   catalogAt+=n;
   if(catalogAt<catalogHeader.metadata)return;
   if(!readCatalogSections(SoundFile::ReadMode::Replace)){catalogReject();return;}
   catalogClose();startCatalogWrite();return;
  }
  if(catalogStep==CatalogStep::Verify){ // Verify the complete file before changing live state/PCM.
   const unsigned metadata=catalogHeader.metadata,total=metadata+(catalogLocalSample?0:catalogHeader.frames*2);
   uint8_t bytes[256];const unsigned n=std::min(256u,total-catalogAt);
   if(!catalogRead(catalogPrefix+sizeof(catalogHeader)+catalogAt,bytes,n)){catalogReject();return;}
   {
    TimingSlice verify(presetTiming.verify);
    catalogCrc=StartupPatch::checksum(bytes,n,catalogCrc);
    if(catalogAt<metadata)memcpy(catalogBytes.get()+catalogAt,bytes,std::min(n,metadata-catalogAt));
   }
   catalogAt+=n;catalogState.progress=5+catalogAt*(catalogLocalSample?10:40)/total;
   if(catalogAt==total){
    if((!catalogLocalSample&&~catalogCrc!=catalogHeader.crc)||!readCatalogSections()){catalogReject();return;}
    if(catalogWavetable){
     if(catalogState.action==kUpdatePreset){updateStored();return;}
     const bool retainBank=catalogWarmRecall&&audioEngineResident&&residentEngine==WavetableSynth::kEngine;
     const auto check=retainBank?AudioUpdateProtocol::TableCheck::StageDurable:AudioUpdateProtocol::TableCheck::SelectDurable;
#if defined(ARDUINO_ARCH_RP2040)
     const uint32_t began=time_us_32();
#endif
     uint8_t unavailable;
     pendingFallback={};
     {TimingSlice asset(presetTiming.asset);unavailable=checkCatalogAssets(check);if(unavailable&&fallBackCatalogAssets(check))unavailable=0;}
#if defined(ARDUINO_ARCH_RP2040)
     if(catalogWarmRecall)switchPrepareUs=time_us_32()-began;
#endif
     if(unavailable){catalogState.error=unavailable;catalogReject();return;}
     cacheCatalogStartup();return;
    }
    if(catalogRecall==Recall::RestoreStored&&(catalogHeader.frames!=audition.sample.length||
       catalogPhysical->sample.crc!=audition.sample.crc)){catalogReject();return;}
    if(catalogLocalSample){
#if defined(ARDUINO_ARCH_RP2040)
     if(!prepareCatalogAudio()){catalogFinish(false);return;}
     uint32_t args[3]={catalogPhysical->sample.crc,catalogHeader.frames,~catalogCrc};unsigned n=sizeof(args);uint32_t result=0;
     if(presetTiming.active)presetTiming.assetStarted=catalogMicros();
     if(!remote(26,catalogPrefix+sizeof(catalogHeader)+catalogHeader.metadata,reinterpret_cast<uint8_t*>(args),n,result)){catalogFinish(false);return;}
     if(audition.held)audition.pcmOverwritten=true;
     catalogStep=CatalogStep::PrepareRecording;return;
#endif
    }
    catalogAt=0;catalogStep=CatalogStep::LoadRecording;
   }return;
  }
  if(catalogStep==CatalogStep::PrepareRecording){
   uint8_t progress[10];unsigned n=0;uint32_t result=0;
   const bool ok=remote(AudioUpdateProtocol::PresetPrepared,0,progress,n,result)&&n==sizeof(progress);
   if(presetTiming.active&&ok){presetTiming.audioPhase=result;presetTiming.audioError=progress[9];}
   if(!ok||result>2||!result){catalogFinish(false);return;}
   catalogState.progress=15+progress[0]*30/100;
   if(result==2){
    if(presetTiming.active){
     presetTiming.asset+=catalogMicros()-presetTiming.assetStarted;
     memcpy(&presetTiming.audioRead,progress+1,4);memcpy(&presetTiming.audioVerify,progress+5,4);
    }
    // Audio already verified the full payload and the sample CRC, and owns
    // the playable PCM. Only the flash path needs to transfer sample bytes.
    sampleReadyOnAudio=true;cacheCatalogStartup();
   }return;
  }
  if(catalogStep==CatalogStep::LoadRecording){
   const unsigned total=catalogHeader.frames*2;
   if(catalogFromIdea()&&total){
    const auto& sample=catalogPhysical->sample;
    if(!SampleStorage::select(sample.length,sample.crc)){catalogState.error=kRecordingUnavailable;catalogReject();return;}
#if defined(ARDUINO_ARCH_RP2040)
    if(!prepareCatalogAudio()){catalogFinish(false);return;}
    sampleReadyOnAudio=true;
#endif
    cacheCatalogStartup();return;
   }
   if(catalogAt<total){
    if(audition.held)audition.pcmOverwritten=true;
    if(catalogAt==0){
     catalogPcmReuse=false;
#if defined(ARDUINO_ARCH_RP2040)
     catalogPcmReuse=SampleStorage::select(catalogHeader.frames,catalogPhysical->sample.crc);
#endif
     if(!catalogPcmReuse&&!SampleStorage::begin(catalogHeader.frames,catalogPhysical->sample.crc)){catalogFinish(false);return;}
    }
    uint8_t bytes[256];const unsigned n=std::min(256u,total-catalogAt);
    if(!catalogRead(catalogPrefix+sizeof(catalogHeader)+catalogHeader.metadata+catalogAt,bytes,n)||(!catalogPcmReuse&&!SampleStorage::write(catalogAt,bytes,n))){sampleInfo={};catalogFinish(false);return;}
    {TimingSlice verify(presetTiming.verify);catalogPcmCrc=StartupPatch::checksum(bytes,n,catalogPcmCrc);}
    catalogAt+=n;catalogState.progress=45+catalogAt*40/total;return;
   }
   if(total&&(~catalogPcmCrc!=catalogPhysical->sample.crc||(!catalogPcmReuse&&!SampleStorage::commit()))){sampleInfo={};catalogFinish(false);return;}
#if defined(ARDUINO_ARCH_RP2040)
   if(total&&catalogState.medium==kFlashMedium){
    const auto& sample=catalogPhysical->sample;
    if(!SampleStorage::select(sample.length,sample.crc)||!prepareCatalogAudio()){catalogFinish(false);return;}
    sampleReadyOnAudio=true;
   }
#endif
   cacheCatalogStartup();return;
  }
  if(catalogStep==CatalogStep::RelabelFlash){ // Flash relabel: copy the file behind its new label.
   uint8_t bytes[256];const unsigned n=std::min(256u,catalogTotal-catalogAt);
   if(n){MainStorage::willWrite();if(!catalogFile.seek(catalogAt)||catalogFile.read(bytes,n)!=n||catalogOut.write(bytes,n)!=n){catalogFinish(false);return;}catalogAt+=n;catalogState.progress=5+catalogAt*80/catalogTotal;return;}
   catalogFile.close();catalogOut.close();
   finishRelabel(MainStorage::rename(catalogTmp,catalogDestPath)&&PresetCatalog::publish(catalogDisk,catalogDest,catalogDirectory));return;
  }
  if(catalogStep==CatalogStep::RelabelCard){ // SD relabel runs locally on audio; poll its bounded copy.
   uint8_t progress[1];unsigned n=0;uint32_t result=0;
   if(!remote(39,0,progress,n,result)||!result||result>2){catalogFinish(false);return;}
   catalogState.progress=5+(n?progress[0]:0)*80/100;if(result==2)finishRelabel(true);return;
  }
  if(catalogStep==CatalogStep::AwaitEngine){
#if defined(ARDUINO_ARCH_RP2040)
   if(pending())return;
   if(!active()){catalogFinish(false);return;}
   if(!playable())return;
   if(catalogRecall==Recall::Restore&&instrument==MusicalSpi::Instrument::Sampler){
    if(SamplerLibrary::selected()!=audition.sampler){catalogFinish(false);return;}
    for(unsigned id=0;id<=Sampler::kLastSamplerParameter;++id)if(audition.samplerEdits.mask&(uint32_t(1)<<id))setSamplerParameter(id,audition.samplerEdits.values[id]);
   }
#else
   pendingAction=0;
#endif
   catalogFinish(catalogSuccess);
  }
  if(catalogStep==CatalogStep::FindIdentity){
   if(catalogLookupFolder>=PresetCatalog::kFolders){catalogReject();return;}
   const unsigned folder=catalogLookupFolder++,mask=catalogDirectory.folders[folder].mask;
   if(!mask)return;
   const unsigned first=catalogState.slot/PresetCatalog::kPerEngine*PresetCatalog::kPerEngine+folder*PresetCatalog::kRows;
   uint32_t found=PresetCatalog::kCapacity;
   if(catalogState.medium==kCardMedium){
    auto id=catalogRequestedId;unsigned n=sizeof(id);
    if(!remoteAt(first,AudioUpdateProtocol::kPresetFindIdentity,0,reinterpret_cast<uint8_t*>(&id),n,found)){catalogReject();return;}
   }else found=PresetCatalog::findIdentity(catalogDisk,first,mask,catalogRequestedId);
   if(found>=first&&found<first+PresetCatalog::kRows){setCatalogSlot(found);openCatalogChoice();}
  }
 };
 for(unsigned slice=0;slice<8&&catalogStep&&catalogMicros()-started<2000;++slice)run();catalogState.maxSliceUs=std::max(catalogState.maxSliceUs,uint32_t(catalogMicros()-started));
}
// A stored Wavetable sound's table and attack words and its names, without
// loading it.
bool storedAssets(unsigned slot,unsigned medium,StoredAssets& out){
 out={};
 if(slot>=PresetCatalog::kCapacity||PresetCatalog::engine(slot)!=WavetableSynth::kEngine||(medium!=kFlashMedium&&medium!=kCardMedium)||running||pending()||catalogState.phase==kPresetWorking||presetStaged)return false;
 PresetCatalog::SoundPrefix prefix;
 return readStored(medium,slot,prefix,[&](const auto& read){
  const unsigned start=PresetCatalog::prefixSize(prefix.label)+sizeof(PresetCatalog::SoundHeader);
  const auto take=[&](unsigned offset,void* to,unsigned size){return read(start+offset,static_cast<uint8_t*>(to),size);};
  unsigned words=0,names=0,size=0;
  if(prefix.sound.version==LegacySounds::kVersion){words=4;names=LegacySounds::namesAt(prefix.sound.metadata);}
  else{
   const auto header=[&](unsigned offset,uint8_t* to,unsigned n){return take(offset,to,n);};
   if(!SoundFile::find(header,prefix.sound.metadata,SoundFile::Tag::Parameters,words,size))return false;
   if(SoundFile::find(header,prefix.sound.metadata,SoundFile::Tag::AssetNames,names,size)&&(size!=sizeof(out.names)||!take(names,&out.names,size)))return false;
   names=0;
  }
  uint16_t table[2],attack[3];
  if(!take(words+2*WavetableSynth::TableLow,table,4)||!take(words+2*WavetableSynth::AttackFrames,attack,6))return false;
  out.tableCrc=table[0]|uint32_t(table[1])<<16;out.attackFrames=attack[0];out.attackCrc=attack[1]|uint32_t(attack[2])<<16;
  if(names){LegacySounds::WavetableAssetNames n;if(take(names,&n,sizeof(n)))LegacySounds::copyNames(n,out.names);}
  return true;
 });
}
