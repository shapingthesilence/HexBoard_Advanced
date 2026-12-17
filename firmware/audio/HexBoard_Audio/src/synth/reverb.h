#pragma once
#include <algorithm>
#include <cmath>
#include <cstring>
#include <cstddef>
#include "synth_memory.h"
#ifdef HEXBOARD_HOST_TEST
#include "../../../../../src/synth/memory_caps.h"
#include "../../../../../src/synth/fx_rack.h"
#else
#include "memory_caps.h"
#include "fx_rack.h"
#endif
#include "audio_format.h"
#include "delay_line.h"

// Every engine runs the same Stautner-Puckette network: four lines in a
// feedback matrix behind six early reflections. The network, its tap lengths
// and its lowpass are AMY's stereo reverb (shorepine/amy, MIT; see
// third_party/amy), rewritten for exact-length lines.
// Each owner (the shared rack or the sampler room) creates and destroys its
// own network while output is stopped. Each line is exactly as long as its
// longest tap, and run() wraps the lines between runs of samples instead of
// masking every index.
namespace SynthReverb {
using Fixed::Sample;
using SynthDelay::Line;
constexpr unsigned kLines=10;
// The full-size taps: the four feedback lines, then the six reflections. Room
// size only shortens a tap, so each is also its line's length.
constexpr unsigned kFullDelay[kLines]={2586,3062,3286,3798,3319,1920,1138,855,722,602};
constexpr size_t kNetworkSamples=[]{size_t n=0;for(unsigned d:kFullDelay)n+=d;return n;}();
struct Network {
 Sample f1state,f2state,f3state,f4state;  // The feedback lines' lowpass states.
 Line* lines[kLines];
 Sample lpfcoef,lpfgain,liveness;
};
constexpr size_t kStorageBytes=sizeof(Network)+kLines*sizeof(Line)+kNetworkSamples*sizeof(Sample);
inline Line*& slot(Network* r,unsigned i){return r->lines[i];}
inline Line* line(Network* r,unsigned i){return r->lines[i];}
// liveness (0 to 1) is how much energy each pass keeps; the crossover is the
// one-pole lowpass in each feedback line, and damping how far it closes.
inline void configure(Network* r,float liveness,float crossoverHz,float damping){
 r->liveness=Fixed::from(liveness);
 r->lpfcoef=std::clamp(Fixed::from(6.2832f*crossoverHz/SynthAudio::kSampleRate),Sample(0),Fixed::from(1.f));
 r->lpfgain=Fixed::from(1.f-damping);
}
inline void destroy(Network* state){if(state){
 for(unsigned i=0;i<kLines;++i){SynthMemory::release(slot(state,i));slot(state,i)=nullptr;}
 SynthMemory::release(state);
}}
// The state first, then each line with its samples in one block, preferring
// engine RAM.
inline Network* create(){
 auto* state=static_cast<Network*>(SynthMemory::allocate(sizeof(Network)));
 if(!state)return nullptr;std::memset(state,0,sizeof(*state));
 for(unsigned i=0;i<kLines;++i){
  auto* l=static_cast<Line*>(SynthMemory::allocateWith(sizeof(Line)+kFullDelay[i]*sizeof(Sample),SynthMemory::kPreferEngineRam));
  if(!l){destroy(state);return nullptr;}
  l->samples=reinterpret_cast<Sample*>(l+1);l->len=int(kFullDelay[i]);
  l->delay=int(kFullDelay[i]);l->write=0;std::memset(l->samples,0,kFullDelay[i]*sizeof(Sample));
  slot(state,i)=l;
 }
 configure(state,.85f,3000,.5f);
 return state;
}
// Each line
// keeps a write and a read pointer; a run of samples goes until the next pointer
// reaches its line's end, so the inner loop never wraps or masks. Lines are at
// least 602 samples long, so a block holds only two or three runs.
namespace Kernel {
struct Tap { Sample *begin, *end, *w, *r; };
// Early reflections write before they read, so their read starts one sample
// later than the reverb lines'.
inline Tap tap(Line* l,bool writeFirst){
 int r=l->write-l->delay+(writeFirst?1:0);if(r<0)r+=l->len;
 return {l->samples,l->samples+l->len,l->samples+l->write,l->samples+r};
}
inline Sample lowpass(Sample samp,Sample& state,Sample coef,Sample gain,Sample live){
 state+=Fixed::multiply(coef,samp-state);
 return Fixed::multiply((live>>1),state+Fixed::multiply(gain,samp-state));
}
}
// One SRAM-resident copy serves the rack and the sampler room, off XIP while
// SD DMA and both audio cores are active. Every engine runs it, so it stays
// resident rather than in an engine image.
#if defined(ARDUINO_ARCH_RP2040)
__attribute__((noinline,optimize("O3"),section(".time_critical.shared_reverb_kernel")))
#endif
inline void run(Network* rev,const Sample* rIn,const Sample* lIn,Sample* rOut,Sample* lOut,int frames,Sample level){
 using namespace Kernel;
 Tap t[kLines];
 for(unsigned i=0;i<kLines;++i)t[i]=tap(line(rev,i),i>=4);
 const Sample coef=rev->lpfcoef,gain=rev->lpfgain,live=rev->liveness,eighth=Fixed::from(.0625f);
 Sample f1=rev->f1state,f2=rev->f2state,f3=rev->f3state,f4=rev->f4state;
 while(frames>0){
  int run=frames;
  for(auto& x:t)run=std::min(run,int(std::min(x.end-x.w,x.end-x.r)));
  frames-=run;
  while(run--){
   const Sample inR=*rIn++,inL=lIn?*lIn++:inR;
   Sample racc=Fixed::multiply(eighth,inR),lacc=Fixed::multiply(eighth,inL);
   for(unsigned e=4;e<kLines;++e){
    *t[e].w++=lacc;const Sample out=*t[e].r++;
    if(e+1<kLines){lacc=racc-out;racc+=out;}else lacc=out;
   }
   const Sample d1=lowpass(*t[0].r++,f1,coef,gain,live)+racc;
   *rOut++=inR+Fixed::multiply(level,d1);
   const Sample d2=lowpass(*t[1].r++,f2,coef,gain,live)+lacc;
   if(lOut)*lOut++=inL+Fixed::multiply(level,d2);
   const Sample d3=lowpass(*t[2].r++,f3,coef,gain,live);
   const Sample d4=lowpass(*t[3].r++,f4,coef,gain,live);
   *t[0].w++=d1+d2+d3+d4;
   *t[1].w++=d1-d2+d3-d4;
   *t[2].w++=d1+d2-d3-d4;
   *t[3].w++=d1-d2-d3+d4;
  }
  for(auto& x:t){if(x.w==x.end)x.w=x.begin;if(x.r==x.end)x.r=x.begin;}
 }
 for(unsigned i=0;i<kLines;++i)line(rev,i)->write=int(t[i].w-t[i].begin);
 rev->f1state=f1;rev->f2state=f2;rev->f3state=f3;rev->f4state=f4;
}
constexpr float kSizeStep=.02f;  // Room size change per block; the full range takes about 120 ms.
// Zeroing the whole ~83 KiB network at once costs roughly 80 us, too much
// inside one render block. A flush clears at most kFlushBytes per block
// (about six blocks in all); owners keep the wet path silent until it
// finishes. Only muted setup may clear immediately.
constexpr size_t kFlushBytes=16384;
struct Flush {
 unsigned next=kLines;size_t offset=0;
 bool active()const{return next<kLines;}
 void begin(){next=0;offset=0;}
 // Returns true once the network is clear.
 bool service(Network* r,size_t budget=kFlushBytes){
  if(!active())return true;
  if(!r){next=kLines;return true;}
  while(next<kLines&&budget){
   auto* l=line(r,next);
   const size_t bytes=l?l->len*sizeof(Sample):0,count=std::min(budget,bytes-offset);
   if(count){std::memset(reinterpret_cast<uint8_t*>(l->samples)+offset,0,count);offset+=count;budget-=count;}
   if(offset>=bytes){if(l)l->write=0;++next;offset=0;}
  }
  if(next<kLines)return false;
  r->f1state=r->f2state=r->f3state=r->f4state=0;return true;
 }
};
// Control-rate work for a changed decay time or room size, kept out of the
// SRAM-resident reverb loop: the feedback that gives 60 dB of decay over the
// mean loop, and the room size, where 1 is the full network. The rack passes
// its Decay and Room size knobs (0 to 1). The sampler's room passes seconds
// and a negative size: its room follows the decay, shrinking below a second
// (SynthFx::roomSize). The first line's tap holds the current size, and the
// taps move a little each block, because a jump in every delay at once
// clicks. Returns true once the room has reached its size.
#if defined(ARDUINO_ARCH_RP2040)
__attribute__((noinline))
#endif
inline bool retune(Network* r,float decay,float room,bool immediate,float& liveness){
 const float seconds=std::clamp(room<0?decay:SynthFx::roomDecay(decay),SynthFx::kRoomShortest,SynthFx::kRoomLongest);
 const float target=room<0?SynthFx::roomSize(seconds):SynthFx::roomScale(room);
 liveness=std::exp(-6.907755279f*(3183.f/44100.f)*target/seconds);
 const float size=float(r->lines[0]->delay)/kFullDelay[0];
 if(std::fabs(target-size)<=.5f/kFullDelay[0])return true;
 const float next=immediate?target:size+std::clamp(target-size,-kSizeStep,kSizeStep);
 for(unsigned i=0;i<kLines;++i)line(r,i)->delay=std::max(8,int(float(kFullDelay[i])*next+.5f));
 return next==target;
}
// Muted setup only: clears the whole network now.
inline void clear(Network* r){if(!r)return;Flush f;f.begin();f.service(r,~size_t(0));}
// Both bus layouts use the same room settings, smoothing and wet return.
struct State {
  Network* buffer = nullptr;
  float mix = 0, liveness = .732f, damping = .62727f;
  float lastDecay = -1, lastRoom = -2, targetLiveness = 0;
  Flush flush;

  State() = default;
  State(const State&) = delete;
  State& operator=(const State&) = delete;
  bool begin() { if (!buffer) buffer = create(); return buffer != nullptr; }
  void end() { destroy(buffer); buffer = nullptr; }
  void clear() { flush.begin(); mix = 0; }
  void serviceFlush() { flush.service(buffer); }

  // The sampler supplies interleaved float; the rack already has planar Sample.
  // Each wrapper lives in the image of the engine that calls it; run() is shared.
#if defined(ARDUINO_ARCH_RP2040)
  __attribute__((noinline,optimize("O3"),flatten,section(".hb_sampler_code.reverb")))
#endif
  void process(float* stereo, unsigned frames, float amount, float decay = 1.6f, float tone = .34090909f, float width = 1) {
    amount = std::clamp(amount, 0.f, 1.f);
    if (!prepare<true>(frames, amount, decay, tone, -1)) return;
    Sample left[SynthAudio::kBlockFrames], right[SynthAudio::kBlockFrames];
    for (unsigned n = 0; n < frames; ++n) {
      left[n] = Fixed::from(stereo[2*n]);
      right[n] = Fixed::from(stereo[2*n+1]);
    }
    run(buffer,left,right,left,right,int(frames),Fixed::from(1));
    mixReturn<true>(left, right, frames, amount, width,
      [&](unsigned n, unsigned c) { return Fixed::from(stereo[2*n+c]); },
      [&](unsigned n, unsigned c, Sample value) { stereo[2*n+c] = Fixed::to(value); });
  }
#if defined(ARDUINO_ARCH_RP2040)
  __attribute__((noinline,optimize("O3"),flatten,section(".hb_rack_code.reverb")))
#endif
  void process(Sample* left, Sample* right, unsigned frames, float amount, float decay, float tone, float width, float room) {
    amount = std::clamp(amount, 0.f, 1.f);
    // The rack has already smoothed its values for this block.
    if (!prepare<false>(frames, amount, decay, tone, room)) return;
    Sample wetL[SynthAudio::kBlockFrames], wetR[SynthAudio::kBlockFrames];
    run(buffer,left,right,wetL,wetR,int(frames),Fixed::from(1));
    mixReturn<false>(wetL, wetR, frames, amount, width,
      [&](unsigned n, unsigned c) { return (c ? right : left)[n]; },
      [&](unsigned n, unsigned c, Sample value) { (c ? right : left)[n] = value; });
  }

private:
  template<bool Smooth> bool prepare(unsigned frames, float amount, float decay, float tone, float room) {
    if (!buffer || frames > SynthAudio::kBlockFrames || !flush.service(buffer) || (amount == 0 && mix == 0)) return false;
    // The feedback matrix has gain two; the kernel applies liveness/2.
    const bool initial = lastDecay < 0;
    // lastDecay stays behind until the room has finished changing size, so
    // this runs each block while it moves and not at all otherwise.
    if ((lastDecay != decay || lastRoom != room) && retune(buffer, decay, room, initial, targetLiveness)) { lastDecay = decay; lastRoom = room; }
    const float targetDamping = .9f - .8f * std::clamp(tone, 0.f, 1.f);
    const float alpha = Smooth ? 1 - std::pow(.998f, float(frames)) : 1.f;
    const float nextLiveness = liveness + (targetLiveness - liveness) * alpha;
    const float nextDamping = damping + (targetDamping - damping) * alpha;
    if (initial || nextLiveness != liveness || nextDamping != damping)
      configure(buffer, nextLiveness, 3000, nextDamping);
    liveness = nextLiveness;
    damping = nextDamping;
    return true;
  }
  template<bool Smooth, class Read, class Write>
  void mixReturn(const Sample* left, const Sample* right, unsigned frames, float amount, float width, Read read, Write write) {
    const Sample widthGain = Fixed::from(std::clamp(width, 0.f, 1.f)), targetMix = Fixed::from(amount), one = Fixed::from(1);
    Sample blend = Smooth ? Fixed::from(mix) : targetMix;
    for (unsigned n = 0; n < frames; ++n) {
      const Sample dryL = read(n,0), dryR = read(n,1);
      const Sample wetL = left[n] - dryL, wetR = right[n] - dryR;
      const Sample mid = width < 1 ? (wetL+wetR)/2 : 0;
      const Sample side = width < 1 ? Fixed::multiply((wetL-wetR)/2,widthGain) : 0;
      if constexpr (Smooth) {
        const Sample delta = targetMix - blend;
        Sample step = Fixed::multiply(delta,Fixed::from(.002f));
        if (!step && delta) step = delta > 0 ? 1 : -1;
        blend += step;
      }
      write(n,0,Fixed::multiply(dryL,one-blend)+Fixed::multiply(width < 1 ? mid+side : wetL,blend));
      write(n,1,Fixed::multiply(dryR,one-blend)+Fixed::multiply(width < 1 ? mid-side : wetR,blend));
    }
    mix = Fixed::to(blend);
    if (amount == 0 && mix < .00001f) clear();
  }
};
}
