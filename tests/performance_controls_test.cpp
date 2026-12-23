#include <cassert>
#include <cmath>
#include <algorithm>
#include <Arduino.h>
#include <LittleFS.h>
#include "../src/app/performance_controls.h"
namespace {float pitch=0;bool down=false,gliding=false;uint8_t kind=0;unsigned flips=0;uint16_t expression=0,position=0;int16_t modulation=0;unsigned calls=0;}
namespace SynthOutput {bool active(){return true;}bool bend(float value){pitch=value;return true;}void glidePedal(bool held){flips+=held!=gliding;gliding=held;}void performanceControls(bool d,uint16_t e,int16_t m,uint8_t t,uint16_t p){kind=t;down=d;expression=e;modulation=m;position=p;++calls;}}
int main(){
 using namespace PerformanceControls;
 auto tick=[](unsigned x=2048,unsigned y=2048,bool valid=true,bool play=true){fake_millis+=10;service({uint16_t(x),uint16_t(y),false,valid,fake_millis},play);};
 tick(4095);assert(!state().armed&&pitch==0);tick();assert(state().armed);tick(4095,0);assert(pitch==2&&modulation==32767);
 tick(4095,0,true,false);assert(pitch==0&&modulation==0&&!state().armed);
 tick(4095);assert(!state().armed);tick();tick(0,4095);assert(pitch== -2&&modulation==-32767);tick(0,4095,false);assert(pitch==0&&modulation==0);
 // Each direction has its job: bends scale with their range, and rise with the stick on up and down.
 {using namespace StickJobs;int way=0;const auto rest=[&]{for(unsigned i=0;i<3;++i)tick();};const auto none=[&]{return takeStep(way)==Unset;};
  configureStick({Modulation,Bend,4});tick(4095);assert(!state().armed);rest();tick(2048,0);assert(std::abs(pitch-1)<.001f&&!modulation);tick(4095);assert(pitch==0&&modulation==32767);
  configureStick({Bend,Bend,8});rest();tick(4095,1024);assert(pitch==2);tick(2548,0);assert(pitch==2);configureStick({9,Bend,8});rest();tick(4095);assert(pitch==2); // Refused whole.
  // Steps: one a flick, on two readings, whichever way is clearly pushed.
  configureStick({Step,Octave,8});rest();tick(4095);assert(none());tick(4095);assert(takeStep(way)==Step&&way==1&&none()&&!pitch&&!modulation);
  for(unsigned i=0;i<200;++i){tick(4095);assert(none());}tick(2900);tick(4095);tick(4095);assert(none()); // Held, or not back at centre.
  rest();tick(2048,0);tick(2048,0);assert(takeStep(way)==Octave&&way==1);rest();tick(2048,4095);tick(2048,4095);assert(takeStep(way)==Octave&&way==-1);
  rest();tick(0);tick(0);assert(takeStep(way)==Step&&way==-1);rest();tick(3900,3900);tick(3900,3900);tick(4095);tick(4095);assert(none()); // A diagonal is neither.
  rest();tick(100);tick();tick();assert(none());                            // One reading: a spring's overshoot.
  // A bend that wanders toward the other direction never steps.
  configureStick({Bend,Octave,8});rest();tick(4095);tick(4095);tick(3500,700);tick(2048,0);tick(2048,0);assert(none());rest();tick(2048,0);tick(2048,0);assert(takeStep(way)==Octave);
  // Pressed, or outside Performance, a push is no flick.
  rest();for(unsigned i=0;i<3;++i){fake_millis+=10;service({2048,0,true,true,fake_millis},true);}assert(none());rest();tick(2048,0,true,false);tick(2048,0,true,false);tick(2048,0);tick(2048,0);assert(none());
  configureStick({});rest();}
 assert(!configure({Expression,false,4000,4095}));assert(configure({Sustain,false,0,4095}));acceptPedal(0,4095);tick();assert(down&&position==65535);acceptPedal(2000,4095);tick();assert(down&&position>30000&&position<36000);acceptPedal(4095,4095);tick();assert(!down&&position==0);
 assert(configure({Sustain,true,0,4095}));tick();assert(down);fake_millis+=250;tick();assert(!down&&!state().valid);
 // Used for glide, any pedal is a switch like sustain, and gives up its own job.
 useForGlide(true);assert(wiring()==Sustain);
 for(const auto type:{Off,Sustain}){assert(configure({type,false,0,4095})&&wiring()==Sustain);acceptPedal(4095,4095);tick();assert(!gliding&&!down&&expression==65535&&kind==Sustain);acceptPedal(0,4095);tick();assert(gliding&&state().glide&&!down&&!position&&expression==65535&&kind==Sustain);}
 // Resting half way, or creeping through it, it neither chatters nor lets go early.
 flips=0;for(unsigned i=0;i<200;++i){acceptPedal(uint16_t(1500+i*5+(i%2?60:0)),4095);tick();}assert(gliding&&!flips);acceptPedal(4095,4095);tick();assert(!gliding&&flips==1);
 for(unsigned i=0;i<200;++i){acceptPedal(uint16_t(2500-i*4+(i%2?60:0)),4095);tick();}assert(!gliding&&flips==1);
 acceptPedal(0,4095);tick();assert(gliding);fake_millis+=250;tick();assert(!gliding);
 // An expression pedal glides pushed forward, and moves no expression.
 assert(configure({Expression,false,0,1200})&&wiring()==Expression);acceptPedal(0,1200);tick();assert(!gliding);acceptPedal(1200,1200);tick();assert(gliding&&expression==65535&&kind==Expression);acceptPedal(0,1200);tick();assert(!gliding&&expression==65535);
 // Unplugged, its tip floats anywhere: never down.
 for(unsigned i=0;i<100;++i){acceptPedal(uint16_t(i*977%4096),4095);tick();assert(!gliding);}
 // Handed back, it has its own job at once.
 assert(configure({Sustain,false,0,4095}));acceptPedal(0,4095);tick();assert(gliding);useForGlide(false);tick();assert(!gliding&&down&&kind==Sustain);assert(configure({Off,false,0,4095})&&wiring()==Off);tick();assert(!down);
 assert(configure({Expression,false,500,3500}));acceptPedal(500,4095);for(unsigned i=0;i<60;++i){acceptPedal(500,4095);tick();}assert(expression<256);
 acceptPedal(3500,4095);for(unsigned i=0;i<60;++i){acceptPedal(3500,4095);tick();}assert(expression>65279);
 // A stationary pedal with ADC jitter must not create modulation chatter.
 for(unsigned i=0;i<100;++i){acceptPedal(2000,4095);tick();}const auto settled=expression;unsigned low=65535,high=0;
 for(unsigned i=0;i<200;++i){acceptPedal(2000+int(i%3)-1,4095);tick();low=std::min(low,unsigned(expression));high=std::max(high,unsigned(expression));}assert(high-low<=64&&std::abs(int(expression)-settled)<=64);
 // A single ADC spike is removed by the median, while deliberate foot motion
 // reaches 90% in about 200 ms without an abrupt output step.
 const auto quiet=expression;acceptPedal(3500,4095);tick();acceptPedal(2000,4095);tick();assert(std::abs(int(expression)-quiet)<=64);
 for(unsigned i=0;i<25;++i){acceptPedal(3500,4095);const auto previous=expression;tick();assert(expression>=previous&&expression-previous<4000);}assert(expression>62000);
 fake_millis+=250;tick();assert(expression==65535&&!state().valid);
 const auto before=calls;service({2048,2048,false,true,fake_millis},true);assert(calls==before);
 assert(configure({Expression,true,250,3750}));assert(save()&&state().stored);assert(configure({Off,false,0,4095})&&!state().stored);assert(load()&&state().stored&&state().config.pedal==Expression&&state().config.invert&&state().config.minimum==250&&state().config.maximum==3750);
 auto& bytes=LittleFS.files["/pedal.bin"];bytes.back()^=1;assert(!load()&&state().config.pedal==Expression);
}
