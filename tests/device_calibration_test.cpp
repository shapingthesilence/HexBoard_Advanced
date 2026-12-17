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
  // Fit every prompt (including confirmation/error stages) inside the OLED's
  // twenty-character body width, with a gap before any right-aligned value.
  for(unsigned i=0;i<=unsigned(Stage::Discard);++i){
    phase=Stage(i);screen={};draw(screen);
    assert(strlen(screen.lines[0])<=16); // Battery occupies the remaining header.
    for(unsigned row=1;row<MenuDisplay::kRows;++row){
      assert(strlen(screen.lines[row])<=20);
      if(*screen.values[row])assert(strlen(screen.lines[row])+strlen(screen.values[row])+1<=21);
    }
  }
  phase=Stage::Off;
  std::cout<<"Guided rest, firm capture, live pressure/selection, endpoint edits, rollback and explicit atomic save passed\n";
}
