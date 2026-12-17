#include <cassert>
#include <array>
#include <iostream>
#include <vector>

#include "../src/app/midi_output.cpp"
#include "../src/app/midi_transport.h"
#include "../src/app/wired_io.h"

// The MIDI OUT jack's queue: what was sent to it, and room for more.
namespace {
std::vector<std::array<uint8_t,3>> jack;
unsigned jackRoom=WiredIo::kMidiCapacity;
}
namespace WiredIo {
bool midi(const uint8_t* bytes,unsigned n){assert(n==3);jack.push_back({bytes[0],bytes[1],bytes[2]});return true;}
bool midiIdle(){return true;}
unsigned midiAvailable(){return jackRoom;}
}
int main() {
  MidiOutput::begin();
  HallVelocityEvent remote;
  remote.type=HallVelocityEventType::NoteOn;remote.key_id=61;remote.velocity=80;
  MidiOutput::handleVelocityEvent(remote);MidiOutput::handleLinkedEvent(remote);
  assert(MidiOutput::status().active_notes==2);
  MidiOutput::releaseLinked();assert(MidiOutput::status().active_notes==1);
  remote.type=HallVelocityEventType::NoteOff;MidiOutput::handleVelocityEvent(remote);
  assert(MidiOutput::status().active_notes==0);
  while(MidiTransport::available()<MidiTransport::kCapacity)MidiTransport::service();
  MidiUSB.packets.clear();
  HallVelocityEvent event;
  event.type = HallVelocityEventType::NoteOn;
  event.key_id = 61;
  event.velocity = 80;
  MidiOutput::handleVelocityEvent(event);
  assert(MidiOutput::status().active_notes == 1);
  event.key_id = 62;
  MidiOutput::handleVelocityEvent(event);
  assert(MidiOutput::status().active_notes == 2);
  event.type = HallVelocityEventType::Reset;
  MidiOutput::handleVelocityEvent(event);
  assert(MidiOutput::status().active_notes == 0);
  MidiTransport::service();
  assert(MidiUSB.packets.size() == 4);
  assert(MidiUSB.packets[2].header == 0x08 && MidiUSB.packets[3].header == 0x08);
  MidiOutput::handleVelocityEvent(event);
  MidiTransport::service();
  assert(MidiUSB.packets.size() == 4);  // Repeated reset is harmless.
  event.type = HallVelocityEventType::Pressure;
  MidiOutput::handleVelocityEvent(event);
  assert(MidiUSB.packets.size() == 4);
  event.type = HallVelocityEventType::NoteOn;
  event.key_id = 61;
  event.velocity = 80;
  MidiOutput::handleVelocityEvent(event);
  event.type = HallVelocityEventType::NoteOff;
  event.velocity = 53;
  MidiOutput::handleVelocityEvent(event);
  MidiTransport::service();
  assert(MidiUSB.packets.back().byte3 == 53);
  // All keys share a wire note safely; only the last release emits note-off.
  HexBoardContent::Key map[133] = {};
  for (auto& key : map) {
    key.count = 1;
    key.tones[0] = {60, 0};
  }
  MidiOutput::publishMap(map);
  MidiUSB.packets.clear();
  event.type = HallVelocityEventType::NoteOn;
  for (unsigned key = 0; key < 133; ++key) {
    event.key_id = key;
    MidiOutput::handleVelocityEvent(event);
  }
  assert(MidiOutput::status().active_notes == 133);
  MidiTransport::service();
  assert(MidiUSB.packets.size() == 1);
  event.type = HallVelocityEventType::NoteOff;
  for (unsigned key = 0; key < 132; ++key) {
    event.key_id = key;
    MidiOutput::handleVelocityEvent(event);
  }
  MidiTransport::service();
  assert(MidiUSB.packets.size() == 1);
  event.key_id = 132;
  MidiOutput::handleVelocityEvent(event);
  MidiTransport::service();
  assert(MidiUSB.packets.size() == 2 && MidiUSB.packets.back().header == 8);
  // Capture four precise voices; changing the map cannot redirect releases.
  map[0].count = 4;
  for (unsigned i = 0; i < 4; ++i)
    map[0].tones[i] = {60.25 + i, 0};
  MidiOutput::publishMap(map);
  event.key_id = 0;
  event.type = HallVelocityEventType::NoteOn;
  MidiOutput::handleVelocityEvent(event);
  MidiTransport::service();
  MusicalVoice voice;
  assert(MidiOutput::capturedVoice(4, voice) && voice.midi_pitch == 63.25 && voice.source_key == 0);
  auto capturedGeneration = voice.generation;
  map[0].count = 0;
  MidiOutput::publishMap(map);
  event.type = HallVelocityEventType::Pressure;
  event.travel16 = 40000;
  MidiOutput::handleVelocityEvent(event);
  assert(MidiOutput::capturedVoice(4, voice) && voice.generation == capturedGeneration);
  MidiUSB.packets.clear();
  MidiTransport::service();
  MidiUSB.packets.clear();
  event.type = HallVelocityEventType::NoteOff;
  MidiOutput::handleVelocityEvent(event);
  MidiTransport::service();
  assert(MidiUSB.packets.size() == 4);
  for (unsigned i = 0; i < 4; ++i)
    assert((MidiUSB.packets[i].byte1 & 0xf0) == 0x80 && MidiUSB.packets[i].byte2 == 60 + i);
  assert(!MidiOutput::capturedVoice(4, voice));
  // Fifteen fractional channels are finite. Exhaustion never steals a voice or
  // emits part of a chord; every accepted press remains releasable.
  for (unsigned i = 0; i < 16; ++i) {
    map[i].count = 1;
    map[i].tones[0] = {60.25, 0};
  }
  map[15].count = 4;
  for (unsigned i = 0; i < 4; ++i)
    map[15].tones[i] = {60.25 + i, 0};
  MidiOutput::publishMap(map);
  event.type = HallVelocityEventType::NoteOn;
  for (unsigned key = 0; key < 15; ++key) {
    event.key_id = key;
    MidiOutput::handleVelocityEvent(event);
    MidiTransport::service();
  }
  assert(MidiOutput::status().active_notes == 15);
  auto exhausted = MidiOutput::status().exhausted;
  event.key_id = 15;
  MidiOutput::handleVelocityEvent(event);
  assert(MidiOutput::status().active_notes == 15 &&
         MidiOutput::status().exhausted == exhausted + 1);
  event.type = HallVelocityEventType::Reset;
  MidiOutput::handleVelocityEvent(event);
  MidiTransport::service();
  assert(!MidiOutput::anyHeld() && MidiOutput::status().active_notes == 0);
  // Sequential presses rotate through available members rather than repeatedly
  // selecting channel 2. A released member goes behind unused members.
  MidiOutput::panic();
  map[0].count = 1; map[0].tones[0] = {60.25, 0};
  MidiOutput::publishMap(map);
  for (unsigned i = 0; i < 18; ++i) {
    event.key_id = 0; event.type = HallVelocityEventType::NoteOn;
    MidiOutput::handleVelocityEvent(event); MidiTransport::service();
    assert(MidiUSB.packets.back().byte1 == (0x90 | (1 + i % 15)));
    event.type = HallVelocityEventType::NoteOff;
    MidiOutput::handleVelocityEvent(event); MidiTransport::service();
  }
  MidiOutput::setMpeLowPriority(true);
  for (unsigned i = 0; i < 3; ++i) {
    event.type = HallVelocityEventType::NoteOn;
    MidiOutput::handleVelocityEvent(event); MidiTransport::service();
    assert(MidiUSB.packets.back().byte1 == 0x91);
    event.type = HallVelocityEventType::NoteOff;
    MidiOutput::handleVelocityEvent(event); MidiTransport::service();
  }
  MidiOutput::setMpeLowPriority(false);
  // Master joystick bend leaves fractional member bends intact. Sustain
  // reserves released MPE members until pedal-up, including generated notes.
  auto flushControllers=[](){while(MidiTransport::available()<MidiTransport::kCapacity)MidiTransport::service();};
  MidiOutput::panic();flushControllers();MidiOutput::setMpeLowPriority(true);
  map[0].count=map[1].count=1;map[0].tones[0]={60.25,0};map[1].tones[0]={61.5,0};MidiOutput::publishMap(map);
  event.key_id=0;event.type=HallVelocityEventType::NoteOn;MidiOutput::handleVelocityEvent(event);flushControllers();const auto fractional=bends[1];
  MidiOutput::performanceControls(true,32768,-32767,32767);flushControllers();assert(bends[1]==fractional);
  bool bent=false,sustained=false;for(const auto& p:MidiUSB.packets){bent|=p.byte1==0xe0&&p.byte2==127&&p.byte3==127;sustained|=p.byte1==0xb1&&p.byte2==64&&p.byte3==127;}assert(bent&&sustained);
  event.type=HallVelocityEventType::NoteOff;MidiOutput::handleVelocityEvent(event);flushControllers();
  event.key_id=1;event.type=HallVelocityEventType::NoteOn;MidiOutput::handleVelocityEvent(event);flushControllers();assert(MidiUSB.packets.back().byte1==0x92);
  MidiOutput::performanceControls(false,65535,0,0);flushControllers();event.type=HallVelocityEventType::NoteOff;MidiOutput::handleVelocityEvent(event);flushControllers();
  event.key_id=0;event.type=HallVelocityEventType::NoteOn;MidiOutput::handleVelocityEvent(event);flushControllers();assert(MidiUSB.packets.back().byte1==0x91);
  MidiOutput::performanceControls(false,65535,0,32767);flushControllers();MidiUSB.packets.clear();MidiOutput::panic();flushControllers();bool centered=false;for(const auto& p:MidiUSB.packets)centered|=p.byte1==0xe0&&p.byte2==0&&p.byte3==64;assert(centered);
  MidiOutput::setMpeLowPriority(false);
  MidiUSB.packets.clear();
  for (unsigned step=0;step<100;++step) {
    const int16_t value=step*32767/99;
    MidiOutput::performanceControls(false,65535,value,value);
    flushControllers();
  }
  unsigned masterBends=0,masterMods=0;
  for (const auto& packet : MidiUSB.packets) {
    masterBends+=packet.byte1==0xe0;
    masterMods+=packet.byte1==0xb0&&packet.byte2==1;
  }
  assert(masterBends==99&&masterMods==100);
  // Nobody reads USB for a while. Notes still start (the MIDI jack plays them),
  // and an app that then opens the port hears no old note and the right tuning.
  MidiOutput::performanceControls(false,65535,0,0);flushControllers();
  for(auto& key:map)key={};
  map[0].count=1;map[0].tones[0]={60.5,0};map[1].count=1;map[1].tones[0]={64.25,0};MidiOutput::publishMap(map);
  const auto strike=[&](unsigned key,bool on){event.key_id=key;event.type=on?HallVelocityEventType::NoteOn:HallVelocityEventType::NoteOff;MidiOutput::handleVelocityEvent(event);};
  strike(0,true);MidiUSB.writable=false;MidiTransport::service();fake_millis+=1000;MidiTransport::service();
  assert(!MidiTransport::listening());
  const auto refused=MidiOutput::status().exhausted;const auto started=MidiOutput::status().note_ons;
  for(unsigned i=0;i<3000;++i){strike(1,true);strike(1,false);MidiTransport::service();}
  assert(MidiOutput::status().exhausted==refused&&MidiOutput::status().note_ons==started+3000);
  MidiOutput::performanceControls(true,32768,16384,0);
  MidiUSB.packets.clear();MidiUSB.writable=true;
  do MidiTransport::service();while(MidiTransport::available()<MidiTransport::kCapacity);
  unsigned silenced=0;int pedal=-1,expression=-1,mod=-1;
  for(const auto& p:MidiUSB.packets){
    assert((p.byte1&0xf0)==0xb0||(p.byte1&0xf0)==0xe0);
    if((p.byte1&0xf0)==0xb0&&p.byte2==123)silenced|=1u<<(p.byte1&15);
    if(p.byte1==0xb0){if(p.byte2==64)pedal=p.byte3;if(p.byte2==11)expression=p.byte3;if(p.byte2==1)mod=p.byte3;}
  }
  assert(silenced==0xffff&&pedal==127&&expression==64&&mod==63);
  // Replay what the app was sent: the next note sounds at its own pitch.
  MidiOutput::performanceControls(false,32768,16384,0);strike(0,false);strike(0,true);
  do MidiTransport::service();while(MidiTransport::available()<MidiTransport::kCapacity);
  int range[16],heard[16],sounding=-1,soundingNote=0;std::fill(range,range+16,48);std::fill(heard,heard+16,8192);
  for(const auto& p:MidiUSB.packets){const unsigned channel=p.byte1&15;
    if((p.byte1&0xf0)==0xb0&&p.byte2==6)range[channel]=p.byte3;
    if((p.byte1&0xf0)==0xe0)heard[channel]=p.byte2|p.byte3<<7;
    if((p.byte1&0xf0)==0x90){sounding=int(channel);soundingNote=p.byte2;}}
  assert(sounding>0&&range[sounding]==2);
  assert(std::abs(soundingNote+(heard[sounding]-8192)*2./8192-60.5)<.001);
  strike(0,false);flushControllers();

  // USB and the MIDI OUT jack are two outputs with a switch each.
  const auto drain=[]{do MidiTransport::service();while(MidiTransport::available()<MidiTransport::kCapacity);for(unsigned i=0;i<200;++i)WiredMidi::service();};
  const auto clear=[&]{drain();MidiUSB.packets.clear();jack.clear();};
  const auto usbNotes=[](uint8_t kind){unsigned n=0;for(const auto& p:MidiUSB.packets)n+=(p.byte1&0xf0)==kind;return n;};
  const auto jackNotes=[](uint8_t kind){unsigned n=0;for(const auto& p:jack)n+=(p[0]&0xf0)==kind;return n;};
  clear();strike(0,true);strike(0,false);drain();
  assert(usbNotes(0x90)==1&&usbNotes(0x80)==1&&jackNotes(0x90)==1&&jackNotes(0x80)==1); // Both, until turned off.
  // Turning one off ends its held note first, then leaves it alone.
  strike(0,true);clear();MidiOutput::setUsb(false);drain();
  assert(!MidiOutput::usb()&&MidiOutput::trs()&&usbNotes(0x80)==1&&jackNotes(0x80)==1&&!MidiOutput::status().active_notes);
  clear();strike(1,true);strike(1,false);MidiOutput::performanceControls(true,20000,16384,0);drain();
  assert(MidiUSB.packets.empty()&&jackNotes(0x90)==1&&jackNotes(0x80)==1);
  // An app opening the port while USB is off hears silence and nothing else.
  MidiUSB.online=false;MidiTransport::service();clear();MidiUSB.online=true;drain();
  assert(MidiUSB.packets.size()==1&&MidiUSB.packets[0].byte2==123);
  // On again, it gets the pedal, controls and tuning it missed; the jack gets nothing.
  clear();MidiOutput::setUsb(true);drain();pedal=expression=mod=-1;unsigned ranges=0;
  for(const auto& p:MidiUSB.packets){ranges+=(p.byte1&0xf0)==0xb0&&p.byte2==6;
    if(p.byte1==0xb0){if(p.byte2==64)pedal=p.byte3;if(p.byte2==11)expression=p.byte3;if(p.byte2==1)mod=p.byte3;}}
  assert(pedal==127&&expression==39&&mod==63&&ranges&&jack.empty());
  MidiOutput::performanceControls(false,65535,0,0);
  // A jack with a long queue refuses notes while it is in use, and not once it is off.
  jackRoom=3000;auto refusedByJack=MidiOutput::status().exhausted;strike(1,true);strike(1,false);
  assert(MidiOutput::status().exhausted==refusedByJack+1);
  MidiOutput::setTrs(false);clear();strike(1,true);strike(1,false);drain();
  assert(MidiOutput::status().exhausted==refusedByJack+1&&usbNotes(0x90)==1&&jack.empty());
  // Both off: keys still count as held, and no notes start.
  MidiOutput::setUsb(false);clear();strike(1,true);
  assert(MidiOutput::anyHeld()&&!MidiOutput::status().active_notes&&!MidiOutput::status().enabled);
  strike(1,false);drain();assert(MidiUSB.packets.empty()&&jack.empty());
  // The jack alone, tuned: the first note after it is turned on has its range and bend.
  jackRoom=WiredIo::kMidiCapacity;MidiOutput::setTrs(true);strike(0,true);drain();
  std::fill(range,range+16,48);std::fill(heard,heard+16,8192);sounding=-1;
  for(const auto& p:jack){const unsigned channel=p[0]&15;
    if((p[0]&0xf0)==0xb0&&p[1]==6)range[channel]=p[2];
    if((p[0]&0xf0)==0xe0)heard[channel]=p[1]|p[2]<<7;
    if((p[0]&0xf0)==0x90){sounding=int(channel);soundingNote=p[1];}}
  assert(MidiUSB.packets.empty()&&sounding>0&&range[sounding]==2);
  assert(std::abs(soundingNote+(heard[sounding]-8192)*2./8192-60.5)<.001);
  strike(0,false);clear();
  // Learn in Sync reads key numbers over USB, with USB MIDI off too, and never from the jack.
  MidiOutput::setDelegated(true);clear();strike(0,true);strike(0,false);drain();
  assert(usbNotes(0x90)==1&&usbNotes(0x80)==1&&jack.empty());
  MidiOutput::setDelegated(false);MidiOutput::setUsb(true);
  std::cout << "MIDI reset releases held notes\n";
}
