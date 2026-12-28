#pragma once
#include "tuning.h"
#include "../musical/ji_ratios.h"
#include "../musical/pitch.h"

namespace HexBoardContent {
constexpr unsigned kPlayableKeys = 133;
// Transpose, in tuning steps either way: kLeastTranspose, or kTransposePeriods
// of the tuning if that is more, and never past what a Sketchbook idea keeps
// in thirteen bits.
constexpr int kLeastTranspose = 127, kTransposePeriods = 5, kMaxTranspose = 4095;
// Portable bundle IDs retain the current app's seven navigation slots. Hall
// IDs are private to Advanced; neither scanner wiring nor saved content changes.
int hallKeyFromContent(unsigned index);
unsigned contentKeyFromHall(unsigned key);

struct Color {
  uint16_t hue = 0;
  uint8_t saturation = 255, value = 255;
};
// A tone that plays a fixed MIDI note has no tuning degree.
constexpr uint16_t kNoDegree = 0xffff;
struct Tone {
  MusicalPitch::Note pitch;  // Q8.24 MIDI note; reads as a double.
  uint8_t channel = 0;       // 0 = automatic allocation
  // For the note display: the tuning degree this tone plays, as the tuning's
  // labels count them, and the period it lies in (4 holds middle C).
  int8_t octave = 0;
  uint16_t degree = kNoDegree;
};
static_assert(sizeof(Tone) == 8, "A tone's degree fits beside its channel");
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
  // Tuning steps added to every tuned key. Colors and the scale go with the
  // notes; a key set to a fixed MIDI note stays as it is. A new tuning clears it.
  int transpose()const{return transpose_;}
  int maxTranspose()const{const int five=kTransposePeriods*divisions();return five<kLeastTranspose?kLeastTranspose:five>kMaxTranspose?kMaxTranspose:five;}
  void transpose(int steps){const int most=maxTranspose();transpose_=int16_t(steps<-most?-most:steps>most?most:steps);}
  void keyLabel(char* out,unsigned size)const{degreeLabel(keyDegree_,out,size);}
  // A degree's name: the tuning's own label, else C-first names for twelve
  // degrees and the degree's number otherwise.
  void degreeLabel(unsigned degree,char* out,unsigned size)const;
  // The Performance ring: step 0 (middle C) at the top, one turn ringSpan().
  // Where a pitch (Q8.24 MIDI) falls on it, 0 to kRingTurn-1, and a degree's
  // light colour, its value a quarter where the scale leaves it out.
  static constexpr unsigned kRingTurn = 1536;
  uint16_t ringPlace(int32_t pitch) const;
  // The interval the ring spans: the octave, or for a tuning without one what
  // comes nearest it and still brings every note back to a step.
  struct RingSpan { double cents; unsigned steps; };
  RingSpan ringSpan() const;
  Color degreeColor(unsigned degree) const;
  // Twelve equal steps to the octave, where chords have their usual names.
  bool twelveEqual()const;
  // The ratios Dynamic JI may use in this tuning, as stored (JiRatios); size 0 without any.
  const uint8_t* ratios()const{return ratios_;}
  unsigned ratiosSize()const{return ratiosSize_;}
  // The MIDI note a receiver with this tuning loaded gives step 0, the tuning's
  // middle C: one note number for each step, counted from its reference note.
  int stepZeroNote()const{return tuning_.valid()?int(tuning_.referenceMidiNote())-int(tuning_.referenceDegree()):60;}
  double periodCents()const{return tuning_.valid()?tuning_.periodCents():1200.;}
  // The tuned tone `steps` above the tuning's middle C. Transpose is not in it.
  Tone tone(int64_t steps,uint8_t channel=0)const;
  // Where a MIDI note from outside plays, in steps from middle C. Nearest: the
  // step closest to the note's place in twelve equal steps, measured from the
  // Key, so a scale in the Key keeps its shape. Every step: each note number is
  // the tuning's next step, as a receiver tuned to it has them (stepZeroNote).
  int32_t stepForNote(unsigned note,bool everyStep)const;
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
  int16_t transpose_=0;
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
  double pitchAt(int64_t steps) const;
  bool fixedNote(const Override& edit) const;
};
}  // namespace HexBoardContent
