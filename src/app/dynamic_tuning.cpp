#include "dynamic_tuning.h"
#include <math.h>
#include <stdio.h>
#include <string.h>
#if defined(ARDUINO_ARCH_RP2040)
#include <hardware/timer.h>
// A note-on's path runs from SRAM, like the solve in it.
#define JI_RAM __attribute__((section(".time_critical.dynamic_tuning")))
static inline uint32_t microseconds() { return time_us_32(); }
#else
#define JI_RAM
static inline uint32_t microseconds() { return 0; }
#endif

namespace DynamicTuning {
namespace {
constexpr unsigned kChordFlag = 0x8000, kFollowers = 8, kServiceMs = 10;
constexpr float kQ24PerCent = float(1 << 24) / 1200.f;
// Drift return moves notes a little each tick; smaller changes wait.
constexpr float kTickThreshold = 0.05f, kEventThreshold = 0.001f, kGlideThreshold = 0.5f;

DynamicJI::Engine ji;
Send sendRetune = nullptr;
EnvelopeSource envelopeOf = nullptr;
StepSource stepOf = nullptr;
bool playerSwitch = false, switchOn = false;  // The player's, and the one in use.
const uint8_t* tuningRatios = nullptr;
unsigned tuningSize = 0, tuningTables = 0;
uint8_t tuningChoice = JiRatios::kDefaultLimit, borrowedChoice = 0, choiceInUse = JiRatios::kDefaultLimit;
bool hasChoice(unsigned choice) {
  return JiRatios::isLimit(choice) || (choice >= JiRatios::kTable && choice - JiRatios::kTable < tuningTables);
}
SoundSettings soundSettings, soundStored, ownSettings;
bool ownOn = false, pedalHeld = false;
bool refused = false;  // A retune found the queue full and waits for the next service.
bool rereadDue = false;  // The held chord has other ratios or rules; the next service reads it again.
JI_RAM const SoundSettings& inUse() { return ownOn ? ownSettings : soundSettings; }
Inputs routeInputs;
// Purity as the routes leave it, and as held notes were last retuned with.
float purityNow = 1, purityEmitted = 1;
uint32_t lastService = 0, changes = 1, retunes = 0, solveMax = 0, solveLast = 0, clock = 0;

float source(unsigned s) {
  switch (s) {
    case JoystickMod: return routeInputs.modulation / 32767.f;
    case TiltX: return routeInputs.tiltX / 32767.f;
    case TiltY: return routeInputs.tiltY / 32767.f;
    default: return routeInputs.expression / 65535.f;
  }
}
// The target's share of its whole range added by its routes.
JI_RAM float routed(Target target) {
  float sum = 0;
  for (unsigned s = 0; s < kSources; ++s)
    if (const int16_t depth = inUse().routes[target * kSources + s]) sum += depth / float(kRouteMax) * source(s);
  return sum;
}
void updatePurity() {
  const float p = inUse().purity / 100.f + routed(PurityTarget);
  purityNow = p < 0 ? 0 : p > 1 ? 1 : p;
}

// A synth voice's tone: key is its own note id; note is the engine note it
// follows, the same one once pressed, or the arpeggiator's tone of its key
// (an alias, kept for one release tail after its key lifts).
struct Tracked {
  uint16_t key = 0, note = 0, voice = 0;
  uint32_t generation = 0, glideEnd = 0, until = 0;
  int32_t nominal = 0;
  float sent = 0;
  bool used = false, alias = false, released = false;
};
Tracked tracked[DynamicJI::kMaxNotes];
void (*serviceListener)(uint32_t) = nullptr;
struct Follower { uint16_t note = 0, voice = 0; uint32_t generation = 0, glideEnd = 0; int32_t nominal = 0; float sent = 0; bool used = false; };
Follower followers[kFollowers];
// A colour per held note for its life; the display draws its ratio and line in it.
uint16_t colorNote[kColors] = {};
bool colorUsed[kColors] = {};
int16_t samples[kColors][kHistory];
unsigned head = 0;
uint32_t sampledAt = 0, heldAt = 0;
bool historyReady = false;
void clearHistory() { for (auto& row : samples) for (auto& v : row) v = kNoSample; head = 0; historyReady = true; }
JI_RAM void colorFor(uint16_t note) {
  for (unsigned c = 0; c < kColors; ++c) if (colorUsed[c] && colorNote[c] == note) return;
  for (unsigned c = 0; c < kColors; ++c)
    if (!colorUsed[c]) { colorUsed[c] = true; colorNote[c] = note; for (auto& v : samples[c]) v = kNoSample; return; }
}
// Colours of notes no longer held return to the pool.
void freeColors() {
  for (unsigned c = 0; c < kColors; ++c) {
    if (!colorUsed[c]) continue;
    const int i = ji.find(colorNote[c]);
    if (i < 0 || !ji.note(unsigned(i)).held) colorUsed[c] = false;
  }
}
void sample(uint32_t nowMs) {
  if (!historyReady) clearHistory();
  if (nowMs - sampledAt < kHistoryMs) return;
  sampledAt = nowMs;
  head = (head + 1) % kHistory;
  bool any = false;
  for (unsigned c = 0; c < kColors; ++c) {
    int16_t v = kNoSample;
    if (colorUsed[c]) {
      const int i = ji.find(colorNote[c]);
      if (i >= 0 && ji.note(unsigned(i)).held) {
        const float t = ji.note(unsigned(i)).offset * purity() * 10.f;
        v = int16_t(t > 32000 ? 32000 : t < -32000 ? -32000 : t);
        any = true;
      }
    }
    samples[c][head] = v;
  }
  if (any) heldAt = nowMs;
}

// In two parts, so floats hold it: the board works doubles out in software.
JI_RAM float cents(int32_t logHzQ24) { return float((logHzQ24 >> 24) * 1200) + float(logHzQ24 & 0xffffff) / kQ24PerCent; }
int32_t shifted(int32_t nominal, float offsetCents) { return nominal + int32_t(lroundf(offsetCents * kQ24PerCent)); }
uint16_t noteId(unsigned source, unsigned tone) { return uint16_t(source * 4 + tone); }
JI_RAM float sounding(uint16_t note) {
  const int i = ji.find(note);
  return i < 0 ? NAN : ji.note(unsigned(i)).offset * purity();
}
JI_RAM Envelope envelope() { return envelopeOf ? envelopeOf() : Envelope{}; }
uint32_t tailMs() { const unsigned r = envelope().releaseMs; return r < 50 ? 50 : r > 5000 ? 5000 : r; }

void applySettings(bool otherRatios) {
  DynamicJI::Settings s;
  s.movement = movement(inUse().movement);
  s.drift = DynamicJI::Drift(inUse().drift);
  s.leader = DynamicJI::Leader(inUse().leader);
  s.share_comma = inUse().shareComma;
  JiRatios::Table table;
  if (choiceInUse < JiRatios::kTable) s.prime_limit = choiceInUse;
  else if (JiRatios::table(tuningRatios, tuningSize, choiceInUse - JiRatios::kTable, table)) s.table = &table;
  // A held chord takes these at once. Service reads it, as solving needs more
  // stack than a menu or Sync request leaves.
  rereadDue |= otherRatios || s.leader != ji.settings().leader || s.share_comma != ji.settings().share_comma;
  ji.configure(s);
  ++changes;
}

// A new reading glides at the sound's glide and drift return lands at once.
// A Purity route's movement glides over one service tick, or over what is
// left of a glide in progress, so turning Purity never cuts a chord's glide
// short.
JI_RAM bool sendOne(uint16_t voice, uint32_t generation, int32_t nominal, float& sent, uint32_t& glideEnd, float target, float threshold, bool routedMove) {
  const float change = fabsf(target - sent);
  if (change <= threshold) return true;
  uint16_t glide = change > kGlideThreshold ? glideMs() : 0;
  if (routedMove) {
    const int32_t left = int32_t(glideEnd - clock);
    glide = uint16_t(left > int32_t(kServiceMs) ? left : kServiceMs);
  }
  if (!sendRetune || !sendRetune(voice, generation, shifted(nominal, target), glide)) return false;
  sent = target;
  if (!routedMove) glideEnd = clock + glide;
  ++retunes;
  return true;
}

// Retunes every voice whose tuned pitch moved. A refused send keeps the old
// value, and the next service tries again.
JI_RAM bool expired(const Tracked& t) { return t.alias && t.released && int32_t(clock - t.until) >= 0; }
JI_RAM void emit(float threshold, bool routedMove = false) {
  purityEmitted = purityNow;
  refused = false;
  for (auto& t : tracked) {
    if (!t.used) continue;
    if (expired(t)) { t.used = false; continue; }
    const float target = sounding(t.note);
    if (isnan(target)) { t.used = false; continue; }  // Tail ended.
    if (t.voice) refused |= !sendOne(t.voice, t.generation, t.nominal, t.sent, t.glideEnd, target, threshold, routedMove);
  }
  for (auto& f : followers) {
    if (!f.used) continue;
    const float target = sounding(f.note);
    if (isnan(target)) continue;  // Its key left the chord: keep the pitch it has.
    refused |= !sendOne(f.voice, f.generation, f.nominal, f.sent, f.glideEnd, target, threshold, routedMove);
  }
}

// Other settings apply: the engine and held notes take them now.
void settingsChanged() {
  applySettings(false);
  updatePurity();
  if (purityNow != purityEmitted) emit(kEventThreshold);
}

void switchChanged(bool on) {
  if (on != switchOn) reset();
  switchOn = on;
  ++changes;
}
void choiceChanged(bool otherRatios) {
  const uint8_t next = hasChoice(borrowedChoice) ? borrowedChoice : tuningChoice;
  if (next == choiceInUse && !otherRatios) return;
  choiceInUse = next;
  applySettings(true);
}

JI_RAM Tracked* trackedFor(uint16_t key) {
  for (auto& t : tracked) if (t.used && t.key == key) return &t;
  return nullptr;
}
// A place for a voice's tone: its own, else one whose note has gone.
JI_RAM Tracked* slotFor(uint16_t key) {
  if (Tracked* t = trackedFor(key)) return t;
  for (auto& t : tracked) if (!t.used || ji.find(t.note) < 0 || expired(t)) return &t;
  return nullptr;
}
// The arpeggiator's held tone of this key at this pitch (cents), or -1.
int chordTone(unsigned key, float nominal) {
  for (unsigned tone = 0; tone < 4; ++tone) {
    const uint16_t id = uint16_t(kChordFlag | (key * 4 + tone));
    const int i = ji.find(id);
    if (i >= 0 && fabsf(ji.note(unsigned(i)).nominal - nominal) < 0.01f) return id;
  }
  return -1;
}
void measure(uint32_t began) { solveLast = microseconds() - began; if (solveLast > solveMax) solveMax = solveLast; }
}  // namespace

bool SoundSettings::operator==(const SoundSettings& o) const {
  return movement == o.movement && drift == o.drift && leader == o.leader && purity == o.purity &&
         glideMs == o.glideMs && shareComma == o.shareComma && !memcmp(routes, o.routes, sizeof(routes));
}
DynamicJI::Movement movement(uint8_t stored) {
  return stored == 1 ? DynamicJI::Movement::Settle : stored == 2 ? DynamicJI::Movement::AttackOnly : DynamicJI::Movement::Choir;
}
uint8_t storedMovement(DynamicJI::Movement m) {
  return m == DynamicJI::Movement::Settle ? 1 : m == DynamicJI::Movement::AttackOnly ? 2 : 0;
}

void attach(Send send, EnvelopeSource envelopeSource, StepSource step) {
  sendRetune = send; envelopeOf = envelopeSource; stepOf = step;
}
void configure(bool enabled) {
  playerSwitch = enabled;
  if (!borrowedChoice) switchChanged(enabled);
}
bool enabled() { return switchOn; }
void tuning(const uint8_t* ratios, unsigned size, uint8_t choice) {
  const int tables = JiRatios::tables(ratios, size);
  const bool own = choiceInUse >= JiRatios::kTable;  // Its table went with the last tuning.
  tuningRatios = ratios;
  tuningSize = tables < 0 ? 0 : size;
  tuningTables = tables < 0 ? 0 : unsigned(tables);
  tuningChoice = hasChoice(choice) ? choice : tuningSize ? ratios[0] : JiRatios::kDefaultLimit;
  choiceChanged(own);
}
bool chooseRatios(uint8_t choice) {
  if (!hasChoice(choice)) return false;
  tuningChoice = choice;
  choiceChanged(false);
  return true;
}
uint8_t ratios() { return choiceInUse; }
unsigned ratioChoices() { return sizeof(JiRatios::kLimits) + tuningTables; }
uint8_t ratioChoice(unsigned index) {
  return index < sizeof(JiRatios::kLimits) ? JiRatios::kLimits[index] : uint8_t(JiRatios::kTable + index - sizeof(JiRatios::kLimits));
}
unsigned ratioIndex() {
  unsigned at = 0;
  while (at + 1 < ratioChoices() && ratioChoice(at) != choiceInUse) ++at;
  return at;
}
const char* ratioName(uint8_t choice) {
  static char name[JiRatios::kNameBytes + 1];
  JiRatios::Table table;
  if (choice >= JiRatios::kTable && JiRatios::table(tuningRatios, tuningSize, choice - JiRatios::kTable, table)) memcpy(name, table.name, sizeof(name));
  else snprintf(name, sizeof(name), "%u-limit", unsigned(choice));
  return name;
}
void borrow(bool enabled, uint8_t choice) {
  // An idea without a choice of its own (or an unknown one) uses the tuning's.
  borrowedChoice = choice ? choice : JiRatios::kDefaultLimit;
  switchChanged(enabled);
  choiceChanged(false);
}
void giveBack() {
  if (!borrowedChoice) return;
  borrowedChoice = 0;
  switchChanged(playerSwitch);
  choiceChanged(false);
}
void setSound(const SoundSettings& settings) {
  if (!valid(settings) || settings == soundSettings) return;
  soundSettings = settings;
  if (!ownOn) settingsChanged();
}
const SoundSettings& sound() { return soundSettings; }
void stored(const SoundSettings& settings) { if (valid(settings)) soundStored = settings; }
const SoundSettings& storedSound() { return soundStored; }
void recall(const SoundSettings& from, const SoundSettings& now) { stored(from); setSound(now); }
unsigned soundChanges() {
  const SoundSettings& a = soundSettings; const SoundSettings& b = soundStored;
  unsigned n = (a.movement != b.movement) + (a.drift != b.drift) + (a.leader != b.leader) + (a.purity != b.purity) + (a.glideMs != b.glideMs) +
               (a.shareComma != b.shareComma);
  for (unsigned t = 0; t < kTargets; ++t) n += memcmp(a.routes + t * kSources, b.routes + t * kSources, kSources * sizeof(a.routes[0])) != 0;
  return n;
}
void useOwn(bool own, const SoundSettings& settings) {
  if (!valid(settings)) return;
  const bool changed = (own ? settings : soundSettings) != inUse();
  ownOn = own;
  ownSettings = settings;
  if (changed) settingsChanged();
}
bool own() { return ownOn; }
const SoundSettings& settings() { return inUse(); }
JI_RAM uint16_t baseGlideMs() {
  if (inUse().glideMs != kGlideFromPatch) return inUse().glideMs;
  const unsigned attack = envelope().attackMs;
  return uint16_t(attack < 100 ? 100 : attack > kGlideMaxMs ? kGlideMaxMs : attack);
}
JI_RAM uint16_t glideMs() {
  const float g = baseGlideMs() + routed(GlideTarget) * kGlideMaxMs;
  return uint16_t(g <= 0 ? 0 : g >= kGlideMaxMs ? kGlideMaxMs : lroundf(g));
}
JI_RAM float purity() { return purityNow; }
void inputs(const Inputs& in) {
  routeInputs = in;
  updatePurity();
}

JI_RAM int32_t press(unsigned source, unsigned tone, int32_t nominal, uint32_t nowMs) {
  if (!switchOn || tone > 3) return nominal;
  clock = nowMs;
  const uint16_t note = noteId(source, tone);
  Tracked* t = slotFor(note);
  if (!t) return nominal;
  const uint32_t began = microseconds();
  const float step = stepOf ? stepOf(nominal) : 100.f;
  ji.makeRoom(envelope().voices);
  if (!ji.noteOn(note, uint16_t(source), cents(nominal), step, nowMs)) return nominal;
  *t = Tracked{};
  t->key = t->note = note;
  t->nominal = nominal;
  t->used = true;
  colorFor(note);
  heldAt = nowMs;
  emit(kEventThreshold);  // Notes already sounding move first.
  t->sent = sounding(note);
  measure(began);
  ++changes;
  return shifted(nominal, t->sent);
}
int noteFor(unsigned source, unsigned tone, int32_t nominal) {
  if (!switchOn || tone > 3) return -1;
  const float c = cents(nominal);
  const int own = ji.find(noteId(source, tone));
  if (own >= 0 && ji.note(unsigned(own)).held && fabsf(ji.note(unsigned(own)).nominal - c) < 0.01f) return noteId(source, tone);
  return source < 0x2000 ? chordTone(source, c) : -1;
}
float offset(int note) { return note < 0 ? NAN : sounding(uint16_t(note)); }
int32_t tuned(unsigned source, unsigned tone, int32_t nominal) {
  const int note = noteFor(source, tone, nominal);
  if (note < 0) return nominal;
  const uint16_t key = noteId(source, tone);
  Tracked* t = slotFor(key);
  if (!t) return nominal;
  if (!t->used || t->note != uint16_t(note) || t->released) {
    // The arpeggiator's tone: this voice follows it like a pressed note.
    *t = Tracked{};
    t->key = key; t->note = uint16_t(note);
    t->nominal = nominal; t->sent = sounding(uint16_t(note));
    t->used = true; t->alias = note != key;
  }
  return shifted(nominal, t->sent);
}
void onService(void (*listener)(uint32_t)) { serviceListener = listener; }
JI_RAM void bind(unsigned source, unsigned tone, uint16_t voice, uint32_t generation) {
  if (Tracked* t = trackedFor(noteId(source, tone))) { t->voice = voice; t->generation = generation; }
}
void release(unsigned source, uint32_t nowMs) {
  if (!switchOn) return;
  clock = nowMs;
  const uint32_t tail = tailMs(), before = ji.revision();
  for (unsigned tone = 0; tone < 4; ++tone) {
    const uint16_t note = noteId(source, tone);
    if (pedalHeld) ji.sustain(note); else ji.noteOff(note, nowMs, tail);
    // A voice on the arpeggiator's tone follows it for one release tail.
    if (Tracked* t = trackedFor(note)) if (t->alias && !t->released) { t->released = true; t->until = nowMs + tail; }
  }
  if (ji.revision() != before) emit(kEventThreshold);  // The last of the chord before went up.
  freeColors();
  ++changes;
}
void pedal(bool down, uint32_t nowMs) {
  if (down == pedalHeld) return;
  pedalHeld = down;
  if (down || !switchOn) return;
  clock = nowMs;
  const uint32_t before = ji.revision();
  ji.pedalUp(nowMs, tailMs());
  if (ji.revision() != before) emit(kEventThreshold);
  freeColors();
  ++changes;
}

void holdChord(const uint16_t* keys, const int32_t* nominals, unsigned count, uint32_t nowMs) {
  if (!switchOn) return;
  clock = nowMs;
  const uint32_t began = microseconds();
  // Each key's tones are numbered in the order they appear.
  uint16_t wanted[DynamicJI::kMaxNotes];
  unsigned n = 0;
  for (unsigned i = 0; i < count && n < DynamicJI::kMaxNotes; ++i) {
    unsigned tone = 0;
    for (unsigned j = 0; j < i; ++j) tone += keys[j] == keys[i];
    if (tone < 4) wanted[n++] = uint16_t(kChordFlag | (keys[i] * 4 + tone));
  }
  // Release what left the pool (silent: no tail), then press what joined.
  for (unsigned i = ji.count(); i-- > 0;) {
    const uint16_t id = ji.note(i).id;
    if (!(id & kChordFlag)) continue;
    bool kept = false;
    for (unsigned k = 0; k < n; ++k) kept |= wanted[k] == id;
    if (!kept) ji.noteOff(id, nowMs, 0);
  }
  for (unsigned i = 0, k = 0; i < count && k < n; ++i) {
    unsigned tone = 0;
    for (unsigned j = 0; j < i; ++j) tone += keys[j] == keys[i];
    if (tone >= 4) continue;
    const uint16_t id = wanted[k++];
    if (ji.find(id) < 0) ji.noteOn(id, keys[i], cents(nominals[i]), stepOf ? stepOf(nominals[i]) : 100.f, nowMs);
    colorFor(id);
  }
  freeColors();
  if (n) heldAt = nowMs;
  emit(kEventThreshold);
  measure(began);
  ++changes;
}
int32_t follow(unsigned slot, unsigned key, int32_t toneNominal, int32_t nominal, uint16_t voice, uint32_t generation) {
  if (!switchOn || slot >= kFollowers) return nominal;
  // The source tone: the key's held tone whose own pitch the voice came from.
  const int tone = chordTone(key, cents(toneNominal));
  if (tone < 0) { followers[slot].used = false; return nominal; }
  const uint16_t note = uint16_t(tone);
  const float offset = sounding(note);
  followers[slot] = Follower{note, voice, generation, clock, nominal, offset, true};
  return shifted(nominal, offset);
}

void service(uint32_t nowMs) {
  if (nowMs - lastService < kServiceMs) return;
  lastService = nowMs;
  if (switchOn) {
    clock = nowMs;
    const uint32_t before = ji.revision();
    if (rereadDue) ji.reread(nowMs);
    rereadDue = false;
    ji.tick(nowMs);
    if (purityNow != purityEmitted) { emit(kTickThreshold, true); ++changes; }
    else if (refused || ji.revision() != before) { emit(kTickThreshold); ++changes; }
    sample(nowMs);
  }
  if (serviceListener) serviceListener(nowMs);
}
void reset() {
  ji.reset();
  for (auto& t : tracked) t = {};
  for (auto& f : followers) f = {};
  for (auto& used : colorUsed) used = false;
  clearHistory();
  ++changes;
}

bool view(View& out) {
  out = View();
  if (!switchOn) return false;
  // Held notes lowest first.
  uint8_t order[DynamicJI::kMaxNotes];
  unsigned n = 0;
  for (unsigned i = 0; i < ji.count(); ++i) {
    if (!ji.note(i).held) continue;
    unsigned at = n;
    while (at > 0 && ji.note(order[at - 1]).nominal > ji.note(i).nominal) { order[at] = order[at - 1]; --at; }
    order[at] = uint8_t(i); ++n;
  }
  out.count = uint8_t(n);
  for (unsigned k = 0; k < n; ++k) {
    const auto& note = ji.note(order[k]);
    const float c = note.offset * purity() * 100.f;
    out.centi[k] = int16_t(c > 32767 ? 32767 : c < -32767 ? -32767 : c);
    out.harmonic[k] = note.harmonic;
    out.key[k] = note.key; out.nominal[k] = note.nominal;
    out.color[k] = uint8_t(kColors);
    for (unsigned c = 0; c < kColors; ++c) if (colorUsed[c] && colorNote[c] == note.id) out.color[k] = uint8_t(c);
  }
  out.undertone = ji.reading() == DynamicJI::ReadingKind::Undertone;
  const float d = ji.drift() * purity() * 100.f;
  out.drift = int16_t(d > 32767 ? 32767 : d < -32767 ? -32767 : d);
  ji.label(out.label, sizeof(out.label));
  return true;
}
void history(unsigned color, int16_t* out) {
  if (!historyReady) clearHistory();
  for (unsigned k = 0; k < kHistory; ++k) out[k] = color < kColors ? samples[color][(head + 1 + k) % kHistory] : kNoSample;
}
uint32_t lastHeldMs() { return heldAt; }
uint32_t revision() { return changes; }
const DynamicJI::Engine& engine() { return ji; }
uint32_t retunesSent() { return retunes; }
uint32_t solveMaxUs() { return solveMax; }
uint32_t solveLastUs() { return solveLast; }

}  // namespace DynamicTuning
