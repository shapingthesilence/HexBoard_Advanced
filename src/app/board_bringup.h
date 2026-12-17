#pragma once

#include <Arduino.h>

namespace BoardBringup {
void begin();
void service();
void requestScannerStart();
bool scannerStartRequested();
void printStatus(Stream& out);
void printInputs(Stream& out);
void probeAccelerometer(Stream& out);
void resetAudio();
void setDacReleased(bool released);
void setPowerHold(bool enabled);
// Releases the DAC and restarts the main controller into the RP2350 USB
// bootloader. The caller quiets MIDI and lights first. Does not return.
[[noreturn]] void rebootToBootloader();
}  // namespace BoardBringup
