#pragma once
#include <algorithm>
#include <cmath>
#include <cstdint>
namespace VolumeSteps {
struct Coefficients {
  unsigned length;float increment,coefficient;bool bypass;float targets[16];
  Coefficients(const uint16_t* levels,unsigned count,float rate,float depth,float smooth):
    length(std::clamp(count,1u,16u)),increment(rate/44100),
    coefficient(1/(44.1f+2646*smooth*smooth)),bypass(depth==0){
    for(unsigned i=0;i<length;++i)targets[i]=1-depth+depth*levels[i]/65535.f;
  }
};
struct State {
  unsigned index=0;float phase=0,gain=1;
  void clear(){*this={};}
  float next(const Coefficients& c){
    if(index>=c.length)index=0;
    // 1..61 ms edge slew. No boost; depth zero is exact unity.
    gain+=c.coefficient*(c.targets[index]-gain);
    phase+=c.increment;if(phase>=1){phase-=1;if(++index>=c.length)index=0;}
    return c.bypass?1:gain;
  }
  float next(const uint16_t* levels,unsigned length,float rate,float depth,float smooth){
    return next(Coefficients(levels,length,rate,depth,smooth));
  }
};
}
