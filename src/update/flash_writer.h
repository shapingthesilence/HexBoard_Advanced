#pragma once
#include <stdint.h>
#include <stddef.h>

// RP2350 Arm ROM ABI used only by the SRAM flash-streaming loader.
// All call targets and arguments are in ROM/SRAM before flash is touched.
namespace AudioFlashWriter {
using VoidFn = void (*)();
using EraseFn = void (*)(uint32_t,size_t,uint32_t,uint8_t);
using ProgramFn = void (*)(uint32_t,const uint8_t*,size_t);
using RebootFn = int (*)(uint32_t,uint32_t,uint32_t,uint32_t);
struct RomCalls { VoidFn connect, exit; EraseFn erase; ProgramFn program; VoidFn flush, enter; RebootFn reboot; };
inline RomCalls resolve() {
  auto lookup = reinterpret_cast<void* (*)(uint32_t,uint32_t)>(uintptr_t(*reinterpret_cast<volatile uint16_t*>(0x16)));
  return {reinterpret_cast<VoidFn>(lookup(0x4649,4)), reinterpret_cast<VoidFn>(lookup(0x5845,4)),
    reinterpret_cast<EraseFn>(lookup(0x4552,4)), reinterpret_cast<ProgramFn>(lookup(0x5052,4)),
    reinterpret_cast<VoidFn>(lookup(0x4346,4)), reinterpret_cast<VoidFn>(lookup(0x5843,4)),
    reinterpret_cast<RebootFn>(lookup(0x4252,4))};
}
inline bool valid(const RomCalls& r) { return r.connect && r.exit && r.erase && r.program && r.flush && r.enter && r.reboot; }
}
