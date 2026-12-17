#pragma once
#include <stdint.h>
namespace WiredMidi {
bool canPress();
bool send(uint8_t status,uint8_t a,uint8_t b);
void service();
uint32_t coalesced();
}
