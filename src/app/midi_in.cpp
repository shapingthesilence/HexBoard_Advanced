#include "midi_in.h"

#include <Arduino.h>
#include <hardware/timer.h>
#include <pico.h>
#include <stdlib.h>
#include <string.h>
#include <algorithm>

#include "../musical/midi_input.h"
#include "../scanner/key_map.h"
#include "led_animation.h"
#include "led_diagnostics.h"
#include "led_power.h"
#include "midi_jack_test.h"
#include "midi_output.h"
#include "note_sources.h"
#include "performance.h"
#include "threshold_strike.h"
#include "wired_io.h"

namespace {
using MidiInput::Message;
using MidiIn::Config;
using MidiIn::Port;
using NoteSources::kIncomingNotes;
constexpr unsigned kKeys = NoteSources::kKeys;
constexpr uint32_t kClockLostUs = 500000;   // As the arpeggiator's.
constexpr uint32_t kSenseLostMs = 400;      // MIDI's 300 ms for Active Sensing, and a margin.

Config settings;
MidiInput::Parser parser;
MidiInput::EchoGuard guard;
struct Note {
  bool used = false;
  uint8_t port = 0, channel = 0, note = 0;
  uint8_t lit[(kKeys + 7) / 8] = {};  // The keys it lights, whatever the layout does meanwhile.
} notes[kIncomingNotes];
struct Input {
  bool sustain = false;
  int16_t modulation = 0, bend = 0;
  uint32_t clockAt = 0;
  bool clock = false;
  uint32_t notes = 0, dropped = 0, echoes = 0;
} inputs[MidiIn::Ports];
Port following = MidiIn::Ports;
bool sensed = false;
uint32_t heardAt = 0;
const HexBoardContent::Preview* preview = nullptr;
constexpr int16_t kUnknown = INT16_MIN;
int16_t steps[128];  // Each note's step in the tuning, once asked for.
bool releasing = false;

uint8_t routeOf(uint8_t use) {
  return use == Config::Synth ? NoteSources::ToSynth : use == Config::RetuneOut ? NoteSources::ToMidi
       : use == Config::SynthAndOut ? NoteSources::ToSynth | NoteSources::ToMidi : 0;
}
// Only what the board acts on, or it would be remembered for nothing.
bool heeded(const Message& m) {
  const uint8_t kind = m.kind();
  return kind == 0x80 || kind == 0x90 || kind == 0xa0 || kind == 0xd0 || kind == 0xe0 ||
         (kind == 0xb0 && (m.a == 1 || m.a == 64 || m.a >= 120));
}
void sentUsb(uint8_t status, uint8_t a, uint8_t b) {
  const Message m{status, a, b};
  if (heeded(m)) guard.sent(m, millis());
}
HexBoardContent::Tone toneFor(unsigned note) {
  if (!preview) { HexBoardContent::Tone t; t.pitch = double(note); t.degree = uint16_t(note % 12); t.octave = int8_t(note / 12) - 1; return t; }
  if (steps[note] == kUnknown) steps[note] = int16_t(preview->stepForNote(note, settings.tuning == Config::EveryStep));
  return preview->tone(steps[note]);
}
// The keys that play a pitch: lit has them all; returns the one nearest the middle.
uint8_t keysFor(int32_t q24, uint8_t* lit) {
  constexpr int32_t kSame = MusicalPitch::kScale / 200;  // Half a cent.
  constexpr int kMiddleRow = 6, kMiddleColumn = 9;
  const auto* map = MidiOutput::currentMap();
  int least = INT32_MAX;
  uint8_t nearest = NoteSources::kNoKey;
  for (unsigned key = 0; key < kKeys; ++key) {
    if (map[key].count != 1 || std::abs(int64_t(map[key].tones[0].pitch.q24) - q24) > kSame) continue;
    lit[key / 8] |= uint8_t(1u << (key % 8));
    uint8_t row = 0, column = 0;
    HexBoardKeyMap::keyIdToRowCol(key, row, column);
    const int down = int(row) - kMiddleRow, across = 2 * int(column) + (row & 1) - kMiddleColumn;
    const int far = 3 * down * down + across * across;
    if (far < least) { least = far; nearest = uint8_t(key); }
  }
  return nearest;
}
void send(unsigned slot, HallVelocityEventType type, uint8_t velocity, uint16_t pressure = 0) {
  if (!NoteSources::incoming[slot].route) return;
  HallVelocityEvent e;
  e.type = type;
  e.key_id = uint16_t(NoteSources::kIncoming + slot);
  e.velocity = velocity;
  e.travel16 = pressure;
  e.high_t_us = time_us_32();
  MidiOutput::handleIncomingEvent(e);
}
template<class F> void eachLit(const Note& n, F visit) {
  for (unsigned key = 0; key < kKeys; ++key) if (n.lit[key / 8] >> (key % 8) & 1) visit(key);
}
void end(unsigned slot, uint8_t velocity) {
  auto& n = notes[slot];
  if (!n.used) return;
  n.used = false;
  const uint32_t now = millis();
  eachLit(n, [&](unsigned key) { LedAnimation::engine.incomingOff(key, now); });
  send(slot, HallVelocityEventType::NoteOff, velocity);
}
template<class F> void endWhere(F which) {
  for (unsigned slot = 0; slot < kIncomingNotes; ++slot) if (notes[slot].used && which(notes[slot])) end(slot, 0);
}
// PerformanceControls adds these to the board's own pedal and stick.
void publishControls() {
  for (unsigned to = 0; to < 2; ++to) {
    NoteSources::Controls sum;
    int bend = 0;
    for (unsigned port = 0; port < MidiIn::Ports; ++port) {
      if (!(routeOf(settings.input[port].use) & (to ? NoteSources::ToMidi : NoteSources::ToSynth))) continue;
      sum.sustain |= inputs[port].sustain;
      sum.modulation = std::max(sum.modulation, inputs[port].modulation);
      bend += inputs[port].bend;
    }
    sum.bend = int16_t(std::clamp(bend, -32767, 32767));
    NoteSources::controls[to] = sum;
  }
}
void resetControls(Input& input) { input.sustain = false; input.modulation = input.bend = 0; }
// Notes stay out while the board's own keys do: calibration, saving, Sync playing the keys.
bool playing() { return MidiOutput::enabled() && !MidiOutput::status().delegated && !ThresholdStrike::muted(); }

void begin(Port port, const Message& m) {
  const uint8_t use = settings.input[port].use;
  if (!playing()) return;
  unsigned slot = 0;
  while (slot < kIncomingNotes && notes[slot].used) ++slot;
  if (slot == kIncomingNotes) { ++inputs[port].dropped; return; }
  const auto tone = toneFor(m.a);
  if (!(tone.pitch >= 0 && tone.pitch <= 127)) { ++inputs[port].dropped; return; }
  auto& n = notes[slot];
  n = Note{};
  n.used = true; n.port = port; n.channel = m.channel(); n.note = m.a;
  auto& source = NoteSources::incoming[slot];
  source.map = {};
  source.map.count = 1;
  source.map.tones[0] = tone;
  source.key = keysFor(tone.pitch.q24, n.lit);
  source.route = routeOf(use);
  ++inputs[port].notes;
  const uint32_t now = millis();
  LedPower::idle.activity(now);
  eachLit(n, [&](unsigned key) { LedAnimation::engine.incomingOn(key, m.b, now, key == source.key); });
  send(slot, HallVelocityEventType::NoteOn, m.b);
}
void take(Port port, const Message& m) {
  const auto& in = settings.input[port];
  if (in.use == Config::Off || !heeded(m)) return;
  auto& input = inputs[port];
  if (port == MidiIn::Usb && guard.echo(m, millis())) { ++input.echoes; return; }
  const uint8_t channel = m.channel();
  if (in.channel && in.channel != channel) return;
  const auto mine = [&](const Note& n) { return n.port == port && n.channel == channel; };
  switch (m.kind()) {
    case 0x80: case 0x90:
      for (unsigned slot = 0; slot < kIncomingNotes; ++slot)
        if (notes[slot].used && mine(notes[slot]) && notes[slot].note == m.a) end(slot, m.noteOn() ? 0 : m.b);
      if (m.noteOn()) begin(port, m);
      return;
    case 0xa0: case 0xd0: {  // One note's pressure, or its channel's.
      const bool one = m.kind() == 0xa0;
      const uint16_t pressure = uint16_t((one ? m.b : m.a) * 65535u / 127);
      for (unsigned slot = 0; slot < kIncomingNotes; ++slot)
        if (notes[slot].used && mine(notes[slot]) && (!one || notes[slot].note == m.a)) {
          eachLit(notes[slot], [&](unsigned key) { LedAnimation::engine.incomingPressure(key, pressure); });
          send(slot, HallVelocityEventType::Pressure, 0, pressure);
        }
      return;
    }
    case 0xe0: {
      const int bend = (m.a | m.b << 7) - 8192;
      input.bend = int16_t(bend * 32767 / (bend < 0 ? 8192 : 8191));
      break;
    }
    case 0xb0:
      if (m.a == 1) input.modulation = int16_t(m.b * 32767 / 127);
      else if (m.a == 64) input.sustain = m.b >= 64;
      else if (m.a == 121) resetControls(input);
      else if (m.a == 120 || m.a >= 123) endWhere(mine);
      break;
  }
  publishControls();
}
bool chosen(Port port) {
  return settings.clock == Config::Auto || settings.clock == (port == MidiIn::Jack ? Config::FromJack : Config::FromUsb);
}
bool ticking(Port port, uint32_t now) { return inputs[port].clock && now - inputs[port].clockAt <= kClockLostUs; }
void realtime(Port port, uint8_t byte) {
  if (byte != 0xf8 && (byte < 0xfa || byte > 0xfc)) return;
  const uint32_t now = time_us_32();
  if (byte == 0xf8) { inputs[port].clock = true; inputs[port].clockAt = now; }
  if (!chosen(port)) return;
  // Auto keeps to the jack while its clock runs.
  if (port == MidiIn::Usb && settings.clock == Config::Auto && ticking(MidiIn::Jack, now)) return;
  if (following != port) {
    if (following != MidiIn::Ports) Performance::unfollow();
    following = port;
  }
  Performance::realtime(byte);
}
}  // namespace

namespace MidiIn {
void begin() {
  std::fill(std::begin(steps), std::end(steps), kUnknown);
  MidiOutput::onPanic(release);
}
const Config& config() { return settings; }
void configure(const Config& next) {
  if (!next.valid()) return;
  const Config was = settings;
  const bool retuned = next.tuning != was.tuning;
  for (unsigned port = 0; port < Ports; ++port) {
    if (next.input[port] == was.input[port]) continue;
    endWhere([&](const Note& n) { return n.port == port; });
    resetControls(inputs[port]);
    if (port == Usb) guard.clear();
  }
  settings = next;
  if (retuned) std::fill(std::begin(steps), std::end(steps), kUnknown);
  if (next.clock != was.clock) { Performance::unfollow(); following = Ports; }
  MidiOutput::monitorUsb(next.input[Usb].use != Config::Off ? sentUsb : nullptr);
  LedDiagnostics::setIncomingLights(next.input[Jack].use == Config::Lights || next.input[Usb].use == Config::Lights);
  publishControls();
}
void tuning(const HexBoardContent::Preview* next) {
  preview = next;
  std::fill(std::begin(steps), std::end(steps), kUnknown);
}
// Runs between every scheduler job, so an empty jack costs SRAM code only.
void __not_in_flash_func(service)() {
  if (MidiJackTest::listening()) return;  // The factory test reads the jack itself.
  uint8_t byte;
  for (unsigned i = 0; i < 16 && WiredIo::readMidi(byte); ++i) {
    heardAt = millis();
    Message m;
    const auto result = parser.feed(byte, m);
    if (result == MidiInput::Parser::Realtime) {
      if (m.status == 0xfe) sensed = true;
      else realtime(Jack, m.status);
    } else if (result == MidiInput::Parser::Channel) {
      take(Jack, m);
      return;  // One message a visit; the rest wait in the receive queue.
    }
  }
  // A keyboard that says it is there, and then does not, was unplugged.
  if (sensed && millis() - heardAt > kSenseLostMs) {
    sensed = false;
    parser.reset();
    endWhere([](const Note& n) { return n.port == Jack; });
    resetControls(inputs[Jack]);
    publishControls();
  }
}
void usbPacket(const uint8_t message[3]) { take(Usb, {message[0], message[1], message[2]}); }
void usbRealtime(uint8_t byte) { realtime(Usb, byte); }
void release() {
  if (releasing) return;
  releasing = true;
  endWhere([](const Note&) { return true; });
  for (auto& input : inputs) resetControls(input);
  publishControls();
  releasing = false;
}
Port clockSource() { return Performance::status().external ? following : Ports; }
void printStatus(Stream& out) {
  static const char* const names[] = {"jack", "usb"};
  for (unsigned port = 0; port < Ports; ++port) {
    out.print("midi_in,input="); out.print(names[port]);
    out.print(",use="); out.print(unsigned(settings.input[port].use));
    out.print(",channel="); out.print(unsigned(settings.input[port].channel));
    unsigned held = 0;
    for (const auto& n : notes) held += n.used && n.port == port;
    out.print(",held="); out.print(held);
    out.print(",notes="); out.print(inputs[port].notes);
    out.print(",dropped="); out.print(inputs[port].dropped);
    out.print(",echoes="); out.print(inputs[port].echoes);
    out.print(",clock="); out.println(ticking(Port(port), time_us_32()) ? 1 : 0);
  }
}
}  // namespace MidiIn
