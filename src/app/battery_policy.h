#pragma once
#include <stdint.h>
#include <string.h>
#include "led_power.h"

// Pure core-0 power policy: the Power page settings, the charge limit, the
// low-battery warning, power saver and depleted-cell shutdown.
// No GPIO, storage, display or LED work; PowerControl applies each
// decision.
namespace BatteryPolicy {
// Charge limits, lowest first. 100% leaves termination to the BQ25302.
constexpr uint8_t kChargeLimits[]={80,85,90,95,100};
constexpr unsigned kChargeLimitChoices=sizeof(kChargeLimits),kFullCharge=kChargeLimitChoices-1;
// Power saver levels; the first choice turns it off.
constexpr uint8_t kSaverLevels[]={0,5,10,15,20,25,30};
constexpr unsigned kSaverChoices=sizeof(kSaverLevels),kDefaultSaver=1;
static_assert(kChargeLimits[kFullCharge]==100&&kSaverLevels[kDefaultSaver]==5,"Defaults");
constexpr unsigned kResumePct=3;  // A capped charge restarts this far below the limit.
constexpr unsigned kRearmPct=3;   // Warning and saver end this far above their level.
// The warning card comes this far above the saver, or at 10% with saver Off.
constexpr unsigned kWarnAbovePct=10,kWarnWithoutSaverPct=10;
constexpr unsigned warningPct(unsigned saverPct){return saverPct?saverPct+kWarnAbovePct:kWarnWithoutSaverPct;}
constexpr uint32_t kCapHoldMs=10000;  // A capped charge outlasts gauge dropouts this long.
constexpr uint32_t kSaverFadeMs=1500; // Lights fade to black, then their rail switches off.
// Depleted cell: lights and sound fade while the OLED explains; the OLED then
// collapses to black (MenuDisplay::kCollapse*) and the board powers off.
constexpr uint32_t kShutdownFadeMs=1500,kShutdownMs=4000;
// Power button off and battery auto sleep: the LED iris closes and audio fades
// while (on battery) the OLED collapses; standby follows at kPowerOffMs, holding
// battery power until then. Power on opens the iris.
constexpr uint32_t kPowerOffLedMs=900,kPowerOffAudioMs=600,kPowerOffMs=1500,kPowerOnLedMs=700;

// Power page time estimate from the gauge's rate (0.1 %/hr). -1 when the rate
// is under 0.5 %/hr or heads away from the target; capped at 99 h 59 m.
constexpr int kMinRateTenths=5,kMaxEstimateMinutes=99*60+59;
constexpr int minutesToReach(int percent,int targetPct,int rateTenths){
  return (rateTenths>=kMinRateTenths&&targetPct>percent)||(rateTenths<=-kMinRateTenths&&targetPct<percent)
    ?((targetPct-percent)*600/rateTenths<kMaxEstimateMinutes?(targetPct-percent)*600/rateTenths:kMaxEstimateMinutes):-1;
}
static_assert(minutesToReach(50,80,150)==120&&minutesToReach(50,0,-100)==300&&minutesToReach(50,80,4)==-1&&
              minutesToReach(80,80,150)==-1&&minutesToReach(50,80,-100)==-1&&minutesToReach(0,100,5)==kMaxEstimateMinutes,"Estimates");

struct Settings {
  uint8_t sleep=LedPower::kDefaultSleepChoice,chargeLimit=kFullCharge,saver=kDefaultSaver; // Choice indices.
  bool valid()const{return sleep<LedPower::kSleepChoices&&chargeLimit<kChargeLimitChoices&&saver<kSaverChoices;}
  unsigned chargeLimitPct()const{return kChargeLimits[chargeLimit<kChargeLimitChoices?chargeLimit:kFullCharge];}
  unsigned saverPct()const{return kSaverLevels[saver<kSaverChoices?saver:kDefaultSaver];}
  bool operator==(const Settings& o)const{return sleep==o.sleep&&chargeLimit==o.chargeLimit&&saver==o.saver;}
  bool operator!=(const Settings& o)const{return !(*this==o);}
};

// A reached limit withholds the charge grant until the gauge falls kResumePct.
// Brief unknown readings keep the decision, so a gauge dropout cannot restart
// charging above the limit; a long one releases it for battery recovery.
class ChargeCap {
 public:
  bool update(int percent,unsigned limitPct,uint32_t now){
    if(limitPct>=100)capped_=false;
    else if(percent>=0){
      seen_=now;
      if(percent>=int(limitPct))capped_=true;
      else if(percent+int(kResumePct)<=int(limitPct))capped_=false;
    }else if(now-seen_>=kCapHoldMs)capped_=false; // Removed cell: allow a recovery wake.
    return capped_;
  }
  bool capped()const{return capped_;}
 private:
  bool capped_=false;
  uint32_t seen_=0;
};

enum class Event : uint8_t { None, Warning, Saver, SaverEnd, Depleted };
// One fresh telemetry sample: percent is -1 when unknown.
struct Reading { int percent=-1; bool depleted=false; };

// `battery` is true only while the board runs from its cell. The warning and
// the saver each fire once per discharge, so turning the lights back on is
// respected until USB returns, the level is raised past the cell, or saver is
// set Off. Unknown readings never count as low or empty.
class Monitor {
 public:
  Event update(bool battery,Reading r,unsigned saverPct){
    if(!battery){warned_=false;return endSaver();}
    if(r.depleted)return Event::Depleted;
    if(!saverPct&&saving_)return endSaver();
    if(r.percent<0)return Event::None;
    const unsigned warn=warningPct(saverPct);
    if(warned_&&r.percent>=int(warn+kRearmPct))warned_=false;
    if(saverPct){
      if(!saving_&&r.percent<=int(saverPct)){saving_=warned_=true;return Event::Saver;}
      if(saving_&&r.percent>=int(saverPct+kRearmPct))return endSaver();
    }
    if(!warned_&&!saving_&&r.percent<=int(warn)){warned_=true;return Event::Warning;}
    return Event::None;
  }
  bool saving()const{return saving_;}
  bool warned()const{return warned_;}
  void reset(){saving_=warned_=false;}
 private:
  Event endSaver(){if(!saving_)return Event::None;saving_=false;return Event::SaverEnd;}
  bool saving_=false,warned_=false;
};

// USB carries the board, so the cell should hold still or fill. Losing charge
// quickly there means a short, a leak or a failing cell. The gauge also reads
// falling for a while after charging stops or slows as the cell's voltage
// settles, so a warning needs a settled supply, a sustained rate and a real
// loss of charge. While charging, any clear loss is wrong.
// Once found, charging stays off until USB is unplugged: with the charger off
// the drain may stop, and charging again would feed the same short.
constexpr int kDrainIdleTenths=50,kDrainChargingTenths=20; // 0.1 %/hr.
constexpr int kDrainLossPct=2;
constexpr uint32_t kDrainSettleMs=300000,kDrainMinMs=60000;
constexpr uint32_t kDrainUnknownMs=10000;   // A longer gauge gap may be a battery swap.
constexpr uint32_t kDrainRemindMs=600000;   // The card returns this often until then.
class DrainWatch {
 public:
  // True when the card should show: at onset, then at each reminder.
  // `grant` is the charge budget; a smaller one lowers the charge current.
  bool update(bool usb,int percent,bool rateKnown,int rateTenths,bool charging,unsigned grant,uint32_t now){
    if(!usb){reset();return false;}
    if(active_){
      if(now-remindAt_<kDrainRemindMs)return false;
      remindAt_=now;return true;
    }
    if(!started_){started_=true;settleAt_=seenAt_=now;charging_=charging;grant_=grant;}
    if((charging_&&!charging)||grant<grant_){settleAt_=now;falling_=false;}
    charging_=charging;grant_=grant;
    if(percent<0){
      if(now-seenAt_>=kDrainUnknownMs){falling_=false;settleAt_=now;}
      return false;
    }
    seenAt_=now;
    if(!rateKnown)return false;
    const int limit=charging?kDrainChargingTenths:kDrainIdleTenths;
    if(now-settleAt_<kDrainSettleMs)return false;
    if(!falling_){
      if(rateTenths<=-limit){falling_=true;fallAt_=now;fallPercent_=percent;}
      return false;
    }
    if(rateTenths>-limit/2){falling_=false;return false;}
    if(now-fallAt_<kDrainMinMs||fallPercent_-percent<kDrainLossPct)return false;
    active_=true;remindAt_=now;
    return true;
  }
  bool active()const{return active_;}
  void reset(){*this=DrainWatch{};}
 private:
  bool started_=false,charging_=false,falling_=false,active_=false;
  int fallPercent_=0;
  unsigned grant_=0;
  uint32_t settleAt_=0,seenAt_=0,fallAt_=0,remindAt_=0;
};

// Legacy sixteen-byte `/power.bin` record (HBP1).
struct Record {
  uint32_t magic=0x31504248;
  uint8_t sleep=LedPower::kDefaultSleepChoice,chargeLimit=kFullCharge,saver=kDefaultSaver,reserved=0;
  uint32_t spare=0,crc=0;
};
static_assert(sizeof(Record)==16,"Power settings storage layout");
inline uint32_t checksum(const Record& r){
  uint32_t crc=~0u;const auto* bytes=reinterpret_cast<const uint8_t*>(&r);
  for(unsigned i=0;i<12;++i){crc^=bytes[i];for(unsigned b=0;b<8;++b)crc=(crc>>1)^((crc&1)?0xedb88320u:0);}
  return ~crc;
}
inline Record record(const Settings& s){Record r;r.sleep=s.sleep;r.chargeLimit=s.chargeLimit;r.saver=s.saver;r.crc=checksum(r);return r;}
inline bool decode(const Record& r,Settings& out){
  const Settings s{r.sleep,r.chargeLimit,r.saver};
  if(r.magic!=Record{}.magic||r.reserved||r.spare||!s.valid()||r.crc!=checksum(r))return false;
  out=s;return true;
}
}  // namespace BatteryPolicy
