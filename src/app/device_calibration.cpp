#include "activity.h"
#include "device_calibration.h"
#include "../config/hardware.h"
#include "../calibration/calibration.h"
#include "../calibration/linearization_lut.h"
#include "../scanner/pressure_mapping.h"
#include "led_diagnostics.h"
#include "board_bringup.h"
#include "midi_output.h"
#include "synth_output.h"
#include "performance.h"
#include "threshold_strike.h"
#include "web_control.h"
#include <algorithm>
#include <stdio.h>
#include <string.h>

namespace {
using DeviceCalibration::Stage;
constexpr unsigned count=HexBoardHardware::kMainKeyCount;
Stage phase=Stage::Off,discardReturn=Stage::Preview;
Calibration::Snapshot backup;
HallScanFrame frame;
HexBoardContent::Color palette[count];
bool down[count]={};
bool oldPower=false,oldMidi=false,oldSynth=false,muted=false,changed=false,saveFailed=false;
bool resumeBend=false;
float oldBend=0;
MusicalSpi::Instrument oldInstrument;
unsigned selected=count,cursor=count,completed=0,low=0,high=0;
unsigned composingCompleted=0;
uint16_t currentDelta=0,currentRaw=0,currentPressure=0;
uint16_t damperStart=0;
uint32_t lastFrame=0,nextCycle=0,phaseAt=0,noticeUntil=0;
const char* notice="";
ThresholdStrike::Config response;
Arpeggio::Config oldArp;
void tell(const char* message){notice=message;noticeUntil=millis()+1800;}
void enter(Stage next){phase=next;phaseAt=millis();cursor=count;nextCycle=0;noticeUntil=0;}
unsigned deltaFor(unsigned key){
  const int delta=int(frame.raw[key])-int(Calibration::capturedRestRaw(key));
  return phase==Stage::Press?unsigned(delta<0?-delta:delta):
    unsigned(std::max(0,Calibration::key(key).polarity<0?-delta:delta));
}
uint16_t pressureFor(unsigned key){
  uint16_t travel=0;if(!Calibration::travel16(key,frame.raw[key],travel))return 0;
  const auto& c=Calibration::key(key);
  return hallPressureCurve16(response.pressure_mode==HallPressureMode::Damper?
    hallDamperRawPressure16(frame.raw[key],c.baseline,c.polarity,
      damperStart,hallDamperEndAdc(c.firm_raw_delta,response.pressure_damper_end16)):
    hallPressure16(travel,response.pressure_mode,response.pressure_start_travel16,hallFullTravelEnd(c.firm_endpoint,response.pressure_full_end16),response.pressure_damper_end16),ThresholdStrike::pressureCurve());
}
void restoreSound(){if(!muted)return;MidiOutput::setEnabled(oldMidi);if(oldSynth){SynthOutput::requestStart(oldInstrument);resumeBend=true;}muted=false;}
void close(bool rollback){
  ThresholdStrike::setOutputMuted(false);
  if(changed)MidiOutput::panic();
  if(rollback&&changed)Calibration::restore(backup);
  LedDiagnostics::setCalibrationColors(nullptr);LedDiagnostics::setLightsOn(oldPower);
  restoreSound();Performance::configure(oldArp);phase=Stage::Off;
}
bool keysReleased(){
  HallScanFrame latest;if(!HallScannerRuntime::copyLatestFrame(latest)||latest.valid_count!=count)return false;
  for(unsigned key=0;key<count;++key){
    const int delta=int(latest.raw[key])-int(Calibration::capturedRestRaw(key));
    if(delta>32||delta<-32)return false;
  }
  return true;
}
void line(MenuDisplay::Scene& s,unsigned row,const char* text){snprintf(s.lines[row],sizeof(s.lines[row]),"%s",text);}
void number(MenuDisplay::Scene& s,unsigned row,const char* label,unsigned value,const char* suffix=""){
  line(s,row,label);snprintf(s.values[row],sizeof(s.values[row]),"%u%s",value,suffix);
}
void footer(MenuDisplay::Scene& s,const char* left,const char* right){line(s,MenuDisplay::kFooter,left);snprintf(s.values[MenuDisplay::kFooter],sizeof(s.values[MenuDisplay::kFooter]),"%s",right);}
}
namespace DeviceCalibration {
bool active(){return phase!=Stage::Off;}
Stage stage(){return phase;}
bool begin(){
  if(active()||!Activity::idle(Activity::kLibrary|Activity::KeyCapture|Activity::SynthSwitch)||
     ThresholdStrike::manualCurve().calibrating||MidiOutput::anyHeld()||
     Performance::status().notes||Performance::status().running||!Calibration::checkpoint(backup))return false;
  oldPower=LedDiagnostics::config().power_enabled;oldMidi=MidiOutput::enabled();
  oldSynth=SynthOutput::active();oldInstrument=SynthOutput::selectedInstrument();
  oldArp=Performance::config();
  changed=muted=saveFailed=false;selected=count;completed=0;lastFrame=0;
  memset(down,0,sizeof(down));BoardBringup::requestScannerStart();
  LedDiagnostics::setPowerEnabled(true);enter(Stage::Preview);return true;
}
void cancel(){if(active()&&phase!=Stage::Saving)close(phase!=Stage::Saved);}
void input(MenuNavigation::Action action){
  using MenuNavigation::Action;
  if(!active()||action==Action::None)return;
  if(action==Action::Back){
    if(phase==Stage::Saving)return;
    if(phase==Stage::Saved){close(false);return;}
    if(phase==Stage::Save||phase==Stage::Discard){enter(phase==Stage::Save?Stage::Test:discardReturn);return;}
    if(!changed){close(false);return;}
    discardReturn=phase;enter(Stage::Discard);return;
  }
  if(phase==Stage::Test&&(action==Action::Increase||action==Action::Decrease)){
    if(selected>=count){tell("Press key to select");return;}
    const int value=int(Calibration::key(selected).firm_raw_delta)+(action==Action::Increase?1:-1);
    if(value<0||value>4095||!Calibration::setRawPeak(selected,value))tell("Endpoint at limit");
    nextCycle=0;return;
  }
  if(action!=Action::Select)return;
  if(phase==Stage::Preview){
    if(!HallScannerRuntime::copyLatestFrame(frame)||frame.valid_count!=count){tell("Waiting for scanner");return;}
    if(MidiOutput::anyHeld()||Performance::status().notes||Performance::status().running||SynthOutput::pending()){tell("Release keys / busy");return;}
    auto quietArp=oldArp;quietArp.values[Arpeggio::Enabled]=0;
    if(!Performance::configure(quietArp)){tell("Arpeggiator busy");return;}
    MidiOutput::panic();ThresholdStrike::setOutputMuted(true);enter(Stage::Quiet);
  }else if(phase==Stage::Press){
    if(completed<count){tell("Press remaining keys");return;}
    if(!keysReleased()){tell("Release all keys");return;}
    if(Calibration::finish()){ThresholdStrike::setOutputMuted(false);enter(Stage::Test);}
  }else if(phase==Stage::Test){enter(Stage::Save);
  }else if(phase==Stage::Save){
    if(!keysReleased()||MidiOutput::anyHeld()||Performance::status().notes||Performance::status().running||SynthOutput::pending()){tell("Release keys / busy");return;}
    oldSynth=SynthOutput::active();oldInstrument=SynthOutput::selectedInstrument();
    oldBend=SynthOutput::bendSemitones();
    MidiOutput::setEnabled(false);if(oldSynth)SynthOutput::requestStop();muted=true;enter(Stage::Saving);
  }else if(phase==Stage::Saved){close(false);
  }else if(phase==Stage::Discard){close(true);}
}
void service(){
  if(resumeBend&&!SynthOutput::pending()&&SynthOutput::active()){SynthOutput::bend(oldBend);resumeBend=false;}
  if(!active())return;
  const uint32_t now=millis();
  if(phase==Stage::Quiet){
    if(HallScannerRuntime::copyLatestFrame(frame)&&Calibration::start(frame)){changed=true;enter(Stage::Baseline);}
  }
  if(phase==Stage::Baseline&&!strcmp(Calibration::statusText(),"running"))enter(Stage::Press);
  // The only flash operation is an explicit save, with keys released and the
  // synth stopped. Give the asynchronous OLED time to show the maintenance step.
  if(phase==Stage::Saving&&!SynthOutput::active()&&!SynthOutput::pending()&&now-phaseAt>=150){
    saveFailed=!Calibration::save();restoreSound();enter(saveFailed?Stage::Save:Stage::Saved);
  }
  if(cursor==count){
    if(int32_t(now-nextCycle)<0)return;
    if(!HallScannerRuntime::copyLatestFrame(frame)||frame.valid_count!=count)return;
    nextCycle=now+33;cursor=0;composingCompleted=0;low=4095;high=0;response=ThresholdStrike::config();
    damperStart=HallLinearization::travel16ToAdcDelta(response.pressure_start_travel16);
    for(const auto raw:frame.raw){low=std::min(low,unsigned(raw));high=std::max(high,unsigned(raw));}
    if(frame.frame_id!=lastFrame){
      unsigned best=count,bestDelta=32;
      for(unsigned key=0;key<count;++key){
        const unsigned delta=deltaFor(key);const bool hit=delta>32;
        if(hit&&!down[key]&&delta>bestDelta){best=key;bestDelta=delta;}
        down[key]=hit;
      }
      if(best<count&&(phase==Stage::Press||phase==Stage::Test)){selected=best;MenuDisplay::activity();}
      lastFrame=frame.frame_id;
    }
  }
  // Palette work is bounded independently of display formatting and scan capture.
  for(unsigned n=0;n<16&&cursor<count;++n,++cursor){
    const auto key=cursor;const unsigned delta=deltaFor(key);
    if(Calibration::capturedKeyValid(key))++composingCompleted;
    auto& color=palette[key];
    if(phase==Stage::Preview||phase==Stage::Quiet||phase==Stage::Baseline){
      const unsigned position=high==low?512:(frame.raw[key]-low)*1024/(high-low);
      color={uint16_t(2400-position*2400/1024),255,255};
    }else if(phase==Stage::Press){
      const unsigned peak=Calibration::capturedRawDelta(key);
      color=peak<=8?HexBoardContent::Color{0,0,64}:HexBoardContent::Color{uint16_t(2400-std::min(peak,1600u)*2400/1600),255,255};
      if(delta>32)color={0,0,255}; // Active key white; retained endpoint color on release.
    }else{
      const auto p=pressureFor(key);
      color=!Calibration::key(key).valid?HexBoardContent::Color{0,255,128}:
        delta>32?HexBoardContent::Color{uint16_t(1200-unsigned(p)*1200/65535),255,255}:
        HexBoardContent::Color{2400,255,48};
      if(key==selected&&delta<=32)color={0,0,160}; // Selected key remains findable after release.
    }
  }
  if(cursor==count){
    completed=composingCompleted;
    if(selected<count){currentDelta=deltaFor(selected);currentRaw=frame.raw[selected];currentPressure=pressureFor(selected);}
    LedDiagnostics::setCalibrationColors(palette);
  }
}
void draw(MenuDisplay::Scene& s){
  line(s,0,"Calibration");
  switch(phase){
    case Stage::Preview:
      line(s,1,"1 / 3   Check rest");line(s,2,"Live rest LED map");
      line(s,3,"Remove magnets and");line(s,4,"magnetic objects.");
      line(s,5,"Release EVERY key.");line(s,6,"Keep hands clear.");
      number(s,7,"ADC spread",high-low);line(s,8,"Offsets change color");
      footer(s,"\x1b Cancel","Baseline \x1a");break;
    case Stage::Quiet:case Stage::Baseline:
      line(s,1,"1 / 3   Baseline");line(s,3,"Keep ALL keys free");line(s,4,"Do not touch keys.");
      line(s,6,phase==Stage::Quiet?"Preparing capture...":"Sampling quiet rest");
      footer(s,"\x1b Cancel","");break;
    case Stage::Press:
      line(s,1,"2 / 3   Firm presses");line(s,2,"Press firmly on each");line(s,3,"key, then release.");
      number(s,4,"Captured",completed,"/133");
      if(selected<count){number(s,5,"Key",selected);number(s,6,"Live delta",currentDelta);number(s,7,"Peak ADC",Calibration::capturedRawDelta(selected));}
      line(s,8,"White=down; gray=new");footer(s,"\x1b Cancel","Test \x1a");break;
    case Stage::Test:
      line(s,1,"3 / 3  Feel & adjust");line(s,2,"Play to test feel");line(s,3,"Press key to select");
      if(selected<count){number(s,4,"Key",selected);number(s,5,"ADC reading",currentRaw);
        number(s,6,"End ADC",Calibration::key(selected).firm_raw_delta);s.edited=6;
        number(s,7,"Pressure",unsigned(currentPressure)*100/65535,"%");}
      line(s,8,response.pressure_mode==HallPressureMode::Off?"Pressure mode is Off":"\x18 Harder  \x19 Softer");
      footer(s,"\x1b Cancel","Finish \x1a");break;
    case Stage::Save:
      line(s,2,saveFailed?"Save failed. Retry?":"Happy with the feel?");line(s,3,"Release all keys.");
      line(s,5,"Save calibration for");line(s,6,"next power-on.");footer(s,"\x1b Test","Save \x1a");break;
    case Stage::Saving:line(s,3,"Saving to flash...");line(s,5,"Keep power connected");break;
    case Stage::Saved:line(s,3,"Calibration saved");number(s,5,"Keys",Calibration::summary().valid_keys,"/133");footer(s,"\x1b Done","Done \x1a");break;
    case Stage::Discard:line(s,2,"Discard changes?");line(s,4,"Previous calibration");line(s,5,"will be restored.");footer(s,"\x1b Continue","Discard \x1a");break;
    case Stage::Off:break;
  }
  if(noticeUntil&&int32_t(noticeUntil-millis())>0)line(s,8,notice);
}
}
