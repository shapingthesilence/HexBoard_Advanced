#pragma once
#include <stdint.h>

namespace MidiIn {
enum Port : uint8_t { Jack, Usb, Ports };
// What each MIDI input does, and which one sets the tempo. Stored in the user
// settings as it is: append only.
struct Config {
  // Lights: light the matching keys. Synth: play the board's sound. RetuneOut:
  // leave over MIDI in the board's tuning. All but Off light the keys.
  enum Use : uint8_t { Off, Lights, Synth, RetuneOut, SynthAndOut, Uses };
  // Nearest: the step closest to the note. EveryStep: each note is the next step.
  enum Tuning : uint8_t { Nearest, EveryStep, Tunings };
  // Auto: whichever input sends a clock, the jack if both do.
  enum Clock : uint8_t { Auto, FromJack, FromUsb, Internal, Clocks };
  struct Input {
    uint8_t use = Off, channel = 0;  // channel: 1 to 16, or 0 for all.
    bool valid() const { return use < Uses && channel <= 16; }
    bool operator==(const Input& o) const { return use == o.use && channel == o.channel; }
  };
  Input input[Ports] = {{Synth, 0}, {Off, 0}};
  uint8_t tuning = Nearest, clock = Auto;
  uint8_t spare[2] = {};  // Zero.
  bool valid() const {
    return input[Jack].valid() && input[Usb].valid() && tuning < Tunings && clock < Clocks && !spare[0] && !spare[1];
  }
};
static_assert(sizeof(Config) == 8);
}  // namespace MidiIn
