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
#include "dynamic_tuning.h"
#include "note_sources.h"

namespace {
using namespace HexBoardHardware;
struct Voice {
  uint8_t channel = 0, note = 0;
  bool member = false;   // The channel is its own, from the MPE pool.
  uint8_t pressure = 0;  // 0 to 127, as last played.
  MusicalVoice musical;
};
struct ActiveKey {
  uint8_t count = 0;
  Voice voices[4];
};
static constexpr unsigned kSourceKeys=NoteSources::kCount;
ActiveKey active[kSourceKeys];
struct Generated {uint8_t channel=0,note=0;bool member=false;uint8_t pressure=0;};
Generated generated[Arpeggio::kVoices];
HexBoardContent::Key mapping[kMainKeyCount];
bool held[kSourceKeys] = {};
bool delegatedSent[kSourceKeys] = {};
uint16_t references[16][128] = {};
uint16_t channelNotes[16] = {}, bends[16] = {};
bool bendConfigured[16] = {};
uint8_t channelPressure[16] = {};  // The channel pressure each channel last sent.
MidiOutput::Config settings;
// The player's tuning has pitches between the twelve; and its steps, for MPE Off.
bool microtonal = false;
struct Steps { int divisions = 12, zero = 60; int64_t period = int64_t(12) << 24; } steps;
// What the receiver has been told: that MPE is on, and whether a change waits.
bool zoned = false, setupDue = false, settling = false;
uint32_t setupSince = 0;
constexpr uint32_t kSetupSettleMs = 250;  // Turning through a setting sends its last value.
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
// Dynamic JI: a member channel whose note it tunes. The channel's bend follows
// that note as the chord changes, gliding like the synth's voices, and through
// its release tail until the channel plays something else or the note is gone.
struct Follow {
  int note = -1;           // DynamicTuning's note, or -1.
  uint8_t key = 0;         // The MIDI note number sent.
  double nominal = 0;      // The tone's own pitch (MIDI).
  float from = 0, to = 0;  // Offset in cents, gliding from one to the other.
  uint32_t start = 0;
  uint16_t glide = 0;
  float at(uint32_t now) const {
    const uint32_t t = now - start;
    return !glide || t >= glide ? to : from + (to - from) * float(t) / glide;
  }
};
Follow follows[16];
constexpr float kGlideCents = 0.5f;  // Smaller moves ride a glide in progress, as the synth's do.

MidiOutput::UsbMonitor usbMonitor = nullptr;
void (*panicked)() = nullptr;
void sendUsb(uint8_t kind, uint8_t channel, uint8_t a, uint8_t b) {
  MidiTransport::note(kind | (channel - 1), a, b);
  if (usbMonitor) usbMonitor(kind | (channel - 1), a, b);
}
void sendTrs(uint8_t kind, uint8_t channel, uint8_t a, uint8_t b) { WiredMidi::send(kind | (channel - 1), a, b); }
void send(uint8_t kind, uint8_t channel, uint8_t a, uint8_t b) {
  // Keys delegated to Sync are raw key numbers, not notes: USB only, switch or not.
  if (usbOn || delegated) sendUsb(kind, channel, a, b);
  if (trsOn && !delegated) sendTrs(kind, channel, a, b);
}
bool playing() { return counters.enabled && (usbOn || trsOn); }
// A slow TRS queue holds back new notes only while TRS is in use.
bool trsReady() { return !trsOn || WiredMidi::canPress(); }
// MPE while it is on, or while Auto finds the tuning needs it.
bool spread() {
  return settings.mpe == MidiOutput::Config::On ||
         (settings.mpe == MidiOutput::Config::Auto && (microtonal || DynamicTuning::enabled()));
}
// The stick bends channel 1, two semitones each way as on the synth, and as MPE's
// main channel has it. The player sets the note channels' range.
unsigned rangeOf(unsigned channel) { return channel == 1 ? 2 : settings.bendRange; }
unsigned bendOf(double semitones, unsigned channel) {
  return unsigned(std::max(0, std::min(16383, 8192 + int(std::lround(semitones * 8192 / rangeOf(channel))))));
}
bool polyPressure(bool member) {
  return settings.aftertouch == MidiOutput::Config::Poly || (settings.aftertouch == MidiOutput::Config::Matched && !member);
}
void sendChannelPressure(unsigned c, uint8_t value) {
  if (value == channelPressure[c]) return;
  channelPressure[c] = value;
  if (usbOn) sendUsb(0xd0, c + 1, value, 0);
  if (trsOn) WiredMidi::pressure(c, value);
}
// Notes that share a channel share its pressure: the hardest pressed one's.
uint8_t hardest(unsigned channel) {
  uint8_t most = 0;
  for (const auto& owner : active)
    for (unsigned i = 0; i < owner.count; ++i)
      if (owner.voices[i].channel == channel) most = std::max(most, owner.voices[i].pressure);
  for (const auto& voice : generated)
    if (voice.channel == channel) most = std::max(most, voice.pressure);
  return most;
}
template<class T> void playPressure(T& voice, uint16_t pressure16) {
  const uint8_t was = voice.pressure, value = voice.pressure = (uint32_t(pressure16) * 127 + 32767) / 65535;
  if (settings.aftertouch == MidiOutput::Config::None) return;
  if (polyPressure(voice.member)) { send(0xa0, voice.channel, voice.note, value); return; }
  const unsigned c = voice.channel - 1;
  if (channelNotes[c] < 2 || value >= channelPressure[c]) sendChannelPressure(c, value);
  else if (was >= channelPressure[c]) sendChannelPressure(c, hardest(c + 1));
}
// A channel's first note starts without the pressure of the one before it.
void clearPressure(unsigned channel) {
  const unsigned c = channel - 1;
  if (channelNotes[c] || !(channelPressure[c] || (trsOn && WiredMidi::pressureWaiting(c)))) return;
  send(0xd0, channel, 0, 0);
  channelPressure[c] = 0;
}
// A shared channel's pressure without a note that has ended. A note with a
// channel of its own keeps its pressure through its release.
void easePressure(unsigned channel, bool member) {
  if (!member && channelPressure[channel - 1] && MidiTransport::available() >= MidiTransport::kReleaseReserve)
    sendChannelPressure(channel - 1, hardest(channel));
}
void release(unsigned key, uint8_t velocity) {
  auto& owner = active[key];
  const unsigned count = owner.count;
  owner.count = 0;
  for (unsigned i = 0; i < count; ++i) {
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
    easePressure(voice.channel, voice.member);
    ++counters.note_offs;
  }
}
using Send = void (*)(uint8_t, uint8_t, uint8_t, uint8_t);
void sendRpn(Send to, unsigned channel, uint8_t id, uint8_t value) {
  to(0xb0, channel, 101, 0);
  to(0xb0, channel, 100, id);
  to(0xb0, channel, 6, value);
  to(0xb0, channel, 38, 0);
  to(0xb0, channel, 101, 127);
  to(0xb0, channel, 100, 127);
}
void sendBendRange(Send to, unsigned channel) { sendRpn(to, channel, 0, rangeOf(channel)); }
// The MPE Configuration Message: how many note channels follow channel 1; 0 ends
// MPE. A receiver that knows it ends its notes and resets its bend ranges.
void sendZone(Send to, unsigned channels) { sendRpn(to, 1, 6, channels); }
// A retune: USB as it is, and the jack's latest bend once it is idle.
bool retune(unsigned channel, unsigned bend) {
  if (usbOn && MidiTransport::available() < MidiTransport::kReleaseReserve + 64) return false;
  if (usbOn) sendUsb(0xe0, channel, bend & 127, bend >> 7);
  if (trsOn) WiredMidi::bend(channel - 1, bend);
  bends[channel - 1] = bend;
  ++counters.ji_retunes;
  return true;
}
// Each service, and after a note: every followed channel's bend to where its
// note sounds now. No room leaves the rest for the next service.
void followTuning(uint32_t now) {
  if (!playing() || delegated) return;
  for (unsigned c = 1; c < 16; ++c) {
    auto& f = follows[c];
    if (f.note < 0) continue;
    const float target = DynamicTuning::offset(f.note);
    if (std::isnan(target)) { f.note = -1; continue; }  // Gone: the note keeps its pitch.
    if (target != f.to) {
      if (std::fabs(target - f.to) > kGlideCents) { f.from = f.at(now); f.to = target; f.start = now; f.glide = DynamicTuning::glideMs(); }
      else { f.from += target - f.to; f.to = target; }
    }
    const unsigned bend = bendOf(f.nominal + f.at(now) / 100.0 - f.key, c + 1);
    if (bend != bends[c] && !retune(c + 1, bend)) return;
  }
}
// A note channel no note uses, or 0.
unsigned freeMember(const uint16_t* occupied) {
  for (unsigned i = 0; i < 15; ++i) {
    const unsigned member = mpeLowPriority ? i + 2 : memberOrder[i];
    if (member <= settings.channels + 1u && !occupied[member - 1]) return member;
  }
  return 0;
}
// The channel takes a new note: followed (note >= 0) or not. Another channel
// left following the same note (its old tail) keeps its pitch.
void claim(unsigned channel, int note, uint8_t key, double nominal, float cents) {
  if (note >= 0) for (auto& f : follows) if (f.note == note) f.note = -1;
  auto& f = follows[channel - 1];
  f = Follow{};
  if (note < 0) return;
  f.note = note; f.key = key; f.nominal = nominal; f.from = f.to = cents; f.start = millis();
}
// Dynamic JI hears a key as it arrives, before the synth or MIDI plays it.
void hear(unsigned key) {
  const auto& m = NoteSources::entry(key, mapping);
  if (!m.count || m.count > 4) return;
  for (unsigned t = 0; t < m.count; ++t)
    if (!std::isfinite(m.tones[t].pitch) || m.tones[t].pitch < 0 || m.tones[t].pitch > 127) return;
  const uint32_t now = millis();
  for (unsigned t = 0; t < m.count; ++t) DynamicTuning::press(key, t, MusicalSpi::logHzForMidi(m.tones[t].pitch), now);
}
unsigned wireBend(unsigned channel, unsigned bend) {
  return channel==1?unsigned(std::max(0,std::min(16383,int(bend)+int(masterBend)*8191/32767))):bend;
}
// For an output that missed what went before: no sounding notes, then the
// controls and bends as they are now. The other output is left alone.
void announce(Send to) {
  if (zoned) sendZone(to, settings.channels);
  for (unsigned channel = 1; channel <= 16; ++channel) {
    to(0xb0, channel, 123, 0);
    to(0xb0, channel, 64, lastSustain > 0 ? 127 : 0);
    to(0xb0, channel, 11, lastExpression < 0 ? 127 : lastExpression);
    to(0xb0, channel, 1, std::max(0, lastMod));
    if (bendConfigured[channel - 1]) sendBendRange(to, channel);
    const unsigned wire = wireBend(channel, bends[channel - 1]);
    to(0xe0, channel, wire & 127, wire >> 7);
    if (channelPressure[channel - 1]) to(0xd0, channel, channelPressure[channel - 1], 0);
  }
}
void announceUsb() { if (usbOn) announce(sendUsb); }  // An app has just opened the port.
// moves: the note's bend will follow Dynamic JI, so its range goes out even unbent.
void configureBend(unsigned channel, unsigned bend, bool moves = false) {
  if (bend == 8192 && bends[channel - 1] == 8192 && !(channel==1&&masterBend) && !moves)
    return;
  if (!bendConfigured[channel - 1]) {
    // Each channel is told its range once, until the range changes.
    sendBendRange(send, channel);
    bendConfigured[channel - 1] = true;
  }
  if (bends[channel - 1] != bend) {
    const unsigned wire=wireBend(channel,bend);
    send(0xe0, channel, wire & 127, wire >> 7);
    bends[channel - 1] = bend;
  }
}
// The receiver hears about MPE only between notes, as the message would end them.
// Until then each channel's bend range goes ahead of its first bent note.
bool setupWaits() { return setupDue || spread() != zoned; }
bool setUp() {
  if (pedalChannels || MidiTransport::available() < MidiTransport::kReleaseReserve + 256 || (trsOn && !WiredMidi::canSetUp())) return false;
  for (auto notes : channelNotes) if (notes) return false;
  const bool on = spread();
  if (on || zoned || settings.mpe == MidiOutput::Config::Off) sendZone(send, on ? settings.channels : 0);
  if (on)
    for (unsigned channel = 1; channel <= settings.channels + 1u; ++channel) {
      sendBendRange(send, channel);
      const unsigned wire = wireBend(channel, 8192);
      send(0xe0, channel, wire & 127, wire >> 7);
      send(0xd0, channel, 0, 0);
      bendConfigured[channel - 1] = true;
      bends[channel - 1] = 8192;
      channelPressure[channel - 1] = 0;
      follows[channel - 1] = Follow{};
    }
  zoned = on;
  setupDue = settling = false;
  return true;
}
void serviceSetup(uint32_t now) {
  if (!setupWaits()) { settling = false; return; }
  if (!settling) { settling = true; setupSince = now; }
  if (now - setupSince >= kSetupSettleMs) setUp();
}
// MPE Off: the note number of a tone's step, counted from the tuning's reference
// note, or -1 past MIDI's 128. A fixed note is itself.
int stepNote(const HexBoardContent::Tone& tone, int periods = 0) {
  const int note = tone.degree == HexBoardContent::kNoDegree
                       ? int(MusicalPitch::noteForQ24(tone.pitch.q24)) + 12 * periods
                       : steps.zero + (tone.octave - 4 + periods) * steps.divisions + tone.degree;
  return note < 0 || note > 127 ? -1 : note;
}
// Every MIDI note, tail and bend. The synth, the arpeggiator and held keys go on.
void endNotes() {
  for (unsigned key = 0; key < kSourceKeys; ++key) release(key, 0);
  for (unsigned slot = 0; slot < Arpeggio::kVoices; ++slot) MidiOutput::performanceOff(slot);
  for (auto& f : follows) f = Follow{};
  for (unsigned c = 0; c < 16; ++c) {
    if (bends[c] != 8192) configureBend(c + 1, 8192);
    sendChannelPressure(c, 0);
  }
  for (unsigned i = 0; i < 15; ++i) memberOrder[i] = i + 2;
}
bool press(unsigned key, const HallVelocityEvent& event) {
  const auto& resolved = NoteSources::entry(key, mapping);
  if (!resolved.count || resolved.count>4 || MidiTransport::available() < MidiTransport::kReleaseReserve || !trsReady())
    return false;
  if (setupWaits()) setUp();
  const bool mpe = spread(), off = settings.mpe == MidiOutput::Config::Off;
  Voice assignments[4];
  int tuned[4];
  float offsets[4] = {};
  uint16_t prospective[16], prospectiveBends[16];
  bool followed[16];
  for (unsigned c = 0; c < 16; ++c) {
    prospective[c] = channelNotes[c]+((pedalChannels>>c)&1);
    prospectiveBends[c] = bends[c];
    followed[c] = follows[c].note >= 0 && prospective[c];  // Its note sounds, held or under the pedal.
  }
  // Reserve the entire chord before sending anything. Exhaustion never steals a
  // held voice and never produces a partial chord.
  for (unsigned i = 0; i < resolved.count; ++i) {
    double pitch = resolved.tones[i].pitch;
    if (!std::isfinite(pitch) || pitch < 0 || pitch > 127)
      return false;
    // Dynamic JI's tones play at its pitch, each on a channel of its own so it
    // can move. A tone with a channel of its own in the content, or with no
    // channel left, plays at the tuning's pitch.
    tuned[i] = off || resolved.tones[i].channel ? -1 : DynamicTuning::noteFor(key, i, MusicalSpi::logHzForMidi(pitch));
    unsigned channel = 0;
    if (tuned[i] >= 0) {
      offsets[i] = DynamicTuning::offset(tuned[i]);
      const double sounding = pitch + offsets[i] / 100.0;
      if (!std::isnan(offsets[i]) && sounding >= 0 && sounding <= 127 && (channel = freeMember(prospective))) pitch = sounding;
      else tuned[i] = -1;
    }
    bool member = channel != 0;
    if (off && !resolved.tones[i].channel) {
      const int step = stepNote(resolved.tones[i]);
      if (step < 0) return false;
      pitch = step;
      channel = 1;
    }
    int note = int(std::round(pitch));
    if (!std::isfinite(pitch) || note < 0 || note > 127)
      return false;
    // A note of the twelve needs no bend. It takes a channel of its own with MPE,
    // while there is one, and shares channel 1 otherwise.
    const bool plain = std::lround((pitch - note) * 4096) == 0;
    if (!channel) channel = resolved.tones[i].channel;
    if (!channel && plain && !mpe) channel = 1;
    if (!channel) { channel = freeMember(prospective); member = channel != 0; }
    if (!channel && plain) channel = 1;
    const unsigned bend = channel ? bendOf(pitch - note, channel) : 8192;
    if (!channel || channel > 16 ||
        (prospective[channel - 1] && (prospectiveBends[channel - 1] != bend || followed[channel - 1] || tuned[i] >= 0)))
      return false;
    ++prospective[channel - 1];
    prospectiveBends[channel - 1] = bend;
    followed[channel - 1] |= tuned[i] >= 0;
    assignments[i].channel = channel;
    assignments[i].note = note;
    assignments[i].member = member;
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
    configureBend(voice.channel, prospectiveBends[c], tuned[i] >= 0);
    clearPressure(voice.channel);
    if (!channelNotes[c] || tuned[i] >= 0) claim(voice.channel, tuned[i], voice.note, resolved.tones[i].pitch, offsets[i]);
    if (references[c][voice.note]++ == 0)
      send(0x90, voice.channel, voice.note, event.velocity);
    ++channelNotes[c];
    active[key].voices[i] = voice;
    ++counters.note_ons;
  }
  active[key].count = resolved.count;
  followTuning(millis());  // The notes already sounding move to the new chord now.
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
  DynamicTuning::onService(followTuning);
  for (unsigned key = 0; key < kMainKeyCount; ++key) {
    auto note = HexBoardLayout::noteForKey(key);
    mapping[key].count = note.valid ? 1 : 0;
    mapping[key].tones[0].pitch = note.midi_note;
  }
}
void restoreDefaultLayout() {
  Performance::tuningPeriod(1200);
  steps = {};
  microtonal = false;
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
  microtonal = false;
  for (unsigned key = 0; key < kMainKeyCount; ++key) {
    mapping[key] = keys[key];
    for (unsigned t = 0; t < mapping[key].count && t < 4; ++t) {
      const auto& tone = mapping[key].tones[t];
      microtonal |= !tone.channel && tone.pitch >= 0 && MusicalPitch::bendForQ24(tone.pitch.q24) != 8192;
    }
  }
}
void setSteps(unsigned divisions, int zero, double periodCents) {
  steps = {int(divisions), zero, std::max<int64_t>(1, std::llround(periodCents / 100 * (1 << 24)))};
}
const HexBoardContent::Key* currentMap(){return mapping;}
void setMpeLowPriority(bool value) { mpeLowPriority = value; }
bool holds(unsigned key){return key<kSourceKeys&&held[key];}
static_assert(kLinkedKey==kMainKeyCount,"Linked keys follow this board's");
unsigned heldKeys(uint16_t* keys,unsigned capacity){
  unsigned n=0;
  if(!delegated)for(unsigned key=0;key<kSourceKeys&&n<capacity;++key)if(held[key]&&NoteSources::entry(key,mapping).count)keys[n++]=uint16_t(key);
  return n;
}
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
  announceSetup();
}
KeyObserver keyObserver=nullptr;
void setKeyObserver(KeyObserver observer){keyObserver=observer;}
void handleEvent(const HallVelocityEvent& event) {
  if(keyObserver&&(event.type==HallVelocityEventType::Reset||event.key_id<kMainKeyCount))
    keyObserver(event,event.key_id<kMainKeyCount?&mapping[event.key_id]:nullptr);
  Performance::input(event,event.key_id<kSourceKeys?&NoteSources::entry(event.key_id,mapping):nullptr);
  // Dynamic JI hears each key once, for every output; with the arpeggiator on
  // it hears the arpeggiator's chord instead.
  if(event.type==HallVelocityEventType::NoteOn&&event.key_id<kSourceKeys&&DynamicTuning::enabled()&&!Performance::synth()&&!Performance::midi())hear(event.key_id);
  if(!Performance::synth()&&NoteSources::plays(event.key_id,NoteSources::ToSynth))SynthOutput::handleVelocityEvent(event);
  if(event.type==HallVelocityEventType::NoteOff&&event.key_id<kSourceKeys)DynamicTuning::release(event.key_id,millis());
  if (event.type == HallVelocityEventType::Reset) {
    DynamicTuning::reset();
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
  if(!NoteSources::plays(key,NoteSources::ToMidi))return;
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
    for (unsigned i = 0; i < active[key].count; ++i) {
      auto& voice = active[key].voices[i];
      voice.musical.pressure16 = event.travel16;
      playPressure(voice, event.travel16);
    }
    ++counters.pressure_events;
    return;
  }
  if (event.type != HallVelocityEventType::NoteOn)
    return;
  release(key, 0);
  if (!NoteSources::entry(key,mapping).count) {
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
  const uint32_t now=millis();
  for(unsigned key=kLinkedKey;key<NoteSources::kIncoming;++key){if(held[key])DynamicTuning::release(key,now);held[key]=false;release(key,0);}
}
void handleLinkedEvent(const HallVelocityEvent& source) {
  if(source.type==HallVelocityEventType::Reset){releaseLinked();return;}
  if(source.key_id>=kMainKeyCount){++counters.skipped;return;}
  HallVelocityEvent event=source;event.key_id+=kMainKeyCount;
  handleEvent(event);
}
void handleIncomingEvent(const HallVelocityEvent& event) {
  if(NoteSources::isIncoming(event.key_id))handleEvent(event);else ++counters.skipped;
}
void monitorUsb(UsbMonitor monitor){usbMonitor=monitor;}
void onPanic(void (*listener)()){panicked=listener;}
void performanceControls(bool sustain,uint16_t expression,int16_t modulation,int16_t bend){
 if(!playing()||delegated||MidiTransport::available()<MidiTransport::kReleaseReserve+64)return;
 serviceSetup(millis());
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
  }
  endNotes();
  if(panicked)panicked();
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
const Config& config() { return settings; }
void configure(const Config& next) {
  if (next == settings || !next.valid()) return;
  if (playing() && !delegated) endNotes();
  settings = next;
  announceSetup();
}
void announceSetup() {
  for (auto& configured : bendConfigured) configured = false;
  setupDue = true;
  settling = false;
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
bool performanceOnPrepared(unsigned slot,int32_t nominal,uint8_t velocity,uint16_t pressure,uint8_t requestedChannel,uint16_t source,int32_t toneLogHzQ24){
 if(slot>=Arpeggio::kVoices||generated[slot].channel||!playing()||delegated||nominal<0||nominal>127*(1<<24)||requestedChannel>16||MidiTransport::available()<MidiTransport::kReleaseReserve+8||!trsReady())return false;
 if(setupWaits())setUp();
 const bool mpe=spread(),off=settings.mpe==Config::Off;
 uint16_t occupied[16];for(unsigned c=0;c<16;++c)occupied[c]=channelNotes[c]+((pedalChannels>>c)&1);
 // Dynamic JI: the note plays at its key's tuned pitch, on a channel of its own.
 int tuned=off||requestedChannel||!toneLogHzQ24?-1:DynamicTuning::noteFor(source,0,toneLogHzQ24);
 const float cents=DynamicTuning::offset(tuned);int32_t pitch=nominal;unsigned channel=0;
 if(tuned>=0&&!std::isnan(cents)){const int32_t sounding=nominal+int32_t(std::lround(cents/100.0*(1<<24)));if(sounding>=0&&sounding<=127*(1<<24)&&(channel=freeMember(occupied)))pitch=sounding;}
 if(!channel)tuned=-1;
 bool member=channel!=0;
 if(off&&!requestedChannel){
  // The step its key plays, moved by the arpeggiator's periods.
  int step=int(MusicalPitch::noteForQ24(nominal));const auto& from=mapping[source%kMainKeyCount];
  if(toneLogHzQ24)for(unsigned t=0;t<from.count&&t<4;++t)if(MusicalSpi::logHzForMidi(from.tones[t].pitch)==toneLogHzQ24){
   step=stepNote(from.tones[t],int(std::lround(double(nominal-from.tones[t].pitch.q24)/steps.period)));break;}
  if(step<0)return false;
  pitch=step*(1<<24);channel=1;
 }
 const unsigned note=MusicalPitch::noteForQ24(pitch);const bool plain=MusicalPitch::bendForQ24(pitch)==8192;
 if(!channel)channel=requestedChannel;
 if(!channel&&plain&&!mpe)channel=1;
 if(!channel){channel=freeMember(occupied);member=channel!=0;}
 if(!channel&&plain)channel=1;
 if(!channel)return false;
 const unsigned bend=MusicalPitch::bendForQ24(pitch,rangeOf(channel));
 if(occupied[channel-1]&&(bends[channel-1]!=bend||follows[channel-1].note>=0))return false;
 configureBend(channel,bend,tuned>=0);clearPressure(channel);
 if(!channelNotes[channel-1]||tuned>=0)claim(channel,tuned,uint8_t(note),double(nominal)/(1<<24),cents);
 if(references[channel-1][note]++==0)send(0x90,channel,note,velocity);
 ++channelNotes[channel-1];generated[slot]={uint8_t(channel),uint8_t(note),member,0};++counters.note_ons;
 performancePressure(slot,pressure);return true;
}
void performanceOff(unsigned slot){
 if(slot>=Arpeggio::kVoices||!generated[slot].channel)return;
 const auto voice=generated[slot];const unsigned channel=voice.channel-1;
 if(--references[channel][voice.note]==0)send(0x80,voice.channel,voice.note,0);
 if(pedalHeld)pedalChannels|=1u<<channel;
 if(--channelNotes[channel]==0&&channel>0){unsigned at=0;while(at<15&&memberOrder[at]!=voice.channel)++at;for(unsigned j=at+1;j<15;++j)memberOrder[j-1]=memberOrder[j];memberOrder[14]=voice.channel;}
 generated[slot]={};easePressure(voice.channel,voice.member);++counters.note_offs;
}
void performancePressure(unsigned slot,uint16_t pressure){
 if(slot>=Arpeggio::kVoices||MidiTransport::available()<MidiTransport::kReleaseReserve)return;
 if(generated[slot].channel)playPressure(generated[slot],pressure);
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
  out.print(trsOn ? 1 : 0);
  out.print(",ji_retunes=");
  out.print(s.ji_retunes);
  out.print(",mpe=");
  out.print(zoned ? 1 : 0);
  out.print(",bend_range=");
  out.print(settings.bendRange);
  out.print(",note_channels=");
  out.println(settings.channels);
}
}  // namespace MidiOutput
