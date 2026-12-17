#include "release_files.h"
#include <cassert>
#include <iostream>
#include "host_stubs/Arduino.h"
Stream Serial;
#include "../src/app/threshold_strike.cpp"
#include "../src/scanner/pressure_mapping.h"
namespace HallScannerRuntime {
void configureVelocity(const HallVelocityConfig&) {}
void setVelocityCalibration(const HallVelocityCalibration&) {}
void resetVelocity() {}
bool popVelocityEvent(HallVelocityEvent&) {return false;}
HallVelocityDiagnostics velocityDiagnostics(){return {};}
}
unsigned musicalEvents=0;
bool midiHolds=false;
namespace MidiOutput {void handleVelocityEvent(const HallVelocityEvent&) {++musicalEvents;}bool holds(unsigned){return midiHolds;}}
namespace Calibration {
uint32_t revision(){return 0;}
CalibrationSummary summary(){return {};}
const KeyCalibration& key(uint16_t){static KeyCalibration k;return k;}
}
// A pressure curve straight through the middle of the range at `mid`.
HallPressureCurve threePoint(uint16_t mid) {
  HallPressureCurve c; c.count = 3;
  c.input[1] = 32768; c.output[1] = mid; c.input[2] = c.output[2] = 65535;
  return c;
}
int main(){
  ThresholdStrike::begin();
  // A fresh board starts from board B's calibration: its thresholds, damper and both curves.
  assert(ThresholdStrike::config().pressure_mode == HallPressureMode::Damper);
  assert(ThresholdStrike::config().high_travel16 == 45875 && ThresholdStrike::config().pressure_start_travel16 == 57343);
  assert(ThresholdStrike::config().pressure_full_end16 == 59801);
  // Each engine's own pressure curve: Threshold Strike's one bend, Fixed Velocity's five points and two bends,
  // as Sync draws them (boardDefaults.test.ts pins the points).
  assert(g_pressure[0].curve.count == 16 && g_pressure[0].curve.input[1] == 6480 && g_pressure[0].curve.output[14] == 58824);
  assert(g_pressure[0].handles.count == 2 && g_pressure[0].handles.bend[1] == 28);
  assert(g_pressure[1].curve.count == 15 && g_pressure[1].curve.output[1] == 2191 && g_pressure[1].curve.output[13] == 59641);
  assert(g_pressure[1].handles.count == 5 && g_pressure[1].handles.output[2] == 7967 && g_pressure[1].handles.bend[3] == 11);
  for (const auto& slot : g_pressure) {
    assert(hallPressureCurveValid(slot.curve) && ThresholdStrike::validPressureHandles(slot.handles));
    for (uint8_t i = 1; i < slot.curve.count; ++i) assert(slot.curve.input[i] > slot.curve.input[i - 1] && slot.curve.output[i] >= slot.curve.output[i - 1]);
  }
  // It plays board B's 4 points and bends as Sync draws them on its log axis, in 15 and 9 points.
  assert(g_note_on.count == 15 && g_note_on.speed_um_s[0] == 11600 && g_note_on.speed_um_s[3] == 115340 && g_note_on.velocity[14] == 127);
  assert(g_note_off.count == 9 && g_note_off.speed_um_s[8] == 350028 && hallResponseCurveValid(g_note_on) && hallResponseCurveValid(g_note_off));
  assert(ThresholdStrike::responseHandles(false).count == 4 && ThresholdStrike::responseHandles(false).bend[3] == -21);
  assert(ThresholdStrike::responseHandles(true).count == 4 && ThresholdStrike::responseHandles(true).bend[3] == 12);
  assert(ThresholdStrike::manualCurve().point_count == 4 && ThresholdStrike::manualCurve().point_speed_um_s[2] == 245875);
  // Only Threshold Strike and Fixed Velocity are offered; any other engine is Threshold Strike.
  for (auto kind : {VelocityEngine::Expressive, VelocityEngine::Distance, VelocityEngine::Fixed, VelocityEngine::Gesture, VelocityEngine::Threshold}) {
    ThresholdStrike::configure(ThresholdStrike::configForEngine(kind));
    assert(ThresholdStrike::config().engine.kind == offeredVelocityEngine(kind));
    // A fresh board's settings for each engine: Damper for Threshold Strike, its own for Fixed Velocity.
    assert(ThresholdStrike::config().pressure_mode == defaultPressureMode(offeredVelocityEngine(kind)));
    const bool fixed = offeredVelocityEngine(kind) == VelocityEngine::Fixed;
    assert(ThresholdStrike::config().high_travel16 == (fixed ? 1758 : 45875) && ThresholdStrike::config().pressure_full_end16 == (fixed ? 60609 : 59801));
  }
  // Each engine keeps its own thresholds and pressure; the velocity curves stay whatever the engine.
  {
    auto t = ThresholdStrike::config(); t.high_travel16 = 40000; t.pressure_start_travel16 = 56000;
    ThresholdStrike::configure(t);
    assert(ThresholdStrike::setPressureCurve(threePoint(20000)));
    const HallResponseCurve curve = g_note_on;
    ThresholdStrike::configure(ThresholdStrike::configForEngine(VelocityEngine::Fixed));
    assert(ThresholdStrike::config().high_travel16 == 1758 && ThresholdStrike::pressureCurve().count == 15 && ThresholdStrike::pressureCurve().output[1] == 2191);
    auto f = ThresholdStrike::config(); f.pressure_mode = HallPressureMode::Damper; f.engine.fixed_velocity = 90;
    ThresholdStrike::configure(f);
    assert(ThresholdStrike::setPressureCurve(threePoint(9000)));
    ThresholdStrike::configure(ThresholdStrike::configForEngine(VelocityEngine::Threshold));
    assert(ThresholdStrike::config().high_travel16 == 40000 && ThresholdStrike::pressureCurve().output[1] == 20000 && ThresholdStrike::config().pressure_start_travel16 == 56000);
    // The handles of a short curve are its points.
    assert(ThresholdStrike::pressureHandles().count == 3 && ThresholdStrike::pressureHandles().output[1] == 20000);
    assert(!memcmp(&curve, &g_note_on, sizeof(curve)));
    // A profile keeps both engines: the one in use, and the other's waiting settings.
    assert(ThresholdStrike::saveProfile(5));
    ThresholdStrike::restoreDefaults(VelocityEngine::Fixed);
    // Fixed Velocity's suggested settings leave Threshold Strike's, the curves and the engine that plays alone.
    assert(ThresholdStrike::config().engine.kind == VelocityEngine::Threshold && ThresholdStrike::config().high_travel16 == 40000 && ThresholdStrike::config().engine.fixed_velocity == 64);
    assert(!memcmp(&curve, &g_note_on, sizeof(curve)));
    assert(g_pressure[1].curve.count == 15 && ThresholdStrike::pressureCurve().output[1] == 20000);
    assert(ThresholdStrike::configForEngine(VelocityEngine::Fixed).high_travel16 == 1758);
    assert(!ThresholdStrike::manualCurve().saved);
    assert(ThresholdStrike::loadProfile(5));
    assert(ThresholdStrike::config().engine.kind == VelocityEngine::Threshold && ThresholdStrike::config().high_travel16 == 40000);
    const auto fixed = ThresholdStrike::configForEngine(VelocityEngine::Fixed);
    assert(fixed.pressure_mode == HallPressureMode::Damper && g_pressure[1].curve.output[1] == 9000 && fixed.high_travel16 == 1758);
    assert(ThresholdStrike::pressureCurve().output[1] == 20000);
    assert(fixed.engine.fixed_velocity == 90);
    // Switching engines alone (a sound choosing one at startup or any load) leaves the
    // settings saved: every engine's are in the profile. Changing one does not.
    assert(ThresholdStrike::manualCurve().saved);
    // The player may choose one engine for every sound; a sound then only names its
    // own, which a save keeps and which plays again once each sound chooses.
    ThresholdStrike::useSoundEngine(VelocityEngine::Threshold);
    ThresholdStrike::choosePlayerEngine(uint8_t(VelocityEngine::Fixed));
    assert(ThresholdStrike::config().engine.kind == VelocityEngine::Fixed && ThresholdStrike::config().high_travel16 == 1758 && ThresholdStrike::manualCurve().saved);
    ThresholdStrike::useSoundEngine(VelocityEngine::Threshold);
    assert(ThresholdStrike::config().engine.kind == VelocityEngine::Fixed && ThresholdStrike::soundConfig().engine.kind == VelocityEngine::Threshold);
    ThresholdStrike::choosePlayerEngine(ThresholdStrike::kEachSound);
    assert(ThresholdStrike::config().engine.kind == VelocityEngine::Threshold && ThresholdStrike::config().high_travel16 == 40000 && ThresholdStrike::manualCurve().saved);
    ThresholdStrike::configure(ThresholdStrike::configForEngine(VelocityEngine::Fixed));
    assert(ThresholdStrike::config().engine.kind == VelocityEngine::Fixed && ThresholdStrike::manualCurve().saved);
    ThresholdStrike::configure(ThresholdStrike::configForEngine(VelocityEngine::Threshold));
    assert(ThresholdStrike::config().high_travel16 == 40000 && ThresholdStrike::manualCurve().saved);
    auto changed = ThresholdStrike::configForEngine(VelocityEngine::Fixed); changed.high_travel16 = 1900;
    ThresholdStrike::configure(changed);
    assert(!ThresholdStrike::manualCurve().saved);
    // A profile holds every engine's settings and leaves the one that plays.
    assert(ThresholdStrike::loadProfile(5) && ThresholdStrike::manualCurve().saved);
    assert(ThresholdStrike::config().engine.kind == VelocityEngine::Fixed && ThresholdStrike::config().high_travel16 == 1758 && ThresholdStrike::config().engine.fixed_velocity == 90);
    assert(ThresholdStrike::configForEngine(VelocityEngine::Threshold).high_travel16 == 40000);
    ThresholdStrike::configure(ThresholdStrike::config());  // No change at all.
    assert(ThresholdStrike::manualCurve().saved);
    changed = ThresholdStrike::config(); changed.pressure_start_travel16 = 55000;
    ThresholdStrike::configure(changed);
    assert(!ThresholdStrike::manualCurve().saved);
    assert(ThresholdStrike::loadProfile(5));
    ThresholdStrike::configure(ThresholdStrike::configForEngine(VelocityEngine::Threshold));
    // A version 10 profile (three-point pressure curves) loads: each engine's curve becomes its points.
    fillProfileBlob(g_profile_blob, 4);
    g_profile_blob.version = 10;
    const uint16_t live[3] = {1997, 15507, 33990}, other[3] = {1000, 9000, 30000};
    for (unsigned i = 0; i < 3; ++i) { g_profile_blob.retired_curve16[i] = live[i]; g_profile_blob.other_engine.retired_curve16[i] = other[i]; }
    std::vector<uint8_t> v10(reinterpret_cast<uint8_t*>(&g_profile_blob), reinterpret_cast<uint8_t*>(&g_profile_blob) + kThreePointProfileBody);
    const uint32_t crc10 = crcOf(v10.data(), v10.size());
    v10.insert(v10.end(), reinterpret_cast<const uint8_t*>(&crc10), reinterpret_cast<const uint8_t*>(&crc10) + 4);
    LittleFS.files["/hexboard-velprofile-5-v2.bin"] = v10;
    assert(ThresholdStrike::setPressureCurve(threePoint(30000)));
    assert(ThresholdStrike::loadProfile(4));
    assert(ThresholdStrike::config().engine.kind == VelocityEngine::Threshold && ThresholdStrike::config().high_travel16 == 40000);
    assert(ThresholdStrike::pressureCurve().count == 5 && ThresholdStrike::pressureCurve().output[1] == 1997 && ThresholdStrike::pressureCurve().output[3] == 33990);
    assert(ThresholdStrike::pressureHandles().count == 5 && ThresholdStrike::pressureHandles().input[2] == 32768 && ThresholdStrike::pressureHandles().output[2] == 15507);
    assert(g_pressure[1].curve.count == 5 && g_pressure[1].curve.output[2] == 9000 && g_pressure[1].handles.output[3] == 30000);
    // Saved again, it is version 11 and plays the same.
    assert(ThresholdStrike::saveProfile(4) && LittleFS.files["/hexboard-velprofile-5-v2.bin"].size() == sizeof(VelocityProfileBlob));
    assert(ThresholdStrike::loadProfile(4) && ThresholdStrike::pressureCurve().output[3] == 33990 && g_pressure[1].curve.output[2] == 9000);
    v10.back() ^= 1; LittleFS.files["/hexboard-velprofile-5-v2.bin"] = v10;
    assert(!ThresholdStrike::loadProfile(4));
    // A version 9 profile (one engine's settings) loads; the other engine starts fresh.
    fillProfileBlob(g_profile_blob, 6);
    g_profile_blob.version = 9;
    for (unsigned i = 0; i < 3; ++i) g_profile_blob.retired_curve16[i] = live[i];
    std::vector<uint8_t> v9(reinterpret_cast<uint8_t*>(&g_profile_blob), reinterpret_cast<uint8_t*>(&g_profile_blob) + kPreviousProfileBody);
    const uint32_t crc = crcOf(v9.data(), v9.size());
    v9.insert(v9.end(), reinterpret_cast<const uint8_t*>(&crc), reinterpret_cast<const uint8_t*>(&crc) + 4);
    LittleFS.files["/hexboard-velprofile-7-v2.bin"] = v9;
    ThresholdStrike::configure(ThresholdStrike::configForEngine(VelocityEngine::Fixed));
    assert(ThresholdStrike::loadProfile(6));
    // Fixed Velocity still plays; Threshold Strike's settings are the profile's.
    assert(ThresholdStrike::config().engine.kind == VelocityEngine::Fixed && g_pressure[0].curve.output[2] == 15507);
    // A fresh board's for the other engine, its curve included.
    assert(ThresholdStrike::configForEngine(VelocityEngine::Fixed).high_travel16 == 1758 && g_pressure[1].curve.count == 15 && g_pressure[1].handles.bend[4] == 8);
    LittleFS.files["/hexboard-velprofile-7-v2.bin"].back() ^= 1;
    assert(!ThresholdStrike::loadProfile(6));
  }
  ThresholdStrike::restoreDefaults(VelocityEngine::Gesture);  // Not offered: Threshold Strike's, while Fixed Velocity plays.
  assert(ThresholdStrike::config().engine.kind == VelocityEngine::Fixed && ThresholdStrike::configForEngine(VelocityEngine::Threshold).low_travel16 == 7864);
  HallResponseCurve on,off;
  on.count=off.count=8;
  for(unsigned i=0;i<8;i++){on.speed_um_s[i]=10000+i*20000;on.velocity[i]=1+i*18;off.speed_um_s[i]=11000+i*21000;off.velocity[i]=3+i*17;}
  assert(ThresholdStrike::setResponseCurve(false,on));
  assert(ThresholdStrike::setResponseCurve(true,off));
  g_config.engine.kind=VelocityEngine::Fixed;g_config.engine.window=4;g_config.engine.hard_speed=12000;
  assert(ThresholdStrike::setPressureCurve(threePoint(18000)));
  auto config=ThresholdStrike::config();config.pressure_mode=HallPressureMode::Damper;config.pressure_start_travel16=52000;config.pressure_full_end16=48000;config.pressure_damper_end16=60000;ThresholdStrike::configure(config);
  assert(ThresholdStrike::saveProfile(0));
  {auto& stored=LittleFS.files["/hexboard-velprofile-1-v2.bin"];stored=releaseFile("velocity-profile.bin",stored);}
  g_note_on={};g_note_off={};
  assert(ThresholdStrike::loadProfile(0));
  assert(g_note_on.count==8&&g_note_off.count==8);
  assert(ThresholdStrike::config().engine.kind==VelocityEngine::Fixed);
  assert(ThresholdStrike::config().engine.window==4&&ThresholdStrike::config().engine.hard_speed==12000);
  assert(ThresholdStrike::pressureCurve().count==3&&ThresholdStrike::pressureCurve().output[1]==18000);
  assert(ThresholdStrike::config().pressure_start_travel16==52000);
  assert(ThresholdStrike::config().pressure_full_end16==48000);assert(ThresholdStrike::config().pressure_damper_end16==60000);
  assert(ThresholdStrike::config().pressure_mode==HallPressureMode::Damper);
  for(unsigned i=0;i<8;i++){assert(g_note_on.speed_um_s[i]==on.speed_um_s[i]&&g_note_on.velocity[i]==on.velocity[i]);assert(g_note_off.speed_um_s[i]==off.speed_um_s[i]&&g_note_off.velocity[i]==off.velocity[i]);}
  auto invalid=on;invalid.speed_um_s[1]=invalid.speed_um_s[0];assert(!ThresholdStrike::setResponseCurve(false,invalid));
  invalid=on;invalid.velocity[2]=0;assert(!ThresholdStrike::setResponseCurve(false,invalid));
  // A dense curve arrives over several commands with the handles it was drawn from,
  // and nothing plays it until a complete, valid commit.
  {
    const HallResponseCurve before = g_note_on;
    assert(ThresholdStrike::beginResponseCurve(false, 32));
    for (unsigned i = 0; i < 31; ++i) assert(ThresholdStrike::addResponsePoint(false, 10000 + i * 30000, 1 + i * 4));
    assert(!ThresholdStrike::commitResponseCurve(false));  // One point short.
    assert(!memcmp(&before, &g_note_on, sizeof(before)));
    assert(ThresholdStrike::beginResponseCurve(false, 32));
    for (unsigned i = 0; i < 32; ++i) assert(ThresholdStrike::addResponsePoint(false, 10000 + i * 30000, 1 + i * 4));
    assert(!ThresholdStrike::addResponsePoint(false, 2000000, 127));  // One too many drops the stage.
    assert(!ThresholdStrike::commitResponseCurve(false));
    ThresholdStrike::ResponseHandles handles;
    handles.count = 4;
    for (unsigned i = 0; i < 4; ++i) { handles.speed_um_s[i] = 10000 + i * 310000; handles.velocity[i] = 1 + i * 41; handles.bend[i] = i == 2 ? -60 : 0; }
    assert(ThresholdStrike::beginResponseCurve(false, 32));
    for (unsigned i = 0; i < 32; ++i) assert(ThresholdStrike::addResponsePoint(false, 10000 + i * 30000, 1 + i * 4));
    auto badHandles = handles; badHandles.bend[1] = 101;
    assert(!ThresholdStrike::stageResponseHandles(false, badHandles));
    assert(ThresholdStrike::beginResponseCurve(false, 32));
    for (unsigned i = 0; i < 32; ++i) assert(ThresholdStrike::addResponsePoint(false, 10000 + i * 30000, 1 + i * 4));
    assert(ThresholdStrike::stageResponseHandles(false, handles));
    assert(ThresholdStrike::commitResponseCurve(false));
    assert(g_note_on.count == 32 && g_note_on.speed_um_s[31] == 940000 && g_note_on.velocity[31] == 125);
    assert(ThresholdStrike::responseHandles(false).count == 4 && ThresholdStrike::responseHandles(false).bend[2] == -60);
    assert(!ThresholdStrike::commitResponseCurve(false));  // A commit uses up its stage.
    // A non-rising dense curve is refused whole.
    assert(ThresholdStrike::beginResponseCurve(true, 4));
    for (unsigned i = 0; i < 4; ++i) assert(ThresholdStrike::addResponsePoint(true, 10000, 1 + i));
    assert(!ThresholdStrike::commitResponseCurve(true) && g_note_off.count == 8);
    // Dense curves and handles survive a save and load.
    assert(ThresholdStrike::saveProfile(1));
    clearAttackCurve();
    assert(ThresholdStrike::loadProfile(1));
    assert(g_note_on.count == 32 && g_note_on.velocity[16] == 65);
    assert(ThresholdStrike::responseHandles(false).count == 4 && ThresholdStrike::responseHandles(false).speed_um_s[3] == 940000);
    // The direct 8-point command makes a curve its own handles.
    assert(ThresholdStrike::setResponseCurve(false, on));
    assert(ThresholdStrike::responseHandles(false).count == 8 && ThresholdStrike::responseHandles(false).bend[3] == 0);
    HallResponseCurve nine = g_note_on; nine.count = 9; nine.speed_um_s[8] = 900000; nine.velocity[8] = 127;
    assert(!ThresholdStrike::setResponseCurve(false, nine));
  }
  // A pressure curve arrives as the velocity curves do: begin, points, handles, commit.
  {
    g_config.engine.kind = VelocityEngine::Threshold;
    const HallPressureCurve before = ThresholdStrike::pressureCurve();
    assert(ThresholdStrike::beginPressureCurve(20));
    for (unsigned i = 0; i < 19; ++i) assert(ThresholdStrike::addPressurePoint(i * 3449, i * i * 181));
    assert(!ThresholdStrike::commitPressureCurve());  // One point short.
    assert(!memcmp(&before, &ThresholdStrike::pressureCurve(), sizeof(before)));
    // It must end at full pressure at the end of the range.
    assert(ThresholdStrike::beginPressureCurve(20));
    for (unsigned i = 0; i < 20; ++i) assert(ThresholdStrike::addPressurePoint(i * 3449, i * i * 181));
    assert(!ThresholdStrike::commitPressureCurve());
    ThresholdStrike::PressureHandles handles;
    handles.count = 3; handles.input[1] = 30000; handles.output[1] = 9000; handles.input[2] = handles.output[2] = 65535; handles.bend[2] = 45;
    auto bad = handles; bad.output[2] = 60000;
    assert(ThresholdStrike::beginPressureCurve(20) && !ThresholdStrike::stagePressureHandles(bad));
    assert(ThresholdStrike::beginPressureCurve(20));
    for (unsigned i = 0; i < 19; ++i) assert(ThresholdStrike::addPressurePoint(i * 3449, i * i * 181));
    assert(ThresholdStrike::addPressurePoint(65535, 65535));
    assert(!ThresholdStrike::addPressurePoint(65535, 65535));  // One too many drops the stage.
    assert(!ThresholdStrike::commitPressureCurve());
    assert(ThresholdStrike::beginPressureCurve(20));
    for (unsigned i = 0; i < 19; ++i) assert(ThresholdStrike::addPressurePoint(i * 3449, i * i * 181));
    assert(ThresholdStrike::addPressurePoint(65535, 65535) && ThresholdStrike::stagePressureHandles(handles) && ThresholdStrike::commitPressureCurve());
    assert(ThresholdStrike::pressureCurve().count == 20 && ThresholdStrike::pressureCurve().output[18] == 58644);
    assert(ThresholdStrike::pressureHandles().count == 3 && ThresholdStrike::pressureHandles().bend[2] == 45);
    // The board plays straight lines between the points, rounded to the nearest step.
    const auto& played = ThresholdStrike::pressureCurve();
    assert(hallPressureCurve16(0, played) == 0 && hallPressureCurve16(65535, played) == 65535);
    assert(hallPressureCurve16(3449, played) == 181 && hallPressureCurve16(3449 + 1724, played) == 181 + 271);
    for (uint32_t x = 0; x < 65536; x += 7) assert(hallPressureCurve16(x, played) <= hallPressureCurve16(x + 7 > 65535 ? 65535 : x + 7, played));
    // Empty plays linear pressure.
    assert(hallPressureCurve16(12345, HallPressureCurve{}) == 12345);
    // It is only Threshold Strike's; Fixed Velocity keeps its own, and both survive a save and load.
    assert(g_pressure[1].curve.count == 3 && g_pressure[1].curve.output[1] == 18000);
    assert(ThresholdStrike::saveProfile(3));
    g_pressure[0] = g_pressure[1] = {};
    assert(ThresholdStrike::loadProfile(3));
    assert(ThresholdStrike::pressureCurve().count == 20 && ThresholdStrike::pressureHandles().bend[2] == 45 && g_pressure[1].curve.output[1] == 18000);
    // Fixed Velocity's suggested settings reset its curve alone.
    assert(ThresholdStrike::setPressureCurve(threePoint(40000)) && g_pressure[0].curve.count == 3);
    ThresholdStrike::restoreDefaults(VelocityEngine::Fixed);
    assert(g_pressure[1].curve.count == 15 && g_pressure[1].curve.output[2] == 7967 && g_pressure[0].curve.output[1] == 40000);
    ThresholdStrike::configure(ThresholdStrike::configForEngine(VelocityEngine::Threshold));
    assert(ThresholdStrike::pressureCurve().output[1] == 40000);
  }
  // A version 8 profile from before 32-point curves still loads, its curves as their own handles.
  {
    LegacyVelocityProfileBlob legacy = {};
    legacy.magic = kVelocityProfileMagic; legacy.version = 8; legacy.profile = 2; legacy.point_count = 8; legacy.samples_per_point = 3;
    legacy.curve_mode = 1; legacy.low_travel16 = 7864; legacy.high_travel16 = 45875; legacy.release_travel16 = 3277;
    legacy.hard_speed_um_s = 1288889; legacy.soft_speed_um_s = 58000; legacy.curve = 2; legacy.min_velocity = 1; legacy.max_velocity = 127;
    legacy.pressure_mode = 2; legacy.pressure_start_travel16 = 57000;
    for (unsigned i = 0; i < 8; ++i) legacy.point_speed_um_s[i] = on.speed_um_s[i];
    legacy.note_on.count = legacy.note_off.count = 8;
    for (unsigned i = 0; i < 8; ++i) { legacy.note_on.speed_um_s[i] = on.speed_um_s[i]; legacy.note_on.velocity[i] = on.velocity[i]; legacy.note_off.speed_um_s[i] = off.speed_um_s[i]; legacy.note_off.velocity[i] = off.velocity[i]; }
    legacy.pressure_full_end16 = 60000; legacy.pressure_damper_end16 = 65535;
    legacy.pressure_curve16[0] = 1000; legacy.pressure_curve16[1] = 9000; legacy.pressure_curve16[2] = 30000;
    VelocityEngineConfig engine; legacy.engine_kind = 0; legacy.engine_window = engine.window; legacy.engine_fixed = engine.fixed_velocity;
    legacy.engine_curve = engine.curve; legacy.engine_soft_speed = engine.soft_speed; legacy.engine_hard_speed = engine.hard_speed;
    legacy.engine_soft_distance = engine.soft_distance; legacy.engine_hard_distance = engine.hard_distance; legacy.engine_soft_peak = engine.soft_peak;
    legacy.engine_hard_peak = engine.hard_peak; legacy.engine_drop = engine.gesture_drop; legacy.engine_pulse_us = engine.pulse_us;
    legacy.crc32 = computeProfileCrc(legacy);
    auto& file = LittleFS.files["/hexboard-velprofile-3-v2.bin"];
    file.assign(reinterpret_cast<uint8_t*>(&legacy), reinterpret_cast<uint8_t*>(&legacy) + sizeof(legacy));
    assert(ThresholdStrike::loadProfile(2));
    assert(g_note_on.count == 8 && g_note_on.speed_um_s[5] == on.speed_um_s[5] && g_note_off.velocity[7] == off.velocity[7]);
    assert(ThresholdStrike::responseHandles(true).count == 8 && ThresholdStrike::responseHandles(true).speed_um_s[2] == off.speed_um_s[2]);
    assert(ThresholdStrike::config().pressure_start_travel16 == 57000 && ThresholdStrike::pressureCurve().count == 5 && ThresholdStrike::pressureCurve().output[2] == 9000);
    assert(g_pressure[1].curve.count == 15 && g_pressure[1].curve.output[6] == 24789 && g_pressure[1].handles.bend[3] == 11);
    file.back() ^= 1; assert(!ThresholdStrike::loadProfile(2));
  }
  auto& saved=LittleFS.files["/hexboard-velprofile-1-v2.bin"];saved.back()^=1;assert(!ThresholdStrike::loadProfile(0));
  VelocityProfileBlob current;fillProfileBlob(current,0);
  // Versions before 8 have no loader: an old version must not be interpreted as speeds.
  auto obsolete=current; obsolete.version=7; obsolete.crc32=computeProfileCrc(obsolete);
  saved.assign(reinterpret_cast<uint8_t*>(&obsolete),reinterpret_cast<uint8_t*>(&obsolete)+sizeof(obsolete));
  assert(!ThresholdStrike::loadProfile(0));
  assert(profileBlobLooksValid(current,0));
  // A pressure curve that does not end at full pressure is refused.
  auto bad_curve=current;bad_curve.pressure_curve[1].output[bad_curve.pressure_curve[1].count-1]=1000;bad_curve.crc32=computeProfileCrc(bad_curve);
  assert(!profileBlobLooksValid(bad_curve,0));
  bad_curve=current;bad_curve.pressure_handles[0].bend[1]=101;bad_curve.crc32=computeProfileCrc(bad_curve);
  assert(!profileBlobLooksValid(bad_curve,0));
  // Cancelling guided calibration gives back the attack curve it replaced.
  {
    g_config.engine.kind=VelocityEngine::Threshold;
    assert(ThresholdStrike::setResponseCurve(false,on));
    const HallResponseCurve drawn=g_note_on;const ThresholdStrike::ResponseHandles handles=ThresholdStrike::responseHandles(false);
    ThresholdStrike::startManualCalibration();assert(g_note_on.count==0);
    HallVelocityEvent strike;strike.type=HallVelocityEventType::NoteOn;strike.measurement=90000;
    for(unsigned i=0;i<g_manual.samples_per_point;++i)recordManualCalibrationSample(strike);
    ThresholdStrike::cancelManualCalibration();
    assert(!memcmp(&drawn,&g_note_on,sizeof(drawn))&&!memcmp(&handles,&ThresholdStrike::responseHandles(false),sizeof(handles)));
    assert(g_manual.point_speed_um_s[0]==on.speed_um_s[0]);
    // A second cancel, or one with nothing running, changes nothing.
    ThresholdStrike::cancelManualCalibration();assert(!memcmp(&drawn,&g_note_on,sizeof(drawn)));
  }
  // Guided calibration averages speeds, rather than inverting an average time.
  g_config.engine.kind=VelocityEngine::Threshold;
  ThresholdStrike::setManualPointCount(4);ThresholdStrike::setManualSamplesPerPoint(2);
  ThresholdStrike::startManualCalibration();
  HallVelocityEvent strike;strike.type=HallVelocityEventType::NoteOn;
  strike.cross_us=10000;strike.measurement=100000;recordManualCalibrationSample(strike);
  strike.cross_us=20000;strike.measurement=50000;recordManualCalibrationSample(strike);
  assert(g_manual.point_speed_um_s[0]==75000);
  ThresholdStrike::cancelManualCalibration();
  // Capture silences core-0 musical delivery without stopping diagnostics or the
  // audio transport; reset still releases ownership, and test-stage input resumes.
  musicalEvents=0;ThresholdStrike::setOutputMuted(true);HallVelocityEvent event;
  event.key_id=0;event.type=HallVelocityEventType::NoteOn;publishEvent(event);
  event.type=HallVelocityEventType::Pressure;publishEvent(event);
  event.type=HallVelocityEventType::NoteOff;publishEvent(event);assert(musicalEvents==0);
  event.type=HallVelocityEventType::Reset;publishEvent(event);assert(musicalEvents==1);
  // A key that sounded before the mute (an explicit save with keys held) still releases.
  midiHolds=true;event.type=HallVelocityEventType::Pressure;publishEvent(event);assert(musicalEvents==1);
  event.type=HallVelocityEventType::NoteOff;publishEvent(event);assert(musicalEvents==2);midiHolds=false;musicalEvents=1;
  ThresholdStrike::setOutputMuted(false);event.type=HallVelocityEventType::NoteOn;publishEvent(event);assert(musicalEvents==2);
  // A key the sound editor has borrowed is not a note: nothing musical hears its
  // press, pressure or release, and the press waits for the editor.
  {
    using Type=HallVelocityEventType;
    const auto send=[&](unsigned key,Type type){event.key_id=uint16_t(key);event.type=type;publishEvent(event);};
    const uint8_t borrowed[]={5,121};uint8_t key=0;
    KeyControls::gate.borrow(borrowed,2);musicalEvents=0;
    send(5,Type::NoteOn);send(5,Type::Pressure);send(5,Type::NoteOff);
    assert(musicalEvents==0&&KeyControls::gate.pop(key)&&key==5&&!KeyControls::gate.pop(key));
    // Diagnostics still see the key move.
    assert(g_snapshot.last_key==5);
    // Every other key plays.
    send(6,Type::NoteOn);send(6,Type::Pressure);send(6,Type::NoteOff);assert(musicalEvents==3);
    // A note already sounding on a borrowed key keeps its pressure and its release.
    midiHolds=true;send(121,Type::Pressure);send(121,Type::NoteOff);midiHolds=false;
    assert(musicalEvents==5&&!KeyControls::gate.pop(key));
    // A press taken as a control stays the editor's after the key is given back, until it comes up.
    send(121,Type::NoteOn);KeyControls::gate.borrow(nullptr,0);send(121,Type::Pressure);send(121,Type::NoteOff);
    assert(musicalEvents==5&&!KeyControls::gate.pop(key));
    send(121,Type::NoteOn);send(121,Type::NoteOff);assert(musicalEvents==7);
    // A mute still applies to keys that are not borrowed, and a reset always passes.
    KeyControls::gate.borrow(borrowed,2);ThresholdStrike::setOutputMuted(true);send(6,Type::NoteOn);send(5,Type::NoteOn);assert(musicalEvents==7);
    send(0,Type::Reset);assert(musicalEvents==8&&!KeyControls::gate.pop(key));
    ThresholdStrike::setOutputMuted(false);KeyControls::gate.borrow(nullptr,0);
  }
  std::cout<<"Board B's settings are the defaults; only Threshold and Fixed are offered; 32-point velocity and pressure curves stage, commit whole and keep their handles; each engine keeps its pressure curve; XY profiles round-trip, versions 8-10 load, corrupt and obsolete profiles are refused; capture output gate preserves resets; borrowed keys are not notes\n";
}
