#include "sketch_setup.h"
#include "sound_notice.h"
#include "activity.h"
#include "sampler_library.h"
#include "dynamic_tuning.h"
#include "../calibration/calibration.h"

namespace SketchSetup {
namespace {
using SynthOutput::SoundChoice;
// One sound job at a time, tracked like the sound browser's auditions.
enum class Job : uint8_t { Idle, Preview, Select, Restore, Start };
Job job=Job::Idle;
// The idea asked for, filled in place: one copy in RAM and none on core 0's stack.
Want request;
SoundChoice working;   // The job's sound.
SoundChoice audible;   // What our preview made audible.
SoundChoice player;    // The player's sound when our preview began,
Want::Patch playerPatch; // saved or not.
bool ours=false;          // We hold SynthOutput's audition.
bool contentHeld=false;   // We asked for a content preview.
bool aimIdea=false;       // Converge on the idea's setup (false: the player's).
bool failed=false;        // The idea's sound could not load: not retried for this idea.
bool startTried=false;    // The player's stopped synth was started, or refused, for this idea.
bool started=false;       // We started a synth the player had stopped: stopped again on restore. One a fault stopped stays on.
bool soundWaiting=false,contentWaiting=false,contentStarted=false;
uint32_t jobAt=0,since=0;
const char* notice="";
// Dynamic JI: the idea's switch and ratios while it plays; the player's switch
// and the tuning's ratios after, Recall setup included: no idea changes them.
void holdJi(){if(request.hasJi)DynamicTuning::borrow(request.jiOn,request.jiRatios);}

Want::Patch livePatch(){
  Want::Patch p;if(SynthOutput::active()){p.signature=SynthOutput::soundSignature();p.engine=uint8_t(SynthOutput::selectedInstrument());}
  return p;
}
bool wanted(const Want::Patch& p){return p.signature&&p.signature==request.patch.signature&&p.engine==request.patch.engine;}
bool live(){return request.patch.signature&&wanted(livePatch());}
// Notes are refused until audio has the whole sound, well after the synth starts.
void waitPlayable(){if(SynthOutput::playable())soundWaiting=false;}
bool synthFree(){
  using namespace Activity;
  return idle(SynthSwitch|PresetJob|KeyCapture|kLibrary);
}
void finishJob(uint32_t now){
  if(job==Job::Idle)return;
  if(job==Job::Start){
    if(SynthOutput::pending()&&now-jobAt<kLoadTimeoutMs)return;
    if(!SynthOutput::active()){soundWaiting=false;notice="Sound unavailable";}
    job=Job::Idle;return;
  }
  const bool sampler=working.medium==3&&job!=Job::Restore;
  const auto state=SynthOutput::presetJobState();
  bool finished,ok;
  if(sampler){
    const bool matches=SynthOutput::active()&&SynthOutput::selectedInstrument()==MusicalSpi::Instrument::Sampler&&SamplerLibrary::selected()==working.slot;
    ok=matches&&SynthOutput::playable();
    finished=!SynthOutput::pending()&&(ok||!matches||SynthOutput::samplerStatus().phase==3||now-jobAt>kSamplerTimeoutMs);
  }else{finished=state.phase!=SynthOutput::kPresetWorking;ok=state.phase==SynthOutput::kPresetDone;}
  if(!finished)return;
  if(job==Job::Restore){SynthOutput::releaseAudition();ours=false;audible={};if(!ok)notice="Restore failed";}
  else if(job==Job::Preview){
    // A stored preset is known by the identity it loaded with, even if it was asked for by slot.
    if(ok){const SoundChoice loaded=sampler?SoundChoice{}:SynthOutput::previewedPreset();audible=loaded?loaded:working;}
    else{audible={};failed=true;notice=!sampler&&state.error==SynthOutput::kPreviewNeedsPcm?"Recall to hear sound":SoundNotice::unavailable(sampler,state.error,"Sound unavailable");}
  }else if(ok&&(working.medium!=3||SynthOutput::confirmSamplerPreview(working))){
    if(ours)SynthOutput::releaseAudition();ours=false;audible={};
  }else notice=SoundNotice::unavailable(sampler,state.error,"Recall failed");
  job=Job::Idle;working={};
}
bool startRestore(uint32_t now){
  if(!SynthOutput::restoreAudition())return false;
  job=Job::Restore;jobAt=now;return true;
}
void serviceSound(uint32_t now){
  if(job!=Job::Idle||!synthFree())return;
  if(!aimIdea){
    if(ours)startRestore(now);
    else if(started){started=false;if(SynthOutput::active())SynthOutput::requestStop();} // Off again, as the player left it.
    return;
  }
  if(!soundWaiting)return;
  // The sound browser holds the audition: leave its preview alone.
  if(SynthOutput::auditionHeld()&&!ours){soundWaiting=false;return;}
  const SoundChoice& sound=request.sound;
  const bool running=SynthOutput::active();
  if(!sound||(failed&&!running)){ // The player's own sound, started if the synth is off.
    if(ours)startRestore(now);
    else if(running)waitPlayable();
    else if(startTried){soundWaiting=false;notice="Sound unavailable";}
    else if(const bool fault=SynthOutput::faultStopped();SynthOutput::requestStart(SynthOutput::selectedInstrument())){startTried=true;started=!fault;job=Job::Start;jobAt=now;}
    return;
  }
  // A preview from a stopped synth starts it; its restore stops it again.
  if(ours?audible.matches(sound):running&&(SynthOutput::selectedPreset().matches(sound)||live())){waitPlayable();return;}
  if(ours&&(player.matches(sound)||wanted(playerPatch))){startRestore(now);return;} // Exactly the player's sound, even if edited since.
  if(failed){waitPlayable();return;}
  const SoundChoice before=running?SynthOutput::selectedPreset():SoundChoice{};
  const Want::Patch beforePatch=ours?playerPatch:livePatch();
  if(!SynthOutput::requestPresetPreview(sound))return; // Retried until the load times out.
  if(!ours){ours=true;player=before;playerPatch=beforePatch;}
  job=Job::Preview;working=sound;jobAt=now;
}
// Ends our content preview once no content work is applying (ours finishes first).
bool endContent(){
  if(!contentHeld)return true;
  if(WebControl::contentApplying())return false;
  WebControl::endContentPreview();contentHeld=false;return true;
}
void serviceContent(){
  if(!aimIdea){endContent();return;}
  if(!contentWaiting)return;
  if(!request.hasContent){ // The player's own tuning and layout.
    const bool had=contentHeld;
    if(endContent()){contentWaiting=false;contentStarted=had;}
    return;
  }
  const int result=WebControl::previewSetup(request.content);
  if(result>0){contentWaiting=false;contentStarted=contentHeld=true;}
  else if(result<0){contentWaiting=false;notice="Tuning not found";}
}
}

Want& want(){return request;}
void prepare(uint32_t now){
  aimIdea=true;since=now;failed=startTried=false;notice="";
  soundWaiting=true; // A stopped synth is started for the idea.
  if(!request.sound)notice="Sound was edited";
  contentWaiting=true;contentStarted=false;
  holdJi();
  service(now);
}
bool loading(uint32_t now){
  if(!aimIdea||now-since>=kLoadTimeoutMs)return false;
  return soundWaiting||job!=Job::Idle||contentWaiting||(contentStarted&&WebControl::contentApplying());
}
void service(uint32_t now){
  finishJob(now);
  // Past the load window playback has started: a late load must not interrupt it.
  if(aimIdea&&(soundWaiting||contentWaiting)&&now-since>=kLoadTimeoutMs){
    soundWaiting=contentWaiting=false;if(!*notice)notice="Setup busy";
  }
  serviceSound(now);
  serviceContent();
}
bool held(){return ours||contentHeld||started;}
void restore(uint32_t now){
  aimIdea=soundWaiting=contentWaiting=contentStarted=false;
  DynamicTuning::giveBack();
  service(now);
}
bool keepable(uint32_t now){finishJob(now);return job==Job::Idle&&synthFree()&&!WebControl::contentApplying();}
const char* keep(uint32_t now){
  const Want& want=request;
  if(!keepable(now))return "Synth busy. Retry.";
  // Recall selects for real, so nothing of the idea's is restored afterwards.
  aimIdea=true;soundWaiting=contentWaiting=contentStarted=false;since=now;
  started=false; // A synth started for the idea stays on with its recalled setup.
  const char* result="";
  if(want.sound){
    const SoundChoice current=ours?audible:SynthOutput::selectedPreset();
    if(ours&&want.sound.medium==3&&current.matches(want.sound)&&SynthOutput::confirmSamplerPreview(want.sound)){
      SynthOutput::releaseAudition();ours=false;audible={};
    }else if(ours||!(current.matches(want.sound)||live())){
      if(SynthOutput::requestPresetSelection(want.sound)){job=Job::Select;working=want.sound;jobAt=now;}
      else result="Synth busy. Retry.";
    }
  }else result="Sound was edited";
  if(want.hasContent){
    if(WebControl::recallSetup(want.content))contentHeld=false;
    else if(!*result)result="Tuning not found";
  }
  DynamicTuning::giveBack();
  return result;
}
SynthOutput::SoundChoice sound(){return ours&&audible?audible:SynthOutput::selectedPreset();}
const char* takeNotice(){const char* n=notice;notice="";return n;}
void reset(){
  if(ours)SynthOutput::releaseAudition();
  job=Job::Idle;working=audible=player={};playerPatch={};request=Want{};
  ours=contentHeld=aimIdea=failed=started=startTried=soundWaiting=contentWaiting=contentStarted=false;notice="";
  DynamicTuning::giveBack();
}
}
