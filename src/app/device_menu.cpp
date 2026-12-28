#include "load_feedback.h"
#include "../content/browser.h"
#include "device_menu.h"
#include "sound_notice.h"
#include "../config/hardware.h"
#include "../config/version.h"

#include "joystick.h"
#include "performance_controls.h"
#include "joystick_calibration.h"
#include "synth_output.h"
#include "sampler_library.h"
#include "preset_browser.h"
#include "menu_navigation.h"
#include "menu_display.h"
#include "sound_editor.h"
#include "key_controls.h"
#include "device_calibration.h"
#include "../calibration/calibration.h"
#include "../scanner/hall_scanner.h"
#include "led_diagnostics.h"
#include "led_power.h"
#include "board_bringup.h"
#include "midi_output.h"
#include "midi_in.h"
#include "note_sources.h"
#include "performance.h"
#include "threshold_strike.h"
#include "web_control.h"
#include "profiles.h"
#include "sketchbook.h"
#include "power_control.h"
#include "battery_policy.h"
#include "user_settings.h"
#include "motion.h"
#include "dynamic_tuning.h"
#include "note_display.h"
#include "activity.h"
#include "alerts.h"
#include "../update/battery_status.h"
#include <Arduino.h>
#include <string.h>
#include <algorithm>
#include <memory>
#include <new>
namespace {
MenuNavigation::State navigation;
// Rows above a content list's items: Scale has Transpose, Key and Scale Lock; Tuning
// has the Dynamic JI switch, and its settings while it is on.
unsigned contentOffset(){return navigation.category==3?unsigned(MenuNavigation::ScaleRow::Count):navigation.category==2?(DynamicTuning::enabled()?2:1):0;}
bool dynamicJiRow(unsigned row){return navigation.category==2&&row<contentOffset();}
void setDynamicJi(bool on){
  UserSettings::set(&UserSettings::Values::dynamicJi, on);
  DynamicTuning::configure(on);
}
void rememberJoystick() {
  UserSettings::set(&UserSettings::Values::deadzone, navigation.deadzone);
}
void setPreferredLights(bool enabled) {
  LedDiagnostics::setLightsOn(enabled);
  UserSettings::set(&UserSettings::Values::lights, enabled);
}
void setPreferredUsbMidi(bool on) {
  MidiOutput::setUsb(on);
  UserSettings::set(&UserSettings::Values::usbMidi, on);
}
void setPreferredTrsMidi(bool on) {
  MidiOutput::setTrs(on);
  UserSettings::set(&UserSettings::Values::trsMidiOff, !on);
}
MenuDisplay::Scene scene;
// On-board sound editor (LunaWave and SkyBow). It edits the sound that is
// playing, so every value comes from SynthOutput and every change goes through it.
MenuDisplay::Art editorArt;
uint8_t editorView=0;
uint32_t editorSerial=0;
struct EditorHost final : SoundEditor::Host {
  SoundEditor::Engine engine() override{return SynthOutput::selectedInstrument()==MusicalSpi::Instrument::Physical?SoundEditor::Engine::SkyBow:SoundEditor::Engine::LunaWave;}
  uint32_t bow(unsigned id) override{return SynthOutput::stringsWord(id);}
  bool setBow(unsigned id,uint32_t value) override{return SynthOutput::setStringsWord(id,value);}
  const PhysicalMatrix::Patch& bowMatrix() override{return SynthOutput::matrixState();}
  bool setBowMatrix(const PhysicalMatrix::Patch& matrix) override{return SynthOutput::editMatrix(matrix);}
  // The Sample exciter plays a recording Sync put on the board; here it is only switched in and out.
  unsigned bowSample() override{return SynthOutput::stringsSample();}
  bool setBowSample(bool on) override{return SynthOutput::setStringsSample(on);}
  uint32_t word(unsigned id) override{return SynthOutput::storedWord(id);}
  bool edit(unsigned id,uint32_t value) override{return SynthOutput::advancedEdit(id,value);}
  bool route(unsigned slot,unsigned key,int32_t depth) override{return SynthOutput::advancedRoute(slot,key,depth);}
  unsigned routes() override{return (SynthOutput::wavetableWordCount()-WavetableSynth::kEdits)/2;}
  bool setFx(unsigned row,unsigned column,uint16_t value) override{
    // Volume Steps following the shared tempo: its Tempo row sets that tempo,
    // or the clock would put the old one back. A MIDI clock owns it while followed.
    if(row==SynthOutput::kStepTempoRow&&column==SynthOutput::kStepTempoColumn&&Performance::config().values[Arpeggio::VolumeSync]){
      auto c=Performance::config();if(Performance::status().external)return false;
      c.values[Arpeggio::Bpm10]=SynthOutput::stepTempoBpm10(value);
      if(c.values[Arpeggio::Bpm10]!=Performance::config().values[Arpeggio::Bpm10]){if(!Performance::configure(c))return false;UserSettings::rememberArp(c);}
      value=SynthOutput::stepTempoWord(c.values[Arpeggio::Bpm10]);
    }
    return SynthOutput::editFxValue(row,column,value);
  }
  bool setFxRoute(unsigned target,unsigned source,int32_t depth) override{return SynthOutput::editFxRoute(target,source,depth);}
  bool setFxOrder(const uint8_t* order) override{return SynthOutput::editFxOrder(order);}
  const MusicalSpi::FxRack& rack() override{return SynthOutput::fxState();}
  bool setRack(const MusicalSpi::FxRack& rack) override{return SynthOutput::applyFx(rack);}
  bool budgetRejected() override{return SynthOutput::takeBudgetRejection();}
  unsigned load() override{return engine()==SoundEditor::Engine::SkyBow?SynthOutput::stringsLoad():SynthOutput::wavetableLoad();}
  SoundEditor::Sources sources() override{
    SoundEditor::Sources in;const auto key=SynthOutput::expression();const auto& controls=PerformanceControls::state();
    in.held=key.held;in.key=key.key;in.velocity=key.velocity/127.f;in.pressure=key.pressure/65535.f;in.release=key.release/127.f;
    if(key.key!=16383){
      const float pitchLog=float(double(key.logPitchQ24)/MusicalSpi::kPitchScale-MusicalSpi::kLog2A4Hz);
      in.keyTracking=WavetableSynth::keyTracking(pitchLog);
    }
    int16_t x=0,y=0;SynthOutput::tilt(x,y);in.tiltX=x/32767.f;in.tiltY=y/32767.f;
    in.pedal=controls.config.pedal==PerformanceControls::Expression?controls.expression/65535.f:0;
    return in;
  }
  const char* name() override{return SynthOutput::loadedPresetName();}
  bool frame(unsigned index,int8_t* samples) override{return SynthOutput::tableShape(index,samples);}
  bool attackShape(uint8_t* peaks) override{return SynthOutput::attackShape(peaks);}
  uint32_t random() override{static uint32_t seed=0;if(!seed)seed=micros()|1u;seed^=seed<<13;seed^=seed>>17;seed^=seed<<5;return seed;}
  int assets(unsigned kind) override{return SynthOutput::assetCount(kind);}
  bool asset(unsigned kind,unsigned index,SoundEditor::Asset& out) override{
    SynthOutput::AssetName a;if(!SynthOutput::assetName(kind,index,a))return false;
    out={};out.crc=a.crc;out.descriptor=a.descriptor;out.factory=a.flags&1;memcpy(out.name,a.name,sizeof(out.name));return true;
  }
  int findAsset(unsigned kind,uint32_t crc,unsigned descriptor) override{return SynthOutput::assetFind(kind,crc,descriptor);}
  bool useAssets(uint32_t table,unsigned descriptor,uint32_t crc) override{return SynthOutput::requestWavetableAssets(table,descriptor,crc);}
  bool assetBusy() override{return SynthOutput::assetChanging();}
  bool keyControls() override{return UserSettings::get().keyControls!=0;}
  unsigned boardTurn() override;
  void setKeyControls(bool on) override{UserSettings::set(&UserSettings::Values::keyControls, on);}
} editorHost;
// The synths the editor works on: LunaWave and SkyBow.
bool editable(MusicalSpi::Instrument sound){return sound==MusicalSpi::Instrument::Wavetable||sound==MusicalSpi::Instrument::Physical;}
bool editorAvailable(){return SynthOutput::active()&&!SynthOutput::pending()&&editable(SynthOutput::selectedInstrument());}
MusicalSpi::Instrument editorInstrument=MusicalSpi::Instrument::None; // The synth the open session edits.
JoystickCalibration::Wizard stickWizard;
JoystickCalibration::BootCheck bootCheck;
// Where the joystick wizard returns: Settings, or Performance from the boot check.
MenuNavigation::Page stickReturn=MenuNavigation::Page::Stick;
void leaveStickCalibration();
bool pedalSaving=false,pedalResume=false;uint32_t pedalSaveAt=0,pedalSaveMaxUs=0;const char* pedalNotice="";
// Power notices: warning and saver cards show for kPowerCardMs or until joystick
// activity; the USB drain card stays lit until a click; the shutdown screen owns the display until power is removed.
constexpr uint32_t kPowerCardMs=4000;
uint8_t powerSerial=0;PowerControl::Notice powerCard=PowerControl::Notice::None;bool shutdownShown=false,shutdownHold=false;uint32_t powerCardAt=0;
static_assert(MenuDisplay::kPowerHoldMs==PowerControl::kPowerHoldProgressMs,"The hold ring fills exactly until the power-off locks in");
static_assert(MenuDisplay::kOffCaptionMs+MenuDisplay::kCollapseEndMs-MenuDisplay::kCollapseAtMs<BatteryPolicy::kPowerOffMs,"Power-off collapse fits the hold");
static_assert(MenuDisplay::kCollapseEndMs<BatteryPolicy::kShutdownMs,"The shutdown collapse finishes before power is removed");
bool stickSaving=false,stickResume=false,stickRestoreBend=false;
MusicalSpi::Instrument stickInstrument;
float stickBend=0;
uint32_t stickSaveAt=0,stickSaveMaxUs=0;
const char* stickNotice="";
uint32_t noticeUntil=0;
// Why the last action was refused, shown in the footer for 1.5 s: what the
// instrument is doing, else held keys where they matter, else a plain retry.
const char* busyNotice="";
void refuse(uint32_t now,bool keysMatter=false);
// Firmware: the instructions stay on the panel once the board is in the
// bootloader, so the restart waits for a whole frame of them.
bool firmwareUpdate=false;uint32_t firmwareUpdateAt=0,firmwareUpdateFrame=0;
bool displayBegun=false,updateVisible=false,updateFinished=false,menuWakeRequested=false,syncVisible=false;
uint32_t syncReportedAt=0;
uint32_t updateFinishedAt=0;
int8_t lastInputDirection=0;bool lastInputButton=false;
uint32_t refreshed=0,inputMaxUs=0,formatMaxUs=0,displayMaxUs=0,benchmarkUntil=0,benchInputUntil=0;
Joystick::Sample benchInput;
// Input arrives every 5-10 ms; the tick only covers timers while input is absent.
constexpr uint32_t kLogicPeriodMs=10;uint32_t logicAt=0,logicSamples=0;bool logicRequested=false;
// Presentation: page slides, select flashes and the quick-menu hold reveal.
uint8_t moveSerial=0,flashSerial=0;int8_t pageMove=0,pendingMove=0;
MenuNavigation::Page formattedPage=MenuNavigation::Page::Performance,revealPage=MenuNavigation::Page::Performance;
MenuDisplay::Tween reveal;bool revealShown=false,wasHolding=false,revealLocked=false;
int8_t lastVolume=-1;uint8_t lastVolumeSerial=0;
constexpr uint32_t kAlertMs=5000;uint8_t alertCode=0,alertSerial=0;uint32_t alertAt=0; // The error pop-up (alerts.h), over any page.
uint32_t volumeUntil=0;bool volumePopup=false,lastMuted=false;
uint8_t browseCategory=0;uint16_t browseRow=0;
int contentFolder=-1;unsigned contentSeek=0xffff,contentFolderRow=0;
bool browseWatching=false,browsePending=false;
LoadFeedback loadFeedback;uint32_t samplerFeedbackAt=0,samplerFeedbackFrame=0;
uint32_t savedSlots=0;uint16_t presetSlot=0,presetBrowseBase=0;uint8_t presetJob=0,presetMenuRow=0;bool presetSaveMode=false,presetConfirmRoot=false;
bool presetNamesLoading(const SynthOutput::PresetJob& job){return job.phase==SynthOutput::kPresetWorking&&(job.action==SynthOutput::kBrowsePresets||job.action==SynthOutput::kRefreshPresets);}
bool rootFolder(const char* name){return !name[0]||!strcmp(name,"/");}
unsigned maskRow(uint32_t mask,unsigned row){for(unsigned i=0;i<32;++i)if(mask&(uint32_t(1)<<i)){if(!row--)return i;}const int empty=PresetCatalog::vacant(mask);return empty<0?0:unsigned(empty);}
struct PresetEntry {unsigned folder=0;int sound=-1;bool newFolder=false;};
unsigned rootPresetFolder(){for(unsigned f=0;f<32;++f){const auto v=SynthOutput::presetFolder(f);if(v.mask&&rootFolder(v.name))return f;}return 32;}
unsigned vacantPresetFolder(){for(unsigned f=0;f<32;++f)if(!SynthOutput::presetFolder(f).mask)return f;return 32;}
unsigned folderRows(){unsigned n=0;for(unsigned f=0;f<32;++f){const auto v=SynthOutput::presetFolder(f);if(v.mask)n+=rootFolder(v.name)?__builtin_popcount(v.mask)+(presetSaveMode&&v.mask!=~uint32_t(0)):1;}
 if(presetSaveMode&&vacantPresetFolder()<32)n+=1+(rootPresetFolder()==32);return std::max(1u,n);
}
PresetEntry presetEntry(unsigned row){
 for(unsigned f=0;f<32;++f){const auto v=SynthOutput::presetFolder(f);if(!v.mask)continue;const unsigned n=rootFolder(v.name)?__builtin_popcount(v.mask)+(presetSaveMode&&v.mask!=~uint32_t(0)):1;
  if(row<n)return {f,rootFolder(v.name)?int(maskRow(v.mask,row)):-1,false};row-=n;
 }
 const auto empty=vacantPresetFolder();if(presetSaveMode&&rootPresetFolder()==32&&row==0)return {empty<32?empty:0,0,false};return {empty<32?empty:0,-1,true};
}
unsigned soundRow(unsigned row){for(unsigned i=0;i<32;++i)if(savedSlots&(uint32_t(1)<<i)){if(!row--)return i;}const int empty=PresetCatalog::vacant(savedSlots);return empty<0?0:unsigned(empty);}
unsigned soundRows(){unsigned n=0;for(unsigned i=0;i<32;++i)n+=(savedSlots>>i)&1;return std::max(1u,n+(presetSaveMode&&n<32));}
const char* presetEngineName(unsigned engine){return engine==7?"LunaWave":engine==6?"EmberTape":"SkyBow";}
constexpr unsigned kSamplerMenuRow=2,kWavetableMenuRow=3;
unsigned presetMenuGroup(unsigned row){return row==kWavetableMenuRow?PresetCatalog::group(7):row-1;}
unsigned engineMenuRow(unsigned engine){return engine==6?kSamplerMenuRow:engine==7?kWavetableMenuRow:1;}

uint32_t presetAt=0,presetMaxUs=0;
bool presetResume=false;float presetBend=0;
const char* presetNotice="";
DeviceMenu::SoundLoad soundLoadState;
uint32_t savedSignature=0; // The sound as the last save here wrote it.
bool confirmingSoundLoad=false;
void publishSoundLoad(){
  if(!++soundLoadState.revision)++soundLoadState.revision;
  soundLoadState.engine=uint8_t(SynthOutput::selectedInstrument());
  snprintf(soundLoadState.name,sizeof(soundLoadState.name),"%s",SynthOutput::selectedPresetName());
}
bool confirmSoundLoad(){
  if(!WebControl::synthEditorAttached()||confirmingSoundLoad){confirmingSoundLoad=false;return true;}
  confirmingSoundLoad=true;presetNotice="Replace Sync sound? Right";
  navigation.requireCenter();refreshed=0;return false;
}
bool presetPerformancePending=false;Arpeggio::Config presetPerformance;bool presetVelocityPending=false;ThresholdStrike::Config presetVelocity;
// released: also wait for held keys and arpeggiator notes (detector changes keep
// captured MIDI ownership). Preset loads and saves the player asks for do not.
void refuse(uint32_t now,bool keysMatter){
  busyNotice=Activity::notice(Activity::active());
  if(!*busyNotice)busyNotice=keysMatter&&(MidiOutput::anyHeld()||Performance::status().notes||Performance::status().running)?"Release keys first":"Busy. Try again";
  noticeUntil=now+1500;
}
bool keysSounding(){return MidiOutput::anyHeld()||Performance::status().notes||Performance::status().running;}
bool presetAvailable(bool released=true){return stickWizard.stage==JoystickCalibration::Stage::Off&&!stickSaving&&!pedalSaving&&(!released||!keysSounding())&&Activity::idle(Activity::kLibrary|Activity::SynthSwitch|Activity::KeyCapture);}
void beginPreset(unsigned slot,bool save,uint32_t now,bool replace=true){
 if(!presetAvailable(false)||presetJob){presetNotice="Synth busy. Retry.";return;}
 if(!save&&replace&&!confirmSoundLoad())return;
 SynthOutput::PresetLabel label=SynthOutput::presetLabel(slot);if(!label.name[0])snprintf(label.name,sizeof(label.name),"Preset %u",slot%32+1);
 if(save&&navigation.page==MenuNavigation::Page::PresetFolders){const auto folder=SynthOutput::presetFolder(PresetCatalog::folder(slot));memcpy(label.folder,folder.name,sizeof(label.folder));}
 else if(save){const auto folder=SynthOutput::presetFolder(PresetCatalog::folder(slot));if(folder.mask)memcpy(label.folder,folder.name,sizeof(label.folder));else snprintf(label.folder,sizeof(label.folder),"Folder %u",PresetCatalog::folder(slot)+1);}
 if(!SynthOutput::requestPresetJob(save?SynthOutput::kReplacePreset:SynthOutput::kLoadPreset,slot,0,save?&label:nullptr,replace)){presetNotice="Synth busy. Retry.";return;}
 presetSlot=slot;presetJob=save?1:2;presetAt=now;presetNotice=save?"Saving preset...":"Loading preset...";
}
void servicePreset(uint32_t){
 if(!presetJob)return;const auto state=SynthOutput::presetJobState();if(state.phase==SynthOutput::kPresetWorking)return;
 presetMaxUs=std::max(presetMaxUs,state.maxSliceUs);savedSlots=state.mask;
 if(state.phase==SynthOutput::kPresetDone) presetNotice=state.error==SynthOutput::kFavoritePending?"Saved. Fav pending":presetJob==1?"Preset saved":"Preset loaded";
 else presetNotice=SoundNotice::unavailable(false,state.error,"Preset failed. Retry.");
 if(state.phase==SynthOutput::kPresetDone&&presetJob==2)publishSoundLoad();
 if(state.phase==SynthOutput::kPresetDone&&presetJob==1)savedSignature=SynthOutput::soundSignature();
 presetJob=0;refreshed=0;
}
uint32_t browseAt=0;
void recordMaximum(uint32_t& maximum,uint32_t started){const uint32_t elapsed=micros()-started;if(elapsed>maximum)maximum=elapsed;}
const char* const categories[]={"Synth","Layout","Tuning","Scale","Colors","Settings"};
void textLine(unsigned i,const char* text){unsigned n=0;while(n<21&&text[n]){scene.lines[i][n]=text[n];++n;}scene.lines[i][n]=0;}
void numberLine(unsigned i,const char* prefix,uint32_t value,const char* suffix=""){
  char digits[10];unsigned n=0;do{digits[n++]=char('0'+value%10);value/=10;}while(value);
  auto* out=scene.lines[i];unsigned pos=0;
  while(*prefix&&pos<21)out[pos++]=*prefix++;
  while(n&&pos<21)out[pos++]=digits[--n];
  while(*suffix&&pos<21)out[pos++]=*suffix++;
  out[pos]=0;
}
void valueLine(unsigned i,const char* name,const char* value){
  textLine(i,name);unsigned n=0;while(n<12&&value[n]){scene.values[i][n]=value[n];++n;}scene.values[i][n]=0;
}
void numericValue(unsigned i,const char* name,uint32_t value,const char* suffix=""){
  numberLine(i,"",value,suffix);char text[22];memcpy(text,scene.lines[i],22);valueLine(i,name,text);
}
void toggleLine(unsigned i,const char* name,bool on){valueLine(i,name,on?"On":"Off");scene.toggleMask|=uint16_t(1u<<i);if(on)scene.toggleOn|=uint16_t(1u<<i);}
void meterLine(unsigned i,uint32_t value,uint32_t low,uint32_t high){scene.meterMask|=uint16_t(1u<<i);scene.meter[i]=uint8_t(value<=low?0:value>=high?255:(value-low)*255/(high-low));}
void crumb(const char* name,int8_t icon){unsigned n=0;while(n<sizeof(scene.crumb)-1&&name[n]){scene.crumb[n]=name[n];++n;}scene.crumb[n]=0;scene.crumbIcon=icon;}
uint32_t adjust(uint32_t value,int delta,unsigned step,unsigned low,unsigned high){
  const int next=int(value)+delta*int(step);return next<int(low)?low:next>int(high)?high:unsigned(next);
}
void serviceContentPreview(bool valid,bool centered,uint32_t now,MenuNavigation::Action action){
  const unsigned offset=contentOffset();
  // A dark panel keeps the preview: only the player leaves the list.
  const bool browse=valid&&(navigation.page==MenuNavigation::Page::Content||navigation.page==MenuNavigation::Page::ContentFolders)&&
    navigation.category>=1&&navigation.category<=3&&!navigation.editing&&navigation.row>=offset&&!WebControl::contentBrowseIsFolder(navigation.row-offset);
  if(!browse){
    if(browseWatching)WebControl::endContentPreview();
    browseWatching=browsePending=false;WebControl::pauseContentPreview(false);return;
  }
  if(!browseWatching||browseCategory!=navigation.category||browseRow!=navigation.row){
    WebControl::cancelContentPreview();browseWatching=browsePending=true;
    browseCategory=navigation.category;browseRow=navigation.row;browseAt=now+80;
  }
  WebControl::pauseContentPreview(!centered);
  if(!centered)browseAt=now+80;
  if(action==MenuNavigation::Action::Select){browsePending=false;return;}
  if(browsePending&&centered&&WebControl::contentBrowseReady()&&int32_t(now-browseAt)>=0){
    if(WebControl::previewContent(navigation.category,WebControl::contentBrowseOrdinal(navigation.row-offset)))browsePending=false;
    else browseAt=now+100;
  }
}
unsigned firstVisibleRow(){return navigation.firstVisible(MenuDisplay::kVisibleOptions);}
using SynthOutput::SoundChoice;
std::unique_ptr<PresetBrowser::Index> presetIndex;
SoundChoice confirmedSound,audiblePreview,attemptedSound,queuedSound,workingSound;
enum class AuditionJob : uint8_t { Idle, Preview, Select, Restore };
AuditionJob auditionJob=AuditionJob::Idle;
uint32_t auditionAt=0,soundDwellUntil=0;
bool soundBrowserOpen=false;
// The same browser choosing a sound for a Sketchbook idea: resting on a sound plays
// the idea with it, Select gives it to the idea, and the player's sound is untouched.
uint16_t sketchSoundIdea=0;SoundChoice sketchSoundOwn,sketchTried;
// A preset is given by the identity its name page carries: Assign waits only for that page.
SoundChoice sketchAssign;
bool sketchLoop=false; // The idea page's Loop, also for the idea played here.
constexpr unsigned kPresetShortcuts=2;
bool soundPage(MenuNavigation::Page page){
 return page==MenuNavigation::Page::PresetLibrary||MenuNavigation::presetSubpage(page);
}
unsigned presetOffset(){return navigation.page==MenuNavigation::Page::PresetLibrary?kPresetShortcuts:0;}
// The player's sound list and the tuning, layout and scale lists: what they
// preview stays while the panel is dark, they rest dimmed while keys play, and
// a double-click in the sound list keeps an idea played with the sound tried.
bool browsingList(MenuNavigation::Page page){
 return (soundPage(page)&&!sketchSoundIdea)||page==MenuNavigation::Page::Content||page==MenuNavigation::Page::ContentFolders;
}
PresetBrowser::Row browserEntry(unsigned row){
 const unsigned offset=presetOffset();
 return presetIndex&&row>=offset?presetIndex->at(row-offset):PresetBrowser::Row{};
}
SynthOutput::PresetFavorite visibleFavorite(unsigned row){
 for(unsigned i=0;i<SynthOutput::presetFavoriteCount();++i){
  const auto favorite=SynthOutput::presetFavorite(i);
  if(MusicalSpi::knownInstrument(favorite.engine)&&row--==0)return favorite;
 }
 return {};
}
unsigned visibleFavoriteCount(){
 unsigned count=0;
 for(unsigned i=0;i<SynthOutput::presetFavoriteCount();++i)
  count+=MusicalSpi::knownInstrument(SynthOutput::presetFavorite(i).engine);
 return count;
}
SoundChoice browserSound(unsigned row){
 if(navigation.page==MenuNavigation::Page::PresetFavorites){
  const auto favorite=visibleFavorite(row);return {favorite.slot,favorite.medium,favorite.id};
 }
 return browserEntry(row).sound;
}
PresetBrowser::Name browserName(unsigned row){
 PresetBrowser::Name name;
 if(navigation.page==MenuNavigation::Page::PresetFavorites){const auto f=visibleFavorite(row);memcpy(name.text,f.name,sizeof(name.text)-1);name.engine=f.engine;}
 else if(presetIndex)name=presetIndex->name(browserEntry(row));
 return name;
}
// The row's sound with its library identity once its name has been read (favorites carry it).
SoundChoice browserIdentified(unsigned row){
 SoundChoice choice=browserSound(row);
 if(choice&&choice.medium!=3&&!choice.id)choice.id=browserName(row).id;
 return choice;
}
unsigned browserEngine(SoundChoice choice,const PresetBrowser::Name& name){
 return name.engine?name.engine:choice.medium==3?6:PresetCatalog::engine(choice.slot);
}
void rootSoundBrowser(){
 if(!presetIndex){
  presetIndex.reset(new(std::nothrow) PresetBrowser::Index(true));
  if(presetIndex&&!presetIndex->allocated())presetIndex.reset();
 }
 if(presetIndex)presetIndex->root();
 navigation.page=MenuNavigation::Page::PresetLibrary;navigation.row=0;navigation.contentRows=kPresetShortcuts;navigation.requireCenter();
}
void openSoundBrowser(){
 if(!soundBrowserOpen){
  confirmedSound=SynthOutput::selectedPreset();audiblePreview=attemptedSound=queuedSound={};
  soundBrowserOpen=true;
 }
 rootSoundBrowser();
}
void openSketchSound(uint16_t id){
 sketchSoundIdea=id;Sketchbook::sound(id,sketchSoundOwn);sketchTried={};presetNotice="";
 rootSoundBrowser();
}
void servicePresetIndex(){
 if(presetIndex&&navigation.page!=MenuNavigation::Page::PresetFavorites&&
    !SamplerLibrary::busy()&&SynthOutput::presetJobState().phase!=SynthOutput::kPresetWorking&&!SynthOutput::pending()){
  const unsigned first=firstVisibleRow(),offset=presetOffset();
  presetIndex->service(navigation.row>=offset?navigation.row-offset:~0u,first>=offset?first-offset:0,
    MenuDisplay::kVisibleOptions-(first<offset?offset-first:0));
 }
}
void acceptSound(SoundChoice choice){
 const auto selected=SynthOutput::selectedPreset();
 confirmedSound=selected.id&&selected.matches(choice)?selected:choice;
 audiblePreview={};SynthOutput::releaseAudition();publishSoundLoad();
 const unsigned missing=SynthOutput::missingAssets();
 // The missing asset by the name the sound saved it under, as far as the line holds.
 static char missingNotice[22];const auto names=SynthOutput::assetNames();
 const char* missingName=missing==1?names.table:missing==2?names.attack:"";
 if(missing&&missingName[0])snprintf(missingNotice,sizeof(missingNotice),"Missing %s",missingName);
 presetNotice=missing&&missingName[0]?missingNotice:missing==3?"No table, no attack":missing==1?"Table missing":missing==2?"Attack missing":"Preset selected";
}
void serviceSoundBrowser(bool browse,bool centered,uint32_t now,MenuNavigation::Action action){
 if(!soundBrowserOpen)return;
 if(auditionJob!=AuditionJob::Idle){
  const auto state=SynthOutput::presetJobState();
  const bool sampler=workingSound.medium==3;
  const auto loading=SynthOutput::samplerStatus();
  const bool samplerMatches=SynthOutput::active()&&SynthOutput::selectedInstrument()==MusicalSpi::Instrument::Sampler&&SamplerLibrary::selected()==workingSound.slot;
  const bool samplerReady=samplerMatches&&SynthOutput::playable();
  const bool finished=sampler?!SynthOutput::pending()&&(samplerReady||!samplerMatches||loading.phase==3||now-auditionAt>15000):state.phase!=SynthOutput::kPresetWorking;
  if(finished){
   const bool ok=sampler?samplerReady:state.phase==SynthOutput::kPresetDone;
   if(auditionJob==AuditionJob::Restore){
    audiblePreview={};SynthOutput::releaseAudition();
    presetNotice=ok?"":"Restore failed";
   }else if(ok&&auditionJob==AuditionJob::Preview){
    audiblePreview=workingSound;presetNotice="";
   }else if(ok&&(!sampler||SynthOutput::confirmSamplerPreview(workingSound))){
    acceptSound(workingSound);
   }else{
    if(!SynthOutput::playable())audiblePreview={};
    presetNotice=!sampler&&state.error==SynthOutput::kPreviewNeedsPcm?"Right to load PCM":SoundNotice::unavailable(sampler,state.error,"Preset unavailable");
   }
   auditionJob=AuditionJob::Idle;workingSound={};refreshed=0;
  }
 }
 const auto focused=browse?browserSound(navigation.row):SoundChoice{};
 if(browse&&action==MenuNavigation::Action::Select&&focused)queuedSound=focused;
 if(!centered)soundDwellUntil=now+80;
 if(focused!=attemptedSound&&int32_t(now-soundDwellUntil)<0)attemptedSound={};
 const bool available=auditionJob==AuditionJob::Idle&&presetAvailable(false)&&SynthOutput::presetJobState().phase!=SynthOutput::kPresetWorking;
 if(available&&queuedSound){
  const auto choice=queuedSound;queuedSound={};
  if(!choice.matches(confirmedSound)&&!confirmSoundLoad())return;
  if(choice.medium==3&&choice.matches(audiblePreview)){
   if(SynthOutput::confirmSamplerPreview(choice))acceptSound(choice);
   else presetNotice="Select failed. Retry";
  }else if(choice.matches(confirmedSound)){
   if(SynthOutput::auditionHeld()){if(SynthOutput::restoreAudition())auditionJob=AuditionJob::Restore;}
   // Already this sound, but the synth is stopped: start it, edits and all.
   else if(!SynthOutput::active())presetNotice=SynthOutput::requestStart(SynthOutput::selectedInstrument())?"Starting the synth...":"Synth busy. Retry";
  }else if(choice.matches(audiblePreview)&&SynthOutput::confirmPresetPreview(choice)){
   // Already playing: chosen without a reload, so the Sketchbook keeps what was just played.
   acceptSound(choice);
  }else{
   if(SynthOutput::requestPresetSelection(choice)){workingSound=choice;auditionJob=AuditionJob::Select;auditionAt=now;}
   else presetNotice="Synth busy. Retry";
  }
  refreshed=0;return;
 }
 if(!browse){
  if(!sketchSoundIdea)presetIndex.reset();
  if(!available)return;
  if(!SynthOutput::auditionHeld()){soundBrowserOpen=false;return;}
  if(keysSounding())return; // The sound being tried stays until the keys are quiet.
  if(SynthOutput::restoreAudition()){auditionJob=AuditionJob::Restore;auditionAt=now;}
  return;
 }
 if(!WebControl::synthEditorAttached()&&available&&centered&&focused&&focused!=attemptedSound&&int32_t(now-soundDwellUntil)>=0&&SynthOutput::playable()){
  attemptedSound=focused;
  if(focused.matches(confirmedSound)){
   if(SynthOutput::auditionHeld()&&audiblePreview&&SynthOutput::restoreAudition())auditionJob=AuditionJob::Restore;
  }else if(!focused.matches(audiblePreview)){
   if(SynthOutput::requestPresetPreview(focused)){workingSound=focused;auditionJob=AuditionJob::Preview;auditionAt=now;}
   else presetNotice="Right to select";
  }
 }
 servicePresetIndex();
}
void assignSketchSound(SoundChoice choice,const PresetBrowser::Name& name){
 Sketchbook::Info info;const int i=Sketchbook::indexOf(sketchSoundIdea);
 const bool stored=i>=0&&Sketchbook::info(unsigned(i),info)&&!info.pending;
 // Keys may be held: the player asked for this write, as for Delete.
 if((stored&&!Sketchbook::writable())||!Sketchbook::setSound(sketchSoundIdea,choice,name.text,uint8_t(browserEngine(choice,name)))){
  presetNotice="Storage busy. Retry.";return;
 }
 sketchSoundOwn=choice;presetNotice="Sound set for idea";
}
void serviceSketchSound(bool browse,bool centered,uint32_t now,MenuNavigation::Action action){
 if(!sketchSoundIdea)return;
 const uint16_t id=sketchSoundIdea;
 if(!browse||Sketchbook::indexOf(id)<0){
  if(Sketchbook::playingId()==id)Sketchbook::stop();
  sketchSoundIdea=0;sketchSoundOwn=sketchTried=sketchAssign={};presetIndex.reset();return;
 }
 const auto focused=browserSound(navigation.row);
 // Moving on stops the idea and any Assign still waiting; the sound stays audible for the keys.
 if(focused!=sketchTried){if(sketchTried&&Sketchbook::playingId()==id)Sketchbook::stop();sketchTried=sketchAssign={};refreshed=0;}
 if(!centered)soundDwellUntil=now+80;
 const bool select=action==MenuNavigation::Action::Select&&focused;
 if(select){sketchAssign=focused;presetNotice="";}
 // Given once the row's name page is in: a sampler instrument has no identity, a
 // favorite brings its own, and a preset saved before identities goes by slot.
 if(sketchAssign&&(sketchAssign.medium==3||sketchAssign.id||browserName(navigation.row).text[0])){
  assignSketchSound(browserIdentified(navigation.row),browserName(navigation.row));sketchAssign={};refreshed=0;
 }
 if(focused&&!sketchTried&&(select||(centered&&int32_t(now-soundDwellUntil)>=0))){
  sketchTried=focused; // Once per visit to the row, played or not.
  if(!Sketchbook::play(id,sketchLoop,&focused))presetNotice="Idea unreadable";
  refreshed=0;
 }
 if(Sketchbook::playingId()==id){MenuDisplay::activity();if(now-refreshed>=50)refreshed=0;}
 servicePresetIndex();
}
uint16_t presetColor(unsigned engine){
 switch(engine){
  case 2:case 3:return 0x6f34; // Strings, mint.
  case 6:return 0xfbb5; // Sampler, coral.
  case 7:return 0xb57f; // Wavetable, lilac.
  default:return 0;
 }
}
// The screen and stick turn with the chosen layout (Settings > Turn screen).
// screenTurn is that layout's device rotation: the quarter turns clockwise the
// board is held at, as Sync draws it. The picture turns back the other way on
// the panel and stick readings turn with the board, so up on the stick is
// always up on the screen. Tilt and Rock turn too. All change together, when a layout is chosen,
// never while a list previews one. First the turn card shows, the way the
// board is held now, how to turn it (turnHint, MenuDisplay::kTurn*).
uint8_t screenTurn=0,turnHint=0;bool turnCard=false;uint32_t turnCardAt=0;
// The card's picture wears the lights the keys have now, read a row or two a
// visit: all of them before it fades in, then again and again after each format,
// since a new layout's lights can arrive while it plays.
uint16_t turnKeys[133]={};uint8_t turnKeyNext=0,turnKeysDue=0;
constexpr unsigned kTurnKeysRead=19;
void readTurnKeys(){
  for(unsigned i=0;i<kTurnKeysRead;++i){turnKeys[turnKeyNext]=LedDiagnostics::keyLight565(turnKeyNext);turnKeyNext=uint8_t((turnKeyNext+1)%std::size(turnKeys));}
  --turnKeysDue;
}
static_assert(HexBoardHardware::kLedCount==133&&133%kTurnKeysRead==0,"The card's picture has a key for every light");
// A stick offset turned clockwise with the board: (x,y) -> (-y,x), +y down.
void turnOffset(int& x,int& y,unsigned quarters){for(unsigned i=0;i<(quarters&3);++i){const int t=x;x=-y;y=t;}}
Joystick::Sample turned(Joystick::Sample s,unsigned quarters){
  int x=int(s.x)-2048,y=int(s.y)-2048;turnOffset(x,y,quarters);
  s.x=uint16_t(std::max(0,std::min(4095,2048+x)));s.y=uint16_t(std::max(0,std::min(4095,2048+y)));return s;
}
uint8_t wantedTurn(){const auto& v=UserSettings::get();const int chosen=WebControl::layoutTurn();return v.upright?0:uint8_t(chosen>=0?chosen:v.turn);}
unsigned EditorHost::boardTurn(){return screenTurn;}
void setTurn(uint8_t turn){screenTurn=turn&3;Motion::turn(screenTurn);MenuDisplay::orient(uint8_t((4-screenTurn)&3));}
constexpr uint16_t kStickHint=0x9cf3,kStickGood=0x6f34,kStickBad=0xfbaf;
static_assert(JoystickCalibration::kSectors==16,"Edges status text");
void stickLine(unsigned i,const char* text,uint16_t color=0){textLine(i,text);scene.centerMask|=uint16_t(1u<<i);scene.rowColor[i]=color;}
// Rim sectors reached, clockwise from up, as the player sees them (a quarter turn is four).
uint16_t turnedSectors(uint16_t mask){const unsigned k=4u*screenTurn;return k?uint16_t(mask<<k|mask>>(16-k)):mask;}
void stickCursor(int x,int y,int scale,bool centered){
  turnOffset(x,y,screenTurn); // Stick readings here are the stick's own; draw them as the player pushes.
  // Stay one pixel inside the ring so the dot never touches the status line.
  constexpr int R=MenuDisplay::kStickRadius,limit=R-1;
  scene.stickX=int8_t(std::max(-limit,std::min(limit,x*R/scale)));scene.stickY=int8_t(std::max(-limit,std::min(limit,y*R/scale)));
  scene.stickCentered=centered;scene.stickFlags|=MenuDisplay::kStickCursor;
}
void drawStick(){
  using JoystickCalibration::Stage;using namespace MenuDisplay;
  const auto& w=stickWizard;const auto phase=w.stage;
  textLine(0,"Joystick");scene.stick=true;scene.stickBand=3;
  const uint16_t accent=MenuDisplay::accent(Section::Settings);
  // Status: a fixed message, or numbers composed straight into line 10 (no printf).
  const char* status=nullptr;uint16_t statusColor=accent;
  if(phase==Stage::Saving||phase==Stage::Saved){
    const bool saved=phase==Stage::Saved;
    scene.stickStep=kStickDoneStep;scene.stickTargets=JoystickCalibration::kAllSectors;
    if(saved)scene.stickFlags|=kStickSaved;
    stickLine(2,saved?"Calibrated!":"Saving...",saved?kStickGood:0);stickLine(3,saved?"Ready to play":"Keep power on",kStickHint);
    valueLine(kFooter,"",saved?"Click:Done":"");return;
  }
  const auto raw=Joystick::sample();const auto& p=w.candidate;
  if(phase==Stage::Center){
    // Show the saved calibration while the new center is captured.
    scene.stickStep=kStickCenterStep;scene.stickProgress=uint8_t(w.progress);
    stickLine(2,"Let go of the stick");stickLine(3,"Hold still a moment",kStickHint);
    const auto& saved=Joystick::profile();const int x=JoystickCalibration::axisX(saved,raw.x),y=JoystickCalibration::axisY(saved,raw.y);
    stickCursor(x,y,2048,x*x+y*y<=JoystickCalibration::Wizard::kCentered*JoystickCalibration::Wizard::kCentered);
    numberLine(10,"Finding center ",w.progress,"%");
  }else if(phase==Stage::Range){
    // Raw travel, scaled so the farthest push so far meets the ring.
    scene.stickStep=kStickRimStep;scene.stickTargets=turnedSectors(w.coverage);
    if(w.settling){scene.stickProgress=uint8_t(w.progress);stickLine(2,"Now let go");stickLine(3,"Let it spring back",kStickHint);status="Settling...";statusColor=kStickGood;}
    else{unsigned n=0;for(unsigned i=0;i<JoystickCalibration::kSectors;++i)n+=(w.coverage>>i)&1;
      stickLine(2,"Roll around the edge");stickLine(3,"Push all the way out",kStickHint);numberLine(10,"Edges ",n," of 16");}
    stickCursor(int(raw.x)-p.centerX,int(raw.y)-p.centerY,std::max(1600,int(w.reachMax)),false);
  }else{
    scene.stickStep=kStickTestStep;scene.stickTargets=JoystickCalibration::kAllSectors;
    stickLine(2,"Try it, then let go");stickLine(3,"The dot should center",kStickHint);
    const int x=JoystickCalibration::axisX(p,raw.x),y=JoystickCalibration::axisY(p,raw.y);
    stickCursor(x,y,2048,x*x+y*y<=JoystickCalibration::Wizard::kCentered*JoystickCalibration::Wizard::kCentered);
    if(*stickNotice){status=stickNotice;statusColor=kStickBad;}
    else if(w.failed){status="Save failed. Retry.";statusColor=kStickBad;}
    else if(w.ready){status="Centered! Click Save";statusColor=kStickGood;scene.stickFlags|=kStickReady;scene.stickPulse=uint8_t((millis()/60)&15);}
    else status="Let go to center";
  }
  if(!w.connected){status="Waiting for joystick";statusColor=kStickBad;scene.stickFlags&=uint8_t(~kStickCursor);}
  if(status)textLine(10,status);
  scene.centerMask|=uint16_t(1u<<10);scene.rowColor[10]=statusColor;
  valueLine(kFooter,"Hold:Exit",phase==Stage::Test&&w.ready?"Click:Save":"");
}
// Boot check: the live dot uses the saved calibration it is questioning.
void drawStickCheck(){
  using namespace MenuDisplay;
  textLine(0,"Joystick");scene.stick=true;scene.stickStep=kStickCheckStep;scene.stickBand=4;
  stickLine(2,"Stick off center?");stickLine(3,"Let go of the stick",kStickHint);
  stickLine(10,"or click to calibrate",accent(Section::Settings));
  const auto input=Joystick::calibrated(Joystick::sample());
  if(input.valid)stickCursor(int(input.x)-2048,int(input.y)-2048,2048,bootCheck.resting());
  valueLine(kFooter,"Hold:Skip","");
}
// Explicit saves the player asks for may run with keys held: the synth pauses, and
// muted strike output still releases keys that were sounding.
bool stickSaveAvailable(){
  return Activity::idle(Activity::SynthSwitch|Activity::KeyCapture|Activity::kLibrary);
}
void servicePedalSave(uint32_t now){
 if(!pedalSaving)return;
 if(now-pedalSaveAt<150)return;
 if(SynthOutput::active()||SynthOutput::pending()){if(now-pedalSaveAt<5000)return;pedalNotice="Save busy. Retry.";}
 else {const uint32_t started=micros();const bool ok=stickSaveAvailable()&&PerformanceControls::save();recordMaximum(pedalSaveMaxUs,started);pedalNotice=ok?"Pedal saved":"Save busy. Retry.";}
 pedalSaving=false;ThresholdStrike::setOutputMuted(false);
 if(pedalResume&&!SynthOutput::active()&&!SynthOutput::pending()){SynthOutput::requestStart(stickInstrument);stickRestoreBend=true;}
 refreshed=0;
}
void beginPedalSave(uint32_t now){
 if(!stickSaveAvailable()){pedalNotice="Save busy. Retry.";return;}
 pedalNotice="Saving pedal...";pedalResume=SynthOutput::active();stickInstrument=SynthOutput::selectedInstrument();stickBend=SynthOutput::bendSemitones();ThresholdStrike::setOutputMuted(true);if(pedalResume)SynthOutput::requestStop();pedalSaving=true;pedalSaveAt=now;
}
void serviceStick(Joystick::Sample raw,uint32_t now){
  using JoystickCalibration::Stage;
  stickWizard.update(raw,now);
  if(stickWizard.stage==Stage::Saving){
    if(!stickSaving){
      if(!stickSaveAvailable()){
        stickWizard.saved(false);stickNotice="Save busy. Retry.";
      }else{
        stickNotice="";stickResume=SynthOutput::active();stickInstrument=SynthOutput::selectedInstrument();stickBend=SynthOutput::bendSemitones();
        ThresholdStrike::setOutputMuted(true);
        if(stickResume)SynthOutput::requestStop();
        stickSaving=true;stickSaveAt=now;
      }
    }else if(now-stickSaveAt>=150&&!SynthOutput::active()&&!SynthOutput::pending()){
      const uint32_t started=micros();
      // Recheck admission after the asynchronous stop/display interval: another
      // core-0 client may have started a transfer while this page was waiting.
      const bool available=stickSaveAvailable();
      const bool ok=available&&Joystick::saveCalibration(stickWizard.candidate);
      if(!available)stickNotice="Save busy. Retry.";
      recordMaximum(stickSaveMaxUs,started);
      stickWizard.saved(ok);stickSaving=false;ThresholdStrike::setOutputMuted(false);
      if(stickResume){SynthOutput::requestStart(stickInstrument);stickRestoreBend=true;}
    }
  }
  if(stickWizard.stage==Stage::Off)leaveStickCalibration();
}
// Holding the stick pulls the quick-menu hexagon in, accelerating over the
// 500 ms hold until it locks slightly inside its seat. It stays only if the
// hold completes, remains pressed while the stick is held and pops out to its
// seat on release. Releasing early eases it back out, and holding on the quick
// menu pulls it back out to close it.
constexpr uint16_t kRevealPopMs=150;
// Sketchbook: the Kept card over Performance or the sound list, and the list and idea pages.
bool sketchCard=false;uint8_t sketchCardKind=0;MenuNavigation::Page sketchCardPage=MenuNavigation::Page::Performance;uint32_t sketchCardAt=0,sketchCardActed=0;const char* sketchCardText="";
uint16_t sketchIdea=0,sketchAuditionId=0;uint32_t sketchAuditionAt=0;int sketchAuditionRow=-1;unsigned sketchFirst=0;
bool sketchDeleteArmed=false;const char* sketchNotice="";uint32_t sketchNoticeUntil=0;
constexpr uint32_t kSketchCardMs=8000,kSketchNoticeMs=2000,kAuditionMs=600,kSketchNoticeShowMs=2000;
void closeSketchCard(){if(!sketchCard)return;sketchCard=false;Sketchbook::cardClosed();refreshed=0;}
void sketchSay(const char* text,uint32_t now){sketchNotice=text;sketchNoticeUntil=now+kSketchNoticeShowMs;refreshed=0;}
void sketchDuration(char* out,uint32_t ms){const unsigned s=unsigned((ms+500)/1000);snprintf(out,8,"%u:%02u",std::min(s/60,99u),s%60);}
void sketchRollScene(uint16_t id,uint32_t duration){
  SketchbookCore::Roll roll;if(!Sketchbook::roll(id,roll))return;
  scene.sketchRollCount=roll.count;
  for(unsigned i=0;i<roll.count&&i<32;++i){const auto& n=roll.notes[i];scene.sketchRoll[i][0]=n.x0;scene.sketchRoll[i][1]=n.x1;scene.sketchRoll[i][2]=n.y;scene.sketchRoll[i][3]=n.level;}
  if(Sketchbook::playingId()==id&&duration)scene.sketchPlayhead=int16_t(std::min<uint32_t>(255,uint64_t(Sketchbook::position())*255/duration));
}
// Performance: the tape of the last 20 s, which a double-click keeps from.
static_assert(MenuDisplay::kTapePhrase==SketchbookCore::kTapePhrase&&MenuDisplay::kTapeSounding==SketchbookCore::kTapeSounding,"Tape level flags");
void sketchTapeScene(uint32_t now){
  // The display latches these notes with the scene; they are too many to copy into it.
  static SketchbookCore::Tape tape;Sketchbook::tape(now,tape);MenuDisplay::setTape(tape.notes);
  scene.sketch=MenuDisplay::kSketchTape;scene.sketchRollCount=tape.count;scene.sketchPlayhead=tape.phraseX;
  scene.sketchFlags=tape.sounding?MenuDisplay::kSketchSounding:0;
  char length[8]="";if(tape.phraseMs)sketchDuration(length,tape.phraseMs);
  valueLine(6,"Recording",length);
}
void drawSketchCard(){
  using MenuDisplay::Section;
  const uint32_t now=millis();scene.section=Section::Sketchbook;scene.sketchSince=sketchCardAt;
  if(sketchCardKind!=MenuDisplay::kSketchCard){
    scene.sketch=MenuDisplay::kSketchNotice;textLine(6,sketchCardText);
    scene.rowColor[6]=MenuDisplay::accent(Section::Sketchbook);scene.centerMask=uint16_t(1u<<6);return;
  }
  scene.sketch=MenuDisplay::kSketchCard;
  Sketchbook::Info info;const int i=Sketchbook::indexOf(Sketchbook::cardId());
  if(i<0||!Sketchbook::info(unsigned(i),info))return;
  char word[SketchbookCore::kNameBytes];SketchbookCore::nameWord(info.name,0,word,sizeof(word));textLine(2,word);
  const char* rest=info.name;while(*rest&&*rest!=' ')++rest;textLine(3,*rest?rest+1:"");
  char duration[8];sketchDuration(duration,info.durationMs);valueLine(9,info.notesOnly?"Notes only":info.sound,duration);
  textLine(10,"\x18\x19 new name");valueLine(MenuDisplay::kFooter,Sketchbook::earlierReturns()?"\x1b Latest":"\x1b Earlier","Open \x1a");
  scene.sketchSoundColor=presetColor(info.instrument);
  const uint32_t idle=now-sketchCardActed;
  scene.sketchCountdown=uint8_t(idle>=kSketchCardMs?0:(kSketchCardMs-idle)*255/kSketchCardMs);
  sketchRollScene(info.id,info.durationMs);
}
void drawSketchbook(){
  using MenuNavigation::Page;using MenuDisplay::Section;
  const uint32_t now=millis();
  const bool notice=*sketchNotice&&int32_t(sketchNoticeUntil-now)>0;
  if(navigation.page==Page::Sketchbook){
    textLine(0,"Sketchbook");
    const unsigned n=Sketchbook::count();
    if(!n){
      const uint16_t gray=0x8410;
      if(!Sketchbook::ready())textLine(6,"Reading ideas...");
      else{textLine(5,"Double-click on");textLine(6,"Performance to keep");textLine(7,"what you just played");}
      scene.rowColor[5]=scene.rowColor[6]=scene.rowColor[7]=gray;scene.centerMask=uint16_t(7u<<5);
      valueLine(MenuDisplay::kFooter,"\x1b Back","");return;
    }
    scene.sketch=MenuDisplay::kSketchList;
    const unsigned row=std::min<unsigned>(navigation.row,n-1);
    if(row<sketchFirst)sketchFirst=row;if(row>sketchFirst+5)sketchFirst=row-5;if(sketchFirst+6>n)sketchFirst=n>6?n-6:0;
    Sketchbook::Info selected;
    if(Sketchbook::info(row,selected)){
      valueLine(4,selected.notesOnly?"Notes only":selected.sound,selected.saveFailed?"Save failed":selected.pending?"Pending":selected.tuning);scene.rowColor[4]=presetColor(selected.instrument);
      sketchRollScene(selected.id,selected.durationMs);
    }
    for(unsigned r=sketchFirst;r<n&&r<sketchFirst+6;++r){
      Sketchbook::Info e;if(!Sketchbook::info(r,e))break;
      const unsigned line=5+r-sketchFirst;char duration[8];sketchDuration(duration,e.durationMs);valueLine(line,e.name,duration);
      if(sketchAuditionId==e.id&&Sketchbook::playingId()==e.id){scene.previewed=int8_t(line);scene.soundMarkers=true;}
    }
    scene.selected=int8_t(5+row-sketchFirst);
    if(notice)textLine(MenuDisplay::kFooter,sketchNotice);else valueLine(MenuDisplay::kFooter,"\x1b Back","Open \x1a");
    return;
  }
  Sketchbook::Info info;const int i=Sketchbook::indexOf(sketchIdea);
  if(i<0||!Sketchbook::info(unsigned(i),info)){textLine(0,"Sketchbook");valueLine(MenuDisplay::kFooter,"\x1b Back","");return;}
  textLine(0,info.name);scene.sketch=MenuDisplay::kSketchIdea;
  valueLine(5,info.notesOnly?"Notes only":info.sound,info.saveFailed?"Save failed":info.pending?"Pending":info.tuning);scene.rowColor[5]=presetColor(info.instrument);
  const bool playing=Sketchbook::playingId()==info.id;
  char total[8];sketchDuration(total,info.durationMs);
  if(playing&&Sketchbook::loading())valueLine(6,"Stop","Loading");
  else if(playing){char at[8],both[16];sketchDuration(at,Sketchbook::position());snprintf(both,sizeof(both),"%s/%s",at,total);valueLine(6,"Stop",both);}
  else valueLine(6,"Play",total);
  toggleLine(7,"Loop",sketchLoop);
  textLine(8,"Change sound");
  textLine(9,"Recall setup");
  valueLine(10,"Delete",sketchDeleteArmed?"Sure? \x1a":"");
  if(sketchDeleteArmed)scene.rowColor[10]=MenuDisplay::accent(Section::Presets);
  scene.selected=int8_t(6+navigation.row);
  sketchRollScene(info.id,info.durationMs);
  namespace IdeaRow=MenuNavigation::IdeaRow;const unsigned row=navigation.row;
  if(notice)textLine(MenuDisplay::kFooter,sketchNotice);
  else if(info.pending&&!sketchDeleteArmed)textLine(MenuDisplay::kFooter,info.saveFailed?"Click to retry save":"Click to save now");
  else valueLine(MenuDisplay::kFooter,"\x1b Back",row==IdeaRow::Play?(playing?"Stop \x1a":"Play \x1a"):row==IdeaRow::Loop?"Toggle \x1a":row==IdeaRow::Sound?"Choose \x1a":row==IdeaRow::Recall?"Recall \x1a":"Delete \x1a");
}
void openIdea(uint16_t id){
  if(sketchAuditionId&&Sketchbook::playingId()==sketchAuditionId)Sketchbook::stop();
  sketchAuditionId=0;sketchIdea=id;sketchDeleteArmed=false;sketchNotice="";
  navigation.page=MenuNavigation::Page::SketchIdea;navigation.row=0;navigation.requireCenter();pendingMove=1;refreshed=0;
}
// Keep, the card and the Sketchbook pages. True when the action was consumed.
bool serviceSketchbook(MenuNavigation::Action action,MenuNavigation::Page previousPage,bool centered,uint32_t now){
  using MenuNavigation::Page;using MenuNavigation::Action;namespace IdeaRow=MenuNavigation::IdeaRow;
  if(sketchCard){
    const uint32_t limit=sketchCardKind==MenuDisplay::kSketchCard?kSketchCardMs:kSketchNoticeMs;
    if(navigation.page!=sketchCardPage||now-sketchCardActed>=limit)closeSketchCard();
    else if(now-refreshed>=50)refreshed=0; // Countdown.
  }
  if(action==Action::Keep){
    const auto kept=Sketchbook::keep(now);
    sketchCard=true;sketchCardPage=navigation.page;sketchCardAt=sketchCardActed=now;menuWakeRequested=true;MenuDisplay::activity();refreshed=0;
    sketchCardKind=kept==Sketchbook::Keep::Kept?MenuDisplay::kSketchCard:MenuDisplay::kSketchNotice;
    sketchCardText=kept==Sketchbook::Keep::Nothing?"Play something first":kept==Sketchbook::Keep::Full?"Sketchbook full":"Saving. Try again";
    return true;
  }
  if(sketchCard&&navigation.page==sketchCardPage&&action!=Action::None){
    sketchCardActed=now;refreshed=0;MenuDisplay::activity();
    if(sketchCardKind!=MenuDisplay::kSketchCard){closeSketchCard();return true;}
    if(action==Action::Increase||action==Action::Decrease)Sketchbook::reroll(action==Action::Increase?1:-1);
    else if(action==Action::Back)Sketchbook::earlier();
    else if(action==Action::Select){const uint16_t id=Sketchbook::cardId();closeSketchCard();navigation.parent=Page::Performance;openIdea(id);}
    return true;
  }
  const bool list=navigation.page==Page::Sketchbook,idea=navigation.page==Page::SketchIdea;
  // Playing previews each idea's own setup; leaving the Sketchbook brings the player's back.
  // The sound browser choosing for an idea keeps the idea's tuning and layout too.
  Sketchbook::holdSetup(list||idea||sketchSoundIdea);
  if(const char* setup=Sketchbook::takeNotice();*setup){if(list||idea)sketchSay(setup,now);else if(sketchSoundIdea){presetNotice=setup;refreshed=0;}}
  if(previousPage!=navigation.page){
    if(previousPage==Page::SketchIdea&&Sketchbook::playingId()==sketchIdea)Sketchbook::stop();
    if(previousPage==Page::Sketchbook&&sketchAuditionId&&Sketchbook::playingId()==sketchAuditionId)Sketchbook::stop();
    sketchAuditionId=0;sketchAuditionRow=-1;sketchDeleteArmed=false;sketchNotice="";
  }
  if(list){
    // Back from an idea lands on it, wherever it is now: ideas kept since moved it.
    if(previousPage==Page::SketchIdea){const int at=Sketchbook::indexOf(sketchIdea);if(at>=0)navigation.row=uint16_t(at);}
    const unsigned n=Sketchbook::count();
    if(n&&navigation.row>=n)navigation.row=uint16_t(n-1);
    Sketchbook::Info selected;const bool have=Sketchbook::info(navigation.row,selected);
    if(int(navigation.row)!=sketchAuditionRow){
      if(sketchAuditionId&&Sketchbook::playingId()==sketchAuditionId)Sketchbook::stop();
      sketchAuditionId=0;sketchAuditionRow=int(navigation.row);sketchAuditionAt=now+kAuditionMs;refreshed=0;
    }
    // Resting on a row auditions it once from the start.
    if(have&&!sketchAuditionId&&sketchAuditionAt&&int32_t(now-sketchAuditionAt)>=0&&centered){sketchAuditionAt=0;if(Sketchbook::play(selected.id,false))sketchAuditionId=selected.id;refreshed=0;}
    if(Sketchbook::playingId()){MenuDisplay::activity();if(now-refreshed>=50)refreshed=0;}
    if(action==Action::Select){if(have){++flashSerial;openIdea(selected.id);}return true;}
    return false;
  }
  if(!idea)return false;
  if(Sketchbook::indexOf(sketchIdea)<0){navigation.returnTo(Page::Sketchbook);pendingMove=-1;refreshed=0;return true;}
  const bool playing=Sketchbook::playingId()==sketchIdea;
  if(playing){MenuDisplay::activity();if(now-refreshed>=50)refreshed=0;}
  if(action==Action::Click){
    if(!sketchDeleteArmed&&Sketchbook::requestSave(sketchIdea))sketchSay("Saving idea...",now);
    return true;
  }
  if(navigation.row!=IdeaRow::Delete&&sketchDeleteArmed){sketchDeleteArmed=false;refreshed=0;}
  if(action==Action::Toggle){sketchLoop=!sketchLoop;if(playing)Sketchbook::setLooping(sketchLoop);++flashSerial;refreshed=0;return true;}
  if(action!=Action::Select)return false;
  ++flashSerial;refreshed=0;sketchNotice="";
  if(navigation.row==IdeaRow::Play){
    if(playing)Sketchbook::stop();
    else if(!Sketchbook::play(sketchIdea,sketchLoop))sketchSay("Idea unreadable",now);
  }else if(navigation.row==IdeaRow::Sound){
    if(playing)Sketchbook::stop();
    openSketchSound(sketchIdea);pendingMove=1;
  }else if(navigation.row==IdeaRow::Recall){
    const char* result=Sketchbook::recall(sketchIdea);sketchSay(*result?result:"Recalling setup",now);
  }else if(navigation.row==IdeaRow::Delete){
    // Keys may be held: the player asked for this write. Busy only while other
    // flash or transfer work runs.
    Sketchbook::Info info;const int i=Sketchbook::indexOf(sketchIdea);
    const bool stored=i>=0&&Sketchbook::info(unsigned(i),info)&&!info.pending;
    if(!sketchDeleteArmed)sketchDeleteArmed=true;
    else if(stored&&!Sketchbook::writable())sketchSay("Storage busy. Retry.",now);
    else if(Sketchbook::remove(sketchIdea)){
      sketchDeleteArmed=false;navigation.page=Page::Sketchbook;navigation.row=uint16_t(i>0?i-1:0);navigation.requireCenter();pendingMove=-1;
    }else sketchSay("Delete failed",now);
  }
  return true;
}
// The played notes on Performance (Settings: Note display). While keys are
// held, and for three seconds after, their names take the page's first six
// rows from the title, the reminders and the setup names: each note in its
// key light's colour, lowest first, under the chord they make where the tuning
// has twelve equal steps. With Dynamic JI on they sit above its ratios, in its
// colours. Drawn with the editor's display list (the pages never share it).
void artLabel(int x,int y,const char* text,uint16_t color,uint8_t flags=0){
  auto& art=editorArt;
  if(art.labels>=MenuDisplay::Art::kLabels||x<0||x>127||y<0||y>127)return;
  auto& l=art.label[art.labels++];l={uint8_t(x),uint8_t(y),color,flags,{}};
  for(unsigned n=0;n<sizeof(l.text)-1&&text[n];++n)l.text[n]=text[n];
}
// Names and the chord are worked out when the notes change, not for each frame.
struct NoteText {
  NoteDisplay::Note notes[NoteDisplay::kMaxNotes];
  char text[NoteDisplay::kMaxNotes][NoteDisplay::kText];
  uint8_t lengths[NoteDisplay::kMaxNotes];
  char chord[NoteDisplay::kChordText];
  uint8_t count=0xff,mode=0;bool twelve=false;
} noteText;
NoteDisplay::Shown notesHeld;
void nameNotes(const NoteDisplay::Note* notes,unsigned count){
  const auto mode=NoteDisplay::Mode(UserSettings::get().noteDisplay);const bool twelve=WebControl::contentTwelveEqual();
  auto& t=noteText;
  if(count==t.count&&mode==t.mode&&twelve==t.twelve&&!memcmp(notes,t.notes,count*sizeof(*notes)))return;
  memcpy(t.notes,notes,count*sizeof(*notes));t.count=uint8_t(count);t.mode=mode;t.twelve=twelve;
  char label[13];
  for(unsigned i=0;i<count;++i){
    label[0]=0;if(notes[i].degree!=NoteDisplay::kNoDegree)WebControl::contentDegreeLabel(notes[i].degree,label,sizeof(label));
    NoteDisplay::name(mode,notes[i],label,t.text[i]);t.lengths[i]=uint8_t(strlen(t.text[i]));
  }
  t.chord[0]=0;if(!twelve||count<3)return;
  // A chord's root reads as the tuning names that note, when it has a short name.
  static char own[12][4];const char* roots[12];
  for(unsigned degree=0;degree<12;++degree){
    WebControl::contentDegreeLabel(degree,label,sizeof(label));const char* name=label;while(*name==' ')++name;
    const size_t n=strlen(name);const bool named=n&&n<sizeof(own[0])&&(name[0]<'0'||name[0]>'9');
    if(named)memcpy(own[degree],name,n+1);
    roots[degree]=named?own[degree]:NoteDisplay::kChromatic[degree];
  }
  NoteDisplay::chord(notes,count,t.chord,roots);
}
// The chord takes the title's place: double size, or bold when it is too long for that.
void drawChord(){
  const char* chord=noteText.chord;const size_t n=strlen(chord);
  if(!n)return;
  if(n<=10){artLabel(2,0,chord,0xffff,MenuDisplay::Art::Big);return;}
  artLabel(2,4,chord,0xffff,MenuDisplay::Art::Bold);artLabel(2+10*7,4,chord+10,0xffff,MenuDisplay::Art::Bold);
}
void drawNoteNames(int top,int bottom,bool allowBig){
  static NoteDisplay::Place places[NoteDisplay::kMaxNotes];
  const unsigned shown=NoteDisplay::arrange(noteText.lengths,noteText.count,top,bottom,allowBig,places);
  for(unsigned i=0;i<shown;++i)artLabel(places[i].x,places[i].y,noteText.text[i],noteText.notes[i].color,places[i].big?MenuDisplay::Art::Big:0);
}
// Performance's ring: the tuning's steps round an octave (or what comes nearest one), the held notes lit on
// them. Steps are read a few after each format, over and over, so nothing has to say when
// a tuning, scale, key or colour changed; a larger tuning shows evenly spaced steps.
MenuDisplay::Ring ringShape;
constexpr unsigned kRingStepsRead=2;bool ringDue=false; // Read in a visit of their own, after a format.
void ringSteps(){
  using Ring=MenuDisplay::Ring;auto& ring=ringShape;static unsigned divisions=0,next=0;
  const unsigned n=std::max(1u,WebControl::contentRingSteps()),shown=std::min(n,Ring::kSteps);
  if(n!=divisions){divisions=n;next=0;ring.steps=0;}
  for(unsigned i=0;i<kRingStepsRead&&i<shown;++i){
    auto& dot=ring.step[next];WebControl::contentRingStep(next*n/shown,dot.place,dot.color);
    ring.steps=uint8_t(std::max<unsigned>(ring.steps,next+1));next=(next+1)%shown;
  }
  const unsigned key=WebControl::contentKeyDegree(),cycle=WebControl::contentDivisions();const bool all=shown==n&&key<cycle&&cycle<=n;
  ring.key=all?uint8_t(key):0xff;ring.cycle=all?uint8_t(cycle):1;
}
// The key and scale in the ring's middle, drawn again when either's name changes.
void ringNames(){
  static char keyShown[13]={},scaleShown[RingLabel::kNameText+1]={};static bool drawn=false;
  const char* key=WebControl::contentKeyLabel();const char* scale=WebControl::activeContentName(3);
  if(!strcmp(scale,"None"))scale="All Notes"; // As the Scales list has it.
  if(!*scale)key="";
  if(drawn&&!strcmp(key,keyShown)&&!strcmp(scale,scaleShown))return;
  snprintf(keyShown,sizeof(keyShown),"%s",key);snprintf(scaleShown,sizeof(scaleShown),"%s",scale);drawn=true;
  ringShape.split=RingLabel::draw(keyShown,scaleShown,ringShape.label);
}
// Lowest first as given; the ring wants them in order round it, each place once.
// centi: how far each sounds from its pitch, hundredths of a cent; none with nullptr.
void ringNotes(const NoteDisplay::Note* notes,unsigned count,const int16_t* centi=nullptr){
  using Ring=MenuDisplay::Ring;auto& ring=ringShape;unsigned used=0;static int32_t sounds[Ring::kNotes];
  for(unsigned i=0;i<count;++i){
    const Ring::Dot dot{WebControl::contentRingPlace(notes[i].pitch),notes[i].color};unsigned at=0;
    while(at<used&&ring.note[at].place<dot.place)++at;
    if((at<used&&ring.note[at].place==dot.place)||used>=Ring::kNotes)continue;
    for(unsigned k=used;k>at;--k){ring.note[k]=ring.note[k-1];sounds[k]=sounds[k-1];}
    ring.note[at]=dot;sounds[at]=int32_t(int64_t(notes[i].pitch)*10000/MusicalPitch::kScale)+(centi?centi[i]:0);++used;
  }
  for(unsigned i=used;i<Ring::kNotes;++i)ring.note[i]={}; // Compared bytewise.
  ring.notes=uint8_t(used);
  // A tuning that Dynamic JI plays with ratios of 11 or 13 has those too.
  const unsigned ratios=DynamicTuning::enabled()?DynamicTuning::ratios():0,limit=ratios<=13?std::max(ratios,RingLabel::kOddLimit):RingLabel::kOddLimit;
  for(unsigned i=0;i<Ring::kNotes;++i){
    ring.pure[i]=0;
    for(unsigned j=i+1;j<used&&i<used;++j)if(RingLabel::pure(sounds[i]-sounds[j],limit))ring.pure[i]|=uint16_t(1u<<j);
  }
}
bool notesScene(uint32_t now,bool names){
  static uint16_t keys[NoteDisplay::kMaxNotes*2];static NoteDisplay::Note held[NoteDisplay::kMaxNotes];
  const unsigned down=MidiOutput::heldKeys(keys,std::size(keys));const auto* map=MidiOutput::currentMap();unsigned count=0;
  for(unsigned i=0;i<down;++i){
    const auto& mapped=NoteSources::entry(keys[i],map);const uint8_t key=NoteSources::keyOf(keys[i]);
    // A note from MIDI In that no key plays is white.
    NoteDisplay::Note note;note.color=key==NoteSources::kNoKey?0xffff:NoteDisplay::legible(LedDiagnostics::keyColor565(key));
    for(unsigned t=0;t<mapped.count&&t<4;++t){note.pitch=mapped.tones[t].pitch.q24;note.degree=mapped.tones[t].degree;note.octave=mapped.tones[t].octave;NoteDisplay::add(held,count,note);}
  }
  notesHeld.update(held,count,now);
  if(!notesHeld.visible(count,now)){notesHeld.clear();return false;}
  ringNotes(notesHeld.notes,notesHeld.count);
  if(!names)return false;
  nameNotes(notesHeld.notes,notesHeld.count);
  auto& art=editorArt;art.traces=art.boxes=art.labels=art.glyphs=art.lines=0;
  // Twelve equal steps keep the first line for the chord, so the notes do not
  // move when one forms; other tunings give the notes every line.
  if(noteText.twelve)drawChord();
  drawNoteNames(noteText.twelve?22:2,58,true); // Clear of the ring's top note.
  scene.art=1;scene.noStatus=1;
  return true;
}
// Dynamic JI on Performance: while notes are held, and for 3 s after, rows 2-5
// show each held note's ratio in its own colour (lowest note first), the drift,
// and a 3.2 s chart of each note's pitch against the tuning's in the same
// colours. Drawn with the editor's display list (the pages never share it).
constexpr uint16_t kJiColors[DynamicTuning::kColors+1]={0x4C7F,0xFACB,0x3E8E,0xC3FF,0xFD84,0x269D,0xFB78,0xA726,0x8410};
constexpr int kJiChartLeft=44,kJiChartTop=34,kJiChartBottom=60;
bool jiScene(uint32_t now,bool names){
  if(!DynamicTuning::enabled())return false;
  static DynamicTuning::View v;DynamicTuning::view(v);
  if(!v.count&&now-DynamicTuning::lastHeldMs()>3000)return false;
  auto& art=editorArt;art.traces=art.boxes=art.labels=art.glyphs=art.lines=0;
  const auto label=[](int x,int y,const char* text,uint16_t color){artLabel(x,y,text,color);};
  // Ratios: each number in its note's colour; other readings in grey.
  int x=2;const int y=int(MenuDisplay::lineY(2))+1;
  bool numbered=v.count>0;for(unsigned k=0;k<v.count;++k)numbered&=v.harmonic[k]!=0;
  if(numbered)for(unsigned k=0;k<v.count&&x<96;++k){
    char text[8];snprintf(text,sizeof(text),v.undertone?"1/%u%s":"%u%s",unsigned(v.harmonic[k]),k+1<v.count?":":"");
    label(x,y,text,kJiColors[std::min<unsigned>(v.color[k],DynamicTuning::kColors)]);x+=int(strlen(text))*6;
  }else if(v.count)label(x,y,v.label,0x8410);
  {char drift[12];const int d=v.drift;snprintf(drift,sizeof(drift),"%s%d.%dc",d<0?"-":"+",std::abs(d)/100,std::abs(d)/10%10);
   label(127-int(strlen(drift))*6,y,drift,0xBDF7);}
  // Chart: the newest sample at the right; each note's line since it began.
  static int16_t history[DynamicTuning::kColors][DynamicTuning::kHistory];int peak=50;
  for(unsigned c=0;c<DynamicTuning::kColors;++c){DynamicTuning::history(c,history[c]);for(auto t:history[c])if(t!=DynamicTuning::kNoSample)peak=std::max(peak,std::abs(int(t)));}
  const int span=(peak+49)/50*50,mid=(kJiChartTop+kJiChartBottom)/2,half=(kJiChartBottom-kJiChartTop)/2; // Tenths of a cent.
  if(art.lines<MenuDisplay::Art::kLines)art.line[art.lines++]={uint8_t(kJiChartLeft),uint8_t(mid),uint8_t(kJiChartLeft+DynamicTuning::kHistory-1),uint8_t(mid),0x4208};
  {char scale[8];snprintf(scale,sizeof(scale),"+%d",span/10);label(kJiChartLeft-4-int(strlen(scale))*6,kJiChartTop-3,scale,0x8410);
   snprintf(scale,sizeof(scale),"-%d",span/10);label(kJiChartLeft-4-int(strlen(scale))*6,kJiChartBottom-10,scale,0x8410);} // Clear of the ring's top.
  unsigned used=0;
  for(unsigned k=0;k<v.count;++k){
    const unsigned c=v.color[k];if(c>=DynamicTuning::kColors||art.traces>=MenuDisplay::Art::kTraces)continue;
    unsigned start=DynamicTuning::kHistory;while(start>0&&history[c][start-1]!=DynamicTuning::kNoSample)--start;
    const unsigned count=DynamicTuning::kHistory-start;if(count<2||used+count>MenuDisplay::Art::kPoints)continue;
    auto& t=art.trace[art.traces];unsigned lo=255,hi=0;
    for(unsigned i=0;i<count;++i){const int py=std::clamp(mid-int(history[c][start+i])*half/span,kJiChartTop,kJiChartBottom);art.ys[used+i]=uint8_t(py);lo=std::min<unsigned>(lo,py);hi=std::max<unsigned>(hi,py);}
    t={uint8_t(kJiChartLeft+start),uint8_t(count),uint8_t(lo),uint8_t(hi),uint16_t(used),kJiColors[c],0,0,0};
    used+=count;++art.traces;
  }
  // The notes on the ring, and their names above the ratios, in the same colours.
  {
    static NoteDisplay::Note notes[NoteDisplay::kMaxNotes];const auto* map=MidiOutput::currentMap();
    const unsigned count=std::min<unsigned>(v.count,NoteDisplay::kMaxNotes);
    for(unsigned k=0;k<count;++k){
      // The key's tone at this note's own pitch names it.
      NoteDisplay::Note note;note.pitch=int32_t(lroundf((69.f+(v.nominal[k]-float(MusicalPitch::kLog2A4Hz*1200.))/100.f)*float(MusicalPitch::kScale)));
      const auto& mapped=NoteSources::entry(v.key[k],map);int32_t nearest=MusicalPitch::kScale/4;
      for(unsigned t=0;t<mapped.count&&t<4;++t){
        const int32_t apart=std::abs(mapped.tones[t].pitch.q24-note.pitch);
        if(apart<nearest){nearest=apart;note.degree=mapped.tones[t].degree;note.octave=mapped.tones[t].octave;}
      }
      note.color=kJiColors[std::min<unsigned>(v.color[k],DynamicTuning::kColors)];notes[k]=note;
    }
    ringNotes(notes,count,v.centi);
    if(names){
      nameNotes(notes,count);
      if(noteText.twelve){drawChord();drawNoteNames(16,24,false);}else drawNoteNames(2,22,false);
      scene.noStatus=1;
    }
  }
  scene.art=1;
  return true;
}
// Performance rows 2-4: the sound, tuning and layout that keys play now, in
// their sections' colours and icons. A sound that is edited or unsaved shows its engine.
void performanceSetup(){
  using Section=MenuDisplay::Section;
  const unsigned engine=unsigned(SynthOutput::selectedInstrument());
  if(const char* off=SynthOutput::offText();*off){textLine(2,off);scene.rowColor[2]=0x8410;}
  else{
    const char* name=SynthOutput::selectedPresetName();char sampler[22]="";
    const auto& stored=UserSettings::get().sound;
    if(engine==6&&stored.medium==UserSettings::Sound::Sampler&&stored.slot==SynthOutput::selectedPreset().slot&&stored.path[0]){
      // A stored instrument's file name without its folder and extension.
      const char* file=strrchr(stored.path,'/');file=file?file+1:stored.path;
      const char* dot=strrchr(file,'.');const unsigned n=std::min<unsigned>(dot?unsigned(dot-file):unsigned(strlen(file)),sizeof(sampler)-1);
      memcpy(sampler,file,n);sampler[n]=0;name=sampler;
    }
    textLine(2,*name?name:presetEngineName(engine));scene.rowColor[2]=presetColor(engine);
  }
  const char* tuning=WebControl::activeContentName(2);const char* layout=WebControl::activeContentName(1);
  scene.icon[2]=MenuDisplay::kIconSound;
  if(*tuning){textLine(3,tuning);scene.rowColor[3]=MenuDisplay::accent(Section::Tuning);scene.icon[3]=MenuDisplay::kIconTuning;}
  if(*layout){textLine(4,layout);scene.rowColor[4]=MenuDisplay::accent(Section::Layout);scene.icon[4]=MenuDisplay::kIconLayout;}
}
void clearArt(){auto& art=editorArt;art.traces=art.boxes=art.labels=art.glyphs=art.lines=0;scene.art=1;}
// What each push of the stick does, around (x,y): bright while the stick
// (offsets from centre, down positive) is pushed that way.
void stickPushes(int x,int y,int gapX,int gapY,int across,int down){
  const auto& c=UserSettings::get().stick;const auto& a=StickJobs::kNames[c.across];const auto& u=StickJobs::kNames[c.upDown];
  const auto label=[&](const char* text,int left,int top,bool pushed){artLabel(left,top,text,pushed?kStickGood:0xffff);};
  const int wide=6*int(strlen(a.less));
  const auto far=[](uint8_t job,int push){return push>=(StickJobs::steps(job)?StickJobs::Flick::kFire:StickJobs::Flick::kRest);};
  label(a.less,x-gapX-wide,y,far(c.across,-across));label(a.more,x+gapX,y,far(c.across,across));
  label(u.more,x-3*int(strlen(u.more)),y-gapY,far(c.upDown,-down));label(u.less,x-3*int(strlen(u.less)),y+gapY,far(c.upDown,down));
}
// Transpose moves by one step, and by about half a semitone once the stick has
// been held a while, so large tunings cross octaves in seconds.
constexpr uint32_t kTransposeStrideMs=1500;
int transposeStride(uint32_t now){return navigation.heldFor(now)<kTransposeStrideMs?1:std::max(1,int(WebControl::contentDivisions()+12)/24);}
// The stick's steps: octaves, tuning steps and profiles, one per flick on
// Performance (or while trying the stick). What a flick did shows briefly.
char stickText[22]="";uint16_t stickTextColor=0;uint32_t stickTextUntil=0;bool stickTextShown=false;
int stickMoves=0,stickProfile=-1,stickLoadingProfile=-1;uint32_t stickAskedAt=0;
constexpr uint32_t kStickTextMs=1500,kStickWaitMs=1000,kStickGiveUpMs=5000;
void stickSays(const char* text,uint16_t color,uint32_t now){
  snprintf(stickText,sizeof(stickText),"%s",text);stickTextColor=color;stickTextUntil=now+kStickTextMs;stickTextShown=true;
  MenuDisplay::touched();MenuDisplay::activity();refreshed=0;
}
void sayProfile(unsigned index,uint32_t now){
  char text[22];snprintf(text,sizeof(text),"%u %s",index+1,Profiles::info(index).name);stickSays(text,MenuDisplay::accent(MenuDisplay::Section::Settings),now);
}
void serviceStickSteps(bool playing,uint32_t now){
  int way=0;const auto job=PerformanceControls::takeStep(way);
  if(stickTextShown&&int32_t(now-stickTextUntil)>=0){stickTextShown=false;refreshed=0;}
  if(!playing){stickMoves=0;stickProfile=stickLoadingProfile=-1;stickTextShown=false;return;}
  const uint16_t scale=MenuDisplay::accent(MenuDisplay::Section::Scale);
  if(job==StickJobs::Octave||job==StickJobs::Step){
    const int by=way*(job==StickJobs::Octave?int(WebControl::contentDivisions()):1),to=WebControl::contentTranspose()+stickMoves+by;
    // An octave that would pass the end of the range is no octave: nothing moves.
    if(std::abs(to)>WebControl::contentMaxTranspose())stickSays(job==StickJobs::Octave?"No further octave":"No further step",scale,now);
    else{stickMoves+=by;stickAskedAt=now;}
  }else if(job==StickJobs::Profile){
    const int count=int(Profiles::kCount),chosen=stickProfile>=0?stickProfile:stickLoadingProfile>=0?stickLoadingProfile:int(Profiles::current())-1;
    int next=-1;
    for(int k=1;next<0&&k<=count;++k){const int i=((chosen<0?(way>0?-1:count):chosen)+way*k+2*count)%count;if(Profiles::info(unsigned(i)).used&&i!=chosen)next=i;}
    if(next<0)stickSays(chosen>=0&&Profiles::info(unsigned(chosen)).used?"No other profile":"No profiles saved",MenuDisplay::accent(MenuDisplay::Section::Settings),now);
    else{stickProfile=next;stickAskedAt=now;sayProfile(unsigned(next),now);}
  }
  if(stickMoves){
    const int to=WebControl::contentTranspose()+stickMoves;
    if(WebControl::adjustContentTranspose(stickMoves)){stickMoves=0;char text[22];snprintf(text,sizeof(text),to?"Transpose %+d":"Transpose 0",to);stickSays(text,scale,now);}
    else if(now-stickAskedAt>=kStickWaitMs){stickMoves=0;stickSays("Busy. Try again",scale,now);}
  }
  if(stickLoadingProfile>=0&&!Profiles::loading()){
    const char* ended=Profiles::takeNotice();
    if(stickProfile<0){if(*ended&&strcmp(ended,Profiles::kLoaded))stickSays(ended,MenuDisplay::accent(MenuDisplay::Section::Settings),now);else sayProfile(unsigned(stickLoadingProfile),now);}
    stickLoadingProfile=-1;
  }else if(stickLoadingProfile>=0&&stickProfile<0)sayProfile(unsigned(stickLoadingProfile),now);
  if(stickProfile>=0&&!Profiles::loading()){
    // A profile waits for the keys, and flicks meanwhile choose another.
    if(keysSounding()){if(now-stickAskedAt>=kStickWaitMs)stickSays("Release keys to load",MenuDisplay::accent(MenuDisplay::Section::Settings),now);}
    else{
      const char* refused=presetAvailable()?Profiles::load(unsigned(stickProfile)):"Busy. Try again";
      if(!*refused){stickLoadingProfile=stickProfile;stickProfile=-1;}
      else if(now-stickAskedAt>=kStickGiveUpMs){stickProfile=-1;stickSays(refused,MenuDisplay::accent(MenuDisplay::Section::Settings),now);}
    }
  }
}
// Setup > Stick > Try it: the stick plays as on Performance, over its picture.
Joystick::Sample stickNow;
void drawStickTry(){
  using namespace MenuDisplay;
  textLine(0,"Try the stick");
  if(stickTextShown){textLine(1,stickText);scene.rowColor[1]=stickTextColor;}else{textLine(1,"Push it, or play");scene.rowColor[1]=0x8410;}
  scene.centerMask|=1u<<1;
  scene.stick=true;scene.stickStep=kStickCheckStep;scene.stickBand=3;
  const int x=stickNow.valid?int(stickNow.x)-2048:0,y=stickNow.valid?int(stickNow.y)-2048:0;
  constexpr int limit=kStickRadius-1;
  scene.stickX=int8_t(std::clamp(x*kStickRadius/2048,-limit,limit));scene.stickY=int8_t(std::clamp(y*kStickRadius/2048,-limit,limit));
  scene.stickFlags|=kStickCursor;scene.stickCentered=std::abs(x)<100&&std::abs(y)<100;
  clearArt();stickPushes(kStickX,kStickY-3,32,39,x,y);
  valueLine(kFooter,"","Click: done");
}
// Save synth preset: the current engine's folders, ready for a new sound.
void openPresetSave(){
  presetSaveMode=true;const unsigned engine=unsigned(SynthOutput::selectedInstrument());
  presetBrowseBase=PresetCatalog::group(engine)*PresetCatalog::kPerEngine;navigation.page=MenuNavigation::Page::PresetEngines;navigation.row=engineMenuRow(engine);
}
// Edit sound. A hold leaves it like any other page. The session (its Undo and
// Compare) stays open so Edit sound returns to the page that was left; it ends
// when the editor is closed or another sound takes the engine.
void closeEditor(){SoundEditor::close();}
bool editorAfterStart=false; // Edit sound is waiting for the sound it started.
bool openEditor(uint32_t now);
// New sound: the synth to start once what plays has stopped; None when idle.
MusicalSpi::Instrument newSoundEngine=MusicalSpi::Instrument::None;uint32_t newSoundAt=0;
bool newSoundAsked=false;     // It has said that the edits are not saved.
}
#include "menu_rows.h"
namespace {
void leaveStickCalibration(){
  navigation.page=stickReturn;navigation.row=stickReturn==Page::Stick?kCalibrateStickRow:0;navigation.wake();
}
// Back to the row the editor opens from.
void toEditSound(){navigation.page=Page::Synth;navigation.row=kEditSoundRow;navigation.requireCenter();}
bool openEditor(uint32_t now){
  if(!editorAvailable())return false;
  if(!SoundEditor::isOpen()){if(!SoundEditor::open(editorHost,now))return false;editorSerial=SynthOutput::soundSerial();editorInstrument=SynthOutput::selectedInstrument();}
  navigation.page=MenuNavigation::Page::SoundEdit;navigation.editing=false;navigation.requireCenter();
  return true;
}
// Starts the new sound once the old one has stopped, wherever the menu has gone.
void serviceNewSound(uint32_t now){
  if(newSoundEngine==MusicalSpi::Instrument::None||SynthOutput::active()||SynthOutput::pending())return;
  const bool started=SynthOutput::startPlain(newSoundEngine);
  if(!started&&now-newSoundAt<3000)return;
  newSoundEngine=MusicalSpi::Instrument::None;refreshed=0;
  if(started)publishSoundLoad();else{editorAfterStart=false;presetNotice="Synth did not start";}
}
// Key controls. While the editor's page is on screen and the player's option
// is on, the editor's lit keys are borrowed from the layout: the event drain
// keeps their presses for the editor (KeyControls) and the LEDs show its
// colours on them. A hold to Performance, or leaving the editor any other way,
// gives every key back.
static_assert(SoundEditor::kControlKeys<=LedDiagnostics::kKeyLights,"Every control key has a light");
bool keysBorrowed=false;uint32_t keyLightsAt=0;
void releaseKeyControls(){
  if(!keysBorrowed)return;
  keysBorrowed=false;KeyControls::gate.borrow(nullptr,0);LedDiagnostics::setKeyLights(nullptr,nullptr,0);LedDiagnostics::setKeyShade(nullptr,0);
}
// changed: the editor just moved; otherwise the lights follow a gliding value at the format's pace.
void serviceKeyControls(uint32_t now,bool changed){
  if(navigation.page!=MenuNavigation::Page::SoundEdit||!SoundEditor::isOpen()){releaseKeyControls();return;}
  if(!changed&&now-keyLightsAt<50)return;
  keyLightsAt=now;
  uint8_t keys[SoundEditor::kControlKeys];uint16_t colors[SoundEditor::kControlKeys];
  const unsigned count=SoundEditor::keyLights(editorHost,keys,colors);
  if(!count){releaseKeyControls();return;}
  if(!keysBorrowed){KeyControls::gate.borrow(keys,count);keysBorrowed=true;LedDiagnostics::setKeyShade(SoundEditor::kFlowerRing,sizeof(SoundEditor::kFlowerRing));}
  LedDiagnostics::setKeyLights(keys,colors,count);
}
// One visit of the editor: the stick as the menu calibrated it, a click, and
// any control keys struck since the last visit.
void serviceEditor(MenuNavigation::Action action,const Joystick::Sample& input,uint32_t now){
  using MenuNavigation::Page;
  SoundEditor::Input in;in.x=int16_t(int(input.x)-2048);in.y=int16_t(int(input.y)-2048);in.deadzone=navigation.deadzone;
  in.valid=input.valid&&navigation.centred();in.click=action==MenuNavigation::Action::Click;
  auto result=SoundEditor::update(editorHost,in,now);
  // At most two presses a visit: each is one edit, like a tap of the stick.
  uint8_t key=0;
  for(unsigned n=0;n<2&&result!=SoundEditor::Result::Close&&result!=SoundEditor::Result::Save&&KeyControls::gate.pop(key);++n)
    if(SoundEditor::keyPress(editorHost,key,now)!=SoundEditor::Result::None){MenuDisplay::touched();if(result==SoundEditor::Result::None)result=SoundEditor::Result::Changed;}
  if(result!=SoundEditor::Result::None){
    refreshed=0;
    if(result==SoundEditor::Result::Close){closeEditor();toEditSound();pendingMove=-1;}
    else if(result==SoundEditor::Result::Save){openPresetSave();navigation.parent=Page::Synth;navigation.requireCenter();presetNotice="";pendingMove=1;}
  }
  serviceKeyControls(now,result!=SoundEditor::Result::None);
}
void serviceReveal(uint32_t now,bool pressed){
  using MenuNavigation::Page;using namespace MenuDisplay;
  const auto page=navigation.page;const bool quick=page==Page::Quick,perf=page==Page::Performance;
  if(!quick||!pressed)revealLocked=false;
  const int16_t target=quick?(revealLocked?kPressed:kFull):0;
  if(page!=revealPage&&(revealPage!=Page::Performance||!quick)&&(revealPage!=Page::Quick||!perf))reveal={0,0,target,target}; // Entered by navigation: no motion.
  revealPage=page;
  const bool holding=navigation.holding()&&(quick||perf);
  if(holding)reveal={navigation.holdStart(),navigation.holdMs,int16_t(perf?0:kFull),int16_t(perf?kPressed:0),kEaseIn};
  else if(reveal.to!=target){
    const int16_t at=value(reveal,now);
    if(reveal.to==kPressed&&target==kFull&&settled(reveal,now))reveal={now,kRevealPopMs,at,kFull,kPop};
    else reveal={now,uint16_t((at>target?at-target:target-at)*250/kFull),at,target,kEaseOut};
    refreshed=0; // Show the release at once, not at the next 50 ms refresh.
  }
  const bool shown=quick||(perf&&(holding||MenuDisplay::value(reveal,now)>0));
  if(holding!=wasHolding||shown!=revealShown)refreshed=0;
  wasHolding=holding;revealShown=shown;
}
void refresh(bool valid) {
  scene={};scene.input=valid;const auto battery=BatteryStatus::cache.sample(millis());
  scene.batteryPercent=battery.percent;scene.charging=battery.chargeKnown&&battery.charging;scene.chargeKnown=battery.chargeKnown;
  scene.volumeStep=battery.volumeStep;scene.volumeOverlay=volumePopup&&battery.volumeStep>=0;scene.volumeMuted=battery.muted;scene.headphones=battery.headphones;scene.alert=alertCode;
  scene.chargeLimit=uint8_t(PowerControl::settings().chargeLimitPct());
  // Running from the battery proves there is one, whatever the gauge says.
  scene.powerFlags=uint8_t((PowerControl::notice().kind==PowerControl::Notice::Drain?MenuDisplay::kPowerDraining:0)|
    (battery.absent&&!PowerControl::batteryPowered()?MenuDisplay::kPowerAbsent:0));
  using MenuNavigation::Page;
  using Section=MenuDisplay::Section;
  if(powerCard==PowerControl::Notice::Drain){
    scene.powerSince=powerCardAt;scene.section=Section::Presets;scene.power=MenuDisplay::kPowerDrain;
    textLine(0,"Battery fault");
    textLine(5,"Losing charge");textLine(6,"Charging stopped");
    textLine(8,"Unplug USB, remove");textLine(9,"the battery");
    textLine(MenuDisplay::kFooter,"Click to dismiss");
    scene.rowColor[5]=scene.rowColor[6]=MenuDisplay::accent(scene.section);
    scene.centerMask=uint16_t((1u<<5)|(1u<<6)|(1u<<8)|(1u<<9)|(1u<<MenuDisplay::kFooter));
    return;
  }
  if(powerCard!=PowerControl::Notice::None){
    // Playing continues underneath; any joystick action dismisses the card.
    // The renderer adds the brackets, battery glyph and big percentage above.
    scene.powerSince=powerCardAt;
    if(powerCard==PowerControl::Notice::Warning){
      scene.section=Section::Tuning;scene.power=MenuDisplay::kPowerWarning;textLine(0,"Low battery");
      const unsigned saver=PowerControl::settings().saverPct();
      if(saver)numberLine(6,"Lights off at ",saver,"%");else textLine(6,"Charge soon");
      textLine(MenuDisplay::kFooter,"Plug in to charge");
    }else{
      scene.section=Section::Presets;scene.power=MenuDisplay::kPowerSaver;textLine(0,"Power saving");
      textLine(6,"Lights off to");textLine(7,"save power");
      textLine(MenuDisplay::kFooter,"USB restores lights");
    }
    textLine(9,"Keep playing");scene.rowColor[9]=MenuDisplay::accent(Section::Layout);
    scene.centerMask=uint16_t((1u<<6)|(1u<<7)|(1u<<9)|(1u<<MenuDisplay::kFooter));
    return;
  }
  if(sketchCard&&navigation.page==sketchCardPage){drawSketchCard();return;}
  scene.section=(navigation.page==Page::SamplerInstruments||navigation.page==Page::SamplerFolders||navigation.page==Page::PresetEngines||soundPage(navigation.page)||navigation.page==Page::PresetFolders||navigation.page==Page::Synth||navigation.page==Page::Presets||navigation.page==Page::SavePreset||navigation.page==Page::ConfirmPreset||navigation.page==Page::Metronome||navigation.page==Page::Arpeggiator||navigation.page==Page::Glide||navigation.page==Page::NewSound)?Section::Presets:(navigation.page==Page::Content||navigation.page==Page::ContentFolders)?(navigation.category==1?Section::Layout:navigation.category==2?Section::Tuning:navigation.category==3?Section::Scale:Section::Presets):(navigation.page==Page::DynamicJi||navigation.page==Page::RetuneMotion||navigation.page==Page::PurityMotion)?Section::Tuning:navigation.page==Page::Lights?Section::Colors:navigation.page==Page::Performance||navigation.page==Page::Quick?Section::Performance:Section::Settings;
  if(navigation.page==Page::Sketchbook||navigation.page==Page::SketchIdea||(sketchSoundIdea&&soundPage(navigation.page)))scene.section=Section::Sketchbook;
  auto line=textLine;
  const ListPage* const listed=listPage(navigation.page);
  if(listed)drawListPage(*listed);
  else if(navigation.page==Page::Sketchbook||navigation.page==Page::SketchIdea){drawSketchbook();
  }else if(navigation.page==Page::SamplerInstruments||navigation.page==Page::SamplerFolders){
    const bool root=navigation.page==Page::SamplerFolders;line(0,root?"EmberTape library":"EmberTape sounds");const auto& samples=root?SamplerLibrary::directory():SamplerLibrary::catalog();const unsigned count=samples.count()+1,first=firstVisibleRow();scene.selected=navigation.row-first+1;
    for(unsigned r=first;r<count&&r<first+MenuDisplay::kVisibleOptions;++r){const unsigned i=r-first+1;if(r==samples.count())line(i,"Refresh SD library");else{line(i,samples.name(r));if(SynthOutput::active()&&SynthOutput::selectedInstrument()==MusicalSpi::Instrument::Sampler&&(!root||r<SamplerLibrary::kFixedRows)&&SamplerLibrary::selected()==samples.source(r))scene.confirmed=i;}}
    const auto load=SynthOutput::samplerStatus();
    if(noticeUntil&&int32_t(noticeUntil-millis())>0)line(MenuDisplay::kFooter,busyNotice);
    else if(SamplerLibrary::busy()||*SamplerLibrary::notice())line(MenuDisplay::kFooter,SamplerLibrary::notice());
    else if(SynthOutput::pending())line(MenuDisplay::kFooter,"Preparing instrument...");
    else if(load.phase==3)line(MenuDisplay::kFooter,"Load failed. Retry");
    else if(load.phase==1)line(MenuDisplay::kFooter,"Loading - 4 notes");
    else valueLine(MenuDisplay::kFooter,"\x1b Back",navigation.row==samples.count()?"Refresh \x1a":root&&navigation.row>=SamplerLibrary::kFixedRows?"Enter \x1a":"Load \x1a");
  }else if(navigation.page==Page::ConfirmPreset){
    line(0,"Replace preset?");numericValue(2,"Preset",presetSlot+1);line(4,"Replace saved sound");line(5,"with current sound?");valueLine(MenuDisplay::kFooter,"\x1b Back","Save \x1a");
  }else if(soundPage(navigation.page)){
    const bool favorites=navigation.page==Page::PresetFavorites;
    const auto title=presetIndex?presetIndex->title():PresetBrowser::Name{};
    const bool forIdea=sketchSoundIdea!=0;
    const bool ideaPlaying=forIdea&&Sketchbook::playingId()==sketchSoundIdea;
    line(0,favorites?"Favorites":navigation.page==Page::PresetAll?"All presets":title.text[0]?title.text:forIdea?"Sound for idea":"Presets");
    const unsigned first=firstVisibleRow(),count=favorites?visibleFavoriteCount():presetOffset()+(presetIndex?presetIndex->count():0);
    scene.selected=navigation.row-first+1;scene.soundMarkers=true;
    if(!count&&favorites){line(1,"No favorites");line(2,"Star sounds in Sync");}
    else if(!count&&presetIndex&&presetIndex->ready())line(1,"No presets");
    for(unsigned r=first;r<count&&r<first+MenuDisplay::kVisibleOptions;++r){
      const unsigned i=r-first+1;const auto choice=browserSound(r);
      if(!favorites&&r<presetOffset()){line(i,r==0?"Favorites":"All presets");continue;}
      const auto name=browserName(r);
      line(i,name.text[0]?name.text:name.engine?"Unnamed":"Reading...");
      if(!choice){valueLine(i,scene.lines[i],">");continue;}
      scene.rowColor[i]=presetColor(browserEngine(choice,name));
      // For an idea: its own sound has the check, the sound playing it the headphones.
      if(forIdea?browserIdentified(r).matches(sketchSoundOwn):choice.matches(confirmedSound))scene.confirmed=i;
      if(forIdea?ideaPlaying&&!Sketchbook::loading()&&choice.matches(sketchTried):choice.matches(audiblePreview)&&SynthOutput::playable())scene.previewed=i;
    }
    if(ideaPlaying&&Sketchbook::loading())line(MenuDisplay::kFooter,"Loading preview...");
    else if(auditionJob==AuditionJob::Preview)line(MenuDisplay::kFooter,"Loading preview...");
    else if(auditionJob==AuditionJob::Restore)line(MenuDisplay::kFooter,"Restoring sound...");
    else if(auditionJob==AuditionJob::Select)line(MenuDisplay::kFooter,"Loading preset...");
    else if(presetNotice[0])line(MenuDisplay::kFooter,presetNotice);
    else if(*SynthOutput::offText())line(MenuDisplay::kFooter,SynthOutput::offText());
    else if(!favorites&&!presetIndex)line(MenuDisplay::kFooter,"Catalog memory full");
    else if(!favorites&&!presetIndex->ready())line(MenuDisplay::kFooter,"Reading catalog...");
    else valueLine(MenuDisplay::kFooter,"\x1b Back",!favorites&&!browserSound(navigation.row)?"Enter \x1a":forIdea?"Assign \x1a":"Select \x1a");
  }else if(navigation.page==Page::PresetEngines||navigation.page==Page::PresetFolders||navigation.page==Page::Presets||navigation.page==Page::SavePreset){
    const auto page=navigation.page;line(0,page==Page::PresetEngines?"Engines":page==Page::PresetFolders?presetEngineName(PresetCatalog::engine(presetBrowseBase)):page==Page::Presets?"Presets":"Save preset");
    const auto catalog=SynthOutput::presetJobState();const bool reading=presetNamesLoading(catalog);
    // Browse progress publishes completed cache rows, not display rows. Keep
    // sparse folders in their saved order while later names are still loading.
    const unsigned ready=!reading?32:PresetCatalog::base(catalog.slot)!=presetBrowseBase?0:LibraryBrowser::progressRows(catalog.progress);
    scene.selected=navigation.row+1;scene.edited=navigation.editing?scene.selected:-1;
    if(page==Page::PresetEngines){for(unsigned r=0;r<MenuNavigation::State::rowCount(page);++r)line(r+1,r==0?(presetSaveMode?"Favorites (load only)":"Favorites"):r==kSamplerMenuRow?"EmberTape":presetEngineName(PresetCatalog::engine(presetMenuGroup(r)*PresetCatalog::kPerEngine)));}
    else {
      const unsigned first=firstVisibleRow(),count=page==Page::PresetFolders?folderRows():soundRows();scene.selected=navigation.row-first+1;
      for(unsigned r=first;r<count&&r<first+MenuDisplay::kVisibleOptions;++r){char name[40];
       if(page==Page::PresetFolders){const auto entry=presetEntry(r);const auto folder=SynthOutput::presetFolder(entry.folder);
        if(entry.sound>=0){const bool used=folder.mask&(uint32_t(1)<<entry.sound),waiting=used&&(PresetCatalog::folder(presetBrowseBase)!=entry.folder||unsigned(entry.sound)>=ready);const auto label=waiting?SynthOutput::PresetLabel{}:SynthOutput::presetLabel(presetBrowseBase/1024*1024+entry.folder*32+entry.sound);snprintf(name,sizeof(name),"%s",used?(waiting?"Loading...":label.name[0]?label.name:"Unavailable"):"Save new preset");valueLine(r-first+1,name,waiting?"":used?(presetSaveMode?"Saved":""):"New");}
        else{snprintf(name,sizeof(name),"%s",folder.mask?folder.name:presetSaveMode?"New folder":"No presets");line(r-first+1,name);}}
       else {const unsigned row=soundRow(r),id=presetBrowseBase+row;const bool used=savedSlots&(uint32_t(1)<<row),waiting=used&&row>=ready;const auto label=waiting?SynthOutput::PresetLabel{}:SynthOutput::presetLabel(id);snprintf(name,sizeof(name),"%s",used?(waiting?"Loading...":label.name[0]?label.name:"Unavailable"):presetSaveMode?"Save new preset":"Empty folder");valueLine(r-first+1,name,waiting?"":used?"Saved":presetSaveMode?"New":"");}
      }
    }
    if(noticeUntil&&int32_t(noticeUntil-millis())>0)line(MenuDisplay::kFooter,busyNotice);
    else if(reading)line(MenuDisplay::kFooter,"Reading names...");
    else if(*presetNotice)line(MenuDisplay::kFooter,presetNotice);
    else valueLine(MenuDisplay::kFooter,"\x1b Back",page==Page::PresetFolders&&!presetSaveMode&&presetEntry(navigation.row).sound>=0?"Load \x1a":page==Page::Presets?((savedSlots&(uint32_t(1)<<soundRow(navigation.row)))?"Load \x1a":"Empty slot"):page==Page::SavePreset?"Save \x1a":"Enter \x1a");
  }else if(navigation.page==Page::SoundEdit){SoundEditor::draw(editorHost,scene,editorArt,millis());
  }else if(navigation.page==Page::JoystickCalibration){drawStick();
  }else if(navigation.page==Page::StickTry){drawStickTry();
  }else if(navigation.page==Page::StickCheck){drawStickCheck();
  }else if(navigation.page==Page::Calibration){DeviceCalibration::draw(scene);
  }else if(navigation.page==Page::Performance||navigation.page==Page::Quick){
    // Performance clears before its ring grows into the quick menu's hexagon.
    // A seated quick menu carries no text; one reached without a hold is seated.
    const bool quick=navigation.page==Page::Quick;
    const bool moving=wasHolding||!MenuDisplay::settled(reveal,millis());
    if(!quick||moving){
      // While notes show, their names take the title, the status row and the setup names.
      const uint32_t at=millis();const bool names=UserSettings::get().noteDisplay!=NoteDisplay::Off;
      scene.ring=1;ringDue=true;ringNotes(nullptr,0);ringNames();
      const bool ji=jiScene(at,names),notes=ji?names:notesScene(at,names);
      // One status row: a problem replaces the reminder of what the stick does.
      const auto cal=Calibration::summary();
      bool reminder=false,uncalibrated=false;
      if(!notes){
        line(0,"HexBoard");
        if(!valid)line(1,"Joystick unavailable");
        else if((uncalibrated=cal.valid_keys<HexBoardHardware::kLedCount)){numberLine(1,"Calibrated ",cal.valid_keys,"/133");scene.rowColor[1]=MenuDisplay::accent(Section::Presets);}
        else if(const auto& stick=UserSettings::get().stick;stick.across!=StickJobs::Off||stick.upDown!=StickJobs::Off){
          // The ways the stick has a job, as arrows, and the job.
          char text[22];const bool across=stick.across!=StickJobs::Off,upDown=stick.upDown!=StickJobs::Off;
          snprintf(text,sizeof(text),"%s%s%s%s%s",across?"\x11\x10 ":"",across?StickJobs::kNames[stick.across].brief:"",across&&upDown?" ":"",upDown?"\x1e\x1f ":"",upDown?StickJobs::kNames[stick.upDown].brief:"");
          line(1,text);scene.rowColor[1]=0x8410;reminder=true;}
      }
      if(!ji&&!notes){performanceSetup();}
      sketchTapeScene(millis());
      if(stickTextShown){textLine(MenuDisplay::kFooter,stickText);scene.rowColor[MenuDisplay::kFooter]=stickTextColor;scene.centerMask|=uint16_t(1u<<MenuDisplay::kFooter);}
      else if(valid){valueLine(MenuDisplay::kFooter,"Hold","2x click");scene.icon[MenuDisplay::kFooter]=MenuDisplay::kIconMenu;scene.keepHint=1;}
      // Played for long, the page would hold the same pixels lit. Resting, the
      // title, status icons and reminders leave; the names and an incomplete
      // calibration fall to half, then leave too, so only the tape stays lit.
      // A click brings everything back. A missing stick, which no click can
      // answer, stays. The ring's steps go with the names; held notes stay lit.
      scene.restHide=uint16_t(1u|1u<<MenuDisplay::kFooter|MenuDisplay::kRestStatus|(reminder?1u<<1:0u));
      scene.restDim=uint16_t(7u<<2|(uncalibrated?1u<<1:0u));
    }
    scene.pie=quick||revealShown;
    scene.reveal=quick&&!wasHolding&&reveal.to!=MenuDisplay::kFull&&reveal.to!=MenuDisplay::kPressed?MenuDisplay::Tween{0,0,MenuDisplay::kFull,MenuDisplay::kFull}:reveal;
    if(quick)scene.sector=navigation.sector;
  }else if((navigation.page==Page::Content||navigation.page==Page::ContentFolders)&&navigation.category>=1&&navigation.category<=3){
    line(0,categories[navigation.category]);const unsigned offset=contentOffset();const unsigned count=WebControl::contentBrowseCount()+offset;
    const unsigned first=firstVisibleRow();
    scene.selected=count?navigation.row-first+1:-1;
    if(!count)line(2,"Select a tuning first");
    scene.edited=navigation.editing?scene.selected:-1;
    const auto current=WebControl::currentContentIndex(navigation.category);
    const auto preview=WebControl::previewContentIndex(navigation.category);
    for(unsigned r=first;r<count&&r<first+MenuDisplay::kVisibleOptions;++r){
      const unsigned i=r-first+1;
      if(navigation.category==2&&r==0)toggleLine(i,"Dynamic JI",DynamicTuning::enabled());
      else if(navigation.category==2&&r==1&&offset==2)valueLine(i,"Dynamic JI settings","Open");
      else if(navigation.category==3&&r==MenuNavigation::ScaleRow::Transpose){char steps[8];snprintf(steps,sizeof(steps),WebControl::contentTranspose()?"%+d":"%d",WebControl::contentTranspose());valueLine(i,"Transpose",steps);}
      else if(navigation.category==3&&r==MenuNavigation::ScaleRow::Key)valueLine(i,"Key",WebControl::contentKeyLabel());
      else if(navigation.category==3&&r==MenuNavigation::ScaleRow::Lock)toggleLine(i,"Scale Lock",WebControl::contentScaleLock());
      else {const bool folder=WebControl::contentBrowseIsFolder(r-offset);valueLine(i,WebControl::contentBrowseName(r-offset),folder?"Open":"");const auto ordinal=WebControl::contentBrowseOrdinal(r-offset);if(!folder){if(ordinal==current)scene.confirmed=i;else if(ordinal==preview)scene.previewed=i;}
        // A layout that holds the board differently from the chosen one, or a tuning that
        // would open with one, shows which way to turn the board for it.
        if((navigation.category==1||navigation.category==2)&&!folder&&!UserSettings::get().upright){const int turn=WebControl::contentBrowseTurn(r-offset),chosen=WebControl::layoutTurn();if(turn>=0&&chosen>=0&&turn!=chosen)scene.turn[i]=uint8_t((turn-chosen)&3);}}
    }
    if(WebControl::contentBrowseFailed())line(MenuDisplay::kFooter,"Read failed. Go back");
    else if(!WebControl::contentBrowseReady())line(MenuDisplay::kFooter,"Reading names...");
    else if(*WebControl::contentOperationStatus())line(MenuDisplay::kFooter,WebControl::contentOperationStatus());
    else if(noticeUntil&&int32_t(noticeUntil-millis())>0)line(MenuDisplay::kFooter,busyNotice);
    else valueLine(MenuDisplay::kFooter,navigation.editing?"\x1b Done":"\x1b Back",navigation.editing?"\x18\x19 Adjust":dynamicJiRow(navigation.row)?(navigation.row==0?"Toggle \x1a":"Open \x1a"):(navigation.category==3&&navigation.row==MenuNavigation::ScaleRow::Lock)?"Toggle \x1a":(navigation.category==3&&navigation.row<MenuNavigation::ScaleRow::Lock)?"Edit \x1a":WebControl::contentBrowseIsFolder(navigation.row-offset)?"Open \x1a":"Select \x1a");
  }else if(navigation.page==Page::Diagnostics){
    line(0,"Scanner");HallScanFrame frame;
    if(HallScannerRuntime::copyLatestFrame(frame)){
      numericValue(1,"Scan complete",frame.scan_us," us");
      numberLine(2,"Period: ",frame.frame_period_us," us");
      if(frame.frame_period_samples){
        numericValue(3,"Jitter",frame.frame_period_jitter_us," us");
        numberLine(4,"Overruns: ",frame.window_settle_overruns);
        numericValue(5,"Min col slack",frame.window_settle_slack_min_us," us");
      }else line(3,"Timing warming up");
      line(7,"\x1a Reset timing");line(8,"Stats since reset");
    }else {line(1,"Scanner stopped");line(7,"\x1a Start scanner");}
    numberLine(6,"Calibrated: ",Calibration::summary().valid_keys,"/133");
    line(MenuDisplay::kFooter,"\x1b Back / hold exit");
  }else{
    line(0,categories[navigation.category]);line(2,"Saved library pending");
    line(3,"Use HexBoard Sync");line(5,"Active sound remains");line(MenuDisplay::kFooter,"\x1b Back / hold exit");
  }
  const int patchProgress=SamplerLibrary::loading()?std::max(0,SynthOutput::loadProgress()):SynthOutput::presetJobState().phase==SynthOutput::kPresetWorking?SynthOutput::presetJobState().progress:SynthOutput::loadProgress();
  scene.patchLoading=patchProgress>=0;
  scene.loadProgress=SamplerLibrary::loading()?std::max(0,patchProgress):loadFeedback.update(scene.patchLoading?patchProgress:WebControl::contentLoadProgress(),scene.patchLoading,millis());
  // Parent section for the header breadcrumb.
  const auto page=navigation.page;
  if(sketchSoundIdea&&soundPage(page)){} // Choosing for an idea: the Sketchbook's colour says where.
  else if(listed){if(listed->crumb>=0)crumb(listed->crumb==5?"Setup":categories[listed->crumb],listed->crumb);}
  else if(page==Page::PresetLibrary||soundPage(page)||page==Page::PresetEngines||page==Page::PresetFolders||page==Page::Presets||page==Page::SavePreset||page==Page::ConfirmPreset||
     page==Page::SamplerFolders||page==Page::SamplerInstruments)crumb("Synth",0);
  else if(page==Page::Diagnostics||page==Page::Calibration||page==Page::JoystickCalibration)crumb("Setup",5);
  else if(page==Page::Content&&navigation.category>=1&&navigation.category<=3)crumb(categories[navigation.category],int8_t(navigation.category));
  // In-progress notices ("...") shimmer; titles do not.
  for(unsigned i=1;i<MenuDisplay::kRows;++i){const unsigned n=strlen(scene.lines[i]);if(n>=3&&!strcmp(scene.lines[i]+n-3,"..."))scene.shimmerMask|=uint16_t(1u<<i);}
  // The editor's own pages slide like the menu's.
  const uint8_t view=page==Page::SoundEdit?SoundEditor::view():0;
  if(page==formattedPage&&view!=editorView){++moveSerial;pageMove=SoundEditor::move();}
  editorView=view;
  if(page!=formattedPage){++moveSerial;pageMove=pendingMove;formattedPage=page;}
  pendingMove=0;scene.moveSerial=moveSerial;scene.move=pageMove;scene.flashSerial=flashSerial;
}
}
namespace DeviceMenu {
SoundLoad soundLoad(){return soundLoadState;}

void printStatus(Stream& out){
  const auto display=MenuDisplay::status();const auto input=Joystick::sample();
  out.print("menu,updating=");out.print(updateVisible);out.print(",update_progress=");out.print(int(scene.progress));out.print(",syncing=");out.print(syncVisible);if(syncVisible){out.print(",sync_label=");out.print(scene.lines[2]);}
  out.print(",velocity_engine=");out.print(unsigned(ThresholdStrike::config().engine.kind));out.print(",metronome=");out.print(Performance::metronome().enabled);
  out.print(",content_rows=");out.print(navigation.contentRows);out.print(",content_loaded_rows=");out.print(WebControl::contentBrowseLoaded());out.print(",content_page_first=");out.print(WebControl::contentBrowseFirst());out.print(",content_cache_ready=");out.print(WebControl::contentBrowseReady());
  out.print(",sampler_rows=");out.print(SamplerLibrary::catalog().count());out.print(",sampler_ready=");out.print(SamplerLibrary::catalog().ready);out.print(",sampler_source=");out.print(SamplerLibrary::selected());
  out.print(",preset_job=");out.print(presetJob);out.print(",preset_slots=");out.print(savedSlots);out.print(",preset_max_us=");out.print(presetMaxUs);
  out.print(",load_progress=");out.print(int(scene.loadProgress));out.print(",loading_patch=");out.print(scene.patchLoading);
  out.print(",page=");out.print(unsigned(navigation.page));
  out.print(",joystick_stage=");out.print(unsigned(stickWizard.stage));out.print(",joystick_check=");out.print(unsigned(bootCheck.state));
  out.print(",joystick_save_max_us=");out.print(stickSaveMaxUs);out.print(",pedal_save_max_us=");out.print(pedalSaveMaxUs);
  out.print(",power_notice=");out.print(shutdownShown?(shutdownHold?"hold":"shutdown"):powerCard==PowerControl::Notice::Drain?"drain":powerCard==PowerControl::Notice::Saver?"saver":powerCard==PowerControl::Notice::Warning?"warning":"none");out.print(",joystick_play=");out.print(playMode());
  out.print(",calibration_stage=");out.print(unsigned(DeviceCalibration::stage()));
  out.print(",editor=");out.print(SoundEditor::isOpen()?SoundEditor::pageName():"closed");out.print(",art_traces=");out.print(scene.art?editorArt.traces:0);out.print(",art_boxes=");out.print(scene.art?editorArt.boxes:0);
  if(navigation.page==MenuNavigation::Page::SoundEdit&&SoundEditor::isOpen()&&scene.selected>=0&&scene.selected<int(MenuDisplay::kRows)){
    // Bench: the editor's selected row as drawn.
    out.print(",editor_row=");out.print(scene.lines[scene.selected]);out.print(",editor_value=");out.print(scene.values[scene.selected]);
  }
  out.print(",key_controls=");out.print(keysBorrowed);
  out.print(",editing=");out.print(navigation.editing);out.print(",row=");out.print(navigation.row);out.print(",sector=");out.print(int(navigation.sector));
  out.print(",screen_turn=");out.print(screenTurn);out.print(",display_orientation=");out.print(MenuDisplay::orientation());
  out.print(",input_valid=");out.print(input.valid);out.print(",x=");out.print(input.x);out.print(",y=");out.print(input.y);
  out.print(",pressed=");out.print(input.pressed);out.print(",display_ready=");out.print(display.ready);
  out.print(",display_fault=");out.print(display.fault);out.print(",blanked=");out.print(display.blanked);out.print(",frames=");out.print(display.frames);
  const auto battery=BatteryStatus::cache.sample(millis());out.print(",battery_pct=");out.print(battery.percent);out.print(",battery_absent=");out.print(battery.absent);out.print(",charge_known=");out.print(battery.chargeKnown);out.print(",charging=");out.print(battery.charging);
  out.print(",battery_rate_pct_per_hr_x10=");if(battery.rate==BatteryStatus::kRateUnknown)out.print("unknown");else out.print(BatteryStatus::rateTenthsPerHour(battery.rate));
  out.print(",volume_step=");out.print(battery.volumeStep);out.print(",volume_muted=");out.print(battery.muted);out.print(",headphones=");out.print(battery.headphones);out.print(",volume_overlay=");out.print(volumePopup);out.print(",alert=");out.print(alertCode);out.print(",last_alert=");out.print(Alerts::latest.code);
  out.print(",dma_retries=");out.print(display.retries);out.print(",oled_spi_hz=");out.print(MenuDisplay::spiHz());
  out.print(",oled_strips=");out.print(display.strips);out.print(",oled_contrast=");out.print(display.contrast);
  out.print(",input_max_us=");out.print(inputMaxUs);out.print(",format_max_us=");out.print(formatMaxUs);
  out.print(",display_max_us=");out.println(displayMaxUs);
  if(keysBorrowed)LedDiagnostics::printKeyLights(out);
  // The page's text as last formatted, row=label|value, for bench checks without a camera.
  out.print("menu_scene");
  for(unsigned i=0;i<MenuDisplay::kRows;++i){
    if(!scene.lines[i][0]&&!scene.values[i][0])continue;
    out.print(',');out.print(i);out.print('=');
    for(const char* text:{scene.lines[i],scene.values[i]}){
      if(text==scene.values[i]){if(!*text)break;out.print('|');}
      for(;*text;++text)out.print(*text>=32&&*text<127&&*text!=','?*text:' ');
    }
  }
  out.println();
}
void benchmark(){benchmarkUntil=millis()+45000;}
void resetTiming(){inputMaxUs=formatMaxUs=displayMaxUs=0;}
bool nextVisit(uint32_t now,uint32_t& at){return MenuDisplay::transferDue(now,at);}
bool browseContent(unsigned category,unsigned ordinal){
  if(updateVisible||stickWizard.stage!=JoystickCalibration::Stage::Off||DeviceCalibration::active()||category<1||category>3||ordinal>=WebControl::contentCount(category))return false;
  navigation.page=MenuNavigation::Page::ContentFolders;navigation.category=category;contentSeek=ordinal;contentFolder=-1;WebControl::browseContent(category,-1,0);
  navigation.row=0;navigation.editing=false;navigation.requireCenter();
  refreshed=0;menuWakeRequested=true;MenuDisplay::activity();return true;
}
// Leaving any key calibration screen returns to the row that opened it.
static unsigned calibrationRow=kCalibrateAllRow;
static void leaveKeyCalibration(){navigation.page=MenuNavigation::Page::CalibrateKeys;navigation.row=calibrationRow;navigation.requireCenter();}
bool calibrate(DeviceCalibration::Mode mode){
  if(updateVisible||stickWizard.stage!=JoystickCalibration::Stage::Off||!DeviceCalibration::begin(mode))return false;
  calibrationRow=navigation.page==MenuNavigation::Page::CalibrateKeys?navigation.row:kCalibrateAllRow;
  navigation.page=MenuNavigation::Page::Calibration;navigation.editing=false;
  navigation.requireCenter();refreshed=0;MenuDisplay::activity();return true;
}
bool openPower(){
  if(updateVisible||shutdownShown||DeviceCalibration::active()||stickWizard.stage!=JoystickCalibration::Stage::Off)return false;
  navigation.page=MenuNavigation::Page::Power;navigation.parent=MenuNavigation::Page::Settings;navigation.row=0;navigation.editing=false;
  navigation.requireCenter();refreshed=0;menuWakeRequested=true;MenuDisplay::activity();return true;
}
bool calibrateJoystick(){
  if(updateVisible||DeviceCalibration::active()||stickWizard.stage!=JoystickCalibration::Stage::Off)return false;
  WebControl::endContentPreview();stickWizard.begin();stickNotice="";stickReturn=MenuNavigation::Page::Stick;bootCheck.dismiss();
  navigation.page=MenuNavigation::Page::JoystickCalibration;navigation.editing=false;
  refreshed=0;MenuDisplay::activity();return true;
}
void cancelCalibration(){
  if(stickWizard.stage!=JoystickCalibration::Stage::Off){
    stickWizard.cancel();
    if(stickWizard.stage==JoystickCalibration::Stage::Off){leaveStickCalibration();refreshed=0;}
    return;
  }
  if(!DeviceCalibration::active())return;
  DeviceCalibration::cancel();
  if(!DeviceCalibration::active()){leaveKeyCalibration();refreshed=0;}
}
// A new board's settings. Calibration, the playing sound, the volume and
// everything in the libraries stay.
bool restoreDefaults(){
  if(!presetAvailable()||!WebControl::restoreDefaults())return false;
  const auto& settings=UserSettings::get();
  navigation.deadzone=settings.deadzone;navigation.holdMs=UserSettings::stickHoldMs();
  PowerControl::applyPreferences();
  LedDiagnostics::setLightsOn(settings.lights);MidiOutput::setUsb(settings.usbMidi);MidiOutput::setTrs(!settings.trsMidiOff);MidiOutput::configure(settings.midi);MidiIn::configure(settings.midiIn);
  PerformanceControls::configure({});PerformanceControls::save();
  return true;
}
void begin(){if(!displayBegun){
 const auto& settings=UserSettings::get();
 navigation.deadzone=settings.deadzone;navigation.holdMs=UserSettings::stickHoldMs();
 // The panel starts turned for the remembered layout, before content loads.
 setTurn(settings.upright?0:settings.turn);
 Joystick::loadCalibration();PerformanceControls::load();MenuDisplay::begin();MenuDisplay::setArt(&editorArt);MenuDisplay::setRing(&ringShape);MenuDisplay::setTurnKeys(turnKeys);displayBegun=true;
}}
void audioUpdate(AudioStage stage,uint32_t done,uint32_t total,const char* detail){
  begin();scene={};updateVisible=true;
  updateFinished=stage==AudioStage::Complete||stage==AudioStage::Failed;
  updateFinishedAt=millis();
  textLine(0,"Audio update");
  const char* names[]={"Starting RAM loader","Writing audio flash","Verifying / reboot","Update complete","Update failed"};
  textLine(2,names[unsigned(stage)]);
  if(stage==AudioStage::Transfer||stage==AudioStage::Verify||stage==AudioStage::Complete){
    scene.progress=stage==AudioStage::Complete?100:stage==AudioStage::Verify?99:total?uint64_t(done)*99/total:0;
    numericValue(4,"Progress",scene.progress,"%");
    if(total){numberLine(5,"",done/1024," KB");char value[22];memcpy(value,scene.lines[5],22);valueLine(5,"Written",value);}
  }
  if(stage==AudioStage::Failed){textLine(4,detail);textLine(MenuDisplay::kFooter,"Retry audio update");}
  else if(!updateFinished)textLine(MenuDisplay::kFooter,"Keep power connected");
  MenuDisplay::activity();MenuDisplay::service(scene);
}
void syncProgress(const char* label,uint32_t done,uint32_t total){
  if(updateVisible)return;   // An audio update owns the panel.
  if(!total){if(syncVisible){syncVisible=false;refreshed=0;}return;}
  begin();scene={};syncVisible=true;syncReportedAt=millis();
  textLine(0,"HexBoard Sync");textLine(2,label);
  scene.progress=int8_t(std::min<uint64_t>(100,uint64_t(std::min(done,total))*100/total));
  numericValue(4,"Progress",uint32_t(scene.progress),"%");
  textLine(MenuDisplay::kFooter,"Keep USB connected");
  MenuDisplay::activity();MenuDisplay::service(scene);
}
void samplerLoadRequested(){samplerFeedbackAt=millis();samplerFeedbackFrame=MenuDisplay::status().frames;refreshed=0;MenuDisplay::activity();}
bool samplerLoadFeedbackReady(){const auto display=MenuDisplay::status();return !display.ready||display.fault||uint32_t(display.frames-samplerFeedbackFrame)>=2||uint32_t(millis()-samplerFeedbackAt)>=100;}
bool serviceAudioUpdate(){
  if(syncVisible&&!updateVisible){
    // Sync reports at least every second while it works; silence means it stopped.
    if(millis()-syncReportedAt>=4000){syncVisible=false;refreshed=0;return false;}
    MenuDisplay::activity();MenuDisplay::service(scene);return true;
  }
  if(!updateVisible){if(SamplerLibrary::loading()&&scene.patchLoading){MenuDisplay::activity();MenuDisplay::service(scene);}return false;}
  if(updateFinished&&millis()-updateFinishedAt>=3000){updateVisible=false;refreshed=0;return false;}
  if(!updateFinished)MenuDisplay::activity();
  MenuDisplay::service(scene);return true;
}
// Depleted battery: a full-screen notice owns the panel, then fades it before
// PowerControl removes power. USB cancels it and returns to Performance.
bool servicePowerShutdown(){
  using PowerControl::Notice;
  const auto power=PowerControl::notice();
  const bool depleted=power.kind==Notice::Shutdown,hold=power.kind==Notice::PowerHold;
  if(!depleted && !hold && power.kind!=Notice::PowerOff){
    if(shutdownShown){
      // A released hold returns to the page in use; a cancelled power-off
      // (USB or a new press) starts again from Performance.
      if(!shutdownHold)navigation.page=MenuNavigation::Page::Performance;
      else{++moveSerial;pageMove=pendingMove=0;} // Cut back to the page; no slide.
      shutdownShown=shutdownHold=false;navigation.wake();refreshed=0;MenuDisplay::activity();
    }
    return false;
  }
  const uint32_t now=millis();
  if(!shutdownShown || scene.powerSince!=power.since || shutdownHold!=hold || bool(scene.powerFlags&MenuDisplay::kPowerLocked)!=power.locked){
    shutdownShown=true;shutdownHold=hold;powerCard=Notice::None;
    const auto battery=BatteryStatus::cache.sample(now);
    scene={};scene.input=true;scene.chargeLimit=uint8_t(PowerControl::settings().chargeLimitPct());scene.batteryPercent=battery.percent;scene.chargeKnown=battery.chargeKnown;scene.volumeStep=battery.volumeStep;scene.volumeMuted=battery.muted;
    scene.powerSince=power.since;
    if(hold){
      scene.section=MenuDisplay::Section::Settings;scene.power=MenuDisplay::kPowerHold;
      textLine(7,"Hold to power off");textLine(MenuDisplay::kFooter,"Release to cancel");
      scene.rowColor[MenuDisplay::kFooter]=0x8410;scene.centerMask=uint16_t((1u<<7)|(1u<<MenuDisplay::kFooter));
    }else if(depleted){
      scene.section=MenuDisplay::Section::Presets;scene.power=MenuDisplay::kPowerShutdown;
      textLine(6,"Battery depleted");textLine(7,"Shutting down...");textLine(9,"Charge over USB");
      scene.rowColor[6]=MenuDisplay::accent(scene.section);scene.rowColor[9]=0x8410;
      scene.centerMask=uint16_t((1u<<6)|(1u<<7)|(1u<<9));scene.shimmerMask=uint16_t(1u<<7);
    }else{
      scene.section=MenuDisplay::Section::Settings;scene.power=MenuDisplay::kPowerOff;
      if(power.locked)scene.powerFlags=MenuDisplay::kPowerLocked; // The hold already showed it.
      textLine(7,"Powering off");scene.centerMask=1u<<7;
    }
  }
  MenuDisplay::activity(); // The collapse ends in black before power goes.
  PerformanceControls::service({},false);
  MenuDisplay::service(scene);return true;
}
// Settings → Firmware, the same instructions as the original HexBoard's.
void beginFirmwareUpdate(uint32_t now){
  firmwareUpdate=true;firmwareUpdateAt=now;firmwareUpdateFrame=MenuDisplay::status().frames;
  releaseKeyControls();MidiOutput::setEnabled(false);LedDiagnostics::setPowerEnabled(false);
  scene={};scene.input=true;scene.section=MenuDisplay::Section::Settings;
  textLine(3,"Ready to update!");scene.rowColor[3]=MenuDisplay::accent(scene.section);
  textLine(5,"Copy the .uf2 file");textLine(6,"to the RP2350 drive");textLine(7,"on your computer.");
  scene.centerMask=uint16_t((1u<<3)|(1u<<5)|(1u<<6)|(1u<<7));
  MenuDisplay::activity();
}
// Two frames: the one in flight may be the old page. A panel that cannot draw
// does not hold the update back.
bool serviceFirmwareUpdate(){
  if(!firmwareUpdate)return false;
  const auto display=MenuDisplay::status();
  if(!display.ready||display.fault||uint32_t(display.frames-firmwareUpdateFrame)>=2||millis()-firmwareUpdateAt>=1000){
    // A restart with a live synth session has left the board off USB
    // (developer guide), so the session ends first.
    firmwareUpdate=false;SynthOutput::stop();BoardBringup::rebootToBootloader();
  }
  MenuDisplay::activity();PerformanceControls::service({},false);MenuDisplay::service(scene);return true;
}
bool openSynth(bool refreshLibrary){if(presetJob||soundBrowserOpen||stickWizard.stage!=JoystickCalibration::Stage::Off||stickSaving||pedalSaving||DeviceCalibration::active()||updateVisible)return false;const auto catalog=SynthOutput::presetJobState();savedSlots=catalog.phase==SynthOutput::kPresetDone?catalog.mask:SynthOutput::presetMask();if(refreshLibrary&&catalog.phase!=SynthOutput::kPresetWorking)SynthOutput::requestPresetJob(SynthOutput::kBrowsePresets,0,0);navigation.page=MenuNavigation::Page::Synth;navigation.row=0;navigation.requireCenter();refreshed=0;presetNotice="";menuWakeRequested=true;MenuDisplay::activity();return true;}
bool editSound(){if(!openSynth(false)||!openEditor(millis()))return false;refreshed=0;pendingMove=1;return true;}
bool benchKey(unsigned key){
  // Through the same gate a struck key meets: a key the editor has not borrowed is refused, not played.
  HallVelocityEvent event;event.type=HallVelocityEventType::NoteOn;event.key_id=uint16_t(key);
  if(key>=HexBoardHardware::kMainKeyCount||!KeyControls::gate.take(event,MidiOutput::holds(key)))return false;
  event.type=HallVelocityEventType::NoteOff;KeyControls::gate.take(event,MidiOutput::holds(key));
  MenuDisplay::activity();return true;
}
void benchStick(int x,int y,bool pressed,uint32_t ms){benchInput={uint16_t(std::clamp(2048+x,0,4095)),uint16_t(std::clamp(2048+y,0,4095)),pressed,true};benchInputUntil=millis()+std::min<uint32_t>(ms,5000);MenuDisplay::activity();}
bool openSampler(){if(!openSynth(false))return false;if(!SamplerLibrary::directory().ready&&!SamplerLibrary::refresh())return false;navigation.page=MenuNavigation::Page::SamplerFolders;navigation.row=0;navigation.contentRows=SamplerLibrary::directory().count()+1;navigation.requireCenter();return true;}
bool requestPreset(unsigned slot,bool save){
 if(slot>=PresetCatalog::kCapacity||!openSynth(false)||(save&&(savedSlots&(uint32_t(1)<<(slot%32))))||(!save&&!(savedSlots&(uint32_t(1)<<(slot%32)))))return false;
 navigation.page=save?MenuNavigation::Page::SavePreset:MenuNavigation::Page::Presets;navigation.row=slot%32;presetBrowseBase=PresetCatalog::base(slot);
 beginPreset(slot,save,millis(),false);return presetJob!=0;
}
void where(MenuWhere::Report& out){
  out=MenuWhere::Report{};
  out.page=uint8_t(navigation.page);out.row=navigation.row;out.sector=navigation.sector;out.selected=scene.selected;
  const bool editor=navigation.page==MenuNavigation::Page::SoundEdit;
  out.flags=uint8_t((navigation.editing?MenuWhere::kEditing:0)|(SoundEditor::isOpen()?MenuWhere::kEditorOpen:0)|
    (navigation.holding()?MenuWhere::kHolding:0)|(sketchCard?MenuWhere::kCard:0)|(editor?SoundEditor::where():0));
  if(SoundEditor::isOpen())MenuWhere::copy(out.editor,SoundEditor::pageName(),sizeof(out.editor));
  // Until the new page is formatted, the Scene still shows the last one: report no text yet.
  if(formattedPage!=navigation.page){out.selected=-1;return;}
  MenuWhere::copy(out.title,scene.lines[0],sizeof(out.title));
  if(scene.selected>=0&&scene.selected<int(MenuDisplay::kRows)){
    if(scene.confirmed==scene.selected)out.flags|=MenuWhere::kChosen;
    MenuWhere::copy(out.label,scene.lines[scene.selected],sizeof(out.label));MenuWhere::copy(out.value,scene.values[scene.selected],sizeof(out.value));
  }
}
bool keepSketch(){return navigation.page==MenuNavigation::Page::Performance&&serviceSketchbook(MenuNavigation::Action::Keep,navigation.page,false,millis())&&sketchCardKind==MenuDisplay::kSketchCard;}
bool playMode(){return (navigation.page==MenuNavigation::Page::Performance||navigation.page==MenuNavigation::Page::StickTry)&&!(sketchCard&&sketchCardKind==MenuDisplay::kSketchCard)&&!DeviceCalibration::active()&&!updateVisible;}

bool pendingPresetVelocity(ThresholdStrike::Config& value){if(!presetVelocityPending)return false;value=presetVelocity;return true;}
bool pendingPresetPerformance(Arpeggio::Config& value){if(!presetPerformancePending)return false;value=presetPerformance;return true;}
void deferPresetPerformance(const Arpeggio::Config& value){presetPerformance=value;presetPerformancePending=true;}
void deferPresetVelocity(const ThresholdStrike::Config& value){presetVelocity=value;presetVelocityPending=true;}
// A format visit only formats: refresh() is XIP-heavy, so it never shares a
// visit with bookkeeping or a strip.
void format(bool valid,uint32_t now){
  // A synth start owns the audio link, so stick samples pause until it is
  // live. The page keeps its normal look meanwhile; navigation still waits.
  refreshed=now;const uint32_t started=micros();refresh(valid||SynthOutput::pending());
  // Before the screen turns, the whole screen shows how to turn the board.
  if(turnCard){scene.turnCard=turnHint;scene.turnFrom=screenTurn;scene.turnSince=turnCardAt;if(!turnKeysDue)turnKeysDue=1;}
  if(benchmarkUntil&&int32_t(benchmarkUntil-now)>0){
    textLine(0,"OLED timing test");scene.selected=(now/100)%MenuDisplay::kRows;
    scene.pie=(now/1000)%2;scene.sector=(now/50)%6;
    if(scene.pie)for(unsigned i=1;i<MenuDisplay::kFooter;++i)memset(scene.lines[i],0,22);
  }
  recordMaximum(formatMaxUs,started);
}
void loop(){
  // Powering off outranks every other screen, including an audio update view.
  if(servicePowerShutdown())return;
  if(serviceFirmwareUpdate())return;
  if(serviceAudioUpdate()){releaseKeyControls();PerformanceControls::service({},false);return;}
  const uint32_t inputStarted=micros();
  Joystick::request();logicRequested|=Joystick::service();
  const bool transportWork=micros()-inputStarted>20;
  recordMaximum(inputMaxUs,inputStarted);
  const auto rawInput=Joystick::sample();const uint32_t now=millis();
  // Bench: a stick position held for a while, as if the player held it there.
  const bool benched=benchInputUntil&&int32_t(benchInputUntil-now)>0;if(!benched)benchInputUntil=0;
  // The bench holds the stick as the player sees it; the board's own stick turns with the screen.
  const auto input=benched?benchInput:turned(Joystick::calibrated(rawInput),screenTurn);
  // Each visit advances input and then does one bounded job: draw a strip,
  // format the scene, or run bookkeeping. Bookkeeping follows new input,
  // finished exchanges and a housekeeping tick, never beside a transport step.
  // Frames therefore cost the same whether input arrives by stopped polling or
  // live replies. Key calibration keeps bookkeeping on every visit.
  const uint32_t samples=Joystick::inputStats().samples;
  const bool logicDue=logicRequested||samples!=logicSamples||now-logicAt>=kLogicPeriodMs;
  if((!logicDue||transportWork)&&!DeviceCalibration::active()){
    PerformanceControls::service(input,playMode());
    // The sound editor's picture follows its rows in a visit of its own; the
    // display waits for both.
    if(SoundEditor::pictureDue()){
      if(transportWork)return;
      const uint32_t started=micros();SoundEditor::drawPicture(editorHost,editorArt);recordMaximum(formatMaxUs,started);return;
    }
    if(!transportWork&&now-refreshed>=50){format(input.valid,now);return;}
    if(!transportWork&&(ringDue||turnKeysDue)){if(turnKeysDue)readTurnKeys();else{ringDue=false;ringSteps();}return;}
    const uint32_t started=micros();MenuDisplay::service(scene);recordMaximum(displayMaxUs,started);return;
  }
  logicRequested=false;logicSamples=samples;logicAt=now;
  const auto catalog=SynthOutput::presetJobState();if(catalog.phase==SynthOutput::kPresetDone||(presetNamesLoading(catalog)&&catalog.progress>0))savedSlots=catalog.mask;
  if(presetVelocityPending&&!MidiOutput::anyHeld()&&!Performance::status().notes&&!Performance::status().running){ThresholdStrike::useSoundEngine(presetVelocity.engine.kind);presetVelocityPending=false;}
  if(presetPerformancePending&&!MidiOutput::anyHeld()&&!Performance::status().notes&&!Performance::status().running&&Performance::configure(presetPerformance))presetPerformancePending=false;
  DeviceCalibration::service();
  {
    // The chosen layout's turn, remembered for the next start, and the screen
    // and stick turned to it together. A held flick must centre before it counts again.
    const int chosen=WebControl::layoutTurn();
    if(chosen>=0&&chosen!=UserSettings::get().turn){UserSettings::set(&UserSettings::Values::turn, uint8_t(chosen));}
    // A dark panel turns at once: nobody is reading it.
    const uint8_t turn=wantedTurn();
    if(turnCard){
      if(now-turnCardAt>=MenuDisplay::kTurnCardMs){turnCard=false;setTurn(turn);navigation.requireCenter();refreshed=0;}
      else MenuDisplay::activity();
    }else if(turn!=screenTurn){
      if(MenuDisplay::status().blanked)setTurn(turn);
      else{turnHint=uint8_t((turn-screenTurn)&3);turnCard=true;turnCardAt=now;turnKeyNext=0;turnKeysDue=uint8_t(std::size(turnKeys)/kTurnKeysRead);MenuDisplay::touched();MenuDisplay::activity();refreshed=0;}
      navigation.requireCenter();
    }
  }
  if(stickRestoreBend&&!SynthOutput::pending()&&SynthOutput::active()){SynthOutput::bend(stickBend);stickRestoreBend=false;}
  const auto telemetry=BatteryStatus::cache.sample(now);
  if(telemetry.volumeStep<0){lastVolume=-1;volumePopup=false;}
  else{
    if(lastVolume>=0&&(lastVolume!=telemetry.volumeStep||lastVolumeSerial!=telemetry.volumeSerial||lastMuted!=telemetry.muted)){
      LedPower::idle.activity(now);
      volumeUntil=now+1500;volumePopup=true;MenuDisplay::activity();refreshed=0;
    }
    lastVolume=telemetry.volumeStep;lastVolumeSerial=telemetry.volumeSerial;lastMuted=telemetry.muted;
  }
  if(volumePopup&&int32_t(now-volumeUntil)>=0){volumePopup=false;refreshed=0;}
  if(Alerts::latest.serial!=alertSerial){
    alertSerial=Alerts::latest.serial;alertCode=Alerts::latest.code;alertAt=now;MenuDisplay::activity();refreshed=0;
#if defined(ARDUINO_ARCH_RP2040)
    Serial.print("alert,code=");Serial.println(alertCode);
#endif
  }
  if(alertCode&&now-alertAt>=kAlertMs){alertCode=0;refreshed=0;}
  // Use a direction/button edge, not ADC noise or held-note traffic, as activity.
  int8_t direction=0;const int x=int(input.x)-2048,y=int(input.y)-2048;
  const int dead=2048*navigation.deadzone/100;
  if(input.valid&&x*x+y*y>dead*dead)direction=(x<0?-x:x)>(y<0?-y:y)?(x>0?2:-2):(y>0?1:-1);
  const bool clicked=input.valid&&input.pressed!=lastInputButton;
  const bool activity=input.valid&&((direction&&direction!=lastInputDirection)||clicked);
  // Where the stick bends and modulates, moving it is playing: only its button
  // wakes or brightens the panel, or dismisses a card over the page.
  const bool shown=playMode()&&navigation.page!=MenuNavigation::Page::StickTry?clicked:activity;
  if(input.valid && (direction!=lastInputDirection || input.pressed!=lastInputButton))
    LedPower::idle.activity(now);
  lastInputDirection=direction;lastInputButton=input.valid&&input.pressed;
  const bool drainCard=powerCard==PowerControl::Notice::Drain; // It takes the stick, its dismissing click included.
  {
    // A new battery warning or power-saver entry wakes the panel for its card.
    using PowerControl::Notice;
    const auto power=PowerControl::notice();
    if(power.serial!=powerSerial){powerSerial=power.serial;if(power.kind==Notice::Warning||power.kind==Notice::Saver||power.kind==Notice::Drain){powerCard=power.kind;powerCardAt=now;MenuDisplay::activity();refreshed=0;}}
    const bool done=powerCard==Notice::Drain?clicked&&input.pressed:shown||now-powerCardAt>=kPowerCardMs;
    if(powerCard!=Notice::None&&(done||power.kind!=powerCard)){powerCard=Notice::None;refreshed=0;}
    if(powerCard==Notice::Drain)MenuDisplay::activity();
  }
  const auto screen=MenuDisplay::status();const bool menuAsleep=screen.blanked;
  if(!menuAsleep||screen.fault)menuWakeRequested=false;
  // A dark panel returns to Performance, except over a list that previews: the
  // sound or setup being tried stays until the player leaves the list, or the
  // board goes to auto sleep, when nobody is playing to hear it change.
  const bool listing=browsingList(navigation.page);
  if(menuAsleep&&!menuWakeRequested&&SynthOutput::presetJobState().phase!=SynthOutput::kPresetWorking&&navigation.page!=MenuNavigation::Page::Performance&&navigation.page!=MenuNavigation::Page::JoystickCalibration&&navigation.page!=MenuNavigation::Page::StickCheck&&!DeviceCalibration::active()&&
     (!listing||LedPower::idle.expired(now))){navigation.page=MenuNavigation::Page::Performance;navigation.editing=false;navigation.wake();}
  // The flick that wakes a dark list only wakes it: the row stays.
  if(menuAsleep&&browsingList(navigation.page))navigation.requireCenter();
  if(shown)MenuDisplay::touched();
  {
    // The editor stays on for a minute between edits and rests dimmed like Performance.
    const bool editor=navigation.page==MenuNavigation::Page::SoundEdit,overlay=sketchCard||powerCard!=PowerControl::Notice::None||volumePopup||alertCode;
    MenuDisplay::rest((navigation.page==MenuNavigation::Page::Performance||editor||browsingList(navigation.page))&&!overlay);
    MenuDisplay::sleepAfter(editor?MenuDisplay::kEditorSleepMs:MenuDisplay::kSleepMs);
  }
  {
    // Playing keeps Performance lit so its tape can be seen, and a
    // list being tried by ear on while it is played.
    static uint32_t heard=0;const uint32_t keys=Sketchbook::heard();
    if(keys!=heard){heard=keys;if(navigation.page==MenuNavigation::Page::Performance||navigation.page==MenuNavigation::Page::SoundEdit||browsingList(navigation.page))MenuDisplay::activity();}
  }
  PerformanceControls::service(input,playMode());
  stickNow=input;serviceStickSteps(playMode(),now);
  if(SamplerLibrary::busy())MenuDisplay::activity();
  if(presetJob){servicePreset(now);MenuDisplay::activity();}
  if(pedalSaving){servicePedalSave(now);MenuDisplay::activity();return;}
  // Boot check: only while Performance is the first page in use.
  using BootState=JoystickCalibration::BootCheck::State;
  if(bootCheck.state==BootState::Watching){
    if(navigation.page!=MenuNavigation::Page::Performance||DeviceCalibration::active())bootCheck.dismiss();
    else bootCheck.update(input,now);
    if(bootCheck.state==BootState::Prompt){
      navigation.page=MenuNavigation::Page::StickCheck;navigation.editing=false;navigation.wake();
      menuWakeRequested=true;MenuDisplay::activity();refreshed=0;
    }
  }
  // The prompt outlasts a dark panel: it needs an answer, not a timeout.
  if(navigation.page==MenuNavigation::Page::StickCheck){
    if(menuAsleep)bootCheck.unseen();
    bootCheck.update(input,now);
    if(bootCheck.state==BootState::Prompt)return;
    if(bootCheck.state==BootState::Calibrate&&calibrateJoystick())stickReturn=MenuNavigation::Page::Performance;
    else{bootCheck.dismiss();navigation.page=MenuNavigation::Page::Performance;navigation.wake();refreshed=0;}
    return;
  }
  if(bootCheck.state==BootState::Prompt)bootCheck.dismiss(); // A menu command left the prompt.
  if(navigation.page==MenuNavigation::Page::JoystickCalibration){
    serviceStick(rawInput,now);
    if(activity||stickWizard.stage==JoystickCalibration::Stage::Saving)MenuDisplay::activity();
    return;
  }
  if(navigation.page==MenuNavigation::Page::ContentFolders){
    const unsigned offset=contentOffset();const auto focus=std::max(unsigned(navigation.row),firstVisibleRow()+9);
    WebControl::browseContent(navigation.category,-1,focus>=offset?focus-offset:0);
    if(contentSeek!=0xffff&&WebControl::contentBrowseReady()){
      contentFolder=WebControl::contentFolderFor(navigation.category,contentSeek);contentFolderRow=WebControl::contentBrowseRow(contentSeek)+(contentOffset());
      WebControl::browseContent(navigation.category,contentFolder,0);navigation.page=contentFolder<0?MenuNavigation::Page::ContentFolders:MenuNavigation::Page::Content;
      navigation.row=WebControl::contentBrowseRow(contentSeek)+(contentOffset());contentSeek=0xffff;navigation.requireCenter();
    }
  }
  if(navigation.page==MenuNavigation::Page::Content){const unsigned offset=contentOffset();const unsigned focus=std::max(unsigned(navigation.row),firstVisibleRow()+9);WebControl::browseContent(navigation.category,contentFolder,focus>=offset?focus-offset:0);if(contentFolder>=0&&WebControl::contentBrowseFolder()<0){navigation.page=MenuNavigation::Page::ContentFolders;navigation.row=0;contentFolder=-1;}}
  if(navigation.page==MenuNavigation::Page::Content||navigation.page==MenuNavigation::Page::ContentFolders){navigation.contentRows=std::max(1u,WebControl::contentBrowseCount()+(contentOffset()));if(navigation.row>=navigation.contentRows)navigation.row=navigation.contentRows-1;}
  if(navigation.page==MenuNavigation::Page::SamplerInstruments||navigation.page==MenuNavigation::Page::SamplerFolders){navigation.contentRows=(navigation.page==MenuNavigation::Page::SamplerFolders?SamplerLibrary::directory():SamplerLibrary::catalog()).count()+1;if(navigation.row>=navigation.contentRows)navigation.row=navigation.contentRows-1;}
  if(navigation.page==MenuNavigation::Page::PresetFolders){
    navigation.contentRows=folderRows();
    const auto job=SynthOutput::presetJobState();const auto entry=presetEntry(navigation.row);const auto root=entry.sound>=0?entry.folder:rootPresetFolder();
    if(!presetJob&&!presetNamesLoading(job)&&root<32&&PresetCatalog::folder(presetBrowseBase)!=root){const unsigned base=presetBrowseBase/PresetCatalog::kPerEngine*PresetCatalog::kPerEngine+root*32;if(SynthOutput::requestPresetJob(SynthOutput::kBrowsePresets,base,0)){presetBrowseBase=base;savedSlots=SynthOutput::presetFolder(root).mask;}}
  }
  if(navigation.page==MenuNavigation::Page::Presets||navigation.page==MenuNavigation::Page::SavePreset)navigation.contentRows=soundRows();
  if(soundPage(navigation.page)&&navigation.page!=MenuNavigation::Page::PresetFavorites)
    navigation.contentRows=std::max(1u,presetOffset()+(presetIndex?presetIndex->count():0));
  if(navigation.page==MenuNavigation::Page::PresetFavorites){navigation.contentRows=std::max(1u,visibleFavoriteCount());if(navigation.row>=navigation.contentRows)navigation.row=navigation.contentRows-1;}
  if((navigation.page==MenuNavigation::Page::PresetFolders||navigation.page==MenuNavigation::Page::Presets||navigation.page==MenuNavigation::Page::SavePreset)&&navigation.row>=navigation.contentRows)navigation.row=navigation.contentRows-1;
  if(navigation.page==MenuNavigation::Page::Sketchbook)navigation.contentRows=std::max(1u,Sketchbook::count());
  navigation.keeps=soundPage(navigation.page)&&!sketchSoundIdea;
  navigation.card=sketchCard&&sketchCardKind==MenuDisplay::kSketchCard&&navigation.page==sketchCardPage;
  const auto previousPage=navigation.page;const auto previousRow=navigation.row;
  // The turn and drain cards take the input: the stick must centre after them.
  const auto action=turnCard||drainCard||powerCard==PowerControl::Notice::Drain?(navigation.requireCenter(),MenuNavigation::Action::None):navigation.update({int16_t(int(input.x)-2048),int16_t(int(input.y)-2048),input.pressed,input.valid},now);
  if(navigation.move)pendingMove=navigation.move;
  // A completed hold is an explicit open, even while the panel is still waking.
  if(previousPage==MenuNavigation::Page::Performance&&navigation.page==MenuNavigation::Page::Quick){menuWakeRequested=true;MenuDisplay::activity();revealLocked=true;}
  serviceReveal(now,input.valid&&input.pressed);
  // Another sound, another engine or a stopped synth ends an edit session.
  // A table or attack being changed from the editor keeps its session.
  if(SoundEditor::isOpen()&&!SynthOutput::assetChanging()&&(!SynthOutput::active()||SynthOutput::selectedInstrument()!=editorInstrument||SynthOutput::soundSerial()!=editorSerial)){
    closeEditor();
    if(navigation.page==MenuNavigation::Page::SoundEdit){toEditSound();pendingMove=-1;}
    refreshed=0;
  }
  // Off the editor's page every key is the layout's again.
  if(navigation.page!=MenuNavigation::Page::SoundEdit||!SoundEditor::isOpen())releaseKeyControls();
  // Edit sound started a sound: open the editor once it plays, if the player
  // is still on that row.
  serviceNewSound(now);
  if(newSoundAsked&&(navigation.page!=Page::NewSound||navigation.row!=previousRow)){newSoundAsked=false;presetNotice="";refreshed=0;}
  if(editorAfterStart&&navigation.page!=Page::NewSound&&(navigation.page!=Page::Synth||navigation.row!=kEditSoundRow))editorAfterStart=false;
  else if(editorAfterStart&&newSoundEngine==MusicalSpi::Instrument::None&&!SynthOutput::pending()){
    editorAfterStart=false;refreshed=0;
    if(openEditor(now)){presetNotice="";pendingMove=1;}else presetNotice="Synth did not start";
  }
  if(navigation.page==MenuNavigation::Page::StickTry){
    if(action==MenuNavigation::Action::Click){navigation.returnTo(MenuNavigation::Page::Stick);pendingMove=-1;refreshed=0;}
    return;
  }
  if(navigation.page==MenuNavigation::Page::SoundEdit){
    if(!SoundEditor::isOpen()){toEditSound();refreshed=0;return;}
    serviceEditor(action,input,now);return;
  }
  // Back from the browser choosing for an idea returns to that idea.
  if(sketchSoundIdea&&previousPage==MenuNavigation::Page::PresetLibrary&&navigation.page==MenuNavigation::Page::Synth){
    navigation.page=MenuNavigation::Page::SketchIdea;navigation.row=MenuNavigation::IdeaRow::Sound;
  }
  if(MenuNavigation::presetSubpage(previousPage)&&navigation.page==MenuNavigation::Page::PresetLibrary&&presetIndex)presetIndex->root();
  if(previousPage!=navigation.page&&(previousPage==MenuNavigation::Page::SamplerFolders||previousPage==MenuNavigation::Page::SamplerInstruments))SamplerLibrary::cancel();
  if(previousPage==MenuNavigation::Page::ConfirmPreset&&navigation.page==MenuNavigation::Page::SavePreset&&presetConfirmRoot){navigation.page=MenuNavigation::Page::PresetFolders;navigation.row=presetMenuRow;}
  if(previousPage!=MenuNavigation::Page::ContentFolders&&navigation.page==MenuNavigation::Page::ContentFolders){contentSeek=0xffff;if(previousPage==MenuNavigation::Page::Content)navigation.row=uint16_t(contentFolderRow);const unsigned offset=contentOffset();WebControl::browseContent(navigation.category,-1,navigation.row>=offset?navigation.row-offset:0);}
  using MenuNavigation::Page;using MenuNavigation::Action;
  if(previousRow!=navigation.row||previousPage!=navigation.page){presetNotice="";confirmingSoundLoad=false;profileAsk=ProfileAsk::None;}
  // The Kept card over the sound list takes its flicks: none reach the list.
  const auto listAction=navigation.card?Action::None:action;
  serviceSoundBrowser(soundPage(navigation.page)&&!sketchSoundIdea,input.valid&&direction==0&&!input.pressed,now,listAction);
  serviceSketchSound(soundPage(navigation.page)&&!menuAsleep,input.valid&&direction==0&&!input.pressed,now,listAction);
  serviceContentPreview(input.valid,direction==0&&!input.pressed,now,listAction);
  if(serviceSketchbook(action,previousPage,input.valid&&direction==0&&!input.pressed,now))return;
  if(DeviceCalibration::active()){
    if(navigation.page!=Page::Calibration){DeviceCalibration::cancel();if(DeviceCalibration::active())navigation.page=Page::Calibration;navigation.requireCenter();}
    else DeviceCalibration::input(action);
    if(!DeviceCalibration::active()&&navigation.page==Page::Calibration)DeviceMenu::leaveKeyCalibration();
    if(action!=Action::None)refreshed=0;
    if(transportWork)return; // Calibration services every visit; keep its slice bound.
    if(now-refreshed>=50){format(input.valid,now);return;}
    MenuDisplay::service(scene);return;
  }
  if(action==Action::Toggle||action==Action::Select){++flashSerial;if(action==Action::Select&&!pendingMove)pendingMove=1;}
  const ListPage* const listed=listPage(navigation.page);
  const bool content=navigation.page==Page::Content||navigation.page==Page::ContentFolders;
  if(action==Action::Toggle){
    noticeUntil=0;
    if(listed){const auto& row=currentRow(*listed);if(row.kind==MenuNavigation::Kind::Switch)row.act();}
    else if(content&&navigation.category==2)setDynamicJi(!DynamicTuning::enabled());
    else if(content&&navigation.category==3&&!WebControl::toggleContentScaleLock())refuse(now);
    refreshed=0;return;
  }
  if(action==Action::Increase||action==Action::Decrease){
    const int delta=action==Action::Increase?1:-1;noticeUntil=0;
    if(listed){const auto& row=currentRow(*listed);if(row.change)row.change(delta);}
    else if(content&&navigation.category==3&&!(navigation.row==MenuNavigation::ScaleRow::Transpose?WebControl::adjustContentTranspose(delta*transposeStride(now)):WebControl::adjustContentScale(delta,navigation.row==MenuNavigation::ScaleRow::Lock)))refuse(now);
    refreshed=0;return;
  }
  if(action==Action::Select){
    if(listed)activate(*listed);
    else if(navigation.page==Page::PresetLibrary){
      const auto entry=browserEntry(navigation.row);
      Page target=Page::PresetLibrary;
      if(navigation.row==0)target=Page::PresetFavorites;
      else if(navigation.row==1&&presetIndex){presetIndex->all();target=Page::PresetAll;}
      else if(entry.folder!=PresetBrowser::kNoFolder){presetIndex->open(entry.folder);target=Page::PresetLibraryFolder;}
      if(target!=Page::PresetLibrary){
        navigation.page=target;navigation.row=0;navigation.requireCenter();presetNotice="";
      }
    }
    else if(navigation.page==Page::PresetEngines&&navigation.row==0){
      if(presetSaveMode)presetNotice="Save into an engine folder";
      else{openSoundBrowser();navigation.page=Page::PresetFavorites;}
    }
    else if(navigation.page==Page::PresetEngines){
      const unsigned group=presetMenuGroup(navigation.row);
      if(navigation.row==kSamplerMenuRow){if(presetSaveMode)presetNotice="Save samples in Sync";else if(SamplerLibrary::directory().ready||SamplerLibrary::refresh()){navigation.page=Page::SamplerFolders;navigation.row=0;navigation.contentRows=SamplerLibrary::directory().count()+1;navigation.requireCenter();}else presetNotice="Instrument busy";}
      else if(presetSaveMode&&group!=PresetCatalog::group(unsigned(SynthOutput::selectedInstrument())))presetNotice="Choose current engine";
      else {presetBrowseBase=group*PresetCatalog::kPerEngine;if(SynthOutput::requestPresetJob(SynthOutput::kBrowsePresets,presetBrowseBase,0)){navigation.page=Page::PresetFolders;navigation.row=0;navigation.requireCenter();}else presetNotice="Synth busy. Retry.";}
    }
    else if(navigation.page==Page::SamplerFolders||navigation.page==Page::SamplerInstruments){const bool root=navigation.page==Page::SamplerFolders;const auto& library=root?SamplerLibrary::directory():SamplerLibrary::catalog();if(navigation.row==library.count()){if(!(root?SamplerLibrary::refresh():SamplerLibrary::refreshFolder(library.base/32)))refuse(now);}else if(root&&navigation.row>=SamplerLibrary::kFixedRows){const unsigned folder=library.source(navigation.row)-SamplerLibrary::kFirstStored;if((SamplerLibrary::catalog().ready&&SamplerLibrary::catalog().base==folder*32)||SamplerLibrary::refreshFolder(folder)){navigation.page=Page::SamplerInstruments;navigation.row=0;navigation.contentRows=SamplerLibrary::catalog().count()+1;navigation.requireCenter();}}else if(!SamplerLibrary::select(library.source(navigation.row)))refuse(now);}

    else if(navigation.page==Page::PresetFolders){
      const auto entry=presetEntry(navigation.row);const unsigned base=presetBrowseBase/PresetCatalog::kPerEngine*PresetCatalog::kPerEngine+entry.folder*32;
      const auto folder=SynthOutput::presetFolder(entry.folder);
      if(entry.sound>=0){
        if(!presetNamesLoading(catalog)&&base==presetBrowseBase){const auto id=base+entry.sound;presetSlot=id;presetMenuRow=navigation.row;
          if(presetSaveMode&&(folder.mask&(uint32_t(1)<<entry.sound))){presetConfirmRoot=true;navigation.page=Page::ConfirmPreset;navigation.requireCenter();}
          else if(presetSaveMode||folder.mask)beginPreset(id,presetSaveMode,now);
        }
      }else if(folder.mask||presetSaveMode){if(SynthOutput::requestPresetJob(SynthOutput::kBrowsePresets,base,0)){presetBrowseBase=base;savedSlots=folder.mask;navigation.page=presetSaveMode?Page::SavePreset:Page::Presets;navigation.row=0;navigation.requireCenter();presetNotice="";}else presetNotice="Synth busy. Retry.";}
    }
    else if((navigation.page==Page::Presets||navigation.page==Page::SavePreset)&&presetNamesLoading(catalog)){presetNotice="";} // Back/scroll remain available; Load/Save wait for the job.
    else if((navigation.page==Page::Content||navigation.page==Page::ContentFolders)&&dynamicJiRow(navigation.row)){
      if(navigation.row==0)setDynamicJi(!DynamicTuning::enabled());
      else{navigation.parent=navigation.page;navigation.page=Page::DynamicJi;navigation.row=0;navigation.requireCenter();}
    }
    else if(navigation.page==Page::ContentFolders){if(WebControl::contentBrowseReady()){
      const unsigned row=navigation.row-(contentOffset()),ordinal=WebControl::contentBrowseOrdinal(row);
      if(WebControl::contentBrowseIsFolder(row)){
        contentFolder=WebControl::contentFolderFor(navigation.category,ordinal);contentFolderRow=navigation.row;WebControl::browseContent(navigation.category,contentFolder,0);navigation.page=Page::Content;
        const auto current=WebControl::contentBrowseRow(WebControl::currentContentIndex(navigation.category));navigation.row=(current<WebControl::contentBrowseCount()?current:0)+(contentOffset());navigation.requireCenter();refreshed=0;
      }else if(!WebControl::selectContent(navigation.category,ordinal))refuse(now);
    }}
    else if(navigation.page==Page::Presets){const unsigned id=presetBrowseBase+soundRow(navigation.row);if(savedSlots&(uint32_t(1)<<(id%32)))beginPreset(id,false,now);else presetNotice="No saved presets";}
    else if(navigation.page==Page::SavePreset){presetSlot=presetBrowseBase+soundRow(navigation.row);presetMenuRow=navigation.row;if(savedSlots&(uint32_t(1)<<(presetSlot%32))){presetConfirmRoot=false;navigation.page=Page::ConfirmPreset;navigation.row=0;navigation.requireCenter();}else beginPreset(presetSlot,true,now);}
    else if(navigation.page==Page::ConfirmPreset){navigation.page=presetConfirmRoot?Page::PresetFolders:Page::SavePreset;navigation.row=presetMenuRow;navigation.requireCenter();beginPreset(presetSlot,true,now);}
    else if(navigation.page==Page::Content&&navigation.category>=1&&navigation.category<=3){
      if(!WebControl::contentBrowseReady()||!WebControl::selectContent(navigation.category,WebControl::contentBrowseOrdinal(navigation.row-(contentOffset()))))refuse(now);
    }else if(navigation.page==Page::Diagnostics){
      HallScanFrame frame;
      if(HallScannerRuntime::copyLatestFrame(frame))HallScannerRuntime::resetTimingStats();
      else BoardBringup::requestScannerStart();
    }
    refreshed=0;return;
  }
  // Formatting and drawing happen on later visits.
}
}
