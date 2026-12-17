#pragma once
#include <cmath>
#include <cstdint>
#include <cstring>
#include <algorithm>
#if defined(__ARM_FEATURE_DSP)
#include <arm_acle.h>
#endif

// Candidate wavetable sample loops. Each processes one voice for one block and
// accumulates into caller-owned float output. Control-rate code prepares every
// pointer, slope and coefficient; loops do no allocation, phase division,
// lookup by name or branching on configuration.
//
// Table geometry: a level holds frames of 2^bits samples plus one guard sample
// (stride = 2^bits + 1), so i + 1 never wraps. Every level shares one 32-bit
// phase coordinate: index = phase >> (32 - bits).
//
// Performance rules measured on the RP2350:
// copy every parameter and state field into locals before the loop (float
// output stores otherwise force reloads), and read each interpolation pair with
// one unaligned 32-bit load weighted by a single SMUAD.
namespace WavetableDsp {
constexpr float kPcmScale = 1.f / 32768.f;
constexpr float kTapScale = 1.f / 32767.f;    // SMUAD weights sum to 32767.

#if defined(__ARM_FEATURE_DSP)
inline int32_t dual(uint32_t pair, uint32_t weights) { return __smuad(pair, weights); }
#else
inline int32_t dual(uint32_t pair, uint32_t weights) {
  return int32_t(int16_t(pair)) * int32_t(int16_t(weights)) + int32_t(int16_t(pair >> 16)) * int32_t(int16_t(weights >> 16));
}
#endif
inline uint32_t pairAt(const int16_t* p) { uint32_t v; memcpy(&v, p, sizeof(v)); return v; }
// Packed (32767 - f, f) for a 15-bit fraction of the current sample position.
inline uint32_t weights(uint32_t phase, uint32_t shift) {
  const uint32_t f = (phase << (32 - shift)) >> 17;
  return (f << 16) | (32767u - f);
}
// Linear sample interpolation, result scaled by 32767.
inline int32_t tap(const int16_t* frame, uint32_t phase, uint32_t shift) {
  return dual(pairAt(frame + (phase >> shift)), weights(phase, shift));
}

struct Frames {           // Two adjacent frames of one level.
  const int16_t* a = nullptr;
  const int16_t* b = nullptr;
  uint32_t shift = 21;    // 32 - bits
};
inline Frames frames(const int16_t* level, unsigned bits, unsigned frame) {
  Frames f; const uint32_t stride = (1u << bits) + 1;
  f.a = level + stride * frame; f.b = f.a + stride; f.shift = 32 - bits; return f;
}

struct Ramp { float value = 0, step = 0; };   // Linear per-sample ramp.

struct Osc {
  uint32_t phase = 0, increment = 0;
  int32_t incrementStep = 0;                   // Per-sample glide/bend.
  Ramp gain, morph;                            // Gain includes kPcmScale.
};

// Shared loop prologue/epilogue: locals for oscillator state.
#define WT_OSC_LOCALS(o) uint32_t ph = (o).phase, inc = (o).increment; const int32_t dinc = (o).incrementStep; \
  float g = (o).gain.value * kTapScale, m = (o).morph.value; const float dg = (o).gain.step * kTapScale, dm = (o).morph.step
#define WT_OSC_ADVANCE() do { ph += inc; inc += dinc; g += dg; m += dm; } while (0)
#define WT_OSC_STORE(o) do { (o).phase = ph; (o).increment = inc; (o).gain.value = g * 32767.f; (o).morph.value = m; } while (0)

inline float morphPair(const int16_t* a, const int16_t* b, uint32_t phase, uint32_t shift, float morph) {
  const uint32_t i = phase >> shift, w = weights(phase, shift);
  const float va = float(dual(pairAt(a + i), w)), vb = float(dual(pairAt(b + i), w));
  return va + morph * (vb - va);
}

// Baseline: two frames, linear sample interpolation, linear frame morph.
inline void renderMorph(Osc& o, const Frames& f, float* __restrict out, unsigned n) {
  WT_OSC_LOCALS(o); const int16_t* const a = f.a; const int16_t* const b = f.b; const uint32_t sh = f.shift;
  for (unsigned k = 0; k < n; ++k) { out[k] += morphPair(a, b, ph, sh, m) * g; WT_OSC_ADVANCE(); }
  WT_OSC_STORE(o);
}

// Spectral-level crossfade: the same frame pair at two harmonic limits.
// `blend` 0 = bright level, 1 = dark level.
inline void renderLevels(Osc& o, const Frames& bright, const Frames& dark, Ramp& blend, float* __restrict out, unsigned n) {
  WT_OSC_LOCALS(o); float x = blend.value; const float dx = blend.step;
  const int16_t* const ha = bright.a; const int16_t* const hb = bright.b; const uint32_t hs = bright.shift;
  const int16_t* const la = dark.a; const int16_t* const lb = dark.b; const uint32_t ls = dark.shift;
  for (unsigned k = 0; k < n; ++k) {
    const float hi = morphPair(ha, hb, ph, hs, m), lo = morphPair(la, lb, ph, ls, m);
    out[k] += (hi + x * (lo - hi)) * g; x += dx; WT_OSC_ADVANCE();
  }
  WT_OSC_STORE(o); blend.value = x;
}

// Four-point Hermite inside each frame (quality comparison only). Requires one
// leading and two trailing guard samples around each frame.
inline float hermite(const int16_t* s, float t) {
  const float xm = s[-1], x0 = s[0], x1 = s[1], x2 = s[2];
  const float c1 = .5f * (x1 - xm), c2 = xm - 2.5f * x0 + 2.f * x1 - .5f * x2;
  const float c3 = .5f * (x2 - xm) + 1.5f * (x0 - x1);
  return ((c3 * t + c2) * t + c1) * t + x0;
}
inline void renderMorphCubic(Osc& o, const Frames& f, float* __restrict out, unsigned n) {
  WT_OSC_LOCALS(o); const int16_t* const a = f.a; const int16_t* const b = f.b; const uint32_t sh = f.shift;
  const float scale = 1.f / float(1u << sh), toTap = 32767.f; const uint32_t mask = (1u << sh) - 1;
  for (unsigned k = 0; k < n; ++k) {
    const uint32_t i = ph >> sh; const float fr = float(ph & mask) * scale;
    const float va = hermite(a + i, fr), vb = hermite(b + i, fr);
    out[k] += (va + m * (vb - va)) * toTap * g; WT_OSC_ADVANCE();
  }
  WT_OSC_STORE(o);
}

// Classic character: one 8-bit frame, nearest sample, stepped frame choice.
inline void renderClassic(Osc& o, const int8_t* __restrict frame, uint32_t shift, float* __restrict out, unsigned n) {
  uint32_t ph = o.phase, inc = o.increment; const int32_t dinc = o.incrementStep;
  float g = o.gain.value * 256.f; const float dg = o.gain.step * 256.f;
  for (unsigned k = 0; k < n; ++k) { out[k] += float(frame[ph >> shift]) * g; ph += inc; inc += dinc; g += dg; }
  o.phase = ph; o.increment = inc; o.gain.value = g * (1.f / 256.f);
}

// Phase warp (bend): the first `knee` of the cycle maps to the first half of
// the frame. Slopes are prepared per block in Q16 phase units; knee in (0,1).
struct Warp { uint32_t knee = 0x80000000u, low = 1u << 16, high = 1u << 16; };
inline Warp warp(float knee) {
  Warp w; w.knee = uint32_t(knee * 4294967296.f);
  w.low = uint32_t(.5f / knee * 65536.f); w.high = uint32_t(.5f / (1.f - knee) * 65536.f); return w;
}
inline uint32_t warpPhase(uint32_t ph, uint32_t knee, uint32_t low, uint32_t high) {
  return ph < knee ? uint32_t((uint64_t(ph) * low) >> 16) : 0x80000000u + uint32_t((uint64_t(ph - knee) * high) >> 16);
}
inline void renderWarp(Osc& o, const Frames& f, const Warp& w, float* __restrict out, unsigned n) {
  WT_OSC_LOCALS(o); const int16_t* const a = f.a; const int16_t* const b = f.b; const uint32_t sh = f.shift;
  const uint32_t knee = w.knee, low = w.low, high = w.high;
  for (unsigned k = 0; k < n; ++k) { out[k] += morphPair(a, b, warpPhase(ph, knee, low, high), sh, m) * g; WT_OSC_ADVANCE(); }
  WT_OSC_STORE(o);
}

// Windowed sync: the slave runs at ratio x the master and restarts each master
// cycle. One grain uses a sin^2-like window (zero at the reset). Two grains,
// offset half a master cycle with complementary windows, sum to constant gain
// and remove the master-rate amplitude dip.
inline float unitWindow(uint32_t ph) {
  const float x = float(ph) * (1.f / 4294967296.f);
  const float p = 4.f * x * (1.f - x);
  return p * p;
}
inline void renderSync(Osc& o, const Frames& f, uint32_t ratioQ16, float* __restrict out, unsigned n) {
  WT_OSC_LOCALS(o); const int16_t* const a = f.a; const int16_t* const b = f.b; const uint32_t sh = f.shift;
  for (unsigned k = 0; k < n; ++k) {
    const uint32_t slave = uint32_t((uint64_t(ph) * ratioQ16) >> 16);
    out[k] += morphPair(a, b, slave, sh, m) * unitWindow(ph) * g; WT_OSC_ADVANCE();
  }
  WT_OSC_STORE(o);
}
inline void renderSync2(Osc& o, const Frames& f, uint32_t ratioQ16, float* __restrict out, unsigned n) {
  WT_OSC_LOCALS(o); const int16_t* const a = f.a; const int16_t* const b = f.b; const uint32_t sh = f.shift;
  for (unsigned k = 0; k < n; ++k) {
    const uint32_t s1 = uint32_t((uint64_t(ph) * ratioQ16) >> 16);
    const uint32_t s2 = uint32_t((uint64_t(ph + 0x80000000u) * ratioQ16) >> 16);
    const float w = unitWindow(ph), v1 = morphPair(a, b, s1, sh, m), v2 = morphPair(a, b, s2, sh, m);
    out[k] += (v2 + w * (v1 - v2)) * g; WT_OSC_ADVANCE();
  }
  WT_OSC_STORE(o);
}

// Stereo frame split: left and right read different frame pairs at one phase.
inline void renderSplit(Osc& o, const Frames& left, const Frames& right, float* __restrict outL, float* __restrict outR, unsigned n) {
  WT_OSC_LOCALS(o); const int16_t* const la = left.a; const int16_t* const lb = left.b;
  const int16_t* const ra = right.a; const int16_t* const rb = right.b; const uint32_t sh = left.shift;
  for (unsigned k = 0; k < n; ++k) {
    const uint32_t i = ph >> sh, w = weights(ph, sh);
    const float l0 = float(dual(pairAt(la + i), w)), l1 = float(dual(pairAt(lb + i), w));
    const float r0 = float(dual(pairAt(ra + i), w)), r1 = float(dual(pairAt(rb + i), w));
    outL[k] += (l0 + m * (l1 - l0)) * g; outR[k] += (r0 + m * (r1 - r0)) * g; WT_OSC_ADVANCE();
  }
  WT_OSC_STORE(o);
}

// True stereo unison: detuned copies of one voice, each with its own phase,
// frame pair and frame-morph offset (frame spread) and constant pan gains.
// Copies share the voice's level, morph/gain ramps and phase warp. Two copies
// render per pass so each output sample is loaded/stored once per pair. With
// Blend, every copy also reads a second level (level change or brightness
// sweep, shared weight).
enum PhaseMode : unsigned { PhasePlain, PhaseCurve, PhaseDuty, PhaseSync };
// A phase-remap or drive curve is sampled at this many segments.
constexpr unsigned kCurveSegments = 64;
struct UnisonCopy {
  uint32_t phase = 0, increment = 0;
  int32_t incrementStep = 0;
  const int16_t* a = nullptr; const int16_t* b = nullptr;          // level frames
  const int16_t* da = nullptr; const int16_t* db = nullptr;        // blend level frames
  float morph = 0, morphStep = 0;                                   // frame fraction and per-copy ramp
  float weight=1,weightStep=0;
  float left = 1, right = 1;                                        // pan gains (include 1/sqrt(N))
};
struct UnisonShared {
  uint32_t shift = 21, darkShift = 22; Ramp gain, blend; float morphStep = 0;
  // Phase warp, prepared per block from the Classic accumulator range.
  uint32_t ratioQ24 = 1u << 24;                // Extra fraction bits keep slow sweeps smooth.
  int32_t warpStepQ24 = 0;
  float curveDepth = 0, duty = 0, warpStep = 0;              // curve amount 0..1; duty offset (cycles)
  // Curve: kCurveSegments + 1 phase offsets in cycles (remapped phase minus
  // phase), each within +-1. Bend, Squeeze, Mirror and drawn curves share it.
  const float* curve = nullptr;
};
// Curve remaps the phase through the table by its amount; Duty has its two
// jumps spread over 1/16 cycle so level bias can band-limit it; Sync maps to
// the slave phase.
template<unsigned Mode> inline uint32_t warpedPhase(uint32_t p, const UnisonShared& u) {
  if (Mode == PhaseCurve) {
    const uint32_t i = p >> 26; const float f = float(p & 0x3ffffffu) * (1.f / 67108864.f);
    const float offset = (u.curve[i] + (u.curve[i + 1] - u.curve[i]) * f) * u.curveDepth;
    return p + (uint32_t(int32_t(offset * 2147483648.f)) << 1);  // Half scale keeps a whole cycle inside int32.
  }
  if (Mode == PhaseDuty) {
    const float x = float(p) * (1.f / 4294967296.f), w = 1.f / 16.f;
    float ramp = x < .5f - w * .5f ? (x < w * .5f ? (x + w * .5f) * 16.f : 1.f) : x < .5f + w * .5f ? (.5f + w * .5f - x) * 16.f : x > 1.f - w * .5f ? (x - 1.f + w * .5f) * 16.f : 0.f;
    return p + uint32_t(int32_t(u.duty * (2.f * ramp - 1.f) * 4294967296.f));
  }
  if (Mode == PhaseSync) return uint32_t((uint64_t(p) * u.ratioQ24) >> 24);
  return p;
}
// Each copy/pair starts at the same control time; renderUnison advances the
// shared value once after all copies, including slices at frame boundaries.
template<unsigned Mode> inline void advanceWarp(UnisonShared& u, unsigned n=1) {
  if constexpr (Mode == PhaseSync) u.ratioQ24 += uint32_t(u.warpStepQ24) * n;
  else if constexpr (Mode == PhaseCurve) u.curveDepth += u.warpStep * float(n);
  else if constexpr (Mode == PhaseDuty) u.duty += u.warpStep * float(n);
}
template<bool Blend, unsigned Mode> inline float unisonTap(const UnisonCopy& c, uint32_t p, float m, float x,
                                                           const UnisonShared& u, uint32_t offset = 0) {
  const uint32_t q = warpedPhase<Mode>(p + offset, u);
  float v = morphPair(c.a, c.b, q, u.shift, m);
  if (Blend) v += x * (morphPair(c.da, c.db, q, u.darkShift, m) - v);
  if (Mode == PhaseSync) v *= unitWindow(p);
  return v;
}
template<bool Blend, unsigned Mode, bool Moving> inline void renderUnisonPair(UnisonCopy& c0, UnisonCopy& c1, const UnisonShared& u,
                                                                 float* __restrict outL, float* __restrict outR, unsigned n,
                                                                 const uint32_t* offsets) {
  uint32_t p0 = c0.phase, p1 = c1.phase, i0 = c0.increment, i1 = c1.increment;
  const uint32_t di0 = uint32_t(c0.incrementStep), di1 = uint32_t(c1.incrementStep);
  const float l0 = c0.left, r0 = c0.right, l1 = c1.left, r1 = c1.right, dm = u.morphStep, dx = u.blend.step;
  const float dm0 = dm + c0.morphStep, dm1 = dm + c1.morphStep;
  float g=u.gain.value*kTapScale,w0=c0.weight,w1=c1.weight;
  const float dg=u.gain.step*kTapScale,dw0=c0.weightStep,dw1=c1.weightStep;
  float m0=c0.morph,m1=c1.morph,x=u.blend.value;
  UnisonShared warp=u;
  for(unsigned k=0;k<n;++k){
    const uint32_t offset = Moving ? offsets[k] : 0;
    const float v0=unisonTap<Blend,Mode>(c0,p0,m0,x,warp,offset)*g*w0,v1=unisonTap<Blend,Mode>(c1,p1,m1,x,warp,offset)*g*w1;
    outL[k]+=v0*l0+v1*l1;outR[k]+=v0*r0+v1*r1;
    p0+=i0;p1+=i1;g+=dg;w0+=dw0;w1+=dw1;m0+=dm0;m1+=dm1;if(Blend)x+=dx;
    advanceWarp<Mode>(warp);
    if constexpr (Moving) { i0 += di0; i1 += di1; }
  }
  if constexpr (Moving) { c0.increment = i0; c1.increment = i1; }
  c0.weight=w0;c1.weight=w1;
  c0.phase = p0; c1.phase = p1; c0.morph = m0; c1.morph = m1;
}
template<bool Blend, unsigned Mode, bool Moving = false> inline void renderUnisonOne(UnisonCopy& c0, const UnisonShared& u,
                                                                float* __restrict outL, float* __restrict outR, unsigned n,
                                                                const uint32_t* offsets = nullptr) {
  uint32_t p0 = c0.phase, i0 = c0.increment;
  const uint32_t di0 = uint32_t(c0.incrementStep);
  const float l0 = c0.left, r0 = c0.right, dm = u.morphStep + c0.morphStep, dx = u.blend.step;
  float g=u.gain.value*kTapScale,w0=c0.weight,m0=c0.morph,x=u.blend.value;
  const float dg=u.gain.step*kTapScale,dw0=c0.weightStep;
  UnisonShared warp=u;
  for(unsigned k=0;k<n;++k){
    const float v0=unisonTap<Blend,Mode>(c0,p0,m0,x,warp,Moving ? offsets[k] : 0)*g*w0;
    outL[k]+=v0*l0;outR[k]+=v0*r0;p0+=i0;g+=dg;w0+=dw0;m0+=dm;if(Blend)x+=dx;
    advanceWarp<Mode>(warp);
    if constexpr (Moving) i0 += di0;
  }
  if constexpr (Moving) c0.increment = i0;
  c0.weight=w0;
  c0.phase = p0; c0.morph = m0;
}
// Renders `count` copies, two per pass, then advances the shared ramps.
template<bool Blend, unsigned Mode = PhasePlain, bool Moving = false> inline void renderUnison(UnisonCopy* copies, unsigned count, UnisonShared& u,
                                                                          float* __restrict outL, float* __restrict outR, unsigned n,
                                                                          const uint32_t* offsets = nullptr) {
  for (unsigned c = 0; c < count; c += 2) {
    if (c + 1 < count) renderUnisonPair<Blend, Mode, Moving>(copies[c], copies[c + 1], u, outL, outR, n, offsets);
    else renderUnisonOne<Blend, Mode, Moving>(copies[c], u, outL, outR, n, offsets);
  }
  const float dn = float(n);
  u.gain.value += u.gain.step * dn; u.blend.value += u.blend.step * dn;
  advanceWarp<Mode>(u,n);
}

// Passive tuned comb. Input compensation makes each write a convex blend of
// input and damped history: increasing decay cannot increase the peak gain.
// Slew the fractional read position, including across blocks, for pitch motion.
struct Comb { float* ring = nullptr; uint32_t mask = 1023, write = 0, delay = 100, position = 0; float frac = 0, feedback = .9f, damp = .5f, low = 0; };
inline void renderComb(Comb& c, float* __restrict io, unsigned n) {
  if (!n) return;
  float* __restrict ring = c.ring; const uint32_t mask = c.mask;
  const uint32_t target = uint32_t((float(c.delay) + c.frac) * 65536.f);
  uint32_t position = c.position ? c.position : target;
  const int32_t distance = int32_t(target) - int32_t(position), limit = int32_t(n * 16384u);
  const int32_t step = (distance > limit ? limit : distance < -limit ? -limit : distance) / int32_t(n);
  const float fb = c.feedback, input = 1.f - fb, damp = c.damp; float lp = c.low; uint32_t w = c.write;
  for (unsigned k = 0; k < n; ++k) {
    position += step;
    const uint32_t delay = position >> 16;
    const float frac = float(position & 65535u) * (1.f / 65536.f);
    const float d0 = ring[(w - delay) & mask], d1 = ring[(w - delay - 1) & mask];
    lp += damp * (d0 + frac * (d1 - d0) - lp);
    const float y = input * io[k] + fb * lp;
    ring[w & mask] = y; io[k] = y; ++w;
  }
  c.low = lp; c.write = w; c.position = position;
}

// Damped complex rotations: a1 = r cos w, a2 = r sin w,
// b = weight (1-r). Output is twice the real component, giving approximately
// unity sinusoidal gain per unit weight. Unlike output-history recursions,
// changing frequency preserves stored energy rather than amplifying it.
template<unsigned M> struct Modal { float a1[M] = {}, a2[M] = {}, b[M] = {}, s1[M] = {}, s2[M] = {}; };
template<unsigned M> inline void renderModal(Modal<M>& r, float* __restrict io, unsigned n) {
  float a1[M], a2[M], b[M], s1[M], s2[M];
  for (unsigned j = 0; j < M; ++j) { a1[j] = r.a1[j]; a2[j] = r.a2[j]; b[j] = r.b[j]; s1[j] = r.s1[j]; s2[j] = r.s2[j]; }
  for (unsigned k = 0; k < n; ++k) {
    const float x = io[k]; float sum = 0;
    for (unsigned j = 0; j < M; ++j) {
      const float re = a1[j] * s1[j] - a2[j] * s2[j] + b[j] * x;
      s2[j] = a2[j] * s1[j] + a1[j] * s2[j]; s1[j] = re; sum += re;
    }
    io[k] = 2.f * sum;
  }
  for (unsigned j = 0; j < M; ++j) { r.s1[j] = s1[j]; r.s2[j] = s2[j]; }
}

// Triangle wavefolder, first-order antiderivative antialiasing.
inline float foldTri(float x) { const float u = x + 1.f - 4.f * floorf((x + 1.f) * .25f); return u < 2.f ? u - 1.f : 3.f - u; }
inline float foldTriIntegral(float x) {
  const float u = x + 1.f - 4.f * floorf((x + 1.f) * .25f);
  const float a = u - 1.f, b = 3.f - u;
  return u < 2.f ? .5f * a * a - .5f : .5f - .5f * b * b;
}
struct Fold { float drive = 2.f, last = 0, lastIntegral = 0; };
inline void renderFoldAdaa(Fold& f, float* __restrict io, unsigned n) {
  float x1 = f.last, F1 = f.lastIntegral; const float drive = f.drive;
  for (unsigned k = 0; k < n; ++k) {
    const float x = io[k] * drive, F = foldTriIntegral(x), d = x - x1;
    io[k] = fabsf(d) > 1e-4f ? (F - F1) / d : foldTri(.5f * (x + x1));
    x1 = x; F1 = F;
  }
  f.last = x1; f.lastIntegral = F1;
}
inline void renderFoldNaive(Fold& f, float* __restrict io, unsigned n) {
  const float drive = f.drive; for (unsigned k = 0; k < n; ++k) io[k] = foldTri(io[k] * drive);
}

// Voice drive: a stereo waveshaper with first-order antiderivative
// antialiasing. Soft is a cubic with unity small-signal gain that saturates at
// +-1 from |x| = 1.5; Hard clips at +-1; Fold is the triangle folder. Pre-gain
// and makeup ramp per sample.
// Antialiasing averages neighbouring samples wherever the curve is straight,
// so even an undistorted voice would lose 2.4 dB at 10 kHz and 6.4 dB at 15.
// A one-pole filter with unity gain at DC restores all but 0.4 and 1.4 dB.
constexpr float kDriveTreble = .5f;
enum DriveShape : unsigned { ShapeSoft = 1, ShapeHard, ShapeFold, ShapeCustom };
// A drawn transfer curve: odd, through the table for |x| up to 1 and level
// beyond. area is the curve's running integral at each table point, so the
// antiderivative of the straight-line segments is exact.
struct DriveTable { float y[kCurveSegments + 1] = {}, area[kCurveSegments + 1] = {}; };
inline const DriveTable* driveTable = nullptr;
inline float drawnCurve(float x) {
  const DriveTable& t = *driveTable; const float a = fabsf(x) * kCurveSegments;
  if (a >= kCurveSegments) return copysignf(t.y[kCurveSegments], x);
  const unsigned i = unsigned(a); const float f = a - float(i);
  return copysignf(t.y[i] + (t.y[i + 1] - t.y[i]) * f, x);
}
inline float drawnIntegral(float x) {
  const DriveTable& t = *driveTable; const float a = fabsf(x) * kCurveSegments;
  if (a >= kCurveSegments) return t.area[kCurveSegments] + t.y[kCurveSegments] * (a - kCurveSegments) * (1.f / kCurveSegments);
  const unsigned i = unsigned(a); const float f = a - float(i);
  return t.area[i] + (1.f / kCurveSegments) * f * (t.y[i] + .5f * f * (t.y[i + 1] - t.y[i]));
}
template<unsigned Shape> inline float driveCurve(float x) {
  if (Shape == ShapeCustom) return drawnCurve(x);
  if (Shape == ShapeFold) return foldTri(x);
  const float a = fabsf(x);
  if (Shape == ShapeHard) return a < 1.f ? x : copysignf(1.f, x);
  return a < 1.5f ? x * (1.f - (4.f / 27.f) * a * a) : copysignf(1.f, x);
}
template<unsigned Shape> inline float driveIntegral(float x) {
  if (Shape == ShapeCustom) return drawnIntegral(x);
  if (Shape == ShapeFold) return foldTriIntegral(x);
  const float a = fabsf(x), q = a * a;
  if (Shape == ShapeHard) return a < 1.f ? .5f * q : a - .5f;
  return a < 1.5f ? q * (.5f - (1.f / 27.f) * q) : a - .5625f;
}
struct Shaper { float last[2] = {}, integral[2] = {}, out[2] = {}; Ramp pre{1.f, 0.f}, post{1.f, 0.f}; };
template<unsigned Shape> inline void resetDrive(Shaper& d) { for (unsigned c = 0; c < 2; ++c) { d.last[c] = 0; d.integral[c] = driveIntegral<Shape>(0.f); } }
template<unsigned Shape> inline void renderDrive(Shaper& d, float* __restrict left, float* __restrict right, unsigned n) {
  float xl = d.last[0], xr = d.last[1], Fl = d.integral[0], Fr = d.integral[1], yl = d.out[0], yr = d.out[1], pre = d.pre.value, post = d.post.value * (1.f + kDriveTreble);
  const float dpre = d.pre.step, dpost = d.post.step * (1.f + kDriveTreble);
  for (unsigned k = 0; k < n; ++k) {
    const float l = left[k] * pre, r = right[k] * pre, FL = driveIntegral<Shape>(l), FR = driveIntegral<Shape>(r), dl = l - xl, dr = r - xr;
    left[k] = yl = post * (fabsf(dl) > 1e-3f ? (FL - Fl) / dl : driveCurve<Shape>(.5f * (l + xl))) - kDriveTreble * yl;
    right[k] = yr = post * (fabsf(dr) > 1e-3f ? (FR - Fr) / dr : driveCurve<Shape>(.5f * (r + xr))) - kDriveTreble * yr;
    xl = l; xr = r; Fl = FL; Fr = FR; pre += dpre; post += dpost;
  }
  d.last[0] = xl; d.last[1] = xr; d.integral[0] = Fl; d.integral[1] = Fr; d.out[0] = yl; d.out[1] = yr; d.pre.value += dpre * float(n); d.post.value += d.post.step * float(n);
}

// One-shot attack layer: 16-bit PCM in Q16 positions, linear interpolation.
// position counts what has played; Reverse reads the same span from its end.
// Fades are baked into the PCM when the sound loads (attack_bake.h).
struct Transient { const int16_t* pcm = nullptr; uint32_t length = 0, position = 0, rate = 1u << 16; float gain = kPcmScale, gainStep=0; bool reverse=false; };
template<bool Stereo = false, bool Reverse = false>
inline void renderTransient(Transient& t, float* __restrict left, unsigned n, float* __restrict right = nullptr) {
  if(!t.pcm||t.length<2||!t.rate)return;
  const uint32_t end = (t.length - 1) << 16; uint32_t p = t.position;
  if (p >= end) return;
  const uint32_t rate = t.rate, remaining = (end - p + rate - 1) / rate;
  const unsigned count = remaining < n ? remaining : n;
  const int16_t* const pcm = t.pcm; float g = t.gain * kTapScale;const float dg=t.gainStep*kTapScale;
  for (unsigned k = 0; k < count; ++k) {
    const uint32_t q = Reverse ? end - p : p;
    if constexpr (Stereo) {
      const auto* at = pcm + 2 * (q >> 16);
      const uint32_t a = pairAt(at), b = pairAt(at + 2), w = weights(q, 16);
      left[k] += float(dual((a & 0xffffu) | (b << 16), w)) * g;
      right[k] += float(dual((a >> 16) | (b & 0xffff0000u), w)) * g;
    } else {
      left[k] += float(tap(pcm, q, 16)) * g;
    }
    g += dg;
    p += rate;
  }
  t.gain+=count*t.gainStep;
  t.position = count == n ? p : end;
}

// Per-voice TPT state-variable low-pass, for comparison with level blending.
struct Svf { float g = .2f, k = 1.f, s1 = 0, s2 = 0; };
inline void renderSvf(Svf& f, float* __restrict io, unsigned n) {
  const float a1 = 1.f / (1.f + f.g * (f.g + f.k)), a2 = f.g * a1, a3 = f.g * a2;
  float s1 = f.s1, s2 = f.s2;
  for (unsigned k = 0; k < n; ++k) {
    const float v3 = io[k] - s2, v1 = a1 * s1 + a2 * v3, v2 = s2 + a2 * s1 + a3 * v3;
    s1 = 2.f * v1 - s1; s2 = 2.f * v2 - s2; io[k] = v2;
  }
  f.s1 = s1; f.s2 = s2;
}
#undef WT_OSC_LOCALS
#undef WT_OSC_ADVANCE
#undef WT_OSC_STORE
}  // namespace WavetableDsp
