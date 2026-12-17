#pragma once
#include <stddef.h>
#include <stdint.h>
struct FakeWire {
  void setSDA(unsigned) {}
  void setSCL(unsigned) {}
  void begin() {}
  void setClock(unsigned) {}
  void setTimeout(unsigned, bool) {}
  void beginTransmission(unsigned) {}
  void write(unsigned) {}
  uint8_t endTransmission() { return 0; }
  size_t requestFrom(uint8_t, size_t count) { return count; }
  int read() { return 0x33; }
};
inline FakeWire Wire;
