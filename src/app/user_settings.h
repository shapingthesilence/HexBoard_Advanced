#pragma once
#include "battery_policy.h"
#include "dynamic_tuning.h"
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
  // Add new preferences here, at the end, with their defaults. Stored records
  // carry their length, so older ones load with the newer fields defaulted.
};
void begin();
const Values& get();
void set(uint8_t Values::*field, uint8_t value);
void rememberLevels(uint16_t levels);
void rememberPower(const BatteryPolicy::Settings& power);
void rememberGeometry(const Geometry& geometry);
void rememberJi(const DynamicTuning::SoundSettings& settings);
void seedGeometry(const Geometry& geometry);
void seedArp(const Arpeggio::Config& config);
bool pending();
bool powerStored();
void usbAttached(uint32_t now);
bool due(uint32_t now);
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
