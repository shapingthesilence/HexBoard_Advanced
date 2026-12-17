#pragma once
#include <stdint.h>
#include <vector>
#include <deque>
#include <cstring>
struct midiEventPacket_t { uint8_t header, byte1, byte2, byte3; };
struct FakeMidi {
  std::vector<midiEventPacket_t> packets;
  std::deque<midiEventPacket_t> incoming;
  bool writable = true, online = true;
  void setName(const char*) {}
  void setCableName(uint8_t, const char*) {}
  void begin() {}
  void sendMIDI(midiEventPacket_t p) { packets.push_back(p); }
  bool writePacket(const uint8_t* bytes) {
    if (!writable || !online) return false;
    midiEventPacket_t p; std::memcpy(&p, bytes, 4); packets.push_back(p); return true;
  }
  bool readPacket(uint8_t* bytes) {
    if (incoming.empty()) return false;
    std::memcpy(bytes, &incoming.front(), 4); incoming.pop_front(); return true;
  }
  bool connected() { return online; }
};
inline FakeMidi MidiUSB;
