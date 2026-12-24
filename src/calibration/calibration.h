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

// Some of the 133 keys.
struct HallKeySet {
  uint32_t bits[(HexBoardHardware::kMainKeyCount + 31u) / 32u] = {};
  bool has(uint16_t key) const { return key < HexBoardHardware::kMainKeyCount && (bits[key / 32u] >> (key % 32u) & 1u); }
  void add(uint16_t key) { if (key < HexBoardHardware::kMainKeyCount) bits[key / 32u] |= uint32_t(1) << (key % 32u); }
  void flip(uint16_t key) { if (key < HexBoardHardware::kMainKeyCount) bits[key / 32u] ^= uint32_t(1) << (key % 32u); }
  unsigned count() const { unsigned n = 0; for (const uint32_t word : bits) n += __builtin_popcount(word); return n; }
};

namespace Calibration {
// The protected copy a player can go back to. HexBoard Setup writes Factory.
// A board set up before that existed keeps its first complete calibration as
// Original, just before a save would replace it.
enum class Protected : uint8_t { None = 0, Factory = 1, Original = 2 };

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
// Only the keys in `only` are measured again; the rest keep their calibration.
// That needs a calibrated board. Null measures all 133.
bool start(const HallScanFrame& frame, const HallKeySet* only = nullptr);
void update(const HallScanFrame& frame);
// Every key of a full sweep that was not pressed is left inactive. A key
// chosen for a partial one and not pressed keeps the calibration it had.
bool finish();
// RAM-only edit of an existing valid key; retains captured baseline/polarity.
bool setRawPeak(uint16_t key_id, uint16_t delta);
void clear();
bool save();
bool load();
bool eraseSaved(); // Never touches the protected copy.
// Writes the current calibration, which must cover all 133 keys, as Factory.
bool saveFactory();
Protected protectedCopy();
const char* protectedText();
// RAM only, like a finished sweep: save() keeps it. Null restores all 133.
bool restoreProtected(const HallKeySet* only = nullptr);
// A firm press with less movement than this points to a light press or a weak
// or misplaced magnet: a margin past where a new board's pressure starts.
uint16_t weakBelow();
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
void printProtected(Stream& out);
void printPressed(Stream& out, const HallScanFrame& frame);

}  // namespace Calibration
