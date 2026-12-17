#pragma once
#include <cstdint>
// Bounded audio-slot selection. Physical keys down and pedal-held notes are
// distinct states. Pedal-first replacement is provisional pending playing tests.
namespace SynthVoices {
enum State : unsigned { Free, Releasing, Sustained, Held };
struct Candidate { State state; uint32_t age; float level=0; };
template<class Read> int choose(unsigned count,Read read,State minimum=Free,State maximum=Held){
  int selected=-1;Candidate best{Held,0,0};
  for(unsigned i=0;i<count;++i){const auto next=read(i);
    if(next.state<minimum||next.state>maximum)continue;
    if(next.state==Free)return int(i);
    if(selected<0||next.state<best.state||
       (next.state==best.state&&(next.state==Releasing&&next.level!=best.level?next.level<best.level:int32_t(next.age-best.age)<0))){selected=int(i);best=next;}
  }
  return selected;
}
}
