#pragma once
#include <cmath>
#include <cstdint>

// Shared stereo ensemble kernel, used by the FX rack's Ensemble effect.
namespace SynthEnsemble {
constexpr unsigned kRingFrames=1024;
// Simulated unison: one shared stereo ensemble on the whole mix. Taps read a
// mono sum through modulated delays (block-interpolated, no per-sample LFO) and
// pan alternately; cost is independent of voice count. Width scales tap pan and
// wet level. Delay positions are Q16 samples prepared each block.
template<unsigned Taps> struct Ensemble {
  float* ring = nullptr; uint32_t mask = 2047, write = 0;
  uint32_t delay[Taps] = {}, delayStep[Taps] = {};                  // Q16, per-sample ramp (two's complement)
  float left[Taps] = {}, right[Taps] = {}, dry = 1;
};
// Block-interpolated taps are shared by the rack and the sampler's float mix.
template<unsigned Taps,class Sine> inline void prepare(Ensemble<Taps>& e,float* phase,unsigned n,unsigned sampleRate,float mix,float width,float rateScale,Sine sine) {
  const float dt=float(n)/sampleRate,wet=1.2f*mix/(Taps*.5f);
  for(unsigned t=0;t<Taps;++t){
    const float rate=(.31f+.23f*t)*rateScale,base=(8.f+3.1f*t)*1e-3f*sampleRate,depth=(1.5f+.5f*t)*1e-3f*sampleRate;
    const float before=base+depth*sine(6.2831853f*phase[t]+1.7f*t);
    phase[t]+=rate*dt;if(phase[t]>=1)phase[t]-=1;
    const float after=base+depth*sine(6.2831853f*phase[t]+1.7f*t);
    e.delay[t]=uint32_t(before*65536.f);e.delayStep[t]=uint32_t(int32_t((after-before)*65536.f/n));
    const float pan=.5f+(t&1?.5f:-.5f)*width;
    e.left[t]=(1.f-pan)*wet;e.right[t]=pan*wet;
  }
  e.dry=1-.36f*mix;
}
// Tap delay range in milliseconds: tap t sweeps base ± depth around
// 8 + 3.1t ms by 1.5 + 0.5t ms (see prepare).
constexpr float minDelayMs() { return 8.f - 1.5f; }
constexpr float maxDelayMs(unsigned taps) { return 8.f + 3.1f * (taps - 1) + 1.5f + .5f * (taps - 1); }
// Frames [first, first + count) of one block, at the block's starting state.
// Each frame writes its mono sum to the ring and reads only frames at least
// minDelayMs old, so two cores can render separate spans of a block at once
// as long as every tap is shorter than kRingFrames less one block. Leaves e
// unchanged; advance() moves it past the block.
template<unsigned Taps,unsigned Stride=1> inline void renderEnsembleSpan(const Ensemble<Taps>& e,float* L,float* R,unsigned first,unsigned count) {
  float* __restrict ring = e.ring; const uint32_t mask = e.mask; uint32_t w = e.write + first;
  uint32_t d[Taps], ds[Taps]; float gl[Taps], gr[Taps];
  for (unsigned t = 0; t < Taps; ++t) { ds[t] = e.delayStep[t]; d[t] = e.delay[t] + first * ds[t]; gl[t] = e.left[t]; gr[t] = e.right[t]; }
  const float dry = e.dry;
  for (unsigned k = first; k < first + count; ++k) {
    const unsigned at=k*Stride;
    const float in = .5f * (L[at] + R[at]); ring[w & mask] = in;
    float wl = 0, wr = 0;
    for (unsigned t = 0; t < Taps; ++t) {
      const uint32_t pos = (w << 16) - d[t], i = pos >> 16; const float f = float(pos & 0xFFFF) * (1.f / 65536.f);
      const float y0 = ring[i & mask], y1 = ring[(i + 1) & mask], y = y0 + f * (y1 - y0);
      wl += y * gl[t]; wr += y * gr[t]; d[t] += ds[t];
    }
    L[at] = L[at] * dry + wl; R[at] = R[at] * dry + wr; ++w;
  }
}
template<unsigned Taps> inline void advance(Ensemble<Taps>& e,unsigned n) {
  for (unsigned t = 0; t < Taps; ++t) e.delay[t] += n * e.delayStep[t];
  e.write += n;
}
template<unsigned Taps,unsigned Stride=1> inline void renderEnsemble(Ensemble<Taps>& e,float* L,float* R,unsigned n) {
  renderEnsembleSpan<Taps,Stride>(e, L, R, 0, n); advance(e, n);
}

}
