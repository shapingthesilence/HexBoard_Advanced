#pragma once

#include <stdint.h>
#include "../config/hardware.h"
#include "../scanner/hall_scanner.h"

struct KeyCalibration {
  // Baseline is raw ADC; firm_endpoint is linearized travel at a firm damper press.
  uint16_t baseline = 0;
  uint16_t firm_endpoint = 0;
  uint16_t firm_raw_delta = 0; // Zero on migrated calibration: recapture for damper expression.
  int8_t polarity = 1;
  bool valid = false;
};

struct CalibrationSummary {
  bool active = false;
  bool calibrated = false;
  uint32_t frames = 0;
  uint16_t valid_keys = 0;
  uint16_t inactive_keys = 0;
  uint16_t min_firm_endpoint = 0;
  uint16_t max_firm_endpoint = 0;
};

struct PressedKeySnapshot {
  bool valid = false;
  uint16_t key_id = 0;
  uint16_t raw = 0;
  uint16_t value10 = 0;
  uint16_t mm100 = 0;
};

namespace Calibration {
// Core-0 RAM checkpoint for a cancellable guided calibration. No flash access.
struct Snapshot {
  KeyCalibration keys[HexBoardHardware::kMainKeyCount];
  CalibrationSummary summary;
  uint8_t source=0;
};
bool checkpoint(Snapshot& out);
void restore(const Snapshot& saved);
bool capturedKeyValid(uint16_t key_id);

void begin();
bool start(const HallScanFrame& frame);
void update(const HallScanFrame& frame);
bool finish();
// RAM-only edit of an existing valid key; retains captured baseline/polarity.
bool setRawPeak(uint16_t key_id, uint16_t delta);
void clear();
bool save();
bool load();
bool eraseSaved();
CalibrationSummary summary();
const KeyCalibration& key(uint16_t key_id);
uint32_t revision();
const char* statusText();
const char* sourceText();
uint32_t restSampleMs();
bool travel16(uint16_t key_id, uint16_t raw, uint16_t& travel16_out);
uint16_t normalized10(uint16_t key_id, uint16_t raw);
bool travelDistanceMm100(uint16_t key_id, uint16_t raw, uint16_t& mm100);
bool mostPressed(const HallScanFrame& frame, PressedKeySnapshot& out);
void printSummary(Stream& out);
uint16_t capturedRawDelta(uint16_t key_id);
uint16_t capturedRestRaw(uint16_t key_id);
void printProgress(Stream& out);
void printPressed(Stream& out, const HallScanFrame& frame);

}  // namespace Calibration
