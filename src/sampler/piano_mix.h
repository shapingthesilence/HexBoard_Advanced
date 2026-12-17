#pragma once
#include <array>
#include <cmath>
#include <cstdint>

namespace Sampler {
enum PianoMixChannel : unsigned { KeyReturnLevel, PedalLevel, StringReleaseLevel, SympatheticLevel, kPianoMixChannels };
using PianoMix = std::array<uint8_t,kPianoMixChannels>;
// Zero mutes. Words 1–121 span -48 to +12 dB in half-dB steps.
constexpr PianoMix kDefaultPianoMix={57,53,97,97};
constexpr unsigned kMaxPianoMixWord=121;
constexpr uint32_t kHasPianoMix=0x80000000u;
// Only sympathetic resonance has the extra +16 to +36 dB audition range.
constexpr unsigned kMaxSympatheticWord=127;
inline unsigned pianoMixMaximum(unsigned channel){return channel==SympatheticLevel?kMaxSympatheticWord:kMaxPianoMixWord;}
inline float pianoMixGain(unsigned word){
  if(!word)return 0;
  const float halfDb=word<=kMaxPianoMixWord?float(word)-97:24.f+8.f*(word-kMaxPianoMixWord);
  return std::exp2(halfDb*.0830482024f);
}
inline float keyReturnImpact(uint8_t velocity,uint16_t pedal){
  const float speed=velocity*(1.f/127);
  // The action still returns with the pedal down. Removing the damper load
  // from this transient leaves a slightly softer mechanical return.
  return (.16f+.84f*speed*speed)*(1-pedal*(.35f/65535));
}
inline bool decodePianoMix(uint32_t descriptor,PianoMix& mix){
  mix=kDefaultPianoMix;
  if(!(descriptor&kHasPianoMix))return descriptor<=1;
  if(descriptor&0x60000000u)return false;
  for(unsigned i=0;i<mix.size();++i){
    mix[i]=uint8_t((descriptor>>(1+7*i))&127);
    if(mix[i]>pianoMixMaximum(i))return false;
  }
  return true;
}
inline uint32_t encodePianoMix(bool streaming,const PianoMix& mix){
  if(mix==kDefaultPianoMix)return streaming;
  uint32_t descriptor=kHasPianoMix|uint32_t(streaming);
  for(unsigned i=0;i<mix.size();++i)descriptor|=uint32_t(mix[i])<<(1+7*i);
  return descriptor;
}
}
