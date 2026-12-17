#include <algorithm>
#include <cassert>
#include <cmath>
#include <cstdlib>
#include <iostream>
#include <vector>
#include <type_traits>
#include "../firmware/audio/HexBoard_Audio/src/synth/wavetable_dsp.h"
#include "../firmware/audio/HexBoard_Audio/src/synth/attack_bake.h"
#include "../firmware/audio/HexBoard_Audio/src/synth/ensemble.h"
using namespace WavetableDsp;
using namespace SynthEnsemble;

// Numerical contracts for the candidate wavetable kernels: interpolation and
// shared phase geometry, warp/sync continuity, and bounded nonlinear stages.
int main() {
  // One frame pair, 2^bits samples plus guard; frame B is frame A inverted.
  constexpr unsigned bits = 8, n = 1u << bits;
  std::vector<int16_t> table(2 * (n + 1));
  for (unsigned i = 0; i <= n; ++i) {
    const double v = 30000 * std::sin(2 * M_PI * 3 * double(i % n) / n) * (i % 7 == 3 ? -1 : 1);
    table[i] = int16_t(v); table[n + 1 + i] = int16_t(-v);
  }
  const Frames f = frames(table.data(), bits, 0);
  assert(f.b == table.data() + n + 1 && f.shift == 32 - bits);

  // SMUAD pair interpolation matches exact linear interpolation (Q15 weights).
  double worst = 0;
  for (uint32_t phase = 0; phase < 0xFFFF0000u; phase += 0x00F1E3D5u) {
    const uint32_t i = phase >> f.shift; const double t = double(phase & ((1u << f.shift) - 1)) / double(1u << f.shift);
    const double expected = table[i] + t * (table[i + 1] - table[i]);
    worst = std::max(worst, std::abs(tap(f.a, phase, f.shift) * double(kTapScale) - expected));
  }
  assert(worst < 2.5);

  // One phase coordinate across levels: a half-length level reads the same position.
  std::vector<int16_t> coarse(n / 2 + 1);
  for (unsigned i = 0; i <= n / 2; ++i) coarse[i] = table[(2 * i) % n];
  for (uint32_t phase = 0x02000000u; phase < 0xF0000000u; phase += 0x10000000u)
    if (((phase >> (32 - bits)) & 1) == 0 && (phase & ((1u << (32 - bits)) - 1)) == 0)
      assert(tap(coarse.data(), phase, 32 - (bits - 1)) == tap(f.a, phase, f.shift));

  // Morph render equals the direct formula and preserves gain/morph ramps.
  Osc o; o.increment = 0x01234567u; o.gain = {kPcmScale, 0}; o.morph = {.25f, .001f};
  float out[128] = {};
  Osc copy = o; renderMorph(o, f, out, 128);
  for (unsigned k = 0; k < 128; ++k) {
    const double m = .25 + .001 * k;
    const double a = tap(f.a, copy.phase, f.shift) * double(kTapScale), b = tap(f.b, copy.phase, f.shift) * double(kTapScale);
    assert(std::abs(out[k] - (a + m * (b - a)) / 32768.0) < 1e-4);
    copy.phase += copy.increment;
  }
  assert(o.phase == copy.phase && std::abs(o.gain.value - kPcmScale) < 1e-9f && std::abs(o.morph.value - (.25f + .128f)) < 1e-4f);

  // Warp is continuous and monotonic; endpoints map to the frame endpoints.
  for (float knee : {.1f, .3f, .5f, .8f}) {
    const Warp w = warp(knee); uint32_t previous = 0;
    for (uint64_t p = 0; p < 0x100000000ull; p += 0x00100000ull) {
      const uint32_t y = warpPhase(uint32_t(p), w.knee, w.low, w.high);
      assert(y >= previous && y - previous <= uint32_t(0x00100000ull * (.5 / std::min(knee, 1 - knee)) + 4096)); previous = y;
    }
    assert(warpPhase(0, w.knee, w.low, w.high) == 0);
    assert(std::abs(int64_t(warpPhase(w.knee, w.knee, w.low, w.high)) - 0x80000000ll) < 65536);
    assert(warpPhase(0xFFFFFFFFu, w.knee, w.low, w.high) > 0xFFF00000u);
  }

  // Sync windows silence each grain exactly at its own reset, and the two
  // grains' weights always sum to one. Output stays continuous across resets.
  assert(unitWindow(0) == 0.f && std::abs(unitWindow(0x80000000u) - 1.f) < 1e-6f);
  Osc s; s.increment = uint32_t(220.0 / 44100 * 4294967296.0); s.gain = {kPcmScale, 0};
  std::vector<int16_t> smooth(2 * (n + 1));
  for (unsigned i = 0; i <= n; ++i) smooth[i] = smooth[n + 1 + i] = int16_t(30000 * std::sin(2 * M_PI * double(i % n) / n));
  const Frames sf = frames(smooth.data(), bits, 0);
  std::vector<float> sync(4096, 0.f); std::vector<bool> reset(4096, false);
  for (unsigned b = 0; b < 32; ++b) {
    Osc probe = s;
    for (unsigned k = 0; k < 128; ++k) { const uint32_t next = probe.phase + probe.increment;
      reset[128 * b + k] = next < probe.phase || (probe.phase < 0x80000000u && next >= 0x80000000u); probe.phase = next; }
    renderSync2(s, sf, uint32_t(3.37 * 65536), sync.data() + 128 * b, 128);
  }
  float atReset = 0, elsewhere = 0;
  for (unsigned k = 1; k + 1 < sync.size(); ++k) {
    const float d = std::abs(sync[k + 1] - sync[k]);
    if (reset[k]) atReset = std::max(atReset, d); else elsewhere = std::max(elsewhere, d);
  }
  assert(elsewhere > 0 && atReset <= 1.5f * elsewhere);

  // All warp controls move within the block. A held phase isolates control
  // discontinuities from ordinary oscillator motion. Splitting a block at
  // frame boundaries, and rendering pairs plus an odd copy, keeps the ramp.
  // A bend-up curve as phase offsets: the remapped phase 1 - (1 - x)^3, less x.
  float bend[kCurveSegments+1];for(unsigned i=0;i<=kCurveSegments;++i){const float x=float(i)/kCurveSegments,rest=1-x;bend[i]=1-rest*rest*rest-x;}
  auto sweep=[&](auto mode){
    constexpr unsigned Mode=decltype(mode)::value;
    UnisonCopy copies[3];for(auto& c:copies){c.phase=0x57000000;c.a=sf.a;c.b=sf.b;c.left=c.right=1.f/3;}
    UnisonCopy sliced[3];std::copy(copies,copies+3,sliced);
    UnisonShared u;u.shift=sf.shift;u.gain.value=kPcmScale;
    u.ratioQ24=1u<<24;u.curveDepth=u.duty=0;u.curve=bend;
    if constexpr(Mode==PhaseSync)u.warpStepQ24=(7u<<24)/128;
    if constexpr(Mode==PhaseCurve)u.warpStep=1.f/128;
    if constexpr(Mode==PhaseDuty)u.warpStep=(127.f/512)/128;
    UnisonShared split=u;float l[128]={},r[128]={},sl[128]={},sr[128]={};
    renderUnison<false,Mode>(copies,3,u,l,r,128);
    unsigned at=0;for(unsigned count:{17u,33u,78u}){renderUnison<false,Mode>(sliced,3,split,sl+at,sr+at,count);at+=count;}
    float jump=0;for(unsigned k=0;k<128;++k){assert(std::isfinite(l[k])&&std::fabs(l[k]-sl[k])<2e-5f&&l[k]==r[k]);if(k)jump=std::max(jump,std::fabs(l[k]-l[k-1]));}
    assert(jump<.12f);assert(std::fabs(u.curveDepth-split.curveDepth)<1e-5f&&u.ratioQ24==split.ratioQ24);
    const float last=l[127];float next[1]={},right[1]={};
    u.warpStepQ24=0;u.warpStep=0;renderUnison<false,Mode>(copies,3,u,next,right,1);assert(std::fabs(next[0]-last)<.12f);
  };
  sweep(std::integral_constant<unsigned,PhaseCurve>{});
  sweep(std::integral_constant<unsigned,PhaseDuty>{});sweep(std::integral_constant<unsigned,PhaseSync>{});

  // Transients stop exactly at the end without reading past the buffer.
  std::vector<int16_t> pcm(300, 1000);
  Transient t; t.pcm = pcm.data(); t.length = 300; t.rate = uint32_t(1.7 * 65536);
  float acc[128] = {}; unsigned blocks = 0;
  while (t.position < (t.length - 1) << 16 && blocks < 10) { renderTransient(t, acc, 128); ++blocks; }
  assert(blocks == 2 && t.position == (t.length - 1) << 16);
  // Reverse plays the same span from its end; the fades are a factor of where playback is.
  {
    std::vector<int16_t> ramp(65);for(unsigned i=0;i<ramp.size();++i)ramp[i]=int16_t(i*100);
    Transient f; f.pcm = ramp.data(); f.length = 64; f.rate = 1u << 16; f.gain = 1.f;
    Transient b = f; b.reverse = true;
    float fw[32] = {}, bw[32] = {};
    renderTransient(f, fw, 32); renderTransient<false, true>(b, bw, 32);
    for (unsigned k = 0; k < 32; ++k) { assert(std::fabs(fw[k] - float(k * 100)) < 1.5f); assert(std::fabs(bw[k] - float((63 - k) * 100)) < 1.5f); }
    assert(b.position == f.position && b.position == 32u << 16);
  }
  // Attack fades bake into the playing copy as the import editor shaped a clip,
  // and a new bake restores what the last one changed.
  {
    using namespace AttackBake;
    std::vector<int16_t> source(200), play;for(unsigned i=0;i<200;++i)source[i]=int16_t(10000+i);
    play=source;State state;
    // Frames 50..149; a 20-frame fade in and a 10-frame fade out (eighths of a frame).
    const Settings first{50,100,20*8,10*8,false};
    assert(bake(state,play.data(),source.data(),1,first)>0&&bake(state,play.data(),source.data(),1,first)==0);
    for(unsigned j=0;j<100;++j){const double f=std::min({1.0,j/20.0,(99-j)/10.0});assert(std::abs(play[50+j]-std::lround(source[50+j]*f))<=1);}
    for(unsigned i=0;i<50;++i)assert(play[i]==source[i]&&play[150+i]==source[150+i]);
    // Reverse fades in from the region's end; stereo shapes both channels.
    const Settings reversed{50,100,first.in,0,true};bake(state,play.data(),source.data(),1,reversed);
    for(unsigned j=0;j<100;++j){const double f=std::min(1.0,j/20.0);assert(std::abs(play[149-j]-std::lround(source[149-j]*f))<=1);}
    const Settings none{0,200,0,0,false};bake(state,play.data(),source.data(),1,none);assert(play==source);
    // Spread over steps, and changed halfway: the result is as if baked at once.
    {std::vector<int16_t> steps=source,once=source;State a,b;
     const Settings mid{0,200,100*8,60*8,false},last{20,150,30*8,5*8,true};
     plan(a,first);step(a,steps.data(),source.data(),1,7);assert(busy(a));
     plan(a,mid);for(unsigned n=0;n<3;++n)step(a,steps.data(),source.data(),1,25);
     plan(a,last);while(busy(a))assert(step(a,steps.data(),source.data(),1,16)<=16);
     bake(b,once.data(),source.data(),1,last);assert(steps==once);
     plan(a,none);while(busy(a))step(a,steps.data(),source.data(),1,9);assert(steps==source);}
    std::vector<int16_t> stereo(400,1000),out=stereo;State s2;bake(s2,out.data(),stereo.data(),2,Settings{0,200,0,65535,false}); // Longer than the region: all of it.
    assert(out[0]==1000&&out[1]==1000&&out[398]==0&&out[399]==0&&std::abs(out[200]-497)<=1&&out[200]==out[201]);
  }

  // A comb is passive even at maximum decay and while its read head moves.
  // It must not depend on saturation to hide a large resonant gain.
  std::vector<float> ring(1024, 0.f); Comb c; c.ring = ring.data(); c.delay = 200; c.frac = .3f; c.feedback = .99f; c.damp = .9f;
  Fold fold; fold.drive = 7.f; float peak = 0, foldPeak = 0;
  for (unsigned b = 0; b < 400; ++b) {
    float io[128], hot[128];
    for (unsigned k = 0; k < 128; ++k) io[k] = hot[k] = std::sin(.05f * (b * 128 + k)) * 3.f;
    c.delay = b & 1 ? 70 : 900;
    renderComb(c, io, 128); renderFoldAdaa(fold, hot, 128);
    for (unsigned k = 0; k < 128; ++k) { assert(std::isfinite(io[k]) && std::isfinite(hot[k])); peak = std::max(peak, std::abs(io[k])); foldPeak = std::max(foldPeak, std::abs(hot[k])); }
  }
  assert(peak <= 3.0001f && foldPeak <= 1.0001f);
  // Modal retuning must preserve energy, including low frequencies where an
  // output-history resonator used to gain tens of dB or surge on pitch changes.
  Modal<3> modal; double ref1[3] = {}, ref2[3] = {};
  const float ratios[3] = {1.f, 2.756f, 5.404f};
  for (unsigned j = 0; j < 3; ++j) { const float r = .999f, w = 2 * float(M_PI) * 220 * ratios[j] / 44100;
    modal.a1[j] = r * std::cos(w); modal.a2[j] = r * std::sin(w); modal.b[j] = (1 - r) / 3; }
  double energyEarly = 0, energyLate = 0;
  for (unsigned b = 0; b < 200; ++b) {
    const unsigned len = b % 3 == 2 ? 127 : 128; float io[128];
    for (unsigned k = 0; k < len; ++k) io[k] = b == 0 && k == 0 ? 1.f : 0.f;
    float in[128]; std::copy(io, io + len, in);
    renderModal(modal, io, len);
    for (unsigned k = 0; k < len; ++k) {
      double sum = 0;
      for (unsigned j = 0; j < 3; ++j) { const double v = modal.b[j] * in[k] + modal.a1[j] * ref1[j] - modal.a2[j] * ref2[j]; ref2[j] = modal.a2[j] * ref1[j] + modal.a1[j] * ref2[j]; ref1[j] = v; sum += 2 * v; }
      assert(std::abs(io[k] - sum) < 1e-5);
      (b < 10 ? energyEarly : energyLate) += sum * sum * (b < 10 || b >= 190);
    }
  }
  assert(energyLate < energyEarly * 1e-3);
  {
    Modal<1> body; body.s1[0] = .5f;
    for (unsigned block = 0; block < 400; ++block) {
      const float w = 2.f * float(M_PI) * (block & 1 ? 45.f : 15000.f) / 44100.f, radius = .9999f;
      body.a1[0] = radius * std::cos(w); body.a2[0] = radius * std::sin(w);
      const float before = std::hypot(body.s1[0],body.s2[0]);
      float io[127] = {}; renderModal(body,io,127);
      assert(std::hypot(body.s1[0],body.s2[0]) <= before * .988f);
      for (float x : io) assert(std::isfinite(x) && std::fabs(x) <= 1.f);
    }
  }
  // Normalized continuous excitation has the same gain across the keyboard.
  for (float hz : {45.f, 110.f, 440.f, 4000.f, 15000.f}) {
    Modal<1> body; const float radius = .999f, w = 2.f * float(M_PI) * hz / 44100.f;
    body.a1[0] = radius * std::cos(w); body.a2[0] = radius * std::sin(w); body.b[0] = 1.f - radius;
    double energy = 0;
    for (unsigned block = 0; block < 400; ++block) {
      float io[128]; for (unsigned k=0;k<128;++k) io[k] = std::sin(w * (block*128+k));
      renderModal(body,io,128);
      if (block >= 300) for (float x : io) energy += x*x;
    }
    const double level = std::sqrt(energy / 12800);
    assert(level > .69 && level < .73);
  }
  // Unison: paired rendering equals each copy rendered alone, for odd counts,
  // with and without level blending; ensemble with zero wet passes dry through.
  for (bool blend : {false, true}) {
    UnisonCopy copies[3], single[3]; UnisonShared shared;
    shared.shift = f.shift; shared.darkShift = f.shift + 1; shared.gain = {kPcmScale, 1e-7f}; shared.morphStep = .001f; shared.blend = {.3f, .002f};
    for (unsigned c = 0; c < 3; ++c) {
      copies[c].increment = 0x01000000u + c * 0x00012345u; copies[c].phase = c * 0x11111111u;
      copies[c].a = f.a; copies[c].b = f.b; copies[c].da = coarse.data(); copies[c].db = coarse.data();
      copies[c].morph = .2f + .05f * c; copies[c].left = .2f + .3f * c; copies[c].right = .8f - .3f * c; single[c] = copies[c];
    }
    float l[128] = {}, r[128] = {}, l2[128] = {}, r2[128] = {};
    UnisonShared s2 = shared;
    if (blend) renderUnison<true>(copies, 3, shared, l, r, 128); else renderUnison<false>(copies, 3, shared, l, r, 128);
    for (unsigned c = 0; c < 3; ++c) { if (blend) renderUnisonOne<true, PhasePlain>(single[c], s2, l2, r2, 128); else renderUnisonOne<false, PhasePlain>(single[c], s2, l2, r2, 128); }
    for (unsigned k = 0; k < 128; ++k) assert(std::abs(l[k] - l2[k]) < 1e-5f && std::abs(r[k] - r2[k]) < 1e-5f);
    for (unsigned c = 0; c < 3; ++c) assert(copies[c].phase == single[c].phase && std::abs(copies[c].morph - (.2f + .05f * c + .128f)) < 1e-4f);
    assert(std::abs(shared.gain.value - (kPcmScale + 128e-7f)) < 1e-6f);
  }
  {
    std::vector<float> ring(2048, 0.f); Ensemble<4> e; e.ring = ring.data(); e.dry = 1;
    for (unsigned t = 0; t < 4; ++t) { e.delay[t] = (300 + 50 * t) << 16; e.delayStep[t] = 0; }
    float L[128], R[128];
    for (unsigned k = 0; k < 128; ++k) { L[k] = std::sin(.1f * k); R[k] = -L[k]; }
    float L0[128]; std::copy(L, L + 128, L0);
    renderEnsemble(e, L, R, 128);
    for (unsigned k = 0; k < 128; ++k) assert(L[k] == L0[k]);
    // A tap at a whole-sample delay of 300 reproduces the mono input 300 samples later.
    Ensemble<1> one; std::vector<float> ring1(2048, 0.f); one.ring = ring1.data(); one.dry = 0; one.delay[0] = 300u << 16; one.left[0] = 1; one.right[0] = 0;
    std::vector<float> inL(1024), inR(1024, 0.f);
    for (unsigned k = 0; k < 1024; ++k) inL[k] = std::sin(.03f * k);
    std::vector<float> outL = inL, outR = inR;
    for (unsigned b = 0; b < 8; ++b) renderEnsemble(one, outL.data() + 128 * b, outR.data() + 128 * b, 128);
    for (unsigned k = 300; k < 1024; ++k) assert(std::abs(outL[k] - .5f * inL[k - 300]) < 1e-5f);
  }
  // Unison phase warps: a curve leaves the cycle's start fixed, follows its
  // table at full amount, half of it at half, and can carry a whole cycle of
  // offset (Mirror ends a cycle back at its start); smoothed Duty has no jump
  // larger than its 1/16-cycle ramp allows.
  {
    float bend[kCurveSegments + 1], mirror[kCurveSegments + 1];
    for (unsigned i = 0; i <= kCurveSegments; ++i) { const float x = float(i) / kCurveSegments, rest = 1 - x; bend[i] = 1 - rest * rest * rest - x; mirror[i] = std::clamp(1 - std::fabs(2 * x - 1) - x, -.999f, .999f); }
    UnisonShared u; u.curve = bend; u.curveDepth = 1; u.duty = 127.f / 512;
    assert(warpedPhase<PhaseCurve>(0, u) == 0);
    const auto cycles = [](uint32_t p) { return p / 4294967296.; };
    assert(std::fabs(cycles(warpedPhase<PhaseCurve>(0x80000000u, u)) - .875) < 1e-4 && std::fabs(cycles(warpedPhase<PhaseCurve>(0x40000000u, u)) - (1 - .75 * .75 * .75)) < 1e-4);
    u.curveDepth = .5f; assert(std::fabs(cycles(warpedPhase<PhaseCurve>(0x80000000u, u)) - .6875) < 1e-4);
    u.curveDepth = 0; assert(warpedPhase<PhaseCurve>(0x12345678u, u) == 0x12345678u);
    u.curve = mirror; u.curveDepth = 1;
    assert(std::fabs(cycles(warpedPhase<PhaseCurve>(0x40000000u, u)) - .5) < 1e-4 && std::fabs(cycles(warpedPhase<PhaseCurve>(0xc0000000u, u)) - .5) < 1e-3);
    // A drawn drive curve: the table between points, level beyond its end, and
    // an integral whose slope is the curve.
    DriveTable table; for (unsigned i = 0; i <= kCurveSegments; ++i) { const float x = float(i) / kCurveSegments; table.y[i] = x * (2 - x); table.area[i] = i ? table.area[i - 1] + (table.y[i - 1] + table.y[i]) * (.5f / kCurveSegments) : 0; }
    driveTable = &table;
    assert(driveCurve<ShapeCustom>(0) == 0 && std::fabs(driveCurve<ShapeCustom>(.5f) - .75f) < 1e-3f && std::fabs(driveCurve<ShapeCustom>(-.5f) + .75f) < 1e-3f && driveCurve<ShapeCustom>(3) == 1 && driveCurve<ShapeCustom>(-3) == -1);
    for (float x : {-2.5f, -.7f, -.01f, .2f, .93f, 1.4f}) { const float h = 1e-3f, slope = (driveIntegral<ShapeCustom>(x + h) - driveIntegral<ShapeCustom>(x - h)) / (2 * h); assert(std::fabs(slope - driveCurve<ShapeCustom>(x)) < 2e-2f); }
    Shaper drawn; resetDrive<ShapeCustom>(drawn); float dl[64], dr[64]; for (unsigned k = 0; k < 64; ++k) dl[k] = dr[k] = 1.5f * std::sin(k * .3f);
    renderDrive<ShapeCustom>(drawn, dl, dr, 64); for (unsigned k = 0; k < 64; ++k) assert(std::isfinite(dl[k]) && std::fabs(dl[k]) <= 1.25f && dl[k] == dr[k]);
    // An undistorted voice keeps its treble through Drive: within half a dB
    // at 10 kHz and 1.5 dB at 15 kHz, and never louder than it went in.
    for (const auto& [hz, loss] : {std::pair<float, float>{1000, .05f}, {10000, .5f}, {15000, 1.5f}}) {
      Shaper clean; resetDrive<ShapeHard>(clean); double in = 0, out = 0; unsigned phase = 0;
      for (unsigned b = 0; b < 40; ++b) {
        for (unsigned k = 0; k < 64; ++k, ++phase) { dl[k] = dr[k] = .5f * float(std::sin(phase * double(hz) * 6.283185307179586 / 44100)); if (b >= 4) in += dl[k] * dl[k]; }
        renderDrive<ShapeHard>(clean, dl, dr, 64); if (b >= 4) for (float y : dl) out += y * y;
      }
      const double db = 10 * std::log10(out / in); assert(db < .02 && db > -loss);
    }
    uint32_t previous = warpedPhase<PhaseDuty>(0, u); uint32_t worst = 0;
    for (uint64_t p = 1 << 20; p < 0x100000000ull; p += 1 << 20) {
      const uint32_t q = warpedPhase<PhaseDuty>(uint32_t(p), u), d = q - previous;
      worst = std::max(worst, std::min(d, uint32_t(0) - d)); previous = q;
    }
    // Step 2^20 phase; ramp slope adds at most 2 * duty * 16 * step.
    assert(worst <= uint32_t((1 << 20) * (1 + 2 * 127.f / 512 * 16)) + 64);
  }
  std::cout << "Wavetable DSP interpolation (worst " << worst << " LSB), level phase, warp, sync, transient, modal recursion/decay, unison pairing, ensemble delay and bounded comb/fold passed\n";
}
