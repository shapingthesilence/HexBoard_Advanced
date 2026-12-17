#pragma once
#include <stdint.h>
// Where an engine start stopped, noted before the start gives its memory back
// so the hook can still see what was free at that moment. 0: it started.
// Wavetable: 1 table memory, 2 engine memory, 3 work memory, 4 table build,
// 5 attack read, 6 attack checksum. Rack: 7 state memory, 8 reverb memory,
// 9 chorus or ensemble memory.
namespace FailureProbe {
inline void (*hook)() = nullptr;
// Called as each step of a start completes (0 as one begins), so the console
// can show what each step left free.
inline void (*markHook)(uint8_t) = nullptr;
inline uint8_t stage = 0;
inline void mark(uint8_t at) { if (markHook) markHook(at); }
inline void clear() { stage = 0; mark(0); }
inline void note(uint8_t at) { stage = at; if (hook) hook(); }
}
