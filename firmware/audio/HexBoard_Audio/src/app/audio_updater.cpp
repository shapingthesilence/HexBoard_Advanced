#include "audio_updater.h"
#include "audio_power_lab.h"
#include "audio_bringup.h"
#include "audio_output_test.h"
#include "battery_wake.h"
#include "battery_monitor.h"
#include "../synth/synth_engine.h"
#include "../synth/output_limiter.h"
#include "../synth/sampler_store.h"
#include "../synth/wavetable_store.h"
#include "../synth/wavetable_engine.h"
#include "../synth/sampler_engine.h"
#include "../synth/catalog_transfer.h"
#include "../storage/sampler_sdio.h"
#include "../synth/preset_store.h"
#include "../synth/exciter_store.h"
#include "../storage/audio_assets.h"
#include "../synth/serial_asset_protocol.h"
#include "../config/hardware.h"
#include "../update/protocol.h"
#include "../synth/asset_library.h"
#include "../update/battery_status.h"
#include "../update/audio_loader.h"
#include <Arduino.h>
#include <hardware/dma.h>
#include <hardware/spi.h>
#include <hardware/irq.h>
#include <hardware/sync.h>
#include <hardware/clocks.h>
#include <pico/multicore.h>
#include <initializer_list>
#include <cstdlib>

namespace {
using namespace HexBoardAudioHardware;
using namespace AudioUpdateProtocol;
Frame request, reply;
uint8_t* bulkBuffer=nullptr;
uint8_t bulkZero=0;
unsigned bulkBytes=0,bulkKind=0;
bool bulkPending=false,bulkReceiving=false;
uint32_t bulkSequence=0,bulkDeadline=0;
dma_channel_config txConfiguration;
AudioUpdater::AssetStats assetMetrics;
uint16_t pedalTip=0,pedalRing=0;
uint16_t joystickX=2048,joystickY=2048;bool joystickPressed=false;
uint32_t joystickAt=0,joystickSample=0;
volatile uint32_t batteryWord=255;
volatile uint16_t listeningWord=0;
volatile int16_t batteryRate=BatteryStatus::kRateUnknown;
void sampleJoystick(){
  const uint32_t now=millis();if(now-joystickAt<kPerformanceInputPeriodMs)return;joystickAt=now;
  const uint16_t x=analogRead(kPinJoystickX),y=analogRead(kPinJoystickY);
  const bool pressed=!digitalRead(kPinJoystickButton);
  const uint16_t tip=analogRead(kPinPedalTip),ring=analogRead(kPinPedalRing);
  const uint32_t saved=save_and_disable_interrupts();
  joystickX=x;joystickY=y;joystickPressed=pressed;pedalTip=tip;pedalRing=ring;
  if (!++joystickSample) ++joystickSample;
  restore_interrupts(saved);
}
void configurePedal(unsigned type){
 static unsigned previous=~0u;if(type>2||type==previous)return;previous=type;
 // Bias the tip for TS switches and the ring for passive TRS pedals. A TS
 // plug grounds the ring safely through the weak pull-up.
 analogRead(kPinPedalTip);analogRead(kPinPedalRing);
 gpio_disable_pulls(kPinPedalTip);gpio_disable_pulls(kPinPedalRing);
 if(type==1)gpio_pull_up(kPinPedalTip);
 if(type==1||type==2)gpio_pull_up(kPinPedalRing);
}
constexpr unsigned musicSlots=4;
struct Incoming { MusicalSpi::Frame frame;uint32_t receivedUs=0; };
Incoming musicIncoming[musicSlots];
MusicalSpi::Frame musicReply;
MusicalSpi::TimedQueue musicEvents;
volatile uint32_t musicHead=0,musicTail=0,musicSequence=0,musicActivity=0,musicLeaseMs=MusicalSpi::kLeaseMs;
volatile bool music=false,musicAwaitingAck=false;
bool musicPending=false;volatile bool musicPlayable=false;
volatile uint32_t musicWarmBlockUs=0;
AudioOutputTest::NoteProbe musicNoteProbe;
enum class Handoff { None, Checking, Rejected, Fading, Ready, Acknowledged };
volatile Handoff handoff=Handoff::None;
MusicalSpi::Instrument switchTarget;
uint32_t switchSelector=0,switchDeadlineUs=0;
SampleProtocol::Identity switchExciter;
bool switchAccepted=false;
bool switchRecall=false,recallPaused=false;
SamplerStore::Source switchSampler;
bool fadingForSwitch() {
  return handoff==Handoff::Fading || handoff==Handoff::Ready || handoff==Handoff::Acknowledged;
}
MusicalSpi::Event samplerProgress=[](){MusicalSpi::Event e;e.kind=MusicalSpi::SamplerProgress;return e;}();
unsigned musicCursor=0;
uint32_t musicSession=0;
volatile uint32_t musicControlPeriodUs=5000;
AudioUpdater::MusicStats musicMetrics;
MusicalSpi::Event catalogRequest;
uint8_t catalogBytes[CatalogTransfer::kBytes];
bool catalogPending=false,catalogBusy=false;
volatile uint32_t catalogSending=0;
volatile unsigned catalogNext=0,catalogError=0;
void leaveMusic();
void musicDmaIrq();void musicAckIrq();void tryArmMusic();
int rx = -1, tx = -1;
bool received = false;
uint32_t bootToken = 0;

class DiagnosticOutput : public Stream {
 public:
  uint8_t bytes[kDiagnosticBytes] = {};
  size_t length = 0;
  bool overflow = false;
  size_t write(uint8_t value) override {
    if (length == sizeof(bytes)) { overflow = true; return 0; }
    bytes[length++] = value; return 1;
  }
  int available() override { return 0; }
  int read() override { return -1; }
  int peek() override { return -1; }
  void flush() override {}
} diagnosticOutput;

Result diagnosticPage(uint32_t offset) {
  if (diagnosticOutput.overflow || offset >= diagnosticOutput.length) return BadOffset;
  reply.arg0 = offset; reply.arg1 = diagnosticOutput.length;
  reply.length = diagnosticOutput.length - offset;
  if (reply.length > sizeof(reply.data)) reply.length = sizeof(reply.data);
  memcpy(reply.data, diagnosticOutput.bytes + offset, reply.length);
  return Ok;
}

void arm() {
  while (spi_is_readable(spi1)) (void)spi_get_hw(spi1)->dr;
  void* receive = &request; const void* transmit = &reply; size_t bytes = sizeof(request);
  if (music) { musicAwaitingAck=false;receive=&musicIncoming[musicHead%musicSlots].frame;transmit=&musicReply;bytes=sizeof(musicReply); }
  else if(bulkReceiving){receive=bulkBuffer;transmit=&bulkZero;bytes=bulkBytes;}
  auto transmitConfig=txConfiguration;channel_config_set_read_increment(&transmitConfig,!bulkReceiving);dma_channel_set_config(tx,&transmitConfig,false);
  dma_channel_set_irq1_enabled(rx,music);
  dma_channel_set_write_addr(rx, receive, false);
  dma_channel_set_trans_count(rx, bytes, false);
  dma_channel_set_read_addr(tx, transmit, false);
  dma_channel_set_trans_count(tx, bytes, false);
  dma_start_channel_mask((1u << rx) | (1u << tx));
  received = false;
  gpio_put(kPinAudioIrq, true);
}
void leaveMusic() {
  catalogPending=false;catalogSending=0;
  dma_channel_set_irq1_enabled(rx,false);music=false;musicPending=false;musicAwaitingAck=false;
  const bool acknowledged=handoff==Handoff::Acknowledged && !gpio_get(kPinMainIrq);
  switchAccepted=acknowledged&&!switchRecall;
  recallPaused=acknowledged&&switchRecall;
  handoff=Handoff::None;
  dma_channel_abort(rx);dma_channel_abort(tx);
  spi_deinit(spi1);spi_init(spi1,100000);spi_set_format(spi1,8,SPI_CPOL_0,SPI_CPHA_1,SPI_MSB_FIRST);spi_set_slave(spi1,true);
  received=false;musicEvents.clear();SynthEngine::panic();
}
void __not_in_flash_func(tryArmMusic)() {
  const uint32_t saved=save_and_disable_interrupts();
  if(music&&handoff!=Handoff::Acknowledged&&musicAwaitingAck&&!gpio_get(kPinMainIrq)&&musicHead-musicTail<musicSlots){
    musicAwaitingAck=false;
    musicReply.count=4;musicReply.events[3]=samplerProgress;auto& ready=musicReply.events[1];ready={};ready.kind=MusicalSpi::PlaybackReady;ready.velocity=musicPlayable?1:0;auto& input=musicReply.events[0];input={};
    if (ready.velocity) {
      ready.timestamp_us=musicWarmBlockUs;
      ready.generation=musicNoteProbe.generation;
      if(ready.generation)ready.value=int32_t(time_us_32()-musicNoteProbe.submittedUs);
    }
    input.kind=MusicalSpi::JoystickInput;input.id=joystickX;input.pressure=joystickY;input.velocity=joystickPressed?1:0;input.value=int32_t(uint32_t(pedalTip)|(uint32_t(pedalRing)<<16));input.generation=joystickSample;
    input.timestamp_us=SynthLimiter::meter.take();  // Output meter: peak, limiter gain.
    auto& battery=musicReply.events[2];battery={};battery.kind=MusicalSpi::BatteryInput;battery.value=batteryWord;battery.pressure=uint16_t(batteryRate);battery.id=listeningWord;
    while(catalogSending&&musicReply.count<MusicalSpi::kFrameEvents){
      if(catalogError){auto& e=musicReply.events[musicReply.count++];e={};e.kind=MusicalSpi::CatalogData;e.generation=catalogSending;e.velocity=CatalogTransfer::kChunks;e.value=catalogError;catalogSending=0;}
      else {musicReply.events[musicReply.count++]=CatalogTransfer::chunk(catalogSending,catalogNext,catalogBytes+catalogNext*CatalogTransfer::kChunkBytes);if(++catalogNext==CatalogTransfer::kChunks)catalogSending=0;}
    }
    if ((handoff==Handoff::Ready || handoff==Handoff::Rejected) && musicReply.count<MusicalSpi::kFrameEvents) {
      auto& ack=musicReply.events[musicReply.count++];ack={};ack.kind=MusicalSpi::Quiesced;
      ack.velocity=handoff==Handoff::Rejected;
    }
    MusicalSpi::seal(musicReply);arm();
  }
  restore_interrupts(saved);
}
void __not_in_flash_func(musicAckIrq)(){if(gpio_get_irq_event_mask(kPinMainIrq)&GPIO_IRQ_EDGE_FALL){gpio_acknowledge_irq(kPinMainIrq,GPIO_IRQ_EDGE_FALL);tryArmMusic();}}
void __not_in_flash_func(musicDmaIrq)(){
  SamplerSdioCard::dmaIrq();
  const uint32_t bit=1u<<rx;if(!(dma_hw->ints1&bit))return;dma_hw->ints1=bit;
  if(!music)return;
  const uint32_t started=time_us_32();gpio_put(kPinAudioIrq,false);__dmb();
  auto& incoming=musicIncoming[musicHead%musicSlots];auto& frame=incoming.frame;
  if(!MusicalSpi::valid(frame)||frame.controlPeriodUs||frame.session!=musicSession||frame.sequence!=musicSequence+1||frame.fault){musicReply.fault=1;++musicMetrics.errors;}
  else {
    musicSequence=frame.sequence;incoming.receivedUs=started;++musicHead;musicActivity=millis();++musicMetrics.frames;
    musicLeaseMs=frame.count&&frame.events[0].kind==MusicalSpi::LeaseHold?MusicalSpi::kLeaseHoldMs:MusicalSpi::kLeaseMs;
    if (musicReply.count && musicReply.events[musicReply.count-1].kind==MusicalSpi::Quiesced)
      handoff=musicReply.events[musicReply.count-1].velocity?Handoff::None:Handoff::Acknowledged;
  }
  musicReply.sequence=musicSequence;musicReply.controlPeriodUs=musicControlPeriodUs;musicAwaitingAck=true;
  const uint32_t elapsed=time_us_32()-started;if(elapsed>musicMetrics.receiveMaxUs)musicMetrics.receiveMaxUs=elapsed;
  tryArmMusic();
}
void collectMusic(){
  while(musicTail!=musicHead){
    __dmb();const auto& incoming=musicIncoming[musicTail%musicSlots];
    while(musicCursor<incoming.frame.count){
      const auto& event=incoming.frame.events[musicCursor];
      if (event.kind==MusicalSpi::Quiesce) {
        if (handoff==Handoff::None) {
          switchTarget=MusicalSpi::Instrument(event.id);switchSelector=uint32_t(event.value);
          switchExciter={event.pressure,event.generation};
          switchRecall=event.velocity==MusicalSpi::kPresetRecall;
          switchDeadlineUs=time_us_32()+200000;
          handoff=Handoff::Checking;
        }
        ++musicCursor;continue;
      }
      if (event.kind==MusicalSpi::LeaseHold || fadingForSwitch()) { ++musicCursor;continue; }
      if(event.kind==MusicalSpi::ChargeBudget){
        BatteryWake::authorize(event.value);
        if(event.id){AudioOutputTest::restoreListeningLevels(event.id);listeningWord=AudioOutputTest::listeningLevels();}
        ++musicCursor;continue;
      }
      if(event.kind==MusicalSpi::OutputFade){AudioOutputTest::fadeOutput(unsigned(event.value));++musicCursor;continue;}
      if(event.kind==MusicalSpi::CatalogRequest||event.kind==MusicalSpi::AttackRequest||event.kind==MusicalSpi::ShapeRequest||event.kind==MusicalSpi::AttackShapeRequest||event.kind==MusicalSpi::AssetRequest){
        if(!catalogPending&&!catalogBusy&&!catalogSending){catalogRequest=event;catalogPending=true;}
        ++musicCursor;continue;
      }
      // Reserve note slots. Backpressure keeps transactions intact instead of
      // discarding an unaccepted coefficient when continuous controls fill up.
      if(musicEvents.count>=160 && ((event.kind>=MusicalSpi::Retune&&event.kind!=MusicalSpi::Legato)||event.kind==MusicalSpi::Pressure))return;
      if(musicEvents.count>=192)return;
      if(!musicEvents.push(event,incoming.receivedUs))return;
      ++musicCursor;
      if(musicEvents.count>musicMetrics.queueMax)musicMetrics.queueMax=musicEvents.count;
    }
    musicCursor=0;__dmb();++musicTail;tryArmMusic();
  }
}
Result readCatalog(const Frame& query,Frame& reply){
  if(!LibraryQuery::nativeId(query.arg0))return SamplerStore::readCatalog(query,reply);
  if(query.length||query.arg1!=4)return BadSize;
  SamplerEngine::pause(false);
  const bool ok=PresetStore::readCatalog(query.arg0,reply.data);
  SamplerEngine::resume(false);
  if(!ok)return NotReady;
  reply.arg0=query.arg0;reply.length=CatalogTransfer::kBytes;return Ok;
}
void serviceCatalog(){
  if(!catalogPending||catalogBusy||AudioOutputTest::starting())return;
  catalogBusy=true;
  // One page per slice; enumerate shared directories once for its four rows.
  // Storage waits can refill audio, while main remains free to run its menu.
  static Frame query,result;query={};result={};query.op=AssetCatalog;query.arg0=catalogRequest.id;query.arg1=4;
  const bool attack=catalogRequest.kind==MusicalSpi::AttackRequest||catalogRequest.kind==MusicalSpi::ShapeRequest||catalogRequest.kind==MusicalSpi::AttackShapeRequest||catalogRequest.kind==MusicalSpi::AssetRequest;
  const auto error=catalogRequest.kind==MusicalSpi::AttackShapeRequest?(WavetableEngine::readAttackShape(catalogRequest.id,catalogRequest.pressure,uint32_t(catalogRequest.value),result.data)?Ok:NotReady):catalogRequest.kind==MusicalSpi::AssetRequest?(AssetLibrary::names(catalogRequest.velocity&1,catalogRequest.velocity>>1,catalogRequest.id,uint32_t(catalogRequest.value),catalogRequest.pressure,result.data)?Ok:NotReady):catalogRequest.kind==MusicalSpi::ShapeRequest?(WavetableEngine::readShape(uint32_t(catalogRequest.value),catalogRequest.id,result.data)?Ok:NotReady):attack?(WavetableEngine::readAttack(catalogRequest.pressure,uint32_t(catalogRequest.value),catalogRequest.id*2,result.data,catalogRequest.velocity*2)?Ok:NotReady):readCatalog(query,result);
  if(attack){result.arg0=query.arg0;result.length=CatalogTransfer::kBytes;}

  const bool valid=error==Ok&&result.arg0==query.arg0&&result.length==CatalogTransfer::kBytes;
  if(valid)memcpy(catalogBytes,result.data,CatalogTransfer::kBytes);
  {
    const uint32_t saved=save_and_disable_interrupts();
    catalogPending=false;catalogNext=0;catalogError=valid?0:error==Ok?VerifyFailed:error;
    __dmb();catalogSending=catalogRequest.generation;restore_interrupts(saved);
  }
  catalogBusy=false;
}
// The bulk and expired-upload frames are only needed while playback is
// stopped. Keep them out of the live service frame, which can refill I2S.
[[gnu::noinline]] void processBulk(){
  const uint32_t began=micros();
  bulkReceiving=false;reply={};reply.sequence=bulkSequence;Result result=BadFrame;
  if(SerialAssetProtocol::valid(bulkBuffer,bulkBytes,SerialAssetProtocol::u32(bulkBuffer+4),bulkKind)){
    const unsigned count=SerialAssetProtocol::length(bulkBuffer);const uint32_t offset=SerialAssetProtocol::u32(bulkBuffer+8);result=Ok;
    Frame chunk,out;
    for(unsigned at=0;at<count;){
      chunk.op=bulkKind==0?AssetData:bulkKind==1?TableData:kExciterData;chunk.arg0=offset+at;chunk.length=std::min(256u,count-at);memcpy(chunk.data,bulkBuffer+SerialAssetProtocol::kHeader+at,chunk.length);
      result=bulkKind==0?SamplerStore::command(chunk,out):bulkKind==1?WavetableStore::command(chunk,out):ExciterStore::command(chunk,out);
      if(result!=Ok)break;at+=chunk.length;
    }
    if(result==Ok)reply.arg0=offset+count;
  }
  reply.op=result;seal(reply);++assetMetrics.blocks;assetMetrics.maxProcessUs=std::max(assetMetrics.maxProcessUs,uint32_t(micros()-began));
}
[[gnu::noinline]] void expireAsset(){
  Frame abort,result;
  switch(AudioAssets::owner()){
    case AudioAssets::Owner::Sampler:abort.op=AssetAbort;SamplerStore::command(abort,result);break;
    case AudioAssets::Owner::Exciter:abort.op=kExciterAbort;ExciterStore::command(abort,result);break;
    case AudioAssets::Owner::Table:WavetableStore::abort();break;
    default:break;
  }
}
void process() {
  if(bulkReceiving){processBulk();return;}
  if(bulkPending&&valid(request)&&request.op==Poll){bulkPending=false;bulkReceiving=true;bulkDeadline=millis()+5000;return;}
  if (musicPending && valid(request) && request.op == Poll) {
    // Main can acknowledge immediately after ready falls, interrupting this
    // setup. Publish the new DMA session only after its complete reply exists;
    // otherwise the falling-edge ISR can prefetch a partly reset SPI header.
    const uint32_t saved=save_and_disable_interrupts();
    musicAwaitingAck=false;musicPlayable=false;musicWarmBlockUs=0;musicPending=false;musicActivity=millis();musicLeaseMs=MusicalSpi::kLeaseMs;
    musicHead=musicTail=musicSequence=musicCursor=0;musicControlPeriodUs=5000;
    musicEvents={};musicMetrics={};dma_hw->ints1=1u<<rx;
    musicNoteProbe={};AudioOutputTest::armNoteProbe(0);
    musicReply = {}; musicReply.session = musicSession; MusicalSpi::seal(musicReply);
    catalogPending=false;catalogSending=0;music=true;musicAwaitingAck=true;
    restore_interrupts(saved);
  }
  if (valid(request) && request.op == Poll) return; // Return last command's result.
  if (request.op!=kWarmEngine) switchAccepted=false;
  reply = {};
  reply.sequence = request.sequence;
  Result result = Ok;
  if (!valid(request)) result = BadFrame;
  else switch (request.op) {
    case kAssetBulk: {
      const auto wanted=request.arg1==0?AudioAssets::Owner::Sampler:request.arg1==1?AudioAssets::Owner::Table:AudioAssets::Owner::Exciter;
      if(request.length||request.arg1>2||request.arg0<21||request.arg0>SerialAssetProtocol::kCapacity||AudioAssets::owner()!=wanted){result=NotReady;break;}
      if(!bulkBuffer){bulkBuffer=static_cast<uint8_t*>(malloc(SerialAssetProtocol::kCapacity));if(bulkBuffer){++assetMetrics.allocations;assetMetrics.bufferBytes=SerialAssetProtocol::kCapacity;assetMetrics.peakBytes=assetMetrics.bufferBytes;}}
      if(!bulkBuffer){result=NoMemory;break;}
      bulkBytes=request.arg0;bulkKind=request.arg1;bulkSequence=request.sequence;bulkPending=true;AudioAssets::renew();break;
    }
    case kExciterBegin:case kExciterData:case kExciterCommit:case kExciterRead:case kExciterLoad:case kExciterAbort:
      if(request.op==kExciterBegin){AudioOutputTest::stop(Serial,"exciter_upload");SynthEngine::stop();}
      result=ExciterStore::command(request,reply,AudioOutputTest::refill);break;
    case kAssetIndex:
      // SD waits service audio output; with an engine loaded that renders DSP on
      // top of this request's frames and can reach the render job at the floor
      // of the scratch stack. Every request, even a page read, runs stopped.
      AudioOutputTest::stop(Serial,"asset_index");SynthEngine::stop();
      result=AssetLibrary::command(request,reply,AudioOutputTest::refill);break;
    case kAssetStorage: {
      if(request.arg0>1||request.arg1>1||request.length||(!request.arg0&&request.arg1)){result=BadSize;break;}
      if(request.arg1&&AudioAssets::owner()!=AudioAssets::Owner::None){result=NotReady;break;}
      if(request.arg1){AudioOutputTest::stop(Serial,"asset_format");SynthEngine::stop();if(!AudioAssets::formatFlash()){result=NotReady;break;}}
      auto& disk=AudioAssets::disk(AudioAssets::Medium(request.arg0));
      if(!disk.begin()){result=NotReady;break;}
      reply.arg0=std::min<uint64_t>(disk.freeBytes(),0xffffffffu);reply.arg1=std::min<uint64_t>(disk.totalBytes(),0xffffffffu);break;
    }
    case Probe:
      reply.arg0 = kRunningRevision;
      reply.length = 4; memcpy(reply.data, &bootToken, 4);
      if (request.arg0 && !validSize(request.arg0)) result = BadSize;
      else if (request.arg0) reply.arg1 = crc32(reinterpret_cast<const void*>(XIP_BASE), request.arg0);
      break;
    case EnterLoader: {
      BatteryWake::stop(); AudioOutputTest::stop(Serial,"streaming_update");
      SynthEngine::stop();
      multicore_reset_core1();
      __asm volatile("cpsid i" ::: "memory");
      memcpy(reinterpret_cast<void*>(AudioLoader::address),AudioLoader::bytes,sizeof(AudioLoader::bytes));
      const uint32_t stack=0x20080000, entry=AudioLoader::address|1u;
      __asm volatile("msr msp, %0\n bx %1" :: "r"(stack),"r"(entry) : "memory");
      __builtin_unreachable();
    }
    case PresetProbe:case PresetOpen:case PresetRead:case PresetBegin:case PresetData:case PresetCommit:case PresetClose:case PresetDelete:case PresetPrepare:case PresetPrepared:case PresetPcmBegin:case PresetPcmData:case PresetPcmCommit:case PresetDirectory:case PresetNames:case PresetRelabel:case PresetRelabelState:case kPresetFindIdentity:
      if(SamplerEngine::loading().phase==1&&!recallPaused){result=NotReady;break;}
      SamplerEngine::pause(false);result=PresetStore::command(request,reply);SamplerEngine::resume(false);break;
    case AssetBegin:case AssetData:case AssetCommit:case AssetAbort:case AssetColors:case AssetSource:case AssetCatalog:case AssetPerformance:case AssetSettings:case AssetLibraryBegin:case AssetLibraryManage:case kAssetRack:
      // Catalog reads also precede sampler creation. The ended music lease
      // has silenced any previous instrument;
      // read-only browsing must not require loading a sampler first. The store
      // quiesces any resident sampler reader without destroying its arena.
      if(request.op==AssetBegin||request.op==AssetLibraryBegin){AudioOutputTest::stop(Serial,"asset_upload");SynthEngine::stop();}
      if((AudioOutputTest::active()&&request.op!=AssetSource&&request.op!=AssetCatalog&&request.op!=AssetPerformance&&request.op!=kAssetRack&&request.op!=AssetSettings&&
          !(SamplerEngine::ready()&&request.op==AssetColors)))result=NotReady;
      else result=request.op==AssetCatalog?readCatalog(request,reply):SamplerStore::command(request,reply);
      break;
    case TableBegin:case TableData:case TableCommit:case TableAbort:case TableSelect:
      if(request.op==TableBegin||request.op==TableSelect){AudioOutputTest::stop(Serial,"wavetable_import");SynthEngine::stop();}
      if(AudioOutputTest::active())result=NotReady;else result=WavetableStore::command(request,reply);
      break;
    case kCheckTable: {
      if (request.length || request.arg1>unsigned(TableCheck::StageDurable)) {result=BadSize;break;}
      const auto mode=TableCheck(request.arg1);
      if(mode==TableCheck::StageDurable){
        if(!recallPaused||switchTarget!=MusicalSpi::Instrument::Wavetable||!AudioOutputTest::pausedForSwitch()||
           !WavetableEngine::stageTable(request.arg0,AudioOutputTest::refill))result=NotReady;
        break;
      }
      SamplerEngine::pause(false);
      const bool found=mode==TableCheck::Selected?WavetableStore::validateSelected(request.arg0,AudioOutputTest::refill):
          WavetableStore::checkDurable(request.arg0,mode==TableCheck::SelectDurable,AudioOutputTest::refill);
      SamplerEngine::resume(false);
      if(!found)result=NotReady;
      break;
    }
    case Music: case kResumePreset:
      if (!SynthEngine::ready() || !AudioOutputTest::active() || !request.arg0 ||
          !MusicalSpi::warmInstrument(AudioBringup::liveInstrument())) {result=NotReady;break;}
      if(request.op==kResumePreset){
        if(request.length){result=BadSize;break;}
        const bool wavetable=AudioBringup::liveInstrument()==MusicalSpi::Instrument::Wavetable;
        if(!recallPaused||!AudioOutputTest::pausedForSwitch()||
           (wavetable?(!WavetableEngine::resumeTable(request.arg1,AudioOutputTest::refill)||!WavetableEngine::reloadAttack(AudioOutputTest::refill)):request.arg1!=0)||
           !AudioOutputTest::stageCurrentSource()){
          result=NotReady;break;
        }
        recallPaused=false;
      }else if(recallPaused){result=NotReady;break;}
      musicPending=true;musicSession=request.arg0;musicSequence=0;SynthEngine::resetForPreset();
      reply.arg1=AutomaticCharge::kGrantTag;
      break;
    case kWarmEngine: {
      using MusicalSpi::Instrument;
      const auto target=Instrument(request.arg0);
      const bool matches=target==switchTarget;
      if(!MusicalSpi::knownInstrument(request.arg0)||!matches||request.length||
         !MusicalSpi::warmSelector(target,request.arg1)||(!recallPaused&&request.arg1!=switchSelector)){result=BadSize;break;}
      if(!switchAccepted&&!recallPaused){reply.arg1=unsigned(WarmFailure::HandoffMissing);result=NotReady;break;}
      if(recallPaused&&target==Instrument::Wavetable&&WavetableStore::selectedCrc()!=request.arg1){reply.arg1=unsigned(WarmFailure::TableChanged);result=NotReady;break;}
      if(switchAccepted&&MusicalSpi::exciterCapacity(target))ExciterStore::select(switchExciter);
      switchAccepted=recallPaused=false;
      const uint32_t started=time_us_32();
      const auto failure=AudioBringup::warmEngine(target,switchSampler,Serial);
      if(failure!=WarmFailure::None){reply.arg1=unsigned(failure);result=NotReady;}
      else if(target==Instrument::Sampler){
        const unsigned source=SamplerEngine::selectedInstrument();
        if(source%SamplerLibrary::kFlashSource>=SamplerLibrary::kFirstStored){
          const char* path=SamplerEngine::selectedPath()+(source>=SamplerLibrary::kFlashSource?7:0);
          reply.length=strlen(path);memcpy(reply.data,path,reply.length);
        }
      }
      reply.arg0=time_us_32()-started;
      break;
    }
    case Abort: break;
    case Diagnostic: {
      if (!request.length || request.length >= 96 || memchr(request.data, 0, request.length)) {
        result = BadSize; break;
      }
      char line[96]; memcpy(line, request.data, request.length); line[request.length] = 0;
      diagnosticOutput.length = 0; diagnosticOutput.overflow = false;
      AudioBringup::diagnostic(line, diagnosticOutput);
      result = diagnosticPage(0);
      break;
    }
    case Inputs:
      BatteryWake::authorize(request.arg0);
      configurePedal(request.arg1&0xffffu);sampleJoystick(); reply.length=PowerLabBridge::kInputBytes;
      AudioOutputTest::restoreListeningLevels(request.arg1>>16);
      reply.arg1=AudioOutputTest::listeningLevels();
      reply.data[0]=joystickX;reply.data[1]=joystickX>>8;
      reply.data[2]=joystickY;reply.data[3]=joystickY>>8;reply.data[4]=joystickPressed?1:0;
      for(unsigned i=0;i<4;++i)reply.data[5+i]=batteryWord>>(8*i);
      reply.data[9]=pedalTip;reply.data[10]=pedalTip>>8;reply.data[11]=pedalRing;reply.data[12]=pedalRing>>8;
      memcpy(reply.data+13,&joystickSample,sizeof(joystickSample));
      reply.data[17]=uint16_t(batteryRate);reply.data[18]=uint16_t(batteryRate)>>8;
      AudioPowerLab::offer(request,reply);
      break;
    case PowerLabBridge::kReplyOp:
      result=AudioPowerLab::accept(request)?Ok:BadOffset;
      break;
    case DiagnosticRead: result = diagnosticPage(request.arg0); break;
    default: result = BadFrame;
  }
  reply.op = result;
  seal(reply);
}
}
namespace AudioUpdater {
bool musicActive(){return music;}
void begin() {
  bootToken = rp2040.hwrand32() | 1u;
  rx = dma_claim_unused_channel(false); tx = dma_claim_unused_channel(false);
  if (rx < 0 || tx < 0) return; // No ready signal; main reports a timeout.
  // SPI slave SSPCLK must be at least 12x the incoming SCK. Arduino
  // leaves clk_peri at 48 MHz even with the 250 MHz audio CPU. RP2350
  // supports this /2 peripheral divider; QMI, I2C, USB and PIO are separate.
  clock_configure(clk_peri,0,CLOCKS_CLK_PERI_CTRL_AUXSRC_VALUE_CLK_SYS,clock_get_hz(clk_sys),clock_get_hz(clk_sys)/2);
  spi_init(spi1, 100000);
  spi_set_format(spi1, 8, SPI_CPOL_0, kSpiMode & 1 ? SPI_CPHA_1 : SPI_CPHA_0, SPI_MSB_FIRST);
  spi_set_slave(spi1, true);
  for (uint8_t pin : {kPinMainMosi, kPinMainMiso, kPinMainSck, kPinMainCs}) gpio_set_function(pin, GPIO_FUNC_SPI);
  auto r = dma_channel_get_default_config(rx);
  channel_config_set_transfer_data_size(&r, DMA_SIZE_8);
  channel_config_set_read_increment(&r, false); channel_config_set_write_increment(&r, true);
  channel_config_set_dreq(&r, spi_get_dreq(spi1, false));
  dma_channel_configure(rx, &r, &request, &spi_get_hw(spi1)->dr, sizeof(request), false);
  auto t = dma_channel_get_default_config(tx);
  channel_config_set_transfer_data_size(&t, DMA_SIZE_8);
  channel_config_set_read_increment(&t, true); channel_config_set_write_increment(&t, false);
  channel_config_set_dreq(&t, spi_get_dreq(spi1, true));
  txConfiguration=t;
  dma_channel_configure(tx, &t, &spi_get_hw(spi1)->dr, &reply, sizeof(reply), false);
  irq_add_shared_handler(DMA_IRQ_1,musicDmaIrq,PICO_SHARED_IRQ_HANDLER_DEFAULT_ORDER_PRIORITY);irq_set_enabled(DMA_IRQ_1,true);
  gpio_add_raw_irq_handler(kPinMainIrq,musicAckIrq);gpio_set_irq_enabled(kPinMainIrq,GPIO_IRQ_EDGE_FALL,true);irq_set_enabled(IO_IRQ_BANK0,true);
  seal(reply); arm();
}
void service() {
  if(bulkReceiving&&int32_t(millis()-bulkDeadline)>=0){
    dma_channel_abort(rx);dma_channel_abort(tx);bulkReceiving=bulkPending=false;received=true;gpio_put(kPinAudioIrq,false);reply={};reply.sequence=bulkSequence;reply.op=NotReady;seal(reply);
  }
  if(AudioAssets::expired())expireAsset();
  if(AudioAssets::owner()==AudioAssets::Owner::None&&!bulkReceiving){bulkPending=false;if(bulkBuffer){free(bulkBuffer);bulkBuffer=nullptr;++assetMetrics.frees;assetMetrics.bufferBytes=0;}}
  sampleJoystick();BatteryMonitor::service();
  batteryWord=BatteryStatus::withVolume(BatteryMonitor::packed(),AudioOutputTest::volumeStep(),AudioOutputTest::volumeSerial(),AudioOutputTest::muted(),AudioOutputTest::headphones());batteryRate=BatteryMonitor::rate();
  listeningWord=AudioOutputTest::listeningLevels();
  if (rx < 0 || tx < 0) return;
  if(recallPaused&&!AudioOutputTest::pausedForSwitch()){
    recallPaused=false;WavetableStore::discardRecall();
  }
  // DMA IRQ can refresh activity between reading millis and activity. A
  // signed difference treats that newer timestamp as fresh, not wraparound.
  if (music && MusicalSpi::leaseExpired(millis(),musicActivity,musicLeaseMs)) {
    gpio_put(kPinAudioIrq, false);
    leaveMusic();
    arm();
  }
  if(music){
    if (handoff==Handoff::Checking) {
      const auto live=AudioBringup::liveInstrument();
      bool valid=switchRecall?MusicalSpi::warmInstrument(live):MusicalSpi::warmPair(live,switchTarget);
      if (valid && (switchTarget==MusicalSpi::Instrument::Sampler || (!switchRecall &&
                    (switchTarget==MusicalSpi::Instrument::Wavetable || !switchExciter.empty())))) {
        SamplerEngine::pause(false);
        if(switchTarget==MusicalSpi::Instrument::Sampler)
          valid=SamplerStore::checkSource(switchSelector,switchSampler,switchDeadlineUs);
        else
          valid=(switchTarget!=MusicalSpi::Instrument::Wavetable || WavetableStore::validateSelected(switchSelector,AudioOutputTest::refill)) &&
                ExciterStore::verify(switchExciter,AudioOutputTest::refill,switchDeadlineUs);
        SamplerEngine::resume(false);
      }
      if (valid && int32_t(time_us_32()-switchDeadlineUs)<0 && AudioOutputTest::pauseForSwitch()) {
        handoff=Handoff::Fading;musicPlayable=false;
        musicEvents.clear();catalogPending=false;catalogSending=0;
      } else handoff=Handoff::Rejected;
    }
    if (handoff==Handoff::Acknowledged && !gpio_get(kPinMainIrq)) {
      leaveMusic();AudioOutputTest::refill();arm();return;
    }
    if (handoff==Handoff::Fading && AudioOutputTest::pausedForSwitch()) handoff=Handoff::Ready;
    const auto s=SamplerEngine::loading();MusicalSpi::Event progress;progress.kind=MusicalSpi::SamplerProgress;progress.id=s.readyAssets;progress.pressure=s.totalAssets;progress.velocity=s.voiceLimit;progress.value=s.loadedBytes;progress.generation=s.totalBytes;progress.timestamp_us=s.phase;progress.reserved=s.streaming?1:0;
    const auto probe=AudioOutputTest::noteProbe();
    const auto saved=save_and_disable_interrupts();samplerProgress=progress;musicNoteProbe=probe;restore_interrupts(saved);
    musicWarmBlockUs=AudioOutputTest::firstWarmBlockUs();
    musicPlayable=!fadingForSwitch()&&AudioOutputTest::playbackReady();
    if(musicReply.fault||!SynthEngine::ready()||!AudioOutputTest::active()){leaveMusic();arm();return;}
    collectMusic();
    if(AudioOutputTest::starting()||AudioOutputTest::awaitingActivation())beforeBlock(0);
    serviceCatalog();tryArmMusic();return;
  }
  if(SamplerEngine::loading().phase!=1)PresetStore::service();
  if (!received && !dma_channel_is_busy(rx)) {
    gpio_put(kPinAudioIrq, false);
    received = true;
    process();
  }
  // Main acknowledges seeing ready go low before we re-arm. This avoids a
  // missed pulse even when USB or the main scanner delays the caller.
  if (received && !gpio_get(kPinMainIrq)) {
    // The maintenance Poll can enter music in this same call. Its falling
    // acknowledgement IRQ and this loop must share the guarded re-arm path;
    // arming twice would restart TX DMA with bytes already in the SPI FIFO.
    if(music)tryArmMusic();else arm();
  }
}
MusicStats musicStats(){
 auto result=musicMetrics;result.coalesced=musicEvents.coalesced;return result;
}
AssetStats assetStats(){return assetMetrics;}
void noteUnderrun(){
  if(music)musicMetrics.underrunNotes=musicMetrics.notes;
}
void beforeBlock(uint32_t lastRenderUs){
  if(!music)return;collectMusic();
  const uint32_t started=time_us_32();
  const bool heavy=lastRenderUs>=1700;
  musicControlPeriodUs=lastRenderUs>=1900?20000:5000;
  const uint32_t allowance=heavy?30:lastRenderUs<1500?700:150;
  const unsigned controlLimit=heavy?(SamplerEngine::ready()?8:2):32;
  unsigned notes=0,controls=0;
  while(musicEvents.count){
    const auto kind=musicEvents.nextKind();const bool transition=kind==MusicalSpi::On||kind==MusicalSpi::Off||kind==MusicalSpi::Panic||kind==MusicalSpi::Legato;
    if(!transition&&!musicEvents.transitions&&(controls>=controlLimit||time_us_32()-started>=allowance))break;
    MusicalSpi::Event event;uint32_t arrival=0;musicEvents.popPriority(event,&arrival);
    const uint32_t wait=time_us_32()-arrival;
    if(event.kind==MusicalSpi::On||event.kind==MusicalSpi::Legato){++notes;++musicMetrics.notes;if(wait>musicMetrics.noteWaitMaxUs)musicMetrics.noteWaitMaxUs=wait;}
    else if(!transition){++controls;++musicMetrics.controls;if(wait>musicMetrics.controlWaitMaxUs)musicMetrics.controlWaitMaxUs=wait;}
    if(event.kind==MusicalSpi::PerformanceInput)configurePedal(event.velocity);
    if(event.kind==MusicalSpi::Metronome)AudioOutputTest::metronomeClick(event.velocity,event.id==1);
    else if(event.kind==MusicalSpi::Activate)AudioOutputTest::activateSource();
    else {
      SynthEngine::event(event);
      if(event.id==MusicalSpi::kTimingNoteId){
        if(event.kind==MusicalSpi::On)AudioOutputTest::armNoteProbe(event.generation);
        if(event.kind==MusicalSpi::Off&&!AudioOutputTest::noteProbe().generation)AudioOutputTest::armNoteProbe(0);
      }
    }
    ++musicMetrics.events;
  }
  if(notes>musicMetrics.notesPerBlockMax)musicMetrics.notesPerBlockMax=notes;
  const uint32_t elapsed=time_us_32()-started;if(elapsed>musicMetrics.dispatchMaxUs)musicMetrics.dispatchMaxUs=elapsed;
}

}
