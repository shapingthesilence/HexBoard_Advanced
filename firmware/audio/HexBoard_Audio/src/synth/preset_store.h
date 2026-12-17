#pragma once
#include "../update/protocol.h"
namespace PresetStore { void service(); bool readCatalog(unsigned id,uint8_t* bytes); AudioUpdateProtocol::Result command(const AudioUpdateProtocol::Frame&,AudioUpdateProtocol::Frame&); }
