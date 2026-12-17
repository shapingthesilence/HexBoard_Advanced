#pragma GCC optimize("O3")
#include <Arduino.h>
#include "wavetable_bench.h"
#include <atomic>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <new>
#include "audio_output_test.h"
#include "../synth/hot_path.h"
#include "../synth/wavetable_dsp.h"
#include "../synth/ensemble.h"
#include "../synth/wavetable_body.h"

// Each run renders kBlocks 128-frame blocks. Voices split between the cores
// exactly like the live renderers: core 0 takes the first half while core 1
// takes the rest, and the block ends when both join. Tables, voice state and
// outputs are allocated per run and freed before replying.
namespace {
using namespace WavetableDsp;
using namespace SynthEnsemble;
enum Kernel : uint8_t { KBase, KLevels, KCubic, KClassic, KWarp, KSync, KSync2, KSplit, KComb, KFold, KFoldNaive, KTransient, KSvf, KStage, KControl, KModal4, KModal8, KExciteComb, KExciteModal, KUnison, KUnisonLevels, KEnsemble2, KEnsemble4, KUnisonSvf, KBody4, KBody8, KernelCount };
const char* const kNames[KernelCount] = {"base","levels","cubic","classic","warp","sync","sync2","split","comb","fold","fold-naive","transient","svf","stage","control","modal4","modal8","excite-comb","excite-modal","unison","unison-levels","ensemble2","ensemble4","unison-svf","body4","body8"};
constexpr unsigned kBlock = 128, kFrames = 8, kBits = 11, kN = 1u << kBits, kMaxVoices = 32, kCombLength = 1024, kTransientLength = 8192;
constexpr float kDeadlineUs = kBlock * 1e6f / 44100.f;

struct Voice {
  Osc osc; Frames bright, dark, right, stagedFrames; Ramp blend; Comb comb; Svf svfRight; UnisonCopy copies[8]; UnisonShared unison; Modal<4> modal4; Modal<8> modal8; Fold fold; Svf svf; Transient transient; WavetableDsp::Warp warp;
  WavetableBody::State body;
  const int8_t* classic = nullptr; const int16_t* stageSource = nullptr; uint32_t ratio = 0;
  float drift = 0, driftVelocity = 0; uint32_t random = 1, step = 0, stepClock = 0;
};
struct Run {
  Kernel kernel = KBase; Voice* voices = nullptr; unsigned count = 0, split = 0;
  float* out[2][2] = {}; float* scratch[2] = {}; float* scratchRight[2] = {}; int16_t* staging[2] = {}; unsigned copies = 3;
  Ensemble<2> ensemble2; Ensemble<4> ensemble4;
};
Run run;
std::atomic<uint32_t> job{0};   // 0 idle, 1 core-1 half requested, 2 core-1 half finished.
std::atomic<bool> owned{false};

__attribute__((noinline)) void renderRange(unsigned core) {
  const unsigned begin = core ? run.split : 0, end = core ? run.count : run.split;
  float* L = run.out[core][0]; float* R = run.out[core][1]; float* s = run.scratch[core];
  for (unsigned k = 0; k < kBlock; ++k) L[k] = R[k] = 0;
  for (unsigned i = begin; i < end; ++i) {
    Voice& v = run.voices[i];
    switch (run.kernel) {
      case KBase: renderMorph(v.osc, v.bright, L, kBlock); break;
      case KLevels: renderLevels(v.osc, v.bright, v.dark, v.blend, L, kBlock); break;
      case KCubic: renderMorphCubic(v.osc, v.bright, L, kBlock); break;
      case KClassic: renderClassic(v.osc, v.classic, 32 - kBits, L, kBlock); break;
      case KWarp: renderWarp(v.osc, v.bright, v.warp, L, kBlock); break;
      case KSync: renderSync(v.osc, v.bright, v.ratio, L, kBlock); break;
      case KSync2: renderSync2(v.osc, v.bright, v.ratio, L, kBlock); break;
      case KSplit: renderSplit(v.osc, v.bright, v.right, L, R, kBlock); break;
      case KComb: case KFold: case KFoldNaive: case KSvf:
        for (unsigned k = 0; k < kBlock; ++k) s[k] = 0;
        renderMorph(v.osc, v.bright, s, kBlock);
        if (run.kernel == KComb) renderComb(v.comb, s, kBlock);
        else if (run.kernel == KFold) renderFoldAdaa(v.fold, s, kBlock);
        else if (run.kernel == KFoldNaive) renderFoldNaive(v.fold, s, kBlock);
        else renderSvf(v.svf, s, kBlock);
        for (unsigned k = 0; k < kBlock; ++k) L[k] += s[k];
        break;
      case KTransient:
        renderMorph(v.osc, v.bright, L, kBlock);
        if (v.transient.position >= (v.transient.length - 1) << 16) v.transient.position = 0;
        renderTransient(v.transient, L, kBlock);
        break;
      case KStage: {  // Worst case: every voice restages its frame pair every block.
        int16_t* dst = run.staging[core];
        memcpy(dst, v.stageSource, 2 * (kN + 3) * sizeof(int16_t));
        Frames f = v.stagedFrames; f.a = dst + 1; f.b = f.a + kN + 3;
        renderMorph(v.osc, f, L, kBlock);
        break;
      }
      case KControl: {  // Drift random walk plus a 16-step frame sequence, per block.
        v.random = v.random * 1664525u + 1013904223u;
        const float noise = float(int32_t(v.random)) * (1.f / 2147483648.f);
        v.driftVelocity = .95f * v.driftVelocity + .002f * noise;
        v.drift += v.driftVelocity; v.drift = v.drift > 1.f ? 1.f : v.drift < 0.f ? 0.f : v.drift;
        if (++v.stepClock >= 43) { v.stepClock = 0; v.step = (v.step + 1) & 15; }
        const float target = float(v.step) * (1.f / 16.f) + .1f * v.drift;
        v.osc.morph.step = (target - v.osc.morph.value) * (1.f / kBlock);
        renderMorph(v.osc, v.bright, L, kBlock);
        break;
      }
      case KUnison: renderUnison<false>(v.copies, run.copies, v.unison, L, R, kBlock); break;
      case KUnisonLevels: renderUnison<true>(v.copies, run.copies, v.unison, L, R, kBlock); break;
      case KUnisonSvf: {  // Unison into a per-voice stereo low-pass, then the mix.
        float* sr = run.scratchRight[core];
        for (unsigned k = 0; k < kBlock; ++k) s[k] = sr[k] = 0;
        renderUnison<true>(v.copies, run.copies, v.unison, s, sr, kBlock);
        renderSvf(v.svf, s, kBlock); renderSvf(v.svfRight, sr, kBlock);
        for (unsigned k = 0; k < kBlock; ++k) { L[k] += s[k]; R[k] += sr[k]; }
        break;
      }
      case KEnsemble2: case KEnsemble4: renderMorph(v.osc, v.bright, L, kBlock); break;
      case KBody4: case KBody8: {
        float* sr=run.scratchRight[core];
        for(unsigned k=0;k<kBlock;++k)s[k]=sr[k]=0;
        renderMorph(v.osc,v.bright,s,kBlock);
        float excitation[kBlock];
        for(unsigned k=0;k<kBlock;++k)excitation[k]=sr[k]=s[k];
        if(run.kernel==KBody8)WavetableBody::render<true>(v.body,excitation,s,sr,kBlock,.7f,2.f);
        else WavetableBody::render<false>(v.body,excitation,s,sr,kBlock,.7f,2.f);
        for(unsigned k=0;k<kBlock;++k){L[k]+=s[k];R[k]+=sr[k];}
        break;
      }
      case KModal4: case KModal8: case KExciteComb: case KExciteModal: {
        // Exciters: the wavetable plus a one-shot transient feed one resonator.
        for (unsigned k = 0; k < kBlock; ++k) s[k] = 0;
        renderMorph(v.osc, v.bright, s, kBlock);
        if (run.kernel == KExciteComb || run.kernel == KExciteModal) {
          if (v.transient.position >= (v.transient.length - 1) << 16) v.transient.position = 0;
          renderTransient(v.transient, s, kBlock);
        }
        if (run.kernel == KModal8) renderModal(v.modal8, s, kBlock);
        else if (run.kernel == KExciteComb) renderComb(v.comb, s, kBlock);
        else renderModal(v.modal4, s, kBlock);
        for (unsigned k = 0; k < kBlock; ++k) L[k] += s[k];
        break;
      }
      default: break;
    }
  }
}

void* allocate(size_t bytes, bool psram) { return psram ? pmalloc(bytes) : malloc(bytes); }

struct Result { uint32_t blocks = 0, meanUs = 0, maxUs = 0, core0MeanUs = 0, setupMs = 0; bool ok = false; const char* reason = "ok"; };

Result measure(Kernel kernel, unsigned voices, unsigned cores, bool psram, unsigned blocks, unsigned copies) {
  Result result; const uint32_t setupBegin = millis();
  void* blocksToFree[8] = {}; unsigned owned_ = 0;
  auto take = [&](size_t bytes, bool inPsram) -> void* { void* p = allocate(bytes, inPsram); if (p) blocksToFree[owned_++] = p; return p; };
  const size_t brightStride = kN + 3, darkStride = kN / 2 + 1;
  auto* bright = static_cast<int16_t*>(take(brightStride * kFrames * sizeof(int16_t), psram));
  auto* dark = static_cast<int16_t*>(take(darkStride * kFrames * sizeof(int16_t), psram));
  auto* classic = static_cast<int8_t*>(take((kN + 1) * kFrames, psram));
  auto* transient = static_cast<int16_t*>(take(kTransientLength * sizeof(int16_t), psram));
  auto* voiceState = static_cast<Voice*>(take(sizeof(Voice) * voices, false));
  auto* outputs = static_cast<float*>(take(sizeof(float) * kBlock * 8, false));
  auto* combs = (kernel == KComb || kernel == KExciteComb) ? static_cast<float*>(take(sizeof(float) * kCombLength * voices, false)) : nullptr;
  auto* ensembleRing = (kernel == KEnsemble2 || kernel == KEnsemble4) ? static_cast<float*>(take(2048 * sizeof(float), false)) : nullptr;
  auto* staging = kernel == KStage ? static_cast<int16_t*>(take(2 * 2 * (kN + 3) * sizeof(int16_t), false)) : nullptr;
  if (!bright || !dark || !classic || !transient || !voiceState || !outputs || ((kernel == KComb || kernel == KExciteComb) && !combs) || (kernel == KStage && !staging)) {
    for (unsigned i = 0; i < owned_; ++i) free(blocksToFree[i]);
    result.reason = "allocation"; return result;
  }
  // Bright level: one leading and two trailing guards for Hermite; linear
  // kernels index from the same +1 origin with stride kN + 3.
  for (unsigned f = 0; f < kFrames; ++f) {
    int16_t* frame = bright + brightStride * f;
    for (unsigned i = 0; i < brightStride; ++i) {
      const float x = float(int(i) - 1) / float(kN); float v = 0;
      for (unsigned h = 1; h <= 24; ++h) v += sinf(6.2831853f * h * x + .7f * f) / float(h);
      frame[i] = int16_t(v * 9000.f);
    }
    for (unsigned i = 0; i < darkStride; ++i) {
      const float x = float(i) / float(kN / 2); float v = 0;
      for (unsigned h = 1; h <= 12; ++h) v += sinf(6.2831853f * h * x + .7f * f) / float(h);
      dark[darkStride * f + i] = int16_t(v * 9000.f);
    }
    for (unsigned i = 0; i <= kN; ++i) classic[(kN + 1) * f + i] = int8_t(bright[brightStride * f + 1 + i] >> 8);
  }
  for (unsigned i = 0; i < kTransientLength; ++i) transient[i] = int16_t(int32_t(i * 2654435761u) >> 20) * (kTransientLength - i) / kTransientLength;
  if (combs) memset(combs, 0, sizeof(float) * kCombLength * voices);
  for (unsigned i = 0; i < voices; ++i) {
    Voice& v = *new (voiceState + i) Voice{};
    const float note = 36.f + float((i * 7) % 48), hz = 440.f * powf(2.f, (note - 69.f) / 12.f);
    v.osc.increment = uint32_t(hz / 44100.f * 4294967296.f); v.osc.incrementStep = 1;
    v.osc.phase = i * 0x1234567u; v.osc.gain = {.05f * kPcmScale, 1e-12f}; v.osc.morph = {.3f, 1e-6f};
    const unsigned frame = i % (kFrames - 1), other = (i + 3) % (kFrames - 1);
    auto level = [&](int16_t* base, size_t stride, unsigned bits, unsigned index) {
      Frames f = frames(base, bits, 0); f.a = base + stride * index + (stride == brightStride ? 1 : 0); f.b = f.a + stride; return f; };
    v.bright = level(bright, brightStride, kBits, frame); v.right = level(bright, brightStride, kBits, other);
    v.dark = level(dark, darkStride, kBits - 1, frame); v.blend = {.25f, 1e-6f};
    v.classic = classic + (kN + 1) * frame; v.warp = warp(.3f); v.ratio = uint32_t(2.37f * 65536.f);
    if (combs) { v.comb.ring = combs + kCombLength * i; v.comb.mask = kCombLength - 1; const float period = 44100.f / hz;
      const float d = period < kCombLength - 4 ? period : period * .5f; v.comb.delay = uint32_t(d); v.comb.frac = d - float(v.comb.delay); v.comb.feedback = .92f; v.comb.damp = .45f; }
    {  // Bell-like modal ratios; stable poles below Nyquist.
      const float ratios[8] = {1.f, 2.756f, 5.404f, 8.933f, 1.594f, 2.136f, 3.156f, 4.f};
      for (unsigned j = 0; j < 8; ++j) {
        const float f = hz * ratios[j] < 18000.f ? hz * ratios[j] : 18000.f, r = .9995f - .0002f * j, w = 6.2831853f * f / 44100.f;
        const float a1 = r * cosf(w), a2 = r * sinf(w), b = (1.f - r) / 8.f;
        if (j < 4) { v.modal4.a1[j] = a1; v.modal4.a2[j] = a2; v.modal4.b[j] = b; }
        v.modal8.a1[j] = a1; v.modal8.a2[j] = a2; v.modal8.b[j] = b;
      }
    }
    for(unsigned j=0;j<4;++j){auto& m=v.body.modes[j];for(unsigned b=0;b<2;++b)WavetableBody::prepare(m.poles[b],hz*(1.f+j)*(1.f+.02f*b),.3f+.2f*j,WavetableBody::poleRadius(.3f+.2f*j));m.feed=.002f;m.air=.008f;m.left=.5f;m.right=.8f;m.target[0]=.15f;m.target[1]=.1f;}
    v.svfRight = v.svf; v.svfRight.g = .3f; v.svfRight.k = .7f;
    v.fold.drive = 3.f; v.svf.g = .3f; v.svf.k = .7f;
    v.transient.pcm = transient; v.transient.length = kTransientLength; v.transient.rate = uint32_t((1.f + .03f * i) * 65536.f); v.transient.position = (i * 97) << 16;
    for (unsigned c = 0; c < 8; ++c) {  // Detune spread +-25 cents, frame spread, alternating pan.
      UnisonCopy& u = v.copies[c]; const float cents = (float(c) - 3.5f) * (50.f / 7.f);
      u.increment = uint32_t(float(v.osc.increment) * powf(2.f, cents / 1200.f)); u.phase = v.osc.phase + c * 0x2468ACE1u;
      const unsigned fc = (frame + c) % (kFrames - 1);
      u.a = bright + brightStride * fc + 1; u.b = u.a + brightStride; u.da = dark + darkStride * fc; u.db = u.da + darkStride;
      const float pan = (c & 1) ? .75f : .25f; u.left = (1.f - pan) * .4f; u.right = pan * .4f;
    }
    v.unison.shift = 32 - kBits; v.unison.darkShift = 32 - (kBits - 1); v.unison.gain = v.osc.gain; v.unison.morphStep = v.osc.morph.step; v.unison.blend = {.25f, 1e-6f};
    for (auto& u : v.copies) u.morph = v.osc.morph.value;
    v.stageSource = bright + brightStride * frame; v.stagedFrames = v.bright; v.random = 0x9e3779b9u * (i + 1);
  }
  if (ensembleRing) {
    memset(ensembleRing, 0, 2048 * sizeof(float));
    auto prepare = [&](auto& e, unsigned taps) {
      e.ring = ensembleRing; e.mask = 2047; e.dry = .7f;
      for (unsigned t = 0; t < taps; ++t) { e.delay[t] = uint32_t((300.f + 97.f * t) * 65536.f); e.delayStep[t] = (t & 1) ? uint32_t(-37) : 41u;
        e.left[t] = (t & 1) ? .15f : .45f; e.right[t] = (t & 1) ? .45f : .15f; } };
    prepare(run.ensemble2, 2); prepare(run.ensemble4, 4);
  }
  run.copies = copies;
  run.kernel = kernel; run.voices = voiceState; run.count = voices; run.split = cores > 1 ? (voices + 1) / 2 : voices;
  for (unsigned c = 0; c < 2; ++c) { run.out[c][0] = outputs + kBlock * (c * 4); run.out[c][1] = outputs + kBlock * (c * 4 + 1); run.scratch[c] = outputs + kBlock * (c * 4 + 2); run.scratchRight[c] = outputs + kBlock * (c * 4 + 3);
    run.staging[c] = staging ? staging + c * 2 * (kN + 3) : nullptr; }
  result.setupMs = millis() - setupBegin;

  owned.store(true, std::memory_order_release); __sev();
  uint64_t total = 0, core0Total = 0; uint32_t worst = 0; float sink = 0;
  for (unsigned b = 0; b < blocks + 4; ++b) {
    const uint32_t start = time_us_32();
    const bool dual = cores > 1 && run.split < run.count;
    if (dual) { job.store(1, std::memory_order_release); __sev(); }
    renderRange(0);
    const uint32_t core0 = time_us_32() - start;
    if (dual) while (job.load(std::memory_order_acquire) != 2) tight_loop_contents();
    if (kernel == KEnsemble2 || kernel == KEnsemble4) {  // Global stage on core 0 after the join.
      for (unsigned k = 0; k < kBlock; ++k) { run.out[0][0][k] += run.out[1][0][k]; run.out[0][1][k] += run.out[1][1][k]; }
      if (kernel == KEnsemble2) renderEnsemble(run.ensemble2, run.out[0][0], run.out[0][1], kBlock);
      else renderEnsemble(run.ensemble4, run.out[0][0], run.out[0][1], kBlock);
    }
    const uint32_t elapsed = time_us_32() - start;
    job.store(0, std::memory_order_relaxed);
    sink += run.out[0][0][b & 127] + run.out[1][0][b & 127];
    if (b < 4) continue;  // Warm caches and comb/fold state.
    total += elapsed; core0Total += core0; if (elapsed > worst) worst = elapsed;
  }
  owned.store(false, std::memory_order_release);
  for (unsigned i = 0; i < owned_; ++i) free(blocksToFree[i]);
  result.blocks = blocks; result.meanUs = uint32_t(total / blocks); result.maxUs = worst; result.core0MeanUs = uint32_t(core0Total / blocks);
  result.ok = std::isfinite(sink); if (!result.ok) result.reason = "nonfinite";
  return result;
}

bool token(const char*& p, char* out, size_t size) {
  while (*p == ',') ++p;
  size_t n = 0; while (*p && *p != ',') { if (n + 1 < size) out[n++] = *p; ++p; }
  out[n] = 0; return n > 0;
}
}  // namespace

namespace WavetableBench {
bool worker() {
  if (!owned.load(std::memory_order_acquire)) return false;
  if (job.load(std::memory_order_acquire) == 1) { renderRange(1); job.store(2, std::memory_order_release); }
  return true;
}

// wtbench KERNEL[,VOICES 1-32[,CORES 1-2[,sram|psram]]] (one diagnostic argument)
void command(const char* args, Stream& out) {
  if (AudioOutputTest::active()) { out.println("wtbench,result=refused,reason=stop_audio_first"); return; }
  char name[16] = {}, text[8] = {};
  const char* p = args ? args : "";
  if (!token(p, name, sizeof(name))) {
    out.print("wtbench,kernels="); for (unsigned i = 0; i < KernelCount; ++i) { if (i) out.print('|'); out.print(kNames[i]); } out.println();
    return;
  }
  unsigned kernel = 0; while (kernel < KernelCount && strcmp(name, kNames[kernel])) ++kernel;
  unsigned voices = 16, cores = 2; bool psram = false;
  if (token(p, text, sizeof(text))) voices = strtoul(text, nullptr, 10);
  if (token(p, text, sizeof(text))) cores = strtoul(text, nullptr, 10);
  if (token(p, text, sizeof(text))) psram = !strcmp(text, "psram");
  unsigned copies = 3; if (token(p, text, sizeof(text))) copies = strtoul(text, nullptr, 10);
  if (!copies || copies > 8) { out.println("wtbench,result=refused,reason=copies"); return; }
  if (kernel >= KernelCount || !voices || voices > kMaxVoices || !cores || cores > 2) { out.println("wtbench,result=refused,reason=arguments"); return; }
  const Result r = measure(Kernel(kernel), voices, cores, psram, 344, copies);
  const unsigned perCore = cores > 1 ? (voices + 1) / 2 : voices;
  out.print("wtbench,kernel="); out.print(kNames[kernel]); out.print(",voices="); out.print(voices);
  out.print(",cores="); out.print(cores); out.print(",copies="); out.print(copies); out.print(",tables="); out.print(psram ? "psram" : "sram");
  out.print(",result="); out.print(r.ok ? "ok" : "fail"); out.print(",reason="); out.print(r.reason);
  out.print(",blocks="); out.print(r.blocks); out.print(",mean_us="); out.print(r.meanUs); out.print(",max_us="); out.print(r.maxUs);
  out.print(",core0_mean_us="); out.print(r.core0MeanUs);
  out.print(",cycles_per_voice_sample="); out.print(r.blocks ? float(r.meanUs) * float(rp2040.f_cpu() / 1000000) / float(perCore * kBlock) : 0.f, 1);
  out.print(",deadline_pct="); out.print(100.f * float(r.maxUs) / kDeadlineUs, 1);
  out.print(",setup_ms="); out.println(r.setupMs);
}
}  // namespace WavetableBench
