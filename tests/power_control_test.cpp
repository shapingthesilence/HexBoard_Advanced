#include <Arduino.h>
#include <LittleFS.h>
#include <algorithm>
#include <cassert>
#include <string>
#include <vector>
#include <iostream>
Stream Serial;
#include "../src/app/power_control.cpp"
#include "../src/app/activity.cpp"
// Activity sources this suite does not exercise.
namespace SynthOutput {bool presetEditing(){return false;}}
static bool labOpen=false,capturing=false;
namespace CalibrationLab {bool active(){return labOpen;}}
namespace SamplerLibrary {bool busy(){return false;}}
#include "release_files.h"
#include "sketchbook_stubs.h"

static bool held = true, lights = false;
static uint8_t brightness = 4;
static uint8_t animationContrast = 0;
static unsigned latchedMa = 0;
static unsigned grantMa(){return AutomaticCharge::inputMa(AutomaticCharge::requestedGrant);}
static unsigned audioResets = 0;
static unsigned synthStarts = 0, synthStops = 0;
static std::vector<std::string> commands;
static bool recallAvailable=false,velocityRecalled=false,midiEnabled=false;
static unsigned defaultLayouts=0;
static unsigned ledFades=0,fadeMs=0;static bool ledFading=false;
static bool startupContentPending=false;
static unsigned restoredSounds=0;
namespace BoardBringup {
void setPowerHold(bool on) { held = on; }
void resetAudio() { ++audioResets; }
}
static MidiIn::Config midiInSettings;static unsigned midiInConfigured=0;static const HexBoardContent::Preview* midiInTuning=nullptr;
namespace MidiIn {void configure(const Config& c){midiInSettings=c;++midiInConfigured;}void tuning(const HexBoardContent::Preview* p){midiInTuning=p;}}
namespace LedDiagnostics {
void setWebColors(const HexBoardContent::Color* colors, bool) { for(unsigned key=0;key<HexBoardHardware::kLedCount;++key){const auto n=HexBoardLayout::noteForKey(key);assert(colors[key].hue==((n.steps_from_c%12+12)%12)*300);assert(colors[key].value==(n.valid?255:0));} }
void setPowerLeaseMs(uint32_t) {}
void setBrightness(uint8_t b) { brightness = b; }
void setAnimation(LedAnimation::Mode) {}
void setAnimationContrast(uint8_t v) { animationContrast = v; }
void setPattern(Pattern p) { assert(p == Pattern::Rainbow); }
void setPowerEnabled(bool on) { lights = on; ledFading=false; }
void powerOn(uint32_t) {setPowerEnabled(true);}
void fadeOut(uint32_t, bool) { ++ledFades; ledFading=lights; }
bool fading() { return ledFading; }
// LED service owns detector sampling; model its debounced reading here.
unsigned usbSourceMa(){
  static LedPower::SourceLimit limit;
  const unsigned raw=LedPower::sourceMa(fake_gpio_value[HexBoardHardware::kPinUsbCurrentOut1],
      fake_gpio_value[HexBoardHardware::kPinUsbCurrentOut2]);
  const unsigned source=limit.accept(raw,fake_millis);
  return raw?source:0;
}
unsigned chargeReserveMa(unsigned source){
  const unsigned allowance=LedPower::idle.requested(lights)||ledFading?
      LedPower::brightnessBudgetMa(source,brightness,HexBoardHardware::kLedCount):0;
  return std::max(allowance,latchedMa);
}
Config config() { Config c; c.power_enabled = lights; c.brightness = brightness; return c; }
}
static bool storageBusy=false,synthLive=false,switching=false;
namespace WebControl {
bool restoreContent(){return false;}
uint16_t work(){return storageBusy?Activity::SyncTransfer:0;}
bool startupContentPending(){return ::startupContentPending;}
void restorePerformanceSettings(){}
void endContentPreview(){}
}
namespace DeviceCalibration {bool active(){return false;}}
namespace Calibration {CalibrationSummary summary(){CalibrationSummary s{};s.active=capturing;return s;}}
namespace Performance {Arpeggio::Status status(){return {};}}
static bool notesHeld=false;
static bool usbMidi=true,trsMidi=true;
namespace MidiOutput { void setUsb(bool on) {usbMidi=on;} void setTrs(bool on) {trsMidi=on;} Config midiConfig; void configure(const Config& c) {midiConfig=c;} void setEnabled(bool on) {midiEnabled=on;} void restoreDefaultLayout() {++defaultLayouts;HexBoardLayout::rebuildWickiHayden();} bool anyHeld(){return notesHeld;} bool enabled(){return midiEnabled;} void panic(){notesHeld=false;} }
bool glidePedal=false;static StickJobs::Config stickPlays;namespace PerformanceControls { void configureStick(const StickJobs::Config& c){stickPlays=c;} void useForGlide(bool on){glidePedal=on;} }
namespace ThresholdStrike { Config config(){return {};} void configure(const Config& c){assert(c.engine.kind==VelocityEngine::Fixed);velocityRecalled=true;} }
#include "host_stubs/engine_switch.h"
namespace AudioUpdate { void diagnostic(const char* cmd, Stream&) { commands.emplace_back(cmd); } }
namespace SynthOutput {
void cancelPresetJob(){}
bool restorePresetReference(){return false;}
void restoreStartupSound(){++restoredSounds;}
bool auditionHeld(){return false;}
PresetJob presetJobState(){return {};}
bool active(){return synthLive;}
bool pending(){return switching;}
MusicalSpi::Instrument selectedInstrument(){return MusicalSpi::Instrument::Physical;}
bool loadStartup(ThresholdStrike::Config& c) {if(recallAvailable)c.engine.kind=VelocityEngine::Fixed;return recallAvailable;}
void start(Stream&, MusicalSpi::Instrument) { assert(midiEnabled && defaultLayouts);if(recallAvailable)assert(velocityRecalled);++synthStarts; }
void stop() { ++synthStops; }
void cancelRecovery() {}
void fadeOutput(unsigned ms){fadeMs=ms;}
}

int main() {
  using namespace HexBoardHardware;
  for (const unsigned source : {500u, 1500u, 3000u}) {
    const unsigned headroom = source - PowerBudget::kSystemReserveMa;
    const unsigned cap = PowerBudget::chargeReserveMa(PowerBudget::kMaxChargeCellMa);
    for (unsigned leds = 0; leds <= headroom + 1; ++leds) {
      const unsigned available = std::min(cap, leds < headroom ? headroom - leds : 0);
      const unsigned grant = ChargingPolicy::automaticInputMa(source, leds);
      assert(grant <= available && available - grant < AutomaticCharge::kStepMa);
    }
  }
  assert(ChargingPolicy::automaticInputMa(0, 0) == 0);
  fake_gpio_value[kPinAudioIrq] = true;
  fake_gpio_value[kPinUsbCurrentOut1] = false;
  fake_gpio_value[kPinUsbCurrentOut2] = true; // 1.5 A source.
  fake_millis = 0;
  LedPower::automatic.clear();
  PowerControl::begin();
  // The dark rail already reserves the saved brightness; charging keeps the rest.
  const auto restoreGrant=[](){return ChargingPolicy::automaticInputMa(1500,
      LedPower::brightnessBudgetMa(1500,UserSettings::get().brightness,kLedCount));};
  assert(!held && !lights && commands.empty() && grantMa()==restoreGrant());
  brightness=63;
  startupContentPending=true;
  fake_gpio_value[kPinPowerButton] = false;
  PowerControl::service();
  assert(held&&!lights&&!midiEnabled&&!restoredSounds&&grantMa()==restoreGrant());
  startupContentPending=false;
  PowerControl::service();
  assert(held && lights && commands.empty() && synthStarts == 0&&brightness==63&&midiEnabled&&defaultLayouts==1);
  assert(!restoredSounds);
  ListeningLevels::link.accept(ListeningLevels::link.restore);
  PowerControl::service();assert(restoredSounds==1);
  fake_gpio_value[kPinPowerButton] = false;
  fake_millis = 600; PowerControl::service();
  fake_millis = 630; PowerControl::service();
  fake_gpio_value[kPinPowerButton] = true;
  fake_millis = 700; PowerControl::service();
  fake_millis = 2700; PowerControl::service();
  assert(held && lights && fadeMs==BatteryPolicy::kPowerOffAudioMs);
  const auto finishOff=[](){
    fake_millis+=BatteryPolicy::kPowerOffMs-1;PowerControl::service();assert(held);
    ++fake_millis;PowerControl::service();
  };
  finishOff();
  assert(!held && !lights && audioResets == 1 && synthStops == 1);
  assert(grantMa()==1330&&commands.empty());
  const auto recallsAtStandby=restoredSounds;
  fake_millis+=3000;PowerControl::service();
  assert(!held&&!lights&&!midiEnabled&&restoredSounds==recallsAtStandby);
  fake_gpio_value[kPinUsbCurrentOut2]=false;++fake_millis;PowerControl::service();assert(grantMa()==1330);
  fake_millis+=LedPower::SourceLimit::kRiseMs;PowerControl::service();assert(grantMa()==2425);
  fake_gpio_value[kPinUsbCurrentOut1]=true;++fake_millis;PowerControl::service();assert(grantMa()==0);
  fake_gpio_value[kPinUsbCurrentOut1]=false;fake_gpio_value[kPinHallLdoEnable]=true;
  fake_gpio_value[kPinUsbCurrentOut2]=true;
  PowerControl::startUsbCharging();assert(grantMa()==0);
  fake_millis+=1200;PowerControl::service();assert(grantMa()==1330); // Even while scanning.
  brightness=175;lights=true;
  ++fake_millis;PowerControl::service();assert(grantMa()==0); // Revoke the previous larger grant.
  fake_millis+=1200;PowerControl::service();assert(grantMa()==325); // The charging floor.
  latchedMa=900;++fake_millis;PowerControl::service();assert(grantMa()==325); // Frame changes leave the grant alone.
  brightness=63;++fake_millis;PowerControl::service();assert(grantMa()==430); // Still reserve the brighter frame.
  latchedMa=175;++fake_millis;PowerControl::service();assert(grantMa()==830);
  latchedMa=0;LedPower::idle.sleep();PowerControl::service();assert(grantMa()==1330 && lights);
  LedPower::idle.activity(fake_millis);PowerControl::service();assert(grantMa()==0);
  fake_millis+=1200;PowerControl::service();assert(grantMa()==830);
  lights=false;++fake_millis;PowerControl::service();assert(grantMa()==1330);
  PowerControl::manualChargeOverride();assert(grantMa()==0);
  fake_millis+=10000;PowerControl::service();assert(grantMa()==0&&commands.empty());
  fake_gpio_value[kPinUsbCurrentOut1]=true;fake_gpio_value[kPinUsbCurrentOut2]=false;
  PowerControl::startUsbCharging();
  assert(grantMa()==330); // Default-current USB can charge after old grants expire.
  recallAvailable=true;fake_gpio_value[kPinUsbCurrentOut1]=true;fake_gpio_value[kPinUsbCurrentOut2]=true;fake_millis=0;fake_gpio_value[kPinPowerButton]=true;PowerControl::begin();
  fake_millis=500;PowerControl::service();assert(!velocityRecalled&&synthStarts==0&&midiEnabled&&defaultLayouts==2);
  // On battery, sleep releases the boost hold exactly like a long press.
  fake_gpio_value[kPinPowerButton]=false;fake_millis=600;PowerControl::service();
  assert(held&&LedPower::idle.choice()==LedPower::kDefaultSleepChoice);
  const unsigned resets=audioResets,stops=synthStops;
  fake_millis=600+LedPower::kIdleTimeoutMs-1;PowerControl::service();assert(held&&audioResets==resets);
  notesHeld=true;fake_millis+=1;PowerControl::service();assert(held); // Held notes keep it on.
  notesHeld=false;PowerControl::service();
  assert(PowerControl::notice().kind==PowerControl::Notice::PowerOff);finishOff();
  assert(!held&&!lights&&!midiEnabled&&audioResets==resets+1&&synthStops==stops+1);
  // The next long press turns it on again, restarting the timer.
  fake_gpio_value[kPinPowerButton]=true;fake_millis+=10;PowerControl::service();fake_millis+=500;PowerControl::service();
  assert(held&&lights);fake_gpio_value[kPinPowerButton]=false;fake_millis+=10;PowerControl::service();
  // Off never sleeps; a shorter choice counts from when it was chosen.
  assert(PowerControl::setSleepMinutes(0)&&!LedPower::idle.enabled());
  fake_millis+=24u*60u*60u*1000u;PowerControl::service();assert(held);
  assert(!PowerControl::setSleepMinutes(3)&&PowerControl::setSleepMinutes(1)&&LedPower::idle.choice()==0);
  fake_millis+=59999;PowerControl::service();assert(held);fake_millis+=1;PowerControl::service();finishOff();assert(!held);
  // USB power only darkens the LEDs, including a source that just detached.
  fake_gpio_value[kPinUsbCurrentOut1]=false;fake_gpio_value[kPinPowerButton]=true;fake_millis+=10;PowerControl::service();
  fake_millis+=500;PowerControl::service();fake_gpio_value[kPinPowerButton]=false;fake_millis+=10;PowerControl::service();assert(held);
  fake_millis+=60000;PowerControl::service();assert(held&&LedPower::idle.expired(fake_millis));
  fake_gpio_value[kPinUsbCurrentOut1]=true;PowerControl::service();fake_millis+=1999;PowerControl::service();assert(held);
  fake_millis+=1;PowerControl::service();finishOff();assert(!held); // Two seconds unattached confirms battery.
  PowerControl::setSleepMinutes(5);

  // Power settings: defaults, a CRC-protected record, and rejected corruption.
  using BatteryPolicy::Settings;using PowerControl::Notice;
  const char* settingsPath="/user-settings.bin";
  LittleFS.files.clear();PowerControl::begin();
  assert(PowerControl::settings()==Settings{}&&PowerControl::settingsStored()); // Defaults need no file.
  assert(PowerControl::settings().chargeLimitPct()==100&&PowerControl::settings().saverPct()==5&&LedPower::idle.choice()==LedPower::kDefaultSleepChoice);
  {Settings s;s.sleep=0;s.chargeLimit=0;s.saver=2;PowerControl::setSettings(s);
   assert(!PowerControl::settingsStored()&&LedPower::idle.choice()==0&&PowerControl::saveSettings()&&PowerControl::settingsStored());
   assert(LittleFS.files[settingsPath].size()==sizeof(UserSettings::Values)+12&&!LittleFS.files.count("/user-settings.tmp")); // Magic, version, length and CRC.
   const auto writes=fake_fs_writes;assert(PowerControl::saveSettings()&&fake_fs_writes==writes); // Unchanged: no write.
   PowerControl::setSettings({});PowerControl::begin();assert(PowerControl::settings()==s&&PowerControl::settingsStored()&&LedPower::idle.choice()==0&&animationContrast==0);
   LittleFS.files[settingsPath][5]^=7;PowerControl::begin();assert(PowerControl::settings()==Settings{}&&PowerControl::settingsStored());
   Settings bad;bad.sleep=99;bad.chargeLimit=9;bad.saver=9;PowerControl::setSettings(bad);assert(PowerControl::settings()==Settings{});
   assert(PowerControl::setSleepMinutes(1)&&PowerControl::settings().sleep==0&&!PowerControl::setSleepMinutes(3));}
  // The stick's jobs: kept, applied at start, and the usual ones in a record from before them.
  {LittleFS.files.clear();PowerControl::begin();assert(stickPlays.across==StickJobs::Bend&&stickPlays.upDown==StickJobs::Modulation&&stickPlays.bend==8);
   UserSettings::rememberStick({StickJobs::Profile,StickJobs::Octave,4});UserSettings::rememberStick({0,9,4});assert(PowerControl::saveSettings());PowerControl::begin();assert(stickPlays.across==StickJobs::Profile&&stickPlays.upDown==StickJobs::Octave&&stickPlays.bend==4);
   auto& file=LittleFS.files[settingsPath];memset(&file[8+offsetof(UserSettings::Values,stick)],0,3);const uint32_t crc=AudioUpdateProtocol::crc32(file.data(),file.size()-4);memcpy(&file[file.size()-4],&crc,4);
   PowerControl::begin();assert(stickPlays.across==StickJobs::Bend&&stickPlays.upDown==StickJobs::Modulation&&stickPlays.bend==8);}
  // Restoring defaults keeps the volume and the sound that starts the board, a profile's own included.
  {using V=UserSettings::Values;LittleFS.files.clear();PowerControl::begin();UserSettings::rememberSound(UserSettings::Sound::Flash,12);UserSettings::set(&V::profileSound,4);UserSettings::set(&V::profile,4);UserSettings::set(&V::noteDisplay,3);UserSettings::set(&V::factorySounds,2);
   UserSettings::rememberLevels(ListeningLevels::pack(2,3));UserSettings::restoreDefaults();const auto& v=UserSettings::get();
   assert(v.sound.slot==12&&v.profileSound==4&&!v.profile&&v.noteDisplay==1&&v.levels==ListeningLevels::pack(2,3)&&v.factorySounds==2&&UserSettings::pending());
   assert(UserSettings::save());UserSettings::begin();assert(UserSettings::get().factorySounds==2);
   // A record from before factory sounds were counted ends where they begin.
   auto older=LittleFS.files[settingsPath];const uint16_t bytes=offsetof(V,factorySounds);older.resize(8+bytes+4);memcpy(&older[6],&bytes,2);
   const uint32_t crc=AudioUpdateProtocol::crc32(older.data(),8+bytes);memcpy(&older[8+bytes],&crc,4);LittleFS.files[settingsPath]=older;
   UserSettings::begin();assert(!UserSettings::get().factorySounds&&UserSettings::get().sound.slot==12);}
  // The record carries its length. A longer one from newer firmware loads the part this firmware
  // knows, a shorter one than the first release is refused, and the development format is read once.
  {
    const auto crc=[](const std::vector<uint8_t>& bytes,size_t n){return AudioUpdateProtocol::crc32(bytes.data(),n);};
    const auto seal=[&](std::vector<uint8_t>& file){const uint32_t value=crc(file,file.size()-4);memcpy(file.data()+file.size()-4,&value,4);};
    LittleFS.files.clear();PowerControl::begin();
    Settings chosen;chosen.sleep=0;chosen.saver=3;PowerControl::setSettings(chosen);assert(PowerControl::saveSettings()&&LittleFS.files.count(settingsPath));
    const auto current=LittleFS.files[settingsPath];
    const uint16_t length=uint16_t(sizeof(UserSettings::Values));
    assert(!memcmp(current.data(),"HSU2",4)&&!memcmp(current.data()+6,&length,2));
    // Newer firmware appended eight bytes this firmware does not know.
    auto longer=current;longer.insert(longer.end()-4,8,0x5a);const uint16_t more=uint16_t(length+8);memcpy(longer.data()+6,&more,2);seal(longer);
    LittleFS.files[settingsPath]=longer;PowerControl::setSettings({});PowerControl::begin();assert(PowerControl::settings()==chosen);
    // A failed publish and a subsequent edit both preserve the unknown suffix.
    auto changed=chosen;changed.saver=1;PowerControl::setSettings(changed);
    LittleFS.failRenameDestination=settingsPath;
    assert(!PowerControl::saveSettings()&&LittleFS.files[settingsPath]==longer);
    LittleFS.failRenameDestination.clear();
    assert(PowerControl::saveSettings());
    const auto extended=LittleFS.files[settingsPath];
    assert(extended.size()==longer.size()&&!memcmp(extended.data()+8+length,longer.data()+8+length,8));
    PowerControl::begin();assert(PowerControl::settings()==changed);
    // A record this firmware cannot read (newer, too large or damaged) is set
    // aside whole by the first save, and settings keep saving and loading.
    for(unsigned mode=0;mode<4;++mode){
      auto future=longer;
      if(mode==0)future[4]=99;
      if(mode==1){future.resize(1025);const uint16_t n=1013;memcpy(future.data()+6,&n,2);}
      if(mode==2)future[3]='3';
      seal(future);if(mode==3)future[20]^=1;
      LittleFS.files[settingsPath]=future;PowerControl::begin();
      assert(PowerControl::settings()==Settings{});
      PowerControl::setSettings(chosen);
      assert(PowerControl::saveSettings()&&!UserSettings::pending()&&LittleFS.files["/user-settings.old"]==future);
      PowerControl::setSettings(changed);assert(PowerControl::saveSettings()&&LittleFS.files["/user-settings.old"]==future);
      PowerControl::begin();assert(PowerControl::settings()==changed);
    }
    // A length below the first release is not a record.
    const uint16_t less=uint16_t(472-8);auto shorter=current;shorter.erase(shorter.end()-4-(length-less),shorter.end()-4);memcpy(shorter.data()+6,&less,2);seal(shorter);
    LittleFS.files[settingsPath]=shorter;PowerControl::begin();assert(PowerControl::settings()==Settings{});
    // A record from before Key controls, the first release's 472 bytes, loads with that option on;
    // turned off it is stored, and a value that is not a switch is refused with the rest of the record.
    const size_t firstRelease=472;assert(length>firstRelease&&offsetof(UserSettings::Values,keyControls)==firstRelease);
    auto older=current;older.erase(older.begin()+8+firstRelease,older.end()-4);const uint16_t first=uint16_t(firstRelease);memcpy(older.data()+6,&first,2);seal(older);
    LittleFS.files[settingsPath]=older;PowerControl::setSettings({});PowerControl::begin();assert(PowerControl::settings()==chosen&&UserSettings::get().keyControls==1);
    {UserSettings::set(&UserSettings::Values::keyControls,0);assert(PowerControl::saveSettings());
     PowerControl::setSettings({});PowerControl::begin();assert(!UserSettings::get().keyControls&&PowerControl::settings()==chosen&&LittleFS.files[settingsPath].size()==length+12u);
     // Version 1 stored the option off by default rather than by choice: it loads on.
     auto earlier=LittleFS.files[settingsPath];const uint16_t one=1;memcpy(earlier.data()+4,&one,2);seal(earlier);
     LittleFS.files[settingsPath]=earlier;PowerControl::setSettings({});PowerControl::begin();assert(UserSettings::get().keyControls==1&&PowerControl::settings()==chosen);
     auto wrong=LittleFS.files[settingsPath];wrong[8+firstRelease]=2;seal(wrong);
     LittleFS.files[settingsPath]=wrong;PowerControl::begin();assert(PowerControl::settings()==Settings{}&&UserSettings::get().keyControls==1);}
    // A record from before the player's own Dynamic JI settings plays the sound's; they are stored since.
    {auto before=current;const size_t none=offsetof(UserSettings::Values,formerMine);before.erase(before.begin()+8+none,before.end()-4);const uint16_t first=uint16_t(none);memcpy(before.data()+6,&first,2);seal(before);
     LittleFS.files[settingsPath]=before;PowerControl::begin();assert(PowerControl::settings()==chosen&&!DynamicTuning::own()&&UserSettings::get().jiMine==DynamicTuning::SoundSettings{});
     auto ji=UserSettings::get().jiMine;ji.purity=55;UserSettings::set(&UserSettings::Values::jiOwn,1);UserSettings::rememberJi(ji);assert(PowerControl::saveSettings());
     DynamicTuning::useOwn(false,{});PowerControl::begin();assert(DynamicTuning::own()&&DynamicTuning::settings().purity==55);
     // A record from before Share comma had them in another place, and ended where they are now.
     const uint8_t tuning[16]={1};ji.routes[7]=-250;UserSettings::rememberJi(ji);UserSettings::rememberRatios(tuning,7);assert(PowerControl::saveSettings());
     const size_t mine=offsetof(UserSettings::Values,jiMine);const uint16_t bytes=uint16_t(mine);
     auto former=LittleFS.files[settingsPath];constexpr size_t place=offsetof(UserSettings::Values,formerMine);static_assert(sizeof(UserSettings::Values::formerMine)==offsetof(DynamicTuning::SoundSettings,shareComma),"Every setting before Share comma");
     memcpy(former.data()+8+place,former.data()+8+mine,sizeof(UserSettings::Values::formerMine));former.erase(former.begin()+8+mine,former.end()-4);memcpy(former.data()+6,&bytes,2);seal(former);
     LittleFS.files[settingsPath]=former;PowerControl::begin();const auto& kept=UserSettings::get();
     assert(kept.jiOwn&&kept.jiMine==ji&&!kept.jiMine.shareComma&&UserSettings::ratioChoice(tuning)==7&&!kept.formerMine[3]);
     UserSettings::set(&UserSettings::Values::jiOwn,0);UserSettings::rememberJi({});UserSettings::rememberRatios(tuning,0);DynamicTuning::useOwn(false,{});}
    // Development boards: magic HSU1, the first release's values, CRC. Old reverse flags are dropped.
    std::vector<uint8_t> development(current.begin()+4,current.begin()+8+firstRelease);development.resize(development.size()+4);memcpy(development.data(),"HSU1",4);
    development[4+offsetof(UserSettings::Values,spare)]=1;seal(development);
    LittleFS.files[settingsPath]=development;PowerControl::begin();
    assert(PowerControl::settings()==chosen&&!UserSettings::get().spare[0]&&PowerControl::settingsStored());
    LittleFS.files.clear();PowerControl::begin();
  }
  const auto step=[](uint32_t ms){fake_millis+=ms;PowerControl::service();};
  // No-op edits leave the original deadline alone. Undo cancels the write.
  {
    LittleFS.files.clear();UserSettings::begin();
    const auto brightness=UserSettings::get().brightness;
    const uint8_t next=brightness^1;
    Arpeggio::Config arp;UserSettings::seedArp(arp);
    UserSettings::set(&UserSettings::Values::brightness,next);
    fake_millis+=4999;
    UserSettings::set(&UserSettings::Values::brightness,next);
    arp.values[Arpeggio::Enabled]=1;UserSettings::rememberArp(arp);
    UserSettings::rememberSound(UserSettings::Sound::Sampler,2,{},"invalid");
    assert(!UserSettings::due(fake_millis)&&UserSettings::due(fake_millis+1));
    UserSettings::set(&UserSettings::Values::brightness,brightness);
    assert(!UserSettings::pending()&&!UserSettings::due(fake_millis+1));
  }
  // Mixed preferences coalesce into one record. A failed rename preserves it.
  {
    LittleFS.files.clear();PowerControl::begin();
    Settings previous;previous.sleep=3;
    const auto legacy=BatteryPolicy::record(previous);
    const auto* bytes=reinterpret_cast<const uint8_t*>(&legacy);
    LittleFS.files["/power.bin"]=std::vector<uint8_t>(bytes,bytes+sizeof(legacy));
    const auto initialWrites=fake_fs_writes;
    PowerControl::begin();
    assert(PowerControl::settings()==previous&&fake_fs_writes==initialWrites);
    using UserSettings::Values;
    UserSettings::set(&Values::brightness,91);
    UserSettings::set(&Values::animationContrast,70);
    UserSettings::set(&Values::deadzone,22);
    UserSettings::set(&Values::usbMidi,0);
    UserSettings::set(&Values::trsMidiOff,1);
    {MidiOutput::Config midi;midi.mpe=MidiOutput::Config::On;midi.bendRange=12;midi.channels=8;midi.aftertouch=MidiOutput::Config::Poly;UserSettings::rememberMidi(midi);}
    UserSettings::set(&Values::lights,0);
    ListeningLevels::link.accept(ListeningLevels::pack(6,6)); // Acknowledge boot.
    ListeningLevels::link.accept(ListeningLevels::pack(3,9));
    PowerControl::service();
    ListeningLevels::link.accept(0);
    assert(ListeningLevels::link.restore==ListeningLevels::pack(3,9));
    ListeningLevels::link.accept(ListeningLevels::pack(6,6));
    assert(ListeningLevels::link.levels==ListeningLevels::pack(3,9));
    UserSettings::rememberSound(UserSettings::Sound::Sampler,2,{},"/sampler/instruments/Keys/Grand.hbs");
    assert(PowerControl::saveSettings()&&fake_fs_writes==initialWrites+1);
    const auto committed=LittleFS.files[settingsPath];
    UserSettings::set(&Values::brightness,100);
    LittleFS.failRenameDestination=settingsPath;
    assert(!PowerControl::saveSettings()&&LittleFS.files[settingsPath]==committed);
    LittleFS.failRenameDestination.clear();
    PowerControl::begin();
    {const auto& midi=UserSettings::get().midi;assert(midi.mpe==MidiOutput::Config::On&&midi.bendRange==12&&midi.channels==8&&midi.aftertouch==MidiOutput::Config::Poly);}
    LittleFS.files[settingsPath]=releaseFile("user-settings.bin"); // Older than the MPE settings, which take their defaults. Release 1.0's own record loads the same.
    PowerControl::begin();
    const auto& restored=UserSettings::get();
   assert(brightness==91&&animationContrast==70&&restored.animationContrast==70&&
          restored.deadzone==22&&!restored.usbMidi&&restored.trsMidiOff&&restored.midi==MidiOutput::Config{}&&restored.midi.bendRange==2&&restored.stickHold==UserSettings::kDefaultStickHold&&!restored.lights&&restored.power==previous);
    assert(restored.levels==ListeningLevels::pack(3,9)&&ListeningLevels::link.restore==restored.levels);
    assert(restored.sound.medium==UserSettings::Sound::Sampler&&!strcmp(restored.sound.path,"/sampler/instruments/Keys/Grand.hbs"));
    fake_gpio_value[kPinUsbCurrentOut2]=false; // 500 mA USB.
    ListeningLevels::link.accept(restored.levels);
    const auto recalls=restoredSounds;
    PowerControl::service();
    assert(held&&!lights&&midiEnabled&&!usbMidi&&!trsMidi&&restoredSounds==recalls+1);
    const auto writes=fake_fs_writes;
    assert(PowerControl::saveSettings()&&fake_fs_writes==writes);
  }
  // USB auto-save and the unconditional standby flush.
  {const auto saved=[&](){UserSettings::Values v;const auto& f=LittleFS.files[settingsPath];
     if(f.size()!=sizeof(v)+12)return Settings{99,99,99};
     memcpy(&v,f.data()+8,sizeof(v));return v.power;};
   LittleFS.files.clear();midiEnabled=false;synthLive=false;
   fake_gpio_value[kPinPowerButton]=false;fake_gpio_value[kPinUsbCurrentOut1]=false;fake_gpio_value[kPinUsbCurrentOut2]=true;
   fake_millis+=100000;PowerControl::begin();
   {auto midi=UserSettings::get().midi;midi.bendRange=12;UserSettings::rememberMidi(midi);PowerControl::service();assert(MidiOutput::midiConfig.bendRange==12);UserSettings::rememberMidi({});}
   assert(held&&midiEnabled&&usbMidi&&trsMidi);
   Settings s;s.chargeLimit=0;PowerControl::setSettings(s);step(4999);assert(!LittleFS.files.count(settingsPath));
   step(1);assert(saved()==s&&PowerControl::settingsStored());
   // Quick edits coalesce into a single write.
   s.chargeLimit=1;PowerControl::setSettings(s);step(2000);s.chargeLimit=2;PowerControl::setSettings(s);step(2000);s.chargeLimit=3;PowerControl::setSettings(s);
   step(4999);assert(saved().chargeLimit==0);step(1);assert(saved()==s);
   // Returning to the stored value needs no write.
   const auto writes=fake_fs_writes;s.saver=3;PowerControl::setSettings(s);s.saver=BatteryPolicy::kDefaultSaver;PowerControl::setSettings(s);
   assert(PowerControl::settingsStored());step(60000);assert(fake_fs_writes==writes);
   // An instrument switch or a storage job holds the write back.
   s.saver=2;PowerControl::setSettings(s);
   switching=true;step(5000);assert(saved().saver==BatteryPolicy::kDefaultSaver);switching=false;
   storageBusy=true;step(1000);assert(saved().saver==BatteryPolicy::kDefaultSaver);storageBusy=false;
   step(1);assert(saved()==s);
   s.saver=3;PowerControl::setSettings(s);storageBusy=true;step(10000);storageBusy=false;
   // The window closed unwritten. No write lands in later play: it waits until
   // the board has been left alone for five seconds.
   LedPower::idle.activity(fake_millis);step(4999);assert(saved().saver==2);
   LedPower::idle.activity(fake_millis);step(4999);assert(saved().saver==2);
   notesHeld=true;step(6000);assert(saved().saver==2);notesHeld=false;
   LedPower::idle.activity(fake_millis);step(4999);assert(saved().saver==2);
   {const auto before=fake_fs_writes;step(1);assert(saved()==s&&fake_fs_writes==before+1);step(60000);assert(fake_fs_writes==before+1);}
   // Sync's calibration page holds the lab open, and with it the window. A
   // choice made there is written at once; a key capture still holds it back.
   s.saver=1;PowerControl::setSettings(s);labOpen=true;step(12000);assert(saved().saver==3);
   capturing=true;assert(!PowerControl::saveLabChoice()&&saved().saver==3);capturing=false;
   assert(PowerControl::saveLabChoice()&&saved()==s);
   // One left pending there is written after the page closes.
   s.saver=2;PowerControl::setSettings(s);step(12000);step(60000);assert(saved().saver==1);
   labOpen=false;LedPower::idle.activity(fake_millis);step(4999);assert(saved().saver==1);step(1);assert(saved()==s);
   // A failed write is not tried again until the next edit.
   s.saver=3;PowerControl::setSettings(s);storageBusy=true;step(10000);storageBusy=false;
   LittleFS.failRenameDestination=settingsPath;{const auto before=fake_fs_writes;step(60000);step(60000);LittleFS.failRenameDestination.clear();step(60000);
    assert(saved().saver==2&&fake_fs_writes<=before+1);}
   s.saver=2;PowerControl::setSettings(s);
   // The renderer may be live, but held keys postpone USB maintenance.
   assert(held&&midiEnabled);
   // MIDI In starts with its settings; without a saved tuning it has the default one.
   assert(midiInConfigured&&midiInSettings.input[MidiIn::Jack].use==MidiIn::Config::Synth);
   step(30000);synthLive=true;s.sleep=0;PowerControl::setSettings(s);step(4999);assert(saved().sleep==LedPower::kDefaultSleepChoice);
   notesHeld=true;step(1);assert(saved().sleep==LedPower::kDefaultSleepChoice);
   SketchbookFake::playing=1;
   notesHeld=false;step(1);assert(saved().sleep==LedPower::kDefaultSleepChoice);
   SketchbookFake::playing=0;
   notesHeld=false;step(1);assert(saved()==s&&PowerControl::settingsStored());synthLive=false;
   // The power-off hold flushes a fresh edit at once, before releasing power.
   step(30000);s.chargeLimit=2;PowerControl::setSettings(s);
   fake_gpio_value[kPinUsbCurrentOut1]=true;step(5000);step(6000);assert(saved().chargeLimit!=2);
   fake_gpio_value[kPinPowerButton]=true;step(1);step(2000);assert(held && saved()!=s);
   assert(PowerControl::notice().kind==Notice::PowerOff);
   finishOff();assert(!held&&saved()==s && PowerControl::notice().kind==Notice::PowerOff);
   step(2000);assert(!held&&PowerControl::notice().kind==Notice::PowerOff);
   fake_gpio_value[kPinPowerButton]=false;step(10);
   PowerControl::setSettings({});PowerControl::saveSettings();}
  LittleFS.files.clear();PowerControl::begin();
  const auto feed=[](int pct,bool confirmed=false){BatteryStatus::cache.accept(BatteryStatus::encode(pct<0?BatteryStatus::kUnknown:unsigned(pct),true,false)|(confirmed?BatteryStatus::kDepleted:0),fake_millis);};

  // An 80% limit withholds the USB grant at 80% and resumes at 77%.
  fake_gpio_value[kPinPowerButton]=false;fake_gpio_value[kPinUsbCurrentOut1]=false;fake_gpio_value[kPinUsbCurrentOut2]=true;
  latchedMa=0;
  lights=false;fake_millis+=5000;PowerControl::begin();PowerControl::startUsbCharging();
  {Settings s;s.chargeLimit=0;PowerControl::setSettings(s);}
  feed(79);step(1300);lights=false;step(1);assert(grantMa()==1330&&!PowerControl::chargeHeld());
  feed(80);step(1);assert(grantMa()==0&&PowerControl::chargeHeld());
  feed(78);step(1);assert(grantMa()==0);
  feed(77);step(1);assert(grantMa()==1330&&!PowerControl::chargeHeld());
  // A short gauge dropout keeps the hold; a removed cell releases it for recovery.
  feed(85);step(1);assert(grantMa()==0);
  step(6000);assert(grantMa()==0&&PowerControl::chargeHeld());
  step(4000);assert(grantMa()==1330&&!PowerControl::chargeHeld());
  // 100% leaves termination to the charger.
  feed(99);step(1);assert(grantMa()==0);
  PowerControl::setSettings({});step(1);assert(grantMa()==1330);
  feed(100);step(1);assert(grantMa()==1330);

  // Power saver on battery fades the lights once; USB restores them.
  const auto batteryOn=[&](){
    fake_gpio_value[kPinUsbCurrentOut1]=true;fake_gpio_value[kPinUsbCurrentOut2]=true;lights=false;
    fake_millis+=10;PowerControl::begin();PowerControl::setSleepMinutes(0);
    fake_gpio_value[kPinPowerButton]=true;step(1);step(500);fake_gpio_value[kPinPowerButton]=false;step(10);
    assert(held&&lights);feed(60);step(2000); // Two seconds of H/H confirm battery.
  };
  batteryOn();
  unsigned fades=ledFades;const uint8_t serial=PowerControl::notice().serial;
  feed(16);step(10);assert(lights&&ledFades==fades&&PowerControl::notice().kind==Notice::None);
  // Ten points above the saver, a one-time warning card; the lights stay on.
  feed(15);step(10);assert(lights&&ledFades==fades&&PowerControl::notice().kind==Notice::Warning&&PowerControl::notice().serial==uint8_t(serial+1));
  feed(6);step(10);assert(PowerControl::notice().kind==Notice::Warning&&PowerControl::notice().serial==uint8_t(serial+1));
  feed(5);step(10);assert(ledFades==fades+1&&PowerControl::notice().kind==Notice::Saver&&PowerControl::notice().serial==uint8_t(serial+2));
  lights=ledFading=false; // The LED fade finished and switched power off.
  feed(4);step(10);feed(7);step(10);assert(ledFades==fades+1&&!lights&&PowerControl::notice().kind==Notice::Saver);
  feed(8);step(10);assert(lights&&PowerControl::notice().kind==Notice::None); // Three points above ends it.
  feed(5);step(10);assert(ledFades==fades+2&&PowerControl::notice().kind==Notice::Saver);
  lights=ledFading=false;
  fake_gpio_value[kPinUsbCurrentOut1]=false;step(10);assert(lights&&held&&PowerControl::notice().kind==Notice::None);
  // Lights the player turns back on, then off, stay as they chose.
  batteryOn();fades=ledFades;feed(5);step(10);assert(ledFades==fades+1);lights=ledFading=false;
  lights=true;step(10);lights=false;step(10);
  fake_gpio_value[kPinUsbCurrentOut1]=false;step(10);assert(!lights);
  // Raising or clearing the level applies at once.
  batteryOn();fades=ledFades;feed(12);step(10);assert(ledFades==fades&&PowerControl::notice().kind==Notice::Warning);
  {Settings s;s.saver=3;PowerControl::setSettings(s);}step(10);assert(ledFades==fades+1&&PowerControl::notice().kind==Notice::Saver);
  lights=ledFading=false;
  {Settings s;s.saver=0;PowerControl::setSettings(s);}step(10);assert(lights&&PowerControl::notice().kind==Notice::None);
  feed(1);step(10);assert(ledFades==fades+1);
  PowerControl::setSettings({});
  // The warning re-arms three points above its level; with saver Off it comes at 10%.
  batteryOn();{const auto at=PowerControl::notice().serial;
   feed(15);step(10);feed(17);step(10);feed(15);step(10);assert(PowerControl::notice().serial==uint8_t(at+1));
   feed(18);step(10);assert(PowerControl::notice().kind==Notice::None);feed(14);step(10);assert(PowerControl::notice().serial==uint8_t(at+2));
   batteryOn();{Settings off;off.saver=0;PowerControl::setSettings(off);}
   feed(11);step(10);assert(PowerControl::notice().kind==Notice::None);feed(10);step(10);assert(PowerControl::notice().kind==Notice::Warning&&!ledFading);
   fake_gpio_value[kPinUsbCurrentOut1]=false;step(10);assert(PowerControl::notice().kind==Notice::None);}
  PowerControl::setSettings({});

  // A depleted cell: five seconds of empty readings, then a four-second shutdown.
  batteryOn();fades=ledFades;fadeMs=0;
  feed(3);step(10);assert(PowerControl::notice().kind==Notice::Saver);lights=ledFading=false;
  feed(0);step(1);step(20);feed(0);step(4980);
  assert(PowerControl::notice().kind!=Notice::Shutdown&&!fadeMs);
  feed(2,true);step(1);assert(PowerControl::notice().kind==Notice::Shutdown&&fadeMs==BatteryPolicy::kShutdownFadeMs);
  const uint32_t shutdownAt=fake_millis;const unsigned resetsBefore=audioResets;
  feed(0);step(BatteryPolicy::kShutdownMs-1);assert(held&&audioResets==resetsBefore);
  step(1);assert(!held&&!lights&&audioResets==resetsBefore+1&&!fadeMs);
  // The panel stays black while the rails decay, button held or not.
  assert(PowerControl::notice().kind==Notice::PowerOff);
  assert(fake_millis-shutdownAt==BatteryPolicy::kShutdownMs);
  // Unknown readings never count as empty.
  batteryOn();for(unsigned t=0;t<8;++t){feed(-1);step(1000);}assert(held&&PowerControl::notice().kind!=Notice::Shutdown);
  // USB cancels a shutdown, restoring sound and the lights it faded.
  batteryOn();{Settings off;off.saver=0;PowerControl::setSettings(off);} // Saver off: lights stay on until shutdown.
  feed(0,true);step(10);
  assert(PowerControl::notice().kind==Notice::Shutdown&&fadeMs&&ledFading);
  fake_gpio_value[kPinUsbCurrentOut1]=false;step(10);
  assert(held&&lights&&!fadeMs&&PowerControl::notice().kind==Notice::None);
  // USB cancels an idle shutdown, but an explicit button shutdown continues on USB.
  batteryOn();PowerControl::setSleepMinutes(1);step(60000);
  assert(PowerControl::notice().kind==Notice::PowerOff);
  fake_gpio_value[kPinUsbCurrentOut1]=false;step(100);step(BatteryPolicy::kPowerOffMs);
  assert(held&&lights&&!fadeMs&&PowerControl::notice().kind==Notice::None);
  fake_gpio_value[kPinPowerButton]=true;step(1);step(2000);assert(held&&fadeMs);
  // Releasing and holding again during the animation cancels it without resetting audio.
  const auto resetsAtCancel=audioResets;
  fake_gpio_value[kPinPowerButton]=false;step(1);step(30);
  fake_gpio_value[kPinPowerButton]=true;step(1);step(500);step(1500);
  assert(held&&lights&&!fadeMs&&audioResets==resetsAtCancel);
  PowerControl::setSettings({});
  // On battery, a held power button shows its progress until the off threshold
  // locks in; releasing first cancels it, and USB shows no hold screen.
  batteryOn();
  {const uint32_t start=fake_millis;fake_gpio_value[kPinPowerButton]=true;step(1);
   step(PowerControl::kPowerHoldShowMs-2);assert(PowerControl::notice().kind==Notice::None);
   step(2);{const auto n=PowerControl::notice();assert(n.kind==Notice::PowerHold&&n.since==start+1+PowerControl::kPowerHoldShowMs);}
   fake_gpio_value[kPinPowerButton]=false;step(10);assert(PowerControl::notice().kind==Notice::None&&held&&lights);
   step(100);fake_gpio_value[kPinPowerButton]=true;step(1);const uint32_t edge=fake_millis;
   step(PowerControl::kPowerHoldShowMs+10);assert(PowerControl::notice().kind==Notice::PowerHold);
   fake_millis=edge+PowerButtonTiming::kOffHoldMs-1;PowerControl::service();assert(PowerControl::notice().kind==Notice::PowerHold&&!fadeMs);
   step(1);{const auto n=PowerControl::notice();assert(n.kind==Notice::PowerOff&&n.locked&&n.since==fake_millis&&fadeMs&&held);}
   finishOff();assert(!held&&PowerControl::notice().kind==Notice::PowerOff);
   fake_gpio_value[kPinPowerButton]=false;step(10);assert(PowerControl::notice().kind==Notice::PowerOff);
   // A returning USB supply clears the black screen.
   fake_gpio_value[kPinUsbCurrentOut1]=false;step(10);assert(PowerControl::notice().kind==Notice::None);step(50);}
  {fake_gpio_value[kPinPowerButton]=true;step(1);step(500);fake_gpio_value[kPinPowerButton]=false;step(10);assert(held);
   fake_gpio_value[kPinPowerButton]=true;step(1);step(1500);assert(PowerControl::notice().kind==Notice::None);
   fake_gpio_value[kPinPowerButton]=false;step(10);}
  // Idle sleep on battery keeps its caption: not locked.
  batteryOn();PowerControl::setSleepMinutes(1);step(60000);
  {const auto n=PowerControl::notice();assert(n.kind==Notice::PowerOff&&!n.locked);}
  finishOff();PowerControl::setSettings({});
  // USB current detection can settle after the scheduler starts.
  fake_gpio_value[kPinUsbCurrentOut1]=true;fake_gpio_value[kPinUsbCurrentOut2]=true;
  fake_gpio_value[kPinPowerButton]=false;PowerControl::begin();step(1);
  const auto recalls=restoredSounds;
  assert(!held&&!lights&&grantMa()==0);
  fake_gpio_value[kPinUsbCurrentOut1]=fake_gpio_value[kPinUsbCurrentOut2]=false;
  ListeningLevels::link.accept(ListeningLevels::link.restore);
  step(1);assert(held&&lights&&restoredSounds==recalls+1);
  step(1500);assert(restoredSounds==recalls+1);
  // Losing charge quickly on USB: a settled supply, a sustained rate and two
  // points of real loss stop charging and bring the warning until USB goes.
  {
    using BatteryPolicy::DrainWatch;
    struct Run {
      DrainWatch watch;uint32_t now=0xfff00000u;double level=80;unsigned cards=0,grant=1000;bool usb=true,charging=false,known=true;
      void go(uint32_t seconds,double rate){for(uint32_t i=0;i<seconds;++i){now+=1000;level+=rate/3600;cards+=watch.update(usb,int(level+.5),known,int(rate*10),charging,grant,now);}}
      void gone(uint32_t seconds){for(uint32_t i=0;i<seconds;++i){now+=1000;cards+=watch.update(usb,-1,false,0,false,grant,now);}}
    };
    {Run r;r.go(7200,-3.3);assert(!r.cards);}                 // Board A, held at its limit: 3.3 %/hr.
    {Run r;r.charging=true;r.go(7200,30);r.go(7200,-.8);assert(!r.cards);}
    {Run r;r.go(299,-30);assert(!r.cards);r.go(400,-30);assert(r.cards==1&&r.watch.active());
     r.go(600,-30);assert(r.cards==2);                        // Reminder.
     r.go(3600,0);assert(r.watch.active());                   // Holding still with charging off is no recovery.
     r.usb=false;r.go(1,0);assert(!r.watch.active());}
    {Run r;r.charging=true;r.go(1500,-3);assert(!r.cards);r.go(600,-3);assert(r.cards==1);} // Charging: a slower loss counts.
    // The gauge falls for a while after charging stops or slows.
    {Run r;r.charging=true;r.go(1000,20);r.charging=false;r.go(290,-40);r.go(600,-1);assert(!r.cards);}
    {Run r;r.charging=true;r.go(1000,20);r.grant=400;r.go(290,-40);r.go(600,5);assert(!r.cards);}
    // A short burst, an unknown rate and a battery on its own never warn.
    {Run r;r.go(400,0);r.go(60,-40);r.go(60,0);r.go(60,-40);assert(!r.cards);}
    {Run r;r.known=false;r.go(3600,-30);assert(!r.cards);}
    {Run r;r.usb=false;r.go(3600,-30);assert(!r.cards);r.usb=true;r.go(299,-30);assert(!r.cards);}
    // Swapping in a battery with less charge is not a loss. A fault outlasts a gauge gap: the pack may have tripped.
    {Run r;r.go(400,-6);r.gone(11);r.level=40;r.go(200,-6);assert(!r.cards);}
    {Run r;r.go(900,-30);assert(r.watch.active());r.gone(60);assert(r.watch.active());}
  }
  // Through PowerControl, running and then in USB standby.
  for(const bool standby:{false,true}){
    fake_gpio_value[kPinUsbCurrentOut1]=false;fake_gpio_value[kPinUsbCurrentOut2]=true;fake_gpio_value[kPinPowerButton]=false;
    PowerControl::setSettings({});PowerControl::setSleepMinutes(0);step(1);
    if(standby){fake_gpio_value[kPinPowerButton]=true;step(1);step(2000);step(BatteryPolicy::kPowerOffMs);fake_gpio_value[kPinPowerButton]=false;step(10);assert(!held);}
    const auto drop=[&](unsigned seconds,double& level,double rate){
      for(unsigned i=0;i<seconds;++i){level+=rate/3600;
        BatteryStatus::cache.accept(BatteryStatus::encode(unsigned(level+.5),true,true),fake_millis,int16_t(rate/.208));step(1000);}};
    double level=70;PowerControl::startUsbCharging();drop(2,level,0);assert(grantMa());const auto at=PowerControl::notice().serial;
    drop(330,level,-30);assert(grantMa());drop(240,level,-30);
    assert(PowerControl::notice().kind==Notice::Drain&&PowerControl::notice().serial==uint8_t(at+1)&&grantMa()==0);
    // Charging stays off while plugged in, even once the cell holds still or is asked to charge.
    drop(120,level,0);PowerControl::startUsbCharging();drop(5,level,0);assert(grantMa()==0&&PowerControl::notice().kind==Notice::Drain);
    // Unplugging hands over to the battery's own warnings.
    {fake_gpio_value[kPinUsbCurrentOut1]=fake_gpio_value[kPinUsbCurrentOut2]=true;drop(3,level,-30);assert(PowerControl::notice().kind==Notice::None);
      fake_gpio_value[kPinUsbCurrentOut1]=false;step(1);drop(3,level,0);assert(grantMa()&&PowerControl::notice().kind==Notice::None);}
  }
  std::cout << "Power control: USB cold start, startup recall, animation, standby, charging, shutdown and battery saver passed\n";
}
