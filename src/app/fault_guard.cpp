#include "fault_guard.h"

namespace FaultGuard {
volatile uint32_t jobs = 0;
namespace { Record last; }
const Record& previous() { return last; }
}

#if defined(ARDUINO_ARCH_RP2040)
#include <Arduino.h>
#include <hardware/regs/watchdog.h>
#include <hardware/structs/psm.h>
#include <hardware/structs/sio.h>
#include <hardware/structs/watchdog.h>

extern "C" uint32_t __scratch_x_end__[], __scratch_y_end__[], __StackOneTop[], __StackTop[];

namespace {
// Watchdog scratch survives the reboot: 0 tag and flags, 1 jobs, 2 pc, 3 lr.
constexpr uint32_t kTag = 0x48420000, kTagMask = 0xffff0000;
constexpr uint32_t kCore1 = 1, kStack = 2, kFramed = 4;
constexpr uint32_t kStackOverflow = 1u << 20; // CFSR: UsageFault STKOF.
constexpr unsigned kReserveWords = 64;
uint32_t* limit(unsigned core) {
  // The register ignores its low three bits; round up so the limit stays inside the stack.
  return reinterpret_cast<uint32_t*>((uintptr_t(core ? __scratch_x_end__ : __scratch_y_end__) + 7) & ~uintptr_t(7));
}
}

extern "C" {
// Each core's stack while it records a fault: its own may be exhausted.
uint32_t hexboardFaultReserve[2][kReserveWords];

// RAM-resident and register-only: flash may be mid-write when a fault arrives.
void __attribute__((used, noreturn, section(".time_critical.hexboard_fault_record"))) hexboardFaultRecord(uint32_t* frame) {
  const unsigned core = sio_hw->cpuid & 1;
  const uint32_t status = *reinterpret_cast<volatile uint32_t*>(0xe000ed28);
  // A frame that would cross the limit is not stacked; the stack pointer then rests on the limit.
  const bool framed = frame > limit(core) && frame + 8 <= (core ? __StackOneTop : __StackTop);
  watchdog_hw->scratch[1] = FaultGuard::jobs;
  watchdog_hw->scratch[2] = framed ? frame[6] : 0;
  watchdog_hw->scratch[3] = framed ? frame[5] : 0;
  watchdog_hw->scratch[0] = kTag | (core ? kCore1 : 0) | (status & kStackOverflow ? kStack : 0) | (framed ? kFramed : 0);
  // watchdog_reboot(0, 0, 0), inline.
  hw_clear_bits(&watchdog_hw->ctrl, WATCHDOG_CTRL_ENABLE_BITS);
  watchdog_hw->scratch[4] = 0;
  hw_set_bits(&psm_hw->wdsel, PSM_WDSEL_BITS & ~(PSM_WDSEL_ROSC_BITS | PSM_WDSEL_XOSC_BITS));
  hw_set_bits(&watchdog_hw->ctrl, WATCHDOG_CTRL_TRIGGER_BITS);
  for (;;) {}
}

// Replaces the SDK's breakpoint handler. Lift the limit and move to this
// core's reserve before any C code runs.
void __attribute__((naked, used, section(".time_critical.hexboard_fault"))) isr_hardfault() {
  __asm volatile(
    "mrs r0, msp\n"
    "movs r1, #0\n"
    "msr msplim, r1\n"
    "ldr r1, =0xd0000000\n" // SIO CPUID: 0 or 1.
    "ldr r1, [r1]\n"
    "adds r1, #1\n"
    "lsls r1, r1, #8\n"     // This core's reserve top: (core + 1) * 64 words.
    "ldr r2, =hexboardFaultReserve\n"
    "adds r2, r2, r1\n"
    "mov sp, r2\n"
    "b hexboardFaultRecord\n"
    ".ltorg\n");
}
}
static_assert(kReserveWords * sizeof(uint32_t) == 256, "isr_hardfault shifts by eight");

namespace FaultGuard {
void armCore0() {
  const uint32_t tag = watchdog_hw->scratch[0];
  if ((tag & kTagMask) == kTag) {
    last.valid = true;
    last.core = tag & kCore1 ? 1 : 0;
    last.stack = tag & kStack;
    last.jobs = watchdog_hw->scratch[1];
    last.pc = watchdog_hw->scratch[2];
    last.lr = watchdog_hw->scratch[3];
    watchdog_hw->scratch[0] = 0;
  }
  __asm volatile("msr msplim, %0" : : "r"(limit(0)));
}
void armCore1() { __asm volatile("msr msplim, %0" : : "r"(limit(1))); }
}
#else
namespace FaultGuard {
void armCore0() {}
void armCore1() {}
}
#endif
