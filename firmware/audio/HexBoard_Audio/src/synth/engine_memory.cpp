#include "engine_memory.h"
#include <cassert>
#include <limits>
#include <cstring>
#ifndef HEXBOARD_HOST_TEST
#include <hardware/sync.h>
extern "C" {
extern unsigned char __hb_engine_begin[], __hb_engine_end[];
extern unsigned char __hb_physical_data_end[];
extern unsigned char __bss_end__[], end[];
extern unsigned char __hb_rack_begin[], __hb_rack_end[], __hb_rack_load[];
extern unsigned char __hb_sampler_end[], __hb_sampler_load[];
extern unsigned char __hb_physical_begin[], __hb_physical_end[], __hb_physical_load[];
extern unsigned char __hb_kernel_begin[], __hb_kernel_end[];
extern unsigned char __hb_strike_end[], __hb_sample_end[], __hb_clean_end[], __hb_natural_end[];
extern unsigned char __hb_strike_load[], __hb_sample_load[], __hb_clean_load[], __hb_natural_load[];
extern unsigned char __hb_wavetable_end[], __hb_wavetable_load[];
}
#endif

namespace EngineMemory {
alignas(std::max_align_t) unsigned char storage[kStorageBytes]
#ifndef HEXBOARD_HOST_TEST
  __attribute__((section(".hb_engine_data")))
#endif
;
namespace {
struct alignas(std::max_align_t) Block { size_t bytes; bool free; };
constexpr size_t alignment = alignof(Block);
static_assert(kBytes % alignment == 0);
bool enabled = false, physical = false;
size_t used = 0, allocations = 0;
unsigned char* pool = nullptr;
size_t poolBytes = 0, fixedBytes = 0, loadedCode = 0, kernelBytes = 0;
unsigned char* arena() {
#ifdef HEXBOARD_HOST_TEST
  return storage;
#else
  return __hb_engine_begin;
#endif
}
Block* first() { return reinterpret_cast<Block*>(pool); }
Block* next(Block* block) {
  auto* address = reinterpret_cast<unsigned char*>(block) + sizeof(Block) + block->bytes;
  return address < pool + poolBytes ? reinterpret_cast<Block*>(address) : nullptr;
}
}
#ifndef HEXBOARD_HOST_TEST
// Copy one linked image to its fixed SRAM address. Functions are already
// linked for that address; no relocations or indirect dispatch are needed
// when playing.
static void load(unsigned char* at, unsigned char* endAt, const unsigned char* image) {
  std::memcpy(at, image, size_t(endAt - at));
  loadedCode += size_t(endAt - at);
}
#endif
void begin(Code code) {
  assert(!enabled && !allocations);
  physical = code == Code::Physical; enabled = true; used = 0;
  fixedBytes = loadedCode = 0;
#ifdef HEXBOARD_HOST_TEST
  if (physical) fixedBytes = kBytes;
#else
  // Each engine's pool starts after the last image it runs.
  unsigned char* last = __hb_engine_begin;
  if (physical) last = __hb_physical_data_end;
  if (code == Code::Wavetable) last = __hb_wavetable_end;
  if (code == Code::Sampler) last = __hb_sampler_end;
  fixedBytes = (size_t(last - __hb_engine_begin) + alignment - 1) & ~(alignment - 1);
#endif
  pool = arena() + fixedBytes; poolBytes = capacity() - fixedBytes;
  if (poolBytes >= sizeof(Block)) new (pool) Block{poolBytes - sizeof(Block), true};
#ifndef HEXBOARD_HOST_TEST
  // No render job may refer to this region during replacement.
  if (physical || code == Code::Wavetable) load(__hb_rack_begin, __hb_rack_end, __hb_rack_load);
  if (physical) load(__hb_physical_begin, __hb_physical_end, __hb_physical_load);
  if (code == Code::Wavetable) load(__hb_rack_end, __hb_wavetable_end, __hb_wavetable_load);
  if (code == Code::Sampler) load(__hb_engine_begin, __hb_sampler_end, __hb_sampler_load);
  if (physical) loadPhysicalKernel(PhysicalExciter::Strike);
  else { __dsb(); __isb(); }
#endif
}
void loadPhysicalKernel(PhysicalExciter exciter) {
  assert(enabled && physical && unsigned(exciter) < kPhysicalExciters);
#ifndef HEXBOARD_HOST_TEST
  static unsigned char* const loads[kPhysicalExciters] = {__hb_strike_load, __hb_sample_load, __hb_clean_load, __hb_natural_load};
  static unsigned char* const ends[kPhysicalExciters] = {__hb_strike_end, __hb_sample_end, __hb_clean_end, __hb_natural_end};
  std::memcpy(__hb_kernel_begin, loads[unsigned(exciter)], size_t(ends[unsigned(exciter)]-__hb_kernel_begin));
  kernelBytes = size_t(ends[unsigned(exciter)]-__hb_kernel_begin);
  __dsb(); __isb();
#endif
}
void end() {
  assert(!allocations); // Everything must be released before the region is reused.
  if (enabled) std::memset(arena(), 0, capacity());
  enabled = physical = false; used = 0;
  pool = nullptr; poolBytes = fixedBytes = loadedCode = kernelBytes = 0;
}
bool physicalOwned() { return enabled && physical; }
void* allocate(size_t bytes) {
  if (!enabled || poolBytes < sizeof(Block) || !bytes || bytes > std::numeric_limits<size_t>::max() - alignment + 1) return nullptr;
  bytes = (bytes + alignment - 1) & ~(alignment - 1);
  if (bytes > poolBytes - sizeof(Block)) return nullptr;
  for (auto* b = first(); b; b = next(b)) {
    if (!b->free || b->bytes < bytes) continue;
    if (b->bytes >= bytes + sizeof(Block) + alignment) {
      const size_t remainder = b->bytes - bytes - sizeof(Block);
      b->bytes = bytes;
      new (reinterpret_cast<unsigned char*>(b) + sizeof(Block) + bytes) Block{remainder, true};
    }
    b->free = false; used += b->bytes + sizeof(Block); ++allocations;
    return reinterpret_cast<unsigned char*>(b) + sizeof(Block);
  }
  return nullptr; // Platform allocator falls back to the remaining SRAM heap.
}
bool owns(const void* ptr) {
  const auto address = reinterpret_cast<uintptr_t>(ptr);
  return enabled && address >= reinterpret_cast<uintptr_t>(pool) + sizeof(Block) && address < reinterpret_cast<uintptr_t>(pool + poolBytes);
}
size_t allocationSize(const void* ptr) {
  assert(owns(ptr));
  return (reinterpret_cast<const Block*>(ptr) - 1)->bytes;
}
void release(void* ptr) {
  assert(owns(ptr));
  auto* b = reinterpret_cast<Block*>(ptr) - 1;
  assert(!b->free);
  b->free = true; used -= b->bytes + sizeof(Block); --allocations;
  // Coalesce both directions. Only preparation/teardown calls this code.
  for (auto* at = first(); at;) {
    auto* following = next(at);
    if (following && at->free && following->free) at->bytes += sizeof(Block) + following->bytes;
    else at = following;
  }
}
size_t usedBytes() { return enabled ? fixedBytes + used : 0; }
size_t allocationCount() { return allocations; }
size_t capacity() {
#ifdef HEXBOARD_HOST_TEST
  return kStorageBytes;
#else
  return size_t(__hb_engine_end - __hb_engine_begin);
#endif
}
size_t codeBytes() { return enabled ? loadedCode + kernelBytes : 0; }
size_t systemHeapReservation() {
#ifdef HEXBOARD_HOST_TEST
  return kBytes;
#else
  return size_t(::end - __bss_end__);
#endif
}
}
