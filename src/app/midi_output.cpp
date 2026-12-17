#include "midi_output.h"
#include "wired_midi.h"
#include "synth_output.h"
#include "performance.h"

#include <MIDIUSB.h>
#if defined(ARDUINO_ARCH_RP2040)
#include <USB.h>
#endif
#include <hardware/timer.h>

#include <cmath>
#include <algorithm>

#include "../musical/layout.h"
#include "../musical/pitch.h"
#include "midi_transport.h"

namespace {
using namespace HexBoardHardware;
struct Voice {
  uint8_t channel = 0, note = 0;
  MusicalVoice musical;
};
struct ActiveKey {
  uint8_t count = 0;
  Voice voices[4];
};
static constexpr unsigned kSourceKeys=kMainKeyCount*2;
ActiveKey active[kSourceKeys];
struct Generated {uint8_t channel=0,note=0;};
Generated generated[Arpeggio::kVoices];
HexBoardContent::Key mapping[kMainKeyCount];
bool held[kSourceKeys] = {};
bool delegatedSent[kSourceKeys] = {};
uint16_t references[16][128] = {};
uint16_t channelNotes[16] = {}, bends[16] = {};
bool bendConfigured[16] = {};
bool pedalHeld=false;uint16_t pedalChannels=0;int16_t masterBend=0,lastControllerBend=0;
int lastSustain=0,lastExpression=127,lastMod=0;
// Normal MPE returns released members to the back of the available order,
// matching HexBoard and preserving receiver-side release tails. Keep the
// ordering fixed-size; an unsuccessful chord must not consume any channels.
uint8_t memberOrder[15] = {2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15, 16};
bool mpeLowPriority = false;
MidiOutput::Status counters;
bool delegated = false;
bool usbOn = true, trsOn = true;  // The player's switch for each output.
uint32_t generation = 0;

void sendUsb(uint8_t kind, uint8_t channel, uint8_t a, uint8_t b) { MidiTransport::note(kind | (channel - 1), a, b); }
void sendTrs(uint8_t kind, uint8_t channel, uint8_t a, uint8_t b) { WiredMidi::send(kind | (channel - 1), a, b); }
void send(uint8_t kind, uint8_t channel, uint8_t a, uint8_t b) {
  // Keys delegated to Sync are raw key numbers, not notes: USB only, switch or not.
  if (usbOn || delegated) sendUsb(kind, channel, a, b);
  if (trsOn && !delegated) sendTrs(kind, channel, a, b);
}
bool playing() { return counters.enabled && (usbOn || trsOn); }
// A slow TRS queue holds back new notes only while TRS is in use.
bool trsReady() { return !trsOn || WiredMidi::canPress(); }
void release(unsigned key, uint8_t velocity) {
  auto& owner = active[key];
  for (unsigned i = 0; i < owner.count; ++i) {
    auto& voice = owner.voices[i];
    voice.musical.release_velocity = velocity;
    unsigned channel = voice.channel - 1;
    if (--references[channel][voice.note] == 0)
      send(0x80, voice.channel, voice.note, velocity);
    if(pedalHeld)pedalChannels|=1u<<channel;
    if (--channelNotes[channel] == 0 && channel > 0) {
      unsigned index = 0;
      while (index < 15 && memberOrder[index] != channel + 1) ++index;
      for (unsigned j = index + 1; j < 15; ++j) memberOrder[j - 1] = memberOrder[j];
      memberOrder[14] = channel + 1;
    }
    ++counters.note_offs;
  }
  owner.count = 0;
}
// RPN 0: +/-2 semitones.
void sendBendRange(void (*to)(uint8_t,uint8_t,uint8_t,uint8_t), unsigned channel) {
  to(0xb0, channel, 101, 0);
  to(0xb0, channel, 100, 0);
  to(0xb0, channel, 6, 2);
  to(0xb0, channel, 38, 0);
  to(0xb0, channel, 101, 127);
  to(0xb0, channel, 100, 127);
}
unsigned wireBend(unsigned channel, unsigned bend) {
  return channel==1?unsigned(std::max(0,std::min(16383,int(bend)+int(masterBend)*8191/32767))):bend;
}
// For an output that missed what went before: no sounding notes, then the
// controls and bends as they are now. The other output is left alone.
void announce(void (*to)(uint8_t,uint8_t,uint8_t,uint8_t)) {
  for (unsigned channel = 1; channel <= 16; ++channel) {
    to(0xb0, channel, 123, 0);
    to(0xb0, channel, 64, lastSustain > 0 ? 127 : 0);
    to(0xb0, channel, 11, lastExpression < 0 ? 127 : lastExpression);
    to(0xb0, channel, 1, std::max(0, lastMod));
    if (bendConfigured[channel - 1]) sendBendRange(to, channel);
    const unsigned wire = wireBend(channel, bends[channel - 1]);
    to(0xe0, channel, wire & 127, wire >> 7);
  }
}
void announceUsb() { if (usbOn) announce(sendUsb); }  // An app has just opened the port.
void configureBend(unsigned channel, unsigned bend) {
  if (bend == 8192 && bends[channel - 1] == 8192 && !(channel==1&&masterBend))
    return;
  if (!bendConfigured[channel - 1]) {
    // Each member channel is configured once per session.
    sendBendRange(send, channel);
    bendConfigured[channel - 1] = true;
  }
  if (bends[channel - 1] != bend) {
    const unsigned wire=wireBend(channel,bend);
    send(0xe0, channel, wire & 127, wire >> 7);
    bends[channel - 1] = bend;
  }
}
bool press(unsigned key, const HallVelocityEvent& event) {
  const auto& resolved = mapping[key%kMainKeyCount];
  if (!resolved.count || resolved.count>4 || MidiTransport::available() < MidiTransport::kReleaseReserve || !trsReady())
    return false;
  Voice assignments[4];
  uint16_t prospective[16], prospectiveBends[16];
  for (unsigned c = 0; c < 16; ++c) {
    prospective[c] = channelNotes[c]+((pedalChannels>>c)&1);
    prospectiveBends[c] = bends[c];
  }
  // Reserve the entire chord before sending anything. Exhaustion never steals a
  // held voice and never produces a partial chord.
  for (unsigned i = 0; i < resolved.count; ++i) {
    double pitch = resolved.tones[i].pitch;
    if (!std::isfinite(pitch) || pitch < 0 || pitch > 127)
      return false;
    int note = int(std::round(pitch));
    if (!std::isfinite(pitch) || note < 0 || note > 127)
      return false;
    int bend = 8192 + int(std::round((pitch - note) * 4096));
    unsigned channel = resolved.tones[i].channel;
    if (!channel && bend == 8192)
      channel = 1;
    if (!channel) {
      for (unsigned i = 0; i < 15; ++i) {
        unsigned member = mpeLowPriority ? i + 2 : memberOrder[i];
        if (!prospective[member - 1]) {
          channel = member;
          break;
        }
      }
    }
    if (!channel || channel > 16 ||
        (prospective[channel - 1] && prospectiveBends[channel - 1] != bend))
      return false;
    ++prospective[channel - 1];
    prospectiveBends[channel - 1] = bend;
    assignments[i].channel = channel;
    assignments[i].note = note;
  }
  ++generation;
  for (unsigned i = 0; i < resolved.count; ++i) {
    auto& voice = assignments[i];
    unsigned c = voice.channel - 1;
    voice.musical = {uint16_t(key * 4 + i + 1),
                     uint16_t(key),
                     generation,
                     event.high_t_us ? event.high_t_us : time_us_32(),
                     resolved.tones[i].pitch,
                     event.velocity,
                     0,
                     0};
    configureBend(voice.channel, prospectiveBends[c]);
    if (references[c][voice.note]++ == 0)
      send(0x90, voice.channel, voice.note, event.velocity);
    ++channelNotes[c];
    active[key].voices[i] = voice;
    ++counters.note_ons;
  }
  active[key].count = resolved.count;
  return true;
}
}  // namespace
namespace MidiOutput {
void begin() {
  HexBoardLayout::begin();
  MidiTransport::onReader(announceUsb);
  MidiUSB.setName("HexBoard Advanced MIDI");
  MidiUSB.begin();
#if defined(ARDUINO_ARCH_RP2040)
  // Arduino-Pico 5.6 accepts setCableName only after begin. Reconnect with the
  // final descriptors so macOS does not identify every board as virtual-cable.
  USB.disconnect();
  USB.setProduct("HexBoard Advanced");
#endif
  MidiUSB.setCableName(1, "HexBoard Advanced Main");
#if defined(ARDUINO_ARCH_RP2040)
  USB.connect();
#endif
  for (unsigned c = 0; c < 16; ++c)
    bends[c] = 8192;
  for (unsigned key = 0; key < kMainKeyCount; ++key) {
    auto note = HexBoardLayout::noteForKey(key);
    mapping[key].count = note.valid ? 1 : 0;
    mapping[key].tones[0].pitch = note.midi_note;
  }
}
void restoreDefaultLayout() {
  Performance::tuningPeriod(1200);
  HexBoardLayout::rebuildWickiHayden();
  for(unsigned key=0;key<kMainKeyCount;++key){
    const auto note=HexBoardLayout::noteForKey(key);
    mapping[key]={};mapping[key].count=note.valid?1:0;mapping[key].tones[0].pitch=note.midi_note;
  }
  SynthOutput::publishMap(mapping);
}
void publishMap(const HexBoardContent::Key* keys) {
  SynthOutput::publishMap(keys);
  // Captured voices stay untouched: releases and pressure keep their old pitch.
  for (unsigned key = 0; key < kMainKeyCount; ++key)
    mapping[key] = keys[key];
}
const HexBoardContent::Key* currentMap(){return mapping;}
void setMpeLowPriority(bool value) { mpeLowPriority = value; }
bool holds(unsigned key){return key<kSourceKeys&&held[key];}
bool anyHeld() {
  for (bool down : held)
    if (down)
      return true;
  return false;
}
bool capturedVoice(uint16_t id, MusicalVoice& out) {
  if (!id || id > kSourceKeys * 4)
    return false;
  unsigned key = (id - 1) / 4, tone = (id - 1) % 4;
  if (tone >= active[key].count)
    return false;
  out = active[key].voices[tone].musical;
  return true;
}
void setDelegated(bool value) {
  if (delegated == value)
    return;
  panic();
  delegated = value;
  for (auto& configured : bendConfigured)
    configured = false;
}
KeyObserver keyObserver=nullptr;
void setKeyObserver(KeyObserver observer){keyObserver=observer;}
void handleEvent(const HallVelocityEvent& event) {
  if(keyObserver&&(event.type==HallVelocityEventType::Reset||event.key_id<kMainKeyCount))
    keyObserver(event,event.key_id<kMainKeyCount?&mapping[event.key_id]:nullptr);
  Performance::input(event,event.key_id<kSourceKeys?&mapping[event.key_id%kMainKeyCount]:nullptr);
  if(!Performance::synth())SynthOutput::handleVelocityEvent(event);
  if (event.type == HallVelocityEventType::Reset) {
    for (unsigned key = 0; key < kMainKeyCount; ++key) {
      if (delegated && delegatedSent[key]) {
        unsigned index = HexBoardContent::contentKeyFromHall(key);
        send(0x80, index / 100 + 1, index % 100, 0);
      }
      delegatedSent[key] = false;
      held[key] = false;
      release(key, 0);
    }
    return;
  }
  if (event.key_id >= kSourceKeys) {
    ++counters.skipped;
    return;
  }
  unsigned key = event.key_id;
  if(delegated && key>=kMainKeyCount){++counters.skipped;return;}
  if (event.type == HallVelocityEventType::NoteOn)
    held[key] = true;
  if (event.type == HallVelocityEventType::NoteOff)
    held[key] = false;
  if(Performance::midi()&&!delegated)return;
  if (event.type == HallVelocityEventType::NoteOn && event.high_t_us) {
    uint32_t age = time_us_32() - event.high_t_us;
    if (age < 10000000 && age > counters.max_event_age_us)
      counters.max_event_age_us = age;
  }
  if (delegated) {
    unsigned index = HexBoardContent::contentKeyFromHall(key);
    if (event.type == HallVelocityEventType::NoteOn && !delegatedSent[key]) {
      if (MidiTransport::available() > MidiTransport::kReleaseReserve) {
        send(0x90, index / 100 + 1, index % 100, 127);
        delegatedSent[key] = true;
      } else
        ++counters.exhausted;
    }
    if (event.type == HallVelocityEventType::NoteOff && delegatedSent[key]) {
      send(0x80, index / 100 + 1, index % 100, 0);
      delegatedSent[key] = false;
    }
    return;
  }
  if (event.type == HallVelocityEventType::NoteOff) {
    release(key, event.velocity);
    return;
  }
  if (!playing()) {
    ++counters.skipped;
    return;
  }
  if (event.type == HallVelocityEventType::Pressure) {
    if (MidiTransport::available() < MidiTransport::kReleaseReserve) {
      ++counters.skipped;
      return;
    }
    uint8_t pressure = (uint32_t(event.travel16) * 127 + 32767) / 65535;
    for (unsigned i = 0; i < active[key].count; ++i) {
      active[key].voices[i].musical.pressure16 = event.travel16;
      auto voice = active[key].voices[i];
      send(0xa0, voice.channel, voice.note, pressure);
    }
    ++counters.pressure_events;
    return;
  }
  if (event.type != HallVelocityEventType::NoteOn)
    return;
  release(key, 0);
  if (!mapping[key%kMainKeyCount].count) {
    ++counters.skipped;
    return;
  }
  if (!press(key, event)) {
    ++counters.exhausted;
    ++counters.skipped;
  }
}
void handleVelocityEvent(const HallVelocityEvent& e) {
  if(e.type==HallVelocityEventType::Reset || e.key_id<kMainKeyCount)handleEvent(e);
  else ++counters.skipped;
}
void releaseLinked() {
  Performance::releaseLinked();
  SynthOutput::releaseLinked();
  for(unsigned key=kMainKeyCount;key<kSourceKeys;++key){held[key]=false;release(key,0);}
}
void handleLinkedEvent(const HallVelocityEvent& source) {
  if(source.type==HallVelocityEventType::Reset){releaseLinked();return;}
  if(source.key_id>=kMainKeyCount){++counters.skipped;return;}
  HallVelocityEvent event=source;event.key_id+=kMainKeyCount;
  handleEvent(event);
}
void performanceControls(bool sustain,uint16_t expression,int16_t modulation,int16_t bend){

 if(!playing()||delegated||MidiTransport::available()<MidiTransport::kReleaseReserve+64)return;
 const int expr=(unsigned(expression)*127+32767)/65535,mod=std::max(0,int(modulation))*127/32767;
 auto cc=[&](unsigned id,unsigned value){for(unsigned channel=1;channel<=16;++channel)send(0xb0,channel,id,value);};
 if(lastSustain!=int(sustain)){cc(64,sustain?127:0);lastSustain=sustain;}
 pedalHeld=sustain;if(!sustain)pedalChannels=0;
 if(expr!=lastExpression){cc(11,expr);lastExpression=expr;}
 if(mod!=lastMod){cc(1,mod);lastMod=mod;}
 if(bend!=lastControllerBend){
  // MPE master bend adds to member-channel fractional tuning. Never overwrite
  // the captured per-note member bends with a global joystick value.
  masterBend=bend;configureBend(1,bends[0]);const unsigned wire=wireBend(1,bends[0]);send(0xe0,1,wire&127,wire>>7);lastControllerBend=bend;
 }
}
void panic() {
  if(masterBend)send(0xe0,1,0,64);
  if(pedalHeld)for(unsigned c=1;c<=16;++c)send(0xb0,c,64,0);pedalHeld=false;pedalChannels=0;lastSustain=0;lastExpression=lastMod=-1;lastControllerBend=0;masterBend=0;
  Performance::clear();
  SynthOutput::panic();
  // Enough queue space is reserved by bounded host RX before ordinary output.
  for (unsigned key = 0; key < kSourceKeys; ++key) {
    if (delegated && delegatedSent[key]) {
      unsigned index = HexBoardContent::contentKeyFromHall(key);
      send(0x80, index / 100 + 1, index % 100, 0);
    }
    delegatedSent[key] = false;
    held[key]=false;
    release(key, 0);
  }
  for(unsigned slot=0;slot<Arpeggio::kVoices;++slot)performanceOff(slot);
  for (unsigned c = 0; c < 16; ++c)
    if (bends[c] != 8192)
      configureBend(c + 1, 8192);
  for (unsigned i = 0; i < 15; ++i) memberOrder[i] = i + 2;
  ++counters.panic_count;
}
void setEnabled(bool value) {
  if (!value && counters.enabled)
    panic();
  counters.enabled = value;
}
bool enabled() {
  return counters.enabled;
}
// Off ends its notes while it still sends; on starts from the state it missed.
void setUsb(bool on) {
  if (on == usbOn) return;
  if (!on && counters.enabled) panic();
  usbOn = on;
  if (on) announce(sendUsb);
}
void setTrs(bool on) {
  if (on == trsOn) return;
  if (!on && counters.enabled) panic();
  trsOn = on;
  if (on) announce(sendTrs);
}
bool usb() { return usbOn; }
bool trs() { return trsOn; }
Status status() {
  auto out = counters;
  out.enabled = playing();
  out.connected = MidiUSB.connected();
  out.delegated = delegated;
  out.transport_rejected = MidiTransport::rejected();
  out.active_notes = 0;
  for (const auto& owner : active)
    out.active_notes += owner.count;
  for(const auto& voice:generated)out.active_notes+=voice.channel!=0;
  return out;
}
bool performanceOn(unsigned slot,double pitch,uint8_t velocity,uint16_t pressure,uint8_t channel){
 if(!std::isfinite(pitch)||pitch<0||pitch>127)return false;
 return performanceOnPrepared(slot,MusicalPitch::midiQ24(pitch),velocity,pressure,channel);
}
bool performanceOnPrepared(unsigned slot,int32_t pitch,uint8_t velocity,uint16_t pressure,uint8_t requestedChannel){
 if(slot>=Arpeggio::kVoices||generated[slot].channel||!playing()||delegated||pitch<0||pitch>127*(1<<24)||requestedChannel>16||MidiTransport::available()<MidiTransport::kReleaseReserve+8||!trsReady())return false;
 const unsigned note=MusicalPitch::noteForQ24(pitch),bend=MusicalPitch::bendForQ24(pitch);
 unsigned channel=requestedChannel;
 if(!channel&&bend==8192)channel=1;
 if(!channel)for(unsigned i=0;i<15;++i){const unsigned candidate=mpeLowPriority?i+2:memberOrder[i];if(!channelNotes[candidate-1]&&!(pedalChannels&(1u<<(candidate-1)))){channel=candidate;break;}}
 if(!channel||((channelNotes[channel-1]||(pedalChannels&(1u<<(channel-1))))&&bends[channel-1]!=bend))return false;
 configureBend(channel,bend);
 if(references[channel-1][note]++==0)send(0x90,channel,note,velocity);
 ++channelNotes[channel-1];generated[slot]={uint8_t(channel),uint8_t(note)};++counters.note_ons;
 performancePressure(slot,pressure);return true;
}
void performanceOff(unsigned slot){
 if(slot>=Arpeggio::kVoices||!generated[slot].channel)return;
 const auto voice=generated[slot];const unsigned channel=voice.channel-1;
 if(--references[channel][voice.note]==0)send(0x80,voice.channel,voice.note,0);
 if(pedalHeld)pedalChannels|=1u<<channel;
 if(--channelNotes[channel]==0&&channel>0){unsigned at=0;while(at<15&&memberOrder[at]!=voice.channel)++at;for(unsigned j=at+1;j<15;++j)memberOrder[j-1]=memberOrder[j];memberOrder[14]=voice.channel;}
 generated[slot]={};++counters.note_offs;
}
void performancePressure(unsigned slot,uint16_t pressure){
 if(slot>=Arpeggio::kVoices||MidiTransport::available()<MidiTransport::kReleaseReserve)return;
 const auto voice=generated[slot];if(voice.channel)send(0xa0,voice.channel,voice.note,(uint32_t(pressure)*127+32767)/65535);
}
void printStatus(Stream& out) {
  const auto s = status();
  out.print("midi,status,enabled=");
  out.print(s.enabled ? 1 : 0);
  out.print(",connected=");
  out.print(s.connected ? 1 : 0);
  out.print(",listening=");
  out.print(MidiTransport::listening() ? 1 : 0);
  out.print(",channel=");
  out.print(s.channel);
  out.print(",active=");
  out.print(s.active_notes);
  out.print(",note_ons=");
  out.print(s.note_ons);
  out.print(",note_offs=");
  out.print(s.note_offs);
  out.print(",pressure=");
  out.print(s.pressure_events);
  out.print(",skipped=");
  out.print(s.skipped);
  out.print(",panic=");
  out.print(s.panic_count);
  out.print(",exhausted=");
  out.print(s.exhausted);
  out.print(",transport_rejected=");
  out.print(s.transport_rejected);
  out.print(",max_event_age_us=");
  out.print(s.max_event_age_us);
  out.print(",delegated=");
  out.print(s.delegated ? 1 : 0);
  out.print(",usb=");
  out.print(usbOn ? 1 : 0);
  out.print(",trs=");
  out.println(trsOn ? 1 : 0);
}
}  // namespace MidiOutput
