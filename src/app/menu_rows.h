// The menu's settings pages, included once by device_menu.cpp.
//
// To add a setting, add one line to its page: its name, what it shows and what
// a flick does. The row count, scrolling, drawing, editing and footer follow.
// To add a page, write its rows, add it to kPages and open it from a row (or
// the quick menu). Then describe it in manual/*.md.
//
// Lists of content, sounds and ideas, the sound editor and the calibration
// screens draw themselves.
namespace DeviceMenu { void beginFirmwareUpdate(uint32_t now);bool restoreDefaults(); }
namespace {
using MenuNavigation::Kind;using MenuNavigation::Page;
// What a row shows beside its name: text, or a number with its unit; and, when
// low and high differ, where it stands on a meter.
struct Shown { const char* text=nullptr;uint32_t number=0;const char* unit="";uint32_t at=0,low=0,high=0; };
struct Row {
  const char* name;
  Kind kind;
  const char* verb;                   // What the footer says a right flick does.
  Shown (*shows)()=nullptr;           // Null: the name alone.
  bool (*on)()=nullptr;               // Switch: its state.
  void (*act)()=nullptr;              // Switch and Action: a right flick.
  void (*change)(int delta)=nullptr;  // Value: up or down while editing.
  Page opens=Page::Performance;       // Action without act: the page it opens.
  bool (*offered)()=nullptr;          // Null: always there. A row that is not leaves no gap.
};
constexpr Row toggle(const char* name,bool (*on)(),void (*flip)()){return {name,Kind::Switch,"Toggle \x1a",nullptr,on,flip};}
constexpr Row value(const char* name,Shown (*shows)(),void (*change)(int)){return {name,Kind::Value,"Edit \x1a",shows,nullptr,nullptr,change};}
constexpr Row when(bool (*offered)(),Row row){row.offered=offered;return row;}
constexpr Row action(const char* name,const char* verb,void (*act)(),Shown (*shows)()=nullptr){return {name,Kind::Action,verb,shows,nullptr,act};}
constexpr Row opens(const char* name,Page page){return {name,Kind::Action,"Enter \x1a",nullptr,nullptr,nullptr,nullptr,page};}

Shown number(uint32_t n,const char* unit=""){return {nullptr,n,unit};}
Shown meter(uint32_t n,const char* unit,uint32_t low,uint32_t high){return {nullptr,n,unit,n,low,high};}
Shown percent(uint32_t n,uint32_t low=0,uint32_t high=100){return meter(n,"%",low,high);}
Shown formatted(const char* format,int n){static char text[24];snprintf(text,sizeof(text),format,n);return {text};}  // Drawn before the next.
void say(const char* text){busyNotice=text;noticeUntil=millis()+1500;}
// The tempo: the player's, or the clock's while an input sends the one to follow.
Shown tempo(){
  const auto source=MidiIn::clockSource();
  if(source!=MidiIn::Ports)return formatted(source==MidiIn::Jack?"%d Jack":"%d USB",(Performance::status().bpm10+5)/10);
  const auto v=Performance::config().values[Arpeggio::Bpm10];return {nullptr,uint32_t(v/10)," BPM",uint32_t(v),400,2400};
}
// One change to the player's saved settings, or to the settings a page edits.
using Preferences = UserSettings::Values;
template<class F> void editPower(F edit){auto v=PowerControl::settings();edit(v);PowerControl::setSettings(v);}
template<class F> void editPedal(F edit){auto v=PerformanceControls::state().config;edit(v);if(!PerformanceControls::configure(v))pedalNotice="Move pedal farther";}
void useJi(bool own){UserSettings::set(&Preferences::jiOwn,own);DynamicTuning::useOwn(own,UserSettings::get().jiMine);}
// Dynamic JI's settings in use: the player's own, or the playing sound's.
template<class F> void editJi(F edit){
  if(DynamicTuning::own()){auto mine=UserSettings::get().jiMine;edit(mine);UserSettings::rememberJi(mine);useJi(true);return;}
  auto v=DynamicTuning::sound();edit(v);DynamicTuning::setSound(v);
}
template<class F> void editExpression(F edit){if(MidiOutput::anyHeld()){refuse(millis(),true);return;}auto v=ThresholdStrike::config();edit(v);ThresholdStrike::configure(v);}
template<class F> void editMetronome(F edit){auto v=Performance::metronome();edit(v);if(Performance::configureMetronome(v)){UserSettings::set(&Preferences::metronomeBeats,v.beats);UserSettings::set(&Preferences::metronomeLevel,v.level);}}
void changeArp(unsigned id,int delta,unsigned step,unsigned low,unsigned high){
  auto c=Performance::config();const auto was=c.values[id];c.values[id]=adjust(was,delta,step,low,high);
  if(c.values[id]==was)return;
  if(Performance::configure(c))UserSettings::rememberArp(c);else refuse(millis(),true);
}

void changeTempo(int delta,unsigned step){if(MidiIn::clockSource()!=MidiIn::Ports)say("The clock sets it");else changeArp(Arpeggio::Bpm10,delta,step,400,2400);}
template<class F> void editMidiIn(F edit){auto v=MidiIn::config();edit(v);MidiIn::configure(v);UserSettings::rememberMidiIn(v);}
// Whose tempo the arpeggiator, metronome and synced effects keep: the player's, for every sound.
const char* const clocks[]={"Auto","Jack","USB","Internal"};
constexpr Row kClockRow=value("Clock",[]{return Shown{clocks[MidiIn::config().clock]};},[](int d){editMidiIn([&](auto& c){c.clock=uint8_t(adjust(c.clock,d,1,0,MidiIn::Config::Clocks-1));});});

// ---- Synth ----
// Right on Edit sound with nothing playing starts the stopped LunaWave or
// SkyBow sound again and opens the editor on it once it plays. With neither to
// start, it offers a new one. EmberTape's instruments are not edited here.
void editSound(){
  presetNotice="";navigation.parent=Page::Synth;navigation.requireCenter();
  if(openEditor(millis()))return;
  pendingMove=0;
  // A board that has never played a sound has none to go back to.
  const auto sound=SynthOutput::selectedInstrument();
  const bool own=editable(sound)&&(SynthOutput::active()||SynthOutput::soundSerial()||UserSettings::get().sound.medium!=UserSettings::Sound::Unset);
  if(SynthOutput::active()&&!SynthOutput::pending())presetNotice=own?"Synth busy. Retry.":"LunaWave, SkyBow only";
  else if(!own&&!SynthOutput::pending()){navigation.page=Page::NewSound;navigation.row=0;pendingMove=1;}
  else if(!SynthOutput::pending()&&SynthOutput::requestStart(sound)){editorAfterStart=true;presetNotice="Starting the synth...";}
  else presetNotice="Synth busy. Retry.";
}
// A plain sound of the chosen synth, whatever plays now and whether or not the
// board holds any presets. What plays is stopped first (serviceNewSound).
template<MusicalSpi::Instrument Engine> void newSound(){
  navigation.requireCenter();
  if(presetJob||newSoundEngine!=MusicalSpi::Instrument::None||SynthOutput::pending()||!presetAvailable(false)){presetNotice="Synth busy. Retry.";return;}
  // An edit that was never saved goes with the sound it was made on.
  if(!newSoundAsked&&SoundEditor::isOpen()&&SoundEditor::edited()&&SynthOutput::soundSignature()!=savedSignature){newSoundAsked=true;presetNotice="Not saved. Right again";return;}
  if(!confirmSoundLoad())return;
  newSoundAsked=false;newSoundEngine=Engine;newSoundAt=millis();editorAfterStart=true;
  presetNotice=Engine==MusicalSpi::Instrument::Physical?"New SkyBow sound...":"New LunaWave sound...";
  closeEditor();
  if(SynthOutput::active())SynthOutput::requestStop();
}
constexpr Row kNewSoundRows[]={
  action("LunaWave","Start \x1a",newSound<MusicalSpi::Instrument::Wavetable>,[]{return Shown{"Wavetable"};}),
  action("SkyBow","Start \x1a",newSound<MusicalSpi::Instrument::Physical>,[]{return Shown{"String"};}),
};
// The offered velocity engines: Threshold Strike and Fixed Velocity.
const char* velocityEngineName(VelocityEngine kind){return kind==VelocityEngine::Fixed?"Fixed":"Threshold";}
constexpr Row kSynthRows[]={
  action("Synth presets","Enter \x1a",[]{presetNotice="";presetSaveMode=false;openSoundBrowser();navigation.parent=Page::Synth;navigation.requireCenter();}),
  // An edit left with a hold is still open: the row says it will carry on.
  action("Edit sound","Enter \x1a",editSound,[]{return Shown{SoundEditor::isOpen()?"Resume":""};}),
  opens("New sound",Page::NewSound),
  action("Save synth preset","Enter \x1a",[]{presetNotice="";openPresetSave();navigation.parent=Page::Synth;navigation.requireCenter();}),
  opens("Arpeggiator",Page::Arpeggiator),
  opens("Glide",Page::Glide),
  opens("Metronome",Page::Metronome),
  // The player's choice, the one Sync's Calibration shows: each sound's own
  // engine, or one engine for every sound. Kept with the player's settings, so
  // it is still chosen after the board has been off.
  value("Velocity",[]{const uint8_t player=ThresholdStrike::engineChoice().player;return Shown{player==ThresholdStrike::kEachSound?"From sound":velocityEngineName(VelocityEngine(player))};},[](int d){
    if(!presetAvailable()){refuse(millis(),true);return;}
    const uint8_t player=ThresholdStrike::engineChoice().player;
    const unsigned at=player==ThresholdStrike::kEachSound?0u:player==uint8_t(VelocityEngine::Fixed)?2u:1u,next=adjust(at,d,1,0,2);
    if(next==at)return;
    const uint8_t choice=next==0?ThresholdStrike::kEachSound:uint8_t(next==2?VelocityEngine::Fixed:VelocityEngine::Threshold);
    ThresholdStrike::choosePlayerEngine(choice);UserSettings::set(&UserSettings::Values::engine,choice);}),
};
const char* presetJobNotice(){return presetNamesLoading(SynthOutput::presetJobState())?"Reading names...":*presetNotice?presetNotice:SynthOutput::offText();}

constexpr Row kMetronomeRows[]={
  toggle("Enabled",[]{return Performance::metronome().enabled;},[]{
    auto c=Performance::metronome();c.enabled=!c.enabled;Performance::configureMetronome(c);
    if(c.enabled&&!SynthOutput::active()&&!SynthOutput::pending())SynthOutput::requestStart(SynthOutput::selectedInstrument());}),
  value("Tempo",tempo,[](int d){changeTempo(d,10);}),
  kClockRow,
  value("Beats / bar",[]{return meter(Performance::metronome().beats,"",1,12);},[](int d){editMetronome([&](auto& c){c.beats=adjust(c.beats,d,1,1,12);});}),
  value("Click level",[]{return percent(Performance::metronome().level,1);},[](int d){editMetronome([&](auto& c){c.level=adjust(c.level,d,5,1,100);});}),
};
void metronomeExtra(){if(Performance::metronome().enabled)numericValue(7,"Beat",Performance::metronomeBeat());}

const char* const arpModes[]={"Up","Down","Up/down","Played","Random","Chord"};
const char* const arpSpeeds[]={"1/4","1/8","1/16","1/32","1/64","1/128"};
constexpr Row kArpeggiatorRows[]={
  toggle("Enabled",[]{return Performance::config().values[Arpeggio::Enabled]!=0;},[]{auto c=Performance::config();c.values[Arpeggio::Enabled]=!c.values[Arpeggio::Enabled];if(!Performance::configure(c))refuse(millis(),true);}),
  toggle("Hold",[]{return Performance::config().values[Arpeggio::Latch]!=0;},[]{auto c=Performance::config();c.values[Arpeggio::Latch]=!c.values[Arpeggio::Latch];if(Performance::configure(c))UserSettings::rememberArp(c);else refuse(millis(),true);}),
  value("Direction",[]{return Shown{arpModes[Performance::config().values[Arpeggio::Mode]]};},[](int d){changeArp(Arpeggio::Mode,d,1,0,5);}),
  value("Speed",[]{return Shown{arpSpeeds[Performance::config().values[Arpeggio::Division]]};},[](int d){changeArp(Arpeggio::Division,d,1,0,5);}),
  value("Note length",[]{return percent(Performance::config().values[Arpeggio::Gate],5);},[](int d){changeArp(Arpeggio::Gate,d,5,5,100);}),
  value("Tempo",tempo,[](int d){changeTempo(d,50);}),
  kClockRow,
};

bool savedInSync(){return SynthOutput::selectedInstrument()==MusicalSpi::Instrument::Sampler;}  // The board saves no sampler instruments; Sync does.

// ---- Glide ----
// The playing sound's: changed freely as it plays, and kept by saving it.
// Times step finely where they are short: milliseconds, up to each limit.
struct TimeStep { uint16_t until,by; };
constexpr TimeStep kGlideSteps[]={{100,5},{200,10},{500,25},{2000,100},{5000,250}};
constexpr uint16_t glideTime(uint16_t ms,int delta){
  if(delta<0){uint16_t last=0;for(uint16_t at=kGlideSteps[0].by;at<ms;at=glideTime(at,1))last=at;return last?last:kGlideSteps[0].by;}
  for(const auto& step:kGlideSteps)if(ms<step.until)return uint16_t((ms/step.by+1)*step.by);
  return kGlideSteps[std::size(kGlideSteps)-1].until;
}
static_assert(glideTime(0,1)==5&&glideTime(100,1)==110&&glideTime(110,-1)==100&&glideTime(5,-1)==5&&glideTime(123,1)==130&&glideTime(123,-1)==120&&glideTime(5000,1)==5000&&glideTime(2000,1)==2250);
void setGlide(const MonoSynth::Config& c){
  switch(SynthOutput::setGlide(c)){
    case SynthOutput::GlideChange::Busy:refuse(millis(),true);break;
    case SynthOutput::GlideChange::Stopped:say("Start the synth first");break;
    case SynthOutput::GlideChange::PolyOnly:say("EmberTape plays Poly");break;
    case SynthOutput::GlideChange::TooHeavy:say("Too heavy for Poly");break;
    case SynthOutput::GlideChange::Done:break;
  }
}
MonoSynth::Config glideNow(){return SynthOutput::glide().offered();}
const char* const glideVoices[]={"Poly","Mono","Legato"};
constexpr Row kGlideRows[]={
  toggle("Enabled",[]{return glideNow().glides();},[]{const auto c=glideNow();setGlide(c.withGlide(!c.glides()));}),
  // Setting a time switches glide on.
  value("Time",[]{const auto c=glideNow();const unsigned ms=c.glideMs;
    static char text[16];if(ms<1000)snprintf(text,sizeof(text),"%u ms%s",ms,c.rate()?"/oct":"");else snprintf(text,sizeof(text),"%u.%02u s%s",ms/1000,ms%1000/10,c.rate()?"/oct":"");return Shown{text};},
    [](int d){const auto c=glideNow();setGlide(c.withTime(glideTime(c.glideMs,d)));}),
  value("Slide from",[]{const auto c=glideNow();return Shown{c.mode()==MonoSynth::Poly&&c.from()==MonoSynth::PolyNearest?"Nearest":"Last note"};},
    [](int d){const auto c=glideNow();if(c.mode()!=MonoSynth::Poly)say("One note: the last");else setGlide(c.withFrom(d>0?MonoSynth::PolyNearest:MonoSynth::PolyLast));}),
  value("When",[]{return Shown{glideNow().always()?"Every note":"Overlap"};},[](int d){auto c=glideNow();c.flags=uint8_t(d>0?c.flags&~16:c.flags|16);setGlide(c);}),
  value("Timing",[]{return Shown{glideNow().rate()?"Per octave":"Fixed"};},[](int d){auto c=glideNow();c.flags=uint8_t(d>0?c.flags|32:c.flags&~32);setGlide(c);}),
  value("Voices",[]{return Shown{glideVoices[glideNow().mode()]};},[](int d){
    const auto c=glideNow();const auto next=c.withMode(MonoSynth::Mode(adjust(c.mode(),d,1,0,2)));if(next==c)return;
    if(keysSounding()){refuse(millis(),true);return;}
    setGlide(next);}),
  // The player's, whatever the sound: their pedal does this instead of its own job.
  toggle("Use pedal",[]{return UserSettings::get().glidePedal!=0;},[]{UserSettings::set(&Preferences::glidePedal,!UserSettings::get().glidePedal);PerformanceControls::useForGlide(UserSettings::get().glidePedal);}),
};
void glideExtra(){
  const auto& pedal=PerformanceControls::state();
  if(pedal.forGlide)textLine(9,!pedal.valid?"Waiting for pedal":pedal.glide?glideNow().glides()?"Pedal down: off":"Pedal down: on":"Hold pedal to switch");
  // Use pedal, the last row, is the player's; the others are the sound's.
  textLine(10,navigation.row==std::size(kGlideRows)-1?"Mine, for any sound":savedInSync()?"Save in Sync to keep":"Saved with the sound");}

// ---- Settings ----
constexpr Row kSettingsRows[]={
  opens("Profiles",Page::Profiles),
  opens("Power",Page::Power),
  opens("MIDI",Page::Midi),
  opens("Expression",Page::Expression),
  opens("Pedal setup",Page::Pedal),
  opens("Stick",Page::Stick),
  toggle("Turn screen",[]{return !UserSettings::get().upright;},[]{UserSettings::set(&Preferences::upright,!UserSettings::get().upright);}),
  // What Performance shows for the notes being played.
  value("Note display",[]{return Shown{NoteDisplay::kModeNames[UserSettings::get().noteDisplay%NoteDisplay::kModes]};},[](int d){UserSettings::set(&Preferences::noteDisplay,uint8_t(adjust(UserSettings::get().noteDisplay,d,1,0,NoteDisplay::kModes-1)));}),
  // How long the keys rest before the next note starts a new Sketchbook idea.
  value("Split sketches",[]{const unsigned at=UserSettings::get().sketchGap;static char text[8];snprintf(text,sizeof(text),"%u.%u s",at/2,at%2*5);
      return Shown{text,0,"",at,UserSettings::kMinSketchGap,UserSettings::kMaxSketchGap};},
    [](int d){UserSettings::set(&Preferences::sketchGap,uint8_t(adjust(UserSettings::get().sketchGap,d,1,UserSettings::kMinSketchGap,UserSettings::kMaxSketchGap)));}),
  opens("Calibrate keys",Page::CalibrateKeys),
  action("Save settings now","Save \x1a",[]{if(!WebControl::saveSettings())refuse(millis());}),
  opens("Restore defaults",Page::RestoreDefaults),
  opens("Scanner diagnostics",Page::Diagnostics),
  // Restarts into the USB bootloader.
  action("Firmware","Update \x1a",[]{if(updateVisible||DeviceCalibration::active())refuse(millis());else DeviceMenu::beginFirmwareUpdate(millis());},[]{return Shown{kFirmwareVersion};}),
  // Read only: the front of the processor's own ID, which USB reports as the
  // serial number. HexBoard Setup files the board and its order under it.
  action("Serial no.","",[]{},[]{static char text[10];const char* id=rp2040.getChipID();snprintf(text,sizeof(text),"%.4s-%.4s",id,id+4);return Shown{text};}),
};

// ---- Calibrate keys ----
void calibrateKeys(DeviceCalibration::Mode mode){if(!DeviceMenu::calibrate(mode))refuse(millis(),true);}
bool keysCalibrated(){if(Calibration::summary().valid_keys)return true;say("Calibrate all first");return false;}
constexpr Row kCalibrateKeysRows[]={
  action("Key range","Look \x1a",[]{if(keysCalibrated())calibrateKeys(DeviceCalibration::Mode::Range);}),
  action("Fix a few keys","Start \x1a",[]{if(keysCalibrated())calibrateKeys(DeviceCalibration::Mode::Few);}),
  action("Calibrate all keys","Start \x1a",[]{calibrateKeys(DeviceCalibration::Mode::All);}),
  // The copy HexBoard Setup saved, or the board's first calibration.
  action("Restore","Open \x1a",[]{if(Calibration::protectedCopy()==Calibration::Protected::None)say("No copy to restore");else calibrateKeys(DeviceCalibration::Mode::Restore);},
    []{const auto copy=Calibration::protectedCopy();return Shown{copy==Calibration::Protected::Factory?"Factory":copy==Calibration::Protected::Original?"Original":"None"};}),
};

// ---- Stick ----
// What the stick does on Performance, a job for each of its two directions,
// under a picture of what the four pushes do now.
template<class F> void editStick(F edit){auto c=UserSettings::get().stick;edit(c);UserSettings::rememberStick(c);PerformanceControls::configureStick(UserSettings::get().stick);}
uint8_t nextJob(uint8_t job,int d){return uint8_t(adjust(job,d,1,StickJobs::Off,StickJobs::kJobs-1));}
constexpr Row kStickRows[]={
  value("Left/right",[]{return Shown{StickJobs::kNames[UserSettings::get().stick.across].name};},[](int d){editStick([&](auto& c){c.across=nextJob(c.across,d);});}),
  value("Up/down",[]{return Shown{StickJobs::kNames[UserSettings::get().stick.upDown].name};},[](int d){editStick([&](auto& c){c.upDown=nextJob(c.upDown,d);});}),
  value("Bend range",[]{const unsigned at=UserSettings::get().stick.bend;static char text[8];static const char* const parts[]={"",".25",".5",".75"};
      snprintf(text,sizeof(text),"%u%s st",at/4,parts[at%4]);return Shown{text,0,"",at,1,StickJobs::kMaxBend};},
    [](int d){editStick([&](auto& c){c.bend=uint8_t(adjust(c.bend,d,1,1,StickJobs::kMaxBend));});}),
  action("Try it","Start \x1a",[]{navigation.page=Page::StickTry;navigation.requireCenter();}),
  // How long the button is held to open the menu, or to leave it for Performance.
  value("Hold time",[]{const unsigned at=UserSettings::get().stickHold,hundredths=at*UserSettings::kStickHoldStepMs/10;static char text[8];snprintf(text,sizeof(text),"%u.%02u s",hundredths/100,hundredths%100);
      return Shown{text,0,"",at,UserSettings::kMinStickHold,UserSettings::kMaxStickHold};},
    [](int d){UserSettings::set(&Preferences::stickHold,uint8_t(adjust(UserSettings::get().stickHold,d,1,UserSettings::kMinStickHold,UserSettings::kMaxStickHold)));navigation.holdMs=UserSettings::stickHoldMs();}),
  value("Menu dead zone",[]{return percent(navigation.deadzone,3,40);},[](int d){navigation.deadzone=adjust(navigation.deadzone,d,1,3,40);rememberJoystick();}),
  action("Calibrate joystick","Start \x1a",[]{if(!DeviceMenu::calibrateJoystick())refuse(millis(),true);}),
};
void stickExtra(){
  const auto& c=UserSettings::get().stick;
  if(c.across!=StickJobs::Modulation&&c.upDown!=StickJobs::Modulation){textLine(8,"No stick modulation");scene.rowColor[8]=0x8410;scene.centerMask|=1u<<8;}
  clearArt();stickPushes(64,101,11,9,0,0);
  auto& art=editorArt;art.box[art.boxes++]={64,104,3,0,0x8410,MenuDisplay::Art::Disc,0};
}

// ---- Profiles ----
// Eight places, then what to do with the one chosen. The rows of the first are
// named by what they hold.
uint8_t profileSlot=0;
enum class ProfileAsk : uint8_t { None, Save, Clear };
ProfileAsk profileAsk=ProfileAsk::None;  // Waiting for a second flick; another row forgets it.
Shown sure(ProfileAsk what){return Shown{profileAsk==what?"Sure? \x1a":""};}
void openProfile(){profileSlot=uint8_t(navigation.row);navigation.page=Page::ProfileSlot;navigation.row=0;navigation.requireCenter();}
constexpr Row kProfilePlace=action("Profile","Open \x1a",openProfile);
constexpr Row kProfilesRows[]={kProfilePlace,kProfilePlace,kProfilePlace,kProfilePlace,kProfilePlace,kProfilePlace,kProfilePlace,kProfilePlace};
static_assert(std::size(kProfilesRows)==Profiles::kCount&&Profiles::kCount<=MenuDisplay::kVisibleOptions,"A row for each profile, all in view");
const char* profileLabel(unsigned row){
  static char text[3+Profiles::kNameBytes];const auto& i=Profiles::info(row);
  snprintf(text,sizeof(text),"%u %s",(row+1)%10,i.used?i.name:"Empty");return text;
}
int profileMarked(){return int(Profiles::current())-1;}
// Nothing here changes a profile but Save here and Clear.
bool profileFree(){if(presetAvailable(false)&&!Profiles::loading())return true;refuse(millis());return false;}
constexpr Row kProfileSlotRows[]={
  action("Load","Load \x1a",[]{if(!profileFree())return;const char* refused=Profiles::load(profileSlot);if(*refused)say(refused);}),
  action("Save here","Save \x1a",[]{
    if(!profileFree())return;
    if(Profiles::info(profileSlot).used&&profileAsk!=ProfileAsk::Save){profileAsk=ProfileAsk::Save;return;}
    profileAsk=ProfileAsk::None;const char* refused=Profiles::save(profileSlot);say(*refused?refused:"Profile saved");},[]{return sure(ProfileAsk::Save);}),
  action("Clear","Clear \x1a",[]{
    if(!profileFree())return;
    if(!Profiles::info(profileSlot).used){say("Nothing saved here");return;}
    if(profileAsk!=ProfileAsk::Clear){profileAsk=ProfileAsk::Clear;return;}
    profileAsk=ProfileAsk::None;const char* refused=Profiles::clear(profileSlot);say(*refused?refused:"Profile cleared");},[]{return sure(ProfileAsk::Clear);}),
};
void profileSlotExtra(){
  const auto& i=Profiles::info(profileSlot);
  numberLine(0,"Profile ",profileSlot+1);
  if(!i.used){textLine(5,"Save here to keep how");textLine(6,"the board plays now.");return;}
  scene.rowColor[5]=MenuDisplay::accent(scene.section);
  const char* const kept[]={i.name,i.sound,i.tuning,i.layout,i.scale};
  for(unsigned k=0;k<std::size(kept);++k)textLine(5+k,kept[k]);
}
const char* profileNotice(){
  if(Profiles::loading())return "Loading profile...";
  if(const char* ended=Profiles::takeNotice();*ended)say(ended);
  return "";
}

// Asks first, and starts on the way out.
void leaveRestore();
constexpr Row kRestoreRows[]={
  action("Keep my settings","Back \x1a",[]{leaveRestore();}),
  action("Restore defaults","Restore \x1a",[]{if(DeviceMenu::restoreDefaults())leaveRestore();else refuse(millis(),true);}),
};
void restoreExtra(){
  textLine(4,"Resets Setup, lights,");textLine(5,"pedal, arpeggiator,");textLine(6,"tuning and layout.");
  textLine(8,"Keeps calibration,");textLine(9,"sounds, sketches and");textLine(10,"profiles.");
}

// These save on their own.
constexpr Row kPowerRows[]={
  value("Auto sleep",[]{const unsigned minutes=LedPower::kSleepMinutes[PowerControl::settings().sleep];return minutes?number(minutes," min"):Shown{"Off"};},
    [](int d){editPower([&](auto& b){b.sleep=uint8_t(adjust(b.sleep,d,1,0,LedPower::kSleepChoices-1));});}),
  value("Charge limit",[]{return percent(PowerControl::settings().chargeLimitPct(),BatteryPolicy::kChargeLimits[0]);},
    [](int d){editPower([&](auto& b){b.chargeLimit=uint8_t(adjust(b.chargeLimit,d,1,0,BatteryPolicy::kChargeLimitChoices-1));});}),
  value("Power saver",[]{const unsigned at=PowerControl::settings().saverPct();return at?percent(at,0,BatteryPolicy::kSaverLevels[BatteryPolicy::kSaverChoices-1]):Shown{"Off"};},
    [](int d){editPower([&](auto& b){b.saver=uint8_t(adjust(b.saver,d,1,0,BatteryPolicy::kSaverChoices-1));});}),
};
// The renderer draws the gauge (percentage, status chip and segment bar)
// between the settings and these rate rows.
void powerExtra(){
  using MenuDisplay::kFooter;
  const auto battery=BatteryStatus::cache.sample(millis());const auto power=PowerControl::notice();
  scene.power=MenuDisplay::kPowerGauge;scene.saverLevel=uint8_t(PowerControl::settings().saverPct());
  scene.powerFlags|=uint8_t((scene.charging?MenuDisplay::kPowerCharging:0)|(PowerControl::chargeHeld()?MenuDisplay::kPowerHeld:0)|
    (power.kind==PowerControl::Notice::Saver?MenuDisplay::kPowerSaving:0)|(PowerControl::batteryPowered()?MenuDisplay::kPowerBattery:0)); // Beside every page's fault and no-battery marks.
  scene.chargeRate=battery.rate==BatteryStatus::kRateUnknown?int16_t(-32768):int16_t(BatteryStatus::rateTenthsPerHour(battery.rate));
  char value[13],label[22];
  // A rate is named only while the cell is being charged or drained: the
  // charger reports charging and is not held at the limit, or the board
  // runs from the cell (or loses over 1%/hr while on USB). A full, held or
  // idle cell shows no rate row; the gauge's chip already says which.
  const bool known=battery.rate!=BatteryStatus::kRateUnknown;
  const int tenths=known?BatteryStatus::rateTenthsPerHour(battery.rate):0,size=tenths<0?-tenths:tenths;
  const bool charger=scene.charging&&!PowerControl::chargeHeld();
  const bool draining=known?tenths<0&&(PowerControl::batteryPowered()||tenths<=-10):PowerControl::batteryPowered();
  const bool filling=charger&&!draining&&(!known||tenths>0);
  if(filling||draining){
    if(known)snprintf(value,sizeof(value),"%d.%d%%/hr",size/10,size%10);else snprintf(value,sizeof(value),"--");
    valueLine(kFooter-3,draining?"Drain rate":"Charge rate",value);
  }
  if(known&&(filling||draining)){
    // Time to the charge limit (or full) while charging, or to empty while draining.
    const unsigned limit=PowerControl::settings().chargeLimitPct();
    const int minutes=battery.percent<0?-1:BatteryPolicy::minutesToReach(battery.percent,filling?int(limit):0,tenths);
    if(minutes>=0){
      if(filling&&limit<100)snprintf(label,sizeof(label),"%u%% in",limit);else snprintf(label,sizeof(label),"%s",filling?"Full in":"Time left");
      if(minutes<60)snprintf(value,sizeof(value),"%d min",minutes);else snprintf(value,sizeof(value),"%dh %02dm",minutes/60,minutes%60);
      valueLine(kFooter-2,label,value);
    }
  }
  if(!PowerControl::settingsStored()){textLine(kFooter-1,"Settings pending");scene.rowColor[kFooter-1]=0x8410;scene.centerMask|=uint16_t(1u<<(kFooter-1));}
}

// For the synth that listens: how it is sent notes that need a pitch of their own.
template<class F> void editMidi(F edit){auto c=MidiOutput::config();edit(c);MidiOutput::configure(c);UserSettings::rememberMidi(c);}
const char* const mpeModes[]={"Auto","On","Off"};
const char* const aftertouches[]={"Auto","Channel","Poly","Off"};
constexpr Row kMidiRows[]={
  toggle("USB MIDI",MidiOutput::usb,[]{setPreferredUsbMidi(!MidiOutput::usb());}),
  toggle("TRS MIDI",MidiOutput::trs,[]{setPreferredTrsMidi(!MidiOutput::trs());}),
  value("MPE",[]{return Shown{mpeModes[MidiOutput::config().mpe]};},[](int d){editMidi([&](auto& c){c.mpe=uint8_t(adjust(c.mpe,d,1,0,MidiOutput::Config::MpeModes-1));});}),
  value("Bend range",[]{const unsigned at=MidiOutput::config().bendRange;auto shown=formatted("+/-%d",int(at));shown.at=at;shown.low=1;shown.high=MidiOutput::Config::kMaxBend;return shown;},
    [](int d){editMidi([&](auto& c){c.bendRange=uint8_t(adjust(c.bendRange,d,1,1,MidiOutput::Config::kMaxBend));});}),
  // Shown as the channels themselves: a receiver asks for them, or for how many.
  value("Note channels",[]{const unsigned count=MidiOutput::config().channels;auto shown=count>1?formatted("2-%d",int(count+1)):Shown{"2"};shown.at=count;shown.low=1;shown.high=MidiOutput::Config::kMaxChannels;return shown;},
    [](int d){editMidi([&](auto& c){c.channels=uint8_t(adjust(c.channels,d,1,1,MidiOutput::Config::kMaxChannels));});}),
  value("Aftertouch",[]{return Shown{aftertouches[MidiOutput::config().aftertouch]};},[](int d){editMidi([&](auto& c){c.aftertouch=uint8_t(adjust(c.aftertouch,d,1,0,MidiOutput::Config::Aftertouches-1));});}),
  // Inside MIDI: leaving it returns here, and leaving MIDI still returns to Setup.
  action("MIDI In","Open \x1a",[]{navigation.page=Page::MidiIn;navigation.row=0;navigation.requireCenter();}),
  // And the settings above again, for a synth turned on after the board.
  action("All notes off","Send \x1a",[]{MidiOutput::panic();MidiOutput::announceSetup();}),
};

// ---- MIDI In ----
const char* const inputUses[]={"Off","Lights","Synth","Retune out","Synth + out"};
template<MidiIn::Port P> constexpr Row inputRow(const char* name){
  return value(name,[]{return Shown{inputUses[MidiIn::config().input[P].use]};},[](int d){editMidiIn([&](auto& c){auto& use=c.input[P].use;use=uint8_t(adjust(use,d,1,0,MidiIn::Config::Uses-1));});});
}
template<MidiIn::Port P> constexpr Row inputChannelRow(const char* name){
  return when([]{return MidiIn::config().input[P].use!=MidiIn::Config::Off;},
    value(name,[]{const unsigned at=MidiIn::config().input[P].channel;return at?number(at):Shown{"All"};},[](int d){editMidiIn([&](auto& c){auto& at=c.input[P].channel;at=uint8_t(adjust(at,d,1,0,16));});}));
}
constexpr Row kMidiInRows[]={
  inputRow<MidiIn::Jack>("Jack"),
  inputChannelRow<MidiIn::Jack>("Jack channel"),
  inputRow<MidiIn::Usb>("USB"),
  inputChannelRow<MidiIn::Usb>("USB channel"),
  value("Tuning",[]{return Shown{MidiIn::config().tuning==MidiIn::Config::EveryStep?"Every step":"Nearest"};},[](int d){editMidiIn([&](auto& c){c.tuning=d>0?MidiIn::Config::EveryStep:MidiIn::Config::Nearest;});}),
};

constexpr Row kExpressionRows[]={
  value("Pressure",[]{const auto mode=ThresholdStrike::config().pressure_mode;return Shown{mode==HallPressureMode::Off?"Off":mode==HallPressureMode::FullRange?"Full":"Damper"};},
    [](int d){editExpression([&](auto& c){c.pressure_mode=static_cast<HallPressureMode>(adjust(unsigned(c.pressure_mode),d,1,0,2));});}),
  value("Velocity curve",[]{const auto c=ThresholdStrike::config();return c.curve_mode==ThresholdStrike::CurveMode::Manual?Shown{"Manual"}:meter(c.curve,"",0,8);},
    [](int d){editExpression([&](auto& c){c.curve_mode=ThresholdStrike::CurveMode::Parametric;c.curve=adjust(c.curve,d,1,0,8);});}),
};

// The pedal's range is learned from where it stands.
template<class F> void learnPedal(F edit){
  const auto& input=PerformanceControls::state();pedalNotice="";
  if(input.config.pedal!=PerformanceControls::Expression)pedalNotice="Choose Expression";
  else if(!input.valid)pedalNotice="Waiting for pedal";
  else editPedal([&](auto& p){edit(p,input.tip);});
}
const char* const pedalTypes[]={"Off","Sustain","Expression"};
constexpr Row kPedalRows[]={
  value("Pedal type",[]{return Shown{pedalTypes[PerformanceControls::state().config.pedal]};},[](int d){pedalNotice="";editPedal([&](auto& p){p.pedal=static_cast<PerformanceControls::Pedal>(adjust(unsigned(p.pedal),d,1,0,2));});}),
  toggle("Reverse",[]{return bool(PerformanceControls::state().config.invert);},[]{pedalNotice="";editPedal([](auto& p){p.invert=!p.invert;});}),
  action("Learn low","Learn \x1a",[]{learnPedal([](auto& p,uint16_t at){p.minimum=at;});},[]{return meter(PerformanceControls::state().config.minimum,"",0,4095);}),
  action("Learn high","Learn \x1a",[]{learnPedal([](auto& p,uint16_t at){p.maximum=at;});},[]{return meter(PerformanceControls::state().config.maximum,"",0,4095);}),
  action("Reset pedal range","Learn \x1a",[]{
    pedalNotice="";if(PerformanceControls::state().config.pedal!=PerformanceControls::Expression){pedalNotice="Choose Expression";return;}
    editPedal([](auto& p){p.minimum=0;p.maximum=4095;});}),
  action("Save pedal","Save \x1a",[]{pedalNotice="";beginPedalSave(millis());},[]{return Shown{PerformanceControls::state().stored?"Saved":"Unsaved"};}),
};
void pedalExtra(){
  constexpr unsigned row=MenuDisplay::kFooter-2;const auto& p=PerformanceControls::state();
  if(p.valid){numericValue(row,"Live input",p.tip);meterLine(row,p.tip,0,4095);}else textLine(row,"Waiting for pedal");
  if(p.forGlide)textLine(row-1,"In use by Glide");
}

// ---- Lights ----
constexpr Row kLightsRows[]={
  toggle("LED power",[]{return bool(LedDiagnostics::config().power_enabled);},[]{setPreferredLights(!LedDiagnostics::config().power_enabled);}),
  value("Brightness",[]{return meter(LedDiagnostics::config().brightness,"",0,255);},[](int d){const uint8_t next=adjust(LedDiagnostics::config().brightness,d,8,0,255);UserSettings::set(&Preferences::brightness,next);LedDiagnostics::setBrightness(next);}),
  value("Color mode",[]{return Shown{WebControl::contentColorModeName()};},[](int d){if(!WebControl::adjustContentColorMode(d))refuse(millis());}),
  value("Animation",[]{return Shown{LedAnimation::name(LedDiagnostics::config().animation)};},[](int d){const uint8_t next=adjust(unsigned(LedDiagnostics::config().animation),d,1,0,2);UserSettings::set(&Preferences::animation,next);LedDiagnostics::setAnimation(static_cast<LedAnimation::Mode>(next));}),
  value("Contrast",[]{return percent(LedDiagnostics::config().animationContrast,0,LedAnimation::kMaxContrast);},[](int d){const uint8_t next=adjust(LedDiagnostics::config().animationContrast,d,10,0,LedAnimation::kMaxContrast);UserSettings::set(&Preferences::animationContrast,next);LedDiagnostics::setAnimationContrast(next);}),
  value("Test pattern",[]{return Shown{LedDiagnostics::patternName(LedDiagnostics::config().pattern)};},[](int d){LedDiagnostics::setPattern(static_cast<LedDiagnostics::Pattern>(adjust(unsigned(LedDiagnostics::config().pattern),d,1,0,2)));}),
};

// ---- Dynamic JI ----
// The tuning's ratios (the prime limits and any tables of its own), then the
// playing sound's settings or the player's own, whichever Settings says.
const char* const jiMovements[]={"Choir","Settle","Attack only"};
const char* const jiDrifts[]={"Free","Gentle","Medium","Strong","Reset in silence"};
const char* const jiLeaders[]={"Whole chord","Lowest note","First note"};
constexpr const char* jiSources[DynamicTuning::kSources]={"Joystick","X tilt","Y tilt","Expression"};
constexpr unsigned jiRouteAt(unsigned target,unsigned source){return target*unsigned(DynamicTuning::kSources)+source;}
// Off, the one source that moves a target, or how many do.
template<DynamicTuning::Target T> Shown jiMotion(){
  int n=0;const char* last="Off";
  for(unsigned s=0;s<DynamicTuning::kSources;++s)if(DynamicTuning::settings().routes[jiRouteAt(T,s)]){++n;last=jiSources[s];}
  return n>1?formatted("%d sources",n):Shown{last};
}
// A motion page is inside Dynamic JI: leaving it returns there, and leaving
// Dynamic JI still returns to the list it was opened from.
template<Page P> void openJiMotion(){navigation.page=P;navigation.row=0;navigation.requireCenter();}
void copyJi(){
  if(!DynamicTuning::own()){UserSettings::rememberJi(DynamicTuning::sound());useJi(false);say("Copied to mine");}
  else{DynamicTuning::setSound(UserSettings::get().jiMine);say(savedInSync()?"Save in Sync to keep":"Save sound to keep");}
}
constexpr Row kDynamicJiRows[]={
  value("Ratios",[]{return Shown{DynamicTuning::ratioName(DynamicTuning::ratios())};},
    [](int d){WebControl::chooseRatios(DynamicTuning::ratioChoice(adjust(DynamicTuning::ratioIndex(),d,1,0,DynamicTuning::ratioChoices()-1)));}),
  action("Settings","Switch \x1a",[]{useJi(!DynamicTuning::own());},[]{return Shown{DynamicTuning::own()?"Mine":"From sound"};}),
  value("Movement",[]{return Shown{jiMovements[DynamicTuning::settings().movement]};},[](int d){editJi([&](auto& j){j.movement=uint8_t(adjust(j.movement,d,1,0,2));});}),
  // Auto first, then 0 to 1,000 ms in 50 ms steps.
  value("Retune",[]{const auto ms=DynamicTuning::settings().glideMs;return ms==DynamicTuning::kGlideFromPatch?formatted("Auto %d ms",int(DynamicTuning::baseGlideMs())):formatted("%d ms",int(ms));},
    [](int d){editJi([&](auto& j){const unsigned at=j.glideMs==DynamicTuning::kGlideFromPatch?0:1+j.glideMs/50,next=adjust(at,d,1,0,1+DynamicTuning::kGlideMaxMs/50);j.glideMs=next?uint16_t((next-1)*50):DynamicTuning::kGlideFromPatch;});}),
  action("Retune motion","Open \x1a",openJiMotion<Page::RetuneMotion>,jiMotion<DynamicTuning::GlideTarget>),
  value("Purity",[]{return percent(DynamicTuning::settings().purity);},[](int d){editJi([&](auto& j){j.purity=uint8_t(adjust(j.purity,d,5,0,100));});}),
  action("Purity motion","Open \x1a",openJiMotion<Page::PurityMotion>,jiMotion<DynamicTuning::PurityTarget>),
  value("Drift",[]{return Shown{jiDrifts[DynamicTuning::settings().drift]};},[](int d){editJi([&](auto& j){j.drift=uint8_t(adjust(j.drift,d,1,0,4));});}),
  value("Leader",[]{return Shown{jiLeaders[DynamicTuning::settings().leader]};},[](int d){editJi([&](auto& j){j.leader=uint8_t(adjust(j.leader,d,1,0,2));});}),
  toggle("Share comma",[]{return DynamicTuning::settings().shareComma!=0;},[]{editJi([](auto& j){j.shareComma=!j.shareComma;});}),
  // The sound's as it was last saved; nothing to undo in the player's own.
  action("Undo changes","Undo \x1a",[]{if(!DynamicTuning::own())DynamicTuning::setSound(DynamicTuning::storedSound());},
    []{const unsigned n=DynamicTuning::own()?0:DynamicTuning::soundChanges();return n?number(n):Shown{"None"};}),
  action("Copy","Copy \x1a",copyJi,[]{return Shown{DynamicTuning::own()?"To sound":"To mine"};}),
};
// Each source adds its depth times its reading to the target: at 100%, its
// full reach moves the target across its whole range. -100 to +100% in 5% steps.
template<DynamicTuning::Target T,unsigned S> constexpr Row jiRoute(){
  return value(jiSources[S],[]{const int depth=DynamicTuning::settings().routes[jiRouteAt(T,S)];return depth?formatted("%+d%%",depth/10):Shown{"Off"};},
    [](int d){editJi([&](auto& j){auto& depth=j.routes[jiRouteAt(T,S)];depth=int16_t(int(adjust(unsigned(depth+DynamicTuning::kRouteMax),d,50,0,2*DynamicTuning::kRouteMax))-DynamicTuning::kRouteMax);});});
}
template<DynamicTuning::Target T> constexpr Row kJiRoutes[]={jiRoute<T,0>(),jiRoute<T,1>(),jiRoute<T,2>(),jiRoute<T,3>()};
static_assert(DynamicTuning::kSources==4,"One row for each source");
void jiExtra(){textLine(10,DynamicTuning::own()?"Mine, for any sound":savedInSync()?"Save in Sync to keep":"Saved with the sound");}
void retuneExtra(){numberLine(6,"Retune now: ",DynamicTuning::glideMs()," ms");jiExtra();}
void purityExtra(){numberLine(6,"Purity now: ",unsigned(lroundf(DynamicTuning::purity()*100)),"%");jiExtra();}

// ---- The pages ----
struct ListPage {
  Page page;const char* title;
  int8_t crumb;                         // The header's parent: a quick-menu category, or -1.
  const Row* rows;uint8_t count;
  void (*extra)()=nullptr;              // Draws what is not a row.
  const char* (*notice)()=nullptr;      // Takes the footer while it has text.
  const char* (*label)(unsigned row)=nullptr;  // Names the rows, in place of their own.
  int (*marked)()=nullptr;              // The row in use, or -1.
};
template<size_t N> constexpr ListPage listPage(Page page,const char* title,int crumb,const Row (&rows)[N],void (*extra)()=nullptr,const char* (*notice)()=nullptr,const char* (*label)(unsigned)=nullptr,int (*marked)()=nullptr){
  return {page,title,int8_t(crumb),rows,uint8_t(N),extra,notice,label,marked};
}
constexpr ListPage kPages[]={
  listPage(Page::Synth,"Synth",-1,kSynthRows,nullptr,presetJobNotice),
  listPage(Page::NewSound,"New sound",0,kNewSoundRows,nullptr,[]{return presetNotice;}),  // Not that the synth is off: Start is what turns it on.
  listPage(Page::Metronome,"Metronome",0,kMetronomeRows,metronomeExtra,presetJobNotice),
  listPage(Page::Arpeggiator,"Arpeggiator",0,kArpeggiatorRows),
  listPage(Page::Glide,"Glide",0,kGlideRows,glideExtra),
  listPage(Page::Settings,"Settings",-1,kSettingsRows),
  listPage(Page::CalibrateKeys,"Calibrate keys",5,kCalibrateKeysRows),
  listPage(Page::Stick,"Stick",5,kStickRows,stickExtra),
  listPage(Page::Profiles,"Profiles",5,kProfilesRows,nullptr,profileNotice,profileLabel,profileMarked),
  listPage(Page::ProfileSlot,"Profile",5,kProfileSlotRows,profileSlotExtra,profileNotice),
  listPage(Page::RestoreDefaults,"Restore defaults?",5,kRestoreRows,restoreExtra),
  listPage(Page::Power,"Power",5,kPowerRows,powerExtra),
  listPage(Page::Midi,"MIDI",5,kMidiRows),
  listPage(Page::MidiIn,"MIDI In",5,kMidiInRows),
  listPage(Page::Expression,"Expression",5,kExpressionRows),
  listPage(Page::Pedal,"Pedal setup",5,kPedalRows,pedalExtra,[]{return pedalNotice;}),
  listPage(Page::Lights,"Lights & Colors",-1,kLightsRows),
  listPage(Page::DynamicJi,"Dynamic JI",2,kDynamicJiRows),
  listPage(Page::RetuneMotion,"Retune motion",2,kJiRoutes<DynamicTuning::GlideTarget>,retuneExtra),
  listPage(Page::PurityMotion,"Purity motion",2,kJiRoutes<DynamicTuning::PurityTarget>,purityExtra),
};
const ListPage* listPage(Page page){for(const auto& p:kPages)if(p.page==page)return &p;return nullptr;}
bool offered(const Row& row){return !row.offered||row.offered();}
unsigned rowsOffered(const ListPage& page){unsigned n=0;for(unsigned i=0;i<page.count;++i)n+=offered(page.rows[i]);return n;}
// The row at a place on the page, counting only those it offers; the last past the end.
const Row& rowAt(const ListPage& page,unsigned place){
  const Row* last=page.rows;
  for(unsigned i=0;i<page.count;++i)if(offered(page.rows[i])){last=&page.rows[i];if(!place--)break;}
  return *last;
}
const Row& currentRow(const ListPage& page){return rowAt(page,navigation.row);}

// Rows the menu goes to by name when it may not have come from them: a page the
// board or Sync opened. Back from any other lands where it was left (returnTo).
constexpr bool sameName(const char* a,const char* b){while(*a&&*a==*b){++a;++b;}return *a==*b;}
template<size_t N> constexpr unsigned rowNamed(const Row (&rows)[N],const char* name){unsigned i=0;while(i<N&&!sameName(rows[i].name,name))++i;return i;}
constexpr unsigned kEditSoundRow=rowNamed(kSynthRows,"Edit sound"),kCalibrateStickRow=rowNamed(kStickRows,"Calibrate joystick"),kCalibrateAllRow=rowNamed(kCalibrateKeysRows,"Calibrate all keys");
static_assert(kEditSoundRow<std::size(kSynthRows)&&kCalibrateStickRow<std::size(kStickRows)&&kCalibrateAllRow<std::size(kCalibrateKeysRows),"A row the menu returns to was renamed");

void leaveRestore(){navigation.returnTo(Page::Settings);}

void drawListPage(const ListPage& page){
  textLine(0,page.title);
  const unsigned first=firstVisibleRow();
  scene.selected=int8_t(navigation.row-first+1);scene.edited=navigation.editing?scene.selected:-1;
  for(unsigned r=first,rows=rowsOffered(page);r<rows&&r<first+MenuDisplay::kVisibleOptions;++r){
    const unsigned i=r-first+1;const Row& row=rowAt(page,r);
    if(page.marked&&page.marked()==int(r))scene.confirmed=int8_t(i);
    if(page.label){textLine(i,page.label(r));continue;}
    if(row.on){toggleLine(i,row.name,row.on());continue;}
    const Shown shown=row.shows?row.shows():Shown{""};
    if(shown.text)valueLine(i,row.name,shown.text);else numericValue(i,row.name,shown.number,shown.unit);
    if(shown.low<shown.high)meterLine(i,shown.at,shown.low,shown.high);
  }
  if(page.extra)page.extra();
  const char* notice=page.notice?page.notice():"";
  if(!*notice)notice=WebControl::contentOperationStatus();
  if(noticeUntil&&int32_t(noticeUntil-millis())>0)notice=busyNotice;
  if(*notice)textLine(MenuDisplay::kFooter,notice);
  else valueLine(MenuDisplay::kFooter,navigation.editing?"\x1b Done":"\x1b Back",navigation.editing?"\x18\x19 Adjust":currentRow(page).verb);
}
// A right flick on a row that is not a value.
void activate(const ListPage& page){
  const Row& row=currentRow(page);
  if(row.act){row.act();return;}
  navigation.parent=page.page;navigation.page=row.opens;navigation.row=0;navigation.requireCenter();presetNotice=pedalNotice="";
}
}
namespace MenuNavigation {
unsigned tableRows(Page page){const auto* p=listPage(page);return p?rowsOffered(*p):0;}
Kind tableKind(Page page,unsigned row){const auto* p=listPage(page);return p&&row<rowsOffered(*p)?rowAt(*p,row).kind:Kind::Action;}
}
