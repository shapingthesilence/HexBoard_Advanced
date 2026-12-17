#pragma once
#include <stddef.h>
#include <stdint.h>
namespace WiredIo {
constexpr unsigned kMidiCapacity=4096;
struct Status {
  uint32_t rxErrors=0,rxDropped=0,txRejected=0,midiBytes=0,linkBytes=0;
  uint32_t irqMaxUs=0,turnaroundLateUs=0;
};
void begin();
void setLinkBaud(uint32_t baud);
bool midi(const uint8_t* bytes,unsigned n);
bool link(const uint8_t* bytes,unsigned n);
bool readLink(uint8_t& byte,uint32_t* receivedUs=nullptr);
bool readMidi(uint8_t& byte);
bool linkBusy();
bool midiIdle();
unsigned midiAvailable();
Status status();
}
