#pragma once
#include <stdint.h>
namespace WiredMidi {
bool canPress();
bool canSetUp(); // Room for the MPE setup messages as well as a note.
bool send(uint8_t status,uint8_t a,uint8_t b);
// A pitch bend that only its latest value matters for (a retune): kept until
// the jack is idle, and dropped by any bend send() puts on that channel.
void bend(uint8_t channel,uint16_t value); // Channel 0..15, value 0..16383.
// A channel's pressure, kept the same way; 0xd0 in send() drops a waiting one.
void pressure(uint8_t channel,uint8_t value);
bool pressureWaiting(uint8_t channel);
void service();
uint32_t coalesced();
}
