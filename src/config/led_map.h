#pragma once

#include "hardware.h"

namespace HexBoardLeds {

// Logical Hall keys run left-to-right in every row. The LED chain snakes:
// each 9-key row runs forward and the following 10-key row runs backward.
// Keep this translation at LED output; input IDs and musical layouts stay stable.
// Caller supplies a valid logical key (0..132).
constexpr uint16_t pixelForKey(uint16_t key) {
  constexpr uint16_t forwardLength = 9, reverseLength = 10;
  constexpr uint16_t rowPairLength = forwardLength + reverseLength;
  const uint16_t pairStart = (key / rowPairLength) * rowPairLength;
  const uint16_t offset = key % rowPairLength;
  if (offset < forwardLength) return key;
  const uint16_t reverseColumn = reverseLength - 1 - (offset - forwardLength);
  return pairStart + forwardLength + reverseColumn;
}

static_assert(HexBoardHardware::kLedCount == HexBoardHardware::kMainKeyCount);
static_assert(HexBoardHardware::kMainKeyCount == 7 * 19);

}  // namespace HexBoardLeds
