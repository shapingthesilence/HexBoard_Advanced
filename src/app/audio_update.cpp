#include "audio_update.h"
#include "../config/version.h"
#include "../update/power_lab_bridge.h"
#include "../synth/serial_asset_protocol.h"
#include "joystick.h"
#include "device_menu.h"
#include "synth_output.h"
#include "sampler_library.h"
#include "../sampler/format.h"
#include "../sampler/rack_record.h"
#include "audio_swd.h"
#include "board_bringup.h"
#include "led_diagnostics.h"
#include "led_power.h"
#include "../config/hardware.h"
#include "../update/protocol.h"
#include <SPI.h>
#include <stdio.h>
#include <algorithm>
#if defined(ARDUINO_ARCH_RP2040)
#include "main_scheduler.h"
#include "console_output.h"
#include <hardware/dma.h>
#include <hardware/spi.h>
#endif
#if defined(HEXBOARD_BUNDLE)
#include "audio_image.h"
#else
namespace AudioImage { constexpr uint32_t size = 0, crc = 0; const uint8_t bytes[1] = {}; }
#endif

namespace {
using namespace HexBoardHardware;
using namespace AudioUpdateProtocol;
using AudioUpdate::Step;
uint32_t sequence = 0;
uint32_t storageUntil=0;
AudioUpdate::BulkMetrics bulkMeasurements;
bool installingImage=false;
struct InstallScope {
  bool previous=installingImage;
  InstallScope(){installingImage=true;}
  ~InstallScope(){installingImage=previous;}
};
const char* failure = "none";
const char* lastResult = "not_run";
const char* transport = "none";
constexpr uint32_t kControlClockHz = 100000;
constexpr uint32_t kStagingClockHz = 8000000;
constexpr uint32_t kLoaderStagingClockHz = 500000;
uint8_t playingSamplerHeader[Sampler::kHeaderBytes];
bool playingSamplerHeaderValid=false;
void initializeBus() {
  SPI.setRX(kPinAudioMiso); SPI.setTX(kPinAudioMosi); SPI.setSCK(kPinAudioSck);
  SPI.begin();
  digitalWrite(kPinMainIrq, LOW);
  digitalWrite(kPinAudioCs, HIGH);
}
void begin() {
  Joystick::cancel();
  SynthOutput::stop();
  initializeBus();
}
void transferFrame(Frame& command, Frame& response, uint32_t clockHz, unsigned urgentMask) {
  seal(command);
  digitalWrite(kPinMainIrq, HIGH);
  SPI.beginTransaction(SPISettings(clockHz, MSBFIRST, kSpiMode));
  digitalWrite(kPinAudioCs, LOW);
  const auto* from = reinterpret_cast<const uint8_t*>(&command);
  auto* to = reinterpret_cast<uint8_t*>(&response);
  for (size_t i = 0; i < sizeof(Frame); ++i) {
    to[i] = SPI.transfer(from[i]);
#if defined(ARDUINO_ARCH_RP2040)
    if((i&urgentMask)==urgentMask)MainScheduler::serviceUrgent();
#endif
  }
  digitalWrite(kPinAudioCs, HIGH);
  SPI.endTransaction();
}
bool bulkWire(const uint8_t* bytes,unsigned size){
 const int rx=dma_claim_unused_channel(false),tx=dma_claim_unused_channel(false);
 if(rx<0||tx<0){
  if(rx>=0)dma_channel_unclaim(rx);if(tx>=0)dma_channel_unclaim(tx);
  for(unsigned i=0;i<size;++i){SPI.transfer(bytes[i]);if((i&127)==127)MainScheduler::serviceUrgent();}return true;
 }
 uint8_t sink=0;auto r=dma_channel_get_default_config(rx),t=dma_channel_get_default_config(tx);
 channel_config_set_transfer_data_size(&r,DMA_SIZE_8);channel_config_set_read_increment(&r,false);channel_config_set_write_increment(&r,false);channel_config_set_dreq(&r,spi_get_dreq(spi0,false));
 channel_config_set_transfer_data_size(&t,DMA_SIZE_8);channel_config_set_read_increment(&t,true);channel_config_set_write_increment(&t,false);channel_config_set_dreq(&t,spi_get_dreq(spi0,true));
 dma_channel_configure(rx,&r,&sink,&spi_get_hw(spi0)->dr,size,false);dma_channel_configure(tx,&t,&spi_get_hw(spi0)->dr,bytes,size,false);
 const uint32_t began=time_us_32();bool ok=true;dma_start_channel_mask((1u<<rx)|(1u<<tx));
 while(dma_channel_is_busy(rx)||dma_channel_is_busy(tx)){MainScheduler::serviceUrgent();ConsoleOutput::service();if(uint32_t(time_us_32()-began)>50000){ok=false;break;}}
 const uint32_t errors=DMA_CH0_CTRL_TRIG_READ_ERROR_BITS|DMA_CH0_CTRL_TRIG_WRITE_ERROR_BITS;
 if((dma_hw->ch[rx].ctrl_trig|dma_hw->ch[tx].ctrl_trig)&errors)ok=false;
 dma_channel_abort(rx);dma_channel_abort(tx);dma_channel_cleanup(rx);dma_channel_cleanup(tx);dma_channel_unclaim(rx);dma_channel_unclaim(tx);return ok;
}
// Sends a raw block where a request frame would go.
bool transferBlock(const uint8_t* bytes,unsigned size){
  digitalWrite(kPinMainIrq,HIGH);SPI.beginTransaction(SPISettings(kStagingClockHz,MSBFIRST,kSpiMode));digitalWrite(kPinAudioCs,LOW);
  const bool sent=bulkWire(bytes,size);
  digitalWrite(kPinAudioCs,HIGH);SPI.endTransaction();
  return sent;
}
// Every exchange with audio is this one command, advanced a phase per call:
// send when audio is ready, its acknowledgement, the result, then the poll that
// fetches the reply. stepService() advances it, so a caller can wait across
// scheduler visits; finish() runs it in place for callers that hold the link.
enum class StepPhase : uint8_t { Idle, Send, Ack, Result, PollAck, PollReady };
struct SteppedCommand {
  Frame request,response;
  const uint8_t* block=nullptr;unsigned blockBytes=0; // Sent raw in place of the request frame.
  uint32_t sequence=0,deadline=0,processingMs=15000,clockHz=kStagingClockHz,sentUs=0;
  uint8_t urgentMask=31;
  bool poll=true; // False when audio restarts instead of replying.
  StepPhase phase=StepPhase::Idle;
  void next(StepPhase step,uint32_t timeout){phase=step;deadline=millis()+timeout;}
};
SteppedCommand stepped;
// A text command's paged reply.
struct SteppedText { uint32_t offset=0,total=0,clockHz=kStagingClockHz;unsigned page=0;uint8_t urgentMask=31;bool chargeOff=false; } steppedText;
// Queues the request, or block, that the caller set up after stepRequest().
void linkSend(uint32_t processingMs){
  stepped.sequence=stepped.request.sequence;
  stepped.processingMs=processingMs;
  stepped.next(StepPhase::Send,5000);
}
// What a caller that waits in place keeps running between visits.
void serviceWhileWaiting(){
  if(installingImage)DeviceMenu::serviceAudioUpdate();
  MainScheduler::serviceUrgent();ConsoleOutput::service();
}
Step finish(){
  if(installingImage)DeviceMenu::serviceAudioUpdate();
  for(;;){
    const Step result=AudioUpdate::stepService();
    if(result!=Step::Pending)return result;
    serviceWhileWaiting();
  }
}
bool command(Frame& packet, Frame& response, uint32_t clockHz = kControlClockHz, uint32_t processingTimeout = 15000, unsigned urgentMask = 3) {
  packet.sequence = ++sequence;
  AudioUpdate::stepRequest() = packet;
  stepped.clockHz = clockHz; stepped.urgentMask = urgentMask;
  linkSend(processingTimeout);
  const bool accepted = finish() == Step::Done;
  response = stepped.response;
  return accepted;
}
// A frame that audio answers by restarting, so there is no reply to poll for.
bool exchange(Frame& packet, Frame& response) {
  AudioUpdate::stepRequest() = packet;
  stepped.clockHz = kControlClockHz; stepped.urgentMask = 3; stepped.poll = false;
  linkSend(15000);
  const bool acknowledged = finish() == Step::Done;
  response = stepped.response;
  return acknowledged;
}
// Queues a diagnostic text command; stepTextService() pages its reply out.
bool textSend(const char* text,uint32_t clockHz,uint8_t urgentMask,uint32_t processingMs){
  const size_t size=strlen(text);
  if(!size||size>=96)return false;
  char first[16]={},second[16]={};
  sscanf(text,"%15s %15s",first,second);
  steppedText={};steppedText.clockHz=clockHz;steppedText.urgentMask=urgentMask;
  steppedText.chargeOff=!strcmp(first,"charge")&&!strcmp(second,"off");
  Frame& packet=AudioUpdate::stepRequest();
  packet.op=Diagnostic;packet.length=size;packet.sequence=++sequence;
  memcpy(packet.data,text,size);
  stepped.clockHz=clockHz;stepped.urgentMask=urgentMask;
  linkSend(processingMs);
  return true;
}
void reportFailure(Stream& out) {
  digitalWrite(kPinAudioCs, HIGH); digitalWrite(kPinMainIrq, LOW);
  lastResult = "fail";
  if(installingImage)DeviceMenu::audioUpdate(DeviceMenu::AudioStage::Failed,0,0,failure);
  out.print("updater,result=fail,reason="); out.println(failure);
}
bool probeImage(Frame& response) {
  Frame packet; packet.op = Probe; packet.arg0 = AudioImage::size;
  return command(packet, response);
}
}
namespace AudioUpdate {
bool storageBusy(){
  if(stepped.phase!=StepPhase::Idle)return true; // A command in flight owns the link.
  return storageUntil&&int32_t(storageUntil-millis())>0;
}
BulkMetrics bulkMetrics(){return bulkMeasurements;}
bool bulkAsset(const uint8_t* bytes,unsigned size,uint32_t& received){
 if(size<SerialAssetProtocol::kHeader+5||size>SerialAssetProtocol::kCapacity||SynthOutput::active()||SynthOutput::pending())return false;
 storageUntil=millis()+16000;
 const uint32_t began=time_us_32();begin();const uint32_t prepared=time_us_32();Frame stage,response;stage.op=kAssetBulk;stage.arg0=size;stage.arg1=bytes[14];
 if(!command(stage,response,kStagingClockHz,15000,127))return false;
 const uint32_t staged=time_us_32();
 // The block follows as a second request whose reply answers the staging command.
 stepRequest().sequence=stage.sequence;
 stepped.block=bytes;stepped.blockBytes=size;stepped.urgentMask=127;
 linkSend(15000);
 if(finish()!=Step::Done)return false;
 ++bulkMeasurements.blocks;bulkMeasurements.beginUs+=prepared-began;bulkMeasurements.stageUs+=staged-prepared;bulkMeasurements.wireUs+=stepped.sentUs-staged;bulkMeasurements.replyUs+=time_us_32()-stepped.sentUs;
 received=stepped.response.arg0;return true;
}
bool exciter(unsigned operation,uint32_t offset,uint32_t checksum,uint8_t* data,unsigned& length){
 if(operation<kExciterBegin||operation>kExciterAbort||length>256||SynthOutput::active()||SynthOutput::pending())return false;
 if(operation==kExciterBegin)SynthOutput::invalidateAudioEngine();
 if(operation==kExciterBegin||operation==kExciterData||operation==kExciterRead)storageUntil=millis()+16000;
 begin();Frame request,response;request.op=operation;request.arg0=offset;request.arg1=checksum;request.length=length;if(length)memcpy(request.data,data,length);
 const bool finalRead=operation==kExciterRead&&length==8&&offset+SerialAssetProtocol::u32(data+4)==SerialAssetProtocol::u32(data)*2;
 const bool ok=command(request,response,kStagingClockHz,15000,31);if(!ok||operation==kExciterCommit||operation==kExciterAbort||finalRead)storageUntil=0;if(!ok)return false;
 length=response.length;if(length)memcpy(data,response.data,length);return true;
}
bool assetStorage(unsigned medium,bool format,uint32_t& freeBytes,uint32_t& totalBytes){
 if(medium>1||SynthOutput::active()||SynthOutput::pending())return false;
 begin();Frame request,response;request.op=kAssetStorage;request.arg0=medium;request.arg1=format?1:0;
 if(!command(request,response,kStagingClockHz,60000,31))return false;
 freeBytes=response.arg0;totalBytes=response.arg1;return true;
}
bool assetIndex(unsigned request,unsigned medium,unsigned kind,uint32_t start,uint8_t* data,unsigned& length,uint32_t& arg0,uint32_t& arg1){
 if(request>4||medium>1||kind>2||length>256||SynthOutput::active()||SynthOutput::pending())return false;
 // Audio stops its engine for every index request.
 SynthOutput::invalidateAudioEngine();
 begin();Frame out,in;out.op=kAssetIndex;out.arg0=request|medium<<8|kind<<16;out.arg1=start;out.length=length;if(length)memcpy(out.data,data,length);
 // Registering reads the whole asset to check its identity (174,688 bytes for a table).
 if(!command(out,in,kStagingClockHz,request==1?30000:15000,31))return false;
 length=in.length;if(length)memcpy(data,in.data,length);arg0=in.arg0;arg1=in.arg1;return true;
}
bool presetFile(unsigned operation,unsigned slot,uint32_t offset,uint8_t* data,unsigned& length,uint32_t& result){
 if(((operation<PresetProbe||operation>PresetNames)&&operation!=PresetRelabel&&operation!=PresetRelabelState&&operation!=kPresetFindIdentity)||slot>=PresetCatalog::kCapacity||length>256||SynthOutput::active()||SynthOutput::pending())return false;
 begin();Frame request,response;request.op=operation;request.arg0=offset;request.arg1=slot;
 if(operation==PresetBegin||operation==PresetData||operation==PresetPrepare||operation==PresetPcmBegin||operation==PresetPcmData||operation==PresetRelabel||operation==kPresetFindIdentity){request.length=length;memcpy(request.data,data,length);}else if(operation==PresetRead||operation==PresetDirectory||operation==PresetNames)request.length=length;
 // Preset-only 8 MHz traffic: 32 bytes is 32 us of wire time. Keep bounded
 // urgent service without paying its complete dispatch cost every four bytes.
 if(!command(request,response,kStagingClockHz,15000,31))return false;
 result=response.arg0;length=response.length;if(length)memcpy(data,response.data,length);return true;
}
bool samplerSource(bool piano){return samplerInstrument(piano?1:0);}
bool samplerInstrument(unsigned source,const char* path){
  if(SynthOutput::active()||SynthOutput::pending())return false;
  // Release another engine only when actually selecting a sampler instrument.
  if(!SynthOutput::samplerResident())diagnostic("engine stop",Serial);
  begin();
  if(!samplerInstrumentBegin(source,path)||!samplerInstrumentEnd(finish(),source))return false;
  // The sound's own rack follows its playing settings.
  return SamplerLibrary::restorePerformance()&&SamplerLibrary::restoreRack();
}
bool readSamplerCatalog(unsigned first,uint8_t* entries){
 if(first>=2*SamplerLibrary::kFlashSource||first%SamplerLibrary::kFlashSource>=SamplerLibrary::kDirectory+32||first%4||!entries||SynthOutput::pending())return false;
 if(SynthOutput::active())return SynthOutput::readLiveSamplerCatalog(first,entries);
 begin();Frame request,response;request.op=AssetCatalog;request.arg0=first;request.arg1=4;
 if(!command(request,response,kStagingClockHz)||response.arg0!=first||response.length!=144)return false;memcpy(entries,response.data,144);return true;
}
bool samplerSettings(uint8_t* header,bool write){
 if(!header||SynthOutput::active()||SynthOutput::pending())return false;begin();Frame request,response;request.op=AssetSettings;request.arg0=write;
 if(write){Sampler::Header checked;if(!Sampler::decodeHeader(header,checked))return false;request.length=Sampler::kHeaderBytes;memcpy(request.data,header,Sampler::kHeaderBytes);}
 if(!command(request,response,kStagingClockHz)||response.length!=Sampler::kHeaderBytes)return false;
 memcpy(header,response.data,Sampler::kHeaderBytes);Sampler::Header checked;
 if(!Sampler::decodeHeader(header,checked))return false;
 if(write)SynthOutput::clearSamplerEdits();
 return true;
}
bool playingSamplerGlide(Sampler::Glide& glide){if(playingSamplerHeaderValid)glide=Sampler::decodeGlide(playingSamplerHeader);return playingSamplerHeaderValid;}
bool playingSamplerSettings(uint8_t* header){
 if(!playingSamplerHeaderValid||!SynthOutput::active()||SynthOutput::pending()||
    SynthOutput::selectedInstrument()!=MusicalSpi::Instrument::Sampler)return false;
 memcpy(header,playingSamplerHeader,sizeof(playingSamplerHeader));return true;
}
static bool decodePerformance(const Frame& response,Sampler::PatchPerformance& value){
 if(!response.length)return true; // None stored.
 static_assert(Sampler::kPerformanceBytes+Sampler::kJiBytes<=sizeof(response.data),"Both records fit one reply");
 const bool ji=response.length==Sampler::kPerformanceBytes+Sampler::kJiBytes;
 return (ji||response.length==Sampler::kPerformanceBytes)&&Sampler::crc32(response.data,Sampler::kPerformanceBytes-4)==Sampler::u32(response.data+Sampler::kPerformanceBytes-4)&&Sampler::decodePerformance(response.data,value)&&
        (!ji||Sampler::decodeJi(response.data+Sampler::kPerformanceBytes,value));
}
bool samplerRack(MusicalSpi::FxRack& rack){
 rack={};if(SynthOutput::active()||SynthOutput::pending())return false;
 begin();samplerRackBegin();
 return samplerRackEnd(finish(),rack);
}
bool samplerPerformance(Sampler::PatchPerformance& value){
 value={};if(SynthOutput::active()||SynthOutput::pending())return false;
 begin();samplerPerformanceBegin();
 return samplerPerformanceEnd(finish(),value);
}
bool samplerCatalog(unsigned first,uint8_t* entries,bool& complete){
 if(!libraryCatalog(first,entries,complete))return false;
 if(complete)SamplerLibrary::acceptPage(first,entries);return true;
}
bool libraryCatalog(unsigned first,uint8_t* entries,bool& complete){
 complete=false;
 if(SynthOutput::active()){
  if(!SynthOutput::serviceLiveLibraryCatalog(first,entries,complete))return false;
 }else if(!SynthOutput::pending())return Joystick::catalog(first,entries,complete);
 return true;
}
bool samplerAsset(unsigned operation,uint32_t offset,uint32_t checksum,const uint8_t* data,unsigned length,uint32_t& received) {
  if(((operation<12||operation>15)&&operation!=AssetLibraryBegin&&operation!=AssetLibraryManage)||length>256||SynthOutput::active()||SynthOutput::pending())return false;
  if(operation==AssetBegin||operation==AssetLibraryBegin)SynthOutput::invalidateAudioEngine();
  if(operation==AssetBegin||operation==AssetLibraryBegin||operation==AssetData)storageUntil=millis()+16000;
 begin();Frame request,response;request.op=operation;request.arg0=offset;request.arg1=checksum;request.length=length;if(length)memcpy(request.data,data,length);
  const bool ok=command(request,response,kStagingClockHz,operation==AssetCommit?60000:15000,31);if(!ok||operation==AssetCommit||operation==AssetAbort)storageUntil=0;if(!ok)return false;received=response.arg0;return true;
}
bool wavetableAsset(unsigned operation,uint32_t offset,uint32_t checksum,const uint8_t* data,unsigned length,uint32_t& result){
 if(operation<TableBegin||operation>TableSelect||length>256||SynthOutput::active()||SynthOutput::pending())return false;
 if(operation==TableBegin||operation==TableSelect)SynthOutput::invalidateAudioEngine();
 if(operation==TableBegin||operation==TableData)storageUntil=millis()+16000;
 begin();Frame request,response;request.op=operation;request.arg0=offset;request.arg1=checksum;request.length=length;if(length)memcpy(request.data,data,length);
 const bool ok=command(request,response,kStagingClockHz,15000,31);if(!ok||operation==TableCommit||operation==TableAbort)storageUntil=0;if(!ok)return false;result=response.arg0;return true;
}
bool warmEngine(unsigned target,uint32_t selector,uint32_t& prepareUs) {
  begin();warmEngineBegin(target,selector);
  return warmEngineEnd(finish(),target,prepareUs);
}
bool checkWavetable(uint32_t crc,TableCheck mode) {
  begin();checkWavetableBegin(crc,mode);
  return finish()==Step::Done;
}
// The command's public face. The live session must already be stopped; nothing
// else may use the audio link until the reply is taken or stepCancel() is called.
Frame& stepRequest(){
  stepped.request={};stepped.block=nullptr;stepped.blockBytes=0;
  stepped.clockHz=kStagingClockHz;stepped.urgentMask=31;stepped.poll=true;
  return stepped.request;
}
void stepSend(uint32_t processingMs){
  Joystick::cancel();
  initializeBus();
  stepped.request.sequence=++sequence;
  linkSend(processingMs);
}
bool stepActive(){return stepped.phase!=StepPhase::Idle;}
bool stepCancel(){
  if(stepped.phase==StepPhase::Idle)return false;
  stepped.phase=StepPhase::Idle;
  digitalWrite(kPinAudioCs,HIGH);
  digitalWrite(kPinMainIrq,LOW);
  return true;
}
const Frame& stepReply(){return stepped.response;}
const char* stepFailure(){return failure;}
Step stepService(){
  // Phases whose line state already holds run in the same visit, with at most
  // one frame transfer, so a prompt reply costs two visits rather than five.
  for(bool transferred=false;;){
    if(stepped.phase==StepPhase::Idle)return Step::Failed;
    if(int32_t(millis()-stepped.deadline)>=0){
      failure=stepped.phase==StepPhase::Ack||stepped.phase==StepPhase::PollAck?"audio_no_ack":"audio_not_ready";
      stepped.response={};
      stepCancel();
      return Step::Failed;
    }
    const bool ready=digitalRead(kPinAudioIrq);
    switch(stepped.phase){
      case StepPhase::Idle:return Step::Failed;
      case StepPhase::Send:
        if(!ready||transferred)return Step::Pending;
        if(!stepped.block)transferFrame(stepped.request,stepped.response,stepped.clockHz,stepped.urgentMask);
        else if(!transferBlock(stepped.block,stepped.blockBytes)){failure="bulk_wire";stepped.response={};stepCancel();return Step::Failed;}
        stepped.sentUs=time_us_32();transferred=true;
        stepped.next(StepPhase::Ack,5000);
        break;
      case StepPhase::Ack:
        if(ready)return Step::Pending;
        digitalWrite(kPinMainIrq,LOW);
        stepped.next(StepPhase::Result,stepped.processingMs);
        break;
      case StepPhase::Result:
        if(!ready)return Step::Pending;
        if(!stepped.poll){stepped.phase=StepPhase::Idle;return Step::Done;}
        if(transferred)return Step::Pending;
        stepped.request={};
        transferFrame(stepped.request,stepped.response,stepped.clockHz,stepped.urgentMask);transferred=true;
        stepped.next(StepPhase::PollAck,5000);
        break;
      case StepPhase::PollAck:
        if(ready)return Step::Pending;
        digitalWrite(kPinMainIrq,LOW);
        stepped.next(StepPhase::PollReady,15000);
        break;
      case StepPhase::PollReady:
        if(!ready)return Step::Pending;
        stepped.phase=StepPhase::Idle;
        if(!valid(stepped.response)||stepped.response.sequence!=stepped.sequence){failure="response_crc_or_sequence";stepped.response={};return Step::Failed;}
        if(stepped.response.op!=Ok){failure="audio_rejected_command";return Step::Failed;}
        return Step::Done;
    }
  }
}
// A diagnostic text command; its reply pages into `out` as diagnostic() prints it.
bool stepText(const char* text){
  Joystick::cancel();
  initializeBus();
  if(!textSend(text,kStagingClockHz,31,15000))return false;
  if(!strncmp(text,"engine ",7))SynthOutput::invalidateAudioEngine();
  return true;
}
Step stepTextService(Stream& out){
  const Step result=stepService();
  if(result==Step::Pending)return result;
  if(result==Step::Failed){out.print("error,audio_bridge,reason=");out.println(failure);return result;}
  const Frame& response=stepped.response;
  if(!steppedText.page)steppedText.total=response.arg1;
  if(!validDiagnosticPage(response,steppedText.offset,steppedText.total)){out.println("error,audio_bridge,reason=diagnostic_bounds");return Step::Failed;}
  for(uint32_t i=0;i<response.length;++i)out.write(response.data[i]);
  steppedText.offset+=response.length;
  if(steppedText.offset==steppedText.total){if(steppedText.chargeOff)LedPower::manual.clear();return Step::Done;}
  if(++steppedText.page==kDiagnosticPages){out.println("error,audio_bridge,reason=diagnostic_truncated");return Step::Failed;}
  Frame& packet=stepRequest();
  packet.op=DiagnosticRead;packet.arg0=steppedText.offset;packet.sequence=++sequence;
  stepped.clockHz=steppedText.clockHz;stepped.urgentMask=steppedText.urgentMask;
  linkSend(15000);
  return Step::Pending;
}
// Requests the start sequence queues, and what their replies mean.
void warmEngineBegin(unsigned target,uint32_t selector){
  Frame& packet=stepRequest();packet.op=kWarmEngine;packet.arg0=target;packet.arg1=selector;
  stepSend(15000);
}
bool warmEngineEnd(Step result,unsigned target,uint32_t& prepareUs){
  const Frame& response=stepped.response;
  if(result!=Step::Done){
    Serial.print("synth_switch,prepare_error=");Serial.print(failure);
    Serial.print(",audio_result=");Serial.print(response.op);
    Serial.print(",audio_failure=");Serial.print(response.arg1);
    Serial.print(",prepare_us=");Serial.println(response.arg0);return false;
  }
  if(target==unsigned(MusicalSpi::Instrument::Sampler))SamplerLibrary::notePath(response.data,response.length);
  prepareUs=response.arg0;return true;
}
void checkWavetableBegin(uint32_t crc,TableCheck mode){
  Frame& packet=stepRequest();packet.op=kCheckTable;packet.arg0=crc;packet.arg1=unsigned(mode);
  stepSend(15000);
}
void exciterLoadBegin(unsigned frames,uint32_t crc){
  Frame& packet=stepRequest();packet.op=kExciterLoad;packet.arg0=frames;packet.arg1=crc;
  stepSend(15000);
}
bool samplerInstrumentBegin(unsigned source,const char* path){
  if(path&&*path&&!SamplerLibrary::instrumentPath(path))return false;
  Frame& packet=stepRequest();packet.op=AssetSource;packet.arg0=source;
  if(path&&*path){packet.length=strlen(path);memcpy(packet.data,path,packet.length);}
  stepSend(15000);
  return true;
}
bool samplerInstrumentEnd(Step result,unsigned source){
  const Frame& response=stepped.response;
  if(result!=Step::Done||response.arg0!=source)return false;
  SynthOutput::resumeSampler(response.arg1>0,response.arg1==2);
  SamplerLibrary::noteSelection(source);
  SamplerLibrary::notePath(response.data,response.length);
  return true;
}
void samplerPerformanceBegin(){stepRequest().op=AssetPerformance;stepSend(15000);}
bool samplerPerformanceEnd(Step result,Sampler::PatchPerformance& value){
  value={};
  return result==Step::Done&&decodePerformance(stepped.response,value);
}
void samplerRackBegin(){stepRequest().op=kAssetRack;stepSend(15000);}
bool samplerRackEnd(Step result,MusicalSpi::FxRack& rack){
  rack={};
  if(result!=Step::Done)return false;
  if(stepped.response.length==Sampler::kRackBytes)Sampler::decodeRack(stepped.response.data,rack);
  return true;
}
void samplerColorsBegin(unsigned key){
  Frame& packet=stepRequest();packet.op=AssetColors;packet.arg0=key;packet.arg1=std::min(32u,133-key);
  stepSend(15000);
}
bool samplerColorsEnd(Step result,unsigned key,uint8_t* colors){
  const Frame& response=stepped.response;
  if(result!=Step::Done||response.length!=std::min(32u,133-key)*4||response.arg1)return false;
  memcpy(colors+key*4,response.data,response.length);return true;
}
// The playing sampler's settings header, cached for edits while it plays. True for a piano with key damping.
bool cacheSamplerSettingsBegin(){
  playingSamplerHeaderValid=false;
  if(SamplerLibrary::selected()==1)return false;
  stepRequest().op=AssetSettings;stepSend(15000);
  return true;
}
bool cacheSamplerSettingsEnd(Step result){
  const Frame& response=stepped.response;Sampler::Header checked;
  playingSamplerHeaderValid=result==Step::Done&&response.length==Sampler::kHeaderBytes&&Sampler::decodeHeader(response.data,checked);
  if(playingSamplerHeaderValid)memcpy(playingSamplerHeader,response.data,Sampler::kHeaderBytes);
  return playingSamplerHeaderValid&&(playingSamplerHeader[127]&1);
}
void enterMusicBegin(uint32_t session,const uint32_t* presetRecall){
  AutomaticCharge::liveGrantSupported=false;
  Frame& packet=stepRequest();
  packet.op=presetRecall?kResumePreset:Music;packet.arg0=session;
  if(presetRecall)packet.arg1=*presetRecall;
  stepSend(15000);
}
MusicStart enterMusicEnd(Step result,Stream& out){
  const Frame& response=stepped.response;
  if(result==Step::Done){
    AutomaticCharge::liveGrantSupported=response.arg1==AutomaticCharge::kGrantTag;
    return MusicStart::Started;
  }
  const bool notReady=valid(response)&&response.sequence==stepped.sequence&&response.op==NotReady;
  reportFailure(out);
  return notReady?MusicStart::NotReady:MusicStart::Failed;
}
bool powerLabReply(uint32_t ticket,const uint8_t* data,unsigned bytes) {
  if(!ticket||bytes>PowerLabBridge::kReplyBytes||SynthOutput::active()||storageBusy())return false;
  begin();
  Frame response;
  for(unsigned offset=0;;){
    Frame packet;
    packet.op=PowerLabBridge::kReplyOp;
    packet.arg0=ticket;
    packet.length=std::min(unsigned(sizeof(packet.data)),bytes-offset);
    const unsigned next=offset+packet.length;
    packet.arg1=offset|(next==bytes?PowerLabBridge::kLastPage:0);
    memcpy(packet.data,data+offset,packet.length);
    if(!command(packet,response,kStagingClockHz,1000,31))return false;
    if(next==bytes)return true;
    offset=next;
  }
}
void diagnostic(const char* text, Stream& out) {
  char first[16] = {}, second[16] = {};
  sscanf(text, "%15s %15s", first, second);
  if(!strcmp(first,"engine")&&strcmp(second,"status")&&strcmp(second,"prep-status"))SynthOutput::invalidateAudioEngine();
  if(!strcmp(first,"power-sample")&&strcmp(second,"status"))SynthOutput::invalidateAudioEngine();
  if (strcmp(first, "battery") == 0 &&
      strcmp(second, "wake") == 0 &&
      digitalRead(kPinUsbCurrentOut1)) {
    out.println("battery_wake,result=refused,reason=usb_1p5a_or_3a_required");
    return;
  }
  if (strcmp(first, "charge") == 0 && (strcmp(second, "low") == 0 || strcmp(second, "high") == 0 || strcmp(second, "auto1500") == 0 || strcmp(second, "auto3000") == 0)) {
    const unsigned source=LedPower::sourceMa(digitalRead(kPinUsbCurrentOut1),digitalRead(kPinUsbCurrentOut2));
    const unsigned minimum=!strcmp(second,"low")?500:!strcmp(second,"auto1500")?1500:3000;
    if (source<minimum) {
      out.println("battery_charge,result=refused,reason=usb_current_advertisement_insufficient");
      return;
    }
  }
  if(!strcmp(first,"charge")){char extra[2];if(sscanf(text,"%15s %15s %1s",first,second,extra)>2){out.println("error,audio_charge_extra_argument");return;}}
  if(!strcmp(first,"charge")&&(!strcmp(second,"low")||!strcmp(second,"high")||!strcmp(second,"auto1500")||!strcmp(second,"auto3000"))){
    if(LedDiagnostics::config().power_enabled){out.println("battery_charge,result=refused,reason=manual_charge_requires_leds_off");return;}
    const unsigned reserve=!strcmp(second,"low")?PowerBudget::chargeReserveMa(250):
      !strcmp(second,"high")?PowerBudget::chargeReserveMa(1930):
      PowerBudget::standbyReserveMa(!strcmp(second,"auto1500")?1500:3000);
    LedPower::manual.grant(reserve,millis(),31000);
  }
  if(!strcmp(first,"battery")&&!strcmp(second,"wake")){
    if(LedDiagnostics::config().power_enabled){out.println("battery_wake,result=refused,reason=manual_wake_requires_leds_off");return;}
    LedPower::manual.grant(500,millis(),2000);
  }
  const size_t size = strlen(text);
  if (!size || size >= 96) { out.println("error,audio_command_length"); return; }
  begin();
  const bool preset=SynthOutput::presetEditing();
  textSend(text,preset?kStagingClockHz:kControlClockHz,preset?31:3,!strcmp(text,"sampler cache")?60000:15000);
  while(stepTextService(out)==Step::Pending)serviceWhileWaiting();
}
void status(Stream& out) {
  out.print("updater,bundled_bytes="); out.print(AudioImage::size);
  out.print(",bundled_crc="); out.print(AudioImage::crc, HEX);
  out.print(",last_result="); out.print(lastResult);
  out.print(",last_reason="); out.print(failure);
  out.print(",transport="); out.print(transport);
  out.print(",blank_audio=swd_ram_loader,automatic=1,firmware="); out.println(kFirmwareVersion);
}
void probe(Stream& out) {
  begin(); Frame response;
  if (!probeImage(response)) { reportFailure(out); return; }
  out.print("updater,result=pass,test=spi_irq,firmware_generation="); out.print(response.arg0);
  out.print(",running_crc="); out.print(response.arg1, HEX);
  out.print(",matches_bundle="); out.println(AudioImage::size && response.arg1 == AudioImage::crc);
}
static void installAtClock(Stream& out, bool onlyIfDifferent, bool forceBootstrap,
                           uint32_t stagingClockHz) {
  InstallScope scope;
  if (!AudioImage::size) { DeviceMenu::audioUpdate(DeviceMenu::AudioStage::Failed,0,0,"No bundled firmware");out.println("updater,result=fail,reason=no_embedded_image_build_compile_bundle"); return; }
  if (BoardBringup::scannerStartRequested()) { DeviceMenu::audioUpdate(DeviceMenu::AudioStage::Failed,0,0,"Restart before update");out.println("updater,result=fail,reason=reboot_main_then_update_before_scan_start"); return; }
  if (!validSize(AudioImage::size) || crc32(AudioImage::bytes, AudioImage::size) != AudioImage::crc) {
    DeviceMenu::audioUpdate(DeviceMenu::AudioStage::Failed,0,0,"Bundled CRC mismatch");out.println("updater,result=fail,reason=embedded_image_crc"); return;
  }
  LedDiagnostics::setPowerEnabled(false);
  BoardBringup::setDacReleased(false);
  begin();
  Frame packet, response;
  transport = "spi";
  const bool responding=probeImage(response);
  if (!responding || forceBootstrap) {
    DeviceMenu::audioUpdate(DeviceMenu::AudioStage::Loader);
    out.println("updater,stage=starting_swd_ram_loader");
    transport = "swd_then_spi";
    // A parity error aborts before any flash operation. Restart the entire
    // rescue/RAM verification, rather than replaying a posted AP transaction.
    bool ready = false;
    for (unsigned attempt = 0; attempt < 3; ++attempt) {
      if (AudioSwd::bootstrap(out)) { ready = true; break; }
      if (strcmp(AudioSwd::lastError(), "swd_parity") != 0 || attempt == 2) break;
      out.println("updater,stage=retrying_swd_parity");
      delay(20);
    }
    if (!ready) { failure=AudioSwd::lastError(); reportFailure(out); return; }
    if (!probeImage(response)) { AudioSwd::diagnose(out); reportFailure(out); return; }
  }
  if (onlyIfDifferent && response.arg0 == kRunningRevision && response.arg1 == AudioImage::crc) {
    lastResult = "already_current"; failure = "none";
    out.println("updater,result=pass,test=already_current"); return;
  }
  if(strcmp(transport,"spi")==0) {
    DeviceMenu::audioUpdate(DeviceMenu::AudioStage::Loader);
    packet={};packet.op=EnterLoader;Frame ignored;
    if(!exchange(packet,ignored) || !probeImage(response)) {reportFailure(out);return;}
    transport="spi_ram_loader";
  }
  uint32_t previousBoot = 0;
  if (response.length == 4) memcpy(&previousBoot, response.data, 4);
  packet.op = Begin; packet.arg0 = AudioImage::size; packet.arg1 = AudioImage::crc;
  if (!command(packet, response)) { reportFailure(out); return; }
  // Both entry methods run the same polling SRAM loader.
  stagingClockHz = stagingClockHz < kLoaderStagingClockHz ? stagingClockHz : kLoaderStagingClockHz;
  out.print("updater,stage=staging,spi_hz="); out.println(stagingClockHz);
  DeviceMenu::audioUpdate(DeviceMenu::AudioStage::Transfer,0,AudioImage::size);
  unsigned shownPercent=0;
  for (uint32_t offset = 0; offset < AudioImage::size; offset += 256) {
    packet = {}; packet.op = Data; packet.arg0 = offset; packet.length = 256;
    memcpy(packet.data, AudioImage::bytes + offset, 256);
    const bool accepted = command(packet, response, stagingClockHz);
    if (accepted && response.arg0 != offset + 256) failure = "staging_offset";
    if (!accepted || response.arg0 != offset + 256) {
      if (stagingClockHz != kControlClockHz) {
        // A lost acknowledgement may mean Data was
        // accepted, or a short frame may have left DMA waiting: never replay a
        // page into that ambiguous session. Bootstrap a fresh staging session
        // and retry the whole image once at the original qualified clock.
        digitalWrite(kPinAudioCs, HIGH); digitalWrite(kPinMainIrq, LOW);
        out.print("updater,stage=retrying_slow_spi,reason="); out.println(failure);
        installAtClock(out, false, true, kControlClockHz);
      } else reportFailure(out);
      return;
    }
    const unsigned percent=uint64_t(offset+256)*99/AudioImage::size;
    if(percent!=shownPercent){shownPercent=percent;DeviceMenu::audioUpdate(DeviceMenu::AudioStage::Transfer,offset+256,AudioImage::size);}
    if (offset % 8192 == 0) {
      out.print("updater,stage=transferring,bytes="); out.print(offset + 256);
      out.print(",total="); out.println(AudioImage::size);
    }
  }
  DeviceMenu::audioUpdate(DeviceMenu::AudioStage::Verify,AudioImage::size,AudioImage::size);
  out.println("updater,stage=programming_and_rebooting");
  // A successful commit reboots audio; there is deliberately no return into
  // its overwritten firmware. Verify through a fresh boot and fresh CRC read.
  packet = {}; packet.op = Commit; packet.sequence = ++sequence;
  if (!exchange(packet, response)) { reportFailure(out); return; }
  if (!probeImage(response)) { reportFailure(out); return; }
  uint32_t newBoot = 0;
  if (response.length == 4) memcpy(&newBoot, response.data, 4);
  if (!newBoot || newBoot == previousBoot || response.arg0 != kRunningRevision) { failure = "audio_did_not_reboot"; reportFailure(out); return; }
  if (response.arg1 != AudioImage::crc) { failure = "post_boot_flash_crc"; reportFailure(out); return; }
  lastResult = "pass"; failure = "none";
  DeviceMenu::audioUpdate(DeviceMenu::AudioStage::Complete,AudioImage::size,AudioImage::size);
  out.print("updater,result=pass,test=program_reboot_readback,bytes="); out.print(AudioImage::size);
  out.print(",crc="); out.println(response.arg1, HEX);
}
void install(Stream& out, bool onlyIfDifferent, bool forceBootstrap) {
  struct RestoreLeds {
    bool enabled=LedDiagnostics::config().power_enabled;
    ~RestoreLeds(){LedDiagnostics::setPowerEnabled(enabled);}
  } restoreLeds;
  installAtClock(out, onlyIfDifferent, forceBootstrap, kStagingClockHz);
}
void automatic(Stream& out) {
  if (!AudioImage::size) return;
  // Check the same image on every power source, before sensing/playback.
  if(BoardBringup::scannerStartRequested()){
    lastResult="deferred_playback";failure="none";
    out.println("updater,result=deferred,reason=scanner_active");return;
  }
  install(out, true);
}
}
