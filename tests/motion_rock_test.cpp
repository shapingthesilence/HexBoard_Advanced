#include "../src/app/motion_rock.h"
#include <cassert>
#include <cmath>
#include <cstdio>
#include <functional>
#include <random>
using namespace MotionRock;
namespace {
std::mt19937 rng(7);std::normal_distribution<float> noise(0.f,.0022f);
// Peak Rock for a lateral acceleration (in g) over time.
float run(float seconds, const std::function<float(float)>& lateral) {
  Processor p; float peak = 0;
  for (unsigned i = 0; i < unsigned(seconds * kRate); ++i) {
    p.sample(lateral(i * kDt) + noise(rng), i * kPeriodUs); assert(std::abs(p.rock) <= 1);
    if (std::abs(p.rock) > std::abs(peak)) peak = p.rock;
  }
  return peak;
}
// A rock of `degrees` with a raised-cosine angle profile starting at 100 ms.
auto rock(float degrees, float duration) {
  return [=](float t) { const float u = std::clamp((t - .1f) / duration, 0.f, 1.f); return -std::sin(degrees * (.5f - .5f * std::cos(3.14159265f * u)) * .0174532925f); };
}
auto bump(float g, float length) { return [=](float t) { return t >= .1f && t < .1f + length ? g : 0.f; }; }
}
// However the board is turned, tipping it toward the player's right or away reads the same.
void turned() {
  for (unsigned q = 0; q < 4; ++q) {
    // The board's axes as the player sees them, right and away positive: sensor X
    // points left or right (either sign), Y a quarter clockwise of it (the chip is face down).
    for (const float side : {1.f, -1.f}) {
      float xr = side, xa = 0; for (unsigned i = 0; i < q; ++i) { const float t = xr; xr = xa; xa = -t; }
      const float yr = xa, ya = -xr;
      for (const auto& up : {std::pair<float, float>{.3f, 0.f}, {0.f, .3f}, {-.2f, .25f}}) { // Where the raised edge lies.
        const float x = up.first * xr + up.second * xa, y = up.first * yr + up.second * ya;
        assert(std::abs(lateral(x, y, q) - side * up.first) < 1e-6f);
        // Tilt X is along -x and Tilt Y along +y, as motion.cpp derives them.
        int16_t tx = int16_t(std::lround(-x * 10000)), ty = int16_t(std::lround(y * 10000)); turnTilt(tx, ty, q);
        assert(tx == std::lround(-side * up.first * 10000) && ty == std::lround(-side * up.second * 10000));
      }
    }
  }
}
int main() {
  turned();
  // At rest Rock never moves.
  assert(run(10, [](float) { return 0.f; }) == 0);
  // Rocking kicks in proportion to speed, signed by direction; a slow drift does not.
  const float quick = run(1, rock(10, .15f)); assert(quick > .45f && quick < .7f);
  assert(run(1, rock(-10, .15f)) < -.45f && run(1, rock(20, .25f)) > .65f && run(1.5f, rock(3, .9f)) == 0);
  // Impacts shorter than the median window never kick, nor does 25 Hz ringing.
  assert(run(.5f, bump(.05f, .015f)) == 0 && run(.5f, bump(.1f, .01f)) == 0);
  assert(run(.5f, [](float t) { return t < .1f ? 0.f : .05f * std::exp(-(t - .1f) / .03f) * std::sin(6.2831853f * 25 * (t - .1f)); }) == 0);
  // The series angle tracks asin closely enough for rates.
  for (float s = -.7f; s <= .7f; s += .05f) assert(std::abs(lateralDegrees(s) - std::asin(s) * 57.2957795f) < .2f);
  // An invalid sample stops the gesture but keeps tuning telemetry.
  Processor p; for (unsigned i = 0; i < 80; ++i) p.sample(rock(20, .2f)(i * kDt), i * kPeriodUs);
  const float peak = p.peakDegS; assert(peak > 50); p.idle(); assert(p.rock == 0 && p.peakDegS == peak);
  // Polling without fresh data clears a live kick even across timer rollover.
  constexpr uint32_t origin = uint32_t(-230'000);
  for (unsigned i = 0; i < 45; ++i) p.sample(rock(20, .2f)(i * kDt), origin + i * kPeriodUs);
  assert(std::abs(p.rock) > .4f);
  const uint32_t last = origin + 44 * kPeriodUs;
  assert(!p.expire(last + kStaleUs - 1));
  assert(p.expire(last + kStaleUs) && p.rock == 0 && p.peakDegS >= peak);
  assert(!p.expire(last + 2 * kStaleUs));
  p.sample(-.5f, last + 2 * kStaleUs);
  assert(p.rock == 0);
  // An overrun or a gap reacquires the baseline without a derivative spike.
  for (bool overrun : {false, true}) {
    Processor interrupted;
    for (unsigned i = 0; i < 45; ++i) interrupted.sample(rock(20, .2f)(i * kDt), i * kPeriodUs);
    assert(std::abs(interrupted.rock) > .4f);
    const uint32_t resumed = 44 * kPeriodUs + (overrun ? kPeriodUs : kGapUs);
    for (unsigned i = 0; i < kTaps; ++i) {
      interrupted.sample(.5f, resumed + i * kPeriodUs, overrun && i == 0);
      assert(interrupted.rock == 0);
    }
  }
  assert(word(1) == 32767 && word(-2) == -32767 && word(0) == 0);
  WakeActivity wake;
  assert(!wake.tilt(true,0,0));
  for(int angle=1;angle<int(WakeActivity::kTiltDegrees);++angle)assert(!wake.tilt(true,32767*angle/45,0));
  assert(wake.tilt(true,32767*int(WakeActivity::kTiltDegrees)/45,0));
  assert(!wake.tilt(false,0,0)&&!wake.tilt(true,0,15000));
  // A 40 deg/s sway or a short 90 deg/s twitch stays dark; a held 90 deg/s rock wakes.
  static_assert(WakeActivity::kRockSamples==24,"120 ms at 200 Hz");
  const auto gentle=word((40-kDeadDegS)/kFullDegS),strong=word((90-kDeadDegS)/kFullDegS);
  for(unsigned i=0;i<20;++i)assert(!wake.rock(gentle)&&!wake.rock(strong)&&!wake.rock(-strong));
  for(unsigned i=0;i+1<WakeActivity::kRockSamples;++i)assert(!wake.rock(strong));
  assert(!wake.rock(gentle)); // A 115 ms twitch that eases off starts over.
  for(unsigned i=0;i+1<WakeActivity::kRockSamples;++i)assert(!wake.rock(strong));
  assert(wake.rock(strong)&&!wake.rock(0)&&!wake.rock(strong));
  // Shake: the vertical axis with gravity and slow tilting removed.
  {Shake shake;const float pi=3.14159265f;
   // At rest, flat or tilted, and through sensor noise, it reads exactly zero.
   for(unsigned i=0;i<600;++i){shake.sample(1.f+.01f*std::sin(i*1.7f));assert(shake.shake==0);}
   // Tilting slowly to 45 degrees over two seconds changes gravity on the axis, not Shake.
   for(unsigned i=0;i<400;++i){shake.sample(1.f-.293f*i/400);assert(shake.shake==0);}
   for(unsigned i=0;i<400;++i){shake.sample(.707f);assert(shake.shake==0);}
   // A 10 ms key strike is removed by the median.
   shake.sample(1.9f);shake.sample(1.9f);for(unsigned i=0;i<40;++i){shake.sample(.707f);assert(shake.shake==0);}
   // A deliberate 3 Hz shake of 0.4 g swings both ways, well past the dead zone.
   float high=0,low=0;for(unsigned i=0;i<400;++i){shake.sample(.707f+.4f*std::sin(2*pi*3*i*kDt));high=std::max(high,shake.shake);low=std::min(low,shake.shake);}
   assert(high>.3f&&high<=1&&low<-.3f&&low>=-1&&shake.peakG>.2f);
   // It returns to zero when the board is still, and an idle keeps the telemetry.
   for(unsigned i=0;i<400;++i)shake.sample(.707f);assert(shake.shake==0);
   const float peak=shake.peakG;shake.idle();assert(shake.shake==0&&shake.peakG==peak&&!shake.started);
   // A hard shake saturates at full scale.
   for(unsigned i=0;i<200;++i)shake.sample(1.f+1.5f*std::sin(2*pi*3*i*kDt));assert(std::abs(shake.shake)<=1);}
  puts("Motion Rock and Shake: rate, impact rejection, stale expiry, overruns, gap recovery, gravity removal and shake range passed");
}
