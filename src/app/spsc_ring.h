#pragma once
#include <atomic>
#include <stdint.h>
#include <stddef.h>

// One producer and one consumer, with whole-batch publication. Neither side
// writes the other's index; IRQ preemption cannot expose a partial MIDI message.
template<class T, unsigned N> class SpscRing {
  static_assert(N && !(N&(N-1)),"ring capacity must be a power of two");
 public:
  unsigned available() const { return N-(write_.load(std::memory_order_acquire)-read_.load(std::memory_order_acquire)); }
  __attribute__((always_inline)) bool push(const T& v) { return push(&v,1); }
  __attribute__((always_inline)) bool push(const T* v,unsigned n) {
    const uint32_t w=write_.load(std::memory_order_relaxed);
    if(n>N-(w-read_.load(std::memory_order_acquire))) return false;
    for(unsigned i=0;i<n;++i) data_[(w+i)&(N-1)]=v[i];
    write_.store(w+n,std::memory_order_release); return true;
  }
  __attribute__((always_inline)) bool pop(T& v) {
    const uint32_t r=read_.load(std::memory_order_relaxed);
    if(r==write_.load(std::memory_order_acquire)) return false;
    v=data_[r&(N-1)];read_.store(r+1,std::memory_order_release);return true;
  }
 private:
  T data_[N]={};
  std::atomic<uint32_t> read_{0},write_{0};
};
