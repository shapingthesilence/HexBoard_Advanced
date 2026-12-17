#include <cassert>
#include <deque>
#include <vector>
#include <hardware/timer.h>
#include "../src/app/wired_io.h"
#include "../src/app/midi_output.h"
#include "../src/app/link_protocol.h"
uint32_t clockUs=100;
uint32_t capturedAhead=0;
uint32_t linkTestTime(){return clockUs;}
#define time_us_32 linkTestTime
#include "../src/app/board_link.cpp"
#undef time_us_32
std::deque<uint8_t> incoming;
std::vector<LinkProtocol::Message> output;
unsigned released=0,accepted=0;
namespace WiredIo {
bool readLink(uint8_t& b,uint32_t* stamp){if(incoming.empty())return false;b=incoming.front();incoming.pop_front();if(stamp)*stamp=clockUs+capturedAhead;return true;}
bool link(const uint8_t* b,unsigned n){assert(n==LinkProtocol::size);LinkProtocol::Message m;assert(LinkProtocol::decode(b,m));output.push_back(m);return true;}
bool linkBusy(){return false;}
void setLinkBaud(uint32_t){}
}
namespace MidiOutput {
void releaseLinked(){++released;}
void handleLinkedEvent(const HallVelocityEvent&){++accepted;}
}
void inject(LinkProtocol::Message m){uint8_t b[24];LinkProtocol::encode(m,b);for(auto byte:b)incoming.push_back(byte);BoardLink::service();}
int main() {
  using namespace LinkProtocol;
  BoardLink::setRole(BoardLink::Role::Receiver);
  BoardLink::service();assert(output.back().kind==Grant);
  Message m;m.kind=Reset;m.node=1;m.epoch=77;m.sequence=1;inject(m);
  const auto resets=released;m.kind=Event;m.sequence=2;m.event=1;m.key=61;m.velocity=80;
  LedPower::idle.sleep();
  capturedAhead=1;inject(m);capturedAhead=0;
  assert(receiver.epoch==77 && timeouts==0); // A just-preempting IRQ is not a timeout.
  assert(accepted==1 && !LedPower::idle.asleep());
  LedPower::idle.sleep();inject(m);assert(accepted==1 && duplicates==1 && LedPower::idle.asleep());
  m.sequence=4;m.event=2;inject(m);assert(accepted==1 && errors==1);
  clockUs+=30001;BoardLink::service();assert(released==resets+1);
  // Events without a new session reset cannot restart disconnected notes.
  m.sequence=3;inject(m);assert(accepted==1);
  BoardLink::setRole(BoardLink::Role::Peer);output.clear();
  HallVelocityEvent event;event.type=HallVelocityEventType::NoteOn;event.key_id=61;event.velocity=80;
  BoardLink::publish(event);
  Message grant;grant.kind=Grant;inject(grant);clockUs+=101;BoardLink::service();
  assert(output.back().kind==Reset);grant.epoch=output.back().epoch;grant.sequence=output.back().sequence;
  clockUs+=1000;inject(grant);clockUs+=101;BoardLink::service();
  assert(output.back().kind==Event && output.back().event==1);
  grant.sequence=output.back().sequence;clockUs+=1000;inject(grant);clockUs+=101;BoardLink::service();
  assert(output.back().kind==Idle && count==0);
  event.type=HallVelocityEventType::Pressure;BoardLink::publish(event);BoardLink::publish(event);assert(count==1 && coalesced==1);
  clockUs+=1000;inject(grant);clockUs+=401;const auto written=output.size();BoardLink::service();
  assert(output.size()==written); // Expired grants cannot collide with a later grant.
  // Retry budget discards stale transitions and begins a new session.
  for(unsigned i=0;i<6;++i){clockUs+=1000;inject(grant);clockUs+=101;BoardLink::service();}
  assert(count==0 && resetNeeded && output.back().kind==Reset);
}
