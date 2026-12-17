#pragma once
#include <Arduino.h>
#include "../synth/protocol.h"
#include "../synth/sampler_store.h"

namespace AudioBringup {
void begin();
// The lowest address core 0's stack may use: linked scratch objects (the
// render job among them) lie below it. 0 before the stack is painted.
uintptr_t stackFloor();
// Repaints the untouched marker from the floor up to `top` (bench only).
void repaintStack(uintptr_t top);
// Bytes untouched above the floor since the last paint.
unsigned stackUntouched();
void loop();
void diagnostic(char* command, Stream& out);
MusicalSpi::Instrument liveInstrument();
AudioUpdateProtocol::WarmFailure warmEngine(MusicalSpi::Instrument target, const SamplerStore::Source& sampler, Stream& out);
}
