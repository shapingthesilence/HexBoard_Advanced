#include "battery_monitor.h"
#include "battery_wake.h"
#include "../config/hardware.h"
#include "../update/battery_status.h"
#include <Arduino.h>
#if defined(ARDUINO_ARCH_RP2040)
#include <hardware/i2c.h>
#include <hardware/timer.h>
#endif
namespace {
constexpr uint32_t kPollMs = 1000;
constexpr uint32_t kFreshMs = 5000;
constexpr uint32_t kPostPulseSettleMs = 100;
constexpr unsigned kMissingPolls = 2;
uint32_t lastPoll=0,started=0,lastGood=0,statusChanged=0;
uint16_t voltage=0,soc=0,pendingVoltage=0;
int16_t crate=BatteryStatus::kRateUnknown;
enum class Phase { Idle, Voltage, Soc, Rate };
Phase phase=Phase::Idle;
unsigned failedPolls=0;
bool low=false, depleted=false;
uint32_t lowSince=0;
bool initialized=false,have=false,statusLow=false;
// An empty holder leaves PACK+ a few capacitors. The charger fills them, stops
// and starts again, so the gauge it powers reads a voltage that swings by
// hundreds of millivolts from poll to poll while STAT flickers. A fitted cell
// moves a few. Once absent, charging stops, so only a real cell can keep the
// gauge answering without its voltage running down.
constexpr int kSwingMv = 60;
constexpr unsigned kSwings = 4, kReturnPolls = 10;
constexpr uint32_t kSwingWindowMs = 20000;
bool absent=false,rising=true;
int turnMv=0,returnMv=0;
unsigned swings=0,answered=0;
uint32_t swingAt=0;
uint16_t packMv() { return (uint32_t(voltage)*5+32)/64; }
bool validReading(uint32_t now, uint16_t mv) {
  return have && now-lastGood < kFreshMs && mv >= 2500 && mv <= 4350;
}
void trackPresence(uint32_t now, int mv) {
  if (absent) {
    if (!answered++) { returnMv = mv; return; }
    if (answered <= kReturnPolls) return;
    answered = 0;
    if (mv + kSwingMv < returnMv) return;
    absent = false; swings = 0; turnMv = mv;
    return;
  }
  if (!turnMv) turnMv = mv;
  if (rising ? mv > turnMv : mv < turnMv) { turnMv = mv; return; }
  if ((rising ? turnMv - mv : mv - turnMv) < kSwingMv) return;
  rising = !rising; turnMv = mv;
  if (!swings || now - swingAt >= kSwingWindowMs) { swings = 0; swingAt = now; }
  if (++swings >= kSwings && BatteryWake::active() && now - statusChanged < 2000) {
    absent = true; answered = 0;
  }
}
void pollFailed() {
  if (phase == Phase::Rate) return; // Voltage and SOC already published.
  low = depleted = false;
  answered = 0;
  if (failedPolls < kMissingPolls) ++failedPolls;
  if (failedPolls == kMissingPolls) { have = false; absent = true; }
}
void publishReading(uint32_t now, uint16_t rawSoc) {
  voltage = pendingVoltage;
  soc = rawSoc;
  crate = BatteryStatus::kRateUnknown;
  const unsigned mv = packMv();
  const bool empty = mv >= 2500 && mv <= 4350 && (mv <= BatteryStatus::kEmptyMv || soc < 128);
  // Only distinct completed gauge polls advance this window. An interrupted
  // poll or a gap of two polling intervals starts a new window.
  if (!low || now - lastGood >= 2 * kPollMs) lowSince = now;
  low = empty;
  depleted = low && now - lowSince >= 5000;
  lastGood = now;
  have = true;
  failedPolls = 0;
  trackPresence(now, int(mv));
}
#if defined(ARDUINO_ARCH_RP2040)
void launch(uint8_t reg){
 auto* hw=i2c_get_hw(i2c0);hw->enable=0;hw->tar=0x36;hw->enable=1;
 (void)hw->clr_tx_abrt;hw->data_cmd=reg;
 hw->data_cmd=0x100u|0x400u;hw->data_cmd=0x100u|0x200u;started=time_us_32();
}
#endif
}
namespace BatteryMonitor {
void begin() {
  const uint32_t now = millis();
  initialized = true;
  have = low = depleted = false;
  absent = false; rising = true; turnMv = 0; swings = answered = 0;
  failedPolls = 0;
  lastPoll = now - kPollMs;
  statusChanged = now;
  statusLow = !digitalRead(HexBoardAudioHardware::kPinChargerStatus);
}
bool busy(){return phase!=Phase::Idle;}
void cancel(){
#if defined(ARDUINO_ARCH_RP2040)
 if(busy()){auto* hw=i2c_get_hw(i2c0);hw->enable=0;(void)hw->clr_tx_abrt;for(unsigned n=0;n<16&&hw->rxflr;++n)(void)hw->data_cmd;hw->enable=1;phase=Phase::Idle;}
#endif
}
void service(){
 const uint32_t now = millis();
 const uint16_t mv = packMv();
 const bool wasPulsing = BatteryWake::recoveryPulsing();
 // Keep pulsing until a cell is confirmed, also while the last pulse's charge
 // keeps the gauge answering. A reading outside the charging range gets none.
 const bool reading = validReading(now, mv);
 BatteryWake::automaticService(reading && !absent, mv, failedPolls == kMissingPolls ||
                               (absent && reading && mv >= 2800 && mv <= 4250));
 const bool low=!digitalRead(HexBoardAudioHardware::kPinChargerStatus);
 if(low!=statusLow){statusLow=low;statusChanged=now;}
 if (wasPulsing || BatteryWake::active()) answered = 0; // Readings from before a charge say nothing after it.
 if (wasPulsing || BatteryWake::recoveryPulsing()) {
   // Charger-driven PACK+ can power the gauge even with the holder empty.
   // Only accept a reading acquired with the recovery drive off.
   cancel();
   lastPoll = now - (kPollMs - kPostPulseSettleMs);
   return;
 }
#if defined(ARDUINO_ARCH_RP2040)
 if(!initialized)return;
 if(!busy()){if(now-lastPoll<kPollMs)return;lastPoll=now;launch(0x02);phase=Phase::Voltage;return;}
 auto* hw=i2c_get_hw(i2c0);
 const bool complete=hw->rxflr>=2&&!(hw->status&I2C_IC_STATUS_ACTIVITY_BITS);
 if((hw->raw_intr_stat&I2C_IC_RAW_INTR_STAT_TX_ABRT_BITS)||(!complete&&time_us_32()-started>2000)){pollFailed();cancel();return;}
 if(!complete)return;
 const uint16_t hi=hw->data_cmd&255;const uint16_t lo=hw->data_cmd&255;const uint16_t raw=(hi<<8)|lo;
 if(phase==Phase::Voltage){pendingVoltage=raw;launch(0x04);phase=Phase::Soc;return;}
 if(phase==Phase::Soc){publishReading(now,raw);launch(0x16);phase=Phase::Rate;return;} // CRATE: 0.208 %/hr per LSB.
 crate=int16_t(raw);phase=Phase::Idle;
#endif
}
int16_t rate(){return validReading(millis(),packMv())&&!absent?crate:BatteryStatus::kRateUnknown;}
uint32_t packed(){
 const uint32_t now=millis();
 const bool valid=validReading(now,packMv())&&!absent;
 const unsigned rounded=(unsigned(soc)+128)/256;
 const unsigned percent=valid?(rounded>100?100:rounded):BatteryStatus::kUnknown;
 // BQ25302 fault STAT blinks at 1 Hz. Require a stable level longer than a half-cycle.
 const bool enabled=BatteryWake::active();const bool known=!enabled||now-statusChanged>=1000;
 return BatteryStatus::encode(percent,known,known&&enabled&&statusLow,valid&&packMv()<=BatteryStatus::kEmptyMv) |
        (valid&&depleted ? BatteryStatus::kDepleted : 0) | (absent ? BatteryStatus::kAbsent : 0);
}
}
