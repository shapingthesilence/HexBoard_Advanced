// The player's profiles (src/app/profiles.cpp): what a save keeps, how a load
// brings it back once the sound and content have arrived, and its files. Fakes
// stand in for the synth, the content library and the setup loader.
#include <cassert>
#include <cstring>
#include <string>
#include <Arduino.h>
#include <LittleFS.h>
#include "../src/app/profiles.cpp"

namespace {
SynthOutput::SoundChoice preset{5,1};std::string patch="edited sound";uint32_t signature=77;
bool on=true,glide=false,held=false,audition=false,flash=true,keepable=true,applying=false,arpWaiting=false,setupReady=true;
unsigned stops=0,keeps=0,pedalSaves=0,ratiosChosen=0;const char* keepResult="",*setupNotice="";
SynthOutput::IdeaSounds source;SketchSetup::Want request,kept;
WebControl::Setup content;Arpeggio::Config arp;Performance::Metronome click;
bool jiOn=false,jiOwn=false,usbOn=true,trsOn=true;DynamicTuning::SoundSettings jiSound;uint8_t ratios=5;
PerformanceControls::State pedals;UserSettings::Values values;
}
namespace SynthOutput {
bool pending(){return false;}bool active(){return on;}void requestStop(){on=false;++stops;}bool auditionHeld(){return audition;}
MusicalSpi::Instrument selectedInstrument(){return MusicalSpi::Instrument::Wavetable;}
SoundChoice selectedPreset(){return preset;}bool glideChanged(){return ::glide;}uint32_t soundSignature(){return signature;}
const char* selectedPresetName(){return preset?"Glass Harmonica":"";}const char* loadedPresetName(){return "Glass Harmonica";}
std::unique_ptr<uint8_t[]> captureSound(unsigned& n){n=unsigned(patch.size());if(!n)return {};std::unique_ptr<uint8_t[]> b(new uint8_t[n]);memcpy(b.get(),patch.data(),n);return b;}
void setProfileSounds(const IdeaSounds& s){source=s;}
}
namespace SketchSetup {
Want& want(){return request;}bool keepable(uint32_t){return ::keepable;}
const char* keep(uint32_t){++keeps;kept=request;return keepResult;}
const char* takeNotice(){const char* n=setupNotice;setupNotice="";return n;}
}
namespace WebControl {
bool activeSetup(Setup& out){out=content;return setupReady;}bool contentApplying(){return applying;}
const char* activeContentName(unsigned c){return c==1?"Bosanquet":c==2?"31 EDO":"Major";}
bool chooseRatios(uint8_t r){++ratiosChosen;::ratios=r;return true;}
}
namespace DeviceMenu {bool pendingPresetPerformance(Arpeggio::Config&){return arpWaiting;}}
namespace Performance {
const Arpeggio::Config& config(){return arp;}Arpeggio::Status status(){return {};}Metronome metronome(){return click;}
bool configure(const Arpeggio::Config& c){arp=c;return true;}bool configureMetronome(Metronome m){click=m;return true;}
}
namespace DynamicTuning {
bool enabled(){return ::jiOn;}void configure(bool v){::jiOn=v;}uint8_t ratios(){return ::ratios;}
const SoundSettings& sound(){return jiSound;}void setSound(const SoundSettings& s){jiSound=s;}void useOwn(bool mine,const SoundSettings&){jiOwn=mine;}
}
namespace MidiOutput {bool anyHeld(){return held;}void setUsb(bool v){usbOn=v;}void setTrs(bool v){trsOn=v;}}
namespace PerformanceControls {
const State& state(){return pedals;}bool configure(const Config& c){pedals.config=c;return true;}void useForGlide(bool v){pedals.forGlide=v;}bool save(){++pedalSaves;return true;}
}
namespace PowerControl {bool flashAvailable(){return flash;}bool storageAvailable(){return flash;}}
namespace UserSettings {
const Values& get(){return values;}void set(uint8_t Values::*f,uint8_t v){values.*f=v;}
void rememberJi(const DynamicTuning::SoundSettings& s){values.jiMine=s;}void rememberArp(const Arpeggio::Config&){}
}
namespace {
std::string own(unsigned index){
  uint8_t engine=0;const uint16_t id=uint16_t(SynthOutput::kProfileSounds+index);const unsigned n=source.size(id,engine);std::string out(n,0);
  if(n){assert(engine==uint8_t(MusicalSpi::Instrument::Wavetable));assert(source.read(id,0,reinterpret_cast<uint8_t*>(&out[0]),n));uint8_t past;assert(!source.read(id,n,&past,1));}
  return out;
}
bool said(const char* text){return !strcmp(Profiles::takeNotice(),text);}
}
int main(){
  Profiles::begin();for(unsigned i=0;i<Profiles::kCount;++i)assert(!Profiles::info(i).used);
  assert(*Profiles::load(0)&&*Profiles::clear(0)&&*Profiles::rename(0,"A")&&*Profiles::save(8));

  // Everything a profile keeps, with a preset.
  content.tuning[0]=31;content.layout[0]=7;content.scale[0]=9;content.key=4;content.color=3;content.lock=true;content.transpose=-265;
  arp.values[Arpeggio::Enabled]=1;arp.values[Arpeggio::Bpm10]=903;arp.steps[3].velocity=55;click.beats=7;click.level=33;
  jiOn=values.dynamicJi=true;jiSound.purity=40;values.jiOwn=1;values.jiMine.purity=70;ratios=7;
  values.usbMidi=0;values.trsMidiOff=1;values.glidePedal=1;pedals.config={PerformanceControls::Expression,true,200,3000};
  held=true;assert(!*Profiles::save(0));held=false; // Keys held do not stop a save.
  const auto& first=Profiles::info(0);
  assert(first.used&&!strcmp(first.name,"Glass Har 31 EDO")&&!strcmp(first.sound,"Glass Harmonica")&&!strcmp(first.layout,"Bosanquet")&&Profiles::current()==1&&!values.profileSound&&own(0).empty());

  // An unsaved sound travels with its profile.
  preset={};values.usbMidi=1;arp.values[Arpeggio::Enabled]=0;assert(!*Profiles::save(3)&&own(3)==patch&&values.profileSound==4&&Profiles::current()==4);
  // The same preset with other glide is a sound of its own too.
  preset={5,1};glide=true;assert(!*Profiles::save(4)&&own(4)==patch);glide=false;

  // A load asks for the sound and content, waits for both and for the sound's
  // own arpeggiator, then puts the rest back.
  arp=Arpeggio::Config{};click={};jiOn=false;jiSound={};values=UserSettings::Values{};pedals={};ratios=5;usbOn=trsOn=true;
  held=true;assert(*Profiles::load(0));held=false;audition=true;assert(*Profiles::load(0));audition=false;keepable=false;assert(*Profiles::load(0)&&!keeps);keepable=true;
  assert(!*Profiles::load(0)&&keeps==1&&Profiles::loading()&&kept.sound==preset&&kept.hasContent&&kept.content.tuning[0]==31&&kept.content.layout[0]==7&&kept.content.scale[0]==9&&
         kept.content.key==4&&kept.content.color==3&&kept.content.lock&&kept.content.transpose==-265);
  assert(*Profiles::load(3)&&*Profiles::save(3)&&*Profiles::clear(0));
  applying=true;Profiles::service(fake_millis);applying=false;arpWaiting=true;Profiles::service(fake_millis);arpWaiting=false;keepable=false;Profiles::service(fake_millis);keepable=true;held=true;Profiles::service(fake_millis);held=false;
  assert(Profiles::loading()&&!arp.values[Arpeggio::Enabled]&&!jiOn);
  Profiles::service(fake_millis);assert(!Profiles::loading()&&said("Profile loaded")&&said(""));
  assert(arp.values[Arpeggio::Enabled]&&arp.values[Arpeggio::Bpm10]==903&&arp.steps[3].velocity==55&&click.beats==7&&click.level==33&&values.metronomeBeats==7);
  assert(jiOn&&jiOwn&&jiSound.purity==40&&values.jiMine.purity==70&&values.jiOwn&&values.dynamicJi&&ratios==7&&ratiosChosen==1);
  assert(!usbOn&&!trsOn&&!values.usbMidi&&values.trsMidiOff&&values.glidePedal&&pedals.forGlide&&pedals.config.pedal==PerformanceControls::Expression&&pedals.config.invert&&pedals.config.minimum==200&&pedals.config.maximum==3000&&pedalSaves==1);
  assert(Profiles::current()==1&&!values.profileSound);

  // Its own sound is asked for by the profile's id, and starts the board later.
  assert(!*Profiles::load(3)&&kept.sound.medium==SynthOutput::kIdeaSound&&kept.sound.slot==SynthOutput::kProfileSounds+3&&kept.patch.signature==signature&&kept.patch.engine==uint8_t(MusicalSpi::Instrument::Wavetable));
  Profiles::service(fake_millis);assert(values.profileSound==4&&Profiles::current()==4&&usbOn&&!arp.values[Arpeggio::Enabled]&&said("Profile loaded"));
  // A sound that cannot load says so, and leaves the starting sound alone.
  assert(!*Profiles::load(4));setupNotice="Preset not found";Profiles::service(fake_millis);assert(said("Preset not found")&&values.profileSound==4&&Profiles::current()==5);
  // One that never arrives gives up without changing the rest.
  assert(!*Profiles::load(0));applying=true;fake_millis+=30000;Profiles::service(fake_millis);applying=false;assert(!Profiles::loading()&&said("Load timed out")&&Profiles::current()==5&&!arp.values[Arpeggio::Enabled]);

  // Names: the player's stays when the place is saved again; the sound stays through a rename.
  assert(*Profiles::rename(3,"")&&*Profiles::rename(3," A")&&*Profiles::rename(3,"Seventeen letters"));
  assert(!*Profiles::rename(3,"Set closer")&&own(3)==patch&&!strcmp(Profiles::info(3).name,"Set closer"));
  preset={};patch="another sound, longer than a chunk of thirty-two bytes";assert(!*Profiles::save(3)&&!strcmp(Profiles::info(3).name,"Set closer")&&own(3)==patch);
  // Saved with the synth off: no sound, and loading it stops the synth.
  on=false;assert(!*Profiles::save(6)&&own(6).empty()&&!strcmp(Profiles::info(6).sound,"Synth off"));
  on=true;keepResult="Sound was edited";assert(!*Profiles::load(6)&&!kept.sound&&stops==1);Profiles::service(fake_millis);assert(said("Profile loaded"));keepResult="";on=true;

  // A restart reads the same profiles; damage costs only the damaged one.
  Profiles::begin();assert(Profiles::info(0).used&&!strcmp(Profiles::info(3).name,"Set closer")&&own(3)==patch&&!Profiles::info(1).used);
  auto& file=LittleFS.files.at("/profile-1.hpf");const auto whole=file;file[60]^=1;Profiles::begin();assert(!Profiles::info(0).used&&Profiles::info(3).used&&*Profiles::load(0));
  // Newer firmware's longer record loads the part this one knows.
  file=whole;{const uint32_t more=0x5a5a5a5a;file.insert(file.end(),reinterpret_cast<const uint8_t*>(&more),reinterpret_cast<const uint8_t*>(&more)+4);
    const uint16_t bytes=uint16_t(file.size()-16);memcpy(&file[6],&bytes,2);const uint32_t crc=~StartupPatch::checksum(&file[16],bytes);memcpy(&file[12],&crc,4);}
  Profiles::begin();assert(Profiles::info(0).used&&!*Profiles::load(0));Profiles::service(fake_millis);assert(arp.values[Arpeggio::Bpm10]==903);
  // A save that fails leaves what was there; storage in use refuses.
  LittleFS.failRenameDestination="/profile-4.hpf";patch="lost";assert(*Profiles::save(3)&&own(3)!=patch&&!LittleFS.files.count("/profile.tmp"));LittleFS.failRenameDestination.clear();
  flash=false;assert(*Profiles::save(1)&&*Profiles::clear(3)&&*Profiles::rename(3,"B"));flash=true;
  // Clearing the profile whose sound starts the board forgets both.
  values.profile=values.profileSound=4;assert(!*Profiles::clear(3)&&!Profiles::info(3).used&&!values.profile&&!values.profileSound&&!LittleFS.files.count("/profile-4.hpf"));
}
