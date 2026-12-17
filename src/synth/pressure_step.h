#pragma once
#include <cmath>

// Step smoothing for held-key pressure, shared by every audio engine.
//
// Pressure has two separate smoothers with separate jobs:
// - Sensor smoothing (main core 1, scanner): removes Hall noise from every
//   frame of a hold before the response curve. The player tunes it in Sync.
// - Step smoothing (here): main sends at most one value per key every 8 ms, so
//   each engine turns those steps into ramps before any destination reads
//   pressure. It runs once per audio block and is not a noise filter.
namespace PressureStep {
// The scanner's minimum send interval (hall_scanner.cpp kPressureMinIntervalUs):
// a one-pole this long smooths 125 Hz steps by about 16 dB without lagging
// much more than the interval it is hiding.
constexpr float kSeconds = .008f;
// Close enough to stop recomputing pressure-dependent coefficients.
constexpr float kSettled = 1.f / 4096;

inline float coefficient(unsigned frames, float rate = 44100.f) {
  return 1.f - std::exp(-float(frames) / (rate * kSeconds));
}

// Advance one block toward the latest received value; returns the pressure
// destinations read this block.
inline float follow(float& current, float target, float k) {
  const float difference = target - current;
  current = std::fabs(difference) < kSettled ? target : current + k * difference;
  return current;
}
}  // namespace PressureStep
