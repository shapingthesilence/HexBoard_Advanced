#include "src/app/motion.h"
#include "src/app/serial_console.h"
#include "src/app/device_menu.h"
#include "src/app/led_diagnostics.h"
#include "src/app/midi_output.h"
#include "src/app/midi_in.h"
#include "src/app/synth_output.h"
#include "src/app/main_storage.h"
#include "src/scanner/hall_scanner.h"
#include "src/config/hardware.h"
#include "src/app/board_bringup.h"
#include "src/app/audio_update.h"
#include "src/app/power_control.h"
#include "src/app/web_control.h"
#include "src/app/main_scheduler.h"
#include "src/app/profiles.h"
#include "src/app/sketchbook.h"
#include "src/app/fault_guard.h"
#ifdef HEXBOARD_TWO_BOARD_BENCH
#include "src/app/two_board_bench.h"
#endif

#if !defined(PICO_RP2350) || !PICO_RP2350 || __PICO_RP2350A
#error "Main firmware requires the RP2350B target"
#endif

// Scanner timestamps use the hardware microsecond timer, never cycle counts.
// Avoid the Arduino cycle-counter SysTick exception on the acquisition core.
bool core1_disable_systick = true;

void setup() {
  MainScheduler::markStack();
  BoardBringup::begin();
  MidiOutput::begin();
  MidiOutput::setEnabled(false);
  MidiIn::begin();
  LedDiagnostics::begin();
  PowerControl::begin();
  SerialConsole::begin();
  DeviceMenu::begin();
  AudioUpdate::automatic(Serial);
  WebControl::begin();
  Sketchbook::begin();
  Profiles::begin();
  Motion::begin();
  // Key animations need sensing even before an instrument is selected.
  // Complete firmware maintenance before starting acquisition on core 1.
  BoardBringup::requestScannerStart();
  MainScheduler::begin();
  MainStorage::beforeWrite = SynthOutput::holdLease;
}

void loop() {
  MainScheduler::service();
}

void setup1() {
  FaultGuard::armCore1();
  while (!BoardBringup::scannerStartRequested()) delay(1);
  HallScannerRuntime::begin();
}

void __not_in_flash_func(loop1)() {
  // Stay in RAM instead of returning through Arduino's flash-resident main1
  // trampoline on every column. Core 0 owns all application/USB servicing.
  for (;;) HallScannerRuntime::loop();
}
