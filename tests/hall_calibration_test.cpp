#include "../src/calibration/calibration.cpp"
#include "../src/scanner/pressure_mapping.h"
#include "release_files.h"
#include <cassert>
#include <iostream>

int main() {
  using namespace Calibration;
  begin();
  HallScanFrame frame{}; frame.valid_count = HexBoardHardware::kMainKeyCount;
  for (auto& raw : frame.raw) raw = 2200;
  assert(start(frame));
  assert(!setRawPeak(0, 1000));
  assert(capturedRestRaw(0) == 2200);
  assert(capturedRawDelta(0) == 0);
  for (unsigned i=0; i<20; ++i) { fake_millis += 20; update(frame); }
  frame.raw[0] = 3650; frame.raw[1] = 800;
  update(frame);
  assert(capturedRestRaw(0) == 2200);
  assert(capturedRawDelta(0) == 1448);
  assert(capturedRawDelta(1) == 1398);
  frame.raw[0] = 2200; update(frame);
  assert(capturedRawDelta(0) == 1448); // Peak survives release.
  assert(capturedRawDelta(133) == 0);
  assert(finish());
  assert(key(0).firm_raw_delta == 1448); // Positive rest guard.
  assert(key(1).firm_raw_delta == 1398); // Negative rest guard.
  const auto beforeRevision = revision();
  const auto positiveBase = key(0).baseline, negativeBase = key(1).baseline;
  assert(!setRawPeak(133, 1000)); assert(!setRawPeak(2, 1000));
  assert(!setRawPeak(0, 0)); assert(!setRawPeak(0, 4095-positiveBase+1));
  assert(!setRawPeak(1, negativeBase+1));
  assert(revision() == beforeRevision);
  assert(setRawPeak(0, 1200)); assert(setRawPeak(1, 1100));
  assert(revision() == beforeRevision+2);
  assert(key(0).baseline == positiveBase && key(1).baseline == negativeBase);
  assert(key(0).polarity == 1 && key(1).polarity == -1);
  assert(key(0).firm_endpoint == rawDeltaToTravel16(1200));
  assert(key(1).firm_endpoint == rawDeltaToTravel16(1100));
  assert(key(0).firm_raw_delta == 1200 && capturedRawDelta(1) == 1100);
  assert(summary().valid_keys == 2 && !summary().active);
  assert(setRawPeak(0, 1200)); assert(revision() == beforeRevision+2);
  const auto endpoint = key(0).firm_raw_delta;
  assert(save()); auto& stored = LittleFS.files[kCalibrationPath]; stored = releaseFile("calibration.bin", stored);
  clear(); assert(load()); assert(key(0).baseline == positiveBase && key(1).firm_raw_delta == 1100 && key(1).polarity == -1);
  assert(summary().valid_keys == 2); assert(key(0).firm_raw_delta == endpoint);
  auto saved = LittleFS.files[kCalibrationPath];
  LittleFS.files[kCalibrationPath].back() ^= 1;
  assert(!load()); assert(key(0).firm_raw_delta == endpoint);
  LittleFS.files[kCalibrationPath] = saved;

  // Unsupported versions do not replace active calibration or rewrite storage.
  auto obsolete=saved;
  auto& blob=*reinterpret_cast<CalibrationBlobV3*>(obsolete.data());blob.version=2;blob.crc32=computeBlobCrc(blob);
  LittleFS.files[kCalibrationPath]=obsolete;
  assert(!load() && key(0).firm_raw_delta==endpoint);
  assert(LittleFS.files[kCalibrationPath]==obsolete);
  LittleFS.files[kCalibrationPath]=saved;
  assert(hallDamperRawPressure16(3650,2202,1,965,1448)==65535);
  assert(hallDamperRawPressure16(3521,2202,1,965,1448)<65535); // Beyond LUT ceiling still expressive.
  assert(hallDamperRawPressure16(3167,2202,1,965,1448)==0);
  assert(hallDamperRawPressure16(1000,2200,-1,900,1500)==32768);
  assert(hallDamperRawPressure16(3650,2202,1,965,0)==0);
  assert(hallDamperRawPressure16(3650,2202,1,965,980)==0);
  assert(hallDamperEndAdc(1448,65535)==1448);
  assert(HallLinearization::travel16ToAdcDelta(HallLinearization::damperStartTravel16())==965);
  std::cout << "Hall raw endpoints, CRC persistence, obsolete-version rejection and unclipped damper mapping passed\n";
}
