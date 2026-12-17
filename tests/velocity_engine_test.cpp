#include <cassert>
#include <iostream>
#include "../src/scanner/velocity_engine.h"
int main(){
  VelocityEngineState dirty;
  dirty.phase=VelocityEngineState::Down;
  for(unsigned i=0;i<4;++i){dirty.history[i]=123;dirty.times[i]=456;}
  dirty.count=4;dirty.peak=99;dirty.start_us=1;dirty.maximum_speed=2;
  dirty.pulse_start=3;dirty.release_start=4;dirty.samples=5;dirty.releasing=true;
  dirty.reset();
  assert(dirty.phase==VelocityEngineState::AwaitRelease && !dirty.count && !dirty.peak);
  assert(!dirty.start_us && !dirty.maximum_speed && !dirty.pulse_start && !dirty.release_start);
  assert(!dirty.samples && !dirty.releasing);
  for(unsigned i=0;i<4;++i)assert(!dirty.history[i]&&!dirty.times[i]);
  VelocityEngineResult empty;
  assert(!empty.on&&!empty.off&&!empty.measurement&&!empty.duration_us&&!empty.start_us&&!empty.end_us);
  VelocityEngineConfig c;assert(validVelocityEngine(c));
  assert(mapEngineMagnitude(50,0,100,0,1,127)==64);
  assert(mapEngineMagnitude(50,0,100,8,1,127)==32);
  for(unsigned model=1;model<=4;++model){
    c.kind=static_cast<VelocityEngine>(model);VelocityEngineState s;
    assert(!s.step(6000,1000,1000,5000,500,c).on); // Held at boot: no trigger.
    assert(!s.step(7000,2000,1000,5000,500,c).on);
    s.step(0,3000,1000,5000,500,c);assert(s.phase==VelocityEngineState::Idle);
  }
  c.kind=VelocityEngine::Fixed;VelocityEngineState s;
  s.step(0,1000,1000,5000,500,c);
  auto r=s.step(6000,2000,1000,5000,500,c);assert(r.on&&r.measurement==64);
  assert(!s.step(6000,3000,1000,5000,500,c).on);
  r=s.step(0,4000,1000,5000,500,c);assert(r.off&&r.duration_us>0);
  c.kind=VelocityEngine::Expressive;s={};s.step(0,1000,1000,5000,500,c);
  assert(!s.step(2000,2000,1000,5000,500,c).on);
  r=s.step(6000,3000,1000,5000,500,c);assert(r.on&&r.measurement==4000&&r.end_us==2750);
  c.kind=VelocityEngine::Distance;c.window=2;s={};s.step(0,1000,1000,5000,500,c);
  assert(!s.step(1500,2000,1000,5000,500,c).on);
  r=s.step(3000,3500,1000,5000,500,c);assert(r.on&&r.measurement==2000);
  s={};s.step(0,1000,1000,5000,500,c);s.step(2000,2000,1000,5000,500,c);
  assert(!s.step(1500,3000,1000,5000,500,c).on);assert(s.phase==VelocityEngineState::AwaitRelease);
  c.kind=VelocityEngine::Gesture;c.gesture_drop=1000;c.pulse_us=5000;s={};
  s.step(0,0xfffff000u,1000,5000,500,c);s.step(6000,0xfffff100u,1000,5000,500,c);
  r=s.step(4800,0xfffff200u,1000,5000,500,c);assert(r.on&&r.measurement==6000);
  assert(!s.step(0,0xfffff300u,1000,5000,500,c).off);
  r=s.step(0,0x1000u,1000,5000,500,c);assert(r.off&&!r.on);
  assert(!s.step(6000,0x2000u,1000,5000,500,c).on); // Refractory until a fresh rest sample.
  s.step(0,0x3000u,1000,5000,500,c);assert(s.phase==VelocityEngineState::Idle);
  c.kind=VelocityEngine::Expressive;s={};s.step(0,0xfffff000u,1000,5000,500,c);
  r=s.step(6000,0x1000u,1000,5000,500,c);assert(r.on&&r.measurement>0);
  // A timestamp reversal must release an active note rather than leave it stuck.
  r=s.step(6000,0u,1000,5000,500,c);assert(r.off&&s.phase==VelocityEngineState::AwaitRelease);
  c.window=0;assert(!validVelocityEngine(c));c.window=4;c.hard_speed=c.soft_speed;assert(!validVelocityEngine(c));
  std::cout<<"Velocity engines: timing, windows, reversal, gesture gates, rollover, and held-note recovery passed\n";
}
