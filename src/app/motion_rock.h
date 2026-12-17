#pragma once
#include <algorithm>
#include <cmath>
#include <cstdint>

// Main-core Rock gesture from raw accelerometer samples (in g, at the sensor's
// 200 Hz output rate): how fast the board rocks left/right. Allocation-free and
// hardware-independent.
//
// It uses lateral (sensor X) gravity alone, so vertical key jolts never couple
// in through a tilted board. A 35 ms median removes impacts shorter than about
// 15 ms before the rate is taken; resting noise stays inside the dead zone.
namespace MotionRock {
constexpr uint32_t kPeriodUs = 5000, kGapUs = 2 * kPeriodUs, kStaleUs = 4 * kPeriodUs;
constexpr float kRate = 1e6f / kPeriodUs, kDt = 1.f / kRate;
constexpr unsigned kTaps = 7;
constexpr float kTau = .015f, kDeadDegS = 8.f, kFullDegS = 150.f;
// One-pole coefficient at the sensor rate, resolved once at start-up.
inline const float kSmooth = 1 - std::exp(-kDt / kTau);

// asin(s) in degrees from its series; within 0.2 degrees up to 45 degrees of
// lateral tilt, and only differences (rates) are used.
inline float lateralDegrees(float s) { s = std::clamp(s, -1.f, 1.f); const float s2 = s * s; return 57.2957795f * s * (1 + s2 * (1.f / 6 + s2 * (3.f / 40 + s2 * (15.f / 336)))); }

struct Processor {
  float values[kTaps] = {}; unsigned next = 0;
  uint32_t lastSampleUs = 0;
  float lastAngle = 0, v1 = 0, v2 = 0; bool started = false;
  // Output, bipolar -1..1, and tuning telemetry.
  float rock = 0, peakDegS = 0;

  // Inline insertion sort: no library calls on the main core's motion job.
  float median(float x) {
    values[next] = x; next = (next + 1) % kTaps;
    float sorted[kTaps];
    for (unsigned i = 0; i < kTaps; ++i) { float v = values[i]; unsigned j = i; for (; j && sorted[j - 1] > v; --j) sorted[j] = sorted[j - 1]; sorted[j] = v; }
    return sorted[kTaps / 2];
  }
  void sample(float x, uint32_t atUs, bool overrun = false) {
    if (overrun || (started && atUs - lastSampleUs >= kGapUs)) idle();
    lastSampleUs = atUs;
    const float rawAngle = lateralDegrees(-x);
    if (!started) {
      for (auto& value : values) value = rawAngle;
      lastAngle = rawAngle;
      started = true;
      return;
    }
    const float angle = median(rawAngle);
    const float rate = (angle - lastAngle) / kDt; lastAngle = angle;
    v1 += (rate - v1) * kSmooth; v2 += (v1 - v2) * kSmooth;
    peakDegS = std::max(peakDegS, std::abs(v2));
    const float magnitude = std::max(0.f, std::abs(v2) - kDeadDegS) / kFullDegS;
    rock = magnitude == 0 ? 0 : std::copysign(std::min(1.f, magnitude), v2);
  }
  // A missing or invalid sample stops the gesture rather than kicking.
  void idle() { const float peak = peakDegS; *this = Processor{}; peakDegS = peak; }
  bool expire(uint32_t nowUs) {
    if (!started || nowUs - lastSampleUs < kStaleUs) return false;
    idle();
    return true;
  }
};
// The board turned `quarters` clockwise, read as the player holds it. The sensor
// lies face down (Z reads -1 g on a resting board), so seen from above its Y is
// a quarter clockwise of its X. Lateral gravity is the player's sensor X; the
// tilt pair (X along -x, Y along +y) is an ordinary right-and-away pair.
inline float lateral(float x, float y, unsigned quarters) { switch (quarters & 3) { case 1: return -y; case 2: return -x; case 3: return y; default: return x; } }
inline void turnTilt(int16_t& x, int16_t& y, unsigned quarters) { for (unsigned i = 0; i < (quarters & 3); ++i) { const int16_t t = x; x = y; y = int16_t(-t); } }
inline int16_t word(float v) { return int16_t(std::lround(std::clamp(v, -1.f, 1.f) * 32767)); }

// Shake: how hard the board is shaken up and down, from the sensor's vertical
// axis (in g, the same 200 Hz samples). A quarter-second follower removes gravity
// and slow tilting, the same 35 ms median as Rock removes key strikes, and one
// 15 ms one-pole steadies what is left. Signed (up is positive), with a dead
// zone that keeps a resting or played board at zero.
constexpr float kShakeRestTau = .25f, kShakeDeadG = .06f, kShakeFullG = .5f;
inline const float kShakeRest = 1 - std::exp(-kDt / kShakeRestTau);
struct Shake {
  float values[kTaps] = {}; unsigned next = 0;
  float rest = 0, smooth = 0; bool started = false;
  // Output, bipolar -1..1, and tuning telemetry.
  float shake = 0, peakG = 0;
  void sample(float z) {
    if (!started) { for (auto& value : values) value = z; rest = z; started = true; return; }
    values[next] = z; next = (next + 1) % kTaps;
    float sorted[kTaps];
    for (unsigned i = 0; i < kTaps; ++i) { float v = values[i]; unsigned j = i; for (; j && sorted[j - 1] > v; --j) sorted[j] = sorted[j - 1]; sorted[j] = v; }
    const float steady = sorted[kTaps / 2];
    rest += (steady - rest) * kShakeRest;
    smooth += (steady - rest - smooth) * kSmooth;
    peakG = std::max(peakG, std::abs(smooth));
    const float magnitude = std::max(0.f, std::abs(smooth) - kShakeDeadG) / kShakeFullG;
    shake = magnitude == 0 ? 0 : std::copysign(std::min(1.f, magnitude), smooth);
  }
  void idle() { const float peak = peakG; *this = Shake{}; peakG = peak; }
};

// Power activity needs a deliberate move: a wide tilt step or a fast Rock held
// in one direction. It has its own state, so LED wake sensitivity never
// changes synth modulation.
class WakeActivity {
 public:
  static constexpr unsigned kTiltDegrees=15,kRockDegreesPerSecond=60,kRockMs=120;
  static constexpr unsigned kRockSamples=kRockMs*1000/kPeriodUs;
  static_assert(kRockSamples<=127,"Rock streak fits int8_t");
  bool tilt(bool valid,int16_t x,int16_t y){
    constexpr int threshold=32767*kTiltDegrees/45;
    if(!valid){tiltReady_=false;return false;}
    if(tiltReady_&&std::abs(int(x)-tiltX_)<threshold&&std::abs(int(y)-tiltY_)<threshold)return false;
    tiltX_=x;tiltY_=y;
    const bool moved=tiltReady_;tiltReady_=true;return moved;
  }
  bool rock(int16_t value){
    constexpr int threshold=(kRockDegreesPerSecond-kDeadDegS)*32767/kFullDegS;
    if(std::abs(value)<threshold){streak_=0;return false;}
    const int direction=value>0?1:-1;
    if(streak_*direction<=0)streak_=direction;
    else if(std::abs(streak_)<int(kRockSamples))streak_+=direction;
    return std::abs(streak_)>=int(kRockSamples);
  }
 private:
  int16_t tiltX_=0,tiltY_=0;
  int8_t streak_=0;
  bool tiltReady_=false;
};
}
