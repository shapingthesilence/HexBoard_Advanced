#pragma once
#include <stdint.h>
namespace BatteryStatus {
constexpr uint32_t kUnknown=255,kChargeKnown=256,kCharging=512;
constexpr uint32_t kVolumeKnown=32768,kVolumeMask=31u<<10,kVolumeSerialMask=255u<<16;
constexpr uint32_t kMuted=1u<<24;
// A fresh gauge reading at or below kEmptyMv. Provisional: it sits above the
// BQ29700 2.8 V undervoltage trip with margin for load sag through the pack.
constexpr uint32_t kEmpty=1u<<25;
// Audio confirmed 0% or low voltage across five seconds of gauge polls.
constexpr uint32_t kDepleted=1u<<26;
// The live output route is headphones (set) or speaker (clear).
constexpr uint32_t kHeadphones=1u<<27;
// No battery in the holder: the gauge is silent, or only the charger powers it.
constexpr uint32_t kAbsent=1u<<28;
constexpr uint16_t kEmptyMv=3100;
// MAX17048 CRATE travels beside the word: signed, 0.208 %/hr per LSB, positive
// while charging. INT16_MIN means no fresh gauge reading.
constexpr int16_t kRateUnknown=-32768;
constexpr int rateTenthsPerHour(int16_t raw){return int(raw)*208/100;}
constexpr bool valid(uint32_t word){return !(word&~0x1fffffffu)&&((word&255)<=100||(word&255)==kUnknown)&&(!(word&kCharging)||(word&kChargeKnown))&&
 (!(word&(kEmpty|kDepleted))||(word&255)<=100)&&(!(word&kAbsent)||(word&255)==kUnknown)&&
 ((word&kVolumeKnown)?((word>>10)&31)<=16:!(word&(kVolumeMask|kVolumeSerialMask|kMuted|kHeadphones)));}
constexpr uint32_t encode(unsigned percent,bool known,bool charging,bool empty=false){
 return (percent<=100?percent:kUnknown)|(known?kChargeKnown:0)|(known&&charging?kCharging:0)|(percent<=100&&empty?kEmpty:0);
}
// Keep both existing SPI frame sizes: the upper cached telemetry bits carry the
// rocker step and an activity serial, including presses at the volume limits.
constexpr uint32_t withVolume(uint32_t battery,unsigned step,unsigned serial,bool muted=false,bool headphones=false){return (battery&(1023u|kEmpty|kDepleted|kAbsent))|(step<<10)|kVolumeKnown|((serial&255)<<16)|(muted?kMuted:0)|(headphones?kHeadphones:0);}
struct Snapshot {int16_t percent=-1;bool chargeKnown=false,charging=false;int8_t volumeStep=-1;uint8_t volumeSerial=0;bool muted=false,depleted=false;int16_t rate=kRateUnknown;bool headphones=false,absent=false;};
struct Cache {
 uint32_t word=kUnknown,received=0;bool have=false;int16_t rate=kRateUnknown;
 void accept(uint32_t value,uint32_t now,int16_t crate=kRateUnknown){
  if(valid(value)){word=value;received=now;have=true;rate=(value&255)<=100?crate:kRateUnknown;}
 }
 Snapshot sample(uint32_t now)const{
  if(!have||now-received>=5000)return {};
  return {int16_t((word&255)<=100?int(word&255):-1),bool(word&kChargeKnown),bool(word&kCharging),int8_t(word&kVolumeKnown?((word>>10)&31):-1),uint8_t(word>>16),bool(word&kMuted),bool(word&kDepleted),rate,bool(word&kHeadphones),bool(word&kAbsent)};
 }
};
inline Cache cache;
}
