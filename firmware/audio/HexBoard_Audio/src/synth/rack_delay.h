#pragma once
#include <algorithm>
#include <cmath>
#include <cstdint>
#ifdef HEXBOARD_HOST_TEST
#include "../../../../../src/synth/fx_rack.h"
#else
#include "fx_rack.h"
#endif
#include "audio_format.h"
#include "fixed_sample.h"

// The rack's delay: two lines of up to three seconds in external RAM, as
// 32-bit floats. SRAM holds only this state.
//
// External RAM is a serial bus: a run of neighbouring words costs about a
// tenth of a microsecond each, and every change of place or direction costs a
// new transfer. So each block reads one line's past in a single pass, then
// works out and writes that line's future in another, and the two lines take
// their turns. The words go past the XIP cache (SynthMemory::direct), which
// buys nothing for a run and would cost the flash code its lines.
//
// A change of Time moves the read point at up to one and a half times or down
// to half speed, as tape does, so the repeats bend instead of clicking. The
// faster limit also bounds what a block fetches: half as much again.
namespace RackDelay {
using Fixed::Sample;
constexpr unsigned kBlock = SynthAudio::kBlockFrames, kRate = SynthAudio::kSampleRate;
constexpr unsigned kLongest = unsigned(SynthFx::kDelayLongest * kRate + .5f), kShortest = unsigned(SynthFx::kDelayShortest * kRate + .5f);
// The longest delay, plus the block being written and the sample beside a
// read between frames.
constexpr unsigned kFrames = kLongest + 2 * kBlock + 16;
// Room either side of the lines that only the allocator's own words share.
constexpr unsigned kGuardBytes = 64;
constexpr size_t kBytes = size_t(kFrames) * 2 * sizeof(float) + 2 * kGuardBytes;
// A block reads before it writes, so the shortest delay must lie wholly
// behind the block, even while it shortens at full speed.
static_assert(kShortest > kBlock + kBlock / 2 + 2, "The shortest delay must stay behind the block being written");
constexpr int32_t kUnit = 256;                 // Delay lengths carry eight fractional bits.
constexpr int32_t kFastest = kBlock * kUnit / 2;  // Shorten by half a frame a sample: one and a half times speed.
constexpr int32_t kSlowest = kBlock * kUnit / 2;  // Lengthen by half a frame a sample: half speed.
constexpr float kCeiling = 64;  // 36 dB over full scale: what the lines hold stays bounded.

struct State {
  float* ring = nullptr;    // Left's kFrames, then right's.
  uint32_t write = 0;       // The next frame to write.
  uint32_t valid = 0;       // Frames written since the last clear, up to kFrames.
  int32_t length = 0;       // The delay now, in frames * kUnit.
  float low[2] = {}, high[2] = {};  // Each line's tone filters.
  float lowCoef = 1, highCoef = 0;
  float tone = -1;
  // Forgets the lines without touching them: frames older than `valid` read
  // as silence.
  void clear() { valid = 0; low[0] = low[1] = high[0] = high[1] = 0; }
};

// Control rate: the two one-pole corners for a moved Tone.
inline void resolveTone(State& s, float tone) {
  s.tone = tone;
  s.lowCoef = 1 - std::exp2(-9.064720f * SynthFx::delayLowHz(tone) / kRate);
  s.highCoef = 1 - std::exp2(-9.064720f * SynthFx::delayHighHz(tone) / kRate);
}

// The kernel is three SRAM functions in the rack's image, each there once:
// inlined into one another they came to four times the code. It works in
// float: the lines hold what the engines mix in, a repeat keeps 24 bits
// however quiet it has become, and the FPU does in one instruction what a
// 64-bit fixed-point product took several for.
#if defined(ARDUINO_ARCH_RP2040)
#define HB_RACK_DELAY(part) __attribute__((noinline,noclone,optimize("O3"),section(".hb_rack_code.delay_" part)))
#else
#define HB_RACK_DELAY(part)
#endif
// One line's past for this block into `wet`, from `length` behind the write
// point and moving `step` (frames * kUnit) across the block.
HB_RACK_DELAY("read") inline void read(const State& s, unsigned line, float* wet, int32_t length, int32_t step) {
  const float* const begin = s.ring + line * kFrames; const float* const end = begin + kFrames;
  const uint32_t age = uint32_t(length + kUnit - 1) / kUnit;  // Whole frames back to the first one read.
  uint32_t fraction = (age * kUnit - uint32_t(length)) << 8;  // Sixteen bits from that frame to the next.
  const uint32_t advance = uint32_t(65536 - 2 * step);
  const float* p = begin + (s.write + kFrames - age) % kFrames;
  // Frames from before the last clear are silence, and are not fetched.
  uint32_t silent = age > s.valid ? age - s.valid : 0;
  if (!fraction && advance == 65536) {
    unsigned i = 0;
    for (; i < kBlock && silent; ++i, --silent) { wet[i] = 0; if (++p == end) p = begin; }
    while (i < kBlock) {
      const unsigned run = std::min<unsigned>(kBlock - i, unsigned(end - p));
      for (unsigned n = 0; n < run; ++n) wet[i + n] = p[n];
      i += run; p += run; if (p == end) p = begin;
    }
    return;
  }
  const auto next = [&]() -> float {
    float value = 0;
    if (silent) --silent; else value = *p;
    if (++p == end) p = begin;
    return value;
  };
  float here = next(), ahead = next();
  for (unsigned i = 0; i < kBlock; ++i) {
    wet[i] = here + (ahead - here) * (float(fraction) * (1.f / 65536));
    fraction += advance;
    while (fraction >= 65536) { fraction -= 65536; here = ahead; ahead = next(); }
  }
}

// One line's future: what it is fed plus the filtered output of `from`
// (its own, or the other line's for ping-pong), written in order. The same
// pass mixes this channel's output. `input` and `other` are the block's dry
// channels; with `other` the line is fed their sum, and with neither nothing.
HB_RACK_DELAY("write") inline void write(State& s, unsigned line, unsigned from, const Sample* input, const Sample* other, const float* fed,
                                         Sample* output, const float* wet, float feedback, float mix) {
  float* const begin = s.ring + line * kFrames;
  float low = s.low[from], high = s.high[from];
  const float lowCoef = s.lowCoef, highCoef = s.highCoef;
  constexpr float kUnity = 1 / Fixed::kOne;
  unsigned i = 0;
  while (i < kBlock) {
    const unsigned at = (s.write + i) % kFrames, run = std::min(kBlock - i, kFrames - at);
    float* to = begin + at;
    for (unsigned n = 0; n < run; ++n, ++i) {
      const float dry = float(output[i]) * kUnity;
      low += lowCoef * (fed[i] - low);
      high += highCoef * (low - high);
      const float source = !input ? 0.f : other ? (float(input[i]) + float(other[i])) * (.5f * kUnity) : float(input[i]) * kUnity;
      to[n] = std::clamp(source + feedback * (low - high), -kCeiling, kCeiling);
      output[i] = Sample((dry + mix * (wet[i] - dry)) * Fixed::kOne);
    }
  }
  s.low[from] = low; s.high[from] = high;
}

// One block in place. `scratch` holds two blocks. `seconds` is the delay asked
// for; feedback and mix run 0 to 1.
HB_RACK_DELAY("block") inline void process(State& s, Sample* left, Sample* right, float* scratch, float seconds, float feedback, float mix, float tone, bool pingPong) {
  if (!s.ring) return;
  if (tone != s.tone) resolveTone(s, tone);
  const int32_t target = int32_t(std::clamp(unsigned(seconds * kRate + .5f), kShortest, kLongest)) * kUnit;
  // Empty lines take a new length at once; sounding ones glide to it, a
  // sixteenth of the way each block (about 50 ms to close most of a small
  // change) and no faster than tape at one and a half times or half speed.
  int32_t step = 0;
  if (!s.valid || !s.length) s.length = target;
  else if (const int32_t apart = target - s.length) step = apart > -16 && apart < 16 ? apart : std::clamp(apart / 16, -kFastest, kSlowest);
  float* const wetLeft = scratch; float* const wetRight = scratch + kBlock;
  read(s, 0, wetLeft, s.length, step);
  read(s, 1, wetRight, s.length, step);
  const float gain = SynthFx::kDelayFeedback * std::clamp(feedback, 0.f, 1.f), blend = std::clamp(mix, 0.f, 1.f);
  if (pingPong) {
    // Left takes both inputs and what right returns; right takes left's output.
    write(s, 0, 1, left, right, wetRight, left, wetLeft, gain, blend);
    write(s, 1, 0, nullptr, nullptr, wetLeft, right, wetRight, gain, blend);
  } else {
    write(s, 0, 0, left, nullptr, wetLeft, left, wetLeft, gain, blend);
    write(s, 1, 1, right, nullptr, wetRight, right, wetRight, gain, blend);
  }
  s.length += step;
  s.write = (s.write + kBlock) % kFrames;
  s.valid = std::min<uint32_t>(s.valid + kBlock, kFrames);
}
}
