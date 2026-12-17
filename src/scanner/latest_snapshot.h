#pragma once

#include <atomic>
#include <stdint.h>

// Single producer, single consumer; neither side may be called reentrantly.
// Three slots have exclusive writer, reader and exchange ownership. Publishing
// replaces unread snapshots, but can never overwrite the reader's owned slot.
// Keep index operations inline so scanner callers remain in RAM during flash IO.
template <typename T>
class LatestSnapshot {
public:
  __attribute__((always_inline)) inline T& writable() { return slots_[writer_]; }

  __attribute__((always_inline)) inline void publish() {
    writer_ = middle_.exchange(writer_ | kDirty, std::memory_order_acq_rel) & kIndex;
  }

  __attribute__((always_inline)) inline bool acquireLatest() {
    if ((middle_.load(std::memory_order_acquire) & kDirty) == 0u) {
      return false;
    }
    reader_ = middle_.exchange(reader_, std::memory_order_acq_rel) & kIndex;
    readable_ = true;
    return true;
  }

  __attribute__((always_inline)) inline bool hasValue() const { return readable_; }
  __attribute__((always_inline)) inline const T& readable() const { return slots_[reader_]; }

private:
  static constexpr uint32_t kDirty = 4u;
  static constexpr uint32_t kIndex = 3u;
  T slots_[3] = {};
  std::atomic<uint32_t> middle_{2u};
  uint32_t writer_ = 0u;  // Producer only.
  uint32_t reader_ = 1u;  // Consumer only.
  bool readable_ = false;  // Consumer only.
};
