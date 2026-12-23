#include "midi_jack_test.h"
#include "wired_io.h"

namespace MidiJackTest {
namespace {
bool reading=false;
uint32_t toSend=0,sent=0;
uint32_t errorsAtStart=0,droppedAtStart=0;
Checker checker;
// Leave room for live notes, as WiredMidi does before every press.
constexpr unsigned kHeadroom=3400;
}

void send(uint32_t count){toSend=count>kMaxMessages?kMaxMessages:count;sent=0;}

void listen() {
  uint8_t b;while(WiredIo::readMidi(b)){}       // Whatever arrived before the test is not part of it.
  const auto io=WiredIo::status();
  errorsAtStart=io.rxErrors;droppedAtStart=io.rxDropped;
  checker.reset();reading=true;
}

bool listening(){return reading;}
void stop(){reading=false;toSend=sent;}

void service() {
  while(sent<toSend&&WiredIo::midiAvailable()>kHeadroom){
    uint8_t m[3];message(sent,m);
    if(!WiredIo::midi(m,3))break;
    ++sent;
  }
  if(!reading)return;                            // MidiIn reads the jack outside the test.
  uint8_t b;
  for(unsigned i=0;i<64&&WiredIo::readMidi(b);++i)checker.feed(b);
}

Status status() {
  const auto io=WiredIo::status();
  // The UART error counter is shared with the link jacks; report the change since listen().
  return {reading,toSend,sent,io.rxErrors-errorsAtStart,io.rxDropped-droppedAtStart,checker};
}
}
