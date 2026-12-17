#pragma once
#include <algorithm>
#include <cmath>
#include <cstring>
#include <stdint.h>
namespace SynthLimiter {
// Speaker drive shared by every engine's output: the gain rises with the
// rocker volume while the speaker is the live output, into the same ceiling.
// Cache the dB conversion at control rate; smooth only while moving.
constexpr float kSpeakerDriveDb=8.f;  // At the top volume step; none at zero.
constexpr float speakerDriveDb(unsigned step,unsigned steps=16){return kSpeakerDriveDb*float(step<steps?step:steps)/float(steps);}
static_assert(speakerDriveDb(0)==0&&speakerDriveDb(8)==4&&speakerDriveDb(16)==8&&speakerDriveDb(40)==8,"Speaker drive");
struct InputGain {
  float current=1,target=1;
  bool set(float db){if(!(db>=0&&db<=12))return false;target=powf(10.f,db*.05f);return true;}
  float ceiling()const{return std::max(current,target);}
  float next(){if(current!=target){current+=(target-current)*.002f;if(fabsf(current-target)<.0001f)current=target;}return current;}
};
inline InputGain inputGain;

// Output meter for Sync: the loudest output and the lowest limiter gain since
// the last reading. Every engine's limiter notes them once per block and the
// link reads them for each reply, so it costs no extra transfer. Both are kept
// as float bit patterns: non-negative floats order the same as their bits, so
// the extremes need only integer compares and the link interrupt never touches
// the FPU. A write that lands between the read and the clear is lost, which
// only delays that peak by a block.
struct Meter {
  static constexpr uint32_t kUnity=0x3f800000u;  // 1.0f
  volatile uint32_t peak=0,gain=kUnity;
  static uint32_t bits(float value){uint32_t b;memcpy(&b,&value,sizeof(b));return b;}
  void note(float level,float limiter){
    const uint32_t p=bits(level),g=bits(limiter);
    if(p>peak)peak=p;
    if(g<gain)gain=g;
  }
  // The top half of each float (sign, exponent, seven bits of mantissa: steps
  // under 0.1 dB). Low word: peak. High word: limiter gain.
  __attribute__((always_inline)) uint32_t take(){const uint32_t word=(gain&0xffff0000u)|(peak>>16);peak=0;gain=kUnity;return word;}
};
inline Meter meter;

// Stereo linked peak safety; callers supply current or lookahead block peaks.
// A 250 ms recovery avoids obvious gain breathing between successive attacks.
struct State {
  float gain = 1, minimumGain = 1, peak = 0;
  uint32_t limitedBlocks = 0;
  void clear() { *this = {}; }
  float predict(float blockPeak) {
    peak = std::max(peak, blockPeak);
    // Leave margin below full scale for the rack's fixed-point rounding.
    const float safe = blockPeak > .84f ? .84f / blockPeak : 1;
    if (safe < 1) ++limitedBlocks;
    minimumGain = std::min(minimumGain, safe);
    return safe;
  }
  float begin(float blockPeak) { const float safe=predict(blockPeak);gain=std::min(gain,safe);return safe; }
  float next(float safe) {
    gain = std::min(safe, gain + (1 - gain) * .000090699f);
    return gain;
  }
};
// One block of lookahead shared by every engine's output. Chord attacks lower
// gain across the delayed block before they emerge: no instantaneous gain jump
// on a sounding chord. Predict both the incoming and delayed block at the
// largest drive reached during this ramp, so raising drive while the next block
// is silent still protects the louder block already waiting.
template<unsigned Frames> struct Lookahead {
  State limiter; float pending[Frames*2]={}; float pendingPeak=0;
  void clear(){std::fill_n(pending,Frames*2,0.f);pendingPeak=0;limiter.gain=1;}
  // read(n,c) supplies the incoming block; emit(n,c,value) receives the
  // limited previous block. read for a sample happens before its emit.
  template<class Read,class Emit> void process(unsigned frames,Read read,Emit emit){
    float peak=0;for(unsigned n=0;n<frames;++n)for(unsigned c=0;c<2;++c)peak=std::max(peak,std::fabs(read(n,c)));
    const float target=limiter.predict(std::max(peak,pendingPeak)*inputGain.ceiling()),start=limiter.gain;
    const bool attack=target<start;const float step=(target-start)/frames;
    for(unsigned n=0;n<frames;++n){
      if(attack)limiter.gain=start+step*(n+1);else limiter.next(target);
      const float gain=limiter.gain*inputGain.next();
      for(unsigned c=0;c<2;++c){const float in=read(n,c);emit(n,c,pending[n*2+c]*gain);pending[n*2+c]=in;}
    }
    // The block just sent was the pending one, at about this gain.
    meter.note(pendingPeak*limiter.gain*inputGain.current,limiter.gain);
    pendingPeak=peak;
  }
};
// Float sample to a signed 24-bit DAC payload, left-aligned in an I2S word.
inline int32_t wide(float value){return int32_t(std::clamp(value,-.999999f,.999999f)*8388607)*256;}

}
