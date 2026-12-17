#include "main_storage.h"


namespace {
bool mountMainStorage(const uint32_t* flash, size_t words) {
  LittleFS.setConfig(LittleFSConfig().setAutoFormat(false));
  if (LittleFS.begin()) return true;

  // A failed mount can also mean damaged or incompatible data. Require every
  // word in the partition to be erased before treating it as a new board.
  if (words == 0) return false;
  for (size_t i = 0; i < words; ++i) {
    if (flash[i] != UINT32_MAX) return false;
  }
  return LittleFS.format() && LittleFS.begin();
}
}

#if defined(ARDUINO_ARCH_RP2040)
extern "C" {
extern const uint8_t _FS_start;
extern const uint8_t _FS_end;
}

void MainStorage::begin() {
  // Arduino-Pico uses the same sector-aligned linker bounds for LittleFS.
  const auto start = reinterpret_cast<uintptr_t>(&_FS_start);
  const auto end = reinterpret_cast<uintptr_t>(&_FS_end);
  const size_t words = end > start ? (end - start) / sizeof(uint32_t) : 0;
  mountMainStorage(reinterpret_cast<const uint32_t*>(start), words);
}
#endif
