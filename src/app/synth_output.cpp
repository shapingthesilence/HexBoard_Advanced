#include "../content/browser.h"
#include "synth_output.h"
#include "synth_recovery.h"
#include "activity.h"
#include "../synth/catalog_transfer.h"
#include "sampler_library.h"
#include "device_menu.h"
#include "joystick.h"
#include "performance_controls.h"
#include "startup_patch.h"
#include "sound_file.h"
#include "legacy_sounds.h"
#include "sample_storage.h"
#include "performance.h"
#include "user_settings.h"
#include "dynamic_tuning.h"
#include "note_sources.h"
#include <memory>
#include <new>
#include "../synth/protocol.h"
#include "../synth/dsp_budget.h"
#include "../synth/physical_words.h"
#include "../sampler/key_damper.h"
#include "../sampler/settings.h"
#include "../calibration/linearization_lut.h"
#include "../calibration/calibration.h"
#include "../update/automatic_charge.h"
#include "../musical/layout.h"
#include <cmath>
#include <cstring>
#include <strings.h>
#include <algorithm>
#include <pico/platform.h>
#if defined(ARDUINO_ARCH_RP2040)
#include <SPI.h>
#include <hardware/dma.h>
#include <hardware/spi.h>
#include <hardware/sync.h>
#include "audio_update.h"
#include "board_bringup.h"
#include "power_control.h"
#include "led_diagnostics.h"
#include "main_scheduler.h"
#include "sketchbook.h"
#endif
#include "console_output.h"
#if defined(ARDUINO_ARCH_RP2040)
#define Serial ConsoleOutput::stream()
#endif

namespace {
using namespace HexBoardHardware;
MusicalSpi::Queue queue;

bool startupSampler=false;
#if defined(ARDUINO_ARCH_RP2040)
int samplerPreference=-1;
#endif
uint16_t outputFadeMs=0;bool outputFadePending=false;
bool configurationBatch=false;
bool sampleReadyOnAudio=false;bool audioEngineResident=false;unsigned residentEngine=~0u,residentVoices=0;
#if defined(ARDUINO_ARCH_RP2040)
uint32_t residentTableCrc=0,residentAttackCrc=0;unsigned residentAttackDescriptor=0;
#endif
bool presetInputBlocked=false,presetWarm=false,presetDeferStop=false;uint32_t presetLeaseUntil=0,presetEditDeadline=0;unsigned presetWarmEngine=~0u,presetWarmVoices=0;
enum class PresetStart { Normal, Retained, Prepared };
PresetStart pendingPresetStart=PresetStart::Normal;

struct ConfigurationBatch {
  bool previous=configurationBatch;
  ConfigurationBatch(){configurationBatch=true;}
  ~ConfigurationBatch(){configurationBatch=previous;}
};
// A note's landing is its first real pressure and any deeper value in the
// scanner's landing window: marked here, where every note and pressure passes,
// so it is sent with the note's priority. The window is timed from the note-on
// for the last few notes started; nothing else can still be landing.
uint8_t landingPending[MusicalSpi::kTimingNoteId/8+1];
struct LandingNote{uint16_t id=0,deepest=0;uint32_t startedMs=0;};
LandingNote landingNotes[16];uint8_t landingNext=0;
bool __not_in_flash_func(emit)(const MusicalSpi::Event& in){
  if(configurationBatch)return queue.pushOrdered(in);
  if((in.kind!=MusicalSpi::On&&in.kind!=MusicalSpi::Off&&in.kind!=MusicalSpi::Pressure)||in.id>MusicalSpi::kTimingNoteId)return queue.push(in);
  uint8_t& pending=landingPending[in.id>>3];const uint8_t bit=uint8_t(1u<<(in.id&7));
  if(in.kind==MusicalSpi::On){pending|=bit;landingNotes[landingNext++&15]={in.id,0,millis()};return queue.push(in);}
  if(in.kind==MusicalSpi::Off){pending&=uint8_t(~bit);return queue.push(in);}
  MusicalSpi::Event e=in;e.reserved=0;
  if(e.pressure&&(pending&bit)){e.reserved=MusicalSpi::kLandingPressure;pending&=uint8_t(~bit);}
  for(auto& note:landingNotes)if(note.id==e.id){
    if(millis()-note.startedMs>MusicalSpi::kLandingMs)note.id=0;
    else if(e.pressure>note.deepest){note.deepest=e.pressure;e.reserved=MusicalSpi::kLandingPressure;}
  }
  return queue.push(e);
}
float* benchmarkSin=nullptr; // Bench-only table, allocated by the first benchmark run.
constexpr unsigned kOwnedVoiceSlots=std::max(20u,Sampler::kHeld);
int32_t benchmarkPitch[kOwnedVoiceSlots],benchmarkSpare[Sampler::kTails];
bool benchDistinctStereo=false,benchAnalogPedal=false,benchKeyDamper=false,benchSustainSteals=false;
unsigned benchVoices=8;
uint8_t benchVelocity=110;
inline float fastBenchmarkSin(float radians) {
  const float position=radians*(256.f/6.283185307179586f);
  const unsigned index=unsigned(position);
  const float fraction=position-index;
  return benchmarkSin[index&255]+fraction*(benchmarkSin[(index+1)&255]-benchmarkSin[index&255]);
}
MusicalSpi::FxRack fx;
WavetableSynth::Patch wavetable=WavetableSynth::initial();
WavetableSynth::Transfer wavetableTransfer;
unsigned advancedSync=~0u;
bool advancedQueued=false;
SynthTuning::Grid selectedTuning;
uint32_t selectedTuningRevision=1;
unsigned tuningSync=~0u;bool tuningQueued=false;
struct AttackUpload{unsigned length=0,received=0;uint32_t crc=0,activity=0;bool active=false;} attackUpload;
SynthOutput::SampleState sampleInfo;
SynthOutput::SampleState sampleBeforeUpload;
uint32_t sampleActivity=0;
unsigned sampleReceived=0,sampleSync=~0u;uint32_t sampleExpectedCrc=0,previewGeneration=0,previewUntil=0;
bool sampleConfigPending=true,sampleLoopPending=true;
bool fxPending=false, modelPending=false, tiltPending=false, motionPending=false, rockPending=false, modPending=false;
PhysicalMatrix::Patch physicalMatrix;
uint16_t modSettings[MusicalSpi::kModSettings];
int32_t modRoutes[MusicalSpi::kModRoutes]={};
struct ModDefaults { ModDefaults(){for(unsigned i=0;i<MusicalSpi::kModSettings;++i)modSettings[i]=MusicalSpi::defaultModSetting(i);} } modDefaults;
int32_t tiltRoutes[MusicalSpi::kTiltRoutes]={};
int16_t tiltX=0,tiltY=0,rockValue=0,shakeValue=0,springMotionSent=0;
int32_t controllerRoutes[MusicalSpi::kPhysicalParameters*2]={};
bool controllerPending=true,performancePending=true,pedalDown=false;uint16_t pedalExpression=65535,pedalPosition=0;int16_t joystickMod=0;uint8_t pedalType=0;
HexBoardContent::Key mapping[kMainKeyCount];
struct Key { uint32_t generation = 0; uint8_t count = 0; uint8_t ids[4]={}; };
uint32_t voiceSlots[kOwnedVoiceSlots]={};
int32_t voicePitch[8]={};
uint32_t voiceExhausted=0;
SynthOutput::Expression expressionState;
SynthOutput::OutputMeter outputMeter;
Key keys[NoteSources::kCount+Arpeggio::kVoices+SynthOutput::kSketchVoices];
constexpr uint32_t kUntrackedDamper=65536,kPendingDamperSample=65537;
constexpr unsigned kDamperFramePeriodUs=4000,kDamperDeadband=2048;
uint32_t damperLift[kMainKeyCount];
uint32_t lastDamperFrameUs=0;
bool pianoKeyDamping=false;
bool running = false, mapped = false,audioReady=false;
enum class Handoff { None, Send, Wait, Received, Complete, Rejected };
Handoff handoff=Handoff::None;
bool switchReadinessPending=false;
bool switchFullCapacityPending=false;
SynthOutput::SamplerStatus samplerLoading;
uint32_t generation = 0;
MonoSynth::Config monoConfig;bool monoPending=true;
MonoSynth::Held<NoteSources::kCount+Arpeggio::kVoices+SynthOutput::kSketchVoices> monoKeys;
decltype(monoKeys)::Note monoSelected;uint32_t monoGeneration=0;uint8_t monoPlayedVelocity=0;
bool monoActive();
uint32_t holds=0,holdMisses=0;  // Flash writes audio was told of, and those it was not.
#if defined(ARDUINO_ARCH_RP2040)
bool awaitingLow = false, transferActive=false;
CatalogTransfer::Receiver catalogReply;
uint32_t catalogTicket=0;
bool catalogReading=false;
uint32_t catalogFirst=0,catalogStarted=0;
uint32_t controlWindowMs=0,controlPeriodMs=5,lastControlSendMs=0;unsigned controlFrames=0;
int musicRx=-1,musicTx=-1;
MusicalSpi::Frame request __attribute__((section(".scratch_y.hb_music")));
MusicalSpi::Frame reply __attribute__((section(".scratch_y.hb_music")));
uint32_t dmaStartUs=0, maxDmaUs=0, maxCpuUs=0, frameCpuUs=0, measuredFrames=0; uint64_t cpuTotalUs=0;
uint32_t sequence = 0, session = 0, lastSend = 0, waitingSince = 0;
// Main is about to go quiet for a flash write: a LeaseHold frame to send, sent, or
// taken by audio, whose lease then runs to leaseHeldUntil unless another frame follows.
enum class Hold : uint8_t { None, Wanted, Sent, Taken };
Hold hold=Hold::None;
uint32_t leaseHeldUntil=0,servicedAt=0;
uint32_t switchStartedUs=0,switchHandoffUs=0,switchPrepareUs=0,switchSessionUs=0;
uint32_t switchFirstBlockUs=0;
bool switchActivationSent=false;
bool switchRecall=false;
MusicalSpi::Instrument switchTarget;
SampleProtocol::Identity switchExciter;
uint32_t switchSelector=0;
#endif
uint32_t faults = 0, sent = 0;
SynthRecovery::State recovery;
bool benchComplete=false;
bool bench = false; uint32_t benchStart = 0; unsigned benchStep = 0;
bool benchExpression = false,benchSamplerLoading=false;
uint32_t lastExpression = 0;unsigned expressionIntervalMs=20;
MusicalSpi::Instrument instrument = MusicalSpi::Instrument::Physical;
float globalBend = 0;
bool supportsMono(MusicalSpi::Instrument sound) {
  return sound == MusicalSpi::Instrument::Physical ||
         sound == MusicalSpi::Instrument::Wavetable;
}
bool monoActive(){return supportsMono(instrument)&&monoConfig.mode()!=MonoSynth::Poly;}
// Notes an engine holds at once.
unsigned heldLimit(MusicalSpi::Instrument sound){return sound==MusicalSpi::Instrument::Sampler?Sampler::kHeld:supportsMono(sound)&&monoConfig.mode()?1:8;}
bool glidePedalDown=false,samplerGlidePending=false;
// A glide pedal turns glide the other way while it is held.
MonoSynth::Config pedalled(const MonoSynth::Config& c){return glidePedalDown?c.withGlide(!c.glides()):c;}
void sendMonoConfiguration(){const auto heard=supportsMono(instrument)?pedalled(monoConfig).heard():MonoSynth::Config{};MusicalSpi::Event e;e.kind=MusicalSpi::MonoConfig;e.id=heard.wire();e.value=heard.glideMs;if(emit(e))monoPending=false;}
uint16_t parameters[MusicalSpi::kPhysicalParameters] = {56000, 9000, 36000, 24000, 24000, 12000, 14000, 21845, 0, 65535, 30000, 18000, 10000, 18000, 50000, 32768, 32768, 0, 32768, 22000, 16000, 0, 12000, 30000, 36000, 10000, 0, 0, 0, 0, 48000, 0, 65535};
int32_t routes[MusicalSpi::kPhysicalParameters][MusicalSpi::kPhysicalSources] = {
  {0, 0, 0}, {0, 0, 0}, {0, 0, 0}, {0, 0, -20800},
  {0, 0, 0}, {0, 42000, 0}, {0, 0, 0}, {0, 0, 0},
  {0, 0, 0}, {0, -50000, 0}, {0, 0, 0}, {0, 0, 0}, {0, 0, 0}, {0, 0, 0}, {0, -20000, 0}, {0, 0, 0}, {0, 0, 0}, {0, 0, 0}, {0, 0, 0}, {0, 0, 0}, {0, 0, 0}, {0, 0, 0}, {0, 0, 0}, {0, 0, 0}};
uint32_t benchGeneration[kOwnedVoiceSlots] = {};
uint8_t pendingAction = 0;
unsigned pendingSamplerSource = MusicalSpi::kSelectedSampler;
bool pendingSamplerPreview=false,samplerPreviewStart=false;
struct SamplerEdits {uint32_t mask=0;uint16_t values[Sampler::kLastSamplerParameter+1]={};} samplerEdits;
bool samplerDirect=false,samplerPalette=false,samplerColorsChanged=false;bool samplerAssigned[133]={};uint8_t samplerCachedColors[133*4]={};
MusicalSpi::Instrument pendingInstrument = MusicalSpi::Instrument::Physical;
bool stringBass(double logHz,float bend){
 return MusicalSpi::physicalBass(logHz,bend+int(modSettings[PhysicalPitch::kCoarse])-int(PhysicalPitch::kSemitones));
}
bool physicalStrings(){return instrument==MusicalSpi::Instrument::Physical;}
bool __not_in_flash_func(ownsVoice)(unsigned id,uint32_t captured){return captured&&id&&id<=kOwnedVoiceSlots&&voiceSlots[id-1]==captured;}
void releaseSlot(unsigned id,uint32_t captured){if(ownsVoice(id,captured))voiceSlots[id-1]=0;}
uint32_t newGeneration(){if(!++generation)++generation;return generation;}
unsigned bassVictims(unsigned keep,float bend){
 unsigned count=0;if(physicalStrings())for(unsigned i=0;i<8;++i)count+=voiceSlots[i]&&i+1!=keep&&stringBass(double(voicePitch[i])/MusicalSpi::kPitchScale,bend);return count;
}
bool retireBassExcept(unsigned keep,float bend){
 if(!physicalStrings())return true;
 for(unsigned i=0;i<8;++i)if(voiceSlots[i]&&i+1!=keep&&stringBass(double(voicePitch[i])/MusicalSpi::kPitchScale,bend)){
  MusicalSpi::Event e;e.kind=MusicalSpi::Off;e.id=i+1;e.generation=voiceSlots[i];
  if(!emit(e))return false;voiceSlots[i]=0;
 }return true;
}
void clearKeys() { DynamicTuning::reset();monoKeys.clear();monoSelected={};monoGeneration=0;monoPlayedVelocity=0; for (auto& k : keys) k = {}; for(auto& slot:voiceSlots)slot=0; std::fill_n(damperLift,kMainKeyCount,kUntrackedDamper);lastDamperFrameUs=0;expressionState = {}; }
bool monoSelect(uint8_t release=0,uint32_t timestamp=0){
 const auto next=monoKeys.select(monoConfig.priority());
 if(next.key==monoSelected.key&&next.tone==monoSelected.tone&&next.pitch==monoSelected.pitch)return true;
 MusicalSpi::Event e;e.id=1;e.timestamp_us=timestamp;
 if(!next.valid()){
  if(monoSelected.valid()){e.kind=MusicalSpi::Off;e.generation=monoGeneration;e.velocity=release;if(!emit(e)){SynthOutput::panic();return false;}}
  expressionState.held=false;expressionState.pressure=0;expressionState.release=release;monoSelected=next;return true;
 }
 const bool overlap=monoSelected.valid();e.kind=overlap&&monoConfig.mode()==MonoSynth::Legato?MusicalSpi::Legato:MusicalSpi::On;
 if(e.kind==MusicalSpi::On)monoGeneration=newGeneration();
 if(e.kind==MusicalSpi::On||monoConfig.followVelocity())monoPlayedVelocity=next.velocity;
 e.generation=monoGeneration;e.value=next.pitch;e.velocity=next.velocity;e.pressure=next.pressure;
 if(!emit(e)){SynthOutput::panic();return false;}
 if(e.kind==MusicalSpi::On){e.kind=MusicalSpi::Pressure;if(!emit(e)){SynthOutput::panic();return false;}}
 monoSelected=next;expressionState={uint16_t(next.key%kMainKeyCount),next.pressure,monoPlayedVelocity,0,true,next.pitch};return true;
}
bool monoOn(unsigned id,const int32_t* pitches,unsigned count,uint8_t velocity,uint16_t pressure,uint32_t timestamp){
 if(!monoKeys.on(id,pitches,count,velocity,pressure))return false;return monoSelect(0,timestamp);
}
void monoPressure(unsigned id,uint16_t pressure){
 if(id>=sizeof(monoKeys.keys)/sizeof(monoKeys.keys[0])||!monoKeys.keys[id].count)return;
 monoKeys.keys[id].pressure=pressure;
 if(monoSelected.key==id){monoSelected.pressure=pressure;expressionState.pressure=pressure;MusicalSpi::Event e;e.kind=MusicalSpi::Pressure;e.id=1;e.generation=monoGeneration;e.pressure=pressure;emit(e);}
}
bool roomForEdit(unsigned events=1){return !running||queue.count+events<=MusicalSpi::kControlBudget;}
// The engine whose patch the generic Engine* transport currently addresses.
bool __not_in_flash_func(wavetableSelected)(){return instrument==MusicalSpi::Instrument::Wavetable;}
bool sendsTuning(){return wavetableSelected()||(instrument==MusicalSpi::Instrument::Sampler&&pianoKeyDamping);}
// Dynamic JI (DynamicTuning): retunes for held notes, tails and arpeggiated
// notes, with the sound's glide. Stale ids are harmless: audio matches the
// generation, so a tail whose voice was reused ignores them.
bool __not_in_flash_func(jiRetune)(uint16_t voice,uint32_t generation,int32_t logHzQ24,uint16_t glideMs){
  if(!running||logHzQ24<-MusicalSpi::kLogHzLimitQ24||logHzQ24>MusicalSpi::kLogHzLimitQ24||queue.count+1>MusicalSpi::kControlBudget)return false;
  MusicalSpi::Event e;e.kind=MusicalSpi::Retune;e.id=voice;e.generation=generation;e.value=logHzQ24;e.pressure=glideMs;
  if(!emit(e))return false;
  if(physicalStrings()&&ownsVoice(voice,generation)&&voice<=8)voicePitch[voice-1]=logHzQ24;
  return true;
}
uint16_t jiMs(uint16_t word){return uint16_t(std::min(60000.f,Modulators::seconds(word)*1000.f));}
DynamicTuning::Envelope __not_in_flash_func(jiEnvelope)(){
  DynamicTuning::Envelope out;out.releaseMs=1500;
  if(instrument!=MusicalSpi::Instrument::Sampler)out.voices=10; // Eight held and two more: past that, audio takes the oldest pedal-held voice.
  if(wavetableSelected()){
    static uint16_t words[2]={},ms[2]={}; // Every note asks; the times change only with the sound.
    const uint16_t now[2]={wavetable.parameters[WavetableSynth::AmpAttack],wavetable.parameters[WavetableSynth::AmpRelease]};
    for(unsigned i=0;i<2;++i)if(now[i]!=words[i]){words[i]=now[i];ms[i]=jiMs(now[i]);}
    out.attackMs=ms[0];out.releaseMs=ms[1];
  }
  return out;
}
// The smaller gap from a pitch to its neighbouring degrees of the tuning.
bool selectedTuningValid=true;
float __attribute__((flatten)) __not_in_flash_func(jiStep)(int32_t logHzQ24){
  if(!selectedTuningValid)return 100;
  const float log=float(logHzQ24)/MusicalSpi::kPitchScale;
  const float down=log-selectedTuning.offset(log,-1),up=selectedTuning.offset(log,1)-log;
  const float step=std::min(down,up)*1200;
  return std::isfinite(step)&&step>.5f?step:100;
}
bool jiAttached=(DynamicTuning::attach(jiRetune,jiEnvelope,jiStep),true);
// Dynamic JI tunes local, linked and Sketchbook notes; not mono, a direct
// sampler map or a benchmark.
bool jiActive(){return DynamicTuning::enabled()&&!monoActive()&&!bench&&!(instrument==MusicalSpi::Instrument::Sampler&&samplerDirect);}
}
namespace SynthOutput {
const SynthTuning::Grid& tuningState(){return selectedTuning;}
uint32_t tuningRevision(){return selectedTuningRevision;}
void tuning(const HexBoardContent::Preview& preview){
  const uint32_t before=selectedTuning.checksum();
  selectedTuning.count=preview.divisions();selectedTuning.root=float(MusicalSpi::kLog2A4Hz+(preview.tuningPitch(0)-69.)/12.);
  selectedTuning.period=float(preview.periodCents()/1200.);
  for(unsigned i=0;i<selectedTuning.count;++i)selectedTuning.pitch[i]=float(preview.tuningOffset(i));
  if(selectedTuning.checksum()==before)return;
  selectedTuningValid=selectedTuning.valid();
  DynamicTuning::reset();
  if(++selectedTuningRevision==0)++selectedTuningRevision;
  if(running&&sendsTuning()){tuningSync=0;tuningQueued=false;}
}
MonoSynth::Config monoState(){return monoConfig;}
bool configureMono(MonoSynth::Config config){
 if(!config.valid()||pending()||(running&&config.mode()!=monoConfig.mode()))return false;
 if(!roomForEdit(4))return false;monoConfig=config;monoPending=true;if(running)sendMonoConfiguration();if(monoActive())monoSelect();return true;
}
int loadProgress(){
 if(running&&instrument==MusicalSpi::Instrument::Sampler&&samplerLoading.phase==1)return samplerLoading.totalBytes?int(std::min<uint64_t>(99,uint64_t(samplerLoading.loadedBytes)*99/samplerLoading.totalBytes)):0;
 if(sampleInfo.uploading)return sampleInfo.length?int(sampleReceived*50/sampleInfo.length):0;
 if(wavetableTransfer.uploading)return int(wavetableTransfer.received*50/WavetableSynth::kWords);
 if(running&&sampleSync!=~0u)return 50+int(std::min(sampleSync,sampleInfo.length)*49/std::max(1u,sampleInfo.length));
 if(running&&advancedSync!=~0u)return 50+int(std::min(advancedSync,WavetableSynth::kWords)*49/WavetableSynth::kWords);
 return advancedQueued?99:-1;
}
bool __not_in_flash_func(advancedBusy)(){return wavetableTransfer.uploading||advancedSync!=~0u||advancedQueued;}
unsigned engineState(){return wavetableSelected()?WavetableSynth::kEngine:unsigned(MusicalSpi::Instrument::Physical);}
uint32_t engineWord(unsigned id){return WavetableSynth::word(wavetable,id);}
unsigned wavetableWordCount(){return WavetableSynth::wordCount(wavetable);}
// Every edit that can cost processing passes through here.
bool budgetRejected=false;
bool admit(unsigned before,unsigned after){const bool fits=DspBudget::accepts(before,after);budgetRejected|=!fits;return fits;}
bool wavetableFits(const WavetableSynth::Patch& patch,const MusicalSpi::FxRack& rack){return admit(DspBudget::cost(wavetable,fx),DspBudget::cost(patch,rack));}
bool advancedBegin(unsigned engine,unsigned words){
  if(engine!=WavetableSynth::kEngine||advancedSync!=~0u||advancedQueued||pending()||(running&&unsigned(instrument)!=engine))return false;
  return wavetableTransfer.begin(words?words:WavetableSynth::kWords);
}
bool advancedWrite(unsigned at,const uint32_t* values,unsigned count){
  if(!wavetableTransfer.uploading||!count||count>64||at+count>WavetableSynth::kWords)return false;
  for(unsigned i=0;i<count;++i)if(!wavetableTransfer.write(at+i,values[i]))return false;
  return true;
}
uint32_t soundReplaced=0;
uint32_t soundSerial(){return soundReplaced;}
// A recalled sound whose table or attack recording is not on the board plays
// with Basic Shapes and no recording (its attack level at 0). Its own words are
// kept here, for saving and for Sync and the editor to read, until another
// sound replaces it (serial) or a picker replaces the missing asset.
struct AssetFallback {bool table=false,attack=false;uint32_t tableCrc=0,attackCrc=0,serial=0;uint16_t attackFrames=0,attackShape=0,attackLevel=0;};
static AssetFallback assetFallback,pendingFallback,stagedFallback;
static bool fallbackActive(){return (assetFallback.table||assetFallback.attack)&&assetFallback.serial==soundReplaced;}
unsigned missingAssets(){return fallbackActive()?(assetFallback.table?1u:0u)|(assetFallback.attack?2u:0u):0u;}
// The sound's own words in place of what plays: for saving, Sync and the editor.
static void restoreOwnAssets(WavetableSynth::Patch& p){
  using namespace WavetableSynth;if(!fallbackActive())return;const auto& f=assetFallback;
  if(f.table){p.parameters[TableLow]=uint16_t(f.tableCrc);p.parameters[TableHigh]=uint16_t(f.tableCrc>>16);}
  if(f.attack){
    p.parameters[AttackFrames]=f.attackFrames;p.parameters[AttackCrcLow]=uint16_t(f.attackCrc);p.parameters[AttackCrcHigh]=uint16_t(f.attackCrc>>16);
    p.parameters[TransientShape]=f.attackShape;if(!p.parameters[Transient])p.parameters[Transient]=f.attackLevel; // A level raised meanwhile stays.
  }
}
static AssetNames heldNames;
static uint32_t storedTable(){return fallbackActive()&&assetFallback.table?assetFallback.tableCrc:WavetableSynth::tableCrc(wavetable);}
static uint32_t storedAttack(){return fallbackActive()&&assetFallback.attack?assetFallback.attackCrc:WavetableSynth::attackCrc(wavetable);}
AssetNames assetNames(){
  AssetNames n=heldNames;const uint32_t table=storedTable(),attack=storedAttack();
  if(!table||n.tableCrc!=table){n.tableCrc=0;n.table[0]=0;}
  if(!attack||n.attackCrc!=attack){n.attackCrc=0;n.attack[0]=0;}
  return n;
}
void nameAssets(const AssetNames& n){heldNames=n;heldNames.table[39]=heldNames.attack[39]=0;}
// The editor reads every word through here, so the few a missing asset
// replaces are answered directly rather than from a copy of the whole patch.
uint32_t storedWord(unsigned id){
  if(id>=WavetableSynth::kParameters||!fallbackActive())return engineWord(id);
  using namespace WavetableSynth;const auto& f=assetFallback;const uint16_t now=wavetable.parameters[id];
  if(f.table&&id==TableLow)return uint16_t(f.tableCrc);
  if(f.table&&id==TableHigh)return uint16_t(f.tableCrc>>16);
  if(f.attack){
    if(id==AttackFrames)return f.attackFrames;
    if(id==AttackCrcLow)return uint16_t(f.attackCrc);
    if(id==AttackCrcHigh)return uint16_t(f.attackCrc>>16);
    if(id==TransientShape)return f.attackShape;
    if(id==Transient)return now?now:f.attackLevel; // A level raised meanwhile stays.
  }
  return now;
}
bool advancedCommit(){
  if(wavetableTransfer.uploading){if(!wavetableTransfer.complete()||(running&&WavetableSynth::tableCrc(wavetableTransfer.patch)!=WavetableSynth::tableCrc(wavetable))||!wavetableFits(wavetableTransfer.patch,fx))return false;wavetable=wavetableTransfer.patch;++soundReplaced;if(!running)instrument=MusicalSpi::Instrument::Wavetable;else advancedSync=0;return true;}
  return false;
}
bool advancedEdit(unsigned id,uint32_t value){
  if(advancedBusy()||!wavetableSelected())return false;
  auto& next=wavetableTransfer.patch;next=wavetable;if(id>=WavetableSynth::kEdits||!WavetableSynth::setWord(next,id,value)||!WavetableSynth::valid(next)||(running&&WavetableSynth::tableCrc(next)!=WavetableSynth::tableCrc(wavetable))||!wavetableFits(next,fx)||!roomForEdit())return false;
  MusicalSpi::Event e;e.kind=MusicalSpi::EngineEdit;e.id=id;e.value=value;if(running&&!emit(e))return false;wavetable=next;return true;
}
// key is WavetableSynth::routeKey; the audio link carries its range apart.
bool advancedRoute(unsigned id,uint32_t key,int32_t depth){
  if(advancedBusy()||!wavetableSelected())return false;
  auto& next=wavetableTransfer.patch;next=wavetable;if(!WavetableSynth::setRoute(next,id,key,depth)||!wavetableFits(next,fx)||!roomForEdit())return false;
  MusicalSpi::Event e;e.kind=MusicalSpi::EngineRoute;e.id=id;e.pressure=uint16_t(key);e.velocity=uint8_t(WavetableSynth::keyRange(key));e.value=depth;if(running&&!emit(e))return false;wavetable=next;return true;
}

bool active() { return running; }
bool faultStopped(){return recovery.stopped&&!running;}
void cancelRecovery(){
#if defined(ARDUINO_ARCH_RP2040)
  if(recovery.stage==SynthRecovery::Stage::Asking)AudioUpdate::stepCancel();
#endif
  recovery.cancel();
}
const char* offText(){return running||pending()?"":SynthRecovery::text(faultStopped()?recovery.cause:SynthRecovery::Cause::None);}
SamplerStatus samplerStatus(){return running&&instrument==MusicalSpi::Instrument::Sampler?samplerLoading:SamplerStatus{};}
uint32_t samplerSession(){
#if defined(ARDUINO_ARCH_RP2040)
  if(running&&instrument==MusicalSpi::Instrument::Sampler)return session&0x1fffffu;
#endif
  return 0;
}
bool samplerResident(){return audioEngineResident&&residentEngine==unsigned(MusicalSpi::Instrument::Sampler);}
bool readLiveSamplerCatalog(unsigned first,uint8_t* entries){
#if defined(ARDUINO_ARCH_RP2040)
  bool complete=false,ok=true;
  while((ok=serviceLiveLibraryCatalog(first,entries,complete))&&!complete){
    MainScheduler::serviceUrgent();ConsoleOutput::service();
  }
  return ok;
#else
  (void)first;(void)entries;return false;
#endif
}
bool serviceLiveLibraryCatalog(unsigned first,uint8_t* entries,bool& complete){
  complete=false;
#if defined(ARDUINO_ARCH_RP2040)
  if(!running||pending()||!entries||!LibraryQuery::valid(first))return false;
  if(catalogReading){
    if(!catalogReply.complete()&&millis()-catalogStarted<5000)return true;
    const bool matches=catalogFirst==first;
    const bool ok=catalogReply.complete()&&!catalogReply.failed;
    if(matches&&ok){memcpy(entries,catalogReply.bytes,CatalogTransfer::kBytes);complete=true;}
    catalogReply.ticket=0;catalogReading=false;
    if(matches)return ok;
  }
  if(!++catalogTicket)++catalogTicket;
  catalogReply.begin(catalogTicket);catalogFirst=first;catalogStarted=millis();
  MusicalSpi::Event e;e.kind=MusicalSpi::CatalogRequest;e.id=first;e.generation=catalogTicket;
  catalogReading=emit(e);if(!catalogReading)catalogReply.ticket=0;
  return true; // Full musical queue: let it drain before trying this page again.
#else
  (void)first;(void)entries;return false;
#endif
}
void cancelSamplerCatalog(){
#if defined(ARDUINO_ARCH_RP2040)
  // Drain the old ticket without blocking navigation or accepting its page.
  if(catalogReading)catalogFirst=~0u;
#endif
}
void resumeSampler(bool available,bool changed){
  // AssetSource reports the audio board's actual residency. A codec/output
  // fault can destroy its sampler while our last successful start is cached.
  // In that case selecting an instrument must prepare the engine again.
  if(!available&&samplerResident())invalidateAudioEngine();
  samplerColorsChanged|=changed;presetWarm=available;presetWarmEngine=unsigned(MusicalSpi::Instrument::Sampler);presetWarmVoices=16;
}
void publishMap(const HexBoardContent::Key* source) {
  for (unsigned i = 0; i < kMainKeyCount; ++i) mapping[i] = source[i];
  mapped = true;
}
#if defined(ARDUINO_ARCH_RP2040)
// The start sequence, run from the synth setup job. It resumes at its last
// wait on every visit, so the other jobs keep their turns while audio prepares
// an engine. See serviceStart().
static struct Starting {
  bool active=false,requested=false;
  bool expected=false; // The player had the synth on, so a failed start is not left off.
  uint16_t line=0; // Resume point.
  // What was asked for, and what is being started now (recovery restarts with the outgoing instrument).
  MusicalSpi::Instrument requestedSound=MusicalSpi::Instrument::Physical,sound=MusicalSpi::Instrument::Physical,outgoing=MusicalSpi::Instrument::Physical;
  // Set while the requested instrument is retried cold after a refused warm prepare: what to return to if that fails too.
  MusicalSpi::Instrument fallback=MusicalSpi::Instrument::None;
  unsigned requestedSource=MusicalSpi::kSelectedSampler,samplerSource=MusicalSpi::kSelectedSampler,voiceLimit=0,key=0;
  PresetStart presetStart=PresetStart::Normal;
  bool queuedHandoff=false,acknowledged=false,sampler=false,wave=false,selectSampler=false,directHandoff=false;
  bool recallSampler=false,replacePresetEngine=false,retained=false,warm=false,keepOutput=false;
  uint32_t selector=0,deadline=0,prepareUs=0,sessionStarted=0,recallSelector=0;
  SampleProtocol::Identity exciter;
  AudioUpdate::Step step=AudioUpdate::Step::Done;
  AudioUpdate::MusicStart music=AudioUpdate::MusicStart::Failed;
  Sampler::PatchPerformance performance;
} starting;
static bool benchArmed=false,benchArmedExpression=false; // A benchmark begins when its start finishes.
#endif
void panic() {
  clearKeys();
#if defined(ARDUINO_ARCH_RP2040)
  Sketchbook::soundStopped();
#endif
  if(running){
#if defined(ARDUINO_ARCH_RP2040)
    if (switchReadinessPending) switchActivationSent=false;
#endif
    bool interruptedSample=sampleSync!=~0u;
    for(unsigned i=0;i<queue.count&&!interruptedSample;++i){const auto kind=MusicalSpi::Queue::value(queue.events[(queue.read+i)%MusicalSpi::kQueueCapacity]).kind;interruptedSample=kind>=MusicalSpi::SampleBegin&&kind<=MusicalSpi::SampleCommit;}
    queue.panic();outputFadePending=true;monoPending=true;if(sendsTuning()){tuningSync=0;tuningQueued=false;}if(monoActive())sendMonoConfiguration();controllerPending=performancePending=true;modelPending=fxPending=tiltPending=modPending=true;advancedSync=wavetableSelected()?0:~0u;advancedQueued=false;
    if(instrument==MusicalSpi::Instrument::Sampler||instrument==MusicalSpi::Instrument::Wavetable){modelPending=tiltPending=modPending=false;fxPending=instrument==MusicalSpi::Instrument::Sampler;sampleSync=~0u;sampleConfigPending=sampleLoopPending=false;return;}
    if(interruptedSample)sampleSync=0;
    sampleConfigPending=sampleLoopPending=true;previewUntil=0;
  }
}
// Ends the live session. Unless a completed handoff already released it,
// audio's lease then expires: it silences all voices, flushes partial DMA and
// restores 284-byte updater framing before the next command. Returns when
// that will be, or 0 with nothing to wait for.
static uint32_t endSession() {
#if defined(ARDUINO_ARCH_RP2040)
  Sketchbook::soundStopped();
  catalogReply.ticket=0;catalogReading=false;
  const bool acknowledged=handoff==Handoff::Complete;
#endif
  handoff=Handoff::None;switchReadinessPending=switchFullCapacityPending=false;
  pendingAction = 0;modelPending=fxPending=false;
  bench = false;wavetableTransfer.uploading=false;advancedSync=~0u;advancedQueued=false;
  if (!running) return 0;
#if defined(ARDUINO_ARCH_RP2040)
  if(instrument==MusicalSpi::Instrument::Sampler)LedDiagnostics::clearSamplerColors();
#endif
  running = bench = false;previewUntil=0; clearKeys(); queue.clear();
#if defined(ARDUINO_ARCH_RP2040)
  if(transferActive){dma_channel_abort(musicRx);dma_channel_abort(musicTx);transferActive=false;}
  SPI.endTransaction();
  digitalWrite(kPinAudioCs, HIGH); digitalWrite(kPinMainIrq, LOW);
  uint32_t deadline=millis()+MusicalSpi::kLeaseMs+20;
  if(leaseHeldUntil&&int32_t(leaseHeldUntil-deadline)>0)deadline=leaseHeldUntil;
  hold=Hold::None;leaseHeldUntil=0;
  if (acknowledged) return 0;
  return deadline|1;
#else
  return 0;
#endif
}
void stop() {
#if defined(ARDUINO_ARCH_RP2040)
  // A maintenance command is taking the link from an unanswered question.
  if(recovery.stage==SynthRecovery::Stage::Asking)AudioUpdate::stepCancel();
  recovery.defer(millis());
  // A start still in progress ends with the session.
  if(starting.active){AudioUpdate::stepCancel();starting.active=false;starting.line=0;startupSampler=samplerPreviewStart=benchArmed=false;}
#endif
  const uint32_t deadline=endSession();
#if defined(ARDUINO_ARCH_RP2040)
  if(!deadline)return;
  // Maintenance-only wait for the lease to expire.
  if(presetDeferStop)presetLeaseUntil=deadline;
  else while(int32_t(millis()-deadline)<0){MainScheduler::serviceUrgent();ConsoleOutput::service();}
#else
  (void)deadline;
#endif
}
bool pending();
static void fxAdopt(const MusicalSpi::FxRack& rack);
static MusicalSpi::FxRack fxNext;  // The rack being built for the next change: an edit's, or a sampler sound's own.
#if defined(ARDUINO_ARCH_RP2040)
static SampleProtocol::Identity exciterFor(MusicalSpi::Instrument target){
  if(target==MusicalSpi::Instrument::Wavetable)
    return {uint16_t(WavetableSynth::attackWords(wavetable)),WavetableSynth::attackCrc(wavetable)};
  if(MusicalSpi::exciterCapacity(target))return {uint16_t(sampleInfo.length),sampleInfo.crc};
  return {};
}
static void beginHandoff(MusicalSpi::Instrument target,uint32_t selector,bool recall=false){
  switchTarget=target;switchSelector=selector;switchRecall=recall;
  switchExciter=recall?SampleProtocol::Identity{}:exciterFor(target);
  switchStartedUs=time_us_32();switchPrepareUs=0;handoff=Handoff::Send;
}
#endif
#if defined(ARDUINO_ARCH_RP2040)
// The start's own stop. A preset job defers the lease wait to its own
// schedule; otherwise the sequence waits it out. A stop requested meanwhile
// stays queued.
static uint32_t endLiveSession(){
  const uint8_t queued=pendingAction;
  uint32_t deadline=endSession();
  pendingAction=queued;
  if(deadline&&presetDeferStop){presetLeaseUntil=deadline;deadline=0;}
  return deadline;
}
static void beginStart(MusicalSpi::Instrument sound,unsigned samplerSource,PresetStart presetStart,bool queuedHandoff,bool requested){
  auto& s=starting;
  s.active=true;s.requested=requested;s.expected=recovery.expected(running,false,false);s.line=0;s.fallback=MusicalSpi::Instrument::None;
  s.sound=s.requestedSound=sound;s.samplerSource=s.requestedSource=samplerSource;s.presetStart=presetStart;s.queuedHandoff=queuedHandoff;
}
// The sequence resumes at its last wait on every visit (a protothread): each
// START_WAIT records its line, and the switch jumps back to it. Nothing that
// outlives a wait may be a local; it lives in `starting`.
#define START_BEGIN switch(starting.line){case 0:
#define START_WAIT(condition) do{starting.line=__LINE__;[[fallthrough]];case __LINE__:if(!(condition))return false;}while(0)
#define START_END }
// Waits for the queued audio command; starting.step holds its result.
#define START_COMMAND() START_WAIT((starting.step=AudioUpdate::stepService())!=AudioUpdate::Step::Pending)
// A text command whose reply prints to the console. A failure prints and the sequence continues, as before.
#define START_TEXT(text) do{if(AudioUpdate::stepText(text))START_WAIT((starting.step=AudioUpdate::stepTextService(Serial))!=AudioUpdate::Step::Pending);}while(0)
// Runs the whole sequence again for another instrument: recovery and the cold retry.
#define START_AGAIN(target,source) do{starting.sound=(target);starting.samplerSource=(source);starting.presetStart=PresetStart::Normal;starting.queuedHandoff=false;starting.line=0;return false;}while(0)

// Advances the start. True once it has finished, live or not; false while it waits.
static bool serviceStart() {
  auto& s=starting;Stream& out=Serial;
  using Step=AudioUpdate::Step;
  START_BEGIN
  if(!MusicalSpi::knownInstrument(unsigned(s.sound))){out.println("error,synth_instrument");return true;}
  if(musicRx<0)musicRx=dma_claim_unused_channel(false);
  if(musicTx<0)musicTx=dma_claim_unused_channel(false);
  if(musicRx<0 || musicTx<0){out.println("error,music_dma_unavailable");return true;}
  s.acknowledged=false;
  s.sampler=s.sound==MusicalSpi::Instrument::Sampler;
  s.wave=s.sound==MusicalSpi::Instrument::Wavetable;
  s.selectSampler=s.sampler&&SamplerLibrary::validSource(s.samplerSource);
  s.selector=s.sampler?s.samplerSource:s.wave?WavetableSynth::tableCrc(wavetable):0;
  s.outgoing=instrument;
  if (s.queuedHandoff||(running && audioReady && MusicalSpi::warmPair(instrument,s.sound))) {
    if(!s.queuedHandoff)beginHandoff(s.sound,s.selector);
    // The live session carries the handoff; SynthOutput::service() completes it.
    START_WAIT(s.queuedHandoff||!running||handoff==Handoff::Complete||handoff==Handoff::Rejected||time_us_32()-switchStartedUs>=250000);
    if (handoff==Handoff::Rejected) {
      handoff=Handoff::None;
      out.println("error,synth_switch_target_unavailable");return true;
    }
    s.acknowledged=handoff==Handoff::Complete;
    switchHandoffUs=time_us_32()-switchStartedUs;
    if(!s.acknowledged){
      out.println("error,synth_switch_timeout");
      s.deadline=endLiveSession();
      START_WAIT(!s.deadline||int32_t(millis()-s.deadline)>=0);
      invalidateAudioEngine();
      START_AGAIN(s.outgoing,MusicalSpi::kSelectedSampler);
    }
  }
  s.directHandoff=s.acknowledged&&!switchRecall;
  s.exciter=exciterFor(s.sound);
  s.deadline=endLiveSession();
  START_WAIT(!s.deadline||int32_t(millis()-s.deadline)>=0);
  // The warm command consumes the verified identity. A maintenance command
  // in between would also cancel the audio board's handoff acknowledgement.
  if(!s.directHandoff&&MusicalSpi::exciterCapacity(s.sound)){
    AudioUpdate::exciterLoadBegin(s.exciter.frames,s.exciter.crc);
    START_COMMAND();
    if(s.step!=Step::Done){out.println(s.wave?"error,attack_sample_unavailable":"error,sample_asset_unavailable");return true;}
  }
  {
    s.voiceLimit=heldLimit(s.sound);
    const bool resident=audioEngineResident&&residentEngine==unsigned(s.sound)&&(s.wave||residentVoices==s.voiceLimit);
    s.recallSampler=s.acknowledged&&s.presetStart==PresetStart::Retained&&s.sampler&&resident;
    s.replacePresetEngine=s.presetStart==PresetStart::Retained&&!resident;
  }
  s.retained=false;
  if((s.acknowledged&&!s.recallSampler)||s.replacePresetEngine){
    AudioUpdate::warmEngineBegin(unsigned(s.sound),s.selector);
    START_COMMAND();
    s.prepareUs=0;
    s.retained=AudioUpdate::warmEngineEnd(s.step,unsigned(s.sound),s.prepareUs);
    if(s.retained)switchPrepareUs+=s.prepareUs;
  }
  if(s.replacePresetEngine){
    s.presetStart=s.retained?PresetStart::Prepared:PresetStart::Normal;
    if(!s.retained)START_TEXT("engine stop");
  }
  if (s.acknowledged && !s.retained && !s.recallSampler) {
    // Audio refuses a warm prepare when the heap, as the outgoing engine and
    // the open output left it, cannot hold the new engine's large spans. It
    // has closed the output, so a cold start lays the heap out afresh: start
    // what the player asked for that way, and keep the old sound in reserve.
    out.println("synth,retry=cold_start");
    invalidateAudioEngine();
    s.fallback=s.outgoing;
    START_AGAIN(s.sound,s.samplerSource);
  }
  if (s.selectSampler) {
    if (s.retained) {
      SamplerLibrary::noteSelection(s.samplerSource);
      AudioUpdate::samplerPerformanceBegin();
      START_COMMAND();
      if(!SamplerLibrary::acceptPerformance(AudioUpdate::samplerPerformanceEnd(s.step,s.performance),s.performance))out.println("error,sampler_performance_unavailable");
      AudioUpdate::samplerRackBegin();
      START_COMMAND();
      AudioUpdate::samplerRackEnd(s.step,fxNext);fxAdopt(fxNext);  // Empty when it cannot be read.
    } else {
      // Release another engine only when actually selecting a sampler instrument.
      if(!samplerResident())START_TEXT("engine stop");
      if(!AudioUpdate::samplerInstrumentBegin(s.samplerSource,startupSampler?UserSettings::get().sound.path:nullptr)){out.println("error,sampler_source_unavailable");return true;}
      START_COMMAND();
      if(!AudioUpdate::samplerInstrumentEnd(s.step,s.samplerSource)){out.println("error,sampler_source_unavailable");return true;}
      AudioUpdate::samplerPerformanceBegin();
      START_COMMAND();
      if(!SamplerLibrary::acceptPerformance(AudioUpdate::samplerPerformanceEnd(s.step,s.performance),s.performance)){out.println("error,sampler_source_unavailable");return true;}
      AudioUpdate::samplerRackBegin();
      START_COMMAND();
      AudioUpdate::samplerRackEnd(s.step,fxNext);fxAdopt(fxNext);  // Empty when it cannot be read.
    }
    samplerEdits={};
  }
  monoPending=performancePending=true;controllerPending=!s.sampler;samplerGlidePending=s.sampler&&glidePedalDown;
  s.warm=audioEngineResident&&residentEngine==unsigned(s.sound)&&residentVoices==s.voiceLimit&&
      (s.sound!=MusicalSpi::Instrument::Wavetable||(residentTableCrc==s.selector&&residentAttackCrc==WavetableSynth::attackCrc(wavetable)&&residentAttackDescriptor==wavetable.parameters[WavetableSynth::AttackFrames]))&&
      (s.sampler||s.sound==MusicalSpi::Instrument::Wavetable||
       (presetWarm&&presetWarmEngine==unsigned(s.sound)&&presetWarmVoices==s.voiceLimit));presetWarm=false;
  s.keepOutput=s.retained||s.presetStart!=PresetStart::Normal;
  if (s.wave && !s.warm && !s.keepOutput) {
    AudioUpdate::checkWavetableBegin(WavetableSynth::tableCrc(wavetable));
    START_COMMAND();
    if(s.step!=Step::Done){out.println("error,wavetable_asset_unavailable");return true;}
  }
  if(s.sampler){
    if(!s.warm&&!s.retained)START_TEXT("engine stop");
    if(s.retained||!s.warm||samplerColorsChanged){
      samplerColorsChanged=false;samplerDirect=samplerPalette=false;memset(samplerAssigned,0,sizeof(samplerAssigned));memset(samplerCachedColors,0,sizeof(samplerCachedColors));
      for(s.key=0;s.key<133;s.key+=32){
        AudioUpdate::samplerColorsBegin(s.key);
        START_COMMAND();
        if(!AudioUpdate::samplerColorsEnd(s.step,s.key,samplerCachedColors))break;
      }
      if(s.key>=133)for(unsigned key=0;key<133;++key){samplerAssigned[key]=(samplerCachedColors[key*4+3]&2)!=0;samplerDirect|=samplerAssigned[key];samplerPalette|=(samplerCachedColors[key*4+3]&1)!=0;}
    }
    if(samplerPalette)LedDiagnostics::setSamplerColors(samplerCachedColors);
    pianoKeyDamping=false;
    if(AudioUpdate::cacheSamplerSettingsBegin()){
      START_COMMAND();
      pianoKeyDamping=AudioUpdate::cacheSamplerSettingsEnd(s.step);
    }
  }
  if(!s.warm&&!s.keepOutput)START_TEXT("charge off");
  if (!s.keepOutput) BoardBringup::setDacReleased(true);
  if(!s.warm&&!s.keepOutput)START_TEXT(s.sound == MusicalSpi::Instrument::Sampler ? "engine sampler-live" : s.sound == MusicalSpi::Instrument::Wavetable ? "engine wavetable-live" : "engine physical-live");
  session = rp2040.hwrand32() | 1u;
  s.sessionStarted=time_us_32();
  s.recallSelector=s.wave?s.selector:0;
  AudioUpdate::enterMusicBegin(session,s.presetStart==PresetStart::Retained?&s.recallSelector:nullptr);
  START_COMMAND();
  s.music=AudioUpdate::enterMusicEnd(s.step,out);
  if (s.music != AudioUpdate::MusicStart::Started) {
    invalidateAudioEngine();
    if(s.directHandoff){
      // A lost reply may leave audio in the new musical session until expiry.
      s.deadline=millis()+MusicalSpi::kLeaseMs+20;
      START_WAIT(int32_t(millis()-s.deadline)>=0);
      invalidateAudioEngine();
      START_AGAIN(s.outgoing,MusicalSpi::kSelectedSampler);
    } else if (s.warm && !s.keepOutput && s.music == AudioUpdate::MusicStart::NotReady) {
      // An output fault can release the renderer while the main's cache is
      // still valid locally. A rejected session never took ownership of SPI.
      out.println("synth,retry=cold_renderer");
      START_AGAIN(s.sound,s.samplerSource);
    }
    return true;
  }
  Sketchbook::setupChanged();
  if (s.keepOutput) {
    switchSessionUs=time_us_32()-s.sessionStarted;
    switchReadinessPending=true;switchActivationSent=false;switchFirstBlockUs=0;
    switchFullCapacityPending=s.sampler;
  }
  audioEngineResident=true;residentEngine=unsigned(s.sound);residentVoices=s.voiceLimit;
  if(s.sound==MusicalSpi::Instrument::Wavetable){residentTableCrc=s.selector;residentAttackCrc=WavetableSynth::attackCrc(wavetable);residentAttackDescriptor=wavetable.parameters[WavetableSynth::AttackFrames];}
  if (!mapped) {
    for (unsigned i = 0; i < kMainKeyCount; ++i) {
      auto n = HexBoardLayout::noteForKey(i);
      mapping[i].count = n.valid ? 1 : 0; mapping[i].tones[0].pitch = n.midi_note;
    }
    mapped = true;
  }
  SPI.beginTransaction(SPISettings(MusicalSpi::kClockHz, MSBFIRST, AudioUpdateProtocol::kSpiMode));
  auto r=dma_channel_get_default_config(musicRx);
  channel_config_set_transfer_data_size(&r,DMA_SIZE_8);channel_config_set_read_increment(&r,false);channel_config_set_write_increment(&r,true);channel_config_set_dreq(&r,spi_get_dreq(spi0,false));
  dma_channel_configure(musicRx,&r,&reply,&spi_get_hw(spi0)->dr,sizeof(request),false);
  auto t=dma_channel_get_default_config(musicTx);
  channel_config_set_transfer_data_size(&t,DMA_SIZE_8);channel_config_set_read_increment(&t,true);channel_config_set_write_increment(&t,false);channel_config_set_dreq(&t,spi_get_dreq(spi0,true));
  dma_channel_configure(musicTx,&t,&spi_get_hw(spi0)->dr,&request,sizeof(request),false);
  maxDmaUs=maxCpuUs=frameCpuUs=measuredFrames=0;cpuTotalUs=0;
  controlWindowMs=lastControlSendMs=millis();controlPeriodMs=5;controlFrames=0;
  audioReady=false;samplerLoading={};sequence = 0; awaitingLow = transferActive = false; queue.clear(); clearKeys();
  lastSend = waitingSince = servicedAt = millis(); running = true;hold=Hold::None;leaseHeldUntil=0;
  instrument = s.sound; globalBend = 0;outputFadePending=outputFadeMs!=0;sendMonoConfiguration();
  unsigned kept=0;for(auto id:fx.order)if(id)fx.order[kept++]=id;while(kept<MusicalSpi::kFxCount)fx.order[kept++]=0;
  if(s.sound==MusicalSpi::Instrument::Sampler){if(sendsTuning()){tuningSync=0;tuningQueued=false;}advancedSync=~0u;fxPending=true;modelPending=tiltPending=modPending=sampleConfigPending=sampleLoopPending=false;sampleSync=~0u;BoardBringup::requestScannerStart();out.println("synth,state=live,instrument=sampler,held_limit=16,tail_slots=4");return true;}
  if(s.sound==MusicalSpi::Instrument::Wavetable){tuningSync=0;tuningQueued=false;advancedSync=0;fxPending=true;modelPending=tiltPending=modPending=sampleConfigPending=sampleLoopPending=false;sampleSync=~0u;BoardBringup::requestScannerStart();out.print("synth,state=live,instrument=wavetable,held_limit=");out.print(s.voiceLimit);out.println(",tail_slots=2");return true;}
  {
    // The stored model already passed the DSP budget and the queue is empty,
    // so it goes out as one ordered batch without a budget check per field.
    ConfigurationBatch ordered;
    for (unsigned p = 0; p < MusicalSpi::kPhysicalParameters; ++p) {
      setParameter(p, parameters[p]);
      for (unsigned source = 0; MusicalSpi::routable(p) && source < MusicalSpi::kPhysicalSources; ++source) setRoute(p, source, routes[p][source]);
    }
  }
  // Start already queues the physical model; defer FX until that batch drains.
  fxPending=tiltPending=modPending=true;sampleSync=(s.warm||s.presetStart==PresetStart::Prepared)&&sampleReadyOnAudio?~0u:0;sampleReadyOnAudio=false;sampleConfigPending=sampleLoopPending=true;
  BoardBringup::requestScannerStart();
  out.print("synth,state=live,held_limit=");out.print(s.voiceLimit);out.print(",tail_slots=2,spi_hz=");out.println(MusicalSpi::kClockHz);
  START_END
  return true;
}
// What the caller did after the old synchronous start returned.
static void finishStart() {
  auto& s=starting;
  s.line=0;
  if(!running&&s.fallback!=MusicalSpi::Instrument::None){
    // The cold retry of a refused switch failed as well: return to the old sound.
    Serial.println("error,synth_switch_prepare_failed");
    s.sound=s.fallback;s.fallback=MusicalSpi::Instrument::None;
    s.samplerSource=MusicalSpi::kSelectedSampler;s.presetStart=PresetStart::Normal;s.queuedHandoff=false;
    invalidateAudioEngine();
    return;
  }
  s.active=false;
  const bool ours=recovery.restarting;
  recovery.started(running,millis());
  if(!running&&!ours&&s.expected)recovery.loadFailed(millis());
  if(s.requested)
    samplerPreference=running&&s.requestedSound==MusicalSpi::Instrument::Sampler&&instrument==s.requestedSound&&
      !samplerPreviewStart&&!startupSampler&&SamplerLibrary::validSource(s.requestedSource)&&
      SamplerLibrary::selected()==s.requestedSource?int(s.requestedSource):-1;
  samplerPreviewStart=false;
  presetDeferStop=false;
  if(benchArmed){
    benchArmed=false;
    if (running) {
      benchComplete=false;bench = true; benchExpression = benchArmedExpression; benchStart = lastExpression = millis(); benchStep = 0;
      for (auto& g : benchGeneration) g = 1;
    }
  }
}
#endif
#if defined(ARDUINO_ARCH_RP2040)
// Takes the reason out of the audio board's printed output report.
class StopReason : public Stream {
 public:
  char name[32]="";
  void reset(){matched=length=0;taking=done=false;name[0]=0;}
  int available() override{return 0;}
  int read() override{return -1;}
  int peek() override{return -1;}
  size_t write(uint8_t c) override{
    static constexpr char key[]="last_reason=";
    if(done)return 1;
    if(taking){
      if(c<=' '||c==','||length+1>=sizeof(name)){done=true;return 1;}
      name[length++]=char(c);name[length]=0;return 1;
    }
    matched=c==uint8_t(key[matched])?matched+1:c==uint8_t(key[0])?1:0;
    taking=matched==sizeof(key)-1;return 1;
  }
 private:
  unsigned matched=0,length=0;bool taking=false,done=false;
};
static StopReason stopReason;
// After an unasked stop: read why from the audio board, then start again unless
// its output protected itself. The player's own start or preset load wins.
static void serviceRecovery(){
  using SynthRecovery::Stage;
  const uint32_t now=millis();
  if(recovery.stage==Stage::Asking){
    const auto step=AudioUpdate::stepTextService(stopReason);
    if(step==AudioUpdate::Step::Pending){
      if(now-recovery.at<SynthRecovery::kAskMs)return;
      AudioUpdate::stepCancel();
    }
    recovery.answer(step==AudioUpdate::Step::Done?stopReason.name:nullptr,now);
    Serial.print("synth,event=stopped,reason=");Serial.print(recovery.reason);
    Serial.print(",restart=");Serial.println(recovery.stage==Stage::Wait?1:0);
    return;
  }
  if(running||pendingAction){recovery.stage=Stage::Idle;return;}
  if(!Activity::idle(uint16_t(~Activity::Preview))||AudioUpdate::storageBusy()||presetInputBlocked||Joystick::busy())return;
  if(recovery.stage==Stage::Ask){
    stopReason.reset();
    if(AudioUpdate::stepText("tone status")){recovery.stage=Stage::Asking;recovery.at=now;}
    else recovery.answer(nullptr,now);
  }else if(recovery.due(now)&&requestStart(instrument))recovery.starting();
}
#endif
// Queues the start from the console. It runs from the synth setup job, and its
// result line prints when the sequence ends.
void start(Stream& out, MusicalSpi::Instrument sound) {
#if defined(ARDUINO_ARCH_RP2040)
  if(starting.active){out.println("error,synth_start_busy");return;}
  beginStart(sound,MusicalSpi::kSelectedSampler,PresetStart::Normal,false,false);
#else
  (void)out; (void)sound;
#endif
}
int32_t benchmarkPianoPitch(int32_t pitch){
  return !pianoKeyDamping?pitch:int32_t(std::lround(selectedTuning.nearest(float(pitch)/MusicalSpi::kPitchScale)*MusicalSpi::kPitchScale));
}
void benchmark(Stream& out, MusicalSpi::Instrument sound, bool expression,unsigned controlHz,unsigned registerMode,unsigned voices,unsigned velocity,bool analogPedal,bool keyDamper) {
  if(voices<1||voices>(sound==MusicalSpi::Instrument::Sampler?Sampler::kHeld:18u)||(unsigned(sound)<4&&voices!=(monoConfig.mode()?1u:8u))){out.println("error,synth_voice_capacity");return;}
  benchVoices=sound==MusicalSpi::Instrument::Wavetable&&monoConfig.mode()?1:voices;
  benchVelocity=velocity?velocity:registerMode==7?20:registerMode==8?50:registerMode==9?85:registerMode==10?115:registerMode==4?64:registerMode==17?124:110;benchSamplerLoading=registerMode==5;benchDistinctStereo=sound==MusicalSpi::Instrument::Sampler&&registerMode==16;benchAnalogPedal=analogPedal;benchKeyDamper=keyDamper;benchSustainSteals=registerMode==17;
  if(benchDistinctStereo)for(unsigned i=0;i<Sampler::kTails;++i)benchmarkSpare[i]=MusicalSpi::logHzForMidi(60+benchVoices+i);
#if defined(ARDUINO_ARCH_RP2040)
  if(unsigned(sound)>=4&&!MusicalSpi::warmPair(instrument,sound))stop();
#endif
  if(!benchmarkSin){if(!(benchmarkSin=new(std::nothrow) float[256])){out.println("error,synth_bench_memory");return;}for(unsigned i=0;i<256;++i)benchmarkSin[i]=sinf(i*(6.283185307179586f/256));}
  for(unsigned i=0;i<benchVoices;++i){
    if(benchSustainSteals)benchmarkPitch[i]=MusicalSpi::logHzForMidi(21+i*53%88);
    else if(benchDistinctStereo)benchmarkPitch[i]=MusicalSpi::logHzForMidi(60+i);
    else if(sound==MusicalSpi::Instrument::Physical&&(registerMode==1||(registerMode>=13&&registerMode<=15)))benchmarkPitch[i]=MusicalSpi::logHzForHz(i?55*std::pow(2.,i-1):registerMode==13?29:registerMode==14?14.4:registerMode==15?6.8:12.25);
    else benchmarkPitch[i]=MusicalSpi::logHzForMidi(registerMode==12?60:registerMode==11?48+(i/3)*12+(i%3==1?4:i%3==2?7:0):registerMode>=7?21+i*87/std::max(1u,benchVoices-1):registerMode==6?60+i:registerMode>=3?21+i*3:registerMode==1?9+i:registerMode==2?96+i:sound==MusicalSpi::Instrument::Physical?(i?33+(i-1)*12:9):48+i*3);
    if(sound==MusicalSpi::Instrument::Sampler)benchmarkPitch[i]=benchmarkPianoPitch(benchmarkPitch[i]);
  }
  expressionIntervalMs=controlHz==200?5:controlHz==100?10:20;
#if defined(ARDUINO_ARCH_RP2040)
  if(starting.active){out.println("error,synth_start_busy");return;}
  benchArmed=true;benchArmedExpression=expression;
#else
  (void)expression;
#endif
  start(out, sound);
}
bool bend(float semitones) {
  if (!running || !std::isfinite(semitones) || semitones < -2 || semitones > 2) return false;
  const int32_t bendWord=int32_t(std::round(semitones*65536));
  const float applied=float(bendWord)/65536;
  unsigned keep=0;
  if(physicalStrings()){
    for(unsigned i=0;i<8;++i)if(voiceSlots[i]&&stringBass(double(voicePitch[i])/MusicalSpi::kPitchScale,applied)&&(!keep||int32_t(voiceSlots[i]-voiceSlots[keep-1])>=0))keep=i+1;
    if(queue.count+bassVictims(keep,applied)+1>MusicalSpi::kControlBudget||!retireBassExcept(keep,applied))return false;
  }
  MusicalSpi::Event e; e.kind = MusicalSpi::Bend; e.value = bendWord;
  if (!emit(e)) return false;
  globalBend = applied; return true;
}
bool retunePitch(uint16_t key, uint8_t tone, int32_t logHzQ24) {
  if(monoActive()){if(key>=NoteSources::kCount||tone>=monoKeys.keys[key].count||logHzQ24< -MusicalSpi::kLogHzLimitQ24||logHzQ24>MusicalSpi::kLogHzLimitQ24)return false;monoKeys.keys[key].pitches[tone]=logHzQ24;if(monoSelected.key==key&&monoSelected.tone==tone){MusicalSpi::Event e;e.kind=MusicalSpi::Retune;e.id=1;e.generation=monoGeneration;e.value=logHzQ24;if(!emit(e))return false;monoSelected.pitch=logHzQ24;}return monoSelect();}
  if (!running || key >= kMainKeyCount || tone >= keys[key].count ||
      logHzQ24 < -MusicalSpi::kLogHzLimitQ24 || logHzQ24 > MusicalSpi::kLogHzLimitQ24) return false;
  MusicalSpi::Event e; e.kind = MusicalSpi::Retune; e.id = keys[key].ids[tone];
  e.generation = keys[key].generation;e.value=logHzQ24;
  if(!ownsVoice(e.id,e.generation))return false;
  if(physicalStrings()&&stringBass(double(logHzQ24)/MusicalSpi::kPitchScale,globalBend)){
    if(queue.count+bassVictims(e.id,globalBend)+1>MusicalSpi::kControlBudget||!retireBassExcept(e.id,globalBend))return false;
  }
  if(!emit(e))return false;if(physicalStrings()&&e.id<=8)voicePitch[e.id-1]=logHzQ24;return true;
}
bool retuneHz(uint16_t key, uint8_t tone, double hz) {
  if (!std::isfinite(hz) || hz < std::exp2(-16.0) || hz > std::exp2(16.0)) return false;
  return retunePitch(key, tone, MusicalSpi::logHzForHz(hz));
}
namespace {
// What the estimate reads of the Physical Strings sound being played. A change
// to a whole table is judged with its replacement in place.
DspBudget::Strings strings(){return {parameters,modSettings,&routes[0][0],tiltRoutes,modRoutes,controllerRoutes,&fx,monoConfig.mode()!=0,sampleInfo.enabled&&sampleInfo.length,&physicalMatrix};}
bool stringsFit(const DspBudget::Strings& next){return admit(DspBudget::cost(strings()),DspBudget::cost(next));}
// Changes one value, or leaves it as it was when the sound would no longer fit.
// The values of a whole sound are not judged one at a time.
template<class T> bool change(T& value,T to){
  if(configurationBatch){value=to;return true;}
  const T was=value;const unsigned before=DspBudget::cost(strings());value=to;
  if(admit(before,DspBudget::cost(strings())))return true;
  value=was;return false;
}
}
// The glide of the sound that plays: a sampler instrument keeps its own.
static bool samplerSelected(){return instrument==MusicalSpi::Instrument::Sampler;}
MonoSynth::Config glide(){
 if(!samplerSelected())return monoConfig;
 Sampler::Glide g;
#if defined(ARDUINO_ARCH_RP2040)
 AudioUpdate::playingSamplerGlide(g);
#endif
 const auto edited=[](unsigned id){return samplerEdits.mask>>id&1;};
 if(edited(Sampler::kGlideParameter))g.word=samplerEdits.values[Sampler::kGlideParameter];
 if(edited(Sampler::kGlideOffParameter))g.off=samplerEdits.values[Sampler::kGlideOffParameter]!=0;
 return g.config();
}
// Voices change at once, between notes: audio silences what still rings and
// keeps the sound, so nothing is stopped or loaded again.
// Audio plays an instrument's glide as the pedal has it; the settings stay.
static void sendSamplerGlide(){
 const auto g=Sampler::Glide::of(pedalled(glide()));
 samplerGlidePending=!roomForEdit(2);if(samplerGlidePending)return;
 MusicalSpi::Event e;e.kind=MusicalSpi::Parameter;e.id=Sampler::kGlideParameter;e.value=g.word;emit(e);
 e.id=Sampler::kGlideOffParameter;e.value=g.off;emit(e);
}
void glidePedal(bool down){
 if(down==glidePedalDown)return;glidePedalDown=down;if(!running)return;
 if(samplerSelected())sendSamplerGlide();else if(roomForEdit())sendMonoConfiguration();else monoPending=true;
}
GlideChange setGlide(MonoSynth::Config next){
 if(!next.valid()||pending())return GlideChange::Busy;
 if(samplerSelected()){
  if(next.mode()!=MonoSynth::Poly)return GlideChange::PolyOnly;
  if(!running)return GlideChange::Stopped;  // An instrument's settings come with it, as it loads.
  const auto g=Sampler::Glide::of(next),was=Sampler::Glide::of(glide());if(!roomForEdit(2))return GlideChange::Busy;
  if(g.word!=was.word&&!setSamplerParameter(Sampler::kGlideParameter,g.word))return GlideChange::Busy;
  if(g.off!=was.off&&!setSamplerParameter(Sampler::kGlideOffParameter,g.off))return GlideChange::Busy;
  if(glidePedalDown)sendSamplerGlide();
  return GlideChange::Done;
 }
 if(running&&next.mode()!=monoConfig.mode()){
  if(!supportsMono(instrument)||bench)return GlideChange::Busy;
  if(physicalStrings()&&next.mode()==MonoSynth::Poly){
   auto poly=strings();const unsigned before=DspBudget::cost(poly);poly.mono=false;
   if(!DspBudget::accepts(before,DspBudget::cost(poly)))return GlideChange::TooHeavy;
  }
  if(!roomForEdit(4))return GlideChange::Busy;
  clearKeys();monoConfig=next;sendMonoConfiguration();controllerPending=performancePending=true;return GlideChange::Done;
 }
 return configureMono(next)?GlideChange::Done:GlideChange::Busy;
}
bool setParameter(uint8_t parameter, uint16_t value) {
  if (parameter >= MusicalSpi::kPhysicalParameters) return false;
  if(!roomForEdit())return false;
  if(!change(parameters[parameter],value))return false;
  if(parameter==MusicalSpi::SampleDirect)sampleInfo.direct=value;
  MusicalSpi::Event e; e.kind = MusicalSpi::Parameter; e.id = parameter; e.value = value;
  return !running || emit(e);
}
bool setRoute(uint8_t parameter, uint8_t source, int32_t depthQ16) {
  if (source >= MusicalSpi::kPhysicalSources || !MusicalSpi::validPhysicalRoute(parameter, source, depthQ16)) return false;
  if(!roomForEdit())return false;
  if(!change(routes[parameter][source],depthQ16))return false;
  MusicalSpi::Event e; e.kind = MusicalSpi::Route; e.id = parameter;
  e.velocity = source; e.value = depthQ16;
  return !running || emit(e);
}
Expression expression() { return expressionState; }
OutputMeter takeMeter() { const auto reading = running ? outputMeter : OutputMeter{}; outputMeter = {}; return reading; }
void modelState(uint16_t* values, int32_t* depths) {
  memcpy(values, parameters, sizeof(parameters)); memcpy(depths, routes, sizeof(routes));
}
const MusicalSpi::FxRack& fxState() { return fx; }
bool takeBudgetRejection(){const bool rejected=budgetRejected;budgetRejected=false;return rejected;}
// Admission for a rack: the DSP estimate, routing
// and value limits, and room for `events` in the control budget.
static bool fxAccepted(const MusicalSpi::FxRack& rack,unsigned events) {
  if(instrument==MusicalSpi::Instrument::Physical){auto next=strings();next.rack=&rack;if(!stringsFit(next))return false;}
  if(instrument==MusicalSpi::Instrument::Wavetable&&!wavetableFits(wavetable,rack))return false;
  if(!SynthFx::validRoutes([&](unsigned t,unsigned s){return rack.routes[t][s];})||!MusicalSpi::validFxValues(rack))return false;
  return MusicalSpi::validFxOrder(MusicalSpi::fxOrder(rack)) && roomForEdit(events);
}
static void fxAdopt(const MusicalSpi::FxRack& rack) {
  // A changed tilt polarity takes effect at once, not at the next movement.
  if(memcmp(fx.values[SynthFx::kShared],rack.values[SynthFx::kShared],sizeof(fx.values[0])))motionPending=true;
  fx=rack;
}
bool applyFx(const MusicalSpi::FxRack& rack) {
  // The last pair of an odd source count carries one depth.
  const auto second=[&](unsigned target,unsigned pair){return 2*pair+1<SynthFx::kSources?rack.routes[target][2*pair+1]:0;};
  const auto pairActive=[&](unsigned target,unsigned pair){
    return rack.routes[target][2*pair]||second(target,pair);
  };
  unsigned routeEvents=0;
  for(unsigned target=0;target<SynthFx::kTargets;++target)
    for(unsigned pair=0;pair<MusicalSpi::kFxRoutePairs;++pair)
      routeEvents+=pairActive(target,pair);
  if(!fxAccepted(rack,MusicalSpi::kFxPresetEvents+routeEvents))return false;
  // Accepted as one bounded batch; audio commits only after all settings arrive.
  if(running) {
    ConfigurationBatch ordered;
    MusicalSpi::Event e;e.kind=MusicalSpi::FxBegin;emit(e);
    for(unsigned i=0;i<MusicalSpi::kFxRows;++i)emit(MusicalSpi::fxRowEvent(rack,i));
    for(unsigned i=0;i<MusicalSpi::kVolumeSteps;++i){e={};e.kind=MusicalSpi::FxStep;e.id=i;e.value=rack.steps[i];emit(e);}
    e={};e.kind=MusicalSpi::FxRoute;e.id=MusicalSpi::kFxClearRoutes;emit(e);
    for(unsigned target=0;target<SynthFx::kTargets;++target){
      for(unsigned pair=0;pair<MusicalSpi::kFxRoutePairs;++pair){
        if(!pairActive(target,pair))continue;
        e={};
        e.kind=MusicalSpi::FxRoutePair;
        e.id=target;
        e.velocity=pair;
        e.value=rack.routes[target][2*pair];
        e.generation=second(target,pair)+65536;
        emit(e);
      }
    }
    e={};e.kind=MusicalSpi::FxOrder;e.value=MusicalSpi::fxOrder(rack);emit(e);
    e={};e.kind=MusicalSpi::FxCommit;emit(e);
  }
  fxAdopt(rack);return true;
}
// One rack change: audio stages the rack it has at FxBegin, so the change
// alone travels. A rack still waiting to be sent whole carries it instead.
// A sampler sound's own rack, read from its file when it is chosen. fxNext is free then: no edit is under way.
bool readSamplerRack(){
#if defined(ARDUINO_ARCH_RP2040)
  const bool read=AudioUpdate::samplerRack(fxNext);
#else
  const bool read=false;fxNext={};
#endif
  fxAdopt(fxNext);if(running)fxPending=true;return read;
}
static bool fxEdit(const MusicalSpi::Event& change) {
  if(!fxAccepted(fxNext,3))return false;
  if(running&&!fxPending) {
    ConfigurationBatch ordered;
    MusicalSpi::Event e;e.kind=MusicalSpi::FxBegin;emit(e);emit(change);e={};e.kind=MusicalSpi::FxCommit;emit(e);
  }
  fxAdopt(fxNext);return true;
}
bool editFxValue(unsigned row,unsigned column,uint16_t value) {
  if(row>=MusicalSpi::kFxRows||column>=MusicalSpi::kFxParameters)return false;
  fxNext=fx;fxNext.values[row][column]=value;return fxEdit(MusicalSpi::fxRowEvent(fxNext,row));
}
bool editFxRoute(unsigned target,unsigned source,int32_t depth) {
  if(target>=SynthFx::kTargets||source>=SynthFx::kSources||!Modulation::validWord(depth,SynthFx::sourceOf(source)))return false;
  fxNext=fx;fxNext.routes[target][source]=depth;
  MusicalSpi::Event e;e.kind=MusicalSpi::FxRoute;e.id=uint16_t(target);e.velocity=uint8_t(source);e.value=depth;return fxEdit(e);
}
bool editFxOrder(const uint8_t* order) {
  fxNext=fx;memcpy(fxNext.order,order,sizeof(fxNext.order));
  MusicalSpi::Event e;e.kind=MusicalSpi::FxOrder;e.value=int32_t(MusicalSpi::fxOrder(fxNext));return fxEdit(e);
}
unsigned wavetableLoad(){return DspBudget::cost(wavetable,fx)*100/DspBudget::kLimitUs;}
// The editor's picture of the playing table: sixteen frames of 32 samples,
// asked for four frames at a time in spare reply slots (as the sound browser
// reads names) and kept until the table changes.
// The editor's three readers share the reply slot: whichever asks next first
// collects a reply another left behind, so a page change never strands it.
static void editorRepliesPoll();
static int8_t shapeFrames[MusicalSpi::kShapeTable][MusicalSpi::kShapeSamples];
static uint32_t shapeCrc=0,shapeTicket=0,shapeRetryAt=0;static uint8_t shapeKnown=0,shapeAsking=0xff;
static void shapePoll(){
#if defined(ARDUINO_ARCH_RP2040)
  if(shapeAsking==0xff)return;
  // Another reader may have taken the reply slots: ask again later.
  if(!catalogReading||catalogReply.ticket!=shapeTicket){shapeAsking=0xff;shapeRetryAt=millis()+300;return;}
  if(running&&!catalogReply.complete()&&millis()-catalogStarted<1000)return;
  if(running&&catalogReply.complete()&&!catalogReply.failed&&WavetableSynth::tableCrc(wavetable)==shapeCrc){
    memcpy(shapeFrames[shapeAsking*MusicalSpi::kShapeFrames],catalogReply.bytes,MusicalSpi::kShapeFrames*MusicalSpi::kShapeSamples);shapeKnown|=uint8_t(1u<<shapeAsking);
  }else shapeRetryAt=millis()+500;
  catalogReply.ticket=0;catalogReading=false;shapeAsking=0xff;
#endif
}
bool tableShape(unsigned frame,int8_t* samples){
#if defined(ARDUINO_ARCH_RP2040)
  if(frame>=MusicalSpi::kShapeTable||!running||!wavetableSelected()||pending())return false;
  const uint32_t crc=WavetableSynth::tableCrc(wavetable);
  if(crc!=shapeCrc){shapeCrc=crc;shapeKnown=0;}
  const unsigned group=frame/MusicalSpi::kShapeFrames;
  if(shapeKnown&(1u<<group)){memcpy(samples,shapeFrames[frame],MusicalSpi::kShapeSamples);return true;}
  editorRepliesPoll();
  if(shapeAsking!=0xff||catalogReading||int32_t(millis()-shapeRetryAt)<0)return false;
  if(!++catalogTicket)++catalogTicket;
  catalogReply.begin(catalogTicket);catalogFirst=~0u;catalogStarted=millis();
  MusicalSpi::Event e;e.kind=MusicalSpi::ShapeRequest;e.generation=catalogTicket;e.id=uint16_t(group*MusicalSpi::kShapeFrames);e.value=int32_t(crc);
  if(!emit(e)){catalogReply.ticket=0;return false;}
  catalogReading=true;shapeAsking=uint8_t(group);shapeTicket=catalogTicket;
#else
  (void)frame;(void)samples;
#endif
  return false;
}
// The pickers' picture of the attack audio plays: a built-in or the resident
// recording, asked for once in a spare reply slot and kept until it changes.
static uint8_t attackPeaks[MusicalSpi::kAttackShapeColumns];
static uint32_t attackPeaksCrc=0,attackPeaksTicket=0,attackPeaksRetryAt=0;static uint16_t attackPeaksDescriptor=0;
static uint8_t attackPeaksShape=0xff;static bool attackPeaksKnown=false,attackPeaksAsking=false;
static void attackPeaksPoll(){
#if defined(ARDUINO_ARCH_RP2040)
  if(!attackPeaksAsking)return;
  if(!catalogReading||catalogReply.ticket!=attackPeaksTicket){attackPeaksAsking=false;attackPeaksRetryAt=millis()+300;return;}
  if(running&&!catalogReply.complete()&&millis()-catalogStarted<1000)return;
  if(running&&catalogReply.complete()&&!catalogReply.failed){memcpy(attackPeaks,catalogReply.bytes,sizeof(attackPeaks));attackPeaksKnown=true;}
  else attackPeaksRetryAt=millis()+500;
  catalogReply.ticket=0;catalogReading=false;attackPeaksAsking=false;
#endif
}
bool attackShape(uint8_t* peaks){
#if defined(ARDUINO_ARCH_RP2040)
  using namespace WavetableSynth;
  if(!running||!wavetableSelected()||pending())return false;
  const unsigned shape=option(TransientShape,wavetable.parameters[TransientShape]);
  const uint32_t crc=shape==3?WavetableSynth::attackCrc(wavetable):0;const uint16_t descriptor=shape==3?wavetable.parameters[AttackFrames]:0;
  if(shape!=attackPeaksShape||crc!=attackPeaksCrc||descriptor!=attackPeaksDescriptor){
    attackPeaksShape=uint8_t(shape);attackPeaksCrc=crc;attackPeaksDescriptor=descriptor;attackPeaksKnown=false;attackPeaksRetryAt=0;
  }
  if(attackPeaksKnown){memcpy(peaks,attackPeaks,sizeof(attackPeaks));return true;}
  if(shape==3&&(descriptor&0x3fff)<2)return false;
  editorRepliesPoll();
  if(attackPeaksAsking||catalogReading||int32_t(millis()-attackPeaksRetryAt)<0)return false;
  if(!++catalogTicket)++catalogTicket;
  catalogReply.begin(catalogTicket);catalogFirst=~0u;catalogStarted=millis();
  MusicalSpi::Event e;e.kind=MusicalSpi::AttackShapeRequest;e.generation=catalogTicket;e.id=uint16_t(shape);e.value=int32_t(crc);e.pressure=descriptor;
  if(!emit(e)){catalogReply.ticket=0;return false;}
  catalogReading=true;attackPeaksAsking=true;attackPeaksTicket=catalogTicket;
#else
  (void)peaks;
#endif
  return false;
}
// Picker names: one request at a time in spare reply slots, as the table
// picture above. counts[medium][kind-1]: -1 unknown; a medium that cannot be
// read counts as empty until the indexes change.
static int16_t assetCounts[2][2]={{-1,-1},{-1,-1}};
struct CachedAsset {uint8_t kind=0,medium=0;uint16_t row=0;SynthOutput::AssetName name;};
static CachedAsset assetRows[12];static uint8_t assetNext=0;
struct AssetFound {uint8_t kind=0;uint16_t descriptor=0;uint32_t crc=0;int16_t at[2]={-1,-1};};
static AssetFound assetFound;
struct AssetAsk {uint8_t kind=0,medium=0;uint16_t start=0;uint32_t find=0;uint16_t descriptor=0;};
static AssetAsk assetAsking;static bool assetAsked=false;static uint32_t assetTicket=0,assetRetryAt=0;
// A medium whose names could not be read lists as empty, then is asked again.
static uint32_t assetFailedAt[2][2]={};static uint32_t assetAsks=0,assetReplies=0,assetFailures=0;
static void assetPoll(){
#if defined(ARDUINO_ARCH_RP2040)
  if(!assetAsked)return;
  if(!catalogReading||catalogReply.ticket!=assetTicket){assetAsked=false;assetRetryAt=millis()+300;return;}
  if(running&&!catalogReply.complete()&&millis()-catalogStarted<1000)return;
  const auto& a=assetAsking;const uint8_t* b=catalogReply.bytes;
  if(running&&catalogReply.complete()&&!catalogReply.failed){
    const unsigned count=unsigned(b[0])|unsigned(b[1])<<8,start=unsigned(b[2])|unsigned(b[3])<<8,n=b[4];
    assetCounts[a.medium][a.kind-1]=int16_t(std::min(count,384u));
    if(a.find&&assetFound.kind==a.kind&&assetFound.crc==a.find&&assetFound.descriptor==a.descriptor)assetFound.at[a.medium]=int16_t(start<count?start:-2);
    for(unsigned i=0;i<n&&i<3;++i){
      const uint8_t* row=b+8+44*i;auto& c=assetRows[assetNext];assetNext=uint8_t((assetNext+1)%12);
      c.kind=a.kind;c.medium=a.medium;c.row=uint16_t(start+i);c.name={};
      memcpy(&c.name.crc,row,4);memcpy(&c.name.descriptor,row+4,2);c.name.flags=row[6];c.name.medium=a.medium;memcpy(c.name.name,row+8,35);
    }
  }else if(catalogReply.complete()){
    // That medium cannot be read now (no card, unformatted flash, or busy):
    // list it as empty for a while, then ask again.
    ++assetFailures;assetCounts[a.medium][a.kind-1]=0;assetFailedAt[a.medium][a.kind-1]=millis()|1;if(a.find&&assetFound.kind==a.kind)assetFound.at[a.medium]=-2;
  }else assetRetryAt=millis()+500;
  if(running&&catalogReply.complete()&&!catalogReply.failed)++assetReplies;
  catalogReply.ticket=0;catalogReading=false;assetAsked=false;
#endif
}
static void editorRepliesPoll(){shapePoll();attackPeaksPoll();assetPoll();}
static bool askAssets(unsigned kind,unsigned medium,unsigned start,uint32_t find=0,unsigned descriptor=0){
#if defined(ARDUINO_ARCH_RP2040)
  editorRepliesPoll();
  if(!running||assetAsked||catalogReading||int32_t(millis()-assetRetryAt)<0)return false;
  if(!++catalogTicket)++catalogTicket;
  catalogReply.begin(catalogTicket);catalogFirst=~0u;catalogStarted=millis();
  MusicalSpi::Event e;e.kind=MusicalSpi::AssetRequest;e.generation=catalogTicket;e.id=uint16_t(start);e.velocity=uint8_t(medium|kind<<1);e.value=int32_t(find);e.pressure=uint16_t(find?descriptor:0);
  if(!emit(e)){catalogReply.ticket=0;return false;}
  catalogReading=true;assetAsked=true;assetTicket=catalogTicket;++assetAsks;assetAsking={uint8_t(kind),uint8_t(medium),uint16_t(start),find,uint16_t(descriptor)};
  return true;
#else
  (void)kind;(void)medium;(void)start;(void)find;(void)descriptor;return false;
#endif
}
int assetCount(unsigned kind){
  if(kind<1||kind>2)return 0;
  for(unsigned m=0;m<2;++m){auto& at=assetFailedAt[m][kind-1];if(at&&millis()-at>5000){at=0;assetCounts[m][kind-1]=-1;}}
  for(unsigned m=0;m<2;++m){const unsigned medium=m^1;if(assetCounts[medium][kind-1]<0){askAssets(kind,medium,0);return -1;}} // Flash (1) first.
  return assetCounts[1][kind-1]+assetCounts[0][kind-1];
}
bool assetName(unsigned kind,unsigned index,AssetName& out){
  if(assetCount(kind)<0)return false;
  const unsigned onFlash=unsigned(assetCounts[1][kind-1]);
  const unsigned medium=index<onFlash?1:0,row=index<onFlash?index:index-onFlash;
  if(row>=unsigned(assetCounts[medium][kind-1]))return false;
  for(const auto& c:assetRows)if(c.kind==kind&&c.medium==medium&&c.row==row){out=c.name;return true;}
  askAssets(kind,medium,row);return false;
}
int assetFind(unsigned kind,uint32_t crc,unsigned descriptor){
  if(kind<1||kind>2||!crc)return -2;
  if(assetCount(kind)<0)return -1;
  auto& f=assetFound;
  if(f.kind!=kind||f.crc!=crc||f.descriptor!=descriptor){f={};f.kind=uint8_t(kind);f.crc=crc;f.descriptor=uint16_t(kind==2?descriptor:0);}
  for(unsigned m=0;m<2;++m){
    const unsigned medium=m^1;
    if(f.at[medium]==-1){askAssets(kind,medium,0,crc,f.descriptor);return -1;}
    if(f.at[medium]>=0)return medium?f.at[1]:assetCounts[1][kind-1]+f.at[0];
  }
  return -2;
}
// A name the pickers have read for this asset, from the row cache.
static bool cachedAssetName(unsigned kind,uint32_t crc,unsigned descriptor,AssetName& out){
  for(const auto& c:assetRows)if(c.kind==kind&&c.name.crc==crc&&(kind==1||c.name.descriptor==descriptor)){out=c.name;return true;}
  return false;
}
void printAssetCache(Stream& out){
  out.print("synth_assets,flash_tables=");out.print(assetCounts[1][0]);out.print(",flash_attacks=");out.print(assetCounts[1][1]);
  out.print(",sd_tables=");out.print(assetCounts[0][0]);out.print(",sd_attacks=");out.print(assetCounts[0][1]);
  out.print(",asks=");out.print(assetAsks);out.print(",replies=");out.print(assetReplies);out.print(",failures=");out.print(assetFailures);
  out.print(",asking=");out.print(assetAsked);
#if defined(ARDUINO_ARCH_RP2040)
  out.print(",catalog_reading=");out.print(catalogReading);
#endif
  out.print(",running=");out.println(running);
}
void assetsChanged(){for(auto& row:assetCounts)row[0]=row[1]=-1;for(auto& row:assetFailedAt)row[0]=row[1]=0;for(auto& c:assetRows)c={};assetFound={};assetRetryAt=0;}
void tilt(int16_t& x,int16_t& y){x=tiltX;y=tiltY;}
// Short attack assets share the immutable PCM store, never Physical's settings.
bool attackStored(unsigned frames,uint32_t crc){
 if(running||sampleInfo.uploading||attackUpload.active||frames<2||frames>WavetableSynth::kAttackWords)return false;
#if defined(ARDUINO_ARCH_RP2040)
 return SampleStorage::select(frames,crc);
#else
 (void)crc;return false;
#endif
}
bool attackBegin(unsigned frames,uint32_t crc,unsigned medium){
 if(running||sampleInfo.uploading||attackUpload.active||frames<2||frames>WavetableSynth::kAttackWords||!SampleStorage::begin(frames,crc,medium))return false;
 invalidateAudioEngine();attackUpload={frames,0,crc,millis(),true};return true;
}
bool attackWrite(unsigned offset,const int16_t* values,unsigned count){
 if(!attackUpload.active||offset!=attackUpload.received||!count||count>128||count>attackUpload.length-offset)return false;
 if(!SampleStorage::write(offset*2,reinterpret_cast<const uint8_t*>(values),count*2))return false;
 attackUpload.received+=count;attackUpload.activity=millis();return true;
}
bool attackCommit(){
 if(!attackUpload.active||attackUpload.received!=attackUpload.length)return false;
#if !defined(ARDUINO_ARCH_RP2040)
 if(SampleProtocol::checksum(sampleFrames,attackUpload.length)!=attackUpload.crc)return false;
#endif
 if(!SampleStorage::commit()){attackCancel();return false;}attackUpload={};return true;
}
void attackCancel(){if(attackUpload.active){SampleStorage::abort();attackUpload={};}}
bool attackRead(unsigned offset,int16_t* values,unsigned count){
 const unsigned length=WavetableSynth::attackWords(wavetable);
 if(attackUpload.active||!values||!count||count>64||offset>length||count>length-offset)return false;
#if defined(ARDUINO_ARCH_RP2040)
 if(running){
  if(!wavetableSelected()||pending()||catalogReading)return false;
  if(!++catalogTicket)++catalogTicket;catalogReply.begin(catalogTicket);catalogFirst=~0u;catalogStarted=millis();
  MusicalSpi::Event e;e.kind=MusicalSpi::AttackRequest;e.generation=catalogTicket;e.id=offset;e.pressure=length;e.value=int32_t(WavetableSynth::attackCrc(wavetable));e.velocity=count;
  if(!emit(e)){catalogReply.ticket=0;return false;}catalogReading=true;
  while(running&&!catalogReply.complete()&&millis()-catalogStarted<1000){MainScheduler::serviceUrgent();ConsoleOutput::service();}
  const bool ok=catalogReply.complete()&&!catalogReply.failed;if(ok)memcpy(values,catalogReply.bytes,count*2);
  catalogReply.ticket=0;catalogReading=false;return ok;
 }
#endif
 return SampleStorage::read(length,WavetableSynth::attackCrc(wavetable),offset*2,reinterpret_cast<uint8_t*>(values),count*2);
}
SampleState sampleState(){
  auto result=sampleInfo;result.ready=!running||(sampleSync==~0u&&!sampleConfigPending&&!sampleLoopPending);
  if(running&&result.ready)for(unsigned i=0;i<queue.count;++i){const auto kind=MusicalSpi::Queue::value(queue.events[(queue.read+i)%MusicalSpi::kQueueCapacity]).kind;if(kind>=MusicalSpi::SampleBegin&&kind<=MusicalSpi::SampleLoop){result.ready=false;break;}}
  return result;
}
bool sampleBegin(unsigned length,uint32_t crc,unsigned medium){
  if(running||attackUpload.active||length>SampleProtocol::kFrames||!SampleStorage::begin(length,crc,medium))return false;
  if(!sampleInfo.uploading)sampleBeforeUpload=sampleInfo;
  sampleActivity=millis();sampleInfo.uploading=true;sampleInfo.loop={};sampleLoopPending=true;sampleInfo.length=length;if(!length)sampleInfo.enabled=false;sampleExpectedCrc=crc;sampleReceived=0;return true;
}
bool sampleWrite(unsigned offset,const int16_t* values,unsigned count){
  if(!sampleInfo.uploading||offset!=sampleReceived||!count||count>2*SampleProtocol::kChunk||offset+count>sampleInfo.length)return false;
  if(!SampleStorage::write(offset*2,reinterpret_cast<const uint8_t*>(values),count*2))return false;sampleReceived+=count;sampleActivity=millis();return true;
}
bool sampleCommit(){
  if(!sampleInfo.uploading||sampleReceived!=sampleInfo.length)return false;
#if !defined(ARDUINO_ARCH_RP2040)
  if(SampleProtocol::checksum(sampleFrames,sampleReceived)!=sampleExpectedCrc)return false;
#endif
  if(!SampleStorage::commit())return false;
  sampleInfo.uploading=false;sampleInfo.crc=sampleExpectedCrc;sampleSync=0;return true;
}
void sampleCancel(){
 if(!sampleInfo.uploading)return;SampleStorage::abort();sampleInfo=sampleBeforeUpload;
 sampleReceived=sampleInfo.length;sampleExpectedCrc=sampleInfo.crc;sampleSync=~0u;sampleConfigPending=sampleLoopPending=true;
}
bool sampleTransferred(unsigned offset,unsigned bytes){
 if(attackUpload.active){if((offset&1)||(bytes&1)||offset/2!=attackUpload.received||bytes/2>attackUpload.length-attackUpload.received)return false;attackUpload.received+=bytes/2;attackUpload.activity=millis();return true;}
 if(!sampleInfo.uploading||(offset&1)||(bytes&1)||offset/2!=sampleReceived||bytes/2>sampleInfo.length-sampleReceived)return false;
 sampleReceived+=bytes/2;sampleActivity=millis();return true;
}
bool sampleConfigure(bool enabled,uint16_t gain,uint16_t direct){if(enabled&&(!sampleInfo.length||sampleInfo.uploading))return false;auto next=strings();next.sample=enabled;if(!stringsFit(next))return false;sampleInfo.enabled=enabled;sampleInfo.gain=gain;sampleInfo.direct=direct;setParameter(MusicalSpi::SampleDirect,direct);sampleConfigPending=true;return true;}
bool sampleLoopConfigure(const SampleProtocol::Loop& loop){
  if(sampleInfo.uploading||!SampleProtocol::validLoop(loop,sampleInfo.length))return false;
  if(SampleProtocol::sameLoop(loop,sampleInfo.loop))return true;
  if(running)return false; // Seam preparation is a muted setup operation.
  sampleInfo.loop=loop;sampleLoopPending=true;return true;
}
bool sampleRead(unsigned offset,int16_t* values,unsigned count){if(sampleInfo.uploading||!count||count>SampleProtocol::kChunk||offset+count>sampleInfo.length)return false;return SampleStorage::read(sampleInfo.length,sampleInfo.crc,offset*2,reinterpret_cast<uint8_t*>(values),count*2);}
bool samplePreview(){
  const bool wave=wavetableSelected();const unsigned length=wave?WavetableSynth::attackFrameCount(wavetable):sampleInfo.length;
 if(!running||!playable()||(!wave&&(sampleSync!=~0u||!sampleInfo.enabled||!length))||queue.count+3>MusicalSpi::kControlBudget)return false;
  if(previewUntil){MusicalSpi::Event off;off.kind=MusicalSpi::Off;off.id=MusicalSpi::kPreviewNoteId;off.generation=previewGeneration;off.velocity=64;emit(off);}
  if(++previewGeneration==0)++previewGeneration;
  MusicalSpi::Event e;e.kind=MusicalSpi::On;e.id=MusicalSpi::kPreviewNoteId;e.generation=previewGeneration;e.velocity=100;e.value=MusicalSpi::logHzForHz(220);emit(e);
#if defined(ARDUINO_ARCH_RP2040)
  previewUntil=millis()+std::max(700u,unsigned(length*1000u/(wave?WavetableSynth::attackRate(wavetable):SampleProtocol::kRate)+100));
#endif
  return true;
}
bool applyModel(const uint16_t* values, const int32_t* depths) {
  for (unsigned r = 0; r < MusicalSpi::kPhysicalParameters * MusicalSpi::kPhysicalSources; ++r)
    if (!MusicalSpi::validPhysicalRoute(r / MusicalSpi::kPhysicalSources, r % MusicalSpi::kPhysicalSources, depths[r])) return false;
  {auto next=strings();next.parameters=values;next.routes=depths;if(!stringsFit(next))return false;}
  // Two markers plus all coefficient changes. Core 0 is the sole queue
  // owner, so reserving the complete batch prevents a partial preset enqueue.
  constexpr unsigned batchSize = MusicalSpi::kPhysicalPresetEvents;
  if (!roomForEdit(batchSize)) return false;
  ConfigurationBatch ordered;
  if (running) { MusicalSpi::Event e; e.kind = MusicalSpi::PresetBegin; emit(e); }
  for (unsigned p = 0; p < MusicalSpi::kPhysicalParameters; ++p) {
    setParameter(p, values[p]);
    for (unsigned s = 0; MusicalSpi::routable(p) && s < MusicalSpi::kPhysicalSources; ++s) setRoute(p, s, depths[p * MusicalSpi::kPhysicalSources + s]);
  }
  if (running) { MusicalSpi::Event e; e.kind = MusicalSpi::PresetCommit; emit(e); }
  return true;
}
void motion(int16_t x,int16_t y){if(x==tiltX&&y==tiltY)return;tiltX=x;tiltY=y;motionPending=true;}
void rock(int16_t value,int16_t shake){rockValue=value;shakeValue=shake;}
unsigned springInput(){return fx.values[SynthFx::kSpringRow][SynthFx::kSpringInput];}
bool setTiltRoute(uint8_t id,uint8_t axis,int32_t depth){if(axis>1||!MusicalSpi::validPhysicalRoute(id,axis+3,depth))return false;if(!roomForEdit()||!change(tiltRoutes[id*2+axis],depth))return false;if(running){MusicalSpi::Event e;e.kind=MusicalSpi::TiltRoute;e.id=id;e.velocity=axis;e.value=depth;emit(e);}return true;}
void tiltState(int32_t* depths){memcpy(depths,tiltRoutes,sizeof(tiltRoutes));}
bool applyTiltRoutes(const int32_t* depths){for(unsigned i=0;i<MusicalSpi::kTiltRoutes;++i)if(!MusicalSpi::validPhysicalRoute(i/2,i%2+3,depths[i]))return false;auto next=strings();next.tilt=depths;if(!stringsFit(next)||!roomForEdit(MusicalSpi::kTiltPresetEvents))return false;ConfigurationBatch ordered;if(running){MusicalSpi::Event e;e.kind=MusicalSpi::PresetBegin;emit(e);}for(unsigned i=0;i<MusicalSpi::kTiltRoutes;++i)setTiltRoute(i/2,i%2,depths[i]);if(running){MusicalSpi::Event e;e.kind=MusicalSpi::PresetCommit;emit(e);}return true;}
void performanceControls(bool sustain,uint16_t expression,int16_t modulation,uint8_t type,uint16_t position){
  const bool sampler=instrument==MusicalSpi::Instrument::Sampler;
  performancePending|=sustain!=pedalDown||expression!=pedalExpression||modulation!=joystickMod||type!=pedalType||(sampler&&position!=pedalPosition);
  if(sustain!=pedalDown)DynamicTuning::pedal(sustain,millis());
  pedalType=type;pedalDown=sustain;pedalExpression=expression;joystickMod=modulation;pedalPosition=position;
}
void controllerState(int32_t* depths){memcpy(depths,controllerRoutes,sizeof(controllerRoutes));}
bool setControllerRoute(unsigned id,unsigned source,int32_t depth){if(!MusicalSpi::validControllerRoute(id,source,depth)||!roomForEdit()||!change(controllerRoutes[id*2+source],depth))return false;if(running){MusicalSpi::Event e;e.kind=MusicalSpi::ControllerRoute;e.id=id;e.velocity=source;e.value=depth;emit(e);}return true;}
bool applyControllerRoutes(const int32_t* depths){
 for(unsigned id=0;id<MusicalSpi::kPhysicalParameters*2;++id)if(!MusicalSpi::validControllerRoute(id/2,id%2,depths[id]))return false;
 auto next=strings();next.controllers=depths;if(!stringsFit(next)||!roomForEdit(2+MusicalSpi::kPhysicalParameters*2))return false;
 ConfigurationBatch ordered;if(running){MusicalSpi::Event e;e.kind=MusicalSpi::PresetBegin;emit(e);}memmove(controllerRoutes,depths,sizeof(controllerRoutes));for(unsigned id=0;id<MusicalSpi::kPhysicalParameters*2;++id)if(running){MusicalSpi::Event e;e.kind=MusicalSpi::ControllerRoute;e.id=id/2;e.velocity=id%2;e.value=depths[id];emit(e);}if(running){MusicalSpi::Event e;e.kind=MusicalSpi::PresetCommit;emit(e);}return true;
}
unsigned modulationRouteCount(unsigned source){unsigned count=0;if(source<2)for(unsigned id=0;id<MusicalSpi::kPhysicalParameters;++id)count+=modRoutes[id*2+source]!=0;return count;}
const PhysicalMatrix::Patch& matrixState(){return physicalMatrix;}
bool applyMatrix(const PhysicalMatrix::Patch& patch){
  auto next=strings();next.matrix=&patch;
  if(!patch.valid()||!stringsFit(next)||!roomForEdit(MusicalSpi::kMatrixEvents))return false;
  physicalMatrix=patch;
  return applyModulation(modSettings,modRoutes);
}
bool editMatrix(const PhysicalMatrix::Patch& patch){
  if(!patch.valid())return false;
  unsigned groups=0;
  for(unsigned i=0;i<PhysicalMatrix::kWords;i+=4)groups+=memcmp(patch.words+i,physicalMatrix.words+i,4*sizeof(uint16_t))!=0;
  if(!groups)return true;
  // A change this wide is a new matrix: send it whole.
  if(groups>16)return applyMatrix(patch);
  auto next=strings();next.matrix=&patch;
  if(!stringsFit(next)||!roomForEdit(2+groups))return false;
  // Audio stages the settings and matrix it has at PresetBegin, so the changed words alone travel.
  if(running&&!modPending){
    ConfigurationBatch ordered;
    MusicalSpi::Event e;e.kind=MusicalSpi::PresetBegin;emit(e);
    for(unsigned i=0;i<PhysicalMatrix::kWords;i+=4){
      if(!memcmp(patch.words+i,physicalMatrix.words+i,4*sizeof(uint16_t)))continue;
      e={};e.kind=MusicalSpi::MatrixWords;e.id=uint16_t(MusicalSpi::kMatrixStart+i);
      e.value=int32_t(uint32_t(patch.words[i])|uint32_t(patch.words[i+1])<<16);e.generation=uint32_t(patch.words[i+2])|uint32_t(patch.words[i+3])<<16;emit(e);
    }
    e={};e.kind=MusicalSpi::PresetCommit;emit(e);
  }
  physicalMatrix=patch;return true;
}
uint32_t stringsWord(unsigned id){
  namespace Words=PhysicalWords;
  if(id<Words::kSettings)return parameters[id];
  if(id<Words::kRoutes)return modSettings[id-Words::kSettings];
  if(id<Words::kTilt)return uint32_t(routes[(id-Words::kRoutes)/3][(id-Words::kRoutes)%3]+int32_t(Words::kBias));
  if(id<Words::kModulation)return uint32_t(tiltRoutes[id-Words::kTilt]+int32_t(Words::kBias));
  if(id<Words::kControllers)return uint32_t(modRoutes[id-Words::kModulation]+int32_t(Words::kBias));
  return id<Words::kCount?uint32_t(controllerRoutes[id-Words::kControllers]+int32_t(Words::kBias)):0;
}
bool setStringsWord(unsigned id,uint32_t value){
  namespace Words=PhysicalWords;
  if(!Words::valid(id,value))return false;
  if(stringsWord(id)==value)return true;
  const int32_t depth=int32_t(value)-int32_t(Words::kBias);
  if(id<Words::kSettings)return setParameter(uint8_t(id),uint16_t(value));
  if(id<Words::kRoutes)return setModSetting(id-Words::kSettings,uint16_t(value));
  if(id<Words::kTilt)return setRoute(uint8_t((id-Words::kRoutes)/3),uint8_t((id-Words::kRoutes)%3),depth);
  if(id<Words::kModulation)return setTiltRoute(uint8_t((id-Words::kTilt)/2),uint8_t((id-Words::kTilt)%2),depth);
  if(id<Words::kControllers)return setModRoute((id-Words::kModulation)/2,(id-Words::kModulation)%2,depth);
  return setControllerRoute((id-Words::kControllers)/2,(id-Words::kControllers)%2,depth);
}
unsigned stringsLoad(){return DspBudget::cost(strings())*100/DspBudget::kLimitUs;}
unsigned stringsSample(){return !sampleInfo.length||sampleInfo.uploading?0u:sampleInfo.enabled?2u:1u;}
bool setStringsSample(bool on){return sampleConfigure(on,sampleInfo.gain,sampleInfo.direct);}
void modulationState(uint16_t* settings,int32_t* depths){memcpy(settings,modSettings,sizeof(modSettings));memcpy(depths,modRoutes,sizeof(modRoutes));}
bool setModSetting(unsigned id,uint16_t value){
  if(!MusicalSpi::validModSetting(id,value)||!roomForEdit())return false;
  if(!change(modSettings[id],value))return false;
  if(running){MusicalSpi::Event e;e.kind=MusicalSpi::ModSetting;e.id=id;e.value=value;emit(e);}return true;
}
bool setModRoute(unsigned id,unsigned source,int32_t value){
  if(!MusicalSpi::validModRoute(id,source,value)||!roomForEdit())return false;
  if(!change(modRoutes[id*2+source],value))return false;
  if(running){MusicalSpi::Event e;e.kind=MusicalSpi::ModRoute;e.id=id;e.velocity=source;e.value=value;emit(e);}return true;
}
bool applyModulation(const uint16_t* settings,const int32_t* depths){
  for(unsigned i=0;i<MusicalSpi::kModSettings;++i)if(!MusicalSpi::validModSetting(i,settings[i]))return false;
  for(unsigned i=0;i<MusicalSpi::kModRoutes;++i)if(!MusicalSpi::validModRoute(i/2,i%2,depths[i]))return false;
  {auto next=strings();next.settings=settings;next.modulation=depths;if(!stringsFit(next))return false;}
  if(!roomForEdit(MusicalSpi::kMatrixEvents))return false;
  ConfigurationBatch ordered;
  if(running){MusicalSpi::Event e;e.kind=MusicalSpi::PresetBegin;emit(e);}
  // The complete replacement is already validated. Applying individual route
  // limits here could reject a new destination before an old one is removed.
  memmove(modSettings,settings,sizeof(modSettings));memmove(modRoutes,depths,sizeof(modRoutes));
  if(running){
    // Arduino defines word(...) as a conversion macro. Keep the accessor distinct.
    auto matrixWordAt=[](unsigned i)->uint32_t{return i<MusicalSpi::kModSettings?modSettings[i]:
      i<MusicalSpi::kMatrixStart?0:physicalMatrix.words[i-MusicalSpi::kMatrixStart];};
    for(unsigned i=0;i<MusicalSpi::kMatrixStart+PhysicalMatrix::kWords;i+=4){
      MusicalSpi::Event e;e.kind=MusicalSpi::MatrixWords;e.id=i;
      e.value=int32_t(matrixWordAt(i)|(matrixWordAt(i+1)<<16));e.generation=matrixWordAt(i+2)|(matrixWordAt(i+3)<<16);emit(e);
    }
    for(unsigned id=0;id<MusicalSpi::kPhysicalParameters;++id)if(MusicalSpi::modRouteSent(id)){
      MusicalSpi::Event e;e.kind=MusicalSpi::ModRoutePair;e.id=id;
      e.value=modRoutes[2*id];e.generation=modRoutes[2*id+1]+65536;emit(e);
    }
  }
  if(running){MusicalSpi::Event e;e.kind=MusicalSpi::PresetCommit;emit(e);}return true;
}
bool setSamplerParameter(unsigned id,uint16_t value){
  if(id==Sampler::kResonanceSoloParameter){
    if(!running||instrument!=MusicalSpi::Instrument::Sampler||value>1)return false;
    MusicalSpi::Event e;e.kind=MusicalSpi::Parameter;e.id=id;e.value=value;return emit(e);
  }
  if(!running||instrument!=MusicalSpi::Instrument::Sampler||!Sampler::validSamplerParameter(id,value))return false;
  MusicalSpi::Event e;e.kind=MusicalSpi::Parameter;e.id=id;e.value=value;
  if(!emit(e))return false;
  samplerEdits.mask|=uint32_t(1)<<id;samplerEdits.values[id]=value;return true;
}
bool liveSamplerSettings(uint8_t* header){
#if defined(ARDUINO_ARCH_RP2040)
  if(!AudioUpdate::playingSamplerSettings(header))return false;
  for(unsigned id=0;id<=Sampler::kLastSamplerParameter;++id){
    if((samplerEdits.mask&(uint32_t(1)<<id))&&!Sampler::editHeaderSetting(header,id,samplerEdits.values[id]))return false;
  }
  return true;
#else
  (void)header;return false;
#endif
}
void clearSamplerEdits(){samplerEdits={};}
static bool requestStart(MusicalSpi::Instrument sound, unsigned samplerSource) {
  if (sampleInfo.uploading || attackUpload.active || advancedBusy() || pending() || !MusicalSpi::knownInstrument(unsigned(sound))) return false;
  pendingAction = 1; pendingInstrument = sound; pendingSamplerSource=samplerSource; pendingSamplerPreview=false;pendingPresetStart=PresetStart::Normal; return true;
}
bool requestStart(MusicalSpi::Instrument sound) {return requestStart(sound,MusicalSpi::kSelectedSampler);}
bool requestSamplerStart(unsigned source,bool preview) {
  if(!SamplerLibrary::validSource(source)||!requestStart(MusicalSpi::Instrument::Sampler,source))return false;
  pendingSamplerPreview=preview;return true;
}
bool startingSamplerPreview(){return samplerPreviewStart;}
void requestStop() {
#if defined(ARDUINO_ARCH_RP2040)
 SamplerLibrary::cancel();
#endif
 cancelRecovery();
 pendingAction = 2; }
// A start or stop is queued, or a start is in progress and owns the audio link.
bool pending() {
#if defined(ARDUINO_ARCH_RP2040)
  if(starting.active||recovery.stage==SynthRecovery::Stage::Asking)return true;
#endif
  return pendingAction != 0;
}
MusicalSpi::Instrument selectedInstrument() {
#if defined(ARDUINO_ARCH_RP2040)
  if(starting.active)return starting.sound;
#endif
  return pendingAction == 1 ? pendingInstrument : instrument;
}
float bendSemitones() { return globalBend; }
bool benchmarkActive(){return bench;}
bool benchmarkCompleted(){return benchComplete;}
static bool __not_in_flash_func(configurationReady)() {
  return (!wavetableSelected()||(tuningSync==~0u&&!tuningQueued))&&!monoPending&&!controllerPending&&!advancedBusy()&&!modelPending&&!fxPending&&!modPending&&
         !tiltPending&&sampleSync==~0u&&!sampleConfigPending&&!sampleLoopPending;
}
static bool __not_in_flash_func(transportPlayable)(){return running&&handoff==Handoff::None&&audioReady&&configurationReady();}
static bool __not_in_flash_func(samplerAcceptsNotes)(){
 return instrument==MusicalSpi::Instrument::Sampler&&transportPlayable()&&
        (samplerLoading.phase==1||samplerLoading.phase==2);
}
#if defined(ARDUINO_ARCH_RP2040)
static void capturePresetTiming(uint32_t generation,uint32_t age);
static void servicePresetTiming();
#endif
bool playable(){return instrument==MusicalSpi::Instrument::Sampler?
    samplerAcceptsNotes()&&samplerLoading.ready:transportPlayable();}
// The signature hashes every word of the patch through its accessor: about
// 0.7 ms for a Wavetable sound, and the menu asks for it on every Performance
// format (is this still the preset it was loaded as?). A word-wise hash of the
// state's raw bytes, about 20 us, says whether anything changed since the last
// call; only then is the signature computed again. A spurious difference
// (padding) only costs that recomputation, so the signature itself is exact.
static uint32_t rawHash(uint32_t h,const void* data,size_t n){
 const auto* b=static_cast<const uint8_t*>(data);size_t i=0;
 for(;i+4<=n;i+=4){uint32_t w;memcpy(&w,b+i,4);h=(h^w)*16777619u;}
 for(;i<n;++i)h=(h^b[i])*16777619u;
 return h;
}
struct Signature{uint32_t key=0,value=0;bool known=false;};
static uint32_t signatureOf(bool playing){
 static Signature kept[2];auto& cached=kept[playing];
 uint32_t key=2166136261u^uint32_t(wavetableSelected());
 key=rawHash(key,&wavetable,sizeof(wavetable));if(playing)key=rawHash(key,&monoConfig,sizeof(monoConfig));
 key=rawHash(key,parameters,sizeof(parameters));key=rawHash(key,routes,sizeof(routes));key=rawHash(key,tiltRoutes,sizeof(tiltRoutes));
 key=rawHash(key,&physicalMatrix,sizeof(physicalMatrix));key=rawHash(key,modSettings,sizeof(modSettings));key=rawHash(key,modRoutes,sizeof(modRoutes));key=rawHash(key,controllerRoutes,sizeof(controllerRoutes));
 key=rawHash(key,&sampleInfo,sizeof(sampleInfo));key=rawHash(key,&fx,sizeof(fx));
 if(cached.known&&key==cached.key)return cached.value;
 uint32_t hash=2166136261u;const auto add=[&](uint32_t value){for(unsigned i=0;i<4;++i){hash^=uint8_t(value>>(8*i));hash*=16777619u;}};
 if(wavetableSelected())for(unsigned i=0;i<WavetableSynth::kWords;++i)add(WavetableSynth::word(wavetable,i));
 if(playing){add(monoConfig.flags);add(monoConfig.glideMs);if(monoConfig.poly)add(monoConfig.poly);}
 {for(auto value:parameters)add(value);for(const auto& row:routes)for(auto v:row)add(uint32_t(v));for(auto v:tiltRoutes)add(uint32_t(v));for(auto v:physicalMatrix.words)add(v);for(auto v:modSettings)add(v);for(auto v:modRoutes)add(uint32_t(v));for(auto v:controllerRoutes)add(uint32_t(v));add(sampleInfo.crc);add(sampleInfo.length);add(sampleInfo.enabled);add(sampleInfo.gain);add(sampleInfo.direct);add(sampleInfo.loop.mode);add(sampleInfo.loop.start);add(sampleInfo.loop.end);add(sampleInfo.loop.crossfade);}
 for(auto id:fx.order)add(id);for(const auto& row:fx.values)for(auto v:row)add(v);for(auto v:fx.steps)add(v);for(const auto& row:fx.routes)for(auto v:row)add(uint32_t(v));
 // Not Dynamic JI's settings or the arpeggiator's: changing those does not edit the sound.
 cached={key,hash,true};return hash;
}
// The sound as its editors hold it. Its voices and glide are played, like the
// arpeggiator, and changing them does not edit it.
uint32_t patchSignature(){return signatureOf(false);}
uint32_t soundSignature(){return signatureOf(true);}

void servicePending() {
#if defined(ARDUINO_ARCH_RP2040)
 SamplerLibrary::service();
#endif
 shapePoll();assetPoll();
  servicePresetJob();
#if defined(ARDUINO_ARCH_RP2040)
  servicePresetTiming();
  if (samplerPreference>=0 && (!running||instrument!=MusicalSpi::Instrument::Sampler||samplerLoading.phase==3||playable())) {
    if (playable()&&instrument==MusicalSpi::Instrument::Sampler&&samplerLoading.phase!=3)
      SamplerLibrary::rememberSelection(unsigned(samplerPreference));
    samplerPreference=-1;
  }
  if (startupSampler && !pending()) {
    if(!running||samplerLoading.phase==3){
      startupSampler=false;
      requestStart(MusicalSpi::Instrument::Physical);
    }else if(playable())startupSampler=false;
  }
#endif
  if(presetEditDeadline&&int32_t(millis()-presetEditDeadline)>=0&&presetJobState().phase!=kPresetWorking){
   presetEditDeadline=0;presetInputBlocked=false;sampleInfo.uploading=false;sampleInfo.enabled=false;wavetableTransfer.uploading=false;requestStop();
  }
#if defined(ARDUINO_ARCH_RP2040)
  if (switchReadinessPending && !switchActivationSent && configurationReady() && !queue.count) {
    MusicalSpi::Event event;event.kind=MusicalSpi::Activate;
    switchActivationSent=emit(event);
  }
  if (switchReadinessPending && playable()) {
    switchReadinessPending=false;
    Serial.print("synth_switch,result=warm,handoff_us=");Serial.print(switchHandoffUs);
    Serial.print(",prepare_us=");Serial.print(switchPrepareUs);
    Serial.print(",session_us=");Serial.print(switchSessionUs);
    Serial.print(",staged_to_first_block_us=");Serial.print(switchFirstBlockUs);
    Serial.print(",playable_us=");Serial.println(time_us_32()-switchStartedUs);
  }
  if (switchFullCapacityPending && !switchReadinessPending && samplerLoading.phase==2) {
    switchFullCapacityPending=false;
    Serial.print("synth_switch,sampler_full_us=");Serial.println(time_us_32()-switchStartedUs);
  }
  if (switchFullCapacityPending && samplerLoading.phase==3) {
    switchReadinessPending=switchFullCapacityPending=false;
    Serial.println("error,synth_switch_sampler_load_failed");
  }
  if(starting.active){
    // One step of the start per visit; queued requests wait for it.
    if(serviceStart())finishStart();
    return;
  }
  if(recovery.stage!=SynthRecovery::Stage::Idle)serviceRecovery();
  if(recovery.stage==SynthRecovery::Stage::Asking)return; // The question owns the link.
  if (!pendingAction || (pendingAction==1&&int32_t(millis()-presetLeaseUntil)<0)) return;
  if (!running && pendingAction==1 && Joystick::busy()) return;
  const uint8_t action=pendingAction;
  bool queuedHandoff=false;
  const bool recallSampler=samplerResident()&&instrument==MusicalSpi::Instrument::Sampler&&pendingInstrument==instrument;
  if(action==1&&pendingSamplerPreview&&running&&(audioReady||handoff!=Handoff::None)&&
     (recallSampler||MusicalSpi::warmPair(instrument,pendingInstrument))){
    // Same-engine auditions keep the sampler arena. The stopped AssetSource
    // command can cancel the old progressive load and replace it in place.
    if(handoff==Handoff::None){beginHandoff(pendingInstrument,pendingSamplerSource,recallSampler);return;}
    if(handoff!=Handoff::Complete&&handoff!=Handoff::Rejected&&time_us_32()-switchStartedUs<250000)return;
    queuedHandoff=true;
  }
  const auto presetStart=queuedHandoff&&recallSampler&&handoff==Handoff::Complete?PresetStart::Retained:pendingPresetStart;
  pendingPresetStart=PresetStart::Normal;
  pendingAction=0;
  presetDeferStop=presetInputBlocked;
  samplerPreviewStart=action==1&&pendingSamplerPreview;
  if (action==1) {
    beginStart(pendingInstrument,pendingSamplerSource,presetStart,queuedHandoff,true);
    if(serviceStart())finishStart();
    return;
  }
  stop();
  samplerPreviewStart=false;
  presetDeferStop=false;
#endif
}
void fadeOutput(unsigned ms){
  ms=std::min(ms,unsigned(MusicalSpi::kOutputFadeMaxMs));
  if(ms!=outputFadeMs){outputFadeMs=uint16_t(ms);outputFadePending=true;}
}
// Dynamic JI's Purity and Glide routes read the inputs the synth's routes
// read: tilt after the sound's polarity, neutral when off or stale. It runs
// with the synth stopped too: MIDI output follows its notes.
void jiService(){
  if(DynamicTuning::enabled()){
    const auto* shared=fx.values[SynthFx::kShared];
    DynamicTuning::inputs({joystickMod,int16_t(SynthFx::tiltPolarity(tiltX,shared[SynthFx::kTiltX])),int16_t(SynthFx::tiltPolarity(tiltY,shared[SynthFx::kTiltY])),pedalExpression});
  }
  DynamicTuning::service(millis());
}
void __not_in_flash_func(service)() {
  jiService();
  if(sampleInfo.uploading&&uint32_t(millis()-sampleActivity)>16000)sampleCancel();
  if(attackUpload.active&&uint32_t(millis()-attackUpload.activity)>16000)attackCancel();
  if (handoff==Handoff::None) {
  if(running&&outputFadePending&&queue.count<64){MusicalSpi::Event e;e.kind=MusicalSpi::OutputFade;e.value=outputFadeMs;if(emit(e))outputFadePending=false;}
  if(running&&monoPending&&queue.count<64)sendMonoConfiguration();
  if(running&&samplerGlidePending&&samplerSelected()&&queue.count<64)sendSamplerGlide();
  if(running&&sendsTuning()&&tuningSync!=~0u&&queue.count<(wavetableSelected()?64u:8u)){
    // A piano can keep accepting absolute-pitch events during the transfer.
    // Keep queued tuning words short so a long scale cannot hold up releases.
    const unsigned slice=wavetableSelected()?24:4;
    ConfigurationBatch ordered;
    if(!tuningSync){MusicalSpi::Event e;e.kind=MusicalSpi::TuningBegin;e.generation=selectedTuningRevision;e.id=selectedTuning.count;e.value=int32_t(SynthTuning::bits(selectedTuning.root));e.timestamp_us=SynthTuning::bits(selectedTuning.period);emit(e);tuningSync=1;}
    for(unsigned n=0;n<slice&&tuningSync<=selectedTuning.count;++n){MusicalSpi::Event e;e.kind=MusicalSpi::TuningData;e.generation=selectedTuningRevision;e.id=tuningSync-1;e.value=int32_t(SynthTuning::bits(selectedTuning.pitch[e.id]));emit(e);++tuningSync;}
    if(tuningSync>selectedTuning.count){MusicalSpi::Event e;e.kind=MusicalSpi::TuningCommit;e.generation=selectedTuningRevision;e.value=int32_t(selectedTuning.checksum());emit(e);tuningSync=~0u;tuningQueued=true;}
  }
  if(tuningQueued&&queue.count==0)tuningQueued=false;
  // A patch may span many DMA frames. Keep transition reserve and commit once.
  if(running&&advancedSync!=~0u&&queue.count<64){
    ConfigurationBatch ordered;
    const unsigned words=WavetableSynth::wordCount(wavetable);
    if(!advancedSync){MusicalSpi::Event e;e.kind=MusicalSpi::EngineBegin;e.id=WavetableSynth::kEngine;e.value=words;emit(e);advancedSync=1;}
    for(unsigned n=0;n<24&&advancedSync<=words;++n){MusicalSpi::Event e;e.kind=MusicalSpi::EngineWord;e.id=advancedSync-1;e.value=engineWord(e.id);emit(e);++advancedSync;}
    if(advancedSync>words){MusicalSpi::Event e;e.kind=MusicalSpi::EngineCommit;emit(e);advancedSync=~0u;advancedQueued=true;}
  }
  if(advancedQueued&&queue.count==0)advancedQueued=false;
  // Detector startup/configuration can panic while control batches are queued.
  // Restore complete cached controls after silence; never replay old notes.
  if(tiltPending && running && queue.count<=MusicalSpi::kControlBudget-MusicalSpi::kTiltPresetEvents && applyTiltRoutes(tiltRoutes)){tiltPending=false;motionPending=rockPending=true;}
  if(controllerPending&&running&&queue.count+2+MusicalSpi::kPhysicalParameters*2<=MusicalSpi::kControlBudget&&applyControllerRoutes(controllerRoutes))controllerPending=false;
  if(performancePending&&running&&queue.count<MusicalSpi::kControlBudget){MusicalSpi::Event e;e.kind=MusicalSpi::PerformanceInput;e.id=pedalDown;e.velocity=pedalType;e.pressure=pedalExpression;e.value=joystickMod;if(instrument==MusicalSpi::Instrument::Sampler&&pedalType==1)e.timestamp_us=uint32_t(pedalPosition)+1;if(emit(e))performancePending=false;}
  if(modPending&&running&&queue.count+MusicalSpi::kMatrixEvents<=MusicalSpi::kControlBudget&&applyModulation(modSettings,modRoutes))modPending=false;
  if(motionPending&&running&&queue.count<MusicalSpi::kControlBudget){MusicalSpi::Event e;e.kind=MusicalSpi::Tilt;const auto* shared=fx.values[SynthFx::kShared];e.value=SynthFx::tiltPolarity(tiltX,shared[SynthFx::kTiltX]);e.pressure=SynthFx::tiltPolarity(tiltY,shared[SynthFx::kTiltY])+32767;if(emit(e))motionPending=false;}
  // Mod Spring's motion: Rock or Shake, whichever the sound's spring follows.
  // Both are zero at rest, so there is no idle traffic; a Pressure spring
  // needs neither. rockPending resends the value after the engine restarts.
  {
    const unsigned input=springInput();
    const int16_t motionNow=running&&instrument!=MusicalSpi::Instrument::Sampler?(input==ModSpring::Rock?rockValue:input==ModSpring::Shake?shakeValue:0):0;
    if(!running){rockPending=false;springMotionSent=0;}
    else if((rockPending||motionNow!=springMotionSent)&&queue.count<MusicalSpi::kControlBudget){MusicalSpi::Event e;e.kind=MusicalSpi::Rock;e.value=motionNow;if(emit(e)){rockPending=false;springMotionSent=motionNow;}}
  }
  if(modelPending && running && queue.count+MusicalSpi::kPhysicalPresetEvents<=MusicalSpi::kControlBudget && applyModel(parameters,&routes[0][0]))modelPending=false;
  if(fxPending && running && (!wavetableSelected()||advancedSync==~0u) &&
     queue.count<=MusicalSpi::kControlBudget-MusicalSpi::kFxPresetEvents && applyFx(fx))fxPending=false;
  sampleSync=~0u; // PCM is loaded from audio-owned storage during muted preparation.
  if(running&&sampleLoopPending&&sampleSync==~0u&&queue.count<MusicalSpi::kControlBudget){
    MusicalSpi::Event e;e.kind=MusicalSpi::SampleLoop;e.id=sampleInfo.loop.start;e.value=int32_t(uint32_t(sampleInfo.loop.end)|(uint32_t(sampleInfo.loop.crossfade)<<16));e.velocity=sampleInfo.loop.mode;if(emit(e))sampleLoopPending=false;
  }
  if(running&&sampleConfigPending&&!sampleLoopPending&&queue.count<MusicalSpi::kControlBudget){MusicalSpi::Event e;e.kind=MusicalSpi::SampleConfig;e.id=sampleInfo.enabled;e.value=sampleInfo.gain;e.pressure=sampleInfo.direct;if(emit(e))sampleConfigPending=false;}
  }
#if defined(ARDUINO_ARCH_RP2040)
  if (!running) return;
  const uint32_t now = millis();
  if(previewUntil&&int32_t(now-previewUntil)>=0){MusicalSpi::Event e;e.kind=MusicalSpi::Off;e.id=MusicalSpi::kPreviewNoteId;e.generation=previewGeneration;e.velocity=64;emit(e);previewUntil=0;}
  // The larger sample is explicit preparation work, not part of the phrase.
  if(bench&&!benchStep&&(sampleSync!=~0u||modelPending||fxPending||tiltPending||modPending||(instrument==MusicalSpi::Instrument::Sampler&&(!audioReady||(!benchSamplerLoading&&samplerLoading.phase!=2)))))benchStart=lastExpression=now;
  if (bench && benchExpression && now - benchStart >= 2000) {
    const uint32_t elapsed = now - benchStart - 2000;
    if (!benchStep) {
      for (unsigned i = 0; i < benchVoices; ++i) {
        MusicalSpi::Event e; e.kind = MusicalSpi::On; e.id = 500 + i; e.generation = benchGeneration[i];
        e.velocity = benchVelocity; e.value = benchmarkPitch[i];if(instrument==MusicalSpi::Instrument::Sampler)e.reserved=i+1;
        if(benchKeyDamper){e.reserved|=MusicalSpi::kPianoKeyTracking;e.pressure=65535;e.timestamp_us=time_us_32();}
        emit(e);
      }
      benchStep = 1;
    }
    if (elapsed >= (instrument==MusicalSpi::Instrument::Sampler?30000u:10000u)) {
      benchComplete=true;bench = false; panic(); bend(0);
#ifdef HEXBOARD_TWO_BOARD_BENCH
      // Repeat the musical phrase without stop/start's maintenance lease wait
      // or audio reinitialization inside a normal-play scheduling measurement.
      bench = true; benchStart = lastExpression = now; benchStep = 0;
      for (auto& generation : benchGeneration) ++generation;
#endif
    }
    else if (now - lastExpression >= expressionIntervalMs) {
      lastExpression = now;
      const unsigned cycle = elapsed / (benchSustainSteals?500:1000) + 1;
      // With Poly glide on, whole chords alternate, low notes an octave up and high ones
      // an octave down, so every voice slides.
      const bool slides=instrument==MusicalSpi::Instrument::Sampler?(samplerEdits.mask>>Sampler::kGlideParameter&1)&&samplerEdits.values[Sampler::kGlideParameter]:supportsMono(instrument)&&monoConfig.polyGlide();
      const auto octave=[&](unsigned i){return !slides||(cycle&1)?0:2*i<benchVoices?MusicalSpi::kPitchScale:-MusicalSpi::kPitchScale;};
      if (cycle > benchStep) {
        const unsigned retriggers=slides?benchVoices:std::min(benchVoices,instrument==MusicalSpi::Instrument::Sampler?4u:2u);
        for (unsigned j=0;j<retriggers;++j) {
          const unsigned i=(benchDistinctStereo||benchSustainSteals)?(cycle*retriggers+j)%benchVoices:benchVoices-retriggers+j;
          MusicalSpi::Event e; e.kind = MusicalSpi::Off; e.id = 500 + i; e.generation = benchGeneration[i];
          if(benchKeyDamper){e.reserved=MusicalSpi::kPianoKeyTracking|(i+1);e.timestamp_us=time_us_32();}
          e.velocity = 90; if(!monoActive()||monoConfig.mode()!=MonoSynth::Legato)emit(e);
          e.kind = monoActive()&&monoConfig.mode()==MonoSynth::Legato?MusicalSpi::Legato:MusicalSpi::On; e.generation = e.kind==MusicalSpi::Legato?benchGeneration[i]:++benchGeneration[i]; e.velocity = benchVelocity;
          if(benchDistinctStereo)std::swap(benchmarkPitch[i],benchmarkSpare[j]);
          if(benchSustainSteals)benchmarkPitch[i]=benchmarkPianoPitch(MusicalSpi::logHzForMidi(21+(benchVoices+(cycle-2)*retriggers+j)*53%88));
          e.value = benchmarkPitch[i]+octave(i)+(monoActive()&&!(cycle&1)?MusicalSpi::kPitchScale/2:0);if(instrument==MusicalSpi::Instrument::Sampler)e.reserved=i+1;
          if(benchKeyDamper){e.reserved|=MusicalSpi::kPianoKeyTracking;e.pressure=65535;e.timestamp_us=time_us_32();}
          emit(e);
        }
        benchStep = cycle;
      }
      // Exercise both full bend endpoints and independent small retunes.
      const float phase = float(elapsed % 2000) / 2000;
      bend(phase < 0.5f ? -2 + phase * 8 : 6 - phase * 8);
      motion(int16_t(30000*fastBenchmarkSin(elapsed*.001f)),int16_t(30000*fastBenchmarkSin(elapsed*.0013f)));
      // A 1 Hz rock keeps Mod Spring motion traffic continuous.
      {const int16_t swing=int16_t(24000*fastBenchmarkSin(elapsed*.00628f));rock(swing,swing);}
      {MusicalSpi::Event e;e.kind=MusicalSpi::PerformanceInput;e.id=benchSustainSteals||(!benchDistinctStereo&&elapsed%4000<2000);e.value=int16_t(30000*fastBenchmarkSin(elapsed*.0017f));e.pressure=uint16_t(32767+30000*fastBenchmarkSin(elapsed*.0011f));
        if(benchAnalogPedal&&!benchSustainSteals){const unsigned phase=elapsed%4000;const unsigned depth=phase<1200?65535:phase<2400?(2400-phase)*65535/1200:phase<2900?32768:0;e.velocity=1;e.id=depth>=32768;e.timestamp_us=depth+1;}
        emit(e);}
      for (unsigned i = 0; i < benchVoices; ++i) {
        MusicalSpi::Event e; e.kind = MusicalSpi::Retune; e.id = 500 + i; e.generation = benchGeneration[i];
        const float correction = i ? 0.18f * fastBenchmarkSin(elapsed * 0.004f + i) : 0.18f;
        e.value = benchmarkPitch[i]+octave(i)+(monoActive()&&!(cycle&1)?MusicalSpi::kPitchScale/2:0)+int32_t(std::round(correction*(float(MusicalSpi::kPitchScale)/12)));
        emit(e); e.kind = MusicalSpi::Pressure;
        e.pressure = uint16_t((0.5f + 0.5f * fastBenchmarkSin(elapsed * 0.002f + i)) * 65535); emit(e);
      }
      if(benchKeyDamper&&elapsed%1000>=650){
        const unsigned phase=elapsed%1000;
        constexpr unsigned open=Sampler::kDamperContactMm100,seated=Sampler::kDamperSeatedMm100,mid=(open+seated)/2;
        const unsigned depth=phase<800?open-(phase-650)*(open-mid)/150:phase<900?mid+(phase-800)*(open-mid)/100:open-(phase-900)*(open-seated)/100;
        for(unsigned i=benchVoices-std::min(4u,benchVoices);i<benchVoices;++i){
          MusicalSpi::Event e;e.kind=MusicalSpi::KeyDamper;e.id=i+1;e.pressure=Sampler::keyDamperLift(depth);e.timestamp_us=time_us_32();
          emit(e);
        }
      }
    }
  } else if (bench && !benchExpression && now - benchStart >= 2000 + benchStep * 500) {
    if (benchStep == 12) { bench = false; panic(); }
    else {
      for (unsigned i = 0; i < 8; ++i) {
        MusicalSpi::Event event;
        event.kind = benchStep % 2 ? MusicalSpi::Off : MusicalSpi::On;
        event.id = 500 + i; event.generation = benchStep / 2 + 1;
        event.velocity = 110; event.value = MusicalSpi::logHzForMidi(48 + i * 3);
        if (!emit(event)) break;
      }
      ++benchStep;
    }
  }
  // Core 0 itself was away, in a flash write: audio has not kept it waiting.
  if(now-servicedAt>50)waitingSince=now;
  servicedAt=now;
  const auto checkProgressTimeout = [now] {
    if (now - waitingSince > 100) { ++faults; stop(); recovery.fault(now); }
  };
  if(transferActive) {
    if(dma_channel_is_busy(musicRx) || spi_is_busy(spi0)){checkProgressTimeout();return;}
    __dmb();
    const uint32_t cpuStart=time_us_32();
    maxDmaUs=std::max(maxDmaUs,time_us_32()-dmaStartUs);
    digitalWrite(kPinAudioCs,HIGH);transferActive=false;
    awaitingLow=true;lastSend=now;++sent;
    if(hold!=Hold::Sent)leaseHeldUntil=0;
    if(!MusicalSpi::valid(reply)||reply.session!=session||reply.fault||reply.sequence!=sequence-1){Serial.print("synth,reply_fault,valid=");Serial.print(MusicalSpi::valid(reply));Serial.print(",magic=");Serial.print(reply.magic,HEX);Serial.print(",sequence=");Serial.print(reply.sequence);Serial.print(",expected=");Serial.print(sequence-1);Serial.print(",session_match=");Serial.print(reply.session==session);Serial.print(",fault=");Serial.println(reply.fault);++faults;stop();recovery.fault(now);return;}
    waitingSince=now;
    if (handoff==Handoff::Wait && reply.count && reply.events[reply.count-1].kind==MusicalSpi::Quiesced)
      handoff=reply.events[reply.count-1].velocity?Handoff::Rejected:Handoff::Received;
    for (unsigned i=0;i<reply.count;++i) {
      const auto& event=reply.events[i];
      switch (event.kind) {
        case MusicalSpi::JoystickInput:
          outputMeter.peak=std::max(outputMeter.peak,uint16_t(event.timestamp_us));
          outputMeter.gain=std::min(outputMeter.gain,uint16_t(event.timestamp_us>>16));
          if (event.generation && Joystick::accept(event.id,event.pressure,event.velocity==1,event.generation)) {
            const auto word=uint32_t(event.value);
            PerformanceControls::acceptPedal(word&4095,(word>>16)&4095);
          }
          break;
        case MusicalSpi::BatteryInput:
          BatteryStatus::cache.accept(uint32_t(event.value),millis(),int16_t(event.pressure));
          ListeningLevels::link.accept(event.id);
          break;
        case MusicalSpi::PlaybackReady:
          audioReady=event.velocity==1;switchFirstBlockUs=event.timestamp_us;
          if(event.generation)capturePresetTiming(event.generation,uint32_t(event.value));
          break;
        case MusicalSpi::CatalogData: catalogReply.accept(event);break;
        case MusicalSpi::SamplerProgress:
          samplerLoading={uint32_t(event.value),event.generation,event.id,event.pressure,uint8_t(event.timestamp_us),event.velocity,event.reserved==1};break;
      }
    }
    if(reply.controlPeriodUs)controlPeriodMs=reply.controlPeriodUs/1000;
    frameCpuUs+=time_us_32()-cpuStart;maxCpuUs=std::max(maxCpuUs,frameCpuUs);cpuTotalUs+=frameCpuUs;++measuredFrames;return;
  }
  if (awaitingLow) {
    if (digitalRead(kPinAudioIrq)) {checkProgressTimeout();return;}
    waitingSince=now;
    digitalWrite(kPinMainIrq, LOW); awaitingLow = false;
    if(hold==Hold::Sent)hold=Hold::Taken;
    if (handoff==Handoff::Received) handoff=Handoff::Complete;
    return;
  }
  if (handoff==Handoff::Complete || handoff==Handoff::Rejected) return;
  if (!digitalRead(kPinAudioIrq)) {checkProgressTimeout();return;}
  waitingSince = now;
  if (handoff==Handoff::Wait && now-lastSend<1) return;
  if (handoff==Handoff::None && !queue.count && hold!=Hold::Wanted &&
      now-lastSend < (catalogReading&&!catalogReply.complete()?1u:AudioUpdateProtocol::kPerformanceInputPeriodMs)) return;
  if(now-controlWindowMs>=controlPeriodMs){controlWindowMs=now;controlFrames=0;}
  const auto next=queue.nextKind();
  const bool continuous=next==MusicalSpi::Pressure||next==MusicalSpi::Retune||next==MusicalSpi::Bend||next==MusicalSpi::Tilt||next==MusicalSpi::Rock;
  if(continuous&&hold!=Hold::Wanted&&!queue.transitions&&(controlFrames>=3||(controlPeriodMs>=20&&now-lastControlSendMs<5)))return;
  if(continuous){++controlFrames;lastControlSendMs=now;}
  const uint32_t cpuStart=time_us_32();
  request = {}; reply = {};
  request.session = session; request.sequence = ++sequence;
  if (handoff==Handoff::Send) {
    request.count=1;request.events[0].kind=MusicalSpi::Quiesce;request.events[0].id=unsigned(switchTarget);
    request.events[0].velocity=switchRecall?MusicalSpi::kPresetRecall:0;
    request.events[0].value=int32_t(switchSelector);
    request.events[0].pressure=switchExciter.frames;
    request.events[0].generation=switchExciter.crc;
    handoff=Handoff::Wait;
  } else if (handoff==Handoff::None) {
    if(hold==Hold::Wanted){request.events[request.count++].kind=MusicalSpi::LeaseHold;hold=Hold::Sent;leaseHeldUntil=(now+MusicalSpi::kLeaseHoldMs+20)|1;}
    else hold=Hold::None;
    while (request.count < MusicalSpi::kFrameEvents && queue.popPriority(request.events[request.count])) ++request.count;
  }
  static uint32_t chargeSent=0;static unsigned lastChargeGrant=0;
  const unsigned grant=AutomaticCharge::liveGrantSupported?AutomaticCharge::requestedGrant:0;
  // Use spare space only: keep an eight-note musical batch in one frame.
  if(handoff==Handoff::None&&request.count<MusicalSpi::kFrameEvents&&(now-chargeSent>=250||lastChargeGrant!=grant||ListeningLevels::link.restore)){
    auto& e=request.events[request.count++];e.kind=MusicalSpi::ChargeBudget;e.value=grant;e.id=ListeningLevels::link.restore;
    lastChargeGrant=grant;chargeSent=now;
  }
  MusicalSpi::seal(request);
  digitalWrite(kPinMainIrq, HIGH);
  digitalWrite(kPinAudioCs, LOW);
  dma_channel_set_write_addr(musicRx,&reply,false);dma_channel_set_trans_count(musicRx,sizeof(request),false);
  dma_channel_set_read_addr(musicTx,&request,false);dma_channel_set_trans_count(musicTx,sizeof(request),false);
  dmaStartUs=time_us_32();transferActive=true;
  __dmb();
  dma_start_channel_mask((1u<<musicRx)|(1u<<musicTx));
  frameCpuUs=time_us_32()-cpuStart;

#endif
}
// Before a flash write, which stops core 0 for longer than audio's lease. It
// waits for the one frame that says so: about a millisecond, and 10 at most.
void holdLease(){
#if defined(ARDUINO_ARCH_RP2040)
  if(!running||handoff!=Handoff::None)return;
  hold=Hold::Wanted;++holds;
  const uint32_t started=time_us_32();
  while(running&&hold!=Hold::Taken&&time_us_32()-started<10000)service();
  if(hold==Hold::Wanted)hold=Hold::None;
  if(running&&hold!=Hold::Taken)++holdMisses;
#endif
}
void __not_in_flash_func(observeKeyDampers)(const HallScanFrame& frame){
#if defined(ARDUINO_ARCH_RP2040)
  if(!running||!pianoKeyDamping||instrument!=MusicalSpi::Instrument::Sampler||bench||presetInputBlocked||!samplerAcceptsNotes())return;
  if(uint32_t(frame.t_us-lastDamperFrameUs)<kDamperFramePeriodUs)return;
  lastDamperFrameUs=frame.t_us;
  for(unsigned key=0;key<kMainKeyCount&&queue.count<MusicalSpi::kControlBudget/2;++key){
    auto& previous=damperLift[key];if(previous==kUntrackedDamper)continue;
    uint16_t travel=0;
    Calibration::travel16(key,frame.raw[key],travel);
    const uint16_t lift=Sampler::keyDamperLift(HallLinearization::travel16ToMm100(travel));
    if(previous==kPendingDamperSample||(lift!=previous&&(lift==0||lift==65535||unsigned(std::abs(int(lift)-int(previous)))>=kDamperDeadband))){
      MusicalSpi::Event e;e.kind=MusicalSpi::KeyDamper;e.id=key+1;e.pressure=lift;e.timestamp_us=frame.t_us+frame.scan_us;
      if(!emit(e))continue;
      previous=lift;
    }
    if(!keys[key].count&&!lift&&!previous)previous=kUntrackedDamper;
  }
#else
  (void)frame;
#endif
}
// The key a sampler picks a zone by, from 1; an incoming note no key plays has none.
static uint16_t samplerKey(unsigned source){
  if(!NoteSources::isIncoming(source))return uint16_t(source+1);
  const uint8_t key=NoteSources::keyOf(source);return key==NoteSources::kNoKey?0:uint16_t(key+1);
}
void handleVelocityEvent(const HallVelocityEvent& e) {
  if (!running||presetInputBlocked||(instrument==MusicalSpi::Instrument::Sampler?
      !samplerAcceptsNotes():switchReadinessPending)) return;
  if (e.type == HallVelocityEventType::Reset) { panic(); return; }
  if (e.key_id >= NoteSources::kCount) return;
  const auto& played=NoteSources::entry(e.key_id,mapping);const uint8_t place=NoteSources::keyOf(e.key_id);
  if(monoActive()&&!bench){
    if(e.type==HallVelocityEventType::NoteOn){const auto& m=played;int32_t pitches[4];if(!m.count||m.count>4)return;for(unsigned t=0;t<m.count;++t){if(!std::isfinite(m.tones[t].pitch)||m.tones[t].pitch<0||m.tones[t].pitch>127)return;pitches[t]=MusicalSpi::logHzForMidi(m.tones[t].pitch);}monoOn(e.key_id,pitches,m.count,e.velocity,0,e.high_t_us);}
    else if(e.type==HallVelocityEventType::NoteOff){monoKeys.off(e.key_id);monoSelect(e.velocity,e.high_t_us);}
    else if(e.type==HallVelocityEventType::Pressure)monoPressure(e.key_id,e.travel16);
    return;
  }
  auto& key = keys[e.key_id];
  const bool trackDamper=pianoKeyDamping&&instrument==MusicalSpi::Instrument::Sampler&&e.key_id<kMainKeyCount;
  if (e.type == HallVelocityEventType::NoteOn) {
    if (key.count) { panic(); return; }
    const bool direct=instrument==MusicalSpi::Instrument::Sampler&&samplerDirect;
    const unsigned needed=direct?unsigned(place!=NoteSources::kNoKey&&samplerAssigned[place]):played.count;
    if(!needed)return;
    if(needed>4){++voiceExhausted;return;}
    for(unsigned i=0;i<needed;++i) {
      const double pitch=direct?69.:double(played.tones[i].pitch);
      if(!std::isfinite(pitch) || pitch<0 || pitch>127){++voiceExhausted;return;}
    }
    int32_t pitches[4]={};int newestBass=-1;
    for(unsigned i=0;i<needed;++i){pitches[i]=MusicalSpi::logHzForMidi(direct?69.:double(played.tones[i].pitch));if(physicalStrings()&&stringBass(double(pitches[i])/MusicalSpi::kPitchScale,globalBend))newestBass=i;}
    unsigned activeNeeded=0;for(unsigned i=0;i<needed;++i)activeNeeded+=newestBass<0||int(i)==newestBass||!stringBass(double(pitches[i])/MusicalSpi::kPitchScale,globalBend);
    const unsigned voiceLimit=instrument==MusicalSpi::Instrument::Sampler?(samplerLoading.phase==1?Sampler::kDefaultHeld:samplerLoading.voices):instrument==MusicalSpi::Instrument::Wavetable?8:heldLimit(instrument);
    unsigned available=0;for(unsigned i=0;i<voiceLimit;++i)available+=!voiceSlots[i];const unsigned victims=newestBass>=0?bassVictims(0,globalBend):0;
    if(bench||available+victims<activeNeeded||queue.count+activeNeeded+victims>MusicalSpi::kQueueCapacity){++voiceExhausted;return;}
    if(newestBass>=0&&!retireBassExcept(0,globalBend)){panic();return;}
    key.generation=newGeneration();key.count=needed;
    for(unsigned tone=0,slot=0;tone<needed;++tone){
      if(newestBass>=0&&int(tone)!=newestBass&&stringBass(double(pitches[tone])/MusicalSpi::kPitchScale,globalBend))continue;
      while(voiceSlots[slot])++slot;key.ids[tone]=slot+1;voiceSlots[slot]=key.generation;
      if(physicalStrings()&&slot<8)voicePitch[slot]=pitches[tone];++slot;
    }
    if (key.count) { expressionState = {}; expressionState.key = e.key_id; expressionState.held = true; expressionState.velocity = e.velocity; expressionState.logPitchQ24=pitches[0]; }
    const bool tuned=jiActive();
    for (unsigned i = 0; i < key.count; ++i) {
      if(!key.ids[i])continue;
      const double pitch = direct?69.:double(played.tones[i].pitch);
      if (!std::isfinite(pitch) || pitch < 0 || pitch > 127) { panic(); return; }
      MusicalSpi::Event message;
      message.kind = MusicalSpi::On; message.id = key.ids[i];
      if(instrument==MusicalSpi::Instrument::Sampler)message.reserved=samplerKey(e.key_id);
      message.generation = key.generation; message.timestamp_us = e.high_t_us;
      message.value = MusicalSpi::logHzForMidi(pitch); message.velocity = e.velocity;
      // Dynamic JI heard the key as it arrived (MidiOutput): start where it put the tone.
      if(tuned){message.value=DynamicTuning::tuned(e.key_id,i,message.value);if(physicalStrings()&&key.ids[i]<=8)voicePitch[key.ids[i]-1]=message.value;}
      if(trackDamper){message.reserved|=MusicalSpi::kPianoKeyTracking;message.pressure=damperLift[e.key_id]=Sampler::keyDamperLift(HallLinearization::travel16ToMm100(e.travel16));}
      if (!emit(message)) { clearKeys(); return; }
      if(tuned)DynamicTuning::bind(e.key_id,i,key.ids[i],key.generation);
    }
  } else if (e.type == HallVelocityEventType::NoteOff || e.type == HallVelocityEventType::Pressure) {
    if (key.count && expressionState.key == e.key_id) {
      expressionState.pressure = e.type == HallVelocityEventType::Pressure ? e.travel16 : 0;
      if (e.type == HallVelocityEventType::NoteOff) { expressionState.held = false; expressionState.velocity = 0; expressionState.release = e.velocity; }
    }
    for (unsigned i = 0; i < key.count; ++i) {
      if(!ownsVoice(key.ids[i],key.generation))continue;
      MusicalSpi::Event message;
      message.kind = e.type == HallVelocityEventType::NoteOff ? MusicalSpi::Off : MusicalSpi::Pressure;
      message.id = key.ids[i]; message.generation = key.generation;
      message.pressure = e.travel16; message.velocity = e.velocity;
      if(trackDamper&&message.kind==MusicalSpi::Off){
        message.reserved=MusicalSpi::kPianoKeyTracking|(e.key_id+1);message.timestamp_us=e.high_t_us;
        message.pressure=Sampler::keyDamperLift(HallLinearization::travel16ToMm100(e.travel16));
        damperLift[e.key_id]=kPendingDamperSample;
      }
      if (!emit(message) && message.kind == MusicalSpi::Off) { clearKeys(); return; }
    }
    if (e.type == HallVelocityEventType::NoteOff) {for(unsigned i=0;i<key.count;++i)releaseSlot(key.ids[i],key.generation);key.count=0;}
  }
}
bool performanceOn(unsigned slot,double pitch,uint8_t velocity,uint16_t pressure,uint16_t source,uint32_t timestamp) {
  return std::isfinite(pitch)&&pitch>=0&&pitch<=127&&performanceOnPrepared(slot,MusicalSpi::logHzForMidi(pitch),velocity,pressure,source,timestamp);
}
// Arpeggiator and Sketchbook voices own single-tone keys after every note source's.
constexpr unsigned kArpBase=NoteSources::kCount;
static bool slotOn(unsigned index,int32_t logHzQ24,uint8_t velocity,uint16_t pressure,uint16_t source,uint32_t timestamp,int32_t toneLogHzQ24) {
  if(presetInputBlocked||(!playable()&&!samplerAcceptsNotes())||bench||logHzQ24<-MusicalSpi::kLogHzLimitQ24||logHzQ24>MusicalSpi::kLogHzLimitQ24||queue.count+3>MusicalSpi::kControlBudget)return false;
  if(monoActive())return monoOn(index,&logHzQ24,1,velocity,pressure,timestamp);
  auto& key=keys[index];if(key.count)return false;
  // Arp owns at most eight held voices even on an expanded classic preset.
  if(physicalStrings()&&stringBass(double(logHzQ24)/MusicalSpi::kPitchScale,globalBend)&&!retireBassExcept(0,globalBend))return false;
  constexpr unsigned limit=Arpeggio::kVoices;unsigned id=0;for(unsigned i=0;i<limit;++i)if(!voiceSlots[i]){id=i+1;break;}
  if(!id){++voiceExhausted;return false;}
  key.count=1;key.ids[0]=id;key.generation=newGeneration();voiceSlots[id-1]=key.generation;
  // Dynamic JI: an arpeggiated note plays at its key's tuned pitch; a
  // Sketchbook note is tuned like a key.
  if(jiActive())logHzQ24=index>=kArpBase&&index<kArpBase+Arpeggio::kVoices?DynamicTuning::follow(index-kArpBase,source,toneLogHzQ24,logHzQ24,uint16_t(id),key.generation)
                                                                         :DynamicTuning::press(index,0,logHzQ24,millis());
  if(physicalStrings()&&id<=8)voicePitch[id-1]=logHzQ24;
  MusicalSpi::Event e;e.kind=MusicalSpi::On;e.id=id;e.generation=key.generation;e.value=logHzQ24;e.velocity=velocity;e.timestamp_us=timestamp;if(instrument==MusicalSpi::Instrument::Sampler)e.reserved=samplerKey(source);
  if(!emit(e)){key={};voiceSlots[id-1]=0;return false;}
  if(jiActive()&&!(index>=kArpBase&&index<kArpBase+Arpeggio::kVoices))DynamicTuning::bind(index,0,uint16_t(id),key.generation);
  e.kind=MusicalSpi::Pressure;e.reserved=0;e.pressure=pressure;emit(e);
  expressionState={uint16_t(NoteSources::isIncoming(source)?source:source%kMainKeyCount),pressure,velocity,0,true,logHzQ24};return true;
}
static void slotOff(unsigned index){
 if(monoActive()){monoKeys.off(index);monoSelect();return;}auto& key=keys[index];
 if(key.count){MusicalSpi::Event e;e.kind=MusicalSpi::Off;e.id=key.ids[0];e.generation=key.generation;if(running&&ownsVoice(e.id,key.generation)&&!emit(e)){panic();return;}releaseSlot(e.id,key.generation);key={};expressionState.held=false;if(!(index>=kArpBase&&index<kArpBase+Arpeggio::kVoices))DynamicTuning::release(index,millis());}
}
static void slotPressure(unsigned index,uint16_t pressure){
 if(!running)return;if(monoActive()){monoPressure(index,pressure);return;}const auto& key=keys[index];if(!key.count||!ownsVoice(key.ids[0],key.generation))return;
 MusicalSpi::Event e;e.kind=MusicalSpi::Pressure;e.id=key.ids[0];e.generation=key.generation;e.pressure=pressure;emit(e);expressionState.pressure=pressure;
}
bool performanceOnPrepared(unsigned slot,int32_t logHzQ24,uint8_t velocity,uint16_t pressure,uint16_t source,uint32_t timestamp,int32_t toneLogHzQ24) {
  return slot<Arpeggio::kVoices&&slotOn(kArpBase+slot,logHzQ24,velocity,pressure,source,timestamp,toneLogHzQ24?toneLogHzQ24:logHzQ24);
}
void performanceOff(unsigned slot){if(slot<Arpeggio::kVoices)slotOff(kArpBase+slot);}
void performancePressure(unsigned slot,uint16_t pressure){if(slot<Arpeggio::kVoices)slotPressure(kArpBase+slot,pressure);}
constexpr unsigned kSketchBase=kArpBase+Arpeggio::kVoices;
bool sketchOn(unsigned slot,double pitch,uint8_t velocity,uint16_t pressure,uint16_t source,uint32_t timestamp){
  return slot<kSketchVoices&&std::isfinite(pitch)&&pitch>=0&&pitch<=127&&slotOn(kSketchBase+slot,MusicalSpi::logHzForMidi(pitch),velocity,pressure,source,timestamp,0);
}
void sketchOff(unsigned slot){if(slot<kSketchVoices)slotOff(kSketchBase+slot);}
void sketchPressure(unsigned slot,uint16_t pressure){if(slot<kSketchVoices)slotPressure(kSketchBase+slot,pressure);}
bool syncPerformanceClock(unsigned bpm10,bool volumeSync,bool lfoSync,unsigned division){
 if(!roomForEdit(3))return false;
 // The rack copy is static: this runs in the arpeggiator's job, which can be
 // serviced from inside a web request, and a rack is over a kilobyte of
 // core 0's stack.
 if(volumeSync){const auto value=stepTempoWord(bpm10);if(fx.values[kStepTempoRow][kStepTempoColumn]!=value){static MusicalSpi::FxRack rack;rack=fx;rack.values[kStepTempoRow][kStepTempoColumn]=value;if(!applyFx(rack))return false;}}
 static unsigned sent=~0u,sentTempo=0,wavering=0;
 if(!running||pending()){sent=~0u;sentTempo=0;return true;}
 const unsigned rate=lfoSync?std::min(50000u,(bpm10*1000u*(1u<<std::min(division,5u))+300u)/600u):0;
 // The delay's divisions follow the tempo itself. A followed clock can waver
 // by a tenth of a BPM, and each change bends the repeats, so a tenth is sent
 // only once it has held for half a second (ten visits).
 const unsigned tempo=std::clamp(bpm10,400u,2400u),apart=tempo>sentTempo?tempo-sentTempo:sentTempo-tempo;
 wavering=apart==1?wavering+1:0;
 const bool moved=apart>1||wavering>=10;
 if(rate!=sent||moved){
  MusicalSpi::Event event;event.kind=MusicalSpi::LfoTempo;event.value=rate;event.pressure=uint16_t(moved?tempo:sentTempo);
  if(!emit(event))return false;
  sent=rate;if(moved){sentTempo=tempo;wavering=0;}
 }
 return true;
}
void releaseLinked() {
  if(!running)return;
  if(monoActive()){for(unsigned i=kMainKeyCount;i<kMainKeyCount*2;++i)monoKeys.off(i);monoSelect();return;}
  for(unsigned i=kMainKeyCount;i<kMainKeyCount*2;++i) {
    auto& key=keys[i];
    for(unsigned tone=0;tone<key.count;++tone) {
      if(!ownsVoice(key.ids[tone],key.generation))continue;
      MusicalSpi::Event e;e.kind=MusicalSpi::Off;e.id=key.ids[tone];e.generation=key.generation;
      if(!emit(e)){++faults;panic();return;}
    }
    for(unsigned tone=0;tone<key.count;++tone)releaseSlot(key.ids[tone],key.generation);
    key={};
  }
}
void status(Stream& out) {
  out.print("synth,state="); out.print(running ? "live" : "off");
  out.print(",voice_exhausted=");out.print(voiceExhausted);
  out.print(",playable=");out.print(playable()?1:0);
  if(instrument==MusicalSpi::Instrument::Sampler){const auto p=samplerStatus();out.print(",note_input=");out.print(samplerAcceptsNotes()?1:0);out.print(",load_phase=");out.print(p.phase);out.print(",loaded_assets=");out.print(p.ready);out.print(",total_assets=");out.print(p.total);out.print(",load_voices=");out.print(p.voices);out.print(",load_bytes=");out.print(p.loadedBytes);out.print(",load_total=");out.print(p.totalBytes);}
  out.print(",benchmark="); out.print(bench ? 1 : 0);
  out.print(",instrument="); out.print(unsigned(instrument));
  out.print(",bend_semitones="); out.print(globalBend);
  out.print(",frames="); out.print(sent); out.print(",faults="); out.print(faults);
  out.print(",lease_holds=");out.print(holds);out.print(",lease_hold_misses=");out.print(holdMisses);
  out.print(",unasked_stops=");out.print(recovery.stops);out.print(",last_stop=");out.print(recovery.reason);
#if defined(ARDUINO_ARCH_RP2040)
  out.print(",control_window_hz=");out.print(1000/controlPeriodMs);out.print(",spi_dma=1,spi_cpu_mean_us=");out.print(measuredFrames?uint32_t(cpuTotalUs/measuredFrames):0);out.print(",spi_cpu_max_us=");out.print(maxCpuUs);out.print(",spi_wall_max_us=");out.print(maxDmaUs);
#endif
  out.print(",queued="); out.print(queue.count); out.print(",overflows="); out.println(queue.overflows);
}
}

namespace {

}
namespace SynthOutput {
static bool saveStartupSound(const ThresholdStrike::Config& velocity);
bool saveStartup(const ThresholdStrike::Config& c){
#if defined(ARDUINO_ARCH_RP2040)
 if(!PowerControl::flashAvailable())return false;
#endif
 if(!saveStartupSound(c))return false;
 UserSettings::rememberSound(UserSettings::Sound::Snapshot,0);
#if defined(ARDUINO_ARCH_RP2040)
 return PowerControl::saveSettings();
#else
 return UserSettings::save();
#endif
}
void restoreStartupSound(){
 const auto& sound=UserSettings::get().sound;
 if(UserSettings::get().profileSound&&restorePresetReference())return;
 if(sound.medium==UserSettings::Sound::Sampler){
  startupSampler=requestSamplerStart(sound.slot);
  if(startupSampler)return;
 }else if(sound.medium!=UserSettings::Sound::Snapshot&&restorePresetReference())return;
 auto response=ThresholdStrike::config();
 if(LittleFS.exists(StartupPatch::path)&&loadStartup(response)){
  ThresholdStrike::useSoundEngine(response.engine.kind);requestStart(selectedInstrument());
 }else if(sound.medium!=UserSettings::Sound::Unset)requestStart(MusicalSpi::Instrument::Physical);
}
void invalidateAudioEngine(){audioEngineResident=false;sampleReadyOnAudio=false;}
bool presetEditing(){return presetInputBlocked;}
bool beginPresetEdit(){if(auditionHeld()||presetJobState().phase==kPresetWorking)return false;presetInputBlocked=true;presetEditDeadline=millis()+30000;presetWarm=true;presetWarmEngine=unsigned(instrument);presetWarmVoices=heldLimit(instrument);return true;}
void endPresetEdit(){presetInputBlocked=false;presetEditDeadline=0;}
uint32_t presetMask(){return presetJobState().mask;}

#include "preset_job.h"
// The held Physical Strings sound, saved as the startup sound when no preset
// holds it (a Wavetable startup sound is a preset's reference).
static bool saveStartupSound(const ThresholdStrike::Config& velocity){
  if(instrument!=MusicalSpi::Instrument::Physical||running||pending()||sampleInfo.uploading||advancedBusy())return false;
  std::unique_ptr<SoundFile::Physical> sound(new(std::nothrow) SoundFile::Physical);if(!sound)return false;
  captureRecord(*sound);sound->velocity=velocity;DeviceMenu::pendingPresetVelocity(sound->velocity);
  sound->performance=Performance::config();sound->ji=DynamicTuning::sound();
  const unsigned frames=sound->sample.length,size=SoundFile::write(*sound,nullptr);if(!sound->valid(frames))return false;
  std::unique_ptr<uint8_t[]> bytes(new(std::nothrow) uint8_t[size]);if(!bytes)return false;
  SoundFile::write(*sound,bytes.get());
  return StartupPatch::save(bytes.get(),size,frames,[&](unsigned at,uint8_t* to,unsigned n){return SampleStorage::read(frames,sound->sample.crc,at,to,n);});
}
bool loadStartup(ThresholdStrike::Config& velocity){
  if(running||pending()||!LittleFS.begin())return false;
  std::unique_ptr<SoundFile::Physical> sound(new(std::nothrow) SoundFile::Physical);if(!sound)return false;
  bool reuse=false;
  if(!StartupPatch::load(SoundFile::kMaxBytes,SampleProtocol::kFrames,[&](const StartupPatch::Header& h,const uint8_t* bytes){
    if(!(h.version==LegacySounds::kVersion?LegacySounds::read(bytes,h.metadata,*sound):SoundFile::read(bytes,h.metadata,*sound))||!sound->valid(h.frames))return false;
#if defined(ARDUINO_ARCH_RP2040)
    reuse=SampleStorage::select(h.frames,sound->sample.crc);
#endif
    return reuse||SampleStorage::begin(h.frames,sound->sample.crc);
  },[&](unsigned at,const uint8_t* bytes,unsigned n){return reuse||SampleStorage::write(at,bytes,n);},[&]{return reuse||SampleStorage::commit();}))return false;
  restoreRecord(*sound,false);DynamicTuning::recall(sound->ji);
  // The sound's engine, with the player's settings for it; the caller recalls it.
  velocity=ThresholdStrike::configForEngine(sound->velocity.engine.kind);
  sampleInfo=sound->sample;sampleReceived=sampleInfo.length;sampleExpectedCrc=sampleInfo.crc;sampleSync=0;sampleConfigPending=sampleLoopPending=true;
  return true;
}
// A plain sound of either editable synth, for the on-board editor to build on:
// Basic Shapes and the built-in attacks, or one plucked string. No glide,
// arpeggio or effects. Nothing is read from storage, so a board with no presets
// can start one. Built in place, as core 0's stack has no room for a patch.
bool startPlain(MusicalSpi::Instrument sound){
 if(running||pending()||sampleInfo.uploading||attackUpload.active||advancedBusy()||presetJobState().phase==kPresetWorking||auditionHeld())return false;
 if(sound==MusicalSpi::Instrument::Wavetable){new(&wavetable) WavetableSynth::Patch(WavetableSynth::initial());nameAssets({});}
 else if(sound==MusicalSpi::Instrument::Physical){
  std::unique_ptr<PhysicalWords::Sound> plain(new(std::nothrow) PhysicalWords::Sound);if(!plain)return false;
  PhysicalWords::makePlain(*plain);
  static_assert(sizeof(parameters)==sizeof(plain->parameters)&&sizeof(modSettings)==sizeof(plain->settings)&&sizeof(routes)==sizeof(plain->routes),"A plain sound holds every word");
  memcpy(parameters,plain->parameters,sizeof(parameters));memcpy(modSettings,plain->settings,sizeof(modSettings));memcpy(routes,plain->routes,sizeof(routes));
  memset(tiltRoutes,0,sizeof(tiltRoutes));memset(modRoutes,0,sizeof(modRoutes));memset(controllerRoutes,0,sizeof(controllerRoutes));
  new(&physicalMatrix) PhysicalMatrix::Patch{};
  sampleInfo={};sampleReceived=0;sampleExpectedCrc=0;sampleSync=0;sampleConfigPending=sampleLoopPending=true;
 }else return false;
 clearKeys();instrument=sound;new(&fx) MusicalSpi::FxRack{};monoConfig={};
 auto performance=Performance::config();performance.values[Arpeggio::Enabled]=0;applyPerformance(performance);
 selectedChoice={};++soundReplaced;DynamicTuning::recall({});
 return requestStart(sound);
}
#if defined(ARDUINO_ARCH_RP2040)
static void capturePresetTiming(uint32_t generation,uint32_t age){
 if(!presetTiming.active||presetTiming.ack||presetTiming.generation!=generation)return;
 presetTiming.ack=time_us_32()-presetTiming.started;
 presetTiming.age=age;
}
static void servicePresetTiming(){
 auto& timing=presetTiming;
 if(!timing.active||catalogState.phase==1)return;
 const uint32_t elapsed=time_us_32()-timing.started;
 const bool failed=catalogState.phase!=2||!playable()||(timing.note&&elapsed-timing.note>1000000);
 MusicalSpi::Event probe;
 probe.id=MusicalSpi::kTimingNoteId;
 if(!timing.note&&!failed){
  probe.kind=MusicalSpi::On;probe.generation=newGeneration();
  probe.velocity=100;probe.value=MusicalSpi::logHzForMidi(60);
  timing.note=elapsed;timing.generation=probe.generation;
  if(emit(probe))return;
  timing.generation=0;
 }else if(!failed&&!timing.ack)return;
 if(timing.generation&&active()){
  probe.kind=MusicalSpi::Off;probe.generation=timing.generation;emit(probe);
 }
 timing.active=false;
 if(!timing.ack){
  Serial.print("preset_timing,result=fail,step=");Serial.print(timing.failedStep);
  Serial.print(",progress=");Serial.print(catalogState.progress);
  Serial.print(",audio_phase=");Serial.print(timing.audioPhase);
  Serial.print(",audio_error=");Serial.println(timing.audioError);
  return;
 }
 Serial.print("preset_timing,result=pass,medium=");Serial.print(catalogState.medium);
 Serial.print(",slot=");Serial.print(catalogState.slot);
 Serial.print(",open_us=");Serial.print(timing.open);
 Serial.print(",read_us=");Serial.print(timing.read);
 Serial.print(",verify_us=");Serial.print(timing.verify);
 Serial.print(",asset_read_verify_us=");Serial.print(timing.asset);
 Serial.print(",audio_read_us=");Serial.print(timing.audioRead);
 Serial.print(",audio_verify_us=");Serial.print(timing.audioVerify);
 Serial.print(",resume_us=");Serial.print(timing.ready-(timing.resumeStarted-timing.started));
 Serial.print(",ready_us=");Serial.print(timing.ready);
 Serial.print(",note_us=");Serial.print(timing.note);
 Serial.print(",onset_upper_us=");Serial.print(timing.ack-std::min(timing.ack,timing.age));
 Serial.print(",ack_us=");Serial.println(timing.ack);
}
#endif
bool metronomeTick(uint8_t velocity,bool accent){if(!running||!velocity||velocity>127)return false;MusicalSpi::Event e;e.kind=MusicalSpi::Metronome;e.velocity=velocity;e.id=accent?1:0;return emit(e);}

}
