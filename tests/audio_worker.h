#pragma once
#include <atomic>
#include <thread>
// Run the same second-worker scheduling as firmware, including across failed
// preparation, panic and engine teardown. Destruction joins the host thread.
class AudioWorker {
  std::atomic<bool> running{true};
  std::thread thread;
 public:
  explicit AudioWorker(void (*work)()) : thread([this,work]{while(running.load(std::memory_order_relaxed))work();}) {}
  ~AudioWorker(){running.store(false,std::memory_order_relaxed);thread.join();}
};
