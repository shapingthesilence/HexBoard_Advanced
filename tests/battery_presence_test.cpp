#include <cassert>
#include <iostream>
// The real charger service and gauge monitor together, against a holder model.
// Sources are staged beside the canonical pin map by run_host_tests.py.
#include "battery_wake.cpp"
#include "battery_monitor.cpp"

// A holder whose protector closes on pulse `closesOn` (0: no battery). With no
// cell connected, PACK+ holds the charger's last voltage and runs down.
struct Holder {
  unsigned closesOn=0; double decayMvPerSecond=200, pack=0; bool connected=false;
  uint32_t chargingAt=0;
  void run(unsigned seconds){
    for(unsigned ms=0;ms<seconds*1000;ms+=10){
      fake_millis+=10;
      if(ms%500==0)BatteryWake::authorize(AutomaticCharge::encode(1330));
      const bool driven=fake_gpio_value[HexBoardAudioHardware::kPinChargeEnable];
      connected|=closesOn&&BatteryWake::recoveryCount>=closesOn;
      if(connected)pack=driven?3900:3800;else if(driven)pack=4200;else pack=std::max(0.0,pack-decayMvPerSecond/100);
      BatteryMonitor::service();
      if(BatteryWake::recoveryPulsing())continue;
      if(fake_millis-lastPoll>=kPollMs){lastPoll=fake_millis;
        if(pack<2500)pollFailed();else{pendingVoltage=uint16_t(pack*64/5);publishReading(fake_millis,50*256);}}
      if(BatteryWake::automaticActive()&&BatteryWake::active()){if(!chargingAt)chargingAt=fake_millis;}
    }
  }
};
uint32_t chargesAfter(unsigned closesOn,double decay,unsigned seconds){
  BatteryWake::begin();BatteryMonitor::begin();voltage=0;Holder holder;holder.closesOn=closesOn;holder.decayMvPerSecond=decay;
  const uint32_t start=fake_millis;holder.run(seconds);
  assert(absent==!closesOn);
  return holder.chargingAt?holder.chargingAt-start:0;
}
int main(){
  for(const double decay:{8.,50.,1000.}){
    // An empty holder is never charged, but is probed at least every 16 seconds.
    assert(!chargesAfter(0,decay,300));assert(BatteryWake::recoveryCount>=18);
    // A protector that needs several pulses gets them, and then charges.
    for(const unsigned pulses:{1u,2u,3u,6u}){
      const uint32_t ms=chargesAfter(pulses,decay,180);
      assert(ms&&ms<=(pulses-1)*16000+15000);
    }
  }
  std::cout<<"Battery presence: empty holder probed, sleeping protectors woken and charged\n";
}
