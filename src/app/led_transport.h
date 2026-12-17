#pragma once
#include <pico.h>
#include "../config/hardware.h"
#include <stdint.h>
#include "led_color.h"

// Fixed storage. Rendering never touches an in-flight DMA frame.
class LedTransport {
 public:
  void begin();
  bool show(bool limit=true,bool smooth=true);
  bool busy();
  bool encoding() const { return encoding_; }
  bool framePending() const { return encoding_ || inFlight_; }
  void __not_in_flash_func(setPixelColor)(unsigned pixel,LedColorMath::Rgb16 color){
    if(pixel>=HexBoardHardware::kLedCount||encoding_)return;
    const auto old=pixels_[pixel];sum16_-=uint32_t(old.r)+old.g+old.b;sum8_-=old.r/257+old.g/257+old.b/257;
    pixels_[pixel]=color;sum16_+=uint32_t(color.r)+color.g+color.b;sum8_+=color.r/257+color.g/257+color.b/257;
  }
  LedColorMath::Rgb16 getPixelColor(unsigned pixel)const{return pixels_[pixel];}
  static constexpr LedColorMath::Rgb16 Color(uint8_t r,uint8_t g,uint8_t b){return {uint16_t(r*257),uint16_t(g*257),uint16_t(b*257)};}
  void currentLimit(unsigned ma){limitMa_=ma;}
  // Output-only fade (65535 = unity), applied with the current limit at show().
  void fade(uint16_t gain){fade_=gain;}
  uint16_t fadeGain()const{return fade_;}
  void invalidate(){haveFrame_=false;release_.reset();}
  bool recoveryDue(uint32_t now)const{return release_.due(now);}
  uint32_t frames()const{return frames_;}
  uint32_t unchanged()const{return unchanged_;}
  unsigned estimatedMa()const{return estimatedMa_;}
  unsigned committedMa()const {
    unsigned bound=estimatedMa_;
    if(encoding_&&renderBoundMa_>bound)bound=renderBoundMa_;
    if(inFlight_&&previousMa_>bound)bound=previousMa_;
    return bound;
  }
  bool fitsBudget(unsigned ma)const {
    return committedMa()<=ma;
  }
  unsigned requestedMa()const{return requestedMa_;}
  // LED wake needs priority over charging until the first frame establishes demand.
  void clearDemand(){requestedMa_=UINT32_MAX;}
  unsigned scale16()const{return gain_;}
  uint32_t outputColor(unsigned pixel)const {const auto c=wire_[pixel];return ((c>>16)&255)<<16|((c>>24)&255)<<8|((c>>8)&255);}
  bool ready() const { return ready_; }
 private:
  LedColorMath::Rgb16 pixels_[HexBoardHardware::kLedCount] = {};
  uint32_t sum16_=0,sum8_=0,outputSum_=0;
  unsigned limitMa_=0,estimatedMa_=0,requestedMa_=UINT32_MAX,cursor_=0;
  unsigned renderBoundMa_=0,previousMa_=0;
  uint16_t gain_=65535,fade_=65535;
  LedColorMath::LimitRelease release_;
  bool encoding_=false,wireChanged_=false,haveFrame_=false;
  uint32_t frames_=0,unchanged_=0;
  bool encode();
  void transmit();
  uint32_t wire_[HexBoardHardware::kLedCount] = {};
  bool ready_ = false, inFlight_ = false, draining_ = false;
  uint32_t drainedAt_ = 0;
  int dma_ = -1;
  unsigned sm_ = 0;
  void* pio_ = nullptr;
};
