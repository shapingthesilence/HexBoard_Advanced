#pragma once
#include <stdint.h>
// Core-0 post-mix click, independent of the selected engine and held voices.
// Every engine's limiter holds music under kMusicCeiling, so a click loud
// enough to hear over a loud patch cannot simply be added: while it sounds the
// music is lowered just enough for the sum to stay inside full scale.
struct MetronomeClick {
 static constexpr unsigned kLength=1323,kAttack=22,kHold=353;  // 30 ms; 0.5 ms rise; full level to 8 ms.
 static constexpr float kPeak=.8f;           // Full-scale fraction at velocity 127.
 static constexpr float kMusicCeiling=.84f;  // SynthLimiter::State's ceiling.
 static constexpr float kHeadroom=.98f;       // The sum stays this far under full scale.
 unsigned left=0,phase=0,frequency=1200;float amplitude=0;
 // Beat identity controls pitch independently of gain at every click level.
 void start(unsigned velocity,bool accent){left=kLength;phase=0;amplitude=kPeak*float(velocity<127?velocity:127)/127.f;frequency=accent?1800:1200;}
 // One sample as a fraction of full scale, and the gain the music needs under it.
 float next(float& musicGain){
  musicGain=1;if(!left)return 0;
  phase+=frequency;if(phase>=44100)phase-=44100;
  // A triangle doubled and clipped: square-like loudness without its harshness.
  float wave=float(int(phase<22050?phase:44100-phase))*(4.f/22050)-2;
  wave=wave>1?1:wave<-1?-1:wave;
  const unsigned elapsed=kLength-left;
  const float envelope=amplitude*(elapsed<kAttack?float(elapsed+1)/kAttack:elapsed<kHold?1.f:float(left)/(kLength-kHold));
  const float room=(kHeadroom-envelope)*(1/kMusicCeiling);
  if(room<1)musicGain=room;
  --left;return wave*envelope;
 }
 int32_t next(){float unused;return int32_t(next(unused)*2147483647.f);}
 void mix(int32_t& l,int32_t& r){
  float gain;const int32_t click=int32_t(next(gain)*2147483647.f);
  if(gain<1){l=int32_t(float(l)*gain);r=int32_t(float(r)*gain);}
  l=add(l,click);r=add(r,click);
 }
 static int32_t add(int32_t value,int32_t click){const int64_t sum=int64_t(value)+click;return sum>2147483647?2147483647:sum< -2147483647? -2147483647:int32_t(sum);}
};
