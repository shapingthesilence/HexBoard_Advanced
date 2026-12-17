#include "../src/app/scheduler_policy.h"
#include "../src/app/spsc_ring.h"
#include <cassert>
#include <thread>
#include <iostream>
int main() {
  Scheduling::Job j[]={{"input",1000,100},{"display",33000,100}};
  j[0].next=0xfffffff0;j[1].next=5;
  assert(Scheduling::select(j,2,0xffffffe0)==-1);
  assert(Scheduling::select(j,2,10)==0); // Timer rollover and overdue input.
  j[0].complete(10,90);assert(j[0].next==1010);
  assert(Scheduling::select(j,2,10)==1);
  j[1].complete(1000000,150);
  assert(j[1].next==1033000 && j[1].overruns==1); // No replay/catch-up storm.
  j[0].complete(5000,50);j[0].revisit(5100,5980);assert(j[0].next==5980); // Booked completion.
  j[0].revisit(5100,5100);assert(j[0].next==5100);                       // Already drained.
  j[0].complete(5000,50);j[0].revisit(5100,8000);assert(j[0].next==6000); // Stalled estimate.
  j[0].revisit(5100,5099);assert(j[0].next==6000);                       // Past time.
  j[0].complete(0xfffffe00,50);j[0].revisit(0xffffff00,0x200);assert(j[0].next==0x200); // Rollover.
  SpscRing<unsigned,8> small;
  unsigned data[]={1,2,3,4,5,6};assert(small.push(data,6));
  assert(!small.push(data,3));unsigned v;
  for(unsigned i=1;i<=6;++i){assert(small.pop(v));assert(v==i);}
  assert(!small.pop(v)); // Failed batch left no partial message.
  SpscRing<unsigned,256> ring;
  std::thread producer([&]{for(unsigned i=0;i<100000;++i)while(!ring.push(i))std::this_thread::yield();});
  for(unsigned i=0;i<100000;++i){while(!ring.pop(v))std::this_thread::yield();assert(v==i);}
  producer.join();assert(ring.available()==256);
  std::cout<<"Scheduling rollover/fairness and atomic SPSC batches passed\n";
}
