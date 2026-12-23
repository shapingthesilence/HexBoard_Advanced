#include "midi_transport.h"

#include <Arduino.h>
#include <MIDIUSB.h>
#include <pico/platform.h>
#if defined(ARDUINO_ARCH_RP2040)
#include <USB.h>
#include <pico/mutex.h>
#endif

namespace {
constexpr unsigned capacity = MidiTransport::kCapacity;
midiEventPacket_t packets[capacity];
unsigned head = 0, tail = 0, count = 0;
// Separate admission/priority for complete bulk messages. Once a SysEx starts,
// finish it before inserting channel messages on the same USB cable.
constexpr unsigned bulkCapacity = MidiTransport::kBulkPackets;
midiEventPacket_t bulk[bulkCapacity];
unsigned bulkHead=0,bulkTail=0,bulkCount=0;
bool bulkActive=false;
uint32_t rejected = 0;
constexpr uint32_t kUnreadMs = 1000;
bool unread = false, waiting = false;
uint32_t waitingSince = 0;
void (*readerStarted)() = nullptr;
// Arduino-Pico services TinyUSB in a background IRQ protected by USB.mutex.
// Its MIDIUSB packet methods omit that guard. Serialize with the same mutex to
// prevent the IRQ from reentering TinyUSB's endpoint/FIFO operations mid-packet.
// Try once: contention postpones work; it never blocks the application loop.
struct UsbAccess {
  bool acquired = true;
  UsbAccess() {
#if defined(ARDUINO_ARCH_RP2040)
    acquired = mutex_try_enter(&USB.mutex, nullptr);
#endif
  }
  ~UsbAccess() {
#if defined(ARDUINO_ARCH_RP2040)
    if (acquired)
      mutex_exit(&USB.mutex);
#endif
  }
};
void push(midiEventPacket_t packet) {
  packets[head] = packet;
  head = (head + 1) % capacity;
  ++count;
}
bool __not_in_flash_func(writePacket)(const uint8_t* bytes) {
  if (MidiUSB.writePacket(bytes)) { waiting = false; return true; }
  const uint32_t now = millis();
  if (!waiting) { waiting = true; waitingSince = now; }
  else if (now - waitingSince >= kUnreadMs) { MidiTransport::discard(); unread = true; waiting = false; }
  return false;
}
}  // namespace
namespace MidiTransport {
bool listening() { return !unread; }
void onReader(void (*announce)()) { readerStarted = announce; }
void discard() {
  head = tail = count = 0;
  bulkHead=bulkTail=bulkCount=0;bulkActive=false;
}
unsigned available() {
  return capacity - count - bulkCount;
}
uint32_t rejected() {
  return ::rejected;
}
bool canSendSysex(size_t size) {
  const size_t required = size / 3 + (size % 3 != 0);
  return required <= bulkCapacity - bulkCount &&
         required + kReleaseReserve <= available();
}
bool note(uint8_t status, uint8_t data1, uint8_t data2) {
  // With nobody reading USB, the queue reserve shared by wired MIDI stays free.
  if (unread) return true;
  if (!available()) {
    ++::rejected;
    return false;
  }
  push({uint8_t(status >> 4), status, data1, data2});
  return true;
}
bool sysex(const uint8_t* bytes, size_t size) {
  if (!bytes || size < 2 || bytes[0] != 0xf0 || bytes[size - 1] != 0xf7 ||
      !canSendSysex(size)) {
    ++::rejected;
    return false;
  }
  for (size_t offset = 0; offset < size; offset += 3) {
    size_t n = size - offset;
    if (n > 3)
      n = 3;
    uint8_t cin = offset + n == size ? uint8_t(4 + n) : 4;
    bulk[bulkHead]={cin, bytes[offset], n > 1 ? bytes[offset + 1] : uint8_t(0),
          n > 2 ? bytes[offset + 2] : uint8_t(0)};
    bulkHead=(bulkHead+1)%bulkCapacity;++bulkCount;
  }
  return true;
}
void __not_in_flash_func(service)() {
  UsbAccess access;
  if (!access.acquired)
    return;
  if (!MidiUSB.connected()) { if (count || bulkCount) discard(); unread = true; return; }
  if (unread) {
    // Offered until a computer takes it: silence for any old note it still held.
    const uint8_t quiet[4] = {0x0b, 0xb0, 123, 0};
    if (!writePacket(quiet)) return;
    unread = false;
    if (readerStarted) readerStarted();
  }
  for (unsigned i = 0; (count || bulkCount) && i < 32; ++i) {
    const bool useBulk=bulkActive || !count;
    const auto& packet = useBulk?bulk[bulkTail]:packets[tail];
    uint8_t bytes[4] = {packet.header, packet.byte1, packet.byte2, packet.byte3};
    if (!writePacket(bytes))
      break;
    if(useBulk){bulkActive=(packet.header&15)==4;bulkTail=(bulkTail+1)%bulkCapacity;--bulkCount;}
    else {tail = (tail + 1) % capacity;--count;}
  }
}
bool readPacket(uint8_t packet[4]) {
  UsbAccess access;
  return access.acquired && MidiUSB.readPacket(packet);
}
}  // namespace MidiTransport
