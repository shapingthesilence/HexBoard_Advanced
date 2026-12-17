#pragma once
#include "joystick.h"
#include <algorithm>
#include <cmath>
#include <cstdlib>

// Core-0 only, fixed-size capture. Samples are in the hardware-oriented domain
// published by Joystick::accept (including its single Y inversion).
namespace JoystickCalibration {
// Raw ADC counts. The center band covers rest noise and the spread between
// rest positions, so a released stick reads exactly centered.
struct Profile {
  uint16_t centerX=2048,centerY=2048,minX=0,maxX=4095,minY=0,maxY=4095,bandX=0,bandY=0;
};
constexpr int kMinTravel=600; // Per side, beyond the center band.
constexpr int kMaxBand=160;   // About 8% of a typical half range.
inline bool valid(const Profile& p){
  return p.maxX<=4095&&p.maxY<=4095&&p.bandX<=kMaxBand&&p.bandY<=kMaxBand&&
    p.centerX>=p.minX+kMinTravel+p.bandX&&p.maxX>=p.centerX+kMinTravel+p.bandX&&
    p.centerY>=p.minY+kMinTravel+p.bandY&&p.maxY>=p.centerY+kMinTravel+p.bandY;
}
inline int16_t axis(uint16_t value,uint16_t center,uint16_t low,uint16_t high,uint16_t band=0){
  const int delta=int(value)-center,magnitude=std::abs(delta)-int(band);
  if(magnitude<=0)return 0;
  const int span=(delta<0?int(center)-low:int(high)-center)-int(band);
  if(span<=0)return delta<0?-2048:2047;
  const int result=delta<0?-magnitude*2048/span:magnitude*2047/span;
  return int16_t(std::max(-2048,std::min(2047,result)));
}
inline int16_t axisX(const Profile& p,uint16_t value){return axis(value,p.centerX,p.minX,p.maxX,p.bandX);}
inline int16_t axisY(const Profile& p,uint16_t value){return axis(value,p.centerY,p.minY,p.maxY,p.bandY);}

constexpr unsigned kSectors=16;
constexpr uint16_t kAllSectors=0xffff;
// Rim sector of an offset, clockwise from up in screen orientation (+y down),
// 22.5 degrees each. Integer slope tests keep it usable by the SRAM renderer.
[[gnu::always_inline]] inline constexpr unsigned sector(int x,int y){
  const int ax=x<0?-x:x,ay=y<0?-y:y;
  // Steps from vertical (0) to horizontal (4): tan 11.25, 33.75, 56.25, 78.75 deg.
  const unsigned k=ax*10000<ay*1989?0:ax*10000<ay*6682?1:ax*1000<ay*1497?2:ax*1000<ay*5027?3:4;
  if(x>=0&&y<0)return k;
  if(x>=0)return 8-k;
  if(y>=0)return 8+k;
  return (16-k)&15;
}

enum class Stage : uint8_t { Off, Center, Range, Test, Saving, Saved };
// Tracks a stick held within kStill counts: duration, mean and noise.
struct Stillness {
  static constexpr int kStill=48;
  bool tracking=false;
  uint16_t anchorX=0,anchorY=0,lowX=0,highX=0,lowY=0,highY=0;
  uint32_t since=0,sumX=0,sumY=0,count=0;
  void reset(){tracking=false;count=0;}
  uint32_t sample(uint16_t x,uint16_t y,uint32_t now){
    if(!tracking||std::abs(int(x)-anchorX)>kStill||std::abs(int(y)-anchorY)>kStill){
      tracking=true;anchorX=lowX=highX=x;anchorY=lowY=highY=y;since=now;sumX=sumY=count=0;
    }
    sumX+=x;sumY+=y;++count;
    lowX=std::min(lowX,x);highX=std::max(highX,x);lowY=std::min(lowY,y);highY=std::max(highY,y);
    return now-since;
  }
  uint16_t x() const{return uint16_t(sumX/count);}
  uint16_t y() const{return uint16_t(sumY/count);}
  uint16_t noiseX() const{return uint16_t((highX-lowX+1)/2);}
  uint16_t noiseY() const{return uint16_t((highY-lowY+1)/2);}
};
// Let go, circle the rim, let go again, then test and save.
class Wizard {
 public:
  static constexpr uint32_t kCenterMs=800,kSettleMs=500,kTestMs=600,kHoldMs=700;
  // A rim sector needs a deliberate push: 900 counts and 60% of the farthest
  // push, which a square gate's axes still reach relative to its corners.
  static constexpr int kRimCounts=900,kRimPercent=60,kSettleRadius=400,kBandMargin=8,kInsetPercent=4,kCentered=205;
  Stage stage=Stage::Off;
  Profile candidate;
  uint16_t coverage=0;                       // Rim sectors reached, clockwise from up.
  uint16_t reach[kSectors]={},reachMax=0;    // Farthest confirmed push per sector.
  unsigned progress=0;                       // Hold-still or test progress, percent.
  bool connected=false,ready=false,failed=false,settling=false;
  void begin(){*this=Wizard{};stage=Stage::Center;}
  void cancel(){if(stage!=Stage::Saving)stage=Stage::Off;}
  void saved(bool ok){stage=ok?Stage::Saved:Stage::Test;failed=!ok;}
  void update(Joystick::Sample s,uint32_t now){
    if(stage==Stage::Off||stage==Stage::Saving)return;
    connected=s.valid;
    if(!s.valid){restart();buttonReady=false;buttonHeld=false;return;}
    const bool fresh=!haveSample||s.received!=lastSample;
    if(fresh&&haveSample&&s.received-lastSample>100)restart();
    // Require a release after entry/reconnect. Clicks act on release; a hold
    // cancels without first accepting the short-click action.
    if(!s.pressed){
      if(buttonHeld){buttonHeld=false;if(now-buttonAt<kHoldMs)click(s);}
      buttonReady=true;
    }else if(buttonReady&&!buttonHeld){buttonHeld=true;buttonAt=now;}
    if(buttonHeld&&now-buttonAt>=kHoldMs){cancel();return;}
    if(stage==Stage::Off||stage==Stage::Saving||stage==Stage::Saved)return;
    // Repeated reads of a cached frame cannot satisfy stability or coverage.
    if(!fresh)return;
    haveSample=true;lastSample=s.received;
    if(stage==Stage::Center)center(s,now);
    else if(stage==Stage::Range)range(s,now);
    else test(s,now);
  }
 private:
  Stillness still;
  uint16_t restX=0,restY=0,noiseX=0,noiseY=0,lastX=0,lastY=0;
  bool haveLast=false,centered=false,buttonReady=false,buttonHeld=false,haveSample=false;
  uint32_t since=0,buttonAt=0,lastSample=0;
  void restart(){still.reset();progress=0;haveLast=false;centered=false;ready=false;}
  void center(Joystick::Sample s,uint32_t now){
    if(s.pressed||s.x<512||s.x>3583||s.y<512||s.y>3583){still.reset();progress=0;return;}
    const uint32_t held=still.sample(s.x,s.y,now);progress=std::min<uint32_t>(100,held*100/kCenterMs);
    if(held<kCenterMs||still.count<20)return;
    restX=still.x();restY=still.y();noiseX=still.noiseX();noiseY=still.noiseY();
    candidate={};candidate.centerX=candidate.minX=candidate.maxX=restX;candidate.centerY=candidate.minY=candidate.maxY=restY;
    stage=Stage::Range;restart();
  }
  void range(Joystick::Sample s,uint32_t now){
    // Two consecutive fresh samples confirm an extreme, so a one-sample ADC
    // spike cannot stretch the range or fill a sector.
    if(!haveLast){lastX=s.x;lastY=s.y;haveLast=true;return;}
    candidate.minX=std::min(candidate.minX,std::max(lastX,s.x));candidate.maxX=std::max(candidate.maxX,std::min(lastX,s.x));
    candidate.minY=std::min(candidate.minY,std::max(lastY,s.y));candidate.maxY=std::max(candidate.maxY,std::min(lastY,s.y));
    const int x=int(s.x)-restX,y=int(s.y)-restY,px=int(lastX)-restX,py=int(lastY)-restY;
    lastX=s.x;lastY=s.y;
    const int radius=int(std::sqrt(float(std::min(x*x+y*y,px*px+py*py))));
    auto& farthest=reach[sector(x,y)];
    if(radius>farthest)farthest=uint16_t(radius);
    reachMax=std::max(reachMax,farthest);
    const int threshold=std::max(kRimCounts,reachMax*kRimPercent/100);
    coverage=0;for(unsigned i=0;i<kSectors;++i)if(reach[i]>=threshold)coverage|=uint16_t(1u<<i);
    ready=coverage==kAllSectors&&valid(candidate);settling=ready;
    // After a full circle, the released stick's resting place is a second
    // center sample from the opposite side of its return slop.
    if(!ready||s.pressed||std::abs(x)>kSettleRadius||std::abs(y)>kSettleRadius){still.reset();progress=0;return;}
    const uint32_t held=still.sample(s.x,s.y,now);progress=std::min<uint32_t>(100,held*100/kSettleMs);
    if(held>=kSettleMs&&still.count>=12)finish(still.x(),still.y(),still.noiseX(),still.noiseY());
  }
  static Profile inset(Profile p){
    p.minX=uint16_t(p.minX+(p.centerX-p.minX)*kInsetPercent/100);p.maxX=uint16_t(p.maxX-(p.maxX-p.centerX)*kInsetPercent/100);
    p.minY=uint16_t(p.minY+(p.centerY-p.minY)*kInsetPercent/100);p.maxY=uint16_t(p.maxY-(p.maxY-p.centerY)*kInsetPercent/100);
    return p;
  }
  static uint16_t band(int spread,unsigned noise){return uint16_t(std::min<int>(kMaxBand,spread/2+int(noise)+kBandMargin));}
  void finish(uint16_t x,uint16_t y,uint16_t nx,uint16_t ny){
    // Center between the two rests; the band covers both and their noise.
    // The slight edge inset lets full scale be reached all around the gate.
    Profile both=candidate;both.centerX=uint16_t((restX+x+1)/2);both.centerY=uint16_t((restY+y+1)/2);
    both.bandX=band(std::abs(int(restX)-x),std::max(noiseX,nx));both.bandY=band(std::abs(int(restY)-y),std::max(noiseY,ny));
    Profile first=candidate;first.bandX=band(0,noiseX);first.bandY=band(0,noiseY);
    // Short-travel sticks fall back to the first rest, then to the plain range.
    for(const auto& option:{inset(both),inset(first),candidate})if(valid(option)){candidate=option;break;}
    stage=Stage::Test;restart();settling=false;
  }
  void test(Joystick::Sample s,uint32_t now){
    const int x=axisX(candidate,s.x),y=axisY(candidate,s.y);
    if(x*x+y*y>kCentered*kCentered){centered=false;progress=0;ready=false;return;}
    if(!centered){centered=true;since=now;}
    progress=std::min<uint32_t>(100,(now-since)*100/kTestMs);ready=progress==100;
  }
  void click(Joystick::Sample s){
    if(stage==Stage::Test&&ready){
      const int x=axisX(candidate,s.x),y=axisY(candidate,s.y);
      if(x*x+y*y<=kCentered*kCentered){stage=Stage::Saving;ready=false;}
    }
    else if(stage==Stage::Saved)stage=Stage::Off;
  }
};

// After boot, a released stick must read inside the performance arming window
// (PerformanceControls: under 100 calibrated counts per axis), or it can never
// bend or modulate. An off-center stick asks to be let go or recalibrated.
class BootCheck {
 public:
  enum class State : uint8_t { Watching, Prompt, Calibrate, Done };
  static constexpr int kRest=100;
  static constexpr uint32_t kRestMs=300,kOffMs=1000,kWindowMs=5000,kHoldMs=700;
  State state=State::Watching;
  bool resting() const{return rest;}
  void dismiss(){state=State::Done;}
  // While the panel is dark the prompt is unseen: a press there only wakes it.
  void unseen(){buttonReady=false;held=false;}
  void update(Joystick::Sample calibrated,uint32_t now){
    if(state==State::Calibrate||state==State::Done)return;
    if(!calibrated.valid){timing=false;buttonReady=false;held=false;return;}
    if(!started){started=true;startAt=now;}
    const bool atRest=std::abs(int(calibrated.x)-2048)<kRest&&std::abs(int(calibrated.y)-2048)<kRest;
    if(!timing||atRest!=rest){timing=true;rest=atRest;since=now;}
    if(state==State::Watching){
      if(rest&&now-since>=kRestMs)state=State::Done;
      else if(!rest&&now-since>=kOffMs){state=State::Prompt;buttonReady=!calibrated.pressed;held=false;}
      else if(now-startAt>=kWindowMs)state=State::Done;
      return;
    }
    // Letting go keeps the calibration, a click recalibrates and a hold skips.
    // A press held from before the prompt cannot answer it.
    if(!calibrated.pressed){
      if(held&&now-pressedAt<kHoldMs){state=State::Calibrate;return;}
      held=false;buttonReady=true;
    }else if(buttonReady&&!held){held=true;pressedAt=now;}
    if(held&&now-pressedAt>=kHoldMs){state=State::Done;return;}
    if(rest&&!held&&now-since>=kRestMs)state=State::Done;
  }
 private:
  bool started=false,timing=false,rest=false,buttonReady=false,held=false;
  uint32_t startAt=0,since=0,pressedAt=0;
};
}
