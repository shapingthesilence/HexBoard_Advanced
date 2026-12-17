#include "board_link.h"
#include "led_power.h"
#include "link_protocol.h"
#include "wired_io.h"
#include "midi_output.h"
#include <hardware/timer.h>
#include <pico/platform.h>
namespace {
using namespace LinkProtocol;
BoardLink::Role role=BoardLink::Role::Off;
Receiver receiver;
Message pending;
HallVelocityEvent events[64];
unsigned head=0,tail=0,count=0,retries=0,rxCount=0;
uint8_t rx[size];
bool awaiting=false,resetNeeded=true;
uint32_t peerEpoch=1,peerSequence=0,nextGrant=0,lastRx=0,replyAt=0;
uint32_t delivered=0,duplicates=0,errors=0,timeouts=0,coalesced=0,rejected=0;
uint32_t crcErrors=0,sequenceErrors=0;
bool transmit(const Message& m){uint8_t b[size];encode(m,b);return WiredIo::link(b,size);}
void receive(const Message& m,uint32_t now) {
  if(role==BoardLink::Role::Receiver) {
    if(m.node!=1)return;
    lastRx=now;
    if(m.kind==Idle)return;
    const auto result=receiver.accept(m);
    if(result==Receiver::Invalid){++errors;++sequenceErrors;return;}
    if(result==Receiver::Duplicate){++duplicates;return;}
    if(result==Receiver::Changed){MidiOutput::releaseLinked();return;}
    HallVelocityEvent e;e.type=HallVelocityEventType(m.event);e.key_id=m.key;
    e.velocity=m.velocity;e.travel16=m.pressure;e.high_t_us=now;
    if(e.type==HallVelocityEventType::NoteOn || e.type==HallVelocityEventType::NoteOff)
      LedPower::idle.activity(millis());
    MidiOutput::handleLinkedEvent(e);++delivered;
  } else if(role==BoardLink::Role::Peer && m.kind==Grant && m.node==0) {
    lastRx=now;
    if(awaiting && m.epoch==peerEpoch && m.sequence==pending.sequence) {
      if(pending.kind==Reset)resetNeeded=false;
      else if(count){tail=(tail+1)%64;--count;}
      awaiting=false;retries=0;
    }
    if(awaiting && ++retries>3) {
      ++timeouts;count=head=tail=0;awaiting=false;resetNeeded=true;
      ++peerEpoch;peerSequence=0;
    }
    replyAt=now+100;
  }
}
}
namespace BoardLink {
void setRole(Role value) {
  MidiOutput::releaseLinked();role=value;count=head=tail=rxCount=0;
  receiver={};awaiting=false;resetNeeded=true;replyAt=0;retries=0;
  peerEpoch=time_us_32()|1u;peerSequence=0;nextGrant=lastRx=time_us_32();
  uint8_t b;while(WiredIo::readLink(b)){}
  WiredIo::setLinkBaud(value==Role::Off?115200:1000000);
}
void publish(const HallVelocityEvent& e) {
  if(role!=Role::Peer)return;
  if(e.type==HallVelocityEventType::Reset){resetNeeded=true;count=head=tail=0;awaiting=false;return;}
  if(e.type!=HallVelocityEventType::NoteOn && e.type!=HallVelocityEventType::NoteOff && e.type!=HallVelocityEventType::Pressure)return;
  // Never edit the head while it awaits acknowledgement. Controls coalesce
  // only after the last transition for the same owner.
  if(e.type==HallVelocityEventType::Pressure) {
    for(unsigned n=count;n>unsigned(awaiting);--n) {
      auto& old=events[(tail+n-1)%64];
      if(old.key_id!=e.key_id)continue;
      if(old.type!=HallVelocityEventType::Pressure)break;
      old=e;++coalesced;return;
    }
    if(count>=32){++coalesced;return;}
  }
  if(count==64){++rejected;resetNeeded=true;count=head=tail=0;awaiting=false;++peerEpoch;peerSequence=0;return;}
  events[head]=e;head=(head+1)%64;++count;
}
void __not_in_flash_func(service)() {
  if(role==Role::Off)return;
  const uint32_t now=time_us_32();
  for(unsigned n=0;n<32;++n) {
    uint8_t b;uint32_t captured;if(!WiredIo::readLink(b,&captured))break;
    if(!rxCount && b!=0xb7)continue;
    if(rxCount==1 && b!=0x4c){rxCount=b==0xb7?1:0;continue;}
    rx[rxCount++]=b;
    if(rxCount==size){rxCount=0;Message m;if(decode(rx,m))receive(m,captured);else {++errors;++crcErrors;}}
  }
  // RX IRQ timestamps can be newer than the foreground's entry timestamp.
  // Signed age excludes that preemption race and remains wrap-safe.
  if(int32_t(now-lastRx)>30000) {
    ++timeouts;lastRx=now;
    if(role==Role::Receiver){MidiOutput::releaseLinked();receiver={};}
    else {count=head=tail=0;awaiting=false;resetNeeded=true;++peerEpoch;peerSequence=0;}
  }
  if(WiredIo::linkBusy())return;
  if(role==Role::Receiver && int32_t(now-nextGrant)>=0) {
    Message grant;grant.kind=Grant;grant.epoch=receiver.epoch;grant.sequence=receiver.sequence;
    if(transmit(grant))nextGrant=now+1000;
  } else if(role==Role::Peer && replyAt && int32_t(now-replyAt)>=0) {
    // Missed grants expire. A late reply must never overlap the next grant.
    if(now-replyAt>300){replyAt=0;++timeouts;return;}
    if(!awaiting) {
      pending={};pending.node=1;pending.epoch=peerEpoch;pending.sequence=peerSequence;
      if(resetNeeded){pending.kind=Reset;pending.sequence=++peerSequence;awaiting=true;}
      else if(count){const auto& e=events[tail];pending.kind=Event;pending.sequence=++peerSequence;
        pending.event=uint8_t(e.type);pending.key=e.key_id;pending.velocity=e.velocity;
        pending.pressure=e.travel16;pending.capture=e.high_t_us;awaiting=true;}
    }
    if(transmit(pending))replyAt=0;
  }
}
void printStatus(Stream& out) {
  out.print("link,role=");out.print(unsigned(role));out.print(",queued=");out.print(count);
  out.print(",delivered=");out.print(delivered);out.print(",duplicates=");out.print(duplicates);
  out.print(",errors=");out.print(errors);out.print(",timeouts=");out.print(timeouts);
  out.print(",crc_errors=");out.print(crcErrors);out.print(",sequence_errors=");out.print(sequenceErrors);
  out.print(",coalesced=");out.print(coalesced);out.print(",rejected=");out.println(rejected);
}
}
