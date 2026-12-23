#pragma once
#include <stddef.h>
#include <stdint.h>
#include "../musical/dynamic_ji.h"

// Dynamic JI on main core 0. Sits between the
// musical sources and the outputs: a key's tones are tuned when they start, and
// held notes, release tails and arpeggiated notes are retuned as the chord
// changes. The synth's voices are retuned through attach(); MIDI output reads
// the notes it follows (noteFor, offset) and moves them on onService(). Never
// called from acquisition. No allocation; fixed tables.
namespace DynamicTuning {

// How Dynamic JI moves notes. Each sound is saved with its own, and the player
// has one of their own (user settings). Without any, the glide comes from the
// patch (kGlideFromPatch).
struct SoundSettings {
  uint8_t movement = 0;   // DynamicJI::Movement: Choir, Settle, Attack only (stored order below)
  uint8_t drift = 1;      // DynamicJI::Drift
  uint8_t leader = 0;     // DynamicJI::Leader
  uint8_t purity = 100;   // Percent.
  uint16_t glideMs = 0xffff;  // kGlideFromPatch, or 0..1000.
  // Purity and Glide routes, signed per mille of the target's whole range
  // (100% purity, 1,000 ms glide): routes[target * kSources + source].
  int16_t routes[8] = {};
  uint8_t shareComma = 0;  // 1: a chord that cannot have every fourth and fifth pure shares the error.
  uint8_t reserved = 0;    // Zero, and free for the next setting.
  bool operator==(const SoundSettings& o) const;
  bool operator!=(const SoundSettings& o) const { return !(*this == o); }
};
constexpr uint16_t kGlideFromPatch = 0xffff, kGlideMaxMs = 1000;
enum Source : uint8_t { JoystickMod, TiltX, TiltY, Expression, kSources };
enum Target : uint8_t { PurityTarget, GlideTarget, kTargets };
constexpr int16_t kRouteMax = 1000;
static_assert(kTargets * kSources == sizeof(SoundSettings::routes) / sizeof(int16_t), "route table");
static_assert(sizeof(SoundSettings) == 24, "No padding: user settings and sampler instruments store it as it is");
// Stored movement order puts the default first: Choir, Settle, Attack only.
DynamicJI::Movement movement(uint8_t stored);
uint8_t storedMovement(DynamicJI::Movement movement);
inline bool valid(const SoundSettings& s) {
  if (s.movement > 2 || s.drift > 4 || s.leader > 2 || s.purity > 100 || s.shareComma > 1 || s.reserved) return false;
  if (s.glideMs != kGlideFromPatch && s.glideMs > kGlideMaxMs) return false;
  for (int16_t r : s.routes) if (r < -kRouteMax || r > kRouteMax) return false;
  return true;
}

// The playing sound's envelope, from which defaults derive.
struct Envelope { uint16_t attackMs = 0, releaseMs = 300; uint8_t voices = DynamicJI::kMaxNotes; };  // voices: how many notes it sounds at once.
using Send = bool (*)(uint16_t voice, uint32_t generation, int32_t logHzQ24, uint16_t glideMs);
using EnvelopeSource = Envelope (*)();
// The smaller gap, in cents, from a pitch to its neighbouring scale degrees.
using StepSource = float (*)(int32_t logHzQ24);
void attach(Send send, EnvelopeSource envelope, StepSource step);

// The player's switch (a user setting). No sound or tuning changes it.
void configure(bool enabled);
bool enabled();
// The ratios chords may take are the tuning's: a prime limit, or one of the
// tables it carries (JiRatios). A tuning arrives with its field, which the
// caller keeps while it plays, and the player's pick for it (0 or one it does
// not have: what the tuning itself starts with).
void tuning(const uint8_t* ratios, unsigned size, uint8_t choice = 0);
bool chooseRatios(uint8_t choice);  // False when this tuning has no such choice.
uint8_t ratios();                   // The choice in use.
unsigned ratioChoices();            // The limits, then the tuning's tables.
uint8_t ratioChoice(unsigned index);
unsigned ratioIndex();              // The choice in use, among them.
const char* ratioName(uint8_t choice);  // "5-limit" or the table's; until the next call.
// A Sketchbook idea plays with the switch and choice it was recorded with;
// the player's and the tuning's come back after.
void borrow(bool enabled, uint8_t choice);
void giveBack();
// The playing sound's settings: changed like the arpeggiator's, without
// counting as an edit of the sound, and stored when the sound is saved.
void setSound(const SoundSettings& settings);
const SoundSettings& sound();
// A sound arrives: its stored settings, and those it plays with if they had
// been changed since (a held sound coming back).
void recall(const SoundSettings& stored, const SoundSettings& now);
inline void recall(const SoundSettings& stored) { recall(stored, stored); }
void stored(const SoundSettings& settings);  // The playing sound was saved with these.
const SoundSettings& storedSound();
unsigned soundChanges();  // Menu settings that differ from the stored ones.
// The player's own settings, for any sound, instead of the playing sound's.
// Both are always kept; settings() are the ones that apply.
void useOwn(bool own, const SoundSettings& settings);
bool own();
const SoundSettings& settings();
uint16_t baseGlideMs();  // The settings' own, or the sound's attack held to 100..1000 ms.
uint16_t glideMs();      // baseGlideMs() moved by the Glide routes, 0..1000 ms.
float purity();          // The settings' Purity moved by its routes, 0..1.

// The routes' sources, as main reads them for the synth: Joystick Mod and
// tilt -32767..32767 (tilt after the sound's polarity), Expression 0..65535
// and 65535 without an expression pedal, as the synth's own routes read it.
// Off or stale inputs arrive neutral. Purity changes reach held notes at the
// next service.
struct Inputs { int16_t modulation = 0, tiltX = 0, tiltY = 0; uint16_t expression = 65535; };
void inputs(const Inputs& in);

// Sources are SynthOutput key indexes (local, linked, Sketchbook). A source's
// tones are pressed in order before their voices are known, once for every
// output that plays them; press() returns the pitch to start each tone at. A
// key's tones are pressed where its events arrive (MidiOutput), before the synth
// or MIDI plays them, with the arpeggiator off; with it on, the arpeggiator's
// chord (holdChord) holds them instead.
int32_t press(unsigned source, unsigned tone, int32_t nominal, uint32_t nowMs);
// The pitch for an output to start a tone at: its own pressed note, or the
// arpeggiator's tone of the same key and pitch. Unknown tones keep nominal.
int32_t tuned(unsigned source, unsigned tone, int32_t nominal);
void bind(unsigned source, unsigned tone, uint16_t voice, uint32_t generation);
void release(unsigned source, uint32_t nowMs);
// For an output that moves its own notes (MIDI): the note a tone follows, its
// own or the arpeggiator's tone of the same key and pitch (-1: none), and that
// note's sounding offset in cents (NaN once it is gone: keep the pitch).
int noteFor(unsigned source, unsigned tone, int32_t nominal);
float offset(int note);
// Called after every service (at most every 10 ms), switch on or off.
void onService(void (*listener)(uint32_t nowMs));
// The sustain pedal: notes let go while it is down keep sounding, so they stay
// in the chord until it lifts. Tracked with the switch off too.
void pedal(bool down, uint32_t nowMs);
// The tones the arpeggiator holds (latched ones included), as one chord with
// no voices of its own. Call whenever its pool changes; count 0 clears it.
void holdChord(const uint16_t* keys, const int32_t* nominals, unsigned count, uint32_t nowMs);
// An arpeggiated note plays at its source tone's tuned offset (toneNominal is
// that tone's own pitch; nominal may be octaves away) and follows it after.
// A released arpeggiated note keeps following through its tail.
int32_t follow(unsigned slot, unsigned key, int32_t toneNominal, int32_t nominal, uint16_t voice, uint32_t generation);
void service(uint32_t nowMs);  // Drift return, tails and onService's listener; at most every 10 ms.
void reset();                  // Panic, sound or tuning change.

// For the Performance display: held notes lowest first, each with the colour
// it keeps while it sounds, and the reading.
constexpr unsigned kColors = 8, kHistory = 80, kHistoryMs = 40;
constexpr int16_t kNoSample = INT16_MIN;
struct View {
  uint8_t count = 0;
  int16_t centi[DynamicJI::kMaxNotes] = {};   // Sounding offset, hundredths of a cent.
  uint16_t harmonic[DynamicJI::kMaxNotes] = {};
  uint8_t color[DynamicJI::kMaxNotes] = {};   // 0..kColors-1, or kColors past eight.
  // Which key each note comes from and its own pitch (cents of log2 Hz), so
  // the display can name it.
  uint16_t key[DynamicJI::kMaxNotes] = {};
  float nominal[DynamicJI::kMaxNotes] = {};
  bool undertone = false;
  int16_t drift = 0;                           // Hundredths of a cent.
  char label[40] = {};
};
bool view(View& out);
// Each colour's sounding offset (tenths of a cent) every kHistoryMs over the
// last kHistory samples, oldest first; kNoSample while that colour is unused.
void history(unsigned color, int16_t* out);
uint32_t lastHeldMs();  // When a note was last held, for the display's timeout.
uint32_t revision();
// Bench and tests.
const DynamicJI::Engine& engine();
uint32_t retunesSent();
uint32_t solveMaxUs();   // Since boot: reading the chord and sending its retunes.
uint32_t solveLastUs();  // The latest note's.

}  // namespace DynamicTuning
