#pragma once
#include "../../src/app/threshold_strike.h"
// The board's engine switch for tests that stub ThresholdStrike (weak, so the
// real one wins where threshold_strike.cpp is linked): each engine keeps its
// own thresholds and pressure mode, as a profile does.
namespace ThresholdStrike {
__attribute__((weak)) Config configForEngine(VelocityEngine kind) {
  struct Kept { uint16_t low, high, release; HallPressureMode mode; };
  static Kept kept[2] = {{7864, 45875, 3277, HallPressureMode::Damper}, {1250, 1758, 744, defaultPressureMode(VelocityEngine::Fixed)}};
  kind = offeredVelocityEngine(kind);
  Config c = config();
  const unsigned from = c.engine.kind == VelocityEngine::Fixed, to = kind == VelocityEngine::Fixed;
  kept[from] = {c.low_travel16, c.high_travel16, c.release_travel16, c.pressure_mode};
  c.low_travel16 = kept[to].low; c.high_travel16 = kept[to].high; c.release_travel16 = kept[to].release;
  c.pressure_mode = kept[to].mode; c.engine.kind = kind;
  return c;
}
// The engine in use's pressure curve: linear, for tests that stub ThresholdStrike.
__attribute__((weak)) const HallPressureCurve& pressureCurve() { static HallPressureCurve linear; return linear; }
__attribute__((weak)) const PressureHandles& pressureHandles() { static PressureHandles none; return none; }
}
