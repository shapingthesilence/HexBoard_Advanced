#include "../src/calibration/calibration.cpp"
#include "../src/app/device_calibration.cpp"
#include "../src/app/activity.cpp"
// Activity sources this suite does not exercise.
namespace SynthOutput {bool auditionHeld(){return false;}bool presetEditing(){return false;}PresetJob presetJobState(){return {};}}
namespace PowerControl {bool poweringOff(){return false;}}
namespace CalibrationLab {bool active(){return false;}}
namespace SamplerLibrary {bool busy(){return false;}}
#include <cassert>
#include <iostream>
namespace {
HallScanFrame incoming;
bool available=true,ready=true,midi=true,synth=true,pending=false,overlay=false,power=false,quiet=false;
unsigned overlays=0,wakes=0,stops=0,starts=0;
ThresholdStrike::Config testResponse;
Arpeggio::Config testArp;
MenuDisplay::Scene screen;
}
namespace WebControl {uint16_t work(){return available?0:Activity::SyncSession;}}
namespace BoardBringup {void requestScannerStart(){}}
namespace HallScannerRuntime {bool copyLatestFrame(HallScanFrame& f){if(!ready)return false;f=incoming;return true;}}
namespace ThresholdStrike {void setOutputMuted(bool v){quiet=v;}Config config(){return testResponse;}ManualCurveSnapshot manualCurve(){return {};}const HallPressureCurve& pressureCurve(){static HallPressureCurve linear;return linear;}}
namespace Performance {const Arpeggio::Config& config(){return testArp;}Arpeggio::Status status(){return {};}bool configure(const Arpeggio::Config& c){testArp=c;return true;}void clear(){}}
namespace MidiOutput {bool enabled(){return midi;}bool anyHeld(){return false;}void setEnabled(bool value){midi=value;}void panic(){}}
namespace SynthOutput {
float bendSemitones(){return 3.0f;}bool bend(float value){assert(value==3.0f);return true;}
bool active(){return synth;}bool pending(){return ::pending;}
MusicalSpi::Instrument selectedInstrument(){return MusicalSpi::Instrument::Physical;}
void requestStop(){++stops;::pending=true;}bool requestStart(MusicalSpi::Instrument){++starts;synth=true;return true;}void panic(){}
}
namespace LedDiagnostics {Config config(){Config c;c.power_enabled=power;c.brightness=137;return c;}void setPowerEnabled(bool value){power=value;}void setLightsOn(bool value){power=value;}void setCalibrationColors(const HexBoardContent::Color* colors){overlay=colors;overlays+=bool(colors);}}
namespace MenuDisplay {void activity(){++wakes;}}
void cycle(){fake_millis+=40;++incoming.frame_id;for(unsigned i=0;i<9;++i)DeviceCalibration::service();screen={};DeviceCalibration::draw(screen);}
void release(){for(auto& raw:incoming.raw)raw=2200;Calibration::update(incoming);cycle();}
void baseline(){
  using namespace DeviceCalibration;
  input(MenuNavigation::Action::Select);assert(stage()==Stage::Quiet&&midi&&synth&&quiet&&!pending);
  cycle();assert(stage()==Stage::Baseline&&Calibration::summary().active);
  for(unsigned i=0;i<20;++i){fake_millis+=20;Calibration::update(incoming);}
  cycle();assert(stage()==Stage::Press);
}
void allKeys(){for(auto& raw:incoming.raw)raw=3650;incoming.raw[1]=750;Calibration::update(incoming);cycle();release();}
void selectionLimits(){deepest=4095;median=1000;}
int main(){
  using namespace DeviceCalibration;using MenuNavigation::Action;
  Calibration::begin();incoming.valid_count=133;release();
  assert(Calibration::start(incoming));
  for(unsigned i=0;i<20;++i){fake_millis+=20;Calibration::update(incoming);}
  allKeys();assert(Calibration::finish()&&Calibration::save());
  assert(Calibration::setRawPeak(0,1300)); // Preserve an unsaved RAM edit on cancellation.
  const auto originalFile=LittleFS.files[kCalibrationPath];
  const auto originalSource=std::string(Calibration::sourceText());
  available=false;assert(!begin());available=true;assert(begin());cycle();
  assert(stage()==Stage::Preview&&overlay&&power&&!strcmp(screen.lines[3],"Remove magnets and"));
  assert(LittleFS.files[kCalibrationPath]==originalFile&&Calibration::key(0).firm_raw_delta==1300);
  baseline();cancel();assert(!active()&&!overlay&&!power&&midi&&synth);
  assert(!Calibration::summary().active&&Calibration::key(0).firm_raw_delta==1300&&Calibration::sourceText()==originalSource);
  assert(LittleFS.files[kCalibrationPath]==originalFile);
  assert(begin());cycle();baseline();
  incoming.raw[0]=3650;Calibration::update(incoming);cycle();
  assert(selected==0&&currentDelta==1450&&completed==1&&wakes);
  assert(!strcmp(screen.values[7],"1448"));input(Action::Select);assert(stage()==Stage::Press);
  release();allKeys();assert(completed==133);
  input(Action::Select);assert(stage()==Stage::Test&&synth&&midi);
  cycle();incoming.raw[0]=3650;cycle();assert(selected==0&&currentPressure==65535);
  // A newly pressed key takes selection even with another key held more deeply.
  incoming.raw[1]=1000;cycle();assert(selected==1&&currentPressure>0&&screen.edited==6);
  const unsigned old=Calibration::key(1).firm_raw_delta;input(Action::Increase);assert(Calibration::key(1).firm_raw_delta==old+1);
  input(Action::Decrease);assert(Calibration::key(1).firm_raw_delta==old);
  input(Action::Increase); // Leave an endpoint change for explicit-save verification.
  assert(LittleFS.files[kCalibrationPath]==originalFile);
  input(Action::Select);assert(stage()==Stage::Save);input(Action::Select);assert(stage()==Stage::Save); // Held keys prohibit flash.
  release();input(Action::Select);assert(stage()==Stage::Saving&&!midi&&pending);
  fake_millis+=200;service();assert(stage()==Stage::Saving); // Stop must complete first.
  synth=false;pending=false;LittleFS.renameAllowed=false;service();assert(stage()==Stage::Save&&synth&&midi);
  assert(LittleFS.files[kCalibrationPath]==originalFile); // Failed atomic save retains the previous file.
  LittleFS.renameAllowed=true;input(Action::Select);synth=false;pending=false;fake_millis+=200;service();
  assert(stage()==Stage::Saved&&synth&&midi&&Calibration::summary().valid_keys==133);
  assert(LittleFS.files[kCalibrationPath]!=originalFile);
  cancel();assert(!active()&&Calibration::key(0).firm_raw_delta==1448); // Exiting Saved must not roll back.
  assert(stops==2&&starts==2&&!quiet);
  const auto savedFile=LittleFS.files[kCalibrationPath];
  assert(begin());cycle();baseline();allKeys();input(Action::Select);assert(stage()==Stage::Test);
  input(Action::Back);assert(stage()==Stage::Discard);input(Action::Back);assert(stage()==Stage::Test);
  input(Action::Back);input(Action::Select);assert(!active()&&Calibration::key(0).firm_raw_delta==1448);
  assert(LittleFS.files[kCalibrationPath]==savedFile&&!power&&!overlay);
  // Fix a few keys: tap to choose, measure rest, press those, compare, save.
  const auto tap=[&](unsigned key){incoming.raw[key]=2500;cycle();release();};
  incoming.raw[7]=2230;assert(begin(Mode::Few)&&quiet);cycle();assert(stage()==Stage::Choose);cycle();
  input(Action::Select);cycle();assert(stage()==Stage::Choose&&!strcmp(screen.lines[8],"Tap a key first"));
  incoming.raw[8]=2240;cycle();release();assert(!chosen.count()); // A brush chooses nothing.
  tap(7);tap(20);tap(21);tap(21);assert(chosen.count()==2&&chosen.has(7)&&chosen.has(20)&&!strcmp(screen.values[6],"2"));
  assert(palette[20].value==255&&palette[21].value==48);
  const auto others=Calibration::key(21).firm_raw_delta;
  baseline();assert(!strcmp(screen.values[4],"0/2"));
  incoming.raw[21]=2700;Calibration::update(incoming);cycle();release();assert(completed==0&&selected==count); // Not a chosen key.
  incoming.raw[7]=3650;Calibration::update(incoming);cycle();release();
  incoming.raw[20]=3300;Calibration::update(incoming);cycle();release();assert(completed==2&&light==1&&palette[20].hue==3000);
  input(Action::Select);cycle();assert(stage()==Stage::Press&&keepLight&&!strcmp(screen.lines[2],"Press purple keys"));
  incoming.raw[20]=3600;Calibration::update(incoming);cycle();release();assert(!light&&!keepLight);
  incoming.raw[3]=2300;input(Action::Select);cycle();assert(stage()==Stage::Press&&!strcmp(screen.lines[8],"Key 3 not at rest"));
  release();input(Action::Select);assert(stage()==Stage::Test&&!quiet);
  assert(Calibration::key(20).firm_raw_delta==1398&&Calibration::key(21).firm_raw_delta==others&&Calibration::summary().valid_keys==133);
  input(Action::Back);input(Action::Select);assert(!active()&&Calibration::key(20).firm_raw_delta==1448);
  assert(LittleFS.files[kCalibrationPath]==savedFile);
  // Light presses may be kept on a second flick.
  assert(begin(Mode::Few));cycle();cycle();tap(20);baseline();incoming.raw[20]=3300;Calibration::update(incoming);cycle();release();
  input(Action::Select);assert(stage()==Stage::Press);input(Action::Select);assert(stage()==Stage::Test&&Calibration::key(20).firm_raw_delta==1098);

  // Key range orders the keys, shows a firmer press and hands the weak ones to Fix a few keys.
  input(Action::Select);input(Action::Select);assert(stage()==Stage::Saving);synth=false;pending=false;fake_millis+=200;service();
  assert(stage()==Stage::Saved);cancel();
  assert(begin(Mode::Range)&&!quiet);cycle();assert(stage()==Stage::Range&&weakKeys==1&&!strcmp(screen.values[8],"1")&&palette[20].hue==0);
  input(Action::Decrease);cycle();assert(selected==20&&!strcmp(screen.values[4],"1098")&&!strcmp(screen.values[5],"76%")&&!strcmp(screen.values[6],"1"));
  input(Action::Decrease);assert(rankOf(selected)==1);input(Action::Increase);assert(selected==20);
  incoming.raw[20]=3500;cycle();release();assert(deepest==1298&&!strcmp(screen.values[7],"1298"));
  input(Action::Select);assert(stage()==Stage::Choose&&quiet&&chosen.count()==1&&chosen.has(20));
  input(Action::Back);assert(!active()&&!quiet&&!overlay);

  // Restore: refused with no copy; some keys or all, heard before it is saved.
  LittleFS.files.erase(kProtectedPath);Calibration::begin();assert(!begin(Mode::Restore)&&!quiet);
  LittleFS.files[kProtectedPath]=originalFile;Calibration::begin();
  assert(Calibration::protectedCopy()==Calibration::Protected::Factory&&Calibration::key(20).firm_raw_delta==1098&&Calibration::setRawPeak(30,1200));
  assert(begin(Mode::Restore));cycle();cycle();assert(!strcmp(screen.values[7],"Factory"));tap(20);
  input(Action::Select);assert(stage()==Stage::Test&&!quiet&&Calibration::key(20).firm_raw_delta==1448&&Calibration::key(30).firm_raw_delta==1200);
  input(Action::Back);input(Action::Select);assert(!active()&&Calibration::key(20).firm_raw_delta==1098);
  assert(begin(Mode::Restore));cycle();input(Action::Select);assert(Calibration::key(20).firm_raw_delta==1448&&Calibration::key(30).firm_raw_delta==1448);
  input(Action::Back);input(Action::Select);assert(!active());
  // Fit every prompt (including confirmation/error stages) inside the OLED's
  // twenty-character body width, with a gap before any right-aligned value.
  selected=132;selectionLimits();
  for(const Mode m:{Mode::All,Mode::Few,Mode::Restore,Mode::Range})for(unsigned i=0;i<=2*unsigned(Stage::Range)+1;++i){
    phase=Stage(i/2);mode=m;keepLight=i&1;light=i&1;screen={};draw(screen);
    assert(strlen(screen.lines[0])<=16); // Battery occupies the remaining header.
    for(unsigned row=1;row<MenuDisplay::kRows;++row){
      assert(strlen(screen.lines[row])<=20);
      if(*screen.values[row])assert(strlen(screen.lines[row])+strlen(screen.values[row])+1<=21);
    }
  }
  phase=Stage::Off;
  std::cout<<"Guided rest, firm capture, live pressure/selection, endpoint edits, rollback and explicit atomic save passed\n";
}
