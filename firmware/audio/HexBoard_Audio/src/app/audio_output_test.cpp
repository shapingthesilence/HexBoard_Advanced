#if defined(ARDUINO_ARCH_RP2040)
#include "audio_bringup.h"
#include "audio_updater.h"
#include "../synth/engine_memory.h"
#endif
#include "../synth/output_limiter.h"
#include "audio_output_test.h"
#include "../update/listening_levels.h"
#include "metronome_click.h"
#include "battery_monitor.h"
#include "../config/hardware.h"
#include <I2S.h>
#include <Wire.h>
#include <math.h>
#include <string.h>
#include <initializer_list>
#include <algorithm>

namespace {
using namespace HexBoardAudioHardware;
static_assert(kPinDacWclk == kPinDacBclk + 1, "I2S needs adjacent clocks");
I2S i2s(OUTPUT, kPinDacBclk, kPinDacData);
MetronomeClick metronome;
enum class State { Off, PllWait, DriverWait, Playing };
State state = State::Off;
const char* mode = "off";
uint32_t started = 0, phaseStarted = 0, lastCheck = 0, frames = 0, underruns = 0;
uint32_t startupUnderruns = 0, playingUnderruns = 0;
enum class Monitor { Idle, Jack, Configure, Power, Short, Thermal, Complete };
Monitor monitor = Monitor::Idle;
constexpr uint32_t kProtectionPollMs = 100, kRoutePollMs = 20;
constexpr uint32_t kPowerLossMs = 300, kDriverStartupMs = 1600;
bool routeChanging = false, powerMissing = false;
uint32_t powerMissingAt = 0;
struct CodecRetry {
  unsigned failures = 0;
  uint32_t lastAttempt = 0;
  bool due(uint32_t now) const { return !failures || now - lastAttempt >= kRoutePollMs; }
  bool exhausted(uint32_t now) { lastAttempt = now; return ++failures >= 3; }
};
CodecRetry monitorRetry, volumeRetry;
uint8_t waveIndex = 0;
int32_t wave[48]; // 1 kHz at 48 kHz, peak -24 dBFS.
bool left = false, right = false, speaker = false, clocks = false;
uint8_t busError = 0, failedPage = 0, failedRegister = 0;
const char* lastReason = "not_run";
AudioOutputTest::Source source = {};
const int16_t* sourceBlock = nullptr;
const int32_t* wideSourceBlock = nullptr;
uint16_t sourceOffset = 0;
uint32_t sampleRate = 48000;
uint32_t renderBlocks = 0, renderMaxUs = 0, renderLateBlocks = 0, renderAllocations = 0;
uint64_t renderTotalUs = 0;
bool sourceFailed = false;
bool sourceStopped = true;
enum class Handoff { Steady, FadeOut, Paused, Staged, FadeIn };
Handoff handoff = Handoff::Steady;
constexpr unsigned kFadeFrames = 128;
unsigned fadeGain = kFadeFrames;
// Main-requested master fade (battery shutdown), Q24. Falling holds silence;
// a restore rises over 20 ms. Zero step leaves live samples untouched.
constexpr uint32_t kOutputFull = 1u << 24;
volatile uint32_t outputFadeStep = 0;
volatile bool outputFadeDown = false;
uint32_t outputFadeGain = kOutputFull;
uint32_t handoffAt = 0;
uint32_t stagedAtUs = 0, warmBlockUs = 0;
bool warmSource = false;
uint32_t renderOoms = 0;
uint32_t sourcePeak = 0, outputPeak = 0, shortWrites = 0, clippedSamples = 0;
unsigned speakerVolume = 6, headphoneVolume = 6; // 0..16, each starts at 37.5%.
uint16_t rockerLevels = ListeningLevels::pack(ListeningLevels::kDefault,ListeningLevels::kDefault);
bool rockerLevelsKnown = false;
bool volumeOnSpeaker = true, volumeDirty = true;
int powerSampleStep=-1;
bool powerSampleSpeaker=false,powerSampleNotes=false;
constexpr uint32_t kPowerSampleMs=15000;
uint8_t volumeActivity=0;
bool volumeMuted=false,muteCandidate=false,muteStable=false;
uint32_t muteChanged=0;
uint8_t headsetRaw = 0;
constexpr uint8_t rockerCode[17]={127,48,36,29,24,20,17,14,12,10,8,7,5,4,2,1,0};
unsigned& outputVolume() { return volumeOnSpeaker ? speakerVolume : headphoneVolume; }
uint8_t volumeCode(unsigned step,bool muted) { return step&&!muted ? uint8_t(0x80 | rockerCode[step]) : 0x7f; }
uint8_t listeningCode(unsigned step) {
  return powerSampleStep>=0 ? volumeCode(unsigned(powerSampleStep),!powerSampleNotes) : volumeCode(step,volumeMuted);
}
// The small speaker needs level more than headroom: every engine's limiter
// is driven harder as the speaker volume rises. Headphones get none.
void applySpeakerDrive() {
  const unsigned step = powerSampleStep >= 0 ? unsigned(powerSampleStep) : speakerVolume;
  SynthLimiter::inputGain.set(volumeOnSpeaker ? SynthLimiter::speakerDriveDb(step) : 0.f);
}
void selectLiveRoute(uint8_t detected) {
  speaker = volumeOnSpeaker = !(detected & 0x20);
  left = true; right = !speaker;
  applySpeakerDrive();
}
uint32_t buttonChanged = 0, buttonRepeat = 0;
int buttonCandidate = 0, buttonStable = 0;
void rocker(uint32_t now) {
  const bool pressed=!digitalRead(kPinMute);
  if(pressed!=muteCandidate){muteCandidate=pressed;muteChanged=now;}
  if(pressed!=muteStable&&now-muteChanged>=20){
    muteStable=pressed;
    if(pressed)AudioOutputTest::setMuted(!volumeMuted);
  }
  int value = (!digitalRead(kPinVolumeUp)) - (!digitalRead(kPinVolumeDown));
  if (value != buttonCandidate) { buttonCandidate = value; buttonChanged = now; }
  bool step = false;
  if (value != buttonStable && now - buttonChanged >= 20) {
    buttonStable = value; buttonRepeat = now + 350; step = value != 0;
  } else if (buttonStable && int32_t(now - buttonRepeat) >= 0) { buttonRepeat = now + 100; step = true; }
  if (step) {
    auto& volume = outputVolume();
    const unsigned previous = volume;
    ++volumeActivity;
    if (buttonStable > 0 && volume < 16) { ++volume; volumeDirty = true; }
    if (buttonStable < 0 && volume > 0) { --volume; volumeDirty = true; }
    if(previous!=volume&&rockerLevelsKnown)rockerLevels=volumeOnSpeaker?
      ListeningLevels::pack(volume,ListeningLevels::headphones(rockerLevels)):
      ListeningLevels::pack(ListeningLevels::speaker(rockerLevels),volume);
  }
}

bool writeRaw(uint8_t reg, uint8_t value) {
  BatteryMonitor::cancel();
  Wire.beginTransmission(0x18);
  Wire.write(reg); Wire.write(value);
  busError = Wire.endTransmission();
  return busError == 0;
}
bool select(uint8_t page, uint8_t reg) {
  failedPage = page; failedRegister = reg;
  return writeRaw(0, page);
}
bool put(uint8_t page, uint8_t reg, uint8_t value) {
  return select(page, reg) && writeRaw(reg, value);
}
bool get(uint8_t page, uint8_t reg, uint8_t& value) {
  if (!select(page, reg)) return false;
  Wire.beginTransmission(0x18); Wire.write(reg);
  busError = Wire.endTransmission();
  if (busError) return false;
  if (Wire.requestFrom(uint8_t(0x18), size_t(1)) != 1) { busError = 5; return false; }
  value = Wire.read(); return true;
}
bool verify(uint8_t page, uint8_t reg, uint8_t expected, uint8_t mask = 0xFF) {
  uint8_t value = 0;
  if (!get(page, reg, value)) return false;
  if ((value & mask) != expected) { busError = 6; return false; }
  return true;
}
void idlePins() {
  for (uint8_t pin : {kPinDacBclk, kPinDacWclk, kPinDacData}) {
    digitalWrite(pin, LOW); pinMode(pin, OUTPUT);
  }
}
static uint32_t lastRenderUs=0;
AudioOutputTest::NoteProbe noteProbeResult;
bool noteProbePending=false;
#if defined(ARDUINO_ARCH_RP2040)
void __not_in_flash_func(fill)() {
#else
void fill() {
#endif
  // Nonblocking, bounded refill. Serial and updater remain serviceable.
  const unsigned count = static_cast<unsigned>(i2s.availableForWrite()) / 8;
  // Submit each live block before computing the next. Holding two rendered
  // blocks until one bulk write can starve DMA despite meeting DSP deadlines.
  const unsigned batch = source.continuous ? 128 : 256;
  const unsigned limit = count < batch ? count : batch;
  static int32_t output[512];
  unsigned produced = 0;
  bool rendered = false;
  for (unsigned i = 0; i < limit; ++i) {
    int32_t sample = 0;
    if (state == State::Playing && !clocks && handoff != Handoff::Paused && handoff != Handoff::Staged) {
      // 10 ms attack/release, including the queued tail before the 5 s stop.
      const uint32_t ramp = sampleRate / 100;
      const uint32_t end = sampleRate * 5;
      const uint32_t gain = frames < ramp ? frames : !source.continuous && frames >= end - ramp ?
          (frames < end ? end - frames : 0) : ramp;
      if (source.render) {
        if ((!sourceBlock && !wideSourceBlock) || sourceOffset == source.blockFrames) {
#if defined(ARDUINO_ARCH_RP2040)
          AudioUpdater::beforeBlock(lastRenderUs);
#endif
          const uint32_t allocationsBefore = source.allocations();
          const uint32_t renderStart = micros();
          if(source.renderWide) wideSourceBlock=source.renderWide();
          else sourceBlock = source.render();
          const uint32_t elapsed = micros() - renderStart;
          lastRenderUs=elapsed;
          renderTotalUs += elapsed;
          if (elapsed > renderMaxUs) renderMaxUs = elapsed;
          if (uint64_t(elapsed) * sampleRate >= uint64_t(source.blockFrames) * 1000000u) ++renderLateBlocks;
          renderAllocations += source.allocations() - allocationsBefore;
          ++renderBlocks; sourceOffset = 0;
          renderOoms = source.ooms();
          if ((!sourceBlock && !wideSourceBlock) || renderOoms) { sourceFailed = true; break; }
          rendered = true;
          for (unsigned n = 0; n < source.blockFrames * 2; ++n) {
            const int32_t raw=wideSourceBlock ? wideSourceBlock[n]/65536 : sourceBlock[n];
            const uint32_t magnitude = raw<0 ? -raw : raw;
            if (magnitude > sourcePeak) sourcePeak = magnitude;
            if (magnitude >= 32767) ++clippedSamples;
          }
        }

        // Live keeps the full digital range; the rocker changes codec analog
        // volume. Isolated diagnostic phrases retain their -24 dB ceiling.
        int32_t l,r;
        if(wideSourceBlock){
          l=wideSourceBlock[sourceOffset*2];r=wideSourceBlock[sourceOffset*2+1];
          if(!source.continuous){l/=16;r/=16;}
        }else{
          const int32_t scale=source.continuous?65536:4096;
          l=sourceBlock[sourceOffset*2]*scale;r=sourceBlock[sourceOffset*2+1]*scale;
        }
        if(metronome.left)metronome.mix(l,r);
        if (gain < ramp) { l = int64_t(l) * gain / ramp; r = int64_t(r) * gain / ramp; }
        if (outputFadeStep) {
          const uint32_t step = outputFadeStep;
          if (outputFadeDown) outputFadeGain = outputFadeGain > step ? outputFadeGain - step : 0;
          else if (kOutputFull - outputFadeGain > step) outputFadeGain += step;
          else { outputFadeGain = kOutputFull; outputFadeStep = 0; }
          l = int32_t((int64_t(l) * outputFadeGain) >> 24);
          r = int32_t((int64_t(r) * outputFadeGain) >> 24);
        }
        if (handoff != Handoff::Steady) {
          const bool fadingOut = handoff == Handoff::FadeOut;
          if (fadingOut) --fadeGain; else ++fadeGain;
          l = int64_t(l) * fadeGain / kFadeFrames;
          r = int64_t(r) * fadeGain / kFadeFrames;
          if (!fadeGain) handoff = Handoff::Paused;
          else if (fadeGain == kFadeFrames) handoff = Handoff::Steady;
        }
        output[produced++] = speaker ? int32_t((int64_t(l) + r) / 2) : left ? l : 0;
        output[produced++] = right ? r : 0;
        ++sourceOffset; if (!source.continuous || frames < ramp) ++frames;
        continue;
      }
      sample = static_cast<int32_t>(static_cast<int64_t>(wave[waveIndex]) * gain / ramp);
      waveIndex = (waveIndex + 1) % 48;
      ++frames;
    }
    output[produced++] = left ? sample : 0;
    output[produced++] = right ? sample : 0;
  }
  if (produced) {
    uint32_t blockPeak=0;
    for (unsigned n = 0; n < produced; ++n) {
      const uint32_t magnitude = output[n] < 0 ? -int64_t(output[n]) : output[n];
      if (magnitude > blockPeak) blockPeak = magnitude;
    }
    if(blockPeak>outputPeak)outputPeak=blockPeak;
    const size_t bytes = produced * sizeof(int32_t);
    if (i2s.write(reinterpret_cast<const uint8_t*>(output), bytes) != bytes) ++shortWrites;
    else {
      if (warmSource && rendered && !warmBlockUs) warmBlockUs = micros()-stagedAtUs;
      if(noteProbePending&&blockPeak){noteProbeResult.submittedUs=micros();noteProbePending=false;}
    }
  }
}
// TLV320DAC3100 Rev C, sections 6.3.10.14 and 6.3.11.
// 32-bit stereo BCLK=64*fs; J=32, P=R=1, NDAC=8, MDAC=2,
// DOSR=128 -> DAC fs=BCLK/64. At 48 kHz PLL=98.304 MHz; at
// 44.1 kHz PLL=90.3168 MHz. Both meet the 80..110 MHz PLL limit.
// MCLK is unwired. The same ratios are valid at both sample rates.
bool configureClocks() {
  return put(0, 4, 0x07) && put(0, 6, 32) &&
      put(0, 7, 0) && writeRaw(8, 0) && put(0, 5, 0x91) &&
      put(0, 11, 0x88) && put(0, 12, 0x82) &&
      put(0, 13, 0) && put(0, 14, 128) && put(0, 27, 0x30) &&
      put(0, 60, 1) && put(0, 116, 0) &&
      verify(0, 4, 7) && verify(0, 6, 32) && verify(0, 27, 0x30);
}
bool applyVolume() {
  const uint8_t headphoneCode = source.continuous ? listeningCode(headphoneVolume) : 0x98;
  const uint8_t speakerCode = source.continuous ? listeningCode(speakerVolume) : 0x98;
  if (!put(1, 36, headphoneCode) || !put(1, 37, headphoneCode) || !put(1, 38, speakerCode)) return false;
  volumeDirty = false;
  applySpeakerDrive();
  return true;
}
bool configureDrivers() {
  // Wide live engines use the full DAC range: no extra headphone pad.
  // Keep speaker gain at 6 dB; 12 dB overloaded the physical output at high
  // rocker settings despite clean digital samples.
  // Narrow legacy/diagnostic paths retain their existing driver settings.
  // Shut down on short, never automatically restart a failed output stage.
  return put(1, 30, 0) && put(1, 31, 0x16) && put(1, 32, 0x06) &&
      put(1, 33, 0x4E) && put(1, 35, 0x44) &&
      applyVolume() &&
      put(1, 40, speaker ? 0x02 : source.continuous && !source.renderWide ? 0x4e : 0x06) &&
      put(1, 41, speaker ? 0x02 : source.continuous && !source.renderWide ? 0x4e : 0x06) &&
      put(1, 42, speaker ? (source.continuous && !source.renderWide ? 0x1c : 0x04) : 0) &&
      put(1, 31, speaker ? 0x16 : 0xD6) && put(1, 32, speaker ? 0x86 : 0x06);
}
bool powerDac() {
  return put(0, 63, speaker ? 0x90 : 0xD4) && put(0, 65, 0) && put(0, 66, 0);
}
void fail(Stream& out, const char* reason) {
  const uint8_t error = busError, page = failedPage, reg = failedRegister;
  AudioOutputTest::stop(out, reason);
  out.print("audio_test,result=fail,reason="); out.print(reason);
  out.print(",bus_error="); out.print(error);
  out.print(",page="); out.print(page);
  out.print(",register="); out.println(reg);
}

void monitorOutput(Stream& out, uint32_t now) {
  if (monitor == Monitor::Idle) {
    const auto poll = routeChanging ? kRoutePollMs : kProtectionPollMs;
    if (now - lastCheck < poll) return;
    lastCheck = now;
    monitor = Monitor::Jack;
  }
  if (!monitorRetry.due(now)) return;
  uint8_t value = 0;
  switch (monitor) {
    case Monitor::Jack:
      if (!get(0, 67, value)) break;
      headsetRaw = value;
      if(powerSampleStep>=0&&speaker!=!(value&0x20)){fail(out,"power_sample_jack_changed");return;}
      monitor = speaker != !(value & 0x20) ? Monitor::Configure : Monitor::Power;
      monitorRetry = {};
      return;
    case Monitor::Configure:
      if (!put(0, 64, 0x0C)) break;
      selectLiveRoute(headsetRaw);
      if (!configureDrivers() || !powerDac()) break;
      // The analog path is muted while the codec powers the new route.
      // Keep feeding I2S and leave the musical handoff state independent.
      routeChanging = true;
      phaseStarted = lastCheck = now;
      powerMissing = false;
      monitor = Monitor::Idle;
      monitorRetry = {};
      return;
    case Monitor::Power: {
      if (!get(0, 37, value)) break;
      const uint8_t expected = speaker ? 0x90 : 0xAA;
      if ((value & expected) == expected) {
        powerMissing = false;
      } else {
        if (!powerMissing) powerMissingAt = now;
        powerMissing = true;
        if (routeChanging ? now - phaseStarted >= kDriverStartupMs : now - powerMissingAt >= kPowerLossMs) {
          fail(out, routeChanging ? "route_power_timeout" : "output_power_or_protection"); return;
        }
      }
      monitor = Monitor::Short;
      monitorRetry = {};
      return;
    }
    case Monitor::Short:
      if (!get(1, speaker ? 32 : 31, value)) break;
      if (value & 1) { fail(out, "output_short"); return; }
      monitor = speaker ? Monitor::Thermal : Monitor::Complete;
      monitorRetry = {};
      return;
    case Monitor::Thermal:
      if (!get(0, 3, value)) break;
      if (!(value & 2)) { fail(out, "output_overtemperature"); return; }
      monitor = Monitor::Complete;
      monitorRetry = {};
      return;
    case Monitor::Complete:
      if (routeChanging && !powerMissing) {
        if (!put(0, 64, 0)) break;
        routeChanging = false;
      }
      monitor = Monitor::Idle;
      monitorRetry = {};
      return;
    case Monitor::Idle: return;
  }
  if (monitorRetry.exhausted(now)) {
    const char* reason = monitor == Monitor::Jack ? "headset_read" : monitor == Monitor::Configure ? "route_drivers" :
                         monitor == Monitor::Complete ? "route_unmute" : "dac_lost";
    fail(out, reason);
  }
}
}

namespace AudioOutputTest {
void metronomeClick(unsigned velocity,bool accent){metronome.start(velocity,accent);}
bool setVolume(unsigned step) {
  if (step > 16) return false;
  auto& volume = outputVolume();
  if (volume != step) { volume = step; volumeDirty = true; ++volumeActivity; }
  return true;
}
unsigned volumeStep(){return outputVolume();}
unsigned volumeSerial(){return volumeActivity;}
uint16_t listeningLevels(){return rockerLevelsKnown?rockerLevels:0;}
void restoreListeningLevels(uint16_t levels){
  if(!ListeningLevels::valid(levels)||(rockerLevelsKnown&&levels==rockerLevels))return;
  rockerLevelsKnown=true;
  rockerLevels=levels;
  speakerVolume=ListeningLevels::speaker(levels);
  headphoneVolume=ListeningLevels::headphones(levels);
  volumeDirty=true;
}
bool muted(){return volumeMuted;}
bool headphones(){return !volumeOnSpeaker;}
void setMuted(bool value){if(volumeMuted!=value){volumeMuted=value;volumeDirty=true;++volumeActivity;}}
bool active() { return state != State::Off; }
bool starting(){return active()&&state!=State::Playing;}
void status(Stream& out) {
  out.print("audio_test,state=");
  out.print(state == State::Off ? "off" : state == State::Playing ? "playing" : "starting");
  out.print(",mode="); out.print(mode);
  out.print(",sample_hz="); out.print(sampleRate);
  out.print(",bclk_hz="); out.print(sampleRate * 64);
  out.print(",word_bits=32,source="); out.print(source.render ? source.name : "diagnostic_tone");
  out.print(",timeout_ms=");
  out.print(powerSampleStep>=0 ? kPowerSampleMs : source.continuous ? 0 : clocks ? 10000 : 5000);
  out.print(",volume_control=codec_analog,analog_code="); out.print(source.continuous ? listeningCode(volumeStep()) : 0x98);
  out.print(",signal_bits="); out.print(source.renderWide ? 24 : 16);
  out.print(",volume_step="); out.print(powerSampleStep>=0?unsigned(powerSampleStep):volumeStep());
  out.print(",speaker_drive_db="); out.print(volumeOnSpeaker ? SynthLimiter::speakerDriveDb(powerSampleStep>=0?unsigned(powerSampleStep):speakerVolume) : 0.f, 1);
  out.print(",speaker_volume_step="); out.print(speakerVolume);
  out.print(",headphone_volume_step="); out.print(headphoneVolume);
  out.print(",muted=");out.print(powerSampleStep>=0?(!powerSampleNotes||powerSampleStep==0):volumeMuted);
  out.print(",output_fade_pct=");out.print(outputFadePercent());
  out.print(",power_sample=");out.print(powerSampleStep<0?"off":powerSampleNotes?"chord":"idle");
  out.print(",route="); out.print(speaker ? "speaker" : "headphones");
  out.print(",route_changing="); out.print(routeChanging ? 1 : 0);
  out.print(",headset_raw="); out.print(headsetRaw);
  out.print(",underruns="); out.print(underruns);
  out.print(",startup_underruns="); out.print(startupUnderruns);
  out.print(",playing_underruns="); out.println(playingUnderruns);
  out.print("audio_test,last_reason="); out.println(lastReason);
  out.print("audio_signal,source_peak_s16="); out.print(sourcePeak);
  out.print(",output_peak_s32="); out.print(outputPeak);
  out.print(",clipped_samples="); out.print(clippedSamples);
  out.print(",short_writes="); out.println(shortWrites);
  if (source.render || renderBlocks) {
    out.print("engine_render,block_frames="); out.print(source.blockFrames);
    out.print(",blocks="); out.print(renderBlocks);
    out.print(",mean_us="); out.print(renderBlocks ? uint32_t(renderTotalUs / renderBlocks) : 0);
    out.print(",max_us="); out.print(renderMaxUs);
    out.print(",late_blocks="); out.print(renderLateBlocks);
    out.print(",allocations="); out.print(renderAllocations);
    out.print(",ooms="); out.println(renderOoms);
  }
}
void releasePausedSource() {
  if (source.stop && !sourceStopped) {
    renderOoms = source.ooms();
    source.stop();
    sourceStopped = true;
  }
  sourceBlock = nullptr; wideSourceBlock = nullptr; sourceOffset = 0;
}
bool pauseForSwitch() {
  if (state != State::Playing || !source.continuous || !source.renderWide || awaitingActivation()) return false;
  if (handoff == Handoff::Steady || handoff == Handoff::FadeIn) {
    handoff = Handoff::FadeOut;
    handoffAt = millis();
  }
  return true;
}
bool pausedForSwitch() { return handoff == Handoff::Paused; }
static void stageForActivation(){
  sourceBlock=nullptr;wideSourceBlock=nullptr;sourceOffset=0;
  metronome={};handoff=Handoff::Staged;handoffAt=millis();
  warmSource=true;stagedAtUs=micros();warmBlockUs=0;
  armNoteProbe(0);
}
bool stageCurrentSource(){
  if(!pausedForSwitch()||sourceStopped||sourceFailed)return false;
  stageForActivation();return true;
}
bool stageSource(const Source& renderer) {
  if (state != State::Playing || !pausedForSwitch() || !sourceStopped ||
      !renderer.continuous || !renderer.renderWide || renderer.sampleRate != sampleRate ||
      renderer.blockFrames != kFadeFrames) return false;
  source = renderer; sourceStopped = false; sourceFailed = false;
  renderBlocks = renderMaxUs = renderLateBlocks = renderAllocations = renderOoms = 0;
  renderTotalUs = 0; lastRenderUs = 0;
  sourcePeak = outputPeak = clippedSamples = 0;
  stageForActivation();
  return true;
}
bool awaitingActivation() { return handoff==Handoff::Staged; }
void activateSource() { if (awaitingActivation()) handoff=Handoff::FadeIn; }
bool playbackReady() { return state==State::Playing && (!warmSource || warmBlockUs); }
uint32_t firstWarmBlockUs() { return warmBlockUs; }
void armNoteProbe(uint32_t generation){noteProbeResult={generation,0};noteProbePending=generation!=0;}
NoteProbe noteProbe(){return noteProbePending?NoteProbe{}:noteProbeResult;}
// The Arduino core records the I2S PIO program in a map the first time I2S
// begins and never frees that node. Opening the output once at boot puts the
// node at the bottom of the heap. Left to the first engine start, it lands
// after that engine's blocks and splits the span a larger engine needs later.
void prime() {
  i2s.setBitsPerSample(32);
  i2s.setBuffers(4, 256, 0);
  if (i2s.begin(sampleRate)) i2s.end();
  idlePins();
}
void stop(Stream& out, const char* reason) {
  armNoteProbe(0);
  metronome={};
  const bool wasActive = active();
  bool muted = true;
  if (wasActive) {
    // Attempt every shutdown write even if the first transaction fails.
    muted = put(0, 64, 0x0C);
    muted = put(1, 40, 0x02) && muted;
    muted = put(1, 41, 0x02) && muted;
    muted = put(1, 42, 0) && muted;
    muted = put(1, 31, 0x16) && muted;
    muted = put(1, 32, 0x06) && muted;
    muted = put(0, 63, 0x14) && muted;
    muted = put(0, 5, 0x11) && muted;
    i2s.end();
    if(source.continuous)Wire.setClock(100000);
  }
  releasePausedSource();
  handoff = Handoff::Steady; fadeGain = kFadeFrames;
  warmSource=false;warmBlockUs=0;
  routeChanging = false;
  powerSampleStep=-1;
  idlePins(); state = State::Off; mode = "off";
  lastReason = reason;
  out.print("audio_test,state=off,reason="); out.print(reason);
  out.print(",mute_confirmed="); out.print(wasActive ? (muted ? "1" : "0") : "not_attempted");
  out.print(",underruns="); out.println(underruns);
}
static bool startOutput(const char* requested, Stream& out) {
  if (strcmp(requested, "clocks") && strcmp(requested, "left") &&
      strcmp(requested, "right") && strcmp(requested, "stereo") && strcmp(requested, "speaker")) {
    out.println("error,audio_test_mode"); return false;
  }
  clocks = strcmp(requested, "clocks") == 0;
  speaker = source.continuous || strcmp(requested, "speaker") == 0;
  left = speaker || strcmp(requested, "left") == 0 || strcmp(requested, "stereo") == 0;
  right = !speaker && (strcmp(requested, "right") == 0 || strcmp(requested, "stereo") == 0);
  mode = clocks ? "clocks" : speaker ? "speaker" : left && right ? "stereo" : left ? "left" : "right";
  uint8_t page = 0;
  if (!get(0, 0, page) || !put(0, 1, 1)) {
    out.println("audio_test,result=fail,reason=dac_no_response_release_main_reset"); mode = "off"; return false;
  }
  delay(2); // DAC internal initialization after software reset.
  // MCLK is unwired. The reset-default external timer cannot debounce the
  // jack. MICDET's external 2.2k pull-up is supplied by DAC MICBIAS, which must
  // also be enabled with no headset inserted to detect the first insertion.
  headsetRaw = 0;
  if (source.continuous && (!put(3, 16, 0x01) || !put(1, 46, 0x09) || !put(0, 67, 0x88))) {
    mode = "off"; return false;
  }
  const unsigned bufferCount=source.render?4:8;
#if defined(ARDUINO_ARCH_RP2040)
  // AudioBufferManager uses throwing new[] for one silence buffer plus each
  // DMA buffer. Refuse before that path, leaving a buffer of fragmentation
  // headroom rather than aborting both music and the main's bridge request.
  // The Arduino heap figure includes the separately linked engine overlay.
  const int available=rp2040.getFreeHeap()-int(EngineMemory::systemHeapReservation());
  if(available<int((bufferCount+2)*256*sizeof(uint32_t))){
    idlePins();mode="off";out.print("audio_test,result=fail,reason=i2s_memory,available=");out.print(available);out.print(",needed=");out.println((bufferCount+2)*256*sizeof(uint32_t));return false;
  }
#endif
  i2s.setBitsPerSample(32);
  i2s.setBuffers(bufferCount, 256, 0);
  if (!i2s.begin(sampleRate)) {
    idlePins(); mode = "off"; out.println("audio_test,result=fail,reason=i2s_resources"); return false;
  }
  for (unsigned i = 0; i < 48; ++i)
    wave[i] = static_cast<int32_t>(2047.0f * sinf(i * 6.28318530718f / 48)) * 65536;
  state = State::PllWait; frames = 0; waveIndex = 0; underruns = 0;
  startupUnderruns = playingUnderruns = 0;
  monitor = Monitor::Idle;
  routeChanging = powerMissing = false;
  monitorRetry = volumeRetry = {};
  sourceBlock = nullptr; wideSourceBlock = nullptr; sourceOffset = 0; sourceFailed = false;
  renderBlocks = renderMaxUs = renderLateBlocks = renderAllocations = 0;
  renderTotalUs = 0; renderOoms = 0;
  sourcePeak = outputPeak = shortWrites = clippedSamples = 0;
  started = phaseStarted = lastCheck = millis();
  lastReason = "running";
  for (unsigned i = 0; i < 4; ++i) fill(); // Supply BCLK while PLL locks; samples are zero until ready.
  if (!configureClocks()) { fail(out, "clock_config"); return false; }
  status(out);
  return true;
}
void start(const char* requested, Stream& out) {
  if (active()) stop(out, "replaced");
  source = {}; sampleRate = 48000;
  startOutput(requested, out);
}
bool startSource(const Source& renderer, const char* requested, Stream& out) {
  if (active()) stop(out, "replaced");
  if (!renderer.name || renderer.sampleRate != 44100 || renderer.blockFrames != 128 ||
      !renderer.render || !renderer.allocations || !renderer.ooms || !renderer.stop) {
    out.println("error,audio_source_format"); return false;
  }
  source = renderer; sourceStopped = false; sampleRate = renderer.sampleRate;
  outputFadeStep = 0; outputFadeDown = false; outputFadeGain = kOutputFull;
  if (startOutput(requested, out)) return true;
  if (!sourceStopped) { source.stop(); sourceStopped = true; }
  return false;
}
bool startPowerSample(const Source& renderer, bool useSpeaker, unsigned step, bool notes, Stream& out) {
  if(step>16||!startSource(renderer,"stereo",out))return false;
  powerSampleStep=int(step);powerSampleSpeaker=useSpeaker;powerSampleNotes=notes;
  return true;
}
// Core 0's stack floor and watermark live with the board bring-up; host tests have neither.
#if defined(ARDUINO_ARCH_RP2040)
inline uintptr_t stackFloor(){return AudioBringup::stackFloor();}
inline void repaintStack(uintptr_t top){AudioBringup::repaintStack(top);}
inline unsigned stackUntouched(){return AudioBringup::stackUntouched();}
#else
inline uintptr_t stackFloor(){return 0;}
inline void repaintStack(uintptr_t){}
inline unsigned stackUntouched(){return 0;}
#endif
// What a refill's render takes from core 0's stack, with margin. Measured with
// `audio stack render`: 6,248 bytes below fill() with a Wavetable sound, its
// rack and eight arpeggiated notes (board B, 2026-12-09); 8,184 bytes in all.
// Refills while playing started with at least 7,344 bytes of room; at 6,656 a
// render left only 472 bytes untouched, so the reserve keeps ~790 in hand.
constexpr uintptr_t kRenderReserve = 7040;
uint32_t refillsDeferred = 0, renderDepthMax = 0, deferredFreeMin = 0xffffffffu, renderedRoomMin = 0xffffffffu;
bool measureRender = false;
void measureRenderStack(bool on){measureRender=on;renderDepthMax=0;}
bool measuringRenderStack(){return measureRender;}
void stackReport(Stream& out){
  out.print(",render_reserve_bytes=");out.print(unsigned(kRenderReserve));
  out.print(",refills_deferred=");out.print(refillsDeferred);
  out.print(",deferred_free_min_bytes=");out.print(deferredFreeMin==0xffffffffu?0u:deferredFreeMin);
  out.print(",refill_room_min_bytes=");out.print(renderedRoomMin==0xffffffffu?0u:renderedRoomMin);
  out.print(",render_measure=");out.print(measureRender);out.print(",render_depth_max_bytes=");out.println(renderDepthMax);
}
// fill(), and with `audio stack render` how deep its render went below the caller.
[[gnu::noinline]] void measuredFill(){
  const uintptr_t floor=stackFloor();
  if(!measureRender||!floor){fill();return;}
  const uintptr_t sp=reinterpret_cast<uintptr_t>(__builtin_frame_address(0));
  repaintStack(sp);fill();
  const unsigned untouched=stackUntouched(),depth=unsigned(sp-floor)>untouched?unsigned(sp-floor)-untouched:0;
  if(depth>renderDepthMax)renderDepthMax=depth;
}
void refill(){
  if(!active())return;
  const uintptr_t sp=reinterpret_cast<uintptr_t>(__builtin_frame_address(0)),floor=stackFloor();
  if(floor&&sp>floor&&sp-floor<kRenderReserve){
    // A storage caller deep in the stack: this wait does not render. The next
    // refill catches up; the render job below the floor stays intact.
    ++refillsDeferred;if(sp-floor<deferredFreeMin)deferredFreeMin=uint32_t(sp-floor);return;
  }
  if(floor&&sp>floor&&sp-floor<renderedRoomMin)renderedRoomMin=uint32_t(sp-floor);
  measuredFill();
}
void fadeOutput(unsigned ms) {
  const uint32_t frames = ms ? std::max<uint32_t>(1, uint32_t(uint64_t(ms) * sampleRate / 1000)) : sampleRate / 50;
  const uint32_t step = std::max<uint32_t>(1, kOutputFull / frames);
  outputFadeDown = ms != 0;
  outputFadeStep = !ms && outputFadeGain == kOutputFull ? 0 : step;
}
unsigned outputFadePercent() { return unsigned(uint64_t(outputFadeGain) * 100 / kOutputFull); }
void service(Stream& out) {
  if (!active()) return;
  if(BatteryMonitor::busy()){fill();return;} // Keep audio fed while the fuel-gauge transfer finishes.
  const uint32_t now = millis();
  if(powerSampleStep>=0 && (now-started>=kPowerSampleMs || !digitalRead(kPinMute))){
    stop(out,"power_sample_ended");return;
  }
  if ((pausedForSwitch() && now-handoffAt>=2000) ||
      (awaitingActivation() && now-handoffAt>=5000)) {
    stop(out, "switch_timeout"); return;
  }
  if (!source.continuous && (now - started >= 12000 ||
      (state == State::Playing && now - phaseStarted >= (clocks ? 10000u : 5000u)))) {
    stop(out, "complete"); return;
  }
  if (source.continuous && powerSampleStep<0) rocker(now);
  // Control-rate I2C only, after DAC startup and outside rendering. Soft steps
  // happen inside the codec; the digital samples retain their full precision.
  if (source.continuous && state == State::Playing && volumeDirty && volumeRetry.due(now)) {
    if (applyVolume()) volumeRetry = {};
    else if (volumeRetry.exhausted(now)) { fail(out, "volume_write"); return; }
  }
  measuredFill();
  if (sourceFailed) { fail(out, "renderer_failed"); return; }
  if (i2s.getUnderflow()) {
    ++underruns;
    if (state == State::Playing) {
      ++playingUnderruns;
#if defined(ARDUINO_ARCH_RP2040)
      AudioUpdater::noteUnderrun();
#endif
    }
    else ++startupUnderruns; // DAC still muted; keep these events visible.
  }
  // Isolated test tones retain the physical abort. Live playback instead uses
  // the debounced codec mute above; DSP, transport and held voices keep running.
  if (!source.continuous&&!digitalRead(kPinMute)) { stop(out, "mute_button"); return; }
  if (state == State::PllWait && now - phaseStarted >= 15) {
    if (clocks) { state = State::Playing; phaseStarted = now; status(out); }
    else {
      for (unsigned i = 0; i < 4; ++i) fill();
      if (source.continuous) {
        uint8_t detected = 0;
        if (!get(0, 67, detected)) { fail(out, "headset_read"); return; }
        headsetRaw = detected;
        selectLiveRoute(detected);
      }
      if (!configureDrivers()) { fail(out, "driver_config"); return; }
      state = State::DriverWait; phaseStarted = now;
    }
  } else if (state == State::DriverWait && now - phaseStarted >= kDriverStartupMs) {
    if (source.continuous) {
      uint8_t detected = 0;
      if (!get(0, 67, detected)) { fail(out, "headset_read"); return; }
      headsetRaw = detected;
      bool nextSpeaker = !(detected & 0x20);
      if(powerSampleStep>=0&&nextSpeaker!=powerSampleSpeaker){fail(out,"power_sample_route");return;}
      if (speaker != nextSpeaker) {
        selectLiveRoute(detected);
        if (!configureDrivers()) { fail(out, "route_drivers"); return; }
        phaseStarted = now; return;
      }
    }
    if (!powerDac() || !put(0, 64, 0)) { fail(out, "dac_enable"); return; }
    if(source.continuous)Wire.setClock(400000); // DAC Fast-mode; bounded live housekeeping.
    state = State::Playing; phaseStarted = lastCheck = now; status(out);
  }
  if (state == State::Playing && !clocks && source.continuous) {
    // A read per visit leaves refill opportunities between codec transactions.
    monitorOutput(out, now);
  } else if (state == State::Playing && !clocks && now - lastCheck >= 100) {
    lastCheck = now;
    uint8_t flags = 0, hp = 0, sp = 0, thermal = 0;
    if (!get(0, 37, flags) || !get(1, 31, hp) || !get(1, 32, sp) || !get(0, 3, thermal)) {
      fail(out, "dac_lost"); return;
    }
    const uint8_t expected = speaker ? 0x90 : 0xAA;
    if ((flags & expected) != expected || (hp & 1) || (speaker && ((sp & 1) || !(thermal & 2))))
      fail(out, "output_power_or_protection");
  }
}
}
