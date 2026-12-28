#include "../src/app/ring_label.h"
#include <cassert>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <string>
using namespace RingLabel;
namespace {
std::string joined(const Lines& l) { std::string s; for (unsigned i = 0; i < l.count; ++i) { if (i) s += '|'; s += l.text[i]; } return s; }
std::string split(const char* name) { Lines l; lines(name, l); return joined(l); }
std::string bare(const std::string& s) { std::string out; for (char c : s) if (!strchr(" -,|", c)) out += c; return out; }
// Every letter is there, and nothing drawn touches the outline or its dots:
// 28 pixels out at the top and bottom, 24 at the sides, a pixel more for a dot.
void fits(const char* key, const std::string& name) {
  Lines l; lines(name.c_str(), l);
  assert(l.count <= kNameLines && bare(joined(l)) == bare(name));
  Label label; const unsigned below = draw(key, name.c_str(), label);
  unsigned ink = 0, wanted = 0;
  for (int y = 0; y < kRows; ++y) for (int x = 0; x < kWide; ++x) if (label.bits[y][x >> 3] >> (7 - (x & 7)) & 1) {
    const int dx = std::abs(x - kMiddle), dy = std::abs(y - kRows / 2);
    assert(dx <= 22 && dx * 14 + dy * 24 <= 24 * 28 - 24);
    if (y >= int(below)) ++ink;
  }
  for (unsigned i = 0; i < l.count; ++i) for (const char* c = l.text[i]; *c; ++c) for (int k = 0; k < 5; ++k) wanted += unsigned(__builtin_popcount(glyph(*c).column[k]));
  assert(ink == wanted);  // No line is cut or drawn over another.
}
}
int main() {
  for (const auto& g : kFont) { assert(g.width >= 1 && g.width <= 5); for (int k = g.width; k < 5; ++k) assert(!g.column[k]); }
  // Whole words first, then a word divided where it is spoken; a comma goes at a line's end.
  assert(split("Dorian") == "Dorian" && split("Mixolydian") == "Mixolydian" && split("Pentatonic") == "Pentatonic");
  assert(split("Phrygian Dominant") == "Phrygian|Dominant" && split("Minor, Harmonic") == "Minor|Harmonic" && split("Pentatonic, Major") == "Pentatonic|Major" && split("Super Meta Lydian") == "Super|Meta|Lydian");
  assert(split("Semiquartal") == "Semi-|quartal" && split("Wyschnegradsky") == "Wyschne-|gradsky" && split("").empty());
  // Every name the factory tunings bring, and the widest a player could store.
  unsigned names = 0;
  if (std::filesystem::exists("content/factory")) for (const auto& file : std::filesystem::directory_iterator("content/factory")) {
    std::ifstream in(file.path()); const std::string text((std::istreambuf_iterator<char>(in)), {});
    for (size_t at = 0; (at = text.find("\"name\": \"", at)) != std::string::npos;) { at += 9; fits("C#", text.substr(at, std::min<size_t>(text.find('"', at) - at, kNameText))); ++names; }
  }
  assert(names > 150 || !std::filesystem::exists("content/factory"));
  fits("W", std::string(kNameText, 'W')); fits("W", "WWWWWWWW W WWWWWWWW"); fits("W", "W W W W W W W W W W"); fits("", "MMMMMMMMMM MMMMMMMM");
  srand(1);
  for (int i = 0; i < 200000; ++i) {
    std::string name; const int n = 1 + rand() % int(kNameText), kind = rand() % 3;
    for (int k = 0; k < n; ++k) name += kind == 0 ? char(32 + rand() % 95) : kind == 1 ? "MWmw "[rand() % 5] : rand() % 6 ? char('a' + rand() % 26) : ' ';
    fits(i & 1 ? "vDb" : "^III#", name);
  }
  // A key's long name is cut inside; without either there is nothing.
  fits("WWWWWWWWWWWW", "Super Meta Lydian");
  { Label label; assert(!draw("", "", label)); for (const auto& row : label.bits) for (auto b : row) assert(!b); }

  // In tune: twelve equal steps' fifths and fourths alone, any octaves apart.
  for (int step = 0; step < 48; ++step) assert(pure(step * 10000) == (step % 12 == 5 || step % 12 == 7) && pure(-step * 10000) == pure(step * 10000));
  const auto ratio = [](double a, double b) { return int32_t(std::lround(120000 * std::log2(a / b))); };
  for (int a = 1; a <= 13; a += 2) for (int b = 1; b < a; b += 2) {
    const int shared = a % 3 == 0 && b % 3 == 0 ? 3 : 1; const bool simple = a / shared <= 7;  // 9:3 is 3:1.
    assert(pure(ratio(a, b)) == simple && pure(ratio(b, a)) == simple && pure(ratio(a, b), 13));
    assert(pure(ratio(a, b) + 240, 13) && pure(ratio(2 * a, b)) == simple);
  }
  assert(pure(ratio(3, 2) + 249) && !pure(ratio(3, 2) + 252) && !pure(ratio(3, 2) - 252));
  assert(pure(ratio(11, 8), 11) && !pure(ratio(13, 8), 11) && !pure(0) && !pure(120000));
  puts("ring label ok");
}
