#include "../src/app/dynamic_tuning.h"
#include <cassert>
#include <cmath>
#include <Arduino.h>
uint32_t fakeWorkUs=0,countDelayUs=0;
unsigned contentItems=1;
inline uint32_t micros(){return fake_millis*1000+fakeWorkUs;}
#include "../src/app/device_menu.cpp"
// Rows by the names the player reads.
namespace SettingsRow { constexpr unsigned Power=rowNamed(kSettingsRows,"Power"),Midi=rowNamed(kSettingsRows,"MIDI"),Expression=rowNamed(kSettingsRows,"Expression"),Pedal=rowNamed(kSettingsRows,"Pedal setup"),TurnScreen=rowNamed(kSettingsRows,"Turn screen"),
  Stick=rowNamed(kSettingsRows,"Stick"),CalibrateKeys=rowNamed(kSettingsRows,"Calibrate keys"),SaveSettings=rowNamed(kSettingsRows,"Save settings now"),Diagnostics=rowNamed(kSettingsRows,"Scanner diagnostics"),UpdateFirmware=rowNamed(kSettingsRows,"Firmware"),Serial=rowNamed(kSettingsRows,"Serial no."),NoteNames=rowNamed(kSettingsRows,"Note display"),SplitSketches=rowNamed(kSettingsRows,"Split sketches"),Restore=rowNamed(kSettingsRows,"Restore defaults"); }
namespace StickRow { constexpr unsigned DeadZone=rowNamed(kStickRows,"Menu dead zone"),CalibrateJoystick=rowNamed(kStickRows,"Calibrate joystick"),Bend=rowNamed(kStickRows,"Bend range"),Try=rowNamed(kStickRows,"Try it"),Hold=rowNamed(kStickRows,"Hold time"); }
namespace PowerRow { constexpr unsigned AutoSleep=rowNamed(kPowerRows,"Auto sleep"),ChargeLimit=rowNamed(kPowerRows,"Charge limit"),Saver=rowNamed(kPowerRows,"Power saver"); }
namespace LightsRow { constexpr unsigned Contrast=rowNamed(kLightsRows,"Contrast"),TestPattern=rowNamed(kLightsRows,"Test pattern"); }
namespace SynthRow { constexpr unsigned EditSound=kEditSoundRow,Arpeggiator=rowNamed(kSynthRows,"Arpeggiator"),NewSound=rowNamed(kSynthRows,"New sound"),Metronome=rowNamed(kSynthRows,"Metronome"),Velocity=rowNamed(kSynthRows,"Velocity"),Count=std::size(kSynthRows); }
#include "sound_editor_fake.h"
#include "sketchbook_stubs.h"
#include "profiles_stubs.h"
#include "../src/app/activity.cpp"
namespace CalibrationLab {bool active(){return false;}}
namespace Motion {unsigned held=0;void turn(unsigned quarters){held=quarters;}}
namespace {
Joystick::Sample input;
MenuDisplay::Status display;
MenuDisplay::Scene shown;
LedDiagnostics::Config leds;
ThresholdStrike::Config response;
Arpeggio::Config arp;
bool lockEnabled=false;
bool haveScanFrame=false;HallScanFrame scanFrame;unsigned timingResets=0;
bool held=false,midiEnabled=false,usbMidi=false,trsMidi=false,arpAccept=true,scanner=false;
unsigned joystickPolls=0,colorEdits=0,stickSaves=0,stickStarts=0,stickStops=0;
bool synthRunning=false,synthPending=false,stickSaveOk=true,outputMuted=false;
unsigned synthPanics=0,panicCount=0,expressionUpdates=0,activities=0,touches=0,drawCalls=0;bool resting=false;uint32_t sleepMs=0;
}
unsigned previewRequests=0,previewCancels=0,previewCategory=0,previewOrdinal=0;
bool previewPaused=false,previewAccept=true;
namespace WebControl {
bool testEditorAttached=false;
bool synthEditorAttached(){return testEditorAttached;}

int contentLoadProgress(){return -1;}
const char* testActiveNames[4]={"","","",""};const char* activeContentName(unsigned category){return testActiveNames[category];}
uint16_t testWork=0;uint16_t work(){return testWork;}
bool previewContent(unsigned category,unsigned ordinal){++previewRequests;previewCategory=category;previewOrdinal=ordinal;return previewAccept;}
void pauseContentPreview(bool paused){previewPaused=paused;}
void cancelContentPreview(){++previewCancels;}void endContentPreview(){cancelContentPreview();}
unsigned contentBrowseLoaded(){return contentItems;}unsigned contentBrowseFirst(){return 0;}int testContentFolder=-1;void browseContent(unsigned,int folder,unsigned){testContentFolder=folder;}int contentBrowseFolder(){return testContentFolder;}unsigned contentBrowseCount(){fakeWorkUs+=countDelayUs;return contentItems;}const char* contentBrowseName(unsigned){return "Content";}int testTurns[8]={};int testLayoutTurn=-1;int contentBrowseTurn(unsigned row){return row<8?testTurns[row]:-1;}int layoutTurn(){return testLayoutTurn;}bool contentBrowseReady(){return true;}bool contentBrowseFailed(){return false;}unsigned contentBrowseOrdinal(unsigned row){return row;}unsigned contentBrowseRow(unsigned ordinal){return ordinal;}bool testRootItems=false,testFolderRows=false;bool contentBrowseIsFolder(unsigned){return testFolderRows&&testContentFolder<0&&!testRootItems;}int contentFolderFor(unsigned,unsigned){return testRootItems?-1:0;}
unsigned contentColorMode(){return 1;}const char* contentColorModeName(){return "Custom";}bool adjustContentColorMode(int){++colorEdits;return true;}bool chooseRatios(uint8_t choice){return DynamicTuning::chooseRatios(choice);}const char* testKey="C";const char* contentKeyLabel(){return testKey;}bool testTwelve=true;const char* testLabels[32]={};bool contentTwelveEqual(){return testTwelve;}void contentDegreeLabel(unsigned degree,char* out,unsigned size){const char* label=degree<32&&testLabels[degree]?testLabels[degree]:testTwelve&&degree<12?NoteDisplay::kChromatic[degree]:nullptr;if(label)snprintf(out,size,"%s",label);else snprintf(out,size,"%u",degree);}unsigned contentKeyDegree(){return 0;}int testTranspose=0;int contentTranspose(){return testTranspose;}int testMost=127;int contentMaxTranspose(){return testMost;}unsigned testDivisions=12;unsigned contentDivisions(){return testDivisions;}unsigned testRepeats=1;unsigned contentRingSteps(){return testDivisions*testRepeats;}uint16_t contentRingPlace(int32_t pitch){const double t=(double(pitch)/(1<<24)-60)/12;return uint16_t(unsigned((t-std::floor(t))*1536+.5)%1536);}void contentRingStep(unsigned degree,uint16_t& place,uint16_t& color){place=uint16_t(degree*1536/testDivisions);color=uint16_t(0x1000+degree);}bool transposeAccept=true;bool adjustContentTranspose(int delta){if(!transposeAccept)return false;testTranspose+=delta;return true;}bool toggleContentScaleLock(){lockEnabled=!lockEnabled;return true;}bool contentScaleLock(){return lockEnabled;}bool adjustContentScale(int delta,bool lock){if(lock)lockEnabled=delta>0;return true;}unsigned currentContentIndex(unsigned){return 0;}unsigned previewContentIndex(unsigned){return 1;}unsigned contentCount(unsigned){fakeWorkUs+=countDelayUs;return contentItems;}const char* contentName(unsigned,unsigned){return "Content";}bool selectContent(unsigned,unsigned){return true;}bool saveSettings(){return false;}bool restoreAccept=true;unsigned restores=0;bool restoreDefaults(){if(!restoreAccept)return false;++restores;UserSettings::restoreDefaults();return true;}const char* contentOperationStatus(){return "";}}
namespace DeviceCalibration {
bool wizardActive=false,allowWizard=false;unsigned wizardInputs=0;
bool active(){return wizardActive;}Stage stage(){return wizardActive?Stage::Preview:Stage::Off;}
Mode wizardMode=Mode::All;bool begin(Mode mode){wizardMode=mode;wizardActive=allowWizard;return wizardActive;}void cancel(){wizardActive=false;}
void input(MenuNavigation::Action a){if(a!=MenuNavigation::Action::None)++wizardInputs;if(a==MenuNavigation::Action::Back)wizardActive=false;}
void service(){}void draw(MenuDisplay::Scene&){}
}
namespace PerformanceControls {State pedal;bool playing=false;unsigned saves=0;const State& state(){return pedal;}StickJobs::Config stick;StickJobs::Job step=StickJobs::Unset;int stepWay=0;void configureStick(const StickJobs::Config& c){stick=c;}StickJobs::Job takeStep(int& way){const auto j=step;way=stepWay;step=StickJobs::Unset;return j;}void useForGlide(bool on){pedal.forGlide=on;}bool configure(const Config& c){if(c.maximum<c.minimum+128)return false;pedal.config=c;pedal.stored=false;return true;}bool load(){return false;}bool save(){++saves;pedal.stored=true;return true;}void service(Joystick::Sample,bool play){playing=play;}}
namespace Joystick {
Sample calibrated(Sample s){return s;}
const JoystickCalibration::Profile& profile(){static JoystickCalibration::Profile p;return p;}
bool loadCalibration(){return false;}
bool saveCalibration(const JoystickCalibration::Profile&){++stickSaves;return stickSaveOk;}
bool exchangedNow=false;unsigned sampleCount=0,serviceWorkUs=0;
void request(){++joystickPolls;}bool service(){fakeWorkUs+=serviceWorkUs;return exchangedNow;}Sample sample(){return input;}InputStats inputStats(){InputStats s;s.samples=sampleCount;return s;}}
namespace MenuDisplay {const SketchbookCore::RollNote* tapeNotes=nullptr;void setTape(const SketchbookCore::RollNote* n){tapeNotes=n;}const Ring* ringShown=nullptr;void setRing(const Ring* r){ringShown=r;}const uint16_t* turnKeysShown=nullptr;void setTurnKeys(const uint16_t* k){turnKeysShown=k;}const Art* artList=nullptr;void setArt(const Art* a){artList=a;}uint32_t spiHz(){return kSpiHz;}void begin(){}Status status(){return display;}void activity(){++activities;}void touched(){++activities;++touches;}void rest(bool on){resting=on;}void sleepAfter(uint32_t ms){sleepMs=ms;}uint8_t orientationNow=0;void orient(uint8_t q){orientationNow=q;}uint8_t orientation(){return orientationNow;}void service(const Scene& s){++drawCalls;shown=s;display.blanked=false;}bool transferDue(uint32_t,uint32_t&){return false;}}
namespace PowerControl {
unsigned applied=0;void applyPreferences(){++applied;}BatteryPolicy::Settings current,saved;bool limitHeld=false;NoticeState state;
const BatteryPolicy::Settings& settings(){return current;}
void setSettings(const BatteryPolicy::Settings& s){if(s.sleep!=current.sleep)LedPower::idle.setChoice(s.sleep,fake_millis);current=s;}
bool settingsStored(){return current==saved;}
bool chargeHeld(){return limitHeld;}bool poweringOff(){return false;}
bool onCell=false;bool batteryPowered(){return onCell;}
NoticeState notice(){return state;}
}
namespace Calibration {CalibrationSummary testSummary=[]{CalibrationSummary s{};s.valid_keys=133;return s;}();CalibrationSummary summary(){return testSummary;}Protected testCopy=Protected::None;Protected protectedCopy(){return testCopy;}}
namespace HallScannerRuntime {uint32_t resetTimingStats(){return ++timingResets;}bool copyLatestFrame(HallScanFrame& out){if(!haveScanFrame)return false;out=scanFrame;return true;}}
namespace LedDiagnostics {
void setAnimation(LedAnimation::Mode m){leds.animation=m;}
void setAnimationContrast(uint8_t v){leds.animationContrast=v;}
Config config(){return leds;}void setPowerEnabled(bool v){leds.power_enabled=v;}void setLightsOn(bool v){leds.power_enabled=v;}
void setBrightness(uint8_t v){leds.brightness=v;}void setPattern(Pattern v){leds.pattern=v;}
const char* patternName(Pattern){return "Pattern";}
uint8_t litKeys[kKeyLights];uint16_t litColors[kKeyLights];unsigned litCount=0;
uint16_t testKeyColors[133]={};uint16_t keyColor565(unsigned key){return key<133?testKeyColors[key]:0;}unsigned lightReads=0;uint16_t testLightBase=0x100;uint16_t keyLight565(unsigned key){++lightReads;return uint16_t(testLightBase+key);}
void printKeyLights(Stream&){}
unsigned shaded=0;void setKeyShade(const uint8_t* keys,unsigned count){shaded=count;for(unsigned i=0;i<count;++i)assert(!KeyControls::gate.borrowed(keys[i]));}
void setKeyLights(const uint8_t* keys,const uint16_t* colors,unsigned count){litCount=count;for(unsigned i=0;i<count;++i){litKeys[i]=keys[i];litColors[i]=colors[i];}}
}
namespace BoardBringup {void requestScannerStart(){scanner=true;}unsigned bootloaderReboots=0;struct Rebooted{};[[noreturn]] void rebootToBootloader(){++bootloaderReboots;throw Rebooted{};}}
namespace MidiOutput {bool sounding[133]={};bool holds(unsigned key){return key<133&&sounding[key];}
// The note display reads the keys held through the map.
HexBoardContent::Key testMap[133];uint16_t testHeld[40];unsigned testHeldCount=0;
const HexBoardContent::Key* currentMap(){return testMap;}
unsigned heldKeys(uint16_t* keys,unsigned capacity){unsigned n=0;for(;n<testHeldCount&&n<capacity;++n)keys[n]=testHeld[n];return n;}
bool anyHeld(){return held;}bool enabled(){return midiEnabled;}void setEnabled(bool v){midiEnabled=v;}Config midiConfig;unsigned setups=0;const Config& config(){return midiConfig;}void configure(const Config& c){midiConfig=c;}void announceSetup(){++setups;}bool usb(){return usbMidi;}void setUsb(bool v){usbMidi=v;}bool trs(){return trsMidi;}void setTrs(bool v){trsMidi=v;}void panic(){++panicCount;}}
namespace ThresholdStrike {void setOutputMuted(bool v){outputMuted=v;}Config config(){return response;}void configure(const Config& c){response=c;++expressionUpdates;}}
#include "host_stubs/engine_switch.h"
namespace AudioUpdate {
bool deferCatalog=false;
bool libraryCatalog(unsigned id,unsigned char* bytes,bool& complete){
 complete=!deferCatalog;
 if(!complete)return true;
 if(id==LibraryQuery::kMasks+6){
  const LibraryQuery::FolderSummary summary{1,LibraryQuery::folderKey("Keys")};
  memcpy(bytes,&summary,sizeof(summary));return true;
 }
 if(id==LibraryQuery::kNames+3072){const LibraryQuery::Name name{"SD Wavetable",7};memcpy(bytes,&name,sizeof(name));return true;}
 return false;
}
}
namespace SynthOutput {
uint32_t testSerial=0;

MonoSynth::Config testGlide;GlideChange testGlideChange=GlideChange::Done;
MonoSynth::Config glide(){return testGlide;}
GlideChange setGlide(MonoSynth::Config c){assert(c.valid());if(testGlideChange==GlideChange::Done)testGlide=c;return testGlideChange;}
PresetJob testJob;unsigned jobPolls=0;bool finishJob=true;PresetLabel testLabels[32];PresetCatalog::Folder testFolders[32];
PresetLabel presetLabel(unsigned id){return testLabels[id%32];} PresetCatalog::Folder presetFolder(unsigned row){return testFolders[row];}
PresetFavorite testFavorites[kPresetFavorites];unsigned testFavoriteCount=0,testMedium=0;unsigned presetFavoriteCount(){return testFavoriteCount;}PresetFavorite presetFavorite(unsigned i){return testFavorites[i];}
PresetJob presetJobState(){if(finishJob&&testJob.phase==1&&++jobPolls>40){testJob.phase=2;synthRunning=true;}return testJob;}
bool requestPresetJob(unsigned action,unsigned slot,unsigned medium,const PresetLabel*,bool){testMedium=medium;testJob={};jobPolls=0;testJob.phase=1;testJob.action=action;testJob.slot=slot;testJob.mask=(action==0||action==5)?testFolders[PresetCatalog::folder(slot)].mask:1u<<(slot%32);if(action==2)++synthPanics;return true;}
SoundChoice testSelected{0,1};bool heldAudition=false;unsigned previewLoads=0,restoreLoads=0,selectLoads=0,samplerConfirms=0;
SoundChoice selectedPreset(){return testSelected;}
const char* testPresetName="";const char* selectedPresetName(){return testPresetName;}
const char* loadedPresetName(){return testPresetName;}uint32_t soundSerial(){return testSerial;}
bool presetEditing(){return false;}
bool auditionHeld(){return heldAudition;}void releaseAudition(){heldAudition=false;}
bool restoreAudition(){++restoreLoads;return requestPresetJob(2,testSelected.slot,testSelected.medium,nullptr,true);}
bool requestPresetPreview(SoundChoice choice){heldAudition=true;++previewLoads;return requestPresetJob(2,choice.slot,choice.medium,nullptr,true);}
bool requestPresetSelection(SoundChoice choice){++selectLoads;return requestPresetJob(2,choice.slot,choice.medium,nullptr,true);}
bool confirmSamplerPreview(SoundChoice choice){assert(choice.medium==3);testSelected=choice;++samplerConfirms;return true;}
bool presetConfirmOk=false;unsigned presetConfirms=0;
bool confirmPresetPreview(SoundChoice choice){if(!presetConfirmOk||!heldAudition||choice.medium==3)return false;++presetConfirms;testSelected=choice;heldAudition=false;return true;}
const PresetCatalog::Identity stringsId{{0x80000007u,0,0,0}}; // Carried by its name page.
bool readFlashPresetCatalog(unsigned id,uint8_t* bytes){
 if(id==LibraryQuery::kMasks){bytes[0]=1;return true;}
 if(id==LibraryQuery::kMasks+6){
  const LibraryQuery::FolderSummary summary{3,LibraryQuery::folderKey("Keys")};
  memcpy(bytes,&summary,sizeof(summary));return true;
 }
 if(id==LibraryQuery::kFolderNames+96){memcpy(bytes,"Keys",5);return true;}
 if(id>=LibraryQuery::kNames&&id<LibraryQuery::kSamplerFolders){
  const auto slot=id-LibraryQuery::kNames;
  const LibraryQuery::Name name=slot==0?LibraryQuery::Name{"Strings",2,stringsId}:slot==3072?LibraryQuery::Name{"Wavetable one",7}:LibraryQuery::Name{"Wavetable two",7};
  memcpy(bytes,&name,sizeof(name));return true;
 }
 return false;
}
bool playable(){return synthRunning;}
int loadProgress(){return -1;}
uint32_t presetMask(){return 0;}void panic(){++synthPanics;}unsigned stops=0;void stop(){++stops;synthRunning=false;}
SamplerStatus testSamplerStatus;SamplerStatus samplerStatus(){return testSamplerStatus;}
bool active(){return synthRunning;}bool pending(){return synthPending;}
const char* testOff="Synth off";const char* offText(){return synthRunning||synthPending?"":testOff;}
bool requestStart(MusicalSpi::Instrument){++stickStarts;synthRunning=true;return true;}
unsigned plainStarts=0;MusicalSpi::Instrument testInstrument{};
bool plainRefused=false;uint32_t testSignature=1;uint32_t soundSignature(){return testSignature;}
bool startPlain(MusicalSpi::Instrument sound){assert(!synthRunning&&!synthPending);if(plainRefused)return false;++plainStarts;++testSerial;testInstrument=sound;synthPending=true;return true;}void requestStop(){++stickStops;synthRunning=false;}
MusicalSpi::Instrument selectedInstrument(){return testInstrument;}
// The sound editor's view of the synth: a patch and rack with main's own checks,
// and a SkyBow sound for when Physical Strings plays. The rack is the playing synth's.
FakeSound sound;FakeBow bow;
FakeSound& playing(){return testInstrument==MusicalSpi::Instrument::Physical?static_cast<FakeSound&>(bow):sound;}
uint32_t stringsWord(unsigned id){return bow.bow(id);}
bool setStringsWord(unsigned id,uint32_t value){return bow.setBow(id,value);}
const PhysicalMatrix::Patch& matrixState(){return bow.matrix;}
bool editMatrix(const PhysicalMatrix::Patch& matrix){return bow.setBowMatrix(matrix);}
unsigned stringsLoad(){return bow.load();}
unsigned stringsSample(){return bow.recording;}
bool setStringsSample(bool on){return bow.setBowSample(on);}
uint32_t engineWord(unsigned id){return sound.word(id);}
unsigned wavetableWordCount(){return WavetableSynth::wordCount(sound.patch);}
bool advancedEdit(unsigned id,uint32_t value){return sound.edit(id,value);}
bool advancedRoute(unsigned slot,uint32_t key,int32_t depth){return sound.route(slot,key,depth);}
const MusicalSpi::FxRack& fxState(){return playing().effects;}
bool editFxValue(unsigned row,unsigned column,uint16_t value){return playing().setFx(row,column,value);}
bool editFxRoute(unsigned target,unsigned source,int32_t depth){return playing().setFxRoute(target,source,depth);}
bool editFxOrder(const uint8_t* order){return playing().setFxOrder(order);}
bool applyFx(const MusicalSpi::FxRack& rack){return playing().setRack(rack);}
bool takeBudgetRejection(){return playing().budgetRejected();}
unsigned wavetableLoad(){return sound.load();}
Expression expression(){return {};}
void tilt(int16_t& x,int16_t& y){x=y=0;}
bool tableShape(unsigned frame,int8_t* samples){return sound.frame(frame,samples);}
bool attackShape(uint8_t* peaks){return sound.attackShape(peaks);}
int assetCount(unsigned kind){return sound.assets(kind);}
bool assetName(unsigned kind,unsigned index,AssetName& out){SoundEditor::Asset a;if(!sound.asset(kind,index,a))return false;out={};out.crc=a.crc;out.descriptor=a.descriptor;memcpy(out.name,a.name,sizeof(out.name));return true;}
int assetFind(unsigned kind,uint32_t crc,unsigned descriptor){return sound.findAsset(kind,crc,descriptor);}
void assetsChanged(){}
bool requestWavetableAssets(uint32_t table,unsigned descriptor,uint32_t crc){return sound.useAssets(table,descriptor,crc);}
bool assetChanging(){return sound.assetBusy();}
unsigned missingAssets(){return 0;}
uint32_t storedWord(unsigned id){return sound.word(id);}
AssetNames assetNames(){return {};}
float bendSemitones(){return 0;}bool bend(float){return true;}
}
namespace SamplerLibrary {
bool testBusy=false;unsigned cancels=0;void cancel(){++cancels;testBusy=false;}unsigned refreshes=0;Catalog testCatalog;Catalog testDirectory=[](){Catalog c;c.directories=true;return c;}();const Catalog& directory(){return testDirectory;}bool refreshFolder(unsigned folder){++refreshes;testCatalog.base=folder*32;return true;}unsigned selectedId=0;const Catalog& catalog(){return testCatalog;}bool refresh(){++refreshes;return true;}bool select(unsigned id){selectedId=id;return true;}bool busy(){return testBusy;}bool loading(){return false;}const char* notice(){return "";}unsigned selected(){return selectedId;}
}
namespace MidiIn {Config testConfig;Port testClock=Ports;const Config& config(){return testConfig;}void configure(const Config& c){assert(c.valid());testConfig=c;}Port clockSource(){return testClock;}}
namespace Performance {
Metronome click;Metronome metronome(){return click;}bool configureMetronome(Metronome c){click=c;return true;}unsigned metronomeBeat(){return 0;}
Arpeggio::Status testStatus;Arpeggio::Status status(){return testStatus;}const Arpeggio::Config& config(){return arp;}bool configure(const Arpeggio::Config& c){if(!arpAccept)return false;assert(Arpeggio::valid(c));arp=c;return true;}}
int main(){
  LoadFeedback feedback;
  assert(feedback.update(0,true,100)==-1);
  assert(feedback.update(20,true,299)==-1);
  assert(feedback.update(35,true,300)==35);
  assert(feedback.update(-1,true,301)==-1); // Completion removes it immediately.
  assert(feedback.update(0,true,302)==-1); // Another load starts hidden.
  assert(feedback.update(20,false,600)==-1); // A different source resets the delay.
  assert(feedback.update(40,false,800)==40);
  feedback={};assert(feedback.update(0,true,0xffffff80u)==-1);
  assert(feedback.update(50,true,0x48u)==50); // millis rollover.

  // A new sample runs bookkeeping; the next visit, without one, formats or draws.
  auto tick=[](int x=2048,int y=2048,bool button=false){fake_millis+=10;input={uint16_t(x),uint16_t(y),button,true,fake_millis};++Joystick::sampleCount;DeviceMenu::loop();DeviceMenu::loop();};
  auto choose=[&](MenuNavigation::Page page,unsigned row,int delta=1){
    navigation=MenuNavigation::State{};navigation.page=page;navigation.row=row;tick();tick(4095);tick();
    if(MenuNavigation::State::kind(page,row)==MenuNavigation::Kind::Value){assert(navigation.editing);tick(2048,delta>0?0:4095);tick();tick(0);assert(!navigation.editing&&navigation.page==page);tick();}
  };
  using MenuNavigation::Page;
  choose(Page::Synth,0);assert(navigation.page==Page::PresetLibrary);
  // Favorites lead the list: any engine, loaded from its own storage medium.
  SynthOutput::testFavoriteCount=2;SynthOutput::testFavorites[0].slot=3072+5;SynthOutput::testFavorites[0].medium=2;SynthOutput::testFavorites[0].engine=7;strcpy(SynthOutput::testFavorites[0].name,"Warm pad");
  SynthOutput::testFavorites[1].slot=7;SynthOutput::testFavorites[1].medium=1;strcpy(SynthOutput::testFavorites[1].name,"Glass");
  choose(Page::PresetLibrary,0);assert(navigation.page==Page::PresetFavorites);refresh(true);assert(!strcmp(scene.lines[0],"Favorites")&&!strcmp(scene.lines[1],"Warm pad")&&scene.rowColor[1]==presetColor(7));
  WebControl::testEditorAttached=true;
  const auto beforeSoundLoad=DeviceMenu::soundLoad().revision;
  const auto beforeSelect=SynthOutput::selectLoads;
  SynthOutput::testPresetName="Warm pad";
  SynthOutput::testInstrument=MusicalSpi::Instrument::Wavetable;
  choose(Page::PresetFavorites,0);
  assert(SynthOutput::selectLoads==beforeSelect&&!strcmp(presetNotice,"Replace Sync sound? Right"));
  assert(DeviceMenu::soundLoad().revision==beforeSoundLoad);
  tick(4095);assert(SynthOutput::selectLoads==beforeSelect+1);
  assert(SynthOutput::testJob.action==2&&SynthOutput::testJob.slot==3077&&SynthOutput::testMedium==2);
  assert(DeviceMenu::soundLoad().revision==beforeSoundLoad);
  tick();
  for(unsigned i=0;i<50&&SynthOutput::testJob.phase==1;++i)tick();
  tick();
  const auto soundLoad=DeviceMenu::soundLoad();
  assert(soundLoad.revision==beforeSoundLoad+1&&soundLoad.engine==7&&!strcmp(soundLoad.name,"Warm pad"));
  WebControl::testEditorAttached=false;
  SynthOutput::testPresetName="";
  SynthOutput::testInstrument={};
  SynthOutput::testFavoriteCount=0;navigation.page=Page::PresetEngines;tick();
  navigation.page=Page::PresetFolders;navigation.row=31;tick();assert(navigation.row==0);
  choose(Page::Synth,SynthRow::Arpeggiator);assert(navigation.page==Page::Arpeggiator&&navigation.parent==Page::Synth);
  choose(Page::Synth,SynthRow::Metronome);assert(navigation.page==Page::Metronome);
  choose(Page::Metronome,0);assert(Performance::metronome().enabled);synthRunning=false;
  // Velocity is the player's choice, kept with their settings: each sound's own
  // engine, or one for every sound, each engine with its own thresholds.
  {const auto shown=[]{return std::string(kSynthRows[SynthRow::Velocity].shows().text);};const auto& kept=UserSettings::get().engine;
   assert(shown()=="From sound"&&kept==ThresholdStrike::kEachSound&&ThresholdStrike::engineChoice().sound==VelocityEngine::Threshold);
   choose(Page::Synth,SynthRow::Velocity);assert(shown()=="Threshold"&&kept==uint8_t(VelocityEngine::Threshold)&&response.engine.kind==VelocityEngine::Threshold&&UserSettings::pending());
   choose(Page::Synth,SynthRow::Velocity);assert(shown()=="Fixed"&&kept==uint8_t(VelocityEngine::Fixed)&&response.engine.kind==VelocityEngine::Fixed&&response.high_travel16==1758);
   choose(Page::Synth,SynthRow::Velocity);assert(shown()=="Fixed"&&response.engine.kind==VelocityEngine::Fixed);
   // The sound keeps its own engine, which plays again with From sound.
   assert(ThresholdStrike::engineChoice().sound==VelocityEngine::Threshold);
   choose(Page::Synth,SynthRow::Velocity,-1);assert(shown()=="Threshold"&&response.engine.kind==VelocityEngine::Threshold&&response.high_travel16==45875);
   choose(Page::Synth,SynthRow::Velocity,-1);assert(shown()=="From sound"&&kept==ThresholdStrike::kEachSound&&response.engine.kind==VelocityEngine::Threshold);}
  // The Synth page ends at Velocity: the speaker drive follows the volume.
  assert(MenuNavigation::State::rowCount(Page::Synth)==SynthRow::Count&&SynthRow::Velocity==SynthRow::Count-1);
  {
    // Edit sound: LunaWave and SkyBow. An EmberTape instrument playing is refused; with
    // nothing playing, a plain Wavetable sound starts and the editor opens on it.
    using SynthOutput::sound;namespace W=WavetableSynth;
    SynthOutput::testInstrument=MusicalSpi::Instrument::Sampler;
    synthRunning=true;choose(Page::Synth,SynthRow::EditSound);assert(navigation.page==Page::Synth&&!strcmp(presetNotice,"LunaWave, SkyBow only")&&!SoundEditor::isOpen());
    // With nothing to go back to, it offers a new sound of either synth.
    synthRunning=false;choose(Page::Synth,SynthRow::EditSound);
    assert(!SynthOutput::plainStarts&&navigation.page==Page::NewSound&&navigation.row==0&&!SoundEditor::isOpen());
    refresh(true);assert(!strcmp(scene.lines[0],"New sound")&&!strcmp(scene.lines[1],"LunaWave")&&!strcmp(scene.lines[2],"SkyBow")&&!strcmp(scene.values[MenuDisplay::kFooter],"Start \x1a"));
    tick();tick(0);tick();assert(navigation.page==Page::Synth);
    choose(Page::Synth,SynthRow::NewSound);assert(navigation.page==Page::NewSound&&navigation.row==0);
    choose(Page::NewSound,0);
    assert(SynthOutput::plainStarts==1&&!strcmp(presetNotice,"New LunaWave sound...")&&!SoundEditor::isOpen());
    tick();assert(navigation.page==Page::NewSound&&!SoundEditor::isOpen()); // Still starting.
    synthPending=false;synthRunning=true;tick();
    assert(navigation.page==Page::SoundEdit&&SoundEditor::isOpen()&&!*presetNotice);
    // A stopped Wavetable sound starts again rather than being replaced.
    closeEditor();synthRunning=false;const unsigned priorStarts=stickStarts;choose(Page::Synth,SynthRow::EditSound);
    assert(SynthOutput::plainStarts==1&&stickStarts==priorStarts+1&&navigation.page==Page::SoundEdit&&SoundEditor::isOpen());
    closeEditor();synthRunning=true;choose(Page::Synth,SynthRow::EditSound);
    assert(navigation.page==Page::SoundEdit&&SoundEditor::isOpen()&&!strcmp(SoundEditor::pageName(),"Hex"));
    refresh(true);assert(scene.art&&editorArt.lines==6&&editorArt.glyphs==6&&!DeviceMenu::playMode());
    // The rows are formatted first and the picture in the visit after; the display waits for both.
    assert(SoundEditor::pictureDue()&&editorArt.traces==0);
    {const auto frames=display.frames;refreshed=fake_millis;DeviceMenu::loop();assert(!SoundEditor::pictureDue()&&editorArt.traces==4&&display.frames==frames);}
    // The editor rests dimmed and stays on for a minute between edits.
    assert(resting&&sleepMs==MenuDisplay::kEditorSleepMs);
    // Push toward Filter (down and right) and let go; then edit Cutoff downward.
    for(unsigned i=0;i<6;++i)tick(2048+1700,2048+900);for(unsigned i=0;i<4;++i)tick();
    assert(!strcmp(SoundEditor::pageName(),"Filter"));
    refresh(true);assert(!strcmp(scene.lines[0],"Filter")&&!strcmp(scene.crumb,"Sound")&&!strcmp(scene.lines[6],"Cutoff")&&scene.selected==6&&(scene.meterMask&(1u<<6)));
    const uint16_t before=sound.patch.parameters[W::Cutoff];
    tick(4095);tick();refresh(true);assert(scene.edited==6&&strstr(scene.values[MenuDisplay::kFooter],"Motion"));
    // Sync's manual sees the same position: the editor's page, the held row and its value.
    {MenuWhere::Report w;DeviceMenu::where(w);assert(w.page==uint8_t(Page::SoundEdit)&&(w.flags&MenuWhere::kEditorOpen)&&(w.flags&MenuWhere::kEditing)&&
      !strcmp(w.editor,"Filter")&&!strcmp(w.label,"Cutoff")&&!strcmp(w.title,"Filter")&&w.value[0]);}
    tick(2048,4095);tick();assert(sound.patch.parameters[W::Cutoff]==before-655);
    // A click leaves the value; a second grabs the pad, a third lets go.
    tick(2048,2048,true);tick();refresh(true);assert(scene.edited<0);
    tick(2048,2048,true);tick();refresh(true);assert(!strncmp(scene.lines[10],"\x1b\x1a Cutoff",8));
    for(unsigned i=0;i<30;++i)tick(4095,2048);assert(sound.patch.parameters[W::Cutoff]>before-655);
    tick();tick(2048,2048,true);tick();
    // A hold leaves for Performance and the next opens the quick menu, as from
    // any page. The session stays open: Edit sound says Resume and returns to
    // the page that was left.
    for(unsigned i=0;i<52;++i)tick(2048,2048,true);assert(navigation.page==Page::Performance&&SoundEditor::isOpen()&&DeviceMenu::playMode()&&sleepMs==MenuDisplay::kSleepMs);
    refresh(true);assert(!strcmp(scene.lines[MenuDisplay::kFooter],"Hold")&&!strcmp(scene.values[MenuDisplay::kFooter],"2x click"));
    tick();for(unsigned i=0;i<52;++i)tick(2048,2048,true);assert(navigation.page==Page::Quick&&SoundEditor::isOpen());
    tick();navigation.page=Page::Synth;navigation.row=0;refresh(true);
    assert(!strcmp(scene.lines[SynthRow::EditSound+1],"Edit sound")&&!strcmp(scene.values[SynthRow::EditSound+1],"Resume"));
    choose(Page::Synth,SynthRow::EditSound);assert(navigation.page==Page::SoundEdit&&!strcmp(SoundEditor::pageName(),"Filter"));
    tick();
    // Back to the hexagon, click its centre, and close from the sound menu.
    tick(0);tick();assert(!strcmp(SoundEditor::pageName(),"Hex"));
    tick(2048,2048,true);tick();assert(!strcmp(SoundEditor::pageName(),"Sound"));tick();
    for(unsigned i=0;i<6;++i){tick(2048,4095);tick();}tick(4095);tick();
    assert(navigation.page==Page::Synth&&navigation.row==SynthRow::EditSound&&!SoundEditor::isOpen());refresh(true);assert(!scene.values[SynthRow::EditSound+1][0]);
    // Another engine taking over ends a session.
    choose(Page::Synth,SynthRow::EditSound);assert(navigation.page==Page::SoundEdit);
    SynthOutput::testInstrument=MusicalSpi::Instrument::Physical;tick();assert(navigation.page==Page::Synth&&!SoundEditor::isOpen());
    // So does a whole new sound (a recall or a patch from Sync); single edits do not.
    SynthOutput::testInstrument=MusicalSpi::Instrument::Wavetable;choose(Page::Synth,SynthRow::EditSound);assert(navigation.page==Page::SoundEdit);
    ++SynthOutput::testSerial;tick();assert(navigation.page==Page::Synth&&!SoundEditor::isOpen());
    {
      // Key controls. The event drain asks the gate about every key event, as
      // threshold_strike.cpp does: true here means the layout got the event.
      using SoundEditor::kFlowerKeys;using SoundEditor::kFlowerCentre;using SoundEditor::kFaderFirst;using LedDiagnostics::litCount;
      unsigned noteOns=0,noteOffs=0,pressures=0;
      const auto deliver=[&](unsigned key,HallVelocityEventType type){
        HallVelocityEvent event;event.type=type;event.key_id=uint16_t(key);
        if(KeyControls::gate.take(event,MidiOutput::holds(key)))return false;
        if(type==HallVelocityEventType::NoteOn){MidiOutput::sounding[key]=true;++noteOns;}
        else if(type==HallVelocityEventType::NoteOff){MidiOutput::sounding[key]=false;++noteOffs;}
        else ++pressures;
        return true;
      };
      const auto on=[&](unsigned key){return deliver(key,HallVelocityEventType::NoteOn);};
      const auto off=[&](unsigned key){return deliver(key,HallVelocityEventType::NoteOff);};
      const auto lean=[&](unsigned key){return deliver(key,HallVelocityEventType::Pressure);};
      const auto light=[&](unsigned key){for(unsigned i=0;i<litCount;++i)if(LedDiagnostics::litKeys[i]==key)return int(LedDiagnostics::litColors[i]);return -1;};
      // On unless the player turns it off.
      assert(UserSettings::get().keyControls==1);
      {UserSettings::set(&UserSettings::Values::keyControls,0);}
      sound=FakeSound{};choose(Page::Synth,SynthRow::EditSound);assert(navigation.page==Page::SoundEdit);
      for(unsigned i=0;i<6;++i)tick();
      // Turned off, the editor borrows nothing and every key is a note.
      assert(!UserSettings::get().keyControls&&!KeyControls::gate.borrowing()&&litCount==0);
      for(unsigned key=0;key<133;++key)assert(on(key)&&lean(key)&&off(key));
      assert(noteOns==133&&noteOffs==133&&pressures==133&&!DeviceMenu::benchKey(kFlowerCentre));
      tick();assert(!strcmp(SoundEditor::pageName(),"Hex")&&sound.edits==0);
      // A note is held on a key the editor is about to borrow.
      assert(on(kFaderFirst+3));
      // The switch is a row of the sound menu, kept with the other saved preferences.
      tick(2048,2048,true);tick();assert(!strcmp(SoundEditor::pageName(),"Sound"));tick();
      for(unsigned i=0;i<5;++i){tick(2048,4095);tick();}
      refresh(true);assert(!strcmp(scene.lines[scene.selected],"Key controls")&&!strcmp(scene.values[scene.selected],"Off"));
      // Back on matches what is stored, so there is nothing new to write.
      tick(4095);tick();assert(UserSettings::get().keyControls==1&&!UserSettings::pending());
      refresh(true);assert(!strcmp(scene.values[scene.selected],"On"));
      // Sixteen keys are borrowed at once and lit by the editor.
      assert(LedDiagnostics::shaded==sizeof(SoundEditor::kFlowerRing));
      assert(KeyControls::gate.borrowing()&&litCount==16&&KeyControls::gate.borrowed(kFlowerCentre)&&KeyControls::gate.borrowed(kFaderFirst+3)&&!KeyControls::gate.borrowed(60));
      {unsigned borrowed=0;for(unsigned key=0;key<133;++key)borrowed+=KeyControls::gate.borrowed(key);assert(borrowed==16);}
      // The held note keeps its pressure and its release, and the editor hears none of it.
      assert(lean(kFaderFirst+3)&&off(kFaderFirst+3)&&pressures==134&&noteOffs==134&&!MidiOutput::holds(kFaderFirst+3));
      tick();assert(!strcmp(SoundEditor::pageName(),"Sound")&&sound.edits==0);
      tick(0);tick();assert(!strcmp(SoundEditor::pageName(),"Hex"));
      // A flower key jumps to its part: no note on, no pressure, no note off.
      assert(!on(kFlowerKeys[2])&&!lean(kFlowerKeys[2])&&!off(kFlowerKeys[2])&&noteOns==134&&noteOffs==134&&pressures==134);
      tick();assert(!strcmp(SoundEditor::pageName(),"Filter"));
      // The fader row sets the selected row's value, Cutoff, and shows it as a bar in the part's colour.
      assert(!on(kFaderFirst+4));tick();assert(sound.patch.parameters[W::Cutoff]==32768&&!off(kFaderFirst+4)&&noteOns==134);
      {const int amber=MenuDisplay::accent(MenuDisplay::Section::Tuning);
       assert(light(kFlowerKeys[2])==amber&&light(kFlowerKeys[0])>0&&light(kFlowerKeys[0])!=MenuDisplay::accent(MenuDisplay::Section::Scale)&&light(60)<0);
       for(unsigned i=0;i<9;++i)assert(i<=4?light(kFaderFirst+i)==amber:light(kFaderFirst+i)>0&&light(kFaderFirst+i)!=amber);}
      // The stick moves the same value and the bar follows it within a format.
      tick(4095);tick();for(unsigned i=0;i<250;++i)tick(2048,0);tick();tick(0);tick();
      assert(sound.patch.parameters[W::Cutoff]==65535);for(unsigned i=0;i<6;++i)tick();
      assert(light(kFaderFirst+8)==MenuDisplay::accent(MenuDisplay::Section::Tuning));
      // Every other key still plays.
      {unsigned played=0;for(unsigned key=0;key<133;++key)if(!KeyControls::gate.borrowed(key)){assert(on(key)&&lean(key)&&off(key));++played;}assert(played==133-16&&noteOns==134+played);}
      const unsigned ons=noteOns,offs=noteOffs,leans=pressures;
      // Two keys struck between visits both land, in order: Layers, then its first level to full.
      assert(!on(kFlowerKeys[1])&&!on(kFaderFirst+8));tick();
      assert(!strcmp(SoundEditor::pageName(),"Mixer")&&sound.patch.parameters[W::Osc1Level]==65535&&!off(kFlowerKeys[1])&&!off(kFaderFirst+8));
      // A hold flips to Performance: every key is the layout's again and the lights are given back.
      assert(!on(kFaderFirst+2));tick();tick();
      for(unsigned i=0;i<52;++i)tick(2048,2048,true);
      assert(navigation.page==Page::Performance&&SoundEditor::isOpen()&&!KeyControls::gate.borrowing()&&litCount==0&&LedDiagnostics::shaded==0);
      // A key that went down as a control stays one until it comes up, then plays.
      assert(!lean(kFaderFirst+2)&&!off(kFaderFirst+2)&&noteOns==ons&&noteOffs==offs&&pressures==leans);
      assert(on(kFaderFirst+2)&&off(kFaderFirst+2)&&on(kFlowerCentre)&&off(kFlowerCentre)&&noteOns==ons+2);
      // A note held when Edit sound returns to the editor is released as a note there.
      assert(on(kFlowerKeys[5]));
      tick();choose(Page::Synth,SynthRow::EditSound);assert(navigation.page==Page::SoundEdit);tick();tick();
      assert(KeyControls::gate.borrowing()&&litCount==16&&off(kFlowerKeys[5])&&!strcmp(SoundEditor::pageName(),"Mixer"));
      // Bench: `menu key` strikes a control and refuses a key that is not one.
      assert(!DeviceMenu::benchKey(60)&&!DeviceMenu::benchKey(133)&&DeviceMenu::benchKey(kFlowerKeys[0]));tick();assert(!strcmp(SoundEditor::pageName(),"Wave"));
      // A scanner reset forgets presses not yet read; the keys stay borrowed.
      {assert(!on(kFlowerKeys[3]));HallVelocityEvent reset;reset.type=HallVelocityEventType::Reset;assert(!KeyControls::gate.take(reset,false));
       tick();assert(!strcmp(SoundEditor::pageName(),"Wave")&&KeyControls::gate.borrowing());}
      // The centre key opens the sound menu; closing the editor gives the keys back.
      assert(!on(kFlowerCentre)&&!off(kFlowerCentre));tick();assert(!strcmp(SoundEditor::pageName(),"Sound"));tick();
      for(unsigned i=0;i<6;++i){tick(2048,4095);tick();}tick(4095);tick();
      assert(navigation.page==Page::Synth&&!SoundEditor::isOpen()&&!KeyControls::gate.borrowing()&&litCount==0&&on(kFlowerKeys[3])&&off(kFlowerKeys[3]));
      // Reopened with the option on, the keys are borrowed again; another engine taking over frees them.
      choose(Page::Synth,SynthRow::EditSound);tick();assert(KeyControls::gate.borrowing()&&litCount==16);
      SynthOutput::testInstrument=MusicalSpi::Instrument::Physical;tick();assert(!SoundEditor::isOpen()&&!KeyControls::gate.borrowing()&&litCount==0);
      SynthOutput::testInstrument=MusicalSpi::Instrument::Wavetable;
      // Switched off, the editor borrows nothing.
      {UserSettings::set(&UserSettings::Values::keyControls,0);}
      choose(Page::Synth,SynthRow::EditSound);for(unsigned i=0;i<6;++i)tick();assert(SoundEditor::isOpen()&&!KeyControls::gate.borrowing()&&litCount==0&&on(kFaderFirst)&&off(kFaderFirst));
      ++SynthOutput::testSerial;tick();assert(!SoundEditor::isOpen());
      for(bool held:MidiOutput::sounding)assert(!held);
    }
    {
      // SkyBow: the same row opens the same editor on the string that is playing.
      using SynthOutput::bow;namespace BW=PhysicalWords;
      SynthOutput::testInstrument=MusicalSpi::Instrument::Physical;synthRunning=true;bow=FakeBow{};
      choose(Page::Synth,SynthRow::EditSound);assert(navigation.page==Page::SoundEdit&&SoundEditor::isOpen()&&!strcmp(SoundEditor::pageName(),"SkyBow"));
      refresh(true);if(SoundEditor::pictureDue()){refreshed=fake_millis;DeviceMenu::loop();}
      // Up to Exciter, down to a value, hold it and tap: one percent, sent as its own word.
      for(unsigned i=0;i<6;++i)tick(2048,0);for(unsigned i=0;i<4;++i)tick();assert(!strcmp(SoundEditor::pageName(),"Exciter"));
      for(unsigned i=0;i<4;++i){tick(2048,4095);tick();}tick(4095);tick();
      const unsigned edits=bow.bowEdits;const uint16_t was=bow.strings.parameters[MusicalSpi::ExcitationPosition];
      tick(2048,0);tick();assert(bow.bowEdits==edits+1&&bow.strings.parameters[MusicalSpi::ExcitationPosition]==was+655);
      // The sound menu names the synth and prices the sound by its own estimate.
      tick(0);tick();tick(0);tick();assert(!strcmp(SoundEditor::pageName(),"SkyBow"));
      tick(2048,2048,true);tick();assert(!strcmp(SoundEditor::pageName(),"Sound"));refresh(true);
      assert(!strcmp(scene.lines[2],"SkyBow")&&!strncmp(scene.values[2],"DSP ",4)&&atoi(scene.values[2]+4)==int(bow.load()));
      // LunaWave taking over ends the session, as SkyBow ends LunaWave's.
      // New sound over edits that were never saved asks once; then what plays stops and the plain sound starts.
      assert(SoundEditor::isOpen()&&SoundEditor::edited());
      const unsigned plain=SynthOutput::plainStarts,stops=stickStops;
      choose(Page::NewSound,0);assert(!strcmp(presetNotice,"Not saved. Right again")&&stickStops==stops&&SoundEditor::isOpen());
      tick();tick(2048,4095);tick();assert(navigation.row==1&&!*presetNotice);  // Another row asks again.
      choose(Page::NewSound,1);assert(!strcmp(presetNotice,"Not saved. Right again")&&stickStops==stops);
      tick();tick(4095);tick();assert(stickStops==stops+1&&!SoundEditor::isOpen()&&SynthOutput::plainStarts==plain+1&&SynthOutput::testInstrument==MusicalSpi::Instrument::Physical);
      bow=FakeBow{};synthPending=false;synthRunning=true;tick();tick();
      assert(navigation.page==Page::SoundEdit&&SoundEditor::isOpen()&&!strcmp(SoundEditor::pageName(),"SkyBow")&&!SoundEditor::edited());
      // Untouched, it is replaced without asking. Leaving the page cancels the editor, not the sound.
      choose(Page::NewSound,0);tick();assert(stickStops==stops+2&&SynthOutput::plainStarts==plain+2);
      navigation.page=Page::Performance;tick();synthPending=false;synthRunning=true;tick();tick();
      assert(navigation.page==Page::Performance&&!SoundEditor::isOpen()&&SynthOutput::testInstrument==MusicalSpi::Instrument::Wavetable);
      // A start that is refused is tried again for three seconds, then said.
      SynthOutput::plainRefused=true;choose(Page::NewSound,1);tick();assert(newSoundEngine==MusicalSpi::Instrument::Physical);
      fake_millis+=3000;tick();assert(newSoundEngine==MusicalSpi::Instrument::None&&!strcmp(presetNotice,"Synth did not start")&&navigation.page==Page::NewSound);
      SynthOutput::plainRefused=false;synthRunning=true;
      SynthOutput::testInstrument=MusicalSpi::Instrument::Physical;choose(Page::Synth,SynthRow::EditSound);assert(SoundEditor::isOpen());
      SynthOutput::testInstrument=MusicalSpi::Instrument::Wavetable;tick();assert(navigation.page==Page::Synth&&!SoundEditor::isOpen());
      choose(Page::Synth,SynthRow::EditSound);assert(SoundEditor::isOpen()&&!strcmp(SoundEditor::pageName(),"Hex"));
      SynthOutput::testInstrument=MusicalSpi::Instrument::Physical;tick();assert(!SoundEditor::isOpen());
    }
    SynthOutput::testInstrument=MusicalSpi::Instrument{};synthRunning=false;presetNotice="";
  }

  // Open with the known occupancy immediately, before any names are cached.
  // Sparse rows keep their positions and cannot start a load during browsing.
  SynthOutput::finishJob=false;SynthOutput::testFolders[2].mask=0x80000009;
  strcpy(SynthOutput::testFolders[2].name,"Test folder");
  strcpy(SynthOutput::testLabels[0].name,"First sound");
  strcpy(SynthOutput::testLabels[3].name,"Fourth sound");
  strcpy(SynthOutput::testLabels[31].name,"Last sound");
  presetSaveMode=false;savedSlots=1;choose(Page::PresetFolders,0);
  assert(navigation.page==Page::Presets&&presetBrowseBase==64&&savedSlots==0x80000009&&soundRows()==3);
  navigation.row=1;refresh(true);assert(!strcmp(scene.lines[1],"Loading...")&&!strcmp(scene.lines[2],"Loading...")&&scene.selected==2);
  assert(!strcmp(scene.lines[MenuDisplay::kFooter],"Reading names..."));
  const auto noLoad=synthPanics;tick(4095);assert(!presetJob&&synthPanics==noLoad);tick();
  SynthOutput::testJob.progress=3;tick();refresh(true);
  assert(!strcmp(scene.lines[1],"First sound")&&!strcmp(scene.lines[2],"Loading...")&&navigation.row==1);
  SynthOutput::testJob.progress=11;tick();refresh(true);
  assert(!strcmp(scene.lines[2],"Fourth sound")&&!strcmp(scene.lines[3],"Loading...")&&scene.selected==2);
  SynthOutput::testJob.progress=90;tick();refresh(true);
  assert(!strcmp(scene.lines[3],"Last sound"));tick(4095);assert(!presetJob&&synthPanics==noLoad);tick();
  SynthOutput::testJob.phase=2;SynthOutput::testJob.progress=100;tick();refresh(true);
  assert(strcmp(scene.lines[MenuDisplay::kFooter],"Reading names..."));tick(4095);
  assert(presetJob==2&&SynthOutput::testJob.slot==67&&synthPanics==noLoad+1);
  SynthOutput::testJob={};SynthOutput::finishJob=true;presetJob=0;presetNotice="";
  for(auto& label:SynthOutput::testLabels)label={};for(auto& folder:SynthOutput::testFolders)folder={};
  // A '/' storage folder is flattened into the engine library alongside named folders.
  SynthOutput::testFolders[2].mask=9;strcpy(SynthOutput::testFolders[2].name,"/");
  SynthOutput::testFolders[4].mask=1;strcpy(SynthOutput::testFolders[4].name,"Named folder");
  strcpy(SynthOutput::testLabels[0].name,"Root sound");strcpy(SynthOutput::testLabels[3].name,"Other sound");
  presetSaveMode=false;presetBrowseBase=64;savedSlots=9;SynthOutput::testJob={};navigation=MenuNavigation::State{};navigation.page=Page::PresetFolders;
  tick();refresh(true);assert(folderRows()==3&&!strcmp(scene.lines[1],"Root sound")&&!strcmp(scene.lines[2],"Other sound")&&!strcmp(scene.lines[3],"Named folder"));
  tick(4095);assert(presetJob==2&&SynthOutput::testJob.slot==64&&navigation.page==Page::PresetFolders);
  SynthOutput::testJob={};presetJob=0;presetSaveMode=true;navigation.row=0;navigation.requireCenter();tick();tick(4095);assert(navigation.page==Page::ConfirmPreset&&presetConfirmRoot);tick();tick(0);assert(navigation.page==Page::PresetFolders);
  for(auto& label:SynthOutput::testLabels)label={};for(auto& folder:SynthOutput::testFolders)folder={};presetNotice="";
  presetSaveMode=false;presetBrowseBase=0;savedSlots=1;held=true;synthRunning=true;outputMuted=false;const auto priorPanic=panicCount,priorSynthPanic=synthPanics;
  choose(Page::Presets,0);assert(presetJob==2&&!outputMuted&&synthPanics==priorSynthPanic+1&&panicCount==priorPanic);
  for(unsigned i=0;i<60;++i)tick();assert(!presetJob&&synthRunning&&!outputMuted);
  held=false;synthRunning=false;
  presetSaveMode=true;savedSlots=1;navigation=MenuNavigation::State{};navigation.page=Page::SavePreset;tick();tick(4095);assert(navigation.page==Page::ConfirmPreset&&!presetJob);
  tick(4095);assert(!presetJob);tick();tick(0);assert(navigation.page==Page::SavePreset&&!presetJob);
  savedSlots=1;choose(Page::SavePreset,1);assert(presetJob==1&&!outputMuted);
  for(unsigned i=0;i<60;++i)tick();assert(!presetJob&&!outputMuted&&(savedSlots&2));
  // Saves the player asks for run with keys held; only other synth work refuses.
  held=true;choose(Page::SavePreset,2);assert(presetJob==1&&!outputMuted);
  for(unsigned i=0;i<60;++i)tick();assert(!presetJob&&!strcmp(presetNotice,"Preset saved"));held=false;
  presetJob=1;SynthOutput::testJob.error=SynthOutput::kFavoritePending;servicePreset(fake_millis);
  assert(!presetJob&&!strcmp(presetNotice,"Saved. Fav pending"));
  for(auto error:{SynthOutput::kTableUnavailable,SynthOutput::kAttackUnavailable,SynthOutput::kRecordingUnavailable}){
    presetJob=2;SynthOutput::testJob.phase=3;SynthOutput::testJob.error=error;servicePreset(fake_millis);
    assert(!strcmp(presetNotice,error==5?"Table unavailable":error==8?"Attack unavailable":"Recording unavailable"));
    assert(!strcmp(SoundNotice::unavailable(true,error,""),"Sampler unavailable"));
  }
  SynthOutput::testJob={};
  synthPending=true;presetNotice="";choose(Page::SavePreset,3);assert(!presetJob&&!strcmp(presetNotice,"Synth busy. Retry."));synthPending=false;presetNotice="";
  response={};expressionUpdates=0;stickStarts=stickStops=0;Performance::click={};

  leds.power_enabled=false;leds.brightness=32;leds.animation=LedAnimation::Mode::Off;
  using namespace SettingsRow;
  // Settings opens its own pages; Lights live on the quick menu and the arpeggiator under Synth.
  choose(Page::Settings,Midi);assert(navigation.page==Page::Midi&&navigation.parent==Page::Settings);
  choose(Page::Settings,Expression);assert(navigation.page==Page::Expression);
  choose(Page::Settings,Diagnostics);assert(navigation.page==Page::Diagnostics);
  // Firmware shows the original HexBoard's instructions, then restarts into
  // the bootloader once a whole frame of them has reached the panel.
  const auto priorDisplay=display;midiEnabled=true;leds.power_enabled=true;display.ready=true;display.fault=false;
  choose(Page::Settings,UpdateFirmware);
  assert(firmwareUpdate&&!midiEnabled&&!leds.power_enabled&&BoardBringup::bootloaderReboots==0&&SynthOutput::stops==0);
  assert(!strcmp(shown.lines[3],"Ready to update!")&&!strcmp(shown.lines[5],"Copy the .uf2 file")&&!strcmp(shown.lines[6],"to the RP2350 drive")&&!strcmp(shown.lines[7],"on your computer."));
  display.frames+=2;
  try{DeviceMenu::loop();assert(false);}catch(BoardBringup::Rebooted){}
  assert(BoardBringup::bootloaderReboots==1&&SynthOutput::stops==1&&!firmwareUpdate);
  leds.power_enabled=false;midiEnabled=false;display=priorDisplay;
  // Settings → Power: Auto sleep steps through its choices; past an hour it turns off.
  choose(Page::Settings,Power);assert(navigation.page==Page::Power&&navigation.parent==Page::Settings);
  {using PowerRow::AutoSleep;
  choose(Page::Power,AutoSleep);assert(LedPower::idle.choice()==LedPower::kDefaultSleepChoice+1&&navigation.page==Page::Power);
  refresh(true);assert(!strcmp(scene.lines[AutoSleep+1],"Auto sleep")&&!strcmp(scene.values[AutoSleep+1],"10 min"));
  for(unsigned i=0;i<LedPower::kSleepChoices;++i)choose(Page::Power,AutoSleep);
  refresh(true);assert(LedPower::idle.choice()==LedPower::kSleepOff&&!LedPower::idle.enabled()&&!strcmp(scene.values[AutoSleep+1],"Off"));
  for(unsigned i=0;i<LedPower::kSleepChoices;++i)choose(Page::Power,AutoSleep,-1);
  refresh(true);assert(LedPower::idle.choice()==0&&!strcmp(scene.values[AutoSleep+1],"1 min"));}
  PowerControl::setSettings({});
  navigation=MenuNavigation::State{};navigation.page=Page::Lights;navigation.row=1;tick();tick(4095);
  assert(navigation.editing&&leds.brightness==32); // Right only enters editing.
  tick();tick(2048,0);assert(leds.brightness==40);tick();tick(2048,4095);assert(leds.brightness==32);
  tick();tick(0);assert(!navigation.editing&&navigation.row==1);tick();tick(2048,4095);assert(navigation.row==2&&leds.brightness==32);
  choose(Page::Lights,0);assert(leds.power_enabled);
  choose(Page::Lights,1);assert(leds.brightness==40);
  choose(Page::Lights,2);assert(colorEdits==1);
  choose(Page::Lights,3);assert(leds.animation==LedAnimation::Mode::Glow);
  choose(Page::Lights,3);assert(leds.animation==LedAnimation::Mode::Splash);
  {
    using LightsRow::Contrast;
    using LightsRow::TestPattern;
    tick(2048,4095);assert(navigation.row==Contrast);tick();
    refresh(true);assert(!strcmp(scene.lines[Contrast+1],"Contrast")&&!strcmp(scene.values[Contrast+1],"0%"));
    choose(Page::Lights,Contrast);assert(leds.animationContrast==10&&UserSettings::get().animationContrast==10);
    refresh(true);assert(!strcmp(scene.values[Contrast+1],"10%"));
    for(unsigned i=0;i<10;++i)choose(Page::Lights,Contrast);
    assert(leds.animationContrast==100);
    for(unsigned i=0;i<11;++i)choose(Page::Lights,Contrast,-1);
    assert(leds.animationContrast==0&&leds.brightness==40&&leds.animation==LedAnimation::Mode::Splash);
    choose(Page::Lights,TestPattern);assert(leds.pattern==LedDiagnostics::Pattern::White);
  }
  choose(Page::Midi,0);assert(usbMidi&&!navigation.editing);tick(4095);assert(!usbMidi);tick(4095);assert(!usbMidi&&!navigation.editing);tick();tick(4095);assert(usbMidi&&!trsMidi&&UserSettings::get().usbMidi);tick();
  choose(Page::Midi,1);assert(trsMidi&&usbMidi&&!UserSettings::get().trsMidiOff);tick(4095);assert(!trsMidi&&usbMidi&&UserSettings::get().trsMidiOff);tick();
  // MPE: Auto, 2 semitones, channels 2 to 16 and matched aftertouch until changed; each is kept.
  {using C=MidiOutput::Config;auto& midi=MidiOutput::midiConfig;const auto kept=[]{return UserSettings::get().midi==MidiOutput::midiConfig;};
   navigation.page=Page::Midi;navigation.row=2;refresh(true);
   assert(!strcmp(scene.values[3],"Auto")&&!strcmp(scene.values[4],"+/-2")&&!strcmp(scene.values[5],"2-16")&&!strcmp(scene.values[6],"Auto"));
   choose(Page::Midi,2);assert(midi.mpe==C::On&&kept());choose(Page::Midi,2);choose(Page::Midi,2);assert(midi.mpe==C::Off&&kept());
   for(unsigned i=0;i<60;++i)choose(Page::Midi,3);assert(midi.bendRange==48&&kept());for(unsigned i=0;i<60;++i)choose(Page::Midi,3,-1);assert(midi.bendRange==1&&kept());choose(Page::Midi,3);assert(midi.bendRange==2&&kept());
   for(unsigned i=0;i<20;++i)choose(Page::Midi,4,-1);assert(midi.channels==1&&kept());refresh(true);assert(!strcmp(scene.values[5],"2"));choose(Page::Midi,4);refresh(true);assert(!strcmp(scene.values[5],"2-3"));
   choose(Page::Midi,5);assert(midi.aftertouch==C::Channel);for(unsigned i=0;i<5;++i)choose(Page::Midi,5);assert(midi.aftertouch==C::None&&kept());refresh(true);assert(!strcmp(scene.values[6],"Off"));
   midi={};UserSettings::rememberMidi(midi);}
  choose(Page::Midi,7);assert(panicCount==1&&MidiOutput::setups==1);
  // Going back always lands on the row that was left, with the page scrolled as
  // it was: every row of every settings page that opens another, from each place
  // on the screen it can be left at.
  {const auto check=[&](Page from,unsigned row,Page to,int slide){
     navigation=MenuNavigation::State{};navigation.page=from;navigation.row=0;tick();
     const unsigned rows=MenuNavigation::tableRows(from);
     navigation.row=uint16_t(std::min(rows-1,row+unsigned(slide)));tick();firstVisibleRow();navigation.row=uint16_t(row);tick();const unsigned first=firstVisibleRow();
     tick(4095);tick();assert(navigation.page==to);refresh(true);
     tick(2048,4095);tick(); // Moving inside does not matter.
     tick(0);tick();assert(navigation.page==from&&navigation.row==row&&firstVisibleRow()==first);};
   unsigned opened=0;
   for(const auto& page:kPages)for(unsigned r=0;r<rowsOffered(page);++r){
     const Page to=rowAt(page,r).opens;if(to==Page::Performance||to==Page::RestoreDefaults||to==Page::NewSound)continue; // Those two have rows that ask first; below.
     for(int slide:{0,4,20})check(page.page,r,to,slide);++opened;}
   assert(opened==11);
   const auto named=[](Page page,const char* name){const auto* p=listPage(page);for(unsigned i=0;i<rowsOffered(*p);++i)if(!strcmp(rowAt(*p,i).name,name))return i;assert(false);return 0u;};
   check(Page::Midi,named(Page::Midi,"MIDI In"),Page::MidiIn,0);
   check(Page::DynamicJi,named(Page::DynamicJi,"Retune motion"),Page::RetuneMotion,20);check(Page::DynamicJi,named(Page::DynamicJi,"Purity motion"),Page::PurityMotion,0);
   check(Page::Settings,named(Page::Settings,"Restore defaults"),Page::RestoreDefaults,0);check(Page::Synth,named(Page::Synth,"New sound"),Page::NewSound,20);
   check(Page::Synth,named(Page::Synth,"Save synth preset"),Page::PresetEngines,0);
   check(Page::Profiles,3,Page::ProfileSlot,0);
   // Three deep, each page keeps its own place: Setup, Profiles, a profile.
   const unsigned profiles=named(Page::Settings,"Profiles"),midi=named(Page::Settings,"MIDI");
   navigation=MenuNavigation::State{};navigation.page=Page::Settings;navigation.row=uint16_t(midi);tick();tick(4095);tick();tick(0);tick();assert(navigation.row==midi);
   navigation.row=uint16_t(profiles);tick();tick(4095);tick();for(unsigned i=0;i<5;++i){tick(2048,4095);tick();}tick(4095);tick();assert(navigation.page==Page::ProfileSlot);
   tick(0);tick();assert(navigation.page==Page::Profiles&&navigation.row==5);tick(0);tick();assert(navigation.page==Page::Settings&&navigation.row==profiles);
   // Entered again from the quick menu, a page starts at its top.
   navigation.row=uint16_t(midi);tick();tick(0);tick();assert(navigation.page==Page::Quick);tick(274,3072);tick();assert(navigation.page==Page::Settings&&navigation.row==0);
   navigation=MenuNavigation::State{};tick();}
  // MIDI In: a page of its own inside MIDI. An input that is off has no channel row.
  {using In=MidiIn::Config;auto& in=MidiIn::testConfig;in={};UserSettings::rememberMidiIn(in);
   choose(Page::Midi,6);tick();assert(navigation.page==Page::MidiIn&&navigation.row==0);refresh(true);
   assert(!strcmp(scene.lines[1],"Jack")&&!strcmp(scene.values[1],"Synth")&&!strcmp(scene.lines[2],"Jack channel")&&!strcmp(scene.values[2],"All")&&!strcmp(scene.lines[3],"USB")&&!strcmp(scene.values[3],"Off")&&!strcmp(scene.lines[4],"Tuning")&&!strcmp(scene.values[4],"Nearest")&&!*scene.lines[5]);
   assert(MenuNavigation::tableRows(Page::MidiIn)==4);
   choose(Page::MidiIn,2);choose(Page::MidiIn,2);choose(Page::MidiIn,2);refresh(true);assert(in.input[MidiIn::Usb].use==In::RetuneOut&&!strcmp(scene.values[3],"Retune out")&&!strcmp(scene.lines[4],"USB channel")&&MenuNavigation::tableRows(Page::MidiIn)==5);
   choose(Page::MidiIn,3);assert(in.input[MidiIn::Usb].channel==1);choose(Page::MidiIn,4);assert(in.tuning==In::EveryStep);
   choose(Page::MidiIn,0,-1);choose(Page::MidiIn,0,-1);refresh(true);assert(in.input[MidiIn::Jack].use==In::Off&&!strcmp(scene.lines[2],"USB")&&MenuNavigation::tableRows(Page::MidiIn)==4);
   assert(!memcmp(&UserSettings::get().midiIn,&in,sizeof(in)));
   // Left goes back to MIDI, on the row it came from, and then to Setup.
   choose(Page::Midi,6);navigation.parent=Page::Settings;assert(navigation.page==Page::MidiIn);tick(2048,4095);tick();assert(navigation.row==1);tick(0);tick();assert(navigation.page==Page::Midi&&!strcmp(kMidiRows[navigation.row].name,"MIDI In"));tick(0);tick();assert(navigation.page==Page::Settings);
   // The clock is one choice, on both pages; a tempo that follows it is not edited.
   const auto clockRow=[](Page page){const auto* p=listPage(page);for(unsigned i=0;i<p->count;++i)if(!strcmp(p->rows[i].name,"Clock"))return i;return 99u;};
   choose(Page::Arpeggiator,clockRow(Page::Arpeggiator));assert(in.clock==In::FromJack);choose(Page::Metronome,clockRow(Page::Metronome));assert(in.clock==In::FromUsb);refresh(true);assert(!strcmp(scene.values[clockRow(Page::Metronome)+1],"USB"));
   MidiIn::testClock=MidiIn::Usb;Performance::testStatus.bpm10=1238;const auto bpm=arp.values[Arpeggio::Bpm10];refresh(true);assert(!strcmp(scene.values[2],"124 USB"));choose(Page::Metronome,1);assert(arp.values[Arpeggio::Bpm10]==bpm);refresh(true);assert(!strcmp(scene.lines[MenuDisplay::kFooter],"The clock sets it"));
   MidiIn::testClock=MidiIn::Ports;Performance::testStatus={};noticeUntil=0;in={};UserSettings::rememberMidiIn(in);}
  held=true;choose(Page::Expression,0);assert(expressionUpdates==0);
  held=false;response.pressure_mode=HallPressureMode::Off;
  choose(Page::Expression,0);assert(response.pressure_mode==HallPressureMode::FullRange);
  response.curve=8;response.curve_mode=ThresholdStrike::CurveMode::Manual;
  choose(Page::Expression,1);assert(response.curve==8&&response.curve_mode==ThresholdStrike::CurveMode::Parametric);
  choose(Page::Arpeggiator,0);assert(arp.values[Arpeggio::Enabled]==1);
  {// Glide: the switch keeps the time, setting a time switches it on, and voices wait for released keys.
   using SynthOutput::testGlide;using Change=SynthOutput::GlideChange;enum{Enabled,Time,From,When,Timing,Voices};
   const auto shows=[&](unsigned row,const char* value){navigation.page=Page::Glide;navigation.row=uint16_t(row);refresh(true);return !strcmp(scene.values[row+1],value);};
   assert(shows(When,"Every note")&&shows(Time,"100 ms")&&!strcmp(scene.lines[0],"Glide")&&!strcmp(scene.lines[10],"Saved with the sound"));
   choose(Page::Glide,Enabled);assert(testGlide.glides()&&testGlide.glideMs==100);choose(Page::Glide,Enabled);assert(!testGlide.glides()&&testGlide.glideMs==100);
   choose(Page::Glide,Time);assert(testGlide.glides()&&testGlide.glideMs==110&&shows(Time,"110 ms"));choose(Page::Glide,Time,-1);assert(testGlide.glideMs==100);
   choose(Page::Glide,From);assert(testGlide.from()==MonoSynth::PolyNearest&&shows(From,"Nearest"));choose(Page::Glide,When);assert(!testGlide.always()&&shows(When,"Overlap"));
   choose(Page::Glide,Timing);testGlide.glideMs=1250;assert(testGlide.rate()&&shows(Time,"1.25 s/oct")&&shows(Timing,"Per octave"));
   held=true;choose(Page::Glide,Voices);refresh(true);assert(testGlide.mode()==MonoSynth::Poly&&!strcmp(scene.lines[MenuDisplay::kFooter],"Release keys first"));held=false;
   choose(Page::Glide,Voices);assert(testGlide.mode()==MonoSynth::Retrigger&&testGlide.glides()&&shows(Voices,"Mono")&&shows(From,"Last note"));
   SynthOutput::testGlideChange=Change::TooHeavy;choose(Page::Glide,Voices,-1);refresh(true);assert(!strcmp(scene.lines[MenuDisplay::kFooter],"Too heavy for Poly")&&testGlide.mode()==MonoSynth::Retrigger);
   SynthOutput::testGlideChange=Change::Stopped;choose(Page::Glide,Enabled);refresh(true);assert(!strcmp(scene.lines[MenuDisplay::kFooter],"Start the synth first"));
   SynthOutput::testGlideChange=Change::Done;testGlide={};busyNotice="";}
  choose(Page::Arpeggiator,1);assert(arp.values[Arpeggio::Latch]==1);
  arp.values[Arpeggio::Gate]=99;choose(Page::Arpeggiator,4);assert(arp.values[Arpeggio::Gate]==100);
  choose(Page::Arpeggiator,4,-1);assert(arp.values[Arpeggio::Gate]==95);
  arp.values[Arpeggio::Bpm10]=2399;choose(Page::Arpeggiator,5);assert(arp.values[Arpeggio::Bpm10]==2400);
  choose(Page::Arpeggiator,5,-1);assert(arp.values[Arpeggio::Bpm10]==2350);
  arpAccept=false;choose(Page::Arpeggiator,0);assert(arp.values[Arpeggio::Enabled]==1);
  // A refusal says why: what the instrument is doing, else held keys, else a plain retry.
  {refresh(true);assert(!strcmp(scene.lines[MenuDisplay::kFooter],"Busy. Try again"));
   held=true;choose(Page::Arpeggiator,0);refresh(true);assert(!strcmp(scene.lines[MenuDisplay::kFooter],"Release keys first"));
   WebControl::testWork=Activity::SyncTransfer;choose(Page::Arpeggiator,0);refresh(true);assert(!strcmp(scene.lines[MenuDisplay::kFooter],"Sync is transferring"));
   WebControl::testWork=0;held=false;arpAccept=true;fake_millis+=1510;refresh(true);assert(scene.lines[MenuDisplay::kFooter][0]==0x1b);}
  choose(Page::Diagnostics,0);assert(scanner);
  haveScanFrame=true;scanFrame.frame_period_samples=10;scanFrame.window_settle_slack_min_us=17;scanFrame.min_settle_slack_us=24;refresh(true);
  assert(!strcmp(scene.lines[5],"Min col slack")&&!strcmp(scene.values[5],"17 us"));
  scanFrame.window_settle_slack_min_us=0;refresh(true);assert(!strcmp(scene.values[5],"0 us"));
  choose(Page::Diagnostics,0);assert(timingResets==1);
  scanFrame.frame_period_samples=0;refresh(true);assert(!strcmp(scene.lines[3],"Timing warming up")&&!scene.lines[5][0]);
  haveScanFrame=false;

  // A sleeping screen consumes a wake flick, then requires released center.
  navigation=MenuNavigation::State{};navigation.page=Page::Midi;tick();
  display.blanked=true;const auto before=activities;tick(4095);assert(usbMidi&&activities==before+1);
  tick(4095);assert(usbMidi&&navigation.page==Page::Performance);tick();assert(PerformanceControls::playing);
  assert(!strcmp(scene.lines[0],"HexBoard"));
  tick(2048,2048,true);fake_millis+=510;tick(2048,2048,true);tick();assert(navigation.page==Page::Quick&&!PerformanceControls::playing);
  tick(2048,2048,true);fake_millis+=510;tick(2048,2048,true);tick();assert(navigation.page==Page::Performance&&PerformanceControls::playing);
  // A fresh hold opens the menu even when the Performance display was asleep.
  navigation=MenuNavigation::State{};tick();display.blanked=true;tick(2048,2048,true);fake_millis+=510;tick(2048,2048,true);tick();assert(navigation.page==Page::Quick&&!PerformanceControls::playing);
  tick(2048,2048,true);fake_millis+=510;tick(2048,2048,true);tick();assert(navigation.page==Page::Performance&&PerformanceControls::playing);
  // The hold pulls the hexagon in over 500 ms, accelerating; an early release
  // eases it back out.
  {using MenuDisplay::kFull;using MenuDisplay::kPressed;
   navigation=MenuNavigation::State{};tick();tick();
   tick(2048,2048,true);const uint32_t pressed=fake_millis;tick(2048,2048,true);tick(2048,2048,true);
   assert(navigation.page==Page::Performance&&scene.pie&&scene.reveal.start==pressed&&scene.reveal.duration==500&&
          scene.reveal.from==0&&scene.reveal.to==kPressed&&scene.reveal.curve==MenuDisplay::kEaseIn&&scene.lines[0][0]);
   {MenuDisplay::Tween hold=scene.reveal;const int16_t early=MenuDisplay::value(hold,pressed+100),late=MenuDisplay::value(hold,pressed+400);
    assert(early>0&&MenuDisplay::value(hold,pressed+200)-early<MenuDisplay::value(hold,pressed+500)-late);}
   tick();const int16_t at=MenuDisplay::value(scene.reveal,fake_millis);
   assert(scene.pie&&scene.reveal.to==0&&scene.reveal.curve==MenuDisplay::kEaseOut&&scene.reveal.from>0&&at>0&&scene.reveal.from<kFull);
   for(unsigned i=0;i<30;++i)tick();assert(!scene.pie&&navigation.page==Page::Performance);
   // A completed hold locks it pressed inside its seat while the stick stays
   // down; the release pops it out to the seat.
   tick(2048,2048,true);fake_millis+=510;tick(2048,2048,true);tick(2048,2048,true);
   assert(navigation.page==Page::Quick&&scene.pie&&MenuDisplay::value(scene.reveal,fake_millis)==kPressed&&!scene.lines[0][0]);
   fake_millis+=1000;tick(2048,2048,true);assert(MenuDisplay::value(scene.reveal,fake_millis)==kPressed);
   tick();assert(scene.reveal.from==kPressed&&scene.reveal.to==kFull&&scene.reveal.curve==MenuDisplay::kPop&&scene.reveal.duration==150);
   for(unsigned i=0;i<20;++i)tick();
   assert(navigation.page==Page::Quick&&scene.pie&&MenuDisplay::value(scene.reveal,fake_millis)==kFull&&!scene.lines[0][0]);
   // Holding again pulls it back out to close.
   tick(2048,2048,true);tick(2048,2048,true);assert(scene.reveal.from==kFull&&scene.reveal.to==0&&scene.reveal.curve==MenuDisplay::kEaseIn&&scene.lines[0][0]);
   fake_millis+=300;tick(2048,2048,true);tick();tick();assert(navigation.page==Page::Quick&&scene.reveal.to==kFull&&scene.reveal.curve==MenuDisplay::kEaseOut);
   for(unsigned i=0;i<30;++i)tick();assert(!scene.lines[0][0]);
   // Entering a section slides forward; backing out slides back.
   const uint8_t serial=scene.moveSerial;tick(2048,0);tick();tick();
   assert(navigation.page!=Page::Quick&&scene.moveSerial==uint8_t(serial+1)&&scene.move==1);
   tick(0,2048);tick();tick();assert(navigation.page==Page::Quick&&scene.moveSerial==uint8_t(serial+2)&&scene.move==-1);
   tick(2048,2048,true);fake_millis+=510;tick(2048,2048,true);tick();tick();assert(navigation.page==Page::Performance);}
  // Switches, range meters, breadcrumbs, shimmer and the select flash.
  {navigation=MenuNavigation::State{};navigation.page=Page::Settings;navigation.row=0;refresh(true);
   assert(scene.toggleMask==(1u<<(TurnScreen+1))&&!strcmp(scene.lines[2],"Power")&&!strcmp(scene.lines[SettingsRow::Stick+1],"Stick")&&!strcmp(scene.lines[CalibrateKeys+1],"Calibrate keys"));
   navigation.row=Diagnostics;refresh(true);assert(!strcmp(scene.lines[scene.selected],"Scanner diagnostics"));
   // Note display: Off, Label (a new board's), Number, MIDI; it is a saved preference.
   navigation.row=0;refresh(true);assert(!strcmp(scene.lines[SettingsRow::NoteNames+1],"Note display")&&!strcmp(scene.values[SettingsRow::NoteNames+1],"Label")&&UserSettings::get().noteDisplay==NoteDisplay::Label);
   const auto shows=[&](const char* value){navigation=MenuNavigation::State{};navigation.page=Page::Settings;refresh(true);return !strcmp(scene.values[SettingsRow::NoteNames+1],value);};
   choose(Page::Settings,SettingsRow::NoteNames);assert(UserSettings::get().noteDisplay==NoteDisplay::Number&&UserSettings::pending()&&shows("Number"));
   choose(Page::Settings,SettingsRow::NoteNames);assert(UserSettings::get().noteDisplay==NoteDisplay::Midi&&shows("MIDI"));
   choose(Page::Settings,SettingsRow::NoteNames);assert(UserSettings::get().noteDisplay==NoteDisplay::Midi);
   for(unsigned i=0;i<4;++i)choose(Page::Settings,SettingsRow::NoteNames,-1);
   assert(UserSettings::get().noteDisplay==NoteDisplay::Off&&shows("Off"));
   choose(Page::Settings,SettingsRow::NoteNames);assert(UserSettings::get().noteDisplay==NoteDisplay::Label&&shows("Label"));
   // Split sketches: half a second to five, in half seconds; a new board waits 2.5 s.
   const auto splits=[&](const char* value){navigation=MenuNavigation::State{};navigation.page=Page::Settings;refresh(true);return !strcmp(scene.values[SettingsRow::SplitSketches+1],value);};
   assert(splits("2.5 s"));choose(Page::Settings,SettingsRow::SplitSketches);assert(splits("3.0 s"));
   for(unsigned i=0;i<8;++i)choose(Page::Settings,SettingsRow::SplitSketches);assert(splits("5.0 s")&&UserSettings::get().sketchGap==10);
   for(unsigned i=0;i<12;++i)choose(Page::Settings,SettingsRow::SplitSketches,-1);assert(splits("0.5 s")&&UserSettings::get().sketchGap==1);
   UserSettings::set(&UserSettings::Values::sketchGap,UserSettings::kDefaultSketchGap);
   navigation=MenuNavigation::State{};navigation.page=Page::Settings;navigation.row=0;refresh(true);
   navigation.row=UpdateFirmware;refresh(true);assert(!strcmp(scene.lines[scene.selected],"Firmware"));
   // The serial is the front of the chip's ID; choosing it changes nothing.
   navigation.row=SettingsRow::Serial;refresh(true);assert(!strcmp(scene.lines[scene.selected],"Serial no.")&&!strcmp(scene.values[scene.selected],"0123-4567"));
   activate(*listPage(Page::Settings));refresh(true);assert(navigation.page==Page::Settings&&navigation.row==SettingsRow::Serial&&!firmwareUpdate);navigation.row=0;refresh(true);
   assert(scene.meterMask==1u<<(SettingsRow::SplitSketches+1)&&!scene.crumb[0]);
   navigation.page=Page::Midi;navigation.parent=Page::Settings;refresh(true);assert(!strcmp(scene.crumb,"Setup")&&scene.crumbIcon==5&&scene.toggleMask==6&&!strcmp(scene.lines[1],"USB MIDI")&&!strcmp(scene.lines[2],"TRS MIDI"));
   navigation.page=Page::Metronome;refresh(true);assert(!strcmp(scene.crumb,"Synth")&&(scene.toggleMask&2)&&(scene.meterMask&(1u<<2|1u<<3|1u<<4|1u<<5))==(1u<<2|1u<<4|1u<<5));
   strcpy(scene.lines[MenuDisplay::kFooter],"x");
   SynthOutput::testJob={};SynthOutput::testJob.phase=1;SynthOutput::testJob.action=0;SynthOutput::finishJob=false;navigation.page=Page::Presets;refresh(true);
   assert(!strcmp(scene.lines[MenuDisplay::kFooter],"Reading names...")&&(scene.shimmerMask&(1u<<MenuDisplay::kFooter))&&!(scene.shimmerMask&1));
   SynthOutput::testJob={};SynthOutput::finishJob=true;
   usbMidi=false;navigation=MenuNavigation::State{};navigation.page=Page::Midi;navigation.row=0;tick();tick();const uint8_t flash=scene.flashSerial;
   tick(4095);tick();tick();assert(usbMidi&&scene.flashSerial==uint8_t(flash+1)&&(scene.toggleOn&(1u<<1)));
   usbMidi=false;}
  // Stick: a job for each direction, under what the four pushes do now.
  {using namespace StickJobs;const auto flick=[&](int x,int y){tick(uint16_t(x),uint16_t(y));tick();tick();};
   const auto shows=[&](const char* text){for(unsigned i=0;i<editorArt.labels;++i)if(!strcmp(editorArt.label[i].text,text))return true;return false;};
   navigation=MenuNavigation::State{};navigation.page=Page::Settings;navigation.row=SettingsRow::Stick;tick();tick();flick(4095,2048);refresh(true);
   assert(navigation.page==Page::Stick&&!strcmp(scene.crumb,"Setup")&&!strcmp(scene.values[1],"Pitch bend")&&!strcmp(scene.values[2],"Modulation")&&!strcmp(scene.values[3],"2 st")&&scene.art);
   assert(shows("Bend-")&&shows("Bend+")&&shows("Mod-")&&shows("Mod+")&&!scene.lines[8][0]&&!strcmp(scene.lines[StickRow::Hold+1],"Hold time")&&!strcmp(scene.values[StickRow::Hold+1],"0.50 s"));
   choose(Page::Stick,1);refresh(true);assert(UserSettings::get().stick.upDown==Octave&&PerformanceControls::stick.upDown==Octave&&!strcmp(scene.values[2],"Octave")&&shows("Oct+")&&!strcmp(scene.lines[8],"No stick modulation"));
   choose(Page::Stick,StickRow::Bend,-1);refresh(true);assert(UserSettings::get().stick.bend==7&&!strcmp(scene.values[3],"1.75 st"));
   for(unsigned i=0;i<12;++i)choose(Page::Stick,StickRow::Bend,-1);refresh(true);assert(UserSettings::get().stick.bend==1&&!strcmp(scene.values[3],"0.25 st"));
   for(unsigned i=0;i<12;++i)choose(Page::Stick,0,-1);refresh(true);assert(UserSettings::get().stick.across==Off&&!strcmp(scene.values[1],"Off")&&!shows("Bend+"));
   choose(Page::Stick,StickRow::DeadZone);assert(navigation.deadzone==16&&UserSettings::get().deadzone==16);navigation.deadzone=15;rememberJoystick();
   // Hold time: a quarter of a second to one, and the next hold follows it.
   choose(Page::Stick,StickRow::Hold,-1);refresh(true);assert(!strcmp(scene.values[StickRow::Hold+1],"0.45 s")&&navigation.holdMs==450);
   for(unsigned i=0;i<8;++i)choose(Page::Stick,StickRow::Hold,-1);refresh(true);assert(!strcmp(scene.values[StickRow::Hold+1],"0.25 s")&&navigation.holdMs==250&&UserSettings::get().stickHold==5);
   for(unsigned i=0;i<20;++i)choose(Page::Stick,StickRow::Hold);refresh(true);assert(!strcmp(scene.values[StickRow::Hold+1],"1.00 s")&&navigation.holdMs==1000);
   UserSettings::set(&UserSettings::Values::stickHold,UserSettings::kDefaultStickHold);
   // Try it plays the stick where it is chosen: only its button leaves.
   navigation=MenuNavigation::State{};navigation.page=Page::Stick;navigation.row=StickRow::Try;tick();tick();flick(4095,2048);refresh(true);
   assert(navigation.page==Page::StickTry&&DeviceMenu::playMode()&&PerformanceControls::playing&&scene.stick&&!strcmp(scene.lines[1],"Push it, or play"));
   tick(0,2048);refresh(true);assert(navigation.page==Page::StickTry&&scene.stickX==-27&&scene.stickY==0);tick();
   const auto act=[&](Job job,int way){PerformanceControls::step=job;PerformanceControls::stepWay=way;tick();};
   WebControl::testTranspose=0;act(Octave,1);refresh(true);assert(WebControl::testTranspose==12&&!strcmp(scene.lines[1],"Transpose +12"));
   tick(2048,2048,true);fake_millis+=60;tick();tick();assert(navigation.page==Page::Stick&&navigation.row==StickRow::Try&&!DeviceMenu::playMode());
   act(Octave,1);assert(WebControl::testTranspose==12); // Nothing steps in the menu.
   // On Performance: octaves are the tuning's own, and stop whole at the ends.
   navigation=MenuNavigation::State{};tick();tick();WebControl::testDivisions=31;WebControl::testTranspose=0;WebControl::testMost=63;
   act(Octave,-1);act(Octave,-1);refresh(true);assert(WebControl::testTranspose==-62&&!strcmp(scene.lines[MenuDisplay::kFooter],"Transpose -62"));
   act(Octave,-1);refresh(true);assert(WebControl::testTranspose==-62&&!strcmp(scene.lines[MenuDisplay::kFooter],"No further octave"));
   act(Step,-1);act(Step,-1);refresh(true);assert(WebControl::testTranspose==-63&&!strcmp(scene.lines[MenuDisplay::kFooter],"No further step"));
   fake_millis+=1600;tick();tick();refresh(true);assert(!strcmp(scene.lines[MenuDisplay::kFooter],"Hold")&&!strcmp(scene.values[MenuDisplay::kFooter],"2x click"));
   // Flicks made while the last one is applied add up; a busy board gives up aloud.
   WebControl::transposeAccept=false;act(Step,1);act(Step,1);assert(WebControl::testTranspose==-63);WebControl::transposeAccept=true;tick();assert(WebControl::testTranspose==-61);
   WebControl::transposeAccept=false;act(Step,1);fake_millis+=1000;tick();refresh(true);assert(!strcmp(scene.lines[MenuDisplay::kFooter],"Busy. Try again"));WebControl::transposeAccept=true;tick();assert(WebControl::testTranspose==-61);
   WebControl::testDivisions=12;WebControl::testTranspose=0;WebControl::testMost=127;
   // Profiles: the next used place either way, round the ends, once the keys are up.
   ProfilesFake::reset();act(StickJobs::Profile,1);refresh(true);assert(!strcmp(scene.lines[MenuDisplay::kFooter],"No profiles saved"));
   ProfilesFake::put(1,"Glass");ProfilesFake::put(5,"Solo");
   act(StickJobs::Profile,1);tick();refresh(true);assert(ProfilesFake::loads==1&&ProfilesFake::current==2&&!strcmp(scene.lines[MenuDisplay::kFooter],"2 Glass"));
   act(StickJobs::Profile,-1);tick();assert(ProfilesFake::current==6);act(StickJobs::Profile,1);tick();assert(ProfilesFake::current==2&&ProfilesFake::loads==3);
   held=true;act(StickJobs::Profile,1);refresh(true);assert(ProfilesFake::loads==3&&!strcmp(scene.lines[MenuDisplay::kFooter],"6 Solo"));
   fake_millis+=1100;tick();refresh(true);assert(!strcmp(scene.lines[MenuDisplay::kFooter],"Release keys to load"));held=false;tick();tick();assert(ProfilesFake::current==6&&ProfilesFake::loads==4);
   ProfilesFake::places[1].used=false;act(StickJobs::Profile,1);refresh(true);assert(ProfilesFake::loads==4&&!strcmp(scene.lines[MenuDisplay::kFooter],"No other profile"));
   ProfilesFake::put(1,"Glass");act(StickJobs::Profile,1);ProfilesFake::notice="Preset not found";tick();tick();refresh(true);assert(!strcmp(scene.lines[MenuDisplay::kFooter],"Preset not found"));
   // Leaving Performance forgets one still waiting.
   held=true;act(StickJobs::Profile,1);navigation.page=Page::Settings;tick();held=false;tick();tick();assert(ProfilesFake::loads==5);
   ProfilesFake::reset();fake_millis+=1600;UserSettings::rememberStick({});PerformanceControls::stick={};navigation=MenuNavigation::State{};tick();tick();}
  // Profiles: eight places named by what they hold, then Load, Save here and
  // Clear. Replacing one and clearing one ask first; another row forgets that.
  {ProfilesFake::reset();ProfilesFake::put(1,"Glass 31 EDO");ProfilesFake::current=2;
   const auto flick=[&]{tick(4095);tick();tick();};const auto on=[&](unsigned row,const char* line){navigation.row=uint16_t(row);refresh(true);return !strcmp(scene.lines[row+1],line);};
   navigation=MenuNavigation::State{};navigation.page=Page::Settings;tick();tick();refresh(true);assert(!strcmp(scene.lines[1],"Profiles"));
   flick();refresh(true);assert(navigation.page==Page::Profiles&&!strcmp(scene.lines[1],"1 Empty")&&!strcmp(scene.lines[2],"2 Glass 31 EDO")&&!strcmp(scene.lines[8],"8 Empty")&&scene.confirmed==2&&!strcmp(scene.crumb,"Setup"));
   navigation.row=1;flick();refresh(true);assert(navigation.page==Page::ProfileSlot&&!strcmp(scene.lines[0],"Profile 2")&&!strcmp(scene.lines[5],"Glass 31 EDO")&&!strcmp(scene.lines[6],"Warm Pad")&&!strcmp(scene.lines[9],"Major")&&scene.confirmed==-1);
   assert(on(0,"Load"));flick();assert(ProfilesFake::loads==1&&navigation.page==Page::ProfileSlot);
   ProfilesFake::loading=true;refresh(true);assert(!strcmp(scene.lines[MenuDisplay::kFooter],"Loading profile..."));flick();assert(ProfilesFake::loads==1);
   ProfilesFake::loading=false;ProfilesFake::notice="Profile loaded";refresh(true);assert(!strcmp(scene.lines[MenuDisplay::kFooter],"Profile loaded"));
   assert(on(1,"Save here"));tick();tick();flick();refresh(true);assert(!ProfilesFake::saves&&!strcmp(scene.values[2],"Sure? \x1a"));
   tick(2048,4095);tick();tick();tick(2048,0);tick();tick();refresh(true);assert(navigation.row==1&&!scene.values[2][0]); // Away and back.
   flick();flick();assert(ProfilesFake::saves==1&&!strcmp(ProfilesFake::places[1].name,"Warm Pad 12 EDO"));
   assert(on(2,"Clear"));tick();tick();flick();assert(!ProfilesFake::clears);flick();refresh(true);assert(ProfilesFake::clears==1&&!strcmp(scene.lines[0],"Profile 2")&&!strcmp(scene.lines[5],"Save here to keep how"));
   navigation.row=1;tick();tick();flick();assert(ProfilesFake::saves==2); // An empty place needs no second flick.
   ProfilesFake::refusal="Release keys first";navigation.row=0;tick();tick();flick();refresh(true);assert(!strcmp(scene.lines[MenuDisplay::kFooter],"Release keys first"));
   tick(0);tick();tick();assert(navigation.page==Page::Profiles&&navigation.row==1);tick(0);tick();tick();assert(navigation.page==Page::Settings);
   ProfilesFake::reset();noticeUntil=0;}
  // Restore defaults asks first, on a page that starts on the way out; a sound
  // chosen and calibration stay.
  {navigation=MenuNavigation::State{};navigation.page=Page::Settings;navigation.row=SettingsRow::Restore;tick();tick();
   UserSettings::set(&UserSettings::Values::noteDisplay,NoteDisplay::Midi);UserSettings::rememberSound(UserSettings::Sound::Flash,7);
   const auto soundWas=UserSettings::get().sound.slot;navigation.deadzone=30;rememberJoystick();UserSettings::set(&UserSettings::Values::stickHold,5);navigation.holdMs=250;
   PerformanceControls::pedal.config={PerformanceControls::Expression,true,100,900};
   const unsigned pedalSaves=PerformanceControls::saves,stickWas=stickSaves,applied=PowerControl::applied;leds.power_enabled=usbMidi=trsMidi=false;
   tick(4095);tick();tick();refresh(true);assert(navigation.page==Page::RestoreDefaults&&navigation.row==0&&!strcmp(scene.lines[1],"Keep my settings")&&!strcmp(scene.lines[2],"Restore defaults")&&!strcmp(scene.crumb,"Setup")&&!WebControl::restores);
   tick(4095);tick();tick();assert(navigation.page==Page::Settings&&navigation.row==SettingsRow::Restore&&!WebControl::restores&&UserSettings::get().noteDisplay==NoteDisplay::Midi);
   const auto confirm=[&]{tick(4095);tick();tick();navigation.row=1;tick(4095);tick();tick();};
   held=true;confirm();held=false;assert(navigation.page==Page::RestoreDefaults&&!WebControl::restores&&!strcmp(busyNotice,"Release keys first"));
   WebControl::restoreAccept=false;tick(4095);tick();tick();WebControl::restoreAccept=true;assert(navigation.page==Page::RestoreDefaults&&UserSettings::get().noteDisplay==NoteDisplay::Midi&&navigation.deadzone==30);
   tick(4095);tick();tick();
   assert(WebControl::restores==1&&PowerControl::applied==applied+1&&navigation.page==Page::Settings&&navigation.row==SettingsRow::Restore);
   assert(UserSettings::get().noteDisplay==NoteDisplay::Label&&UserSettings::get().deadzone==15&&navigation.deadzone==15&&UserSettings::get().stickHold==UserSettings::kDefaultStickHold&&navigation.holdMs==500&&UserSettings::get().sketchGap==UserSettings::kDefaultSketchGap);
   assert(UserSettings::get().sound.slot==soundWas&&UserSettings::get().sound.medium==UserSettings::Sound::Flash&&stickSaves==stickWas);
   assert(leds.power_enabled&&usbMidi&&trsMidi&&PerformanceControls::pedal.config.pedal==PerformanceControls::Off&&PerformanceControls::pedal.config.maximum==4095&&PerformanceControls::saves==pedalSaves+1);
   usbMidi=trsMidi=false;noticeUntil=0;PerformanceControls::saves=pedalSaves;PerformanceControls::pedal={};}
  // Turn screen: layout rows that hold the board differently from the chosen
  // layout show which way it turns; choosing one turns the screen and stick
  // together, and the footer says how to turn the board.
  {using namespace SettingsRow;using namespace MenuDisplay;
   auto turnedInput=turned({2048,0,false,true,0},1);assert(turnedInput.x==4095&&turnedInput.y==2048); // Turned a quarter clockwise, the stick's up is the player's right.
   turnedInput=turned({0,2048,false,true,0},3);assert(turnedInput.x==2048&&turnedInput.y==4095); // Left reads as down after three.
   const int savedItems=int(contentItems);contentItems=3;WebControl::testTurns[0]=0;WebControl::testTurns[1]=1;WebControl::testTurns[2]=3;
   WebControl::testLayoutTurn=0;navigation=MenuNavigation::State{};tick();tick();assert(screenTurn==0&&orientationNow==0);
   navigation.page=Page::Content;navigation.category=1;navigation.row=0;refresh(true);
   assert(!scene.turn[1]&&scene.turn[2]==kTurnClockwise&&scene.turn[3]==kTurnAnticlockwise); // A turn of 1 is a quarter clockwise.
   navigation.category=3;refresh(true);for(auto t:scene.turn)assert(!t); // Scales never turn the board.
   {navigation.category=2;navigation.row=0;refresh(true);const unsigned o=contentOffset();assert(!scene.turn[1+o]&&scene.turn[2+o]==kTurnClockwise&&scene.turn[3+o]==kTurnAnticlockwise);} // A tuning shows how its layout would.
   // Choosing a turned layout: the card shows how to turn the board, the way
   // it is held now, and takes no input; then the screen and stick turn.
   WebControl::testLayoutTurn=1;navigation=MenuNavigation::State{};for(unsigned i=0;i<40&&!shown.turnCard;++i)tick(); // Its lights are read before it draws.
   assert(turnCard&&screenTurn==0&&orientationNow==0&&UserSettings::get().turn==1&&shown.turnCard==kTurnClockwise&&shown.turnFrom==0);
   tick(2048,2048,true);fake_millis+=600;tick(2048,2048,true);tick();assert(navigation.page==Page::Performance); // A hold does nothing.
   // The picture wears the lights the keys have, read a few a visit and again as they change.
   const auto lightsRead=[&](uint16_t base){for(unsigned i=0;i<200;++i){const unsigned before=LedDiagnostics::lightReads;tick();assert(LedDiagnostics::lightReads-before<=kTurnKeysRead);bool all=true;for(unsigned k=0;k<133;++k)all=all&&turnKeys[k]==base+k;if(all)return true;}return false;};
   assert(lightsRead(0x100));LedDiagnostics::testLightBase=0x400;assert(lightsRead(0x400)&&turnCard);
   fake_millis+=kTurnCardMs;tick();tick();tick();assert(!turnCard&&!shown.turnCard&&screenTurn==1&&orientationNow==3&&editorHost.boardTurn()==1&&Motion::held==1);
   navigation.page=Page::Content;navigation.category=1;refresh(true);
   assert(scene.turn[1]==kTurnAnticlockwise&&!scene.turn[2]&&scene.turn[3]==kTurnAround);
   assert(turnedSectors(1)==1u<<4&&turnedSectors(0x8000)==1u<<3);
   // The stick turned with the board: its own up toggles Turn screen off.
   navigation=MenuNavigation::State{};navigation.page=Page::Settings;navigation.row=TurnScreen;refresh(true);
   assert(!strcmp(scene.lines[TurnScreen+1],"Turn screen")&&(scene.toggleOn&(1u<<(TurnScreen+1))));
   tick();tick(2048,0);tick();tick();assert(UserSettings::get().upright==1&&turnCard&&turnHint==kTurnAnticlockwise&&screenTurn==1);
   for(unsigned i=0;i<40&&!shown.turnCard;++i)tick();assert(shown.turnCard==kTurnAnticlockwise&&shown.turnFrom==1); // Back from how it is held now.
   fake_millis+=kTurnCardMs;tick();tick();assert(!turnCard&&screenTurn==0&&orientationNow==0);
   refresh(true);assert(!(scene.toggleOn&(1u<<(TurnScreen+1))));
   navigation.page=Page::Content;navigation.category=1;refresh(true);for(auto t:scene.turn)assert(!t); // Upright: nothing turns.
   // A dark panel turns at once, with no card.
   {UserSettings::set(&UserSettings::Values::upright,0);}
   display.blanked=true;navigation=MenuNavigation::State{};tick();assert(!turnCard&&screenTurn==1&&orientationNow==3);
   WebControl::testLayoutTurn=0;display.blanked=true;tick();assert(!turnCard&&screenTurn==0&&UserSettings::get().turn==0);
   display.blanked=false;tick();tick();WebControl::testLayoutTurn=-1;contentItems=unsigned(savedItems);}
  // Idle centered forwarding does not count as activity.
  tick();const auto idle=activities;for(unsigned i=0;i<10;++i)tick(2050,2046);assert(activities==idle);
  navigation.page=Page::Content;navigation.category=3;navigation.row=0;navigation.editing=true;refresh(true);assert(!strcmp(scene.lines[1],"Transpose")&&!strcmp(scene.values[1],"0")&&!strcmp(scene.lines[2],"Key")&&!strcmp(scene.values[2],"C")&&!strcmp(scene.lines[3],"Scale Lock")&&!strcmp(scene.lines[4],"Content")&&scene.edited==1);
  WebControl::testTranspose=5;refresh(true);assert(!strcmp(scene.values[1],"+5"));WebControl::testTranspose=-12;refresh(true);assert(!strcmp(scene.values[1],"-12"));WebControl::testTranspose=0;
  { // Held, Transpose goes up a step at a time, then by about half a semitone in a large tuning.
    const auto held=[&](unsigned divisions,unsigned ms){
      WebControl::testDivisions=divisions;navigation.requireCenter();tick();tick();int most=0;WebControl::testTranspose=0;
      for(const uint32_t from=fake_millis;fake_millis-from<ms;){const int was=WebControl::testTranspose;tick(2048,0);fake_millis+=10;most=std::max(most,WebControl::testTranspose-was);}
      tick();return most;};
    assert(held(311,1200)==1&&held(311,2500)==13&&held(12,2500)==1);
    assert(navigation.page==Page::Content&&navigation.editing);WebControl::testDivisions=12;WebControl::testTranspose=0;refresh(true);
  }
  navigation.editing=false;navigation.category=1;navigation.row=1;contentItems=2;refresh(true);
  assert(scene.section==MenuDisplay::Section::Layout&&scene.confirmed==1&&scene.previewed==2&&scene.selected==2);
  contentItems=1;
  navigation.editing=false;navigation.page=Page::Quick;refresh(true);assert(!scene.lines[0][0]&&!scene.lines[MenuDisplay::kFooter][0]&&scene.pie);
  fake_millis+=1510;navigation.page=Page::Settings;navigation.row=SettingsRow::Diagnostics;refresh(true);assert(scene.selected==10);
  assert(strstr(scene.values[MenuDisplay::kFooter],"Enter"));
  navigation.row=SettingsRow::SaveSettings;refresh(true);assert(scene.selected==8&&strstr(scene.values[MenuDisplay::kFooter],"Save"));
  navigation.row=SettingsRow::CalibrateKeys;refresh(true);assert(scene.selected==7&&strstr(scene.values[MenuDisplay::kFooter],"Enter"));
  navigation.row=SettingsRow::Power;refresh(true);assert(strstr(scene.values[MenuDisplay::kFooter],"Enter")&&!strcmp(scene.lines[scene.selected],"Power"));
  navigation.page=Page::Power;navigation.row=0;refresh(true);assert(strstr(scene.values[MenuDisplay::kFooter],"Edit")&&!strcmp(scene.crumb,"Setup"));
  navigation.page=Page::Settings;
  navigation.row=SettingsRow::NoteNames;refresh(true);assert(strstr(scene.values[MenuDisplay::kFooter],"Edit"));
  navigation.page=Page::Midi;navigation.row=7;refresh(true);assert(strstr(scene.values[MenuDisplay::kFooter],"Send"));
  navigation.page=Page::Content;navigation.category=1;navigation.row=0;refresh(true);assert(strstr(scene.values[MenuDisplay::kFooter],"Select"));

  navigation.page=Page::Arpeggiator;navigation.row=5;navigation.editing=true;refresh(true);assert(scene.edited==scene.selected);assert(!strcmp(scene.lines[6],"Tempo"));assert(!strcmp(scene.values[6],"235 BPM"));assert(scene.lines[MenuDisplay::kFooter][0]==0x1b&&scene.values[MenuDisplay::kFooter][0]==0x18);
  navigation.editing=false;refresh(true);assert(scene.lines[MenuDisplay::kFooter][0]==0x1b&&scene.values[MenuDisplay::kFooter][strlen(scene.values[MenuDisplay::kFooter])-1]==0x1a);
  navigation=MenuNavigation::State{};navigation.page=Page::Content;navigation.category=3;navigation.row=MenuNavigation::ScaleRow::Lock;
  tick();tick(4095);assert(lockEnabled&&!navigation.editing);tick(4095);assert(lockEnabled);tick();tick(4095);assert(!lockEnabled&&!navigation.editing);
  refresh(true);assert(strstr(scene.values[MenuDisplay::kFooter],"Toggle"));
  // Visits with no new sample, exchange, redraw or 10 ms tick only advance the
  // OLED. A new sample or a completed exchange runs navigation immediately.
  tick();tick();
  {const bool lock=lockEnabled;const auto draws=drawCalls;
   input={4095,2048,false,true,fake_millis};
   for(unsigned i=0;i<3;++i)DeviceMenu::loop();
   assert(lockEnabled==lock&&drawCalls==draws+3);
   ++Joystick::sampleCount;DeviceMenu::loop();assert(lockEnabled!=lock);
   tick();tick();input={4095,2048,false,true,fake_millis};DeviceMenu::loop();assert(lockEnabled!=lock);
   Joystick::exchangedNow=true;DeviceMenu::loop();Joystick::exchangedNow=false;assert(lockEnabled==lock);
   ++Joystick::sampleCount;input={2048,2048,false,true,fake_millis};DeviceMenu::loop();
   input={4095,2048,false,true,fake_millis};const bool before=lockEnabled;
   fake_millis+=9;DeviceMenu::loop();assert(lockEnabled==before);
   fake_millis+=1;DeviceMenu::loop();assert(lockEnabled!=before);tick();}
  // A transport visit still draws a slice. Bookkeeping, the format and the
  // next slice then each take their own visit.
  tick();tick();
  {fake_millis+=60;++Joystick::sampleCount;scene.lines[0][0]='Z';Joystick::serviceWorkUs=25;const auto draws=drawCalls;
   DeviceMenu::loop();assert(drawCalls==draws+1&&scene.lines[0][0]=='Z');
   Joystick::serviceWorkUs=0;DeviceMenu::loop();assert(drawCalls==draws+1&&scene.lines[0][0]=='Z');
   DeviceMenu::loop();assert(drawCalls==draws+1&&scene.lines[0][0]!='Z');
   DeviceMenu::loop();assert(drawCalls==draws+2);fakeWorkUs=0;}
  // A catalog/navigation slice longer than 20 us must not starve OLED drawing.
  countDelayUs=25;contentItems=32;shown={};navigation.row=0;fake_millis+=60;tick();
  for(unsigned i=0;i<110;++i)tick(2048,4095);
  assert(navigation.row>8&&!strcmp(shown.lines[0],"Scale")&&shown.selected==MenuDisplay::kVisibleOptions);countDelayUs=0;contentItems=1;
  // Upward movement keeps the viewport still until the highlight reaches its top.
  contentItems=32;const auto bottomRow=navigation.row;refresh(true);
  const unsigned first=bottomRow-(MenuDisplay::kVisibleOptions-1);
  --navigation.row;refresh(true);assert(scene.selected==MenuDisplay::kVisibleOptions-1);
  navigation.row=first;refresh(true);assert(scene.selected==1);
  if(first){--navigation.row;refresh(true);assert(scene.selected==1);}
  contentItems=1;
  // A held scroll never requests or runs previews. Center settles for 80 ms,
  // then only the last highlighted item is loaded; busy work retries calmly.
  navigation=MenuNavigation::State{};navigation.page=Page::Content;navigation.category=1;contentItems=32;
  browseWatching=false;previewRequests=0;tick();
  for(unsigned i=0;i<110;++i)tick(2048,4095);
  assert(navigation.row>8&&previewRequests==0&&previewPaused);
  const auto lastRow=navigation.row;tick();for(unsigned i=0;i<6;++i)tick();assert(previewRequests==0);
  tick();tick();assert(previewRequests==1&&previewCategory==1&&previewOrdinal==lastRow&&!previewPaused);
  for(unsigned i=0;i<50;++i)tick();assert(previewRequests==1);
  const auto beforeCancel=previewCancels;tick(2048,0);assert(previewPaused&&previewCancels>beforeCancel);
  tick();previewAccept=false;for(unsigned i=0;i<20;++i)tick();assert(previewRequests<=3);
  previewAccept=true;for(unsigned i=0;i<11;++i)tick();const auto accepted=previewRequests;
  for(unsigned i=0;i<20;++i)tick();assert(previewRequests==accepted);
  WebControl::testFolderRows=true;tick(0);assert(navigation.page==Page::ContentFolders&&!previewPaused&&!browseWatching);WebControl::testFolderRows=false;
  navigation=MenuNavigation::State{};navigation.page=Page::Content;navigation.category=3;navigation.row=0;
  tick();for(unsigned i=0;i<10;++i)tick();assert(previewRequests==accepted); // Transpose, Key and Scale Lock are not scale choices.
  tick(2048,4095);tick();for(unsigned i=0;i<10;++i)tick();assert(navigation.row==1&&previewRequests==accepted);
  tick(2048,4095);tick();for(unsigned i=0;i<10;++i)tick();assert(navigation.row==2&&previewRequests==accepted);
  tick(2048,4095);tick();for(unsigned i=0;i<10;++i)tick();assert(previewCategory==3&&previewOrdinal==0&&previewRequests==accepted+1);
  contentItems=1;
  // A programmatic folder open survives the OLED's dark redraw/wake frame.
  display.blanked=true;contentItems=32;assert(DeviceMenu::browseContent(2,31));tick();assert(navigation.page==Page::Content&&navigation.row==32); // Below the Dynamic JI switch.tick();assert(!display.blanked);contentItems=1;
  // Root content items open directly; Back goes to Quick, while actual folders remain navigable.
  WebControl::testRootItems=true;assert(DeviceMenu::browseContent(1,0));tick();
  assert(navigation.page==Page::ContentFolders&&navigation.row==0);refresh(true);assert(!strcmp(scene.lines[1],"Content")&&!scene.values[1][0]);
  tick();tick(0);assert(navigation.page==Page::Quick);
  WebControl::testRootItems=false;WebControl::testFolderRows=true;navigation.page=Page::ContentFolders;navigation.category=1;navigation.row=0;navigation.requireCenter();
  tick();refresh(true);assert(!strcmp(scene.values[1],"Open"));tick(4095);assert(navigation.page==Page::Content);tick();tick(0);assert(navigation.page==Page::ContentFolders);
  // Back from a folder, and from Dynamic JI's settings, lands on the row left, scrolled as it was.
  {const auto items=contentItems;contentItems=32;navigation=MenuNavigation::State{};navigation.page=Page::ContentFolders;navigation.category=1;navigation.row=0;tick();
   for(unsigned i=0;i<14;++i){tick(2048,4095);tick();}for(unsigned i=0;i<3;++i){tick(2048,0);tick();}
   const unsigned row=navigation.row,first=firstVisibleRow();assert(row==11&&first>0);
   tick(4095);tick();assert(navigation.page==Page::Content);tick(2048,4095);tick();tick(0);tick();tick();assert(navigation.page==Page::ContentFolders&&navigation.row==row&&firstVisibleRow()==first);
   contentItems=items;}
  WebControl::testFolderRows=false;
  // Tuning lists start with the Dynamic JI switch; while it is on, its settings
  // follow and open a page of the playing sound's settings.
  {
    navigation=MenuNavigation::State{};navigation.page=Page::ContentFolders;navigation.category=2;navigation.row=0;navigation.requireCenter();
    tick();refresh(true);assert(!strcmp(scene.lines[1],"Dynamic JI")&&!strcmp(scene.values[1],"Off")&&!DynamicTuning::enabled());
    const auto before=previewRequests;
    tick(4095);tick();assert(DynamicTuning::enabled()&&UserSettings::get().dynamicJi==1&&navigation.row==0);
    refresh(true);assert(!strcmp(scene.values[1],"On")&&!strcmp(scene.lines[2],"Dynamic JI settings"));
    tick(2048,4095);tick();for(unsigned i=0;i<10;++i)tick();assert(navigation.row==1&&previewRequests==before); // Not a tuning.
    tick(4095);tick();assert(navigation.page==Page::DynamicJi&&navigation.row==0);
    tick(0);tick();assert(navigation.page==Page::ContentFolders&&navigation.row==1);tick(4095);tick();assert(navigation.page==Page::DynamicJi&&navigation.row==0);
    refresh(true);assert(!strcmp(scene.lines[0],"Dynamic JI")&&!strcmp(scene.lines[1],"Ratios")&&!strcmp(scene.values[1],"5-limit")&&!strcmp(scene.lines[2],"Settings")&&!strcmp(scene.values[2],"From sound"));
    tick(2048,4095);tick();refresh(true);assert(navigation.row==1&&!strcmp(scene.values[MenuDisplay::kFooter],"Switch \x1a"));
    const auto& inUse=DynamicTuning::settings();assert(&inUse==&DynamicTuning::sound());
    tick(2048,4095);tick();assert(navigation.row==2);refresh(true);assert(!strcmp(scene.values[3],"Choir")&&!strcmp(scene.values[MenuDisplay::kFooter],"Edit \x1a"));
    // Movement: Choir to Settle.
    tick(4095);tick();assert(navigation.editing);tick(2048,0);tick();tick(0);tick();
    assert(!navigation.editing&&DynamicTuning::sound().movement==1);
    // Glide: Auto first, then milliseconds.
    tick(2048,4095);tick();assert(navigation.row==3);refresh(true);assert(!strncmp(scene.values[4],"Auto ",5));
    tick(4095);tick();tick(2048,0);tick();tick(0);tick();assert(DynamicTuning::sound().glideMs==0);
    // Glide motion opens a page of the sources that move it.
    tick(2048,4095);tick();assert(navigation.row==4);refresh(true);
    assert(!strcmp(scene.lines[5],"Retune motion")&&!strcmp(scene.values[5],"Off")&&!strcmp(scene.values[MenuDisplay::kFooter],"Open \x1a"));
    tick(4095);tick();assert(navigation.page==Page::RetuneMotion&&navigation.row==0&&!navigation.editing);
    refresh(true);assert(!strcmp(scene.lines[0],"Retune motion")&&!strcmp(scene.lines[1],"Joystick")&&!strcmp(scene.values[1],"Off")&&!strcmp(scene.lines[4],"Expression"));
    // Joystick moves Glide: +10% in two steps.
    tick(4095);tick();assert(navigation.editing);tick(2048,0);tick();tick(2048,0);tick();tick(0);tick();
    assert(!navigation.editing&&DynamicTuning::sound().routes[DynamicTuning::GlideTarget*DynamicTuning::kSources+DynamicTuning::JoystickMod]==100);
    refresh(true);assert(!strcmp(scene.values[1],"+10%"));
    // Back lands on its row, which names the source.
    tick(0);tick();assert(navigation.page==Page::DynamicJi&&navigation.row==4);refresh(true);assert(!strcmp(scene.values[5],"Joystick"));
    // Purity motion moves Purity; Expression reads full without a pedal.
    tick(2048,4095);tick();tick(2048,4095);tick();assert(navigation.row==6);
    tick(4095);tick();assert(navigation.page==Page::PurityMotion);
    for(unsigned i=0;i<3;++i){tick(2048,4095);tick();}assert(navigation.row==3);
    tick(4095);tick();tick(2048,4095);tick();tick(0);tick();
    assert(DynamicTuning::sound().routes[DynamicTuning::PurityTarget*DynamicTuning::kSources+DynamicTuning::Expression]==-50);
    refresh(true);assert(!strcmp(scene.values[4],"-5%")&&!strcmp(scene.lines[6],"Purity now: 95%"));
    refresh(true);assert(!strcmp(scene.lines[10],"Saved with the sound"));
    tick(0);tick();assert(navigation.page==Page::DynamicJi&&navigation.row==6);
    // Movement, Glide and both motions differ from the stored sound: one flick undoes them.
    const auto down=[&](unsigned n){while(n--){tick(2048,4095);tick();}};const auto up=[&](unsigned n){while(n--){tick(2048,0);tick();}};
    const auto value=[&](const char* name){refresh(true);for(unsigned i=1;i<MenuDisplay::kFooter;++i)if(!strcmp(scene.lines[i],name))return std::string(scene.values[i]);return std::string("?");};
    const auto tweaked=DynamicTuning::sound();
    // Share comma toggles where it stands, and counts as a change too.
    down(3);assert(navigation.row==9&&value("Share comma")=="Off");
    tick(4095);tick();assert(DynamicTuning::sound().shareComma==1&&value("Share comma")=="On"&&DynamicTuning::soundChanges()==5);
    tick(4095);tick();assert(!DynamicTuning::sound().shareComma);
    down(1);assert(navigation.row==10&&value("Undo changes")=="4");
    tick(4095);tick();assert(DynamicTuning::sound()==DynamicTuning::SoundSettings{}&&value("Undo changes")=="None");
    DynamicTuning::setSound(tweaked);
    // Copied to the player's own: the sound's still apply, and the copy is remembered.
    down(1);assert(navigation.row==11&&value("Copy")=="To mine");
    tick(4095);tick();assert(!DynamicTuning::own()&&UserSettings::get().jiMine==tweaked&&!UserSettings::get().jiOwn);
    refresh(true);assert(!strcmp(scene.lines[MenuDisplay::kFooter],"Copied to mine"));
    // Mine applies to every sound and is edited on its own.
    up(10);assert(navigation.row==1);tick(4095);tick();
    assert(DynamicTuning::own()&&UserSettings::get().jiOwn==1&&value("Settings")=="Mine"&&value("Movement")=="Settle"&&value("Undo changes")=="None");
    DynamicTuning::recall({});assert(DynamicTuning::settings()==tweaked&&value("Movement")=="Settle");
    down(1);tick(4095);tick();tick(2048,0);tick();tick(0);tick();
    assert(DynamicTuning::settings().movement==2&&UserSettings::get().jiMine.movement==2&&DynamicTuning::sound().movement==0);
    down(9);assert(value("Copy")=="To sound");
    const auto engine=SynthOutput::selectedInstrument();SynthOutput::testInstrument=MusicalSpi::Instrument::Sampler;
    tick(4095);tick();refresh(true);assert(!strcmp(scene.lines[MenuDisplay::kFooter],"Save in Sync to keep")&&DynamicTuning::sound()==UserSettings::get().jiMine);
    DynamicTuning::recall({});SynthOutput::testInstrument=MusicalSpi::Instrument::Wavetable;tick(4095);tick();
    refresh(true);assert(!strcmp(scene.lines[MenuDisplay::kFooter],"Save sound to keep")&&DynamicTuning::sound()==UserSettings::get().jiMine&&DynamicTuning::soundChanges()==4);
    SynthOutput::testInstrument=engine;
    // Ratios belong to the tuning: the limits, then its own tables.
    static const uint8_t tables[]={5,10,'B','a','r','b','e','r','s','h','o','p',2,2,5,0,4,0,7,0,4,0,12,'J','u','s','t',' ','m','a','j','o','r',' ','2',2,1,3,0,2,0};
    DynamicTuning::tuning(tables,sizeof(tables));
    up(11);assert(navigation.row==0&&value("Ratios")=="5-limit");
    tick(4095);tick();tick(2048,0);tick();assert(DynamicTuning::ratios()==7&&value("Ratios")=="7-limit");
    up(2);assert(value("Ratios")=="13-limit");up(1);assert(value("Ratios")=="Barbershop");
    up(3);assert(value("Ratios")=="Just major 2"&&DynamicTuning::ratios()==JiRatios::kTable+1);
    tick(0);tick();DynamicTuning::tuning(nullptr,0);assert(value("Ratios")=="5-limit");
    // Back to the Tuning list; switching off hides the settings row.
    tick(0);tick();assert(navigation.page==Page::ContentFolders);
    navigation.row=0;navigation.requireCenter();tick();tick(4095);tick();assert(!DynamicTuning::enabled());
    refresh(true);assert(strcmp(scene.lines[2],"Dynamic JI settings"));
    DynamicTuning::recall({});UserSettings::set(&UserSettings::Values::jiOwn,0);UserSettings::rememberJi({});DynamicTuning::useOwn(false,{});DynamicTuning::configure(false);
    // Performance: while notes are held, the ratios in each note's colour, the
    // drift, and a line per note; the sound's rows return 3 s after.
    DynamicTuning::configure(true);
    const int32_t c4=int32_t(8.0*(1<<24));
    DynamicTuning::press(1,0,c4,uint32_t(fake_millis));DynamicTuning::press(2,0,c4+int32_t((4.0/12)*(1<<24)),uint32_t(fake_millis));DynamicTuning::press(3,0,c4+int32_t((7.0/12)*(1<<24)),uint32_t(fake_millis));
    for(unsigned i=0;i<10;++i){fake_millis+=40;DynamicTuning::service(uint32_t(fake_millis));}
    navigation=MenuNavigation::State{};navigation.page=Page::Performance;refresh(true);
    assert(scene.art&&editorArt.traces==3&&editorArt.lines==1);
    assert(!strcmp(editorArt.label[0].text,"4:")&&!strcmp(editorArt.label[1].text,"5:")&&!strcmp(editorArt.label[2].text,"6"));
    assert(editorArt.label[0].color!=editorArt.label[1].color&&editorArt.label[1].color!=editorArt.label[2].color);
    assert(editorArt.trace[0].color==editorArt.label[0].color&&!scene.lines[2][0]);
    assert(ringShape.notes==3&&ringShape.pure[0]==6&&ringShape.pure[1]==4); // As tuned, every interval is in tune.
    // The notes' names sit above their ratios in the same colours, under their chord;
    // the title, the reminder and the status icons give way.
    {const auto find=[&](const char* text)->const MenuDisplay::Art::Label*{for(unsigned i=0;i<editorArt.labels;++i)if(!strcmp(editorArt.label[i].text,text))return &editorArt.label[i];return nullptr;};
     const auto* chord=find("C");const auto* low=find("C4");const auto* mid=find("E4");const auto* high=find("G4");
     assert(scene.noStatus&&!scene.lines[0][0]&&!scene.lines[1][0]&&chord&&low&&mid&&high);
     assert(chord->flags==MenuDisplay::Art::Big&&chord->x==2&&chord->y==0&&chord->color==0xffff);
     assert(!low->flags&&low->y==16&&mid->y==16&&high->y==16&&low->x==2&&mid->x==20&&high->x==38);
     assert(low->color==editorArt.label[0].color&&mid->color==editorArt.label[1].color&&high->color==editorArt.label[2].color);
     // Off: the ratios stay under the title as before.
     UserSettings::set(&UserSettings::Values::noteDisplay,NoteDisplay::Off);refresh(true);
     assert(scene.art&&!scene.noStatus&&!strcmp(scene.lines[0],"HexBoard")&&scene.lines[1][0]&&!find("C4")&&find("4:"));
     UserSettings::set(&UserSettings::Values::noteDisplay,NoteDisplay::Label);refresh(true);assert(scene.noStatus&&find("C4"));}
    DynamicTuning::release(1,uint32_t(fake_millis));DynamicTuning::release(2,uint32_t(fake_millis));DynamicTuning::release(3,uint32_t(fake_millis));
    for(unsigned i=0;i<80;++i){fake_millis+=40;DynamicTuning::service(uint32_t(fake_millis));}
    refresh(true);assert(!scene.art&&scene.lines[2][0]);
    DynamicTuning::configure(false);
  }
  // The played notes on Performance: each name in its key light's colour, lowest
  // first, under the chord they make; they stay three seconds after the keys.
  {
    using MenuDisplay::Art;namespace Notes=NoteDisplay;
    const auto find=[&](const char* text)->const Art::Label*{for(unsigned i=0;i<editorArt.labels;++i)if(!strcmp(editorArt.label[i].text,text))return &editorArt.label[i];return nullptr;};
    const auto key=[](unsigned at,double midi,unsigned degree,int octave,uint16_t color){auto& k=MidiOutput::testMap[at];k={};k.count=1;k.tones[0].pitch=midi;k.tones[0].degree=uint16_t(degree);k.tones[0].octave=int8_t(octave);LedDiagnostics::testKeyColors[at]=color;};
    const auto hold=[](std::initializer_list<unsigned> keys){MidiOutput::testHeldCount=0;for(unsigned k:keys)MidiOutput::testHeld[MidiOutput::testHeldCount++]=uint16_t(k);};
    navigation=MenuNavigation::State{};navigation.page=Page::Performance;hold({});refresh(true);
    assert(!scene.art&&!scene.noStatus&&!strcmp(scene.lines[0],"HexBoard")&&scene.lines[1][0]);
    key(10,64,4,4,0x07e0);key(11,60,0,4,0xf800);key(12,67,7,4,0);key(13,71,11,4,0x001f);key(14,60,0,4,0xffe0);
    // One note: its name, double size, where the notes go; the chord line waits.
    hold({11});refresh(true);
    assert(scene.art&&scene.noStatus&&editorArt.labels==1&&!editorArt.traces&&!editorArt.lines);
    assert(!scene.lines[0][0]&&!scene.lines[1][0]&&!scene.lines[2][0]&&!scene.lines[5][0]&&!strcmp(scene.lines[6],"Recording")&&scene.sketch==MenuDisplay::kSketchTape);
    assert(!strcmp(editorArt.label[0].text,"C4")&&editorArt.label[0].flags==Art::Big&&editorArt.label[0].x==2&&editorArt.label[0].y==22&&editorArt.label[0].color==Notes::legible(0xf800));
    // A chord: its name where the title was, the notes lowest first whatever the key order;
    // two keys on one pitch are one note; a dark key reads in grey.
    hold({10,11,12,14});fake_millis+=50;refresh(true);
    assert(editorArt.labels==4&&!strcmp(editorArt.label[0].text,"C")&&editorArt.label[0].flags==Art::Big&&editorArt.label[0].x==2&&editorArt.label[0].y==0&&editorArt.label[0].color==0xffff);
    assert(!strcmp(editorArt.label[1].text,"C4")&&!strcmp(editorArt.label[2].text,"E4")&&!strcmp(editorArt.label[3].text,"G4"));
    assert(editorArt.label[1].x==2&&editorArt.label[2].x==34&&editorArt.label[3].x==66&&editorArt.label[3].y==22&&editorArt.label[3].flags==Art::Big);
    assert(editorArt.label[1].color==Notes::legible(0xf800)&&editorArt.label[2].color==Notes::legible(0x07e0)&&editorArt.label[3].color==Notes::kPlain);
    hold({10,11,12,13});fake_millis+=50;refresh(true);assert(find("Cmaj7")&&find("B4")&&find("B4")->color==Notes::legible(0x001f)&&editorArt.labels==5);
    // A linked board's keys play this board's map.
    hold({10,12,13,MidiOutput::kLinkedKey+11});fake_millis+=50;refresh(true);assert(find("Cmaj7")&&find("C4")&&editorArt.labels==5);
    // The ring holds the tuning's steps, read a few a format, and the notes in
    // order round it from C, in their lights' colours; an octave is one place.
    {const auto& ring=ringShape;for(unsigned i=0;i<6;++i)ringSteps();assert(scene.ring&&ringDue&&ring.steps==12&&ring.key==0&&ring.step[7].place==896&&ring.step[7].color==0x1007);
     assert(ring.notes==4&&ring.note[0].place==0&&ring.note[1].place==512&&ring.note[2].place==896&&ring.note[3].place==1408&&ring.note[1].color==Notes::legible(0x07e0)&&!ring.note[4].place&&!ring.note[4].color);
     // Two notes in tune are marked, first to later: C and G, E and B in twelve equal steps.
     assert(ring.pure[0]==1u<<2&&ring.pure[1]==1u<<3&&!ring.pure[2]&&!ring.pure[3]);
     // The key and scale, drawn when either's name changes; a tuning without scales shows neither.
     {const auto shows=[&](const char* k,const char* n){RingLabel::Label l;const unsigned split=RingLabel::draw(k,n,l);return ring.split==split&&!memcmp(&l,&ring.label,sizeof(l));};
      assert(shows("",""));WebControl::testActiveNames[3]="Dorian";refresh(true);assert(shows("C","Dorian"));
      WebControl::testKey="Eb";refresh(true);assert(shows("Eb","Dorian"));WebControl::testActiveNames[3]="None";refresh(true);assert(shows("Eb","All Notes"));
      WebControl::testKey="C";WebControl::testActiveNames[3]="";refresh(true);assert(shows("",""));}
     key(16,72,0,5,0xf800);hold({10,11,12,13,16});fake_millis+=50;refresh(true);assert(find("C5")&&ring.notes==4);
     // The names off, the ring still shows them, and the setup keeps its place.
     UserSettings::set(&UserSettings::Values::noteDisplay,Notes::Off);refresh(true);assert(!scene.art&&ring.notes==4&&!strcmp(scene.lines[0],"HexBoard")&&scene.lines[2][0]);
     UserSettings::set(&UserSettings::Values::noteDisplay,Notes::Label);
     // A tuning with more steps than the ring has dots shows evenly spaced ones, and no key.
     WebControl::testDivisions=171;for(unsigned i=0;i<36;++i)ringSteps();
     assert(ring.steps==MenuDisplay::Ring::kSteps&&ring.key==0xff&&ring.step[36].place==85*1536/171);
     // One that repeats within the ring marks the scale's first step each time.
     WebControl::testDivisions=9;WebControl::testRepeats=2;for(unsigned i=0;i<9;++i)ringSteps();assert(ring.steps==18&&ring.key==0&&ring.cycle==9);WebControl::testRepeats=1;
     WebControl::testDivisions=12;for(unsigned i=0;i<6;++i)ringSteps();assert(ring.steps==12&&ring.key==0&&ring.cycle==12);
     hold({10,11,12,13});refresh(true);fake_millis+=Notes::kReleaseMs+50;refresh(true);}
    // Fingers leave unevenly: the chord stays whole for a moment, then follows.
    hold({10,11});fake_millis+=50;refresh(true);assert(find("Cmaj7")&&editorArt.labels==5);
    fake_millis+=Notes::kReleaseMs;refresh(true);assert(!find("Cmaj7")&&editorArt.labels==2&&find("C4")&&find("E4"));
    // Every key up: the notes stay three seconds, then the page comes back.
    hold({});fake_millis+=50;refresh(true);assert(scene.art&&scene.noStatus&&editorArt.labels==2);
    fake_millis+=Notes::kLingerMs-100;refresh(true);assert(scene.art&&find("E4"));
    fake_millis+=100;refresh(true);assert(!scene.art&&!scene.noStatus&&!strcmp(scene.lines[0],"HexBoard")&&scene.lines[1][0]);
    // Number and MIDI; Off shows nothing.
    hold({10,11,12});UserSettings::set(&UserSettings::Values::noteDisplay,Notes::Number);refresh(true);assert(find("0.4")&&find("4.4")&&find("7.4")&&find("C")&&find("0.4")->flags==Art::Big);
    UserSettings::set(&UserSettings::Values::noteDisplay,Notes::Midi);fake_millis+=50;refresh(true);assert(find("60")&&find("64")&&find("67")&&find("C"));
    UserSettings::set(&UserSettings::Values::noteDisplay,Notes::Off);fake_millis+=50;refresh(true);assert(!scene.art&&!scene.noStatus&&!strcmp(scene.lines[0],"HexBoard"));
    UserSettings::set(&UserSettings::Values::noteDisplay,Notes::Label);
    // The tuning's own names, also for a chord's root.
    WebControl::testLabels[0]="Do";WebControl::testLabels[4]="Mi";WebControl::testLabels[7]="Sol";hold({10,11});fake_millis+=50;refresh(true);hold({10,11,12});fake_millis+=50;refresh(true);
    assert(find("Do")&&find("Do")->y==0&&find("Do4")&&find("Mi4")&&find("Sol4")&&find("Sol4")->x==2&&find("Sol4")->y==42&&find("Mi4")->x==58);
    WebControl::testLabels[0]=WebControl::testLabels[4]=WebControl::testLabels[7]=nullptr;
    // A key that plays a fixed MIDI note reads as that note.
    key(15,70,HexBoardContent::kNoDegree,0,0xffff);hold({15});fake_millis+=50;refresh(true);hold({11,15});fake_millis+=50;refresh(true);assert(find("Bb4")&&find("C4"));
    // Other tunings have no chord names: the notes take every line, from the top.
    // An unnamed degree reads as its step and octave.
    WebControl::testTwelve=false;key(20,60,0,4,0xf800);key(21,62.2,7,4,0x07e0);key(22,64.5,14,4,0x001f);hold({20});fake_millis+=50;refresh(true);hold({20,21,22});fake_millis+=50;refresh(true);
    assert(editorArt.labels==3&&!strcmp(editorArt.label[0].text,"0.4")&&!strcmp(editorArt.label[1].text,"7.4")&&!strcmp(editorArt.label[2].text,"14.4"));
    assert(editorArt.label[0].y==2&&editorArt.label[0].flags==Art::Big&&editorArt.label[1].x==58&&editorArt.label[2].y==22&&editorArt.label[2].x==2);
    // More notes than fit double size read small, one after another, and never into the ring.
    for(unsigned i=0;i<16;++i)key(30+i,48+i*1.5,i*3,3+int(i)/7,0xffff);
    hold({30});fake_millis+=50;refresh(true);hold({30,31,32,33,34,35,36,37,38,39,40,41,42,43,44,45});fake_millis+=50;refresh(true);
    assert(editorArt.labels==16&&!editorArt.label[0].flags&&editorArt.label[0].x==2&&editorArt.label[0].y==2);
    for(unsigned i=0;i<editorArt.labels;++i)assert(editorArt.label[i].y+8<=58&&editorArt.label[i].x+strlen(editorArt.label[i].text)*6-1<=128);
    WebControl::testTwelve=true;
    // A chord too long for double size is bold, across two labels.
    key(50,58,10,3,0xffff);key(51,66,6,4,0xffff);key(52,74,2,5,0xffff);key(53,77,5,5,0xffff);hold({50});fake_millis+=50;refresh(true);hold({50,51,52,53});fake_millis+=50;refresh(true);
    assert(!strcmp(editorArt.label[0].text,"F#augMaj7/")&&editorArt.label[0].flags==Art::Bold&&editorArt.label[0].y==4&&!strcmp(editorArt.label[1].text,"Bb")&&editorArt.label[1].x==72&&editorArt.label[1].flags==Art::Bold);
    // The quick menu covers the page: no names behind its hexagon once it is seated.
    navigation.page=Page::Quick;refresh(true);assert(!scene.art&&!scene.noStatus);
    hold({});fake_millis+=Notes::kLingerMs+100;navigation.page=Page::Performance;refresh(true);assert(!scene.art&&!strcmp(scene.lines[0],"HexBoard"));
    for(auto& k:MidiOutput::testMap)k={};for(auto& c:LedDiagnostics::testKeyColors)c=0;
  }
  DeviceCalibration::allowWizard=true;navigation=MenuNavigation::State{};navigation.page=Page::Settings;navigation.row=CalibrateKeys;
  tick();tick(4095);assert(navigation.page==Page::CalibrateKeys&&navigation.row==0&&!DeviceCalibration::active());
  refresh(true);assert(!strcmp(scene.lines[1],"Key range")&&!strcmp(scene.lines[4],"Restore")&&!strcmp(scene.values[4],"None"));
  // Nothing to restore, and nothing to compare or fix on a board that was never calibrated.
  navigation.row=3;tick();tick(4095);assert(navigation.page==Page::CalibrateKeys&&!DeviceCalibration::active()&&!strcmp(busyNotice,"No copy to restore"));
  Calibration::testSummary.valid_keys=0;navigation.row=1;tick();tick(4095);assert(!DeviceCalibration::active()&&!strcmp(busyNotice,"Calibrate all first"));
  Calibration::testSummary.valid_keys=133;Calibration::testCopy=Calibration::Protected::Original;
  navigation.row=3;refresh(true);assert(!strcmp(scene.values[4],"Original"));Calibration::testCopy=Calibration::Protected::Factory;refresh(true);assert(!strcmp(scene.values[4],"Factory"));
  for(unsigned row=0;row<4;++row){
    const DeviceCalibration::Mode modes[]={DeviceCalibration::Mode::Range,DeviceCalibration::Mode::Few,DeviceCalibration::Mode::All,DeviceCalibration::Mode::Restore};
    navigation.row=row;tick();tick(4095);assert(navigation.page==Page::Calibration&&DeviceCalibration::wizardMode==modes[row]);
    tick();tick(0);assert(!DeviceCalibration::active()&&navigation.page==Page::CalibrateKeys&&navigation.row==row);
  }
  DeviceCalibration::wizardInputs=0;navigation.row=2;tick();tick(4095);assert(navigation.page==Page::Calibration&&DeviceCalibration::active());
  assert(DeviceCalibration::wizardInputs==0);tick(4095); // A held entry flick must never start the baseline.
  assert(DeviceCalibration::wizardInputs==0);tick();tick(4095);assert(DeviceCalibration::wizardInputs==1);
  tick();tick(0);assert(!DeviceCalibration::active()&&navigation.page==Page::CalibrateKeys&&navigation.row==2);
  tick();tick(0);assert(navigation.page==Page::Settings);tick();
  assert(DeviceMenu::calibrate());tick();tick(2048,2048,true);fake_millis+=500;tick(2048,2048,true);
  assert(!DeviceCalibration::active()&&navigation.page==Page::Performance);tick();
  // Joystick wizard owns raw movement, ignoring axis reversals and list actions.
  navigation=MenuNavigation::State{};navigation.page=Page::Stick;navigation.row=StickRow::CalibrateJoystick;
  tick();tick(4095);assert(navigation.page==Page::JoystickCalibration);
  assert(!DeviceMenu::browseContent(1,0)&&!DeviceMenu::calibrate());
  for(unsigned i=0;i<85;++i)tick();
  assert(stickWizard.stage==JoystickCalibration::Stage::Range);
  refresh(true);assert(scene.stick&&scene.stickStep==MenuDisplay::kStickRimStep&&!scene.stickTargets&&!strcmp(scene.lines[10],"Edges 0 of 16"));
  // Circle the rim: rotating cannot navigate or reverse, and every sector lights.
  for(unsigned k=0;k<32;++k){const float a=float(k)*6.2831853f/32;const int x=2048+int(1800*std::sin(a)),y=2048-int(1800*std::cos(a));tick(x,y);tick(x,y);}
  assert(stickWizard.ready&&stickWizard.settling&&navigation.page==Page::JoystickCalibration);
  refresh(true);assert(scene.stickTargets==JoystickCalibration::kAllSectors&&!strcmp(scene.lines[2],"Now let go")&&(scene.centerMask&(1u<<2)));
  // Letting go captures the second rest and starts the test automatically.
  for(unsigned i=0;i<55;++i)tick();
  assert(stickWizard.stage==JoystickCalibration::Stage::Test);
  for(unsigned i=0;i<65;++i)tick();
  refresh(true);assert(stickWizard.ready&&scene.stickStep==MenuDisplay::kStickTestStep&&(scene.stickFlags&MenuDisplay::kStickReady)&&!strcmp(scene.values[MenuDisplay::kFooter],"Click:Save"));
  synthPending=true;tick(2048,2048,true);tick();assert(stickSaves==0&&stickWizard.stage==JoystickCalibration::Stage::Test);
  assert(!strcmp(stickNotice,"Save busy. Retry."));synthPending=false;
  for(unsigned i=0;i<65;++i)tick();synthRunning=true;held=true; // Keys held: the save still runs.
  tick(2048,2048,true);tick();assert(stickSaving&&stickStops==1&&stickSaves==0&&outputMuted);
  DeviceMenu::cancelCalibration();assert(stickWizard.stage==JoystickCalibration::Stage::Saving);
  for(unsigned i=0;i<16;++i)tick();
  assert(stickSaves==1&&stickStarts==1&&stickWizard.stage==JoystickCalibration::Stage::Saved&&!outputMuted);held=false;
  refresh(true);assert((scene.stickFlags&MenuDisplay::kStickSaved)&&!strcmp(scene.lines[2],"Calibrated!"));
  tick(2048,2048,true);tick();assert(navigation.page==Page::Stick&&navigation.row==StickRow::CalibrateJoystick);
  assert(DeviceMenu::calibrateJoystick());tick();tick(2048,2048,true);
  fake_millis+=710;tick(2048,2048,true);assert(navigation.page==Page::Stick&&stickSaves==1);
  tick();synthRunning=false;
  // Boot check: a stick resting off center asks to be let go or recalibrated,
  // and owns the stick meanwhile, so it cannot bend.
  {using Check=JoystickCalibration::BootCheck::State;
   bootCheck={};navigation=MenuNavigation::State{};
   for(unsigned i=0;i<110;++i)tick(2348,2048);assert(navigation.page==Page::StickCheck&&!DeviceMenu::playMode());
   refresh(true);assert(scene.stick&&scene.stickStep==MenuDisplay::kStickCheckStep&&!scene.stickCentered&&!strcmp(scene.lines[10],"or click to calibrate"));
   for(unsigned i=0;i<35;++i)tick();assert(navigation.page==Page::Performance&&bootCheck.state==Check::Done);
   // Later off-center use never prompts.
   for(unsigned i=0;i<200;++i)tick(2348,2048);assert(navigation.page==Page::Performance);
   // A click recalibrates; leaving the wizard returns to Performance.
   bootCheck={};navigation=MenuNavigation::State{};
   for(unsigned i=0;i<110;++i)tick(2348,2048);assert(navigation.page==Page::StickCheck);
   tick(2348,2048,true);tick(2348,2048);assert(navigation.page==Page::JoystickCalibration&&stickWizard.stage==JoystickCalibration::Stage::Center);
   tick();tick(2048,2048,true);fake_millis+=710;tick(2048,2048,true);assert(navigation.page==Page::Performance&&stickWizard.stage==JoystickCalibration::Stage::Off);
   tick();
   // A dark panel keeps the unanswered prompt; a press there only wakes it.
   bootCheck={};navigation=MenuNavigation::State{};
   for(unsigned i=0;i<110;++i)tick(2348,2048);assert(navigation.page==Page::StickCheck);
   fake_millis+=30000;for(unsigned i=0;i<40;++i){display.blanked=true;tick(2348,2048);}
   assert(navigation.page==Page::StickCheck&&bootCheck.state==Check::Prompt&&!DeviceMenu::playMode());
   const auto dark=activities;display.blanked=true;tick(2348,2048,true);display.blanked=false;tick(2348,2048);
   assert(activities>dark&&navigation.page==Page::StickCheck&&bootCheck.state==Check::Prompt);
   tick(2348,2048,true);tick(2348,2048);assert(navigation.page==Page::JoystickCalibration);
   tick();tick(2048,2048,true);fake_millis+=710;tick(2048,2048,true);assert(navigation.page==Page::Performance);
   tick();
   // Opening the menu first ends the watch.
   bootCheck={};navigation=MenuNavigation::State{};navigation.page=Page::Settings;tick(2348,2048);assert(bootCheck.state==Check::Done);}
  // Initial/status-only telemetry never wakes the OLED. Volume activity does,
  // including a new rocker press at an unchanged maximum; navigation continues.
  const auto volumeActivity=activities;
  BatteryStatus::cache.accept(BatteryStatus::withVolume(BatteryStatus::encode(80,true,false),6,0),fake_millis);
  tick();refresh(true);assert(scene.volumeStep==6&&!scene.volumeOverlay&&activities==volumeActivity);
  BatteryStatus::cache.accept(BatteryStatus::withVolume(BatteryStatus::encode(79,true,false),7,1),fake_millis);
  tick();refresh(true);assert(scene.volumeOverlay&&scene.volumeStep==7&&activities==volumeActivity+1);
  const auto volumePage=navigation.page;fake_millis+=1490;tick();refresh(true);assert(!scene.volumeOverlay&&navigation.page==volumePage);
  BatteryStatus::cache.accept(BatteryStatus::withVolume(79,16,2),fake_millis);tick();
  const auto atLimit=activities;BatteryStatus::cache.accept(BatteryStatus::withVolume(78,16,3),fake_millis);tick();
  refresh(true);assert(scene.volumeOverlay&&scene.volumeStep==16&&activities==atLimit+1);
  BatteryStatus::cache.accept(BatteryStatus::withVolume(78,16,3),fake_millis);tick();assert(activities==atLimit+1);
  BatteryStatus::cache.accept(BatteryStatus::withVolume(78,16,4,true),fake_millis);tick();refresh(true);assert(scene.volumeMuted&&scene.volumeStep==16&&scene.volumeOverlay);
  BatteryStatus::cache.accept(BatteryStatus::withVolume(78,16,5,false),fake_millis);tick();refresh(true);assert(!scene.volumeMuted&&scene.volumeStep==16&&!scene.headphones);
  BatteryStatus::cache.accept(BatteryStatus::withVolume(78,16,5,false,true),fake_millis);tick();refresh(true);assert(scene.headphones&&scene.volumeStep==16);
  fake_millis+=5000;tick();refresh(true);assert(!scene.volumeOverlay&&scene.volumeStep==-1);
  // An error pops up over any page for five seconds, waking the panel and leaving the page and stick alone.
  {const auto page=navigation.page;const auto woke=activities;tick();refresh(true);assert(!scene.alert);
   Alerts::post(21);tick();refresh(true);assert(scene.alert==21&&activities>woke&&navigation.page==page);
   fake_millis=alertAt+kAlertMs-1000;tick();refresh(true);assert(scene.alert==21);
   fake_millis=alertAt+kAlertMs;tick();refresh(true);assert(!scene.alert&&navigation.page==page);
   Alerts::post(12);tick();refresh(true);assert(scene.alert==12);fake_millis+=kAlertMs;tick();refresh(true);assert(!scene.alert);}
  const auto polls=joystickPolls;
  DeviceMenu::audioUpdate(DeviceMenu::AudioStage::Transfer,512,1024);DeviceMenu::loop();
  assert(joystickPolls==polls&&shown.progress==49&&!strcmp(shown.lines[2],"Writing audio flash"));
  fake_millis+=31000;DeviceMenu::loop();assert(joystickPolls==polls); // No idle blanking during updates.
  DeviceMenu::audioUpdate(DeviceMenu::AudioStage::Verify,1024,1024);DeviceMenu::loop();assert(shown.progress==99);
  DeviceMenu::audioUpdate(DeviceMenu::AudioStage::Failed,0,0,"CRC mismatch");DeviceMenu::loop();assert(shown.progress==-1&&!strcmp(shown.lines[4],"CRC mismatch"));
  DeviceMenu::audioUpdate(DeviceMenu::AudioStage::Complete,1024,1024);DeviceMenu::loop();assert(shown.progress==100&&joystickPolls==polls);
  fake_millis+=3000;DeviceMenu::loop();assert(joystickPolls>polls);
  // Sync's long transfers take the panel with a label and bar, and end on
  // request or when Sync stops reporting.
  {const auto before=joystickPolls;
   DeviceMenu::syncProgress("Copying sounds",3,12);DeviceMenu::loop();
   assert(shown.progress==25&&!strcmp(shown.lines[0],"HexBoard Sync")&&!strcmp(shown.lines[2],"Copying sounds")&&joystickPolls==before);
   DeviceMenu::syncProgress("Copying sounds",12,12);DeviceMenu::loop();assert(shown.progress==100);
   DeviceMenu::syncProgress("",0,0);DeviceMenu::loop();assert(joystickPolls>before);
   const auto polls2=joystickPolls;DeviceMenu::syncProgress("Installing",1,2);DeviceMenu::loop();assert(joystickPolls==polls2);
   fake_millis+=4500;DeviceMenu::loop();DeviceMenu::loop();assert(joystickPolls>polls2);}


  // Pedal type, polarity and learning live on the device, with explicit save.
  choose(Page::Settings,SettingsRow::Pedal);assert(navigation.page==Page::Pedal&&!PerformanceControls::playing);
  choose(Page::Pedal,0);assert(PerformanceControls::state().config.pedal==PerformanceControls::Sustain);
  choose(Page::Pedal,0);assert(PerformanceControls::state().config.pedal==PerformanceControls::Expression);
  {// The player's pedal is put to glide from the Glide page; Pedal setup says so and keeps its type.
   const auto row=uint16_t(std::size(kGlideRows)-1);choose(Page::Glide,row);refresh(true);
   assert(!strcmp(scene.lines[row+1],"Use pedal")&&UserSettings::get().glidePedal&&PerformanceControls::state().forGlide&&!strcmp(scene.lines[10],"Mine, for any sound")&&*scene.lines[9]);
   navigation.page=Page::Pedal;navigation.row=0;refresh(true);assert(!strcmp(scene.values[1],"Expression")&&!strcmp(scene.lines[MenuDisplay::kFooter-3],"In use by Glide"));
   choose(Page::Glide,row);assert(!UserSettings::get().glidePedal&&!PerformanceControls::state().forGlide);}
  choose(Page::Pedal,1);assert(PerformanceControls::state().config.invert);
  PerformanceControls::pedal.valid=true;PerformanceControls::pedal.tip=300;choose(Page::Pedal,2);assert(PerformanceControls::state().config.minimum==300);
  PerformanceControls::pedal.tip=3500;choose(Page::Pedal,3);assert(PerformanceControls::state().config.maximum==3500);
  synthPending=true;choose(Page::Pedal,5);assert(!pedalSaving&&!PerformanceControls::saves&&!strcmp(pedalNotice,"Save busy. Retry."));synthPending=false;
  held=true;synthRunning=true;choose(Page::Pedal,5);assert(pedalSaving&&outputMuted&&!synthRunning);fake_millis+=160;tick();assert(!pedalSaving&&!outputMuted&&PerformanceControls::saves==1&&synthRunning&&PerformanceControls::state().stored);held=false;
  synthRunning=false;presetSaveMode=false;

  // `menu power` opens the page for bench checks.
  navigation=MenuNavigation::State{};assert(DeviceMenu::openPower()&&navigation.page==Page::Power&&navigation.parent==Page::Settings);
  // Power: charge limit and power saver edit in place and save on their own.
  // The renderer draws the gauge from scene fields; rate rows sit below it.
  {using namespace PowerRow;using MenuDisplay::kFooter;
  const int rate=kFooter-3,eta=kFooter-2,saving=kFooter-1;
  navigation=MenuNavigation::State{};navigation.page=Page::Power;navigation.parent=Page::Settings;refresh(true);
  assert(!strcmp(scene.lines[0],"Power")&&!strcmp(scene.lines[ChargeLimit+1],"Charge limit")&&!strcmp(scene.values[ChargeLimit+1],"100%")&&!strcmp(scene.values[Saver+1],"5%"));
  assert(scene.power==MenuDisplay::kPowerGauge&&scene.saverLevel==5&&!scene.powerFlags&&scene.chargeRate==-32768&&scene.batteryPercent==-1);
  assert(!scene.lines[rate][0]&&!scene.values[rate][0]&&!scene.lines[eta][0]&&!scene.lines[saving][0]&&scene.chargeLimit==100); // Neither charging nor draining: no rate row.
  for(int line=4;line<=7;++line)assert(!scene.lines[line][0]); // Gauge space.
  // The gauge's rate (0.208 %/hr steps) and time to full, the limit, or empty.
  BatteryStatus::cache.accept(BatteryStatus::encode(50,true,true),fake_millis,82);refresh(true);
  assert(scene.batteryPercent==50&&scene.powerFlags==MenuDisplay::kPowerCharging&&scene.chargeRate==170);
  assert(!strcmp(scene.lines[rate],"Charge rate")&&!strcmp(scene.values[rate],"17.0%/hr")&&!strcmp(scene.lines[eta],"Full in")&&!strcmp(scene.values[eta],"2h 56m"));
  {auto limited=PowerControl::current;limited.chargeLimit=0;PowerControl::current=limited;refresh(true);
   assert(!strcmp(scene.lines[eta],"80% in")&&!strcmp(scene.values[eta],"1h 45m"));
   BatteryStatus::cache.accept(BatteryStatus::encode(79,true,true),fake_millis,82);refresh(true);assert(!strcmp(scene.values[eta],"3 min"));
   PowerControl::limitHeld=true;refresh(true);assert(!scene.lines[rate][0]&&!scene.lines[eta][0]&&scene.powerFlags==(MenuDisplay::kPowerCharging|MenuDisplay::kPowerHeld));
   PowerControl::limitHeld=false;PowerControl::current={};}
  BatteryStatus::cache.accept(BatteryStatus::encode(96,true,false),fake_millis,3);refresh(true);
  assert(!scene.lines[rate][0]&&!scene.values[rate][0]&&!scene.lines[eta][0]); // Charger done: no rate, no countdown.
  PowerControl::onCell=true;BatteryStatus::cache.accept(BatteryStatus::encode(40,true,false),fake_millis,-49);refresh(true);
  assert(!strcmp(scene.lines[rate],"Drain rate")&&!strcmp(scene.values[rate],"10.1%/hr")&&!strcmp(scene.lines[eta],"Time left")&&!strcmp(scene.values[eta],"3h 57m"));
  assert(scene.powerFlags==MenuDisplay::kPowerBattery&&scene.chargeRate==-101);
  PowerControl::state={PowerControl::Notice::Saver,9,fake_millis};refresh(true);assert(scene.powerFlags==(MenuDisplay::kPowerBattery|MenuDisplay::kPowerSaving));
  PowerControl::state={};PowerControl::onCell=false;
  // On USB with the charger idle the cell only drifts: no rate until it loses over 1%/hr.
  BatteryStatus::cache.accept(BatteryStatus::encode(40,true,false),fake_millis,2);refresh(true);
  assert(!scene.lines[rate][0]&&!scene.lines[eta][0]);
  BatteryStatus::cache.accept(BatteryStatus::encode(40,true,false),fake_millis,-2);refresh(true);
  assert(!scene.lines[rate][0]&&!scene.lines[eta][0]);
  BatteryStatus::cache.accept(BatteryStatus::encode(40,true,false),fake_millis,-49);refresh(true);
  assert(!strcmp(scene.lines[rate],"Drain rate")&&!strcmp(scene.values[rate],"10.1%/hr")&&!strcmp(scene.lines[eta],"Time left"));
  // On the cell before a rate is measured the row says so.
  PowerControl::onCell=true;BatteryStatus::cache.accept(BatteryStatus::encode(40,true,false),fake_millis,BatteryStatus::kRateUnknown);refresh(true);
  assert(!strcmp(scene.lines[rate],"Drain rate")&&!strcmp(scene.values[rate],"--")&&!scene.lines[eta][0]);PowerControl::onCell=false;
  BatteryStatus::cache.accept(BatteryStatus::encode(BatteryStatus::kUnknown,false,false),fake_millis,82);refresh(true);assert(!scene.lines[rate][0]&&!scene.values[rate][0]); // No reading and no charger: no rate row.
  choose(Page::Power,ChargeLimit,-1);assert(PowerControl::current.chargeLimitPct()==95);
  for(unsigned i=0;i<6;++i)choose(Page::Power,ChargeLimit,-1);
  assert(PowerControl::current.chargeLimitPct()==80);
  choose(Page::Power,Saver,-1);assert(PowerControl::current.saverPct()==0);
  BatteryStatus::cache.accept(BatteryStatus::encode(80,true,false),fake_millis);PowerControl::limitHeld=true;
  refresh(true);assert(!strcmp(scene.values[ChargeLimit+1],"80%")&&!strcmp(scene.values[Saver+1],"Off")&&scene.batteryPercent==80&&scene.saverLevel==0&&(scene.powerFlags&MenuDisplay::kPowerHeld));
  assert(!strcmp(scene.lines[saving],"Settings pending")&&(scene.centerMask&(1u<<saving))&&scene.chargeLimit==80);
  navigation.page=Page::Performance;refresh(true);assert(scene.chargeLimit==80&&!scene.power); // The marker shows on every page.
  PowerControl::limitHeld=false;PowerControl::saved=PowerControl::current;navigation.page=Page::Power;refresh(true);assert(!scene.lines[saving][0]);
  for(unsigned i=0;i<3;++i)choose(Page::Power,Saver);assert(PowerControl::current.saverPct()==15);
  PowerControl::current=PowerControl::saved={};}

  // The low-battery warning, then power saver, show cards over Performance
  // until a click, their timeout, or USB. Bending is playing: it leaves them.
  using PowerControl::Notice;
  navigation=MenuNavigation::State{};tick();
  BatteryStatus::cache.accept(BatteryStatus::encode(15,true,false),fake_millis);
  {const auto wakes=activities;PowerControl::state={Notice::Warning,1,fake_millis};tick();
   assert(powerCard==Notice::Warning&&activities>wakes);}
  refresh(true);assert(!strcmp(scene.lines[0],"Low battery")&&!strcmp(scene.lines[6],"Lights off at 5%")&&!strcmp(scene.lines[9],"Keep playing")&&!strcmp(scene.lines[MenuDisplay::kFooter],"Plug in to charge"));
  assert(scene.power==MenuDisplay::kPowerWarning&&scene.powerSince==powerCardAt&&scene.section==MenuDisplay::Section::Tuning&&scene.batteryPercent==15);
  {auto off=PowerControl::current;off.saver=0;PowerControl::current=off;refresh(true);assert(!strcmp(scene.lines[6],"Charge soon"));PowerControl::current={};}
  fake_millis+=kPowerCardMs;tick();assert(powerCard==Notice::None);
  BatteryStatus::cache.accept(BatteryStatus::encode(5,true,false),fake_millis);
  PowerControl::state={Notice::Saver,2,fake_millis};tick();assert(powerCard==Notice::Saver);
  refresh(true);assert(!strcmp(scene.lines[0],"Power saving")&&!strcmp(scene.lines[6],"Lights off to")&&!strcmp(scene.lines[7],"save power")&&(scene.centerMask&(1u<<6))&&scene.batteryPercent==5);
  assert(scene.power==MenuDisplay::kPowerSaver&&scene.powerSince==powerCardAt&&scene.section==MenuDisplay::Section::Presets);
  tick(2048,0);tick();assert(powerCard==Notice::Saver);
  tick(2048,2048,true);assert(powerCard==Notice::None);tick();tick();
  PowerControl::state.serial=3;tick();assert(powerCard==Notice::Saver);
  PowerControl::state.kind=Notice::None;tick();assert(powerCard==Notice::None);

  // Losing charge on USB: the card keeps the panel lit until a click, which
  // does nothing else. Later pages keep the battery icon's mark.
  {navigation=MenuNavigation::State{};navigation.page=Page::Power;navigation.parent=Page::Settings;tick();
   BatteryStatus::cache.accept(BatteryStatus::encode(62,true,true),fake_millis,-49);
   const auto row=navigation.row;PowerControl::state={Notice::Drain,4,fake_millis};tick();assert(powerCard==Notice::Drain);
   refresh(true);assert(!strcmp(scene.lines[0],"Battery fault")&&!strcmp(scene.lines[5],"Losing charge")&&!strcmp(scene.lines[6],"Charging stopped")&&!strcmp(scene.lines[MenuDisplay::kFooter],"Click to dismiss"));
   assert(scene.power==MenuDisplay::kPowerDrain&&scene.section==MenuDisplay::Section::Presets&&scene.batteryPercent==62);
   const auto wakes=activities;fake_millis+=60000;tick();assert(powerCard==Notice::Drain&&activities>wakes);
   tick(2048,0);tick();assert(powerCard==Notice::Drain&&navigation.row==row);
   tick(2048,2048,true);assert(powerCard==Notice::None);tick();tick();
   assert(navigation.page==Page::Power&&navigation.row==row&&!navigation.editing);
   refresh(true);assert(scene.power==MenuDisplay::kPowerGauge&&(scene.powerFlags&MenuDisplay::kPowerDraining));
   navigation.page=Page::Performance;refresh(true);assert(scene.powerFlags==MenuDisplay::kPowerDraining);
   PowerControl::state.serial=5;tick();assert(powerCard==Notice::Drain); // The reminder.
   PowerControl::state={};tick();assert(powerCard==Notice::None);refresh(true);assert(!scene.powerFlags);}

  // An empty holder: every page crosses out the icon, and no rate shows.
  // Running from the battery overrules the gauge.
  {navigation=MenuNavigation::State{};navigation.page=Page::Power;navigation.parent=Page::Settings;
   BatteryStatus::cache.accept(BatteryStatus::kUnknown|BatteryStatus::kChargeKnown|BatteryStatus::kAbsent,fake_millis);refresh(true);
   assert(scene.powerFlags==MenuDisplay::kPowerAbsent&&scene.batteryPercent==-1&&!scene.lines[MenuDisplay::kFooter-3][0]);
   navigation.page=Page::Performance;refresh(true);assert(scene.powerFlags==MenuDisplay::kPowerAbsent);
   PowerControl::onCell=true;refresh(true);assert(!scene.powerFlags);PowerControl::onCell=false;}

  // Holding the power button on battery: a progress screen owns the panel, and
  // releasing returns to the same page without a slide.
  {navigation=MenuNavigation::State{};navigation.page=Page::Power;navigation.parent=Page::Settings;tick();
   const auto polls=joystickPolls;PowerControl::state={Notice::PowerHold,4,fake_millis};DeviceMenu::loop();
   assert(shutdownShown&&shutdownHold&&shown.power==MenuDisplay::kPowerHold&&shown.powerSince==fake_millis&&!strcmp(shown.lines[7],"Hold to power off"));
   assert(!strcmp(shown.lines[MenuDisplay::kFooter],"Release to cancel")&&joystickPolls==polls);
   PowerControl::state={};tick();assert(!shutdownShown&&navigation.page==Page::Power);
   refresh(true);assert(!scene.move&&!strcmp(scene.lines[0],"Power"));
   // Locking in hands over to the collapse at once.
   PowerControl::state={Notice::PowerHold,5,fake_millis};DeviceMenu::loop();
   PowerControl::state={Notice::PowerOff,5,fake_millis,true};DeviceMenu::loop();
   assert(shown.power==MenuDisplay::kPowerOff&&(shown.powerFlags&MenuDisplay::kPowerLocked));
   PowerControl::state={Notice::PowerOff,6,fake_millis};DeviceMenu::loop();assert(!(shown.powerFlags&MenuDisplay::kPowerLocked));
   PowerControl::state={};DeviceMenu::loop();assert(navigation.page==Page::Performance);}
  // A depleted battery owns the panel until power goes (the renderer collapses
  // it to black first), and USB returns to Performance.
  {const auto polls=joystickPolls;const uint32_t since=fake_millis;PowerControl::state={Notice::Shutdown,3,since};
   navigation.page=Page::Settings;DeviceMenu::loop();
   assert(shutdownShown&&!strcmp(shown.lines[6],"Battery depleted")&&!strcmp(shown.lines[7],"Shutting down...")&&(shown.shimmerMask&(1u<<7))&&joystickPolls==polls);
   assert(shown.power==MenuDisplay::kPowerShutdown&&shown.powerSince==since&&shown.section==MenuDisplay::Section::Presets);
   PowerControl::state={Notice::PowerOff,4,++fake_millis};DeviceMenu::loop();
   assert(shown.power==MenuDisplay::kPowerOff && !strcmp(shown.lines[7],"Powering off") && !shown.lines[6][0]);
   const auto wakes=activities;fake_millis+=MenuDisplay::kCollapseEndMs;DeviceMenu::loop();assert(activities>wakes&&joystickPolls==polls);
   PowerControl::state={};DeviceMenu::loop();assert(!shutdownShown&&navigation.page==Page::Performance&&joystickPolls>polls);}
  SamplerLibrary::testCatalog.ready=true;SamplerLibrary::testCatalog.loaded=32;strcpy(SamplerLibrary::testCatalog.entries[5].name,"Sparse percussion");SamplerLibrary::testCatalog.entries[5].bytes=512;
  SamplerLibrary::testDirectory.ready=true;strcpy(SamplerLibrary::testDirectory.entries[0].name,"Factory CC0");SamplerLibrary::testDirectory.entries[0].bytes=512;
  choose(Page::PresetEngines,kSamplerMenuRow);assert(navigation.page==Page::SamplerFolders);
  // The saved patch heads the folders; nothing is listed that needs files the board may lack.
  refresh(true);assert(!strcmp(scene.lines[1],"Saved sampler patch")&&!strcmp(scene.lines[2],"Factory CC0")&&!strcmp(scene.lines[3],"Refresh SD library"));
  assert(!scene.values[1][0]&&!scene.values[2][0]);
  assert(!strcmp(scene.values[MenuDisplay::kFooter],"Load \x1a"));
  SamplerLibrary::selectedId=99;choose(Page::SamplerFolders,0);assert(SamplerLibrary::selectedId==0);
  choose(Page::SamplerFolders,1);assert(navigation.page==Page::SamplerInstruments);
  refresh(true);assert(!scene.values[1][0]&&!strcmp(scene.values[MenuDisplay::kFooter],"Load \x1a"));
  SynthOutput::testSamplerStatus.phase=2;SynthOutput::testSamplerStatus.streaming=true;refresh(true);assert(!strcmp(scene.values[MenuDisplay::kFooter],"Load \x1a"));
  SynthOutput::testSamplerStatus={};
  choose(Page::SamplerInstruments,0);assert(SamplerLibrary::selectedId==7); // Sparse row maps to the stored source ID, not the visible row.
  choose(Page::SamplerInstruments,1);assert(SamplerLibrary::refreshes==1);
  SamplerLibrary::testBusy=true;const auto previousDraws=drawCalls;
  for(unsigned i=0;i<10;++i)tick();assert(drawCalls>previousDraws); // Busy reads must leave slices for OLED drawing.
  const auto previousCancels=SamplerLibrary::cancels;
  tick(0);assert(navigation.page==Page::SamplerFolders&&SamplerLibrary::cancels==previousCancels+1&&!SamplerLibrary::testBusy);
  // EmberTape's folders, and the engines above them, keep the row they were left on.
  {navigation=MenuNavigation::State{};navigation.page=Page::PresetEngines;navigation.parent=Page::Synth;navigation.row=kSamplerMenuRow;tick();tick(4095);tick();assert(navigation.page==Page::SamplerFolders&&navigation.row==0);
   tick(2048,4095);tick();assert(navigation.row==1);tick(4095);tick();assert(navigation.page==Page::SamplerInstruments);
   tick(0);tick();assert(navigation.page==Page::SamplerFolders&&navigation.row==1);tick(0);tick();assert(navigation.page==Page::PresetEngines&&navigation.row==kSamplerMenuRow);}

  // The synth hub opens one list, and a running audition never owns navigation.
  synthRunning=true;SynthOutput::testJob={};
  choose(Page::Synth,0);assert(navigation.page==Page::PresetLibrary);
  for(unsigned i=0;i<70;++i)tick();
  assert(navigation.contentRows==4); // No sampler row that needs SD files.
  refresh(true);assert(scene.soundMarkers&&scene.confirmed==3);
  assert(!strcmp(scene.lines[2],"All presets")&&!strcmp(scene.lines[3],"Strings")&&!strcmp(scene.lines[4],"Keys"));
  // One named folder spans media. Its rows remain navigable during a deferred SD name.
  synthRunning=false;AudioUpdate::deferCatalog=true;
  choose(Page::PresetLibrary,3);assert(navigation.page==Page::PresetLibraryFolder);
  for(unsigned i=0;i<15;++i)tick();
  assert(navigation.contentRows==3);
  const auto folderDraws=drawCalls;
  tick(2048,4095);tick();tick(2048,4095);tick();
  assert(navigation.row==2&&drawCalls>folderDraws&&SynthOutput::previewLoads==0);
  AudioUpdate::deferCatalog=false;
  for(unsigned i=0;i<12;++i)tick();
  refresh(true);assert(!strcmp(scene.lines[0],"Keys")&&!strcmp(scene.lines[3],"SD Wavetable"));
  tick(0);assert(navigation.page==Page::PresetLibrary&&navigation.row==3);tick();
  synthRunning=true;choose(Page::PresetLibrary,1);assert(navigation.page==Page::PresetAll);
  for(unsigned i=0;i<20;++i)tick();
  assert(navigation.contentRows==4);
  refresh(true);assert(scene.confirmed==1&&scene.rowColor[1]!=scene.rowColor[2]);
  assert(!strcmp(scene.lines[1],"Strings")&&!strcmp(scene.lines[2],"Wavetable one")&&!strcmp(scene.lines[3],"Wavetable two"));
  // The synth stopped by itself: the browser says so, and choosing the sound
  // that already has the check starts it without a load.
  {const auto starts=stickStarts;const auto selects=SynthOutput::selectLoads;
   synthRunning=false;SynthOutput::testOff="Synth off: link lost";navigation.row=0;tick();refresh(true);
   assert(!strcmp(scene.lines[MenuDisplay::kFooter],"Synth off: link lost"));
   tick(4095);assert(stickStarts==starts+1&&synthRunning&&SynthOutput::selectLoads==selects&&auditionJob==AuditionJob::Idle);
   tick();tick(4095);assert(stickStarts==starts+1);tick(); // Playing: choosing it again changes nothing.
   SynthOutput::testOff="Synth off";presetNotice="";}
  navigation.row=1;tick();fake_millis+=90;tick();
  assert(auditionJob==AuditionJob::Preview&&SynthOutput::previewLoads==1);
  SynthOutput::finishJob=false;
  tick(2048,4095);assert(navigation.row==2&&auditionJob==AuditionJob::Preview);
  tick();fake_millis+=90;tick();assert(SynthOutput::previewLoads==1);
  SynthOutput::testJob.phase=2;tick();
  assert(SynthOutput::previewLoads==2&&workingSound.slot==3073);
  SynthOutput::testJob.phase=2;tick();refresh(true);
  assert(scene.previewed==3&&scene.confirmed==1);
  const auto priorSound=confirmedSound;
  const auto priorSelects=SynthOutput::selectLoads;
  tick(4095);
  assert(auditionJob==AuditionJob::Select&&SynthOutput::selectLoads==priorSelects+1&&SynthOutput::samplerConfirms==0);
  assert(confirmedSound.matches(priorSound)&&SynthOutput::heldAudition);
  SynthOutput::testJob.phase=3;tick();
  assert(auditionJob==AuditionJob::Idle&&confirmedSound.matches(priorSound)&&SynthOutput::heldAudition);
  tick(4095);
  assert(auditionJob==AuditionJob::Select&&SynthOutput::selectLoads==priorSelects+2);
  SynthOutput::testSelected=workingSound;SynthOutput::testJob.phase=2;tick();
  assert(confirmedSound.slot==3073&&!SynthOutput::heldAudition);
  tick();navigation.row=1;tick();fake_millis+=90;tick();
  SynthOutput::testJob.phase=2;tick();
  tick(0);assert(navigation.page==Page::PresetLibrary&&SynthOutput::restoreLoads==0);
  tick();tick(0);assert(navigation.page==Page::Synth&&SynthOutput::restoreLoads==1);
  SynthOutput::testJob.phase=2;tick();
  assert(!soundBrowserOpen&&!SynthOutput::heldAudition);
  {
   auto openAll=[&]{choose(Page::Synth,0);choose(Page::PresetLibrary,1);assert(navigation.page==Page::PresetAll);for(unsigned i=0;i<20;++i)tick();};
   auto tryRow=[&](unsigned row){navigation.row=row;tick();fake_millis+=90;tick();assert(auditionJob==AuditionJob::Preview);
     for(unsigned i=0;i<4&&auditionJob!=AuditionJob::Idle;++i){SynthOutput::testJob.phase=2;tick();}
     assert(auditionJob==AuditionJob::Idle&&audiblePreview==browserSound(row)&&SynthOutput::heldAudition);};
   // A dark panel only darkens the list: the sound being tried stays, and the
   // flick that wakes it does not move the row. Keys keep it lit, resting dimmed.
   openAll();tryRow(1);const auto restores=SynthOutput::restoreLoads;
   const auto lit=activities;SketchbookFake::heard+=1;tick();assert(activities>lit&&resting);
   for(unsigned i=0;i<5;++i){display.blanked=true;tick();}
   assert(navigation.page==Page::PresetAll&&navigation.row==1&&SynthOutput::heldAudition&&SynthOutput::restoreLoads==restores);
   display.blanked=true;tick(2048,0);tick(2048,0);tick();assert(navigation.row==1&&navigation.page==Page::PresetAll);
   display.blanked=false;tick(2048,0);tick();assert(navigation.row==0); // Awake, a flick moves again.
   fake_millis+=90;tick();for(unsigned i=0;i<4&&auditionJob!=AuditionJob::Idle;++i){SynthOutput::testJob.phase=2;tick();}assert(auditionJob==AuditionJob::Idle&&audiblePreview.slot==0);
   // Leaving while keys sound keeps the sound being tried until they are quiet.
   held=true;tick(0);tick();tick(0);tick();assert(navigation.page==Page::Synth);
   for(unsigned i=0;i<5;++i)tick();assert(SynthOutput::restoreLoads==restores&&SynthOutput::heldAudition);
   held=false;tick();assert(SynthOutput::restoreLoads==restores+1&&auditionJob==AuditionJob::Restore);
   SynthOutput::testJob.phase=2;tick();assert(!soundBrowserOpen&&!SynthOutput::heldAudition);
   // Auto sleep, with nobody playing, brings the player's sound back.
   openAll();tryRow(1);
   fake_millis+=LedPower::idle.timeoutMs();display.blanked=true;tick();
   assert(navigation.page==Page::Performance&&SynthOutput::restoreLoads==restores+2);display.blanked=false;
   SynthOutput::testJob.phase=2;tick();assert(!soundBrowserOpen&&!SynthOutput::heldAudition);
   // Choosing the sound being tried keeps it playing: no reload.
   openAll();tryRow(1);SynthOutput::presetConfirmOk=true;
   const auto selects=SynthOutput::selectLoads;const auto tried=audiblePreview;
   tick(4095);tick();assert(SynthOutput::presetConfirms==1&&SynthOutput::selectLoads==selects&&auditionJob==AuditionJob::Idle);
   assert(confirmedSound.matches(tried)&&!audiblePreview&&!SynthOutput::heldAudition);
   SynthOutput::presetConfirmOk=false;
   // A double-click in the list keeps an idea; the Kept card sits over the list
   // and takes the flicks until it closes.
   SketchbookFake::reset();tryRow(2);
   tick(2048,2048,true);tick();fake_millis+=100;tick(2048,2048,true);tick();
   assert(SketchbookFake::keeps==1&&sketchCard&&sketchCardPage==Page::PresetAll&&navigation.page==Page::PresetAll&&navigation.row==2);
   refresh(true);assert(scene.sketch==MenuDisplay::kSketchCard&&!strcmp(scene.lines[2],"Misty"));
   const auto previews=SynthOutput::previewLoads;
   tick(2048,4095);tick();assert(SketchbookFake::rerolls==1&&navigation.row==2&&SynthOutput::previewLoads==previews);
   tick(0,2048);tick();assert(SketchbookFake::earliers==1&&navigation.page==Page::PresetAll);
   fake_millis+=kSketchCardMs;tick();assert(!sketchCard&&SketchbookFake::closes==1);
   refresh(true);assert(scene.sketch!=MenuDisplay::kSketchCard&&!strcmp(scene.lines[0],"All presets"));
   tick(0);tick();tick(0);tick();SynthOutput::testJob.phase=2;tick();tick();assert(navigation.page==Page::Synth&&!soundBrowserOpen);
  }


  // Performance: the tape and the hints for keeping an idea and opening the menu. A played
  // key wakes the panel there, so the tape can be seen while playing.
  {SketchbookFake::reset();navigation=MenuNavigation::State{};tick();
   auto& tape=SketchbookFake::tape;tape.count=2;tape.notes[0]={10,40,0,20};
   tape.notes[1]={200,255,128,uint8_t(SketchbookCore::kTapePhrase|SketchbookCore::kTapeSounding|40)};
   tape.phraseX=140;tape.phraseMs=7400;tape.sounding=true;
   refresh(true);
   assert(!scene.lines[5][0]&&!strcmp(scene.values[MenuDisplay::kFooter],"2x click")&&scene.keepHint);
   assert(scene.sketch==MenuDisplay::kSketchTape&&!strcmp(scene.lines[6],"Recording")&&!strcmp(scene.values[6],"0:07"));
   assert(scene.sketchRollCount==2&&scene.sketchPlayhead==140&&scene.sketchFlags==MenuDisplay::kSketchSounding);
   assert(MenuDisplay::tapeNotes&&MenuDisplay::tapeNotes[1].x0==200&&MenuDisplay::tapeNotes[1].level==tape.notes[1].level);
   assert(!strcmp(scene.lines[MenuDisplay::kFooter],"Hold")&&scene.icon[MenuDisplay::kFooter]==MenuDisplay::kIconMenu&&!strcmp(scene.lines[1],"\x11\x10 pitch \x1e\x1f mod")&&scene.rowColor[1]==0x8410);
   // Rows 2-4 name what the keys play: sound, tuning and layout in their section colours.
   {using Section=MenuDisplay::Section;const bool wasRunning=synthRunning;
    synthRunning=false;refresh(true);assert(!strcmp(scene.lines[2],"Synth off")&&!scene.lines[3][0]&&!scene.lines[4][0]);
    synthRunning=true;SynthOutput::testPresetName="Glass Pad";WebControl::testActiveNames[2]="31 EDO";WebControl::testActiveNames[1]="Wicki-Hayden";refresh(true);
    assert(!strcmp(scene.lines[2],"Glass Pad")&&!strcmp(scene.lines[3],"31 EDO")&&scene.rowColor[3]==MenuDisplay::accent(Section::Tuning));
    assert(!strcmp(scene.lines[4],"Wicki-Hayden")&&scene.rowColor[4]==MenuDisplay::accent(Section::Layout));
    assert(scene.icon[2]==MenuDisplay::kIconSound&&scene.icon[3]==MenuDisplay::kIconTuning&&scene.icon[4]==MenuDisplay::kIconLayout);
    SynthOutput::testPresetName="";refresh(true);assert(!strcmp(scene.lines[2],"SkyBow")); // Edited or unsaved: the engine.
    WebControl::testActiveNames[2]=WebControl::testActiveNames[1]="";synthRunning=wasRunning;
    // A problem takes the status row.
    Calibration::testSummary.valid_keys=98;refresh(true);assert(!strcmp(scene.lines[1],"Calibrated 98/133")&&scene.rowColor[1]==MenuDisplay::accent(Section::Presets));
    Calibration::testSummary.valid_keys=133;refresh(false);assert(!strcmp(scene.lines[1],"Joystick unavailable"));refresh(true);}
   tape=SketchbookCore::Tape{};refresh(true);assert(scene.sketch==MenuDisplay::kSketchTape&&!scene.sketchRollCount&&scene.sketchPlayhead<0&&!scene.values[6][0]);
   const auto before=activities;tick();assert(activities==before);
   SketchbookFake::heard=1;tick();assert(activities==before+1);tick();assert(activities==before+1);
   // Resting, the title, status icons and reminders leave; the names, and an
   // incomplete calibration, fall to half and later leave too. A missing stick stays.
   using MenuDisplay::kRestStatus;using MenuDisplay::kFooter;
   assert(scene.restHide==(1u|1u<<1|1u<<kFooter|kRestStatus)&&scene.restDim==7u<<2);
   Calibration::testSummary.valid_keys=98;refresh(true);assert(scene.restHide==(1u|1u<<kFooter|kRestStatus)&&scene.restDim==(7u<<2|1u<<1));
   Calibration::testSummary.valid_keys=133;refresh(false);assert(!strcmp(scene.lines[1],"Joystick unavailable")&&!((scene.restHide|scene.restDim)&(1u<<1)));
   refresh(true);
   // Here the stick bends and modulates: moving it neither wakes nor
   // brightens the panel. Its button does.
   {const auto touched=touches;tick(4095);tick(0,2048);tick(2048,0);tick();assert(touches==touched);
    tick(2048,2048,true);assert(touches==touched+1);tick();tick();}
   // Away from Performance, playing leaves the panel to its own timeout.
   {const auto lit=activities;navigation.page=Page::Settings;SketchbookFake::heard=2;tick();assert(activities==lit);}
   // In a menu the stick navigates, so a flick counts.
   {const auto touched=touches;tick(2048,0);assert(touches==touched+1);tick();}
   navigation=MenuNavigation::State{};tick();
  }
  // Sketchbook: a double-click keeps and shows the Kept card; flicks re-roll,
  // go earlier and open; the quick menu's centre opens the list, where resting
  // on a row auditions it.
  {SketchbookFake::reset();navigation=MenuNavigation::State{};tick();tick();
   tick(2048,2048,true);tick();fake_millis+=100;tick(2048,2048,true);tick();
   assert(SketchbookFake::keeps==1&&sketchCard&&sketchCardKind==MenuDisplay::kSketchCard&&navigation.page==Page::Performance);
   refresh(true);assert(scene.sketch==MenuDisplay::kSketchCard&&!strcmp(scene.lines[2],"Misty")&&!strcmp(scene.lines[3],"Heron")&&scene.sketchRollCount==1&&!DeviceMenu::playMode());
   tick(2048,0);tick();assert(SketchbookFake::rerolls==1);
   // The opposite flick asks for the names the other way.
   {const int first=SketchbookFake::rerollDirection;tick(2048,4095);tick();assert(SketchbookFake::rerolls==2&&SketchbookFake::rerollDirection==-first&&first!=0);SketchbookFake::rerolls=1;}
   tick(0,2048);tick();assert(SketchbookFake::earliers==1&&navigation.page==Page::Performance);
   // After four steps back the footer says the next flick returns to the latest phrase.
   refresh(true);assert(!strcmp(scene.lines[MenuDisplay::kFooter],"\x1b Earlier"));
   for(unsigned i=0;i<3;++i){tick(0,2048);tick();}assert(SketchbookFake::earliers==4);
   refresh(true);assert(!strcmp(scene.lines[MenuDisplay::kFooter],"\x1b Latest"));
   fake_millis+=kSketchCardMs;tick();assert(!sketchCard&&SketchbookFake::closes==1);
   // Nothing played: a short notice instead of the card; the stick still plays.
   SketchbookFake::keepResult=Sketchbook::Keep::Nothing;fake_millis+=500;
   tick(2048,2048,true);tick();fake_millis+=100;tick(2048,2048,true);tick();
   assert(sketchCard&&sketchCardKind==MenuDisplay::kSketchNotice);refresh(true);assert(!strcmp(scene.lines[6],"Play something first"));
   tick(2048,0);tick();assert(sketchCard&&SketchbookFake::rerolls==1);
   fake_millis+=kSketchNoticeMs;tick();assert(!sketchCard&&SketchbookFake::keeps==2);
   // Open from the card: the idea page, then back to Performance.
   SketchbookFake::keepResult=Sketchbook::Keep::Kept;fake_millis+=500;
   tick(2048,2048,true);tick();fake_millis+=100;tick(2048,2048,true);tick();
   const uint16_t kept=Sketchbook::cardId();assert(kept&&sketchCard);
   tick(4095);tick();assert(!sketchCard&&navigation.page==Page::SketchIdea&&sketchIdea==kept&&navigation.parent==Page::Performance);
   refresh(true);assert(!strcmp(scene.lines[0],"Misty Heron")&&!strncmp(scene.lines[6],"Play",4)&&scene.sketch==MenuDisplay::kSketchIdea);
   assert(!strcmp(scene.values[5],"Pending"));
   auto& savedIdea=SketchbookFake::ideas[0];savedIdea.saveFailed=savedIdea.notesOnly=true;
   refresh(true);assert(!strcmp(scene.lines[5],"Notes only")&&!strcmp(scene.values[5],"Save failed"));
   assert(!strcmp(scene.lines[MenuDisplay::kFooter],"Click to retry save"));
   tick(2048,2048,true);tick();assert(!savedIdea.saveFailed&&!savedIdea.pending&&!strcmp(sketchNotice,"Saving idea..."));
   assert(SketchbookFake::holding); // The Sketchbook keeps a previewed setup while it is shown.
   tick(4095);tick();assert(Sketchbook::playingId()==kept);
   // Play waits for the idea's sound, tuning and layout; a setup that cannot load says why.
   SketchbookFake::loading=true;refresh(true);assert(!strcmp(scene.lines[6],"Stop")&&!strcmp(scene.values[6],"Loading"));
   SketchbookFake::loading=false;SketchbookFake::notice="Sound was edited";tick();
   assert(!strcmp(sketchNotice,"Sound was edited")&&!*SketchbookFake::notice);
   tick(0);tick();assert(navigation.page==Page::Sketchbook&&!Sketchbook::playingId());
   tick(0);tick();assert(navigation.page==Page::Performance&&!SketchbookFake::holding);
   // Quick menu centre click: the list. Resting on a row auditions it once.
   SketchbookFake::add("Calm Fox");
   tick(2048,2048,true);fake_millis+=510;tick(2048,2048,true);tick(2048,2048,true);tick();assert(navigation.page==Page::Quick);
   tick(2048,2048,true);tick();assert(navigation.page==Page::Sketchbook&&navigation.parent==Page::Quick);
   refresh(true);assert(scene.sketch==MenuDisplay::kSketchList&&!strncmp(scene.lines[5],"Calm Fox",8)&&scene.selected==5);
   assert(!Sketchbook::playingId());fake_millis+=kAuditionMs;tick();assert(Sketchbook::playingId()==SketchbookFake::ideas[0].id);
   tick(2048,4095);tick();assert(navigation.row==1&&!Sketchbook::playingId());
   // Back from an idea lands on it, even when one kept meanwhile moved it down.
   for(unsigned i=0;i<SketchbookFake::count;++i)SketchbookFake::ideas[i].pending=false;
   tick(4095);tick();assert(navigation.page==Page::SketchIdea);tick(0);tick();assert(navigation.page==Page::Sketchbook&&navigation.row==1);
   // Delete asks once more, then returns to the list. A stored idea waits only
   // while other flash work runs (writable() ignores held keys).
   for(unsigned i=0;i<SketchbookFake::count;++i)SketchbookFake::ideas[i].pending=false;
   tick(4095);tick();assert(navigation.page==Page::SketchIdea);
   for(unsigned i=0;i<4;++i){tick(2048,4095);tick();}assert(navigation.row==MenuNavigation::IdeaRow::Delete);
   tick(4095);tick();assert(sketchDeleteArmed&&Sketchbook::count()==3);
   SketchbookFake::canWrite=false;
   tick(4095);tick();assert(navigation.page==Page::SketchIdea&&Sketchbook::count()==3&&!strcmp(sketchNotice,"Storage busy. Retry."));
   SketchbookFake::canWrite=true;
   tick(4095);tick();assert(navigation.page==Page::Sketchbook&&Sketchbook::count()==2&&Sketchbook::indexOf(kept)<0);
   // Change sound opens the shared browser for the idea. Resting on a sound plays
   // the idea with it; Assign gives it to the idea and leaves the player's sound alone.
   SynthOutput::testFavoriteCount=2;
   SynthOutput::testFavorites[0].slot=3072+5;SynthOutput::testFavorites[0].medium=2;SynthOutput::testFavorites[0].engine=7;strcpy(SynthOutput::testFavorites[0].name,"Warm pad");
   SynthOutput::testFavorites[1].slot=7;SynthOutput::testFavorites[1].medium=1;SynthOutput::testFavorites[1].engine=7;strcpy(SynthOutput::testFavorites[1].name,"Glass");
   // Warm pad brings its identity as a favorite; Glass was saved before identities.
   PresetCatalog::Identity warmId;warmId.words[0]=0x80000001u;
   SynthOutput::testFavorites[0].id=warmId;SynthOutput::testFavorites[1].id={};
   const SynthOutput::SoundChoice warm{3072+5,2,warmId},glass{7,1},strings{0,1,SynthOutput::stringsId};
   tick(4095);tick();assert(navigation.page==Page::SketchIdea);
   const uint16_t idea=sketchIdea;const int at=Sketchbook::indexOf(idea);
   for(unsigned i=0;i<2;++i){tick(2048,4095);tick();}assert(navigation.row==MenuNavigation::IdeaRow::Sound);
   refresh(true);assert(!strcmp(scene.lines[8],"Change sound")&&!strncmp(scene.values[MenuDisplay::kFooter],"Choose",6));
   const auto previews=SynthOutput::previewLoads,selects=SynthOutput::selectLoads;const auto player=SynthOutput::testSelected;
   tick(4095);tick();assert(navigation.page==Page::PresetLibrary&&sketchSoundIdea==idea&&SketchbookFake::holding);
   refresh(true);assert(!strcmp(scene.lines[0],"Sound for idea")&&scene.section==MenuDisplay::Section::Sketchbook);
   tick(4095);tick();assert(navigation.page==Page::PresetFavorites&&!Sketchbook::playingId());
   fake_millis+=100;tick();assert(Sketchbook::playingId()==idea&&SketchbookFake::playedWith==warm&&SynthOutput::previewLoads==previews);
   refresh(true);assert(scene.previewed==1&&scene.confirmed!=1&&!strncmp(scene.values[MenuDisplay::kFooter],"Assign",6));
   tick(2048,4095);tick();assert(navigation.row==1&&!Sketchbook::playingId()); // Moving on stops the idea.
   // Assign without resting first: given at once and played with it. Glass, saved
   // before identities, goes by slot.
   tick(4095);tick();
   assert(SketchbookFake::sounds[at]==glass&&!strcmp(SketchbookFake::ideas[at].sound,"Glass")&&SketchbookFake::ideas[at].instrument==7);
   assert(!strcmp(presetNotice,"Sound set for idea")&&Sketchbook::playingId()==idea&&SketchbookFake::playedWith==glass);
   assert(navigation.page==Page::PresetFavorites&&SynthOutput::selectLoads==selects&&SynthOutput::testSelected==player);
   refresh(true);assert(scene.confirmed==2);
   // A stored idea waits while other flash work runs; a favorite is given by its identity.
   tick(2048,0);tick();SketchbookFake::canWrite=false;tick(4095);tick();
   assert(!strcmp(presetNotice,"Storage busy. Retry.")&&SketchbookFake::sounds[at]==glass);SketchbookFake::canWrite=true;
   tick(4095);tick();assert(SketchbookFake::sounds[at]==warm&&!strcmp(presetNotice,"Sound set for idea"));
   refresh(true);assert(scene.confirmed==1);
   // A library row is given by the identity its name page carries, without loading it.
   tick(0);tick();assert(navigation.page==Page::PresetLibrary&&navigation.row==0);
   for(unsigned i=0;i<70;++i)tick();
   for(unsigned i=0;i<2;++i){tick(2048,4095);tick();}refresh(true);assert(!strcmp(scene.lines[3],"Strings"));
   const auto loadsBefore=SynthOutput::previewLoads;
   tick(4095);tick();assert(SketchbookFake::sounds[at]==strings&&SketchbookFake::sounds[at].id&&SynthOutput::previewLoads==loadsBefore);
   refresh(true);assert(scene.confirmed==3);
   // Back returns to the idea, still holding its setup; the mode ends.
   tick(0);tick();assert(navigation.page==Page::SketchIdea&&navigation.row==MenuNavigation::IdeaRow::Sound&&!sketchSoundIdea&&!Sketchbook::playingId()&&SketchbookFake::holding);
   // Reopened, the check marks the idea's sound; a hold out of the browser lets go of the setup.
   tick(4095);tick();for(unsigned i=0;i<70;++i)tick();refresh(true);assert(navigation.page==Page::PresetLibrary&&scene.confirmed==3);
   tick(2048,2048,true);fake_millis+=510;tick(2048,2048,true);tick();assert(navigation.page==Page::Performance&&!sketchSoundIdea&&!SketchbookFake::holding);
   tick(2048,2048,true);fake_millis+=510;tick(2048,2048,true);tick();assert(navigation.page==Page::Quick);}
  // Volume Steps' Tempo row sets the shared tempo it follows, so the clock does not put the old one back.
  {const auto kept=arp;arpAccept=true;arp.values[Arpeggio::VolumeSync]=1;
   assert(editorHost.setFx(SynthOutput::kStepTempoRow,SynthOutput::kStepTempoColumn,SynthOutput::stepTempoWord(900)));
   assert(arp.values[Arpeggio::Bpm10]==900&&editorHost.fx(2,0)==SynthOutput::stepTempoWord(900));
   for(unsigned b=400;b<=2400;++b)assert(SynthOutput::stepTempoBpm10(SynthOutput::stepTempoWord(b))==b);
   Performance::testStatus.external=true;assert(!editorHost.setFx(2,0,SynthOutput::stepTempoWord(1000))&&arp.values[Arpeggio::Bpm10]==900);
   // Its own tempo when it does not follow.
   Performance::testStatus={};arp.values[Arpeggio::VolumeSync]=0;
   assert(editorHost.setFx(2,0,1234)&&arp.values[Arpeggio::Bpm10]==900&&editorHost.fx(2,0)==1234);
   arp=kept;}
}
