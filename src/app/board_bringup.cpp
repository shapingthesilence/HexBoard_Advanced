#include "board_bringup.h"
#include <pico.h>
#include "../config/hardware.h"

#include <Wire.h>
#include <atomic>
#include <initializer_list>
#include <hardware/gpio.h>
#include "../calibration/calibration.h"
#include "../scanner/hall_scanner.h"
#include "main_storage.h"
#include "threshold_strike.h"
#include "synth_output.h"
#include "motion.h"

#include "console_output.h"
#if defined(ARDUINO_ARCH_RP2040)
#define Serial ConsoleOutput::stream()
#endif

namespace {
using namespace HexBoardHardware;
std::atomic<bool> g_start_scanner{false};
bool g_dac_released = false;
bool g_have_frame = false;
uint32_t g_last_frame = 0;

void output(uint8_t pin, bool high) {
  gpio_init(pin);
  gpio_put(pin, high);
  gpio_set_dir(pin, GPIO_OUT);
}
}  // namespace

namespace BoardBringup {
void begin() {
  // No waiting for USB before battery hold and conservative output states.
  output(kPinBoostHold, true);
  output(kPinLinkDe, false);
  output(kPinLinkTermination, false);
  output(kPinDacReset, false);
  output(kPinLedSwitchEnable, false);
  output(kPinLedsData, false);
  output(kPinHallLdoEnable, false);
  output(kPinHallOutputEnable, true);
  output(kPinOledReset, false);
  output(kPinOledCs, true);
  output(kPinAudioCs, true);
  output(kPinMainIrq, false);
  // RUN is released to its pull-up. Never drive it high against another probe.
  pinMode(kPinAudioRun, INPUT);
  pinMode(kPinAudioSwdio, INPUT);
  pinMode(kPinAudioSwclk, INPUT);
  for (uint8_t pin : {kPinPowerButton, kPinUsbCurrentOut1, kPinUsbCurrentOut2,
                      kPinLinkSense1, kPinLinkSense2, kPinAudioIrq,
                      kPinAccelInt1, kPinAccelInt2}) {
    pinMode(pin, INPUT);
  }
  pinMode(kPinAudioIrq, INPUT_PULLDOWN); // Defined not-ready level when audio is blank/reset.
  MainStorage::begin();
  Calibration::begin();
  ThresholdStrike::begin();
}

// Runs every scanner frame on core 0; SRAM keeps it independent of XIP traffic.
void __not_in_flash_func(service)() {
  static HallScanFrame frame; // Persistent: no per-frame XIP memset of 400 bytes.
  if (HallScannerRuntime::copyLatestFrame(frame) &&
      (!g_have_frame || frame.frame_id != g_last_frame)) {
    g_have_frame = true;
    g_last_frame = frame.frame_id;
    Calibration::update(frame);
    SynthOutput::observeKeyDampers(frame);
  }
  ThresholdStrike::serviceDiagnostics();
}

void requestScannerStart() { g_start_scanner.store(true, std::memory_order_release); }
bool scannerStartRequested() { return g_start_scanner.load(std::memory_order_acquire); }

void printStatus(Stream& out) {
  out.print("board,firmware=p2-main-web-1,production=2026-09-11,scanner_requested=");
  out.print(scannerStartRequested());
  out.print(",scanner_ready=");
  out.print(HallScannerRuntime::isReady());
  out.print(",dac_released=");
  out.print(g_dac_released);
  out.println(",updater=spi_with_swd_ram_bootstrap,diagnostic_relay=1");
}

void printInputs(Stream& out) {
  out.print("board_inputs,uptime_ms="); out.print(millis());
  out.print(",power_button="); out.print(digitalRead(kPinPowerButton));
  out.print(",usb_out1="); out.print(digitalRead(kPinUsbCurrentOut1));
  out.print(",usb_out2="); out.print(digitalRead(kPinUsbCurrentOut2));
  out.print(",link1_raw="); out.print(digitalRead(kPinLinkSense1));
  out.print(",link2_raw="); out.print(digitalRead(kPinLinkSense2));
  out.print(",audio_irq_raw="); out.print(digitalRead(kPinAudioIrq));
  out.print(",accel_int1="); out.print(digitalRead(kPinAccelInt1));
  out.print(",accel_int2="); out.println(digitalRead(kPinAccelInt2));
}

void probeAccelerometer(Stream& out) {
#if defined(ARDUINO_ARCH_RP2040)
  if(Motion::busy()){out.println("accel,result=busy");return;}
#endif
  static bool initialized = false;
  if (!initialized) {
    Wire.setSDA(kPinAccelSda);
    Wire.setSCL(kPinAccelScl);
    Wire.begin();
    // Match the runtime tilt sampler; diagnostics must not slow its bus or
    // extend the bounded I2C failure timeout after playback has started.
    Wire.setClock(400000);
    Wire.setTimeout(1, true);
    initialized = true;
  }
  // Read WHO_AM_I at both legal addresses; no accelerometer mode writes.
  for (uint8_t address : {0x18, 0x19}) {
    Wire.beginTransmission(address);
    Wire.write(0x0F);
    const uint8_t error = Wire.endTransmission();
    out.print("accel,address=0x"); out.print(address, HEX);
    if (error || Wire.requestFrom(address, size_t(1)) != 1) {
      out.println(",result=no_response");
    } else {
      const uint8_t id = Wire.read();
      out.print(",who_am_i=0x"); out.print(id, HEX);
      out.println(id == 0x33 ? ",result=pass" : ",result=unexpected_id");
    }
  }
}

void setDacReleased(bool released) {
  digitalWrite(kPinDacReset, released ? HIGH : LOW);
  g_dac_released = released;
  if (released) delay(2);
}

void setPowerHold(bool enabled) { digitalWrite(kPinBoostHold, enabled ? HIGH : LOW); }

void rebootToBootloader() {
  setDacReleased(false);
#if defined(ARDUINO_ARCH_RP2040)
  Serial.flush();
  delay(25);
  rp2040.rebootToBootloader();
#endif
  for (;;) {}
}

void resetAudio() {
  setDacReleased(false);
  output(kPinAudioRun, false);
  delay(10);
  pinMode(kPinAudioRun, INPUT);
}
}  // namespace BoardBringup
