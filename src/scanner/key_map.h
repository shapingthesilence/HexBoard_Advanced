#pragma once

#include <stdint.h>
#include "../config/hardware.h"

namespace HexBoardKeyMap {

using namespace HexBoardHardware;

struct HallStepMap {
  uint8_t subrow;
  uint8_t col_in_row;
};

inline uint8_t rowLength(uint8_t row) {
  return (row & 1u) ? 10u : 9u;
}

inline uint16_t rowStartIndex(uint8_t row) {
  uint16_t index = 0;
  for (uint8_t r = 0; r < row; ++r) {
    index += rowLength(r);
  }
  return index;
}

inline bool rowColToKeyId(uint8_t row, uint8_t col, uint16_t& out_key_id) {
  if (row >= kRowCount || col >= rowLength(row)) {
    return false;
  }
  out_key_id = rowStartIndex(row) + col;
  return out_key_id < kMainKeyCount;
}

inline bool keyIdToRowCol(uint16_t key_id, uint8_t& row, uint8_t& col) {
  if (key_id >= kMainKeyCount) {
    return false;
  }
  uint16_t remaining = key_id;
  for (uint8_t r = 0; r < kRowCount; ++r) {
    const uint8_t len = rowLength(r);
    if (remaining < len) {
      row = r;
      col = static_cast<uint8_t>(remaining);
      return true;
    }
    remaining -= len;
  }
  return false;
}

inline void buildHallStepMap(HallStepMap out[kHallColumnSteps]) {
  static constexpr uint8_t kLeftToRightLabels[kHallColumnSteps] = {
    7, 8, 6, 5, 4, 3, 2, 1, 15, 16, 14, 13, 12, 11, 10, 9, 19, 18, 17
  };
  static constexpr bool kFirstLeftIsOddTenKeyRow = true;

  for (uint8_t one_based_step = 1; one_based_step <= kHallColumnSteps; ++one_based_step) {
    uint8_t left_to_right_index = 0;
    for (; left_to_right_index < kHallColumnSteps; ++left_to_right_index) {
      if (kLeftToRightLabels[left_to_right_index] == one_based_step) {
        break;
      }
    }

    const uint8_t col = left_to_right_index / 2u;
    const bool first_phase = ((left_to_right_index & 1u) == 0u);
    const uint8_t subrow = kFirstLeftIsOddTenKeyRow
                             ? (first_phase ? 1u : 0u)
                             : (first_phase ? 0u : 1u);
    out[one_based_step - 1u] = HallStepMap{ subrow, col };
  }
}

inline bool hallAdcStepToKey(uint8_t adc_index,
                             uint8_t step_index,
                             const HallStepMap map[kHallColumnSteps],
                             uint16_t& out_key_id) {
  if (adc_index >= kHallAdcCount || step_index >= kHallColumnSteps) {
    return false;
  }
  const HallStepMap& mapped = map[step_index];
  const uint8_t row = static_cast<uint8_t>((adc_index * 2u) + mapped.subrow);
  return rowColToKeyId(row, mapped.col_in_row, out_key_id);
}

}  // namespace HexBoardKeyMap
