#pragma once
#include <algorithm>
#include <cmath>
#include <stdint.h>

namespace StringContact {
// A unilateral spring/dashpot couples a moving mass to the loop's displacement
// port. Implicit force evaluation includes both string impedance and mass
// compliance; stiffness therefore cannot explode an explicit Euler step.
struct Coefficients { float clearance = .18f, mass = .08f, gravity = 1, spring = 10000, damping = 5, compliance = 0, restitution = 0, strength = .5f, marbleRate = 0; unsigned mode = 0; };
struct State {
  float position = .18f, velocity = 0, lastString = 0, impact = 0;
  uint32_t collisions = 0, random = 1, dropCountdown = 0, impactCooldown = 0;
  float ringY = 0; uint8_t pulse = 0; bool touching = false;
};
struct Prepared {
  float dt, gravityStep, inverseMassStep, forcePerGap, forcePerDelta, impactPerGap;
  float coupling, impactEnergy, meanDropSamples, dropVelocity;
  explicit Prepared(const Coefficients& c, float sampleTime) : dt(sampleTime) {
    coupling = std::min(1.0f, 2 * c.strength);
    impactEnergy = std::max(0.0f, 2 * c.strength - 1) * .18f;
    meanDropSamples = c.mode == 1 && c.marbleRate > 0 ? 1 / (dt * c.marbleRate) : 0;
    dropVelocity = meanDropSamples > 0 ? std::sqrt(2 * c.gravity * (.06f + std::max(0.0f, c.clearance))) : 0;
    if (!c.mode || c.mode >= 4) { gravityStep = inverseMassStep = forcePerGap = forcePerDelta = impactPerGap = 0; return; }
    const float inverseMass = c.mode == 3 ? 0 : 1 / c.mass;
    gravityStep = c.gravity * dt; inverseMassStep = inverseMass * dt;
    const float compliance = c.compliance + dt * dt * inverseMass;
    const float denominator = 1 + c.spring * compliance + c.damping * compliance / dt;
    forcePerGap = c.spring / denominator; forcePerDelta = c.damping / (dt * denominator);
    impactPerGap = c.mode == 1 && compliance > 0 ? 1 / compliance : 0;
  }
};
// Rare drop and pulse work stays shared; inline the hot collision arithmetic
// to avoid spilling the renderer's interpolators on every audio sample.
__attribute__((noinline)) inline uint32_t nextWait(State& s, const Prepared& p) {
  s.random ^= s.random << 13; s.random ^= s.random >> 17; s.random ^= s.random << 5;
  const float uniform = (float(s.random >> 8) + 1) / 16777217.0f;
  return uint32_t(std::max(1.0f / (125 * p.dt), -std::log(uniform) * p.meanDropSamples));
}
inline void arrive(State& s, const Prepared& p, float freeString) {
  s.dropCountdown = nextWait(s,p);
  s.position = freeString; s.velocity = -p.dropVelocity; s.lastString = freeString; s.touching = false;
}
__attribute__((always_inline)) inline float pulse(State& s, const Prepared& p, float string) {
  static constexpr float shape[8] = {.25f,.75f,1,.5f,-.5f,-1,-.75f,-.25f};
  return shape[8 - s.pulse--] * std::min(std::min(s.impact, p.impactEnergy), std::max(0.0f, .35f - std::abs(string)));
}
template<bool sampleScheduler = true, bool collisionPulse = true> inline float step(State& s, const Coefficients& c, const Prepared& p, float freeString) {
  if (!c.mode) { s.lastString = freeString; s.touching = false; return freeString; }
  if (s.impactCooldown) --s.impactCooldown;
  if constexpr (sampleScheduler) {
  if (p.meanDropSamples > 0) {
    if (s.dropCountdown) --s.dropCountdown;
    else {
      // A virtual emitter delivers independent marbles to the moving contact
      // port. Reuse one mass at a time; no particle pool or voice allocation.
      arrive(s,p,freeString);
    }
  } else s.dropCountdown = 0;
  }
  const float support = p.meanDropSamples > 0 ? std::min(0.0f, freeString) : c.clearance;
  const bool fixed = c.mode == 3;
  if (fixed) { s.position = c.clearance; s.velocity = 0; }
  else {
    s.velocity -= p.gravityStep;
    // A support holds the mass clear until reached by the vibrating string.
    if (s.position < support) { s.position = support; s.velocity = std::max(0.0f, s.velocity); }
  }
  const float massDisplacement = p.dt * s.velocity;
  const float gap = freeString - s.position - massDisplacement;
  float force = 0;
  if (gap > 0) force = std::max(0.0f, p.forcePerGap * gap + p.forcePerDelta * (freeString - s.lastString - massDisplacement));
  // Resolve the first impact separately from sustained spring contact. An
  // implicit spring alone loses the brief collision to numerical damping at
  // audio sample rates, especially for a hard object. Equal/opposite impulse
  // gives the mass a rebound and sends the strike back into the string.
  if (gap > 0 && !s.touching && p.impactPerGap > 0) {
    const float approach = std::max(0.0f, freeString - s.lastString - massDisplacement);
    force = std::max(force, p.impactPerGap * (gap + c.restitution * approach));
  }
  force *= p.coupling;
  const bool touching = force > 0;
  if (touching && !s.touching) {
    ++s.collisions;
    if (collisionPulse && !s.impactCooldown && c.mode != 3 && p.impactEnergy > 0) {
      s.pulse = 8; s.impact = p.impactEnergy;
      s.impactCooldown = uint32_t(1 / (125 * p.dt));
    }
  }
  s.touching = touching;
  const float string = freeString - c.compliance * force;
  if (!fixed) {
    s.velocity += p.inverseMassStep * force;
    s.position += p.dt * s.velocity;
    if (s.position < support) { s.position = support; s.velocity = std::max(0.0f, s.velocity); }
    if (c.mode == 2 && s.position > c.clearance + .025f) {
      s.position = c.clearance + .025f; s.velocity = -std::abs(s.velocity) * .45f;
    }
  }
  s.lastString = string;
  // A short zero-area force pulse makes strong collisions audible without
  // accumulating DC in the delay. Its energy tapers as the local wave grows.
  // This is an exciter inside the loop, not a gain on the pickup output.
  const float strike = collisionPulse && s.pulse ? pulse(s,p,string) : 0;
  return string + strike;
}
inline float step(State& s, const Coefficients& c, float freeString, float dt) { return step(s,c,Prepared(c,dt),freeString); }
}
