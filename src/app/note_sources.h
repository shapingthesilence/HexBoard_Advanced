#pragma once
#include <stdint.h>
#include "../content/preview.h"

// Everything that holds notes, in one numbering shared by MIDI output, the
// synth, the arpeggiator and Dynamic JI: this board's keys, a linked board's,
// then notes from MIDI In. Core 0 only.
namespace NoteSources {
constexpr unsigned kKeys = HexBoardContent::kPlayableKeys;
constexpr unsigned kLinked = kKeys, kIncoming = kKeys * 2;
constexpr unsigned kIncomingNotes = 24;  // More than any sound or MPE's channels hold.
constexpr unsigned kCount = kIncoming + kIncomingNotes;
constexpr uint8_t kNoKey = 0xff;
// Where an incoming note plays.
enum Route : uint8_t { ToSynth = 1, ToMidi = 2 };
// An incoming note has a map entry of its own, as the layout need not hold its
// pitch. key: the key of the layout that plays it, nearest the middle; or kNoKey.
struct Incoming {
  HexBoardContent::Key map;
  uint8_t key = kNoKey, route = 0;
};
inline Incoming incoming[kIncomingNotes];
// The inputs' pedal, modulation and pitch bend (full scale 32767), for the
// notes that go to the synth and for those that go to MIDI output.
struct Controls { bool sustain = false; int16_t modulation = 0, bend = 0; };
inline Controls controls[2];

constexpr bool isIncoming(unsigned source) { return source >= kIncoming && source < kCount; }
// A source's notes, from the map this board's keys play.
inline const HexBoardContent::Key& entry(unsigned source, const HexBoardContent::Key* map) {
  return isIncoming(source) ? incoming[source - kIncoming].map : map[source % kKeys];
}
// The key a source stands for: its place on this board, or kNoKey.
inline uint8_t keyOf(unsigned source) {
  return isIncoming(source) ? incoming[source - kIncoming].key : uint8_t(source % kKeys);
}
// Keys play everywhere; an incoming note, where its input sends it.
inline bool plays(unsigned source, Route where) {
  return !isIncoming(source) || (incoming[source - kIncoming].route & where);
}
}  // namespace NoteSources
