#include "../src/app/note_display.h"
#include <cassert>
#include <cstdio>
#include <cstring>
#include <initializer_list>
using namespace NoteDisplay;
namespace {
Note at(double midi, unsigned degree = kNoDegree, int octave = 0, uint16_t color = 0) {
  Note n; n.pitch = int32_t(midi * (1 << 24)); n.degree = uint16_t(degree); n.octave = int8_t(octave); n.color = color; return n;
}
const char* named(Mode mode, const Note& note, const char* label) { static char text[kText]; name(mode, note, label, text); return text; }
const char* chordOf(std::initializer_list<int> midi) {
  static char text[kChordText]; Note notes[kMaxNotes]; unsigned count = 0;
  for (int m : midi) add(notes, count, at(m, unsigned(m % 12), m / 12 - 1));
  return chord(notes, count, text) ? text : nullptr;
}
}
int main() {
  // Names: the tuning's label and octave, step and octave, or the MIDI note.
  assert(!strcmp(named(Label, at(61, 1, 4), "C#"), "C#4") && !strcmp(named(Label, at(61, 1, 4), "  Db"), "Db4"));
  assert(!strcmp(named(Number, at(61, 1, 4), "C#"), "1.4") && !strcmp(named(Midi, at(61, 1, 4), "C#"), "61"));
  assert(!strcmp(named(Midi, at(60.6, 1, 4), ""), "61"));
  // An unnamed degree, or a label that ends in a digit, keeps a point before the octave.
  assert(!strcmp(named(Label, at(70, 17, 4), ""), "17.4") && !strcmp(named(Label, at(70, 17, 4), "17"), "17.4"));
  assert(!strcmp(named(Label, at(70, 3, 5), "5/4"), "5/4.5") && !strcmp(named(Label, at(12, 0, -1), "C"), "C-1"));
  // A long label keeps its octave within ten characters.
  assert(!strcmp(named(Label, at(60, 0, 4), "Shadjam"), "Shadjam4") && !strcmp(named(Label, at(60, 0, 10), "ABCDEFGHIJ"), "ABCDEFGH10"));
  assert(strlen(named(Label, at(60, 0, -12), "ABCDEFG9")) == 10);
  // A key that plays a fixed MIDI note reads as that note.
  assert(!strcmp(named(Label, at(70), ""), "Bb4") && !strcmp(named(Number, at(60), ""), "0.4") && !strcmp(named(Label, at(0), ""), "C-1"));

  // Lowest first; a pitch that two keys share is one note; a full list keeps the lowest.
  {
    Note notes[kMaxNotes]; unsigned count = 0;
    assert(add(notes, count, at(64)) && add(notes, count, at(60)) && add(notes, count, at(67)) && !add(notes, count, at(64)) && count == 3);
    assert(midiNote(notes[0].pitch) == 60 && midiNote(notes[1].pitch) == 64 && midiNote(notes[2].pitch) == 67);
    for (int m = 70; count < kMaxNotes; ++m) assert(add(notes, count, at(m)));
    assert(!add(notes, count, at(100)) && add(notes, count, at(40)) && count == kMaxNotes && midiNote(notes[0].pitch) == 40 && midiNote(notes[1].pitch) == 60);
  }

  // Chords: the original HexBoard's names, the lowest note as the root first, else a slash chord.
  assert(!strcmp(chordOf({60, 64, 67}), "C") && !strcmp(chordOf({60, 63, 67}), "Cm") && !strcmp(chordOf({62, 65, 69, 72}), "Dm7"));
  assert(!strcmp(chordOf({64, 67, 71, 72}), "Cmaj7/E") && !strcmp(chordOf({67, 72, 76}), "C/G") && !strcmp(chordOf({60, 64, 67, 72, 76}), "C"));
  assert(!strcmp(chordOf({61, 65, 68, 71}), "C#7") && !strcmp(chordOf({58, 62, 65}), "Bb") && !strcmp(chordOf({60, 65, 67}), "Csus4"));
  assert(!strcmp(chordOf({60, 62, 64, 67, 69, 71}), "Cmaj13") && !strcmp(chordOf({60, 63, 66, 69}), "Cdim7"));
  assert(!chordOf({60, 64}) && !chordOf({60, 72, 84}) && !chordOf({60, 61, 62}));
  for (const auto& a : kChords) { for (const auto& b : kChords) assert(&a == &b || a.intervals != b.intervals); assert(a.intervals & 1); }
  // The longest name fits its text, and the tuning's own root names are used.
  {
    Note notes[kMaxNotes]; unsigned count = 0; char text[kChordText];
    for (int m : {58, 66, 74, 77}) add(notes, count, at(m, unsigned(m % 12), 4));
    assert(chord(notes, count, text) && !strcmp(text, "F#augMaj7/Bb") && strlen(text) < kChordText);
    const char* roots[12] = {"Do", "Di", "Re", "Me", "Mi", "Fa", "Fis", "Sol", "Le", "La", "Tes", "Ti"};
    assert(chord(notes, count, text, roots) && !strcmp(text, "FisaugMaj7/Tes") && strlen(text) < kChordText);
  }
  // A key without a degree joins a chord by its MIDI note.
  {
    Note notes[kMaxNotes]; unsigned count = 0; char text[kChordText];
    add(notes, count, at(60, 0, 4)); add(notes, count, at(64)); add(notes, count, at(67, 7, 4));
    assert(chord(notes, count, text) && !strcmp(text, "C"));
  }

  // Layout: double size in columns while every name fits, else small, one after another.
  {
    Place p[kMaxNotes]; uint8_t three[kMaxNotes]; for (auto& n : three) n = 3;
    assert(arrange(three, 6, 22, 62, true, p) == 6 && p[0].big && p[0].x == 2 && p[1].x == 46 && p[2].x == 90 && p[0].y == 22 && p[3].x == 2 && p[3].y == 42);
    assert(arrange(three, 7, 22, 62, true, p) == 7 && !p[0].big && p[0].x == 2 && p[0].y == 22 && p[1].x == 26 && p[5].y == 32 && p[5].x == 2);
    assert(arrange(three, 9, 2, 62, true, p) == 9 && p[8].big && p[8].y == 42 && p[8].x == 90);
    uint8_t two[kMaxNotes]; for (auto& n : two) n = 2;
    assert(arrange(two, 8, 22, 62, true, p) == 8 && p[3].big && p[3].x == 98 && p[4].y == 42);
    uint8_t mixed[] = {2, 3, 2};
    assert(arrange(mixed, 3, 22, 62, true, p) == 3 && p[1].x == 46 && p[2].x == 90);
    uint8_t wide[] = {10, 10, 10, 10};
    assert(arrange(wide, 2, 22, 62, true, p) == 2 && p[0].big && p[0].x == 2 && p[1].y == 42 && p[0].x + 10 * 12 - 2 <= 128);
    assert(arrange(wide, 4, 22, 62, true, p) == 4 && !p[0].big && p[1].x == 68 && p[2].y == 32);
    uint8_t five[] = {5, 5, 5, 5};
    assert(arrange(five, 4, 22, 62, true, p) == 4 && p[1].big && p[1].x == 70 && p[1].x + 5 * 12 - 2 <= 128);
    // One small row holds what fits and no more; nothing is placed past the bottom.
    assert(arrange(three, 9, 16, 24, false, p) == 5 && p[4].x == 98 && p[4].y == 16 && !p[4].big);
    uint8_t many[kMaxNotes]; for (auto& n : many) n = 4;
    const unsigned placed = arrange(many, kMaxNotes, 22, 62, true, p);
    assert(placed == kMaxNotes && p[placed - 1].y + 8 <= 62);
    for (auto& n : many) n = 10;
    const unsigned fewer = arrange(many, kMaxNotes, 22, 62, true, p);
    assert(fewer == 8 && p[fewer - 1].y == 52);
    for (unsigned i = 0; i < fewer; ++i) assert(p[i].x + many[i] * 6 - 1 <= 128);
  }

  // Key light colours stay themselves but readable; a dark key reads in grey.
  assert(legible(0) == kPlain && legible(0xffff) == 0xffff && legible(0xf800) == (0xf800 | 16 << 5 | 8) && legible(0x001f) == (8 << 11 | 16 << 5 | 31));

  // What is shown: new notes at once, a lifted chord whole for a moment, the last notes after every key is up.
  {
    Shown shown; const Note c = at(60), e = at(64), g = at(67), d = at(62);
    assert(!shown.visible(0, 0) && !shown.update(nullptr, 0, 1000) && !shown.visible(0, 1000));
    Note chord3[] = {c, e, g}, two[] = {c, e}, other[] = {c, d}, one[] = {e};
    assert(shown.update(chord3, 3, 1000) && shown.count == 3 && shown.visible(3, 1000));
    assert(!shown.update(chord3, 3, 1050));
    // A finger leaves: the chord stays whole for kReleaseMs.
    assert(!shown.update(two, 2, 1100) && shown.count == 3 && !shown.update(two, 2, 1100 + kReleaseMs - 1) && shown.count == 3);
    assert(shown.update(two, 2, 1100 + kReleaseMs) && shown.count == 2);
    // A new note shows at once, also while a release is waiting.
    assert(shown.update(chord3, 3, 2000) && !shown.update(two, 2, 2010) && shown.update(other, 2, 2020) && shown.count == 2 && shown.notes[1].pitch == d.pitch);
    // Every key up: the notes stay for kLingerMs, then leave.
    assert(shown.update(chord3, 3, 3000) && !shown.update(nullptr, 0, 3050) && shown.count == 3);
    assert(shown.visible(0, 3000 + kLingerMs - 1) && !shown.visible(0, 3000 + kLingerMs));
    // A note of that chord played after the rest shows at once.
    assert(shown.update(one, 1, 4000) && shown.count == 1 && shown.visible(1, 4000 + 10 * kLingerMs));
    // A colour change alone redraws.
    Note red = e; red.color = 0xf800; Note recolored[] = {red};
    assert(shown.update(recolored, 1, 4100) && shown.notes[0].color == 0xf800);
    shown.clear(); assert(!shown.count && !shown.visible(1, 4100));
  }
  puts("note_display: ok");
}
