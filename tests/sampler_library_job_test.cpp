#include "../src/app/sampler_library.cpp"
#include "../src/app/activity.cpp"
// Activity sources this suite does not exercise.
namespace SynthOutput {bool auditionHeld(){return false;}}
namespace PowerControl {bool poweringOff(){return false;}}
namespace CalibrationLab {bool active(){return false;}}
#include <cassert>
#include <iostream>
namespace {bool webAvailable=true,held=false,pendingStart=false,playing=false,readOk=true,readReady=true,selectOk=true,feedbackReady=true,hasPerformance=false,hasJi=false,previewing=false,restoring=false;unsigned deferredVelocity=0,deferredArp=0,configuredVelocity=0,configuredArp=0;Arpeggio::Config perf;unsigned cancels=0,reads=0,stops=0,starts=0,last=0;}
namespace WebControl {uint16_t work(){return webAvailable?0:Activity::SyncSession;}}
namespace MidiOutput {bool anyHeld(){return held;}}
namespace Performance {const Arpeggio::Config& config(){return perf;}bool configure(const Arpeggio::Config& c){++configuredArp;return Arpeggio::valid(c);}void clear(){}Arpeggio::Status status(){Arpeggio::Status s;s.notes=held?2:0;s.running=held;return s;}}
namespace ThresholdStrike {Config config(){return {};}void configure(const Config&){++configuredVelocity;} }
#include "host_stubs/engine_switch.h"
namespace DeviceMenu {void deferPresetVelocity(const ThresholdStrike::Config&){++deferredVelocity;}void deferPresetPerformance(const Arpeggio::Config&){++deferredArp;}void samplerLoadRequested(){}bool samplerLoadFeedbackReady(){return feedbackReady;}}
namespace DeviceCalibration {bool active(){return false;}}
namespace Calibration {CalibrationSummary summary(){return {};}}
namespace SynthOutput {
void cancelSamplerCatalog(){++cancels;}
bool pending(){return pendingStart;}bool presetEditing(){return false;}PresetJob presetJobState(){return {};}
bool active(){return playing;}
MusicalSpi::Instrument selectedInstrument(){return MusicalSpi::Instrument::Sampler;}
bool startingSamplerPreview(){return previewing;}
bool restoringSamplerAudition(){return restoring;}
bool requestSamplerStart(unsigned source,bool){last=source;if(!selectOk)return false;++starts;pendingStart=true;return true;}
}
DynamicTuning::SoundSettings tuned;
unsigned rackReads=0;
namespace SynthOutput {bool readSamplerRack(){++rackReads;return true;}}
namespace AudioUpdate {
bool samplerPerformance(Sampler::PatchPerformance& p){p={};if(hasPerformance){uint8_t b[Sampler::kPerformanceBytes];Sampler::defaultPerformanceBytes(b,1);assert(Sampler::decodePerformance(b,p));p.hasJi=hasJi;if(hasJi)memcpy(p.ji,&tuned,sizeof(tuned));}return true;}
bool samplerCatalog(unsigned index,uint8_t* bytes,bool& complete){complete=false;if(!readReady)return true;++reads;if(!readOk)return false;memset(bytes,0,144);if(index==1020){strcpy(reinterpret_cast<char*>(bytes+3*36),"Last instrument");bytes[3*36+33]=2;}SamplerLibrary::acceptPage(index,bytes);complete=true;return true;}
}
int main(){using namespace SamplerLibrary;
 assert(restoreRack()&&rackReads==1);  // A chosen sound's rack is read with its playing settings.
 hasPerformance=true;assert(restorePerformance()&&configuredArp==1&&configuredVelocity==1);held=true;assert(restorePerformance()&&deferredArp==1&&deferredVelocity==1);held=false;assert(restorePerformance()&&configuredArp==2&&configuredVelocity==2&&ThresholdStrike::engineChoice().sound==VelocityEngine::Threshold);hasPerformance=false;
 webAvailable=false;assert(!refreshFolder(0)&&!select(1));webAvailable=true;
 held=playing=true; // Loading and browsing stay available while physical/MIDI keys are held.
 assert(refreshFolder(31)&&busy());assert(!select(2));service();assert(stops==0&&!reads);
 for(unsigned i=0;i<8;++i)service();assert(!busy()&&playing&&catalog().ready&&reads==8&&catalog().count()==1&&catalog().source(0)==1025);
 assert(!select(2)&&!select(1026));assert(select(1025));feedbackReady=false;service();assert(!pendingStart&&playing&&loading());feedbackReady=true;service();assert(last==1025&&starts==1&&pendingStart&&busy()&&playing);pendingStart=false;noteSelection(last);service();assert(!busy()&&selected()==1025);
 const auto oldReads=reads;uint8_t bytes[144];assert(catalog().page(28,bytes)&&reads==oldReads); // Formatting cached names never touches SD.
 assert(refresh());service();service();cancel();const auto cancelled=reads;service();assert(!busy()&&reads==cancelled);
 assert(refreshFolder(0));service();readOk=false;service();assert(!busy()&&catalog().failed&&!catalog().ready);readOk=true;
 assert(select(1));selectOk=false;service();assert(!busy()&&!strcmp(notice(),"Synth busy. Retry"));selectOk=true;
 assert(select(1));service();pendingStart=false;service();assert(!busy()&&playing&&selected()==1025&&!strcmp(notice(),"Load failed. Retry"));
 assert(refresh());service();for(unsigned i=0;i<8;++i)service();assert(directory().ready&&directory().count()==1&&!strcmp(directory().name(0),"Saved sampler patch"));
 // Pending pages yield without failing; a different folder replaces the job.
 playing=true;readReady=false;assert(refreshFolder(0));service();service();service();assert(busy()&&!catalog().failed&&!catalog().loaded&&playing);
 const auto oldCancels=cancels;assert(refreshFolder(31));assert(cancels==oldCancels+1);service();service();assert(busy()&&catalog().base==992);
 readReady=true;for(unsigned i=0;i<8;++i)service();assert(!busy()&&catalog().ready);
 // A validated visible entry can load before the remaining pages arrive.
 assert(refreshFolder(31));service();uint8_t partial[144]={};strcpy(reinterpret_cast<char*>(partial),"Visible sound");partial[33]=2;acceptPage(992,partial);
 assert(!catalog().ready&&select(994)&&loading());service();assert(last==994&&pendingStart);pendingStart=false;service();
 assert(!refreshFolder(32));
 held=false;previewing=hasPerformance=true;
 const auto arps=configuredArp,velocities=configuredVelocity;
 // A preview plays with the instrument's arpeggiator; choosing it sets nothing again.
 assert(restorePerformance()&&configuredArp==arps+1&&configuredVelocity==velocities+1);
 previewing=false;assert(confirmPreview()&&configuredArp==arps+1&&configuredVelocity==velocities+1);
 previewing=held=true;const auto deferred=deferredVelocity;
 assert(restorePerformance()&&deferredVelocity==deferred+1&&configuredVelocity==velocities+1);
 restoring=true;
 assert(restorePerformance()&&deferredVelocity==deferred+1&&configuredVelocity==velocities+1);
 // An instrument brings its Dynamic JI settings, or the defaults; one coming
 // back from a preview does not, and settings out of range refuse the patch.
 restoring=previewing=held=false;hasJi=true;tuned.purity=60;tuned.drift=2;tuned.routes[3]=-250;
 assert(restorePerformance()&&DynamicTuning::sound()==tuned&&!DynamicTuning::soundChanges());
 restoring=previewing=true;hasJi=false;assert(restorePerformance()&&DynamicTuning::sound()==tuned);
 restoring=false;assert(restorePerformance()&&DynamicTuning::sound()==DynamicTuning::SoundSettings{});
 hasJi=true;tuned.purity=101;assert(!restorePerformance()&&!strcmp(notice(),"Invalid patch settings"));
 std::cout<<"Sampler library jobs: last of 1024 slots, cache-only rendering, held-key loading, cancellation, read/selection failures and piano passed\n";
}
