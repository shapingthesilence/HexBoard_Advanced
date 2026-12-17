#include <cassert>
#include <iostream>
#include "../src/app/board_bringup.cpp"

static bool have_frame = false;
static uint32_t next_frame = 0;
static unsigned storage_starts = 0;
static unsigned calibration_starts = 0;
static unsigned calibration_updates = 0;
static unsigned velocity_starts = 0;
static unsigned velocity_services = 0;
static unsigned damper_frames = 0;
namespace SynthOutput {
void observeKeyDampers(const HallScanFrame&) { ++damper_frames; }
}
namespace MainStorage {
void begin() {
  assert(fake_gpio_value[HexBoardHardware::kPinBoostHold]);
  assert(!BoardBringup::scannerStartRequested());
  ++storage_starts;
}
}
namespace Calibration {
void begin() { assert(storage_starts == 1); ++calibration_starts; }
void update(const HallScanFrame&) { ++calibration_updates; }
}
namespace ThresholdStrike {
void begin() { ++velocity_starts; }
void service() { ++velocity_services; }
void serviceDiagnostics() { ++velocity_services; }
}
namespace HallScannerRuntime {
bool isReady() { return false; }
bool copyLatestFrame(HallScanFrame& frame) {
  if (!have_frame) return false;
  frame.frame_id = next_frame;
  return true;
}
}

int main() {
  using namespace HexBoardHardware;
  BoardBringup::begin();
  assert(!BoardBringup::scannerStartRequested());
  assert(calibration_starts == 1 && velocity_starts == 1);
  assert(fake_gpio_output[kPinBoostHold] && fake_gpio_value[kPinBoostHold]);
  for (uint8_t pin : {kPinHallLdoEnable, kPinLedSwitchEnable, kPinLinkDe,
                      kPinLinkTermination, kPinDacReset, kPinOledReset}) {
    assert(fake_gpio_output[pin] && !fake_gpio_value[pin]);
  }
  for (uint8_t pin : {kPinAudioRun, kPinAudioSwdio, kPinAudioSwclk,
                      kPinAudioIrq, kPinLinkSense1, kPinLinkSense2}) {
    assert(!fake_gpio_output[pin]);
  }
  assert(fake_gpio_value[kPinHallOutputEnable]);
  assert(fake_gpio_value[kPinAudioCs] && fake_gpio_value[kPinOledCs]);

  BoardBringup::service();
  assert(calibration_updates == 0 && velocity_services == 1);
  have_frame = true;
  BoardBringup::service(); // First frame may have ID zero.
  BoardBringup::service(); // Repeated frame must not inflate calibration samples.
  assert(calibration_updates == 1 && velocity_services == 3);
  ++next_frame;
  BoardBringup::service();
  assert(calibration_updates == 2 && velocity_services == 4 && damper_frames == 2);

  BoardBringup::requestScannerStart();
  BoardBringup::requestScannerStart();
  assert(BoardBringup::scannerStartRequested());
  // Request only publishes a flag; no core-0 Hall power/scan work.
  assert(!fake_gpio_value[kPinHallLdoEnable]);
  BoardBringup::setPowerHold(false);
  assert(!fake_gpio_value[kPinBoostHold]);
  BoardBringup::setPowerHold(true);
  assert(fake_gpio_value[kPinBoostHold]);
  BoardBringup::setDacReleased(true);
  assert(fake_gpio_value[kPinDacReset]);
  BoardBringup::resetAudio();
  assert(!fake_gpio_value[kPinDacReset]);
  assert(!fake_gpio_output[kPinAudioRun] && !fake_gpio_value[kPinAudioRun]);
  assert(!fake_gpio_output[kPinAudioSwdio] && !fake_gpio_output[kPinAudioSwclk]);
  std::cout << "Startup, scanner gate, headless services and audio reset tests passed\n";
}
