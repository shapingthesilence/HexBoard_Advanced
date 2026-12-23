#pragma once
#include <cmath>

// Step smoothing for held-key pressure, shared by every audio engine.
//
// Pressure has two separate smoothers with separate jobs:
// - Sensor smoothing (main core 1, scanner): removes Hall noise from every
//   frame of a hold before the response curve. The player tunes it in Sync.
// - Step smoothing (here): main sends at most one value per key every 8 ms, so
//   each engine turns those steps into ramps before any destination reads
//   pressure. It runs once per audio block and is not a noise filter. A sound
//   may ask for more, up to kSlowestSeconds, to make pressure move it slowly.
//   A note's landing skips the ramp whatever the sound asks for.
namespace PressureStep {
// The scanner's minimum send interval (hall_scanner.cpp kPressureMinIntervalUs):
// a one-pole this long smooths 125 Hz steps by about 16 dB without lagging
// much more than the interval it is hiding.
constexpr float kSeconds = .008f;
// Close enough to stop recomputing pressure-dependent coefficients.
constexpr float kSettled = 1.f / 4096;

constexpr float kSlowestSeconds = .8f, kOctaves = 6.643856f;  // log2(kSlowestSeconds / kSeconds)

// The time constant of a sound's stored smoothing: 0 is kSeconds.
inline float seconds(unsigned word) { return word ? kSeconds * std::exp2(kOctaves * float(word) / 65535.f) : kSeconds; }

inline float coefficient(unsigned frames, float rate = 44100.f, float time = kSeconds) {
  return 1.f - std::exp(-float(frames) / (rate * time));
}

// Advance one block toward the latest received value; returns the pressure
// destinations read this block.
inline float follow(float& current, float target, float k) {
  const float difference = target - current;
  current = std::fabs(difference) < kSettled ? target : current + k * difference;
  return current;
}
}  // namespace PressureStep
