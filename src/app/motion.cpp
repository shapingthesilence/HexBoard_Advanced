#include "motion.h"
#include "led_power.h"
#include "../config/hardware.h"
#include "synth_output.h"
#include "motion_rock.h"
#include <cmath>
#include <algorithm>
#if defined(ARDUINO_ARCH_RP2040)
#include <Wire.h>
#include <hardware/i2c.h>
#include <hardware/timer.h>
#endif
namespace { Motion::State s; uint32_t last=0; float zeroX=0,zeroY=0; bool initialized=false;
MotionRock::Processor rocking;MotionRock::Shake shaking;int16_t heldRock=0,heldShake=0;float pair[3]={};unsigned paired=0;bool tiltDue=false;
bool pending=false;
unsigned quarters=0;
uint32_t readStarted=0;
#if defined(ARDUINO_ARCH_RP2040)
MotionRock::WakeActivity wakeActivity;
bool read(uint8_t reg,uint8_t* bytes,unsigned n){Wire.beginTransmission(s.address);Wire.write(reg);return !Wire.endTransmission(false)&&Wire.requestFrom(s.address,size_t(n))==n && ([&]{for(unsigned i=0;i<n;i++)bytes[i]=Wire.read();return true;})();}
bool write(uint8_t reg,uint8_t value){Wire.beginTransmission(s.address);Wire.write(reg);Wire.write(value);return !Wire.endTransmission();}
#endif
int16_t normalized(float angle){angle=std::clamp(angle,-45.f,45.f);if(std::abs(angle)<1.f)return 0;return int16_t(std::round(angle/45.f*32767));}
}
namespace Motion {
State state(){return s;} void zero(){zeroX=s.roll;zeroY=s.pitch;s.tiltX=s.tiltY=0;SynthOutput::motion(0,0);
#if defined(ARDUINO_ARCH_RP2040)
  wakeActivity={};
#endif
}
void begin(){
#if defined(ARDUINO_ARCH_RP2040)
  Wire.setSDA(HexBoardHardware::kPinAccelSda);Wire.setSCL(HexBoardHardware::kPinAccelScl);Wire.begin();Wire.setClock(400000);Wire.setTimeout(1,true);
  uint8_t id=0;for(uint8_t address:{0x18,0x19}){s.address=address;if(read(0x0f,&id,1)&&id==0x33){s.detected=true;break;}}
  // LIS3DH: 200 Hz XYZ, +/-2 g high-resolution, block data update. Rock
  // need the rate; tilt keeps its ~90 ms smoothing below.
  if(s.detected && (!write(0x23,0x88)||!write(0x20,0x67)))s.detected=false;
#endif
}
#if defined(ARDUINO_ARCH_RP2040)
// Tilt keeps its 100 Hz update and ~90 ms smoothing, on the mean of each sample
// pair. It runs in its own scheduler pass so no pass carries both it and the
// Rock work.
void updateTilt(){
  const uint32_t started=time_us_32();
  const float a=initialized?.10557281f:1.f;s.x+=a*(pair[0]/2-s.x);s.y+=a*(pair[1]/2-s.y);s.z+=a*(pair[2]/2-s.z);initialized=true;paired=0;pair[0]=pair[1]=pair[2]=0;
  const float g2=s.x*s.x+s.y*s.y+s.z*s.z;s.valid=g2>.25f&&g2<2.25f;
  s.roll=std::atan2(s.y,std::abs(s.z))*57.2957795f;s.pitch=std::atan2(-s.x,std::sqrt(s.y*s.y+s.z*s.z))*57.2957795f;
  // Board-facing modulation axes: X uses pitch, Y uses roll.
  s.tiltX=s.valid?normalized(s.pitch-zeroY):0;s.tiltY=s.valid?normalized(s.roll-zeroX):0;
  if(wakeActivity.tilt(s.valid,s.tiltX,s.tiltY))LedPower::idle.activity(millis());
  MotionRock::turnTilt(s.tiltX,s.tiltY,quarters);
  s.maxTiltUs=std::max(s.maxTiltUs,time_us_32()-started);SynthOutput::motion(s.tiltX,s.tiltY);
}
void clearMotion(){
  wakeActivity={};
  s.valid=false;initialized=tiltDue=false;paired=0;pair[0]=pair[1]=pair[2]=0;
  s.tiltX=s.tiltY=s.rock=s.shake=heldRock=heldShake=0;shaking.idle();
  SynthOutput::motion(0,0);
  if(!SynthOutput::benchmarkActive())SynthOutput::rock(0,0);
}
#endif
void service(){
#if defined(ARDUINO_ARCH_RP2040)
  if(!s.detected)return;
  const uint32_t now=time_us_32();
  if(rocking.expire(now)){clearMotion();++s.stale;return;}
  if(tiltDue){tiltDue=false;updateTilt();return;}
  auto* hw=i2c_get_hw(i2c0);
  if(!pending) {
    // Poll at twice the output rate; the status byte says whether the sample is new.
    if(now-last<MotionRock::kPeriodUs/2)return;
    last=now;readStarted=now;
    hw->enable=0;hw->tar=s.address;hw->enable=1;
    (void)hw->clr_tx_abrt;
    hw->data_cmd=0x27|0x80;
    for(unsigned i=0;i<7;++i)hw->data_cmd=0x100u|(i==0?0x400u:0u)|(i==6?0x200u:0u);
    pending=true;return;
  }
  const uint32_t elapsed=now-readStarted;
  const bool error=(hw->raw_intr_stat&I2C_IC_RAW_INTR_STAT_TX_ABRT_BITS)||(elapsed>1000 && hw->rxflr<7);
  if(!error && hw->rxflr<7)return;
  pending=false;s.maxReadUs=std::max(s.maxReadUs,elapsed);
  if(error){
    hw->enable=0;(void)hw->clr_tx_abrt;hw->enable=1;++s.errors;
    rocking.idle();clearMotion();return;
  }
  const uint8_t status=hw->data_cmd;
  uint8_t data[6];for(auto& byte:data)byte=hw->data_cmd;
  if(!(status&0x08))return;
  const bool overrun=status&0x80;
  if(overrun)++s.overruns;
  float v[3];for(unsigned i=0;i<3;i++)v[i]=float(int16_t(uint16_t(data[2*i])|(uint16_t(data[2*i+1])<<8)))/16000.f;++s.samples;
  for(unsigned i=0;i<3;++i)pair[i]+=v[i];
  if(++paired==2)tiltDue=true;
  const uint32_t started=time_us_32();
  const float raw2=v[0]*v[0]+v[1]*v[1]+v[2]*v[2];
  if(raw2>.25f&&raw2<4.f){rocking.sample(MotionRock::lateral(v[0],v[1],quarters),readStarted,overrun);if(overrun)shaking.idle();shaking.sample(v[2]);}else {rocking.idle();shaking.idle();heldRock=heldShake=0;}
  s.maxRockUs=std::max(s.maxRockUs,time_us_32()-started);
  s.rock=MotionRock::word(rocking.rock);s.shake=MotionRock::word(shaking.shake);
  if(wakeActivity.rock(s.rock))LedPower::idle.activity(millis());
  // Readers polling slower than the sensor still see each kick.
  if(std::abs(s.rock)>std::abs(heldRock))heldRock=s.rock;
  if(std::abs(s.shake)>std::abs(heldShake))heldShake=s.shake;
  // Expression benchmarks provide their own motion source.
  if(!SynthOutput::benchmarkActive())SynthOutput::rock(s.rock,s.shake);
#endif
}
bool busy(){return pending;}
void turn(unsigned value){
  value&=3;if(value==quarters)return;
  // The tilt held now carries over; Rock starts again on its new axis.
  MotionRock::turnTilt(s.tiltX,s.tiltY,value-quarters);quarters=value;
  rocking.idle();s.rock=heldRock=0;SynthOutput::motion(s.tiltX,s.tiltY);
  if(!SynthOutput::benchmarkActive())SynthOutput::rock(0,s.shake);
}
int16_t takeRock(bool shake){auto& held=shake?heldShake:heldRock;const int16_t now=shake?s.shake:s.rock,peak=held;held=now;return peak;}
void status(Stream& out){out.print("motion,detected=");out.print(s.detected);out.print(",valid=");out.print(s.valid);out.print(",samples=");out.print(s.samples);out.print(",errors=");out.print(s.errors);out.print(",x_g=");out.print(s.x,4);out.print(",y_g=");out.print(s.y,4);out.print(",z_g=");out.print(s.z,4);out.print(",roll_deg=");out.print(s.roll,2);out.print(",pitch_deg=");out.print(s.pitch,2);out.print(",tilt_x=");out.print(s.tiltX);out.print(",tilt_y=");out.print(s.tiltY);out.print(",rock=");out.print(s.rock);out.print(",shake=");out.print(s.shake);out.print(",overruns=");out.print(s.overruns);out.print(",stale=");out.print(s.stale);out.print(",sample_service_max_us=");out.print(s.maxReadUs);out.print(",tilt_max_us=");out.print(s.maxTiltUs);out.print(",rock_max_us=");out.println(s.maxRockUs);
  out.print("motion_rock,peak_deg_s=");out.print(rocking.peakDegS,1);out.print(",dead_deg_s=");out.print(MotionRock::kDeadDegS,1);out.print(",full_deg_s=");out.println(MotionRock::kFullDegS,1);
  out.print("motion_shake,peak_g=");out.print(shaking.peakG,3);out.print(",dead_g=");out.print(MotionRock::kShakeDeadG,3);out.print(",full_g=");out.println(MotionRock::kShakeFullG,3);}
}
