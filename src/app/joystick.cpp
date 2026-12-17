#include "main_storage.h"
#include "joystick.h"
#include "performance_controls.h"
#include "joystick_calibration.h"
#include <LittleFS.h>
#include <cstring>
#include "../update/battery_status.h"
#include "../update/automatic_charge.h"
#include "../update/listening_levels.h"
#include "synth_output.h"
#include "audio_update.h"
#include "../config/hardware.h"
#include "../update/protocol.h"
#include "../update/power_lab_bridge.h"
#include "../update/library_query.h"
#include <Arduino.h>
#if defined(ARDUINO_ARCH_RP2040)
#include <SPI.h>
#include <hardware/dma.h>
#include <hardware/spi.h>
#include <hardware/timer.h>
#include <pico/platform.h>
#endif
namespace {
Joystick::Sample latest;
Joystick::InputStats stats;
uint32_t lastSequence=0;
JoystickCalibration::Profile calibration;
constexpr const char* calibrationPath="/joystick.bin";
constexpr const char* calibrationTemp="/joystick.tmp";
// HJC2 adds the learned center band; HJC1 development records are not read.
constexpr uint32_t kCalibrationMagic=0x32434a48;
struct CalibrationRecord {
  uint32_t magic=kCalibrationMagic; // Versioned, fixed-width, CRC protected.
  JoystickCalibration::Profile value;
  uint32_t crc=0;
};
static_assert(sizeof(CalibrationRecord)==24,"Joystick storage layout");
uint32_t checksum(const CalibrationRecord& record){
  const auto* bytes=reinterpret_cast<const uint8_t*>(&record);uint32_t crc=~0u;
  for(unsigned n=0;n<sizeof(record)-sizeof(record.crc);++n){crc^=bytes[n];for(unsigned b=0;b<8;++b)crc=(crc>>1)^((crc&1)?0xedb88320u:0);}
  return ~crc;
}
bool storage(){LittleFS.setConfig(LittleFSConfig().setAutoFormat(false));return LittleFS.begin();}
#if defined(ARDUINO_ARCH_RP2040)
inline uint32_t clockUs(){return time_us_32();}
#else
inline uint32_t clockUs(){return millis()*1000u;}
#endif
bool leased=false;uint32_t leaseUs=0;
#if defined(ARDUINO_ARCH_RP2040)
using namespace HexBoardHardware;
constexpr uint32_t kPollPeriodUs=AudioUpdateProtocol::kPerformanceInputPeriodMs*1000;
AudioUpdateProtocol::Frame outgoing,incoming;
int rx=-1,tx=-1;
// 0 idle, 1 await reply readiness, 2 clocking, 3 await acknowledgement.
unsigned phase=0;
bool poll=false,readingCatalog=false,busReady=false;
uint32_t lastPoll=0,started=0,sequence=0;
unsigned requestedCatalog=LibraryQuery::kEnd,transferredCatalog=LibraryQuery::kEnd;
unsigned completedCatalog=LibraryQuery::kEnd;
bool catalogOk=false;
uint8_t catalogBytes[LibraryQuery::kBytes];
char powerLabCommand[PowerLabBridge::kCommandBytes+1];
uint32_t queuedPowerLab=0,lastPowerLab=0,powerLabAt=0;
void finish(){
  if(rx>=0)dma_channel_abort(rx);
  if(tx>=0)dma_channel_abort(tx);
  gpio_put(kPinAudioCs,1);gpio_put(kPinMainIrq,0);
  if(phase)SPI.endTransaction();
  phase=0;
}
void launch(){
  auto r=dma_channel_get_default_config(rx);
  channel_config_set_transfer_data_size(&r,DMA_SIZE_8);channel_config_set_read_increment(&r,false);channel_config_set_write_increment(&r,true);channel_config_set_dreq(&r,spi_get_dreq(spi0,false));
  dma_channel_configure(rx,&r,&incoming,&spi_get_hw(spi0)->dr,sizeof(incoming),false);
  auto t=dma_channel_get_default_config(tx);
  channel_config_set_transfer_data_size(&t,DMA_SIZE_8);channel_config_set_read_increment(&t,true);channel_config_set_write_increment(&t,false);channel_config_set_dreq(&t,spi_get_dreq(spi0,true));
  dma_channel_configure(tx,&t,&spi_get_hw(spi0)->dr,&outgoing,sizeof(outgoing),false);
  gpio_put(kPinMainIrq,1);gpio_put(kPinAudioCs,0);
  dma_start_channel_mask((1u<<rx)|(1u<<tx));phase=2;
}
#endif
}
namespace Joystick {
const JoystickCalibration::Profile& profile(){return calibration;}
Sample calibrated(Sample raw){
  raw.x=2048+JoystickCalibration::axisX(calibration,raw.x);
  raw.y=2048+JoystickCalibration::axisY(calibration,raw.y);
  return raw;
}
bool loadCalibration(){
  if(!storage())return false;
  CalibrationRecord record;
  const bool ok=MainStorage::read(calibrationPath,&record,sizeof(record));
  if(!ok||record.magic!=kCalibrationMagic||record.crc!=checksum(record)||!JoystickCalibration::valid(record.value))return false;
  calibration=record.value;return true;
}
bool saveCalibration(const JoystickCalibration::Profile& value){
  if(!JoystickCalibration::valid(value)||!storage())return false;
  CalibrationRecord record;record.value=value;record.crc=checksum(record);
  if(!MainStorage::publish(calibrationPath,calibrationTemp,&record,sizeof(record)))return false;
  calibration=value;return true;
}
void request(){leased=true;leaseUs=clockUs();}
bool busy(){
#if defined(ARDUINO_ARCH_RP2040)
  return phase!=0;
#else
  return false;
#endif
}
bool catalog(unsigned id,uint8_t* bytes,bool& complete){
  complete=false;
#if defined(ARDUINO_ARCH_RP2040)
  if(!LibraryQuery::valid(id)||!bytes)return false;
  if(completedCatalog==id){
    completedCatalog=LibraryQuery::kEnd;
    if(!catalogOk)return false;
    memcpy(bytes,catalogBytes,sizeof(catalogBytes));complete=true;return true;
  }
  if(!readingCatalog||transferredCatalog!=id)requestedCatalog=id;
  return true;
#else
  (void)id;(void)bytes;return false;
#endif
}
bool accept(uint16_t x,uint16_t y,bool pressed,uint32_t sequence) {
  const uint32_t now=millis();
  if (x>4095 || y>4095 || (sequence && sequence==lastSequence)) return false;
  if (latest.valid) {
    stats.lastGapMs=now-latest.received;
    if (stats.lastGapMs>stats.maxGapMs) stats.maxGapMs=stats.lastGapMs;
  }
  ++stats.samples;lastSequence=sequence;
  latest={x,uint16_t(4095-y),pressed,true,now};return true;
}
InputStats inputStats(){return stats;}
uint32_t takePowerLabCommand(char* command){
#if defined(ARDUINO_ARCH_RP2040)
  const uint32_t ticket=queuedPowerLab;
  if(!ticket)return 0;
  queuedPowerLab=0;
  if(millis()-powerLabAt>=PowerLabBridge::kCommandLeaseMs)return 0;
  strcpy(command,powerLabCommand);
  return ticket;
#else
  (void)command;return 0;
#endif
}
Sample sample(){auto s=latest;s.valid=s.valid&&millis()-s.received<250;return s;}
void cancel(){
#if defined(ARDUINO_ARCH_RP2040)
  requestedCatalog=completedCatalog=LibraryQuery::kEnd;
  readingCatalog=false;
  if(phase){
    // Explicit transport handoff must finish an already-clocked frame. Aborting
    // DMA mid-frame leaves audio's slave DMA at the old byte offset and corrupts
    // the first updater command. Preparation phases have not clocked any bytes.
    const uint32_t deadline=time_us_32()+100000;
    if(phase==2){
      while((dma_channel_is_busy(rx)||spi_is_busy(spi0))&&int32_t(time_us_32()-deadline)<0)tight_loop_contents();
      if(!dma_channel_is_busy(rx)&&!spi_is_busy(spi0)){gpio_put(kPinAudioCs,1);phase=3;}
    }
    if(phase==3){
      while(gpio_get(kPinAudioIrq)&&int32_t(time_us_32()-deadline)<0)tight_loop_contents();
      gpio_put(kPinMainIrq,0);
    }
    finish();
  }
  busReady=false; // Another SPI0 owner may run before the next poll.
#endif
}
bool service(){
#if defined(ARDUINO_ARCH_RP2040)
  // Each visit performs at most one bounded step, so the menu never trades an
  // OLED slice for input. Frames are value-initialized; their CRCs cover only
  // the header and payload, and the zero tail is multiplied in.
  using namespace AudioUpdateProtocol;
  const uint32_t now=time_us_32();
  if(!phase&&requestedCatalog==LibraryQuery::kEnd&&completedCatalog==LibraryQuery::kEnd&&now-lastPoll<kPollPeriodUs)return false;
  if(SynthOutput::active()||SynthOutput::pending()||AudioUpdate::storageBusy()||!leased||now-leaseUs>1000000){cancel();lastPoll=now;return false;}
  if(phase&&now-started>(readingCatalog?500000u:100000u)){
    const unsigned failed=readingCatalog?transferredCatalog:LibraryQuery::kEnd;
    cancel();
    completedCatalog=failed;catalogOk=false;
    return false;
  }
  if(!phase){
    const bool inputs=now-lastPoll>=kPollPeriodUs;
    if((!inputs&&requestedCatalog==LibraryQuery::kEnd)||!gpio_get(kPinAudioIrq))return false;
    if(rx<0)rx=dma_claim_unused_channel(false);
    if(tx<0)tx=dma_claim_unused_channel(false);
    if(rx<0||tx<0)return false;
    if(!busReady){
      // Pins and the default SPI0 configuration persist until a handoff cancels.
      SPI.setRX(kPinAudioMiso);SPI.setTX(kPinAudioMosi);SPI.setSCK(kPinAudioSck);SPI.begin();
      busReady=true;return false;
    }
    started=now;poll=false;readingCatalog=!inputs;
    outgoing={};outgoing.sequence=++sequence;
    if(inputs){
      lastPoll=now;outgoing.op=Inputs;
      outgoing.arg0=AutomaticCharge::requestedGrant;outgoing.arg1=PerformanceControls::wiring();
      outgoing.arg1|=uint32_t(ListeningLevels::link.restore)<<16;
      outgoing.data[0]=PowerLabBridge::kVersion;
      sealZeroTail<1>(outgoing);
    }else{
      transferredCatalog=requestedCatalog;requestedCatalog=LibraryQuery::kEnd;
      outgoing.op=AssetCatalog;outgoing.arg0=transferredCatalog;outgoing.arg1=4;
      sealZeroTail<0>(outgoing);
    }
    SPI.beginTransaction(SPISettings(8000000,MSBFIRST,kSpiMode));
    launch();return false;
  }
  if(phase==1){
    if(!gpio_get(kPinAudioIrq))return false;
    outgoing={};sealZeroTail<0>(outgoing);launch();return false;
  }
  if(phase==2){
    if(dma_channel_is_busy(rx)||spi_is_busy(spi0))return false;
    gpio_put(kPinAudioCs,1);phase=3;return false;
  }
  if(gpio_get(kPinAudioIrq))return false;
  gpio_put(kPinMainIrq,0);
  if(!poll){poll=true;phase=1;return false;}
  const bool reply=incoming.sequence==sequence&&incoming.op==Ok;
  if(readingCatalog){
    catalogOk=reply&&incoming.arg0==transferredCatalog&&(validZeroTail<LibraryQuery::kBytes>(incoming)||(valid(incoming)&&incoming.length==sizeof(catalogBytes)));
    if(catalogOk)memcpy(catalogBytes,incoming.data,sizeof(catalogBytes));
    completedCatalog=transferredCatalog;readingCatalog=false;
  }else if(reply&&incoming.length>=PowerLabBridge::kInputBytes&&
     (validZeroTail<PowerLabBridge::kInputBytes>(incoming)||valid(incoming))&&incoming.data[4]<=1){
    uint32_t sampleSequence=0;memcpy(&sampleSequence,incoming.data+13,sizeof(sampleSequence));
    if (sampleSequence && accept(uint16_t(incoming.data[0])|(uint16_t(incoming.data[1])<<8),
         uint16_t(incoming.data[2])|(uint16_t(incoming.data[3])<<8),incoming.data[4]==1,sampleSequence))
      PerformanceControls::acceptPedal(uint16_t(incoming.data[9])|(uint16_t(incoming.data[10])<<8),uint16_t(incoming.data[11])|(uint16_t(incoming.data[12])<<8));
    {uint32_t word=0;for(unsigned i=0;i<4;++i)word|=uint32_t(incoming.data[5+i])<<(8*i);
     BatteryStatus::cache.accept(word,millis(),int16_t(uint16_t(incoming.data[17])|(uint16_t(incoming.data[18])<<8)));}
    ListeningLevels::link.accept(incoming.arg1);
    if(incoming.length==PowerLabBridge::kInputBytes)lastPowerLab=0;
    else if(incoming.arg0&&incoming.arg0!=lastPowerLab&&!queuedPowerLab){
      const unsigned length=incoming.length-PowerLabBridge::kInputBytes;
      const auto* bytes=incoming.data+PowerLabBridge::kInputBytes;
      if(PowerLabBridge::commandText(bytes,length)){
        memcpy(powerLabCommand,bytes,length);powerLabCommand[length]=0;
        lastPowerLab=queuedPowerLab=incoming.arg0;powerLabAt=millis();
      }
    }
  }
  finish();return true;
#else
  return false;
#endif
}
}
