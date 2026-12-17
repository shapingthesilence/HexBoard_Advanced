#pragma once

#ifndef HEXBOARD_FREESTANDING
#include <Arduino.h>
#endif
#include <stdint.h>

namespace HexBoardHardware {

static constexpr uint16_t kMainKeyCount = 133;
static constexpr uint8_t kRowCount = 14;
static constexpr uint8_t kHallAdcCount = 7;
static constexpr uint8_t kHallColumnSteps = 19;
static constexpr uint32_t kSerialBaud = 115200;

static constexpr uint8_t kPinHallLdoEnable = 31;
static constexpr uint8_t kPinLedSwitchEnable = 34;
static constexpr uint16_t kLedCount = 133;
static constexpr uint8_t kPinLedsData = 3;
static constexpr uint8_t kPinAudioRun = 0;
static constexpr uint8_t kPinAudioSwdio = 1;
static constexpr uint8_t kPinAudioSwclk = 2;
static constexpr uint8_t kPinAudioMiso = 4;
static constexpr uint8_t kPinAudioCs = 5;
static constexpr uint8_t kPinAudioSck = 6;
static constexpr uint8_t kPinAudioMosi = 7;
static constexpr uint8_t kPinAudioIrq = 8;
static constexpr uint8_t kPinMainIrq = 9;
static constexpr uint8_t kPinLinkSense2 = 10;
static constexpr uint8_t kPinLinkSense1 = 11;
static constexpr uint8_t kPinLinkTermination = 12;
static constexpr uint8_t kPinOledCs = 13;
static constexpr uint8_t kPinOledSck = 14;
static constexpr uint8_t kPinOledMosi = 15;
static constexpr uint8_t kPinLinkTx = 16;
static constexpr uint8_t kPinLinkRx = 17;
static constexpr uint8_t kPinLinkDe = 18;
static constexpr uint8_t kPinDacReset = 19;
static constexpr uint8_t kPinOledDc = 20;
static constexpr uint8_t kPinOledReset = 21;
static constexpr uint8_t kPinBoostHold = 22;
static constexpr uint8_t kPinPowerButton = 23;
static constexpr uint8_t kPinAccelSda = 24;
static constexpr uint8_t kPinAccelScl = 25;
static constexpr uint8_t kPinMidiTx = 26;
static constexpr uint8_t kPinMidiRx = 27;
static constexpr uint8_t kPinUsbCurrentOut2 = 28;
static constexpr uint8_t kPinAccelInt2 = 29;
static constexpr uint8_t kPinUsbCurrentOut1 = 30;
static constexpr uint8_t kPinAccelInt1 = 32;

// Optional scanner timing probe pins for oscilloscope work. Leave at -1 to disable.
// Frame pulse rises at the start of each full scan. Step pulse wraps the ADC read window.
static constexpr int8_t kPinScannerFramePulse = -1;
static constexpr int8_t kPinScannerStepPulse = -1;

static constexpr uint8_t kPinHallSrClear = 35;
static constexpr uint8_t kPinHallSrClock = 36;
static constexpr uint8_t kPinHallLatchClock = 37;
static constexpr uint8_t kPinHallOutputEnable = 38;
static constexpr uint8_t kPinHallSerialData = 39;

static constexpr uint16_t kHallSettleUs = 30;
static constexpr uint8_t kHallSrLatchPulseUs = 0;
static constexpr bool kHallDisableColumnsWhileShifting = false;
static constexpr uint16_t kPowerRailSettleMs = 10;

static constexpr uint8_t kHallAdcPins[kHallAdcCount] = {
  40, 41, 42, 43, 44, 45, 46
};

}  // namespace HexBoardHardware

// 16 MiB of flash on each processor; 8 MiB of PSRAM on audio only. Keep both processors' pin definitions in this file.
namespace HexBoardAudioHardware {
static constexpr uint32_t kFlashBytes = 16u * 1024u * 1024u;
static constexpr uint32_t kPsramBytes = 8u * 1024u * 1024u;
static constexpr uint8_t kPinPsramCs = 0;
static constexpr uint8_t kPinChargerStatus = 1;
static constexpr uint8_t kPinSdSck = 2;
static constexpr uint8_t kPinSdMosi = 3;
static constexpr uint8_t kPinSdMiso = 4;
static constexpr uint8_t kPinSdCs = 7;
static constexpr uint8_t kPinJoystickButton = 8;
static constexpr uint8_t kPinCardDetect = 9;
static constexpr uint8_t kPinMainIrq = 10;
static constexpr uint8_t kPinAudioIrq = 11;
static constexpr uint8_t kPinMainMosi = 12;
static constexpr uint8_t kPinMainCs = 13;
static constexpr uint8_t kPinMainSck = 14;
static constexpr uint8_t kPinMainMiso = 15;
static constexpr uint8_t kPinVolumeDown = 16;
static constexpr uint8_t kPinMute = 17;
static constexpr uint8_t kPinVolumeUp = 18;
static constexpr uint8_t kPinChargeCurrent = 19;
static constexpr uint8_t kPinSda = 20;
static constexpr uint8_t kPinScl = 21;
static constexpr uint8_t kPinChargeEnable = 22;
static constexpr uint8_t kPinDacBclk = 23;
static constexpr uint8_t kPinDacWclk = 24;
static constexpr uint8_t kPinDacData = 25;
static constexpr uint8_t kPinPedalTip = 26;
static constexpr uint8_t kPinPedalRing = 27;
static constexpr uint8_t kPinJoystickX = 28;
static constexpr uint8_t kPinJoystickY = 29;
}  // namespace HexBoardAudioHardware
