#include "activity.h"
#include "calibration_lab.h"
#include "device_calibration.h"
#include "power_control.h"
#include "sampler_library.h"
#include "synth_output.h"
#include "web_control.h"
#include "../calibration/calibration.h"

namespace Activity {
uint16_t active() {
  uint16_t now = WebControl::work();
  if (PowerControl::poweringOff()) now |= PoweringOff;
  if (DeviceCalibration::active()) now |= KeyWizard;
  if (Calibration::summary().active) now |= KeyCapture;
  if (CalibrationLab::active()) now |= Lab;
  if (SamplerLibrary::busy()) now |= SamplerWork;
  if (SynthOutput::presetJobState().phase == 1) now |= PresetJob;
  if (SynthOutput::pending()) now |= SynthSwitch;
  if (SynthOutput::presetEditing()) now |= PresetEdit;
  if (SynthOutput::auditionHeld()) now |= Preview;
  return now;
}
const char* notice(uint16_t activities) {
  static const char* const text[] = {
    "Powering off", "Calibrating keys", "Calibrating keys", "Calibration lab open",
    "Sync has control", "Sync is transferring", "Saving settings", "Loading setup",
    "Loading sampler", "Sound library busy", "Starting sound", "Sync is editing",
    "Previewing a sound"};
  for (unsigned bit = 0; bit < sizeof(text) / sizeof(text[0]); ++bit)
    if (activities & (1u << bit)) return text[bit];
  return "";
}
}
