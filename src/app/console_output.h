#pragma once
#include <Arduino.h>

namespace ConsoleOutput {
void service();
uint32_t dropped();
bool writeBinary(const uint8_t*,unsigned);
#if defined(ARDUINO_ARCH_RP2040)
class Buffer : public Stream {
 public:
  void begin(unsigned long baud);
  int available() override;
  int read() override;
  int peek() override;
  void flush() override; // Explicit reboot/maintenance only.
  size_t write(uint8_t byte) override;
  using Print::write;
  int availableForWrite();
  operator bool();
};
Buffer& stream();
#endif
}
