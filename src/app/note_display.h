#pragma once
// The played-note display: names for the notes held now and, in twelve equal
// steps, the chord they make. Pure: the Performance page supplies the notes
// and draws what this lays out. Core 0 only; nothing here runs for a key event.
#include <stdint.h>
#include <stdio.h>
#include <string.h>

namespace NoteDisplay {
// The player's choice, as stored: nothing, the tuning's note names with their
// octave, step and octave numbers, or MIDI note numbers.
enum Mode : uint8_t { Off, Label, Number, Midi, kModes };
constexpr const char* kModeNames[kModes] = {"Off", "Label", "Number", "MIDI"};
constexpr unsigned kMaxNotes = 16, kText = 11, kChordText = 16;  // A name has at most ten characters.
constexpr uint16_t kNoDegree = 0xffff;
constexpr uint16_t kPlain = 0xbdf7;  // A name whose key has no colour.
// A lifted chord stays whole for kReleaseMs, and the last notes stay on the
// screen for kLingerMs after every key is up.
constexpr uint32_t kReleaseMs = 150, kLingerMs = 3000;

struct Note {
  int32_t pitch = 0;            // Q8.24 MIDI note.
  uint16_t degree = kNoDegree;  // In the tuning; kNoDegree for a fixed MIDI note.
  int8_t octave = 0;            // The period it lies in; 4 holds middle C.
  uint8_t spare = 0;
  uint16_t color = 0;           // RGB565; 0 without one.
  uint16_t tag = 0;             // The caller's.
};
static_assert(sizeof(Note) == 12, "Notes are compared bytewise");

inline unsigned midiNote(int32_t pitch) { return (uint32_t(pitch) + (1u << 23)) >> 24; }
constexpr const char* kChromatic[12] = {"C", "C#", "D", "Eb", "E", "F", "F#", "G", "G#", "A", "Bb", "B"};

// Keeps notes lowest first. A pitch already listed is the same note: most
// layouts repeat each pitch on several keys. A full list keeps its lowest notes.
inline bool add(Note* notes, unsigned& count, const Note& note) {
  unsigned at = 0;
  while (at < count && notes[at].pitch < note.pitch) ++at;
  if ((at < count && notes[at].pitch == note.pitch) || at >= kMaxNotes) return false;
  if (count < kMaxNotes) ++count;
  for (unsigned i = count - 1; i > at; --i) notes[i] = notes[i - 1];
  notes[at] = note;
  return true;
}

// A note's name. label is its degree's name in the tuning, "" without one. A
// label that ends in a digit, as unnamed degrees do, keeps a point before the
// octave: step 7 in octave 4 reads 7.4, not 74.
inline void name(Mode mode, const Note& note, const char* label, char* out) {
  const unsigned midi = midiNote(note.pitch);
  if (mode == Midi) { snprintf(out, kText, "%u", midi); return; }
  unsigned degree = note.degree;
  int octave = note.octave;
  if (degree == kNoDegree) { degree = midi % 12; octave = int(midi / 12) - 1; label = kChromatic[degree]; }
  while (*label == ' ') ++label;
  if (mode == Number || !*label) { snprintf(out, kText, "%u.%d", degree, octave); return; }
  char number[8];
  const size_t length = strlen(label);
  const bool point = label[length - 1] >= '0' && label[length - 1] <= '9';
  const int digits = snprintf(number, sizeof(number), point ? ".%d" : "%d", octave);
  snprintf(out, kText, "%.*s%s", int(kText) - 1 - digits, label, number);
}

// The chord its notes make, lowest first, where the tuning has twelve equal
// steps: the original HexBoard's names. roots are the twelve note names, C
// first. False with fewer than three different notes or no chord it knows.
struct ChordPattern { uint16_t intervals; const char* suffix; };
constexpr uint16_t chordBits() { return 0; }
template <class... Rest> constexpr uint16_t chordBits(unsigned interval, Rest... rest) { return uint16_t(1u << interval | chordBits(rest...)); }
constexpr ChordPattern kChords[] = {
  {chordBits(0, 2, 4, 7, 9, 11), "maj13"}, {chordBits(0, 2, 4, 7, 9, 10), "13"}, {chordBits(0, 2, 3, 7, 9, 10), "m13"},
  {chordBits(0, 2, 4, 5, 7, 10), "11"}, {chordBits(0, 2, 3, 5, 7, 10), "m11"},
  {chordBits(0, 2, 4, 7, 11), "maj9"}, {chordBits(0, 2, 4, 7, 10), "9"}, {chordBits(0, 2, 3, 7, 10), "m9"},
  {chordBits(0, 2, 3, 7, 11), "mMaj9"}, {chordBits(0, 2, 4, 7, 9), "6/9"}, {chordBits(0, 2, 3, 7, 9), "m6/9"},
  {chordBits(0, 2, 4, 7), "add9"}, {chordBits(0, 2, 3, 7), "madd9"},
  {chordBits(0, 4, 7, 11), "maj7"}, {chordBits(0, 4, 7, 10), "7"}, {chordBits(0, 3, 7, 10), "m7"},
  {chordBits(0, 3, 7, 11), "mMaj7"}, {chordBits(0, 3, 6, 10), "m7b5"}, {chordBits(0, 3, 6, 9), "dim7"},
  {chordBits(0, 4, 8, 10), "aug7"}, {chordBits(0, 4, 8, 11), "augMaj7"}, {chordBits(0, 5, 7, 10), "7sus4"},
  {chordBits(0, 2, 7, 10), "7sus2"}, {chordBits(0, 4, 7, 9), "6"}, {chordBits(0, 3, 7, 9), "m6"},
  {chordBits(0, 4, 7), ""}, {chordBits(0, 3, 7), "m"}, {chordBits(0, 3, 6), "dim"}, {chordBits(0, 4, 8), "aug"},
  {chordBits(0, 2, 7), "sus2"}, {chordBits(0, 5, 7), "sus4"},
};
inline unsigned pitchClass(const Note& note) { return note.degree < 12 ? note.degree : midiNote(note.pitch) % 12; }
inline bool chord(const Note* notes, unsigned count, char* out, const char* const* roots = kChromatic) {
  out[0] = 0;
  uint16_t mask = 0;
  uint8_t order[12];
  unsigned classes = 0;
  for (unsigned i = 0; i < count; ++i) {
    const unsigned pc = pitchClass(notes[i]);
    if (!(mask & (1u << pc))) { mask |= uint16_t(1u << pc); order[classes++] = uint8_t(pc); }
  }
  if (classes < 3) return false;
  // The lowest note as the root first, then each other note, lowest first.
  for (unsigned i = 0; i < classes; ++i) {
    const unsigned root = order[i];
    const uint16_t relative = uint16_t((mask >> root | mask << (12 - root)) & 0xfff);
    for (const auto& pattern : kChords) if (pattern.intervals == relative) {
      if (i) snprintf(out, kChordText, "%.3s%s/%.3s", roots[root], pattern.suffix, roots[order[0]]);
      else snprintf(out, kChordText, "%.3s%s", roots[root], pattern.suffix);
      return true;
    }
  }
  return false;
}

// Where names go between rows top and bottom of the 128-pixel screen. Double
// size (12 pixels a character, rows 20 apart) in columns as wide as the longest
// name when every name fits that way; otherwise small (6 pixels, rows 10
// apart), one after another. Returns how many names have a place.
struct Place { uint8_t x = 0, y = 0, big = 0; };
inline unsigned arrange(const uint8_t* lengths, unsigned count, int top, int bottom, bool allowBig, Place* out) {
  unsigned longest = 1;
  for (unsigned i = 0; i < count; ++i) if (lengths[i] > longest) longest = lengths[i];
  const int width = int(longest) * 12 - 2, pitch = width + 10;
  const int columns = pitch < 128 + 10 ? (128 + 10) / pitch : 1, rows = (bottom - top + 4) / 20;
  if (allowBig && rows > 0 && int(count) <= columns * rows) {
    const int left = columns * pitch - 10 + 2 <= 128 ? 2 : 0;
    for (unsigned i = 0; i < count; ++i)
      out[i] = {uint8_t(left + int(i) % columns * pitch), uint8_t(top + int(i) / columns * 20), 1};
    return count;
  }
  int x = 2, y = top;
  unsigned placed = 0;
  for (; placed < count; ++placed) {
    const int w = int(lengths[placed]) * 6 - 1;
    if (x > 2 && x + w > 128) { x = 2; y += 10; }
    if (y + 8 > bottom) break;
    out[placed] = {uint8_t(x), uint8_t(y), 0};
    x += w + 7;
  }
  return placed;
}

// A key light's colour for text: a dark key reads in grey, and every channel
// keeps a floor so deep blues and reds stay readable on the dimmed panel.
inline uint16_t legible(uint16_t color) {
  if (!color) return kPlain;
  unsigned r = color >> 11, g = color >> 5 & 63, b = color & 31;
  if (r < 8) r = 8;
  if (g < 16) g = 16;
  if (b < 8) b = 8;
  return uint16_t(r << 11 | g << 5 | b);
}

// What the screen shows of the held notes. Fingers leave a chord unevenly, so
// a set that only lost notes waits kReleaseMs before it replaces the one
// shown, and with every key up the last notes stay.
struct Shown {
  Note notes[kMaxNotes];
  uint8_t count = 0;
  bool waiting = false, idle = true;  // idle: no key was down at the last update.
  uint32_t waitingSince = 0, heldAt = 0;
  // held: the notes down now, lowest first. True when what is shown changed.
  bool update(const Note* held, unsigned n, uint32_t now) {
    if (!n) { waiting = false; idle = true; return false; }
    const bool fresh = idle;
    idle = false;
    heldAt = now;
    if (n == count && !memcmp(notes, held, n * sizeof(Note))) { waiting = false; return false; }
    bool lost = n < count;
    for (unsigned i = 0, at = 0; lost && i < n; ++i) {
      while (at < count && notes[at].pitch != held[i].pitch) ++at;
      lost = at < count;
    }
    if (lost && !fresh) {
      if (!waiting) { waiting = true; waitingSince = now; return false; }
      if (now - waitingSince < kReleaseMs) return false;
    }
    waiting = false;
    memcpy(notes, held, n * sizeof(Note));
    count = uint8_t(n);
    return true;
  }
  // The notes belong on the screen: some are held, or were until just now.
  bool visible(unsigned held, uint32_t now) const { return count && (held || now - heldAt < kLingerMs); }
  void clear() { count = 0; waiting = false; idle = true; }
};
}  // namespace NoteDisplay
