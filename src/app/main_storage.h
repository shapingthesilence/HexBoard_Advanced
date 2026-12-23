#pragma once
#include <LittleFS.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>

namespace MainStorage {
// Run once on main core 0 before loading settings or starting the scanner.
void begin();

// Every change to main LittleFS goes through these. An erase stops core 0, and
// audio ends a session main has left silent for longer than its lease, so
// beforeWrite (SynthOutput::holdLease) warns it first. Set once in setup();
// empty in host tests. Call willWrite() before each piece of a long write too.
inline void (*beforeWrite)() = nullptr;
inline void willWrite() { if (beforeWrite) beforeWrite(); }
inline File create(const char* path) { willWrite(); return LittleFS.open(path, "w"); }
inline bool rename(const char* from, const char* to) { willWrite(); return LittleFS.rename(from, to); }
inline bool remove(const char* path) {
  if (!LittleFS.exists(path)) return false;
  willWrite();
  return LittleFS.remove(path);
}

// Small whole-file records on main LittleFS (core 0). Each owner keeps its
// format, checksum and admission; these are the one read and the one atomic
// write they share.

// A file of exactly `bytes`.
inline bool read(const char* path, void* record, size_t bytes) {
  File file = LittleFS.open(path, "r");
  const bool ok = file && file.size() == bytes && file.read(static_cast<uint8_t*>(record), bytes) == bytes;
  file.close();
  return ok;
}

// Writes `temporary`, optionally reads it back against the record, then renames
// it over `path`. A failure at any step leaves the previous record in place.
inline bool publish(const char* path, const char* temporary, const void* record, size_t bytes, bool verify = false) {
  File file = create(temporary);
  bool ok = file && file.write(static_cast<const uint8_t*>(record), bytes) == bytes;
  file.close();
  if (ok && verify) {
    File written = LittleFS.open(temporary, "r");
    ok = written && written.size() == bytes;
    uint8_t chunk[32];
    for (size_t at = 0; ok && at < bytes;) {
      const size_t n = bytes - at < sizeof(chunk) ? bytes - at : sizeof(chunk);
      ok = written.read(chunk, n) == n && !memcmp(chunk, static_cast<const uint8_t*>(record) + at, n);
      at += n;
    }
    written.close();
  }
  if (ok && rename(temporary, path)) return true;
  remove(temporary);
  return false;
}
}
