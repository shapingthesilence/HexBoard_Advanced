#pragma once

#include <Arduino.h>
#include <stdint.h>
#include "led_animation.h"
#include "led_power.h"
#include "../content/preview.h"

namespace LedDiagnostics {
// Keys beside borrowed key controls rest at this fraction (of 256, before gamma).
constexpr unsigned kKeyShade=96;

enum class Pattern : uint8_t {
  Off = 0,
  White = 1,
  Rainbow = 2,
  Blink = 3,
  Sweep = 4,
  Burst = 5,
  Random = 6,
  Scan = 7,
  CalibrationPeaks = 8,
  CalibrationRest = 9,
  CalibrationLive = 10
};

static constexpr uint8_t kPatternMax = static_cast<uint8_t>(Pattern::CalibrationLive);

struct Config {
  bool power_enabled = true;
  uint8_t brightness = LedPower::kDefaultBrightness;
  Pattern pattern = Pattern::Off;
  LedAnimation::Mode animation = LedAnimation::Mode::Splash;
  uint8_t animationContrast = 0;
};

struct Stats {
  bool baseline_valid = false;
  uint32_t baseline_frame = 0;
  uint32_t frames = 0;
  uint32_t samples = 0;
  int32_t mean_delta = 0;
  uint32_t rms_delta = 0;
  uint32_t peak_to_peak_delta = 0;
  uint32_t max_abs_delta = 0;
  uint32_t noise_rms_x100 = 0;  // Pooled per-key temporal standard deviation, ADC counts * 100.
  uint32_t max_key_pp = 0;
  uint32_t frame_gaps = 0;
  uint16_t worst_key = 0;
  uint32_t jitter_pp_us = 0;
  uint32_t settle_overruns = 0;
};

void begin();
// Content supplies HSV; user brightness, RGB16 conversion and the advertised
// source-current limit apply uniformly to layout, sampler and pattern output.
void setWebColors(const HexBoardContent::Color* colors, bool allowAnimation = true);
void clearWebColors();
// The colour a key's light rests at, as RGB565 at full strength, so the screen
// can name a key in its own colour; 0 for a key that stays dark.
uint16_t keyColor565(unsigned key);
// The same light as bright as it rests beside the others: dim where the scale
// leaves a key out, 0 where it is dark.
uint16_t keyLight565(unsigned key);
// Sampler RGB + presence per Hall key; preserves the web/layout palette.
void setSamplerColors(const uint8_t* colors);
void clearSamplerColors();
// Sketchbook ghost: per-key 0-255 blend toward the paper colour, or nullptr.
// The array must stay valid while set; frames run at the animation rate.
void setOverlay(const uint8_t* levels);
uint8_t keyRadius(unsigned key); // 0 at the centre key, 255 at the farthest.
// Keys an on-screen tool lights itself (the sound editor's key controls): each
// listed Hall key shows its RGB565 colour in place of the layout's, without
// the animation or the Sketchbook ghost; black is a dark key. Brightness, the
// source-current limit and the power iris still apply. The list is copied;
// count 0 gives the keys back. At most kKeyLights keys.
static constexpr unsigned kKeyLights=20;
void setKeyLights(const uint8_t* keys,const uint16_t* rgb565,unsigned count);
// Layout keys to dim while key lights are shown (the playable keys around
// them), so the lit keys stand out. They keep their colour and animation at
// about a third of the level. Copied; count 0 clears. At most kKeyLights keys.
void setKeyShade(const uint8_t* keys,unsigned count);
// Bench: each lit key's emitted PWM as key=RRGGBB, after brightness and the current limit.
void printKeyLights(Stream& out);
// Guided calibration overlay; underlying layout/sampler colors are retained.
// nullptr releases it. A temporary minimum preview brightness is not a setting.
void setCalibrationColors(const HexBoardContent::Color* colors);
static constexpr unsigned kAnimationFrameMs=17;
static constexpr unsigned kAnimationSlicePixels=8;
static constexpr unsigned kAnimationSliceBudgetUs=30;
unsigned servicePeriodUs();
unsigned requestedCurrentMa(); // Complete frame before limiting, or UINT32_MAX while unknown.
unsigned chargeReserveMa(unsigned source); // Brightness allowance plus any older frame still on the rail.
unsigned usbSourceMa(); // Debounced USB advertisement; 0 while the detector reads no USB.
bool startAnimationBench(); // Ten seconds of eight visual-only waves; no musical events.
void service();
bool startRamp(uint8_t maximum, uint32_t durationMs);
void stopRamp();
void printRamp(Stream& out);
// Exact PWM uses a source-sized patch or explicitly drives the whole board
// without a limiter. Either fixture ends if its source changes.
bool setPowerSample(uint8_t brightness, uint8_t red, uint8_t green, uint8_t blue,
                    bool direct=false,bool whole=false);
void printPowerSample(Stream& out);
void setPowerEnabled(bool enabled);
// Every rail-on opens the keys from the board center (after a brief black
// hold) and every user-facing switch-off closes them toward it; measurement
// fixtures stay immediate. setPowerEnabled(false) remains an immediate cut
// for maintenance, fixtures and bench commands.
static constexpr uint32_t kLightsOpenMs = 700, kLightsCloseMs = 900;
// Animated LED power: on opens (or reverses a closing iris), off closes.
void setLightsOn(bool on);
// Switch off over `ms`: with `iris` (the normal case), keys close toward the
// center and LED power reads off at once while the rail stays up until done;
// without it, the whole frame fades uniformly.
void fadeOut(uint32_t ms, bool iris = false);
bool fading();
// LED power on, opening over `ms`.
void powerOn(uint32_t ms);
bool opening();
void setPowerLeaseMs(uint32_t ms);  // Test watchdog; zero disables the lease.
void setBrightness(uint8_t brightness);
void setPattern(Pattern pattern);
void setAnimation(LedAnimation::Mode mode);
void setIncomingLights(bool on); // MIDI In lights the keys: Glow, with Animation off.
void setAnimationContrast(uint8_t contrast);
Config config();
bool webColorsActive();
Stats stats();
bool captureBaseline();
void resetStats();
const char* patternName(Pattern pattern);
bool parsePattern(const char* text, Pattern& out);
void printStatus(Stream& out);
void printReport(Stream& out);

}  // namespace LedDiagnostics
