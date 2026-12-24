#include "calibration.h"
#include "../app/main_storage.h"
#include "../app/threshold_strike.h"
#include <pico.h>

#include <Arduino.h>
#include <LittleFS.h>
#include <stddef.h>
#include <string.h>
#include <memory>
#include <new>
#include "linearization_lut.h"

namespace {

using namespace HexBoardHardware;

static constexpr uint16_t kMoveFloor = 4096;
static constexpr uint16_t kFirmEndpointFloor = 4096;
static constexpr uint16_t kRestGuardCounts = 2;
static constexpr uint16_t kRestSampleMinFrames = 16;
static constexpr uint32_t kRestSampleMs = 250;
static constexpr uint16_t kTravelMax16 = 65535;
static constexpr uint16_t kNormalizedMax10 = 1023;
static constexpr uint32_t kCalibrationMagic = 0x324C4143;  // "CAL2"
static constexpr uint16_t kCalibrationVersion = 3;
static constexpr uint8_t kCalibrationFlagValid = 0x01;
static const char kCalibrationPath[] = "/hexboard-cal-v2.bin";
static const char kCalibrationTempPath[] = "/hexboard-cal-v2.tmp";
// The same record, with Calibration::Protected in `reserved`.
static const char kProtectedPath[] = "/hexboard-cal-factory.bin";
static const char kProtectedTempPath[] = "/hexboard-cal-factory.tmp";
static constexpr uint16_t kWeakMarginAdc = 100;

enum class CalibrationSource : uint8_t {
  None,
  Fresh,
  Flash,
  Saved,
  Protected
};

enum class CalibrationPhase : uint8_t {
  Idle,
  RestSampling,
  Capture
};

struct __attribute__((packed)) CalibrationBlobKeyV3 {
  uint16_t baseline, firm_endpoint, firm_raw_delta;
  int8_t polarity;
  uint8_t flags;
};
struct __attribute__((packed)) CalibrationBlobV3 {
  uint32_t magic;
  uint16_t version, key_count, entry_size, reserved;
  CalibrationBlobKeyV3 keys[kMainKeyCount];
  uint32_t crc32;
};
static_assert(offsetof(CalibrationBlobV3, crc32) == sizeof(CalibrationBlobV3) - sizeof(uint32_t),
              "CRC must remain the final calibration blob field");

KeyCalibration g_keys[kMainKeyCount];
uint16_t g_base[kMainKeyCount];
uint16_t g_min[kMainKeyCount];
uint16_t g_max[kMainKeyCount];
uint16_t g_rest_min[kMainKeyCount];
uint16_t g_rest_max[kMainKeyCount];
uint32_t g_rest_sum[kMainKeyCount];
bool g_active = false;
bool g_calibrated = false;
bool g_storage_ready = false;
bool g_partial = false;  // Measuring only g_chosen; g_keys keeps the rest.
HallKeySet g_chosen;
Calibration::Protected g_protected = Calibration::Protected::None;
CalibrationPhase g_phase = CalibrationPhase::Idle;
uint32_t g_frames = 0;
uint32_t g_rest_frames = 0;
uint32_t g_rest_start_ms = 0;
uint32_t g_revision = 0;
CalibrationSource g_source = CalibrationSource::None;
CalibrationSummary g_summary;
const KeyCalibration g_empty_key;

uint16_t spanAbove(uint16_t high, uint16_t base) {
  return high > base ? static_cast<uint16_t>(high - base) : 0;
}

uint16_t spanBelow(uint16_t base, uint16_t low) {
  return base > low ? static_cast<uint16_t>(base - low) : 0;
}

uint16_t __not_in_flash_func(rawDeltaToTravel16)(uint16_t delta) {
  return HallLinearization::adcDeltaToTravel16(delta);
}

// A key this sweep leaves alone.
bool untouched(uint16_t key) { return g_partial && !g_chosen.has(key); }

uint16_t guardedRestMax(uint16_t value) {
  const uint32_t guarded = static_cast<uint32_t>(value) + kRestGuardCounts;
  return guarded > 4095u ? 4095u : static_cast<uint16_t>(guarded);
}

uint16_t guardedRestMin(uint16_t value) {
  return value > kRestGuardCounts ? static_cast<uint16_t>(value - kRestGuardCounts) : 0;
}

uint32_t crc32Update(uint32_t crc, uint8_t data) {
  crc ^= data;
  for (uint8_t bit = 0; bit < 8; ++bit) {
    crc = (crc & 1u) ? ((crc >> 1) ^ 0xEDB88320u) : (crc >> 1);
  }
  return crc;
}

template<class Blob> uint32_t computeBlobCrc(const Blob& blob) {
  uint32_t crc = 0xFFFFFFFFu;
  const uint8_t* bytes = reinterpret_cast<const uint8_t*>(&blob);
  for (size_t i = 0; i < offsetof(Blob, crc32); ++i) {
    crc = crc32Update(crc, bytes[i]);
  }
  return crc ^ 0xFFFFFFFFu;
}

bool ensureStorageReady() {
  if (!g_storage_ready) {
    LittleFS.setConfig(LittleFSConfig().setAutoFormat(false));
    g_storage_ready = LittleFS.begin();
  }
  return g_storage_ready;
}

void startRestSampling(const HallScanFrame& frame) {
  for (uint16_t key = 0; key < kMainKeyCount; ++key) {
    const uint16_t raw = frame.raw[key];
    g_base[key] = raw;
    g_min[key] = raw;
    g_max[key] = raw;
    g_rest_min[key] = raw;
    g_rest_max[key] = raw;
    g_rest_sum[key] = raw;
  }
  g_rest_frames = 1;
  g_rest_start_ms = millis();
  g_phase = CalibrationPhase::RestSampling;
}

void __not_in_flash_func(sampleRestFrame)(const HallScanFrame& frame) {
  ++g_frames;
  ++g_rest_frames;
  for (uint16_t key = 0; key < kMainKeyCount; ++key) {
    const uint16_t raw = frame.raw[key];
    g_rest_sum[key] += raw;
    if (raw < g_rest_min[key]) {
      g_rest_min[key] = raw;
    }
    if (raw > g_rest_max[key]) {
      g_rest_max[key] = raw;
    }
  }
}

void finishRestSampling() {
  if (g_rest_frames == 0) {
    return;
  }

  for (uint16_t key = 0; key < kMainKeyCount; ++key) {
    const uint16_t average = static_cast<uint16_t>((g_rest_sum[key] + (g_rest_frames / 2u)) / g_rest_frames);
    g_base[key] = average;
    g_min[key] = average;
    g_max[key] = average;
  }
  g_phase = CalibrationPhase::Capture;
}

void rebuildSummaryFromKeys(uint32_t frames) {
  g_summary = {};
  g_summary.frames = frames;
  g_summary.min_firm_endpoint = 0xFFFFu;

  for (uint16_t key = 0; key < kMainKeyCount; ++key) {
    if (g_keys[key].valid) {
      ++g_summary.valid_keys;
      if (g_keys[key].firm_endpoint < g_summary.min_firm_endpoint) {
        g_summary.min_firm_endpoint = g_keys[key].firm_endpoint;
      }
      if (g_keys[key].firm_endpoint > g_summary.max_firm_endpoint) {
        g_summary.max_firm_endpoint = g_keys[key].firm_endpoint;
      }
    } else {
      ++g_summary.inactive_keys;
    }
  }

  if (g_summary.valid_keys == 0) {
    g_summary.min_firm_endpoint = 0;
  }
  g_summary.active = g_active;
  g_summary.calibrated = g_calibrated;
}

void clearRam() {
  memset(g_keys, 0, sizeof(g_keys));
  memset(g_base, 0, sizeof(g_base));
  memset(g_min, 0, sizeof(g_min));
  memset(g_max, 0, sizeof(g_max));
  memset(g_rest_min, 0, sizeof(g_rest_min));
  memset(g_rest_max, 0, sizeof(g_rest_max));
  memset(g_rest_sum, 0, sizeof(g_rest_sum));
  g_active = g_partial = false;
  g_calibrated = false;
  g_phase = CalibrationPhase::Idle;
  g_frames = 0;
  g_rest_frames = 0;
  g_rest_start_ms = 0;
  g_source = CalibrationSource::None;
  g_summary = {};
  ++g_revision;
}

void fillBlob(CalibrationBlobV3& blob) {
  memset(&blob, 0, sizeof(blob));
  blob.magic = kCalibrationMagic;
  blob.version = kCalibrationVersion;
  blob.key_count = kMainKeyCount;
  blob.entry_size = sizeof(CalibrationBlobKeyV3);

  for (uint16_t key = 0; key < kMainKeyCount; ++key) {
    blob.keys[key].baseline = g_keys[key].baseline;
    blob.keys[key].firm_endpoint = g_keys[key].firm_endpoint;
    blob.keys[key].firm_raw_delta = g_keys[key].firm_raw_delta;
    blob.keys[key].polarity = g_keys[key].polarity < 0 ? -1 : 1;
    blob.keys[key].flags = g_keys[key].valid ? kCalibrationFlagValid : 0;
  }

  blob.crc32 = computeBlobCrc(blob);
}

bool blobLooksValid(const CalibrationBlobV3& blob) {
  if (blob.magic != kCalibrationMagic ||
      blob.version != kCalibrationVersion ||
      blob.key_count != kMainKeyCount ||
      blob.entry_size != sizeof(CalibrationBlobKeyV3) ||
      blob.crc32 != computeBlobCrc(blob)) {
    return false;
  }

  for (uint16_t key = 0; key < kMainKeyCount; ++key) {
    const CalibrationBlobKeyV3& entry = blob.keys[key];
    const bool valid = (entry.flags & kCalibrationFlagValid) != 0;
    if (entry.baseline > 4095 || entry.firm_raw_delta > 4095 || (entry.flags & ~kCalibrationFlagValid)) return false;
    if (entry.firm_raw_delta && (!valid || (entry.polarity > 0 ? entry.baseline + entry.firm_raw_delta > 4095 : entry.firm_raw_delta > entry.baseline))) return false;
    if (valid && (entry.firm_endpoint == 0 || (entry.polarity != 1 && entry.polarity != -1))) {
      return false;
    }
  }
  return true;
}

// On the heap: a record is a third of core 0's stack.
using Record = std::unique_ptr<CalibrationBlobV3>;
Record newRecord() { return Record(new (std::nothrow) CalibrationBlobV3); }

bool readBlob(const char* path, CalibrationBlobV3& blob) {
  return ensureStorageReady() && MainStorage::read(path, &blob, sizeof(blob)) && blobLooksValid(blob);
}

bool coversEveryKey(const CalibrationBlobV3& blob) {
  for (const auto& entry : blob.keys) if (!(entry.flags & kCalibrationFlagValid) || !entry.firm_raw_delta) return false;
  return true;
}

bool publishProtected(CalibrationBlobV3& blob, Calibration::Protected kind) {
  blob.reserved = static_cast<uint16_t>(kind);
  blob.crc32 = computeBlobCrc(blob);
  if (!MainStorage::publish(kProtectedPath, kProtectedTempPath, &blob, sizeof(blob), true)) return false;
  g_protected = kind;
  return true;
}

// Before a save replaces the only calibration a board has had. False stops the
// save. A protected file this version cannot read is left as it is.
bool keepOriginal(CalibrationBlobV3& scratch) {
  if (LittleFS.exists(kProtectedPath) || !readBlob(kCalibrationPath, scratch) || !coversEveryKey(scratch)) return true;
  return publishProtected(scratch, Calibration::Protected::Original);
}

void applyKey(uint16_t key, const CalibrationBlobKeyV3& entry) {
  const bool valid = (entry.flags & kCalibrationFlagValid) != 0;
  g_keys[key].baseline = entry.baseline;
  g_keys[key].firm_endpoint = valid ? entry.firm_endpoint : 0;
  g_keys[key].firm_raw_delta = valid ? entry.firm_raw_delta : 0;
  g_keys[key].polarity = entry.polarity < 0 ? -1 : 1;
  g_keys[key].valid = valid;
}

void applyBlob(const CalibrationBlobV3& blob, CalibrationSource source) {
  for (uint16_t key = 0; key < kMainKeyCount; ++key) applyKey(key, blob.keys[key]);

  memset(g_base, 0, sizeof(g_base));
  memset(g_min, 0, sizeof(g_min));
  memset(g_max, 0, sizeof(g_max));
  memset(g_rest_min, 0, sizeof(g_rest_min));
  memset(g_rest_max, 0, sizeof(g_rest_max));
  memset(g_rest_sum, 0, sizeof(g_rest_sum));
  g_active = g_partial = false;
  g_calibrated = true;
  g_phase = CalibrationPhase::Idle;
  g_frames = 0;
  g_rest_frames = 0;
  g_rest_start_ms = 0;
  g_source = source;
  ++g_revision;
  rebuildSummaryFromKeys(0);
}

}  // namespace

namespace Calibration {

bool checkpoint(Snapshot& out) {
  if (g_active) return false;
  memcpy(out.keys,g_keys,sizeof(g_keys));out.summary=summary();out.source=uint8_t(g_source);
  return true;
}
void restore(const Snapshot& saved) {
  memcpy(g_keys,saved.keys,sizeof(g_keys));g_summary=saved.summary;
  g_active=g_partial=false;g_calibrated=saved.summary.calibrated;g_frames=saved.summary.frames;
  g_phase=CalibrationPhase::Idle;g_source=CalibrationSource(saved.source);++g_revision;
}
bool capturedKeyValid(uint16_t key_id) {
  return key_id<kMainKeyCount && rawDeltaToTravel16(capturedRawDelta(key_id))>=kMoveFloor;
}

void begin() {
  clearRam();

  g_protected = Protected::None;
  const Record blob = newRecord();
  if (!blob) return;
  const bool copy = readBlob(kProtectedPath, *blob);
  if (copy) g_protected = blob->reserved == uint16_t(Protected::Original) ? Protected::Original : Protected::Factory;
  if (readBlob(kCalibrationPath, *blob)) applyBlob(*blob, CalibrationSource::Flash);
  // Missing or damaged: play from the protected copy rather than not at all.
  else if (copy && readBlob(kProtectedPath, *blob)) applyBlob(*blob, CalibrationSource::Protected);
}

bool start(const HallScanFrame& frame, const HallKeySet* only) {
  if (frame.valid_count != kMainKeyCount || (only && (g_active || !g_calibrated || !only->count()))) {
    return false;
  }
  g_partial = only != nullptr;
  if (only) g_chosen = *only;
  startRestSampling(frame);
  g_active = true;
  g_calibrated = false;
  g_source = CalibrationSource::None;
  ++g_revision;
  g_frames = 1;
  if (!g_partial) memset(g_keys, 0, sizeof(g_keys));
  g_summary = {};
  g_summary.active = true;
  return true;
}

void __not_in_flash_func(update)(const HallScanFrame& frame) {
  if (!g_active || frame.valid_count != kMainKeyCount) {
    return;
  }

  if (g_phase == CalibrationPhase::RestSampling) {
    sampleRestFrame(frame);
    const bool enough_frames = g_rest_frames >= kRestSampleMinFrames;
    const bool enough_time = (millis() - g_rest_start_ms) >= kRestSampleMs;
    if (enough_frames && enough_time) {
      finishRestSampling();
    }
    return;
  }

  if (g_phase != CalibrationPhase::Capture) {
    return;
  }

  ++g_frames;
  for (uint16_t key = 0; key < kMainKeyCount; ++key) {
    const uint16_t raw = frame.raw[key];
    if (raw < g_min[key]) {
      g_min[key] = raw;
    }
    if (raw > g_max[key]) {
      g_max[key] = raw;
    }
  }
}

uint16_t capturedRawDelta(uint16_t key_id) {
  if (key_id >= kMainKeyCount) return 0;
  if (!g_active || untouched(key_id)) return g_keys[key_id].firm_raw_delta;
  if (g_phase != CalibrationPhase::Capture) return 0;
  const bool positive = spanAbove(g_max[key_id], g_base[key_id]) >= spanBelow(g_base[key_id], g_min[key_id]);
  return positive ? spanAbove(g_max[key_id], guardedRestMax(g_rest_max[key_id]))
                  : spanBelow(guardedRestMin(g_rest_min[key_id]), g_min[key_id]);
}

uint16_t capturedRestRaw(uint16_t key_id) {
  if (key_id >= kMainKeyCount) return 0;
  if (!g_active) return g_keys[key_id].baseline;
  if (g_phase == CalibrationPhase::RestSampling && g_rest_frames)
    return static_cast<uint16_t>((g_rest_sum[key_id] + g_rest_frames/2u)/g_rest_frames);
  return g_base[key_id];
}

void printProgress(Stream& out) {
  out.print("cal,peaks");
  for (uint16_t key_id = 0; key_id < kMainKeyCount; ++key_id) {
    out.print(','); out.print(capturedRawDelta(key_id));
  }
  out.println();
  out.print("cal,rests");
  for (uint16_t key_id = 0; key_id < kMainKeyCount; ++key_id) {
    out.print(','); out.print(capturedRestRaw(key_id));
  }
  out.println();
  out.print("cal,limits");
  for (const auto& entry : g_keys) {
    out.print(',');
    out.print(!g_active && entry.valid ? (entry.polarity > 0 ? 4095u-entry.baseline : entry.baseline) : 0);
  }
  out.println();
  unsigned low = 0, high = 4095;
  while (low < high) {
    const unsigned mid = (low + high) / 2;
    if (rawDeltaToTravel16(mid) < kMoveFloor) low = mid + 1;
    else high = mid;
  }
  out.print("cal,peak_edit,min="); out.print(low);
  out.print(",weak="); out.println(weakBelow());
}

bool finish() {
  if (!g_active || g_phase != CalibrationPhase::Capture) {
    return false;
  }

  for (uint16_t key = 0; key < kMainKeyCount; ++key) {
    if (untouched(key) || (g_partial && !capturedKeyValid(key))) continue;
    const uint16_t average_base = g_base[key];
    const uint16_t up_delta = spanBelow(average_base, g_min[key]);
    const uint16_t down_delta = spanAbove(g_max[key], average_base);
    const bool positive = down_delta >= up_delta;
    const uint16_t base_raw = positive ? guardedRestMax(g_rest_max[key]) : guardedRestMin(g_rest_min[key]);
    const uint16_t firm_raw_delta = positive ? spanAbove(g_max[key], base_raw) : spanBelow(base_raw, g_min[key]);
    const uint16_t firm_endpoint = rawDeltaToTravel16(firm_raw_delta);

    g_keys[key].firm_raw_delta = firm_endpoint >= kMoveFloor ? firm_raw_delta : 0;
    g_keys[key].baseline = base_raw;
    g_keys[key].polarity = positive ? 1 : -1;
    g_keys[key].valid = firm_endpoint >= kMoveFloor;
    g_keys[key].firm_endpoint = g_keys[key].valid
                                  ? (firm_endpoint < kFirmEndpointFloor ? kFirmEndpointFloor : firm_endpoint)
                                  : 0;
  }

  g_active = g_partial = false;
  g_calibrated = true;
  g_phase = CalibrationPhase::Idle;
  g_source = CalibrationSource::Fresh;
  ++g_revision;
  rebuildSummaryFromKeys(g_frames);
  return true;
}

bool setRawPeak(uint16_t key_id, uint16_t delta) {
  if (g_active || !g_calibrated || key_id >= kMainKeyCount || !g_keys[key_id].valid) return false;
  auto& entry = g_keys[key_id];
  const unsigned maximum = entry.polarity > 0 ? 4095u - entry.baseline : entry.baseline;
  const uint16_t travel = rawDeltaToTravel16(delta);
  if (delta > maximum || travel < kMoveFloor) return false;
  if (entry.firm_raw_delta == delta) return true;
  entry.firm_raw_delta = delta;
  entry.firm_endpoint = travel < kFirmEndpointFloor ? kFirmEndpointFloor : travel;
  g_source = CalibrationSource::Fresh;
  ++g_revision;
  rebuildSummaryFromKeys(g_frames);
  return true;
}

void clear() {
  clearRam();
}

bool save() {
  if (!g_calibrated || g_active || !ensureStorageReady()) {
    return false;
  }

  const Record blob = newRecord();
  if (!blob || !keepOriginal(*blob)) return false;
  fillBlob(*blob);
  if (!MainStorage::publish(kCalibrationPath, kCalibrationTempPath, blob.get(), sizeof(*blob))) return false;

  g_source = CalibrationSource::Saved;
  return true;
}

bool load() {
  const Record blob = newRecord();
  if (!blob || !readBlob(kCalibrationPath, *blob)) return false;
  applyBlob(*blob, CalibrationSource::Flash);
  return true;
}

bool saveFactory() {
  if (!g_calibrated || g_active || !ensureStorageReady()) return false;
  const Record blob = newRecord();
  if (!blob) return false;
  fillBlob(*blob);
  return coversEveryKey(*blob) && publishProtected(*blob, Protected::Factory);
}

Protected protectedCopy() { return g_protected; }

const char* protectedText() {
  return g_protected == Protected::Factory ? "factory" : g_protected == Protected::Original ? "original" : "none";
}

bool restoreProtected(const HallKeySet* only) {
  if (g_active || (only && (!g_calibrated || !only->count()))) return false;
  const Record blob = newRecord();
  if (!blob || !readBlob(kProtectedPath, *blob)) return false;
  if (!only) { applyBlob(*blob, CalibrationSource::Fresh); return true; }
  for (uint16_t key = 0; key < kMainKeyCount; ++key)
    if (only->has(key) && (blob->keys[key].flags & kCalibrationFlagValid)) applyKey(key, blob->keys[key]);
  g_source = CalibrationSource::Fresh;
  ++g_revision;
  rebuildSummaryFromKeys(g_frames);
  return true;
}

uint16_t weakBelow() {
  return HallLinearization::travel16ToAdcDelta(ThresholdStrike::Config{}.pressure_start_travel16) + kWeakMarginAdc;
}

void printProtected(Stream& out) {
  const Record blob = newRecord();
  const bool readable = blob && readBlob(kProtectedPath, *blob);
  if (readable) {
    out.print("cal,protected_peaks");
    for (const auto& entry : blob->keys) { out.print(','); out.print(entry.firm_raw_delta); }
    out.println();
  }
  out.print("cal,protected,copy="); out.println(readable ? protectedText() : "none");
}

bool eraseSaved() {
  if (!ensureStorageReady()) {
    return false;
  }

  MainStorage::remove(kCalibrationTempPath);
  const bool ok = !LittleFS.exists(kCalibrationPath) || MainStorage::remove(kCalibrationPath);
  if (ok && (g_source == CalibrationSource::Flash || g_source == CalibrationSource::Saved)) {
    g_source = g_calibrated ? CalibrationSource::Fresh : CalibrationSource::None;
  }
  return ok;
}

CalibrationSummary summary() {
  CalibrationSummary out = g_summary;
  out.active = g_active;
  out.calibrated = g_calibrated;
  if (g_active) {
    out.frames = g_frames;
  }
  return out;
}

const KeyCalibration& key(uint16_t key_id) {
  if (key_id >= kMainKeyCount) {
    return g_empty_key;
  }
  return g_keys[key_id];
}

uint32_t __not_in_flash_func(revision)() {
  return g_revision;
}

const char* statusText() {
  if (g_phase == CalibrationPhase::RestSampling) {
    return "rest";
  }
  if (g_active) {
    return "running";
  }
  if (!g_calibrated) {
    return "idle";
  }
  if (g_source == CalibrationSource::Flash || g_source == CalibrationSource::Protected) {
    return "loaded";
  }
  if (g_source == CalibrationSource::Saved) {
    return "saved";
  }
  return "done";
}

const char* sourceText() {
  switch (g_source) {
    case CalibrationSource::Fresh: return "ram";
    case CalibrationSource::Flash: return "flash";
    case CalibrationSource::Saved: return "saved";
    case CalibrationSource::Protected: return "protected";
    case CalibrationSource::None:
    default:
      return "none";
  }
}

uint32_t restSampleMs() {
  return kRestSampleMs;
}

bool __not_in_flash_func(travel16)(uint16_t key_id, uint16_t raw, uint16_t& travel16_out) {
  travel16_out = 0;
  if (!g_calibrated || key_id >= kMainKeyCount) {
    return false;
  }

  const KeyCalibration& c = g_keys[key_id];
  if (!c.valid) {
    return false;
  }

  int32_t raw_delta = static_cast<int32_t>(raw) - static_cast<int32_t>(c.baseline);
  if (c.polarity < 0) {
    raw_delta = -raw_delta;
  }
  if (raw_delta <= 0) {
    return true;
  }

  travel16_out = rawDeltaToTravel16(raw_delta > 0xFFFF ? 0xFFFFu : static_cast<uint16_t>(raw_delta));
  return true;
}

uint16_t normalized10(uint16_t key_id, uint16_t raw) {
  uint16_t travel = 0;
  if (!travel16(key_id, raw, travel)) {
    return 0;
  }

  return static_cast<uint16_t>(
    (static_cast<uint32_t>(travel) * kNormalizedMax10 + (kTravelMax16 / 2u)) / kTravelMax16
  );
}

bool travelDistanceMm100(uint16_t key_id, uint16_t raw, uint16_t& mm100) {
  mm100 = 0;
  uint16_t travel = 0;
  const bool ok = travel16(key_id, raw, travel);
  mm100 = HallLinearization::travel16ToMm100(travel);
  return ok;
}

bool mostPressed(const HallScanFrame& frame, PressedKeySnapshot& out) {
  out = {};
  if (!g_calibrated || frame.valid_count != kMainKeyCount) {
    return false;
  }

  for (uint16_t key = 0; key < kMainKeyCount; ++key) {
    const uint16_t value = normalized10(key, frame.raw[key]);
    if (value > out.value10) {
      uint16_t mm100 = 0;
      travelDistanceMm100(key, frame.raw[key], mm100);
      out.valid = true;
      out.key_id = key;
      out.raw = frame.raw[key];
      out.value10 = value;
      out.mm100 = mm100;
    }
  }
  return out.valid;
}

void printSummary(Stream& out) {
  const CalibrationSummary s = summary();
  out.print("cal,status=");
  out.print(statusText());
  out.print(",source=");
  out.print(sourceText());
  out.print(",storage=");
  out.print(g_storage_ready ? 1 : 0);
  out.print(",lut=");
  out.print(HallLinearization::profileName());
  out.print(",frames=");
  out.print(s.frames);
  out.print(",valid=");
  out.print(s.valid_keys);
  out.print(",inactive=");
  out.print(s.inactive_keys);
  unsigned raw_endpoints = 0;
  for (const auto& key : g_keys) if (key.valid && key.firm_raw_delta) ++raw_endpoints;
  out.print(",raw_endpoints="); out.print(raw_endpoints);
  out.print(",protected="); out.print(protectedText());
  out.print(",min_firm=");
  out.print(s.min_firm_endpoint);
  out.print(",max_firm=");
  out.println(s.max_firm_endpoint);
}

void printPressed(Stream& out, const HallScanFrame& frame) {
  PressedKeySnapshot pressed;
  if (!mostPressed(frame, pressed)) {
    out.println("press,none");
    return;
  }

  out.print("press,");
  out.print(frame.frame_id);
  out.print(",");
  out.print(pressed.key_id);
  out.print(",");
  out.print(pressed.value10);
  out.print(",");
  out.print(pressed.mm100);
  out.print(",");
  out.println(pressed.raw);
}

}  // namespace Calibration
