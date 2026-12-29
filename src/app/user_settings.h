#pragma once
#include "battery_policy.h"
#include "dynamic_tuning.h"
#include "stick_jobs.h"
#include "midi_config.h"
#include "midi_in_config.h"
#include "../musical/arpeggiator.h"
#include "../sampler/library.h"
#include "../update/listening_levels.h"
#include "../update/preset_catalog.h"

namespace UserSettings {
struct Geometry {
  uint8_t ids[3][16] = {};
  uint16_t key = 0xffff;
  uint8_t lock = 0, color = 0xff;
};
struct Sound {
  enum Medium : uint8_t { Unset = 0, Flash = 1, Card = 2, Sampler = 3, Snapshot = 4 };
  PresetCatalog::Identity id;
  char path[SamplerLibrary::kPathBytes] = {};
  uint16_t slot = 0;
  uint8_t medium = Unset, reserved = 0;
};
// The silence that starts a new Sketchbook idea, in half seconds.
constexpr uint32_t kSketchGapStepMs = 500;
constexpr uint8_t kMinSketchGap = 1, kMaxSketchGap = 10, kDefaultSketchGap = 5;
// How long the stick button is held to open the menu or leave it, in twentieths of a second.
constexpr uint32_t kStickHoldStepMs = 50;
constexpr uint8_t kMinStickHold = 5, kMaxStickHold = 20, kDefaultStickHold = 10;
struct Values {
  // Zero in the arp tempo word delegates to the legacy performance record.
  uint32_t arp[Arpeggio::kWords] = {};
  Sound sound;
  Geometry geometry;
  uint16_t levels = ListeningLevels::pack(ListeningLevels::kDefault, ListeningLevels::kDefault);
  BatteryPolicy::Settings power;
  uint8_t brightness = LedPower::kDefaultBrightness, animation = 2, lights = 1, usbMidi = 1;
  uint8_t deadzone = 15, spare[2] = {}; // spare: formerly the joystick reverse flags; zero.
  // engine: the velocity engine every sound plays (a VelocityEngine), or 0xff
  // (older records too) to play each sound's own.
  uint8_t metronomeBeats = 4, metronomeLevel = 60, engine = 0xff;
  uint8_t animationContrast = 0;
  // Sound editor key controls: lit keys as editor controls. On unless turned off.
  // Dynamic JI's switch (Tuning menu). formerLimit held a prime limit for every
  // tuning, which each tuning now has for itself; zero.
  // upright: 1 keeps the screen and stick upright; 0 (older records too) turns
  // them with the chosen layout. turn: that layout's quarter turns, so the
  // screen starts turned before content loads.
  // jiOwn: 1 plays jiMine, the player's own Dynamic JI settings, whatever the
  // sound; 0 (older records too) plays the sound's.
  // trsMidiOff: 1 keeps the MIDI OUT jack silent; 0 (older records too) sends to it.
  // glidePedal: 1 lets the pedal switch glide instead of its own job.
  uint8_t keyControls = 1, dynamicJi = 0, formerLimit = 0, upright = 0;
  uint8_t turn = 0, jiOwn = 0, trsMidiOff = 0, glidePedal = 0;
  uint8_t formerMine[22] = {};  // jiMine before it had Share comma; zero.
  // The ratios the player chose for a tuning on this board (JiRatios choices),
  // latest first, by tuning; 0 is an empty place. ratioChoice() reads them.
  uint8_t ratioChoices[14] = {};
  uint32_t ratioTunings[14] = {};
  DynamicTuning::SoundSettings jiMine;
  // noteDisplay: what Performance shows for the notes being played (a
  // NoteDisplay::Mode): 0 nothing, 1 (older records too) their names, 2 step
  // and octave numbers, 3 MIDI note numbers.
  uint8_t noteDisplay = 1;
  uint8_t spare2 = 0;  // Zero.
  uint8_t sketchGap = kDefaultSketchGap;  // Spare, and so zero, in 1.0.3's records.
  // profile: the one last loaded or saved, 1 to 8; 0 none. profileSound: the
  // profile whose own copy of an unsaved sound plays, and so starts the board,
  // in place of `sound`; 0 none. Both 0 in older records.
  uint8_t profileSound = 0;
  uint8_t profile = 0;
  // The stick on Performance (Setup > Stick). Zero in records from before it, and
  // then loaded as here.
  StickJobs::Config stick;
  // transpose: tuning steps added to the chosen geometry's notes; 0 in older records.
  int16_t transpose = 0;
  uint16_t spare3 = 0;  // Zero.
  MidiOutput::Config midi;  // MPE and aftertouch, for the synth that listens.
  MidiIn::Config midiIn;    // The MIDI inputs, and whose clock sets the tempo.
  uint8_t stickHold = kDefaultStickHold;
  uint8_t spare4[3] = {};   // Zero.
  // factorySounds: the newest set of Sync's factory sounds this board was given
  // or turned down; 0 (older records too) is a board that was never asked.
  uint8_t factorySounds = 0;
  uint8_t spare5[3] = {};   // Zero.
  // Add new preferences here, at the end, with their defaults. Stored records
  // carry their length, so older ones load with the newer fields defaulted.
};
void begin();
const Values& get();
void set(uint8_t Values::*field, uint8_t value);
// Every preference back to a new board's, except what is not the menu's to set:
// the sound that plays, the volume, the turn that follows the layout, and
// which factory sounds Sync has offered.
void restoreDefaults();
void rememberLevels(uint16_t levels);
void rememberPower(const BatteryPolicy::Settings& power);
void rememberGeometry(const Geometry& geometry, int transpose);
void rememberStick(const StickJobs::Config& config);
inline uint16_t stickHoldMs() { return uint16_t(get().stickHold * kStickHoldStepMs); }
void rememberJi(const DynamicTuning::SoundSettings& settings);
void rememberMidi(const MidiOutput::Config& config);
void rememberMidiIn(const MidiIn::Config& config);
void seedGeometry(const Geometry& geometry);
void seedArp(const Arpeggio::Config& config);
bool pending();
bool powerStored();
void usbAttached(uint32_t now);
bool due(uint32_t now);
// The edit window closed with the change unwritten; it is written once the board has been left alone.
bool overdueSave();
bool save(); // Core-0 storage maintenance. Caller owns admission.
unsigned writes();
uint32_t maxWriteUs();
void rememberArp(const Arpeggio::Config& config);
// The ratios the player chose for a tuning (its 16-byte ID); 0 without a choice.
// Saving the tuning from Sync forgets it, as the saved tuning then says.
uint8_t ratioChoice(const uint8_t* tuning);
void rememberRatios(const uint8_t* tuning, uint8_t choice);
void rememberSound(uint8_t medium, uint16_t slot, PresetCatalog::Identity id = {}, const char* path = nullptr);
}
