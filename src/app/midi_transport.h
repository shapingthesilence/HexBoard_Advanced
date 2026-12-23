#pragma once
#include <stddef.h>
#include <stdint.h>

namespace MidiTransport {
constexpr unsigned kCapacity=2080;
constexpr unsigned kBulkPackets=605, kMaxSysexBytes=3*kBulkPackets;
constexpr unsigned kReleaseReserve=1200; // 2 boards * 133 keys * 4 tones + setup margin.
// Core 0 only. Whole messages are queued or rejected; USB backpressure retains
// unsent packets. No writes wait for a host, and no partial SysEx is enqueued.
// An attached computer reads only while an app has the port open. What it leaves
// for a second is dropped, and notes after it, until something reads again.
bool note(uint8_t status, uint8_t data1, uint8_t data2);
bool sysex(const uint8_t* bytes, size_t size);
void service();
bool readPacket(uint8_t packet[4]);
void discard();  // USB disconnect: never replay an abandoned host's packets.
unsigned available();
// Admission for a complete SysEx reply, including the separate bulk queue.
bool canSendSysex(size_t size);
uint32_t rejected();
bool listening();  // False while no computer, or no app on it, takes what is sent.
// Runs as reading starts, before anything else is queued: the app missed what
// went before, and the USB hardware may still hold a few old messages for it.
void onReader(void (*announce)());
}  // namespace MidiTransport
