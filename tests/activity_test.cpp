// The activity list: each source sets its own bit, and a notice names the
// lowest set bit so players hear about the most important one.
#include <Arduino.h>
#include <cassert>
#include <cstring>
#include <iostream>
#include "../src/app/activity.cpp"
namespace {
bool off=false,wizard=false,capture=false,lab=false,sampler=false,switching=false,editing=false,preview=false;
uint16_t web=0;uint8_t jobPhase=0;
}
namespace WebControl {uint16_t work(){return web;}}
namespace PowerControl {bool poweringOff(){return off;}}
namespace DeviceCalibration {bool active(){return wizard;}}
namespace Calibration {CalibrationSummary summary(){CalibrationSummary s{};s.active=capture;return s;}}
namespace CalibrationLab {bool active(){return lab;}}
namespace SamplerLibrary {bool busy(){return sampler;}}
namespace SynthOutput {
PresetJob presetJobState(){PresetJob job;job.phase=jobPhase;return job;}
bool pending(){return switching;}bool presetEditing(){return editing;}bool auditionHeld(){return preview;}
}
int main(){
  using namespace Activity;
  assert(!active()&&idle(0xffff)&&!*notice(0));
  struct Source {bool* flag;uint16_t bit;const char* text;};
  const Source sources[]={{&off,PoweringOff,"Powering off"},{&wizard,KeyWizard,"Calibrating keys"},{&capture,KeyCapture,"Calibrating keys"},
    {&lab,Lab,"Calibration lab open"},{&sampler,SamplerWork,"Loading sampler"},{&switching,SynthSwitch,"Starting sound"},
    {&editing,PresetEdit,"Sync is editing"},{&preview,Preview,"Previewing a sound"}};
  for(const auto& source:sources){
    *source.flag=true;assert(active()==source.bit&&!idle(source.bit)&&idle(uint16_t(~source.bit))&&!strcmp(notice(active()),source.text));
    *source.flag=false;
  }
  // A finished or failed preset job is not an activity; only a running one is.
  jobPhase=1;assert(active()==PresetJob&&!strcmp(notice(PresetJob),"Sound library busy"));
  jobPhase=2;assert(!active());jobPhase=3;assert(!active());jobPhase=0;
  // Sync's own bits pass through, each with its own text.
  for(const auto& [bit,text]:{std::pair<uint16_t,const char*>{SyncSession,"Sync has control"},{SyncTransfer,"Sync is transferring"},
      {SettingsSave,"Saving settings"},{ContentWork,"Loading setup"}}){web=bit;assert(active()==bit&&!strcmp(notice(active()),text));}
  web=0;
  // The library group covers Sync and sampler work, which exclude calibration and saves.
  assert(kLibrary==(Lab|SyncSession|SyncTransfer|SettingsSave|ContentWork|SamplerWork));
  // Several at once: the lowest bit is the one named, and masking picks among them.
  preview=switching=true;web=ContentWork;
  assert(!strcmp(notice(active()),"Loading setup")&&!strcmp(notice(active()&(SynthSwitch|Preview)),"Starting sound")&&idle(KeyWizard|kLibrary&~ContentWork));
  for(unsigned bit=0;bit<13;++bit)assert(strlen(notice(uint16_t(1u<<bit)))>0&&strlen(notice(uint16_t(1u<<bit)))<=21);
  assert(!*notice(uint16_t(1u<<14)));
  std::cout<<"Activity bits, notice order and text lengths passed\n";
}
