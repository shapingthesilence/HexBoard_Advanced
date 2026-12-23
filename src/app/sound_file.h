#pragma once
#include <algorithm>
#include <cstring>
#include <new>
#include "dynamic_tuning.h"
#include "synth_output.h"
#include "threshold_strike.h"
#include "../musical/arpeggiator.h"
#include "../synth/protocol.h"

// What a stored sound holds, and how it is written.
//
// A sound's settings are a run of sections: a tag, a byte count and that many
// bytes, padded to four. Reading starts from defaults and lets each section
// replace what it holds, so most changes need no conversion:
//  - A new setting goes at the end of its section. Sounds saved without it keep
//    its default, which must be what they sounded like before it existed.
//  - A new kind of thing takes a new tag. A sound without it keeps the default,
//    and firmware that does not know a tag skips it.
//  - A connection is listed by what it joins, never by its place in a table, so
//    a new source, control or effect moves nothing.
// Nothing is reordered or given another meaning under the same tag. A setting
// whose meaning must change takes a new tag, and the old tag's reader converts.
namespace SoundFile {
// Persistent IDs shared by presets, startup snapshots and ideas. Never reuse a tag.
enum class Tag : uint16_t {
  Parameters = 1,         // The engine's controls, 16-bit words.
  AssetNames = 2,         // Wavetable: the names its table and attack had.
  Modulator1 = 3,         // An envelope and LFO each, 16-bit words.
  Modulator2 = 4,         // An envelope and LFO each, 16-bit words.
  Routes = 5,             // Wavetable: RouteEntry.
  Modifiers = 6,          // Wavetable: ModifierEntry.
  Curves = 7,             // Wavetable: the matrix curves, 16-bit words.
  Connections = 8,        // Physical Strings: ConnectionEntry.
  Pitch = 9,              // Physical Strings: its pitch offset, one 16-bit word.
  Sample = 10,            // Physical Strings: the recording it plays, SampleState's fields.
  RackOrder = 11,         // Effect ids, a byte each.
  RackValues = 12,        // Four 16-bit words a row.
  RackSteps = 13,         // Volume Steps, 16-bit words.
  RackConnections = 14,   // RackEntry.
  Velocity = 15,          // Fields, 32 bits each.
  Mono = 16,              // Fields, 32 bits each.
  Performance = 17,       // Arpeggiator settings, 32 bits each.
  PerformanceSteps = 18,  // Arpeggiator steps, 32 bits each.
  PhysicalMatrixData = 20, // SkyBow route curves, modifiers and shared curves.
  StringModes = 21,       // Touch node, partner interval and pickup model.
  DynamicJi = 19,         // Its fields, 32 bits each.
};
struct SectionHeader { uint16_t tag, bytes; };
constexpr unsigned padded(unsigned bytes) { return (bytes + 3) & ~3u; }

// Sources are Modulation::Source ids throughout. A rack control is its place
// in the rack's values: row * 4 + column.
struct RouteEntry { uint8_t slot, source, destination, curve, range, reserved[3]; int32_t depth; };
struct ModifierEntry { uint8_t slot, source, curve, onRack, control, controlSource; int16_t depth; };  // Off the rack, control is the route's slot.
struct ConnectionEntry { uint8_t control, source, range, reserved; int32_t depth; };
struct RackEntry { uint8_t control, source, reserved[2]; int32_t word; };
static_assert(sizeof(RouteEntry) == 12 && sizeof(ModifierEntry) == 8 && sizeof(ConnectionEntry) == 8 && sizeof(RackEntry) == 8, "Stored entries");

// ---- Sounds in memory ----
struct Sound {  // What both engines' sounds hold.
  MusicalSpi::FxRack effects;
  ThresholdStrike::Config velocity;
  MonoSynth::Config mono;
  Arpeggio::Config performance;
  DynamicTuning::SoundSettings ji;
  bool hasJi = true;  // A sound without settings leaves Dynamic JI to its defaults.
  bool valid() const {
    return mono.valid() && Arpeggio::valid(performance) && DynamicTuning::valid(ji) && uint8_t(velocity.engine.kind) <= uint8_t(VelocityEngine::Fixed) &&
           MusicalSpi::validFxOrder(MusicalSpi::fxOrder(effects)) && MusicalSpi::validFxValues(effects) &&
           SynthFx::validRoutes([&](unsigned t, unsigned s) { return effects.routes[t][s]; });
  }
};
struct Wavetable : Sound {
  WavetableSynth::Patch patch;
  SynthOutput::AssetNames names;
  bool valid() const { return Sound::valid() && WavetableSynth::valid(patch); }
};
struct Physical : Sound {
  uint16_t values[MusicalSpi::kPhysicalParameters] = {};
  int32_t routes[MusicalSpi::kPhysicalParameters * 3] = {}, tilt[MusicalSpi::kTiltRoutes] = {};
  uint16_t settings[MusicalSpi::kModSettings] = {};
  int32_t modulation[MusicalSpi::kModRoutes] = {}, controllers[MusicalSpi::kPhysicalParameters * 2] = {};
  SynthOutput::SampleState sample;
  PhysicalMatrix::Patch matrix;
  // frames: the recording's length, in the file or on the board.
  bool valid(unsigned frames) const {
    if (!matrix.valid() || !Sound::valid() || frames != sample.length || frames > SampleProtocol::kFrames || sample.uploading || (sample.enabled && !frames) || !SampleProtocol::validLoop(sample.loop, frames)) return false;
    for (unsigned i = 0; i < MusicalSpi::kPhysicalParameters * 3; ++i) if (!Modulation::validWord(routes[i], Modulation::fromPhysical(i % 3))) return false;
    for (unsigned i = 0; i < MusicalSpi::kTiltRoutes; ++i) if (!Modulation::validWord(tilt[i], Modulation::fromPhysical(i % 2 + 3))) return false;
    for (unsigned i = 0; i < MusicalSpi::kModRoutes; ++i) if (!Modulation::validWord(modulation[i], Modulation::fromPhysical(i % 2 + 5))) return false;
    for (unsigned i = 0; i < MusicalSpi::kPhysicalParameters * 2; ++i) if (!MusicalSpi::validControllerRoute(i / 2, i % 2, controllers[i])) return false;
    for (unsigned i = 0; i < MusicalSpi::kModSettings; ++i) if (!MusicalSpi::validModSetting(i, settings[i])) return false;
    return true;
  }
};

// Physical Strings keeps its depths in five tables, as they were added. These
// find one by the control and source it joins; kPitchControl is its pitch.
constexpr unsigned kCoarseControl = 254, kPitchControl = 255;
struct Depth { int32_t value = 0; unsigned range = 0; };
inline int32_t* routeWord(Physical& p, unsigned control, unsigned source) {
  return source < 3 ? &p.routes[control * 3 + source] : source < 5 ? &p.tilt[control * 2 + source - 3] : source < 7 ? &p.modulation[control * 2 + source - 5] : &p.controllers[control * 2 + source - 7];
}
inline Depth depthOf(Physical& p, unsigned control, unsigned source) {
  using namespace PhysicalPitch;
  if (control == kCoarseControl) return {int32_t(p.settings[kCoarseRoutes+source])-int32_t(kNeutral),coarseRange(p.settings,source)};
  if (control != kPitchControl && source < 9) { const int32_t word = *routeWord(p, control, source); return {Modulation::wordDepth(word), Modulation::wordRange(word)}; }
  const unsigned word = control == kPitchControl ? pitchRouteWord(source) : source == kSpringSource ? kSpringRoutes + control : secondRouteWord(control, source - kSecondSource);
  const unsigned range = control == kPitchControl ? storedRange(p.settings, pitchRangeIndex(source)) : source == kSpringSource ? 0 : storedRange(p.settings, secondRangeIndex(control, source - kSecondSource));
  return {int32_t(p.settings[word]) - int32_t(kNeutral), range};
}
inline void setDepth(Physical& p, unsigned control, unsigned source, Depth d) {
  using namespace PhysicalPitch;
  if (control == kCoarseControl) {
    p.settings[kCoarseRoutes+source]=uint16_t(d.value+int32_t(kNeutral));
    auto& word=p.settings[kCoarseRanges+source/8];
    const unsigned shift=2*(source%8);
    word=uint16_t((word&~(3u<<shift))|(d.range<<shift));return;
  }
  if (control != kPitchControl && source < 9) { *routeWord(p, control, source) = Modulation::depthWord(d.value, d.range); return; }
  const unsigned word = control == kPitchControl ? pitchRouteWord(source) : source == kSpringSource ? kSpringRoutes + control : secondRouteWord(control, source - kSecondSource);
  p.settings[word] = uint16_t(d.value + int32_t(kNeutral));
  if (control != kPitchControl && source == kSpringSource) return;
  const unsigned at = control == kPitchControl ? pitchRangeIndex(source) : secondRangeIndex(control, source - kSecondSource);
  uint16_t& packed = p.settings[kRanges + at / 8];
  packed = uint16_t((packed & ~(3u << (2 * (at % 8)))) | (d.range & 3) << (2 * (at % 8)));
}

// ---- Fields stored 32 bits each, in this order: add to the end. ----
template<class F> void fields(ThresholdStrike::Config& v, F f) {
  auto& e = v.engine;
  f(e.kind); f(e.window); f(e.fixed_velocity); f(e.curve); f(e.soft_speed); f(e.hard_speed); f(e.soft_distance); f(e.hard_distance); f(e.soft_peak); f(e.hard_peak); f(e.gesture_drop); f(e.pulse_us);
  f(v.low_travel16); f(v.high_travel16); f(v.release_travel16); f(v.hard_speed_um_s); f(v.soft_speed_um_s); f(v.curve); f(v.curve_mode); f(v.pressure_mode); f(v.pressure_start_travel16);
  // A three-point pressure curve was stored here; sounds no longer carry one.
  uint16_t retired[3] = {16384, 32768, 49151};
  for (auto& c : retired) f(c);
  f(v.pressure_full_end16); f(v.pressure_damper_end16); f(v.min_velocity); f(v.max_velocity);
}
template<class F> void fields(MonoSynth::Config& m, F f) { f(m.flags); f(m.glideMs); f(m.poly); }
template<class F> void fields(DynamicTuning::SoundSettings& j, F f) { f(j.movement); f(j.drift); f(j.leader); f(j.purity); f(j.glideMs); for (auto& r : j.routes) f(r); f(j.shareComma); }
template<class F> void fields(SynthOutput::SampleState& s, F f) { f(s.length); f(s.crc); f(s.enabled); f(s.gain); f(s.direct); f(s.loop.start); f(s.loop.end); f(s.loop.crossfade); f(s.loop.mode); }

// ---- Writing: once without a buffer for the size, then into one that size. ----
class Writer {
 public:
  explicit Writer(uint8_t* out) : out_(out) {}
  unsigned size() const { return at_; }
  void section(Tag tag, const void* bytes, unsigned n) { const SectionHeader h{uint16_t(tag), uint16_t(n)}; raw(&h, sizeof(h)); raw(bytes, n); pad(); }
  void words(Tag tag, const uint16_t* w, unsigned n) { section(tag, w, 2 * n); }
  template<class T> void fieldsOf(Tag tag, T& from) {
    unsigned n = 0; fields(from, [&](auto&) { n += 4; });
    const SectionHeader h{uint16_t(tag), uint16_t(n)}; raw(&h, sizeof(h));
    fields(from, [&](auto& v) { const uint32_t w = uint32_t(int32_t(v)); raw(&w, 4); });
  }
  // each(add) calls add(entry) for every entry.
  template<class Each> void list(Tag tag, Each each) {
    const unsigned start = at_; SectionHeader h{uint16_t(tag), 0}; raw(&h, sizeof(h));
    each([&](const auto& entry) { raw(&entry, sizeof(entry)); });
    h.bytes = uint16_t(at_ - start - sizeof(h)); if (out_) memcpy(out_ + start, &h, sizeof(h));
  }
 private:
  void raw(const void* bytes, unsigned n) { if (out_) memcpy(out_ + at_, bytes, n); at_ += n; }
  void pad() { while (at_ % 4) { if (out_) out_[at_] = 0; ++at_; } }
  uint8_t* out_; unsigned at_ = 0;
};
inline void writeCommon(Writer& w, Sound& s) {
  w.section(Tag::RackOrder, s.effects.order, sizeof(s.effects.order));
  w.words(Tag::RackValues, &s.effects.values[0][0], sizeof(s.effects.values) / 2);
  w.words(Tag::RackSteps, s.effects.steps, MusicalSpi::kVolumeSteps);
  w.list(Tag::RackConnections, [&](auto add) {
    for (unsigned t = 0; t < SynthFx::kTargets; ++t) for (unsigned i = 0; i < SynthFx::kSources; ++i)
      if (const int32_t word = s.effects.routes[t][i]) add(RackEntry{uint8_t(SynthFx::kTargetIds[t]), uint8_t(SynthFx::sourceOf(i)), {}, word});
  });
  w.fieldsOf(Tag::Velocity, s.velocity);
  w.fieldsOf(Tag::Mono, s.mono);
  w.list(Tag::Performance, [&](auto add) { for (unsigned i = 0; i < Arpeggio::kSettings; ++i) add(Arpeggio::word(s.performance, i)); });
  w.list(Tag::PerformanceSteps, [&](auto add) { for (unsigned i = 0; i < Arpeggio::kSteps; ++i) add(Arpeggio::word(s.performance, Arpeggio::kSettings + i)); });
  if (s.hasJi) w.fieldsOf(Tag::DynamicJi, s.ji);
}
inline unsigned write(Wavetable& s, uint8_t* out) {
  using namespace WavetableSynth;
  Writer w(out); Patch& p = s.patch;
  w.words(Tag::Parameters, p.parameters, kParameters);
  w.section(Tag::AssetNames, &s.names, sizeof(s.names));
  w.words(Tag::Modulator1, p.mod[0], kModSettings); w.words(Tag::Modulator2, p.mod[1], kModSettings);
  w.list(Tag::Routes, [&](auto add) {
    for (unsigned i = 0; i < kRoutes; ++i) if (const auto& r = p.routes[i]; r.source != SourceCount)
      add(RouteEntry{uint8_t(i), uint8_t(r.source), uint8_t(r.destination), uint8_t(routeCurve(p, i)), uint8_t(routeRange(p, i)), {}, r.depth});
  });
  w.list(Tag::Modifiers, [&](auto add) {
    for (unsigned i = 0; i < kModifiers; ++i) if (const auto& m = p.modifiers[i]; m.source != SourceCount) {
      const unsigned c = connection(m), rack = c - kRackConnection; const bool onRack = c >= kRackConnection;
      add(ModifierEntry{uint8_t(i), uint8_t(m.source), uint8_t(m.curve), uint8_t(onRack), uint8_t(onRack ? SynthFx::kTargetIds[rack / SynthFx::kSources] : c),
                        uint8_t(onRack ? SynthFx::sourceOf(rack % SynthFx::kSources) : SourceCount), int16_t(m.depth)});
    }
  });
  w.words(Tag::Curves, &p.curves[0][0], kMatrixCurves * kCurveWords);
  writeCommon(w, s);
  return w.size();
}
inline unsigned write(Physical& s, uint8_t* out) {
  using namespace PhysicalPitch;
  Writer w(out);
  w.words(Tag::Parameters, s.values, MusicalSpi::kPhysicalParameters);
  w.words(Tag::Modulator1, s.settings, Modulators::kSettings); w.words(Tag::Modulator2, s.settings + kSecondMod, Modulators::kSettings);
  const uint16_t pitch[]={s.settings[kPitch],s.settings[kCoarse]};
  w.words(Tag::Pitch,pitch,pitch[1]==kSemitones?1:2);
  w.list(Tag::Connections, [&](auto add) {
    for (unsigned i = 0; i < MusicalSpi::kPhysicalParameters+2; ++i) for (unsigned source = 0; source < Modulation::kPhysicalSources; ++source) {
      const unsigned control = i < MusicalSpi::kPhysicalParameters ? i : i==MusicalSpi::kPhysicalParameters?kPitchControl:kCoarseControl; const Depth d = depthOf(s, control, source);
      if (d.value || d.range) add(ConnectionEntry{uint8_t(control), uint8_t(Modulation::fromPhysical(source)), uint8_t(d.range), 0, d.value});
    }
  });
  w.fieldsOf(Tag::Sample, s.sample);
  unsigned end=kSettings;
  while(end>kTouchNode && s.settings[end-1]==MusicalSpi::defaultModSetting(end-1))--end;
  if(end>kTouchNode)w.words(Tag::StringModes,s.settings+kTouchNode,end-kTouchNode);
  if(!s.matrix.empty())w.words(Tag::PhysicalMatrixData,s.matrix.words,PhysicalMatrix::kWords);
  writeCommon(w, s);
  return w.size();
}

// ---- Reading ----
// Playback may skip newer data. Before replacing a file, use the same
// decoder but require it to understand every section and connection.
enum class ReadMode { Play, Replace };
struct Section {
  Tag tag; const uint8_t* bytes; unsigned size;
  mutable bool understood = true;
  void into(void* to, unsigned n) const { if (size > n) understood = false; memcpy(to, bytes, std::min(n, size)); }  // What a shorter section lacks keeps its default.
  void words(uint16_t* to, unsigned n) const { if (size % 2) understood = false; into(to, 2 * n); }
  template<class T> void fieldsOf(T& to) const {
    unsigned at = 0;
    fields(to, [&](auto& v) { if (at + 4 <= size) { uint32_t w; memcpy(&w, bytes + at, 4); v = std::remove_reference_t<decltype(v)>(w); } at += 4; });
    if (size > at || size % 4) understood = false;
  }
  template<class Entry, class F> void each(F f) const { if (size % sizeof(Entry)) understood = false; for (unsigned at = 0; at + sizeof(Entry) <= size; at += sizeof(Entry)) { Entry e; memcpy(&e, bytes + at, sizeof(e)); f(e); } }
};
// Calls take(section) for each; false if the sections do not fill the bytes.
template<class Take> bool sections(const uint8_t* bytes, unsigned size, Take take, ReadMode mode = ReadMode::Play) {
  for (unsigned at = 0; at < size;) {
    SectionHeader h; if (size - at < sizeof(h)) return false;
    memcpy(&h, bytes + at, sizeof(h)); at += sizeof(h);
    if (padded(h.bytes) > size - at) return false;
    const Section section{Tag(h.tag), bytes + at, h.bytes};
    take(section);
    if (mode == ReadMode::Replace && !section.understood) return false;
    at += padded(h.bytes);
  }
  return true;
}
inline int rackSource(unsigned id) { for (unsigned i = 0; i < SynthFx::kSources; ++i) if (SynthFx::sourceOf(i) == id) return int(i); return -1; }
inline int physicalSource(unsigned id) { for (unsigned i = 0; i < Modulation::kPhysicalSources; ++i) if (Modulation::fromPhysical(i) == id) return int(i); return -1; }
// A connection this firmware does not have is left out; the rest still load.
inline void readCommon(const Section& in, Sound& s) {
  switch (in.tag) {
    case Tag::RackOrder: in.into(s.effects.order, sizeof(s.effects.order)); break;
    case Tag::RackValues: in.words(&s.effects.values[0][0], sizeof(s.effects.values) / 2); break;
    case Tag::RackSteps: in.words(s.effects.steps, MusicalSpi::kVolumeSteps); break;
    case Tag::RackConnections: in.each<RackEntry>([&](const RackEntry& e) { const int t = SynthFx::target(e.control), source = rackSource(e.source); if (t >= 0 && source >= 0) s.effects.routes[t][source] = e.word; else in.understood = false; }); break;
    case Tag::Velocity: in.fieldsOf(s.velocity); break;
    case Tag::Mono: in.fieldsOf(s.mono); break;
    case Tag::Performance: { unsigned i = 0; in.each<uint32_t>([&](uint32_t w) { if (i < Arpeggio::kSettings) Arpeggio::setWord(s.performance, i++, w); else in.understood = false; }); break; }
    case Tag::PerformanceSteps: { unsigned i = 0; in.each<uint32_t>([&](uint32_t w) { if (i < Arpeggio::kSteps) Arpeggio::setWord(s.performance, Arpeggio::kSettings + i++, w); else in.understood = false; }); break; }
    case Tag::DynamicJi: in.fieldsOf(s.ji); break;
    default: in.understood = false; break;
  }
}
// s is freshly made. False if the bytes are not sections or lack the engine's
// controls; the caller still checks valid().
inline bool read(const uint8_t* bytes, unsigned size, Wavetable& s, ReadMode mode = ReadMode::Play) {
  using namespace WavetableSynth;
  Patch& p = s.patch; bool found = false;
  new (&p) Patch(initial());  // In place: core 0's stack has no room for a patch.
  std::fill_n(p.routes, kRoutes, Route{}); std::fill_n(p.modifiers, kModifiers, Modifier{});
  const bool whole = sections(bytes, size, [&](const Section& in) {
    switch (in.tag) {
      case Tag::Parameters: in.words(p.parameters, kParameters); found = true; break;
      case Tag::AssetNames: in.into(&s.names, sizeof(s.names)); s.names.table[sizeof(s.names.table) - 1] = s.names.attack[sizeof(s.names.attack) - 1] = 0; break;
      case Tag::Modulator1: in.words(p.mod[0], kModSettings); break;
      case Tag::Modulator2: in.words(p.mod[1], kModSettings); break;
      case Tag::Routes: in.each<RouteEntry>([&](const RouteEntry& e) {
        if (e.slot < kRoutes && e.source < SourceEnd && e.destination < kParameters && e.curve <= kMatrixCurves && e.range < Modulation::RangeCount) { p.routes[e.slot] = {e.source, e.destination, e.depth}; setRouteReading(p, e.slot, e.curve, e.range); }
        else in.understood = false;
      }); break;
      case Tag::Modifiers: in.each<ModifierEntry>([&](const ModifierEntry& e) {
        const int t = SynthFx::target(e.control), source = SoundFile::rackSource(e.controlSource);
        if (e.slot >= kModifiers || e.source >= SourceEnd || e.curve > kMatrixCurves || (e.onRack ? t < 0 || source < 0 : e.control >= kRoutes)) { in.understood = false; return; }
        p.modifiers[e.slot] = Modifier(e.onRack ? kRackConnection + unsigned(t) * SynthFx::kSources + unsigned(source) : e.control, e.source, e.curve, e.depth);
      }); break;
      case Tag::Curves: in.words(&p.curves[0][0], kMatrixCurves * kCurveWords); break;
      default: readCommon(in, s);
    }
  }, mode);
  // A modifier of a route that was left out goes with it.
  for (auto& m : p.modifiers) if (m.source != SourceCount && connection(m) < kRoutes && p.routes[connection(m)].source == SourceCount) m = Modifier{};
  return whole && found;
}
inline bool read(const uint8_t* bytes, unsigned size, Physical& s, ReadMode mode = ReadMode::Play) {
  using namespace PhysicalPitch;
  bool found = false;
  s.matrix={};
  std::copy_n(MusicalSpi::kPhysicalDefaults, MusicalSpi::kPhysicalParameters, s.values);
  for (unsigned i = 0; i < MusicalSpi::kModSettings; ++i) s.settings[i] = MusicalSpi::defaultModSetting(i);
  const bool whole = sections(bytes, size, [&](const Section& in) {
    switch (in.tag) {
      case Tag::Parameters: in.words(s.values, MusicalSpi::kPhysicalParameters); found = true; break;
      case Tag::Modulator1: in.words(s.settings, Modulators::kSettings); break;
      case Tag::Modulator2: in.words(s.settings + kSecondMod, Modulators::kSettings); break;
      case Tag::Pitch: {
        uint16_t pitch[]={s.settings[kPitch],s.settings[kCoarse]};
        in.words(pitch,2);s.settings[kPitch]=pitch[0];s.settings[kCoarse]=pitch[1];break;
      }
      case Tag::Connections: in.each<ConnectionEntry>([&](const ConnectionEntry& e) {
        const int source = physicalSource(e.source);
        if (source >= 0 && (e.control == kPitchControl || e.control == kCoarseControl || e.control < MusicalSpi::kPhysicalParameters) && e.range < Modulation::RangeCount) setDepth(s, e.control, unsigned(source), {e.depth, e.range});
        else in.understood = false;
      }); break;
      case Tag::StringModes: in.words(s.settings+kTouchNode,kSettings-kTouchNode); break;
      case Tag::PhysicalMatrixData: in.words(s.matrix.words,PhysicalMatrix::kWords); break;
      case Tag::Sample: in.fieldsOf(s.sample); break;
      default: readCommon(in, s);
    }
  }, mode);
  return whole && found;
}

// Finds one section by reading only headers: read(offset, bytes, count) reads
// the sections, size bytes in all. False if there is none.
template<class Read> bool find(Read read, unsigned size, Tag tag, unsigned& at, unsigned& bytes) {
  for (unsigned next = 0; next < size;) {
    SectionHeader h; if (size - next < sizeof(h) || !read(next, reinterpret_cast<uint8_t*>(&h), unsigned(sizeof(h)))) return false;
    next += sizeof(h); if (padded(h.bytes) > size - next) return false;
    if (Tag(h.tag) == tag) { at = next; bytes = h.bytes; return true; }
    next += padded(h.bytes);
  }
  return false;
}

// The most a sound's sections can take, with every connection in use.
constexpr unsigned kSections = 20;
// Rack connections are written as RackEntry records only. Do not count
// their in-memory depth table a second time. Keep the old read bound below.
constexpr unsigned kCommonBytes = sizeof(MusicalSpi::FxRack) - sizeof(MusicalSpi::FxRack::routes)
    + SynthFx::kTargets * SynthFx::kSources * sizeof(RackEntry) + 4 * (28 + 3 + Arpeggio::kWords + 13);
constexpr unsigned kWavetableBytes = sizeof(WavetableSynth::Patch) + sizeof(SynthOutput::AssetNames) + WavetableSynth::kRoutes * sizeof(RouteEntry) + WavetableSynth::kModifiers * sizeof(ModifierEntry);
constexpr unsigned kPhysicalBytes = sizeof(PhysicalMatrix::Patch) + 18 + 2*(PhysicalPitch::kSettings-PhysicalPitch::kDetailRoutes) + 2 * (MusicalSpi::kPhysicalParameters + 2 * Modulators::kSettings + 2) + (MusicalSpi::kPhysicalParameters + 2) * Modulation::kPhysicalSources * sizeof(ConnectionEntry) + 4 * 9;
constexpr unsigned kPreviousMax = 19 * 7 + 712 + 20 * 7 * 8 + 4 * (28 + 2 + 56 + 13)
    + 2 * (33 + 2 * 18 + 1) + 34 * 12 * 8 + 4 * 9;
constexpr unsigned kMaxBytes = std::max(kPreviousMax, unsigned(kSections * (sizeof(SectionHeader) + 3) + kCommonBytes
    + std::max(kWavetableBytes, kPhysicalBytes)));
}
