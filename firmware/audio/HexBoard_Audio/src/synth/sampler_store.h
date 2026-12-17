#pragma once
#include "../update/protocol.h"
#include "../sampler/library.h"
namespace SamplerStore {
struct Source {
  unsigned id=0;
  char path[SamplerLibrary::kPathBytes]={};
};
bool checkSource(unsigned selector, Source& source, uint32_t deadlineUs);
AudioUpdateProtocol::Result readCatalog(const AudioUpdateProtocol::Frame& request,AudioUpdateProtocol::Frame& reply);
AudioUpdateProtocol::Result command(const AudioUpdateProtocol::Frame& request,AudioUpdateProtocol::Frame& reply);
}
