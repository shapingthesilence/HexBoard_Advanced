#include "profiles.h"
#include "device_menu.h"
#include "dynamic_tuning.h"
#include "main_storage.h"
#include "midi_output.h"
#include "performance.h"
#include "performance_controls.h"
#include "power_control.h"
#include "sketch_setup.h"
#include "synth_output.h"
#include "user_settings.h"
#include "web_control.h"
#include "startup_patch.h"

#include <Arduino.h>
#include <LittleFS.h>
#include <memory>
#include <stddef.h>
#include <type_traits>

namespace Profiles {
namespace {
// On disk: this header, `bytes` of Record, then the profile's own copy of an
// unsaved sound (a preset file's bytes, as a Sketchbook idea keeps one). Record
// only grows at its end: a shorter one loads with the newer fields as they are here.
struct Header { uint32_t magic = 0x31465048; uint16_t version = 1, bytes = 0; uint32_t soundBytes = 0, crc = 0; };  // HPF1; crc: of the record.
struct Record {
  char name[kNameBytes] = {};
  uint8_t named = 0;       // The player gave the name; saving here again keeps it.
  uint8_t synth = 0;       // The synth was on.
  uint8_t ownSound = 0;    // The sound is the copy below, not `choice`.
  char sound[kTextBytes] = {}, tuning[kTextBytes] = {}, layout[kTextBytes] = {}, scale[kTextBytes] = {};
  SynthOutput::SoundChoice choice;
  uint32_t signature = 0;  // ownSound: the sound as it was playing.
  uint8_t ids[3][16] = {};
  uint16_t key = 0;
  uint8_t color = 0, lock = 0;
  uint8_t spare = 0;
  uint8_t engine = 0, ratios = 0, dynamicJi = 0;
  DynamicTuning::SoundSettings jiSound, jiMine;
  uint8_t jiOwn = 0, usbMidi = 1, trsMidiOff = 0, metronomeBeats = 4;
  uint8_t metronomeLevel = 60, glidePedal = 0, pedal = 0, pedalReversed = 0;
  uint16_t pedalLow = 0, pedalHigh = 4095;
  uint32_t arp[Arpeggio::kWords] = {};
  int16_t transpose = 0;
  uint16_t spare2 = 0;
};
static_assert(std::is_trivially_copyable<Record>::value, "Stored as it is");
static_assert(offsetof(Record, choice) == 100 && offsetof(Record, signature) == 120 && offsetof(Record, jiSound) == 180 && offsetof(Record, arp) == 240 &&
              sizeof(Record) == 244 + 4 * Arpeggio::kWords, "Stored without padding: append only");
constexpr unsigned kMaxRecordBytes = 2048;
constexpr const char* kTemporary = "/profile.tmp";
constexpr uint32_t kLoadMs = 25000;

Info infos[kCount];
Record record;                 // One work area: too large for core 0's stack.
Record loaded;                 // The profile being loaded.
uint32_t changes = 1, startedAt = 0;
int pendingLoad = -1;
const char* notice = "";

void pathOf(unsigned index, char (&path)[16]) { snprintf(path, sizeof(path), "/profile-%u.hpf", index + 1); }
template<size_t N> void copyText(char (&to)[N], const char* from) { snprintf(to, N, "%s", from ? from : ""); }

bool readHeader(File& f, Header& h) {
  const Header expected;
  return f && f.read(reinterpret_cast<uint8_t*>(&h), sizeof(h)) == sizeof(h) && h.magic == expected.magic && h.version == expected.version &&
         h.bytes >= sizeof(Record) - sizeof(Record::arp) && h.bytes <= kMaxRecordBytes && h.soundBytes <= SynthOutput::kIdeaSoundBytes &&
         f.size() == sizeof(h) + h.bytes + h.soundBytes;
}
// f is left at the sound's first byte.
bool readRecord(File& f, Header& h, Record& out) {
  if (!readHeader(f, h)) return false;
  new (&out) Record();
  uint32_t crc = ~0u;
  uint8_t chunk[32];
  for (unsigned at = 0; at < h.bytes;) {
    const unsigned n = std::min<unsigned>(sizeof(chunk), h.bytes - at);
    if (f.read(chunk, n) != n) return false;
    crc = StartupPatch::checksum(chunk, n, crc);
    if (at < sizeof(out)) memcpy(reinterpret_cast<uint8_t*>(&out) + at, chunk, std::min<size_t>(n, sizeof(out) - at));
    at += n;
  }
  if (~crc != h.crc) return false;
  out.name[sizeof(out.name) - 1] = out.sound[sizeof(out.sound) - 1] = out.tuning[sizeof(out.tuning) - 1] = 0;
  out.layout[sizeof(out.layout) - 1] = out.scale[sizeof(out.scale) - 1] = 0;
  return validName(out.name) && out.color < 8 && out.key < 1024 && DynamicTuning::valid(out.jiSound) && DynamicTuning::valid(out.jiMine);
}
bool read(unsigned index, Record& out) {
  char path[16]; pathOf(index, path);
  if (!LittleFS.begin()) return false;
  File f = LittleFS.open(path, "r");
  Header h;
  const bool ok = readRecord(f, h, out);
  f.close();
  return ok;
}
void show(unsigned index, const Record* from) {
  auto& i = infos[index];
  i = Info{};
  if (from) {
    i.used = true;
    copyText(i.name, from->name); copyText(i.sound, from->sound); copyText(i.tuning, from->tuning); copyText(i.layout, from->layout); copyText(i.scale, from->scale);
  }
  ++changes;
}
// Writes `record`, then its sound from memory or from the file it had. The
// profile in place stays until the new one is whole.
bool publish(unsigned index, const uint8_t* sound, unsigned soundBytes, File* from = nullptr) {
  char path[16]; pathOf(index, path);
  Header h; h.bytes = sizeof(Record); h.soundBytes = soundBytes;
  h.crc = ~StartupPatch::checksum(reinterpret_cast<const uint8_t*>(&record), sizeof(record), ~0u);
  MainStorage::remove(kTemporary);
  File f = MainStorage::create(kTemporary);
  bool ok = f && f.write(reinterpret_cast<const uint8_t*>(&h), sizeof(h)) == sizeof(h) &&
            f.write(reinterpret_cast<const uint8_t*>(&record), sizeof(record)) == sizeof(record);
  if (ok && sound) ok = f.write(sound, soundBytes) == soundBytes;
  uint8_t chunk[32];
  for (unsigned at = 0; ok && from && at < soundBytes;) {
    const unsigned n = std::min<unsigned>(sizeof(chunk), soundBytes - at);
    ok = from->read(chunk, n) == n && f.write(chunk, n) == n;
    at += n;
  }
  f.close();
  if (from) from->close();
  if (ok) ok = MainStorage::rename(kTemporary, path);
  if (!ok) MainStorage::remove(kTemporary);
  return ok;
}
// The sound and its tuning, both kept readable in 16 characters.
void nameRecord() {
  constexpr unsigned kLetters = kNameBytes - 1, kShortest = 7;
  const unsigned tuning = unsigned(strlen(record.tuning)), sound = unsigned(strlen(record.sound));
  if (tuning && tuning + 1 + kShortest <= kLetters) {
    unsigned n = std::min(sound, kLetters - 1 - tuning);
    while (n && record.sound[n - 1] == ' ') --n;
    snprintf(record.name, sizeof(record.name), "%.*s %s", int(n), record.sound, record.tuning);
  } else {
    unsigned n = std::min(sound, kLetters);
    while (n && record.sound[n - 1] == ' ') --n;
    snprintf(record.name, sizeof(record.name), "%.*s", int(n), record.sound);
  }
  for (char* c = record.name; *c; ++c) if (*c < 32 || *c > 126) *c = '?';
  if (!validName(record.name)) copyText(record.name, "Profile");
}
const char* engineName(MusicalSpi::Instrument i) {
  return i == MusicalSpi::Instrument::Wavetable ? "LunaWave" : i == MusicalSpi::Instrument::Sampler ? "EmberTape" : "SkyBow";
}
// Sounds of this kind are read by the preset loader, like an idea's own.
unsigned soundSize(uint16_t id, uint8_t& engine) {
  const unsigned index = id - SynthOutput::kProfileSounds;
  if (index >= kCount || !read(index, record) || !record.ownSound) return 0;
  engine = record.engine;
  char path[16]; pathOf(index, path);
  File f = LittleFS.open(path, "r"); Header h;
  const unsigned bytes = readHeader(f, h) ? h.soundBytes : 0;
  f.close();
  return bytes;
}
bool readSound(uint16_t id, unsigned offset, uint8_t* out, unsigned n) {
  const unsigned index = id - SynthOutput::kProfileSounds;
  if (index >= kCount) return false;
  char path[16]; pathOf(index, path);
  File f = LittleFS.open(path, "r"); Header h;
  const bool ok = readHeader(f, h) && offset <= h.soundBytes && n <= h.soundBytes - offset && f.seek(sizeof(h) + h.bytes + offset) && f.read(out, n) == n;
  f.close();
  return ok;
}
bool keysHeld() { return MidiOutput::anyHeld() || Performance::status().notes || Performance::status().running; }
void remember(unsigned index, bool ownSound) {
  UserSettings::set(&UserSettings::Values::profile, uint8_t(index + 1));
  UserSettings::set(&UserSettings::Values::profileSound, uint8_t(ownSound ? index + 1 : 0));
}
// What the sound and content do not carry, once both have arrived: a sound
// brings its own arpeggiator and Dynamic JI, and the profile's replace them.
void apply() {
  using Values = UserSettings::Values;
  const Record& r = loaded;
  static Arpeggio::Config arp;
  for (unsigned i = 0; i < Arpeggio::kWords; ++i) Arpeggio::setWord(arp, i, r.arp[i]);
  if (Performance::configure(arp)) UserSettings::rememberArp(arp);
  auto click = Performance::metronome(); click.beats = r.metronomeBeats; click.level = r.metronomeLevel;
  if (Performance::configureMetronome(click)) { UserSettings::set(&Values::metronomeBeats, click.beats); UserSettings::set(&Values::metronomeLevel, click.level); }
  DynamicTuning::setSound(r.jiSound);
  UserSettings::rememberJi(r.jiMine);
  UserSettings::set(&Values::jiOwn, r.jiOwn != 0); DynamicTuning::useOwn(r.jiOwn != 0, r.jiMine);
  UserSettings::set(&Values::dynamicJi, r.dynamicJi != 0); DynamicTuning::configure(r.dynamicJi != 0);
  if (DynamicTuning::ratios() != r.ratios) WebControl::chooseRatios(r.ratios);
  UserSettings::set(&Values::usbMidi, r.usbMidi != 0); MidiOutput::setUsb(r.usbMidi != 0);
  UserSettings::set(&Values::trsMidiOff, r.trsMidiOff != 0); MidiOutput::setTrs(!r.trsMidiOff);
  UserSettings::set(&Values::glidePedal, r.glidePedal != 0); PerformanceControls::useForGlide(r.glidePedal != 0);
  PerformanceControls::Config pedal; pedal.pedal = PerformanceControls::Pedal(r.pedal); pedal.invert = r.pedalReversed != 0; pedal.minimum = r.pedalLow; pedal.maximum = r.pedalHigh;
  if (PerformanceControls::configure(pedal)) PerformanceControls::save();
}
}  // namespace

bool validName(const char* name) {
  const size_t n = strnlen(name, kNameBytes);
  if (!n || n >= kNameBytes || name[0] == ' ' || name[n - 1] == ' ') return false;
  for (size_t i = 0; i < n; ++i) if (name[i] < 32 || name[i] > 126) return false;
  return true;
}
void begin() {
  for (unsigned i = 0; i < kCount; ++i) show(i, read(i, record) ? &record : nullptr);
  SynthOutput::setProfileSounds({soundSize, readSound});
}
const Info& info(unsigned index) { return infos[index < kCount ? index : 0]; }
unsigned current() { return UserSettings::get().profile; }
uint32_t revision() { return changes; }
bool loading() { return pendingLoad >= 0; }
const char* takeNotice() { const char* n = notice; notice = ""; return n; }

const char* save(unsigned index) {
  if (index >= kCount || loading() || SynthOutput::pending() || !PowerControl::flashAvailable()) return "Busy. Try again";
  // A place with a name of the player's keeps it.
  const bool named = infos[index].used && read(index, record) && record.named;
  char name[kNameBytes] = {};
  if (named) copyText(name, record.name);
  WebControl::Setup setup;
  if (!WebControl::activeSetup(setup)) return "Busy. Try again";
  new (&record) Record();
  memcpy(record.ids[0], setup.tuning, 16); memcpy(record.ids[1], setup.layout, 16); memcpy(record.ids[2], setup.scale, 16);
  record.key = setup.key; record.color = setup.color; record.lock = setup.lock; record.transpose = setup.transpose;
  copyText(record.tuning, WebControl::activeContentName(2)); copyText(record.layout, WebControl::activeContentName(1)); copyText(record.scale, WebControl::activeContentName(3));

  const auto instrument = SynthOutput::selectedInstrument();
  record.synth = SynthOutput::active(); record.engine = uint8_t(instrument);
  if (record.synth) record.choice = SynthOutput::selectedPreset();
  // A preset played with other voices or glide is kept as it sounds.
  if (record.choice && record.choice.medium != SynthOutput::kSamplerMedium && SynthOutput::glideChanged()) record.choice = {};
  unsigned soundBytes = 0;
  std::unique_ptr<uint8_t[]> sound;
  if (record.synth && !record.choice) {
    sound = SynthOutput::captureSound(soundBytes);
    if (!sound) return "Sound not ready";
    record.ownSound = 1; record.signature = SynthOutput::soundSignature();
  }
  const char* label = record.choice ? SynthOutput::selectedPresetName() : SynthOutput::loadedPresetName();
  copyText(record.sound, !record.synth ? "Synth off" : *label ? label : engineName(instrument));

  const auto& v = UserSettings::get();
  record.ratios = DynamicTuning::ratios(); record.dynamicJi = DynamicTuning::enabled();
  record.jiSound = DynamicTuning::sound(); record.jiMine = v.jiMine; record.jiOwn = v.jiOwn;
  record.usbMidi = v.usbMidi; record.trsMidiOff = v.trsMidiOff; record.glidePedal = v.glidePedal;
  const auto click = Performance::metronome(); record.metronomeBeats = click.beats; record.metronomeLevel = click.level;
  const auto& pedal = PerformanceControls::state().config;
  record.pedal = pedal.pedal; record.pedalReversed = pedal.invert; record.pedalLow = pedal.minimum; record.pedalHigh = pedal.maximum;
  for (unsigned i = 0; i < Arpeggio::kWords; ++i) record.arp[i] = Arpeggio::word(Performance::config(), i);

  if (named) { copyText(record.name, name); record.named = 1; } else nameRecord();
  if (!LittleFS.begin() || !publish(index, sound.get(), soundBytes)) return "Save failed";
  show(index, &record);
  remember(index, record.ownSound);
  return "";
}

const char* load(unsigned index) {
  const uint32_t now = millis();
  if (index >= kCount || !infos[index].used) return "Nothing saved here";
  if (keysHeld()) return "Release keys first";
  if (loading() || SynthOutput::auditionHeld() || !SketchSetup::keepable(now)) return "Busy. Try again";
  if (!read(index, loaded)) return "Profile unreadable";
  auto& want = SketchSetup::want(); want = SketchSetup::Want{};
  if (loaded.synth) {
    if (loaded.ownSound) {
      want.sound.slot = uint16_t(SynthOutput::kProfileSounds + index); want.sound.medium = SynthOutput::kIdeaSound;
      want.patch.signature = loaded.signature; want.patch.engine = loaded.engine;
    } else want.sound = loaded.choice;
  }
  memcpy(want.content.tuning, loaded.ids[0], 16); memcpy(want.content.layout, loaded.ids[1], 16); memcpy(want.content.scale, loaded.ids[2], 16);
  want.content.key = loaded.key; want.content.color = loaded.color; want.content.lock = loaded.lock; want.content.transpose = loaded.transpose;
  want.hasContent = true;
  notice = "";
  const char* result = SketchSetup::keep(now);
  if (!loaded.synth) {  // Saved with the synth off: no sound to bring, and it goes off.
    if (!strcmp(result, "Sound was edited")) result = "";
    if (SynthOutput::active()) SynthOutput::requestStop();
  }
  notice = result; pendingLoad = int(index); startedAt = now;
  return "";
}
void service(uint32_t now) {
  if (!loading()) return;
  static Arpeggio::Config waiting;
  const bool late = now - startedAt >= kLoadMs;
  if (!late && (!SketchSetup::keepable(now) || SynthOutput::pending() || WebControl::contentApplying() || DeviceMenu::pendingPresetPerformance(waiting) || keysHeld())) return;
  const unsigned index = unsigned(pendingLoad);
  pendingLoad = -1;
  if (const char* failed = SketchSetup::takeNotice(); *failed) notice = failed;
  if (late) { notice = "Load timed out"; return; }
  apply();
  // A sound that could not load leaves the one the board starts with alone.
  if (*notice) UserSettings::set(&UserSettings::Values::profile, uint8_t(index + 1));
  else { remember(index, loaded.synth && loaded.ownSound); notice = kLoaded; }
  ++changes;
}
const char* clear(unsigned index) {
  if (index >= kCount || !infos[index].used) return "Nothing saved here";
  if (loading() || !PowerControl::storageAvailable()) return "Busy. Try again";
  char path[16]; pathOf(index, path);
  if (!LittleFS.begin() || !MainStorage::remove(path)) return "Clear failed";
  show(index, nullptr);
  const auto& v = UserSettings::get();
  if (v.profile == index + 1) UserSettings::set(&UserSettings::Values::profile, 0);
  if (v.profileSound == index + 1) UserSettings::set(&UserSettings::Values::profileSound, 0);
  return "";
}
const char* rename(unsigned index, const char* name) {
  if (index >= kCount || !infos[index].used) return "Nothing saved here";
  if (!validName(name)) return "Invalid name";
  if (loading() || !PowerControl::storageAvailable()) return "Busy. Try again";
  char path[16]; pathOf(index, path);
  if (!LittleFS.begin()) return "Rename failed";
  File f = LittleFS.open(path, "r"); Header h;
  if (!readRecord(f, h, record)) { f.close(); return "Profile unreadable"; }
  copyText(record.name, name); record.named = 1;
  if (!publish(index, nullptr, h.soundBytes, &f)) return "Rename failed";
  show(index, &record);
  return "";
}
}  // namespace Profiles
