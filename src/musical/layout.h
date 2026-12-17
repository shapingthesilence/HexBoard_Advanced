#pragma once

#include <stdint.h>
#include "../config/hardware.h"

namespace HexBoardLayout {

struct NoteMapping {
  bool valid = false;
  uint8_t midi_note = 60;
  int16_t steps_from_c = 0;
};

void begin();
void rebuildWickiHayden();
const char* activeName();
uint16_t centerKey();
int8_t acrossSteps();
int8_t upRightSteps();
NoteMapping noteForKey(uint16_t key_id);

}  // namespace HexBoardLayout
