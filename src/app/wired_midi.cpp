#include "wired_midi.h"
#include "wired_io.h"
#if defined(ARDUINO_ARCH_RP2040)
#include <pico.h>
#else
#include <pico/platform.h>
#endif
namespace {
uint8_t keyPressure[16][128]={};
uint8_t dirty[16][16]={};
uint8_t controllers[2][16]={};
uint16_t controllerDirty[2]={};
uint16_t bends[16]={},bendDirty=0;
uint8_t channelPressure[16]={};
uint16_t channelPressureDirty=0;
unsigned cursor=0,controllerCursor=0,bendCursor=0,channelPressureCursor=0;
bool preferPressure=false,preferBend=true,preferChannel=true;
uint32_t merged=0;

bool sendController(unsigned control,unsigned channel) {
  const unsigned mask=1u<<channel;
  if (!(controllerDirty[control]&mask)) return false;
  const uint8_t bytes[]={uint8_t(0xb0|channel),uint8_t(control?11:1),controllers[control][channel]};
  if (WiredIo::midi(bytes,3)) controllerDirty[control]&=~mask;
  return true;
}

bool sendBend() {
  for(unsigned n=0;n<16;++n) {
    const unsigned channel=bendCursor++&15,mask=1u<<channel;
    if(!(bendDirty&mask))continue;
    const uint8_t bytes[]={uint8_t(0xe0|channel),uint8_t(bends[channel]&127),uint8_t(bends[channel]>>7)};
    if(WiredIo::midi(bytes,3))bendDirty&=~mask;
    return true;
  }
  return false;
}

bool sendChannelPressure() {
  for(unsigned n=0;n<16;++n) {
    const unsigned channel=channelPressureCursor++&15,mask=1u<<channel;
    if(!(channelPressureDirty&mask))continue;
    const uint8_t bytes[]={uint8_t(0xd0|channel),channelPressure[channel]};
    if(WiredIo::midi(bytes,2))channelPressureDirty&=~mask;
    return true;
  }
  return false;
}

bool sendPolyPressure() {
  for(unsigned n=0;n<64;++n) {
    const unsigned id=cursor++&2047,channel=id>>7,key=id&127;
    const uint8_t mask=1u<<(key&7);
    if(!(dirty[channel][key>>3]&mask))continue;
    const uint8_t bytes[]={uint8_t(0xa0|channel),uint8_t(key),keyPressure[channel][key]};
    if(WiredIo::midi(bytes,3))dirty[channel][key>>3]&=~mask;
    return true;
  }
  return false;
}

// Notes on shared channels and on channels of their own take turns.
bool sendPressure() {
  preferChannel=!preferChannel;
  return preferChannel?sendChannelPressure()||sendPolyPressure():sendPolyPressure()||sendChannelPressure();
}
}
namespace WiredMidi {
bool canPress(){return WiredIo::midiAvailable()>=3312;}
bool canSetUp(){return WiredIo::midiAvailable()>=3312+512;}
bool send(uint8_t status,uint8_t a,uint8_t b) {
  const unsigned channel=status&15;
  if ((status&0xf0)==0xb0 && (a==1 || a==11)) {
    const unsigned control=a==11,mask=1u<<channel;
    if(controllerDirty[control]&mask)++merged;
    controllers[control][channel]=b;controllerDirty[control]|=mask;
    return true;
  }
  if((status&0xf0)==0xa0) {
    const uint8_t mask=1u<<(a&7);
    if(dirty[channel][a>>3]&mask)++merged;
    keyPressure[channel][a]=b;dirty[channel][a>>3]|=mask;return true;
  }
  if((status&0xf0)==0x80 || ((status&0xf0)==0x90 && !b))dirty[channel][a>>3]&=~(1u<<(a&7));
  if((status&0xf0)==0xe0)bendDirty&=~(1u<<channel); // A note's own bend goes in order and wins.
  if((status&0xf0)==0xd0)channelPressureDirty&=~(1u<<channel); // So does the pressure it starts from.
  const uint8_t bytes[]={status,a,b};
  return WiredIo::midi(bytes,((status&0xf0)==0xc0||(status&0xf0)==0xd0)?2:3);
}
void __not_in_flash_func(service)() {
  // Admit only one control when transitions and the hardware FIFO have drained.
  // Note-ons, releases and required bend/RPN setup keep their causal FIFO order.
  if(WiredIo::midiAvailable()!=WiredIo::kMidiCapacity || !WiredIo::midiIdle())return;
  if (sendController(0,0) || sendController(1,0)) return;
  // Retunes alternate with the rest, so a glide never starves pressure.
  if (preferBend && sendBend()) { preferBend=false; return; }
  preferBend=true;
  if (preferPressure && sendPressure()) { preferPressure=false; return; }
  if (controllerDirty[0] || controllerDirty[1]) {
    for(unsigned n=0;n<32;++n) {
      const unsigned slot=controllerCursor++&31;
      if(sendController(slot&1,slot>>1)) { preferPressure=true; return; }
    }
  }
  if (!preferPressure && sendPressure()) return;
  sendBend();
}
void bend(uint8_t channel,uint16_t value) {
  channel&=15;const unsigned mask=1u<<channel;
  if(bendDirty&mask)++merged;
  bends[channel]=value&16383;bendDirty|=mask;
}
void pressure(uint8_t channel,uint8_t value) {
  channel&=15;const unsigned mask=1u<<channel;
  if(channelPressureDirty&mask)++merged;
  channelPressure[channel]=value&127;channelPressureDirty|=mask;
}
bool pressureWaiting(uint8_t channel){return channelPressureDirty>>(channel&15)&1;}
uint32_t coalesced(){return merged;}
}
