#include "preview.h"

#include <cmath>
#include <cstring>
#include <cstdio>
#include <algorithm>
#include <limits>

#include "../scanner/key_map.h"

namespace HexBoardContent {
namespace {
uint16_t u16(const uint8_t* p) {
  return p[0] | uint16_t(p[1]) << 8;
}
int32_t i32(const uint8_t* p) {
  return int32_t(uint32_t(p[0]) | uint32_t(p[1]) << 8 | uint32_t(p[2]) << 16 |
                 uint32_t(p[3]) << 24);
}
// The shared app's eight color modes, evaluated during map construction only.
// Match JavaScript rounding (including negative half values) for codec parity.
int rounded(double value) {
  if (value >= std::numeric_limits<int>::max())
    return std::numeric_limits<int>::max();
  if (value <= std::numeric_limits<int>::min())
    return std::numeric_limits<int>::min();
  if (!std::isfinite(value))
    return 0;
  return int(std::floor(value + 0.5));
}
int modulo(int64_t value, int modulus) {
  return int((value % modulus + modulus) % modulus);
}
Color hsv(double hue, int saturation = 255, int value = 255) {
  return {uint16_t(modulo(rounded(std::fmod(hue, 360.0) * 10), 3600)),
          uint8_t(saturation < 0     ? 0
                  : saturation > 255 ? 255
                                     : saturation),
          uint8_t(value < 0     ? 0
                  : value > 255 ? 255
                                : value)};
}
Color modeColor(uint8_t mode, Color custom, unsigned cycle, unsigned degree, int64_t steps,
                double period) {
  const double step = period / cycle;
  if (mode == 1)
    return custom;
  if (mode == 0)
    return hsv(360.0 * degree / cycle);
  if (mode == 2) {
    double cents = step * degree, center = 0;
    bool perfect = false;
    if (cents < 50)
      perfect = true;
    else if (cents < 250)
      center = 147.1;
    else if (cents < 450)
      center = 351;
    else if (cents < 600) {
      perfect = true;
      center = 498;
    } else if (cents <= 750) {
      perfect = true;
      center = 702;
    } else if (cents <= 950)
      center = 849;
    else if (cents <= 1150)
      center = 1053;
    else if (cents < 1250) {
      perfect = true;
      center = 1200;
    } else if (cents < 1450)
      center = 1347.1;
    else if (cents < 1650)
      center = 1551;
    else if (cents < 1850) {
      perfect = true;
      center = 1698;
    } else if (cents <= 1950) {
      perfect = true;
      center = 1902;
    }
    double off = cents - center;
    int hue = modulo(150LL + (perfect ? (off > 0 ? -72 : 72) : 0) - rounded(1.44 * off), 360);
    double desaturate = perfect && std::abs(off) < 20 ? 1 - 0.02 * std::abs(off) : 0;
    return hsv(hue, 255 - rounded(255 * desaturate));
  }
  if (mode == 3) {
    int fifth = rounded(701.9550008653874 / step);
    if (fifth < 1)
      fifth = 1;
    return hsv(360.0 * modulo(int64_t(degree) * fifth, cycle) / cycle);
  }
  if (mode == 7) {
    int fifth = rounded(701.9550008653874 / step);
    int large = modulo(2 * int64_t(fifth), cycle), remainder = int(cycle) - 5 * large;
    if (remainder < 0 || remainder % 2 || !large || remainder / 2 == 0 || remainder / 2 == large)
      return hsv(360.0 * degree / cycle);
    int small = remainder / 2;
    int notes[7] = {0,
                    large,
                    2 * large,
                    2 * large + small,
                    3 * large + small,
                    4 * large + small,
                    5 * large + small};
    unsigned lower = 0;
    for (unsigned i = 0; i < 7; ++i)
      if (notes[i] <= int(degree))
        lower = i;
    int below = degree - notes[lower],
        above = (lower == 6 ? int(cycle) : notes[lower + 1]) - degree;
    if (!below)
      return hsv(0, 0);
    if (below == above)
      return hsv(288, 85);
    return hsv(below < above ? 36 - (below - 1) * 36 : 216 + (above - 1) * 36);
  }
  double octaveSteps = 1200 / step;
  int octave = rounded(octaveSteps);
  if (octave < 1)
    octave = 1;
  double keyDegree = 12.0 / octaveSteps * modulo(steps, octave);
  int note = modulo(rounded(keyDegree), 12);
  bool black = note == 1 || note == 3 || note == 6 || note == 8 || note == 10;
  if (mode == 5)
    return hsv(360.0 * note / 12, 32, black ? 0 : 255);
  if (mode == 4)
    return hsv((black ? 210 : 30) + (rounded(keyDegree) - keyDegree) * 180);
  double deviation = std::abs(rounded(keyDegree) - keyDegree),
         heat = black ? deviation : 1 - deviation;
  heat = heat < 0 ? 0 : heat > 1 ? 1 : heat;
  return hsv(24 + heat * 18, 210 - rounded(heat * 80));
}

struct Fields {
  // Only known tags need views. The default dual-core Arduino stack is 2 KiB;
  // a 256-entry pointer table would consume most of it before USB/decoder calls.
  static constexpr unsigned knownTags = 0x2e;
  const uint8_t* data[knownTags] = {};
  uint16_t size[knownTags] = {};
  bool read(uint8_t type, const uint8_t* body, size_t length) {
    if (!body || length < 8 || length > 16384 || memcmp(body, "HBS1", 4) || body[4] != type ||
        body[5] != 2 || body[6] || body[7])
      return false;
    uint8_t seen[32] = {};
    for (size_t offset = 8; offset < length;) {
      if (length - offset < 3)
        return false;
      uint8_t tag = body[offset];
      uint16_t n = u16(body + offset + 1);
      offset += 3;
      if (n > length - offset || (seen[tag / 8] & (1u << (tag % 8))))
        return false;
      seen[tag / 8] |= 1u << (tag % 8);
      if (tag < knownTags) {
        data[tag] = body + offset;
        size[tag] = n;
      }
      offset += n;
    }
    return true;
  }
  bool has(uint8_t tag, unsigned n) const {
    return tag < knownTags && data[tag] && size[tag] == n;
  }
};
static_assert(sizeof(Fields) <= 600, "Keep the core-0 decoder's field view compact");
int coordCol(unsigned index) {
  return 2 * int(index % 10) + int((index / 10) & 1);
}
int64_t deltaSteps(int col, int row, int across, int down) {
  return (int64_t(col) * across + int64_t(row) * (across + 2 * down)) / 2;
}
}  // namespace

int hallKeyFromContent(unsigned index) {
  if (index >= 140 || (index % 20 == 0))
    return -1;
  unsigned row = index / 10, col = index % 10;
  return HexBoardKeyMap::rowStartIndex(row) + col - ((row & 1) ? 0 : 1);
}
unsigned contentKeyFromHall(unsigned key) {
  uint8_t row = 0, col = 0;
  if (!HexBoardKeyMap::keyIdToRowCol(key, row, col))
    return 140;
  return row * 10 + col + ((row & 1) ? 0 : 1);
}

void Preview::defaults() {
  tuning_.clear();keyDegree_=0;scaleLock_=false;transpose_=0;keyLabelsSize_=0;ratiosSize_=0;
  memset(tuningId_,0,16);memset(layoutId_,0,16);memset(scaleId_,0,16);
  center_ = 65;
  across_ = 2;
  downLeft_ = -7;
  centerSteps_ = 0;
  rotation_ = mirrors_ = colorMode_ = turn_ = 0;
  colorCycle_ = scaleCycle_ = 12;
  for (auto& entry : overrides_)
    entry = {};
  for (auto& chord : chords_)
    chord = {};
  for (unsigned i = 0; i < 1024; ++i) {
    scale_[i] = true;
    colors_[i] = {uint16_t((i % 12) * 300), 255, 255};
  }
}

bool Preview::apply(uint8_t type, const uint8_t* body, size_t size) {
  Fields f;
  if (!f.read(type, body, size))
    return false;
  if (type == 3) {
    if (!f.has(2, 16))
      return false;
    const bool sameTuning=!memcmp(tuningId_,f.data[2],16);
    if ((f.data[0x2d] && !f.size[0x2d]) || JiRatios::tables(f.data[0x2d], f.size[0x2d]) < 0)
      return false;
    if (tuning_.decode(body, size) != TuningResult::Ok)
      return false;
    ratiosSize_ = f.size[0x2d];
    if (ratiosSize_) memcpy(ratios_, f.data[0x2d], ratiosSize_);
    keyDegree_=sameTuning?keyDegree_%tuning_.divisions():tuning_.defaultKeyDegree();keyLabelsSize_=0;
    transpose(sameTuning?transpose_:0);
    if(f.data[0x28]){keyLabelsSize_=size_t(f.size[0x28])<sizeof(keyLabels_)?f.size[0x28]:sizeof(keyLabels_);memcpy(keyLabels_,f.data[0x28],keyLabelsSize_);}
    memcpy(tuningId_, f.data[2], 16);
    colorCycle_=scaleCycle_=tuning_.divisions();colorMode_=0;
    for(unsigned i=0;i<1024;++i){scale_[i]=true;colors_[i]={uint16_t((i*3600u/colorCycle_)%3600u),255,255};}
    memset(layoutId_,0,16);memset(scaleId_,0,16);
    // A new tuning/layout starts a new explicit map; absent maps mean no edits.
    for (auto& entry : overrides_)
      entry = {};
    for (auto& chord : chords_)
      chord = {};
    return true;
  }
  const uint8_t referenceTag = type == 4 ? 0x21 : 0x20;
  if (!f.has(referenceTag, 19) || f.data[referenceTag][0] != 3 ||
      memcmp(f.data[referenceTag] + 3, tuningId_, 16))
    return false;
  if (type == 4) {
    if (!f.has(2, 16))
      return false;
    if (!f.has(0x20, 1) || *f.data[0x20] != 1 || !f.has(0x22, 2) || !f.has(0x23, 2) ||
        !f.has(0x24, 2))
      return false;
    unsigned center = u16(f.data[0x22]);
    if (hallKeyFromContent(center) < 0 ||
        (f.data[0x27] && (!f.has(0x27, 1) || *f.data[0x27] > 3)) ||
        (f.data[0x28] && (!f.has(0x28, 1) || *f.data[0x28] > 5)) ||
        (f.data[0x29] && (!f.has(0x29, 1) || *f.data[0x29] > 3)) ||
        (f.data[0x2a] && !f.has(0x2a, 4)))
      return false;
    center_ = center;
    across_ = int16_t(u16(f.data[0x23]));
    downLeft_ = int16_t(u16(f.data[0x24]));
    rotation_ = f.data[0x28] ? *f.data[0x28] : 0;
    turn_ = f.data[0x27] ? *f.data[0x27] : 0;
    mirrors_ = f.data[0x29] ? *f.data[0x29] : 0;
    centerSteps_ = f.data[0x2a] ? i32(f.data[0x2a]) : 0;
    memcpy(layoutId_, f.data[2], 16);
    for (auto& entry : overrides_)
      entry = {};
    for (auto& chord : chords_)
      chord = {};
    return true;
  }
  if (type == 5) {
    if (!f.has(0x21, 2) || !f.has(0x22, 1) || !f.data[0x23] || f.size[0x23] % 6)
      return false;
    uint16_t cycle = u16(f.data[0x21]);
    if (!cycle || cycle > 1024 || *f.data[0x22] > 7)
      return false;
    colorCycle_ = cycle;
    colorMode_ = *f.data[0x22];
    for (unsigned i = 0; i < cycle; ++i)
      colors_[i] = {uint16_t(rounded(i * 3600.0 / cycle) % 3600), uint8_t(i ? 210 : 0),
                    uint8_t(i ? 190 : 210)};
    for (unsigned offset = 0; offset < f.size[0x23]; offset += 6) {
      const auto p = f.data[0x23] + offset;
      unsigned degree = u16(p), hue = u16(p + 2);
      if (degree >= cycle || hue >= 3600)
        return false;
      colors_[degree] = {uint16_t(hue), p[4], p[5]};
    }
    return true;
  }
  if (type == 10) {
    if(!f.has(2,16))return false;
    memcpy(scaleId_,f.data[2],16);
    if (!f.has(0x21, 2) || !f.data[0x24] || f.size[0x24] % 2)
      return false;
    unsigned cycle = u16(f.data[0x21]);
    if (!cycle || cycle > 1024)
      return false;
    scaleCycle_ = cycle;
    for (auto& included : scale_)
      included = false;
    for (unsigned offset = 0; offset < f.size[0x24]; offset += 2) {
      unsigned degree = u16(f.data[0x24] + offset);
      if (degree >= cycle)
        return false;
      scale_[degree] = true;
    }
    return true;
  }
  if (type != 6 || !f.has(0x22, 1) || *f.data[0x22] != 2 || !f.data[0x23])
    return false;
  if (f.data[0x21] &&
      (!f.has(0x21, 19) || f.data[0x21][0] != 4 || memcmp(f.data[0x21] + 3, layoutId_, 16)))
    return false;
  // Field-masked records are the current app contract. Unsupported records fail
  // explicitly; never silently turn a chord or Off key into a tuned note.
  for (auto& entry : overrides_)
    entry = {};
  for (auto& chord : chords_)
    chord = {};
  unsigned actionCount = 0;
  for (unsigned offset = 0; offset < f.size[0x24];) {
    if (f.size[0x24] - offset < 2)
      return false;
    unsigned n = u16(f.data[0x24] + offset);
    offset += 2;
    if (n < 6 || n > f.size[0x24] - offset || actionCount == 32)
      return false;
    const auto p = f.data[0x24] + offset;
    if (!p[0] || p[1] != 1 || p[2] > 1 || p[3] > 16 || !p[4] || p[4] > 4 ||
        n != 6u + 2u * p[4] + p[5])
      return false;
    for (unsigned i = 0; i < actionCount; ++i)
      if (chords_[i].id == p[0])
        return false;
    auto& chord = chords_[actionCount++];
    chord.id = p[0];
    chord.mode = p[2];
    chord.channel = p[3];
    chord.count = p[4];
    for (unsigned i = 0; i < chord.count; ++i)
      chord.intervals[i] = int16_t(u16(p + 6 + 2 * i));
    offset += n;
  }
  for (unsigned offset = 0; offset < f.size[0x23];) {
    if (f.size[0x23] - offset < 2)
      return false;
    unsigned n = u16(f.data[0x23] + offset);
    offset += 2;
    if (n != 17 || n > f.size[0x23] - offset)
      return false;
    const auto p = f.data[0x23] + offset;
    int key = hallKeyFromContent(u16(p));
    if (key < 0) {
      offset += n;
      continue;
    }  // Navigation is never remappable.
    auto& entry = overrides_[key];
    entry.fields = u16(p + 2);
    if (entry.fields > 15 || p[4] > 1 || p[9] > 2 || p[10] > 127 || p[11] > 16 ||
        u16(p + 13) >= 3600)
      return false;
    entry.role = p[4];
    entry.steps = i32(p + 5);
    entry.mode = p[9];
    entry.note = p[10];
    entry.channel = p[11];
    entry.action = p[12];
    entry.color = {u16(p + 13), p[15], p[16]};
    if ((entry.fields & 8) && entry.mode == 1 && !entry.channel)
      return false;
    if ((entry.fields & 8) && entry.mode == 2) {
      bool found = false;
      for (const auto& chord : chords_)
        found |= chord.id == entry.action;
      if (!found || !entry.action)
        return false;
    }
    offset += n;
  }
  return true;
}

int32_t Preview::stepsFor(unsigned index) const {
  int across = across_, down = downLeft_;
  if (mirrors_ & 2)
    down = -(across + down);
  int plainAcross = across, plainDown = down;
  if (mirrors_ & 1) {
    down += across;
    across = -across;
  }
  for (unsigned i = 0; i < rotation_; ++i) {
    int next = across + down;
    down = -across;
    across = next;
    next = plainAcross + plainDown;
    plainDown = -plainAcross;
    plainAcross = next;
  }
  int col = coordCol(index) - coordCol(center_), row = int(index / 10) - int(center_ / 10);
  int64_t result = deltaSteps(col, row, across, down) + centerSteps_;
  if (mirrors_ & 1) {
    col = coordCol(65) - coordCol(center_);
    row = 6 - int(center_ / 10);
    result += deltaSteps(col, row, plainAcross, plainDown) - deltaSteps(col, row, across, down);
  }
  // Reject hostile overflows before pitch evaluation.
  return int32_t(result < INT32_MIN ? INT32_MIN : result > INT32_MAX ? INT32_MAX : result);
}

void Preview::degreeLabel(unsigned wanted,char* out,unsigned size)const {
  if(!size)return;
  unsigned at=0;
  for(unsigned degree=0;degree<=wanted&&at<keyLabelsSize_;++degree){
    const unsigned n=keyLabels_[at++];if(at+n>keyLabelsSize_)break;
    if(degree==wanted){const unsigned copy=std::min(n,size-1);memcpy(out,keyLabels_+at,copy);out[copy]=0;return;}at+=n;
  }
  // Default shared labels are C-first for twelve degrees, numeric otherwise.
  static const char* names[]={"C","C#","D","Eb","E","F","F#","G","G#","A","Bb","B"};
  if(divisions()==12&&wanted<12)std::snprintf(out,size,"%s",names[wanted]);else std::snprintf(out,size,"%u",wanted);
}
bool Preview::twelveEqual()const {
  if(!tuning_.valid())return true;
  if(tuning_.divisions()!=12)return false;
  const double base=tuning_.centsFromReference(0);
  for(int step=1;step<=12;++step)if(std::fabs(tuning_.centsFromReference(step)-base-100.0*step)>0.01)return false;
  return true;
}
bool Preview::fixedNote(const Override& edit)const {
  if(!(edit.fields&8))return false;
  if(edit.mode==1)return true;
  if(edit.mode==2)for(const auto& chord:chords_)if(chord.id==edit.action)return chord.mode==1;
  return false;
}
double Preview::pitchAt(int64_t steps) const {
  if (!tuning_.valid()) return 60.0 + steps;
  // Current firmware evaluates StepsFromC relative to the reference degree.
  steps -= tuning_.referenceDegree();
  return steps < INT32_MIN || steps > INT32_MAX ? double(NAN) : tuning_.midiPitch(int32_t(steps));
}
// Each tone carries its degree and period for the note display.
Tone Preview::tone(int64_t steps, uint8_t channel) const {
  const int cycle = divisions();
  Tone t{pitchAt(steps), channel};
  t.degree = uint16_t(modulo(steps, cycle));
  const int64_t period = (steps - t.degree) / cycle + 4;
  t.octave = int8_t(period < -128 ? -128 : period > 127 ? 127 : period);
  return t;
}
int32_t Preview::stepForNote(unsigned note, bool everyStep) const {
  if (!tuning_.valid()) return int32_t(note) - 60;
  if (everyStep) return int32_t(note) - stepZeroNote();
  const double root = pitchAt(keyDegree_), wanted = root + (int(note) - rounded(root));
  const int cycle = divisions();
  int32_t best = 0;
  double least = INFINITY;
  // One look at each degree, in the period where it comes closest.
  for (int degree = 0; degree < cycle; ++degree) {
    const int periods = rounded((wanted - pitchAt(degree)) * 100 / tuning_.periodCents());
    const int32_t steps = degree + periods * cycle;
    const double apart = std::abs(pitchAt(steps) - wanted);
    if (apart < least - 1e-9) { least = apart; best = steps; }
  }
  return best;
}
Preview::RingSpan Preview::ringSpan() const {
  const double period = periodCents();
  const unsigned cycle = divisions();
  if (!std::isfinite(period) || period <= 0) return {1200, cycle};
  // One that repeats sooner (Carlos Alpha, at its fifth) goes round several
  // times, or a chord's root and fifth would share a place.
  const double repeats = std::round(1200 / period);
  if (repeats > 1) return {period * repeats, unsigned(cycle * repeats)};
  // One that repeats after several octaves shows them over each other.
  const double octaves = std::round(period / 1200);
  if (octaves > 1 && std::abs(period / octaves - 1200) < 12) return {period / octaves, cycle};
  return {period, cycle};
}
uint16_t Preview::ringPlace(int32_t pitch) const {
  const double turns = (double(pitch) / MusicalPitch::kScale - pitchAt(0)) * 100 / ringSpan().cents;
  if (!std::isfinite(turns)) return 0;
  return uint16_t(unsigned((turns - std::floor(turns)) * kRingTurn + .5) % kRingTurn);
}
Color Preview::degreeColor(unsigned degree) const {
  const unsigned cycle = divisions();
  const int64_t steps = int64_t(degree) - keyDegree_;
  const unsigned from = modulo(steps, cycle);
  Color c = modeColor(colorMode_, colors_[from % colorCycle_], cycle, from, steps, periodCents());
  if (!scale_[from]) c.value /= 4;
  return c;
}
Key Preview::resolve(unsigned hallKey) const {
  Key key;
  if (hallKey >= kPlayableKeys)
    return key;
  const auto& edit = overrides_[hallKey];
  int32_t steps = edit.fields & 2 ? edit.steps : stepsFor(contentKeyFromHall(hallKey));
  if (transpose_ && !fixedNote(edit)) {
    const int64_t moved = int64_t(steps) + transpose_;
    steps = int32_t(moved < INT32_MIN ? INT32_MIN : moved > INT32_MAX ? INT32_MAX : moved);
  }
  unsigned cycle = tuning_.valid() ? tuning_.divisions() : 12;
  int64_t colorSteps = int64_t(steps) - keyDegree_;
  int degree = modulo(colorSteps, cycle);
  key.color = modeColor(colorMode_, colors_[degree % colorCycle_], cycle, degree, colorSteps,
                        tuning_.valid() ? tuning_.periodCents() : 1200);
  if (colorMode_ == 1 && (edit.fields & 4))
    key.color = edit.color;
  if (!scale_[degree])
    key.color.value /= 4;
  if ((edit.fields & 1) && edit.role == 0) {
    key.color.value = 0;
    return key;
  }
  key.count = 1;
  key.tones[0] = tone(steps, 0);
  if (edit.fields & 8) {
    if (edit.mode == 1)
      key.tones[0] = {double(edit.note), edit.channel};
    if (edit.mode == 2) {
      for (const auto& chord : chords_)
        if (chord.id == edit.action) {
          key.count = chord.count;
          for (unsigned i = 0; i < key.count; ++i)
            key.tones[i] = chord.mode == 1 ? Tone{double(edit.note) + chord.intervals[i], chord.channel}
                                           : tone(int64_t(steps) + chord.intervals[i], chord.channel);
          break;
        }
    }
  }
  for (unsigned i = 0; i < key.count; ++i)
    if (!std::isfinite(key.tones[i].pitch) || key.tones[i].pitch < 0 || key.tones[i].pitch > 127) {
      // No MIDI note this low or high: the key is silent, and dark to say so.
      key.count = 0;
      key.color.value = 0;
      break;
    }
  if (scaleLock_ && !scale_[degree])
    key.count = 0;
  return key;
}
}  // namespace HexBoardContent
