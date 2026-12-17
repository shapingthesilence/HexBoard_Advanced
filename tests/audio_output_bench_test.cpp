namespace BatteryMonitor { void cancel(){} bool busy(){return false;} }
#include <cassert>
#include <algorithm>
#include <iostream>
#include "audio_output_test.cpp"
#include "../firmware/audio/HexBoard_Audio/src/app/stack_watermark.h"

namespace {
int16_t renderSamples[256];
int32_t wideSamples[256];
unsigned rendererCalls = 0, rendererStops = 0;
bool rendererFails = false;
const int16_t* renderSource() {
  ++rendererCalls;
  fake_audio_micros += 3100; // Deliberately exceed a 128-frame deadline.
  for (unsigned frame = 0; frame < 128; ++frame) {
    renderSamples[frame * 2] = 32767;
    renderSamples[frame * 2 + 1] = -32768;
  }
  return rendererFails ? nullptr : renderSamples;
}
uint32_t fixtureAllocations() { return rendererCalls; }
uint32_t fixtureOoms() { return rendererFails ? 3 : 0; }
void stopSource() { ++rendererStops; }
const int32_t* renderWideSource() {
  ++rendererCalls;
  for (auto& sample : wideSamples) sample = 128 * 65536;
  ++fake_audio_micros;
  return wideSamples;
}
struct Capture : Stream {
  std::string text;
  size_t write(uint8_t c) override { text += char(c); return 1; }
};
}

int main() {
  {
    uint32_t memory[10] = {};
    auto* const stack = memory + 1;
    StackWatermark::paint(stack, 8);
    assert(memory[0] == 0 && memory[9] == 0);
    assert(StackWatermark::untouched(stack, 8) == 8);
    stack[5] = 0;
    assert(StackWatermark::untouched(stack, 8) == 5);
    stack[0] = StackWatermark::marker(1);
    assert(StackWatermark::untouched(stack, 8) == 0);
    assert(StackWatermark::untouched(nullptr, 0) == 0);
  }
  Stream out;
  fake_gpio_value[HexBoardAudioHardware::kPinMute] = true;
  Wire.fail = true;
  AudioOutputTest::start("left", out);
  assert(!AudioOutputTest::active() && !fake_i2s_running);
  Wire.fail = false;
  fake_i2s_begin = false;
  AudioOutputTest::start("clocks", out);
  assert(!AudioOutputTest::active());
  fake_i2s_begin = true;
  AudioOutputTest::start("invalid", out);
  assert(!AudioOutputTest::active());

  fake_millis = 0xFFFFFFF0u;
  AudioOutputTest::start("clocks", out);
  fake_millis += 16;
  AudioOutputTest::service(out);
  assert(AudioOutputTest::active());
  for (auto sample : fake_i2s_samples) assert(sample == 0);
  // Wrap-safe clock timeout, requiring no host lease or USB connection.
  fake_millis += 10000;
  AudioOutputTest::service(out);
  assert(!AudioOutputTest::active() && !fake_i2s_running);
  assert(Wire.regs[1][32] == 6); // Speaker remains powered down.

  for (const char* channel : {"left", "right", "stereo", "speaker"}) {
    AudioOutputTest::start(channel, out);
    assert(AudioOutputTest::active());
    fake_millis += 16; AudioOutputTest::service(out);
    const bool sp = std::string(channel) == "speaker";
    assert((Wire.regs[1][32] & 0x80) == (sp ? 0x80 : 0));
    assert((Wire.regs[1][31] & 0xC0) == (sp ? 0 : 0xC0));
    fake_millis += 1601; AudioOutputTest::service(out);
    Wire.regs[0][37] = sp ? 0x90 : 0xAA;
    Wire.regs[0][3] = 2;
    fake_i2s_samples.clear();
    AudioOutputTest::service(out);
    bool found = false;
    for (size_t i = 0; i < fake_i2s_samples.size(); i += 2) {
      const auto l = fake_i2s_samples[i], r = fake_i2s_samples[i + 1];
      found |= l != 0 || r != 0;
      if (std::string(channel) == "left" || sp) assert(r == 0);
      if (std::string(channel) == "right") assert(l == 0);
      if (std::string(channel) == "stereo") assert(l == r);
      assert(std::abs(l) <= 2047 * 65536 && std::abs(r) <= 2047 * 65536);
    }
    assert(found);
    fake_millis += 5000; AudioOutputTest::service(out);
    assert(!AudioOutputTest::active() && !fake_i2s_running);
    assert((Wire.regs[1][31] & 0xC0) == 0 && Wire.regs[1][32] == 6);
  }
  AudioOutputTest::start("speaker", out);
  fake_millis += 16; AudioOutputTest::service(out);
  fake_millis += 1601; AudioOutputTest::service(out);
  Wire.regs[0][37] = 0x90;
  Wire.regs[0][3] = 0; // Active-low overtemperature must stop speaker output.
  fake_millis += 100; AudioOutputTest::service(out);
  assert(!AudioOutputTest::active() && !fake_i2s_running);

  AudioOutputTest::start("left", out);
  fake_millis += 16; AudioOutputTest::service(out);
  fake_millis += 1601; AudioOutputTest::service(out);
  Wire.regs[0][37] = 0xAA;
  Wire.regs[1][31] |= 1; // Headphone short circuit.
  fake_millis += 100; AudioOutputTest::service(out);
  assert(!AudioOutputTest::active());

  AudioOutputTest::start("left", out);
  fake_gpio_value[HexBoardAudioHardware::kPinMute] = false;
  AudioOutputTest::service(out);
  assert(!AudioOutputTest::active());
  fake_gpio_value[HexBoardAudioHardware::kPinMute] = true;
  AudioOutputTest::start("left", out);
  Wire.fail = true; fake_millis += 16; AudioOutputTest::service(out);
  assert(!AudioOutputTest::active() && !fake_i2s_running);
  for (auto pin : {HexBoardAudioHardware::kPinDacBclk, HexBoardAudioHardware::kPinDacWclk, HexBoardAudioHardware::kPinDacData})
    assert(fake_gpio_output[pin] && !fake_gpio_value[pin]);
  Wire.fail = false;
  Capture captured;
  const AudioOutputTest::Source renderer = {"fixture", 44100, 128, renderSource,
      fixtureAllocations, fixtureOoms, stopSource};
  assert(AudioOutputTest::startSource(renderer, "stereo", captured));
  assert(fake_i2s_sample_rate == 44100 && rendererCalls == 0);
  fake_i2s_underflow = true;
  fake_millis += 16; AudioOutputTest::service(captured);
  fake_millis += 1601; AudioOutputTest::service(captured);
  assert(rendererCalls == 0); // PLL/driver startup supplied only silence.
  Wire.regs[0][37] = 0xAA;
  fake_i2s_samples.clear();
  fake_i2s_underflow = true;
  AudioOutputTest::service(captured);
  assert(rendererCalls == 2);
  for (unsigned i = 0; i < fake_i2s_samples.size(); i += 2) {
    assert(fake_i2s_samples[i] >= 0 && fake_i2s_samples[i + 1] <= 0);
    assert(std::abs(fake_i2s_samples[i]) <= 32768 * 4096);
    assert(std::abs(fake_i2s_samples[i + 1]) <= 32768 * 4096);
  }
  AudioOutputTest::status(captured);
  assert(captured.text.find("sample_hz=44100,bclk_hz=2822400") != std::string::npos);
  assert(captured.text.find("late_blocks=2,allocations=2") != std::string::npos);
  assert(captured.text.find("underruns=2,startup_underruns=1,playing_underruns=1") != std::string::npos);
  assert(sourcePeak == 32768 && outputPeak > 0 && shortWrites == 0);
  rendererFails = true;
  AudioOutputTest::service(captured);
  assert(!AudioOutputTest::active() && !fake_i2s_running && rendererStops == 1);
  assert(captured.text.find("reason=renderer_failed") != std::string::npos);
  AudioOutputTest::stop(captured);
  assert(rendererStops == 1);
  AudioOutputTest::status(captured);
  assert(captured.text.find("ooms=3") != std::string::npos);
  rendererFails = false;
  auto live = renderer; live.continuous = true;
  fake_gpio_value[HexBoardAudioHardware::kPinVolumeUp] = true;
  fake_gpio_value[HexBoardAudioHardware::kPinVolumeDown] = true;
  assert(AudioOutputTest::startSource(live, "stereo", out));
  fake_millis += 16; AudioOutputTest::service(out);
  fake_millis += 1601; AudioOutputTest::service(out);
  Wire.regs[0][37] = 0x90; Wire.regs[0][3] = 2;
  fake_millis += 13000; AudioOutputTest::service(out);
  assert(AudioOutputTest::active()); // no five-second limit on live source
  assert(Wire.clock==400000);
  assert(Wire.regs[3][16] == 1 && Wire.regs[1][46] == 9);
  assert(AudioOutputTest::volumeStep() == 6 && Wire.regs[1][38] == 0x91 && Wire.regs[1][42] == 0x1C);
  // The speaker is driven harder as its volume rises: half a decibel a step.
  assert(std::abs(SynthLimiter::inputGain.target - std::pow(10.f, .05f * 3.f)) < 1e-4f);
  assert(sourcePeak == 32768 && shortWrites == 0);
  assert(!AudioOutputTest::setVolume(17));
  assert(AudioOutputTest::volumeStep() == 6);
  fake_gpio_value[HexBoardAudioHardware::kPinVolumeDown] = false;
  AudioOutputTest::service(out); fake_millis += 21; AudioOutputTest::service(out);
  assert(AudioOutputTest::volumeStep() == 5);
  assert(std::abs(SynthLimiter::inputGain.target - std::pow(10.f, .05f * 2.5f)) < 1e-4f);
  fake_gpio_value[HexBoardAudioHardware::kPinVolumeDown] = true;
  unsigned oldVolume = AudioOutputTest::volumeStep();
  fake_gpio_value[HexBoardAudioHardware::kPinVolumeUp] = false;
  AudioOutputTest::service(out); fake_millis += 21; AudioOutputTest::service(out);
  assert(AudioOutputTest::volumeStep() == oldVolume + 1);
  fake_gpio_value[HexBoardAudioHardware::kPinVolumeUp]=true;
  AudioOutputTest::service(out);fake_millis+=21;AudioOutputTest::service(out);
  const auto retainedVolume=AudioOutputTest::volumeStep(),retainedStops=rendererStops;
  const auto beforeMute=AudioOutputTest::volumeSerial();
  fake_gpio_value[HexBoardAudioHardware::kPinMute]=false;
  AudioOutputTest::service(out);fake_millis+=19;AudioOutputTest::service(out);assert(!AudioOutputTest::muted());
  ++fake_millis;AudioOutputTest::service(out);assert(AudioOutputTest::muted());
  assert(AudioOutputTest::active()&&fake_i2s_running&&rendererStops==retainedStops&&AudioOutputTest::volumeStep()==retainedVolume&&Wire.regs[1][38]==0x7f);
  assert(AudioOutputTest::volumeSerial()==uint8_t(beforeMute+1));
  fake_millis+=1000;AudioOutputTest::service(out);assert(AudioOutputTest::muted()&&AudioOutputTest::volumeStep()==retainedVolume); // Holding cannot retoggle.
  assert(AudioOutputTest::setVolume(7));AudioOutputTest::service(out);assert(AudioOutputTest::muted()&&Wire.regs[1][38]==0x7f);
  assert(AudioOutputTest::setVolume(retainedVolume));
  fake_gpio_value[HexBoardAudioHardware::kPinMute]=true;AudioOutputTest::service(out);fake_millis+=21;AudioOutputTest::service(out);
  fake_gpio_value[HexBoardAudioHardware::kPinMute]=false;AudioOutputTest::service(out);fake_millis+=21;AudioOutputTest::service(out);
  assert(!AudioOutputTest::muted()&&AudioOutputTest::volumeStep()==retainedVolume&&Wire.regs[1][38]==0x91&&AudioOutputTest::active()&&rendererStops==retainedStops);
  fake_gpio_value[HexBoardAudioHardware::kPinMute]=true;AudioOutputTest::service(out);fake_millis+=21;AudioOutputTest::service(out);
  {
    // Battery shutdown: a master fade reaches held silence; zero restores it.
    const auto silent=[](){return std::all_of(fake_i2s_samples.begin(),fake_i2s_samples.end(),[](int32_t v){return v==0;});};
    assert(AudioOutputTest::outputFadePercent()==100);
    AudioOutputTest::fadeOutput(10);fake_i2s_samples.clear();AudioOutputTest::service(out);
    assert(!silent()&&AudioOutputTest::outputFadePercent()<100&&AudioOutputTest::outputFadePercent()>0);
    for(unsigned i=0;i<3;++i)AudioOutputTest::service(out); // 128 live frames per call: 441 frames.
    assert(AudioOutputTest::outputFadePercent()==0);
    fake_i2s_samples.clear();AudioOutputTest::service(out);assert(!fake_i2s_samples.empty()&&silent());
    AudioOutputTest::status(captured);assert(captured.text.find("output_fade_pct=0")!=std::string::npos);
    AudioOutputTest::fadeOutput(0);for(unsigned i=0;i<6;++i)AudioOutputTest::service(out);
    assert(AudioOutputTest::outputFadePercent()<100); // 20 ms is 882 frames.
    AudioOutputTest::service(out);assert(AudioOutputTest::outputFadePercent()==100);
    fake_i2s_samples.clear();AudioOutputTest::service(out);assert(!silent()&&rendererStops==retainedStops);
    AudioOutputTest::fadeOutput(0);assert(AudioOutputTest::outputFadePercent()==100);
  }
  Wire.regs[0][67] |= 0x20; // detected headphones
  fake_millis += 100; AudioOutputTest::service(out);
  for (unsigned i = 0; i < 5; ++i) AudioOutputTest::service(out);
  assert(!speaker && AudioOutputTest::headphones() && Wire.regs[1][32] == 6 && Wire.regs[0][64] == 12);
  assert(SynthLimiter::inputGain.target == 1);  // Headphones get no drive.
  assert(Wire.regs[1][36] == 0x91 && Wire.regs[1][37] == 0x91);
  assert(Wire.regs[1][40] == 0x4E && Wire.regs[1][41] == 0x4E);
  const unsigned beforeRoute = rendererCalls;
  fake_millis += 20;
  for (unsigned i = 0; i < 5; ++i) AudioOutputTest::service(out);
  assert(routeChanging && AudioOutputTest::playbackReady() && rendererCalls > beforeRoute);
  Wire.regs[0][37] = 0xAA;
  fake_millis += 20;
  for (unsigned i = 0; i < 5; ++i) AudioOutputTest::service(out);
  assert(!routeChanging && Wire.regs[0][64] == 0 && AudioOutputTest::active());
  assert(AudioOutputTest::setVolume(3)); AudioOutputTest::service(out);
  fake_gpio_value[HexBoardAudioHardware::kPinVolumeUp] = false;
  AudioOutputTest::service(out); fake_millis+=21; AudioOutputTest::service(out);
  assert(AudioOutputTest::volumeStep()==4 && Wire.regs[1][36]==0x98 && Wire.regs[1][37]==0x98);
  assert(Wire.regs[1][38]==0x91);
  fake_gpio_value[HexBoardAudioHardware::kPinVolumeUp] = true;
  AudioOutputTest::service(out); fake_millis+=21; AudioOutputTest::service(out);
  assert(outputPeak >= 32767u * 24576u && shortWrites == 0);
  // Unplug drops output flags before the codec's debounced jack bit changes.
  // That transient must not destroy the renderer before routing catches up.
  Wire.regs[0][37] = 0;
  fake_millis += 100; AudioOutputTest::service(out);
  AudioOutputTest::service(out);
  assert(AudioOutputTest::active() && powerMissing && rendererStops==retainedStops);
  fake_millis += 100;
  for (unsigned i = 0; i < 5; ++i) AudioOutputTest::service(out);
  assert(AudioOutputTest::active() && powerMissing && rendererStops==retainedStops);
  Wire.regs[0][67] &= ~0x60;
  AudioOutputTest::setMuted(true);
  fake_millis += 100; AudioOutputTest::service(out);
  for (unsigned i = 0; i < 5; ++i) AudioOutputTest::service(out);
  assert(speaker && !AudioOutputTest::headphones() && (Wire.regs[1][31] & 0xC0) == 0);
  assert(SynthLimiter::inputGain.target > 1);
  assert(routeChanging && !powerMissing && rendererStops==retainedStops);
  Wire.regs[0][37] = 0x90;
  fake_millis += 20;
  for(unsigned i=0;i<5;++i)AudioOutputTest::service(out);
  assert(AudioOutputTest::volumeStep()==retainedVolume && AudioOutputTest::muted());
  assert(Wire.regs[1][36]==0x7f && Wire.regs[1][37]==0x7f && Wire.regs[1][38]==0x7f);
  AudioOutputTest::setMuted(false);
  assert(AudioOutputTest::setVolume(7));AudioOutputTest::service(out);
  assert(AudioOutputTest::active() && !routeChanging && Wire.regs[0][64]==0 && Wire.regs[1][38]==0x8E);
  assert(Wire.regs[1][36]==0x98 && Wire.regs[1][37]==0x98);
  // One missing I2C response can recover, including while updating volume.
  assert(AudioOutputTest::setVolume(8));
  Wire.fail = true; fake_millis += 100; AudioOutputTest::service(out);
  assert(AudioOutputTest::active() && rendererStops==retainedStops);
  Wire.fail = false; fake_millis += 20;
  for (unsigned i = 0; i < 5; ++i) AudioOutputTest::service(out);
  assert(Wire.regs[1][38]==0x8C && rendererStops==retainedStops);
  // Missing power on one route gets a bounded jack-detection grace period.
  Wire.regs[0][37] = 0;
  for (unsigned i = 0; i < 3; ++i) {
    fake_millis += 100;
    for (unsigned j = 0; j < 5; ++j) AudioOutputTest::service(out);
    assert(AudioOutputTest::active() && powerMissing);
  }
  fake_millis += 100;AudioOutputTest::service(out);AudioOutputTest::service(out);
  assert(!AudioOutputTest::active()&&rendererStops==retainedStops+1);
  AudioOutputTest::stop(out);
  // Codec volume/mute must not discard bits from the submitted digital signal.
  auto wide=live; static int32_t wideFixture[256];
  wide.renderWide=[]()->const int32_t* {for(unsigned i=0;i<256;++i)wideFixture[i]=i%2 ? -0x1234500 : 0x1234500;return wideFixture;};
  fake_gpio_value[HexBoardAudioHardware::kPinVolumeUp]=true;
  fake_gpio_value[HexBoardAudioHardware::kPinVolumeDown]=true;
  assert(AudioOutputTest::setVolume(0));
  assert(AudioOutputTest::startSource(wide,"stereo",out));
  fake_millis+=16;AudioOutputTest::service(out);fake_millis+=1601;AudioOutputTest::service(out);
  Wire.regs[0][37]=0x90;Wire.regs[0][3]=2;fake_millis+=1601;AudioOutputTest::service(out);
  for(unsigned i=0;i<10;++i)AudioOutputTest::service(out);
  assert(Wire.regs[1][38]==0x7f && Wire.regs[1][42]==0x04);
  assert(wideSourceBlock && !sourceBlock);
  assert(AudioOutputTest::setVolume(6));AudioOutputTest::service(out);
  assert(Wire.regs[1][38]==0x91);
  assert(AudioOutputTest::setVolume(16));AudioOutputTest::service(out);
  assert(Wire.regs[1][38]==0x80 && (Wire.regs[1][42]&0x1c)==0x04);
  assert(AudioOutputTest::setVolume(6));AudioOutputTest::service(out);
  Wire.regs[0][67]|=0x20;fake_millis+=100;AudioOutputTest::service(out);AudioOutputTest::service(out);
  assert(Wire.regs[1][36]==0x98 && Wire.regs[1][40]==0x06 && Wire.regs[1][38]==0x91);
  AudioOutputTest::stop(out);
  assert(Wire.clock==100000);
  assert(AudioOutputTest::volumeStep()==4);
  // Fixed-level diagnostic tones do not retarget the live volume controls.
  AudioOutputTest::start("speaker", out);
  assert(AudioOutputTest::volumeStep()==4);
  AudioOutputTest::stop(out);
  assert(AudioOutputTest::setVolume(16));const auto beforeLimit=AudioOutputTest::volumeSerial();
  fake_gpio_value[HexBoardAudioHardware::kPinVolumeUp]=false;
  rocker(fake_millis);fake_millis+=21;rocker(fake_millis);
  assert(AudioOutputTest::volumeStep()==16&&AudioOutputTest::volumeSerial()==uint8_t(beforeLimit+1));
  const auto beforeSame=AudioOutputTest::volumeSerial();assert(AudioOutputTest::setVolume(16));assert(AudioOutputTest::volumeSerial()==beforeSame);
  fake_gpio_value[HexBoardAudioHardware::kPinVolumeUp]=true;
  rocker(fake_millis); fake_millis+=21; rocker(fake_millis);
  AudioOutputTest::stop(out);
  live.renderWide=renderWideSource;
  Wire.regs[0][67]=0;
  assert(AudioOutputTest::startSource(live,"stereo",out));
  fake_millis+=16;AudioOutputTest::service(out);
  fake_millis+=1601;AudioOutputTest::service(out);
  Wire.regs[0][37]=0x90;Wire.regs[0][3]=2;
  assert(AudioOutputTest::volumeStep()==6 && Wire.regs[1][38]==0x91 && Wire.regs[1][36]==0x80);
  for (unsigned i=0;i<4;++i) AudioOutputTest::refill();
  fake_i2s_samples.clear();
  assert(AudioOutputTest::pauseForSwitch());
  AudioOutputTest::refill();
  assert(AudioOutputTest::pausedForSwitch()&&fake_i2s_running);
  for (unsigned i=0;i<128;++i) assert(fake_i2s_samples[i*2]==int32_t((127-i)*65536));
  // Unplug/replug may overlap quiesce. Keep the pending synth replacement valid
  // while the analog drivers are muted and changing.
  Wire.regs[0][67] |= 0x20;
  fake_millis += 100; AudioOutputTest::service(out); AudioOutputTest::service(out);
  assert(routeChanging && AudioOutputTest::pausedForSwitch() && Wire.regs[0][64]==12);
  const unsigned calls=rendererCalls,stops=rendererStops;
  AudioOutputTest::releasePausedSource();
  assert(AudioOutputTest::stageSource(live)&&!AudioOutputTest::playbackReady());
  fake_i2s_samples.clear();
  AudioOutputTest::refill();
  assert(rendererCalls==calls&&rendererStops==stops+1&&fake_i2s_running&&Wire.clock==400000);
  for (auto sample : fake_i2s_samples) assert(sample==0);
  AudioOutputTest::activateSource();
  fake_i2s_samples.clear();
  AudioOutputTest::refill();
  assert(AudioOutputTest::playbackReady()&&rendererCalls==calls+1);
  for (unsigned i=0;i<128;++i) assert(fake_i2s_samples[i*2]==int32_t((i+1)*65536));
  Wire.regs[0][37] = 0xAA;
  fake_millis += 20;
  for (unsigned i = 0; i < 5; ++i) AudioOutputTest::service(out);
  assert(!routeChanging && Wire.regs[0][64]==0);
  assert(AudioOutputTest::pauseForSwitch());AudioOutputTest::refill();
  assert(AudioOutputTest::stageCurrentSource());
  assert(!AudioOutputTest::pauseForSwitch());++fake_audio_micros;
  fake_i2s_samples.clear();AudioOutputTest::refill();
  assert(!AudioOutputTest::playbackReady()&&!AudioOutputTest::firstWarmBlockUs()&&rendererStops==stops+1&&fake_i2s_running);
  for(auto sample:fake_i2s_samples)assert(sample==0);
  AudioOutputTest::activateSource();AudioOutputTest::refill();
  assert(AudioOutputTest::playbackReady()&&rendererStops==stops+1&&fake_i2s_running);
  // A short on the active route shuts down even when driver power is missing.
  Wire.regs[0][37] = 0;
  Wire.regs[1][31] |= 1;
  fake_millis += 100;
  for (unsigned i = 0; i < 5; ++i) AudioOutputTest::service(captured);
  assert(!AudioOutputTest::active() && rendererStops == stops+2);
  assert(captured.text.find("reason=output_short") != std::string::npos);
  AudioOutputTest::stop(out);
  // A fixture uses its selected gain without changing either saved rocker step.
  const unsigned savedSpeaker=speakerVolume,savedHeadphones=headphoneVolume;
  fake_gpio_value[HexBoardAudioHardware::kPinMute]=true;
  assert(AudioOutputTest::startPowerSample(live,true,8,true,out));
  Wire.regs[0][67]=0;
  fake_millis+=16;AudioOutputTest::service(out);
  fake_millis+=1601;AudioOutputTest::service(out);
  assert(AudioOutputTest::playbackReady()&&Wire.regs[1][38]==0x8c);
  fake_millis=started+kPowerSampleMs;AudioOutputTest::service(out);
  assert(!AudioOutputTest::active()&&speakerVolume==savedSpeaker&&headphoneVolume==savedHeadphones);
  const auto levels=ListeningLevels::pack(3,11);
  AudioOutputTest::restoreListeningLevels(levels);
  assert(AudioOutputTest::listeningLevels()==levels&&speakerVolume==3&&headphoneVolume==11);
  AudioOutputTest::restoreListeningLevels(ListeningLevels::pack(17,11));
  assert(AudioOutputTest::listeningLevels()==levels&&speakerVolume==3);
  assert(AudioOutputTest::setVolume(6)&&AudioOutputTest::listeningLevels()==levels);
  // A jack mismatch is caught before the DAC is unmuted.
  assert(AudioOutputTest::startPowerSample(live,false,8,true,out));
  Wire.regs[0][67]=0;
  fake_millis+=16;AudioOutputTest::service(out);
  fake_millis+=1601;AudioOutputTest::service(captured);
  assert(!AudioOutputTest::active()&&Wire.regs[0][64]==12);
  assert(captured.text.find("reason=power_sample_route")!=std::string::npos);
  std::cout << "Audio clocks, channel isolation, fixed levels, rollover timeout, mute and bus failure tests passed\n";
}
