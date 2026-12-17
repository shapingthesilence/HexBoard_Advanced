#include "layout.h"

#include "../scanner/key_map.h"

namespace {

using namespace HexBoardHardware;
using namespace HexBoardKeyMap;

struct LayoutDefinition {
  const char* name;
  uint16_t center_key;
  uint8_t center_midi_note;
  int8_t across_steps;
  int8_t up_right_steps;
};

// 12-EDO Wicki-Hayden: X axis +2, up-right axis +7.
// Key 61 is row 6, col 4 in the current 14-row key map and acts as middle C.
static constexpr LayoutDefinition kWickiHayden = {
  "Wicki-Hayden",
  61,
  60,
  2,
  7
};

HexBoardLayout::NoteMapping g_map[kMainKeyCount];
bool g_ready = false;

int8_t coordCol(uint8_t row, uint8_t col) {
  // Even rows are physically offset half a key to the right of odd rows.
  return static_cast<int8_t>((2u * col) + ((row & 1u) ? 0u : 1u));
}

void clearMap() {
  for (uint16_t key = 0; key < kMainKeyCount; ++key) {
    g_map[key] = {};
  }
}

void buildLayout(const LayoutDefinition& layout) {
  clearMap();

  uint8_t center_row = 0;
  uint8_t center_col = 0;
  if (!keyIdToRowCol(layout.center_key, center_row, center_col)) {
    return;
  }

  const int8_t center_coord_col = coordCol(center_row, center_col);
  const int16_t row_axis_steps = static_cast<int16_t>(layout.across_steps) -
                                 (2 * static_cast<int16_t>(layout.up_right_steps));

  for (uint16_t key = 0; key < kMainKeyCount; ++key) {
    uint8_t row = 0;
    uint8_t col = 0;
    if (!keyIdToRowCol(key, row, col)) {
      continue;
    }

    const int16_t dist_col = static_cast<int16_t>(coordCol(row, col)) - center_coord_col;
    const int16_t dist_row = static_cast<int16_t>(row) - center_row;
    const int16_t numerator = (dist_col * layout.across_steps) + (dist_row * row_axis_steps);
    const int16_t steps_from_c = numerator / 2;
    const int16_t midi_note = static_cast<int16_t>(layout.center_midi_note) + steps_from_c;
    if (midi_note < 0 || midi_note > 127) {
      continue;
    }

    g_map[key].valid = true;
    g_map[key].midi_note = static_cast<uint8_t>(midi_note);
    g_map[key].steps_from_c = steps_from_c;
  }

  g_ready = true;
}

}  // namespace

namespace HexBoardLayout {

void begin() {
  rebuildWickiHayden();
}

void rebuildWickiHayden() {
  buildLayout(kWickiHayden);
}

const char* activeName() {
  return kWickiHayden.name;
}

uint16_t centerKey() {
  return kWickiHayden.center_key;
}

int8_t acrossSteps() {
  return kWickiHayden.across_steps;
}

int8_t upRightSteps() {
  return kWickiHayden.up_right_steps;
}

NoteMapping noteForKey(uint16_t key_id) {
  if (!g_ready) {
    rebuildWickiHayden();
  }
  if (key_id >= kMainKeyCount) {
    return {};
  }
  return g_map[key_id];
}

}  // namespace HexBoardLayout
