#pragma once
#include <algorithm>
#include <cmath>
#include <cstdint>
#ifdef HEXBOARD_HOST_TEST
#include "../../../../../src/synth/fx_rack.h"
#else
#include "fx_rack.h"
#endif
#include <new>
#if defined(ARDUINO_ARCH_RP2040)
#include <hardware/dma.h>
#endif
#include "audio_format.h"
#include "fixed_sample.h"

// The rack's delay: two lines of up to three seconds in external RAM, as
// 32-bit floats. SRAM holds this state and one block of each line.
//
// External RAM is a serial bus: a run of neighbouring words costs about a
// tenth of a microsecond each, and every change of place or direction costs a
// new transfer. So the lines are read and written in whole blocks, and while
// the delays hold still DMA does both between one block and the next. The
// words go past the XIP cache (SynthMemory::direct), which buys nothing for a
// run and would cost the flash code its lines.
//
// A change of Time moves the read point at up to one and a half times or down
// to half speed, as tape does, so the repeats bend instead of clicking. The
// faster limit also bounds what a block fetches: half as much again.
//
// Each line has its own length, so one side can repeat at a ratio of the
// other or a little later each time. A side can also be heard from further
// back than its line feeds itself: one more read of that line, only while
// the two differ.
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

// One copy between external RAM and SRAM, laid out as the DMA channel's own
// four registers so that a second channel can load them one after another.
struct Copy { const void* from; void* to; uint32_t words, control; };
// Two lines out and two in, each in two runs where it wraps, and the end.
constexpr unsigned kCopies = 9;
struct Transfer {
  // Each line's next block of repeats, read ahead; once they are used, what
  // the line is to be given, until the copies have taken it.
  float ahead[2 * kBlock] = {};
  Copy copies[kCopies] = {};
  void* lines = nullptr;    // The lines' allocation in external RAM.
  int32_t fetched[2] = {};  // The delay each line's block was read ahead for, or 0.
  Copy* last = copies;      // One past the last copy queued.
  uint32_t control = 0;
#if defined(ARDUINO_ARCH_RP2040)
  dma_channel_hw_t* load = nullptr;  // The channel that starts each copy.
#endif
  int channel = -1, loader = -1;
};

struct State {
  float* ring = nullptr;    // Left's kFrames, then right's.
  uint32_t write = 0;       // The next frame to write.
  uint32_t valid = 0;       // Frames written since the last clear, up to kFrames.
  int32_t length[4] = {};   // The delays now, in frames * kUnit: each line's, then each side as heard.
  float low[2] = {}, high[2] = {};  // Each line's tone filters.
  float lowCoef = 1, highCoef = 0;
  float tone = -1;
  float turn = 0;           // Ping-pong now: -1 fully from the left, 0 none, 1 fully from the right.
  Transfer* transfer = nullptr;  // In SRAM, apart from the state.
  // Forgets the lines without touching them: frames older than `valid` read
  // as silence.
  void clear() { valid = 0; if (transfer) transfer->fetched[0] = transfer->fetched[1] = 0; low[0] = low[1] = high[0] = high[1] = 0; }
};

// Control rate: the two one-pole corners for a moved Tone. Kept out of its
// caller, in flash: it runs only when Tone has moved, and the rack's image
// has no room for it (tools/render_memory_review.txt lists the call).
#if defined(ARDUINO_ARCH_RP2040)
__attribute__((noinline,noclone))
#endif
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
// The block's own work runs once a block, so it is built for size: the rack's
// image has little room, and what it does per sample is in read and write.
#define HB_RACK_DELAY_BLOCK __attribute__((noinline,noclone,optimize("Os"),section(".hb_rack_code.delay_block")))
#define HB_RACK_DELAY_INLINE __attribute__((always_inline))
#else
#define HB_RACK_DELAY_INLINE
#define HB_RACK_DELAY(part)
#define HB_RACK_DELAY_BLOCK
#endif
// The copies between external RAM and SRAM run by themselves once a block is
// done: what the lines were given goes out, then the next block's repeats come
// in, so the render waits for neither. Whoever next touches the lines waits
// for them, which in play is never: a block apart, they are long finished.
HB_RACK_DELAY_INLINE inline void settle(const State& s) {
#if defined(ARDUINO_ARCH_RP2040)
  // The loader has read the last entry, which stops the chain.
  const Transfer& t = *s.transfer;
  while (t.load->read_addr != uintptr_t(t.last) || t.load->al1_ctrl & DMA_CH0_CTRL_TRIG_BUSY_BITS) {}
  __compiler_memory_barrier();
#else
  (void)s;
#endif
}
// The frame `age` behind the write point.
HB_RACK_DELAY_INLINE inline unsigned behind(const State& s, uint32_t age) { return s.write >= age ? s.write - age : s.write + kFrames - age; }
// Adds one line's block to the queue, from `at` in the line.
HB_RACK_DELAY_BLOCK inline void queue(State& s, unsigned line, unsigned at, bool out) {
  float* const begin = s.ring + line * kFrames;
  float* mine = s.transfer->ahead + line * kBlock;
  unsigned left = kBlock;
  while (left) {
    unsigned run = kFrames - at;
    if (run > left) run = left;
    Copy& copy = *s.transfer->last++;
    float* const theirs = begin + at;
    copy.from = out ? mine : theirs; copy.to = out ? theirs : mine;
    copy.words = run; copy.control = s.transfer->control;
    mine += run; left -= run; at = 0;
  }
}
// Sends off what the lines were given, then reads ahead what is not gliding.
HB_RACK_DELAY_BLOCK inline void start(State& s, unsigned given) {
  s.transfer->last = s.transfer->copies;
  queue(s, 0, given, true);
  queue(s, 1, given, true);
  for (unsigned k = 0; k < 2; ++k) {
    const uint32_t age = uint32_t(s.length[k]) / kUnit;
    s.transfer->fetched[k] = 0;
    if (uint32_t(s.length[k]) % kUnit || age > s.valid) continue;
    s.transfer->fetched[k] = s.length[k];
    queue(s, k, behind(s, age), false);
  }
  Copy& end = *s.transfer->last++;
  end.words = end.control = 0;
#if defined(ARDUINO_ARCH_RP2040)
  __compiler_memory_barrier();
  s.transfer->load->al3_read_addr_trig = uintptr_t(s.transfer->copies);
#else
  for (const Copy* c = s.transfer->copies; c->control; ++c) std::copy_n(static_cast<const float*>(c->from), c->words, static_cast<float*>(c->to));
#endif
}
// Claims the channels. Without them the lines cannot be used.
inline bool begin(State& s, void* memory) {
  if (!memory) return false;
  s.transfer = new (memory) Transfer{};
#if defined(ARDUINO_ARCH_RP2040)
  s.transfer->channel = dma_claim_unused_channel(false); s.transfer->loader = dma_claim_unused_channel(false);
  if (s.transfer->channel < 0 || s.transfer->loader < 0) return false;
  s.transfer->load = &dma_hw->ch[s.transfer->loader];
  auto copy = dma_channel_get_default_config(s.transfer->channel);
  channel_config_set_transfer_data_size(&copy, DMA_SIZE_32);
  channel_config_set_read_increment(&copy, true); channel_config_set_write_increment(&copy, true);
  channel_config_set_chain_to(&copy, s.transfer->loader);
  s.transfer->control = channel_config_get_ctrl_value(&copy);
  auto load = dma_channel_get_default_config(s.transfer->loader);
  channel_config_set_transfer_data_size(&load, DMA_SIZE_32);
  channel_config_set_read_increment(&load, true); channel_config_set_write_increment(&load, true);
  channel_config_set_ring(&load, true, 4);
  dma_channel_configure(s.transfer->loader, &load, &dma_hw->ch[s.transfer->channel].read_addr, s.transfer->copies, 4, false);
#else
  s.transfer->control = 1;
#endif
  return true;
}
inline void end(State& s) {
  if (!s.transfer) return;
#if defined(ARDUINO_ARCH_RP2040)
  if (s.transfer->load) settle(s);
  if (s.transfer->loader >= 0) dma_channel_unclaim(s.transfer->loader);
  if (s.transfer->channel >= 0) dma_channel_unclaim(s.transfer->channel);
  s.transfer->channel = s.transfer->loader = -1;
#else
  (void)s;
#endif
}
// One line's past for this block into `wet`, from `length` behind the write
// point and moving `step` (frames * kUnit) across the block.
// Only what was not read ahead comes this way: a line that glides or has just
// been cleared, and a side heard late. One loop serves them all, moving or not.
HB_RACK_DELAY("read") inline void read(const State& s, unsigned line, float* wet, int32_t length, int32_t step) {
  const float* const begin = s.ring + line * kFrames; const float* const end = begin + kFrames;
  const uint32_t age = uint32_t(length + kUnit - 1) / kUnit;  // Whole frames back to the first one read.
  uint32_t fraction = (age * kUnit - uint32_t(length)) << 8;  // Sixteen bits from that frame to the next.
  const uint32_t advance = uint32_t(65536 - 2 * step);
  const float* p = begin + behind(s, age);
  // Frames from before the last clear are silence, and are not fetched.
  uint32_t silent = age > s.valid ? age - s.valid : 0;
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

// One line's future into `to`: what it is fed plus the filtered output of
// `from` (its own, or the other line's for ping-pong). The same pass mixes
// this channel's output. The line is fed `own` of its channel's dry block,
// `input`, and `cross` of the `other` channel's. `to` may be `wet` itself.
HB_RACK_DELAY("write") inline void write(State& s, unsigned from, const Sample* input, const Sample* other, float own, float cross, const float* fed,
                                         float* to, Sample* output, const float* wet, float feedback, float mix) {
  float low = s.low[from], high = s.high[from];
  const float lowCoef = s.lowCoef, highCoef = s.highCoef;
  constexpr float kUnity = 1 / Fixed::kOne;
  own *= kUnity; cross *= kUnity;
  for (unsigned i = 0; i < kBlock; ++i) {
    const float dry = float(output[i]) * kUnity, repeat = wet[i];
    low += lowCoef * (fed[i] - low);
    high += highCoef * (low - high);
    const float source = float(input[i]) * own + float(other[i]) * cross;
    to[i] = std::clamp(source + feedback * (low - high), -kCeiling, kCeiling);
    output[i] = Sample((dry + mix * (repeat - dry)) * Fixed::kOne);
  }
  s.low[from] = low; s.high[from] = high;
}

// One block in place. `scratch` holds one block. `seconds` are the delays
// asked for: the left and right lines', then each side as heard (its line's,
// or later). Feedback and mix run 0 to 1. `pingPong` runs from -1, fully
// from the left, through 0, stereo, to 1, fully from the right.
HB_RACK_DELAY_BLOCK inline void process(State& s, Sample* left, Sample* right, float* scratch, const float seconds[4], float feedback, float mix, float tone, float pingPong) {
  if (!s.ring) return;
  if (tone != s.tone) resolveTone(s, tone);
  // Ping-pong follows its knob as the rack smooths the others, and lands on it.
  const float toGo = pingPong - s.turn;
  s.turn = !s.valid || (toGo > -.002f && toGo < .002f) ? pingPong : s.turn + .15f * toGo;
  // Empty lines take a new length at once; sounding ones glide to it, a
  // sixteenth of the way each block (about 50 ms to close most of a small
  // change) and no faster than tape at one and a half times or half speed.
  int32_t step[4];  // Each set below: an initializer here would be a call to memset, in flash.
  for (unsigned k = 0; k < 4; ++k) {
    step[k] = 0;
    // Written out, as the limits below are: built for size, the library's
    // clamp would be a call into flash.
    unsigned frames = unsigned(seconds[k] * kRate + .5f);
    if (frames < kShortest) frames = kShortest;
    if (frames > kLongest) frames = kLongest;
    const int32_t target = int32_t(frames) * kUnit;
    if (!s.valid || !s.length[k]) { s.length[k] = target; continue; }
    const int32_t apart = target - s.length[k];
    int32_t move = apart / 16;
    if (move < -kFastest) move = -kFastest;
    if (move > kSlowest) move = kSlowest;
    step[k] = apart > -16 && apart < 16 ? apart : move;
  }
  settle(s);
  float* const wet[2] = {s.transfer->ahead, s.transfer->ahead + kBlock};
  for (unsigned k = 0; k < 2; ++k) if (step[k] || s.transfer->fetched[k] != s.length[k]) read(s, k, wet[k], s.length[k], step[k]);
  const float gain = SynthFx::kDelayFeedback * (feedback < 0 ? 0.f : feedback > 1 ? 1.f : feedback), blend = mix < 0 ? 0.f : mix > 1 ? 1.f : mix;
  // A side heard from further back than its line is fed is mixed after both
  // lines are written, when a block of scratch is free for that read.
  bool late[2];
  for (unsigned k = 0; k < 2; ++k) late[k] = s.length[2 + k] != s.length[k] || step[2 + k] != step[k];
  Sample* const side[2] = {left, right};
  const float blends[2] = {late[0] ? 0.f : blend, late[1] ? 0.f : blend};
  // In stereo each line takes its own side's input and its own return. In
  // ping-pong each takes what the other returns, so the repeats change sides,
  // and what feeds the two sets how far they swing: turned fully, the first
  // line (left, or right for a turn to the right) takes both inputs and the
  // second none; part of the way, the second keeps that much less of its own.
  // Sharing out the returns instead would not do: at half they would be equal,
  // and every repeat after the first would sit in the middle.
  const unsigned bounce = s.turn != 0, first = s.turn > 0, second = first ^ 1u;
  const float width = s.turn < 0 ? -s.turn : s.turn, keep = 1 - width;
  // The first line's pass replaces its side's samples, so the second is only
  // ever fed its own.
  write(s, first ^ bounce, side[first], side[second], keep + .5f * width, .5f * width, wet[first ^ bounce], scratch, side[first], wet[first], gain, blends[first]);
  write(s, second ^ bounce, side[second], side[second], keep, 0, wet[second ^ bounce], wet[second], side[second], wet[second], gain, blends[second]);
  for (unsigned i = 0; i < kBlock; ++i) {
    wet[first][i] = scratch[i];
#if defined(ARDUINO_ARCH_RP2040)
    __compiler_memory_barrier();  // Otherwise a call to memcpy.
#endif
  }
  for (unsigned k = 0; k < 2; ++k) if (late[k]) {
    read(s, k, scratch, s.length[2 + k], step[2 + k]);
    constexpr float kUnity = 1 / Fixed::kOne;
    Sample* const out = side[k];
    for (unsigned i = 0; i < kBlock; ++i) {
      const float dry = float(out[i]) * kUnity;
      out[i] = Sample((dry + blend * (scratch[i] - dry)) * Fixed::kOne);
    }
  }
  for (unsigned k = 0; k < 4; ++k) s.length[k] += step[k];
  const unsigned given = s.write;
  s.write += kBlock;
  if (s.write >= kFrames) s.write -= kFrames;
  s.valid += kBlock;
  if (s.valid > kFrames) s.valid = kFrames;
  start(s, given);
}
// Both sides at one time, as before the right side had its own.
inline void process(State& s, Sample* left, Sample* right, float* scratch, float seconds, float feedback, float mix, float tone, bool pingPong) {
  const float all[4] = {seconds, seconds, seconds, seconds};
  process(s, left, right, scratch, all, feedback, mix, tone, pingPong ? -1.f : 0.f);
}
}
