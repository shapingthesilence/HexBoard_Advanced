#pragma once
#include <cmath>
namespace SynthSaturation {
inline float softClip(float driven,float compensation){
 return driven/(1+std::abs(driven))*compensation;
}
}
