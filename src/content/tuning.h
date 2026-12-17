#pragma once
#include <stddef.h>
#include <stdint.h>

namespace HexBoardContent {
// Pitch subset of the current HexBoard HBS1 UserTuning schema. This is not a
// bundle/metadata validator. Core 0 only; never call from acquisition or note
// delivery. Keep one staging instance in static storage (roughly 4 KiB).
enum class TuningResult { Ok, InvalidEnvelope, Truncated, DuplicateField,
                          MissingField, UnsupportedKind, InvalidValue };
class Tuning {
public:
  void clear() { divisions_ = 0; }
  // Validate before changing this instance. Owns its interval data; input may
  // be released on return. Unknown TLVs are skipped, not reserialized here.
  TuningResult decode(const uint8_t* body, size_t length);
  bool valid() const { return divisions_ != 0; }
  uint16_t divisions() const { return divisions_; }
  uint16_t referenceDegree() const { return reference_degree_; }
  uint16_t defaultKeyDegree() const { return default_key_degree_; }
  uint8_t referenceMidiNote() const { return reference_midi_note_; }
  double referenceHz() const { return reference_hz_; }
  double periodCents() const { return period_cents_; }
  // Input uses the development model's steps relative to the reference.
  // Cache these resolved pitches per voice/key outside the live event path.
  double centsFromReference(int32_t steps) const;
  double midiPitch(int32_t steps) const;
private:
  uint16_t divisions_ = 0, reference_degree_ = 0, default_key_degree_ = 0;
  uint8_t kind_ = 0, reference_midi_note_ = 69;
  double reference_hz_ = 440, period_cents_ = 1200, step_cents_ = 100;
  float cents_[1024] = {};
};
} // namespace HexBoardContent
