#pragma once
#include <cstddef>
#include <cstdint>
#if __has_include("memory_caps.h")
#include "memory_caps.h"
#else
#include "../../../../../src/synth/memory_caps.h"
#endif

// Every engine allocation, counted. The heap comes first, so state that was
// measured there keeps its place; the selected engine's spare region
// (EngineMemory) adds capacity once the heap cannot satisfy a request.
namespace SynthMemory {
constexpr uint32_t kExternalRam = 1;  // PSRAM: sample and long delay storage.
void* allocate(size_t bytes);
// kPreferEngineRam tries the engine region first; kExternalRam asks for PSRAM.
void* allocateWith(size_t bytes, uint32_t flags);
void* allocateZeroed(size_t count, size_t size);
void* resize(void* memory, size_t bytes);
void release(void* memory);
// The same external RAM past the XIP cache, for memory that is read and
// written in long runs (the rack's delay). Every access to such a block must
// go this way: the cache would write its own stale copy back over it.
template<class T> inline T* direct(T* memory) {
#if defined(ARDUINO_ARCH_RP2040)
  const uintptr_t address = reinterpret_cast<uintptr_t>(memory);
  if ((address >> 24) == 0x11) return reinterpret_cast<T*>(address + 0x04000000u);
#endif
  return memory;
}
uint32_t allocations();   // Requests so far: none may happen while playing.
uint32_t outstanding();   // Blocks not yet released.
#ifdef HEXBOARD_HOST_TEST
void failHeapForTest(bool fail);
void limitZeroedForTest(size_t bytes);
#endif
}
