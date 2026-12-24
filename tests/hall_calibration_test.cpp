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
  assert(save()); LittleFS.files[kCalibrationPath] = releaseFile("calibration.bin");
  clear(); assert(load()); assert(key(0).baseline == positiveBase && key(1).firm_raw_delta == 1100 && key(1).polarity == -1);
  assert(summary().valid_keys == 2); assert(key(0).firm_raw_delta == endpoint);
  auto saved = LittleFS.files[kCalibrationPath];
  LittleFS.files[kCalibrationPath].back() ^= 1;
  assert(!load()); assert(key(0).firm_raw_delta == endpoint);
  LittleFS.files[kCalibrationPath] = saved;

  // The fixture covers two keys, so no save has kept it as the original.
  assert(protectedCopy()==Protected::None && !saveFactory() && !restoreProtected());
  assert(save() && !LittleFS.exists(kProtectedPath));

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
  assert(weakBelow()==1145); // 100 counts past a new board's 3.5 mm pressure start.

  // A full board. Its first calibration is kept when a later save replaces it.
  const auto rest=[&]{for(auto& raw:frame.raw)raw=2200;};
  const auto settle=[&]{rest();for(unsigned i=0;i<20;++i){fake_millis+=20;update(frame);}};
  const auto press=[&](unsigned k,uint16_t raw){frame.raw[k]=raw;update(frame);frame.raw[k]=2200;update(frame);};
  LittleFS.files.clear();begin();rest();
  HallKeySet few;few.add(5);few.add(40);few.add(132);
  assert(few.count()==3 && few.has(132) && !few.has(133));few.flip(40);assert(!few.has(40));few.flip(40);
  assert(!start(frame,&few)); // Nothing to keep for the other keys yet.
  assert(start(frame));settle();for(unsigned k=0;k<133;++k)press(k,3602);assert(finish());
  assert(save() && protectedCopy()==Protected::None); // The first save replaces nothing.
  const auto first=LittleFS.files[kCalibrationPath];

  // Only the chosen keys that were pressed change.
  const HallKeySet nobody;assert(!start(frame,&nobody));
  assert(start(frame,&few));assert(!start(frame,&few));settle();
  assert(summary().active && capturedRawDelta(5)==0 && capturedRawDelta(6)==1400);
  press(5,3402);press(6,2900);press(40,800);
  assert(capturedRawDelta(6)==1400);assert(finish());
  assert(summary().valid_keys==133 && key(5).firm_raw_delta==1200 && key(6).firm_raw_delta==1400);
  assert(key(40).polarity==-1 && key(40).firm_raw_delta==1398 && key(132).valid && key(132).firm_raw_delta==1400);
  LittleFS.renameAllowed=false;assert(!save()); // No original kept, so nothing is replaced.
  assert(LittleFS.files[kCalibrationPath]==first && protectedCopy()==Protected::None);
  LittleFS.renameAllowed=true;assert(save() && protectedCopy()==Protected::Original);
  assert(LittleFS.files[kCalibrationPath]!=first);
  const auto original=LittleFS.files[kProtectedPath];
  assert(setRawPeak(6,1000) && save() && LittleFS.files[kProtectedPath]==original); // Once only.

  // Restore into RAM: some keys, then all. Saving stays separate.
  const auto beforeRestore=LittleFS.files[kCalibrationPath];
  HallKeySet one;one.add(5);assert(!restoreProtected(&nobody));
  assert(restoreProtected(&one) && key(5).firm_raw_delta==1400 && key(6).firm_raw_delta==1000);
  assert(restoreProtected() && key(6).firm_raw_delta==1400 && key(40).polarity==1 && !strcmp(statusText(),"done"));
  assert(LittleFS.files[kCalibrationPath]==beforeRestore);

  // Setup's copy replaces an original, survives erase, and plays when the saved file is gone or damaged.
  assert(saveFactory() && protectedCopy()==Protected::Factory);
  assert(eraseSaved() && LittleFS.exists(kProtectedPath));
  begin();assert(summary().valid_keys==133 && !strcmp(sourceText(),"protected") && !strcmp(statusText(),"loaded"));
  assert(save());LittleFS.files[kCalibrationPath].back()^=1;
  begin();assert(summary().valid_keys==133 && protectedCopy()==Protected::Factory && !strcmp(sourceText(),"protected"));
  // A protected file this version cannot read is left alone, and does not stop a save.
  LittleFS.files[kProtectedPath].back()^=1;const auto unread=LittleFS.files[kProtectedPath];
  assert(save());begin();assert(protectedCopy()==Protected::None && !restoreProtected() && !strcmp(sourceText(),"flash"));
  assert(save() && LittleFS.files[kProtectedPath]==unread);

  std::cout << "Partial sweeps, the protected copy and restoring it passed\n";
  std::cout << "Hall raw endpoints, CRC persistence, obsolete-version rejection and unclipped damper mapping passed\n";
}
