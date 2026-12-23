// Dynamic JI over MIDI (src/app/midi_output.cpp): tuned notes on channels of
// their own, retunes as pitch bends that glide, release tails that follow,
// the untuned fallback, and the MIDI OUT jack's coalesced bends.
#include <array>
#include <cassert>
#include <cstdio>
#include <cmath>
#include <map>
#include <vector>

#include "../src/app/midi_output.cpp"
#include "../src/app/midi_transport.h"
#include "../src/app/wired_io.h"

namespace {
std::vector<std::array<uint8_t, 3>> jack;
bool jackIdle = true;
}  // namespace
namespace WiredIo {
bool midi(const uint8_t* bytes, unsigned n) { jack.push_back({bytes[0], bytes[1], n > 2 ? bytes[2] : uint8_t(0)}); return true; }
bool midiIdle() { return jackIdle; }
unsigned midiAvailable() { return jackIdle ? kMidiCapacity : kMidiCapacity - 3; }
}  // namespace WiredIo

namespace {
// What a receiver on USB hears: each channel's last note-on and bend.
struct Receiver {
  int note[17] = {}, bend[17] = {}, range[17] = {}, lastChannel = 0;
  unsigned bends[17] = {};
  size_t read = 0;
  Receiver() { for (auto& b : bend) b = 8192; for (auto& r : range) r = 2; }
  void take() {
    do MidiTransport::service(); while (MidiTransport::available() < MidiTransport::kCapacity);
    for (; read < MidiUSB.packets.size(); ++read) {
      const auto& p = MidiUSB.packets[read];
      const unsigned channel = (p.byte1 & 15) + 1, kind = p.byte1 & 0xf0;
      if (kind == 0x90 && p.byte3) { note[channel] = p.byte2; lastChannel = int(channel); }
      if (kind == 0xb0 && p.byte2 == 6 && p.byte3 != 15) range[channel] = p.byte3;  // 15: how many channels MPE has.
      if (kind == 0xe0) { bend[channel] = p.byte2 | p.byte3 << 7; ++bends[channel]; }
    }
  }
  double pitch(int channel) const { return note[channel] + (bend[channel] - 8192) * range[channel] / 8192.0; }
} usb;

HexBoardContent::Key keys[133] = {};
void map(unsigned key, double pitch, uint8_t channel = 0) { keys[key].count = 1; keys[key].tones[0] = {pitch, channel}; }
void key(unsigned id, HallVelocityEventType type) {
  HallVelocityEvent e; e.type = type; e.key_id = uint16_t(id); e.velocity = 90;
  MidiOutput::handleVelocityEvent(e);
}
int down(unsigned id) { key(id, HallVelocityEventType::NoteOn); usb.take(); return usb.lastChannel; }
void up(unsigned id) { key(id, HallVelocityEventType::NoteOff); usb.take(); }
// Time passes; Dynamic JI's service runs every 10 ms and MIDI follows it.
void run(unsigned ms) {
  for (unsigned t = 0; t < ms; t += 10) { fake_millis += 10; DynamicTuning::service(fake_millis); usb.take(); }
}
double cents(double semitones) { return semitones * 100; }
bool near(double a, double b, double tolerance = 0.05) { return std::fabs(a - b) <= tolerance; }
DynamicTuning::SoundSettings mine;
void purity(unsigned percent) { mine.purity = uint8_t(percent); DynamicTuning::useOwn(true, mine); }
}  // namespace

int main() {
  MidiOutput::begin();
  map(10, 60); map(14, 64); map(17, 67); map(20, 70);
  for (unsigned k = 0; k < 16; ++k) map(50 + k, 48 + k);  // A chromatic run, for running out of channels.
  map(90, 65, 16);                                         // A tone with a channel of its own.
  MidiOutput::publishMap(keys);
  mine.drift = uint8_t(DynamicJI::Drift::Free); mine.glideMs = 200;
  DynamicTuning::useOwn(true, mine);
  usb.take();

  // Off: twelve equal steps play on channel 1, unbent.
  DynamicTuning::configure(false);
  assert(down(10) == 1 && usb.note[1] == 60 && usb.bend[1] == 8192);
  up(10);

  // On, with the synth stopped: each note on a channel of its own, the chord pure.
  DynamicTuning::configure(true);
  assert(!SynthOutput::active());
  const int c = down(10); run(30);
  const int e = down(14); run(30);
  const int g = down(17); run(400);
  assert(c > 1 && e > 1 && g > 1 && c != e && e != g && c != g);
  assert(near(cents(usb.pitch(e) - usb.pitch(c)), 386.314) && near(cents(usb.pitch(g) - usb.pitch(c)), 701.955));

  // Retunes glide: Purity to 0 brings every note back to the tuning over 200 ms,
  // in steps a receiver hears as a slide, then nothing more is sent.
  const unsigned before = usb.bends[e];
  purity(0);
  run(100);
  assert(usb.bends[e] - before >= 5 && usb.pitch(e) > 63.9 && usb.pitch(e) < 64);
  run(200);
  assert(usb.pitch(c) == 60 && usb.pitch(e) == 64 && usb.pitch(g) == 67);
  const unsigned settled = usb.bends[e];
  run(100);
  assert(usb.bends[e] == settled && MidiOutput::status().ji_retunes > 0);

  // A released note's tail keeps following until its channel plays another note.
  up(14);
  purity(100); run(300);
  assert(near(cents(usb.pitch(e) - usb.pitch(c)), 386.314));
  const int again = down(14);
  assert(again > 1 && again != e);
  const unsigned old = usb.bends[e];
  purity(0); run(300);
  assert(usb.bends[e] == old && usb.pitch(again) == 64);
  purity(100); run(300);
  up(10); up(14); up(17);

  // A tone with a channel of its own keeps the tuning's pitch and never moves.
  assert(down(90) == 16 && usb.pitch(16) == 65);
  const unsigned fixed = usb.bends[16];
  purity(0); run(300); purity(100); run(300);
  assert(usb.bends[16] == fixed);
  up(90);
  run(2000);  // Earlier notes' tails end: they hold places Dynamic JI has sixteen of.

  // Fifteen tuned notes take the fifteen member channels; the sixteenth plays
  // at the tuning's pitch on channel 1 instead of not at all.
  for (unsigned k = 0; k < 15; ++k) { assert(down(50 + k) > 1); run(10); }
  assert(down(65) == 1 && usb.note[1] == 63 && usb.bend[1] == 8192);
  for (unsigned k = 0; k < 16; ++k) up(50 + k);
  run(2000);

  // A linked board's keys leave the chord when the link goes.
  HallVelocityEvent linked; linked.type = HallVelocityEventType::NoteOn; linked.key_id = 17; linked.velocity = 90;
  MidiOutput::handleLinkedEvent(linked); usb.take();
  assert(DynamicTuning::engine().count() && DynamicTuning::engine().note(DynamicTuning::engine().count() - 1).held);
  MidiOutput::releaseLinked(); usb.take();
  for (unsigned i = 0; i < DynamicTuning::engine().count(); ++i) assert(!DynamicTuning::engine().note(i).held);
  run(2000);

  // An arpeggiated note plays at its key's tuned pitch, octaves away included.
  const uint16_t pool[] = {10, 14};
  const int32_t poolPitch[] = {MusicalSpi::logHzForMidi(60), MusicalSpi::logHzForMidi(64)};
  DynamicTuning::holdChord(pool, poolPitch, 2, fake_millis);
  const int followed = DynamicTuning::noteFor(14, 0, poolPitch[1]);
  assert(followed >= 0 && std::fabs(DynamicTuning::offset(followed)) > 1);
  assert(MidiOutput::performanceOnPrepared(0, MusicalPitch::midiQ24(76), 90, 0, 0, 14, poolPitch[1]));
  usb.take();
  const int arp = usb.lastChannel;
  assert(arp > 1 && near(cents(usb.pitch(arp) - 76), DynamicTuning::offset(followed), 0.03));
  MidiOutput::performanceOff(0);
  DynamicTuning::holdChord(pool, poolPitch, 0, fake_millis);
  usb.take();

  // The MIDI OUT jack keeps only the latest retune while it is busy, and a
  // note's own bend replaces a retune still waiting on its channel.
  const int c2 = down(10); run(30);
  const int e2 = down(14); run(300);
  for (unsigned i = 0; i < 64; ++i) WiredMidi::service();  // What earlier retunes left waiting.
  jack.clear(); jackIdle = false;
  purity(0); run(100);
  for (unsigned i = 0; i < 64; ++i) WiredMidi::service();
  for (const auto& m : jack) assert((m[0] & 0xf0) != 0xe0);
  jackIdle = true;
  for (unsigned i = 0; i < 64; ++i) WiredMidi::service();
  std::map<unsigned, unsigned> perChannel;
  for (const auto& m : jack) if ((m[0] & 0xf0) == 0xe0) {
    const unsigned channel = (m[0] & 15) + 1;
    ++perChannel[channel];
    assert(unsigned(m[1] | m[2] << 7) == unsigned(usb.bend[channel]));
  }
  assert(perChannel[unsigned(e2)] == 1 && perChannel.size() <= 2);
  (void)c2;
  jack.clear(); jackIdle = false;
  WiredMidi::bend(3, 9000);              // A retune waits on channel 4,
  WiredMidi::send(0xe3, 0, 64);          // then a note's own bend goes there in order.
  jackIdle = true;
  for (unsigned i = 0; i < 64; ++i) WiredMidi::service();
  assert(jack.size() == 1 && jack[0][0] == 0xe3 && jack[0][2] == 64);
  up(10); up(14); run(2000);

  // Panic forgets every followed channel.
  down(10); run(20);
  MidiOutput::panic(); usb.take();
  const unsigned quiet = MidiOutput::status().ji_retunes;
  purity(0); run(300); purity(100); run(300);
  assert(MidiOutput::status().ji_retunes == quiet);

  std::printf("midi_ji: tuned channels, gliding retunes, tails, fallback, arpeggio and jack coalescing\n");
  return 0;
}
