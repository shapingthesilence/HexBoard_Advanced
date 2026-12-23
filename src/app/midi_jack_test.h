#pragma once
// Factory test of the MIDI jacks between two boards (main core 0, console only).
// One board sends a known run of notes from its MIDI OUT; the other listens on
// its MIDI IN and checks every message arrives, in order and intact. Nothing is
// played or forwarded, and the player's MIDI switches are not involved.
#include <stdint.h>

namespace MidiJackTest {
constexpr uint8_t kChannel=15;          // MIDI channel 16
constexpr uint32_t kMaxMessages=4096;

/** Message `index` of the run: note-ons and note-offs alternate over every note number. */
inline void message(uint32_t index,uint8_t out[3]) {
  const uint32_t pair=index/2;
  const uint8_t note=uint8_t(pair&127);
  if(index%2==0){out[0]=0x90|kChannel;out[1]=note;out[2]=uint8_t(pair%127+1);}
  else{out[0]=0x80|kChannel;out[1]=note;out[2]=0;}
}

/** Checks received bytes against the run. Pure logic, so the host tests drive it. */
struct Checker {
  uint32_t bytes=0,messages=0,matched=0,sequenceErrors=0,stray=0;
  uint8_t pending[3]{};uint8_t have=0;
  void reset(){*this=Checker{};}
  void feed(uint8_t b) {
    ++bytes;
    if(b>=0xf8)return;                          // Real-time bytes may interleave anywhere.
    if(b&0x80){                                  // A status byte starts a message.
      if(have)++stray;                           // The one before it was cut short.
      have=0;
      if((b&0xe0)!=0x80||(b&0x0f)!=kChannel){++stray;return;}
    }else if(!have){++stray;return;}             // Data with no status (no running status in the run).
    pending[have++]=b;
    if(have<3)return;
    have=0;
    uint8_t expected[3];message(messages,expected);++messages;
    if(pending[0]==expected[0]&&pending[1]==expected[1]&&pending[2]==expected[2])++matched;
    else ++sequenceErrors;
  }
  bool passed(uint32_t sent)const{return sent&&matched==sent&&messages==sent&&!sequenceErrors&&!stray;}
};

void send(uint32_t count);   // Queue a run on MIDI OUT (paced; see service()).
void listen();               // Start checking MIDI IN from zero.
void stop();
bool listening();            // The test has MIDI IN to itself.
void service();              // Main core 0: pace sending, drain and check MIDI IN.
struct Status {bool listening;uint32_t queued,sent,uartErrors,dropped;Checker checker;};
Status status();
}
