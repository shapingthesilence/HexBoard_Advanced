#pragma once
#include <stdint.h>

namespace ListeningLevels {
constexpr uint8_t kDefault = 6, kMax = 16;
constexpr uint16_t kPresent = 1u << 10;
constexpr uint16_t pack(unsigned speaker, unsigned headphones) {
  return kPresent | speaker | (headphones << 5);
}
constexpr unsigned speaker(uint16_t levels) { return levels & 31; }
constexpr unsigned headphones(uint16_t levels) { return (levels >> 5) & 31; }
constexpr bool valid(unsigned levels) {
  return (levels & ~1023u) == kPresent && speaker(levels) <= kMax && headphones(levels) <= kMax;
}

// Main owns the durable preference; audio owns the rocker and codec.
// Until the audio controller echoes a restore, ignore its pre-restore levels.
struct Link {
  uint16_t levels = pack(kDefault, kDefault), restore = 0;
  void load(uint16_t saved) { levels = restore = saved; }
  void accept(unsigned received) {
    if (!received) { restore = levels; return; } // Audio restarted before the main controller.
    if (!valid(received) || (restore && restore != received)) return;
    levels = received;
    restore = 0;
  }
};
inline Link link;
}
