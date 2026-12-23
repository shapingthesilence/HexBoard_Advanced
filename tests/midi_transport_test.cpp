#include <cassert>
#include <array>
#include <vector>
#include <Arduino.h>
#include <MIDIUSB.h>
#include "../src/app/midi_transport.h"
#include "../src/app/wired_midi.h"
#include "../src/app/wired_io.h"

namespace {
std::vector<std::array<uint8_t,3>> wiredPackets;
bool wiredIdle=true;
}
namespace WiredIo {
bool midi(const uint8_t* bytes,unsigned n) {
  assert(n==3);
  wiredPackets.push_back({bytes[0],bytes[1],bytes[2]});return true;
}
bool midiIdle(){return wiredIdle;}
unsigned midiAvailable(){return kMidiCapacity;}
}

int main() {
  uint8_t message[120]={0xf0};message[119]=0xf7;
  assert(MidiTransport::sysex(message,sizeof(message)));
  assert(MidiTransport::note(0x90,60,100));
  MidiTransport::service();
  assert(MidiUSB.packets.front().header==9); // Notes precede an unstarted bulk message.
  MidiUSB.writable=false;
  assert(MidiTransport::note(0x80,60,64));
  const auto before=MidiUSB.packets.size();MidiTransport::service();
  assert(MidiUSB.packets.size()==before);
  MidiUSB.writable=true;MidiTransport::service();
  assert(MidiUSB.packets[MidiUSB.packets.size()-2].header==7);
  assert(MidiUSB.packets.back().header==8); // Never splice a note into active SysEx.
  assert(MidiTransport::available()==MidiTransport::kCapacity);
  uint8_t oversized[MidiTransport::kMaxSysexBytes+1]={0xf0};oversized[sizeof(oversized)-1]=0xf7;
  assert(!MidiTransport::sysex(oversized,sizeof(oversized)));
  assert(MidiTransport::available()==MidiTransport::kCapacity);
  uint8_t reply[MidiTransport::kMaxSysexBytes]={0xf0};reply[sizeof(reply)-1]=0xf7;
  assert(MidiTransport::canSendSysex(sizeof(reply)));
  assert(MidiTransport::sysex(reply,sizeof(reply)));
  assert(MidiTransport::available()>MidiTransport::kReleaseReserve+256);
  assert(!MidiTransport::canSendSysex(sizeof(reply)));
  MidiTransport::discard();
  for(unsigned i=0;i<MidiTransport::kCapacity-MidiTransport::kReleaseReserve-415;++i)
    assert(MidiTransport::note(0x90,60,100));
  assert(!MidiTransport::canSendSysex(sizeof(reply)));
  MidiTransport::discard();

  // An attached computer with no MIDI app open reads nothing. A short stall loses
  // nothing; what waits a second is dropped, and later notes take no queue space.
  static unsigned announced=0;
  MidiTransport::onReader([]{++announced;assert(MidiTransport::note(0xb0,123,0));});
  MidiTransport::service();MidiUSB.packets.clear();
  MidiUSB.writable=false;assert(MidiTransport::note(0x90,60,100));
  MidiTransport::service();fake_millis+=999;MidiTransport::service();
  assert(MidiTransport::listening()&&MidiTransport::available()==MidiTransport::kCapacity-1);
  MidiUSB.writable=true;MidiTransport::service();
  assert(MidiUSB.packets.size()==1&&MidiUSB.packets[0].byte1==0x90&&!announced);
  MidiUSB.writable=false;assert(MidiTransport::note(0x80,60,0));
  fake_millis+=5000;MidiTransport::service();assert(MidiTransport::listening()); // The second starts at the first refusal.
  fake_millis+=1000;MidiTransport::service();
  assert(!MidiTransport::listening()&&MidiTransport::available()==MidiTransport::kCapacity);
  for(unsigned i=0;i<3*MidiTransport::kCapacity;++i)assert(MidiTransport::note(0x90,60,100));
  MidiTransport::service();assert(MidiTransport::available()==MidiTransport::kCapacity);
  // A reply can be asked for just as the port opens: it is kept, but not for long.
  assert(MidiTransport::sysex(reply,sizeof(reply))&&!MidiTransport::canSendSysex(sizeof(reply)));
  fake_millis+=1000;MidiTransport::service();fake_millis+=1000;MidiTransport::service();
  assert(MidiTransport::canSendSysex(sizeof(reply)));
  assert(MidiTransport::sysex(reply,sizeof(reply)));
  // An app opens the port: silence, the announcement, then the reply. No old notes.
  MidiUSB.packets.clear();MidiUSB.writable=true;
  while(!MidiTransport::listening()||MidiTransport::available()<MidiTransport::kCapacity)MidiTransport::service();
  assert(announced==1&&MidiUSB.packets.size()==2+sizeof(reply)/3+(sizeof(reply)%3!=0));
  assert(MidiUSB.packets[0].header==0x0b&&MidiUSB.packets[0].byte1==0xb0&&MidiUSB.packets[0].byte2==123);
  assert(MidiUSB.packets[1].byte2==123&&MidiUSB.packets[2].byte1==0xf0);
  assert(MidiTransport::note(0x90,62,100));MidiTransport::service();assert(MidiUSB.packets.back().byte2==62&&announced==1);
  // Unplugged and plugged in again is a new reader too.
  MidiUSB.online=false;assert(MidiTransport::note(0x90,64,100));MidiTransport::service();
  assert(!MidiTransport::listening()&&MidiTransport::note(0x90,65,100));
  MidiUSB.packets.clear();MidiUSB.online=true;MidiTransport::service();
  assert(announced==2&&MidiTransport::listening()&&MidiUSB.packets.size()==2);
  MidiTransport::onReader(nullptr);

  // A fast sweep cannot bury a note-off behind stale per-channel controls.
  wiredIdle=false;
  for (unsigned value=0;value<100;++value)
    for (unsigned channel=0;channel<16;++channel)
      assert(WiredMidi::send(0xb0|channel,1,value));
  WiredMidi::service();
  assert(wiredPackets.empty());
  assert(WiredMidi::send(0x82,60,64)&&wiredPackets.size()==1&&wiredPackets[0][0]==0x82);
  wiredIdle=true;
  for (unsigned n=0;n<16;++n) WiredMidi::service();
  assert(wiredPackets.size()==17&&wiredPackets[1][0]==0xb0);
  unsigned received=0;
  for (unsigned n=1;n<17;++n) {
    const auto packet=wiredPackets[n];
    assert(packet[1]==1&&packet[2]==99);
    received|=1u<<(packet[0]&15);
  }
  assert(received==65535);
}
