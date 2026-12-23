#pragma once
#include <algorithm>
#include <cmath>
#include <cstdint>

// What a modulation connection is and how it reads its source, shared by
// Wavetable's routes, Physical Strings' depths, the FX rack and the on-board
// editor (Sync mirrors it in synth/modulation.ts). Each keeps its own table of
// connections; none has its own idea of a source, a range or a curve. The rack
// runs once for every note, so it is given only the global sources.
namespace Modulation {
// Public source ids, as Wavetable's routes store them. 11 marks an unused
// route in every stored sound.
enum Source : uint8_t { Velocity, Pressure, ReleaseVelocity, TiltX, TiltY, Envelope1, Lfo1, Envelope2, Lfo2, Joystick, Pedal, SourceCount, Spring, KeyTracking, SourceEnd };
// Physical Strings and the rack number their sources in the order they gained
// them: one nibble each, so the render reads no table from flash.
// Released connection table width. Key tracking is appended separately.
constexpr unsigned kPhysicalSources=12,kPhysicalKey=kPhysicalSources;
constexpr Source fromPhysical(unsigned id){return Source(0xd87ca96543210ull>>(4*id)&15);}
static_assert(fromPhysical(6)==Lfo1&&fromPhysical(7)==Joystick&&fromPhysical(8)==Pedal&&fromPhysical(9)==Spring&&fromPhysical(10)==Envelope2&&fromPhysical(11)==Lfo2&&fromPhysical(12)==KeyTracking,"Physical source order");

// Which way a connection reads its source. SourceRange is the source as it
// comes: an LFO follows its own switch, velocity rises from nothing. The other
// two are chosen per connection, so one LFO can swing one control both ways
// and only raise another.
enum Range : uint8_t { SourceRange, Bipolar, Unipolar, RangeCount };
// Sources a connection may give a range. Tilt has its own setting for the
// whole sound; tilt, the joystick and Mod Spring rest at zero, where a plain
// conversion would hold the control half way up.
constexpr bool ranged(unsigned source){return (source<SourceCount&&source!=TiltX&&source!=TiltY&&source!=Joystick)||source==KeyTracking;}
constexpr int lfoBank(unsigned source){return source==Lfo1?0:source==Lfo2?1:-1;}

// A stored connection: its signed Q16 depth plus its range above the depth's
// bits. With SourceRange the word is the depth alone, as every sound stored
// before ranges holds it, and zero is always "no connection".
constexpr int32_t kDepthLimit=65536,kRangeStep=1<<18;
constexpr unsigned wordRange(int32_t word){return unsigned(word+(kRangeStep>>1))>>18;}
constexpr int32_t wordDepth(int32_t word){return word-int32_t(wordRange(word))*kRangeStep;}
constexpr int32_t depthWord(int32_t depth,unsigned range){return depth?depth+int32_t(range)*kRangeStep:0;}
constexpr int32_t kWordLimit=(RangeCount-1)*kRangeStep+kDepthLimit;
constexpr bool validWord(int32_t word,unsigned source){
  if(word<-kDepthLimit||word>kWordLimit)return false;
  const int32_t depth=wordDepth(word);
  return depth>=-kDepthLimit&&depth<=kDepthLimit&&(!wordRange(word)||(depth&&ranged(source)));
}
// The transports carry a word biased by kDepthLimit, in 21 bits.
static_assert(wordDepth(-kDepthLimit)==-kDepthLimit&&!wordRange(-kDepthLimit)&&wordDepth(depthWord(-kDepthLimit,Unipolar))==-kDepthLimit&&
              wordRange(depthWord(kDepthLimit,Bipolar))==Bipolar&&kWordLimit+kDepthLimit<(1<<21),"Depth words");

// The sources one voice, or the rack, reads this block.
struct Sources {
  float value[SourceEnd]={0,0,0,0,0,0,0,0,0,0,1};  // No pedal leaves Expression full.
  // Each LFO's delay and fade, 0..1 (Modulators::State::level): what its
  // unipolar reading rises with, so a faded LFO starts at the knob's setting.
  float level[2]={1,1};
  bool unipolar[2]={};  // Each LFO's own switch.
};
// An LFO in the range asked for, whichever way its switch points. Its value
// and level pass through the same smoothing, so this is exact.
inline float lfoIn(const Sources& in,unsigned bank,unsigned source,unsigned range){
  const float v=in.value[source];
  if((range==Unipolar)==in.unipolar[bank])return v;
  return range==Unipolar?.5f*(in.level[bank]+v):2.f*v-in.level[bank];
}
// Curve n, or the source as it is for 0: a bipolar source keeps its sign and
// the curve shapes its size.
template<class Curve> inline float curvedSource(unsigned curve,float source,Curve curveOf){
  if(!curve)return source;
  const float y=curveOf(curve,std::min(std::abs(source),1.f));return source<0?-y:y;
}
// What a connection reads: its source in its range, through its curve. A curve
// shapes velocity, pressure and the like before they are centred, so it can
// move the touch that leaves the control where it is.
template<class Curve> inline __attribute__((always_inline)) float read(const Sources& in,unsigned source,unsigned range,unsigned curve,Curve curveOf){
  const int bank=range?lfoBank(source):-1;
  const float y=curvedSource(curve,bank>=0?lfoIn(in,unsigned(bank),source,range):in.value[source],curveOf);
  return range==Bipolar&&bank<0?2.f*y-1.f:y;
}
inline __attribute__((always_inline)) float read(const Sources& in,unsigned source,unsigned range=SourceRange){
  return read(in,source,range,0,[](unsigned,float x){return x;});
}

// Engines that keep a word for every destination and source pair: one row of
// words, a column per source in the owner's order. used has a bit for each
// nonzero word, so only the connections in use are visited.
template<unsigned Columns> constexpr unsigned usedWords(const int32_t* words){
  unsigned used=0;for(unsigned i=0;i<Columns;++i)used|=unsigned(words[i]!=0)<<i;return used;
}
// What a row adds to its control, in units of the control's range. scale, when
// given, multiplies each column's depth.
template<Source (*SourceOf)(unsigned)> inline __attribute__((always_inline)) float sum(const int32_t* words,unsigned used,const Sources& in,const float* scale=nullptr){
  float total=0;
  for(;used;used&=used-1){
    const unsigned column=unsigned(__builtin_ctz(used));const int32_t word=words[column];
    const float depth=float(wordDepth(word))*(1.f/kDepthLimit);
    total+=(scale?depth*scale[column]:depth)*read(in,SourceOf(column),wordRange(word));
  }
  return total;
}
}
