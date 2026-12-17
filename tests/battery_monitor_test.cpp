#include <cassert>
#include <Arduino.h>
namespace {bool charger=false,pulsing=false,endPulse=false,valid=false,missing=false;}
namespace BatteryWake {
bool active(){return charger;}
bool recoveryPulsing(){return pulsing;}
void automaticService(bool reading,uint16_t,bool absent){
 valid=reading;missing=absent;
 if(endPulse)pulsing=false;
}
}
// Source is staged beside the canonical pin map by run_host_tests.py.
#include "battery_monitor.cpp"
int main(){
 fake_gpio_value[HexBoardAudioHardware::kPinChargerStatus]=0;charger=true;
 BatteryMonitor::begin();voltage=48640;soc=50*256;have=true;lastGood=fake_millis;
 assert((BatteryMonitor::packed()&255)==50&&!(BatteryMonitor::packed()&BatteryStatus::kChargeKnown));
 fake_millis+=1000;assert(BatteryMonitor::packed()&BatteryStatus::kCharging);
 // A fault blinker never remains stable long enough to assert charging.
 for(unsigned i=0;i<6;++i){fake_millis+=500;fake_gpio_value[HexBoardAudioHardware::kPinChargerStatus]^=1;BatteryMonitor::service();assert(!(BatteryMonitor::packed()&BatteryStatus::kChargeKnown));}
 charger=false;assert(!(BatteryMonitor::packed()&BatteryStatus::kCharging));
 voltage=0;assert((BatteryMonitor::packed()&255)==255);
 voltage=48640;fake_millis=lastGood+5000;assert((BatteryMonitor::packed()&255)==255);

 // A swap after a healthy boot makes the gauge missing after two failures.
 pendingVoltage=48640;publishReading(fake_millis,50*256);
 pollFailed();BatteryMonitor::service();assert(valid&&!missing);
 pollFailed();BatteryMonitor::service();assert(!valid&&missing);
 assert((BatteryMonitor::packed()&255)==BatteryStatus::kUnknown);
 pulsing=true;BatteryMonitor::service();
 assert(fake_millis-lastPoll==kPollMs-kPostPulseSettleMs);
 fake_millis+=BatteryWake::kPulseMs;endPulse=true;BatteryMonitor::service();
 assert(!pulsing&&fake_millis-lastPoll==kPollMs-kPostPulseSettleMs);
 fake_millis+=kPostPulseSettleMs;
 publishReading(fake_millis,37*256);BatteryMonitor::service();
 assert(valid&&!missing&&(BatteryMonitor::packed()&255)==37);
 pendingVoltage=53760;publishReading(fake_millis,100*256);BatteryMonitor::service();
 assert(valid&&!missing&&(BatteryMonitor::packed()&255)==100);
 // CRATE follows a fresh reading and is withheld once it goes stale.
 pendingVoltage=48640;publishReading(fake_millis,50*256);crate=82;assert(BatteryMonitor::rate()==82);
 publishReading(fake_millis,50*256);crate=-49;assert(BatteryMonitor::rate()==-49);
 fake_millis+=5000;assert(BatteryMonitor::rate()==BatteryStatus::kRateUnknown);
 publishReading(fake_millis,50*256);assert(BatteryMonitor::rate()==BatteryStatus::kRateUnknown);
 // At or below 3.1 V a fresh reading flags the cell as empty for main.
 pendingVoltage=39680;publishReading(fake_millis,3*256);assert(BatteryMonitor::packed()&BatteryStatus::kEmpty);
 pendingVoltage=39693;publishReading(fake_millis,3*256);assert(!(BatteryMonitor::packed()&BatteryStatus::kEmpty));
 pendingVoltage=39680;publishReading(fake_millis,3*256);fake_millis+=5000;assert(!(BatteryMonitor::packed()&BatteryStatus::kEmpty));
 publishReading(fake_millis,3*256);
 // An optional rate failure cannot hide the cell or start missing-gauge recovery.
 phase=Phase::Rate;pollFailed();pollFailed();phase=Phase::Idle;
 assert(failedPolls==0 && validReading(fake_millis,packMv()) && BatteryMonitor::rate()==BatteryStatus::kRateUnknown);
 // Polling the cache cannot advance depletion. A long gap and a failed
 // voltage read both restart qualification, including across millis rollover.
 fake_millis=0xfffff000u;pendingVoltage=39000;publishReading(fake_millis,3*256);
 fake_millis+=5000;assert(!(BatteryMonitor::packed()&BatteryStatus::kDepleted));
 publishReading(fake_millis,3*256);assert(!depleted);
 for(unsigned i=0;i<4;++i){fake_millis+=1000;publishReading(fake_millis,3*256);assert(!depleted);}
 pollFailed();
 for(unsigned i=0;i<=5;++i){fake_millis+=1000;publishReading(fake_millis,3*256);assert(depleted==(i==5));}
 assert(BatteryMonitor::packed()&BatteryStatus::kDepleted);
 pendingVoltage=48640;publishReading(++fake_millis,50*256);assert(!depleted);
 for(unsigned i=0;i<=5;++i){fake_millis+=1000;publishReading(fake_millis,0);assert(depleted==(i==5));}
 // A responding gauge with an implausible voltage does not request a wake.
 pendingVoltage=0;publishReading(fake_millis,37*256);BatteryMonitor::service();
 assert(!valid&&!missing);
}
