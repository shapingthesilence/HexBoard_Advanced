#pragma once
#include <stdint.h>
namespace JoystickCalibration { struct Profile; }
namespace Joystick {
struct Sample { uint16_t x=2048,y=2048; bool pressed=false,valid=false; uint32_t received=0; };
void request();
// One bounded stopped-audio transport step; true when an exchange completed.
bool service();
void cancel();
bool busy();
bool catalog(unsigned id,uint8_t* bytes,bool& complete); // Idle SPI only.
uint32_t takePowerLabCommand(char* command); // Destination has kCommandBytes+1 bytes.
// Accept raw audio-board ADCs; publish the global hardware Y inversion once.
bool accept(uint16_t x,uint16_t y,bool pressed,uint32_t sequence=0);
struct InputStats { uint32_t samples=0,lastGapMs=0,maxGapMs=0; };
InputStats inputStats();
Sample sample(); // Raw hardware-oriented values, for calibration and diagnostics.
Sample calibrated(Sample raw);
const JoystickCalibration::Profile& profile();
bool loadCalibration(); // Read only; missing/corrupt records leave defaults.
bool saveCalibration(const JoystickCalibration::Profile& value); // Explicit maintenance only.
}
