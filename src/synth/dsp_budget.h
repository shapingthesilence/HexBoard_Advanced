#pragma once
#include "protocol.h"

// What a sound costs to play: microseconds of an audio block's 2,902 µs, at the
// worst moment, for eight held voices and two releasing tails. Each thing a
// player can switch on has one price here, set so that the total stays above
// the peaks measured on the board.
//
// Sync shows the same estimate from the same prices (dspBudget.ts); the
// dsp_budget suite prices the same sounds with both. Main checks edits with it.
// A stored sound always loads, and audio plays what main sends.
namespace DspBudget {
constexpr unsigned kLimitUs = 2873;
// An edit has to fit, or at least not make an over-budget sound any dearer.
inline bool accepts(unsigned before, unsigned after) { return after <= kLimitUs || after <= before; }

// Distortion, Reverb, Delay, Chorus, Filter, Ensemble, EQ, Crusher.
constexpr unsigned kEffectUs[SynthFx::kEffects + 1] = {0, 60, 220, 40, 200, 200, 86, 70, 60};
constexpr unsigned kRackConnectionUs = 3;
inline unsigned cost(const MusicalSpi::FxRack& rack) {
  unsigned us = 0;
  for (auto id : rack.order) if (!SynthFx::bypassed(rack.values[SynthFx::kEqRow4][SynthFx::kBypass], id)) us += kEffectUs[id];
  for (const auto& target : rack.routes) for (auto depth : target) us += depth ? kRackConnectionUs : 0;
  return us;
}

inline unsigned cost(const WavetableSynth::Patch& p, const MusicalSpi::FxRack& rack) {
  using namespace WavetableSynth;
  const auto choice = [&](unsigned id) { return option(id, p.parameters[id]); };
  const auto moved = [&](unsigned id) { for (const auto& r : p.routes) if (routeActive(r) && r.destination == id) return true; return false; };
  const auto on = [&](unsigned id) { return p.parameters[id] > 0 || moved(id); };
  const unsigned copies = choice(Unison) + 1, warp = choice(WarpMode);

  // Each copy blends two spectral levels unless the table plays fully bright.
  unsigned us = 400 + copies * (p.parameters[Brightness] < 65470 || moved(Brightness) || warp ? 275 : 175);
  if (warp) us += warp == WarpSync || warp == WarpDuty ? 80 + 40 * copies : 15 + 32 * copies;
  if (on(Osc2Level) || on(PhaseMod)) us += (choice(Osc2Shape) == Osc2Table ? 225 : 85) + (on(PhaseMod) ? 95 : 0);
  if (on(Sub)) us += choice(SubShape) == SubSquare ? 80 : choice(SubShape) == SubSaw ? 45 : 30;
  if (on(Noise)) us += 20;
  if (on(Transient)) us += choice(TransientShape) == 3 && attackStereo(p) ? 140 : 75;
  if (on(ResonatorMix) && choice(Resonator)) us += choice(BodyMotion) == BodyCrossfade ? 890 : 530;
  // An open low-pass with no resonance or movement is skipped, as is a filter switched off.
  const bool open = !choice(FilterMode) && p.parameters[Cutoff] >= 65470 && p.parameters[Resonance] < kOpenResonance && !p.parameters[KeyTrack] &&
                    p.parameters[FilterStereo] == 32768 && !moved(Cutoff) && !moved(Resonance) && !moved(KeyTrack) && !moved(FilterStereo);
  if (!open && !choice(FilterBypass)) us += (choice(FilterMode) >= 3 ? 210 : 85) + (p.parameters[FilterStereo] != 32768 || moved(FilterStereo) ? 25 : 0);
  if (choice(DriveMode)) us += choice(DriveMode) >= DriveFold ? 290 : 240;

  // Routes and their modifiers, and a little more for one read through a drawn curve.
  const auto route = [&](bool curved) { us += curved ? 10 : 6; };
  for (unsigned i = 0; i < kRoutes; ++i) if (routeActive(p.routes[i])) route(routeCurve(p, i));
  for (const auto& m : p.modifiers) {
    if (m.source == SourceCount || !m.depth) continue;
    const unsigned c = connection(m);
    if (c < kRoutes ? routeActive(p.routes[c]) : rack.routes[(c - kRackConnection) / SynthFx::kSources][(c - kRackConnection) % SynthFx::kSources] != 0) route(m.curve);
  }
  return us + cost(rack);
}

// What the estimate reads of a Physical Strings sound.
struct Strings {
  const uint16_t *parameters, *settings;
  const int32_t *routes, *tilt, *modulation, *controllers;
  const MusicalSpi::FxRack* rack;
  bool mono, sample;  // sample: a recording is the exciter, and it is on.
  unsigned connections(unsigned id) const {
    unsigned n = 0;
    for (unsigned s = 0; s < 3; ++s) n += routes[3 * id + s] != 0;
    for (unsigned s = 0; s < 2; ++s)
      n += (tilt[2 * id + s] != 0) + (modulation[2 * id + s] != 0) + (controllers[2 * id + s] != 0) +
           (settings[PhysicalPitch::secondRouteWord(id, s)] != PhysicalPitch::kNeutral);
    return n + (settings[PhysicalPitch::kSpringRoutes + id] != PhysicalPitch::kNeutral);
  }
};
inline unsigned cost(const Strings& s) {
  using namespace MusicalSpi;
  const auto us = [&](unsigned poly, unsigned mono) { return s.mono ? mono : poly; };
  const auto on = [&](unsigned id) { return s.parameters[id] > 0 || s.connections(id); };
  const bool bow = s.parameters[ExcitationMode] > 32767;

  unsigned total = us(1250, 650) + (s.rack->values[4][0] ? 80 : 0);  // The shared Body.
  if (bow) total += us(350, 100);
  else if (s.sample) total += us(770, 200);
  if (on(Drive)) total += us(150, 40);
  if (on(Preparation) && !bow) total += us(200, 55);
  if (on(Irregularity)) total += us(60, 20);
  if (s.parameters[ContactMode]) total += us(70, 25);

  // Each control something moves, and each connection to it; Pitch retunes the string.
  for (unsigned id = 0; id < kPhysicalParameters; ++id) if (const unsigned n = s.connections(id)) total += us(16, 5) + us(3, 1) * n;
  unsigned pitch = 0;
  for (unsigned i = 0; i < PhysicalPitch::kSourceCount; ++i) pitch += s.settings[PhysicalPitch::pitchRouteWord(i)] != PhysicalPitch::kNeutral;
  if (pitch) total += us(200, 65) + us(3, 1) * pitch;
  return total + cost(*s.rack);
}
}
