#include "../src/app/link_protocol.h"
#include <cassert>
#include <iostream>
int main() {
  using namespace LinkProtocol;
  Message m;m.kind=Event;m.node=1;m.event=1;m.key=132;m.velocity=127;
  m.pressure=65535;m.epoch=123;m.sequence=5;m.capture=0xffffffff;
  uint8_t b[size];encode(m,b);Message decoded;
  assert(decode(b,decoded) && decoded.key==132 && decoded.pressure==65535);
  for(unsigned i=0;i<size;++i){b[i]^=1;assert(!decode(b,decoded));b[i]^=1;}
  Receiver r;
  assert(r.accept(m)==Receiver::Invalid); // No notes before session reset.
  m.kind=Reset;m.sequence=4;assert(r.accept(m)==Receiver::Changed);
  m.kind=Event;m.sequence=5;assert(r.accept(m)==Receiver::Accepted);
  assert(r.accept(m)==Receiver::Duplicate);
  m.sequence=7;assert(r.accept(m)==Receiver::Invalid); // Gap cannot release wrong voice.
  m.epoch=124;m.kind=Reset;m.sequence=1;assert(r.accept(m)==Receiver::Changed);
  m.kind=Event;m.epoch=123;m.sequence=6;assert(r.accept(m)==Receiver::Invalid);
  r={124,0xffffffff};m.epoch=124;m.sequence=0;assert(r.accept(m)==Receiver::Accepted);
  std::cout<<"Link CRC, session fences, duplicates, sequence gaps and rollover passed\n";
}
