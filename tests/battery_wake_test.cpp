#include <cassert>
#include <iostream>
#include "battery_wake.cpp"

int main() {
  using namespace HexBoardAudioHardware;
  // Simulate inherited output levels; initialization must disable charging.
  fake_gpio_value[kPinChargeEnable] = true;
  BatteryWake::begin();
  assert(!fake_gpio_value[kPinChargeEnable]);
  assert(fake_gpio_value[kPinChargeCurrent]);
  assert(fake_gpio_output[kPinChargeEnable] && fake_gpio_output[kPinChargeCurrent]);
  static unsigned phase = 0;
  fake_delay_hook = [](uint32_t ms) {
    assert(fake_gpio_value[kPinChargeCurrent]);
    if (phase++ == 0) {
      assert(ms == 20 && !fake_gpio_value[kPinChargeEnable]);
    } else {
      assert(phase == 2 && ms == 500 && fake_gpio_value[kPinChargeEnable]);
    }
  };
  Stream out;
  BatteryWake::pulse(out);
  assert(phase == 2);
  assert(!fake_gpio_value[kPinChargeEnable]);
  assert(fake_gpio_value[kPinChargeCurrent]);
  fake_delay_hook = nullptr;
  BatteryWake::charge(false, out);
  assert(BatteryWake::active() && fake_gpio_value[kPinChargeEnable]);
  assert(fake_alarm_ms == 30000 && fake_alarm_callback);
  auto cb = fake_alarm_callback;
  cb(1, nullptr); // Interrupt shuts EN off even if application service is blocked.
  assert(!BatteryWake::active() && !fake_gpio_value[kPinChargeEnable]);
  BatteryWake::charge(true, out);
  assert(BatteryWake::active() && !fake_gpio_output[kPinChargeCurrent]);
  BatteryWake::stop();
  assert(!BatteryWake::active() && !fake_gpio_value[kPinChargeEnable]);
  assert(fake_gpio_output[kPinChargeCurrent] && fake_gpio_value[kPinChargeCurrent]);
  fake_alarm_failure = true;
  BatteryWake::charge(false, out);
  assert(!BatteryWake::active() && !fake_gpio_value[kPinChargeEnable]);
  fake_alarm_failure = false;
  assert(ChargeCurrent::standbyMa(1500, 3550) == 1300);
  assert(ChargeCurrent::standbyMa(1500, 4200) == 1100);
  assert(ChargeCurrent::standbyMa(3000, 4200) == 2000);
  assert(ChargeCurrent::standbyMa(500, 3550) == 300);
  assert(PowerBudget::chargeReserveMa(250) == 325);
  assert(PowerBudget::chargeReserveMa(500) == 625);
  assert(PowerBudget::standbyReserveMa(1500) == 1332);
  assert(PowerBudget::standbyReserveMa(3000) == 2425);
  assert(ChargeCurrent::standbyMa(1500, 0) == 0);
  for (uint16_t ma = 300; ma <= 2000; ma += 50) {
    const auto duty = ChargeCurrent::dutyForMa(ma);
    assert(ChargeCurrent::estimateMa(duty) <= ma + 0.1f);
    assert(ChargeCurrent::estimateMa(duty) > ma - 1.0f);
  }
  BatteryWake::chargeMa(950, out);
  assert(BatteryWake::active() && fake_gpio_function[kPinChargeCurrent] == GPIO_FUNC_PWM);
  assert(fake_pwm_level == ChargeCurrent::dutyForMa(950));
  BatteryWake::charge(false, out);
  assert(BatteryWake::active() && fake_gpio_function[kPinChargeCurrent] == GPIO_FUNC_SIO);
  BatteryWake::stop();
  assert(!BatteryWake::active() && fake_gpio_function[kPinChargeCurrent] == GPIO_FUNC_SIO);
  // Automatic charging stays enabled through the 4.2 V taper and
  // disables at an invalid pack voltage or when the lease expires.
  const auto delayBefore=fake_millis;
  BatteryWake::authorize(1);BatteryWake::automaticService(true,3970,false);
  assert(!BatteryWake::active()&&fake_millis==delayBefore);
  fake_millis+=19;BatteryWake::automaticService(true,3970,false);assert(!BatteryWake::active());
  ++fake_millis;BatteryWake::automaticService(true,3970,false);assert(BatteryWake::active()&&fake_alarm_ms==1000);
  assert(fake_gpio_function[kPinChargeCurrent]==GPIO_FUNC_PWM&&fake_pwm_level==ChargeCurrent::dutyForMa(500));
  BatteryWake::automaticService(true,4200,false);assert(BatteryWake::active());
  BatteryWake::automaticService(true,4251,false);assert(!BatteryWake::active());
  BatteryWake::automaticService(true,3970,false);fake_millis+=20;BatteryWake::automaticService(true,3970,false);assert(BatteryWake::active());
  BatteryWake::automaticService(false,3970,false);assert(!BatteryWake::active());
  BatteryWake::authorize(1);BatteryWake::automaticService(true,3970,false);fake_millis+=20;BatteryWake::automaticService(true,3970,false);assert(BatteryWake::active());
  fake_millis+=1000;BatteryWake::automaticService(true,3970,false);assert(!BatteryWake::active());
  BatteryWake::authorize(0);BatteryWake::automaticService(true,3970,false);assert(!BatteryWake::active());
  for(unsigned mode:{2u,3u,AutomaticCharge::encode(330),AutomaticCharge::encode(1200)}){
    BatteryWake::authorize(mode);BatteryWake::automaticService(true,3970,false);
    fake_millis+=20;BatteryWake::automaticService(true,3970,false);
    assert(BatteryWake::active()&&fake_pwm_level==ChargeCurrent::dutyForMa(ChargeCurrent::cellMa(AutomaticCharge::inputMa(mode),3970)));
    BatteryWake::authorize(0);BatteryWake::automaticService(true,3970,false);assert(!BatteryWake::active());
  }
  // Missing-gauge recovery is USB-authorized and IRQ-bounded.
  BatteryWake::begin();const auto bootTime=fake_millis;
  BatteryWake::automaticService(false,0,true);assert(!BatteryWake::active());
  BatteryWake::authorize(AutomaticCharge::encode(320));
  BatteryWake::automaticService(false,0,true);assert(BatteryWake::recovery==BatteryWake::Recovery::Waiting);
  BatteryWake::authorize(1);BatteryWake::automaticService(false,0,false);assert(!BatteryWake::active());
  BatteryWake::automaticService(false,0,true);assert(!BatteryWake::active());
  assert(fake_millis==bootTime);fake_millis+=20;
  BatteryWake::automaticService(false,0,true);assert(BatteryWake::active()&&fake_alarm_ms==500);
  assert(fake_gpio_value[kPinChargeCurrent]&&fake_gpio_function[kPinChargeCurrent]==GPIO_FUNC_SIO);
  fake_alarm_callback(1,nullptr); // Foreground can stall: timer still removes power.
  assert(!BatteryWake::active()&&!fake_gpio_value[kPinChargeEnable]);
  BatteryWake::automaticService(false,0,true);assert(!BatteryWake::active());
  BatteryWake::authorize(1);BatteryWake::automaticService(false,0,true);assert(!BatteryWake::active());
  BatteryWake::automaticService(true,3800,false);fake_millis+=20;
  BatteryWake::automaticService(true,3800,false);assert(BatteryWake::active());
  BatteryWake::stop();
  // A healthy boot does not spend the pulse for a later battery swap.
  BatteryWake::begin();BatteryWake::authorize(1);BatteryWake::automaticService(true,4000,false);
  BatteryWake::automaticService(false,0,true);assert(!BatteryWake::active());
  fake_millis+=20;BatteryWake::automaticService(false,0,true);assert(BatteryWake::recoveryPulsing());
  BatteryWake::authorize(0);BatteryWake::automaticService(false,0,true);assert(!BatteryWake::active());
  // Revoked grants and timer allocation failure fail closed into cooldown.
  BatteryWake::begin();BatteryWake::authorize(2);BatteryWake::automaticService(false,0,true);
  BatteryWake::authorize(0);fake_millis+=20;BatteryWake::automaticService(false,0,true);
  assert(!BatteryWake::active());
  BatteryWake::begin();BatteryWake::authorize(1);BatteryWake::automaticService(false,0,true);
  fake_alarm_failure=true;fake_millis+=20;BatteryWake::automaticService(false,0,true);
  assert(!BatteryWake::active());fake_alarm_failure=false;
  // Foreground deadline also completes a pulse across millis rollover.
  BatteryWake::begin();fake_millis=0xfffffff0u;BatteryWake::authorize(1);
  BatteryWake::automaticService(false,0,true);fake_millis+=20;
  BatteryWake::automaticService(false,0,true);assert(BatteryWake::active());
  fake_millis+=500;BatteryWake::automaticService(false,0,true);assert(!BatteryWake::active());
  fake_millis+=BatteryWake::kRecoveryCooldownMs-1;
  BatteryWake::authorize(1);BatteryWake::automaticService(false,0,true);
  assert(BatteryWake::recovery==BatteryWake::Recovery::Cooldown);
  // Inserting a battery after the initial empty-holder probe needs no reboot.
  ++fake_millis;BatteryWake::automaticService(false,0,true);assert(!BatteryWake::active());
  fake_millis+=20;BatteryWake::automaticService(false,0,true);
  assert(BatteryWake::recoveryPulsing()&&BatteryWake::recoveryCount==2);
  fake_millis+=500;BatteryWake::automaticService(false,0,true);assert(!BatteryWake::active());
  BatteryWake::automaticService(true,3800,false);fake_millis+=20;
  BatteryWake::automaticService(true,3800,false);assert(BatteryWake::automaticActive()&&BatteryWake::active());
  std::cout << "battery wake: disabled startup, current settling, bounded pulse and final disable passed\n";
}
