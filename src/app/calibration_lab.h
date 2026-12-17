#pragma once
#include <stdint.h>

namespace CalibrationLab {
// All work runs on main core 0. SysEx is pull-paced, scoped to an expiring
// owner token, and uses fixed buffers. Musical event queues remain untouched.
bool active();
void stop();
void service();
void request(uint16_t transaction, const uint8_t* payload, unsigned size, bool canAcquire);
}  // namespace CalibrationLab
