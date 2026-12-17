#include <Arduino.h>
#include <hardware/clocks.h>
#include <hardware/structs/qmi.h>
#include <hardware/regs/qmi.h>

// Arduino-Pico 5.6.0 ignores the requested Hz and re-enters QPI when only
// timing needs to change. Reconfigure the already initialized PSRAM directly.
// Before an upclock, max-select is bounded for BOTH old and new frequencies.
// Link --wrap=_Z19psram_reinit_timingm; main/controller builds are untouched.
extern "C" void __wrap__Z19psram_reinit_timingm(uint32_t hz) {
  const uint32_t current = clock_get_hz(clk_sys);
  if (!hz) hz = current;
  const uint32_t fastest = hz > current ? hz : current;
  const uint32_t slowest = hz < current ? hz : current;
  unsigned divisor = (fastest + RP2350_PSRAM_MAX_SCK_HZ - 1) / RP2350_PSRAM_MAX_SCK_HZ;
  if (divisor == 1 && fastest > 100000000) divisor = 2;
  const unsigned rxdelay = divisor + (fastest / divisor > 100000000);
  const unsigned maxSelect = uint64_t(slowest) * 8 / 64000000;
  const unsigned minDeselect = (uint64_t(fastest) * 18 + 999999999) / 1000000000 - (divisor + 1) / 2;
  qmi_hw->m[1].timing = 1u << QMI_M1_TIMING_COOLDOWN_LSB |
      QMI_M1_TIMING_PAGEBREAK_VALUE_1024 << QMI_M1_TIMING_PAGEBREAK_LSB |
      maxSelect << QMI_M1_TIMING_MAX_SELECT_LSB |
      minDeselect << QMI_M1_TIMING_MIN_DESELECT_LSB |
      rxdelay << QMI_M1_TIMING_RXDELAY_LSB |
      divisor << QMI_M1_TIMING_CLKDIV_LSB;
}
