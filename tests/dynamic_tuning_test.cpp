// Dynamic JI on main (src/app/dynamic_tuning.cpp): tuned note-ons, retunes of
// held notes and tails, glide from the patch, the arpeggiator's chord.
#include "../src/app/dynamic_tuning.h"
#include <cassert>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

namespace {
struct Sent { uint16_t voice; uint32_t generation; int32_t pitch; uint16_t glide; };
std::vector<Sent> sent;
bool accept = true;
DynamicTuning::Envelope patch{400, 1000};
bool send(uint16_t voice, uint32_t generation, int32_t pitch, uint16_t glide) {
  if (!accept) return false;
  sent.push_back({voice, generation, pitch, glide});
  return true;
}
DynamicTuning::Envelope envelope() { return patch; }
float step(int32_t) { return 100; }
constexpr double kQ24 = 1 << 24;
int32_t note(double semitones) { return int32_t(std::lround((8.0 + (semitones) / 12.0) * kQ24)); }  // Any reference.
double cents(int32_t a, int32_t b) { return (double(b) - double(a)) / kQ24 * 1200.0; }
// The pitch a voice sounds at now: its last retune, else where it started.
int32_t now(uint16_t voice, int32_t started) {
  int32_t p = started;
  for (const auto& s : sent) if (s.voice == voice) p = s.pitch;
  return p;
}
bool near(double a, double b, double tolerance = 0.02) { return std::fabs(a - b) <= tolerance; }
double ratio(double n, double d) { return 1200.0 * std::log2(n / d); }
}  // namespace

int main() {
  using namespace DynamicTuning;
  attach(send, envelope, step);

  // Off: pitches pass through, nothing is sent.
  configure(false);
  assert(press(1, 0, note(0), 0) == note(0) && sent.empty());

  configure(true);
  // Glide follows the patch's attack, held to 100..1000 ms, unless the sound sets one.
  assert(glideMs() == 400);
  patch.attackMs = 20; assert(glideMs() == 100);
  patch.attackMs = 3000; assert(glideMs() == 1000);
  patch.attackMs = 400;
  SoundSettings own; own.glideMs = 250; setSound(own); assert(glideMs() == 250);
  setSound(SoundSettings()); assert(glideMs() == 400);
  SoundSettings bad; bad.glideMs = 1001; assert(!valid(bad));
  bad = SoundSettings(); bad.purity = 101; assert(!valid(bad));

  // C then E: E starts pure against C; C may shift, but only by retune.
  const int32_t c = press(1, 0, note(0), 0); bind(1, 0, 1, 11);
  const int32_t e = press(2, 0, note(4), 100); bind(2, 0, 2, 12);
  assert(near(cents(now(1, c), e), ratio(5, 4)));
  for (const auto& s : sent) assert(s.voice == 1 && s.generation == 11);

  // Releasing sends nothing; the tail stays where it was.
  const size_t before = sent.size();
  release(2, 600);
  assert(sent.size() == before);
  // A new G moves C (Choir); the tail E follows C, through its own voice.
  const int32_t g = press(3, 0, note(7), 700); bind(3, 0, 3, 13);
  assert(near(cents(now(1, c), g), ratio(3, 2)));
  assert(near(cents(now(1, c), now(2, e)), ratio(5, 4)));
  // Large moves glide; drift return's small steps land at once (ticks of 10 ms).
  for (const auto& s : sent) if (s.glide) assert(s.glide == 400);
  sent.clear();
  for (uint32_t t = 700; t < 3000; t += 5) service(t);
  assert(!sent.empty());
  for (const auto& s : sent) assert(s.glide == 0);
  assert(near(cents(now(1, c), now(3, g)), ratio(3, 2)));

  // Legato: D minor over C major, whose keys lift just after. The new chord is
  // read again without them, and its voices follow.
  reset(); sent.clear();
  std::vector<int32_t> at(8);
  for (unsigned k = 0; k < 3; ++k) { const int s[] = {0, 4, 7}; at[k] = press(20 + k, 0, note(s[k]), 10000); bind(20 + k, 0, uint16_t(20 + k), 51); }
  for (unsigned k = 3; k < 6; ++k) { const int s[] = {2, 5, 9}; at[k] = press(20 + k, 0, note(s[k - 3]), 10800); bind(20 + k, 0, uint16_t(20 + k), 52); }
  for (unsigned k = 0; k < 3; ++k) release(20 + k, 10840);
  assert(near(cents(now(23, at[3]), now(25, at[5])), ratio(3, 2)) && near(cents(now(23, at[3]), now(24, at[4])), ratio(6, 5)));
  // The sustain pedal keeps notes in the chord until it lifts; a synth with
  // fewer voices than that has taken the oldest ones for new notes.
  reset(); sent.clear();
  pedal(true, 12000);
  for (unsigned k = 0; k < 3; ++k) { const int s[] = {0, 4, 7}; at[k] = press(20 + k, 0, note(s[k]), 12000 + k * 200); bind(20 + k, 0, uint16_t(20 + k), 53); release(20 + k, 12150 + k * 200); }
  assert(near(cents(now(20, at[0]), now(21, at[1])), ratio(5, 4)) && near(cents(now(20, at[0]), now(22, at[2])), ratio(3, 2)));
  patch.voices = 3; press(23, 0, note(12), 12700);
  assert(engine().count() == 3 && engine().find(20 * 4) < 0);
  patch.voices = DynamicJI::kMaxNotes;
  pedal(false, 12800);
  { unsigned down = 0; for (unsigned i = 0; i < engine().count(); ++i) down += engine().note(i).held; assert(down == 1); }
  reset(); sent.clear();
  const int32_t c2 = press(1, 0, note(0), 13000); bind(1, 0, 1, 61);
  const int32_t g2 = press(3, 0, note(7), 13000); bind(3, 0, 3, 63);
  assert(near(cents(now(1, c2), now(3, g2)), ratio(3, 2)));

  // A refused send is retried by the next service.
  SoundSettings half; half.purity = 50;
  accept = false; setSound(half); accept = true;
  service(13100);
  assert(near(cents(now(1, c2), now(3, g2)), 700 + 0.5 * (ratio(3, 2) - 700), 0.05));
  setSound(SoundSettings());
  service(13200);

  // The view lists held notes lowest first with the reading.
  View v;
  assert(view(v) && v.count == 2 && std::string(v.label) == "2:3");
  // Each note says which key it comes from and its own pitch, so the screen can name it.
  assert(v.key[0] == 1 && v.key[1] == 3 && std::fabs(v.nominal[1] - v.nominal[0] - 700) < 0.01f);

  // The arpeggiator's chord has no voices; an arpeggiated note an octave up
  // plays at its tone's tuned offset.
  reset(); sent.clear();
  const uint16_t keys[] = {10, 11};
  const int32_t chord[] = {note(0), note(4)};
  holdChord(keys, chord, 2, 5000);
  assert(sent.empty());
  const int32_t up = follow(0, 11, note(4), note(16), 7, 21);
  const int32_t root = follow(1, 10, note(0), note(0), 8, 22);
  assert(near(cents(root, up), 1200 + ratio(5, 4)));
  assert(follow(2, 12, note(2), note(2), 9, 23) == note(2));  // Not in the chord.
  // A third tone joins: followers move with their tones.
  const uint16_t more[] = {10, 11, 11};
  const int32_t three[] = {note(0), note(4), note(7)};
  holdChord(more, three, 3, 5100);
  assert(near(cents(now(8, root), now(7, up)), 1200 + ratio(5, 4)));
  holdChord(nullptr, nullptr, 0, 5200);
  assert(engine().count() == 0);

  // Routes. Out of range is refused; Expression reads full without a pedal.
  reset(); sent.clear();
  SoundSettings routedSound; routedSound.routes[PurityTarget * kSources + JoystickMod] = 1001;
  assert(!valid(routedSound));
  routedSound = SoundSettings(); routedSound.purity = 50;
  routedSound.routes[PurityTarget * kSources + Expression] = 500;
  setSound(routedSound); assert(near(purity(), 1.0, 1e-4));
  inputs({0, 0, 0, 0}); assert(near(purity(), 0.5, 1e-4));
  inputs({}); assert(near(purity(), 1.0, 1e-4));
  // Joystick Mod pulls Purity down; held notes follow at the next service.
  // Strong drift centres each chord, so C glides (400 ms) when E comes.
  routedSound.routes[PurityTarget * kSources + JoystickMod] = -1000;
  routedSound.drift = 3;
  setSound(routedSound);
  const int32_t lo = press(1, 0, note(0), 7000); bind(1, 0, 1, 41);
  sent.clear();
  const int32_t hi = press(2, 0, note(4), 7010); bind(2, 0, 2, 42);
  assert(near(cents(now(1, lo), hi), ratio(5, 4)));
  uint32_t glideEnd[3] = {};
  for (const auto& s : sent) if (s.glide) glideEnd[s.voice] = 7010 + s.glide;
  assert(glideEnd[1] == 7410);
  // Mid-glide, a route's move keeps what is left of a voice's glide; a voice
  // not gliding moves over one tick (10 ms).
  sent.clear();
  inputs({32767, 0, 0, 65535}); assert(near(purity(), 0.0, 1e-4));
  service(7100);
  assert(near(cents(now(1, lo), now(2, hi)), 400, 0.05));
  for (const auto& s : sent) assert(s.glide == (glideEnd[s.voice] ? glideEnd[s.voice] - 7100 : 10));
  // Once the glide is over, a route's move glides over one tick.
  sent.clear();
  inputs({16384, 0, 0, 65535}); service(8000);
  assert(!sent.empty());
  for (const auto& s : sent) assert(s.glide == 10);
  assert(near(cents(now(1, lo), now(2, hi)), 400 + 0.5 * (ratio(5, 4) - 400), 0.1));
  // Purity is held to 0..100%.
  inputs({-32767, 0, 0, 65535}); assert(near(purity(), 1.0, 1e-4));
  // Glide routes add to the sound's glide, held to 0..1000 ms.
  routedSound = SoundSettings(); routedSound.glideMs = 200;
  routedSound.routes[GlideTarget * kSources + TiltX] = 500;
  setSound(routedSound);
  inputs({0, 16384, 0, 65535}); assert(glideMs() == 450 && baseGlideMs() == 200);
  inputs({0, -32767, 0, 65535}); assert(glideMs() == 0);
  routedSound.routes[GlideTarget * kSources + TiltY] = 1000; setSound(routedSound);
  inputs({0, 32767, 32767, 65535}); assert(glideMs() == 1000);
  inputs({}); setSound(SoundSettings());

  // The player's own settings apply whatever sound plays; the sound keeps its
  // own underneath, and they come back when the player follows it again.
  {
    SoundSettings mine; mine.purity = 40; mine.glideMs = 150;
    SoundSettings first; first.purity = 90; first.glideMs = 700;
    recall(first); assert(!DynamicTuning::own() && glideMs() == 700 && !soundChanges());
    useOwn(true, mine); assert(DynamicTuning::own() && settings() == mine && DynamicTuning::sound() == first && glideMs() == 150 && near(purity(), 0.4, 1e-4));
    SoundSettings second; second.purity = 70;
    recall(second); assert(glideMs() == 150 && near(purity(), 0.4, 1e-4) && DynamicTuning::sound() == second);
    useOwn(false, mine); assert(settings() == second && near(purity(), 0.7, 1e-4));
    // Held notes move to the settings that now apply.
    const int32_t low = press(1, 0, note(0), 20000); bind(1, 0, 1, 41);
    const int32_t high = press(2, 0, note(4), 20010); bind(2, 0, 2, 42);
    sent.clear(); useOwn(true, SoundSettings()); assert(!sent.empty());
    assert(near(cents(now(1, low), now(2, high)), ratio(5, 4), 0.1));
    sent.clear(); SoundSettings third; third.purity = 10; recall(third); assert(sent.empty());
    reset(); useOwn(false, {});
    // Changes are counted against the stored sound; a held sound returns with them.
    SoundSettings changed = second; changed.drift = 3; changed.routes[PurityTarget * kSources + TiltX] = 50; changed.routes[PurityTarget * kSources + TiltY] = 50;
    recall(second); setSound(changed); assert(soundChanges() == 2 && storedSound() == second);
    recall(first); assert(!soundChanges());
    recall(second, changed); assert(soundChanges() == 2 && DynamicTuning::sound() == changed);
    stored(changed); assert(!soundChanges());
    recall({});
  }

  // Share comma, the leader and the ratios reach a chord that is being held:
  // C6/9's one sour fourth and the same comma shared, back and forth.
  {
    const int chord[] = {0, 4, 7, 9, 14};
    for (unsigned k = 0; k < 5; ++k) { const int32_t p = press(k + 1, 0, note(chord[k]), 21000 + k); assert(p); bind(k + 1, 0, uint16_t(k + 1), 60); }
    service(21100);
    const auto engineFourth = [&] { const auto& a = engine().note(3); const auto& d = engine().note(4); return d.nominal + d.offset - a.nominal - a.offset; };
    const auto settle = [&](uint32_t t) { sent.clear(); service(t); };
    const double sour = 1200 * std::log2(27 / 20.), pure = 1200 * std::log2(4 / 3.);
    assert(near(engineFourth(), sour, 0.1));
    SoundSettings share; share.shareComma = 1; assert(valid(share)); setSound(share); assert(soundChanges() == 1);
    settle(21200); assert(!sent.empty() && engineFourth() < pure + 12 && engineFourth() > pure + 3);
    setSound(SoundSettings()); settle(21300); assert(!sent.empty() && near(engineFourth(), sour, 0.1));
    share.shareComma = 2; assert(!valid(share)); share.shareComma = 0; share.reserved = 1; assert(!valid(share));
    reset();
  }

  // Ratios are the tuning's: its own choice, or the player's for it, among
  // the limits and the tables it carries.
  {
    const uint8_t bp[] = {JiRatios::kTable + 1, 4, 'W', 'i', 'd', 'e', 2, 1, 81, 0, 64, 0, 3, 'O', 'd', 'd', 3, 2, 5, 0, 3, 0, 7, 0, 5, 0};
    const uint8_t seven[] = {7};
    assert(ratios() == 5 && ratioChoices() == 5 && ratioIndex() == 1 && !chooseRatios(JiRatios::kTable) && !chooseRatios(6) && !chooseRatios(0));
    tuning(seven, 1); assert(ratios() == 7 && !strcmp(ratioName(ratios()), "7-limit"));
    tuning(seven, 1, 13); assert(ratios() == 13);
    tuning(bp, sizeof(bp)); assert(ratios() == JiRatios::kTable + 1 && !strcmp(ratioName(ratios()), "Odd") && ratioChoices() == 7 && ratioIndex() == 6);
    assert(chooseRatios(ratioChoice(5)) && !strcmp(ratioName(ratios()), "Wide"));
    // The table in use tunes the notes: 81/64, where limit 5 gives 5/4.
    const int32_t low = press(1, 0, note(0), 30000), high = press(2, 0, note(4), 30010);
    assert(near(cents(low, high), ratio(81, 64), 0.05)); reset();
    // A choice this tuning does not have falls back to the tuning's own.
    tuning(seven, 1, JiRatios::kTable); assert(ratios() == 7);
    // A borrowed choice waits for its tuning and leaves the others as they were.
    borrow(true, JiRatios::kTable); assert(ratios() == 7);
    tuning(bp, sizeof(bp), 3); assert(ratios() == JiRatios::kTable);
    giveBack(); assert(ratios() == 3 && enabled());
    tuning(nullptr, 0); assert(ratios() == 5);
  }

  // Each output asks for a tone's pitch: its own pressed note, else the
  // arpeggiator's tone of the same key and pitch, which a synth voice then
  // follows for one release tail. MIDI reads the same notes (noteFor, offset).
  {
    reset(); sent.clear();
    const int32_t c = press(1, 0, note(0), 40000), e = press(2, 0, note(4), 40010);
    assert(tuned(2, 0, note(4)) == e && tuned(1, 0, note(0)) == now(1, c));
    assert(noteFor(2, 0, note(4)) >= 0 && near(offset(noteFor(2, 0, note(4))), cents(note(4), e)));
    assert(tuned(3, 0, note(7)) == note(7) && noteFor(3, 0, note(7)) < 0 && std::isnan(offset(-1)));
    assert(noteFor(2, 0, note(5)) < 0);  // The key plays another pitch now: not that note.
    reset();
    const uint16_t keys[] = {5, 6};
    const int32_t nominals[] = {note(0), note(4)};
    holdChord(keys, nominals, 2, 40100);
    const int pool = noteFor(6, 0, note(4));
    assert(pool >= 0 && pool != 6 * 4 && !std::isnan(offset(pool)));
    const int32_t played = tuned(6, 0, note(4));
    assert(near(cents(note(4), played), offset(pool)));
    bind(6, 0, 7, 70); sent.clear();
    SoundSettings half; half.purity = 50; setSound(half);
    assert(!sent.empty() && sent.back().voice == 7);
    release(6, 40200);
    setSound(SoundSettings()); service(40210);
    assert(!sent.empty() && sent.back().voice == 7);  // The tail follows,
    service(40210 + 5000); sent.clear(); setSound(half); service(40220 + 5000);
    assert(sent.empty() || sent.back().voice != 7);    // and not after it ends.
    setSound(SoundSettings());
    holdChord(keys, nominals, 0, 45300);
    reset();
  }
  // onService calls its listener after every service, switch on or off.
  {
    static unsigned heard = 0;
    onService([](uint32_t) { ++heard; });
    service(50000); service(50005); service(50010);
    assert(heard == 2);
    configure(false); service(50020); configure(true);
    assert(heard == 3);
    onService(nullptr);
  }

  // Reset forgets everything; switching off resets too.
  press(1, 0, note(0), 6000); bind(1, 0, 1, 31);
  configure(false);
  assert(engine().count() == 0 && press(1, 0, note(2), 6100) == note(2));
  std::printf("dynamic_tuning: ok (%u retunes)\n", unsigned(retunesSent()));
}
