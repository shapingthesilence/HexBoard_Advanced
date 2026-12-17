#pragma once
#include <cstdint>
namespace SerialAsset {
bool active();
bool begin(uint32_t token,unsigned kind);
void receive(const uint8_t* bytes,unsigned count);
void disconnected();
void service();
struct Metrics {uint32_t blocks=0,maxProcessUs=0,maxRxUs=0;uint64_t processUs=0,rxUs=0;};
Metrics metrics();
}
