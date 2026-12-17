#pragma once

#include "../update/power_lab_bridge.h"
#include <Arduino.h>

namespace AudioPowerLab {
void submit(const char* text,bool music,Stream& out);
void offer(const AudioUpdateProtocol::Frame& request,AudioUpdateProtocol::Frame& reply);
bool accept(const AudioUpdateProtocol::Frame& frame);
void serviceUsb();
}
