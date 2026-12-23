#pragma once
#include <stdint.h>

namespace MidiOutput {
// How notes are laid out for the synth that receives them. Stored in the user
// settings as it is: append only.
struct Config {
  // Auto: MPE while the tuning needs it, or Dynamic JI is on. On: always.
  // Off: channel 1 without bends, one note number for each step of the tuning,
  // for a receiver that does the tuning itself.
  enum Mpe : uint8_t { Auto, On, Off, MpeModes };
  // By default MPE notes send channel pressure, as MPE asks, and notes that
  // share a channel send polyphonic aftertouch. Channel and Poly are for every note.
  enum Aftertouch : uint8_t { Matched, Channel, Poly, None, Aftertouches };
  static constexpr uint8_t kMaxBend = 48, kMaxChannels = 15;
  uint8_t mpe = Auto;
  uint8_t bendRange = 2;            // Semitones either way on note channels, 2 up.
  uint8_t channels = kMaxChannels;  // Note channels, from channel 2.
  uint8_t aftertouch = Matched;
  bool valid() const {
    return mpe < MpeModes && bendRange >= 1 && bendRange <= kMaxBend && channels >= 1 && channels <= kMaxChannels &&
           aftertouch < Aftertouches;
  }
  bool operator==(const Config& o) const {
    return mpe == o.mpe && bendRange == o.bendRange && channels == o.channels && aftertouch == o.aftertouch;
  }
};
static_assert(sizeof(Config) == 4);
}  // namespace MidiOutput
