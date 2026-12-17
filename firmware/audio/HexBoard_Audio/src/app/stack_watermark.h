#pragma once
#include <cstdint>

namespace StackWatermark {
constexpr uint32_t marker(unsigned word) { return 0x5a6b7c8du ^ word; }

inline void paint(volatile uint32_t* base, unsigned words) {
  for (unsigned i = 0; i < words; ++i) base[i] = marker(i);
}

inline unsigned untouched(const volatile uint32_t* base, unsigned words) {
  unsigned i = 0;
  while (i < words && base[i] == marker(i)) ++i;
  return i;
}
}
