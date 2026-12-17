#include "../src/app/led_color.h"
#include "../src/app/led_power.h"
#include "../src/app/charging_policy.h"
#include "../src/app/led_transport.h"
#include <cassert>
#include <cmath>
#include <iostream>
using namespace LedColorMath;
int main(){
 assert(hsv(0,255,255)==Rgb16(65535,0,0));assert(hsv(1200,255,255)==Rgb16(0,65535,0));assert(hsv(2400,255,255)==Rgb16(0,0,65535));
 assert(hsv(100,0,255)==Rgb16(65535,65535,65535));assert(hsv(1,255,255).g>0&&hsv(1,255,255).g<257); // Sub-byte hue precision.
 for(unsigned v=0;v<=65535;v+=17){const double expected=std::pow(v/65535.,2.6)*65535;assert(std::abs(gammaChannel16(v)-expected)<2);}
 assert(drive(Rgb16(65535,0,0),4).r==1028); // Global brightness does not quantize early.
 uint32_t seed=7;
 for(unsigned trial=0;trial<1000;++trial){
  uint16_t channels[399];uint32_t sum16=0,sum8=0;
  for(auto& c:channels){seed=1664525*seed+1013904223;c=seed>>16;sum16+=c;sum8+=c/257;}
  const unsigned budget=133+trial%2868;const auto gain=limitGain(sum16,sum8,budget,133);unsigned emitted=0;
  for(auto c:channels)emitted+=output(c,gain);
  assert(emitted<=allowedSum(budget,133));assert(estimatedMa(emitted,133)<=budget);
 }
 LedPower::manual.clear();LedPower::automatic.clear();LedPower::Budget budget;
 assert(budget.update(1500,0)==1332&&budget.source==1500);
 assert(budget.update(3000,1)==2832&&budget.source==3000);
 assert(budget.update(500,2)==332&&budget.source==500);
 assert(budget.update(0,3)==1832&&budget.source==0);
 assert(ChargingPolicy::automaticInputMa(500,0)==330);
 assert(ChargingPolicy::automaticInputMa(1500,0)==1330);
 assert(ChargingPolicy::automaticInputMa(3000,0)==2425);
 assert(ChargingPolicy::automaticInputMa(1500,505)==825);
 assert(ChargingPolicy::automaticInputMa(500,400)==0);
 assert(ChargingPolicy::automaticInputMa(0,0)==0);
 assert(LedPower::publishAutomatic(1330,10)==1330);
 assert(budget.update(1500,10)==2);
 // A smaller grant cannot outlive the larger reservation it replaces.
 assert(LedPower::publishAutomatic(825,1000)==0);
 assert(LedPower::publishAutomatic(500,1209)==0);
 assert(budget.update(1500,1209)==2);
 assert(LedPower::publishAutomatic(500,1210)==500);
 assert(budget.update(1500,1210)==832);
 assert(budget.update(500,1211)==0); // Source fell while charging.
 assert(LedPower::publishAutomatic(750,1212)==750);
 assert(budget.update(3000,1212)==2082);
 LedPower::manual.grant(2350,1400,31000);assert(budget.update(3000,1400)==482);
 assert(budget.update(3000,32400)==2832);
 LedPower::automatic.clear();
 assert(LedPower::publishAutomatic(1330,0xfffffff0u)==1330);
 assert(budget.update(1500,1183)==2);
 assert(budget.update(1500,1184)==1332);
 // Full brightness leaves the charger its 325 mA minimum on 1.5 A and 3 A;
 // default-current USB cannot carry both, so its LEDs keep priority.
 assert(PowerBudget::kMinChargeInputMa==325);
 assert(LedPower::ledCeilingMa(500,133)==332&&LedPower::ledCeilingMa(1500,133)==1007);
 assert(LedPower::ledCeilingMa(3000,133)==2507&&LedPower::ledCeilingMa(0,133)==1832);
 assert(LedPower::brightnessBudgetMa(500,0,133)==107&&LedPower::brightnessBudgetMa(500,30,133)==295);
 assert(LedPower::brightnessBudgetMa(500,128,133)==332);
 assert(LedPower::brightnessBudgetMa(1500,128,133)==909&&LedPower::brightnessBudgetMa(1500,255,133)==1007);
 assert(LedPower::brightnessBudgetMa(3000,128,133)==909&&LedPower::brightnessBudgetMa(3000,255,133)==1703);
 assert(LedPower::brightnessBudgetMa(0,255,133)==1703);
 assert(ChargingPolicy::automaticInputMa(1500,LedPower::brightnessBudgetMa(1500,255,133))==325);
 assert(ChargingPolicy::automaticInputMa(1500,LedPower::brightnessBudgetMa(1500,128,133))==420);
 assert(ChargingPolicy::automaticInputMa(3000,LedPower::brightnessBudgetMa(3000,255,133))==1125);
 assert(ChargingPolicy::automaticInputMa(3000,LedPower::brightnessBudgetMa(3000,128,133))==1920);
 assert(ChargingPolicy::automaticInputMa(500,LedPower::brightnessBudgetMa(500,128,133))==0);
 // A saturated primary on every key fits its brightness reservation unlimited.
 for(unsigned b=0;b<=255;++b){
  const unsigned budget=LedPower::brightnessBudgetMa(3000,b,133);
  if(budget<LedPower::ledCeilingMa(3000,133))assert(estimatedMa(133*b,133)<=budget);
 }
 LedPower::SourceLimit source;
 assert(source.accept(1500,100)==1500);
 assert(source.accept(0,101)==1500&&source.accept(1500,130)==1500);
 assert(source.accept(500,131)==500);
 assert(source.accept(3000,132)==500&&source.accept(3000,211)==500);
 assert(source.accept(3000,212)==3000);
 LedColorMath::LimitRelease release;
 assert(release.apply(65535,100)==65535);
 assert(release.apply(20000,101)==20000); // Clamp in this frame.
 const unsigned firstRise=release.apply(65535,1001);
 assert(firstRise>20000&&firstRise<33000); // A long idle does not jump to full gain.
 assert(!release.due(1017)&&release.due(1018));
 const unsigned secondRise=release.apply(65535,1018);
 assert(secondRise>firstRise&&secondRise<65535);
 assert(release.apply(19000,1019)==19000);
 for(unsigned now=1036;now<1450;now+=17)release.apply(65535,now);
 assert(!release.due(1450));
 LedPower::IdleTimeout idle;
 const uint32_t lastActivity = 0xfffffff0u;
 const uint32_t cutoff = lastActivity + LedPower::kIdleTimeoutMs;
 idle.activity(lastActivity);
 assert(idle.requested(true) && !idle.requested(false));
 assert(!idle.due(cutoff-1) && idle.due(cutoff));
 idle.sleep();
 assert(idle.asleep() && !idle.requested(true) && !idle.due(lastActivity));
 idle.activity(cutoff+1);
 assert(idle.requested(true) && !idle.requested(false));
 assert(!idle.due(cutoff+LedPower::kIdleTimeoutMs) && idle.due(cutoff+LedPower::kIdleTimeoutMs+1));
 LedTransport strip;strip.begin();strip.currentLimit(1000);
 for(unsigned i=0;i<133;++i)strip.setPixelColor(i,Rgb16(65535,65535,65535));
 uint32_t previous[133]={};
 for(unsigned frame=0;frame<8;++frame){
  assert(strip.show(true,false));assert(strip.encoding());strip.setPixelColor(0,Rgb16(65535,0,0)); // Encoding owns the frame until it is complete.
  unsigned steps=0;while(strip.busy()){assert(++steps<32);}assert(steps==9);
  for(unsigned i=0;i<133;++i){const auto color=strip.outputColor(i);assert(color==0x2f2f2f);if(frame)assert(color==previous[i]);previous[i]=color;}
  assert(strip.requestedMa()==4895&&strip.estimatedMa()<=1000&&strip.scale16()<65535);assert(strip.frames()==1&&strip.unchanged()==frame);
 }
 // Composition uses separate storage after encoding; it cannot alter the wire frame.
 assert(!strip.encoding());
 strip.setPixelColor(0,Rgb16(65535,0,0));assert(strip.outputColor(0)==previous[0]);
 assert(strip.getPixelColor(0)==Rgb16(65535,0,0));
 strip.setPixelColor(0,Rgb16(65535,65535,65535));
 strip.invalidate();assert(strip.show(true,false));while(strip.busy()){}assert(strip.frames()==2);
 strip.currentLimit(2500);assert(strip.show(true,false));while(strip.busy()){}assert(strip.outputColor(0)==0x7f7f7f&&strip.estimatedMa()<=2500);
 const unsigned usbWhite[][2]={{332,0x0b0b0b},{1332,0x414141},{1832,0x5b5b5b},{2832,0x919191}};
 for(const auto& limit:usbWhite){
  strip.currentLimit(limit[0]);assert(strip.show(true,false));while(strip.busy()){}
  assert(strip.outputColor(0)==limit[1]&&strip.estimatedMa()<=limit[0]);
 }
 strip.currentLimit(0);assert(strip.show(true,false));while(strip.busy()){}assert(strip.outputColor(0)==0);
 strip.currentLimit(3000);for(unsigned i=0;i<133;++i)strip.setPixelColor(i,0);
 strip.setPixelColor(0,Rgb16(65535,0,0));strip.setPixelColor(1,Rgb16(0,65535,0));strip.setPixelColor(2,Rgb16(0,0,65535));
 assert(strip.show(true,false));while(strip.busy()){}assert(strip.outputColor(0)==0xff0000&&strip.outputColor(1)==0x00ff00&&strip.outputColor(2)==0x0000ff);
 // A power fade scales output with the current limit and leaves the frame intact.
 strip.fade(32768);assert(strip.show(true,false));while(strip.busy()){}
 assert(strip.outputColor(0)==0x7f0000&&strip.outputColor(1)==0x007f00&&strip.getPixelColor(0)==Rgb16(65535,0,0)&&strip.fadeGain()==32768);
 strip.fade(0);assert(strip.show(true,false));while(strip.busy()){}assert(strip.outputColor(0)==0&&strip.estimatedMa()<strip.requestedMa());
 strip.fade(65535);assert(strip.show(true,false));while(strip.busy()){}assert(strip.outputColor(0)==0xff0000);
 // The eased gain stays within the electrical limit in the encoded output.
 for(unsigned i=0;i<133;++i)strip.setPixelColor(i,Rgb16(65535,65535,65535));
 strip.currentLimit(332);assert(strip.show());while(strip.busy()){}
 const auto dim=strip.scale16();
 assert(strip.estimatedMa()<=332);
 strip.currentLimit(1332);fake_millis+=1000;assert(strip.show());while(strip.busy()){}
 assert(strip.scale16()>dim&&strip.outputColor(0)<0x414141&&strip.estimatedMa()<=1332);
 assert(!strip.recoveryDue(fake_millis)&&strip.recoveryDue(fake_millis+17));
 strip.currentLimit(332);++fake_millis;assert(strip.show());while(strip.busy()){}
 assert(strip.scale16()==dim&&strip.estimatedMa()<=332);
 std::cout<<"LED RGB16/gamma, advertised source/charger budgets, bounded encoding, current ceiling and no dithering passed\n";
}
