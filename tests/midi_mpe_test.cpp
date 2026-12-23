// What a receiver hears for each MPE setting (src/app/midi_output.cpp): the MPE
// Configuration Message, bend ranges, note channels, pressure and MPE Off.
#include <array>
#include <cassert>
#include <cmath>
#include <cstdio>
#include <vector>

#include "../src/app/midi_output.cpp"
#include "../src/app/midi_transport.h"
#include "../src/app/wired_io.h"

namespace {
std::vector<std::array<uint8_t, 3>> jack;
bool jackIdle = true;
}  // namespace
namespace WiredIo {
bool midi(const uint8_t* b, unsigned n) {
  assert(n == ((b[0] & 0xf0) == 0xd0 ? 2u : 3u));
  jack.push_back({b[0], b[1], n > 2 ? b[2] : uint8_t(0)});
  return true;
}
bool midiIdle() { return jackIdle; }
unsigned midiAvailable() { return jackIdle ? kMidiCapacity : kMidiCapacity - 3; }
}  // namespace WiredIo

namespace {
using MidiOutput::Config;
// A receiver that obeys the MPE Configuration Message and RPN 0, as MPE's
// specification has them. In MPE it takes only channel pressure on note channels.
struct Receiver {
  int zone = -1;  // Note channels it was told of; -1 never told.
  unsigned zones = 0, ranges = 0, notes = 0, polys = 0, channelPressures = 0;
  int rpn[17] = {}, range[17] = {}, bend[17] = {}, pressure[17] = {}, note[17] = {}, atStart[17] = {}, sounding = 0, last = 0;
  Receiver() { reset(); }
  void reset() { for (unsigned c = 0; c < 17; ++c) { range[c] = 2; bend[c] = 8192; pressure[c] = 0; rpn[c] = 0x3fff; } }
  void take(uint8_t status, uint8_t a, uint8_t b) {
    const unsigned c = (status & 15) + 1;
    switch (status & 0xf0) {
      case 0x90: ++notes; ++sounding; note[c] = a; last = int(c); atStart[c] = pressure[c]; break;
      case 0x80: --sounding; break;
      case 0xa0: ++polys; assert(zone <= 0 || int(c) == 1 || int(c) > zone + 1 || MidiOutput::config().aftertouch == Config::Poly); break;
      case 0xd0: ++channelPressures; pressure[c] = a; break;
      case 0xe0: bend[c] = a | b << 7; break;
      case 0xb0:
        if (a == 101) rpn[c] = (rpn[c] & 127) | b << 7;
        if (a == 100) rpn[c] = (rpn[c] & ~127) | b;
        if (a == 6 && rpn[c] == 6) {
          assert(c == 1 && !sounding);  // It would end them.
          reset(); zone = b; ++zones;
          for (int m = 2; m <= b + 1; ++m) range[m] = 48;
        } else if (a == 6 && rpn[c] == 0) { range[c] = b; ++ranges; }
        break;
    }
  }
  double pitch() const { return note[last] + (bend[last] - 8192) * range[last] / 8192. + (last > 1 ? (bend[1] - 8192) * range[1] / 8192. : 0); }
} usb, din;
size_t usbRead = 0, jackRead = 0;
void drain() {
  do MidiTransport::service(); while (MidiTransport::available() < MidiTransport::kCapacity);
  for (unsigned i = 0; i < 200; ++i) WiredMidi::service();
  for (; usbRead < MidiUSB.packets.size(); ++usbRead) { const auto& p = MidiUSB.packets[usbRead]; assert(p.header == p.byte1 >> 4); usb.take(p.byte1, p.byte2, p.byte3); }
  for (; jackRead < jack.size(); ++jackRead) din.take(jack[jackRead][0], jack[jackRead][1], jack[jackRead][2]);
}
void run(unsigned ms) { for (unsigned t = 0; t < ms; t += 10) { fake_millis += 10; MidiOutput::performanceControls(false, 65535, 0, 0); } drain(); }
HexBoardContent::Key keys[133] = {};
void map(unsigned key, double pitch, uint8_t channel = 0) { keys[key] = {}; keys[key].count = 1; keys[key].tones[0] = {pitch, channel}; }
// Key `key` plays step `steps` above middle C of an equal division of the octave.
void edo(int divisions) {
  for (int k = 0; k < 133; ++k) {
    const int step = k - 60, degree = ((step % divisions) + divisions) % divisions;
    map(unsigned(k), 60 + step * 12. / divisions);
    keys[k].tones[0].degree = uint16_t(degree); keys[k].tones[0].octave = int8_t((step - degree) / divisions + 4);
  }
  MidiOutput::setSteps(unsigned(divisions), 60, 1200);
  MidiOutput::publishMap(keys);
}
void key(unsigned id, HallVelocityEventType type, uint16_t travel = 0) {
  HallVelocityEvent e; e.type = type; e.key_id = uint16_t(id); e.velocity = 90; e.travel16 = travel;
  MidiOutput::handleVelocityEvent(e); drain();
}
void down(unsigned id) { key(id, HallVelocityEventType::NoteOn); }
void up(unsigned id) { key(id, HallVelocityEventType::NoteOff); }
void lean(unsigned id, unsigned value) { key(id, HallVelocityEventType::Pressure, uint16_t(value * 65535 / 127)); }
void set(uint8_t mpe, uint8_t range = 48, uint8_t channels = 15, uint8_t aftertouch = Config::Matched) {
  Config c; c.mpe = mpe; c.bendRange = range; c.channels = channels; c.aftertouch = aftertouch; MidiOutput::configure(c);
}
bool near(double a, double b, double tolerance) { return std::fabs(a - b) <= tolerance; }
}  // namespace

int main() {
  MidiOutput::begin();
  edo(12); run(1000);
  // Auto, standard tuning: one channel, no MPE, polyphonic aftertouch.
  down(60); down(64); lean(60, 50); lean(64, 90);
  assert(usb.zones == 0 && din.zones == 0 && usb.last == 1 && usb.polys == 2 && !usb.channelPressures && usb.pitch() == 64);
  up(60); up(64);

  // Auto, 31 to the octave: MPE is announced once, before the first note, and
  // every note, unbent ones too, has a channel, the right pitch and its own pressure.
  edo(31); run(300);
  assert(usb.zones == 1 && usb.zone == 15 && usb.range[1] == 2 && usb.range[2] == 2 && usb.range[16] == 2 && din.zone == 15 && din.range[16] == 2);
  const unsigned told = usb.ranges;
  int channel[3]; const unsigned chord[] = {60, 70, 78};
  for (unsigned i = 0; i < 3; ++i) {
    down(chord[i]); channel[i] = usb.last;
    assert(usb.last > 1 && near(usb.pitch(), 60 + (int(chord[i]) - 60) * 12. / 31, .00013) && near(din.pitch(), usb.pitch(), 1e-9));
  }
  assert(channel[0] != channel[1] && channel[1] != channel[2] && usb.ranges == told && usb.zones == 1);
  const unsigned polys = usb.polys;
  lean(60, 40); lean(70, 100);
  assert(usb.pressure[channel[0]] == 40 && usb.pressure[channel[1]] == 100 && usb.pressure[channel[2]] == 0 && usb.polys == polys && din.pressure[channel[1]] == 100);
  const unsigned sent = usb.channelPressures; lean(70, 100); assert(usb.channelPressures == sent);  // Only changes.
  // A release keeps its pressure; the channel's next note starts from none.
  up(70); assert(usb.pressure[channel[1]] == 100);
  for (unsigned i = 0; i < 15; ++i) { down(90); assert(usb.atStart[usb.last] == 0 && din.atStart[din.last] == 0); up(90); }
  // One still waiting for the jack is dropped, not sent over the new note.
  jackIdle = false; lean(60, 41); up(60); for (unsigned i = 0; i < 15; ++i) { down(90); up(90); }
  jackIdle = true; drain(); assert(din.pressure[channel[0]] == 0);
  up(78);

  set(Config::Auto, 3);  // So that the first range below is a change.
  // Every range plays the same pitches, each as finely as fourteen bits allow.
  for (unsigned range = 1; range <= 48; ++range) {
    set(Config::Auto, uint8_t(range));
    for (unsigned k : {0u, 61u, 77u, 132u}) {
      down(k);
      assert(usb.range[usb.last] == int(range) && usb.range[1] == 2 && near(usb.pitch(), 60 + (int(k) - 60) * 12. / 31, range / 16384. + 1e-6) && near(din.pitch(), usb.pitch(), 1e-9));
      up(k);
    }
  }
  // Turning through values sends the last one only, once it settles.
  const unsigned before = usb.zones;
  for (unsigned range = 48; range >= 12; --range) { set(Config::Auto, uint8_t(range)); run(10); }
  assert(usb.zones == before); run(300); assert(usb.zones == before + 1 && usb.range[2] == 12);
  // A change ends the notes, and a held key's release sends nothing more.
  down(61); set(Config::Auto, 24); drain(); assert(usb.sounding == 0 && MidiOutput::anyHeld());
  up(61); assert(usb.sounding == 0); down(61); assert(near(usb.pitch(), 60 + 12. / 31, .002)); up(61);
  // The stick moves everything by its own two semitones.
  down(60); MidiOutput::performanceControls(false, 65535, 0, 32767); drain(); assert(near(usb.pitch(), 62, .001)); up(60); run(300);

  // Back in standard tuning, the receiver is told MPE is over, between notes.
  down(60); edo(12); run(500); assert(usb.zone == 15); up(60); run(300); assert(usb.zone == 0 && din.zone == 0);
  down(64); assert(usb.last == 1 && usb.pitch() == 64); up(64);

  // On: standard tuning too. Four channels are four notes; more notes without a
  // bend share channel 1, and one that needs a bend waits for a channel.
  set(Config::On, 48, 4); run(300); assert(usb.zone == 4 && usb.range[5] == 48 && usb.range[6] == 2);
  for (unsigned k = 60; k < 64; ++k) { down(k); assert(usb.last >= 2 && usb.last <= 5); }
  down(65); assert(usb.last == 1 && usb.pitch() == 65); down(66); assert(usb.last == 1);
  for (unsigned k = 60; k < 67; ++k) up(k);
  edo(31); for (unsigned k = 61; k < 65; ++k) down(k);
  const auto refused = MidiOutput::status().exhausted; const unsigned count = usb.notes;
  down(66); assert(MidiOutput::status().exhausted == refused + 1 && usb.notes == count);
  for (unsigned k = 61; k < 67; ++k) up(k);
  assert(usb.sounding == 0);

  // Off: the tuning's steps as note numbers from its reference, for a receiver that tunes itself.
  set(Config::Off); run(300); assert(usb.zone == 0);
  for (unsigned k : {0u, 60u, 61u, 91u, 127u}) { down(k); assert(usb.last == 1 && usb.note[1] == int(k) && usb.bend[1] == 8192); up(k); }
  down(130); assert(MidiOutput::status().active_notes == 0); up(130);  // Past MIDI's 128 notes.
  // The arpeggiator's octave is a period of steps.
  assert(MidiOutput::performanceOnPrepared(0, MusicalPitch::midiQ24(keys[61].tones[0].pitch + 12), 90, 0, 0, 61, MusicalSpi::logHzForMidi(keys[61].tones[0].pitch)));
  drain(); assert(usb.last == 1 && usb.note[1] == 61 + 31); MidiOutput::performanceOff(0); drain();
  // Dynamic JI stays on the board, and a fixed note is itself.
  DynamicTuning::configure(true); down(70); assert(usb.last == 1 && usb.note[1] == 70 && usb.bend[1] == 8192); up(70); DynamicTuning::configure(false);
  map(5, 48, 7); MidiOutput::publishMap(keys); down(5); assert(usb.last == 7 && usb.note[7] == 48); up(5);

  // Channel aftertouch on a shared channel is the hardest pressed key's.
  edo(12); set(Config::Auto, 48, 15, Config::Channel); run(300);
  const unsigned noPolys = usb.polys;
  down(60); down(64); lean(60, 80); assert(usb.pressure[1] == 80); lean(64, 30); assert(usb.pressure[1] == 80);
  lean(64, 100); assert(usb.pressure[1] == 100); lean(64, 20); assert(usb.pressure[1] == 80); up(60); assert(usb.pressure[1] == 20 && din.pressure[1] == 20);
  up(64); assert(usb.pressure[1] == 0 && usb.polys == noPolys);
  // Poly is per note on note channels too; Off sends none.
  edo(31); set(Config::Auto, 48, 15, Config::Poly); run(300);
  const unsigned channels = usb.channelPressures; down(61); lean(61, 77); assert(usb.polys == noPolys + 1 && usb.channelPressures == channels); up(61);
  set(Config::Auto, 48, 15, Config::None); run(300);
  const unsigned quiet = usb.channelPressures; down(61); lean(61, 77); assert(usb.polys == noPolys + 1 && usb.channelPressures == quiet); up(61);

  // An app that opens the port later learns the zone, and All notes off tells it again.
  set(Config::Auto, 12, 8); run(300);
  MidiUSB.online = false; MidiTransport::service(); usb = Receiver{}; MidiUSB.online = true; drain();
  assert(usb.zone == 8 && usb.range[2] == 12 && usb.range[9] == 12 && usb.range[1] == 2);
  const unsigned again = din.zones; MidiOutput::panic(); MidiOutput::announceSetup(); run(300); assert(din.zones == again + 1 && din.range[9] == 12);
  down(61); assert(near(usb.pitch(), 60 + 12. / 31, .001)); up(61);
  // Settings from nowhere change nothing.
  Config bad = MidiOutput::config(); bad.bendRange = 96; MidiOutput::configure(bad); assert(MidiOutput::config().bendRange == 12);
  std::printf("midi_mpe: zone, bend ranges, note channels, pressure and MPE Off\n");
}
