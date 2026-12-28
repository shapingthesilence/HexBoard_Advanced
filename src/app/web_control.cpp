#include "audio_update.h"
#include "motion.h"
#include "device_menu.h"
#include "performance_controls.h"
#include "web_control.h"
#include "activity.h"
#include "device_calibration.h"
#include "console_output.h"

#include <MIDIUSB.h>

#include <cstring>
#include <new>
#include <type_traits>

#include "../calibration/calibration.h"
#include "../config/version.h"
#include "../content/preview.h"
#include "../content/library.h"
#include "board_bringup.h"
#include "led_color.h"
#include "led_diagnostics.h"
#include "led_power.h"
#include "midi_output.h"
#include "midi_in.h"
#include "midi_transport.h"
#include "calibration_lab.h"
#include "synth_output.h"
#include "sampler_library.h"
#include "performance.h"
#include "threshold_strike.h"
#include "profiles.h"
#include "sketchbook.h"
#include "user_settings.h"
#include "dynamic_tuning.h"
#if defined(ARDUINO_ARCH_RP2040)
#include "power_control.h"
#endif

namespace {
using HexBoardContent::Preview;
// Additive Sync extensions: RAM content/model preview, no durable synth catalog.
constexpr uint32_t capabilities =
    (1u << 9) | (1u << 14) | (1u << 16) | (1u << 2) | (1u << 3) | (1u << 4) | (1u << 5) | (1u << 6) | (1u << 13) | (1u << 17) | (1u << 18) | (1u << 19) | (1u << 20) | (1u << 21) | (1u << 22) | (1u << 23) | (1u << 25) | (1u << 26);  // 25: wavetable Engine* layout; 26: menu position (0x5a)
// The longest frame is Physical Strings' modulation (1804 reply payload bytes);
// at most 605 USB MIDI packets, inside the transport's bulk queue.
constexpr unsigned objectCapacity = 16384, frameCapacity = MidiTransport::kMaxSysexBytes;
constexpr unsigned kIncomingFrameBytes = 750;  // What firmware up to 1.0.8 receives whole from a Mac; see the FX rack request.
Preview active, staging;
bool activeTwelveEqual=true; // The playing tuning has twelve equal steps (the default layout does).
HexBoardContent::Key resolved[133];
HexBoardContent::Color colors[133], lessonColors[133];
static_assert(16+MusicalSpi::kPhysicalParameters*12 <= frameCapacity, "Physical state must fit the bounded SysEx frame");
static_assert(12+3*(MusicalSpi::kModSettings+MusicalSpi::kModRoutes)<=frameCapacity,
              "Physical modulation must fit the bounded SysEx frame");
uint8_t object[objectCapacity], rx[frameCapacity];
unsigned rxSize = 0, nextKey = 0;
bool receiving = false, batch = false, resolving = false, transfer = false, ended = false;
uint32_t assetTrafficUntil=0;
uint16_t transferId = 0, chunk = 0, commitTransaction = 0;
uint8_t objectType = 0,writeFlags=1;
struct ReadJob {ContentLibrary::Record record;uint16_t transaction=0,id=0;unsigned offset=0,chunk=0;uint32_t crc=~0u;uint8_t phase=0;bool wide=false;} reading;
ContentLibrary::Plan contentPlan;
bool contentReady=false;
bool contentLightRequested=false;
bool contentLoading=false,contentRequest=false,contentStartup=false,localCommit=false,localAdjustment=false,restoreScaleOptions=false;
bool openingContent=false;
UserSettings::Geometry startupGeometry;
Arpeggio::Config startupArp;
bool browsingPreview=false,previewPaused=false,previewActive=false,revertingPreview=false,recallingSetup=false,previewingSetup=false;
struct SelectedContent {uint8_t tuning[16]={},layout[16]={},scale[16]={};unsigned key=0,color=0;bool lock=false;int transpose=0;} selectedContent;
// The chosen layout's device rotation; -1 until content first applies. Previews leave it.
int selectedTurn=-1;
// A Sketchbook idea's whole setup, previewed over the selection without changing it.
SelectedContent setupPreview;
void rememberSelection(){
 memcpy(selectedContent.tuning,active.tuningId(),16);memcpy(selectedContent.layout,active.layoutId(),16);memcpy(selectedContent.scale,active.scaleId(),16);
 selectedContent.key=active.keyDegree();selectedContent.color=active.colorMode();selectedContent.lock=active.scaleLock();selectedContent.transpose=active.transpose();
 selectedTurn=int(active.turn());
}
void rememberGeometry(bool startup){
 if(!ContentLibrary::selectable(selectedContent.tuning,selectedContent.layout,selectedContent.scale))return;
 UserSettings::Geometry geometry;
 memcpy(geometry.ids[0],selectedContent.tuning,16);
 memcpy(geometry.ids[1],selectedContent.layout,16);
 memcpy(geometry.ids[2],selectedContent.scale,16);
 geometry.key=selectedContent.key;
 geometry.lock=selectedContent.lock;
 geometry.color=selectedContent.color;
 if(startup)UserSettings::seedGeometry(geometry);
 else UserSettings::rememberGeometry(geometry,selectedContent.transpose);
}
uint8_t contentCategory=2;unsigned contentOrdinal=0,contentObject=0,contentOffset=0;
uint8_t contentAckType=0;uint16_t contentAckTransaction=0;
bool settingsSaveRequested=false;
// Restoring defaults: content is starting as on a new board; the save that follows ends it.
bool restoringDefaults=false;
const char* contentNotice="";uint32_t contentNoticeUntil=0;

uint16_t previewObjects = 0;
uint32_t expectedSize = 0, receivedSize = 0, expectedCrc = 0, runningCrc = 0xffffffff;
uint16_t rawChunkSize = 0;
uint32_t lastActivity = 0, sessionToken = 0, applied = 0, errors = 0, maxServiceGap = 0,
         lastService = 0;
bool wasConnected = false;
LedDiagnostics::Config savedLed;
bool savedWebColors = false;

// Core-0 editor state: remember tuned thresholds independently for each detector.
// First use matches the calibration editor's suggested travel values (4 mm range).
ThresholdStrike::Config velocityConfig(VelocityEngine kind){return ThresholdStrike::configForEngine(kind); }

uint32_t number(const uint8_t* p, unsigned n) {
  uint32_t v = 0;
  for (unsigned i = 0; i < n; ++i)
    v = (v << 7) | p[i];
  return v;
}
// Sixteen-bit words in seven-bit bytes, the first word's high bits first and
// the last byte padded with zeros: 16 bits take 16/7 bytes instead of three.
constexpr unsigned packedBytes(unsigned words){return (16*words+6)/7;}
struct WordPacker {
  uint8_t* out;uint32_t held=0;unsigned bits=0;
  void put(uint16_t word){held=(held<<16)|word;bits+=16;while(bits>=7){bits-=7;*out++=uint8_t((held>>bits)&127);}held&=(1u<<bits)-1;}
  void end(){if(bits)*out++=uint8_t((held<<(7-bits))&127);bits=0;}
};
struct WordUnpacker {
  const uint8_t* in;uint32_t held=0;unsigned bits=0;
  uint16_t take(){while(bits<16){held=(held<<7)|(*in++&127u);bits+=7;}bits-=16;const uint16_t word=uint16_t(held>>bits);held&=(1u<<bits)-1;return word;}
  bool clean()const{return !held;}  // The padding of the last byte is zero.
};
void encode(uint8_t* p, uint32_t v, unsigned n) {
  for (unsigned i = n; i; --i) {
    p[i - 1] = v & 127;
    v >>= 7;
  }
}
uint32_t crcByte(uint32_t crc, uint8_t b) {
  crc ^= b;
  for (unsigned i = 0; i < 8; ++i)
    crc = (crc >> 1) ^ ((crc & 1) ? 0xedb88320u : 0);
  return crc;
}
// Core 0 only, never nested. Large replies can encode directly into the frame.
static uint8_t replyFrame[frameCapacity];
void response(uint8_t type, uint16_t transaction, const uint8_t* payload, unsigned n) {
  auto* bytes=replyFrame;
  bytes[0] = 0xf0; bytes[1] = 0x7d; bytes[2] = 0x10; bytes[3] = 1; bytes[4] = 0; bytes[5] = type;
  encode(bytes + 6, transaction, 2);
  if(payload!=bytes+8)memcpy(bytes + 8, payload, n);
  bytes[8 + n] = 0xf7;
  MidiTransport::sysex(bytes, 9 + n);
}
void ack(uint8_t type, uint16_t transaction) {
  uint8_t p[6] = {type, 0};
  encode(p + 2, chunk, 3);
  response(6, transaction, p, 6);
}
void nack(uint8_t type, uint16_t transaction, uint8_t error) {
  uint8_t p[6] = {type, error};
  encode(p + 2, chunk, 3);
  response(7, transaction, p, 6);
  ++errors;
}
void sessionStatus(uint32_t token, uint8_t status) {
  uint8_t bytes[10] = {0xf0, 0x7d, 9, 2};
  encode(bytes + 4, token, 4);
  bytes[8] = status;
  bytes[9] = 0xf7;
  MidiTransport::sysex(bytes, 10);
}
void restoreResolutionScratch() {
  if (!resolving) return;
  // Resolution reuses the arrays restored by the power button. Cancellation
  // must roll back the unfinished prefix before those arrays can be reused.
  const auto* published = MidiOutput::currentMap();
  for (unsigned i = 0; i < nextKey; ++i) {
    resolved[i] = published[i];
    colors[i] = published[i].color;
  }
}
void abandonPreview() {
  restoreResolutionScratch();
  batch = transfer = resolving = ended = false;
  nextKey = 0;
  receivedSize = 0;
  ContentLibrary::abort();
}
// No storage, transfer, calibration or synth work in flight. Sync's library writes
// are explicit, so held keys and arpeggiator notes do not block them.
bool storageFree(){return !SamplerLibrary::busy()&&!SynthOutput::active()&&!SynthOutput::pending()&&!Calibration::summary().active&&!sessionToken&&!CalibrationLab::active();}
bool compactChunk(const uint8_t* p,unsigned n,uint32_t& offset,uint8_t* bytes,unsigned& count){
 if(n<11||p[2]!=16||p[3]>15)return false;
 offset=number(p+3,5);count=number(p+8,2);
 if(!count||count>256||n!=10+count+(count+6)/7)return false;
 unsigned from=10;
 for(unsigned at=0;at<count;){const unsigned take=std::min(7u,count-at);const uint8_t mask=p[from++];if(mask>>take)return false;for(unsigned i=0;i<take;++i)bytes[at++]=p[from++]|((mask>>i&1)<<7);}
 return true;
}
unsigned pack(const uint8_t* raw,unsigned n,uint8_t* out){unsigned pos=0;for(unsigned at=0;at<n;){unsigned group=std::min<unsigned>(7u,n-at),prefix=pos++;out[prefix]=0;for(unsigned i=0;i<group;++i){out[prefix]|=(raw[at]>>7)<<i;out[pos++]=raw[at++]&127;}}return pos;}
void sendReadPart(){
 if(reading.offset==reading.record.length){uint8_t p[5];encode(p,reading.id,2);encode(p+2,reading.chunk,3);response(0x26,reading.transaction,p,5);reading.phase=4;return;}
 uint8_t raw[64],p[86];const unsigned n=std::min<unsigned>(64u,reading.record.length-reading.offset);
 if(ContentLibrary::read(reading.record,reading.offset,raw,n)!=n){nack(0x22,reading.transaction,11);reading={};return;}
 encode(p,reading.id,2);encode(p+2,reading.chunk,3);encode(p+5,reading.offset,4);encode(p+9,n,2);unsigned sum=0;for(unsigned i=0;i<n;++i)sum+=raw[i];p[11]=sum&127;
 const unsigned packed=pack(raw,n,p+12);response(0x25,reading.transaction,p,12+packed);reading.offset+=n;++reading.chunk;reading.phase=3;
}
void contentService(){
 if(contentRequest){const int preparation=ContentLibrary::prepare(contentStartup?2:contentCategory,contentOrdinal);if(!preparation)return;contentRequest=false;
  const auto& ids=previewingSetup?setupPreview:selectedContent;
  bool ok=preparation>0&&(contentStartup?ContentLibrary::startup(contentPlan,&startupGeometry):ContentLibrary::plan(contentCategory,contentOrdinal,ids.tuning,ids.layout,ids.scale,contentPlan));
  if(!ok&&contentStartup){const UserSettings::Geometry defaults;ok=ContentLibrary::startup(contentPlan,&defaults);}
  restoreScaleOptions=contentStartup;contentStartup=false;if(!ok){contentNotice="Content read failed";contentNoticeUntil=millis()+2000;openingContent=browsingPreview=contentLightRequested=false;++errors;if(contentAckType){nack(contentAckType,contentAckTransaction,13);contentAckType=0;}return;}
  if(restoringDefaults)staging.defaults();else staging=active;  // The same tuning would keep its key.
  contentObject=contentOffset=0;contentLoading=true;localCommit=true;return;
 }
 if(!contentLoading)return;
 const auto& record=contentPlan.records[contentObject];const unsigned n=std::min<unsigned>(64u,record.length-contentOffset);
 if(ContentLibrary::read(record,contentOffset,object+contentOffset,n)!=n){openingContent=browsingPreview=contentLoading=localCommit=contentLightRequested=false;++errors;if(contentAckType){nack(contentAckType,contentAckTransaction,13);contentAckType=0;}return;}
 contentOffset+=n;if(contentOffset<record.length)return;
 if(!staging.apply(record.type,object,record.length)){openingContent=browsingPreview=contentLoading=localCommit=contentLightRequested=false;++errors;if(contentAckType){nack(contentAckType,contentAckTransaction,13);contentAckType=0;}return;}
 contentOffset=0;if(++contentObject<contentPlan.count)return;
 if(!staging.compatible()){openingContent=browsingPreview=contentLoading=localCommit=contentLightRequested=false;++errors;if(contentAckType){nack(contentAckType,contentAckTransaction,13);contentAckType=0;}return;}
 if(!restoreScaleOptions&&!memcmp(active.tuningId(),staging.tuningId(),16))staging.colorMode(active.colorMode());
 if(restoreScaleOptions){staging.colorMode(contentPlan.colorMode);staging.scaleOptions(contentPlan.key==0xffff?staging.keyDegree():contentPlan.key,contentPlan.lock);staging.transpose(contentPlan.key==0xffff?0:UserSettings::get().transpose);restoreScaleOptions=false;}
 if(revertingPreview||recallingSetup){staging.colorMode(selectedContent.color);staging.scaleOptions(selectedContent.key,selectedContent.lock);staging.transpose(selectedContent.transpose);}
 else if(previewingSetup){staging.colorMode(setupPreview.color);staging.scaleOptions(setupPreview.key,setupPreview.lock);staging.transpose(setupPreview.transpose);}
 contentLoading=false;resolving=true;nextKey=0;
}
uint32_t synthEditorAt=0;
bool synthEditorSeen=false;
// One request is answered at a time and never from inside another, so the
// operations share one work area: their data and replies are too large for
// core 0's 3.6 KiB stack, above all in transfers that go on into the audio link
// while other jobs are serviced. A buffer is blank when it is taken, and lasts
// until the next one is.
alignas(8) uint8_t requestWork[2168];
template<class T> T& work(){static_assert(sizeof(T)<=sizeof(requestWork)&&alignof(T)<=8&&std::is_trivially_destructible<T>::value,"A request's buffers share one work area");return *new(requestWork) T{};}
template<unsigned Bytes> struct Reply {uint8_t bytes[Bytes];};
// Dynamic JI settings as 7-bit pairs.
constexpr unsigned kJiPairs=2*sizeof(DynamicTuning::SoundSettings);
bool jiSettings(const uint8_t* p,DynamicTuning::SoundSettings& out){
  uint8_t bytes[sizeof(out)];
  for(unsigned i=0;i<sizeof(out);++i){if(p[2*i]>1)return false;bytes[i]=uint8_t(p[2*i]<<7|p[2*i+1]);}
  memcpy(&out,bytes,sizeof(out));return DynamicTuning::valid(out);
}
// Request 98's edits. Both sets can be changed whichever is in use.
__attribute__((noinline)) bool jiEdit(const uint8_t* p,unsigned n){ // Out of line: its copy of the settings stays off the other requests' stack.
  enum Edit:uint8_t{Switch,Own,Sound,Mine,Ratios,Undo,Arrive};
  const uint8_t what=*p++;--n;DynamicTuning::SoundSettings settings;
  if(what==Sound||what==Mine||what==Arrive){if(n!=kJiPairs||!jiSettings(p,settings))return false;}
  else if(n!=(what==Ratios?2u:what==Undo?0u:1u))return false;
  switch(what){
    case Sound:DynamicTuning::setSound(settings);return true;
    case Arrive:DynamicTuning::recall(settings);return true; // A sound from Sync's library, as it was saved.
    case Undo:DynamicTuning::setSound(DynamicTuning::storedSound());return true;
    case Ratios:return p[0]<2&&WebControl::chooseRatios(uint8_t(p[0]<<7|p[1]));
    case Switch:case Own:case Mine:{
      if(what!=Mine&&p[0]>1)return false;
      if(what==Switch)UserSettings::set(&UserSettings::Values::dynamicJi,p[0]);
      else if(what==Own)UserSettings::set(&UserSettings::Values::jiOwn,p[0]);
      else UserSettings::rememberJi(settings);
      const auto& values=UserSettings::get();
      DynamicTuning::configure(values.dynamicJi);DynamicTuning::useOwn(values.jiOwn,values.jiMine);return true;
    }
    default:return false;
  }
}
// The switch and whose settings apply, what Auto glide is now, how many of the
// sound's settings differ from its stored ones, both sets, then the tuning: the
// ratios in use, its name and its own tables' names.
constexpr unsigned kJiReply=9+2*kJiPairs+1+20+JiRatios::kMaxTables*(1+JiRatios::kNameBytes);
unsigned jiState(uint8_t* out){
  unsigned at=0;const auto add=[&](unsigned v){out[at++]=uint8_t(v);};
  const auto pair=[&](unsigned v){add(v>>7);add(v&127);};
  const auto set=[&](const DynamicTuning::SoundSettings& s){uint8_t bytes[sizeof(s)];memcpy(bytes,&s,sizeof(s));for(uint8_t b:bytes)pair(b);};
  const auto text=[&](const char* s){const unsigned n=strlen(s);add(n);for(unsigned i=0;i<n;++i)add(uint8_t(s[i])&127);};
  const uint8_t ratios=DynamicTuning::ratios();const unsigned tables=DynamicTuning::ratioChoices()-sizeof(JiRatios::kLimits);
  add(17);add(2);add(DynamicTuning::enabled()|DynamicTuning::own()<<1);pair(DynamicTuning::baseGlideMs());add(DynamicTuning::soundChanges());
  set(DynamicTuning::sound());set(UserSettings::get().jiMine);
  pair(ratios);add(tables);text(WebControl::activeContentName(2));
  for(unsigned i=0;i<tables;++i)text(DynamicTuning::ratioName(uint8_t(JiRatios::kTable+i)));
  return at;
}
struct PhysicalModel {int32_t depths[MusicalSpi::kPhysicalParameters*3];uint16_t values[MusicalSpi::kPhysicalParameters];};
void synthRequest(uint16_t transaction, const uint8_t* p, unsigned n) {
  constexpr uint8_t requestType = 0x34;
  if (n < 2 || p[0] != 17) { nack(requestType, transaction, 3); return; }
  if(p[1]==93&&n==2){
    synthEditorSeen=true;synthEditorAt=millis();
    const auto load=DeviceMenu::soundLoad();
    auto& reply=work<Reply<7+2*sizeof(load.name)>>().bytes;reply[0]=17;
    encode(reply+1,load.revision,5);reply[6]=load.engine;
    for(unsigned i=0;i<sizeof(load.name);++i){const uint8_t c=load.name[i];reply[7+2*i]=c>>7;reply[8+2*i]=c&127;}
    response(0x5a,transaction,reply,sizeof(reply));return;
  }
  if (p[1] && p[1] != 8 && p[1]!=57 && p[1]!=59 && p[1]!=60 && p[1]!=70 && (sessionToken || batch || transfer || resolving || contentLoading || contentRequest || settingsSaveRequested || CalibrationLab::active() || SynthOutput::pending())) {
    nack(requestType, transaction, 8); return;
  }
  if(SynthOutput::presetJobState().phase==SynthOutput::kPresetWorking&&p[1]!=0&&p[1]!=8&&p[1]!=57&&p[1]!=59&&p[1]!=60&&p[1]!=70&&p[1]!=71&&p[1]!=72){nack(requestType,transaction,8);return;}
  if(SynthOutput::auditionHeld()&&p[1]!=0&&p[1]!=8&&p[1]!=57&&p[1]!=59&&p[1]!=60&&p[1]!=70){nack(requestType,transaction,8);return;}
  if(SamplerLibrary::busy()&&p[1]!=0&&p[1]!=2&&p[1]!=8&&p[1]!=63&&p[1]!=64){nack(requestType,transaction,8);return;}
  bool accepted = false;
  if(p[1]==21||p[1]==22||p[1]==47||p[1]==48||p[1]==65||p[1]==66||p[1]==73||p[1]==74||p[1]==87||p[1]==88)assetTrafficUntil=millis()+15000;
  switch (p[1]) {
    case 0: accepted = n == 2; break;
    case 1:
      if (Calibration::summary().active) break;
      if (n==3&&MusicalSpi::knownInstrument(p[2])) accepted=SynthOutput::requestStart(MusicalSpi::Instrument(p[2]));
      if (n==5 && p[2]==unsigned(MusicalSpi::Instrument::Sampler)) accepted=SynthOutput::requestSamplerStart(number(p+3,2));
      break;
    case 2:
      if(n==2||(n==5&&SynthOutput::samplerStatus().phase==2&&number(p+2,3)==SynthOutput::samplerSession())){
        SynthOutput::requestStop();accepted=true;
      }
      break;
    case 3:
      accepted = n == 6 && number(p + 3, 3) <= 65535 && SynthOutput::setParameter(p[2], number(p + 3, 3)); break;
    case 4:
      accepted = n == 7 &&
          SynthOutput::setRoute(p[2], p[3], int32_t(number(p + 4, 3)) - 65536); break;
    case 5:
      accepted = n == 5 && number(p + 2, 3) <= 262144 &&
          SynthOutput::bend(float(int32_t(number(p + 2, 3)) - 131072) / 65536); break;
    case 6: {
      // Canonical five-byte unsigned encoding biased by 2^31. Reject extra
      // high bits before shifting, rather than accepting an overflow alias.
      if (n != 10 || p[5] > 15) break;
      const int64_t value = int64_t(number(p + 5, 5)) - 2147483648LL;
      accepted = value >= -MusicalSpi::kLogHzLimitQ24 && value <= MusicalSpi::kLogHzLimitQ24 &&
          SynthOutput::retunePitch(number(p + 2, 2), p[4], int32_t(value)); break;
    }
    case 7: {
      const unsigned modelSize = 2 + MusicalSpi::kPhysicalParameters * 12;
      if (n != modelSize + (p[0] == 17 ? 1 : 0)) break;
      VelocityEngine kind{};
      const bool recallVelocity = p[0] == 17;
      if (p[0] == 17) {
        if (p[modelSize] > uint8_t(VelocityEngine::Fixed)) break;
        kind = static_cast<VelocityEngine>(p[modelSize]);
        if (ThresholdStrike::playingFor(kind) != ThresholdStrike::config().engine.kind && MidiOutput::anyHeld()&&!SynthOutput::presetEditing()) { nack(requestType, transaction, 8); return; }
      }
      auto& [depths, values] = work<PhysicalModel>(); bool valid = true;
      for (unsigned i = 0; i < MusicalSpi::kPhysicalParameters; ++i) {
        const uint32_t v = number(p + 2 + i * 3, 3); if (v > 65535) valid = false;
        values[i] = v;
      }
      for (unsigned i = 0; i < MusicalSpi::kPhysicalParameters * 3; ++i) {
        const uint32_t v = number(p + 2 + MusicalSpi::kPhysicalParameters * 3 + i * 3, 3);
        depths[i] = int32_t(v) - 65536;
      }
      accepted = valid && SynthOutput::applyModel(values, depths);
      // The sound's engine, with the player's settings for it, after the audio batch is accepted.
      // Existing core-0 publication latches it at the scanner frame boundary.
      if (accepted && recallVelocity) {
        if (SynthOutput::presetEditing() && MidiOutput::anyHeld()) DeviceMenu::deferPresetVelocity(velocityConfig(kind));
        else ThresholdStrike::useSoundEngine(kind);
      }
      break;
    }
    case 8: {
      if (n != 2) break;
      const auto e = SynthOutput::expression();
      // The output meter rides on this poll: peak, then limiter gain.
      const auto meter = SynthOutput::takeMeter();
      uint8_t live[18] = {p[0]}; encode(live + 1, e.key, 2);
      live[3] = e.held; live[4] = e.velocity; encode(live + 5, e.pressure, 3); live[8] = e.release;
      encode(live + 9, meter.peak, 3); encode(live + 12, meter.gain, 3);
      if(SynthOutput::selectedInstrument()==MusicalSpi::Instrument::Wavetable||SynthOutput::selectedInstrument()==MusicalSpi::Instrument::Physical){
        const float pitch=float(e.logPitchQ24)/MusicalSpi::kPitchScale-float(MusicalSpi::kLog2A4Hz);
        const float tracking=e.key==16383?0.f:WavetableSynth::keyTracking(pitch);
        encode(live+15,uint16_t(32767+int(std::lround(tracking*32767.f))),3);
        response(0x36, transaction, live, sizeof(live));
      }else response(0x36, transaction, live, 15);
      return;
    }
    case 9: case 45: {
      if (p[0] != 17 || n != 3 || p[2] > uint8_t(VelocityEngine::Fixed)) break;
      // The sound's engine: it plays unless the player chose one for every sound.
      accepted = true;
      const auto kind = static_cast<VelocityEngine>(p[2]);
      if (ThresholdStrike::playingFor(kind) != ThresholdStrike::config().engine.kind && MidiOutput::anyHeld()&&!SynthOutput::presetEditing()) { nack(requestType, transaction, 8); return; }
      if (SynthOutput::presetEditing() && MidiOutput::anyHeld()) DeviceMenu::deferPresetVelocity(velocityConfig(kind));
      else ThresholdStrike::useSoundEngine(kind);
      break;
    }
    case 99: {
      constexpr unsigned count=PhysicalMatrix::kWords;
      struct MatrixRequest {PhysicalMatrix::Patch patch;uint8_t payload[1+3*count];};
      auto& [patch,payload]=work<MatrixRequest>();
      if(n!=2){
        if(n!=2+3*count)break;
        for(unsigned i=0;i<count;++i){
          unsigned v=number(p+2+3*i,3);
          if(v>65535){nack(requestType,transaction,3);return;}
          patch.words[i]=uint16_t(v);
        }
        SynthOutput::takeBudgetRejection();
        if(!SynthOutput::applyMatrix(patch)){if(SynthOutput::takeBudgetRejection()){nack(requestType,transaction,9);return;}break;}
        LedPower::idle.activity(millis());
      }
      payload[0]=17;
      for(unsigned i=0;i<count;++i)encode(payload+1+3*i,SynthOutput::matrixState().words[i],3);
      response(0x5f,transaction,payload,sizeof(payload));return;
    }
    case 16: case 17: case 18: case 19: {
      struct Modulation {int32_t depths[MusicalSpi::kModRoutes];uint16_t settings[MusicalSpi::kModSettings];};
      auto& [depths,settings]=work<Modulation>();
      SynthOutput::modulationState(settings,depths);
      if(p[1]==17){
        const unsigned count=n==2+3*(MusicalSpi::kSingleModSettings+MusicalSpi::kModRoutes)?MusicalSpi::kSingleModSettings:
          n==2+3*(PhysicalPitch::kCoarse+MusicalSpi::kModRoutes)?PhysicalPitch::kCoarse:
          n==2+3*(PhysicalPitch::kTouchNode+MusicalSpi::kModRoutes)?PhysicalPitch::kTouchNode:
          n==2+3*(PhysicalPitch::kPartnerTune+MusicalSpi::kModRoutes)?PhysicalPitch::kPartnerTune:
          n==2+3*(PhysicalPitch::kDetailRoutes+MusicalSpi::kModRoutes)?PhysicalPitch::kDetailRoutes:
          n==2+3*(PhysicalPitch::kContour+MusicalSpi::kModRoutes)?PhysicalPitch::kContour:
          n==2+3*(PhysicalPitch::kContourRoutes+MusicalSpi::kModRoutes)?PhysicalPitch::kContourRoutes:
          n==2+3*(PhysicalPitch::kKeyRoutes+MusicalSpi::kModRoutes)?PhysicalPitch::kKeyRoutes:
          n==2+3*(PhysicalPitch::kExtensions+MusicalSpi::kModRoutes)?PhysicalPitch::kExtensions:
          n==2+3*(PhysicalPitch::extension(PhysicalPitch::Sweep)+MusicalSpi::kModRoutes)?PhysicalPitch::extension(PhysicalPitch::Sweep):
          n==2+3*(PhysicalPitch::kPartnerAlone+MusicalSpi::kModRoutes)?PhysicalPitch::kPartnerAlone:
          n==2+3*(PhysicalPitch::kPartnerPan+MusicalSpi::kModRoutes)?PhysicalPitch::kPartnerPan:
          n==2+3*(PhysicalPitch::kPartnerPan+1+MusicalSpi::kModRoutes)?PhysicalPitch::kPartnerPan+1:
          n==2+3*(PhysicalPitch::extension(PhysicalPitch::PairWidth)+MusicalSpi::kModRoutes)?PhysicalPitch::extension(PhysicalPitch::PairWidth):MusicalSpi::kModSettings;
        if(n!=2+3*(count+MusicalSpi::kModRoutes))break;
        bool valid=true;
        for(unsigned i=count;i<MusicalSpi::kModSettings;++i)settings[i]=MusicalSpi::defaultModSetting(i);
        for(unsigned i=0;i<count;++i){unsigned v=number(p+2+i*3,3);if(!MusicalSpi::validModSetting(i,v))valid=false;settings[i]=v;}
        for(unsigned i=0;i<MusicalSpi::kModRoutes;++i){int32_t v=int32_t(number(p+2+3*count+i*3,3))-65536;if(!MusicalSpi::validModRoute(i/2,i%2,v))valid=false;depths[i]=v;}
        if(!valid||!SynthOutput::applyModulation(settings,depths))break;
      }else if(p[1]==18){ // Setting ids pass 127: two bytes, or the one earlier Sync sent.
        const unsigned at=n==7?4:3;if((n!=6&&n!=7)||number(p+at,3)>65535||!SynthOutput::setModSetting(number(p+2,at-2),number(p+at,3)))break;}
      else if(p[1]==19){
        SynthOutput::takeBudgetRejection();
        if(n!=7)break;
        if(!SynthOutput::setModRoute(p[2],p[3],int32_t(number(p+4,3))-65536)){if(SynthOutput::takeBudgetRejection()){nack(requestType,transaction,9);return;}break;}
      }
      else if(n!=2)break;
      if(p[1]!=16)LedPower::idle.activity(millis());
      SynthOutput::modulationState(settings,depths);
      auto* payload=replyFrame+8;
      payload[0]=p[0];
      for(unsigned i=0;i<MusicalSpi::kModSettings;++i)encode(payload+1+3*i,settings[i],3);
      for(unsigned i=0;i<MusicalSpi::kModRoutes;++i)encode(payload+1+3*MusicalSpi::kModSettings+3*i,depths[i]+65536,3);
      response(0x39,transaction,payload,1+3*(MusicalSpi::kModSettings+MusicalSpi::kModRoutes));return;
    }
    case 12: case 13: case 14: case 15: {
      struct TiltRequest {int32_t depths[MusicalSpi::kTiltRoutes];uint8_t live[12+3*MusicalSpi::kTiltRoutes];};
      auto& [depths,live]=work<TiltRequest>();SynthOutput::tiltState(depths);
      if(p[1]==13){if(n!=2+3*MusicalSpi::kTiltRoutes)break;for(unsigned i=0;i<MusicalSpi::kTiltRoutes;++i){depths[i]=int32_t(number(p+2+3*i,3))-65536;}if(!SynthOutput::applyTiltRoutes(depths))break;}
      else if(p[1]==14){if(n!=7||!SynthOutput::setTiltRoute(p[2],p[3],int32_t(number(p+4,3))-65536))break;SynthOutput::tiltState(depths);}
      else if(n!=2)break;
      if(p[1]==15)Motion::zero();
      if(p[1]!=12)LedPower::idle.activity(millis());
      // Tilt, routes, then the largest Rock (or Shake, when Mod Spring
      // follows it) since the previous read.
      const auto m=Motion::state();const int16_t rock=Motion::takeRock(SynthOutput::springInput()==ModSpring::Shake);
      live[0]=p[0];live[1]=uint8_t(m.detected);live[2]=uint8_t(m.valid);
      encode(live+3,int(m.tiltX)+32767,3);encode(live+6,int(m.tiltY)+32767,3);
      for(unsigned i=0;i<MusicalSpi::kTiltRoutes;++i)encode(live+9+3*i,depths[i]+65536,3);
      encode(live+9+3*MusicalSpi::kTiltRoutes,int(rock)+32767,3);
      response(0x38,transaction,live,sizeof(live));return;
    }
    case 10: case 11: {
      // Order, values and steps, then routes, followed by the room schema on
      // writes. The values and the volume steps are sixteen-bit words packed
      // into seven-bit bytes (WordPacker); the routes are 3-byte words.
      constexpr unsigned kOrder=1,kWords=kOrder+MusicalSpi::kFxCount,kValueCount=MusicalSpi::kFxRows*MusicalSpi::kFxParameters;
      constexpr unsigned kRoutes=kWords+packedBytes(kValueCount+MusicalSpi::kVolumeSteps),kSize=kRoutes+3*SynthFx::kTargets*SynthFx::kSources;
      static_assert(kSize+10<=frameCapacity,"FX rack must fit the bounded SysEx frame");
      // Firmware 1.0.8 takes this write too, and it loses the 751st byte of a
      // longer frame from a Mac (service() says why), so the write stays within
      // 750 bytes: kSize + 2 in a nine-byte frame, which packing the words
      // keeps inside. A request that only later firmware takes may be as long
      // as frameCapacity.
      static_assert(kSize+2+9<=kIncomingFrameBytes,"A rack write must fit the frame that 1.0.8 receives whole");
      if(p[1]==11) {
        if(n!=kSize+2||p[n-1]!=SynthFx::kRoomSchema)break;
        auto& fx=work<MusicalSpi::FxRack>();
        const uint8_t* in=p+1;uint32_t bits=0;
        for(unsigned i=0;i<MusicalSpi::kFxCount;++i){if(in[kOrder+i]>SynthFx::kEffects){bits=~0u;break;}fx.order[i]=in[kOrder+i];bits|=uint32_t(fx.order[i])<<(SynthFx::kOrderBits*i);}
        if(!MusicalSpi::validFxOrder(bits))break;
        WordUnpacker words{in+kWords};
        for(unsigned i=0;i<kValueCount;++i)fx.values[i/4][i%4]=words.take();
        for(unsigned i=0;i<MusicalSpi::kVolumeSteps;++i)fx.steps[i]=words.take();
        const bool valid=words.clean();
        for(unsigned t=0;t<SynthFx::kTargets;++t)for(unsigned source=0;source<SynthFx::kSources;++source){fx.routes[t][source]=int32_t(number(in+kRoutes+3*(t*SynthFx::kSources+source),3))-65536;}
        SynthOutput::takeBudgetRejection();
        if(!valid || !SynthOutput::applyFx(fx)){if(SynthOutput::takeBudgetRejection()){nack(requestType,transaction,9);return;}break;}
        LedPower::idle.activity(millis());
      } else if(n!=2)break;
      // applyFx owns its copy before the reply reuses the request scratch area.
      const auto& fx=SynthOutput::fxState();
      auto& reply=work<Reply<kSize>>().bytes;
      reply[0]=SynthFx::kRoomSchema;for(unsigned i=0;i<MusicalSpi::kFxCount;++i)reply[kOrder+i]=fx.order[i];
      WordPacker words{reply+kWords};
      for(unsigned i=0;i<kValueCount;++i)words.put(fx.values[i/4][i%4]);
      for(unsigned i=0;i<MusicalSpi::kVolumeSteps;++i)words.put(fx.steps[i]);
      words.end();
      for(unsigned t=0;t<SynthFx::kTargets;++t)for(unsigned source=0;source<SynthFx::kSources;++source)encode(reply+kRoutes+3*(t*SynthFx::kSources+source),fx.routes[t][source]+65536,3);
      response(0x37,transaction,reply,sizeof(reply));return;
    }
    case 41: case 42: case 43: case 44: {
      if(p[1]==42){
        if(n!=2+3*Arpeggio::kWords)break;
        Arpeggio::Config config;
        bool canonical=true;
        for(unsigned i=0;i<Arpeggio::kWords;++i){const auto v=number(p+2+i*3,3);Arpeggio::setWord(config,i,v);if(Arpeggio::word(config,i)!=v)canonical=false;}
        if(!canonical||!Performance::configure(config))break;
      }else if(p[1]==43){if(n!=2)break;Performance::clear();}
      else if(p[1]==44){if(n!=2||!Performance::save())break;}
      else if(n!=2)break;
      auto& reply=work<Reply<14+3*Arpeggio::kWords>>().bytes;reply[0]=17;reply[1]=1;const auto status=Performance::status();
      reply[2]=status.step;reply[3]=status.notes;reply[4]=status.running;reply[5]=status.limited;reply[6]=status.external;encode(reply+7,status.bpm10,2);encode(reply+9,status.skipped,3);encode(reply+12,std::min<uint32_t>(status.full,16383u),2);
      for(unsigned i=0;i<Arpeggio::kWords;++i)encode(reply+14+i*3,Arpeggio::word(Performance::config(),i),3);
      response(0x3f,transaction,reply,sizeof(reply));return;
    }
    case 46:{
      if(n!=6&&(n!=9||SynthOutput::pending()||SynthOutput::samplerStatus().phase!=2||
         number(p+6,3)!=SynthOutput::samplerSession()))break;
      accepted=number(p+3,3)<=65535&&SynthOutput::setSamplerParameter(p[2],number(p+3,3));break;
    }
    case 61:case 62:{
      if(n!=2||Calibration::summary().active)break;if(p[1]==61){if(!SynthOutput::beginPresetEdit())break;}else SynthOutput::endPresetEdit();
      uint8_t reply[1]={17};response(0x45,transaction,reply,1);return;
    }
    case 57:case 58:{
      if(p[1]==58){
        if(n<6||number(p+3,2)>=PresetCatalog::kCapacity||p[5]>2||Calibration::summary().active)break;
        if(p[2]==2&&!MusicalSpi::knownInstrument(PresetCatalog::engine(number(p+3,2))))break;
        SynthOutput::PresetLabel label;const bool staged=p[2]==7||p[2]==8,saving=p[2]==1||p[2]==4||p[2]==6||staged;
        if(saving){const unsigned legacySize=6+sizeof(label)*2+(staged?25:0);constexpr unsigned performanceSize=1+3*Arpeggio::kWords;if(n!=legacySize&&(!staged||(n!=legacySize+performanceSize&&n!=legacySize+performanceSize+kJiPairs)))break;for(unsigned i=0;i<sizeof(label);++i){if(p[6+i*2]>1){nack(requestType,transaction,3);return;}reinterpret_cast<uint8_t*>(&label)[i]=(p[6+i*2]<<7)|p[7+i*2];}if(!label.name[0]||label.name[75]||label.folder[39]||label.favorite>1)break;}
        else if(n!=6)break;
        if(staged){ // Sample description: enabled, frames, crc, gain, direct, loop.
          const uint8_t* m=p+6+sizeof(label)*2;SynthOutput::SampleState sample;sample.enabled=m[0]==1;sample.length=number(m+1,3);sample.crc=number(m+4,5);sample.gain=number(m+9,3);sample.direct=number(m+12,3);
          sample.loop.mode=m[15];sample.loop.start=number(m+16,3);sample.loop.end=number(m+19,3);sample.loop.crossfade=number(m+22,3);
          const bool hasPerformance=n>6+sizeof(label)*2+25;
          Arpeggio::Config config;int velocity=-1;DynamicTuning::SoundSettings ji;const bool hasJi=n>6+sizeof(label)*2+25+1+3*Arpeggio::kWords;
          if(hasJi&&!jiSettings(m+26+3*Arpeggio::kWords,ji))break;
          if(hasPerformance){
            velocity=m[25];if(velocity>uint8_t(VelocityEngine::Fixed))break;
            bool canonical=true;
            for(unsigned i=0;i<Arpeggio::kWords;++i){const auto v=number(m+26+3*i,3);Arpeggio::setWord(config,i,v);canonical&=Arpeggio::word(config,i)==v;}
            if(!canonical||!Arpeggio::valid(config))break;
          }
          if(m[0]>1||sample.length>SampleProtocol::kFrames||sample.gain>65535||sample.direct>65535||!SynthOutput::requestStagedPreset(p[2]==8,number(p+3,2),p[5],label,sample,hasPerformance?&config:nullptr,velocity,hasJi?&ji:nullptr))break;
        }else if(!SynthOutput::requestPresetJob(p[2],number(p+3,2),p[5],saving?&label:nullptr))break;
      }else if(n!=2)break;
      const auto s=SynthOutput::presetJobState();uint8_t reply[30]={17,2,s.phase,s.action};reply[27]=s.error;reply[28]=s.awaiting;reply[29]=uint8_t(SynthOutput::missingAssets());/* Table bit 0, attack bit 1. */encode(reply+4,s.slot,2);reply[6]=s.medium;reply[7]=s.progress;encode(reply+8,s.mask,5);encode(reply+13,std::min<uint32_t>(s.elapsedMs,2097151u),3);encode(reply+16,std::min<uint32_t>(s.maxSliceUs,2097151u),3);reply[19]=PresetCatalog::engine(s.slot);reply[20]=PresetCatalog::folder(s.slot);encode(reply+21,PresetCatalog::kCapacity,2);reply[23]=PresetCatalog::kRows;encode(reply+24,std::min<uint32_t>(s.heapMin,2097151u),3);response(0x43,transaction,reply,sizeof(reply));return;
    }
    case 87:case 88:case 89:case 90:case 91:case 92:{
      uint32_t transferred=0;
      if(p[1]==87){if(n!=10||p[4]>15||p[9]>1||MidiOutput::anyHeld())break;if(SynthOutput::attackStored(number(p+2,2),number(p+4,5)))transferred=1;else if(!SynthOutput::attackBegin(number(p+2,2),number(p+4,5),p[9]))break;}
      else if(p[1]==88){struct Chunk {uint8_t bytes[256];int16_t values[128];};auto& [bytes,values]=work<Chunk>();uint32_t offset=0;unsigned count=0;if(!compactChunk(p,n,offset,bytes,count)||(offset&1)||(count&1))break;memcpy(values,bytes,count);if(!SynthOutput::attackWrite(offset/2,values,count/2))break;transferred=offset+count;}
      else if(p[1]==89){if(n!=2||!SynthOutput::attackCommit())break;}
      else if(p[1]==91){if(n!=2)break;SynthOutput::attackCancel();}
      else if(p[1]==92){if(n!=2||MidiOutput::anyHeld()||!SynthOutput::samplePreview())break;}
      else{if(n!=5||!p[4]||p[4]>64)break;struct Chunk {int16_t values[64];uint8_t reply[2+3*64];};auto& [values,reply]=work<Chunk>();if(!SynthOutput::attackRead(number(p+2,2),values,p[4]))break;reply[0]=17;reply[1]=p[4];for(unsigned i=0;i<p[4];++i)encode(reply+2+3*i,uint16_t(int32_t(values[i])+32768),3);response(0x57,transaction,reply,2+3*p[4]);return;}
      uint8_t reply[7]={17,7};encode(reply+2,transferred,5);response(0x56,transaction,reply,7);return;
    }
    case 86:{
      if(n!=5)break;const auto& grid=SynthOutput::tuningState();const unsigned offset=number(p+2,2),requested=p[4];
      if(!requested||requested>32||offset>=grid.count)break;const unsigned count=std::min(requested,grid.count-offset);
      auto& reply=work<Reply<22+5*32>>().bytes;reply[0]=17;reply[1]=6;encode(reply+2,SynthOutput::tuningRevision(),5);encode(reply+7,grid.count,2);
      encode(reply+9,SynthTuning::bits(grid.root),5);encode(reply+14,SynthTuning::bits(grid.period),5);encode(reply+19,offset,2);reply[21]=count;
      for(unsigned i=0;i<count;++i)encode(reply+22+5*i,SynthTuning::bits(grid.pitch[offset+i]),5);
      response(0x55,transaction,reply,22+5*count);return;
    }
    case 94:{ // Shared asset index: request, medium, kind, start (3), then request bytes as 7-bit pairs.
      if(n<8||(n-8)%2||(n-8)/2>256||p[2]>4||p[3]>1||p[4]>2||SynthOutput::active()||SynthOutput::pending()||Calibration::summary().active)break;
      struct Index {uint8_t bytes[256],reply[10+2*256];};auto& [bytes,reply]=work<Index>();unsigned length=(n-8)/2;bool valid=true;
      for(unsigned i=0;i<length;++i){if(p[8+2*i]>1){valid=false;break;}bytes[i]=uint8_t(p[8+2*i]<<7|p[9+2*i]);}
      uint32_t arg0=0,arg1=0;
#if defined(ARDUINO_ARCH_RP2040)
      if(!valid||!AudioUpdate::assetIndex(p[2],p[3],p[4],number(p+5,3),bytes,length,arg0,arg1))break;
#else
      (void)valid;(void)arg0;(void)arg1;break;
#endif
      // A registration, rename or erasure: the on-board pickers read the index again.
      if(p[2]>=1&&p[2]<=3)SynthOutput::assetsChanged();
      reply[0]=17;reply[1]=p[2];encode(reply+2,arg0,3);encode(reply+5,arg1,3);encode(reply+8,length,2);
      for(unsigned i=0;i<length;++i){reply[10+2*i]=bytes[i]>>7;reply[11+2*i]=bytes[i]&127;}
      response(0x5b,transaction,reply,10+2*length);return;
    }
    case 95:{ // The held Wavetable sound's asset names: read, or set from Sync (CRC32s, then 40-byte names as 7-bit pairs).
      SynthOutput::AssetNames names;
      if(n==2+10+160){
        names.tableCrc=number(p+2,5);names.attackCrc=number(p+7,5);bool valid=true;
        for(unsigned i=0;i<80;++i){if(p[12+2*i]>1){valid=false;break;}const uint8_t c=uint8_t(p[12+2*i]<<7|p[13+2*i]);(i<40?names.table[i]:names.attack[i-40])=char(c);}
        if(!valid)break;SynthOutput::nameAssets(names);
      }else if(n!=2)break;
      names=SynthOutput::assetNames();
      auto& reply=work<Reply<1+10+160>>().bytes;reply[0]=17;encode(reply+1,names.tableCrc,5);encode(reply+6,names.attackCrc,5);
      for(unsigned i=0;i<80;++i){const uint8_t c=uint8_t(i<40?names.table[i]:names.attack[i-40]);reply[11+2*i]=c>>7;reply[12+2*i]=c&127;}
      response(0x5c,transaction,reply,sizeof(reply));return;
    }
    case 96:{ // A stored Wavetable sound's asset words and names, read without loading it: slot (2), medium.
      if(n!=5||p[4]<1||p[4]>2)break;SynthOutput::StoredAssets stored;
      if(!SynthOutput::storedAssets(number(p+2,2),p[4],stored))break;
      auto& reply=work<Reply<1+23+160>>().bytes;reply[0]=17;encode(reply+1,stored.tableCrc,5);encode(reply+6,stored.attackFrames,3);encode(reply+9,stored.attackCrc,5);
      encode(reply+14,stored.names.tableCrc,5);encode(reply+19,stored.names.attackCrc,5);
      for(unsigned i=0;i<80;++i){const uint8_t c=uint8_t(i<40?stored.names.table[i]:stored.names.attack[i-40]);reply[24+2*i]=c>>7;reply[25+2*i]=c&127;}
      response(0x5d,transaction,reply,sizeof(reply));return;
    }
    case 97:{ // Sync's progress on a long transfer: done (3), total (3; 0 ends), then a label of up to 21 characters.
      if(n<8||n>8+21)break;
      char label[22]={};for(unsigned i=8;i<n;++i)label[i-8]=char(p[i]>=32?p[i]:' ');
      DeviceMenu::syncProgress(label,number(p+2,3),number(p+5,3));
      const uint8_t reply[1]={17};response(0x5e,transaction,reply,sizeof(reply));return;
    }
    case 98:{ // Dynamic JI: read it all, or first change one thing (jiEdit).
      if(n!=2&&!jiEdit(p+2,n-2))break;
      auto& reply=work<Reply<kJiReply>>().bytes;response(0x5f,transaction,reply,jiState(reply));return;
    }
    case 79:{
      if(n!=2)break;uint8_t reply[6]={17,1,2,0,4,1};response(0x4e,transaction,reply,sizeof(reply));return;
    }
    case 80:{
      if(n!=4||p[2]>1||p[3]>1||SynthOutput::active()||SynthOutput::pending()||MidiOutput::anyHeld())break;
      uint32_t free=0,total=0;
#if defined(ARDUINO_ARCH_RP2040)
      if(!AudioUpdate::assetStorage(p[2],p[3],free,total))break;
#else
      break;
#endif
      uint8_t reply[11]={17};encode(reply+1,free,5);encode(reply+6,total,5);response(0x4f,transaction,reply,sizeof(reply));return;
    }
    case 73:case 74:case 75:case 76:case 77:case 78:{
      if(SynthOutput::active()||SynthOutput::pending()||Calibration::summary().active)break;
      uint32_t offset=0,crc=0,result=0;auto& bytes=work<Reply<256>>().bytes;unsigned count=0;
      if(p[1]==73){if((n!=12&&n!=13)||p[2]>15||p[7]>15||(n==13&&p[12]>1))break;offset=number(p+2,5);crc=number(p+7,5);bytes[0]=n==13?p[12]:0;count=1;}
      else if(p[1]==74&&n>2&&p[2]==16){if(!compactChunk(p,n,offset,bytes,count))break;}
      else if(p[1]==74){if(n<9||p[2]>15)break;offset=number(p+2,5);count=number(p+7,2);if(!count||count>sizeof(bytes)||n!=9+2*count)break;bool valid=true;for(unsigned i=0;i<count;++i){if(p[9+i*2]>1){valid=false;break;}bytes[i]=p[9+i*2]*128+p[10+i*2];}if(!valid)break;}
      else if(p[1]==77||p[1]==78){if(n!=7||p[2]>15)break;offset=number(p+2,5);}
      else if(p[1]==75&&n==3){if(p[2]!=1)break;offset=1;}
      else if(n!=2)break;
#if defined(ARDUINO_ARCH_RP2040)
      if(p[1]==78){if(!AudioUpdate::checkWavetable(offset,AudioUpdateProtocol::TableCheck::Durable))break;result=offset;}
      else if(!AudioUpdate::wavetableAsset(p[1]-33,offset,crc,bytes,count,result))break;
#else
      break;
#endif
      uint8_t reply[6]={17};encode(reply+1,result,5);response(0x4d,transaction,reply,sizeof(reply));return;
    }
    case 71:{ // Staged save session: 1 holds the live sound, 0 restores it.
      if(n!=3||p[2]>1)break;if(p[2]){if(!SynthOutput::beginPresetStaging())break;}else SynthOutput::endPresetStaging();
      uint8_t reply[2]={17,uint8_t(SynthOutput::presetStaging())};response(0x4c,transaction,reply,2);return;
    }
    case 72:{ // Staged sample frames, written straight into the file: offset, count, values.
      if(n<7||!p[5]||p[5]>64||n!=6+p[5]*3u)break;int16_t values[64];
      for(unsigned i=0;i<p[5];++i){const auto v=number(p+6+i*3,3);if(v>65535){nack(requestType,transaction,3);return;}values[i]=int16_t(int32_t(v)-32768);}
      accepted=SynthOutput::writeStagedPcm(number(p+2,3),values,p[5]);break;
    }
    case 70:{ // Shared favorites, two entries per reply: slot, medium, engine, name.
      if(n!=4||p[2]>=SynthOutput::kPresetFavorites||!p[3]||p[3]>2)break;auto& reply=work<Reply<3+2*156>>().bytes;reply[0]=17;reply[1]=uint8_t(SynthOutput::presetFavoriteCount());reply[2]=p[2];unsigned at=3;
      for(unsigned i=p[2];i<p[2]+p[3];++i){const auto f=SynthOutput::presetFavorite(i);encode(reply+at,f.slot,2);reply[at+2]=f.medium;reply[at+3]=f.engine;for(unsigned c=0;c<76;++c){const uint8_t v=f.name[c];reply[at+4+c*2]=v>>7;reply[at+5+c*2]=v&127;}at+=156;}
      response(0x4b,transaction,reply,at);return;
    }
    case 59:{
      if(n!=4||number(p+2,2)>=PresetCatalog::kCapacity)break;const auto id=number(p+2,2);const auto label=SynthOutput::presetLabel(id);auto& reply=work<Reply<259>>().bytes;reply[0]=17;encode(reply+1,id,2);for(unsigned i=0;i<sizeof(label);++i){const auto v=reinterpret_cast<const uint8_t*>(&label)[i];reply[3+i*2]=v>>7;reply[4+i*2]=v&127;}response(0x44,transaction,reply,sizeof(reply));return;
    }
    case 60:{
      if(n!=4||p[2]>=PresetCatalog::kFolders||!p[3]||p[3]>4||p[3]>PresetCatalog::kFolders-p[2])break;auto& reply=work<Reply<387>>().bytes;reply[0]=17;reply[1]=p[2];reply[2]=p[3];for(unsigned row=0;row<p[3];++row){const auto folder=SynthOutput::presetFolder(p[2]+row);for(unsigned i=0;i<sizeof(folder);++i){const auto v=reinterpret_cast<const uint8_t*>(&folder)[i];reply[3+row*96+i*2]=v>>7;reply[4+row*96+i*2]=v&127;}}response(0x46,transaction,reply,3+p[3]*96);return;
    }
    case 56:{
      // What Poly notes glide from follows only when it is set.
      if(n!=2){if((n!=6&&n!=7)||number(p+3,3)>5000||!SynthOutput::configureMono({p[2],n==7?p[6]:uint8_t(0),uint16_t(number(p+3,3))}))break;}
      const auto config=SynthOutput::monoState();uint8_t reply[6]={17,config.flags};encode(reply+2,config.glideMs,3);reply[5]=config.poly;response(0x42,transaction,reply,config.poly?6:5);return;
    }
    case 52:{
      if(n!=2)break; // Pedal settings and joystick ownership belong to the device menu.
      const auto& state=PerformanceControls::state();uint8_t reply[25]={17,uint8_t(DeviceMenu::playMode()),uint8_t(state.config.pedal),uint8_t(state.config.invert)};
      encode(reply+4,state.config.minimum,3);encode(reply+7,state.config.maximum,3);encode(reply+10,state.tip,3);encode(reply+13,state.ring,3);reply[16]=state.valid;reply[17]=state.sustain;reply[18]=state.armed;encode(reply+19,state.expression,3);encode(reply+22,int(state.modulation)+32767,3);response(0x40,transaction,reply,sizeof(reply));return;
    }
    case 53:case 54:case 55:{
      struct Controllers {int32_t values[66];uint8_t reply[199];};
      if(p[1]==53){if(n!=200)break;auto& values=work<Controllers>().values;for(unsigned i=0;i<66;++i)values[i]=int32_t(number(p+2+i*3,3))-65536;if(!SynthOutput::applyControllerRoutes(values))break;}
      else if(p[1]==54){if(n!=7||!SynthOutput::setControllerRoute(p[2],p[3],int32_t(number(p+4,3))-65536))break;}
      else if(n!=2)break;
      auto& [values,reply]=work<Controllers>();SynthOutput::controllerState(values);reply[0]=17;for(unsigned i=0;i<66;++i)encode(reply+1+i*3,values[i]+65536,3);response(0x41,transaction,reply,sizeof(reply));return;
    }
    case 64:{
      if(n!=5||p[4]>1)break;const unsigned index=number(p+2,2);if(index>=2*SamplerLibrary::kFlashSource||index%SamplerLibrary::kFlashSource>=SamplerLibrary::kDirectory+32||index%4)break;
      struct Page {uint8_t bytes[144],reply[292];};auto& [bytes,reply]=work<Page>();reply[0]=17;reply[1]=p[2];reply[2]=p[3];reply[3]=4;const bool force=p[4]||index>=SamplerLibrary::kFlashSource;
      const auto& cache=index>=SamplerLibrary::kDirectory?SamplerLibrary::directory():SamplerLibrary::catalog();
      if(force||(index<SamplerLibrary::kDirectory&&cache.base!=index/32*32)||!cache.page(index%32,bytes)){
        if(SynthOutput::pending()||Calibration::summary().active||SamplerLibrary::busy())break;
#if defined(ARDUINO_ARCH_RP2040)
        if(!AudioUpdate::readSamplerCatalog(index,bytes))break;
#endif
      }
      for(unsigned i=0;i<144;++i){reply[4+i*2]=bytes[i]>>7;reply[5+i*2]=bytes[i]&127;}response(0x48,transaction,reply,sizeof(reply));return;
    }
    case 69:{
      if(SynthOutput::pending()||Calibration::summary().active||n<3||p[2]>1)break;
      if(p[2]){
        if(n!=259&&(n!=261||number(p+259,2)!=SamplerLibrary::selected()))break;
      }else if(n!=3&&(n!=6||SynthOutput::samplerStatus().phase!=2||
         number(p+3,3)!=SynthOutput::samplerSession()))break;
      struct Settings {uint8_t header[128],reply[257];};auto& [header,reply]=work<Settings>();if(p[2]){bool valid=true;for(unsigned i=0;i<128;++i){if(p[3+i*2]>1){valid=false;break;}header[i]=(p[3+i*2]<<7)|p[4+i*2];}if(!valid)break;}
#if defined(ARDUINO_ARCH_RP2040)
      if(SynthOutput::active()?p[2]||!SynthOutput::liveSamplerSettings(header):!AudioUpdate::samplerSettings(header,p[2]))break;
#endif
      reply[0]=17;for(unsigned i=0;i<128;++i){reply[1+i*2]=header[i]>>7;reply[2+i*2]=header[i]&127;}response(0x4a,transaction,reply,sizeof(reply));return;
    }
    case 65:case 66:case 67:{
      if(SynthOutput::active()||SynthOutput::pending()||Calibration::summary().active)break;
      uint32_t offset=0,checksum=0,received=0;auto& data=work<Reply<256>>().bytes;unsigned count=0,operation=14;
      if(p[1]==65){if(n<15||p[2]>3||!p[3]||p[3]>64||!p[4]||p[4]>64||n!=15+p[3]+p[4])break;const unsigned at=5+p[3]+p[4];if(p[at]>15||p[at+5]>15)break;operation=34;count=3+p[3]+p[4];memcpy(data,p+2,count);offset=number(p+at,5);checksum=number(p+at+5,5);}
      else if(p[1]==66&&n>2&&p[2]==16){operation=13;if(!compactChunk(p,n,offset,data,count))break;}
      else if(p[1]==66){if(n<9||p[2]>15)break;operation=13;offset=number(p+2,5);count=number(p+7,2);if(!count||count>176||n!=9+2*count)break;bool valid=true;for(unsigned i=0;i<count;++i){if(p[9+2*i]>1){valid=false;break;}data[i]=(p[9+2*i]<<7)|p[10+2*i];}if(!valid)break;}
      else if(n!=2)break;
#if defined(ARDUINO_ARCH_RP2040)
      if(!AudioUpdate::samplerAsset(operation,offset,checksum,data,count,received))break;
      if(p[1]==67)SamplerLibrary::invalidate();
#endif
      uint8_t reply[6]={17};encode(reply+1,received,5);response(0x49,transaction,reply,sizeof(reply));return;
    }
    case 68:{
      if(n<7||(p[2]>2&&(p[2]<4||p[2]>6))||SynthOutput::active()||SynthOutput::pending()||MidiOutput::anyHeld()||Calibration::summary().active)break;
      unsigned size=4;bool valid=true;for(unsigned i=0;i<4;++i){if(p[3+i]>64)valid=false;size+=p[3+i];}if(!valid||n!=size+3)break;uint32_t result=0;
#if defined(ARDUINO_ARCH_RP2040)
      if(!AudioUpdate::samplerAsset(35,p[2]%4,p[2]/4,p+3,size,result))break;SamplerLibrary::invalidate();
#endif
      uint8_t reply[6]={17};response(0x49,transaction,reply,sizeof(reply));return;
    }
    case 63:{
      if(n!=2&&(n!=3||p[2]<1||p[2]>2))break;
      const auto s=SynthOutput::samplerStatus();uint8_t reply[23]={17,s.phase,s.voices};reply[17]=s.streaming?1:0;
      encode(reply+3,s.ready,2);encode(reply+5,s.total,2);encode(reply+7,s.loadedBytes,5);encode(reply+12,s.totalBytes,5);
      encode(reply+18,SamplerLibrary::selected(),2);encode(reply+20,SynthOutput::samplerSession(),3);
      response(0x47,transaction,reply,n==2?18:p[2]==1?20:23);return;
    }
    case 51:{
      const unsigned source=n==4?number(p+2,2):~0u;
      if(!SamplerLibrary::validSource(source)||SynthOutput::pending()||Calibration::summary().active)break;
      SynthOutput::stop();
#if defined(ARDUINO_ARCH_RP2040)
      accepted=AudioUpdate::samplerInstrument(source);
#endif
      break;
    }
    case 47:case 48:case 49:case 50: {
      if(SynthOutput::active()||SynthOutput::pending()||Calibration::summary().active)break;
      uint32_t offset=0,checksum=0,received=0;uint8_t data[256];unsigned count=0;
      if(p[1]==47){if((n!=12&&n!=13)||p[2]>15||p[7]>15||(n==13&&p[12]>1))break;offset=number(p+2,5);checksum=number(p+7,5);data[0]=n==13?p[12]:0;count=1;}
      else if(p[1]==48&&n>2&&p[2]==16){if(!compactChunk(p,n,offset,data,count))break;}
      else if(p[1]==48){if(n<9||p[2]>15)break;offset=number(p+2,5);count=number(p+7,2);if(!count||count>256||n!=9+2*count)break;bool valid=true;for(unsigned i=0;i<count;++i){if(p[9+2*i]>1){valid=false;break;}data[i]=(p[9+2*i]<<7)|p[10+2*i];}if(!valid)break;}
      else if(n!=2)break;
#if defined(ARDUINO_ARCH_RP2040)
      accepted=AudioUpdate::samplerAsset(p[1]-35,offset,checksum,data,count,received);
#endif
      break;
    }
    case 30: case 31: case 32: case 33: case 34: case 35: {
      // The Wavetable patch. Ops 33-35 take an optional trailing engine byte,
      // which must name it.
      const unsigned tag=p[1]==33?6:p[1]==34?8:p[1]==35?11:n;if(n==tag+1&&p[tag]!=WavetableSynth::kEngine)break;
      if(p[1]==30){if((n!=3&&n!=6)||!SynthOutput::advancedBegin(p[2],n==6?number(p+3,3):p[2]==WavetableSynth::kEngine?WavetableSynth::kLegacyWords:0))break;}
      else if(p[1]==31){if(n<6||p[5]>64||n!=6+3*p[5])break;uint32_t words[64];for(unsigned i=0;i<p[5];++i)words[i]=number(p+6+3*i,3);if(!SynthOutput::advancedWrite(number(p+2,3),words,p[5]))break;}
      else if(p[1]==32||p[1]==34||p[1]==35){
        // Wavetable changes over the DSP budget answer with the budget code.
        SynthOutput::takeBudgetRejection();
        const bool ok=p[1]==32?n==2&&SynthOutput::advancedCommit():p[1]==34?(n==8||n==9)&&SynthOutput::advancedEdit(number(p+2,3),number(p+5,3)):
          (n==11||n==12)&&number(p+5,3)<WavetableSynth::kRouteKeyEnd&&SynthOutput::advancedRoute(number(p+2,3),number(p+5,3),int32_t(number(p+8,3))-65536);
        if(!ok){if(SynthOutput::takeBudgetRejection()){nack(requestType,transaction,9);return;}break;}
      }
      else if((n!=6&&n!=7)||!p[5]||p[5]>64||number(p+2,3)+p[5]>WavetableSynth::kWords)break;
      const unsigned at=p[1]==33?number(p+2,3):0,count=p[1]==33?p[5]:0;
      // A read returns the held Wavetable patch, whichever engine is selected.
      const unsigned engine=p[1]==33?WavetableSynth::kEngine:SynthOutput::engineState();const bool table=engine==WavetableSynth::kEngine;
      uint8_t reply[11+64*3]={17,uint8_t(engine),uint8_t(SynthOutput::active()?1:0),uint8_t(SynthOutput::advancedBusy())};
      encode(reply+4,at,3);reply[7]=count;reply[8]=table?WavetableSynth::kSchema:2; // Layout schema revision
      // The sound's own words: a table or attack it plays without is still named.
      for(unsigned i=0;i<count;++i)encode(reply+9+3*i,SynthOutput::storedWord(at+i),3);
      const unsigned size=9+3*count;
      if(table)encode(reply+size,SynthOutput::wavetableWordCount(),2);
      response(0x3d,transaction,reply,size+(table?2:0));return;
    }
    case 28: {
      if(p[0]!=17 || n!=2 || SynthOutput::active() || SynthOutput::pending() || Calibration::summary().active)break; // Explicit: keys may be held.
#if defined(ARDUINO_ARCH_RP2040)
      const uint32_t started=time_us_32();
#endif
      accepted=SynthOutput::saveStartup(ThresholdStrike::soundConfig());
#if defined(ARDUINO_ARCH_RP2040)
      ConsoleOutput::stream().print("synth,startup_save=");ConsoleOutput::stream().print(accepted?"ok":"failed");ConsoleOutput::stream().print(",maintenance_us=");ConsoleOutput::stream().println(time_us_32()-started);
#endif
      break;
    }
    case 20: case 21: case 22: case 23: case 24: case 25: case 26: case 27: case 81: {
      if(p[1]==20){if(n!=2)break;}
      else if(p[1]==81){if(n!=2)break;SynthOutput::sampleCancel();}
      else if(p[1]==21){if((n!=10&&n!=11)||(n==11&&p[10]>1)||p[5]>15||(MidiOutput::anyHeld()&&!SynthOutput::presetEditing())||!SynthOutput::sampleBegin(number(p+2,3),number(p+5,5),n==11?p[10]:0))break;}
      else if(p[1]==22&&n>2&&p[2]==16){uint8_t bytes[256];uint32_t offset=0;unsigned count=0;int16_t values[128];if(!compactChunk(p,n,offset,bytes,count)||(offset&1)||(count&1))break;memcpy(values,bytes,count);if(!SynthOutput::sampleWrite(offset/2,values,count/2))break;}
      else if(p[1]==22){if(n<6||n!=6+3*p[5]||p[5]>SampleProtocol::kChunk)break;int16_t values[SampleProtocol::kChunk];bool valid=true;for(unsigned i=0;i<p[5];++i){unsigned value=number(p+6+3*i,3);if(value>65535)valid=false;values[i]=int16_t(int32_t(value)-32768);}if(!valid||!SynthOutput::sampleWrite(number(p+2,3),values,p[5]))break;}
      else if(p[1]==23){if(n!=2||!SynthOutput::sampleCommit())break;}
      else if(p[1]==24){if(n!=9||p[2]>1||number(p+3,3)>65535||number(p+6,3)>65535||!SynthOutput::sampleConfigure(p[2],number(p+3,3),number(p+6,3)))break;}
      else if(p[1]==27){if(n!=12||number(p+3,3)>65535||number(p+6,3)>65535||number(p+9,3)>65535||!SynthOutput::sampleLoopConfigure({uint16_t(number(p+3,3)),uint16_t(number(p+6,3)),uint16_t(number(p+9,3)),p[2]}))break;}
      else if(p[1]==25){if(n!=2||MidiOutput::anyHeld()||!SynthOutput::samplePreview())break;}
      else {if(n!=6||!p[5]||p[5]>SampleProtocol::kChunk)break;int16_t values[SampleProtocol::kChunk];if(!SynthOutput::sampleRead(number(p+2,3),values,p[5]))break;uint8_t reply[2+3*SampleProtocol::kChunk]={p[0],p[5]};for(unsigned i=0;i<p[5];++i)encode(reply+2+3*i,uint16_t(int32_t(values[i])+32768),3);response(0x3c,transaction,reply,2+3*p[5]);return;}
      const auto sample=SynthOutput::sampleState();uint8_t reply[27]={p[0],uint8_t(sample.enabled)};encode(reply+2,sample.gain,3);encode(reply+5,sample.length,3);reply[8]=sample.uploading||!sample.ready;encode(reply+9,sample.crc,5);encode(reply+14,sample.direct,3);reply[17]=sample.loop.mode;encode(reply+18,sample.loop.start,3);encode(reply+21,sample.loop.end,3);encode(reply+24,sample.loop.crossfade,3);response(0x3b,transaction,reply,sizeof(reply));return;
    }
    default: break;
  }
  if (!accepted) { nack(requestType, transaction, 13); return; }
  if(p[1])LedPower::idle.activity(millis());
  struct Status {PhysicalModel model;uint8_t state[7 + MusicalSpi::kPhysicalParameters * 12];};
  auto& [model, state] = work<Status>();
  state[0] = p[0];
  state[1] = uint8_t((SynthOutput::pending()||(SynthOutput::active()&&!SynthOutput::playable())) ? 2 : SynthOutput::active() ? 1 : 0);
  state[2] = uint8_t(SynthOutput::selectedInstrument());
  encode(state + 3, uint32_t(SynthOutput::bendSemitones() * 65536 + 131072), 3);
  auto& [depths, values] = model; SynthOutput::modelState(values, depths);
  for (unsigned i = 0; i < MusicalSpi::kPhysicalParameters; ++i) encode(state + 6 + i * 3, values[i], 3);
  for (unsigned i = 0; i < MusicalSpi::kPhysicalParameters * 3; ++i) encode(state + 6 + MusicalSpi::kPhysicalParameters * 3 + i * 3, depths[i] + 65536, 3);
  state[sizeof(state) - 1] = uint8_t(ThresholdStrike::engineChoice().sound);
  response(0x35, transaction, state, sizeof(state));
}
// Sketchbook requests. Ids use three seven-bit bytes.
void sketchText(uint8_t* out,unsigned& at,const char* text,unsigned limit){
 unsigned n=0;while(n<limit&&text[n])++n;out[at++]=uint8_t(n);for(unsigned i=0;i<n;++i)out[at++]=uint8_t(text[i])&127;
}
// Profile requests: 0 what every place
// has in common, 1 one place, 2 a new name. Saving and loading are the player's,
// on the board.
void profileRequest(uint16_t transaction,const uint8_t* p,unsigned n){
 constexpr uint8_t kRequest=0x5c,kResponse=0x5d;
 if(!n){nack(kRequest,transaction,3);return;}
 // Off the stack: a rename reaches a flash write below this frame.
 auto& reply=work<Reply<128>>().bytes;unsigned at=0;reply[at++]=p[0];
 if(p[0]==0){
  if(n!=1){nack(kRequest,transaction,3);return;}
  reply[at++]=uint8_t(Profiles::kCount);reply[at++]=uint8_t(Profiles::current());encode(reply+at,Profiles::revision()&0x0fffffff,4);at+=4;
 }else if(p[0]==1||p[0]==2){
  if(n<2||p[1]>=Profiles::kCount||(p[0]==1?n!=2:n<3||n!=3u+p[2]||p[2]>=Profiles::kNameBytes)){nack(kRequest,transaction,3);return;}
  if(!Profiles::info(p[1]).used&&p[0]==2){nack(kRequest,transaction,0x0b);return;}
  if(p[0]==2){
   char name[Profiles::kNameBytes]={};memcpy(name,p+3,p[2]);
   if(!Profiles::validName(name)){nack(kRequest,transaction,13);return;}
   if(*Profiles::rename(p[1],name)){nack(kRequest,transaction,8);return;}
  }
  const auto& i=Profiles::info(p[1]);reply[at++]=p[1];reply[at++]=i.used;
  sketchText(reply,at,i.name,Profiles::kNameBytes-1);
  for(const char* text:{i.sound,i.tuning,i.layout,i.scale})sketchText(reply,at,text,Profiles::kTextBytes-1);
 }else{nack(kRequest,transaction,2);return;}
 response(kResponse,transaction,reply,at);
}
void sketchRequest(uint16_t transaction,const uint8_t* p,unsigned n){
 constexpr uint8_t kRequest=0x58,kResponse=0x59,kMissing=0x0b;
 if(!n){nack(kRequest,transaction,3);return;}
 // Off the stack: rename can reach a flash write below this frame.
 auto& reply=work<Reply<400>>().bytes;unsigned at=0;reply[at++]=p[0];
 const auto idAt=[&](unsigned offset){return uint16_t(number(p+offset,3));};
 const auto stored=[&](uint16_t id){Sketchbook::Info info;const int i=Sketchbook::indexOf(id);return i>=0&&Sketchbook::info(unsigned(i),info)&&!info.pending;};
 switch(p[0]){
  case 0:{
   if(n!=1&&(n!=2||p[1]!=1)){nack(kRequest,transaction,3);return;}
   reply[at++]=uint8_t(Sketchbook::count());reply[at++]=uint8_t(SketchbookCore::kMaxIdeas);
   reply[at++]=uint8_t((Sketchbook::ready()?1:0)|(Sketchbook::playingId()?2:0)|(Sketchbook::looping()?4:0)|(Sketchbook::writable()?8:0)|(Sketchbook::loading()?16:0));
   encode(reply+at,Sketchbook::playingId(),3);at+=3;
   encode(reply+at,Sketchbook::words(0).count,2);at+=2;encode(reply+at,Sketchbook::words(1).count,2);at+=2;
   encode(reply+at,std::min<uint32_t>(Sketchbook::freeKiB(),(1u<<21)-1),3);at+=3;
   encode(reply+at,Sketchbook::position(),4);at+=4;
   if(n==2){encode(reply+at,Sketchbook::revision()&0x0fffffff,4);at+=4;}
   break;}
  case 11:
  case 1:{
   const bool withRoll=p[0]==11;
   if(n!=(withRoll?6u:2u)){nack(kRequest,transaction,3);return;}
   if(!Sketchbook::ready()||(withRoll&&number(p+2,4)!=(Sketchbook::revision()&0x0fffffff))){
     nack(kRequest,transaction,8);return;
   }
   const unsigned total=Sketchbook::count(),first=p[1];
   reply[at++]=uint8_t(total);reply[at++]=uint8_t(first);const unsigned countAt=at++;unsigned k=0;
   for(unsigned i=first;i<total&&k<(withRoll?1u:4u);++i,++k){
    Sketchbook::Info info;if(!Sketchbook::info(i,info))break;
    encode(reply+at,info.id,3);at+=3;encode(reply+at,info.serial&0x0fffffff,4);at+=4;encode(reply+at,info.durationMs&0x0fffffff,4);at+=4;
    encode(reply+at,info.events,2);at+=2;reply[at++]=info.instrument&127;reply[at++]=info.pending?1:0;
    sketchText(reply,at,info.name,19);sketchText(reply,at,info.sound,19);sketchText(reply,at,info.tuning,19);
    if(withRoll){
     SketchbookCore::Roll roll{};
     Sketchbook::roll(info.id,roll);
     reply[at++]=roll.count;
     at+=pack(reinterpret_cast<const uint8_t*>(roll.notes),roll.count*sizeof(roll.notes[0]),reply+at);
    }
   }
   reply[countAt]=uint8_t(k);break;}
  case 2:{
   if(n!=7||p[6]>32){nack(kRequest,transaction,3);return;}
   const uint16_t id=idAt(1);const unsigned first=number(p+4,2);
   static SketchbookCore::Event events[32];unsigned count=0,total=0;
   if(!Sketchbook::readEvents(id,first,events,p[6],count,total)){nack(kRequest,transaction,kMissing);return;}
   encode(reply+at,id,3);at+=3;encode(reply+at,first,2);at+=2;encode(reply+at,total,2);at+=2;reply[at++]=uint8_t(count);
   at+=pack(reinterpret_cast<const uint8_t*>(events),count*sizeof(SketchbookCore::Event),reply+at);
   break;}
  case 3:{
   if(n<5||n!=5+p[4]||p[4]>=SketchbookCore::kNameBytes){nack(kRequest,transaction,3);return;}
   const uint16_t id=idAt(1);char name[SketchbookCore::kNameBytes]={};memcpy(name,p+5,p[4]);
   if(Sketchbook::indexOf(id)<0){nack(kRequest,transaction,kMissing);return;}
   if(stored(id)&&!Sketchbook::writable()){nack(kRequest,transaction,8);return;}
   if(!Sketchbook::rename(id,name)){nack(kRequest,transaction,13);return;}
   encode(reply+at,id,3);at+=3;break;}
  case 4:{
   if(n!=4){nack(kRequest,transaction,3);return;}
   const uint16_t id=idAt(1);
   if(Sketchbook::indexOf(id)<0){nack(kRequest,transaction,kMissing);return;}
   if(stored(id)&&!Sketchbook::writable()){nack(kRequest,transaction,8);return;}
   if(!Sketchbook::remove(id)){nack(kRequest,transaction,13);return;}
   encode(reply+at,id,3);at+=3;break;}
  case 5:{
   if(n!=5){nack(kRequest,transaction,3);return;}
   const uint16_t id=idAt(1);
   if(!Sketchbook::play(id,p[4]&1)){nack(kRequest,transaction,kMissing);return;}
   LedPower::idle.activity(millis());encode(reply+at,id,3);at+=3;break;}
  case 6:Sketchbook::stop();break;
  case 7:{
   if(n!=4||p[1]>1){nack(kRequest,transaction,3);return;}
   const auto& list=Sketchbook::words(p[1]);const unsigned first=number(p+2,2);
   reply[at++]=p[1];encode(reply+at,list.count,2);at+=2;encode(reply+at,first,2);at+=2;
   char* text=reinterpret_cast<char*>(reply+at+3);
   const unsigned length=SketchbookCore::formatWords(list,text,sizeof(reply)-at-3,first,40);
   unsigned words=0;for(unsigned i=0;i<length;++i)words+=text[i]==' ';if(length)++words;
   reply[at++]=uint8_t(words);encode(reply+at,length,2);at+=2+length;
   break;}
  case 8:
   if(n!=1){nack(kRequest,transaction,3);return;}
   if(!Sketchbook::beginWords()){nack(kRequest,transaction,9);return;}
   break;
  case 9:{
   if(n<2||p[1]>1){nack(kRequest,transaction,3);return;}
   if(!Sketchbook::addWords(p[1],reinterpret_cast<const char*>(p+2),n-2)){nack(kRequest,transaction,13);return;}
   reply[at++]=p[1];break;}
  case 10:
   if(n!=1){nack(kRequest,transaction,3);return;}
   if(!Sketchbook::writable()){nack(kRequest,transaction,8);return;}
   if(!Sketchbook::commitWords()){nack(kRequest,transaction,13);return;}
   encode(reply+at,Sketchbook::words(0).count,2);at+=2;encode(reply+at,Sketchbook::words(1).count,2);at+=2;
   break;
  default:nack(kRequest,transaction,2);return;
 }
 response(kResponse,transaction,reply,at);
}
void sync(const uint8_t* bytes, unsigned size) {
  if (size < 9)
    return;
  uint8_t type = bytes[5];
  uint16_t transaction = number(bytes + 6, 2);
  const uint8_t* p = bytes + 8;
  unsigned n = size - 9;
  if (bytes[3] != 1 || bytes[4] != 0) {
    nack(type, transaction, 1);
    return;
  }
  // Manual coaching: where the menu is. Read-only, answered whatever else is running.
  if(type==0x5a){
    if(n){nack(type,transaction,3);return;}
    MenuWhere::Report where;DeviceMenu::where(where);
    uint8_t payload[MenuWhere::kBytes];response(0x5b,transaction,payload,MenuWhere::encode(where,payload));return;
  }
  // Sync's update prompt. Firmware up to 1.0.5 answers this with "unknown message".
  if(type==0x60){
    if(n){nack(type,transaction,3);return;}
    static_assert(sizeof(kFirmwareVersion)<=32,"Sync shows at most 31 characters");
    response(0x61,transaction,reinterpret_cast<const uint8_t*>(kFirmwareVersion),sizeof(kFirmwareVersion)-1);return;
  }
  // Which of Sync's factory sound sets this board has been offered: read, or
  // remembered with the other preferences. Firmware up to 1.0.6 refuses it.
  if(type==0x62){
    if(n>1){nack(type,transaction,3);return;}
    if(n)UserSettings::set(&UserSettings::Values::factorySounds,p[0]);
    response(0x63,transaction,&UserSettings::get().factorySounds,1);return;
  }
  if(DeviceCalibration::active()&&type!=1&&type!=0x20){nack(type,transaction,8);return;}
  if(type==0x34&&((transfer&&objectType>=12)||settingsSaveRequested)&&n>=2&&p[1]!=0&&p[1]!=2){nack(type,transaction,8);return;}
  if (type == 0x34) { synthRequest(transaction, p, n); return; }
  if (type == 0x58) { sketchRequest(transaction, p, n); return; }
  if (type == 0x5c) { profileRequest(transaction, p, n); return; }
  if (type == 0x32) {
    CalibrationLab::request(transaction, p, n, !sessionToken && !batch && !transfer && !resolving && !reading.phase && !contentLoading && !contentRequest && !settingsSaveRequested);
    return;
  }
  if (CalibrationLab::active() && type != 1 && type != 0x20) {
    nack(type, transaction, 8);
    return;
  }
  if (resolving || contentLoading || contentRequest || settingsSaveRequested) {
    nack(type, transaction, 8);
    return;
  }
  lastActivity = millis();
  switch (type) {
    case 0x30: {
      if (n != 1 || p[0] > 2) {
        nack(type, transaction, 3);
        return;
      }
      if (sessionToken || batch || transfer || MidiOutput::anyHeld()) {
        nack(type, transaction, 8);
        return;
      }
      if (p[0] == 1) {
        HallScanFrame frame;
        if (!HallScannerRuntime::copyLatestFrame(frame) || !Calibration::start(frame)) {
          nack(type, transaction, 8);
          return;
        }
      }
      if (p[0] == 2 && !Calibration::finish()) {
        nack(type, transaction, 13);
        return;
      }
      const auto summary = Calibration::summary();
      uint8_t status = summary.active ? (strcmp(Calibration::statusText(), "rest") == 0 ? 1 : 2)
                       : summary.calibrated ? 3
                                            : 0;
      uint8_t state[5] = {status};
      encode(state + 1, summary.valid_keys, 2);
      encode(state + 3, 133, 2);
      response(0x31, transaction, state, 5);
      return;
    }
    case 1: {
      if (n != 6) {
        nack(type, transaction, 3);
        return;
      }
      if (number(p, 2) < 74 || (number(p + 2, 4) & ~capabilities)) {
        nack(type, transaction, 1);
        return;
      }
      uint8_t hello[22] = {1, 0};
      encode(hello + 2, 74, 2);
      encode(hello + 4, capabilities, 4);
      encode(hello + 8, ContentLibrary::kBundleBytes, 4);
      hello[17]=64;hello[18]=32;hello[19]=64;hello[20]=32;
      hello[21] = 0x20;  // Advanced main, no synth schema
      response(2, transaction, hello, 22);
      BoardBringup::requestScannerStart();
      return;
    }
    case 6: {
      if(!reading.phase||reading.phase==1||transaction!=reading.transaction||n!=6||p[1]){nack(type,transaction,7);return;}
      const unsigned expected=reading.phase==2?(reading.wide?0x53:0x23):reading.phase==3?0x25:0x26;
      if(p[0]!=expected||number(p+2,3)!=reading.chunk){nack(type,transaction,7);return;}
      if(reading.phase==4)reading={};else sendReadPart();return;
    }
    case 0x52:
    case 0x22: {
      const unsigned width=type==0x52?3:2;
      if(n!=width+2||p[width+1]||number(p+1,width)>65535||transfer||batch||sessionToken||reading.phase){nack(type,transaction,8);return;}
      reading={};reading.wide=width==3;if(!ContentLibrary::lookup(p[0],number(p+1,width),reading.record)){nack(type,transaction,11);return;}
      reading.transaction=transaction;reading.id=1;reading.phase=1;return;
    }
    case 0x54:
    case 0x29: {
      const unsigned width=type==0x54?3:2;
      if(n!=width+2||p[0]!=3||p[width+1]||number(p+1,width)>65535){nack(type,transaction,3);return;}
      if(!storageFree()||transfer||batch||reading.phase){nack(type,transaction,8);return;}
      ContentLibrary::Record root;const auto handle=number(p+1,width);
      if(!ContentLibrary::lookup(3,handle,root)||!ContentLibrary::erase(handle)){nack(type,transaction,11);return;}
      if(!memcmp(root.id,active.tuningId(),16)){
        contentRequest=contentStartup=true;contentAckType=type;contentAckTransaction=transaction;
      }else ack(type,transaction);
      return;
    }
    case 0x50:
    case 0x20: {
      if(n<5||p[4]>19||n<5u+p[4]||!p[3]){nack(type,transaction,3);return;}
      const unsigned width=type==0x50?3:2,tail=n-5-p[4];if(tail!=0&&tail!=width&&tail!=2*width){nack(type,transaction,3);return;}
      if(transfer||reading.phase){nack(type,transaction,8);return;}
      char folder[20]={};memcpy(folder,p+5,p[4]);
      const int tuning=tail>=width?int(number(p+5+p[4],width)):-1,layout=tail==2*width?int(number(p+5+p[4]+width,width)):-1;
      if(tuning>65535||layout>65535){nack(type,transaction,3);return;}
      const unsigned total=ContentLibrary::count(p[0],tuning,layout,folder,width==3?256:64),page=number(p+1,2),size=width==3?std::min(4u,unsigned(p[3])):1;
      const unsigned pages=total?(total+size-1)/size:1;if(page>=pages){nack(type,transaction,3);return;}
      uint8_t reply[300]={p[0]};encode(reply+1,page,2);encode(reply+3,pages,2);unsigned used=6;
      for(unsigned at=page*size;at<total&&at<(page+1)*size;++at){ContentLibrary::Record record;
       if(!ContentLibrary::item(p[0],at,record,tuning,layout,folder,width==3?256:64)){nack(type,transaction,11);return;}
       ++reply[5];reply[used++]=record.type;encode(reply+used,record.handle,width);used+=width;
       reply[used++]=ContentLibrary::readOnly(record.handle)?3:1;reply[used++]=2;reply[used++]=0;
       uint8_t id[19];const unsigned packed=pack(record.id,16,id);reply[used++]=packed;memcpy(reply+used,id,packed);used+=packed;
       unsigned len=strlen(record.folder);reply[used++]=len;memcpy(reply+used,record.folder,len);used+=len;
       len=strlen(record.name);reply[used++]=len;memcpy(reply+used,record.name,len);used+=len;
      }
      response(width==3?0x51:0x21,transaction,reply,used);return;
    }
    case 0x2c:
      if (n || batch || transfer || reading.phase || sessionToken) {
        nack(type, transaction, 8);
        return;
      }
      staging = active;
      batch = true;
      previewObjects = 0;
      ack(type, transaction);
      return;
    case 0x2d:
      if (n || !batch || transfer) {
        nack(type, transaction, 3);
        return;
      }
      if ((previewObjects & 0x438) != 0x438 || !staging.compatible()) {
        nack(type, transaction, 13);
        abandonPreview();
        return;
      }
      resolving = true;
      nextKey = 0;
      commitTransaction = transaction;
      return;
    case 0x2e:
      if (n) {
        nack(type, transaction, 3);
        return;
      }
      abandonPreview();
      ack(type, transaction);
      return;
    case 0x24: {
      if (n != 19) {
        nack(type, transaction, 3);
        return;
      }
      if (transfer || sessionToken || reading.phase) {
        nack(type, transaction, 8);
        return;
      }
      if (p[0] != 3 && p[0] != 4 && p[0] != 5 && p[0] != 6 && p[0] != 10 && p[0]!=12 && p[0]!=13) {
        nack(type, transaction, 4);
        return;
      }
      if (p[5] != (p[0]>=12?1:2) || p[6] != 0) {
        nack(type, transaction, 12);
        return;
      }
      if (p[18] != (p[0]>=12?2:1) || (p[0]>=12&&batch)) {
        nack(type, transaction, 10);
        return;
      }
      if(p[0]>=12&&!storageFree()){nack(type,transaction,8);return;}
      unsigned length = number(p + 7, 4), raw = number(p + 16, 2);
      if (length < 8 || length > (p[0]==12?ContentLibrary::kBundleBytes:objectCapacity) || raw != 64 || p[11] > 15 || !number(p + 3, 2)) {
        nack(type, transaction, 3);
        return;
      }
      if(p[0]==12&&!ContentLibrary::beginWrite(length)){nack(type,transaction,9);return;}
      objectType = p[0];writeFlags=p[18];
      transferId = number(p + 3, 2);
      expectedSize = length;
      expectedCrc = number(p + 11, 5);
      rawChunkSize = raw;
      runningCrc = 0xffffffff;
      receivedSize = 0;
      chunk = 0;
      ended = false;
      transfer = true;
      if (!batch)
        staging = active;
      ack(type, transaction);
      return;
    }
    case 0x25: {
      if (!transfer || ended || n < 12 || number(p, 2) != transferId) {
        nack(type, transaction, 7);
        return;
      }
      if(objectType>=12&&!storageFree()){nack(type,transaction,8);abandonPreview();return;}
      unsigned length = number(p + 9, 2);
      if (number(p + 2, 3) != chunk || number(p + 5, 4) != receivedSize) {
        nack(type, transaction, 7);
        return;
      }
      if (!length || length > rawChunkSize || length > expectedSize - receivedSize ||
          n != 12 + length + (length + 6) / 7) {
        nack(type, transaction, 3);
        return;
      }
      uint8_t raw[64];
      unsigned cursor = 12, count = 0, sum = 0;
      while (count < length) {
        uint8_t prefix = p[cursor++];
        unsigned group = length - count;
        if (group > 7)
          group = 7;
        if (prefix >> group) {
          nack(type, transaction, 3);
          return;
        }
        for (unsigned i = 0; i < group; ++i) {
          raw[count] = p[cursor++] | (((prefix >> i) & 1) << 7);
          sum += raw[count++];
        }
      }
      if ((sum & 127) != p[11]) {
        nack(type, transaction, 5);
        return;
      }
      if(objectType==12&&!ContentLibrary::append(raw,length)){nack(type,transaction,9);abandonPreview();return;}
      for (unsigned i = 0; i < length; ++i) {
        if(objectType!=12)object[receivedSize] = raw[i];
        ++receivedSize;
        runningCrc = crcByte(runningCrc, raw[i]);
      }
      ++chunk;
      ack(type, transaction);
      return;
    }
    case 0x26:
      if (!transfer || n != 5 || number(p, 2) != transferId || number(p + 2, 3) != chunk ||
          receivedSize != expectedSize) {
        nack(type, transaction, 7);
        return;
      }
      if ((runningCrc ^ 0xffffffffu) != expectedCrc) {
        nack(type, transaction, 6);
        abandonPreview();
        return;
      }
      ended = true;
      ack(type, transaction);
      return;
    case 0x27:
      if (!transfer || !ended || n != 12 || number(p, 2) != transferId ||
          number(p + 2, 4) != expectedSize || p[6] > 15 || number(p + 6, 5) != expectedCrc ||
          p[11] != writeFlags) {
        nack(type, transaction, 3);
        return;
      }
      if(objectType>=12){
        if(!storageFree()){nack(type,transaction,8);abandonPreview();return;}
        uint8_t saved[16];const bool ok=objectType==12?ContentLibrary::commit(saved):ContentLibrary::saveOrder(object,receivedSize);
        transfer=ended=false;if(!ok){nack(type,transaction,13);return;}if(objectType==12)UserSettings::rememberRatios(saved,0);ack(type,transaction);return;
      }
      // A rejected object abandons its whole transaction, so apply in place and
      // reset staging; nothing reads a partial preview.
      if (!staging.apply(objectType, object, receivedSize)) {
        staging = active;
        nack(type, transaction, 13);
        abandonPreview();
        return;
      }
      transfer = ended = false;
      previewObjects |= 1u << objectType;
      if (batch) {
        ack(type, transaction);
        return;
      }
      // Legacy hosts can apply one object, with the same staged map publication.
      resolving = true;
      nextKey = 0;
      commitTransaction = transaction;
      return;
    case 0x28:
      if (n != 3 || (transfer && number(p, 2) != transferId)) {
        nack(type, transaction, 3);
        return;
      }
      abandonPreview();reading={};
      ack(type, transaction);
      return;
    default:
      nack(type, transaction, type == 0x29 ? 10 : type == 0x22 ? 11 : 2);
      return;
  }
}
void message(const uint8_t* bytes, unsigned size) {
  if (size >= 3 && bytes[1] == 0x7d && bytes[2] == 0x10) {
    sync(bytes, size);
    return;
  }
  if (size == 6 && bytes[1] == 0x7e && bytes[3] == 6 && bytes[4] == 1) {
    const uint8_t identity[] = {0xf0, 0x7e, 0, 6, 2, 0x7d, 1, 0, 2, 0, 0x20, 0, 0, 0, 0xf7};
    MidiTransport::sysex(identity, sizeof(identity));
    return;
  }
  if (size < 4 || bytes[1] != 0x7d)
    return;
  if (bytes[2] == 7 && size >= 9 && bytes[3] == 2) {
    uint32_t token = number(bytes + 4, 4);
    if (!token)
      return;
    if (sessionToken == token) {
      sessionStatus(token, 1);
      return;
    }
    if (CalibrationLab::active() || sessionToken || batch || transfer || resolving || reading.phase || contentLoading || contentRequest || settingsSaveRequested || MidiOutput::anyHeld()) {
      sessionStatus(token, 2);
      return;
    }
    const auto calibration = Calibration::summary();
    if (!calibration.calibrated || calibration.active || !calibration.valid_keys) {
      sessionStatus(token, 3);
      return;
    }
    sessionToken = token;
    savedLed = LedDiagnostics::config();
    savedWebColors = LedDiagnostics::webColorsActive();
    MidiOutput::setDelegated(true);
    for (auto& color : lessonColors)
      color = {0, 0, 0};
    // Lesson lights keep the player's brightness; Sync sets only each key's level.
    LedDiagnostics::setWebColors(lessonColors,false);
    LedDiagnostics::setPowerEnabled(true);
    sessionStatus(token, 1);
    return;
  }
  if (bytes[2] == 10 && size == 8 && sessionToken && number(bytes + 3, 4) == sessionToken) {
    WebControl::stop();
    return;
  }
  if (bytes[2] == 3 && sessionToken && (size - 4) % 5 == 0) {
    for (unsigned offset = 3; offset < size - 1; offset += 5) {
      int key = HexBoardContent::hallKeyFromContent(number(bytes + offset, 2));
      if (key < 0)
        continue;
      lessonColors[key] = {uint16_t(bytes[offset + 2] * 3600u / 128u),
                           uint8_t(bytes[offset + 3] * 255u / 127u),
                           uint8_t(bytes[offset + 4] * 255u / 127u)};
    }
    LedDiagnostics::setWebColors(lessonColors,false);
  }
}
void receiveByte(uint8_t byte) {
  if (byte >= 0xf8)
    return;  // MIDI realtime may interrupt SysEx.
  if (byte == 0xf0) {
    rxSize = 0;
    receiving = true;
  } else if (byte != 0xf7 && byte & 0x80) {
    receiving = false;
    return;
  }
  if (!receiving)
    return;
  if (rxSize == frameCapacity) {
    receiving = false;
    ++errors;
    return;
  }
  rx[rxSize++] = byte;
  if (byte == 0xf7) {
    receiving = false;
    message(rx, rxSize);
  }
}
}  // namespace
namespace WebControl {
bool synthEditorAttached(){return synthEditorSeen&&uint32_t(millis()-synthEditorAt)<3000;}

void updateContentPositions();
void begin() {
  cancelContentPreview();previewPaused=previewActive=revertingPreview=false;
  active.defaults();
  staging = active;
  contentReady=false;
  ContentLibrary::begin(object);
  startupGeometry=UserSettings::get().geometry;
  if(startupGeometry.key==0xffff)startupGeometry=ContentLibrary::startupSelection();
  contentOrdinal=ContentLibrary::tuningIndex(startupGeometry.ids[0]);
  if(contentOrdinal>=ContentLibrary::count(3))contentOrdinal=0;
  contentRequest=contentStartup=openingContent=true;
  // The player's engine for every sound, if chosen; the startup sound names its own.
  ThresholdStrike::choosePlayerEngine(UserSettings::get().engine);
  startupArp=Performance::config();
  UserSettings::seedArp(startupArp);
  restorePerformanceSettings();
}
void restorePerformanceSettings(){
 auto arp=startupArp;
 const auto& saved=UserSettings::get();
 if(saved.arp[Arpeggio::Bpm10])
  for(unsigned i=0;i<Arpeggio::kWords;++i)Arpeggio::setWord(arp,i,saved.arp[i]);
 arp.values[Arpeggio::Enabled]=0;
 Performance::configure(arp);
 Performance::configureMetronome({false,saved.metronomeBeats,saved.metronomeLevel});
}
void stop() {
  if (!sessionToken)
    return;
  uint32_t token = sessionToken;
  sessionToken = 0;
  MidiOutput::setDelegated(false);
  LedDiagnostics::clearWebColors();
  LedDiagnostics::setPattern(savedLed.pattern);
  LedDiagnostics::setBrightness(savedLed.brightness);
  LedDiagnostics::setLightsOn(savedLed.power_enabled);
  if (savedWebColors)
    LedDiagnostics::setWebColors(colors);
  sessionStatus(token, 0);
}
void service() {
  uint32_t now = millis();
  if (lastService && now - lastService > maxServiceGap)
    maxServiceGap = now - lastService;
  lastService = now;
  bool connected = MidiUSB.connected();
  if (!connected && wasConnected) {
    stop();
    CalibrationLab::stop();
    abandonPreview();
    receiving = false;reading={};
    MidiOutput::panic();
    MidiTransport::discard();
  }
  wasConnected = connected;
  if(reading.phase&&now-lastActivity>15000)reading={};
  if ((transfer || batch) && now - lastActivity > 15000)
    abandonPreview();
  // Leave room for worst-case musical releases. Host traffic cannot monopolize
  // core 0 or the MIDI queue; the app drains scanner events before this call.
  if (connected) {
    // Muted asset maintenance can drain one bounded burst. Normal playing
    // retains the original four-packet admission and urgent service policy.
    const unsigned packets=!SynthOutput::active()&&int32_t(assetTrafficUntil-now)>0?32:4;
    for (unsigned i = 0; i < packets; ++i) {
      // A command can change the instrument before replying. Do not consume it
      // unless the bounded bulk queue can retain even the largest reply.
      if (!MidiTransport::canSendSysex(frameCapacity))
        break;
      uint8_t packet[4];
      if (!MidiTransport::readPacket(packet))
        break;
      // A single byte (USB MIDI code index 15): a realtime message, or one byte
      // of a SysEx that the computer chose to send alone. macOS sends the 751st
      // byte of every SysEx of 753 bytes or more this way, once, and everything
      // else three to a packet. Up to 1.0.8 these were all taken for realtime,
      // so a long frame arrived one byte short.
      if((packet[0]&15)==15){if(packet[1]>=0xf8)MidiIn::usbRealtime(packet[1]);else receiveByte(packet[1]);continue;}
      if((packet[0]&15)>=8){MidiIn::usbPacket(packet+1);continue;}  // Notes and controls.
      unsigned cin = packet[0] & 15, n = cin == 4 || cin == 7 ? 3 : cin == 6 ? 2 : cin == 5 ? 1 : 0;
      for (unsigned j = 0; j < n; ++j)
        receiveByte(packet[j + 1]);
    }
  }
  // Deferred content jobs can also finish with a reply in this service call.
  // The transport drops what no computer reads, so this never lasts a second.
  if (connected && !MidiTransport::canSendSysex(frameCapacity))
    return;
  if(settingsSaveRequested&&!(restoringDefaults&&(contentRequest||contentLoading||resolving))){
    // Explicit: the player asked for it, so held keys and arpeggiator notes do not block it.
    settingsSaveRequested=false;
#if defined(ARDUINO_ARCH_RP2040)
    const bool ok=PowerControl::saveSettings();
#else
    const bool ok=UserSettings::save();
#endif
    contentNotice=!ok?"Save failed":restoringDefaults?"Defaults restored":"Settings saved";contentNoticeUntil=now+2000;
    restoringDefaults=false;
    return;
  }
  if(reading.phase==1){
    uint8_t raw[64];unsigned n=std::min<unsigned>(64u,reading.record.length-reading.offset);
    if(ContentLibrary::read(reading.record,reading.offset,raw,n)!=n){nack(0x22,reading.transaction,11);reading={};return;}
    reading.crc=crcByte(reading.crc,raw[0]);for(unsigned i=1;i<n;++i)reading.crc=crcByte(reading.crc,raw[i]);reading.offset+=n;
    if(reading.offset==reading.record.length){const unsigned w=reading.wide?3:2;uint8_t p[20]={reading.record.type};encode(p+1,reading.record.handle,w);encode(p+1+w,reading.id,2);p[3+w]=reading.record.type==12?1:2;encode(p+5+w,reading.record.length,4);encode(p+9+w,~reading.crc,5);encode(p+14+w,64,2);response(reading.wide?0x53:0x23,reading.transaction,p,17+w);reading.offset=0;reading.phase=2;}
    return;
  }
  if(browsingPreview&&previewPaused)return;
  if(contentRequest||contentLoading){contentService();return;}
  if (resolving) {
    for (unsigned i = 0; i < 1 && nextKey < 133; ++i, ++nextKey) {
      resolved[nextKey] = staging.resolve(nextKey);
      colors[nextKey] = resolved[nextKey].color;
    }
    if (nextKey == 133) {
      if (!contentReady || memcmp(active.tuningId(), staging.tuningId(), 16) ||
          memcmp(active.layoutId(), staging.layoutId(), 16) ||
          memcmp(active.scaleId(), staging.scaleId(), 16) ||
          active.keyDegree()!=staging.keyDegree() || active.scaleLock()!=staging.scaleLock()) {
        Sketchbook::setupChanged();
      }
      // Changing the layout or scale leaves the tuning's ratios as chosen.
      const bool ratiosKept=!restoringDefaults&&contentReady&&!memcmp(active.tuningId(),staging.tuningId(),16)&&active.ratiosSize()==staging.ratiosSize()&&!memcmp(active.ratios(),staging.ratios(),active.ratiosSize());
      active = staging;contentReady=true;activeTwelveEqual=active.twelveEqual();
      // A tuning opened here plays with the player's choice for it; one sent by Sync, with its own.
      if(!ratiosKept)DynamicTuning::tuning(active.ratios(),active.ratiosSize(),localCommit?UserSettings::ratioChoice(active.tuningId()):0);
      MidiOutput::setSteps(active.divisions(),active.stepZeroNote(),active.periodCents());MidiOutput::publishMap(resolved);
      Performance::tuningPeriod(active.periodCents());
      SynthOutput::tuning(active);MidiIn::tuning(&active);
      LedDiagnostics::setWebColors(colors);
      if(contentLightRequested){LedDiagnostics::clearSamplerColors();if(UserSettings::get().lights)LedDiagnostics::setPowerEnabled(true);contentLightRequested=false;}
      if(!localCommit){MidiOutput::setEnabled(true);MidiOutput::setUsb(true);LedDiagnostics::setPowerEnabled(true);}
      resolving = false;const bool wasPreview=browsingPreview;
      previewActive=wasPreview&&!revertingPreview;if(!wasPreview)rememberSelection();
      browsingPreview=revertingPreview=recallingSetup=previewingSetup=false;
      ++applied;
      if(localCommit){if(!localAdjustment&&!wasPreview)ContentLibrary::selected(contentPlan);if(!wasPreview)rememberGeometry(openingContent);localAdjustment=false;localCommit=false;if(contentAckType){ack(contentAckType,contentAckTransaction);contentAckType=0;}}
      else {ContentLibrary::adopt(active.tuningId());ack(batch ? 0x2d : 0x27, commitTransaction);}
      openingContent=false;
      updateContentPositions();
      batch = false;
    }
  }
  if(!transfer&&!reading.phase&&!contentRequest&&!contentLoading&&!resolving){updateContentPositions();ContentLibrary::serviceBrowse();}
  CalibrationLab::service();
}
// Content selection waits for Sync work, content already in flight and either calibration tool.
static bool contentBusy(){return work()||CalibrationLab::active()||DeviceCalibration::active();}
bool restoreContent(){
 if(!contentReady||resolving||contentLoading||contentRequest)return false;
 MidiOutput::setSteps(active.divisions(),active.stepZeroNote(),active.periodCents());MidiOutput::publishMap(resolved);Performance::tuningPeriod(active.periodCents());SynthOutput::tuning(active);MidiIn::tuning(&active);
 LedDiagnostics::setWebColors(colors);return true;
}
bool startupContentPending(){return openingContent||contentRequest||contentLoading||resolving;}
namespace {
// [1] follows the audible content and keeps its saved name for the Performance screen.
struct ContentPosition {uint8_t id[16]={};unsigned ordinal=0,revision=0;char name[20]={};};ContentPosition contentPositions[3][2];
}
void updateContentPositions(){
 for(unsigned category=1;category<=3;++category)for(unsigned preview=0;preview<2;++preview){
  const auto* id=preview?(category==2?active.tuningId():category==1?active.layoutId():active.scaleId()):(category==2?selectedContent.tuning:category==1?selectedContent.layout:selectedContent.scale);
  auto& c=contentPositions[category-1][preview];if(c.revision!=ContentLibrary::revision()||memcmp(c.id,id,16)){c.ordinal=category==2?ContentLibrary::tuningIndex(id):ContentLibrary::selectedIndex(category==1?4:10,id);memcpy(c.id,id,16);c.revision=ContentLibrary::revision();
   c.name[0]=0;
   if(preview&&contentReady&&c.ordinal<contentCount(category)){
    ContentLibrary::Record record;const ContentLibrary::Record* found=nullptr;
    if(category!=2)found=ContentLibrary::selectedItem(category==1?4:10,c.ordinal);
    else if(ContentLibrary::item(3,c.ordinal,record))found=&record;
    if(found&&!memcmp(found->id,id,16)){memcpy(c.name,found->name,sizeof(c.name)-1);c.name[sizeof(c.name)-1]=0;}
   }
  }
 }
}
unsigned contentIndex(unsigned category,bool preview){const auto& c=contentPositions[category-1][preview];return c.revision==ContentLibrary::revision()?c.ordinal:contentCount(category);}
unsigned currentContentIndex(unsigned category){return contentIndex(category,false);}
const char* activeContentName(unsigned category){
 if(category<1||category>3)return "";
 const auto& c=contentPositions[category-1][1];return c.revision==ContentLibrary::revision()?c.name:"";
}
unsigned previewContentIndex(unsigned category){return previewActive?contentIndex(category,true):contentCount(category);}
unsigned contentCount(unsigned category){if(category==2)return ContentLibrary::count(3);return ContentLibrary::selectedCount(category==1?4:category==3?10:0);}
void browseContent(unsigned category,int folder,unsigned row){ContentLibrary::browseLayout(selectedContent.layout);ContentLibrary::browse(category,folder,row);}
unsigned contentBrowseLoaded(){return ContentLibrary::browseLoaded();}
unsigned contentBrowseFirst(){return ContentLibrary::browseFirst();}
int contentBrowseFolder(){return ContentLibrary::browseFolder();}
unsigned contentBrowseCount(){return ContentLibrary::browseCount();}
const char* contentBrowseName(unsigned row){return ContentLibrary::browseName(row);}
int contentBrowseTurn(unsigned row){return ContentLibrary::browseTurn(row);}
int layoutTurn(){return selectedTurn;}
bool contentBrowseReady(){return ContentLibrary::browseReady();}
bool contentBrowseFailed(){return ContentLibrary::browseFailed();}
unsigned contentBrowseOrdinal(unsigned row){return ContentLibrary::browseOrdinal(row);}
unsigned contentBrowseRow(unsigned ordinal){return ContentLibrary::browseRowForOrdinal(ordinal);}
bool contentBrowseIsFolder(unsigned row){return ContentLibrary::browseIsFolder(row);}
int contentFolderFor(unsigned category,unsigned ordinal){return ContentLibrary::folderForOrdinal(category,ordinal);}
const char* contentName(unsigned category,unsigned ordinal){
 ContentLibrary::browse(category,ContentLibrary::browseFolder(),ordinal);
 return ContentLibrary::browseName(ordinal);
}
bool selectContent(unsigned category,unsigned ordinal){
 if(category<1||category>3)return false;
 cancelContentPreview();
 if(contentBusy())return false;
 previewActive=recallingSetup=previewingSetup=false;contentCategory=category;contentOrdinal=ordinal;contentRequest=contentLightRequested=true;return true;
}
int tuningOrdinal(const uint8_t* id,ContentLibrary::Record& record){
 const unsigned n=ContentLibrary::count(3);
 for(unsigned i=0;i<n;++i)if(ContentLibrary::item(3,i,record)&&!memcmp(record.id,id,16))return int(i);
 return -1;
}
bool activeSetup(Setup& out){
 if(!contentReady)return false;
 memcpy(out.tuning,active.tuningId(),16);memcpy(out.layout,active.layoutId(),16);memcpy(out.scale,active.scaleId(),16);
 out.key=uint16_t(active.keyDegree());out.color=uint8_t(active.colorMode());out.lock=active.scaleLock();out.transpose=int16_t(active.transpose());
 ContentLibrary::Record record;
 if(tuningOrdinal(out.tuning,record)>=0){memcpy(out.tuningName,record.name,sizeof(out.tuningName)-1);out.tuningName[sizeof(out.tuningName)-1]=0;}
 return true;
}
bool recallSetup(const Setup& setup){
 if(!contentReady||contentBusy())return false;
 ContentLibrary::Record record;const int ordinal=tuningOrdinal(setup.tuning,record);if(ordinal<0)return false;
 cancelContentPreview();previewActive=false;
 memcpy(selectedContent.tuning,setup.tuning,16);memcpy(selectedContent.layout,setup.layout,16);memcpy(selectedContent.scale,setup.scale,16);
 selectedContent.key=setup.key;selectedContent.color=setup.color;selectedContent.lock=setup.lock;selectedContent.transpose=setup.transpose;
 previewingSetup=false;contentCategory=2;contentOrdinal=unsigned(ordinal);contentRequest=contentLightRequested=recallingSetup=true;return true;
}
int previewSetup(const Setup& setup){
 if(!contentReady||contentBusy())return 0;
 const auto same=[&](const uint8_t* tuning,const uint8_t* layout,const uint8_t* scale,unsigned key,unsigned color,bool lock,int transpose){
  return !memcmp(tuning,setup.tuning,16)&&!memcmp(layout,setup.layout,16)&&!memcmp(scale,setup.scale,16)&&key==setup.key&&color==setup.color&&lock==setup.lock&&transpose==setup.transpose;};
 // The player's own setup: end any preview. An idea already previewed: nothing to load.
 if(same(selectedContent.tuning,selectedContent.layout,selectedContent.scale,selectedContent.key,selectedContent.color,selectedContent.lock,selectedContent.transpose)){endContentPreview();return 1;}
 if(previewActive&&same(active.tuningId(),active.layoutId(),active.scaleId(),active.keyDegree(),active.colorMode(),active.scaleLock(),active.transpose()))return 1;
 ContentLibrary::Record record;const int ordinal=tuningOrdinal(setup.tuning,record);
 if(ordinal<0||!ContentLibrary::selectable(setup.tuning,setup.layout,setup.scale))return -1;
 memcpy(setupPreview.tuning,setup.tuning,16);memcpy(setupPreview.layout,setup.layout,16);memcpy(setupPreview.scale,setup.scale,16);
 setupPreview.key=setup.key;setupPreview.color=setup.color;setupPreview.lock=setup.lock;setupPreview.transpose=setup.transpose;
 recallingSetup=false;previewingSetup=true;contentCategory=2;contentOrdinal=unsigned(ordinal);contentRequest=contentLightRequested=browsingPreview=true;return 1;
}
bool contentApplying(){return contentRequest||contentLoading||resolving;}
bool previewContent(unsigned category,unsigned ordinal){
 if(category<1||category>3||!contentReady||contentBusy())return false;
 if(ordinal>=contentCount(category))return false;
 if(ordinal==contentIndex(category,true))return true;
 recallingSetup=previewingSetup=false;contentCategory=category;contentOrdinal=ordinal;contentRequest=contentLightRequested=browsingPreview=true;return true;
}
void pauseContentPreview(bool paused){previewPaused=paused;}
void cancelContentPreview(){
 if(!browsingPreview)return;
 ContentLibrary::cancelPrepare();restoreResolutionScratch();
 browsingPreview=contentRequest=contentLoading=resolving=localCommit=localAdjustment=contentLightRequested=false;
 nextKey=contentObject=contentOffset=0;revertingPreview=previewingSetup=false;
}
void endContentPreview(){
 cancelContentPreview();previewPaused=false;
 if(!previewActive)return;
 contentCategory=2;contentOrdinal=currentContentIndex(2);
 contentRequest=browsingPreview=revertingPreview=true;
}
const char* contentKeyLabel(){static char label[13];active.keyLabel(label,sizeof(label));return label;}
void contentDegreeLabel(unsigned degree,char* out,unsigned size){active.degreeLabel(degree,out,size);}
bool contentTwelveEqual(){return activeTwelveEqual;}
unsigned contentKeyDegree(){return active.keyDegree();}
bool contentScaleLock(){return resolving&&localAdjustment?staging.scaleLock():active.scaleLock();}
bool toggleContentScaleLock(){
 if(!contentReady||sessionToken||batch||transfer||reading.phase||(resolving&&!localAdjustment)||contentLoading||contentRequest||settingsSaveRequested||CalibrationLab::active())return false;
 if(!resolving)staging=active;
 staging.scaleOptions(staging.keyDegree(),!staging.scaleLock());
 localAdjustment=localCommit=resolving=true;nextKey=0;return true;
}
bool adjustContentScale(int delta,bool lockRow){
 if(!contentReady||sessionToken||batch||transfer||reading.phase||resolving||contentLoading||contentRequest||settingsSaveRequested||CalibrationLab::active())return false;
 staging=active;staging.scaleOptions((active.keyDegree()+active.divisions()+(delta>0?1:-1))%active.divisions(),active.scaleLock());
 if(lockRow)staging.scaleOptions(active.keyDegree(),delta>0);
 localAdjustment=localCommit=resolving=true;nextKey=0;return true;
}
int contentTranspose(){return active.transpose();}
int contentMaxTranspose(){return active.maxTranspose();}
unsigned contentDivisions(){return active.divisions();}
uint16_t contentRingPlace(int32_t pitch){return active.ringPlace(pitch);}
unsigned contentRingSteps(){return active.ringSpan().steps;}
void contentRingStep(unsigned degree,uint16_t& place,uint16_t& color){
 place=active.ringPlace(active.tone(degree).pitch.q24);
 const auto c=active.degreeColor(degree);const auto rgb=LedColorMath::hsv(c.hue,c.saturation,c.value);
 color=uint16_t((rgb.r>>11)<<11|(rgb.g>>10)<<5|rgb.b>>11);
}
bool adjustContentTranspose(int delta){
 if(!contentReady||sessionToken||batch||transfer||reading.phase||resolving||contentLoading||contentRequest||settingsSaveRequested||CalibrationLab::active())return false;
 staging=active;staging.transpose(active.transpose()+delta);
 if(staging.transpose()==active.transpose())return true;
 localAdjustment=localCommit=resolving=true;nextKey=0;return true;
}
unsigned contentColorMode(){return active.colorMode();}
const char* contentColorModeName(){
 static const char* names[]={"Rainbow","Custom","Alt","Fifths","Alt Piano","Piano","Filament","Diatonic"};return names[active.colorMode()];
}
bool chooseRatios(uint8_t choice){
 if(!DynamicTuning::chooseRatios(choice))return false;
 UserSettings::rememberRatios(active.tuningId(),choice);return true;
}
bool adjustContentColorMode(int delta){
 if(!contentReady||sessionToken||batch||transfer||reading.phase||resolving||contentLoading||contentRequest||settingsSaveRequested||CalibrationLab::active())return false;
 staging=active;staging.colorMode((active.colorMode()+8+(delta>0?1:-1))%8);
 contentLightRequested=localAdjustment=localCommit=resolving=true;nextKey=0;return true;
}
const char* contentOperationStatus(){return settingsSaveRequested?"Saving settings...":int32_t(contentNoticeUntil-millis())>0?contentNotice:"";}
int contentLoadProgress(){
 if(browsingPreview&&previewPaused)return -1;
 if(contentRequest)return 0;
 if(contentLoading){
  unsigned total=0,done=contentOffset;
  for(unsigned i=0;i<contentPlan.count;++i){total+=contentPlan.records[i].length;if(i<contentObject)done+=contentPlan.records[i].length;}
  return total?int(done*75/total):0;
 }
 return resolving?75+int(nextKey*24/133):-1;
}
bool saveSettings(){
 // Explicit: may run with keys held or arpeggiator notes.
#if defined(ARDUINO_ARCH_RP2040)
 if(!PowerControl::flashAvailable())return false;
#else
 if(Calibration::summary().active||CalibrationLab::active()||sessionToken||transfer||batch||reading.phase||resolving||contentLoading||contentRequest||settingsSaveRequested||SynthOutput::pending())return false;
#endif
 settingsSaveRequested=true;return true;
}
bool restoreDefaults(){
 if(!contentReady||contentBusy()||browsingPreview||previewActive||MidiOutput::anyHeld()||!saveSettings())return false;
 restoringDefaults=true;
 UserSettings::restoreDefaults();
 ThresholdStrike::choosePlayerEngine(UserSettings::get().engine);
 UserSettings::rememberArp(Arpeggio::Config{});restorePerformanceSettings();
 startupGeometry={};contentOrdinal=0;contentRequest=contentStartup=true;
 return true;
}
uint16_t work(){
 return uint16_t((sessionToken?Activity::SyncSession:0)|((transfer||batch||reading.phase)?Activity::SyncTransfer:0)|
   (settingsSaveRequested?Activity::SettingsSave:0)|((resolving||contentLoading||contentRequest)?Activity::ContentWork:0));
}
void printStatus(Stream& out) {
  out.print("web,status,model=advanced,session=");
  out.print(sessionToken ? 1 : 0);
  out.print(",preview_batch=");
  out.print(batch ? 1 : 0);
  out.print(",transfer=");
  out.print(transfer ? 1 : 0);
  out.print(",applied=");
  out.print(applied);
  out.print(",content_loading=");out.print(contentLoading||contentRequest||resolving);
  out.print(",content_preview=");out.print(browsingPreview||previewActive);out.print(",preview_paused=");out.print(previewPaused);
  out.print(",tuning_index=");out.print(currentContentIndex(2));out.print(",layout_index=");out.print(currentContentIndex(1));out.print(",scale_index=");out.print(currentContentIndex(3));
  out.print(",key_degree=");out.print(active.keyDegree());out.print(",scale_lock=");out.print(active.scaleLock());out.print(",transpose=");out.print(active.transpose());
  const uint8_t* ids[]={active.tuningId(),active.layoutId(),active.scaleId()};
  const char* labels[]={",tuning_id=",",layout_id=",",scale_id="};
  const char* hex="0123456789abcdef";char encoded[33];encoded[32]=0;
  for(unsigned i=0;i<3;++i){for(unsigned j=0;j<16;++j){encoded[2*j]=hex[ids[i][j]>>4];encoded[2*j+1]=hex[ids[i][j]&15];}out.print(labels[i]);out.print(encoded);}
  out.print(",color_mode=");out.print(active.colorMode());out.print(",color_name=");out.print(contentColorModeName());
  out.print(",content_notice=");out.print(contentOperationStatus());
  out.print(",library_tunings=");out.print(ContentLibrary::count(3));
  out.print(",storage_max_us=");out.print(ContentLibrary::maintenanceMaxUs());
  out.print(",errors=");
  out.print(errors);
  out.print(",max_service_gap_ms=");
  out.println(maxServiceGap);
}
}  // namespace WebControl
