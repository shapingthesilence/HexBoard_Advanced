#pragma once
#include <atomic>
#include <cassert>
#ifdef HEXBOARD_HOST_TEST
#include <thread>
#else
#include <hardware/sync.h>
#endif

// One audio job at a time. Core 0 publishes the selected engine's task and
// immutable block configuration; core 1 never reads the engine router while
// idle. Completion publishes private voice/buffer writes before mixing or
// teardown. The task has returned from replaceable engine code before finish.
namespace SynthRender {
class Job {
  std::atomic<unsigned> state{0};
  void (*task)() = nullptr;
 public:
  bool idle() const { return state.load(std::memory_order_acquire) == 0; }
  void start(void (*work)()) {
    assert(idle() && work);
    task = work;
    state.store(1, std::memory_order_release);
#ifndef HEXBOARD_HOST_TEST
    __sev();
#endif
  }
  void worker() {
    if (state.load(std::memory_order_acquire) != 1) {
#ifndef HEXBOARD_HOST_TEST
      __wfe();
#endif
      return;
    }
    task();
    state.store(2, std::memory_order_release);
#ifndef HEXBOARD_HOST_TEST
    __sev();
#endif
  }
  void join() {
    while (state.load(std::memory_order_acquire) != 2) {
#ifdef HEXBOARD_HOST_TEST
      std::this_thread::yield();
#else
      __wfe();
#endif
    }
    state.store(0, std::memory_order_release);
  }
};
inline Job job
#ifndef HEXBOARD_HOST_TEST
  __attribute__((section(".scratch_x.hb_render_job")))
#endif
;
}
