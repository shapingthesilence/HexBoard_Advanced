#include "speed.h"
#include "rack_input_gain.h"
#include "saturation.h"
#include "hot_path.h"
#include "rack.h"
#include "failure_probe.h"
#include "render_job.h"
#include <algorithm>
#include <cmath>
#include <cstring>
#include <new>

namespace SynthRack {
// EQ: a low shelf, two bells and a high shelf, each a biquad. Every
// coefficient is worked out when a setting has moved.
struct Bell { float b0 = 1, b1 = 0, b2 = 0, a1 = 0, a2 = 0; };
struct Eq { Bell band[4]; };  // Low shelf, bell 1, bell 2, high shelf.
constexpr unsigned kEqValues = 12;  // Row 7, row 10 and the first two of rows 11 and 12.
}
namespace {
using MusicalSpi::FxRack;
using SynthRack::Eq;
using SynthRack::Bell;
SynthRack::State* state = nullptr;
bool splitRuns = true;  // Diagnostic A/B switch; see SynthRack::split.
uint16_t tempoBpm10 = 1200;  // Outlives a rack: the clock sends a tempo only when it changes.
// The longest ensemble tap is about 20.3 ms (base plus depth), ~900 frames.
constexpr unsigned kEnsembleFrames = SynthEnsemble::kRingFrames;

constexpr int kRate = SynthAudio::kSampleRate;
using SynthDelay::Line;
// The chorus line: a power of two long, so its taps wrap with a mask.
constexpr int kChorusBits = 9, kChorusFrames = 1 << kChorusBits, kChorusDelay = kChorusFrames / 2;
Line* chorusLine() {
  auto* line = static_cast<Line*>(SynthMemory::allocateWith(sizeof(Line) + kChorusFrames * sizeof(Fixed::Sample), SynthMemory::kPreferEngineRam));
  if (!line) return nullptr;
  line->samples = reinterpret_cast<Fixed::Sample*>(line + 1); line->len = kChorusFrames; line->delay = kChorusDelay; line->write = 0;
  std::memset(line->samples, 0, kChorusFrames * sizeof(Fixed::Sample));
  return line;
}
void clearDelay(Line* line) {
  if (line) { std::memset(line->samples, 0, line->len * sizeof(Fixed::Sample)); line->write = 0; }
}
#if defined(__GNUC__) && !defined(__clang__)
#pragma GCC push_options
#pragma GCC optimize ("O3")
#endif
// The chorus's per-sample kernel, on both cores: one block through the line,
// read at a tap that mod moves around the line's centre (0 the centre, 1 twice
// as far, -1 none) and mixed back over the input. scale flips the sweep for
// the other channel. The tap position carries 22 fractional bits and reads
// between samples in a straight line. After AMY's variable delay
// (shorepine/amy, MIT; see third_party/amy).
#if defined(ARDUINO_ARCH_RP2040)
__attribute__((section(".hb_rack_code.chorus_delay_kernel"), noinline))
#endif
void chorusDelay(Fixed::Sample* block, Line* line, const Fixed::Sample* mod, Fixed::Sample scale, unsigned frames) {
  constexpr uint32_t mask = kChorusFrames - 1;
  Fixed::Sample* const delay = line->samples;
  uint32_t write = uint32_t(line->write);
  const Fixed::Sample centre = Fixed::Sample(line->delay) << (Fixed::kFractionBits - kChorusBits), span = Fixed::multiply(centre, scale);
  while (frames--) {
    const Fixed::Sample in = *block;
    // Position as a fraction of the line in 31 bits, wrapping with the line.
    const uint32_t position = (write << (31 - kChorusBits)) - (uint32_t(centre + Fixed::multiply(span, *mod++)) << 8);
    const uint32_t index = (position << 1) >> (32 - kChorusBits);
    const Fixed::Sample fraction = Fixed::Sample((position << (kChorusBits + 1)) >> 9);
    const Fixed::Sample here = delay[index], next = delay[(index + 1) & mask];
    *block++ = in + here + Fixed::multiply(next - here, fraction);
    delay[write] = in; write = (write + 1) & mask;
  }
  line->write = int(write);
}
#if defined(__GNUC__) && !defined(__clang__)
#pragma GCC pop_options
#endif
void clearFx(unsigned id) {
  auto& s = *state;
  if (id == 4) for (auto* line : s.chorus) clearDelay(line);
  if (id == 3) s.volumeSteps.clear();
  if (id == 5) s.filter.clear();
  if (id == 2) s.reverb.clear();
  if (id == SynthFx::kEnsemble) { std::fill_n(s.ensembleRing, kEnsembleFrames, 0.f); s.ensemble2.write = s.ensemble4.write = 0; }
  if (id == SynthFx::kEq) std::memset(s.eq, 0, sizeof(s.eq));
  if (id == SynthFx::kCrusher) std::memset(s.crush, 0, sizeof(s.crush));
  if (id == SynthFx::kDelay) s.delay.clear();
}
void configure() {
  const auto& values = state->activeFx.values;
  ModSpring::shared.config.resolve(values[SynthFx::kSpringRow][SynthFx::kSpringInput], values[SynthFx::kEqRow4][SynthFx::kSpringDirection],
                                   values[SynthFx::kSpringRow][SynthFx::kSpringReturn], values[SynthFx::kSpringRow][SynthFx::kSpringWeight], values[SynthFx::kSpringRow][SynthFx::kSpringBounce]);
  state->outputGain = SynthFx::inputGain(state->activeFx.values[SynthFx::kOutputRow][SynthFx::kOutputGain]);
  PressureStep::soundStep = PressureStep::coefficient(SynthRack::kBlock, SynthAudio::kSampleRate, PressureStep::seconds(values[SynthFx::kPressureRow][SynthFx::kPressureSmoothing]));
  RackInputGain::controls.configure(state->activeFx);
  if (state->host.configured) state->host.configured(state->activeFx);
}
// The distortion's wet level: Output times the automatic Drive trim, as a
// fraction of kDistortionLevelScale. It is smoothed in the Output value's slot
// (the raw word is not a level and nothing else reads its smoothed copy).
constexpr float kDistortionLevelScale = 8.f;  // Output's full +18 dB.
// Control rate: called from the block only when Drive or Output has moved.
#if defined(ARDUINO_ARCH_RP2040)
__attribute__((noinline))
#endif
float distortionLevel(const FxRack& rack, float drive) {
  return SynthFx::distortionOutput(rack.values[0][SynthFx::kDistortionOutput]) * SynthFx::distortionTrim(std::clamp(drive, 0.f, 1.f)) / kDistortionLevelScale;
}
// Control rate: the delay's times, from a note length (0: none) and the tempo
// or from Time, then the sides' Skew and Offset. Called when one of them has
// moved; the lengths are a flash table.
#if defined(ARDUINO_ARCH_RP2040)
__attribute__((noinline,noclone))
#endif
void delayTime(unsigned division, unsigned bpm10, float time, unsigned offset, unsigned skew, float seconds[4]) {
  SynthFx::delayTimes(division, bpm10, time, offset, skew, seconds);
}
Bell peaking(float gain, float hz, float q) {
  Bell bell; const float amplitude = std::sqrt(gain), w = 6.283185307f * std::min(hz, 20000.f) / kRate;
  const float alpha = std::sin(w) / (2 * q), cosine = std::cos(w), scale = 1 / (1 + alpha / amplitude);
  bell.b0 = (1 + alpha * amplitude) * scale; bell.b1 = bell.a1 = -2 * cosine * scale; bell.b2 = (1 - alpha * amplitude) * scale; bell.a2 = (1 - alpha / amplitude) * scale;
  return bell;
}
// Second-order shelf: gain below the corner (low) or above it (high), unity
// on the other side. Above Q 0.71 it overshoots at the corner.
Bell shelf(bool high, float gain, float hz, float q) {
  Bell band; const float amplitude = std::sqrt(gain), w = 6.283185307f * std::min(hz, 20000.f) / kRate;
  const float cosine = (high ? -1 : 1) * std::cos(w), beta = std::sqrt(amplitude) * std::sin(w) / q;
  const float plus = amplitude + 1, minus = amplitude - 1, scale = 1 / (plus + minus * cosine + beta), sign = high ? -1 : 1;
  band.b0 = amplitude * (plus - minus * cosine + beta) * scale; band.b1 = sign * 2 * amplitude * (minus - plus * cosine) * scale;
  band.b2 = amplitude * (plus - minus * cosine - beta) * scale;
  band.a1 = sign * -2 * (minus + plus * cosine) * scale; band.a2 = (plus + minus * cosine - beta) * scale;
  return band;
}
// v: low gain, bell 1 gain, bell 1 frequency, high gain, low corner, high
// corner, bell 1 Q, bell 2 gain, bell 2 frequency, bell 2 Q, low Q, high Q.
#if defined(ARDUINO_ARCH_RP2040)
__attribute__((noinline))
#endif
Eq resolveEq(const float* v) {
  Eq eq;
  eq.band[0] = shelf(false, SynthFx::eqGain(v[0]), SynthFx::eqLowHz(v[4]), SynthFx::eqShelfQ(v[10]));
  eq.band[1] = peaking(SynthFx::eqGain(v[1]), SynthFx::eqBellHz(v[2]), SynthFx::eqQ(v[6]));
  eq.band[2] = peaking(SynthFx::eqGain(v[7]), SynthFx::eqBellHz(v[8]), SynthFx::eqQ(v[9]));
  eq.band[3] = shelf(true, SynthFx::eqGain(v[3]), SynthFx::eqHighHz(v[5]), SynthFx::eqShelfQ(v[11]));
  return eq;
}
void resetSmoothing() {
  for (unsigned id = 0; id < MusicalSpi::kFxRows; ++id) for (unsigned j = 0; j < MusicalSpi::kFxParameters; ++j)
    state->fxSmoothed[id][j] = state->activeFx.values[id][j] / 65535.f;
  state->fxSmoothed[0][SynthFx::kDistortionOutput] = distortionLevel(state->activeFx, state->fxSmoothed[0][0]);
  state->outputGain = SynthFx::inputGain(state->activeFx.values[SynthFx::kOutputRow][SynthFx::kOutputGain]);
}
void commit() {
  auto& s = *state; s.fxStaging = false;
  if (!SynthFx::validRoutes([&](unsigned t, unsigned source) { return s.stagedFx.routes[t][source]; }) || !MusicalSpi::validFxValues(s.stagedFx)) { ++s.stats.rejected; return; }
  // Order, bypass, distortion character and ensemble voice changes
  // cross-fade; other values apply directly.
  const auto& next = s.stagedFx; const auto& now = s.activeFx;
  if (s.fxPending || MusicalSpi::fxOrder(next) != MusicalSpi::fxOrder(now) || next.values[0][2] != now.values[0][2] || next.values[SynthFx::kEnsemble][2] != now.values[SynthFx::kEnsemble][2] ||
      next.values[SynthFx::kEqRow4][SynthFx::kBypass] != now.values[SynthFx::kEqRow4][SynthFx::kBypass]) {
    s.pendingFx = s.stagedFx; s.fxPending = true;
  } else { s.activeFx = s.stagedFx; configure(); }
}
// Ensemble: alternately panned taps of a mono sum through slowly modulated
// delays. Mix 0.5 with two voices reproduces the former wavetable ensemble
// (dry 0.82, wet 0.6 split across taps). Rate scales the tap LFOs 0.5-2x.
// Frames split across the two cores (see renderEnsembleSpan): each core
// converts, writes the ring and renders its own span, so output is identical
// to one core. One out-of-line SRAM copy per tap count serves both cores.
struct EnsembleSplit { const void* ensemble = nullptr; Fixed::Sample* samples = nullptr; float* left = nullptr; float* right = nullptr; unsigned len = 0, half = 0; };
EnsembleSplit ensembleSplit;
static_assert(SynthEnsemble::minDelayMs() * 1e-3f * kRate > SynthRack::kBlock, "taps must not read the block being written");
// The block's writes land kRingFrames back, just past the oldest frame (one
// whole sample beyond the longest delay) that its first taps read.
static_assert(SynthEnsemble::maxDelayMs(4) * 1e-3f * kRate <= SynthEnsemble::kRingFrames - SynthRack::kBlock,
              "a block's ring writes must not overwrite frames its first taps still read");
template<unsigned Taps> HB_RACK_HOT __attribute__((noinline, noclone)) void ensembleSpan(unsigned first, unsigned count) {
  const auto& w = ensembleSplit; Fixed::Sample* x = w.samples; const unsigned len = w.len;
  for (unsigned i = first; i < first + count; ++i) { w.left[i] = Fixed::to(x[i]); w.right[i] = Fixed::to(x[i + len]); }
  SynthEnsemble::renderEnsembleSpan(*static_cast<const SynthEnsemble::Ensemble<Taps>*>(w.ensemble), w.left, w.right, first, count);
  for (unsigned i = first; i < first + count; ++i) { x[i] = Fixed::from(w.left[i]); x[i + len] = Fixed::from(w.right[i]); }
}
template<unsigned Taps> HB_RACK_HOT void ensembleUpper() { ensembleSpan<Taps>(ensembleSplit.half, ensembleSplit.len - ensembleSplit.half); }
// Ensemble: alternately panned taps of a mono sum through slowly modulated
// delays. Mix 0.5 with two voices reproduces the former wavetable ensemble
// (dry 0.82, wet 0.6 split across taps). Rate scales the tap LFOs 0.5-2x.
template<unsigned Taps> void ensemble(SynthEnsemble::Ensemble<Taps>& e, Fixed::Sample* samples, unsigned len, const float* v) {
  auto& s = *state;
  SynthEnsemble::prepare(e,s.ensemblePhase,len,kRate,v[0],v[1],std::exp2(2*(v[3]-.5f)),
                        [](float phase){return std::sin(phase);});
  float left[SynthRack::kBlock], right[SynthRack::kBlock];
  ensembleSplit = {&e, samples, left, right, len, splitRuns ? len / 2 : len};
  if (ensembleSplit.half < len) { SynthRender::job.start(ensembleUpper<Taps>); ensembleSpan<Taps>(0, ensembleSplit.half); SynthRender::job.join(); }
  else ensembleSpan<Taps>(0, len);
  SynthEnsemble::advance(e, len);
}
}  // namespace

namespace SynthRack {
bool begin(const Host& host, State* memory, bool delayLines, SynthReverb::State* room) {
  end();
  void* storage = memory ? static_cast<void*>(memory) : SynthMemory::allocate(sizeof(State));
  if (!storage) { FailureProbe::note(7); return false; }
  FailureProbe::mark(7);
  state = new (storage) State{};
  state->ownsMemory = memory == nullptr; state->host = host;
  // The small fixed buffers come first. The reverb's delay lines take whatever
  // is left in large pieces; asked for last, a 4 KiB ring could find the
  // remaining memory split into spans too small for it and refuse the start.
  for (auto& line : state->chorus) line = chorusLine();
  state->ensembleRing = static_cast<float*>(SynthMemory::allocateWith(kEnsembleFrames * sizeof(float), SynthMemory::kPreferEngineRam));
  void* const delayTransfer = delayLines ? SynthMemory::allocateWith(sizeof(RackDelay::Transfer), SynthMemory::kPreferEngineRam) : nullptr;
  const bool delayReady = RackDelay::begin(state->delay, delayTransfer);
  if (!state->chorus[0] || !state->chorus[1] || !state->ensembleRing) { FailureProbe::note(9); end(); return false; }
  FailureProbe::mark(9);
  // A borrowed room is the engine's to allocate and free.
  if (room && room->buffer) { state->reverb.buffer = room->buffer; state->borrowsRoom = true; }
  if (!state->reverb.begin()) { FailureProbe::note(8); end(); return false; }
  FailureProbe::mark(8);
  // The delay's lines live in external RAM. Without them the effect passes
  // its input through, and the rest of the rack still starts.
  if (delayReady) {
    void* const lines = state->delay.transfer->lines = SynthMemory::allocateWith(RackDelay::kBytes, SynthMemory::kExternalRam);
    if (lines) state->delay.ring = SynthMemory::direct(reinterpret_cast<float*>(static_cast<uint8_t*>(lines) + RackDelay::kGuardBytes));
  }
  std::fill_n(state->ensembleRing, kEnsembleFrames, 0.f);
  state->ensemble2.ring = state->ensemble4.ring = state->ensembleRing; state->ensemble2.mask = state->ensemble4.mask = kEnsembleFrames - 1;
  resetSmoothing();
  return true;
}
void end() {
  RackInputGain::controls={};
  if (!state) return;
  if (state->borrowsRoom) state->reverb.buffer = nullptr;
  state->reverb.end();
  RackDelay::end(state->delay);
  if (state->delay.transfer) SynthMemory::release(state->delay.transfer->lines);
  SynthMemory::release(state->delay.transfer);
  for (auto* line : state->chorus) SynthMemory::release(line);
  SynthMemory::release(state->ensembleRing);
  void* storage = state->ownsMemory ? state : nullptr;
  state->~State(); state = nullptr;
  if (storage) SynthMemory::release(storage);
}
bool ready() { return state != nullptr; }
HB_SAMPLER_HOT float samplerInputGain() { return state ? RackInputGain::controls.gain(state->sources) : 1.f; }
HB_SAMPLER_HOT unsigned samplerUse() {
  if (!state) return 0;
  const auto& s = *state;
  const auto& in = RackInputGain::controls;
  if (!s.fxPending && !s.fxStaging && s.rackGain >= 1 && !s.activeFx.order[0] && !in.used && in.unmodulated == 1 &&
      s.activeFx.values[SynthFx::kOutputRow][SynthFx::kOutputGain] == SynthFx::kGainUnity) return 0;
  const unsigned bypass = s.activeFx.values[SynthFx::kEqRow4][SynthFx::kBypass];
  for (auto id : s.activeFx.order) if (id == 2 && !SynthFx::bypassed(bypass, 2)) return 2;
  return 1;
}
const FxRack& active() { return state->activeFx; }
Telemetry telemetry() { return state ? state->stats : Telemetry{}; }
void split(bool enabled) { splitRuns = enabled; }
void tempo(unsigned bpm10) { tempoBpm10 = uint16_t(bpm10); }
bool event(const MusicalSpi::Event& e) {
  if (!state) return false;
  auto& s = *state;
  if (e.kind == MusicalSpi::Tilt) { s.sources.value[Modulation::TiltX] = e.value / 32767.f; s.sources.value[Modulation::TiltY] = (int(e.pressure) - 32767) / 32767.f; return false; }
  if (e.kind == MusicalSpi::PerformanceInput) { s.sources.value[Modulation::Joystick] = e.value / 32767.f; s.sources.value[Modulation::Pedal] = e.pressure / 65535.f; return false; }
  if (e.kind == MusicalSpi::Rock) { ModSpring::shared.motion = e.value / 32767.f; return false; }
  const bool fx = (e.kind >= MusicalSpi::FxOrder && e.kind <= MusicalSpi::FxCommit) || e.kind == MusicalSpi::FxStep || e.kind == MusicalSpi::FxRoute || e.kind == MusicalSpi::FxRoutePair;
  if (!fx) return false;
  if (e.kind == MusicalSpi::FxBegin) { s.stagedFx = s.fxPending ? s.pendingFx : s.activeFx; s.fxStaging = true; }
  else if (e.kind == MusicalSpi::FxParameter && s.fxStaging && e.velocity <= 1 && e.id < (e.velocity ? MusicalSpi::kFxRows : MusicalSpi::kFxRows * MusicalSpi::kFxParameters)) MusicalSpi::fxValuesApply(s.stagedFx, e);
  else if (e.kind == MusicalSpi::FxRoute && s.fxStaging && e.id == MusicalSpi::kFxClearRoutes) std::memset(s.stagedFx.routes, 0, sizeof(s.stagedFx.routes));
  else if (e.kind == MusicalSpi::FxRoute && s.fxStaging && e.id < SynthFx::kTargets && e.velocity < SynthFx::kSources && Modulation::validWord(e.value, SynthFx::sourceOf(e.velocity))) s.stagedFx.routes[e.id][e.velocity] = e.value;
  else if(e.kind==MusicalSpi::FxRoutePair&&s.fxStaging&&e.id<SynthFx::kTargets&&e.velocity<MusicalSpi::kFxRoutePairs&&
          Modulation::validWord(e.value,SynthFx::sourceOf(2*e.velocity))){
    auto* depths=s.stagedFx.routes[e.id]+2*e.velocity;const int32_t second=int32_t(e.generation)-65536;
    depths[0]=e.value;
    if(2*e.velocity+1<SynthFx::kSources&&Modulation::validWord(second,SynthFx::sourceOf(2*e.velocity+1)))depths[1]=second;
  }
  else if (e.kind == MusicalSpi::FxStep && s.fxStaging && e.id < MusicalSpi::kVolumeSteps && e.value >= 0 && e.value <= 65535) s.stagedFx.steps[e.id] = e.value;
  else if (e.kind == MusicalSpi::FxOrder && s.fxStaging && MusicalSpi::validFxOrder(uint32_t(e.value))) for (unsigned i = 0; i < MusicalSpi::kFxCount; ++i) s.stagedFx.order[i] = (uint32_t(e.value) >> (i * SynthFx::kOrderBits)) & 15;
  else if (e.kind == MusicalSpi::FxCommit && s.fxStaging) commit();
  else ++s.stats.rejected;
  return true;
}
void reset() {
  if (!state) return;
  auto& s = *state;
  s.activeFx = {}; s.pendingFx = {}; s.stagedFx = {}; s.fxPending = s.fxStaging = false; s.rackGain = 1; s.volumeSteps = {};
  resetSmoothing(); configure();
}
void panic() {
  if (!state) return;
  for (unsigned id = 1; id <= SynthFx::kEffects; ++id) clearFx(id);
}
void start(unsigned mask) {
  if (!state) return;
  unsigned slot = 0; for (unsigned id = 1; id <= SynthFx::kEffects; ++id) if (mask & (1u << (id - 1))) state->activeFx.order[slot++] = id;
  configure();
}

#if defined(__GNUC__) && !defined(__clang__)
#pragma GCC push_options
#pragma GCC optimize ("O3")
#endif
// Distortion, volume steps, chorus, filter, EQ and bitcrusher treat the channels
// independently; a run of them can split left/right across both audio cores.
// Reverb mixes the channels and runs on core 0, as does the delay, whose
// external RAM is one bus; the ensemble splits its frames instead (see
// ensembleSpan). Each channel does the
// same arithmetic in the same order as one core would, so output is identical.
constexpr bool perChannel(unsigned id) { return id == 1 || id == 3 || id == 4 || id == 5 || id == SynthFx::kEq || id == SynthFx::kCrusher; }
struct ChannelRun {
  Fixed::Sample* samples = nullptr; unsigned len = 0, first = 0, end = 0;
  RackFilter::Coefficients filter; Fixed::Sample stepGain[kBlock] = {};
  // The distortion level last worked out, and the Drive and Output it was for.
  float distortionDrive = -1, distortionTarget = 1 / kDistortionLevelScale; uint16_t distortionWord = 0;
  // The EQ last worked out, and the smoothed settings it was for.
  Eq eq; float eqValues[kEqValues] = {-1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1};
  // Bitcrusher: cycles of the reduced rate per sample, and quantizer steps per unit.
  float crushStep = 1, crushLevels = 32768;
  // The delay's times last worked out (each line's, then each side as heard),
  // and the Time, division, tempo, Offset and Skew they were for.
  float delaySeconds[4] = {}, delayKnob = -1; uint16_t delayDivision = 0, delayTempo = 0, delayOffset = 0, delaySkew = 0;
  unsigned bypass = 0;  // One bit per effect switched off (bit id - 1).
  float peaks[2][SynthFx::kEffects] = {};
};
ChannelRun run;
// flatten keeps the per-sample filter accessors inline, in SRAM with the loop.
HB_RACK_HOT __attribute__((flatten)) void channelEffects(unsigned ch) {
  auto& s = *state; const unsigned len = run.len; Fixed::Sample* x = run.samples + ch * len; float* peaks = run.peaks[ch];
  for (unsigned slot = run.first; slot < run.end; ++slot) {
    const unsigned id = s.activeFx.order[slot];
    if (SynthFx::bypassed(run.bypass, id)) continue;
    const auto* v = s.fxSmoothed[SynthFx::valueRow(id)];
    const float a = v[0], b = v[1];
    if (id == 1) {
      const float drive = SynthFx::distortionDrive(a), compensation = (1 + drive) / drive, level = v[SynthFx::kDistortionOutput] * kDistortionLevelScale;
      const unsigned character = std::min(4u, unsigned(s.activeFx.values[0][2]));
      const float quantization = float(1u << unsigned(14 - 10 * a));
      const float inverseQuantization = 1 / quantization;
      for (unsigned i = 0; i < len; ++i) {
        const float in = Fixed::to(x[i]), driven = in * drive;
        float wet;
        if (character == 0) wet = SynthSaturation::softClip(driven,compensation);
        else if (character == 1) wet = std::clamp(driven, -1.f, 1.f);
        else if (character == 2) { const float folded = driven - 4 * std::floor((driven + 2) * .25f); wet = folded > 1 ? 2 - folded : folded < -1 ? -2 - folded : folded; }
        else if (character == 3) { const float bias = .2f, shifted = driven + bias; wet = (shifted / (1 + std::abs(shifted)) - bias / (1 + bias)) * compensation; }
        else wet = float(int32_t(std::clamp(driven, -1.f, 1.f) * quantization)) * inverseQuantization;
        x[i] = Fixed::from(in + b * (wet * level - in));
      }
    } else if (id == 5) {
      s.filter.processChannel(ch, len, run.filter, [&](unsigned i) { return Fixed::to(x[i]); }, [&](unsigned i, float value) { x[i] = Fixed::from(value); });
    } else if (id == SynthFx::kEq) {
      const Eq eq = run.eq; float* m = s.eq[ch]; float z[8]; for (unsigned j = 0; j < 8; ++j) z[j] = m[j];
      for (unsigned i = 0; i < len; ++i) {
        float value = Fixed::to(x[i]);
        for (unsigned band = 0; band < 4; ++band) {
          const Bell& c = eq.band[band]; const float out = c.b0 * value + z[2 * band];
          z[2 * band] = c.b1 * value - c.a1 * out + z[2 * band + 1]; z[2 * band + 1] = c.b2 * value - c.a2 * out;
          value = out;
        }
        x[i] = Fixed::from(value);
      }
      for (unsigned j = 0; j < 8; ++j) m[j] = z[j];
    } else if (id == SynthFx::kCrusher) {
      // Sample and hold at the reduced rate, quantized to the bit depth. Both
      // are continuous: the hold length and the step size need not be whole.
      const float step = run.crushStep, levels = run.crushLevels, inverse = 1 / levels, mix = v[2];
      float held = s.crush[ch][0], phase = s.crush[ch][1];
      for (unsigned i = 0; i < len; ++i) {
        const float in = Fixed::to(x[i]); phase += step;
        if (phase >= 1) { phase -= 1; const float scaled = in * levels; held = float(int32_t(scaled + (scaled < 0 ? -.5f : .5f))) * inverse; }
        x[i] = Fixed::from(in + mix * (held - in));
      }
      s.crush[ch][0] = held; s.crush[ch][1] = phase;
    } else if (id == 3) {
      for (unsigned i = 0; i < len; ++i) x[i] = Fixed::multiply(x[i], run.stepGain[i]);
    } else {  // Chorus returns dry+wet; convex dry/wet mixing avoids gain stacking.
      Fixed::Sample* dry = s.fxDry + ch * len;
      std::memcpy(dry, x, len * sizeof(Fixed::Sample));
      chorusDelay(x, s.chorus[ch], s.chorusMod, ch ? -Fixed::from(1) : Fixed::from(1), len);
      const Fixed::Sample dryGain = Fixed::from(1 - 2 * a), wetGain = Fixed::from(a);
      for (unsigned i = 0; i < len; ++i) x[i] = Fixed::multiply(dry[i], dryGain) + Fixed::multiply(x[i], wetGain);
    }
    Fixed::Sample peak = 0; for (unsigned i = 0; i < len; ++i) peak = std::max(peak, Fixed::Sample(std::abs(x[i])));
    peaks[id - 1] = Fixed::to(peak);
  }
}
HB_RACK_HOT void rightChannel() { channelEffects(1); }
// One free-running copy of an engine LFO for the rack: no retrigger, delay or
// fade. Shared by LFO 1 and LFO 2 so the SRAM render holds one copy of it.
HB_RACK_HOT __attribute__((noinline)) void globalLfo(void (*source)(Modulators::Config&), float dt, float& phase, Modulators::State& lfo, Modulation::Sources& out, Modulation::Source id) {
  Modulators::Config config; source(config); config.retrigger = false; config.lfoDelay = config.fade = 0;
  Modulators::advanceClock(config, dt, phase, lfo.steps);
  lfo.advance(config, dt, phase, true, &lfo.steps);
  const unsigned bank = id == Modulation::Lfo2;
  out.value[id] = lfo.lfo; out.level[bank] = lfo.level; out.unipolar[bank] = config.unipolar;
}
HB_RACK_HOT float outputGain() { return state ? state->outputGain : 1.f; }
HB_RACK_HOT void process(Fixed::Sample* samples, unsigned len) {
  auto& s = *state;
  if (len != kBlock) return;
  // Change order with a 12 ms fade on each side, preserving notes and tails.
  const float start = s.rackGain;
  if (s.fxPending) {
    s.rackGain = std::max(0.f, s.rackGain - float(len) / (kRate * .012f));
    if (start == 0) {
      const unsigned off = s.pendingFx.values[SynthFx::kEqRow4][SynthFx::kBypass];
      for (auto id : s.activeFx.order) if (id) { bool keep = false; for (auto next : s.pendingFx.order) keep |= next == id; if (!keep || SynthFx::bypassed(off, id)) clearFx(id); }
      s.activeFx = s.pendingFx; configure(); s.fxPending = false;
    }
  } else s.rackGain = std::min(1.f, s.rackGain + float(len) / (kRate * .012f));
  // Free-running global copies of the engine's LFOs, run only while
  // something in the rack reads them. Input gain reads each voice's own.
  const unsigned scaleLfo = s.host.scaleLfo ? s.host.scaleLfo() : 0u;
  bool lfoActive = scaleLfo & 1, lfo2Active = scaleLfo & 2;
  for(unsigned t=0;t<SynthFx::kTargets;++t)if(t!=RackInputGain::kTarget){lfoActive|=s.activeFx.routes[t][SynthFx::kLfoSource]!=0;lfo2Active|=s.activeFx.routes[t][SynthFx::kLfo2Source]!=0;}
  if (s.host.lfo && lfoActive) globalLfo(s.host.lfo, float(len) / kRate, s.lfoPhase, s.lfo, s.sources, Modulation::Lfo1);
  if (s.host.lfo2 && lfo2Active) globalLfo(s.host.lfo2, float(len) / kRate, s.lfo2Phase, s.lfo2, s.sources, Modulation::Lfo2);
  // Mod Spring's motion spring, for the rack and every voice. A Pressure
  // spring is per note and leaves the rack's source at rest.
  {
    auto& spring = ModSpring::shared; ++spring.block;
    if (ModSpring::perNote()) spring.state.value = 0;
    else if ((spring.block & 3) == 0) spring.state.advance(spring.config, spring.motion);
    s.sources.value[Modulation::Spring] = spring.state.value;
  }
  constexpr unsigned kValues = MusicalSpi::kFxRows * MusicalSpi::kFxParameters, kP = MusicalSpi::kFxParameters;
  float targets[kValues]; for (unsigned i = 0; i < kValues; ++i) targets[i] = s.activeFx.values[i / kP][i % kP] / 65535.f;
  float scale[SynthFx::kTargets][SynthFx::kSources];
  const bool scaled = s.host.scale && s.host.scale(scale, s.sources);
  for (unsigned t = 0; t < SynthFx::kTargets; ++t) if (t != RackInputGain::kTarget)
    if (const unsigned used = Modulation::usedWords<SynthFx::kSources>(s.activeFx.routes[t]))
      targets[SynthFx::kTargetIds[t]] += Modulation::sum<SynthFx::sourceOf>(s.activeFx.routes[t], used, s.sources, scaled ? scale[t] : nullptr);
  if (targets[0] != run.distortionDrive || s.activeFx.values[0][SynthFx::kDistortionOutput] != run.distortionWord) {
    run.distortionDrive = targets[0]; run.distortionWord = s.activeFx.values[0][SynthFx::kDistortionOutput];
    run.distortionTarget = distortionLevel(s.activeFx, targets[0]);
  }
  targets[SynthFx::kDistortionOutput] = run.distortionTarget;
  for (unsigned i = 0; i < kValues; ++i) { auto& smooth = s.fxSmoothed[i / kP][i % kP]; smooth += .15f * (std::clamp(targets[i], 0.f, 1.f) - smooth); }
  // The delay's Time as set and moved, before smoothing: with Sync on it
  // names a note length, and a smoothed value would pass through others.
  const float delayPosition = std::clamp(targets[SynthFx::kDelayRow * kP + SynthFx::kDelayTime], 0.f, 1.f);
  const unsigned bypass = run.bypass = s.activeFx.values[SynthFx::kEqRow4][SynthFx::kBypass];
  bool reverb = false; for (auto id : s.activeFx.order) reverb |= id == 2 && !SynthFx::bypassed(bypass, 2);
  // A borrowed room is in its engine's hands whenever the rack's Reverb is out.
  if (!reverb && !s.borrowsRoom) s.reverb.serviceFlush();
  if (s.activeFx.order[0]) {
    ++s.stats.fxBlocks; Fixed::Sample peak = 0; for (unsigned i = 0; i < len * 2; ++i) peak = std::max(peak, Fixed::Sample(std::abs(samples[i])));
    s.stats.fxInputPeak = std::max(s.stats.fxInputPeak, Fixed::to(peak));
  }
  // Per-block modulation for the per-channel effects, shared by both cores.
  for (auto id : s.activeFx.order) {
    if (SynthFx::bypassed(bypass, id)) continue;
    const auto* v = s.fxSmoothed[SynthFx::valueRow(id)];
    if (id == 3) {
      const unsigned pattern = std::min(127u, unsigned(s.activeFx.values[2][3]));
      const float rate = (40 + 200 * v[0]) / 60 * (1u << (pattern >> 4));
      const VolumeSteps::Coefficients coefficients(s.activeFx.steps, 1 + (pattern & 15), rate, v[1], v[2]);
      for (unsigned i = 0; i < len; ++i) run.stepGain[i] = Fixed::from(s.volumeSteps.next(coefficients));
    }
    if (id == 4) {
      const float step = (.1f + 2.9f * v[1]) / kRate;
      for (unsigned i = 0; i < len; ++i) { s.chorusMod[i] = Fixed::from(.95f * v[2] * (1 - 2 * std::abs(2 * s.chorusPhase - 1))); s.chorusPhase += step; if (s.chorusPhase >= 1) s.chorusPhase -= 1; }
    }
    if (id == 5) run.filter = RackFilter::resolve(v[0], v[1], v[2], s.activeFx.values[5][3]);
    if (id == SynthFx::kEq) {
      const float* more = s.fxSmoothed[SynthFx::kEqRow2]; const float* last = s.fxSmoothed[SynthFx::kEqRow3]; const float* q = s.fxSmoothed[SynthFx::kEqRow4];
      const float now[kEqValues] = {v[0], v[1], v[2], v[3], more[0], more[1], more[2], more[3], last[0], last[1], q[SynthFx::kEqLowQ], q[SynthFx::kEqHighQ]};
      bool moved = false; for (unsigned i = 0; i < kEqValues; ++i) moved |= now[i] != run.eqValues[i];
      if (moved) { for (unsigned i = 0; i < kEqValues; ++i) run.eqValues[i] = now[i]; run.eq = resolveEq(now); }
    }
    if (id == SynthFx::kCrusher) { run.crushStep = std::min(1.f, SynthFx::crusherHz(v[1]) / kRate); run.crushLevels = std::exp2(SynthFx::crusherBits(v[0]) - 1); }
  }
  for (unsigned slot = 0; slot < MusicalSpi::kFxCount && s.activeFx.order[slot];) {
    const unsigned id = s.activeFx.order[slot];
    if (perChannel(id)) {
      unsigned end = slot; bool heavy = false, filter = false;
      for (; end < MusicalSpi::kFxCount && perChannel(s.activeFx.order[end]); ++end) { const unsigned next = s.activeFx.order[end]; if (SynthFx::bypassed(bypass, next)) continue; heavy |= next >= 4 && next != SynthFx::kCrusher; filter |= next == 5; }
      run.samples = samples; run.len = len; run.first = slot; run.end = end;
      // Distortion or steps alone cost less than waking core 1.
      if (heavy && splitRuns) { SynthRender::job.start(rightChannel); channelEffects(0); SynthRender::job.join(); }
      else { channelEffects(0); channelEffects(1); }
      if (filter) s.filter.finish(run.filter);
      for (unsigned i = slot; i < end; ++i) { const unsigned e = s.activeFx.order[i]; s.stats.fxPeaks[e - 1] = std::max(s.stats.fxPeaks[e - 1], std::max(run.peaks[0][e - 1], run.peaks[1][e - 1])); }
      slot = end; continue;
    }
    if (SynthFx::bypassed(bypass, id)) { ++slot; continue; }
    const auto* v = s.fxSmoothed[SynthFx::valueRow(id)];
    if (id == SynthFx::kEnsemble) {
      if (s.activeFx.values[SynthFx::kEnsemble][2]) ensemble(s.ensemble4, samples, len, v); else ensemble(s.ensemble2, samples, len, v);
    } else if (id == SynthFx::kDelay) {
      // With Sync on, Time picks a note length and the performance clock
      // gives its time: read unsmoothed, so a turn of the knob or a moving
      // source lands on one length instead of passing through those between.
      // Otherwise Time is the time.
      const uint16_t* choice = s.activeFx.values[SynthFx::kDelayRow2];
      const uint16_t division = choice[SynthFx::kDelaySync] ? uint16_t(SynthFx::delayDivision(unsigned(delayPosition * 65535.f + .5f))) : 0;
      const float knob = division ? 0 : v[SynthFx::kDelayTime];
      const uint16_t offset = choice[SynthFx::kDelayOffset], skew = choice[SynthFx::kDelaySkew];
      if (division != run.delayDivision || tempoBpm10 != run.delayTempo || knob != run.delayKnob || offset != run.delayOffset || skew != run.delaySkew) {
        run.delayDivision = division; run.delayTempo = tempoBpm10; run.delayKnob = knob; run.delayOffset = offset; run.delaySkew = skew;
        delayTime(division, tempoBpm10, knob, offset, skew, run.delaySeconds);
      }
      RackDelay::process(s.delay, samples, samples + len, s.delayWet, run.delaySeconds, v[SynthFx::kDelayFeedbackValue], v[SynthFx::kDelayMix], v[SynthFx::kDelayTone], SynthFx::delayPingPongTurn(choice[SynthFx::kDelayPingPong]));
    } else {
      s.reverb.process(samples, samples + len, len, v[0], v[1], v[2], v[3], s.fxSmoothed[SynthFx::kShared][SynthFx::kRoomSize]);
    }
    Fixed::Sample peak = 0; for (unsigned i = 0; i < len * 2; ++i) peak = std::max(peak, Fixed::Sample(std::abs(samples[i])));
    s.stats.fxPeaks[id - 1] = std::max(s.stats.fxPeaks[id - 1], Fixed::to(peak));
    ++slot;
  }
  if (start < 1 || s.rackGain < 1) for (unsigned i = 0; i < len; ++i) {
    const Fixed::Sample g = Fixed::from(start + (s.rackGain - start) * (i + 1) / len);
    for (unsigned c = 0; c < 2; ++c) samples[i + c * len] = Fixed::multiply(samples[i + c * len], g);
  }
}
// Engines mix in float; the rack's effects keep their sums and delay memory
// in fixed point. One conversion each way per block, for every engine.
#if defined(ARDUINO_ARCH_RP2040)
__attribute__((section(".hb_rack_code.float_bus")))
#endif
void process(float* left, float* right, unsigned frames) {
  if (frames != kBlock) return;
  Fixed::Sample samples[kBlock * 2];
  for (unsigned n = 0; n < kBlock; ++n) { samples[n] = Fixed::from(left[n]); samples[n + kBlock] = Fixed::from(right[n]); }
  process(samples, kBlock);
  for (unsigned n = 0; n < kBlock; ++n) { left[n] = Fixed::to(samples[n]); right[n] = Fixed::to(samples[n + kBlock]); }
}
#if defined(__GNUC__) && !defined(__clang__)
#pragma GCC pop_options
#endif
}  // namespace SynthRack
