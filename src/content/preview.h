#pragma once
#include "tuning.h"
#include "../musical/ji_ratios.h"
#include "../musical/pitch.h"

namespace HexBoardContent {
constexpr unsigned kPlayableKeys = 133;
// Portable bundle IDs retain the current app's seven navigation slots. Hall
// IDs are private to Advanced; neither scanner wiring nor saved content changes.
int hallKeyFromContent(unsigned index);
unsigned contentKeyFromHall(unsigned key);

struct Color {
  uint16_t hue = 0;
  uint8_t saturation = 255, value = 255;
};
struct Tone {
  MusicalPitch::Note pitch;  // Q8.24 MIDI note; reads as a double.
  uint8_t channel = 0;       // 0 = automatic allocation
};
struct Key {
  uint8_t count = 0;
  Tone tones[4];
  Color color;
};
static_assert(sizeof(Key) == 40, "Resolved key maps stay compact");
struct Override {
  uint16_t fields = 0;
  uint8_t role = 1, mode = 0, note = 60, channel = 0, action = 0;
  int32_t steps = 0;
  Color color;
};
struct Chord {
  uint8_t id = 0, mode = 0, channel = 0, count = 0;
  int16_t intervals[4] = {};
};

// Core-0 RAM state, independent of USB, LEDs and the scanner. Decode into a
// staging instance, resolve a few keys per service call, then publish together.
class Preview {
 public:
  void defaults();
  bool apply(uint8_t type, const uint8_t* body, size_t size);
  Key resolve(unsigned hallKey) const;
  uint16_t divisions()const{return tuning_.valid()?tuning_.divisions():12;}
  const uint8_t* tuningId()const{return tuningId_;}
  const uint8_t* layoutId()const{return layoutId_;}
  const uint8_t* scaleId()const{return scaleId_;}
  unsigned keyDegree()const{return keyDegree_;}
  unsigned colorMode()const{return colorMode_;}
  void colorMode(unsigned mode){if(mode<8)colorMode_=mode;}
  bool scaleLock()const{return scaleLock_;}
  // How the layout holds the board, in quarter turns (0x27); see DeviceMenu.
  unsigned turn()const{return turn_;}
  void scaleOptions(unsigned key,bool lock){keyDegree_=key%divisions();scaleLock_=lock;}
  void keyLabel(char* out,unsigned size)const;
  // The ratios Dynamic JI may use in this tuning, as stored (JiRatios); size 0 without any.
  const uint8_t* ratios()const{return ratios_;}
  unsigned ratiosSize()const{return ratiosSize_;}
  double periodCents()const{return tuning_.valid()?tuning_.periodCents():1200.;}
  double tuningPitch(unsigned step)const{return tuning_.valid()?tuning_.midiPitch(int32_t(step)):60.+step;}
  double tuningOffset(unsigned step)const{return tuning_.valid()?tuning_.centsFromReference(int32_t(step))/1200.:step/12.;}
  bool compatible() const {
    return tuning_.valid() && colorCycle_ == tuning_.divisions() &&
           scaleCycle_ == tuning_.divisions();
  }

 private:
  Tuning tuning_;
  uint16_t keyDegree_=0;
  bool scaleLock_=false;
  uint16_t keyLabelsSize_=0;
  uint8_t keyLabels_[2048]={};
  uint16_t ratiosSize_=0;
  uint8_t ratios_[JiRatios::kMaxBytes]={};
  uint16_t center_ = 65;
  int16_t across_ = 2, downLeft_ = -7;
  int32_t centerSteps_ = 0;
  uint8_t rotation_ = 0, mirrors_ = 0, colorMode_ = 0, turn_ = 0;
  uint16_t colorCycle_ = 12;
  uint16_t scaleCycle_ = 12;
  uint8_t tuningId_[16] = {}, layoutId_[16] = {}, scaleId_[16] = {};
  Color colors_[1024];
  bool scale_[1024] = {};
  Override overrides_[kPlayableKeys];
  Chord chords_[32];
  int32_t stepsFor(unsigned contentKey) const;
};
}  // namespace HexBoardContent
