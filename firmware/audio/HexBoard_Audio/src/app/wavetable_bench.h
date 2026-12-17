#pragma once
class Stream;

// Diagnostic-only cost measurement for candidate wavetable kernels. Runs only
// while audio output is stopped; allocates its own tables and frees them.
namespace WavetableBench {
void command(const char* args, Stream& out);
bool worker();  // Core 1 hook; true while a benchmark owns the worker.
}
