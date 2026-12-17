#pragma once
#include <stddef.h>
#include <stdint.h>
#include <string.h>

// The ratios Dynamic JI may tune to belong to the tuning. This is how a tuning
// stores them (UserTuning field 0x2D):
//
//   choice             what the tuning starts with: a prime limit (3, 5, 7, 11
//                      or 13) or kTable + the index of one of its own tables
//   then each table:   name length, name, repeat, count, count × ratio
//   each ratio:        numerator, denominator, 16 bits each, low byte first
//
// A tuning without the field uses limit 5. A ratio stands for its whole class:
// its inversion, and the same ratio any number of repeats away. The repeat is
// 2 (the octave) or 3 (the 3/1 of Bohlen–Pierce and its relatives).
namespace JiRatios {
constexpr unsigned kMaxBytes = 1024, kMaxTables = 8, kMaxRatios = 64, kNameBytes = 12;
constexpr uint8_t kLimits[] = {3, 5, 7, 11, 13}, kDefaultLimit = 5, kTable = 0x80;
constexpr unsigned kMaxTerm = 16384;  // Either side of a ratio, so its inversion still fits 16 bits.

struct Table {
  char name[kNameBytes + 1] = {};
  uint8_t repeat = 2, count = 0;
  const uint8_t* ratios = nullptr;  // As stored; read with numerator() and denominator().
  unsigned numerator(unsigned i) const { return ratios[4 * i] | unsigned(ratios[4 * i + 1]) << 8; }
  unsigned denominator(unsigned i) const { return ratios[4 * i + 2] | unsigned(ratios[4 * i + 3]) << 8; }
};

inline bool isLimit(unsigned choice) {
  for (uint8_t limit : kLimits) if (choice == limit) return true;
  return false;
}
// Reads the table at `at` and moves past it; false when it is malformed.
inline bool next(const uint8_t* bytes, unsigned size, unsigned& at, Table& out) {
  out = Table();
  if (at >= size) return false;
  const unsigned length = bytes[at++];
  if (!length || length > kNameBytes || length + 2 > size - at) return false;
  for (unsigned i = 0; i < length; ++i) {
    if (bytes[at + i] < 32 || bytes[at + i] > 126) return false;
    out.name[i] = char(bytes[at + i]);
  }
  at += length;
  out.repeat = bytes[at++];
  out.count = bytes[at++];
  if ((out.repeat != 2 && out.repeat != 3) || !out.count || out.count > kMaxRatios || out.count * 4u > size - at) return false;
  out.ratios = bytes + at;
  at += out.count * 4u;
  for (unsigned i = 0; i < out.count; ++i) {
    const unsigned n = out.numerator(i), d = out.denominator(i);
    if (!n || !d || n > kMaxTerm || d > kMaxTerm) return false;
  }
  return true;
}
// The tables in a field, or -1 when it is malformed. No field (size 0) has none.
inline int tables(const uint8_t* bytes, unsigned size) {
  if (!size) return 0;
  if (!bytes || size > kMaxBytes) return -1;
  unsigned at = 1, count = 0;
  for (Table t; at < size; ++count) if (!next(bytes, size, at, t)) return -1;
  if (count > kMaxTables) return -1;
  return isLimit(bytes[0]) || (bytes[0] >= kTable && bytes[0] - kTable < int(count)) ? int(count) : -1;
}
inline bool table(const uint8_t* bytes, unsigned size, unsigned index, Table& out) {
  unsigned at = 1;
  for (unsigned i = 0; size && at < size; ++i) {
    if (!next(bytes, size, at, out)) return false;
    if (i == index) return true;
  }
  return false;
}
}  // namespace JiRatios
