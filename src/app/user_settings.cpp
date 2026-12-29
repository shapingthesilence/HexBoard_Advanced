#include "user_settings.h"
#include "led_animation.h"
#include "main_storage.h"
#include "../content/preview.h"

#include <Arduino.h>
#include <LittleFS.h>
#include <hardware/timer.h>
#include <stddef.h>

#ifdef word
#undef word
#endif

namespace UserSettings {
namespace {
constexpr char kPath[] = "/user-settings.bin", kTemporary[] = "/user-settings.tmp", kSetAside[] = "/user-settings.old";
// On disk: magic, version, payload length, the first `bytes` of Values, then a
// CRC-32 of everything before it. Values only grows at its end: a shorter
// record from older firmware loads with the newer fields at their defaults,
// and a longer one from newer firmware loads the part this firmware knows.
constexpr uint32_t kMagic = 0x32555348; // HSU2
constexpr uint16_t kVersion = 3;        // Raise only when a stored field changes meaning.
// Version 1 stored Key controls off by default, not by choice: load it on.
constexpr uint16_t kKeyControlsOnVersion = 2;
// Before version 3, `engine` was the engine saved with the arpeggiator, which
// sounds replaced: load it as each sound's own.
constexpr uint16_t kEngineChoiceVersion = 3;
struct Header { uint32_t magic = kMagic; uint16_t version = kVersion, bytes = sizeof(Values); };
constexpr size_t kFirstBytes = 472;     // Values at version 1; no valid record is shorter.
constexpr uint32_t kDevelopmentMagic = 0x31555348; // HSU1: magic, 472-byte Values, CRC. Read once, saved as HSU2.
constexpr uint32_t kDebounceMs = 5000, kWindowEndMs = 10000;
static_assert(sizeof(Geometry) == 52 && sizeof(Sound) == 180 && sizeof(Values) >= kFirstBytes && sizeof(Header) == 8);
// No hidden padding at the end: every stored byte is a named field.
static_assert(offsetof(Values, jiMine) + sizeof(Values::jiMine) == offsetof(Values, noteDisplay) && offsetof(Values, noteDisplay) + 12 == offsetof(Values, midi) && offsetof(Values, midi) + sizeof(Values::midi) == offsetof(Values, midiIn) && offsetof(Values, midiIn) + sizeof(Values::midiIn) == offsetof(Values, stickHold) && offsetof(Values, stickHold) + 4 == offsetof(Values, factorySounds) && offsetof(Values, factorySounds) + 4 == sizeof(Values) && offsetof(Values, keyControls) == kFirstBytes);
static_assert(offsetof(Values, formerMine) == offsetof(Values, glidePedal) + 1 && offsetof(Values, formerMine) == kFirstBytes + 8 &&
              offsetof(Values, ratioTunings) == kFirstBytes + 44 && offsetof(Values, jiMine) == kFirstBytes + 100);
// One file image, kept off core 0's 3.7 KiB stack and sized for growth.
uint8_t image[1024];
// The image owns any same-version suffix until the next boot. Zero: the stored
// record could not be read (damaged, or from newer firmware), so the first save
// sets it aside instead of replacing it, and settings keep saving.
uint16_t payloadBytes = 0;
static_assert(sizeof(Header) + sizeof(Values) + sizeof(uint32_t) <= sizeof(image));
Values current, stored;
uint32_t editedAt = 0, maxUs = 0;
unsigned writeCount = 0;
bool armed = false, overdue = false;

bool valid(const Values& v);
bool load(Values& out) {
  File file = LittleFS.open(kPath, "r");
  if (!file) {
    if (!LittleFS.exists(kPath)) payloadBytes = sizeof(Values);
    return false;
  }
  const size_t size = file.size();
  bool ok = size > sizeof(Header) + sizeof(uint32_t) && size <= sizeof(image) && file.read(image, size) == size;
  file.close();
  if (!ok) return false;
  uint32_t crc;
  memcpy(&crc, image + size - sizeof(crc), sizeof(crc));
  if (crc != AudioUpdateProtocol::crc32(image, size - sizeof(crc))) return false;
  Header header;
  memcpy(&header, image, sizeof(header));
  Values values;
  if (header.magic == kMagic && header.version > 0 && header.version <= kVersion && header.bytes >= kFirstBytes && size == sizeof(Header) + header.bytes + sizeof(crc)) {
    memcpy(&values, image + sizeof(Header), header.bytes < sizeof(Values) ? header.bytes : sizeof(Values));
    if (header.version < kKeyControlsOnVersion && values.keyControls == 0) values.keyControls = 1;
    if (header.version < kEngineChoiceVersion) values.engine = 0xff;
    // A record that ends before jiMine, and is long enough, has the player's own settings in their former place.
    if (header.bytes >= offsetof(Values, ratioChoices) && header.bytes <= offsetof(Values, jiMine))
      memcpy(&values.jiMine, values.formerMine, sizeof(values.formerMine));
  } else if (header.magic == kDevelopmentMagic && size == sizeof(uint32_t) + kFirstBytes + sizeof(crc)) {
    memcpy(&values, image + sizeof(uint32_t), kFirstBytes);
    values.spare[0] = values.spare[1] = 0;
    values.engine = 0xff;
  } else {
    return false;
  }
  if (!values.stick.across) values.stick.across = StickJobs::kDefaultAcross;
  if (!values.stick.upDown) values.stick.upDown = StickJobs::kDefaultUpDown;
  if (!values.stick.bend) values.stick.bend = StickJobs::kMaxBend;
  if (!values.sketchGap) values.sketchGap = kDefaultSketchGap;
  values.formerLimit = 0;
  memset(values.formerMine, 0, sizeof(values.formerMine));
  if (!valid(values)) return false;
  payloadBytes = header.magic == kMagic && header.bytes > sizeof(Values) ? header.bytes : sizeof(Values);
  out = values;
  return true;
}
bool valid(const Values& v) {
  if (!v.power.valid() || !v.stick.valid() || !v.midiIn.valid() || !ListeningLevels::valid(v.levels) ||
      v.animation > 2 || v.lights > 1 || v.usbMidi > 1 || v.deadzone < 3 || v.deadzone > 40 ||
      v.spare[0] || v.spare[1] || v.spare2 || v.spare3 || v.metronomeBeats < 1 || v.metronomeBeats > 12 ||
      v.metronomeLevel < 1 || v.metronomeLevel > 100 || (v.engine != 0xff && v.engine != 0 && v.engine != 4) ||
      v.animationContrast > LedAnimation::kMaxContrast || v.keyControls > 1 || v.upright > 1 || v.turn > 3 || v.dynamicJi > 1 || v.jiOwn > 1 || v.trsMidiOff > 1 || v.glidePedal > 1 || v.noteDisplay > 3 || v.profile > 8 || v.profileSound > 8 || v.stickHold < kMinStickHold || v.stickHold > kMaxStickHold || v.spare4[0] || v.spare4[1] || v.spare4[2] || v.spare5[0] || v.spare5[1] || v.spare5[2] || v.sketchGap < kMinSketchGap || v.sketchGap > kMaxSketchGap || v.transpose < -HexBoardContent::kMaxTranspose || v.transpose > HexBoardContent::kMaxTranspose || !DynamicTuning::valid(v.jiMine) || !v.midi.valid() ||
      v.geometry.lock > 1 || (v.geometry.key >= 1024 && v.geometry.key != 0xffff) ||
      (v.geometry.color >= 8 && v.geometry.color != 0xff) ||
      v.sound.reserved || v.sound.path[sizeof(v.sound.path) - 1]) return false;
  switch (v.sound.medium) {
    case Sound::Unset: case Sound::Snapshot: break;
    case Sound::Flash: case Sound::Card:
      if (v.sound.slot >= PresetCatalog::kCapacity) return false;
      break;
    case Sound::Sampler:
      if (!SamplerLibrary::validSource(v.sound.slot) ||
          (v.sound.slot % SamplerLibrary::kFlashSource >= SamplerLibrary::kFirstStored &&
           !SamplerLibrary::instrumentPath(v.sound.path))) return false;
      break;
    default: return false;
  }
  if (v.arp[Arpeggio::Bpm10]) {
    Arpeggio::Config config;
    for (unsigned i = 0; i < Arpeggio::kWords; ++i) {
      Arpeggio::setWord(config, i, v.arp[i]);
      if (Arpeggio::word(config, i) != v.arp[i]) return false;
    }
    if (!Arpeggio::valid(config) || config.values[Arpeggio::Enabled]) return false;
  }
  return true;
}
}
void begin() {
  current = {};
  payloadBytes = 0;
  armed = overdue = false;
  LittleFS.setConfig(LittleFSConfig().setAutoFormat(false));
  if (LittleFS.begin()) {
    if (!load(current)) {
      BatteryPolicy::Record prior;
      if (MainStorage::read("/power.bin", &prior, sizeof(prior))) BatteryPolicy::decode(prior, current.power);
    }
  }
  stored = current;
  ListeningLevels::link.load(current.levels);
}
const Values& get() { return current; }
void seedGeometry(const Geometry& geometry) {
  if (current.geometry.key == 0xffff) current.geometry = stored.geometry = geometry;
}
void seedArp(const Arpeggio::Config& config) {
  if (current.arp[Arpeggio::Bpm10]) return;
  for (unsigned i = 0; i < Arpeggio::kWords; ++i)
    current.arp[i] = stored.arp[i] = i == Arpeggio::Enabled ? 0 : Arpeggio::word(config, i);
}
static void edited() { editedAt = millis(); armed = true; overdue = false; }
template<class T> static void update(T& field, const T& value) {
  if (!memcmp(&field, &value, sizeof(T))) return;
  field = value;
  edited();
}
void set(uint8_t Values::*field, uint8_t value) { update(current.*field, value); }
// Around the sound, in place: a copy of every setting is a lot of core 0's stack.
void restoreDefaults() {
  static const Values defaults;
  constexpr size_t after = offsetof(Values, geometry);
  static_assert(offsetof(Values, arp) == 0 && offsetof(Values, sound) == sizeof(Values::arp) && after == offsetof(Values, sound) + sizeof(Sound));
  const uint16_t levels = current.levels;
  const uint8_t turn = current.turn, profileSound = current.profileSound, factorySounds = current.factorySounds;
  memcpy(current.arp, defaults.arp, sizeof(current.arp));
  memcpy(reinterpret_cast<uint8_t*>(&current) + after, reinterpret_cast<const uint8_t*>(&defaults) + after, sizeof(Values) - after);
  current.levels = levels;
  current.turn = turn;
  current.profileSound = profileSound;
  current.factorySounds = factorySounds;
  edited();
}
void rememberLevels(uint16_t levels) { update(current.levels, levels); }
void rememberPower(const BatteryPolicy::Settings& power) { update(current.power, power); }
void rememberGeometry(const Geometry& geometry, int transpose) {
  update(current.geometry, geometry);
  update(current.transpose, int16_t(transpose));
}
void rememberStick(const StickJobs::Config& config) { if (config.valid()) update(current.stick, config); }
void rememberJi(const DynamicTuning::SoundSettings& settings) { update(current.jiMine, settings); }
void rememberMidi(const MidiOutput::Config& config) { update(current.midi, config); }
void rememberMidiIn(const MidiIn::Config& config) { if (config.valid()) update(current.midiIn, config); }
bool pending() { return memcmp(&current, &stored, sizeof(current)) != 0; }
bool powerStored() { return current.power == stored.power; }
void usbAttached(uint32_t now) {
  if (pending() && now - editedAt >= kWindowEndMs) { editedAt = now; armed = true; }
}
bool due(uint32_t now) {
  const uint32_t age = now - editedAt;
  // A window that closed with the change unwritten: play or a tool was in the way throughout.
  if (age >= kWindowEndMs) { overdue |= armed && pending(); armed = false; }
  return armed && age >= kDebounceMs && pending();
}
bool overdueSave() { return overdue && pending(); }
bool save() {
  armed = overdue = false; // A failed write waits for the next edit or orderly standby.
  if (!pending()) return true;
  if (!LittleFS.begin() || !valid(current)) return false;
  if (!payloadBytes) {
    if (LittleFS.exists(kPath) && !MainStorage::rename(kPath, kSetAside)) return false;
    payloadBytes = sizeof(Values);
  }
  Header header;
  header.bytes = payloadBytes;
  memcpy(image, &header, sizeof(header));
  memcpy(image + sizeof(header), &current, sizeof(current));
  const size_t bytes = sizeof(header) + payloadBytes + sizeof(uint32_t);
  const uint32_t crc = AudioUpdateProtocol::crc32(image, bytes - sizeof(crc));
  memcpy(image + bytes - sizeof(crc), &crc, sizeof(crc));
  const uint32_t start = time_us_32();
  ++writeCount;
  const bool ok = MainStorage::publish(kPath, kTemporary, image, bytes, true);
  if (ok) stored = current;
  maxUs = std::max(maxUs, uint32_t(time_us_32() - start));
  return ok;
}
unsigned writes() { return writeCount; }
uint32_t maxWriteUs() { return maxUs; }
namespace {
constexpr unsigned kRatioChoices = sizeof(Values::ratioChoices);
static_assert(sizeof(Values::ratioTunings) / sizeof(uint32_t) == kRatioChoices, "One tuning for each choice");
uint32_t ratioTuning(const uint8_t* id) { return AudioUpdateProtocol::crc32(id, 16); }
}
uint8_t ratioChoice(const uint8_t* tuning) {
  const uint32_t id = ratioTuning(tuning);
  for (unsigned i = 0; i < kRatioChoices; ++i)
    if (current.ratioChoices[i] && current.ratioTunings[i] == id) return current.ratioChoices[i];
  return 0;
}
// Changed in place: a copy of every setting is a lot of core 0's stack.
void rememberRatios(const uint8_t* tuning, uint8_t choice) {
  if (ratioChoice(tuning) == choice) return;
  const uint32_t id = ratioTuning(tuning);
  auto& choices = current.ratioChoices;
  auto& tunings = current.ratioTunings;
  unsigned at = 0;  // Its place, or the last: the tuning chosen for longest ago gives way.
  while (at + 1 < kRatioChoices && !(choices[at] && tunings[at] == id)) ++at;
  if (choice) {
    for (; at; --at) { choices[at] = choices[at - 1]; tunings[at] = tunings[at - 1]; }
    choices[0] = choice; tunings[0] = id;
  } else {
    for (; at + 1 < kRatioChoices; ++at) { choices[at] = choices[at + 1]; tunings[at] = tunings[at + 1]; }
    choices[at] = 0; tunings[at] = 0;
  }
  edited();
}
void rememberArp(const Arpeggio::Config& config) {
  bool changed = false;
  for (unsigned i = 0; i < Arpeggio::kWords; ++i) {
    const uint32_t word = i == Arpeggio::Enabled ? 0 : Arpeggio::word(config, i);
    if (current.arp[i] == word) continue;
    current.arp[i] = word;
    changed = true;
  }
  if (changed) edited();
}
void rememberSound(uint8_t medium, uint16_t slot, PresetCatalog::Identity id, const char* path) {
  Sound next;
  next.medium = medium;
  next.slot = slot;
  next.id = id;
  if (path) {
    if (!SamplerLibrary::instrumentPath(path)) return;
    memcpy(next.path, path, strlen(path) + 1);
  } else if (medium == Sound::Sampler && slot % SamplerLibrary::kFlashSource >= SamplerLibrary::kFirstStored) {
    return;
  }
  update(current.sound, next);
  set(&Values::profileSound, 0);
}
}
