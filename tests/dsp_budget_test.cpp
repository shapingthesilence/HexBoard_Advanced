// The DSP estimate's rules, and a file of random sounds with their prices for
// dsp_budget_sync.mjs, which prices the same sounds with Sync's dspBudget.ts.
#include <cassert>
#include <cmath>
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
  // The Delay's Offset, either way, and its Skew.
  rack.values[SynthFx::kDelayRow2][SynthFx::kDelayOffset] = uint16_t(pick(3) * 30000);
  rack.values[SynthFx::kDelayRow2][SynthFx::kDelaySkew] = uint16_t(pick(3) * 20000);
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
    constexpr uint16_t modes[]={0,kFelt,kDoubleStrike,kScrape,kPluck,32768,65535,kReed,kJet,kEbow,kTremolo};
    parameters[ExcitationMode]=modes[n%11];
    parameters[ContactMode]=uint16_t(std::lround(pick(5)*65535/4.));
    if(n%3)parameters[DriveCharacter]=kBridgeWarm+(n/3)%9;
    for (unsigned i = 0; i < kModSettings; ++i) settings[i] = defaultModSetting(i);
    settings[PhysicalPitch::kPartner]=n%5;
    settings[PhysicalPitch::kTouchNode]=n%2?7:0;
    const auto extension=PhysicalPitch::extension((n/5)%PhysicalPitch::ExtensionCount);
    if(n%2)settings[extension]=47000;
    if(n%3)settings[extension+1+n%13]=48000;
    settings[PhysicalPitch::kSurface]=n%3?0:175;
    const unsigned keyRow=n%PhysicalPitch::kKeyRows;
    if(validModSetting(PhysicalPitch::kKeyRoutes+keyRow,48000))settings[PhysicalPitch::kKeyRoutes+keyRow]=48000;
    if(n%3==0)settings[PhysicalPitch::kContourRoutes+n%12]=49000;
    settings[PhysicalPitch::detailStart(n%4)+n%12]=45000;
    settings[PhysicalPitch::detailStart(4+n%4)+11]=42000;
    settings[PhysicalPitch::kPickup]=(n/4)%4;
    for (unsigned i = PhysicalPitch::kRoutes; i < PhysicalPitch::kSecondMod; ++i) if (!pick(dense)) settings[i] = 50000;
    for (unsigned i = PhysicalPitch::kSecondRoutes; i < PhysicalPitch::kRanges; ++i) if (!pick(dense)) settings[i] = 20000;
    for (unsigned i = PhysicalPitch::kCoarseRoutes; i < PhysicalPitch::kCoarseRanges; ++i) if (!pick(dense)) settings[i] = 40000;
    const auto fill = [&](auto& table) { for (auto& v : table) v = pick(dense) ? 0 : 3000; };
    fill(routes); fill(tilt); fill(modulation); fill(controllers);
    const auto effects = randomRack(); const bool mono = pick(2), sample = pick(2);
    // Curves and modifiers on some cells, a rack cell among them.
    PhysicalMatrix::Patch matrix;
    for (unsigned i = 0; i < PhysicalMatrix::kAssignments; ++i) if (!pick(4)) matrix.words[i] = uint16_t(1024 | pick(PhysicalMatrix::kRack));
    for (unsigned i = 0; i < PhysicalMatrix::kModifiers; ++i) if (pick(2)) { auto* m = matrix.words + PhysicalMatrix::kAssignments + 3 * i; m[0] = uint16_t(1 + pick(PhysicalMatrix::kCells)); m[1] = uint16_t(pick(PhysicalMatrix::kRenderColumns) | pick(5) << 4); m[2] = uint16_t(pick(3) * 4000); }
    const unsigned us = DspBudget::cost(DspBudget::Strings{parameters, settings, routes, tilt, modulation, controllers, &effects, mono, sample, &matrix});
    assert(us >= 650);
    if (!f) continue;
    fprintf(f, ",\n{\"us\":%u,\"mono\":%d,\"sample\":%d", us, mono, sample);
    list(f, "parameters", parameters, kPhysicalParameters); list(f, "settings", settings, kModSettings); list(f, "routes", routes, kPhysicalParameters * 3);
    list(f, "tilt", tilt, kTiltRoutes); list(f, "modulation", modulation, kModRoutes); list(f, "controllers", controllers, kPhysicalParameters * 2); list(f, "matrix", matrix.words, PhysicalMatrix::kWords); writeRack(f, effects); fputc('}', f);
  }
}

// A connection to a control the exciter or Contact leaves out is free, with
// its curve and modifier, and charged once the control is back.
void checkWaiting() {
  using namespace MusicalSpi; using DspBudget::cost;
  const FxRack empty;
  uint16_t parameters[kPhysicalParameters] = {}, settings[kModSettings]; int32_t routes[kPhysicalParameters * 3] = {}, tilt[kTiltRoutes] = {}, modulation[kModRoutes] = {}, controllers[kPhysicalParameters * 2] = {};
  for (unsigned i = 0; i < kModSettings; ++i) settings[i] = defaultModSetting(i);
  PhysicalMatrix::Patch matrix; const DspBudget::Strings sound{parameters, settings, routes, tilt, modulation, controllers, &empty, false, false, &matrix};
  const unsigned struck = cost(sound); parameters[ExcitationMode] = 65535; const unsigned bowed = cost(sound);
  modulation[2 * BowSpeed] = 9000; settings[PhysicalPitch::kSpringRoutes + BowForce] = 50000;
  const unsigned cell = BowSpeed * PhysicalMatrix::kColumns + 5; matrix.words[0] = uint16_t(1024 | cell); matrix.words[PhysicalMatrix::kAssignments] = uint16_t(cell + 1); matrix.words[PhysicalMatrix::kAssignments + 2] = 9000;
  assert(cost(sound) == bowed + 2 * 19 + 5 + 6); parameters[ExcitationMode] = 0; assert(cost(sound) == struck);
  routes[3 * MarbleRate] = routes[3 * Clearance] = 9000; assert(cost(sound) == struck);
  parameters[ContactMode] = 65535; assert(cost(sound) == struck + 70 + 19); parameters[ContactMode] = 0;
  assert(contactMode(0) == 0 && contactMode(16384) == 1 && contactMode(32768) == 2 && contactMode(49151) == 3 && contactMode(65535) == 4);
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

  checkWaiting();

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
