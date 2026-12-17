#pragma once
#include <stddef.h>
#include <stdint.h>
#include "ji_ratios.h"

// Dynamic just intonation: chooses pure tuning offsets for the notes that are
// sounding. Portable to the HexBoard Classic: no allocation, float32 only,
// fixed arrays, no board dependencies. On Advanced, main core 0 only; never
// from acquisition.
//
// The caller gives each note its nominal pitch in cents (from the tuning, any
// reference) and the smaller gap to a neighbouring scale degree. The engine
// returns an offset in cents for each note; the caller scales it by Purity,
// glides held notes to it and adds it to the nominal pitch.
namespace DynamicJI {

enum class Movement : uint8_t { AttackOnly, Settle, Choir };
enum class Drift : uint8_t { Free, Gentle, Medium, Strong, ResetInSilence };
enum class Leader : uint8_t { WholeChord, LowestNote, FirstNote };

struct Settings {
  Movement movement = Movement::Choir;
  Drift drift = Drift::Gentle;
  Leader leader = Leader::WholeChord;
  uint8_t prime_limit = 5;
  const JiRatios::Table* table = nullptr;  // The only ratios allowed, instead of a prime limit. Read by configure().
  bool undertone = false;        // Also read chords as undertone series.
  bool retune_tails = true;      // Release tails follow held notes that move.
  bool share_comma = false;      // A chord no reading leaves without a wolf shares its comma between all its intervals.
  float capture = 0.4f;          // Pair window as a fraction of the local step (< 0.5).
  // Tunables the listening lab settles by ear.
  float settle_ms = 40;          // Settle: how long a new note may still move.
  uint16_t chord_gap_ms = 50;    // A note this much older than the newest belongs to the chord before,
  uint16_t overlap_ms = 300;     // and lifting it this soon after completes a chord change.
  float hysteresis = 1.5f;       // Cost of re-reading held notes (Tenney bits).
  float deviation = 1;           // Cost of moving notes across their window.
  float fixed_mismatch = 4;      // Cost of a reading that fixed notes cannot follow.
  float fourths = 6;             // Cost of a wolf: a fourth or fifth read as anything but 4:3 or 3:2.
  float melodic_ms = 1500;       // Same key replayed within this keeps its pitch.
  float melodic_weight = 2;
  float inertia_per_s = 1, inertia_max = 5;  // Older held notes move less.
  float gentle_s = 6, medium_s = 1.5f, strong_s = 0.5f;  // Drift return time constants.
  float strong_centre = 3;       // Strong also centres each chord on the tuning.
  float silence_ms = 1000;       // Reset in silence.
};

// A reading's lowest harmonic, once reduced, is at most 64: enough for every
// inversion of the sixths and sevenths (C minor 6 over its G is 45:50:60:72).
// Harmonics past kMaxHarmonic are octaves of those up to it, as far as 16 bits go.
constexpr unsigned kMaxNotes = 16, kMaxBase = 64, kMaxHarmonic = 512, kTopHarmonic = 65535;

struct Note {
  uint16_t id = 0, key = 0;
  bool held = false;             // false: a release tail.
  bool pedal = false;            // Held by the sustain pedal, its key up.
  float nominal = 0, step = 100; // Cents.
  float offset = 0;              // Tuned offset from nominal, before Purity.
  uint32_t onset_ms = 0, released_ms = 0, tail_ms = 0;
  uint16_t harmonic = 0;         // In the current reading; 0 when none.
};

enum class ReadingKind : uint8_t { None, Overtone, Undertone, Pairs, Leader };

class Engine {
public:
  Engine();
  void configure(const Settings& settings);
  const Settings& settings() const { return settings_; }
  // Returns false when every slot holds a key that is down. A full set drops
  // the oldest tail, then the oldest note only the pedal holds.
  bool noteOn(uint16_t id, uint16_t key, float nominal, float step, uint32_t now_ms);
  // The note keeps sounding as a tail for tail_ms. Releasing moves no pitch,
  // except that lifting the last chord's keys just after a new chord went down
  // reads the new chord without them. Tails do not join the reading; with
  // retune_tails they follow the held notes when those move.
  void noteOff(uint16_t id, uint32_t now_ms, uint32_t tail_ms);
  // The key is up but the sustain pedal keeps its note sounding: it stays in
  // the chord until the pedal lifts, which reads the chord the keys still hold.
  void sustain(uint16_t id);
  void pedalUp(uint32_t now_ms, uint32_t tail_ms);
  // Drops the oldest pedal-held notes until fewer than this many are held: a
  // synth with that many voices has taken theirs for new notes.
  void makeRoom(unsigned notes);
  // Reads the held chord again, after configure() gave it other ratios or rules.
  void reread(uint32_t now_ms) { solve(now_ms, -1); }
  void tick(uint32_t now_ms);    // Drift return, tails, silence reset.
  void reset();

  unsigned count() const { return count_; }
  const Note& note(unsigned i) const { return notes_[i]; }
  int find(uint16_t id) const;
  float drift() const;           // Mean offset of held notes, cents (display).
  ReadingKind reading() const { return reading_; }
  float readingComplexity() const { return complexity_; }
  // "4:5:6:7", "1/7:1/6:1/5:1/4", "pairs" or "" (lowest pitch first).
  size_t label(char* out, size_t size) const;
  uint32_t revision() const { return revision_; } // Changes when an offset does.

private:
  struct Candidate;
  struct Search;
  void solve(uint32_t now, int fresh);
  bool searchReading(const uint8_t* members, unsigned n, uint32_t now, int fresh, Candidate& best);
  unsigned usableFrom(unsigned h) const;
  bool prepareSearch(const uint8_t* members, unsigned n, bool undertone, Search& s) const;
  void scoreCandidate(Search& s, unsigned base, float bound) const;
  void applyReading(const Candidate& c, uint32_t now, int fresh);
  void solvePairs(uint32_t now, int fresh, bool share = false);
  void solveFirstNote(uint32_t now, int fresh);
  bool pairTarget(unsigned from, unsigned to, float& wanted, float& tenney) const;
  void followTails(const float* before, int fresh, uint32_t now);
  bool movable(unsigned i, uint32_t now, int fresh) const;
  bool movesWhole(uint32_t now, int fresh) const;
  float tether(unsigned i, uint32_t now, int fresh, float& home) const;
  float pairWindow(unsigned a, unsigned b) const;
  void addRatio(unsigned num, unsigned den, unsigned most);
  bool allowed(unsigned a, unsigned b) const;
  void setOffset(unsigned i, float offset);
  void letGo(unsigned i, uint32_t now_ms, uint32_t tail_ms);
  bool dropPedalled();
  void remove(unsigned i);

  Settings settings_;
  Note notes_[kMaxNotes];
  unsigned count_ = 0;
  uint32_t revision_ = 0, silent_since_ = 0, last_tick_ = 0;
  bool silent_ = true, ticked_ = false;
  float baseline_ = 0;           // Where a new note starts with nothing to tune to.
  float owed_ = 0, paying_ = 0;  // Drift return held up by a note that must stay, and what this solve makes good.
  ReadingKind reading_ = ReadingKind::None;
  float complexity_ = 0;
  // Recently released keys, for melodic memory.
  struct Memory { uint16_t key; float offset; uint32_t at; bool used; };
  Memory memory_[kMaxNotes] = {};
  unsigned memory_next_ = 0;
  // Ratio classes in [1, 2), or [1, 3) for a table that repeats at 3/1, simplest
  // first: the simplest within the prime limit, or a table's, each with its inversion.
  struct Ratio { float cents, tenney; uint16_t num, den; };
  static constexpr unsigned kLimitRatios = 96, kRatios = 2 * JiRatios::kMaxRatios + 1;
  Ratio ratios_[kRatios];
  uint8_t by_cents_[kRatios];    // A table's, lowest first, to find a pair's ratio.
  unsigned ratio_count_ = 0;
  bool table_ = false;
  float repeat_ = 1200;          // Cents after which the classes repeat.
  uint32_t usable_[kMaxHarmonic / 32 + 1] = {};  // Harmonics the limit or table allows, a bit each.
};

// Shared helpers, exposed for tests and the lab.
float harmonicCents(unsigned n);     // 1200·log2(n), n ≤ kMaxHarmonic.
float tenneyHeight(unsigned a, unsigned b); // Octave-reduced ratio a:b, bits.
unsigned largestPrime(unsigned n);

}  // namespace DynamicJI
