#include "battery_wake.h"
#include "../config/hardware.h"
#include <hardware/gpio.h>
#include <pico/time.h>
#include <hardware/pwm.h>
#include <hardware/clocks.h>
#include "charge_current.h"
#include "../update/automatic_charge.h"

namespace BatteryWake {
using namespace HexBoardAudioHardware;
namespace {
volatile bool enabled = false, expired = false;
bool highCurrent = false;
uint16_t requestedMa = 250, pwmDuty = 4095;
bool pwmCurrent = false;
alarm_id_t alarm = 0;
AutomaticCharge::Policy automatic;
enum class Recovery {Waiting,Settling,Pulsing,Cooldown};
Recovery recovery = Recovery::Waiting;
uint32_t recoveryAt = 0;
unsigned recoveryCount = 0;
bool autoOwned=false,settling=false;uint32_t settleAt=0,renewed=0;unsigned targetMa=0;
int64_t timeout(alarm_id_t, void*) {
  gpio_put(kPinChargeEnable, false);
  enabled = false;
  expired = true;
  return 0;
}
void current(bool high) {
  highCurrent = high;
  pwmCurrent = false; requestedMa = high ? 1930 : 250;
  gpio_set_function(kPinChargeCurrent, GPIO_FUNC_SIO);
  if (high) pinMode(kPinChargeCurrent, INPUT); // Calculated ~1.93 A.
  else {
    gpio_put(kPinChargeCurrent, true);
    gpio_set_dir(kPinChargeCurrent, GPIO_OUT); // Calculated ~250 mA.
  }
}
void pwmCurrentMa(uint16_t ma) {
  requestedMa=ma;pwmCurrent=true;pwmDuty=ChargeCurrent::dutyForMa(ma);
  const uint slice=pwm_gpio_to_slice_num(kPinChargeCurrent);
  pwm_set_enabled(slice,false);
  pwm_set_wrap(slice,4095);
  pwm_set_clkdiv(slice,float(clock_get_hz(clk_sys))/24000/4096);
  pwm_set_gpio_level(kPinChargeCurrent,pwmDuty);
  gpio_set_function(kPinChargeCurrent,GPIO_FUNC_PWM);
  pwm_set_enabled(slice,true);
}
}
bool active() { return enabled; }
bool automaticActive(){return autoOwned;}
bool recoveryPulsing() { return recovery == Recovery::Pulsing; }
void begin() {
  automatic = {};
  recovery = Recovery::Waiting;
  recoveryCount = 0;
  gpio_init(kPinChargeEnable);
  gpio_put(kPinChargeEnable, false);
  gpio_set_dir(kPinChargeEnable, GPIO_OUT);
  gpio_init(kPinChargeCurrent);
  current(false);
}
void stop() {
  if (recovery == Recovery::Settling || recovery == Recovery::Pulsing) {
    recovery = Recovery::Cooldown;
    recoveryAt = millis();
  }
  settling=false;autoOwned=false;targetMa=0;
  gpio_put(kPinChargeEnable, false);
  enabled = false;
  if (alarm > 0) cancel_alarm(alarm);
  alarm = 0;
  expired = false;
  if (pwmCurrent) pwm_set_enabled(pwm_gpio_to_slice_num(kPinChargeCurrent), false);
  current(false);
}
void authorize(unsigned mode){automatic.accept(mode,millis());}
void automaticService(bool valid, uint16_t mv, bool gaugeMissing) {
  const uint32_t now = millis();
  const bool wakeGranted = AutomaticCharge::inputMa(automatic.budget(now)) >=
      PowerBudget::chargeReserveMa(PowerBudget::kMinChargeCellMa);
  if (recoveryPulsing()) {
    if (!wakeGranted || !enabled || now - recoveryAt >= kPulseMs) stop();
    return;
  }
  const bool canWake = gaugeMissing && !valid && wakeGranted;
  if (recovery == Recovery::Settling) {
    if (!canWake) { stop(); return; }
    if (now - recoveryAt < kCurrentSettleMs) return;
    // The IRQ independently clears EN if foreground service stalls.
    alarm = add_alarm_in_ms(kPulseMs, timeout, nullptr, true);
    if (alarm <= 0) { stop(); return; }
    recovery = Recovery::Pulsing;
    recoveryAt = now;
    expired = false;
    ++recoveryCount;
    enabled = true;
    gpio_put(kPinChargeEnable, true);
    return;
  }
  if (recovery == Recovery::Cooldown && now - recoveryAt >= kRecoveryCooldownMs)
    recovery = Recovery::Waiting;
  // Without a working gauge, insertion and an empty holder look alike.
  // Space probes apart and require a fresh main-owned budget for each pulse.
  if (recovery == Recovery::Waiting && canWake && (!enabled || autoOwned)) {
    stop();
    recovery = Recovery::Settling;
    recoveryAt = now;
    return;
  }
  const auto grant=automatic.target(now,valid,mv);
  const unsigned ma=grant==1?500:ChargeCurrent::cellMa(AutomaticCharge::inputMa(grant),mv);
  if(!ma){if(autoOwned)stop();return;}
  // Explicit bench/manual charge commands retain their own lease until disabled.
  if(enabled&&!autoOwned)return;
  if(!autoOwned||targetMa!=ma){
    stop();autoOwned=true;targetMa=ma;
    pwmCurrentMa(ma);
    settleAt=now;settling=true;return;
  }
  if(settling&&now-settleAt<kCurrentSettleMs)return;
  if(!enabled||now-renewed>=500){
    if(alarm>0)cancel_alarm(alarm);
    alarm=add_alarm_in_ms(1000,timeout,nullptr,true);
    if(alarm<=0){stop();return;}
    expired=false;renewed=now;settling=false;enabled=true;gpio_put(kPinChargeEnable,true);
  }
}
void status(Stream& out) {
  out.print("battery,charger_enabled="); out.print(enabled ? 1 : 0);
  out.print(",automatic_charge=");out.print(autoOwned?1:0);
  out.print(",charge_current="); out.print(pwmCurrent ? "pwm" : (highCurrent ? "high_estimated_1930ma" : "low_estimated_250ma"));
  out.print(",estimated_ma="); out.print(requestedMa);
  out.print(",pwm_duty_4095="); out.print(pwmDuty);
  out.print(",lease_ms="); out.print(enabled ? (recoveryPulsing()?kPulseMs:autoOwned?1000:kLeaseMs) : 0);
  out.print(",recovery_wake=");
  out.print(recovery == Recovery::Waiting ? "waiting" :
            recovery == Recovery::Settling ? "settling" :
            recoveryPulsing() ? "pulsing" : "cooldown");
  out.print(",recovery_wake_count="); out.print(recoveryCount);
  out.print(",charger_status_raw="); out.println(digitalRead(kPinChargerStatus));
}
void charge(bool high, Stream& out) {
  // Renewal does not interrupt a running charge cycle or current setting.
  if (!enabled || pwmCurrent || highCurrent != high) {
    stop();
    current(high);
    delay(kCurrentSettleMs);
  }
  if (alarm > 0) cancel_alarm(alarm);
  expired = false;
  alarm = add_alarm_in_ms(kLeaseMs, timeout, nullptr, true);
  if (alarm <= 0) {
    stop();
    out.println("battery_charge,result=refused,reason=timer_unavailable");
    return;
  }
  enabled = true;
  gpio_put(kPinChargeEnable, true);
  out.println("battery_charge,result=enabled");
  status(out);
}
void chargeMa(uint16_t ma, Stream& out) {
  if (ma < 250 || ma > 2000) { stop(); out.println("battery_charge,result=refused,reason=current_range_250_to_2000ma"); return; }
  if (!enabled || !pwmCurrent || requestedMa != ma) {
    stop();
    pwmCurrentMa(ma);
    delay(kCurrentSettleMs);
  }
  if (alarm > 0) cancel_alarm(alarm);
  expired = false;
  alarm = add_alarm_in_ms(kLeaseMs, timeout, nullptr, true);
  if (alarm <= 0) { stop(); out.println("battery_charge,result=refused,reason=timer_unavailable"); return; }
  enabled = true; gpio_put(kPinChargeEnable, true);
  out.println("battery_charge,result=enabled"); status(out);
}
void service(Stream& out) {
  if (!expired) return;
  expired = false;
  out.println("battery_charge,result=stopped,reason=lease_expired,charger_enabled=0");
}
void pulse(Stream& out) {
  stop();
  delay(kCurrentSettleMs);
  gpio_put(kPinChargeEnable, true);
  // No Serial, I2C, SPI, flash or other potentially blocking work while enabled.
  delay(kPulseMs);
  gpio_put(kPinChargeEnable, false);
  out.println("battery_wake,result=pulse_complete,pulse_ms=500,charge_current=low,estimated_ma=250,charger_enabled=0,wake_verified=0");
}
}
