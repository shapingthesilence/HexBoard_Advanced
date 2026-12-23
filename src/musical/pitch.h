#pragma once
#include <cmath>
#include <cstdint>
// Shared precise-pitch arithmetic. Resolve outside the scheduled note burst.
namespace MusicalPitch {
constexpr int32_t kScale=1<<24;
constexpr double kLog2A4Hz=8.78135971352466;
inline int32_t logHzForMidi(double note){return int32_t(std::round((kLog2A4Hz+(note-69)/12)*kScale));}
inline int32_t midiQ24(double note){return int32_t(std::round(note*kScale));}
inline unsigned noteForQ24(int32_t pitch){return (uint32_t(pitch)+(1u<<23))>>24;}
// The 14-bit bend from the nearest note, for a bend range in semitones either way.
inline unsigned bendForQ24(int32_t pitch,unsigned range=2){const int32_t delta=pitch-int32_t(noteForQ24(pitch)*(1u<<24)),step=2048*int32_t(range),half=step/2;return unsigned(8192+(delta>=0?(delta+half)/step:-((-delta+half)/step)));}
// Stored MIDI pitch as signed Q8.24 semitones. Its 2^-24-semitone step is 12x
// finer than the synth's Q8.24 log2(Hz) input, so storage never limits synth
// precision, at half the size of a double. Non-finite or out-of-range values
// read back as NaN, which every consumer already rejects.
struct Note {
  static constexpr int32_t kInvalid=INT32_MIN;
  int32_t q24=60*kScale;
  Note()=default;
  Note(double note){const double q=std::round(note*kScale);q24=q>double(kInvalid)&&q<=double(INT32_MAX)?int32_t(q):kInvalid;}
  operator double()const{return q24==kInvalid?NAN:double(q24)/kScale;}
};
}
