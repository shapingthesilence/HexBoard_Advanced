#include "tuning.h"
#include <cmath>
#include <cstring>
#include <limits>

namespace HexBoardContent {
namespace {
uint16_t u16(const uint8_t* p) { return uint16_t(p[0]) | (uint16_t(p[1]) << 8); }
float f32(const uint8_t* p) {
  const uint32_t bits = uint32_t(p[0]) | (uint32_t(p[1]) << 8) |
                        (uint32_t(p[2]) << 16) | (uint32_t(p[3]) << 24);
  float result;
  static_assert(sizeof(result) == sizeof(bits), "IEEE float32 required");
  memcpy(&result, &bits, sizeof(result));
  return result;
}
bool positive(double x) { return std::isfinite(x) && x > 0; }
}

TuningResult Tuning::decode(const uint8_t* body, size_t length) {
  if (!body || length < 8 || length > 16384 || memcmp(body, "HBS1", 4) ||
      body[4] != 3 || body[5] != 2 || body[6] != 0 || body[7] != 0)
    return TuningResult::InvalidEnvelope;
  // A small view over known fields avoids a second 4 KiB table on the stack.
  const uint8_t* field[13] = {};
  uint16_t sizes[13] = {};
  for (size_t offset = 8; offset < length;) {
    if (length - offset < 3) return TuningResult::Truncated;
    const uint8_t tag = body[offset];
    const uint16_t size = u16(body + offset + 1);
    offset += 3;
    if (size > length - offset) return TuningResult::Truncated;
    if (tag >= 0x20 && tag <= 0x2c) {
      const uint8_t index = tag - 0x20;
      if (field[index]) return TuningResult::DuplicateField;
      field[index] = body + offset;
      sizes[index] = size;
    }
    offset += size;
  }
  auto has = [&](uint8_t i, uint16_t size) { return field[i] && sizes[i] == size; };
  if (!has(0, 1) || !has(1, 2) || !has(4, 1) || !has(11, 4))
    return TuningResult::MissingField;
  const uint8_t kind = *field[0];
  if (kind != 1 && kind != 2 && kind != 4) return TuningResult::UnsupportedKind;
  const uint16_t count = u16(field[1]);
  const uint8_t midi = *field[4];
  const double hz = f32(field[11]);
  if (!count || count > 1024 || midi > 127 || !positive(hz))
    return TuningResult::InvalidValue;
  // Preserve the development firmware's fallback for legacy missing anchors.
  int32_t legacy = int32_t(count) * (int32_t(midi) - 60);
  legacy = legacy >= 0 ? (legacy + 6) / 12 : (legacy - 6) / 12;
  legacy = ((legacy % count) + count) % count;
  if ((field[2] && !has(2, 2)) || (field[3] && !has(3, 2)))
    return TuningResult::InvalidValue;
  const uint16_t reference = field[2] ? u16(field[2]) : uint16_t(legacy);
  const uint16_t key = field[3] ? u16(field[3]) : 0;
  if (reference >= count || key >= count) return TuningResult::InvalidValue;
  double period = 0, step = 0;
  if (kind == 2) {
    if (!has(12, count * 4)) return TuningResult::MissingField;
    for (uint16_t i = 0; i < count; ++i) {
      const double next = f32(field[12] + i * 4);
      if (!std::isfinite(next) || next <= period) return TuningResult::InvalidValue;
      period = next;
    }
    step = period / count;
  } else if (kind == 1) {
    if (!has(9, 4)) return TuningResult::MissingField;
    period = f32(field[9]); step = period / count;
  } else {
    if (!has(10, 4)) return TuningResult::MissingField;
    step = f32(field[10]); period = step * count;
  }
  if (!positive(period) || !positive(step) || period > std::numeric_limits<float>::max())
    return TuningResult::InvalidValue;
  // Labels stay in the raw object; reject malformed label boundaries here.
  if (field[8]) {
    size_t offset = 0;
    for (uint16_t i = 0; i < count; ++i) {
      if (offset >= sizes[8]) return TuningResult::InvalidValue;
      const uint8_t size = field[8][offset++];
      if (size > 7 || size > sizes[8] - offset) return TuningResult::InvalidValue;
      offset += size;
    }
    if (offset != sizes[8]) return TuningResult::InvalidValue;
  }
  // No failures after this point: a rejected preview leaves the old tuning intact.
  if (kind == 2)
    for (uint16_t i = 0; i < count; ++i) cents_[i] = f32(field[12] + i * 4);
  divisions_ = count; kind_ = kind; reference_degree_ = reference;
  default_key_degree_ = key; reference_midi_note_ = midi;
  reference_hz_ = hz; period_cents_ = period; step_cents_ = step;
  return TuningResult::Ok;
}

double Tuning::centsFromReference(int32_t steps) const {
  if (!valid()) return std::numeric_limits<double>::quiet_NaN();
  if (kind_ == 1) return double(steps) * period_cents_ / divisions_;
  if (kind_ == 4) return double(steps) * step_cents_;
  int32_t periods = steps / divisions_;
  int32_t degree = steps % divisions_;
  if (degree < 0) { degree += divisions_; --periods; }
  return double(periods) * period_cents_ + (degree ? cents_[degree - 1] : 0);
}

double Tuning::midiPitch(int32_t steps) const {
  // referenceMidiNote is independent metadata, not a replacement for referenceHz.
  return 69.0 + 12.0 * std::log2(reference_hz_ / 440.0) + centsFromReference(steps) / 100.0;
}
} // namespace HexBoardContent
