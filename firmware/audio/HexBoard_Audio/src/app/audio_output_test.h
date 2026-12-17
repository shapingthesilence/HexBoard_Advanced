#pragma once
#include <Arduino.h>

// Owns I2S and codec state for live sources and hardware diagnostics.
namespace AudioOutputTest {
void metronomeClick(unsigned velocity,bool accent);
// A bounded external renderer shares DAC startup/protection with the old tone
// diagnostic. Optional wide samples retain 24-bit precision. Isolated
// diagnostics are attenuated by 24 dB; live volume is controlled by the codec.
struct Source {
  const char* name;
  uint32_t sampleRate;
  uint16_t blockFrames;
  const int16_t* (*render)();
  uint32_t (*allocations)();
  uint32_t (*ooms)();
  void (*stop)();
  const int32_t* (*renderWide)() = nullptr; // Optional 24-bit payload in signed I2S words.
  bool continuous = false; // Live source: rocker gain and detected output route.
};
// Feed existing I2S buffers during stopped sampler metadata work, without
// recursively dispatching hardware services or updater commands.
// Storage waits call refill() from inside the SD driver. It renders only when
// the stack left above core 0's floor holds a render (kRenderReserve); a deeper
// caller defers that refill instead of overwriting the render job below.
void refill();
// Bench: measure how deep each refill's render goes (repaints the stack below it).
void measureRenderStack(bool on);
bool measuringRenderStack();
void stackReport(Stream& out);
// Master fade before battery shutdown: falls to held silence over `ms`;
// zero restores full level. A new live source starts at full level.
void fadeOutput(unsigned ms);
unsigned outputFadePercent();
bool active();
bool starting();
bool setVolume(unsigned step); // 0..16 rocker steps; startup is 6 (37.5%).
unsigned volumeStep();
unsigned volumeSerial();
uint16_t listeningLevels();
void restoreListeningLevels(uint16_t levels);
bool muted();
bool headphones(); // Live route; the rocker level belongs to this output.
void setMuted(bool muted);
void start(const char* mode, Stream& out);
bool startSource(const Source& source, const char* mode, Stream& out);
bool startPowerSample(const Source& source, bool speaker, unsigned step, bool notes, Stream& out);
void prime();
bool pauseForSwitch();
bool pausedForSwitch();
void releasePausedSource();
bool stageSource(const Source& source);
bool stageCurrentSource();
bool awaitingActivation();
void activateSource();
bool playbackReady();
uint32_t firstWarmBlockUs();
struct NoteProbe {uint32_t generation=0,submittedUs=0;};
void armNoteProbe(uint32_t generation);
NoteProbe noteProbe();
void stop(Stream& out, const char* reason = "requested");
void status(Stream& out);
void service(Stream& out);
}
