#pragma once
#include <cstddef>
#include <cstdint>
#include <new>
#include <type_traits>

// One fixed-address SRAM workspace. Physical hot paths use compile-time
// offsets, not an arena pointer or virtual dispatch. Other engines use these
// same bytes through SynthMemory. All ownership changes are core-0-only,
// while output is stopped and both render jobs have completed.
namespace EngineMemory {
// Linked RP2350 sizes rounded to 16 bytes; construct() rejects growth until
// these slices are deliberately resized. Slice padding stays bounded.
constexpr size_t kPhysicalBytes = 22000, kModulationBytes = 10432;
constexpr size_t kSampleBytes = 64, kEffectsBytes = 6912;
constexpr size_t kModulationOffset = kPhysicalBytes;
constexpr size_t kSampleOffset = kModulationOffset + kModulationBytes;
constexpr size_t kEffectsOffset = kSampleOffset + kSampleBytes;
constexpr size_t kBytes = kEffectsOffset + kEffectsBytes;
#ifdef HEXBOARD_HOST_TEST
constexpr size_t kStorageBytes = kBytes + 4096; // Simulate the reusable gap.
#else
constexpr size_t kStorageBytes = kBytes;
#endif
alignas(std::max_align_t) extern unsigned char storage[kStorageBytes];
template<class T, size_t Offset> inline T& view() {
  static_assert(Offset % alignof(T) == 0 && Offset + sizeof(T) <= kBytes);
  return *reinterpret_cast<T*>(storage + Offset);
}
template<class T, size_t Offset, size_t Capacity> void construct() {
  static_assert(sizeof(T) <= Capacity && std::is_trivially_destructible<T>::value);
  new (storage + Offset) T{};
}
// Code copied into the reusable region for the selected engine; only that
// engine's code is resident. Physical: the rack, its common code, one exciter
// kernel and its fixed data. Wavetable: the rack and its own image. Sampler:
// its own image. The rest of the region is that engine's allocator pool.
enum class Code : uint8_t { None, Physical, Wavetable, Sampler };
// Physical kernel images: one per exciter, so only the selected
// exciter's per-sample code occupies the kernel slot. Bow images omit the pin
// and sample paths, which never run while bowing.
enum class PhysicalExciter : uint8_t { Strike, Sample, CleanBow, NaturalBow };
constexpr unsigned kPhysicalExciters = 4;
void begin(Code code = Code::None); // Physical starts with the Strike image.
// Replace the Physical kernel image. Core 0 only, between render jobs, with
// no voice sounding: every kernel image executes at the same SRAM address.
void loadPhysicalKernel(PhysicalExciter exciter);
void end();
bool physicalOwned();
void* allocate(size_t bytes);
bool owns(const void* ptr);
size_t allocationSize(const void* ptr);
void release(void* ptr);
size_t usedBytes();
size_t allocationCount();
size_t capacity();
size_t codeBytes(); // Engine code copied in for the selected engine.
size_t systemHeapReservation();
}
