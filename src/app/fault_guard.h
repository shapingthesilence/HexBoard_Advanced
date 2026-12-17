#pragma once
#include <stdint.h>

// A core that runs past its stack, or takes any other hard fault, records what
// was running and reboots. Without this, a core-0 overrun writes over the
// musical SPI frames and the scanner core's stack, and the board then stops
// answering USB until its power is cycled. Each core's limit is the lowest
// address its stack may use (Cortex-M33 MSPLIM); routine work never reaches it.
namespace FaultGuard {
// Nested core-0 scheduler job ids, innermost in the low byte; zero outside a job.
extern volatile uint32_t jobs;
void armCore0(); // First call in setup(): also reads the previous boot's record.
void armCore1(); // First call on the scanner core.
struct Record {
  bool valid = false, stack = false;
  uint8_t core = 0;
  uint32_t jobs = 0, pc = 0, lr = 0; // pc and lr are zero when no frame was stacked.
};
const Record& previous(); // The fault that caused the last reboot, if one did.
}
