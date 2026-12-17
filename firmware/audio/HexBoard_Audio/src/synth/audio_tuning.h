#pragma once
#include "protocol.h"

// Core 0 publishes one grid for all modal engines. A partial or bad transfer
// leaves the last committed frequencies available across instrument changes.
namespace AudioTuning {
inline SynthTuning::Grid grid;
inline SynthTuning::Transfer transfer;
inline uint32_t revision=0;
inline bool receive(const MusicalSpi::Event& e){
  using namespace SynthTuning;
  if(e.kind==MusicalSpi::TuningBegin)
    return transfer.begin(e.id,number(uint32_t(e.value)),number(e.timestamp_us),e.generation);
  if(e.kind==MusicalSpi::TuningData)
    return transfer.write(e.id,number(uint32_t(e.value)),e.generation);
  if(!transfer.complete(uint32_t(e.value),e.generation))return false;
  grid=transfer.grid;
  revision=e.generation;
  return true;
}
}
