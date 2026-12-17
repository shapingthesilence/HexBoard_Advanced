#pragma once
#include <stdint.h>
#include "../update/power_budget.h"
namespace LedPower {
constexpr unsigned kBatteryLedMa=PowerBudget::kBatteryLoadMa-PowerBudget::kSystemReserveMa;
// A new board starts at half brightness; a saved setting always wins.
constexpr uint8_t kDefaultBrightness=128;
// Auto-sleep choices, shortest first. The last choice never sleeps.
constexpr uint8_t kSleepMinutes[]={1,2,5,10,15,30,60,0};
constexpr unsigned kSleepChoices=sizeof(kSleepMinutes),kDefaultSleepChoice=2,kSleepOff=kSleepChoices-1;
constexpr uint32_t sleepMs(unsigned choice){return choice<kSleepChoices?uint32_t(kSleepMinutes[choice])*60u*1000u:0;}
constexpr uint32_t kIdleTimeoutMs = sleepMs(kDefaultSleepChoice);
static_assert(kIdleTimeoutMs==5u*60u*1000u,"Five-minute default sleep");

// Core 0 records meaningful input independently of the user's power setting.
// Sleep turns the LED rail off on USB; on battery, PowerControl powers off.
class IdleTimeout {
 public:
  void activity(uint32_t now) { lastActivity_ = now; asleep_ = false; }
  unsigned choice() const { return choice_; }
  uint32_t timeoutMs() const { return sleepMs(choice_); }
  bool enabled() const { return timeoutMs() != 0; }
  // A new timeout counts from now, so shortening it cannot sleep at once.
  bool setChoice(unsigned choice, uint32_t now) {
    if (choice >= kSleepChoices) return false;
    choice_ = uint8_t(choice); activity(now); return true;
  }
  uint32_t elapsedMs(uint32_t now) const { return asleep_ ? timeoutMs() : now - lastActivity_; }
  bool due(uint32_t now) const {
    return enabled() && !asleep_ && elapsedMs(now) >= timeoutMs();
  }
  // Idle for the whole timeout, whether or not the LED rail has slept yet.
  bool expired(uint32_t now) const { return enabled() && (asleep_ || elapsedMs(now) >= timeoutMs()); }
  void sleep() { asleep_ = true; }
  bool asleep() const { return asleep_; }
  bool requested(bool enabled) const { return enabled && !asleep_; }

 private:
  uint32_t lastActivity_ = 0;
  uint8_t choice_ = kDefaultSleepChoice;
  bool asleep_ = false;
};
inline IdleTimeout idle;

constexpr unsigned sourceMa(bool out1,bool out2){return out1?(out2?0:500):(out2?1500:3000);}
// The current detector reads H/H when no USB source is attached.
constexpr bool battery(bool out1,bool out2){return out1&&out2;}
constexpr unsigned ledAvailableMa(unsigned source){
  return source?PowerBudget::standbyInputMa(source):kBatteryLedMa;
}
// Lit LEDs leave the charger its minimum grant when the source can carry both.
// Default-current USB cannot, so its LEDs keep priority.
constexpr unsigned ledCeilingMa(unsigned source,unsigned pixels){
  const unsigned supply=ledAvailableMa(source),floor=PowerBudget::kMinChargeInputMa;
  return source&&supply>floor+PowerBudget::ledIdleMa(pixels)?supply-floor:supply;
}
// Brightness reserves the rail's idle draw plus one full-scale channel per
// pixel at that brightness: a saturated primary on every key. Layouts at
// rest and animation peaks fit, so the limiter engages only for dense mixed
// or white content. Content, color and animation never change the reservation.
constexpr unsigned brightnessBudgetMa(unsigned source,uint8_t brightness,unsigned pixels){
  const unsigned want=PowerBudget::ledIdleMa(pixels)+
      (pixels*PowerBudget::kLedChannelMa*brightness+254)/255;
  const unsigned ceiling=ledCeilingMa(source,pixels);
  return want<ceiling?want:ceiling;
}
// Accept less electrical headroom immediately. A higher allowance needs a
// stable advertisement, including the two detector pins crossing through H/H.
class SourceLimit {
 public:
  static constexpr uint32_t kRiseMs=80;
  unsigned accept(unsigned raw,uint32_t now){
    if(!known_||ledAvailableMa(raw)<=ledAvailableMa(source_)){
      source_=candidate_=raw;known_=true;
    }else if(raw!=candidate_){
      candidate_=raw;since_=now;
    }else if(now-since_>=kRiseMs)source_=raw;
    return source_;
  }
  unsigned current()const{return known_?source_:0;}
 private:
  unsigned source_=0,candidate_=0;
  uint32_t since_=0;
  bool known_=false;
};
struct Reservation {
 unsigned ma=0;uint32_t until=0;bool valid=false;
 unsigned current(uint32_t now){if(valid&&int32_t(now-until)>=0)valid=false;return valid?ma:0;}
 void grant(unsigned amount,uint32_t now,unsigned duration){
  const unsigned old=current(now);if(amount>=old){ma=amount;until=now+duration;valid=amount!=0;}
 }
 void clear(){valid=false;ma=0;}
};
inline Reservation manual,automatic;
inline unsigned publishAutomatic(unsigned desiredMa,uint32_t now){
  // Revoke before issuing a smaller grant. Hold the old reservation through
  // the final in-flight request and the audio MCU's independent one-second lease.
  if(!desiredMa||desiredMa<automatic.current(now))return 0;
  automatic.grant(desiredMa,now,1200);
  return desiredMa;
}
struct Budget {
 unsigned source=0,reserved=0,available=0;
 unsigned update(unsigned acceptedSource,uint32_t now){
  source=acceptedSource;const unsigned a=automatic.current(now),m=manual.current(now);reserved=a>m?a:m;
  const unsigned supply=ledAvailableMa(source);
  if(!source)return available=supply;
  return available=supply>reserved?supply-reserved:0;
 }
};
}
