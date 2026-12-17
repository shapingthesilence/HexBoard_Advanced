#pragma once
#include <algorithm>
#include <cmath>
namespace StringDriveLevel {
// Measured 203 ms note window; control-time interpolation only. Transfers
// extend above 75% Drive. Bound compensation to +26 dB at the maximum.
constexpr float gains[3][3][2][4]={
  {
    {{1.0000000f, 1.1326703f, 1.4419095f, 2.3426289f}, {1.0000000f, 1.1968246f, 1.6897910f, 3.2145116f}},
    {{1.0000000f, 1.4188909f, 2.0945344f, 3.7536174f}, {1.0000000f, 1.6775018f, 2.8406420f, 6.3062328f}},
    {{1.0000000f, 2.6836415f, 4.7347821f, 9.3734615f}, {1.0000000f, 3.6531289f, 7.1907634f, 16.0000000f}}
  },
  {
    {{1.0000000f, 1.1276323f, 1.3889400f, 1.8835190f}, {1.0000000f, 1.1955273f, 1.6678155f, 2.7553102f}},
    {{1.0000000f, 1.3695188f, 1.6987110f, 2.0343305f}, {1.0000000f, 1.6597035f, 2.4772081f, 3.5677959f}},
    {{1.0000000f, 2.0925483f, 2.4028574f, 2.6264794f}, {1.0000000f, 3.0653989f, 3.9338247f, 4.9023577f}}
  },
  {
    {{1.0000000f, 1.2312536f, 1.5792468f, 2.4976610f}, {1.0000000f, 1.3455939f, 2.0155404f, 3.1760330f}},
    {{1.0000000f, 1.5352461f, 1.8320634f, 3.1129740f}, {1.0000000f, 1.9884721f, 2.8403934f, 4.3782948f}},
    {{1.0000000f, 2.2820912f, 2.4782208f, 7.2389404f}, {1.0000000f, 3.5443369f, 4.1514040f, 5.6408558f}}
  }
};
inline float extendedScale(float drive){const float wet=drive*drive;return 1-.2f*std::clamp((wet-.5625f)/.4375f,0.f,1.f);}
inline float bow(float drive,unsigned character) {
  constexpr float gain[3][4]={{1,1.695888f,2.644696f,4.148679f},{1,1.676426f,2.298891f,2.553237f},{1,2.036549f,2.461724f,2.601869f}};
  const unsigned i=drive<.25f?0:drive<.5f?1:2;
  const float f=i==0?drive*4:i==1?(drive-.25f)*4:(drive-.5f)*2;
  return (gain[character][i]+f*(gain[character][i+1]-gain[character][i]))/extendedScale(drive);
}
inline float resolve(unsigned character,float frequency,float velocity,float drive) {
  const float pitch=std::clamp(std::log2(frequency/55.f),0.f,5.f);
  const unsigned lo=pitch<2?0:1;
  const float fp=lo==0?pitch*.5f:(pitch-2)/3;
  const float fv=std::clamp((velocity-64.f/127)/(1-64.f/127),0.f,1.f);
  const unsigned di=drive<.25f?0:drive<.5f?1:2;
  const float fd=di==0?drive*4:di==1?(drive-.25f)*4:(drive-.5f)*2;
  const auto at=[&](unsigned p,unsigned v){return gains[character][p][v][di]+fd*(gains[character][p][v][di+1]-gains[character][p][v][di]);};
  const float a=at(lo,0)+fv*(at(lo,1)-at(lo,0)),b=at(lo+1,0)+fv*(at(lo+1,1)-at(lo+1,0));
  const float extension=std::clamp((drive-.75f)*4,0.f,1.f);
  const float foldTrim=character==2?1-.319f*extension*(lo?fp:0.f)*(1-fv):1;
  return std::clamp((a+fp*(b-a))*foldTrim/extendedScale(drive),1.f,20.f);
}
}
