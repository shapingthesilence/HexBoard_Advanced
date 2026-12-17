#pragma once
#include <stdint.h>
#include "pitch.h"

// A captured musical voice is independent of its MIDI wire assignment. Main
// core 0 owns this record. A future SPI sink consumes these semantics, not MIDI
// note bytes; no secondary transport or synthesis is implemented here.
struct MusicalVoice {
  uint16_t id = 0, source_key = 0;
  uint32_t generation = 0, onset_us = 0;
  MusicalPitch::Note midi_pitch;  // Exactly the key-map pitch it was captured from.
  uint8_t attack_velocity = 0, release_velocity = 0;
  uint16_t pressure16 = 0;
};
static_assert(sizeof(MusicalVoice) == 20, "Captured voices are padding-free");
