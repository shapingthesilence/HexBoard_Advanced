#include "dynamic_ji.h"
#include <math.h>
#include <stdio.h>

// On the RP2350 a note's whole solve runs from SRAM, and its search is compiled
// for speed: from flash, fetching the code took longer than the arithmetic
//.
#if defined(PICO_RP2350)
#define JI_RAM __attribute__((section(".time_critical.dynamic_ji")))
#define JI_SEARCH __attribute__((section(".time_critical.dynamic_ji"), optimize("O2")))
#else
#define JI_RAM
#define JI_SEARCH
#endif

namespace DynamicJI {
namespace {
constexpr float kFixed = 1000, kBaseline = 0.05f, kSameCents = 1;
// A fourth or fifth of the tuning lies this near 4:3 or 3:2, in cents (5-EDO's
// and 7-EDO's do); its pure forms are no taller than this, in Tenney bits.
constexpr float kNearFourth = 25, kFourthHeight = 3.6f;
// Sharing a comma, how lightly the notes are held where they were.
constexpr float kShareHold = 0.002f;

float centsTable[kMaxHarmonic + 1];
bool centsReady = false;

void prepareCents() {
  if (centsReady) return;
  for (unsigned n = 1; n <= kMaxHarmonic; ++n) centsTable[n] = 1200.f * log2f(float(n));
  centsReady = true;
}

unsigned gcd(unsigned a, unsigned b) {
  while (b) { const unsigned t = a % b; a = b; b = t; }
  return a;
}

unsigned oddPart(unsigned n) { return n ? n >> __builtin_ctz(n) : 0; }

// 2^x. The RP2350 library works exp2f out in doubles, but not expf.
inline float power2(float x) { return expf(x * 0.69314718f); }

// Cents of a harmonic the table holds, or of one whole octaves above it.
float centsOf(unsigned n) {
  float octaves = 0;
  for (; n > kMaxHarmonic; n >>= 1) octaves += 1200;
  return centsTable[n] + octaves;
}

// Solve A·x = b in place for symmetric positive-definite A (Cholesky).
bool solveSpd(float a[kMaxNotes][kMaxNotes], float* b, unsigned n) {
  for (unsigned j = 0; j < n; ++j) {
    float d = a[j][j];
    for (unsigned k = 0; k < j; ++k) d -= a[j][k] * a[j][k];
    if (!(d > 1e-9f)) return false;
    a[j][j] = sqrtf(d);
    for (unsigned i = j + 1; i < n; ++i) {
      float s = a[i][j];
      for (unsigned k = 0; k < j; ++k) s -= a[i][k] * a[j][k];
      a[i][j] = s / a[j][j];
    }
  }
  for (unsigned i = 0; i < n; ++i) {
    float s = b[i];
    for (unsigned k = 0; k < i; ++k) s -= a[i][k] * b[k];
    b[i] = s / a[i][i];
  }
  for (unsigned i = n; i-- > 0;) {
    float s = b[i];
    for (unsigned k = i + 1; k < n; ++k) s -= a[k][i] * b[k];
    b[i] = s / a[i][i];
  }
  return true;
}
}  // namespace

float harmonicCents(unsigned n) {
  prepareCents();
  return n >= 1 && n <= kMaxHarmonic ? centsTable[n] : NAN;
}

unsigned largestPrime(unsigned n) {
  unsigned largest = 1;
  for (unsigned f = 2; f * f <= n; ++f)
    while (n % f == 0) { largest = f; n /= f; }
  return n > 1 ? n : largest;
}

namespace {
// tenneyHeight for harmonics the table holds, once it is ready.
__attribute__((always_inline)) inline float heightOf(unsigned a, unsigned b) {
  // The upward interval is larger:smaller for overtone and undertone readings.
  if (a < b) { const unsigned t = a; a = b; b = t; }
  unsigned x = oddPart(a), y = oddPart(b);
  const unsigned h = gcd(x, y);
  x /= h; y /= h;
  // x/y·2^k in [1, 2): |k| octaves join one term.
  int k;
  if (x >= y) { k = __builtin_clz(y) - __builtin_clz(x); if ((y << k) > x) --k; }
  else { k = __builtin_clz(x) - __builtin_clz(y); if ((x << k) < y) ++k; }
  return (centsTable[x] + centsTable[y]) * (1 / 1200.f) + float(k);
}
}  // namespace

float tenneyHeight(unsigned a, unsigned b) {
  prepareCents();
  return a && b && oddPart(a) <= kMaxHarmonic && oddPart(b) <= kMaxHarmonic ? heightOf(a, b) : INFINITY;
}

struct Engine::Candidate {
  bool valid = false, undertone = false, wolf = false;  // wolf: a fourth or fifth in it is not pure.
  float score = INFINITY, complexity = 0;
  unsigned count = 0;
  uint8_t members[kMaxNotes] = {};    // The first `count`.
  uint16_t harmonic[kMaxNotes] = {};  // By note index, members only.
  float pure[kMaxNotes] = {};         // Offset by note index, before the shift.
};

// What one search works with. Static: the note path runs deep in core 0's
// small stack. Complexity does not hear octaves, so notes whole octaves apart
// share one harmonic, octaves aside, and count as one tone with a weight: big
// chords are mostly doublings.
struct Engine::Search {
  bool undertone = false;
  unsigned tones = 0, twins = 0;
  // The base note's tone, then outward, but a tone a fourth or fifth from one
  // before goes first: it settles which of two close harmonics the rest take.
  struct Tone {
    uint8_t note, weight, octaves;  // Its nearest note, how many share it and how far out the last one lies.
    uint16_t fourths;               // Tones before it that it stands a fourth or fifth from, a bit each.
    float distance, low, high;      // From the base note, in cents, and its window as multiples of the base.
    float sum;                      // Its simplest ratios to the tones before it, together.
  } tone[kMaxNotes] = {};
  struct Twin { uint8_t note, of, octaves; } twin[kMaxNotes] = {};
  // The least complexity the pairs among the first k tones can have: each
  // pair's simplest ratio. No reading scores less, so a search ends as soon
  // as one comes close, and a base is left as soon as it cannot win.
  float least[kMaxNotes + 1] = {};
  Candidate trial;
};

Engine::Engine() { configure(Settings()); }

void Engine::configure(const Settings& settings) {
  prepareCents();
  settings_ = settings;
  if (settings_.capture > 0.49f) settings_.capture = 0.49f;
  if (settings_.capture < 0.01f) settings_.capture = 0.01f;
  const JiRatios::Table* table = settings_.table;
  settings_.table = nullptr;  // The caller's, for this call only.
  table_ = table != nullptr;
  const unsigned repeat = table ? table->repeat : 2;
  repeat_ = 1200.f * log2f(float(repeat));
  // The primes a table's ratios are made of bound its readings as a limit does.
  const auto prime = [&](unsigned f) {
    if (f == repeat) return true;
    for (unsigned i = 0; i < table->count; ++i)
      if (table->numerator(i) % f == 0 || table->denominator(i) % f == 0) return true;
    return false;
  };
  for (unsigned n = 0; n <= kMaxHarmonic; ++n) {
    bool ok = n != 0;
    if (!table) ok = ok && largestPrime(n) <= settings_.prime_limit;
    else for (unsigned rest = n; ok && rest > 1;) {
      const unsigned f = largestPrime(rest);
      ok = prime(f);
      while (rest % f == 0) rest /= f;
    }
    if (ok) usable_[n / 32] |= 1u << (n % 32);
    else usable_[n / 32] &= ~(1u << (n % 32));
  }
  ratio_count_ = 0;
  if (table) {
    addRatio(1, 1, kRatios);
    for (unsigned i = 0; i < table->count; ++i) {
      // Into the first repeat, then the inversion within it.
      unsigned num = table->numerator(i), den = table->denominator(i);
      while (num >= repeat * den) den *= repeat;
      while (num < den) num *= repeat;
      const unsigned g = gcd(num, den);
      num /= g; den /= g;
      addRatio(num, den, kRatios);
      if (num == den) continue;
      const unsigned h = gcd(repeat * den, num);
      addRatio(repeat * den / h, num / h, kRatios);
    }
    for (unsigned i = 0; i < ratio_count_; ++i) {
      unsigned at = i;
      while (at > 0 && ratios_[by_cents_[at - 1]].cents > ratios_[i].cents) { by_cents_[at] = by_cents_[at - 1]; --at; }
      by_cents_[at] = uint8_t(i);
    }
    return;
  }
  for (unsigned den = 1; den <= 64; ++den)
    for (unsigned num = den; num < 2 * den; ++num) {
      if (gcd(num, den) != 1 || largestPrime(num) > settings_.prime_limit || largestPrime(den) > settings_.prime_limit)
        continue;
      if (log2f(float(num) * float(den)) <= 13) addRatio(num, den, kLimitRatios);
    }
}

// Inserts a ratio class in order, keeping the `most` simplest.
void Engine::addRatio(unsigned num, unsigned den, unsigned most) {
  const Ratio r{1200.f * log2f(float(num) / float(den)), log2f(float(num) * float(den)), uint16_t(num), uint16_t(den)};
  unsigned at = ratio_count_;
  while (at > 0 && ratios_[at - 1].tenney > r.tenney) --at;
  if (at >= most) return;
  for (unsigned i = at; i-- > 0 && ratios_[i].tenney == r.tenney;)
    if (ratios_[i].num == r.num && ratios_[i].den == r.den) return;  // Listed twice, or its own inversion's inversion.
  const unsigned last = ratio_count_ < most ? ratio_count_ : most - 1;
  for (unsigned i = last; i > at; --i) ratios_[i] = ratios_[i - 1];
  ratios_[at] = r;
  if (ratio_count_ < most) ++ratio_count_;
}

// Whether the table lists the ratio between two harmonics. Ratios of harmonics
// up to 512 (and their octaves) lie further apart than the tolerance, and rounding stays under it.
bool Engine::allowed(unsigned a, unsigned b) const {
  float within = fabsf(centsOf(a) - centsOf(b));
  within -= repeat_ * floorf(within / repeat_ + 1e-5f);
  if (within < 0) within = 0;
  unsigned lo = 0, hi = ratio_count_;
  while (lo < hi) {
    const unsigned mid = (lo + hi) / 2;
    if (ratios_[by_cents_[mid]].cents < within - 0.004f) lo = mid + 1; else hi = mid;
  }
  return lo < ratio_count_ && ratios_[by_cents_[lo]].cents <= within + 0.004f;
}

void Engine::reset() {
  count_ = 0;
  baseline_ = owed_ = 0;
  reading_ = ReadingKind::None;
  silent_ = true;
  ticked_ = false;
  for (auto& m : memory_) m.used = false;
  ++revision_;
}

JI_RAM int Engine::find(uint16_t id) const {
  for (unsigned i = 0; i < count_; ++i)
    if (notes_[i].id == id) return int(i);
  return -1;
}

JI_RAM float Engine::drift() const {
  float sum = 0;
  unsigned n = 0;
  for (unsigned i = 0; i < count_; ++i)
    if (notes_[i].held) { sum += notes_[i].offset; ++n; }
  return n ? sum / float(n) : baseline_;
}

JI_RAM float Engine::pairWindow(unsigned a, unsigned b) const {
  const float step = notes_[a].step < notes_[b].step ? notes_[a].step : notes_[b].step;
  return settings_.capture * step;
}

JI_RAM void Engine::setOffset(unsigned i, float offset) {
  if (fabsf(notes_[i].offset - offset) > 1e-4f) ++revision_;
  notes_[i].offset = offset;
}

void Engine::remove(unsigned i) {
  for (unsigned k = i + 1; k < count_; ++k) notes_[k - 1] = notes_[k];
  --count_;
  ++revision_;
}

JI_RAM bool Engine::movable(unsigned i, uint32_t now, int fresh) const {
  const Note& n = notes_[i];
  if (!n.held) return false;
  if (int(i) == fresh) return true;
  if (settings_.leader == Leader::LowestNote) {
    bool lowest = true;
    for (unsigned k = 0; k < count_; ++k)
      if (k != i && notes_[k].held && notes_[k].nominal < n.nominal) lowest = false;
    if (lowest) return false;
  }
  switch (settings_.movement) {
    case Movement::Choir: return true;
    case Movement::Settle: return float(now - n.onset_ms) <= settings_.settle_ms;
    default: return false;
  }
}

JI_RAM bool Engine::movesWhole(uint32_t now, int fresh) const {
  for (unsigned i = 0; i < count_; ++i) if (notes_[i].held && !movable(i, now, fresh)) return false;
  return true;
}

// How strongly note i resists moving from home, before drift pull/baseline.
JI_RAM float Engine::tether(unsigned i, uint32_t now, int fresh, float& home) const {
  const Note& n = notes_[i];
  home = n.offset;
  if (n.held && int(i) != fresh) home += paying_;
  if (!movable(i, now, fresh)) {
    if (n.held || !n.tail_ms) return kFixed;
    const float faded = 1.f - float(now - n.released_ms) / float(n.tail_ms);
    return kFixed * (faded > 0.01f ? faded : 0.01f);
  }
  if (int(i) == fresh) {
    for (const auto& m : memory_)
      if (m.used && m.key == n.key && float(now - m.at) <= settings_.melodic_ms) {
        home = m.offset;
        return settings_.melodic_weight;
      }
    return 0;
  }
  const float age = 1.f + settings_.inertia_per_s * float(now - n.onset_ms) / 1000.f;
  return age < settings_.inertia_max ? age : settings_.inertia_max;
}

// The first allowed harmonic from h up, or 0 past the last.
JI_SEARCH unsigned Engine::usableFrom(unsigned h) const {
  if (h > kMaxHarmonic) return 0;
  unsigned at = h / 32;
  uint32_t word = usable_[at] & (~0u << (h % 32));
  while (!word) {
    if (++at > kMaxHarmonic / 32) return 0;
    word = usable_[at];
  }
  return at * 32 + unsigned(__builtin_ctz(word));
}

// Sets up a search of the chord, lowest note first (members), read upward as
// overtones or downward as undertones. False when no reading can fit.
JI_SEARCH bool Engine::prepareSearch(const uint8_t* members, unsigned n, bool undertone, Search& s) const {
  s.undertone = undertone;
  s.tones = s.twins = 0;
  const unsigned ref = members[undertone ? n - 1 : 0];
  for (unsigned k = 0; k < n; ++k) {
    const unsigned i = members[undertone ? n - 1 - k : k];
    const float distance = fabsf(notes_[i].nominal - notes_[ref].nominal);
    unsigned t = repeat_ == 1200 ? 0 : s.tones;
    for (; t < s.tones; ++t) {
      const float apart = distance - s.tone[t].distance, octaves = floorf(apart / 1200.f + 0.5f);
      if (fabsf(apart - 1200.f * octaves) > 0.01f || fabsf(notes_[i].step - notes_[s.tone[t].note].step) > 0.01f) continue;
      s.twin[s.twins++] = Search::Twin{uint8_t(i), s.tone[t].note, uint8_t(octaves)};
      s.tone[t].octaves = uint8_t(octaves);
      ++s.tone[t].weight;
      break;
    }
    if (t < s.tones) continue;
    const float window = pairWindow(ref, i);
    s.tone[s.tones++] = Search::Tone{uint8_t(i), 1, 0, 0, distance, power2((distance - window) / 1200.f), power2((distance + window) / 1200.f), 0};
  }
  // Chords repeat few intervals, so each one's simplest ratio is looked up once.
  struct Seen { float within, window, height; bool fourth; } seen[12];
  unsigned known = 0;
  s.least[0] = 0;
  for (unsigned k = 0; k < s.tones; ++k) {
    unsigned next = k;
    for (unsigned m = k + 1; m < s.tones; ++m) {
      const bool fourth = s.tone[m].fourths, nexts = s.tone[next].fourths;
      if (fourth == nexts ? s.tone[m].distance < s.tone[next].distance : fourth) next = m;
    }
    const Search::Tone placed = s.tone[next];
    s.tone[next] = s.tone[k];
    s.tone[k] = placed;
    s.least[k + 1] = s.least[k] + placed.sum * float(placed.weight);
    for (unsigned m = k + 1; m < s.tones; ++m) {
      Search::Tone& tone = s.tone[m];
      const float apart = fabsf(tone.distance - placed.distance), reach = pairWindow(tone.note, placed.note) + 0.01f;
      const float within = apart - repeat_ * floorf(apart / repeat_);
      unsigned at = 0;
      while (at < known && (fabsf(seen[at].within - within) > 0.01f || seen[at].window != reach)) ++at;
      Seen pair;
      if (at < known) pair = seen[at];
      else {
        unsigned r = 0;
        for (; r < ratio_count_; ++r) {
          const float off = fabsf(ratios_[r].cents - within);
          if (off <= reach || repeat_ - off <= reach) break;
        }
        // Past the list's end a limit still allows more complex ratios, a table none.
        if (r == ratio_count_ && table_) return false;
        pair = Seen{within, reach, r == ratio_count_ ? 12 : ratios_[r].tenney,
                    r < ratio_count_ && fabsf(ratios_[r].cents - within) <= kNearFourth &&
                        ((ratios_[r].num == 4 && ratios_[r].den == 3) || (ratios_[r].num == 3 && ratios_[r].den == 2))};
        if (known < 12) seen[known++] = pair;
      }
      if (pair.fourth) tone.fourths |= uint16_t(1u << k);
      // Heights count octaves, so a 3/1 table's ratios give no floor.
      if (repeat_ == 1200) tone.sum += pair.height * float(placed.weight);
    }
  }
  return true;
}

// Fits a reading over one base harmonic into s.trial, valid only when it fits
// and can score under bound. A tone may take any harmonic inside its window,
// not only the nearest: high harmonics lie closer together than the window is
// wide (80 and 81 are 22 cents apart), and the nearest is often not the pure
// one. Each tone in turn takes the harmonic that is simplest against the tones
// already placed. Past kMaxHarmonic a tone takes the
// octaves of harmonics below it: the odd ones up there are never simple, and a
// chord spread over four octaves then reads as it does in one hand. A cluster of
// more than seven tones is not worth the time.
JI_SEARCH void Engine::scoreCandidate(Search& s, unsigned base, float bound) const {
  Candidate& c = s.trial;
  c.valid = c.wolf = false;
  c.undertone = s.undertone;
  const bool raise = repeat_ == 1200 && s.tones <= 7;
  const unsigned highest = raise ? kTopHarmonic : kMaxHarmonic;
  if (base << s.tone[0].octaves > highest) return;
  c.harmonic[s.tone[0].note] = uint16_t(base);
  c.pure[s.tone[0].note] = 0;
  unsigned g = base;
  float complexity = 0;
  for (unsigned t = 1; t < s.tones; ++t) {
    const Search::Tone& tone = s.tone[t];
    const unsigned i = tone.note;
    unsigned up = 0;  // Octaves above the harmonics searched.
    float least = float(base) * tone.low, most = float(base) * tone.high;
    if (raise) for (; most > kMaxHarmonic; ++up) { least /= 2; most /= 2; }
    const unsigned limit = highest >> (tone.octaves + up);
    const float at = centsTable[base] + tone.distance - 1200.f * float(up), weight = float(tone.weight);
    // What this tone may cost before the base can no longer win.
    const float room = (bound - complexity - (s.least[s.tones] - s.least[t + 1])) / weight;
    unsigned picked = 0;
    bool sour = false;  // The picked harmonic leaves a wolf.
    float cheapest = room, height = 0;
    for (unsigned h = usableFrom(unsigned(ceilf(least))); h && h <= limit && float(h) <= most; h = usableFrom(h + 1)) {
      const unsigned harmonic = h << up;
      const float pure = s.undertone ? at - centsTable[h] : centsTable[h] - at;
      // No pair may move beyond its window, take a ratio the tuning leaves
      // out, or merge two distinct pitches.
      float sum = 0;
      bool wolf = false;
      for (unsigned k = 0; k < t && sum < cheapest; ++k) {
        const unsigned m = s.tone[k].note, other = c.harmonic[m];
        if (fabsf(pure - c.pure[m]) > pairWindow(i, m) || (table_ && !allowed(harmonic, other)) ||
            (harmonic == other && fabsf(notes_[i].nominal - notes_[m].nominal) > kSameCents)) sum = INFINITY;
        else {
          float pair = heightOf(harmonic, other);
          if ((tone.fourths >> k & 1) && pair > kFourthHeight) { pair += settings_.fourths; wolf = true; }
          sum += pair * float(s.tone[k].weight);
        }
      }
      const float cost = sum + 0.001f * fabsf(pure);  // Of equals, the nearest.
      if (cost < cheapest) { cheapest = cost; height = sum; picked = harmonic; sour = wolf; c.pure[i] = pure; }
    }
    if (!picked) return;
    c.wolf |= sour;
    complexity += height * weight;
    c.harmonic[i] = uint16_t(picked);
    g = gcd(g, picked);
  }
  if (g > 1) return;  // The same reading as a smaller base.
  c.count = 0;
  for (unsigned t = 0; t < s.tones; ++t) c.members[c.count++] = s.tone[t].note;
  for (unsigned t = 0; t < s.twins; ++t) {
    const Search::Twin& twin = s.twin[t];
    c.harmonic[twin.note] = uint16_t(c.harmonic[twin.of] << twin.octaves);
    c.pure[twin.note] = c.pure[twin.of];
    c.members[c.count++] = twin.note;
  }
  float mean = 0, deviation = 0;
  for (unsigned k = 0; k < c.count; ++k) mean += c.pure[c.members[k]];
  mean /= float(c.count);
  for (unsigned k = 0; k < c.count; ++k) {
    const unsigned i = c.members[k];
    const float d = (c.pure[i] - mean) / (settings_.capture * notes_[i].step);
    deviation += d * d;
  }
  c.complexity = complexity;
  c.score = complexity + settings_.deviation * deviation + 0.001f * float(base);
  if (c.undertone) c.score += 0.01f;  // Equal readings prefer the overtone form.
  c.valid = true;
}

JI_SEARCH bool Engine::searchReading(const uint8_t* members, unsigned n, uint32_t now, int fresh, Candidate& best) {
  static Search search;
  Candidate& trial = search.trial;
  best.valid = false;
  best.score = INFINITY;
  for (unsigned pass = 0; pass < (settings_.undertone ? 2u : 1u); ++pass) {
    if (!prepareSearch(members, n, pass == 1, search)) return false;
    for (unsigned base = usableFrom(1); base && base <= kMaxBase; base = usableFrom(base + 1)) {
      if (search.least[search.tones] + 0.001f * float(base) >= best.score) break;
      scoreCandidate(search, base, best.score);
      if (!trial.valid) continue;
      // Re-reading notes that already sound costs extra. Notes that cannot
      // move would stay out of tune with the reading, which costs more.
      float worst = 0;
      for (unsigned x = 0; x < n; ++x)
        for (unsigned y = x + 1; y < n; ++y) {
          const unsigned a = members[x], b = members[y];
          if (int(a) == fresh || int(b) == fresh) continue;
          const float change = fabsf((trial.pure[a] - trial.pure[b]) - (notes_[a].offset - notes_[b].offset));
          if (!movable(a, now, fresh) && !movable(b, now, fresh)) {
            const float r = change / pairWindow(a, b);
            trial.score += settings_.fixed_mismatch * r * r;
          } else if (change > worst) worst = change;
        }
      if (worst > 1) trial.score += settings_.hysteresis;
      if (trial.score < best.score) best = trial;
    }
  }
  return best.valid;
}

JI_RAM void Engine::applyReading(const Candidate& c, uint32_t now, int fresh) {
  // Every member sits at pure + shift; the shift balances the tethers. With
  // nothing to hold on to (a new chord), the chord centres on the baseline.
  // Strong drift also pulls every chord's centre to the tuning's pitches.
  const float centre = settings_.drift == Drift::Strong ? settings_.strong_centre : 0;
  float num = 0, den = 0, mean = 0;
  for (unsigned k = 0; k < c.count; ++k) {
    const unsigned i = c.members[k];
    float home;
    const float t = tether(i, now, fresh, home);
    num += t * (home - c.pure[i]) - centre * c.pure[i];
    den += t + centre;
    mean += c.pure[i];
  }
  const float shift = den > 1e-6f ? num / den : baseline_ - mean / float(c.count);
  for (unsigned i = 0; i < count_; ++i) notes_[i].harmonic = 0;
  for (unsigned k = 0; k < c.count; ++k) {
    const unsigned i = c.members[k];
    notes_[i].harmonic = c.harmonic[i];
    if (movable(i, now, fresh)) setOffset(i, c.pure[i] + shift);
  }
  reading_ = c.undertone ? ReadingKind::Undertone : ReadingKind::Overtone;
  complexity_ = c.complexity;
}

// Every interval takes its pure size as nearly as the others let it, the simple
// ones most. Without a reading, the notes also hold their places and complex
// ratios soften toward the tuning. Sharing a comma instead, only the intervals
// count, and fifths hold hardest; the notes' places just set where the chord sits.
void Engine::solvePairs(uint32_t now, int fresh, bool share) {
  int slot[kMaxNotes];
  unsigned n = 0;
  for (unsigned i = 0; i < count_; ++i) slot[i] = movable(i, now, fresh) ? int(n++) : -1;
  for (unsigned i = 0; i < count_; ++i) notes_[i].harmonic = 0;
  reading_ = ReadingKind::Pairs;
  complexity_ = 0;
  if (!n) return;
  static float a[kMaxNotes][kMaxNotes];
  float b[kMaxNotes] = {};
  for (unsigned x = 0; x < n; ++x)
    for (unsigned y = 0; y < n; ++y) a[x][y] = 0;
  const float centre = settings_.drift == Drift::Strong ? settings_.strong_centre : 0;
  // A listed ratio is meant: the pull home only settles what no ratio holds,
  // where with a prime limit it also softens the complex ones.
  const float hold = share ? kShareHold : 1, rest = (table_ ? kBaseline / 250 : kBaseline) * hold;
  for (unsigned i = 0; i < count_; ++i) {
    if (slot[i] < 0) continue;
    float home;
    const float t = tether(i, now, fresh, home) * hold;
    a[slot[i]][slot[i]] += t + rest + centre * hold;
    b[slot[i]] += t * home + rest * baseline_;
  }
  for (unsigned i = 0; i < count_; ++i)
    for (unsigned j = 0; j < count_; ++j) {
      if (i == j || !notes_[i].held || !notes_[j].held) continue;
      if (notes_[j].nominal < notes_[i].nominal || (notes_[j].nominal == notes_[i].nominal && j < i)) continue;
      if (slot[i] < 0 && slot[j] < 0) continue;
      float d, simplicity;  // d: wanted offset_j − offset_i.
      if (!pairTarget(i, j, d, simplicity)) continue;
      const float w = share ? power2(-simplicity) : 1.f / (1.f + simplicity);
      const int si = slot[i], sj = slot[j];
      if (si >= 0 && sj >= 0) {
        a[si][si] += w; a[sj][sj] += w; a[si][sj] -= w; a[sj][si] -= w;
        b[sj] += w * d; b[si] -= w * d;
      } else if (sj >= 0) {
        a[sj][sj] += w; b[sj] += w * (notes_[i].offset + d);
      } else {
        a[si][si] += w; b[si] += w * (notes_[j].offset - d);
      }
    }
  if (!solveSpd(a, b, n)) return;
  for (unsigned i = 0; i < count_; ++i)
    if (slot[i] >= 0) setOffset(i, b[slot[i]]);
}

// The simplest ratio within the pair's window: the offset difference
// (to − from) that would make the pair pure, and that ratio's Tenney height.
JI_RAM bool Engine::pairTarget(unsigned from, unsigned to, float& wanted, float& tenney) const {
  const float interval = notes_[to].nominal - notes_[from].nominal;
  const float distance = fabsf(interval);
  const float repeats = floorf(distance / repeat_), within = distance - repeat_ * repeats;
  const float window = pairWindow(from, to);
  for (unsigned r = 0; r < ratio_count_; ++r) {
    float c = ratios_[r].cents;
    if (within - c > repeat_ / 2) c += repeat_;
    if (fabsf(c - within) <= window) {
      wanted = (interval < 0 ? -1.f : 1.f) * (repeat_ * repeats + c - distance);
      tenney = ratios_[r].tenney;
      return true;
    }
  }
  return false;
}

// Tails stay out of the reading and move only when the held notes they ring
// with move: each tail takes the held notes' change, weighted toward those it
// is most consonant with (weights halve per bit of complexity of the pair's
// simplest ratio). With nothing held, or nothing moved, tails keep their pitch.
// Re-fitting tails from scratch made them bend after release.
JI_RAM void Engine::followTails(const float* before, int fresh, uint32_t now) {
  if (!settings_.retune_tails) return;
  for (unsigned t = 0; t < count_; ++t) {
    if (notes_[t].held) continue;
    float num = 0, den = 0;
    for (unsigned h = 0; h < count_; ++h) {
      // Notes of a chord still arriving are placed, then adjusted as their
      // partners land; tails follow only notes that were already sounding.
      if (!notes_[h].held || int(h) == fresh || float(now - notes_[h].onset_ms) < settings_.settle_ms) continue;
      float d, tenney;
      const float w = pairTarget(h, t, d, tenney) ? power2(-tenney) : 1 / 65536.f;
      num += w * (notes_[h].offset - before[h]);
      den += w;
    }
    if (den > 0 && fabsf(num / den) > 1e-5f) setOffset(t, notes_[t].offset + num / den);
  }
}

void Engine::solveFirstNote(uint32_t now, int fresh) {
  reading_ = ReadingKind::Leader;
  complexity_ = 0;
  if (fresh < 0) return;
  int anchor = -1;
  for (unsigned i = 0; i < count_; ++i)
    if (notes_[i].held && (anchor < 0 || notes_[i].onset_ms < notes_[anchor].onset_ms)) anchor = int(i);
  for (unsigned i = 0; i < count_; ++i) notes_[i].harmonic = 0;
  if (anchor == fresh) {
    float home;
    const float t = tether(fresh, now, fresh, home);
    setOffset(fresh, (t * home + kBaseline * baseline_) / (t + kBaseline));
    notes_[fresh].harmonic = 1;
    return;
  }
  const float interval = notes_[fresh].nominal - notes_[anchor].nominal;
  const float distance = fabsf(interval);
  const float repeats = floorf(distance / repeat_), within = distance - repeat_ * repeats;
  const float window = pairWindow(unsigned(anchor), unsigned(fresh));
  float offset = notes_[anchor].offset;
  for (unsigned r = 0; r < ratio_count_; ++r) {
    float c = ratios_[r].cents;
    if (within - c > repeat_ / 2) c += repeat_;
    if (fabsf(c - within) <= window) {
      const float target = repeat_ * repeats + c;
      offset += (interval < 0 ? -1.f : 1.f) * (target - distance);
      const bool below = interval < 0;
      notes_[anchor].harmonic = below ? ratios_[r].num : ratios_[r].den;
      notes_[fresh].harmonic = below ? ratios_[r].den : ratios_[r].num;
      break;
    }
  }
  setOffset(fresh, offset);
}

JI_RAM void Engine::solve(uint32_t now, int fresh) {
  if (!count_) { reading_ = ReadingKind::None; return; }
  // Drift return that a note which had to stay held up is made here, once
  // every note may move: for the Lowest note leader, when the bass changes.
  const bool whole = movesWhole(now, fresh);
  paying_ = whole ? owed_ : 0;
  float before[kMaxNotes];
  for (unsigned i = 0; i < count_; ++i) before[i] = notes_[i].offset;
  if (settings_.leader == Leader::FirstNote) {
    solveFirstNote(now, fresh);
  } else {
    // Held notes only, lowest first. Release tails were tried as members in
    // the lab: chord changes then read as clusters, so tails only fade out.
    uint8_t held[kMaxNotes];
    unsigned nh = 0;
    for (unsigned i = 0; i < count_; ++i) {
      if (!notes_[i].held) continue;
      unsigned at = nh;
      while (at > 0 && notes_[held[at - 1]].nominal > notes_[i].nominal) { held[at] = held[at - 1]; --at; }
      held[at] = uint8_t(i); ++nh;
    }
    static Candidate best;
    if (!nh) { for (unsigned i = 0; i < count_; ++i) notes_[i].harmonic = 0; reading_ = ReadingKind::None; }
    else if (!searchReading(held, nh, now, fresh, best)) solvePairs(now, fresh);
    // Some chords cannot have every fourth and fifth pure: C6/9, or five notes in
    // fourths. One of them takes the whole comma, unless the chord is to share it.
    else if (settings_.share_comma && best.wolf) solvePairs(now, fresh, true);
    else applyReading(best, now, fresh);
  }
  bool any = false;
  for (unsigned i = 0; i < count_; ++i) any |= notes_[i].held;
  paying_ = 0;
  if (any) {
    // Never owe more than the way home from where the chord is now.
    const float centre = drift();
    if (whole || centre * owed_ > 0) owed_ = 0;
    else if (fabsf(owed_) > fabsf(centre)) owed_ = -centre;
    baseline_ = centre + owed_;
  }
  followTails(before, fresh, now);
}

JI_RAM bool Engine::noteOn(uint16_t id, uint16_t key, float nominal, float step, uint32_t now_ms) {
  const int existing = find(id);
  if (existing >= 0) remove(unsigned(existing));
  if (count_ == kMaxNotes) {
    int oldest = -1;
    for (unsigned i = 0; i < count_; ++i)
      if (!notes_[i].held && (oldest < 0 || notes_[i].released_ms < notes_[oldest].released_ms)) oldest = int(i);
    if (oldest >= 0) remove(unsigned(oldest));
    else if (!dropPedalled()) return false;
  }
  Note& n = notes_[count_];
  n = Note();
  n.id = id; n.key = key; n.held = true;
  n.nominal = nominal;
  n.step = step > 0.01f ? step : 0.01f;
  n.offset = baseline_;
  n.onset_ms = now_ms;
  ++count_;
  silent_ = false;
  solve(now_ms, int(count_ - 1));
  ++revision_;
  return true;
}

void Engine::letGo(unsigned i, uint32_t now_ms, uint32_t tail_ms) {
  Memory& m = memory_[memory_next_++ % kMaxNotes];
  m = Memory{notes_[i].key, notes_[i].offset, now_ms, true};
  notes_[i].harmonic = 0;
  notes_[i].held = notes_[i].pedal = false;
  notes_[i].released_ms = now_ms;
  notes_[i].tail_ms = tail_ms;
  if (!tail_ms) remove(i);
}

void Engine::noteOff(uint16_t id, uint32_t now_ms, uint32_t tail_ms) {
  const int i = find(id);
  if (i < 0 || !notes_[i].held) return;
  const uint32_t onset = notes_[i].onset_ms;
  letGo(unsigned(i), now_ms, tail_ms);
  // Releasing a chord moves no pitch: re-solving here let the remaining notes
  // re-read (all notes of a chord release one by one) and tails bent after
  // the player let go. A note of the chord before is different. It was still
  // down when the new chord was read, so the new notes tuned to it as well;
  // once it lifts, the new chord is read as it stands.
  int newest = -1;
  for (unsigned k = 0; k < count_; ++k)
    if (notes_[k].held && (newest < 0 || int32_t(notes_[k].onset_ms - notes_[newest].onset_ms) > 0)) newest = int(k);
  if (newest < 0) reading_ = ReadingKind::None;
  else if (int32_t(notes_[newest].onset_ms - onset) >= int32_t(settings_.chord_gap_ms) &&
           now_ms - notes_[newest].onset_ms <= settings_.overlap_ms) solve(now_ms, -1);
}

void Engine::sustain(uint16_t id) {
  const int i = find(id);
  if (i >= 0 && notes_[i].held) notes_[i].pedal = true;
}

void Engine::pedalUp(uint32_t now_ms, uint32_t tail_ms) {
  bool any = false, held = false;
  for (unsigned i = count_; i-- > 0;)
    if (notes_[i].pedal) { letGo(i, now_ms, tail_ms); any = true; }
  for (unsigned i = 0; i < count_; ++i) held |= notes_[i].held;
  if (!held) reading_ = ReadingKind::None;
  else if (any) solve(now_ms, -1);  // What the keys still hold is the chord now.
}

bool Engine::dropPedalled() {
  int oldest = -1;
  for (unsigned i = 0; i < count_; ++i)
    if (notes_[i].pedal && (oldest < 0 || int32_t(notes_[i].onset_ms - notes_[oldest].onset_ms) < 0)) oldest = int(i);
  if (oldest < 0) return false;
  remove(unsigned(oldest));
  return true;
}

JI_RAM void Engine::makeRoom(unsigned notes) {
  unsigned held = 0;
  for (unsigned i = 0; i < count_; ++i) held += notes_[i].held;
  while (held >= notes && dropPedalled()) --held;
}

void Engine::tick(uint32_t now_ms) {
  const float dt = ticked_ ? float(now_ms - last_tick_) / 1000.f : 0;
  last_tick_ = now_ms;
  ticked_ = true;
  for (unsigned i = count_; i-- > 0;)
    if (!notes_[i].held && now_ms - notes_[i].released_ms >= notes_[i].tail_ms) remove(i);
  bool held = false;
  for (unsigned i = 0; i < count_; ++i) held |= notes_[i].held;
  if (!held) {
    if (!silent_) { silent_ = true; silent_since_ = now_ms; }
    if (settings_.drift == Drift::ResetInSilence && float(now_ms - silent_since_) >= settings_.silence_ms) baseline_ = 0;
  } else silent_ = false;
  if (settings_.drift != Drift::Gentle && settings_.drift != Drift::Medium && settings_.drift != Drift::Strong) return;
  const float tau = settings_.drift == Drift::Gentle ? settings_.gentle_s
                  : settings_.drift == Drift::Medium ? settings_.medium_s : settings_.strong_s;
  float factor = dt / tau;
  if (factor > 1) factor = 1;
  if (!held) { baseline_ -= baseline_ * factor; return; }
  // Drift is its own state, set by each new note's solve. Releases leave it
  // alone, so letting go of some notes does not change how the rest move.
  const float delta = -baseline_ * factor;
  float before[kMaxNotes];
  for (unsigned i = 0; i < count_; ++i) before[i] = notes_[i].offset;
  // The chord moves as a whole or not at all: with a note that must stay (the
  // Lowest note leader's bass, a settled note), moving the rest would pull the
  // chord out of tune. Its return is owed until the chord can move.
  if (!movesWhole(now_ms, -1)) owed_ += delta;
  else if (fabsf(delta) > 1e-6f) {
    for (unsigned i = 0; i < count_; ++i) if (notes_[i].held) notes_[i].offset += delta;
    ++revision_;
    followTails(before, -1, now_ms);
  }
  baseline_ += delta;
}

size_t Engine::label(char* out, size_t size) const {
  if (!size) return 0;
  out[0] = 0;
  if (reading_ == ReadingKind::Pairs) return size_t(snprintf(out, size, "pairs"));
  if (reading_ == ReadingKind::None) return 0;
  uint8_t order[kMaxNotes];
  unsigned n = 0;
  for (unsigned i = 0; i < count_; ++i) {
    if (!notes_[i].harmonic) continue;
    unsigned at = n;
    while (at > 0 && notes_[order[at - 1]].nominal > notes_[i].nominal) { order[at] = order[at - 1]; --at; }
    order[at] = uint8_t(i); ++n;
  }
  size_t used = 0;
  for (unsigned k = 0; k < n && used + 1 < size; ++k) {
    const unsigned h = notes_[order[k]].harmonic;
    const int w = reading_ == ReadingKind::Undertone
        ? snprintf(out + used, size - used, "%s1/%u", k ? ":" : "", h)
        : snprintf(out + used, size - used, "%s%u", k ? ":" : "", h);
    if (w < 0) break;
    used += size_t(w);
  }
  return used < size ? used : size - 1;
}

}  // namespace DynamicJI
