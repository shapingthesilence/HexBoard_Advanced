#pragma once
#if __has_include("pressure_step.h")
#include "pressure_step.h"
#else
#include "../../../../../src/synth/pressure_step.h"
#endif

// The active sound's step toward each new pressure value, once a block. The rack
// resolves it with its other settings and every voice follows it; core 0 writes
// between blocks.
namespace PressureStep {
inline float soundStep = .30428f;  // coefficient(128): the quickest, until a rack says.
}
