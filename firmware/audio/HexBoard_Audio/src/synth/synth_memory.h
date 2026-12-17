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
uint32_t allocations();   // Requests so far: none may happen while playing.
uint32_t outstanding();   // Blocks not yet released.
#ifdef HEXBOARD_HOST_TEST
void failHeapForTest(bool fail);
void limitZeroedForTest(size_t bytes);
#endif
}
