#pragma once
#include <stdint.h>
namespace AutomaticCharge {
// Tagged USB input-current budgets coexist with the old fixed modes.
constexpr unsigned kGrantTag=4096;
constexpr unsigned kStepMa=5;
constexpr bool valid(unsigned value){return value<=3||(value>kGrantTag&&value<=kGrantTag+3000);}
constexpr unsigned encode(unsigned inputMa){return inputMa?kGrantTag+inputMa:0;}
constexpr unsigned inputMa(unsigned value){
 return value>kGrantTag?value-kGrantTag:value==1?650:value==2?1000:value==3?2500:0;
}
// Main grants a short source/load budget; audio independently enforces pack limits.
struct Policy {
 uint16_t grant=0;uint32_t received=0;
 void accept(unsigned value,uint32_t now){if(valid(value)){grant=value;received=now;}}
 unsigned budget(uint32_t now)const{return now-received<1000?grant:0;}
 unsigned target(uint32_t now,bool gaugeValid,uint16_t mv)const{
  // The BQ25302 terminates and restarts charging using pack voltage and current.
  return gaugeValid&&mv>=2800&&mv<=4250?budget(now):0;
 }
};
// Core-0 main authorization, copied into stopped Inputs and live control frames.
inline uint16_t requestedGrant=0;
inline bool liveGrantSupported=false;
}
