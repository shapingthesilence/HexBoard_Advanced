#pragma once
#include <algorithm>
#include <cstdint>
#include "protocol.h"

// Voice stealing shared by Wavetable, Physical Strings and the Sampler. A
// stolen voice is never cut: it fades out with a smoothstep, and the incoming
// note takes the slot at the first block boundary after the fade ends.
//
// The fade follows the incoming sound's attack: a tenth of it, at least
// kShortestSeconds and at most kLongestSeconds. A percussive note waits one
// block (2.9 ms at 128 frames); a slow pad waits at most three blocks, a
// small fraction of its own rise. Wavetable's mono has slots to spare, so there
// the old note takes the same fade in its own slot and nothing waits. Events for the waiting note are held and
// replayed when it starts.
namespace VoiceSteal {
constexpr float kShortestSeconds = .0015f, kLongestSeconds = .008f, kAttackShare = .1f;
constexpr float kRate = 44100.f;
constexpr float fadeSeconds(float attackSeconds) {
  const float share = (attackSeconds > 0 ? attackSeconds : 0.f) * kAttackShare;
  return share < kShortestSeconds ? kShortestSeconds : share > kLongestSeconds ? kLongestSeconds : share;
}
constexpr unsigned fadeFrames(float attackSeconds, float rate = kRate) {
  return unsigned(fadeSeconds(attackSeconds) * rate + .5f);
}
static_assert(fadeFrames(0) == 66 && fadeFrames(1) == 353, "Steal fade range");

// The stolen voice's fade, in frames from the slot's point of view.
struct Fade {
  uint16_t total = 0, done = 0;
  void begin(unsigned frames) { total = uint16_t(std::clamp(frames, 1u, 65535u)); done = 0; }
  void clear() { total = done = 0; }
  bool active() const { return total != 0; }
  bool finished() const { return total && done >= total; }
  // Gain for frame i of the block about to render (1 when not fading).
  float gain(unsigned i) const {
    if (!total) return 1.f;
    const unsigned k = done + i + 1u;
    if (k >= total) return 0.f;
    const float t = float(k) / float(total);
    return 1.f - t * t * (3.f - 2.f * t);
  }
  void advance(unsigned frames) { if (total) done = uint16_t(std::min<unsigned>(total, done + frames)); }
};

// The note waiting for a fading slot, and what happened to it meanwhile.
struct Pending {
  MusicalSpi::Event on{};
  uint32_t age = 0;
  bool waiting = false, released = false;
  uint8_t releaseVelocity = 0;
  void begin(const MusicalSpi::Event& e, uint32_t order) { on = e; age = order; waiting = true; released = false; releaseVelocity = 0; }
  void clear() { waiting = released = false; }
  bool held() const { return waiting && !released; }
  bool matches(uint16_t id, uint32_t generation) const { return waiting && on.id == id && on.generation == generation; }
  // Applies an event addressed to the waiting note. Returns true when the
  // event was for it (and is therefore consumed).
  bool absorb(const MusicalSpi::Event& e) {
    if (!matches(e.id, e.generation)) return false;
    switch (e.kind) {
      case MusicalSpi::Off: released = true; releaseVelocity = e.velocity; return true;
      case MusicalSpi::Pressure: if (!released) on.pressure = e.pressure; return true;
      case MusicalSpi::Retune: on.value = e.value; return true;  // Released or not: its tail is heard.
      case MusicalSpi::On: return true;  // Duplicate start.
      default: return false;
    }
  }
  // The release to replay once the note has started.
  MusicalSpi::Event releaseEvent() const {
    MusicalSpi::Event e = on; e.kind = MusicalSpi::Off; e.velocity = releaseVelocity; return e;
  }
};
}
