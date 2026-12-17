#pragma once
#include <algorithm>
#include <cmath>
namespace WavetablePitch {
inline float bipolar(float value){return std::clamp((value*65535.f-32768.f)/32767.f,-1.f,1.f);}
// A ratio of the base pitch, a +-2 octave offset and a +-1 semitone fine
// offset, in log2 Hz. Ratios and cents sound the same in every tuning.
inline float logPitch(float base,float amount,unsigned numerator,unsigned denominator,float fine=.50000763f){
 const float ratio=numerator!=denominator?std::log2(float(numerator)/denominator):0.f;
 return std::clamp(base+ratio+2.f*bipolar(amount)+bipolar(fine)/12.f,-2.f,14.1357093f);
}
inline float beatHz(float value){return value*value*8.f;}
}
