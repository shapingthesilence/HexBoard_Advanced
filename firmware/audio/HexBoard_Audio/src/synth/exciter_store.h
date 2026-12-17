#pragma once
#include "../update/protocol.h"
#include "../synth/sample_protocol.h"
#include <cstdint>
namespace ExciterStore {
using CacheReader=bool (*)(unsigned,uint32_t,unsigned,uint8_t*,unsigned);
void reader(CacheReader);
AudioUpdateProtocol::Result command(const AudioUpdateProtocol::Frame&,AudioUpdateProtocol::Frame&,void (*refill)()=nullptr);
bool verify(SampleProtocol::Identity,void (*refill)(),uint32_t deadlineUs=0);
void select(SampleProtocol::Identity);
bool readSelected(int16_t*,unsigned,unsigned&,uint32_t&,void (*refill)()=nullptr);
bool loadSelected(void (*refill)()=nullptr);
bool cacheBuffer(void (*refill)()=nullptr);
}
