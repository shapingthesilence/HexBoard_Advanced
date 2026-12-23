#pragma once
#include <stdint.h>

// What the stick does on Performance (Setup > Stick): one job for left and
// right, one for up and down. Pure; PerformanceControls runs it.
namespace StickJobs {
// Stored in the user settings: never renumber. Unset is an older record's zero.
enum Job : uint8_t { Unset, Off, Bend, Modulation, Octave, Step, Profile, kJobs };
constexpr Job kDefaultAcross = Bend, kDefaultUpDown = Modulation;
// The first two follow the stick and spring back with it; the others act once per flick.
constexpr bool follows(uint8_t job) { return job == Bend || job == Modulation; }
constexpr bool steps(uint8_t job) { return job >= Octave && job < kJobs; }
struct Names { const char* name; const char* brief; const char* less; const char* more; };
// less and more: what a push left or down, and right or up, does.
constexpr Names kNames[kJobs] = {{"Off", "off", "", ""}, {"Off", "off", "", ""}, {"Pitch bend", "pitch", "Bend-", "Bend+"}, {"Modulation", "mod", "Mod-", "Mod+"},
                                 {"Octave", "octave", "Oct-", "Oct+"}, {"Step", "step", "Step-", "Step+"}, {"Profile", "profile", "Prev", "Next"}};
// Bend range in quarter semitones. The synth and the MIDI bend range both end at two semitones.
constexpr uint8_t kMaxBend = 8;

struct Config {
  uint8_t across = kDefaultAcross, upDown = kDefaultUpDown, bend = kMaxBend;
  bool valid() const { return across > Unset && across < kJobs && upDown > Unset && upDown < kJobs && bend && bend <= kMaxBend; }
};

// One flick, one step. The direction is decided where the stick passes three
// fifths of its travel, and then nothing more counts until it is back near
// centre: a bend that wanders toward the other axis, or a stick held over,
// never steps. A push must be clearly along one direction.
class Flick {
 public:
  static constexpr int kFire = 1229, kRest = 512;  // Of 2,048.
  void reset() { ready_ = false; seen_ = 0; }
  // Offsets from centre, right and down positive; a visit every 10 ms. Returns
  // 0, or the direction: +-1 across (right positive), +-2 up and down (up positive).
  int next(int x, int y, bool pressed) {
    const int ax = x < 0 ? -x : x, ay = y < 0 ? -y : y;
    if (pressed) { reset(); return 0; }
    if (ax < kRest && ay < kRest) { ready_ = true; seen_ = 0; return 0; }
    if (!ready_ || (ax < kFire && ay < kFire)) { seen_ = 0; return 0; }
    // Two readings in a row, so a spring back past centre is not a push.
    if (!seen_) { seen_ = 1; return 0; }
    ready_ = false; seen_ = 0;
    if (2 * ax >= 3 * ay) return x > 0 ? 1 : -1;
    if (2 * ay >= 3 * ax) return y < 0 ? 2 : -2;
    return 0;
  }
 private:
  bool ready_ = false;
  uint8_t seen_ = 0;
};
}
