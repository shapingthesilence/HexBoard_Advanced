#pragma once
#include <Arduino.h>

namespace SerialConsole {

void begin();
void loop();
// Core-0 calibration operations only; no general Serial console forwarding.
void calibrationCommand(char* text, Stream& out);

}  // namespace SerialConsole
