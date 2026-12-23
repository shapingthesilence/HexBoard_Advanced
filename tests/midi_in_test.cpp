// Notes, controls and clock at the MIDI inputs (src/app/midi_in.cpp), followed
// to the synth's voices, the key lights and what leaves over MIDI.
#include <array>
#include <cassert>
#include <cmath>
#include <cstdio>
#include <deque>
#include <fstream>
#include <iterator>
#include <vector>

#include <MIDIUSB.h>
#include <hardware/timer.h>
#include "../src/app/synth_output.cpp"
#include "../src/app/led_animation.h"
#include "../src/app/led_diagnostics.h"
#include "../src/app/midi_in.h"
#include "../src/app/midi_jack_test.h"
#include "../src/app/midi_output.h"
#include "../src/app/midi_transport.h"
#include "../src/app/wired_io.h"
#include "../src/app/wired_midi.h"

namespace {
std::deque<uint8_t> wire;           // What waits at the jack.
std::vector<uint8_t> jackOut;
bool muted = false, testing = false, incomingLights = false;
}  // namespace
namespace WiredIo {
bool midi(const uint8_t* b, unsigned n) { jackOut.insert(jackOut.end(), b, b + n); return true; }
bool midiIdle() { return true; }
unsigned midiAvailable() { return kMidiCapacity; }
bool readMidi(uint8_t& byte) { if (wire.empty()) return false; byte = wire.front(); wire.pop_front(); return true; }
}  // namespace WiredIo
namespace ThresholdStrike { bool muted() { return ::muted; } }
namespace MidiJackTest { bool listening() { return testing; } }
namespace LedDiagnostics { void setIncomingLights(bool on) { incomingLights = on; } }

namespace {
using In = MidiIn::Config;
HexBoardContent::Preview content;
HexBoardContent::Key board[133];
// The 19-EDO fixture as another equal division: its A is note 69, 440 Hz.
void edo(unsigned divisions, unsigned a, unsigned key = 0, int across = 5, int down = -13) {
  std::ifstream f("tests/fixtures/preview/tuning.hbs", std::ios::binary);
  std::vector<uint8_t> b{std::istreambuf_iterator<char>(f), {}};
  for (size_t o = 8; o < b.size();) {
    const unsigned tag = b[o], n = b[o + 1] | b[o + 2] << 8;
    const unsigned value = tag == 0x21 ? divisions : tag == 0x22 ? a : tag == 0x23 ? key : 0;
    if (tag >= 0x21 && tag <= 0x23) { b[o + 3] = uint8_t(value); b[o + 4] = uint8_t(value >> 8); }
    if (tag == 2) b[o + 3] = uint8_t(divisions);
    o += 3 + n;
  }
  content.defaults();
  assert(content.apply(3, b.data(), b.size()) && content.divisions() == divisions);
  std::ifstream l("tests/fixtures/preview/wicki.hbs", std::ios::binary);
  std::vector<uint8_t> layout{std::istreambuf_iterator<char>(l), {}};
  for (size_t o = 8; o < layout.size();) {
    const unsigned tag = layout[o], n = layout[o + 1] | layout[o + 2] << 8;
    if (tag == 0x21) layout[o + 6] = uint8_t(divisions);
    if (tag == 0x23) { layout[o + 3] = uint8_t(across); layout[o + 4] = uint8_t(across >> 8); }
    if (tag == 0x24) { layout[o + 3] = uint8_t(down); layout[o + 4] = uint8_t(down >> 8); }
    o += 3 + n;
  }
  assert(content.apply(4, layout.data(), layout.size()));
  for (unsigned k = 0; k < 133; ++k) board[k] = content.resolve(k);
  MidiOutput::setSteps(content.divisions(), content.stepZeroNote(), content.periodCents());
  MidiOutput::publishMap(board);
  MidiIn::tuning(&content);
}
void jack(std::initializer_list<int> bytes) {
  for (int b : bytes) wire.push_back(uint8_t(b));
  for (unsigned i = 0; i < 200 && !wire.empty(); ++i) { MidiIn::service(); fake_micros += 100; }
  MidiIn::service();
}
void usb(int status, int a, int b = 0) { const uint8_t m[3] = {uint8_t(status), uint8_t(a), uint8_t(b)}; MidiIn::usbPacket(m); }
// The synth's incoming voices, by their pitch in MIDI notes.
std::vector<double> voices() {
  std::vector<double> out;
  for (unsigned s = NoteSources::kIncoming; s < NoteSources::kCount; ++s)
    if (keys[s].count) out.push_back(NoteSources::entry(s, mapping).tones[0].pitch);
  return out;
}
unsigned lit() {
  LedAnimation::engine.beginFrame(fake_millis);
  unsigned n = 0;
  for (unsigned k = 0; k < 133; ++k) n += LedAnimation::engine.level16(k) > LedAnimation::restLevel16(LedAnimation::kDefaultHeadroom);
  return n;
}
void flush();
size_t usbRead = 0;
struct Heard { int channel, note, velocity; double pitch; };
std::vector<Heard> sounding;
int bends[17];
unsigned noteOns = 0;
void flush() { do MidiTransport::service(); while (MidiTransport::available() < MidiTransport::kCapacity); }
// What a synth on USB plays, with the bend range it was told: two semitones.
void listen() {
  flush();
  for (; usbRead < MidiUSB.packets.size(); ++usbRead) {
    const auto& p = MidiUSB.packets[usbRead];
    const int c = (p.byte1 & 15) + 1, kind = p.byte1 & 0xf0;
    if (kind == 0xe0) bends[c] = (p.byte2 | p.byte3 << 7) - 8192;
    if (kind == 0x90) { ++noteOns; sounding.push_back({c, p.byte2, p.byte3, p.byte2 + bends[c] * 2 / 8192.}); }
    if (kind == 0x80) for (size_t i = 0; i < sounding.size(); ++i) if (sounding[i].channel == c && sounding[i].note == p.byte2) { sounding.erase(sounding.begin() + long(i)); break; }
  }
}
void use(In::Use jackUse, In::Use usbUse, int tuning = In::Nearest) {
  In c; c.input[MidiIn::Jack].use = jackUse; c.input[MidiIn::Usb].use = usbUse; c.tuning = uint8_t(tuning);
  MidiIn::configure(c);
}
// PerformanceControls passes these on to MIDI output itself, on the board only.
void serviceControls() { PerformanceControls::service({}, false); const auto& c = NoteSources::controls[1]; MidiOutput::performanceControls(c.sustain, 65535, c.modulation, c.bend); }
void controls() { for (unsigned i = 0; i < 3; ++i) { fake_millis += 20; serviceControls(); flush(); } }
void clean() { queue = {}; assert(voices().empty() && !MidiOutput::anyHeld()); listen(); assert(sounding.empty()); }
// The sound's configuration has all been sent.
void settle() { queue = {}; monoPending = controllerPending = modelPending = fxPending = modPending = tiltPending = sampleConfigPending = sampleLoopPending = false; sampleSync = tuningSync = ~0u; tuningQueued = false; assert(SynthOutput::playable()); }
bool near(double a, double b) { return std::fabs(a - b) < 0.002; }
}  // namespace

int main() {
  fake_millis = 1000; fake_micros = 1000000;
  UserSettings::begin();
  // A record from before MIDI In has the defaults: the jack plays the synth, USB does nothing.
  assert(UserSettings::get().midiIn.input[MidiIn::Jack].use == In::Synth && UserSettings::get().midiIn.input[MidiIn::Usb].use == In::Off);
  MidiOutput::begin(); MidiOutput::setEnabled(true); MidiIn::begin(); MidiIn::configure(UserSettings::get().midiIn);
  LedAnimation::engine.mode(LedAnimation::Mode::Glow);
  running = mapped = audioReady = true;
  listen(); noteOns = 0; jackOut.clear();

  // The jack plays the synth and lights the key, and sends nothing on.
  jack({0x90, 60, 100, 64, 90});
  assert(voices().size() == 2 && near(voices()[0], 60) && near(voices()[1], 64) && MidiOutput::anyHeld() && lit() >= 2);
  jack({0x80, 60, 0, 0x90, 64, 0});
  listen(); assert(!noteOns && jackOut.empty()); clean();
  fake_millis += 500; assert(!lit());
  // The board's keys go to MIDI as before, beside it.
  { HallVelocityEvent e; e.type = HallVelocityEventType::NoteOn; e.key_id = 61; e.velocity = 80; MidiOutput::handleVelocityEvent(e);
    jack({0x90, 72, 100}); listen(); assert(sounding.size() == 1 && voices().size() == 1);
    e.type = HallVelocityEventType::NoteOff; MidiOutput::handleVelocityEvent(e); jack({0x80, 72, 0}); clean(); }
  // USB is off until chosen; a channel choice keeps the others out.
  usb(0x90, 60, 100); assert(voices().empty());
  { In c; c.input[MidiIn::Jack] = {In::Synth, 3}; MidiIn::configure(c); }
  jack({0x90, 60, 100}); assert(voices().empty()); jack({0x92, 60, 100}); assert(voices().size() == 1);
  // Changing what an input does ends its notes.
  use(In::Lights, In::Off); assert(incomingLights); clean();
  jack({0x90, 60, 100}); assert(voices().empty() && !MidiOutput::anyHeld() && lit() >= 1); jack({0x80, 60, 0}); fake_millis += 500; assert(!lit());

  // Nearest in 31-EDO, whose A is 440 Hz: a C major scale keeps its shape, with
  // that tuning's own steps, on a lit key of the layout.
  edo(31, 23);
  use(In::RetuneOut, In::Off); assert(!incomingLights);
  { const int major[] = {0, 2, 4, 5, 7, 9, 11, 12}, steps[] = {0, 5, 10, 13, 18, 23, 28, 31};
    for (unsigned i = 0; i < 8; ++i) {
      jack({0x90, 60 + major[i], 100}); listen();
      assert(sounding.size() == 1 && voices().empty() && sounding[0].velocity == 100);
      assert(near(sounding[0].pitch, 69 + (steps[i] - 23) * 12 / 31.) && lit() >= 1);
      jack({0x80, 60 + major[i], 0}); fake_millis += 500; clean();
    } }
  // A chord goes out on a channel for each note, on both outputs.
  jackOut.clear(); jack({0x90, 60, 100, 64, 100, 67, 100}); listen();
  assert(sounding.size() == 3 && sounding[0].channel != sounding[1].channel && sounding[1].channel != sounding[2].channel);
  for (unsigned i = 0; i < 300; ++i) WiredMidi::service();
  assert(!jackOut.empty()); jack({0x90, 60, 0, 64, 0, 67, 0}); clean();
  // Measured from the Key: in D, D to F# is a third of ten steps.
  edo(31, 23, 5); use(In::RetuneOut, In::Off); jack({0x90, 62, 100, 66, 100}); listen();
  assert(sounding.size() == 2 && near(sounding[1].pitch - sounding[0].pitch, 10 * 12 / 31.)); jack({0x90, 62, 0, 66, 0}); clean();
  // Every step: A stays A, and an octave spans 31 notes.
  edo(31, 23); use(In::RetuneOut, In::Off, In::EveryStep); jack({0x90, 69, 100, 70, 100, 100, 100}); listen();
  assert(sounding.size() == 3 && near(sounding[0].pitch, 69) && near(sounding[1].pitch, 69 + 12 / 31.) && near(sounding[2].pitch, 81));
  jack({0x90, 69, 0, 70, 0, 100, 0}); clean();
  // Both: the synth and MIDI, at one pitch.
  use(In::SynthAndOut, In::Off); jack({0x90, 64, 100}); listen();
  assert(voices().size() == 1 && sounding.size() == 1 && near(voices()[0], sounding[0].pitch)); jack({0x80, 64, 0}); clean();

  // The inputs differ: a computer's track is retuned while a keyboard plays the synth.
  use(In::Synth, In::RetuneOut); jack({0x90, 60, 100}); usb(0x90, 67, 90); listen();
  assert(voices().size() == 1 && sounding.size() == 1 && near(sounding[0].pitch, 69 - 5 * 12 / 31.));
  jack({0x80, 67, 0}); listen(); assert(sounding.size() == 1);  // Another input's note.
  usb(0x80, 67); jack({0x80, 60, 0}); clean();

  // Pedal, wheel and bend reach only what the input plays, beside the board's own.
  jack({0xb0, 64, 127, 1, 127, 0xe0, 0, 0}); controls();
  assert(pedalDown && joystickMod == 32767 && std::fabs(globalBend + 2) < 0.01 && !NoteSources::controls[1].sustain);
  usb(0xb0, 1, 64); usb(0xe0, 127, 127); assert(NoteSources::controls[1].modulation > 16000 && NoteSources::controls[1].bend == 32767);
  size_t from = MidiUSB.packets.size(); controls(); flush(); bool wheel = false, bent = false;
  for (; from < MidiUSB.packets.size(); ++from) { const auto& p = MidiUSB.packets[from]; wheel |= (p.byte1 & 0xf0) == 0xb0 && p.byte2 == 1 && p.byte3 == 63; bent |= p.byte1 == 0xe0 && p.byte3 == 127; }
  assert(wheel && bent);
  jack({0xb0, 121, 0}); usb(0xb0, 121); controls(); assert(!pedalDown && !joystickMod && std::fabs(globalBend) < 0.01);
  // Channel pressure presses the channel's notes.
  jack({0x90, 60, 100, 0xd0, 127}); assert(expressionState.pressure == 65535);
  // All notes off, from the keyboard and from the board; a late note off is harmless.
  jack({0xb0, 123, 0}); clean(); jack({0x90, 60, 100}); MidiOutput::panic(); clean(); jack({0x80, 60, 0, 0x90, 60, 100}); assert(voices().size() == 1); jack({0x80, 60, 0}); clean();
  // A cable pulled from a keyboard that sends Active Sensing ends its notes.
  jack({0xfe, 0x90, 60, 100}); fake_millis += 300; MidiIn::service(); assert(voices().size() == 1); fake_millis += 200; MidiIn::service(); clean();
  // More notes than there is room for are dropped whole, and none sticks.
  use(In::RetuneOut, In::Off);
  for (int n = 40; n < 80; ++n) jack({0x90, n, 100}); for (int n = 40; n < 80; ++n) jack({0x80, n, 0}); clean();
  // Calibration and the factory jack test keep incoming notes out.
  use(In::Synth, In::Off); muted = true; jack({0x90, 60, 100}); assert(voices().empty()); muted = false;
  testing = true; wire.push_back(0x90); MidiIn::service(); assert(wire.size() == 1); testing = false; wire.clear();
  // A key held by a finger stays lit through an incoming note on it.
  { edo(12, 9, 0, 2, -7); HallVelocityEvent e; e.type = HallVelocityEventType::NoteOn; e.key_id = 61; e.velocity = 80; LedAnimation::engine.event(e, fake_millis);
    jack({0x90, 60, 100, 0x80, 60, 0}); fake_millis += 1000; LedAnimation::engine.beginFrame(fake_millis); const auto rest = LedAnimation::restLevel16(LedAnimation::kDefaultHeadroom);
    assert(LedAnimation::engine.level16(61) > rest); jack({0x90, 60, 100}); e.type = HallVelocityEventType::NoteOff; LedAnimation::engine.event(e, fake_millis);
    fake_millis += 1000; LedAnimation::engine.beginFrame(fake_millis); assert(LedAnimation::engine.level16(61) > rest); jack({0x80, 60, 0}); fake_millis += 1000; assert(!lit()); clean(); }

  // The arpeggiator takes incoming notes for the output it plays.
  { Arpeggio::Config a; a.values[Arpeggio::Enabled] = 1; a.values[Arpeggio::Destination] = 0; assert(Performance::configure(a)); use(In::Synth, In::RetuneOut); listen(); noteOns = 0;
    jack({0x90, 60, 100}); assert(voices().empty() && Performance::status().notes == 1); settle(); for (unsigned i = 0; i < 4; ++i) Performance::service(); assert(keys[NoteSources::kCount].count == 1);
    usb(0x90, 67, 100); listen(); assert(Performance::status().notes == 1 && sounding.size() == 1);  // Retuned, straight through.
    MidiOutput::releaseLinked(); assert(Performance::status().notes == 1);
    usb(0x80, 67); jack({0x80, 60, 0}); assert(!Performance::status().notes); a.values[Arpeggio::Enabled] = 0; assert(Performance::configure(a)); clean(); }

  // A music program that sends back all it receives: each note still plays once,
  // in twelve equal steps (where the echo looks just like the note) and in 31.
  for (unsigned divisions : {12u, 31u}) {
    if (divisions == 12) edo(12, 9, 0, 2, -7); else edo(31, 23);
    use(In::Off, In::RetuneOut); listen(); noteOns = 0;
    std::deque<std::pair<uint32_t, midiEventPacket_t>> loop; size_t sent = MidiUSB.packets.size(); const uint32_t start = fake_millis;
    while (fake_millis - start < 5000) {
      const uint32_t t = fake_millis - start; ++fake_millis; fake_micros += 1000;
      while (!loop.empty() && loop.front().first <= t) { const auto p = loop.front().second; loop.pop_front(); usb(p.byte1, p.byte2, p.byte3); }
      if (t < 2000 && t % 250 == 0) { usb(0x90, 60, 100); usb(0x90, 64, 100); }
      if (t < 2000 && t % 250 == 200) { usb(0x80, 60); usb(0x80, 64); }
      if (t < 2000 && t % 50 == 25) usb(0xb0, 1, int(t / 50));
      if (t % 10 == 0) serviceControls();
      flush(); for (; sent < MidiUSB.packets.size(); ++sent) loop.push_back({t + 12, MidiUSB.packets[sent]});
    }
    listen(); assert(noteOns == 16 && loop.empty()); usb(0xb0, 121); controls(); clean();
  }

  // Tempo. Auto follows the input that sends a clock, and the jack before USB.
  use(In::Off, In::Off); assert(MidiIn::clockSource() == MidiIn::Ports);
  const auto tempo = [](int bpm10) { return std::abs(int(Performance::status().bpm10) - bpm10) < bpm10 / 50; };  // Reading the test's clock moves it on a little.
  const auto tick = [](unsigned n, uint32_t period, bool fromJack, bool fromUsb) {
    for (unsigned i = 0; i < n; ++i) { if (fromJack) { wire.push_back(0xf8); MidiIn::service(); } if (fromUsb) MidiIn::usbRealtime(0xf8); for (unsigned u = 0; u < period; u += 500) { fake_micros += 500; Performance::service(); } } };
  tick(48, 20000, false, true); assert(MidiIn::clockSource() == MidiIn::Usb && tempo(1250));
  tick(48, 25000, true, true); assert(MidiIn::clockSource() == MidiIn::Jack && tempo(1000));
  tick(48, 20000, false, true); assert(MidiIn::clockSource() == MidiIn::Usb && tempo(1250));
  { In c; c.clock = In::FromJack; MidiIn::configure(c); tick(48, 20000, false, true); assert(MidiIn::clockSource() == MidiIn::Ports && Performance::status().bpm10 == 1200);
    tick(48, 20000, true, false); assert(MidiIn::clockSource() == MidiIn::Jack);
    c.clock = In::Internal; MidiIn::configure(c); tick(48, 20000, true, true); assert(MidiIn::clockSource() == MidiIn::Ports && Performance::status().bpm10 == 1200); }
  // The metronome clicks on the clock's beats, counting from Start.
  { use(In::Off, In::Off); tick(30, 20000, false, false); assert(Performance::configureMetronome({true, 4, 60})); Performance::service(); assert(Performance::metronomeBeat() == 1); MidiIn::usbRealtime(0xfa); tick(1, 20000, false, true); assert(Performance::metronomeBeat() == 1);
    tick(24, 20000, false, true); assert(Performance::metronomeBeat() == 2); tick(48, 20000, false, true); assert(Performance::metronomeBeat() == 4);
    MidiIn::usbRealtime(0xfc); tick(60, 20000, false, true); assert(Performance::metronomeBeat() == 4); MidiIn::usbRealtime(0xfa); tick(1, 20000, false, true); assert(Performance::metronomeBeat() == 1);
    assert(Performance::configureMetronome({false, 4, 60})); }

  // The choices are kept with the player's settings.
  { In c; c.input[MidiIn::Usb] = {In::SynthAndOut, 16}; c.tuning = In::EveryStep; c.clock = In::FromUsb; UserSettings::rememberMidiIn(c); assert(UserSettings::save()); UserSettings::begin();
    const auto& kept = UserSettings::get().midiIn; assert(kept.input[MidiIn::Usb] == c.input[MidiIn::Usb] && kept.tuning == In::EveryStep && kept.clock == In::FromUsb);
    c.clock = In::Clocks; UserSettings::rememberMidiIn(c); assert(UserSettings::get().midiIn.clock == In::FromUsb); }
  puts("MIDI In passed");
}
