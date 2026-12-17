#pragma once
#include <stdint.h>
#include <stddef.h>
namespace Scheduling {
// Signed differences remain wrap-safe for periods shorter than 2^31 us.
struct Job {
  const char* name;
  uint32_t period, budget;
  void (*run)()=nullptr;
  uint32_t next=0;
  uint32_t calls=0, maximum=0, overruns=0, late=0;
  uint64_t total=0;
  void complete(uint32_t now,uint32_t elapsed) {
    ++calls; total+=elapsed;
    if(elapsed>maximum) maximum=elapsed;
    if(elapsed>budget) ++overruns;
    const uint32_t age=now-next;
    if(int32_t(age)>=0 && age>late) late=age;
    // Skip missed periodic work: never spend CPU replaying stale visual frames.
    next=now+period;
  }
  // A job may book its next visit for a known completion, such as a DMA
  // drain. Anything past now or beyond two periods keeps the periodic visit.
  void revisit(uint32_t now,uint32_t at) {
    const uint32_t wait=at-now;
    if(int32_t(wait)>=0 && wait<=2*period) next=at;
  }
};
inline int select(const Job* jobs,size_t n,uint32_t now) {
  int chosen=-1; int32_t oldest=-1;
  for(size_t i=0;i<n;++i) {
    int32_t age=now-jobs[i].next;
    if(age>=0 && (chosen<0 || age>oldest)) { chosen=int(i);oldest=age; }
  }
  return chosen;
}
}
