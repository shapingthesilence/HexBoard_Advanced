#pragma once
#include "menu_navigation.h"
#include "menu_display.h"
namespace DeviceCalibration {
enum class Stage : uint8_t { Off, Preview, Quiet, Baseline, Press, Test, Save, Saving, Saved, Discard };
bool active();
Stage stage();
bool begin();
void cancel();
void input(MenuNavigation::Action action);
void service(); // Core 0: at most sixteen keys per LED composition slice.
void draw(MenuDisplay::Scene& scene);
}
