#pragma once
#include <cstdint>
// Signed 8.23 fixed point: the rack's effects and the reverb keep their sums
// and delay memory in it, a full 32 bits wide. Engines render in float and
// convert at the rack. The format is AMY's sample type (shorepine/amy, MIT;
// see third_party/amy).
namespace Fixed {
using Sample = int32_t;
constexpr int kFractionBits = 23;
constexpr float kOne = float(1 << kFractionBits);
constexpr Sample from(float value) { return Sample(value * kOne); }
constexpr float to(Sample value) { return float(value) / kOne; }
// The whole 64-bit product, so quiet tails keep every bit.
constexpr Sample multiply(Sample a, Sample b) { return Sample((int64_t(a) * int64_t(b)) >> kFractionBits); }
}
