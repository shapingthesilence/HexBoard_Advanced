#include "synth_memory.h"
#include "engine_memory.h"
#include <stdlib.h>
#include <string.h>
#include <limits>
#ifndef HEXBOARD_HOST_TEST
#include <Arduino.h>
#endif

namespace {
uint32_t requests = 0, live = 0;
#ifdef HEXBOARD_HOST_TEST
bool failHeap = false;
size_t zeroedLimit = std::numeric_limits<size_t>::max();
#endif
}
namespace SynthMemory {
#ifdef HEXBOARD_HOST_TEST
void failHeapForTest(bool fail) { failHeap = fail; }
void limitZeroedForTest(size_t bytes) { zeroedLimit = bytes; }
#endif
uint32_t allocations() { return requests; }
uint32_t outstanding() { return live; }
void* allocate(size_t bytes) {
  ++requests;
#ifdef HEXBOARD_HOST_TEST
  void* memory = failHeap ? nullptr : malloc(bytes);
#else
  void* memory = malloc(bytes);
#endif
  if (!memory) memory = EngineMemory::allocate(bytes);
  if (memory) ++live;
  return memory;
}
void* allocateZeroed(size_t count, size_t size) {
  ++requests;
  if (size && count > std::numeric_limits<size_t>::max() / size) return nullptr;
#ifdef HEXBOARD_HOST_TEST
  void* memory = failHeap || count * size > zeroedLimit ? nullptr : calloc(count, size);
#else
  void* memory = calloc(count, size);
#endif
  if (!memory) {
    memory = EngineMemory::allocate(count * size);
    if (memory) memset(memory, 0, count * size);
  }
  if (memory) ++live;
  return memory;
}
void* resize(void* memory, size_t bytes) {
  if (!memory) return allocate(bytes);
  if (!bytes) { ++requests; release(memory); return nullptr; }
  if (EngineMemory::owns(memory)) {
    const size_t old = EngineMemory::allocationSize(memory);
    if (bytes <= old) { ++requests; return memory; }
    void* result = allocate(bytes);
    if (result) { memcpy(result, memory, old); release(memory); }
    return result;
  }
  ++requests;
  return realloc(memory, bytes);
}
void release(void* memory) {
  if (!memory) return;
  --live;
  if (EngineMemory::owns(memory)) EngineMemory::release(memory);
  else free(memory);
}
void* allocateWith(size_t bytes, uint32_t flags) {
  if (flags & kPreferEngineRam) {
    if (void* memory = EngineMemory::allocate(bytes)) { ++requests; ++live; return memory; }
    return allocate(bytes);
  }
#ifndef HEXBOARD_HOST_TEST
  if (flags & kExternalRam) {
    ++requests;
    void* memory = pmalloc(bytes);
    if (memory) ++live;
    return memory;
  }
#endif
  return allocate(bytes);
}
}
