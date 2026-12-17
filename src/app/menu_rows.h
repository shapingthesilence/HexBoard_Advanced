// The menu's settings pages, included once by device_menu.cpp.
//
// To add a setting, add one line to its page: its name, what it shows and what
// a flick does. The row count, scrolling, drawing, editing and footer follow.
// To add a page, write its rows, add it to kPages and open it from a row (or
// the quick menu). Then describe it in manual/*.md.
//
// Lists of content, sounds and ideas, the sound editor and the calibration
// screens draw themselves.
namespace DeviceMenu { void beginFirmwareUpdate(uint32_t now); }
namespace {
using MenuNavigation::Kind;using MenuNavigation::Page;
// What a row shows beside its name: text, or a number with its unit and, when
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
};
constexpr Row toggle(const char* name,bool (*on)(),void (*flip)()){return {name,Kind::Switch,"Toggle \x1a",nullptr,on,flip};}
constexpr Row value(const char* name,Shown (*shows)(),void (*change)(int)){return {name,Kind::Value,"Edit \x1a",shows,nullptr,nullptr,change};}
constexpr Row action(const char* name,const char* verb,void (*act)(),Shown (*shows)()=nullptr){return {name,Kind::Action,verb,shows,nullptr,act};}
constexpr Row opens(const char* name,Page page){return {name,Kind::Action,"Enter \x1a",nullptr,nullptr,nullptr,nullptr,page};}

Shown number(uint32_t n,const char* unit=""){return {nullptr,n,unit};}
Shown meter(uint32_t n,const char* unit,uint32_t low,uint32_t high){return {nullptr,n,unit,n,low,high};}
Shown percent(uint32_t n,uint32_t low=0,uint32_t high=100){return meter(n,"%",low,high);}
Shown tempo(){const auto v=Performance::config().values[Arpeggio::Bpm10];return {nullptr,uint32_t(v/10)," BPM",uint32_t(v),400,2400};}
Shown formatted(const char* format,int n){static char text[24];snprintf(text,sizeof(text),format,n);return {text};}  // Drawn before the next.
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

// ---- Synth ----
// Right on Edit sound with nothing playing starts the stopped Wavetable sound,
// or a plain one, and opens the editor on it once it plays.
void editSound(){
  presetNotice="";navigation.parent=Page::Synth;navigation.requireCenter();
  if(openEditor(millis()))return;
  pendingMove=0;
  const bool wave=SynthOutput::selectedInstrument()==MusicalSpi::Instrument::Wavetable;
  if(SynthOutput::active()&&!SynthOutput::pending())presetNotice=wave?"Synth busy. Retry.":"LunaWave sounds only";
  else if(!SynthOutput::pending()&&(wave?SynthOutput::requestStart(MusicalSpi::Instrument::Wavetable):SynthOutput::startPlainWavetable())){editorAfterStart=true;presetNotice=wave?"Starting the synth...":"New LunaWave sound...";}
  else presetNotice="Synth busy. Retry.";
}
// The offered velocity engines: Threshold Strike and Fixed Velocity.
const char* velocityEngineName(VelocityEngine kind){return kind==VelocityEngine::Fixed?"Fixed":"Threshold";}
constexpr Row kSynthRows[]={
  action("Synth presets","Enter \x1a",[]{presetNotice="";presetSaveMode=false;openSoundBrowser();navigation.parent=Page::Synth;navigation.requireCenter();}),
  // An edit left with a hold is still open: the row says it will carry on.
  action("Edit sound","Enter \x1a",editSound,[]{return Shown{SoundEditor::isOpen()?"Resume":""};}),
  action("Save synth preset","Enter \x1a",[]{presetNotice="";openPresetSave();navigation.parent=Page::Synth;navigation.requireCenter();}),
  opens("Arpeggiator",Page::Arpeggiator),
  opens("Glide",Page::Glide),
  opens("Metronome",Page::Metronome),
  // The sound's engine, with the player's own thresholds for it. It plays
  // unless the player chose one engine for every sound.
  value("Velocity",[]{return Shown{velocityEngineName(ThresholdStrike::engineChoice().sound)};},[](int d){
    if(!presetAvailable()){refuse(millis(),true);return;}
    const bool fixed=ThresholdStrike::engineChoice().sound==VelocityEngine::Fixed,next=adjust(fixed?1u:0u,d,1,0,1)==1;
    if(next!=fixed)ThresholdStrike::useSoundEngine(next?VelocityEngine::Fixed:VelocityEngine::Threshold);}),
};
const char* presetJobNotice(){return presetNamesLoading(SynthOutput::presetJobState())?"Reading names...":presetNotice;}

constexpr Row kMetronomeRows[]={
  toggle("Enabled",[]{return Performance::metronome().enabled;},[]{
    auto c=Performance::metronome();c.enabled=!c.enabled;Performance::configureMetronome(c);
    if(c.enabled&&!SynthOutput::active()&&!SynthOutput::pending())SynthOutput::requestStart(SynthOutput::selectedInstrument());}),
  value("Tempo",tempo,[](int d){changeArp(Arpeggio::Bpm10,d,10,400,2400);}),
  value("Beats / bar",[]{return meter(Performance::metronome().beats,"",1,12);},[](int d){editMetronome([&](auto& c){c.beats=adjust(c.beats,d,1,1,12);});}),
  value("Click level",[]{return percent(Performance::metronome().level,1);},[](int d){editMetronome([&](auto& c){c.level=adjust(c.level,d,5,1,100);});}),
};
void metronomeExtra(){if(Performance::metronome().enabled)numericValue(6,"Beat",Performance::metronomeBeat());}

const char* const arpModes[]={"Up","Down","Up/down","Played","Random","Chord"};
const char* const arpSpeeds[]={"1/4","1/8","1/16","1/32","1/64","1/128"};
constexpr Row kArpeggiatorRows[]={
  toggle("Enabled",[]{return Performance::config().values[Arpeggio::Enabled]!=0;},[]{auto c=Performance::config();c.values[Arpeggio::Enabled]=!c.values[Arpeggio::Enabled];if(!Performance::configure(c))refuse(millis(),true);}),
  toggle("Hold",[]{return Performance::config().values[Arpeggio::Latch]!=0;},[]{auto c=Performance::config();c.values[Arpeggio::Latch]=!c.values[Arpeggio::Latch];if(Performance::configure(c))UserSettings::rememberArp(c);else refuse(millis(),true);}),
  value("Direction",[]{return Shown{arpModes[Performance::config().values[Arpeggio::Mode]]};},[](int d){changeArp(Arpeggio::Mode,d,1,0,5);}),
  value("Speed",[]{return Shown{arpSpeeds[Performance::config().values[Arpeggio::Division]]};},[](int d){changeArp(Arpeggio::Division,d,1,0,5);}),
  value("Note length",[]{return percent(Performance::config().values[Arpeggio::Gate],5);},[](int d){changeArp(Arpeggio::Gate,d,5,5,100);}),
  value("Tempo",tempo,[](int d){changeArp(Arpeggio::Bpm10,d,50,400,2400);}),
  value("Clock",[]{return Shown{Performance::config().values[Arpeggio::Clock]?"USB MIDI":"Internal"};},[](int d){changeArp(Arpeggio::Clock,d,1,0,1);}),
};

void say(const char* text){busyNotice=text;noticeUntil=millis()+1500;}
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
  opens("Power",Page::Power),
  opens("MIDI",Page::Midi),
  opens("Expression",Page::Expression),
  opens("Pedal setup",Page::Pedal),
  toggle("Turn screen",[]{return !UserSettings::get().upright;},[]{UserSettings::set(&Preferences::upright,!UserSettings::get().upright);}),
  value("Stick dead zone",[]{return percent(navigation.deadzone,3,40);},[](int d){navigation.deadzone=adjust(navigation.deadzone,d,1,3,40);rememberJoystick();}),
  action("Calibrate joystick","Start \x1a",[]{if(!DeviceMenu::calibrateJoystick())refuse(millis(),true);}),
  action("Calibrate keys","Start \x1a",[]{if(!DeviceMenu::calibrate())refuse(millis(),true);}),
  action("Save settings now","Save \x1a",[]{if(!WebControl::saveSettings())refuse(millis());}),
  opens("Scanner diagnostics",Page::Diagnostics),
  // Restarts into the USB bootloader.
  action("Firmware","Update \x1a",[]{if(updateVisible||DeviceCalibration::active())refuse(millis());else DeviceMenu::beginFirmwareUpdate(millis());},[]{return Shown{kFirmwareVersion};}),
  // Read only: the front of the processor's own ID, which USB reports as the
  // serial number. HexBoard Setup files the board and its order under it.
  action("Serial no.","",[]{},[]{static char text[10];const char* id=rp2040.getChipID();snprintf(text,sizeof(text),"%.4s-%.4s",id,id+4);return Shown{text};}),
};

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
  scene.powerFlags=uint8_t((scene.charging?MenuDisplay::kPowerCharging:0)|(PowerControl::chargeHeld()?MenuDisplay::kPowerHeld:0)|
    (power.kind==PowerControl::Notice::Saver?MenuDisplay::kPowerSaving:0)|(PowerControl::batteryPowered()?MenuDisplay::kPowerBattery:0));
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

constexpr Row kMidiRows[]={
  toggle("USB MIDI",MidiOutput::usb,[]{setPreferredUsbMidi(!MidiOutput::usb());}),
  toggle("TRS MIDI",MidiOutput::trs,[]{setPreferredTrsMidi(!MidiOutput::trs());}),
  action("All notes off","Send \x1a",[]{MidiOutput::panic();}),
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
};
template<size_t N> constexpr ListPage listPage(Page page,const char* title,int crumb,const Row (&rows)[N],void (*extra)()=nullptr,const char* (*notice)()=nullptr){
  return {page,title,int8_t(crumb),rows,uint8_t(N),extra,notice};
}
constexpr ListPage kPages[]={
  listPage(Page::Synth,"Synth",-1,kSynthRows,nullptr,presetJobNotice),
  listPage(Page::Metronome,"Metronome",0,kMetronomeRows,metronomeExtra,presetJobNotice),
  listPage(Page::Arpeggiator,"Arpeggiator",0,kArpeggiatorRows),
  listPage(Page::Glide,"Glide",0,kGlideRows,glideExtra),
  listPage(Page::Settings,"Settings",-1,kSettingsRows),
  listPage(Page::Power,"Power",5,kPowerRows,powerExtra),
  listPage(Page::Midi,"MIDI",5,kMidiRows),
  listPage(Page::Expression,"Expression",5,kExpressionRows),
  listPage(Page::Pedal,"Pedal setup",5,kPedalRows,pedalExtra,[]{return pedalNotice;}),
  listPage(Page::Lights,"Lights & Colors",-1,kLightsRows),
  listPage(Page::DynamicJi,"Dynamic JI",2,kDynamicJiRows),
  listPage(Page::RetuneMotion,"Retune motion",2,kJiRoutes<DynamicTuning::GlideTarget>,retuneExtra),
  listPage(Page::PurityMotion,"Purity motion",2,kJiRoutes<DynamicTuning::PurityTarget>,purityExtra),
};
const ListPage* listPage(Page page){for(const auto& p:kPages)if(p.page==page)return &p;return nullptr;}
const Row& currentRow(const ListPage& page){return page.rows[std::min<unsigned>(navigation.row,page.count-1)];}

// Rows the menu returns to by name.
constexpr bool sameName(const char* a,const char* b){while(*a&&*a==*b){++a;++b;}return *a==*b;}
template<size_t N> constexpr unsigned rowNamed(const Row (&rows)[N],const char* name){unsigned i=0;while(i<N&&!sameName(rows[i].name,name))++i;return i;}
constexpr unsigned kEditSoundRow=rowNamed(kSynthRows,"Edit sound"),kCalibrateStickRow=rowNamed(kSettingsRows,"Calibrate joystick"),kCalibrateKeysRow=rowNamed(kSettingsRows,"Calibrate keys"),
  kRetuneMotionRow=rowNamed(kDynamicJiRows,"Retune motion"),kPurityMotionRow=rowNamed(kDynamicJiRows,"Purity motion");
static_assert(kEditSoundRow<std::size(kSynthRows)&&kCalibrateStickRow<std::size(kSettingsRows)&&kCalibrateKeysRow<std::size(kSettingsRows)&&
              kRetuneMotionRow<std::size(kDynamicJiRows)&&kPurityMotionRow<std::size(kDynamicJiRows),"A row the menu returns to was renamed");

void drawListPage(const ListPage& page){
  textLine(0,page.title);
  const unsigned first=firstVisibleRow();
  scene.selected=int8_t(navigation.row-first+1);scene.edited=navigation.editing?scene.selected:-1;
  for(unsigned r=first;r<page.count&&r<first+MenuDisplay::kVisibleOptions;++r){
    const unsigned i=r-first+1;const Row& row=page.rows[r];
    if(row.on){toggleLine(i,row.name,row.on());continue;}
    const Shown shown=row.shows?row.shows():Shown{""};
    if(shown.text){valueLine(i,row.name,shown.text);continue;}
    numericValue(i,row.name,shown.number,shown.unit);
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
unsigned tableRows(Page page){const auto* p=listPage(page);return p?p->count:0;}
Kind tableKind(Page page,unsigned row){const auto* p=listPage(page);return p&&row<p->count?p->rows[row].kind:Kind::Action;}
}
