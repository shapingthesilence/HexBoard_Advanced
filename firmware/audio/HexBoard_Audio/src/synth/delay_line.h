#pragma once
#include "fixed_sample.h"
// A delay line whose samples follow it in one allocation. write is where the
// next sample goes; delay is how far behind it the tap reads.
namespace SynthDelay {
struct Line {
  Fixed::Sample* samples;
  int len, delay, write;
};
}
