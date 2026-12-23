// Sketchbook playback setup: previews of an idea's sound and content over the
// player's, their restore and Recall's keep. Fakes stand in for SynthOutput
// (the audition hold and preset jobs) and WebControl (content previews).
#include <cassert>
#include <cstring>
#include <Arduino.h>
#include "../src/app/sketch_setup.cpp"
#include "../src/app/user_settings.h"
#include "../src/app/dynamic_tuning.h"
#include "../src/app/activity.cpp"
// Activity sources this suite does not exercise.
namespace SynthOutput {bool presetEditing(){return false;}}
namespace UserSettings {Values stored;const Values& get(){return stored;}}
namespace PowerControl {bool poweringOff(){return false;}}
namespace CalibrationLab {bool active(){return false;}}
namespace DeviceCalibration {bool active(){return false;}}

namespace {
using SynthOutput::SoundChoice;
SoundChoice selected{0,1};            // The player's selection.
bool ready=true;uint32_t signature=77; // Audio has the whole sound; the playing patch.
bool held=false,running=true,synthPending=false,samplerBusy=false,refuse=false;
SynthOutput::PresetJob job;MusicalSpi::Instrument instrument{};unsigned samplerSlot=0;SynthOutput::SamplerStatus samplerState;
unsigned previews=0,restores=0,selects=0,releases=0,confirms=0,starts=0,stops=0;SoundChoice lastLoad;
SoundChoice loadedIdentity; // What a finished preview reports it loaded.
int previewResult=1;unsigned setupPreviews=0,contentEnds=0,recalls=0;bool applying=false,recallOk=true;WebControl::Setup lastSetup,previewed;
bool sameSetup(const WebControl::Setup& a,const WebControl::Setup& b){
  return !memcmp(a.tuning,b.tuning,16)&&!memcmp(a.layout,b.layout,16)&&!memcmp(a.scale,b.scale,16)&&a.key==b.key&&a.color==b.color&&a.lock==b.lock&&a.transpose==b.transpose;
}
}
namespace SynthOutput {
PresetJob presetJobState(){return job;}
SoundChoice selectedPreset(){return selected;}
bool auditionHeld(){return held;}
void releaseAudition(){held=false;++releases;}
bool restoreAudition(){if(!held||refuse)return false;++restores;job={};job.phase=1;return true;}
bool requestPresetPreview(SoundChoice c){if(refuse)return false;held=true;++previews;lastLoad=c;if(c.medium!=3){job={};job.phase=1;}return true;}
bool requestPresetSelection(SoundChoice c){if(refuse)return false;++selects;lastLoad=c;if(c.medium!=3){job={};job.phase=1;}return true;}
SoundChoice previewedPreset(){return held?loadedIdentity:SoundChoice{};}
bool confirmSamplerPreview(SoundChoice c){++confirms;selected=c;return true;}
bool pending(){return synthPending;}
bool requestStart(MusicalSpi::Instrument){if(refuse)return false;++starts;synthPending=true;return true;}
void requestStop(){++stops;running=false;}
bool faultStop=false;bool faultStopped(){return faultStop&&!running;}
bool active(){return running;}
bool playable(){return running&&ready;}
uint32_t soundSignature(){return signature;}
MusicalSpi::Instrument selectedInstrument(){return instrument;}
SamplerStatus samplerStatus(){return samplerState;}
}
namespace SamplerLibrary {bool busy(){return samplerBusy;}unsigned selected(){return samplerSlot;}}
namespace Calibration {CalibrationSummary summary(){return {};}}
namespace WebControl {
uint16_t work(){return 0;}
// Like the real one: a setup already previewed loads nothing again.
int previewSetup(const Setup& s){++setupPreviews;lastSetup=s;if(previewResult>0&&!sameSetup(s,previewed)){previewed=s;applying=true;}return previewResult;}
bool contentApplying(){return applying;}
void endContentPreview(){++contentEnds;previewed={};}
bool recallSetup(const Setup& s){++recalls;lastSetup=s;return recallOk;}
}

namespace {
uint32_t now=1000;
void finish(bool ok=true){job.phase=ok?2:3;}
SketchSetup::Want idea(uint16_t slot,uint8_t layout){
  SketchSetup::Want w;w.sound={slot,1};w.hasContent=true;w.content.layout[0]=layout;w.content.key=3;return w;
}
void prepare(const SketchSetup::Want& w){SketchSetup::want()=w;SketchSetup::prepare(now);}
const char* keep(const SketchSetup::Want& w){SketchSetup::want()=w;return SketchSetup::keep(now);}
void reset(){
  SketchSetup::reset();selected={0,1};held=false;running=ready=true;signature=77;synthPending=samplerBusy=refuse=false;job={};
  instrument={};samplerSlot=0;samplerState={};previews=restores=selects=releases=confirms=starts=stops=0;loadedIdentity={};
  previewResult=1;setupPreviews=contentEnds=recalls=0;applying=false;recallOk=true;previewed={};now=1000;
}
}

int main(){
  // An idea kept with another sound and layout: both preview, and playback
  // waits until both have loaded.
  reset();
  prepare(idea(5,7));
  assert(previews==1&&lastLoad.slot==5&&held&&setupPreviews==1&&lastSetup.layout[0]==7&&lastSetup.key==3);
  assert(SketchSetup::loading(now)&&SketchSetup::held());
  finish();SketchSetup::service(++now);assert(SketchSetup::loading(now)); // Content still resolving.
  applying=false;SketchSetup::service(++now);assert(!SketchSetup::loading(now)&&!*SketchSetup::takeNotice());
  assert(SketchSetup::sound().slot==5); // A keep while it plays records what was heard.
  // Playing it again loads nothing.
  prepare(idea(5,7));assert(previews==1&&!SketchSetup::loading(now));
  // Leaving restores the player's sound and content, then lets the audition go.
  SketchSetup::restore(now);assert(restores==1&&contentEnds==1&&held);
  finish();SketchSetup::service(++now);assert(!held&&releases==1&&!SketchSetup::held());
  SketchSetup::service(++now);assert(restores==1&&contentEnds==1);

  // A preset asked for by slot is known by the identity it loaded with, and
  // matches the same request afterwards, so nothing loads again.
  reset();
  prepare(idea(6,0));loadedIdentity={6,1};loadedIdentity.id.words[0]=0x80000006u;
  finish();applying=false;SketchSetup::service(++now);
  assert(SketchSetup::sound()==loadedIdentity&&SketchSetup::sound().id);
  prepare(idea(6,0));assert(previews==1&&!SketchSetup::loading(now));

  // The player's own sound: nothing loads. A busy synth is retried until it frees.
  reset();
  prepare(idea(0,0));assert(!previews&&SketchSetup::loading(now));
  applying=false;SketchSetup::service(++now);assert(!SketchSetup::loading(now));
  synthPending=true;prepare(idea(9,0));assert(!previews&&SketchSetup::loading(now));
  synthPending=false;SketchSetup::service(++now);assert(previews==1&&lastLoad.slot==9);
  // Back to an idea with the player's sound: the held original returns exactly.
  finish();SketchSetup::service(++now);
  prepare(idea(0,0));assert(restores==1&&SketchSetup::loading(now));
  finish();SketchSetup::service(++now);applying=false;SketchSetup::service(++now);
  assert(!held&&releases==1&&!SketchSetup::loading(now));

  // A preview that fails is not retried; playback starts with a notice.
  reset();applying=false;previewResult=1;
  prepare(idea(4,0));finish(false);job.error=6;applying=false;
  SketchSetup::service(++now);assert(!SketchSetup::loading(now)&&!strcmp(SketchSetup::takeNotice(),"Recall to hear sound"));
  SketchSetup::service(++now);assert(previews==1&&!*SketchSetup::takeNotice());
  // An edited sound plays on the player's; a missing tuning plays on the player's layout.
  reset();previewResult=-1;
  SketchSetup::Want edited=idea(0,2);edited.sound={};
  prepare(edited);assert(!previews&&!SketchSetup::loading(now)&&!strcmp(SketchSetup::takeNotice(),"Tuning not found"));
  reset();edited.hasContent=false;prepare(edited);
  assert(!SketchSetup::loading(now)&&!strcmp(SketchSetup::takeNotice(),"Sound was edited")&&!setupPreviews);
  // A stopped synth is no reason for silence. An idea's sound previews from it
  // (the load starts the engine) and its restore leaves the synth as it was.
  reset();running=false;prepare(idea(6,1));assert(previews==1&&setupPreviews==1&&SketchSetup::loading(now));
  running=true;finish();applying=false;SketchSetup::service(++now);assert(!SketchSetup::loading(now));
  SketchSetup::restore(now);assert(restores==1);finish();SketchSetup::service(++now);assert(!held&&!stops);
  // An edited idea plays on the player's sound: the stopped synth starts for it
  // and stops again once the Sketchbook lets go of the setup.
  reset();running=false;SketchSetup::Want own=idea(0,0);own.sound={};
  prepare(own);assert(starts==1&&SketchSetup::loading(now)&&SketchSetup::held());
  SketchSetup::service(++now);assert(starts==1&&SketchSetup::loading(now)); // Still starting.
  synthPending=false;running=true;applying=false;SketchSetup::service(++now);SketchSetup::service(++now);assert(!SketchSetup::loading(now));
  SketchSetup::restore(now);assert(stops==1&&!running&&!SketchSetup::held());
  // One a fault stopped stays on after the Sketchbook: the player never turned it off.
  reset();running=false;SynthOutput::faultStop=true;prepare(own);SynthOutput::faultStop=false;synthPending=false;running=true;applying=false;
  SketchSetup::service(++now);SketchSetup::service(++now);SketchSetup::restore(now);assert(starts==1&&!stops&&running);
  // Recall keeps a synth started for the idea running.
  reset();running=false;prepare(own);synthPending=false;running=true;applying=false;SketchSetup::service(++now);
  keep(own);SketchSetup::restore(now);assert(starts==1&&!stops&&running);
  // A synth that does not start plays nothing, with a notice, and is not retried.
  reset();running=false;prepare(own);synthPending=false;applying=false;SketchSetup::service(++now);
  assert(!SketchSetup::loading(now)&&!strcmp(SketchSetup::takeNotice(),"Sound unavailable"));
  SketchSetup::service(++now);assert(starts==1&&!SketchSetup::loading(now));

  // A started synth refuses notes until audio has the whole sound: the idea waits for that.
  reset();running=false;prepare(own);synthPending=false;running=true;ready=applying=false;
  for(unsigned i=0;i<800;++i)SketchSetup::service(now+=2);
  assert(starts==1&&SketchSetup::loading(now));
  ready=true;SketchSetup::service(++now);assert(!SketchSetup::loading(now));
  // An idea's sound that cannot load into a stopped synth: the player's own plays it.
  reset();running=false;prepare(idea(4,0));assert(previews==1);finish(false);applying=false;
  SketchSetup::service(++now);assert(restores==1&&SketchSetup::loading(now)); // Back to the player's sound first.
  finish();SketchSetup::service(++now);assert(!held&&starts==1&&SketchSetup::loading(now));
  synthPending=false;running=true;SketchSetup::service(++now);SketchSetup::service(++now);
  assert(!SketchSetup::loading(now)&&previews==1&&!strcmp(SketchSetup::takeNotice(),"Sound unavailable"));
  SketchSetup::restore(now);assert(stops==1&&!running&&!SketchSetup::held());

  // An unsaved sound the idea keeps loads like a preset, with no notice.
  SketchSetup::Want kept=idea(12,0);kept.sound={12,SynthOutput::kIdeaSound};kept.patch={500,uint8_t(instrument)};
  reset();prepare(kept);assert(previews==1&&lastLoad==kept.sound);finish();applying=false;SketchSetup::service(++now);
  assert(!SketchSetup::loading(now)&&!*SketchSetup::takeNotice()&&SketchSetup::sound()==kept.sound);
  // Still playing as it was kept: nothing loads, and Recall has nothing to select.
  reset();signature=500;prepare(kept);applying=false;SketchSetup::service(++now);assert(!previews&&!SketchSetup::loading(now));
  assert(!*keep(kept)&&!selects);
  // The same words under another engine are another sound.
  reset();signature=500;instrument=MusicalSpi::Instrument::Sampler;prepare(kept);assert(previews==1);
  // The player's unsaved sound is restored, not loaded, for an idea that kept it.
  reset();signature=500;prepare(idea(5,0));assert(previews==1);finish();applying=false;SketchSetup::service(++now);signature=900;
  prepare(kept);assert(previews==1&&restores==1);finish();signature=500;SketchSetup::service(++now);SketchSetup::service(++now);
  applying=false;assert(!SketchSetup::loading(now)&&previews==1&&!held);
  // From a stopped synth there is no such sound to return to: it loads, once.
  reset();signature=500;running=false;prepare(kept);assert(previews==1);running=true;finish();applying=false;SketchSetup::service(++now);
  assert(!SketchSetup::loading(now)&&previews==1&&!restores);

  // A load that never settles stops waiting after the window, and nothing
  // is requested once playback has started.
  reset();refuse=true;prepare(idea(8,0));applying=false;
  assert(SketchSetup::loading(now));
  now+=SketchSetup::kLoadTimeoutMs;SketchSetup::service(now);assert(!SketchSetup::loading(now)&&!strcmp(SketchSetup::takeNotice(),"Setup busy"));
  refuse=false;SketchSetup::service(++now);assert(!previews);

  // The sound browser's audition is left alone.
  reset();held=true;prepare(idea(3,0));applying=false;
  SketchSetup::service(++now);assert(!previews&&!SketchSetup::loading(now)&&SketchSetup::held()); // Only the content.
  SketchSetup::restore(now);assert(!restores&&contentEnds==1&&held);

  // Recall keeps a previewed preset: it selects it for real, then lets the
  // audition go so leaving restores nothing.
  reset();prepare(idea(5,7));finish();applying=false;SketchSetup::service(++now);
  assert(!*keep(idea(5,7))&&selects==1&&recalls==1);
  finish();SketchSetup::service(++now);assert(!held&&releases==1&&!SketchSetup::held());
  SketchSetup::restore(now);assert(!restores&&contentEnds==0);
  // A previewed sampler instrument is confirmed in place.
  reset();SketchSetup::Want sampled=idea(2,0);sampled.sound={2,3};
  prepare(sampled);instrument=MusicalSpi::Instrument::Sampler;samplerSlot=2;applying=false;SketchSetup::service(++now);
  assert(!SketchSetup::loading(now));
  assert(!*keep(sampled)&&confirms==1&&!held&&!selects);
  // Without a preview Recall selects only what differs, and refuses while busy.
  reset();assert(!*keep(idea(0,1))&&!selects&&recalls==1);
  synthPending=true;assert(!strcmp(keep(idea(4,1)),"Synth busy. Retry.")&&recalls==1);
  synthPending=false;assert(!*keep(idea(4,1))&&selects==1);
  // A failed selection keeps the hold, so leaving still restores the player's sound.
  reset();prepare(idea(5,0));finish();applying=false;SketchSetup::service(++now);
  assert(!*keep(idea(5,0)));finish(false);SketchSetup::service(++now);
  assert(held&&!strcmp(SketchSetup::takeNotice(),"Recall failed"));
  SketchSetup::restore(now);assert(restores==1);

  // Standby drops the hold without loading; power-up recalls the stored setup.
  reset();prepare(idea(5,0));SketchSetup::reset();assert(!held&&!SketchSetup::held());

  // Dynamic JI: an idea's switch and ratios apply while it plays; the player's
  // switch and the tuning's ratios come back after, Recall setup included.
  {
    const uint8_t own[]={7,3,'O','w','n',2,1,3,0,2,0};constexpr uint8_t table=JiRatios::kTable;
    UserSettings::stored.dynamicJi=0;DynamicTuning::configure(false);
    auto tuned=idea(5,7);tuned.hasJi=true;tuned.jiOn=true;tuned.jiRatios=7;
    reset();prepare(tuned);assert(DynamicTuning::enabled()&&DynamicTuning::ratios()==7);
    SketchSetup::restore(now);assert(!DynamicTuning::enabled()&&DynamicTuning::ratios()==5);
    // The idea's tuning arrives while it plays, with the table it was played with.
    tuned.jiRatios=table;reset();prepare(tuned);assert(DynamicTuning::ratios()==5);
    DynamicTuning::tuning(own,sizeof(own));assert(DynamicTuning::ratios()==table);
    DynamicTuning::configure(true);SketchSetup::restore(now);assert(DynamicTuning::enabled()&&DynamicTuning::ratios()==7);
    DynamicTuning::tuning(nullptr,0);tuned.jiRatios=7;
    // An idea from before Dynamic JI plays with the player's.
    DynamicTuning::chooseRatios(3);reset();prepare(idea(5,7));assert(DynamicTuning::enabled()&&DynamicTuning::ratios()==3);
    SketchSetup::restore(now);DynamicTuning::configure(false);DynamicTuning::chooseRatios(5);
    reset();prepare(tuned);finish();applying=false;SketchSetup::service(++now);
    assert(!*keep(tuned)&&!DynamicTuning::enabled()&&DynamicTuning::ratios()==5&&!UserSettings::stored.dynamicJi);
    SketchSetup::restore(now);assert(!DynamicTuning::enabled()&&DynamicTuning::ratios()==5);
  }
  return 0;
}
