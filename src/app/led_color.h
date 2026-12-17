#pragma once
#include <pico.h>
#include <stdint.h>
#include "../update/power_budget.h"
namespace LedColorMath {
struct Rgb16 {
  uint16_t r=0,g=0,b=0;
  constexpr Rgb16(uint32_t rgb=0):r(((rgb>>16)&255)*257),g(((rgb>>8)&255)*257),b((rgb&255)*257){}
  constexpr Rgb16(uint16_t red,uint16_t green,uint16_t blue):r(red),g(green),b(blue){}
  constexpr bool operator==(Rgb16 v)const{return r==v.r&&g==v.g&&b==v.b;}
  constexpr bool operator!=(Rgb16 v)const{return !(*this==v);}
};
inline uint16_t __not_in_flash_func(gammaChannel16)(uint16_t value) {
  static uint16_t gammaTable[257] = {
    0, 0, 0, 1, 1, 2, 4, 6, 8, 11, 14, 18, 23, 28, 34, 41,
    49, 57, 66, 76, 87, 98, 111, 125, 139, 155, 171, 189, 208, 228, 249, 271,
    294, 319, 344, 371, 399, 429, 460, 492, 525, 560, 596, 634, 673, 714, 755, 799,
    844, 890, 938, 988, 1039, 1092, 1146, 1202, 1260, 1319, 1380, 1443, 1507, 1574, 1642, 1711,
    1783, 1856, 1931, 2008, 2087, 2168, 2251, 2335, 2422, 2510, 2600, 2693, 2787, 2884, 2982, 3082,
    3185, 3289, 3396, 3505, 3616, 3729, 3844, 3961, 4080, 4202, 4326, 4452, 4580, 4711, 4844, 4979,
    5116, 5256, 5398, 5542, 5689, 5838, 5990, 6144, 6300, 6459, 6620, 6783, 6949, 7118, 7289, 7463,
    7639, 7817, 7998, 8182, 8368, 8557, 8749, 8943, 9139, 9339, 9541, 9745, 9953, 10163, 10376, 10591,
    10809, 11030, 11254, 11480, 11710, 11942, 12176, 12414, 12655, 12898, 13144, 13393, 13645, 13900, 14158, 14419,
    14682, 14949, 15218, 15491, 15766, 16045, 16326, 16611, 16898, 17189, 17482, 17779, 18079, 18382, 18688, 18997,
    19309, 19624, 19943, 20265, 20589, 20917, 21249, 21583, 21921, 22262, 22606, 22953, 23304, 23658, 24015, 24375,
    24739, 25106, 25477, 25850, 26228, 26608, 26992, 27379, 27770, 28164, 28562, 28963, 29367, 29775, 30186, 30601,
    31019, 31441, 31866, 32295, 32728, 33164, 33603, 34046, 34493, 34943, 35397, 35854, 36315, 36780, 37248, 37720,
    38196, 38675, 39158, 39645, 40135, 40629, 41127, 41628, 42134, 42643, 43156, 43672, 44192, 44717, 45245, 45776,
    46312, 46852, 47395, 47942, 48493, 49048, 49607, 50170, 50736, 51307, 51881, 52460, 53042, 53628, 54219, 54813,
    55411, 56014, 56620, 57230, 57845, 58463, 59085, 59712, 60343, 60977, 61616, 62259, 62906, 63557, 64212, 64871,
    65535
  };

  if (value == 65535) return 65535;
  uint32_t position = static_cast<uint32_t>(value) * 256;
  unsigned index = position / 65535;
  uint32_t fraction = position % 65535;
  return gammaTable[index] +
         (static_cast<uint32_t>(gammaTable[index + 1] - gammaTable[index]) * fraction + 32767) / 65535;
}

inline uint16_t brightness(uint16_t channel,uint8_t level){return (uint32_t(channel)*level+127)/255;}
inline Rgb16 drive(Rgb16 c,uint8_t level){return {brightness(gammaChannel16(c.r),level),brightness(gammaChannel16(c.g),level),brightness(gammaChannel16(c.b),level)};}
// Fixed-point HSV: source is hue in tenths of degrees, S/V in bytes. RGB
// stays at 16 bits through brightness, gamma and the shared current scale.
inline Rgb16 __not_in_flash_func(hsv)(uint16_t hue,uint8_t saturation,uint8_t value){
  const unsigned h=unsigned(hue%3600)*6,sector=h/3600,fraction=h%3600;
  const uint32_t top=unsigned(value)*257u;
  const uint32_t bottom=(top*(255-saturation)+127)/255;
  const uint32_t range=top-bottom;
  const uint16_t rising=bottom+(range*fraction+1800)/3600;
  const uint16_t falling=top-(range*fraction+1800)/3600;
  switch(sector){case 0:return {uint16_t(top),rising,uint16_t(bottom)};case 1:return {falling,uint16_t(top),uint16_t(bottom)};
    case 2:return {uint16_t(bottom),uint16_t(top),rising};case 3:return {uint16_t(bottom),falling,uint16_t(top)};
    case 4:return {rising,uint16_t(bottom),uint16_t(top)};default:return {uint16_t(top),uint16_t(bottom),falling};}
}
constexpr unsigned kChannelMa=PowerBudget::kLedChannelMa;
constexpr unsigned idleMa(unsigned pixels){return PowerBudget::ledIdleMa(pixels);}
constexpr unsigned estimatedMa(uint32_t pwmSum,unsigned pixels){
  return idleMa(pixels)+(pwmSum*kChannelMa+254u)/255u;
}
constexpr uint32_t allowedSum(unsigned limit,unsigned pixels){
  const unsigned idle=idleMa(pixels);
  return limit>idle?(limit-idle)*255u/kChannelMa:0;
}
inline uint16_t limitGain(uint32_t sum16,uint32_t sum8,unsigned limit,unsigned pixels){
  const uint32_t allowed=allowedSum(limit,pixels);
  return sum8<=allowed||!sum16?65535:uint64_t(allowed)*257*65535/sum16;
}
// Electrical limiting attacks in the same frame. Release eases the common gain
// back up at display rate, with a bounded first step even after an idle gap.
class LimitRelease {
 public:
  static constexpr uint32_t kFrameMs=17, kTauMs=50;
  void reset(){valid_=false;}
  uint16_t apply(uint16_t ceiling,uint32_t now){
    if(!valid_||ceiling<=gain_||unsigned(ceiling-gain_)<=128)gain_=ceiling;
    else {
      const uint32_t elapsed=now-at_;
      const unsigned step=elapsed<kFrameMs?elapsed:kFrameMs;
      const unsigned denominator=kTauMs+step;
      gain_+=(unsigned(ceiling-gain_)*step+denominator-1)/denominator;
    }
    at_=now;valid_=true;pending_=gain_<ceiling;
    return gain_;
  }
  bool due(uint32_t now)const{return valid_&&pending_&&now-at_>=kFrameMs;}
 private:
  uint32_t at_=0;
  uint16_t gain_=65535;
  bool valid_=false,pending_=false;
};
inline uint8_t output(uint16_t channel,uint16_t gain){return uint32_t(channel)*gain/(65535u*257u);}
}
