#pragma once
#include <stdint.h>

// Choosing one of six directions on a hexagon: the quick menu and the sound
// editor's parts. The choice follows a low-passed copy of the stick, so a brief
// excursion toward a neighbour (a wobble near the rim, the thumb sliding as it
// lets go, one arrow key released a moment before the other in Sync's Manual)
// does not change it. Reaching the half-travel ring and returning to centre
// still read the stick itself, so pushes stay immediate. Pure and integer-only.
namespace HexChoice {
constexpr uint32_t kSmoothingMs=100;   // One-pole time constant.
constexpr int32_t kRadius=1024;        // Half travel: inside it the last choice holds.
// Clockwise from up. Dot products avoid floating point and angle boundaries.
constexpr int16_t kDx[6]={0,887,887,0,-887,-887};
constexpr int16_t kDy[6]={-1024,-512,512,1024,512,-512};
inline int8_t nearest(int32_t x,int32_t y){
  int64_t best=INT64_MIN;int8_t sector=0;
  for(int8_t i=0;i<6;++i){const int64_t score=int64_t(x)*kDx[i]+int64_t(y)*kDy[i];if(score>best){best=score;sector=i;}}
  return sector;
}
class Filter {
 public:
  // Back to centre, as on entering a hexagon.
  void reset(){x_=y_=0;at_=0;started_=false;}
  // Follows the stick (around centre, +-2047). Input arrives every 5-10 ms;
  // a longer gap counts as at most 200 ms.
  void update(int32_t x,int32_t y,uint32_t now){
    uint32_t dt=started_?now-at_:10;at_=now;started_=true;
    if(dt>200)dt=200;
    const int64_t w=(int64_t(dt)<<16)/int64_t(dt+kSmoothingMs);
    x_+=int32_t(((int64_t(x)*256-x_)*w)>>16);
    y_+=int32_t(((int64_t(y)*256-y_)*w)>>16);
  }
  int8_t sector()const{return nearest(x_,y_);}
 private:
  int32_t x_=0,y_=0;   // Q8.
  uint32_t at_=0;
  bool started_=false;
};
}
