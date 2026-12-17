#pragma once
#ifdef HEXBOARD_HOST_TEST
#include "../../../../../src/update/protocol.h"
#include "../../../../../src/synth/wavetable_asset.h"
#else
#include "../update/protocol.h"
#include "wavetable_asset.h"
#endif
// Audio core 0. Assets are verified before a switch and read into the SRAM bank
// during preparation. The renderer has no dependency on the source medium.
namespace WavetableStore {
AudioUpdateProtocol::Result command(const AudioUpdateProtocol::Frame&,AudioUpdateProtocol::Frame&);
bool validateSelected(uint32_t crc,void (*refill)()=nullptr);
bool checkDurable(uint32_t crc,bool select,void (*refill)()=nullptr);
bool stageRecall(uint32_t crc,bool resident,void (*refill)());
bool applyRecall(uint32_t crc,uint8_t* payload,void (*refill)());
void discardRecall();
bool loadSelected(uint8_t* payload,void (*refill)()=nullptr);
uint32_t selectedCrc();
const char* selectedMedia();
void abort();
void clear();
}
