#include <cassert>
#include <cmath>
#include "../src/app/joystick_calibration.h"
using namespace JoystickCalibration;
int main(){
  // Rim sectors run clockwise from up in 22.5-degree steps.
  assert(sector(0,-100)==0&&sector(100,-100)==2&&sector(100,0)==4&&sector(100,100)==6);
  assert(sector(0,100)==8&&sector(-100,100)==10&&sector(-100,0)==12&&sector(-100,-100)==14);
  assert(sector(19,-100)==0&&sector(21,-100)==1&&sector(-21,-100)==15&&sector(100,-19)==4&&sector(100,-21)==3);

  Wizard w;uint32_t now=100;
  auto tick=[&](int x=2200,int y=1900,bool pressed=false,bool connected=true){now+=20;w.update({uint16_t(x),uint16_t(y),pressed,connected,now},now);};
  auto click=[&](){tick();tick(2200,1900,true);tick();};
  auto rest=[&](int x=2200,int y=1900){for(unsigned i=0;i<42;++i)tick(x,y);};
  // Each rim point is held for two samples, which confirm it.
  auto circle=[&](int radius,int cx=2200,int cy=1900){
    for(unsigned k=0;k<32;++k){const float a=float(k)*6.2831853f/32;
      const int x=cx+int(std::lround(radius*std::sin(a))),y=cy-int(std::lround(radius*std::cos(a)));tick(x,y);tick(x,y);}
  };
  w.begin();
  // A stuck/cached frame never completes the initial center capture.
  for(unsigned i=0;i<100;++i){now+=20;w.update({2200,1900,false,true,1},now);}
  assert(w.stage==Stage::Center);
  // A lost stream and moving stick both restart the stability window.
  tick(2200,1900,false,false);rest();assert(w.stage==Stage::Range);
  assert(w.candidate.centerX==2200&&w.candidate.centerY==1900);
  // One-sample spikes neither stretch the range nor reach the rim.
  tick();tick(4095,1900);tick();tick(2200,0);tick();
  assert(w.candidate.maxX==2200&&w.candidate.minY==1900&&!w.reachMax);
  // Opposite pushes cover their own sectors; a timid push covers none.
  for(unsigned i=0;i<20;++i)tick(i%4<2?3700:700,1900);
  assert(w.coverage==((1<<4)|(1<<12))&&!w.ready);
  tick(2200,1200);tick(2200,1200);assert(!(w.coverage&1));
  rest();click();assert(w.stage==Stage::Range); // Incomplete coverage cannot advance.
  // A full circle at 1,000 counts covers everything until a farther push
  // raises the bar to 60% of it.
  circle(1000);assert(w.coverage==kAllSectors&&w.ready&&w.settling);
  tick(2200,3790);tick(2200,3790);assert(w.coverage!=kAllSectors&&!w.ready);
  circle(1500);assert(w.coverage==kAllSectors&&w.ready&&valid(w.candidate));
  // Settling waits for a released stick near the first rest.
  for(unsigned i=0;i<30;++i)tick(2700,1900);assert(w.stage==Stage::Range);
  for(unsigned i=0;i<30;++i)tick(2230,1880,true);assert(w.stage==Stage::Range);
  // The second rest centers the profile between both, with a band covering them.
  for(unsigned i=0;i<27;++i)tick(2230,1880);
  assert(w.stage==Stage::Test&&!w.ready&&valid(w.candidate));
  const auto captured=w.candidate;
  assert(captured.centerX==2215&&captured.centerY==1890&&captured.bandX==23&&captured.bandY==18);
  assert(captured.minX>700&&captured.maxX<3700&&captured.minY>400&&captured.maxY<3790); // Inset edges.
  assert(axisX(captured,2200)==0&&axisX(captured,2230)==0&&axisY(captured,1900)==0&&axisY(captured,1880)==0);
  assert(axisX(captured,4095)==2047&&axisY(captured,0)==-2048&&axisX(captured,captured.maxX)==2047);
  assert(axisX(captured,captured.centerX+captured.bandX+1)>0&&axisX(captured,captured.centerX-captured.bandX-1)<0);
  rest();assert(w.ready);
  tick(3500,1900);assert(!w.ready);click();assert(w.stage==Stage::Test);
  rest();click();assert(w.stage==Stage::Saving);
  w.saved(false);assert(w.stage==Stage::Test&&w.failed);rest();click();assert(w.stage==Stage::Saving);
  w.saved(true);click();assert(w.stage==Stage::Off);
  w.begin();tick();tick(2200,1900,true);
  for(unsigned i=0;i<36;++i)tick(2200,1900,true);
  assert(w.stage==Stage::Off); // Hold cancels without taking a click action.
  w.begin();tick(2200,1900,true);for(unsigned i=0;i<40;++i)tick(2200,1900,true);
  assert(w.stage==Stage::Center); // Held entry/reconnect cannot cancel or confirm.
  tick();for(unsigned i=0;i<40;++i)tick(i%2?2000:2400);assert(w.stage==Stage::Center);
  tick(2200,1900,false,false);rest();assert(w.stage==Stage::Range);
  // A rest far to one side would leave too little travel: keep the first center.
  circle(950);assert(w.ready);
  for(unsigned i=0;i<27;++i)tick(2590,1900);
  assert(w.stage==Stage::Test&&w.candidate.centerX==2200&&w.candidate.bandX==8&&valid(w.candidate));
  // Coverage alone cannot admit a profile with inadequate travel on one side.
  w.begin();rest();w.candidate={2200,1900,2100,3500,500,3300};
  for(auto& r:w.reach)r=1500;w.reachMax=1500;tick();tick();assert(w.coverage==kAllSectors&&!valid(w.candidate)&&!w.ready);
  Profile bad;bad.centerX=100;assert(!valid(bad));bad={};bad.maxY=5000;assert(!valid(bad));
  bad={};bad.bandX=kMaxBand+1;assert(!valid(bad));
  assert(valid(Profile{})&&axis(2048,2048,0,4095)==0&&axis(0,2048,0,4095)==-2048&&axis(4095,2048,0,4095)==2047);

  // Boot check, in calibrated counts.
  using Check=BootCheck::State;uint32_t t=0;
  auto feed=[&](BootCheck& b,int x,int y,bool pressed=false,bool valid=true){t+=10;b.update({uint16_t(2048+x),uint16_t(2048+y),pressed,valid,t},t);};
  {BootCheck b;for(unsigned i=0;i<100;++i)feed(b,300,0,false,false);assert(b.state==Check::Watching); // Waits for input.
   for(unsigned i=0;i<31;++i)feed(b,60,-90);assert(b.state==Check::Done);}
  {BootCheck b;for(unsigned i=0;i<99;++i)feed(b,0,140);assert(b.state==Check::Watching);
   feed(b,0,140);feed(b,0,140);assert(b.state==Check::Prompt&&!b.resting());
   for(unsigned i=0;i<20;++i)feed(b,0,0);assert(b.state==Check::Prompt&&b.resting());
   feed(b,300,0);for(unsigned i=0;i<31;++i)feed(b,0,0);assert(b.state==Check::Done);} // Letting go keeps it.
  {BootCheck b;for(unsigned i=0;i<110;++i)feed(b,-400,0,true);assert(b.state==Check::Prompt);
   feed(b,-400,0);assert(b.state==Check::Prompt); // The press from before the prompt is not a click.
   for(unsigned i=0;i<5;++i)feed(b,-400,0,true);feed(b,-400,0);assert(b.state==Check::Calibrate);}
  {BootCheck b;for(unsigned i=0;i<110;++i)feed(b,-400,0);for(unsigned i=0;i<71;++i)feed(b,-400,0,true);assert(b.state==Check::Done);} // Hold skips.
  {BootCheck b;for(unsigned i=0;i<110;++i)feed(b,-400,0);assert(b.state==Check::Prompt);
   b.unseen();feed(b,-400,0,true); // A press on the dark panel neither clicks nor starts a hold.
   for(unsigned i=0;i<80;++i)feed(b,-400,0,true);feed(b,-400,0);assert(b.state==Check::Prompt);
   feed(b,-400,0,true);feed(b,-400,0);assert(b.state==Check::Calibrate);}
  {BootCheck b;for(unsigned i=0;i<600;++i)feed(b,i%2?90:110,0);assert(b.state==Check::Done);} // Undecided noise times out.
}
