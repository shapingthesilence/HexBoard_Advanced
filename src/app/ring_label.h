#pragma once
// What the ring on Performance says beyond its notes: the key and scale in its
// middle while nothing is held, and which held notes are purely in tune with
// each other. Pure: the page supplies the names and pitches. Core 0 only; run
// when a page is formatted, never for a key event.
#include <stdint.h>
#include <string.h>

namespace RingLabel {
// The hexagon's inside at rest, a bit a pixel, most significant left. Its middle
// is column kMiddle, between rows kRows/2-1 and kRows/2. Rows before `split`
// are the key's, the rest the scale's.
constexpr int kBytes = 6, kWide = kBytes * 8, kRows = 32, kMiddle = 23;
struct Label { uint8_t bits[kRows][kBytes]; };
constexpr unsigned kNameLines = 3, kNameText = 19, kLineText = kNameText + 2;
struct Lines { uint8_t count = 0; char text[kNameLines][kLineText + 1] = {}; };

// Letters four pixels wide where the menu's are five, each as wide as it is
// drawn. In flash: a label is drawn once, when its words change.
struct Glyph { uint8_t width, column[5]; };  // Lowest bit at the top.
constexpr Glyph kFont[95] = {
  {2,{0,0,0,0,0}},{1,{95,0,0,0,0}},{3,{3,0,3,0,0}},{5,{20,127,20,127,20}},{3,{46,107,58,0,0}},{4,{49,8,4,35,0}},
  {4,{54,73,54,80,0}},{1,{3,0,0,0,0}},{2,{62,65,0,0,0}},{2,{65,62,0,0,0}},{3,{42,28,42,0,0}},{3,{8,28,8,0,0}},
  {2,{128,96,0,0,0}},{3,{16,16,16,0,0}},{1,{64,0,0,0,0}},{3,{112,8,7,0,0}},{4,{62,65,65,62,0}},{3,{66,127,64,0,0}},
  {4,{98,81,73,70,0}},{4,{34,73,73,54,0}},{4,{28,18,127,16,0}},{4,{39,69,69,57,0}},{4,{62,73,73,48,0}},{4,{1,113,13,3,0}},
  {4,{54,73,73,54,0}},{4,{6,73,73,62,0}},{1,{36,0,0,0,0}},{2,{128,100,0,0,0}},{4,{0,8,20,34,0}},{3,{40,40,40,0,0}},
  {4,{34,20,8,0,0}},{4,{2,81,9,6,0}},{5,{62,65,93,85,30}},{4,{126,9,9,126,0}},{4,{127,73,73,54,0}},{4,{62,65,65,34,0}},
  {4,{127,65,65,62,0}},{4,{127,73,73,65,0}},{4,{127,9,9,1,0}},{4,{62,65,73,122,0}},{4,{127,8,8,127,0}},{3,{65,127,65,0,0}},
  {4,{32,64,65,63,0}},{4,{127,8,20,99,0}},{4,{127,64,64,64,0}},{5,{127,2,12,2,127}},{4,{127,6,24,127,0}},{4,{62,65,65,62,0}},
  {4,{127,9,9,6,0}},{4,{62,65,33,94,0}},{4,{127,9,25,102,0}},{4,{70,73,73,49,0}},{5,{1,1,127,1,1}},{4,{63,64,64,63,0}},
  {5,{15,48,64,48,15}},{5,{127,32,24,32,127}},{5,{99,20,8,20,99}},{5,{3,4,120,4,3}},{4,{97,89,77,67,0}},{2,{127,65,0,0,0}},
  {3,{7,8,112,0,0}},{2,{65,127,0,0,0}},{3,{2,1,2,0,0}},{4,{128,128,128,128,0}},{2,{1,2,0,0,0}},{4,{32,84,84,120,0}},
  {4,{127,68,68,56,0}},{3,{56,68,68,0,0}},{4,{56,68,68,127,0}},{4,{56,84,84,88,0}},{3,{4,126,5,0,0}},{4,{24,164,164,124,0}},
  {4,{127,4,4,120,0}},{1,{125,0,0,0,0}},{2,{128,125,0,0,0}},{4,{127,16,40,68,0}},{1,{127,0,0,0,0}},{5,{124,4,120,4,120}},
  {4,{124,4,4,120,0}},{4,{56,68,68,56,0}},{4,{252,36,36,24,0}},{4,{24,36,36,252,0}},{3,{124,8,4,0,0}},{4,{72,84,84,36,0}},
  {3,{4,63,68,0,0}},{4,{60,64,64,124,0}},{5,{12,48,64,48,12}},{5,{60,64,56,64,60}},{4,{108,16,16,108,0}},{4,{28,160,160,124,0}},
  {4,{100,84,84,76,0}},{3,{8,54,65,0,0}},{1,{127,0,0,0,0}},{3,{65,54,8,0,0}},{4,{16,8,16,8,0}},
};
inline const Glyph& glyph(char c) { return kFont[c < 32 || c > 126 ? '?' - 32 : c - 32]; }
inline int width(const char* text, int length) {
  int w = 0;
  for (int i = 0; i < length; ++i) w += glyph(text[i]).width + 1;
  return w ? w - 1 : 0;
}

// `count` lines in all, the key's first: how far apart they are, and the row
// the first starts on.
constexpr int pitch(int count) { return count > 3 ? 8 : 9; }
constexpr int top(int count) { return (kRows - ((count - 1) * pitch(count) + 7)) / 2; }
// The pixels a line has inside the outline and its dots. Four lines reach
// where the sides close in.
constexpr int room(int line, int count) { return count > 3 && (line == 0 || line == 3) ? 39 : 43; }

inline bool vowel(char c) { return strchr("aeiouyAEIOUY", c) != nullptr; }
inline bool letter(char c) { return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z'); }
// Where to divide a word that is too long for a line: after a vowel and before
// a consonant, nearest its middle, with both parts fitting; 0 without one.
inline int divide(const char* word, int length, int room) {
  int best = 0;
  for (int at = 2; at <= length - 2; ++at) {
    if (!vowel(word[at - 1]) || !letter(word[at]) || vowel(word[at])) continue;
    if (width(word, at) + 1 + glyph('-').width > room || width(word + at, length - at) > room) continue;
    const int off = 2 * at - length, was = 2 * best - length;
    if (!best || (off < 0 ? -off : off) < (was < 0 ? -was : was)) best = at;
  }
  return best;
}
// A name of up to kNameText characters on up to kNameLines lines, whole words
// where they fit. Every name fits: one that no kinder way fits is filled in
// letter by letter, and three lines hold nineteen of the widest letters.
inline bool wrap(const char* name, int most, Lines& out) {
  out = Lines();
  const auto space = [&](int line) { return room(line + 1, most + 1); };
  int line = 0, used = 0;
  const auto put = [&](const char* from, int n, bool hyphen) {  // On this line, or false.
    char* text = out.text[line];
    char joined[2 * kNameText + 4];
    int size = used;
    memcpy(joined, text, size_t(used));
    if (used) joined[size++] = ' ';
    memcpy(joined + size, from, size_t(n));
    size += n;
    if (hyphen) joined[size++] = '-';
    if (size > int(kLineText) || width(joined, joined[size - 1] == ',' ? size - 1 : size) > space(line)) return false;
    memcpy(text, joined, size_t(size));
    text[size] = 0;
    used = size;
    out.count = uint8_t(line + 1);
    return true;
  };
  const auto end = [&] {  // A comma at a line's end says nothing.
    if (used && out.text[line][used - 1] == ',') out.text[line][used - 1] = 0;
  };
  const auto next = [&] {
    end();
    used = 0;
    return ++line < most;
  };
  for (const char* p = name; *p;) {
    while (*p == ' ') ++p;
    int n = 0;
    while (p[n] && p[n] != ' ') ++n;
    if (!n) break;
    if (!put(p, n, false)) {
      if (used && !next()) return false;
      if (!put(p, n, false)) {
        const int at = divide(p, n, space(line));
        if (!at || !put(p, at, true) || !next() || !put(p + at, n - at, false)) return false;
      }
    }
    p += n;
  }
  end();
  return true;
}
inline void lines(const char* name, Lines& out) {
  char text[kNameText + 1] = {};
  strncpy(text, name, kNameText);
  for (int most = 1; most <= int(kNameLines); ++most) if (wrap(text, most, out)) return;
  out = Lines();
  const char* p = text;
  for (unsigned i = 0; i < kNameLines && *p; ++i) {
    while (*p == ' ') ++p;
    int n = 0;
    while (p[n] && width(p, n + 1) <= room(int(i) + 1, kNameLines + 1)) ++n;
    memcpy(out.text[i], p, size_t(n));
    if (n) out.count = uint8_t(i + 1);
    p += n;
  }
}

// Draws the key over the scale's name; returns the row the name starts on. A
// key's name longer than a line is cut there.
inline uint8_t draw(const char* key, const char* scale, Label& out) {
  memset(&out, 0, sizeof(out));
  Lines name;
  lines(scale, name);
  while (*key == ' ') ++key;
  const int first = *key ? 1 : 0, count = first + name.count;
  if (!count) return 0;
  const auto line = [&](const char* text, int i, int most) {
    int n = 0;
    while (text[n] && width(text, n + 1) <= most) ++n;
    int x = kMiddle - (width(text, n) - 1) / 2;
    const int y = top(count) + i * pitch(count);
    for (int c = 0; c < n; ++c) {
      const Glyph& g = glyph(text[c]);
      for (int column = 0; column < g.width; ++column, ++x)
        for (int row = 0; row < 8; ++row)
          if (g.column[column] >> row & 1 && x >= 0 && x < kWide && y + row >= 0 && y + row < kRows)
            out.bits[y + row][x >> 3] |= uint8_t(0x80 >> (x & 7));
      ++x;
    }
  };
  if (first) line(key, 0, room(0, count));
  for (int i = 0; i < name.count; ++i) line(name.text[i], first + i, kWide);
  return uint8_t(first ? top(count) + pitch(count) : 0);
}

// The simple ratios, any octaves apart: both numbers odd parts of at most
// `limit`. An interval within kPure of one, in hundredths of a cent, is in tune:
// twelve equal steps' fifth is, 1.96 cents from 3:2, and none of its others but
// the fourth, which is the same ratio turned over. Whole tones (9:8) are left out:
// they would join up every large chord.
constexpr unsigned kOddLimit = 7;
constexpr int kPure = 250;
// Each with its inversion, so within half an octave; the smallest limit first.
constexpr struct { uint8_t limit; int32_t centi; } kRatios[] = {
  {3, 49804}, {5, 38631}, {5, 31564}, {7, 23117}, {7, 26687}, {7, 58251},
  {9, 20391}, {9, 18240}, {9, 43508},
  {11, 55132}, {11, 15064}, {11, 16500}, {11, 41751}, {11, 34741},
  {13, 35947}, {13, 13857}, {13, 45421}, {13, 12830}, {13, 56338}, {13, 28921},
};
inline bool pure(int32_t centi, unsigned limit = kOddLimit) {
  constexpr int32_t octave = 120000;
  centi = (centi < 0 ? -centi : centi) % octave;
  if (centi > octave / 2) centi = octave - centi;
  for (const auto& ratio : kRatios) {
    if (ratio.limit > limit) return false;
    if (uint32_t(centi - ratio.centi + kPure) <= uint32_t(2 * kPure)) return true;
  }
  return false;
}
}  // namespace RingLabel
