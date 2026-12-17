#pragma once
#include <stdint.h>

// Detector measurements are independent of response mapping and output transport.
enum class VelocityEngine : uint8_t { Threshold=0, Expressive=1, Distance=2, Gesture=3, Fixed=4 };
struct VelocityEngineConfig {
  VelocityEngine kind = VelocityEngine::Threshold;
  uint8_t window = 3;
  uint8_t fixed_velocity = 64;
  uint8_t curve = 0;
  uint32_t soft_speed = 500;   // travel16 per millisecond
  uint32_t hard_speed = 8000;
  uint16_t soft_distance = 328;
  uint16_t hard_distance = 16384;
  uint16_t soft_peak = 1638;
  uint16_t hard_peak = 49151;
  uint16_t gesture_drop = 3277;
  uint32_t pulse_us = 30000;
};
// Players choose Threshold Strike or Fixed Velocity. The other detectors stay in
// the scanner but are not offered: a sound, profile or command naming one gets
// Threshold Strike.
inline VelocityEngine offeredVelocityEngine(VelocityEngine kind) {
  return kind == VelocityEngine::Fixed ? VelocityEngine::Fixed : VelocityEngine::Threshold;
}
inline bool validVelocityEngine(const VelocityEngineConfig& c) {
  return static_cast<unsigned>(c.kind)<=4 && c.window>=1 && c.window<=4 &&
    c.fixed_velocity>=1 && c.fixed_velocity<=127 && c.curve<=8 &&
    c.soft_speed>=1 && c.hard_speed>c.soft_speed && c.hard_speed<=65535000u &&
    c.hard_distance>c.soft_distance && c.hard_peak>c.soft_peak && c.gesture_drop>=164 &&
    c.pulse_us>=5000 && c.pulse_us<=500000;
}
inline bool equalVelocityEngine(const VelocityEngineConfig& a,const VelocityEngineConfig& b) {
  return a.kind==b.kind && a.window==b.window && a.fixed_velocity==b.fixed_velocity && a.curve==b.curve &&
    a.soft_speed==b.soft_speed && a.hard_speed==b.hard_speed && a.soft_distance==b.soft_distance &&
    a.hard_distance==b.hard_distance && a.soft_peak==b.soft_peak && a.hard_peak==b.hard_peak &&
    a.gesture_drop==b.gesture_drop && a.pulse_us==b.pulse_us;
}
inline __attribute__((always_inline)) uint8_t mapEngineMagnitude(uint32_t value,uint32_t soft,uint32_t hard,
    uint8_t curve,uint8_t minimum,uint8_t maximum) {
  if(value<=soft)return minimum;
  if(value>=hard)return maximum;
  const uint32_t x=static_cast<uint64_t>(value-soft)*65535u/(hard-soft);
  const uint32_t squared=(x*x+32767u)/65535u;
  const uint32_t shaped=((8u-curve)*x+curve*squared+4u)/8u;
  return minimum+(shaped*(maximum-minimum)+32767u)/65535u;
}
struct VelocityEngineResult {
  bool on,off;
  uint32_t measurement,duration_us,start_us,end_us;
  inline __attribute__((always_inline)) VelocityEngineResult() {
    // Volatile stores prevent aggregate initialization becoming a flash libc
    // call when this constructor is inlined into the RAM scanner.
    volatile auto& out = *this;
    out.on=false;out.off=false;out.measurement=0;
    out.duration_us=0;out.start_us=0;out.end_us=0;
  }
};
struct VelocityEngineState {
  enum Phase : uint8_t { AwaitRelease,Idle,Armed,Down,Pulse };
  Phase phase=AwaitRelease;
  uint16_t history[4]={}; uint32_t times[4]={}; uint8_t count=0;
  uint16_t peak=0; uint32_t start_us=0,maximum_speed=0,pulse_start=0,release_start=0;
  uint8_t samples=0; bool releasing=false;

  inline __attribute__((always_inline)) void reset() {
    volatile auto& out = *this;
    out.phase=AwaitRelease;
    for(uint8_t i=0;i<4;++i){out.history[i]=0;out.times[i]=0;}
    out.count=0;out.peak=0;out.start_us=0;out.maximum_speed=0;
    out.pulse_start=0;out.release_start=0;out.samples=0;out.releasing=false;
  }

  inline __attribute__((always_inline)) void remember(uint16_t travel,uint32_t time) {
    for(uint8_t i=3;i>0;--i){history[i]=history[i-1];times[i]=times[i-1];}
    history[0]=travel;times[0]=time;if(count<4)++count;
  }
  // Fixed velocity needs only the preceding sample for crossing/release timing.
  // Other engines retain their complete four-sample measurement history.
  inline __attribute__((always_inline)) void rememberFixed(uint16_t travel,uint32_t time) {
    history[0]=travel;times[0]=time;count=1;
  }

  inline __attribute__((always_inline)) uint32_t crossing(uint16_t from,uint16_t to,uint32_t t0,uint32_t t1,uint16_t level) {
    const uint32_t span=from>to?from-to:to-from,part=from>level?from-level:level-from;
    return span?t0+static_cast<uint64_t>(t1-t0)*part/span:t1;
  }
  inline __attribute__((always_inline)) VelocityEngineResult step(uint16_t travel,uint32_t time,
      uint16_t arm,uint16_t trigger,uint16_t release,const VelocityEngineConfig& c) {
    VelocityEngineResult result;result.end_us=time;
    if(!count){if(travel<=release)phase=Idle;if(c.kind==VelocityEngine::Fixed)rememberFixed(travel,time);else remember(travel,time);return result;}
    if(static_cast<int32_t>(time-times[0])<=0){
      result.off=phase==Down||phase==Pulse;reset();if(c.kind==VelocityEngine::Fixed)rememberFixed(travel,time);else remember(travel,time);return result;
    }
    const uint16_t previous=history[0];const uint32_t previous_time=times[0];
    if(phase==Pulse){
      if(time-pulse_start>=c.pulse_us){result.off=true;phase=AwaitRelease;}
    } else if(phase==AwaitRelease){if(travel<=release)phase=Idle;
    } else if(phase==Down){
      if(travel>=trigger)releasing=false;
      if(previous>=trigger&&travel<trigger){release_start=crossing(previous,travel,previous_time,time,trigger);releasing=true;}
      if(travel<=release){
        result.off=true;result.end_us=previous>release?crossing(previous,travel,previous_time,time,release):time;
        if(releasing){result.start_us=release_start;result.duration_us=result.end_us-release_start;}
        releasing=false;phase=Idle;
      }
    } else {
      const uint16_t threshold=c.kind==VelocityEngine::Fixed?trigger:arm;
      if(phase==Idle&&previous<threshold&&travel>=threshold){
        start_us=crossing(previous,travel,previous_time,time,threshold);maximum_speed=0;peak=travel;samples=0;phase=Armed;
      }
      if(phase==Armed){
        if(travel>peak)peak=travel;
        if(c.kind==VelocityEngine::Gesture){
          if(peak>=trigger&&peak-travel>=c.gesture_drop){result.on=true;result.measurement=peak;phase=Pulse;pulse_start=time;}
          else if(travel<=release)phase=Idle;
        } else if(travel<=release || (c.kind==VelocityEngine::Distance && previous>travel+164u)) {
          phase=AwaitRelease;
        } else if(c.kind==VelocityEngine::Fixed){result.on=true;result.measurement=c.fixed_velocity;phase=Down;
        } else if(c.kind==VelocityEngine::Distance){
          ++samples;
          if(samples>=c.window){
            if(travel>=arm+164u){result.on=true;result.measurement=travel-arm;phase=Down;}
            else phase=AwaitRelease;
          }
        } else if(c.kind==VelocityEngine::Expressive){
          // Clip the final segment at trigger so post-trigger travel cannot inflate velocity.
          const uint16_t position=travel>=trigger?trigger:travel;
          const uint32_t end=previous<trigger&&travel>=trigger?crossing(previous,travel,previous_time,time,trigger):time;
          for(uint8_t i=0;i<count&&i<c.window;++i){
            const uint32_t dt=end-times[i];
            if(position>history[i]&&dt&&static_cast<int32_t>(dt)>0){
              const uint32_t speed=static_cast<uint32_t>(position-history[i])*1000u/dt;
              if(speed>maximum_speed)maximum_speed=speed;
            }
          }
          if(travel>=trigger){result.on=true;result.measurement=maximum_speed;phase=Down;result.end_us=end;}
        }
        if(result.on){result.start_us=start_us;result.duration_us=result.end_us-start_us;releasing=false;}
      }
    }
    if(c.kind==VelocityEngine::Fixed)rememberFixed(travel,time);else remember(travel,time);return result;
  }
};
