#include "../src/app/midi_jack_test.h"
#include <cassert>
#include <iostream>
#include <vector>
using MidiJackTest::Checker;
static std::vector<uint8_t> run(uint32_t count){
  std::vector<uint8_t> out;
  for(uint32_t i=0;i<count;++i){uint8_t m[3];MidiJackTest::message(i,m);out.insert(out.end(),m,m+3);}
  return out;
}
static Checker check(const std::vector<uint8_t>& bytes){Checker c;for(auto b:bytes)c.feed(b);return c;}
int main(){
  // Every note number, on and off, channel 16, velocities 1..127.
  uint8_t m[3];MidiJackTest::message(0,m);assert(m[0]==0x9f&&m[1]==0&&m[2]==1);
  MidiJackTest::message(1,m);assert(m[0]==0x8f&&m[1]==0&&m[2]==0);
  MidiJackTest::message(255,m);assert(m[0]==0x8f&&m[1]==127);
  for(uint32_t i=0;i<4096;i+=2){MidiJackTest::message(i,m);assert(m[1]<128&&m[2]>=1&&m[2]<=127);}
  const auto clean=run(256);
  assert(check(clean).passed(256));
  assert(!check(clean).passed(257));                              // A message short.
  assert(!check(clean).passed(0));
  auto dropped=clean;dropped.erase(dropped.begin()+301);           // One byte lost on the wire.
  { auto c=check(dropped);assert(!c.passed(256)&&(c.stray||c.sequenceErrors)); }
  auto flipped=clean;flipped[100]^=0x01;                           // One data bit wrong.
  { auto c=check(flipped);assert(!c.passed(256)&&c.sequenceErrors==1&&c.matched==255); }
  auto channel=clean;channel[0]=0x90;                              // Wrong channel.
  assert(!check(channel).passed(256));
  auto clock=clean;clock.insert(clock.begin()+4,0xf8);clock.insert(clock.begin()+50,0xfe);
  assert(check(clock).passed(256));                                // Real-time bytes may interleave.
  auto extra=clean;extra.insert(extra.begin(),{0x05,0x06});        // Noise before the run.
  assert(!check(extra).passed(256));
  std::cout<<"MIDI jack test pattern and checker passed\n";
}
