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
using DeviceCalibration::Mode;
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
char noticeText[21];
Mode mode=Mode::All;
HallKeySet chosen;                 // Few and Restore: the keys tapped so far.
uint16_t reference[count];         // Choose: each key's reading as the page opened.
bool referenced=false;
// A press is light when it moves under 90% as far as the key's last calibration,
// or, on a board with none, less than a healthy key should.
unsigned light=0,composingLight=0;
bool keepLight=false;              // Asked about light presses; the next flick keeps them.
uint16_t median=0,tenth=0,weak=0;  // Range: the middle key, the tenth weakest and the limit.
unsigned weakKeys=0,deepest=0;     // Keys under the limit; this visit's deepest press of the selected key.
ThresholdStrike::Config response;
Arpeggio::Config oldArp;
void tell(const char* message){notice=message;noticeUntil=millis()+1800;}
void enter(Stage next){phase=next;phaseAt=millis();cursor=count;nextCycle=0;noticeUntil=0;referenced=false;keepLight=false;}
bool wanted(unsigned key){return mode!=Mode::Few||chosen.has(key);}
unsigned target(){return mode==Mode::Few?chosen.count():count;}
unsigned rangeOf(unsigned key){return Calibration::key(key).valid?Calibration::key(key).firm_raw_delta:0;}
bool lightPress(unsigned key){
  const auto& old=backup.keys[key];const unsigned now=Calibration::capturedRawDelta(key);
  return old.valid&&old.firm_raw_delta?now*10<old.firm_raw_delta*9u:now<Calibration::weakBelow();
}
// Where a key stands from the weakest; keys that read alike count in key order.
unsigned rankOf(unsigned key){
  unsigned rank=0;for(unsigned k=0;k<count;++k)if(rangeOf(k)<rangeOf(key)||(rangeOf(k)==rangeOf(key)&&k<key))++rank;
  return rank;
}
void measureRange(){
  uint16_t (&sorted)[count]=reference;
  for(unsigned key=0;key<count;++key)sorted[key]=rangeOf(key);
  std::sort(sorted,sorted+count);
  median=sorted[count/2];tenth=sorted[9];weak=Calibration::weakBelow();
  weakKeys=std::lower_bound(sorted,sorted+count,weak)-sorted;
}
unsigned deltaFor(unsigned key){
  if(phase==Stage::Choose){const int moved=int(frame.raw[key])-int(reference[key]);return unsigned(moved<0?-moved:moved);}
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
// Notes and the arpeggiator quiet from here until the test.
bool hush(){
  if(MidiOutput::anyHeld()||Performance::status().notes||Performance::status().running||SynthOutput::pending()){tell("Release keys / busy");return false;}
  auto quietArp=oldArp;quietArp.values[Arpeggio::Enabled]=0;
  if(!Performance::configure(quietArp)){tell("Arpeggiator busy");return false;}
  MidiOutput::panic();ThresholdStrike::setOutputMuted(true);return true;
}
bool keysReleased(){
  HallScanFrame latest;if(!HallScannerRuntime::copyLatestFrame(latest)||latest.valid_count!=count){tell("Waiting for scanner");return false;}
  for(unsigned key=0;key<count;++key){
    const int delta=int(latest.raw[key])-int(Calibration::capturedRestRaw(key));
    if(delta>32||delta<-32){snprintf(noticeText,sizeof(noticeText),"Key %u not at rest",key);tell(noticeText);return false;}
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
bool begin(Mode wantedMode){
  if(active()||!Activity::idle(Activity::kLibrary|Activity::KeyCapture|Activity::SynthSwitch)||
     ThresholdStrike::manualCurve().calibrating||MidiOutput::anyHeld()||
     Performance::status().notes||Performance::status().running||!Calibration::checkpoint(backup))return false;
  oldPower=LedDiagnostics::config().power_enabled;oldMidi=MidiOutput::enabled();
  oldSynth=SynthOutput::active();oldInstrument=SynthOutput::selectedInstrument();
  oldArp=Performance::config();
  mode=wantedMode;
  if((mode==Mode::Few||mode==Mode::Range)&&!Calibration::summary().valid_keys)return false;
  if(mode==Mode::Restore&&Calibration::protectedCopy()==Calibration::Protected::None)return false;
  if((mode==Mode::Few||mode==Mode::Restore)&&!hush())return false;
  chosen={};light=deepest=0;
  changed=muted=saveFailed=false;selected=count;completed=0;lastFrame=0;
  memset(down,0,sizeof(down));BoardBringup::requestScannerStart();
  LedDiagnostics::setPowerEnabled(true);
  if(mode==Mode::Range)measureRange();
  enter(mode==Mode::All?Stage::Preview:mode==Mode::Range?Stage::Range:Stage::Choose);return true;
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
  if(phase==Stage::Range&&(action==Action::Increase||action==Action::Decrease)){
    // Down from the weakest key toward the strongest.
    const int rank=selected>=count?0:std::clamp(int(rankOf(selected))+(action==Action::Decrease?1:-1),0,int(count)-1);
    unsigned key=0;while(key<count&&rankOf(key)!=unsigned(rank))++key;
    selected=key;deepest=0;nextCycle=0;return;
  }
  if(action!=Action::Select)return;
  if(phase==Stage::Range){
    // Fix a few keys, starting from the weak ones.
    if(!hush())return;
    mode=Mode::Few;for(unsigned key=0;key<count;++key)if(rangeOf(key)<weak)chosen.add(key);
    selected=count;enter(Stage::Choose);
  }else if(phase==Stage::Choose){
    if(mode==Mode::Few){if(!chosen.count())tell("Tap a key first");else{selected=count;enter(Stage::Quiet);}return;}
    if(!Calibration::restoreProtected(chosen.count()?&chosen:nullptr)){tell("Copy can't be read");return;}
    changed=true;selected=count;ThresholdStrike::setOutputMuted(false);enter(Stage::Test);
  }else if(phase==Stage::Preview){
    if(!HallScannerRuntime::copyLatestFrame(frame)||frame.valid_count!=count){tell("Waiting for scanner");return;}
    if(hush())enter(Stage::Quiet);
  }else if(phase==Stage::Press){
    if(completed<target()){tell("Press remaining keys");return;}
    if(!keysReleased())return;
    if(light&&!keepLight){keepLight=true;return;}
    if(Calibration::finish()){ThresholdStrike::setOutputMuted(false);enter(Stage::Test);}
  }else if(phase==Stage::Test){enter(Stage::Save);
  }else if(phase==Stage::Save){
    if(!keysReleased())return;
    if(MidiOutput::anyHeld()||Performance::status().notes||Performance::status().running||SynthOutput::pending()){tell("Release keys / busy");return;}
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
    if(HallScannerRuntime::copyLatestFrame(frame)&&Calibration::start(frame,mode==Mode::Few?&chosen:nullptr)){changed=true;enter(Stage::Baseline);}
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
    nextCycle=now+33;cursor=0;composingCompleted=composingLight=0;low=4095;high=0;response=ThresholdStrike::config();
    damperStart=HallLinearization::travel16ToAdcDelta(response.pressure_start_travel16);
    for(const auto raw:frame.raw){low=std::min(low,unsigned(raw));high=std::max(high,unsigned(raw));}
    if(phase==Stage::Choose&&!referenced){memcpy(reference,frame.raw,sizeof(reference));memset(down,0,sizeof(down));referenced=true;}
    if(frame.frame_id!=lastFrame){
      // A tap has to go further than a brush to choose a key.
      const unsigned pressed=phase==Stage::Choose?64:32;
      unsigned best=count,bestDelta=pressed;
      for(unsigned key=0;key<count;++key){
        const unsigned delta=deltaFor(key);const bool hit=delta>(down[key]?32:pressed);
        if(hit&&!down[key]&&delta>bestDelta){best=key;bestDelta=delta;}
        down[key]=hit;
      }
      if(best<count&&(phase==Stage::Test||phase==Stage::Choose||phase==Stage::Range||(phase==Stage::Press&&wanted(best)))){
        if(phase==Stage::Choose)chosen.flip(best);
        if(best!=selected)deepest=0;
        selected=best;keepLight=false;MenuDisplay::activity();
      }
      if(phase==Stage::Range&&selected<count)deepest=std::max(deepest,deltaFor(selected));
      lastFrame=frame.frame_id;
    }
  }
  // Palette work is bounded independently of display formatting and scan capture.
  for(unsigned n=0;n<16&&cursor<count;++n,++cursor){
    const auto key=cursor;const unsigned delta=deltaFor(key);
    const bool captured=Calibration::capturedKeyValid(key);
    if(wanted(key)&&captured)++composingCompleted;
    auto& color=palette[key];
    if(phase==Stage::Preview||phase==Stage::Quiet||phase==Stage::Baseline){
      const unsigned position=high==low?512:(frame.raw[key]-low)*1024/(high-low);
      color={uint16_t(2400-position*2400/1024),255,255};
    }else if(phase==Stage::Choose){
      color=chosen.has(key)?HexBoardContent::Color{0,0,255}:HexBoardContent::Color{2400,255,48};
    }else if(phase==Stage::Range){
      const unsigned range=rangeOf(key);
      color=range<weak?HexBoardContent::Color{0,255,255}:range<=tenth?HexBoardContent::Color{350,255,200}:HexBoardContent::Color{1200,255,48};
      if(key==selected)color={0,0,200};
    }else if(phase==Stage::Press&&!wanted(key)){
      color={2400,255,24};
    }else if(phase==Stage::Press&&captured&&delta<=32&&lightPress(key)){
      ++composingLight;color={3000,255,255}; // Purple: press it again.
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
    completed=composingCompleted;light=composingLight;
    if(selected<count){currentDelta=deltaFor(selected);currentRaw=frame.raw[selected];currentPressure=pressureFor(selected);}
    LedDiagnostics::setCalibrationColors(palette);
  }
}
void draw(MenuDisplay::Scene& s){
  line(s,0,mode==Mode::Range?"Key range":"Calibration");
  const bool few=mode==Mode::Few;
  switch(phase){
    case Stage::Preview:
      line(s,1,"1 / 3   Check rest");line(s,2,"Live rest LED map");
      line(s,3,"Remove magnets and");line(s,4,"magnetic objects.");
      line(s,5,"Release EVERY key.");line(s,6,"Keep hands clear.");
      number(s,7,"ADC spread",high-low);line(s,8,"Offsets change color");
      footer(s,"\x1b Cancel","Baseline \x1a");break;
    case Stage::Quiet:case Stage::Baseline:
      line(s,1,few?"2 / 4   Baseline":"1 / 3   Baseline");line(s,3,"Keep ALL keys free");line(s,4,"Do not touch keys.");
      line(s,6,phase==Stage::Quiet?"Preparing capture...":"Sampling quiet rest");
      footer(s,"\x1b Cancel","");break;
    case Stage::Press:
      line(s,1,few?"3 / 4   Firm presses":"2 / 3   Firm presses");
      if(keepLight){line(s,2,"Press purple keys");line(s,3,"harder, or \x1a to keep");}
      else{line(s,2,few?"Press each lit key":"Press firmly on each");line(s,3,few?"firmly, a few times.":"key, then release.");}
      line(s,4,"Captured");snprintf(s.values[4],sizeof(s.values[4]),"%u/%u",completed,target());
      if(selected<count){number(s,5,"Key",selected);number(s,6,"Live delta",currentDelta);number(s,7,"Peak ADC",Calibration::capturedRawDelta(selected));}
      line(s,8,light?"Purple=light press":"White=down; gray=new");footer(s,"\x1b Cancel","Test \x1a");break;
    case Stage::Test:
      line(s,1,few?"4 / 4  Feel & adjust":mode==Mode::Restore?"Feel & adjust":"3 / 3  Feel & adjust");
      line(s,2,few?"Compare neighbors":"Play to test feel");line(s,3,"Press key to select");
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
    case Stage::Choose:{
      const unsigned n=chosen.count();
      if(few){line(s,1,"1 / 4   Choose keys");line(s,2,"Tap each key that");line(s,3,"feels off. Tap again");line(s,4,"to leave it out.");}
      else{line(s,1,"Restore keys");line(s,2,"Tap the keys to");line(s,3,"restore, or none for");line(s,4,"all 133.");
        line(s,7,"From");snprintf(s.values[7],sizeof(s.values[7]),"%s",Calibration::protectedCopy()==Calibration::Protected::Factory?"Factory":"Original");}
      number(s,6,"Chosen",n);
      footer(s,"\x1b Cancel",few?"Measure \x1a":n?"Restore \x1a":"Restore all \x1a");break;}
    case Stage::Range:
      line(s,1,"Press a key, or \x18\x19");line(s,2,"from the weakest.");
      if(selected<count){
        number(s,3,"Key",selected);number(s,4,"Range",rangeOf(selected));
        number(s,5,"Of a typical key",median?(rangeOf(selected)*100+median/2)/median:0,"%");
        number(s,6,"From weakest",rankOf(selected)+1);number(s,7,"This press",deepest);}
      snprintf(s.lines[8],sizeof(s.lines[8]),"Keys below %u",weak);snprintf(s.values[8],sizeof(s.values[8]),"%u",weakKeys);
      footer(s,"\x1b Back","Fix a few \x1a");break;
    case Stage::Off:break;
  }
  if(noticeUntil&&int32_t(noticeUntil-millis())>0)line(s,8,notice);
}
}
