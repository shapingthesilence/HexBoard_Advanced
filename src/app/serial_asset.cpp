#include "serial_asset.h"
#if defined(ARDUINO_ARCH_RP2040)
#include "../synth/serial_asset_protocol.h"
#include "synth_output.h"
#include "audio_update.h"
#include "console_output.h"
#include "main_scheduler.h"
#include <Arduino.h>
#include <algorithm>
#include <cstdio>
#include <new>
namespace {
using namespace SerialAssetProtocol;
uint8_t* frame=nullptr; // One block, allocated per binary session and freed when DTR closes.
uint8_t ack[kReply];
uint32_t token=0,expected=0,lastOffset=~0u,lastCrc=0,activity=0;
unsigned kind=0,used=0,wanted=0,lastSize=0;
bool ready=false,replyPending=false,failed=false;
SerialAsset::Metrics measurements;uint32_t rxAt=0;
}
namespace SerialAsset {
bool active(){return token!=0;}
Metrics metrics(){return measurements;}
bool begin(uint32_t next,unsigned target){
 if(!next||target>2||active()||SynthOutput::active()||SynthOutput::pending())return false;
 if(!frame&&!(frame=new(std::nothrow) uint8_t[kCapacity]))return false;
 token=next;kind=target;used=wanted=0;expected=0;lastOffset=~0u;lastSize=0;ready=replyPending=failed=false;activity=millis();
 char text[64];const auto n=snprintf(text,sizeof(text),"bulk,ready,Advanced Main,%lu\n",static_cast<unsigned long>(token));ConsoleOutput::writeBinary(reinterpret_cast<const uint8_t*>(text),n);return true;
}
void disconnected(){token=0;ready=replyPending=failed=false;used=wanted=0;delete[] frame;frame=nullptr;}
void receive(const uint8_t* bytes,unsigned count){
 if(!active()||failed)return;
 activity=millis();
 while(count--){
  const uint8_t b=*bytes++;
  // One unacknowledged block is the entire receiver credit. Overrun poisons
  // this session rather than passing binary bytes to the console grammar.
  if(ready||replyPending){failed=true;return;}
  if(!used&&b!=uint8_t(kMagic))continue;
  if(!used)rxAt=time_us_32();frame[used++]=b;
  if(used==kHeader){if(!header(frame,token,kind)){failed=true;return;}wanted=kHeader+length(frame)+4;}
  if(wanted&&used==wanted){const uint32_t elapsed=time_us_32()-rxAt;measurements.rxUs+=elapsed;measurements.maxRxUs=std::max(measurements.maxRxUs,elapsed);ready=true;if(count)failed=true;return;}
 }
}
void service(){
 if(!active())return;
 if(uint32_t(millis()-activity)>15000)failed=true;
 if(replyPending){if(ConsoleOutput::writeBinary(ack,sizeof(ack)))replyPending=false;return;}
 if(!ready||failed)return;
 const uint32_t began=time_us_32();
 const unsigned count=length(frame);const uint32_t offset=u32(frame+8),checksum=u32(frame+wanted-4);unsigned status=0;
 if(!valid(frame,wanted,token,kind))status=1;
 else if(offset==lastOffset&&count==lastSize&&checksum==lastCrc){} // Lost ACK: no duplicate writes.
 else if(offset!=expected)status=2;
 else{
  uint32_t received=0;
  if(!AudioUpdate::bulkAsset(frame,wanted,received)||received!=offset+count||(kind==2&&!SynthOutput::sampleTransferred(offset,count)))status=3;
  if(!status){expected+=count;lastOffset=offset;lastSize=count;lastCrc=checksum;}
 }
 reply(ack,token,expected,status,rp2040.getFreeHeap());used=wanted=0;ready=false;replyPending=true;activity=millis();
 ++measurements.blocks;const uint32_t elapsed=time_us_32()-began;measurements.processUs+=elapsed;measurements.maxProcessUs=std::max(measurements.maxProcessUs,elapsed);
 // Stay in binary mode until DTR closes, including after an error or timeout.
 // Late PCM can therefore never become a textual reboot/storage command.
 if(status)failed=true;
}
}
#else
namespace SerialAsset {
bool active(){return false;}bool begin(uint32_t,unsigned){return false;}
Metrics metrics(){return {};}
void receive(const uint8_t*,unsigned){}void disconnected(){}void service(){}
}
#endif
