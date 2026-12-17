// The DSP estimate's rules, and a file of random sounds with their prices for
// dsp_budget_sync.mjs, which prices the same sounds with Sync's dspBudget.ts.
#include <cassert>
#include <cstdio>
#include <iostream>
#include "../src/synth/dsp_budget.h"

uint32_t seed = 1;
unsigned pick(unsigned n) { seed = seed * 1664525 + 1013904223; return (seed >> 8) % n; }

MusicalSpi::FxRack randomRack() {
  MusicalSpi::FxRack rack;
  unsigned slot = 0;
  for (unsigned id = 1; id <= SynthFx::kEffects; ++id) if (!pick(3)) rack.order[slot++] = uint8_t(id);
  rack.values[SynthFx::kEqRow4][SynthFx::kBypass] = uint16_t(pick(3) ? 0 : pick(256));
  rack.values[4][0] = uint16_t(pick(2) * 20000);
  for (auto& target : rack.routes) for (auto& depth : target) if (!pick(12)) depth = 1000;
  return rack;
}
WavetableSynth::Patch randomPatch() {
  using namespace WavetableSynth;
  Patch p = initial();
  // An illegal draw is taken back.
  const auto draw = [&](auto& slot, auto next) { const auto was = slot; slot = next; if (!valid(p)) slot = was; };
  // Half have a recorded attack, mono or stereo.
  if (pick(2)) { draw(p.parameters[AttackFrames], uint16_t(200 | (pick(2) ? AttackStereo32 : AttackMono32) << 14)); draw(p.parameters[TransientShape], optionValue(TransientShape, 3)); }
  else if (pick(2)) draw(p.parameters[TransientShape], optionValue(TransientShape, pick(3)));
  for (unsigned id : {Unison, UnisonMode, WarpMode, Osc2Shape, SubShape, Resonator, BodyMotion, FilterMode, FilterBypass, DriveMode})
    if (pick(2)) draw(p.parameters[id], optionValue(id, pick(8)));
  for (unsigned id : {Osc2Level, PhaseMod, Sub, Noise, Transient, ResonatorMix, KeyTrack}) p.parameters[id] = uint16_t(pick(2) * 20000);
  p.parameters[Brightness] = pick(2) ? 65535 : 30000; p.parameters[Cutoff] = pick(2) ? 65535 : 30000;
  p.parameters[Resonance] = uint16_t(pick(2) * 20000); p.parameters[FilterStereo] = pick(2) ? 32768 : 40000;
  const unsigned density = 1 + pick(8);
  for (auto& r : p.routes) if (!pick(density)) { Route next = {uint8_t(pick(SourceCount)), uint16_t(pick(ParameterCount)), 5000}; next.bypassed = !pick(4); draw(r, next); }
  for (unsigned i = 0; i < kRoutes; ++i) if (p.routes[i].source != SourceCount && !pick(3)) { const auto was = p; setRouteReading(p, i, 1 + pick(4), 0); if (!valid(p)) p = was; }
  for (auto& m : p.modifiers) if (pick(3)) draw(m, Modifier{uint16_t(pick(2) ? pick(8) : kRackConnection + pick(SynthFx::kTargets * SynthFx::kSources)), uint8_t(pick(SourceCount)), uint8_t(pick(5)), int16_t(pick(4) ? 9000 : 0)});
  return p;
}
template<class T> void list(FILE* f, const char* name, const T* values, unsigned count) {
  fprintf(f, ",\"%s\":[", name); for (unsigned i = 0; i < count; ++i) fprintf(f, i ? ",%lld" : "%lld", (long long)values[i]); fputc(']', f);
}
void writeRack(FILE* f, const MusicalSpi::FxRack& rack) {
  list(f, "order", rack.order, SynthFx::kSlots); list(f, "values", &rack.values[0][0], MusicalSpi::kFxRows * MusicalSpi::kFxParameters);
  list(f, "rackRoutes", &rack.routes[0][0], SynthFx::kTargets * SynthFx::kSources);
}

// Physical Strings sounds, from one connection to a full matrix.
void writeStrings(FILE* f) {
  using namespace MusicalSpi;
  for (unsigned n = 0; n < 1000; ++n) {
    const unsigned dense = 1 + pick(30);
    uint16_t parameters[kPhysicalParameters], settings[kModSettings]; int32_t routes[kPhysicalParameters * 3], tilt[kTiltRoutes], modulation[kModRoutes], controllers[kPhysicalParameters * 2];
    for (auto& v : parameters) v = uint16_t(pick(2) * 40000);
    for (unsigned i = 0; i < kModSettings; ++i) settings[i] = defaultModSetting(i);
    for (unsigned i = PhysicalPitch::kRoutes; i < PhysicalPitch::kSecondMod; ++i) if (!pick(dense)) settings[i] = 50000;
    for (unsigned i = PhysicalPitch::kSecondRoutes; i < PhysicalPitch::kRanges; ++i) if (!pick(dense)) settings[i] = 20000;
    const auto fill = [&](auto& table) { for (auto& v : table) v = pick(dense) ? 0 : 3000; };
    fill(routes); fill(tilt); fill(modulation); fill(controllers);
    const auto effects = randomRack(); const bool mono = pick(2), sample = pick(2);
    const unsigned us = DspBudget::cost(DspBudget::Strings{parameters, settings, routes, tilt, modulation, controllers, &effects, mono, sample});
    assert(us >= 650);
    if (!f) continue;
    fprintf(f, ",\n{\"us\":%u,\"mono\":%d,\"sample\":%d", us, mono, sample);
    list(f, "parameters", parameters, kPhysicalParameters); list(f, "settings", settings, kModSettings); list(f, "routes", routes, kPhysicalParameters * 3);
    list(f, "tilt", tilt, kTiltRoutes); list(f, "modulation", modulation, kModRoutes); list(f, "controllers", controllers, kPhysicalParameters * 2); writeRack(f, effects); fputc('}', f);
  }
}

int main(int argc, char** argv) {
  using namespace WavetableSynth; using DspBudget::cost;
  const MusicalSpi::FxRack empty;
  const unsigned base = cost(initial(), empty);
  // An edit fits, or makes an over-budget sound no dearer.
  assert(DspBudget::accepts(1000, 2873) && !DspBudget::accepts(1000, 2874) && DspBudget::accepts(3400, 3000));
  // A body is charged only while its Mix can be heard, and a switched-off effect not at all.
  auto body = initial(); body.parameters[Resonator] = optionValue(Resonator, ResonatorCustom); body.parameters[ResonatorMix] = 0;
  assert(cost(body, empty) == base); body.parameters[ResonatorMix] = 20000; assert(cost(body, empty) > base + 500);
  MusicalSpi::FxRack rack; rack.order[0] = 2; assert(cost(initial(), rack) == base + 220);
  rack.values[SynthFx::kEqRow4][SynthFx::kBypass] = 2; assert(cost(initial(), rack) == base);
  // A bypassed route costs nothing, and neither do its modifiers.
  auto routed = initial(); routed.routes[0].bypassed = 1; const unsigned off = cost(routed, empty);
  routed.modifiers[0] = {0, Velocity, 0, 9000}; assert(cost(routed, empty) == off); routed.routes[0].bypassed = 0; assert(cost(routed, empty) > off);

  FILE* f = argc > 1 ? fopen(argv[1], "w") : nullptr; assert(argc < 2 || f);
  if (f) fputc('[', f);
  unsigned routes = 0, modifiers = 0;
  for (unsigned n = 0; n < 1000; ++n) {
    const auto p = randomPatch(); const auto effects = randomRack(); assert(valid(p));
    for (const auto& r : p.routes) routes += routeActive(r);
    for (const auto& m : p.modifiers) modifiers += m.source != SourceCount;
    if (!f) continue;
    uint32_t words[kWords]; const unsigned count = wordCount(p); for (unsigned i = 0; i < count; ++i) words[i] = word(p, i);
    fprintf(f, "%s{\"us\":%u", n ? ",\n" : "", cost(p, effects)); list(f, "words", words, count); writeRack(f, effects); fputc('}', f);
  }
  assert(routes > 5000 && modifiers > 2000);  // The draws do hold modulation.
  writeStrings(f);
  if (f) { fputs("]\n", f); fclose(f); }
  std::cout << "DSP estimate rules passed; 1000 Wavetable sounds (" << routes << " routes, " << modifiers << " modifiers) and 1000 Physical Strings sounds priced\n";
}
