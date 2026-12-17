#pragma once
#include <cstdint>
namespace RenderQuality {
// Control-time policy only. A half-second hold prevents voice-count flutter
// from repeatedly changing interpolation quality. Audio-rate feedback remains.
struct State {
 unsigned tier=0,hold=0,hotBlocks=0;
 void update(unsigned voices,bool sampleRack,unsigned previousUs) {
  const unsigned wanted=sampleRack&&(voices>=7||(voices>=5&&previousUs>=2500))?1:0;
  if(wanted){tier=1;hold=172;}
  else if(hold)--hold;
  else tier=0;
  hotBlocks=tier&&voices>=8&&previousUs>=2750?hotBlocks+1:0;
 }
 unsigned interval(bool releaseTail)const{return tier?(releaseTail?4:2):1;}
 bool shedTail()const{return hotBlocks>=8;}
};
}
