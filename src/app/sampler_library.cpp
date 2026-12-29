#include "activity.h"
#include "sampler_library.h"
#include "synth_output.h"
#include "device_menu.h"
#include "audio_update.h"
#include "midi_output.h"
#include "performance.h"
#include "device_calibration.h"
#include "web_control.h"
#include "user_settings.h"
#include "dynamic_tuning.h"
#include "../calibration/calibration.h"
namespace {
SamplerLibrary::Catalog cached;SamplerLibrary::Catalog folders=[](){SamplerLibrary::Catalog c;c.directories=true;return c;}();unsigned reading=SamplerLibrary::kDirectory;
uint8_t work=0;unsigned choice=0,current=0;const char* message="";
bool previewApplied=true; // The preview's arpeggiator is set, so choosing it changes nothing more.
char selectedPath[SamplerLibrary::kPathBytes];
// Its own reads (work 1-2) may be replaced by a new request; only a load in progress excludes one.
bool allowed(){using namespace Activity;return work<3&&idle((kLibrary&~SamplerWork)|SynthSwitch|PresetEdit|PresetJob|KeyWizard|KeyCapture);}
void applyVelocity(const Sampler::PatchPerformance& stored){
 if(!stored.present)return;
 const auto kind=VelocityEngine(stored.velocity);
 if(MidiOutput::anyHeld()||Performance::status().notes||Performance::status().running)
  DeviceMenu::deferPresetVelocity(ThresholdStrike::configForEngine(kind));
 else ThresholdStrike::useSoundEngine(kind);
}
bool applyPerformance(const Sampler::PatchPerformance& stored){
 if(stored.present){
  Arpeggio::Config config;for(unsigned i=0;i<Arpeggio::kWords;++i)Arpeggio::setWord(config,i,stored.words[i]);
  Performance::clear();if(MidiOutput::anyHeld())DeviceMenu::deferPresetPerformance(config);else if(!Performance::configure(config)){message="Patch settings busy";return false;}
 }
 return true;
}
}
namespace SamplerLibrary {
bool restoreRack(){
 // A sound whose rack cannot be read plays with an empty one.
 SynthOutput::readSamplerRack();return true;
}
bool restorePerformance(){
 Sampler::PatchPerformance stored;
 return acceptPerformance(AudioUpdate::samplerPerformance(stored),stored);
}
bool acceptPerformance(bool read,const Sampler::PatchPerformance& stored){
 previewApplied=true;
 DynamicTuning::SoundSettings ji;
 static_assert(sizeof(ji)==sizeof(stored.ji),"An instrument keeps the settings as they are");
 if(read&&stored.hasJi)memcpy(&ji,stored.ji,sizeof(ji));
 if(!read||!DynamicTuning::valid(ji)){message="Invalid patch settings";return false;}
 // One coming back from a preview keeps what it was played with.
 if(!SynthOutput::restoringSamplerAudition())DynamicTuning::recall(ji);
 if(SynthOutput::startingSamplerPreview()){
  // It plays as the selection would; the audition's restore gives back the player's arpeggiator.
  if(!SynthOutput::restoringSamplerAudition()){
   previewApplied=applyPerformance(stored);
   applyVelocity(stored);
  }
  return true;
 }
 if(!applyPerformance(stored))return false;
 applyVelocity(stored);
 return true;
}
bool confirmPreview(){return previewApplied;}
void invalidate(){cached={};folders={};folders.directories=true;}
void cancel(){if(work==1||work==2)SynthOutput::cancelSamplerCatalog();work=0;message="";}
void acceptPage(unsigned index,const uint8_t* bytes){const bool root=index>=kDirectory;const unsigned first=index%32;auto& cache=root?folders:cached;if(!first){cache={};cache.directories=root;cache.base=root?0:index;}if((!root&&cache.base!=index-first)||!cache.append(first,bytes,4))cache.failed=true;}
const Catalog& catalog(){return cached;}const Catalog& directory(){return folders;}bool busy(){return work!=0;}bool loading(){return work==3||work==4;}const char* notice(){return message;}unsigned selected(){return current;}void noteSelection(unsigned source){if(validSource(source))current=source;}
void notePath(const uint8_t* bytes,unsigned length){
 selectedPath[0]=0;
 if(!length||length>=sizeof(selectedPath)||memchr(bytes,0,length))return;
 memcpy(selectedPath,bytes,length);
 selectedPath[length]=0;
 if(!instrumentPath(selectedPath))selectedPath[0]=0;
}
void rememberSelection(unsigned source){
 if(!validSource(source)||current!=source)return;
 const bool stored=source%kFlashSource>=kFirstStored;
 if(stored&&!selectedPath[0])return;
 UserSettings::rememberSound(UserSettings::Sound::Sampler,source,{},stored?selectedPath:nullptr);
}
bool refresh(){if(!allowed())return false;if(work&&reading==kDirectory)return true;cancel();folders={};folders.directories=true;reading=kDirectory;work=1;message="Reading instruments...";return true;}
bool refreshFolder(unsigned folder){if(folder>=kFolders||!allowed())return false;const auto base=folder*kSlots;if(work&&reading==base)return true;cancel();cached={};cached.base=base;reading=base;work=1;message="Reading instruments...";return true;}
bool select(unsigned source){if(!allowed()||!validSource(source)||(source>=2&&(source<cached.base+2||source>=cached.base+cached.loaded+2||!cached.entries[source-2-cached.base].bytes)))return false;cancel();choice=source;work=3;message="Preparing instrument...";DeviceMenu::samplerLoadRequested();return true;}
void service(){
 if(!work)return;
 if(work==1){work=2;return;}
 if(work==2){auto& cache=reading==kDirectory?folders:cached;uint8_t bytes[4*kWireBytes];bool complete=false;const bool read=AudioUpdate::samplerCatalog(reading+cache.loaded,bytes,complete);if(!read||cache.failed){cache.failed=true;work=0;message=read?"Invalid SD catalog entry":"SD catalog read failed";return;}if(complete&&cache.ready){work=0;message="";}return;}
 if(work==3){if(!DeviceMenu::samplerLoadFeedbackReady())return;
  if(!SynthOutput::requestSamplerStart(choice)){work=0;message="Synth busy. Retry";return;}work=4;}
 if(work==4&&!SynthOutput::pending()){message=SynthOutput::active()&&SynthOutput::selectedInstrument()==MusicalSpi::Instrument::Sampler&&current==choice?"":"Load failed. Retry";work=0;}
}
}
