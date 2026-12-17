// Dynamic JI engine contracts. Listening and default
// choices were made by ear; these hold the rules.
#include "../src/musical/dynamic_ji.h"
#include <algorithm>
#include <cassert>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>
using namespace DynamicJI;

namespace {
Engine ji;
float pitch(uint16_t id) { const int i = ji.find(id); assert(i >= 0); return ji.note(unsigned(i)).nominal + ji.note(unsigned(i)).offset; }
float interval(uint16_t low, uint16_t high) { return pitch(high) - pitch(low); }
float ratio(unsigned n, unsigned d) { return 1200.f * std::log2(float(n) / float(d)); }
bool near(float a, float b, float tolerance = 0.05f) { return std::fabs(a - b) <= tolerance; }
std::string label() { char text[64]; ji.label(text, sizeof text); return text; }
void start(Settings s = Settings()) { ji.configure(s); ji.reset(); }
// 12-ET note: semitones from C4.
void on(uint16_t id, int semitone, uint32_t t, float step = 100) { assert(ji.noteOn(id, uint16_t(id), semitone * 100.f, step, t)); }
}  // namespace

int main() {
  // Helpers: interval complexity is octave-reduced and the same either way up.
  assert(near(tenneyHeight(4, 7), std::log2(28.f), 1e-3f) && near(tenneyHeight(7, 4), tenneyHeight(4, 7), 1e-6f));
  assert(near(tenneyHeight(2, 3), std::log2(6.f), 1e-3f) && near(tenneyHeight(1, 6), std::log2(6.f), 1e-3f));
  assert(tenneyHeight(5, 5) == 0 && tenneyHeight(1, 8) == 0 && largestPrime(63) == 7 && largestPrime(1) == 1);

  // A struck major chord is pure: 4:5:6.
  start();
  on(1, 0, 0); on(2, 4, 0); on(3, 7, 0);
  assert(near(interval(1, 2), ratio(5, 4)) && near(interval(1, 3), ratio(3, 2)) && label() == "4:5:6");

  // Whole-chord Choir: every order of a rolled D minor seventh ends the same,
  // 10:12:15:18, whatever arrives first.
  const int dm7[4] = {2, 5, 9, 12};
  int order[4] = {0, 1, 2, 3};
  std::vector<float> first;
  do {
    start();
    for (unsigned k = 0; k < 4; ++k) on(uint16_t(order[k] + 1), dm7[order[k]], k * 300);
    ji.tick(2000);
    std::vector<float> shape = {interval(1, 2), interval(1, 3), interval(1, 4)};
    assert(label() == "10:12:15:18");
    if (first.empty()) first = shape;
    for (unsigned k = 0; k < 3; ++k) assert(near(shape[k], first[k]));
  } while (std::next_permutation(order, order + 4));
  assert(near(first[0], ratio(6, 5)) && near(first[1], ratio(3, 2)) && near(first[2], ratio(9, 5)));

  // Attack only: a note keeps the pitch it started with.
  Settings attack; attack.movement = Movement::AttackOnly;
  start(attack);
  on(1, 12, 0);
  float c = pitch(1);
  on(2, 2, 300); const float d = pitch(2);
  on(3, 5, 600); on(4, 9, 900); ji.tick(5000);
  assert(pitch(1) == c && pitch(2) == d);

  // Prime limit 5 by default; the seventh harmonic needs limit 7.
  assert(Settings().prime_limit == 5);
  Settings seven; seven.prime_limit = 7;

  // Choir: the barbershop lock moves held notes; D–F narrows into 4:5:6:7.
  start(seven);
  on(1, 2, 0); on(2, 5, 0);              // D F: 5:6
  assert(near(interval(1, 2), ratio(6, 5)));
  on(3, -5, 2000); on(4, -1, 2020);      // G3 B3: G7
  assert(label() == "4:5:6:7" && near(interval(3, 2), ratio(7, 4)) && near(interval(1, 2), ratio(7, 6)));

  // Settle: notes older than the window stay put; younger ones may move.
  Settings settle = seven; settle.movement = Movement::Settle;
  start(settle);
  on(1, 2, 0); on(2, 5, 0);
  const float f = pitch(2);
  on(3, -5, 2000); on(4, -1, 2020);
  assert(pitch(2) == f);

  // Leaders. Lowest note: the bass never moves once a later note arrives.
  Settings lowest; lowest.leader = Leader::LowestNote;
  start(lowest);
  on(1, -12, 0); const float bass = pitch(1);
  on(2, 4, 100); on(3, 7, 200); on(4, 10, 300); on(5, 14, 400);
  assert(pitch(1) == bass);
  // First note: each new note tunes to the oldest held note only.
  Settings lead; lead.leader = Leader::FirstNote;
  start(lead);
  on(1, 0, 0); on(2, 4, 100); on(3, 7, 200);
  assert(near(interval(1, 2), ratio(5, 4)) && near(interval(1, 3), ratio(3, 2)));

  // Undertones: the mirror of 4:5:6:7 reads as 1/7:1/6:1/5:1/4 only when allowed.
  start(seven);
  on(1, 2, 0); on(2, 5, 0); on(3, 8, 0); on(4, 12, 0);
  assert(label() == "5:6:7:9");
  Settings under = seven; under.undertone = true;
  start(under);
  on(1, 2, 0); on(2, 5, 0); on(3, 8, 0); on(4, 12, 0);
  assert(label() == "1/7:1/6:1/5:1/4" && near(interval(1, 4), ratio(7, 4)) && near(interval(3, 4), ratio(5, 4)));
  // A plain triad keeps its overtone name even with undertones allowed.
  start(under);
  on(1, 0, 0); on(2, 4, 0); on(3, 7, 0);
  assert(label() == "4:5:6");

  // Any tuning: 31-EDO's two sevenths stay distinct.
  const float s31 = 1200.f / 31;
  auto edo = [&](uint16_t id, int steps, uint32_t t) { assert(ji.noteOn(id, id, steps * s31, s31, t)); };
  start(seven);
  edo(1, 0, 0); edo(2, 10, 0); edo(3, 18, 0); edo(4, 25, 0);
  assert(label() == "4:5:6:7" && near(interval(1, 4), ratio(7, 4)));
  start(seven);
  edo(1, 0, 0); edo(2, 10, 0); edo(3, 18, 0); edo(4, 26, 0);
  assert(label() == "20:25:30:36" && near(interval(1, 4), ratio(9, 5)));
  // Bohlen–Pierce: no octaves, still 3:5:7.
  const float bp = 1901.955f / 13;
  start(seven);
  assert(ji.noteOn(1, 1, 0, bp, 0) && ji.noteOn(2, 2, 6 * bp, bp, 0) && ji.noteOn(3, 3, 10 * bp, bp, 0));
  assert(label() == "3:5:7" && near(interval(1, 2), ratio(5, 3)) && near(interval(1, 3), ratio(7, 3)));

  // A pair with no ratio inside its window keeps its nominal interval: a
  // tritone at prime limit 3.
  Settings three; three.prime_limit = 3;
  start(three);
  on(1, 0, 0); on(2, 6, 0);
  assert(near(interval(1, 2), 600) && label() == "pairs");

  // Capture windows: no note moves further than capture × step from the
  // others, so neighbouring degrees never merge.
  start();
  for (int k = 0; k < 6; ++k) on(uint16_t(k + 1), k, 0);  // Chromatic cluster.
  for (int a = 1; a <= 6; ++a)
    for (int b = a + 1; b <= 6; ++b) assert(interval(uint16_t(a), uint16_t(b)) > 0);

  // At limit 5 a dominant seventh takes 9:5, not 7:4.
  start();
  on(1, -5, 0); on(2, -1, 0); on(3, 2, 0); on(4, 5, 0);
  assert(label() == "20:25:30:36");

  // Drift: the comma pump. Free sinks by about a comma per cycle; Gentle,
  // Medium and Strong stay progressively closer to home.
  auto pump = [&](Drift drift) {
    Settings s; s.drift = drift;
    start(s);
    const int chords[5][3] = {{0, 4, 7}, {0, 4, 9}, {2, 5, 9}, {2, 7, 11}, {0, 4, 7}};
    std::vector<int> heldKeys;
    uint32_t t = 0;
    for (unsigned cycle = 0; cycle < 2; ++cycle)
      for (unsigned k = cycle ? 1 : 0; k < 5; ++k, t += 1300) {
        const int* want = chords[k];
        for (auto it = heldKeys.begin(); it != heldKeys.end();)
          if (std::find(want, want + 3, *it) == want + 3) { ji.noteOff(uint16_t(*it + 20), t, 0); it = heldKeys.erase(it); }
          else ++it;
        for (unsigned n = 0; n < 3; ++n)
          if (std::find(heldKeys.begin(), heldKeys.end(), want[n]) == heldKeys.end()) { on(uint16_t(want[n] + 20), want[n], t); heldKeys.push_back(want[n]); }
        for (uint32_t tick = t; tick < t + 1300; tick += 10) ji.tick(tick);
      }
    return ji.drift();
  };
  const float free = pump(Drift::Free), gentle = pump(Drift::Gentle), medium = pump(Drift::Medium), strong = pump(Drift::Strong);
  std::printf("comma pump drift after two cycles: free %.1f, gentle %.1f, medium %.1f, strong %.1f cents\n", free, gentle, medium, strong);
  assert(free < -35 && std::fabs(gentle) < 25 && std::fabs(medium) < 10 && std::fabs(strong) < std::fabs(medium));

  // Reset in silence: drift returns once everything has been quiet.
  Settings reset; reset.drift = Drift::ResetInSilence;
  start(reset);
  on(1, 0, 0); on(2, 4, 0); on(3, 7, 0);
  ji.noteOff(1, 500, 0); ji.noteOff(2, 500, 0); ji.noteOff(3, 500, 0);
  ji.tick(600); ji.tick(1600);
  on(4, 0, 1700);
  assert(near(pitch(4), 0));

  // Melodic memory: a key replayed soon keeps its pitch.
  start();
  on(1, -12, 0); on(2, 4, 100);
  const float e = pitch(2);
  ji.noteOff(2, 600, 0);
  on(3, 7, 700); ji.noteOff(3, 1100, 0);
  on(2, 4, 1200);
  assert(near(pitch(2), e));

  // Release tails stay out of the reading but follow the held notes. Strong
  // drift re-centres C when G arrives; the tail E keeps 5:4 above it.
  Settings strongDrift; strongDrift.drift = Drift::Strong;
  start(strongDrift);
  on(1, 0, 0); on(2, 4, 0);
  ji.noteOff(2, 500, 300);
  const float tail = pitch(2), root = pitch(1);
  on(3, 7, 600);
  assert(label() == "2:3" && pitch(1) != root && pitch(2) != tail && near(interval(1, 2), ratio(5, 4)));
  ji.tick(700); assert(ji.find(2) >= 0);
  ji.tick(800); assert(ji.find(2) < 0);
  // Releasing never moves pitch: not the notes still held, not the tails,
  // even when a whole chord releases note by note.
  for (Drift drift : {Drift::Gentle, Drift::Strong}) {
    Settings s = seven; s.drift = drift;
    start(s);
    on(1, -12, 0); on(2, 4, 0); on(3, 7, 0); on(4, 10, 0);
    float held[4];
    for (uint16_t k = 0; k < 4; ++k) held[k] = pitch(uint16_t(k + 1));
    ji.noteOff(2, 900, 2000);
    for (uint16_t k = 0; k < 4; ++k) assert(pitch(uint16_t(k + 1)) == held[k]);
    ji.noteOff(4, 1000, 2000); ji.noteOff(1, 1000, 2000); ji.noteOff(3, 1000, 2000);
    for (uint32_t t = 1000; t < 2900; t += 3) ji.tick(t);
    for (uint16_t k = 0; k < 4; ++k) assert(pitch(uint16_t(k + 1)) == held[k]);
  }

  // Any voicing, in any order: each note anywhere in four octaves, the chords
  // players use most stay pure. High harmonics crowd together, so the nearest
  // one is often wrong (81 for 80), and inversions start high (45:50:60:72).
  {
    struct Chord { std::vector<int> semitones; std::vector<float> ratio; };  // Against the first note, within an octave.
    const std::vector<Chord> chords = {
      {{0, 4, 7}, {1, 5/4.f, 3/2.f}}, {{0, 3, 7}, {1, 6/5.f, 3/2.f}}, {{0, 5, 7}, {1, 4/3.f, 3/2.f}},
      {{0, 4, 7, 10}, {1, 5/4.f, 3/2.f, 9/5.f}}, {{0, 4, 7, 11}, {1, 5/4.f, 3/2.f, 15/8.f}}, {{0, 3, 7, 10}, {1, 6/5.f, 3/2.f, 9/5.f}},
      {{0, 4, 7, 9}, {1, 5/4.f, 3/2.f, 5/3.f}}, {{0, 3, 7, 9}, {1, 6/5.f, 3/2.f, 5/3.f}}, {{0, 3, 6, 10}, {1, 6/5.f, 36/25.f, 9/5.f}},
      {{0, 4, 7, 11, 2}, {1, 5/4.f, 3/2.f, 15/8.f, 9/8.f}}, {{0, 4, 7, 10, 2}, {1, 5/4.f, 3/2.f, 9/5.f, 9/8.f}},
      {{0, 3, 7, 10, 2}, {1, 6/5.f, 3/2.f, 9/5.f, 9/8.f}}, {{0, 3, 7, 2}, {1, 6/5.f, 3/2.f, 9/8.f}}, {{0, 4, 7, 2}, {1, 5/4.f, 3/2.f, 9/8.f}}, {{0, 5, 7, 10}, {1, 4/3.f, 3/2.f, 16/9.f}},
      {{0, 5, 10, 3}, {1, 4/3.f, 16/9.f, 32/27.f}}};
    uint32_t seed = 1;
    auto random = [&](unsigned n) { seed = seed * 1664525u + 1013904223u; return (seed >> 16) % n; };
    for (const Chord& chord : chords) for (unsigned voicing = 0; voicing < 400; ++voicing) {
      start();
      std::vector<unsigned> turn(chord.semitones.size());
      std::vector<int> octave(turn.size());
      for (unsigned k = 0; k < turn.size(); ++k) { turn[k] = k; octave[k] = int(random(4)); }
      for (unsigned k = 0; k < turn.size(); ++k) std::swap(turn[k], turn[random(unsigned(turn.size()))]);
      uint32_t t = 0;
      for (unsigned k : turn) { on(uint16_t(k + 1), chord.semitones[k] + 12 * octave[k], t); t += 30 + random(300); }
      for (unsigned k = 1; k < turn.size(); ++k)
        assert(near(interval(1, uint16_t(k + 1)), 1200.f * float(octave[k] - octave[0]) + 1200.f * std::log2(chord.ratio[k])));
    }
  }

  // Fourths and fifths stay pure where a chord allows it, whatever order its
  // notes go down in: 7sus4 and four notes in fourths, also where a 7-limit would
  // rather have 7:4 and a 21:16 for the fourth. Where no reading can, one of
  // them takes the whole comma and everything else is pure (C6/9, five notes in
  // fourths, the "So What" voicing), or with share_comma each takes a little.
  {
    const auto sour = [&](unsigned n, float& fourth, float& third) {
      unsigned wolves = 0;
      fourth = third = 0;
      for (uint16_t a = 1; a <= n; ++a) for (uint16_t b = 1; b <= n; ++b) {
        const float apart = ji.note(unsigned(ji.find(b))).nominal - ji.note(unsigned(ji.find(a))).nominal;
        if (apart <= 0) continue;
        const int semitones = int(std::lround(apart / 100)) % 12;
        const float pure = semitones == 5 ? ratio(4, 3) : semitones == 7 ? ratio(3, 2) : semitones == 3 ? ratio(6, 5) : semitones == 4 ? ratio(5, 4)
                         : semitones == 8 ? ratio(8, 5) : semitones == 9 ? ratio(5, 3) : -1;
        if (pure < 0) continue;
        const float off = std::fabs(std::fmod(interval(a, b), 1200.f) - pure);
        float& worst = semitones == 5 || semitones == 7 ? fourth : third;
        if (off > worst) worst = off;
        wolves += (semitones == 5 || semitones == 7) && off > 1;
      }
      return wolves;
    };
    const auto everyOrder = [&](const std::vector<int>& chord, uint8_t limit, bool share, auto check) {
      std::vector<unsigned> turn(chord.size());
      for (unsigned k = 0; k < turn.size(); ++k) turn[k] = k;
      do {
        Settings s; s.prime_limit = limit; s.share_comma = share; start(s);
        for (unsigned k = 0; k < turn.size(); ++k) on(uint16_t(turn[k] + 1), chord[turn[k]], k * 150);
        check();
      } while (std::next_permutation(turn.begin(), turn.end()));
    };
    float fourth, third;
    for (bool share : {false, true}) for (uint8_t limit : {uint8_t(5), uint8_t(7)}) {
      everyOrder({0, 5, 7, 10}, limit, share, [&] { assert(label() == "18:24:27:32" && !sour(4, fourth, third)); });
      everyOrder({0, 5, 10, 15}, limit, share, [&] { assert(label() == "27:36:48:64" && !sour(4, fourth, third)); });
    }
    for (const auto& chord : {std::vector<int>{0, 4, 7, 9, 14}, {0, 5, 10, 15, 20}, {4, 9, 14, 19, 23}}) {
      everyOrder(chord, 5, false, [&] { assert(sour(5, fourth, third) == 1 && near(fourth, ratio(81, 80)) && third < 0.05f && label() != "pairs"); });
      everyOrder(chord, 5, true, [&] { assert(sour(5, fourth, third) > 1 && fourth < 12 && third < 10 && label() == "pairs"); });
    }
    // A chord that can be pure never shares, and 5-EDO's narrow fourths count too.
    Settings share; share.share_comma = true; start(share);
    on(1, 0, 0); on(2, 4, 0); on(3, 7, 0); on(4, 9, 0);
    assert(label() == "12:15:18:20" && !sour(4, fourth, third) && third < 0.05f);
    Settings seventh; seventh.prime_limit = 7; start(seventh);
    for (unsigned k = 0; k < 3; ++k) assert(ji.noteOn(uint16_t(k + 1), uint16_t(k + 1), float(k) * 480, 240, 0));
    assert(label() == "9:12:16");
  }

  // Legato: the new chord goes down before the old one is up, so D minor's
  // notes first tune to C major's as well. Once those lift it is read as it
  // stands; in Attack only, notes still keep the pitch they started with.
  for (uint32_t overlap : {5u, 40u, 250u}) {
    start();
    on(1, 0, 0); on(2, 4, 0); on(3, 7, 0);
    for (uint32_t t = 0; t < 800; t += 10) ji.tick(t);
    on(4, 2, 800); on(5, 5, 808); on(6, 9, 816);
    for (uint16_t k = 1; k <= 3; ++k) ji.noteOff(k, 816 + overlap + k * 5, 1500);
    assert(label() == "10:12:15" && near(interval(4, 5), ratio(6, 5)) && near(interval(4, 6), ratio(3, 2)));
  }
  start(attack);
  on(1, 0, 0); on(2, 4, 0); on(3, 7, 0); on(4, 2, 800); on(5, 9, 808);
  { const float low = pitch(4), high = pitch(5); for (uint16_t k = 1; k <= 3; ++k) ji.noteOff(k, 850, 0); assert(pitch(4) == low && pitch(5) == high); }
  // A short chord let go note by note still bends nowhere, and a bass held on
  // under later notes may lift without moving them.
  start(seven);
  on(1, -5, 0); on(2, -1, 5); on(3, 2, 9); on(4, 5, 14);
  for (uint16_t k = 1; k <= 4; ++k) {
    float still[4]; for (uint16_t n = 0; n < 4; ++n) still[n] = pitch(uint16_t(n + 1));
    ji.noteOff(k, 90u + k * 6, 900);
    for (uint16_t n = 0; n < 4; ++n) assert(pitch(uint16_t(n + 1)) == still[n]);
  }
  start();
  on(1, -24, 0); on(2, 2, 500); on(3, 9, 510);
  { const float low = pitch(2), high = pitch(3); ji.noteOff(1, 1500, 0); assert(pitch(2) == low && pitch(3) == high); }

  // Drift return never bends a held chord: it moves as a whole, or, with a note
  // that must stay (the Lowest note leader's bass, a settled note), not at all.
  for (Movement movement : {Movement::Choir, Movement::Settle, Movement::AttackOnly})
    for (Leader leader : {Leader::WholeChord, Leader::LowestNote, Leader::FirstNote})
      for (Drift drift : {Drift::Gentle, Drift::Medium, Drift::Strong}) {
        Settings s; s.movement = movement; s.leader = leader; s.drift = drift;
        start(s);
        on(1, -12, 0); on(2, 4, 150); on(3, 7, 175);
        const float third = interval(1, 2), fifth = interval(1, 3), low = pitch(1);
        for (uint32_t t = 180; t < 9000; t += 10) ji.tick(t);
        assert(near(interval(1, 2), third, 0.01f) && near(interval(1, 3), fifth, 0.01f));
        if (leader == Leader::LowestNote) assert(pitch(1) == low);
      }

  // What the Lowest note leader's bass holds up is made good once it changes:
  // over a comma pump with moving bass the harmony stays near the tuning.
  {
    Settings s; s.leader = Leader::LowestNote; s.drift = Drift::Medium;
    start(s);
    const int chords[4][4] = {{-24, 0, 4, 7}, {-27, 0, 4, 9}, {-22, 2, 5, 9}, {-29, 2, 7, 11}};
    float farthest = 0;
    uint32_t t = 0;
    for (unsigned k = 0; k < 40; ++k, t += 1300) {
      for (unsigned i = ji.count(); i-- > 0;) {
        const int key = int(ji.note(i).id) - 50;
        if (std::find(chords[k % 4], chords[k % 4] + 4, key) == chords[k % 4] + 4) ji.noteOff(ji.note(i).id, t, 0);
      }
      for (int key : chords[k % 4]) if (ji.find(uint16_t(key + 50)) < 0) on(uint16_t(key + 50), key, t);
      for (uint32_t tick = t; tick < t + 1300; tick += 10) ji.tick(tick);
      farthest = std::max(farthest, std::fabs(ji.drift()));
    }
    assert(farthest < 15);
  }

  // Sustain pedal: notes let go stay in the chord, so one finger at a time
  // still builds a pure one; when the pedal lifts, the keys still down are read
  // without them.
  start();
  { uint32_t t = 0; for (int k : {0, 4, 7, 12}) { on(uint16_t(k + 1), k, t); ji.tick(t + 150); ji.sustain(uint16_t(k + 1)); t += 200; } }
  assert(label() == "4:5:6:8" && near(interval(1, 5), ratio(5, 4)) && near(interval(1, 8), ratio(3, 2)) && ji.note(0).pedal);
  on(30, 2, 1000); on(31, 5, 1005); on(32, 9, 1010);
  ji.pedalUp(1150, 800);
  assert(label() == "10:12:15" && near(interval(30, 32), ratio(3, 2)) && !ji.note(0).held && ji.find(1) >= 0);
  ji.tick(2000); assert(ji.find(1) < 0);
  // Notes only the pedal holds give way: to the synth's voices, then to a full set.
  start();
  for (unsigned k = 0; k < 12; ++k) { on(uint16_t(k + 1), int(k * 5 % 37), k * 100); ji.sustain(uint16_t(k + 1)); }
  ji.makeRoom(10);
  assert(ji.count() == 9 && ji.find(3) < 0 && ji.find(4) >= 0);
  for (unsigned k = 0; k < kMaxNotes; ++k) on(uint16_t(k + 50), int(k * 5 % 37), 2000 + k);
  assert(ji.count() == kMaxNotes && ji.find(12) < 0 && !ji.noteOn(99, 99, 0, 100, 2100));

  // With retune_tails off, a tail keeps its pitch.
  strongDrift.retune_tails = false;
  start(strongDrift);
  on(1, 0, 0); on(2, 4, 0);
  ji.noteOff(2, 500, 300);
  const float kept = pitch(2);
  on(3, 7, 600);
  assert(pitch(2) == kept);

  // A tuning's own table: only its ratios, their inversions and repeats.
  {
    const auto field = [](uint8_t choice, std::initializer_list<std::pair<const char*, std::pair<int, std::vector<std::pair<unsigned, unsigned>>>>> list) {
      std::vector<uint8_t> out = {choice};
      for (const auto& t : list) {
        out.push_back(uint8_t(std::strlen(t.first)));
        out.insert(out.end(), t.first, t.first + std::strlen(t.first));
        out.push_back(uint8_t(t.second.first)); out.push_back(uint8_t(t.second.second.size()));
        for (const auto& r : t.second.second) for (unsigned v : {r.first, r.second}) { out.push_back(uint8_t(v)); out.push_back(uint8_t(v >> 8)); }
      }
      return out;
    };
    const auto bytes = field(JiRatios::kTable + 1, {
        {"Thirds", {2, {{5, 4}, {6, 5}, {3, 2}}}}, {"Pythagorean", {2, {{3, 2}, {9, 8}, {32, 27}, {81, 64}, {27, 16}, {16, 9}}}},
        {"Sevens", {2, {{5, 4}, {6, 5}, {3, 2}, {7, 4}, {7, 5}, {7, 6}}}}, {"Open", {2, {{5, 4}, {3, 2}}}}, {"Tritave", {3, {{5, 3}, {7, 5}, {7, 3}, {9, 7}}}}});
    assert(JiRatios::tables(bytes.data(), unsigned(bytes.size())) == 5);
    const auto use = [&](unsigned index) {
      JiRatios::Table table; assert(JiRatios::table(bytes.data(), unsigned(bytes.size()), index, table));
      Settings s; s.table = &table; start(s);
    };
    use(0); on(1, 0, 0); on(2, 4, 0); on(3, 7, 0);
    assert(label() == "4:5:6" && near(interval(1, 2), ratio(5, 4)));
    use(0); on(1, 4, 0); on(2, 7, 0); on(3, 12, 0); on(4, 28, 0);  // Inverted, and a third two octaves wide.
    assert(near(interval(1, 2), ratio(6, 5)) && near(interval(1, 3), ratio(8, 5)) && near(interval(3, 4), ratio(5, 2)));
    use(1); on(1, 0, 0); on(2, 4, 0); on(3, 7, 0);
    assert(near(interval(1, 2), ratio(81, 64)) && near(interval(1, 3), ratio(3, 2)));
    use(2); on(1, 0, 0); on(2, 4, 0); on(3, 7, 0); on(4, 10, 0);
    assert(label() == "4:5:6:7");
    // A reading with an interval the table leaves out is refused: each pair
    // it does list is tuned instead.
    use(3); on(1, 0, 0); on(2, 4, 0); on(3, 7, 0);
    assert(label() == "pairs" && near(interval(1, 2), ratio(5, 4)) && near(interval(1, 3), ratio(3, 2)));
    use(3); on(1, 0, 0); on(2, 2, 0);
    assert(near(interval(1, 2), 200));  // Nothing listed is near a whole tone.
    // Repeating at 3/1, an octave is not a ratio of its own.
    use(4); const float bp = ratio(3, 1) / 13;
    for (unsigned k = 0; k < 3; ++k) assert(ji.noteOn(uint16_t(k + 1), uint16_t(k + 1), (k == 0 ? 0 : k == 1 ? 6 : 10) * bp, bp, 0));
    assert(label() == "3:5:7");
    use(4); assert(ji.noteOn(1, 1, 0, bp, 0) && ji.noteOn(2, 2, 19 * bp, bp, 0));
    assert(near(interval(1, 2), ratio(5, 1)));
    use(4); on(1, 0, 0); on(2, 12, 0);
    assert(near(interval(1, 2), 1200));
    // Back to a limit, the table is forgotten.
    start(); on(1, 0, 0); on(2, 4, 0); on(3, 7, 0);
    assert(label() == "4:5:6");
    // Fields no tuning may carry.
    const auto bad = [&](std::vector<uint8_t> b) { return JiRatios::tables(b.data(), unsigned(b.size())) < 0; };
    assert(JiRatios::tables(nullptr, 0) == 0 && !bad({7}) && bad({9}) && bad({JiRatios::kTable}) && bad({5, 1, 'A'}) && bad({5, 1, 'A', 4, 1, 3, 0, 2, 0}) &&
           bad({5, 1, 'A', 2, 0}) && bad({5, 1, 'A', 2, 1, 0, 0, 2, 0}) && bad({5, 0, 2, 1, 3, 0, 2, 0}) && !bad({5, 1, 'A', 2, 1, 3, 0, 2, 0}));
    auto many = bytes; many.resize(many.size() - 1); assert(bad(many));
  }

  // Capacity: sixteen held notes fill the engine; a seventeenth is refused.
  start();
  const auto t0 = std::chrono::steady_clock::now();
  for (unsigned k = 0; k < kMaxNotes; ++k) on(uint16_t(k + 1), int(k * 5 % 37), k);
  const auto us = std::chrono::duration<double, std::micro>(std::chrono::steady_clock::now() - t0).count();
  assert(!ji.noteOn(99, 99, 0, 100, 100));
  for (unsigned i = 0; i < ji.count(); ++i) assert(std::isfinite(ji.note(i).offset) && std::fabs(ji.note(i).offset) < 100);
  std::printf("sixteen note-ons on the host: %.0f us in all\n", us);

  std::puts("dynamic_ji: ok");
}
