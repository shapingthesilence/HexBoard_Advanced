#pragma once
#include <cstdint>
namespace SynthMemory {
// SRAM-only allocation hint. Prefer the selected engine's available arena so
// long effect delays do not consume heap needed by I2S/USB service buffers.
constexpr uint32_t kPreferEngineRam=1u<<31;
}
