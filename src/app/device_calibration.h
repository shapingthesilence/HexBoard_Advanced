#pragma once
#include "menu_navigation.h"
#include "menu_display.h"
namespace DeviceCalibration {
enum class Stage : uint8_t { Off, Preview, Quiet, Baseline, Press, Test, Save, Saving, Saved, Discard, Choose, Range };
// All 133 keys, only the keys the player taps, the protected copy, or a look at
// how far each key's reading moves.
enum class Mode : uint8_t { All, Few, Restore, Range };
bool active();
Stage stage();
bool begin(Mode mode = Mode::All);
void cancel();
void input(MenuNavigation::Action action);
void service(); // Core 0: at most sixteen keys per LED composition slice.
void draw(MenuDisplay::Scene& scene);
}
