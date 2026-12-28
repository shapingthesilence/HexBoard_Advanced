#include "led_diagnostics.h"

#include "led_transport.h"
#include "led_power.h"
#include "midi_output.h"
#include <string.h>
#include <algorithm>
#include <new>
#include <hardware/timer.h>
#include "../config/hardware.h"
#include "../config/led_map.h"
#include "../scanner/hall_scanner.h"
#include "../scanner/key_map.h"
#include "../calibration/calibration.h"

namespace {

using namespace HexBoardHardware;
static_assert(LedColorMath::LimitRelease::kFrameMs==LedDiagnostics::kAnimationFrameMs,
              "Limiter release steps once per visual frame");

static constexpr uint16_t kLedUpdateMs = 33;

LedTransport g_strip;
LedDiagnostics::Config g_config;
uint8_t g_animation_headroom=LedAnimation::kDefaultHeadroom;
uint16_t g_rest_level16=LedAnimation::restLevel16(LedAnimation::kDefaultHeadroom);

LedPower::Budget g_budget;
// LED service owns the debounced USB advertisement; charging reads usbSourceMa().
LedPower::SourceLimit g_source_limit;
unsigned g_raw_source=0;
bool g_rail_on=false;
unsigned g_last_budget=0,g_last_available=0;
bool g_baseline_valid = false;
uint32_t g_baseline_frame = 0;
uint32_t g_last_stats_frame = 0;
uint32_t g_last_led_update_ms = 0;
uint32_t g_power_ready_ms = 0;
uint32_t g_prng = 0x12345678u;
bool g_dirty = true;
bool g_web_colors = false,g_sampler_colors=false;
bool g_calibration_colors=false;
bool g_allow_animation=true;
bool g_power_sample=false;
bool g_sample_direct=false,g_sample_all=false;
unsigned g_sample_pixels=kLedCount,g_sample_source=0;
uint8_t g_sample_brightness=0,g_sample_rgb[3]={};
LedColorMath::Rgb16 g_sample_color;
uint32_t g_animation_setup_max=0,g_animation_render_max=0,g_led_transport_max=0;
uint32_t g_animation_frames=0,g_animation_interval_max_ms=0,g_animation_late_frames=0;
uint32_t g_animation_last_start=0,g_animation_compose_start=0,g_animation_compose_max=0;
bool g_animation_contiguous=false,g_animation_bench=false;
uint32_t g_animation_output_count=0,g_animation_output_last=0,g_animation_output_interval_max=0;
bool g_animation_output_contiguous=false;
uint32_t g_animation_bench_end=0,g_animation_bench_next=0;
unsigned g_animation_bench_seed=0;
bool g_incoming_lights=false;
// Lighting the keys for MIDI In needs an animation: Glow, when the player has none.
LedAnimation::Mode animation(){return g_incoming_lights&&g_config.animation==LedAnimation::Mode::Off?LedAnimation::Mode::Glow:g_config.animation;}
bool animated(){return !g_power_sample && animation()!=LedAnimation::Mode::Off && g_allow_animation && !g_calibration_colors && (g_web_colors||g_sampler_colors||g_config.pattern==LedDiagnostics::Pattern::Off);}
HexBoardContent::Color g_calibration_palette[kLedCount];
uint8_t g_sampler_palette[kLedCount][4]={};
bool g_rendering=false;
unsigned g_render_cursor=0;
HexBoardContent::Color g_web_palette[kLedCount];
uint32_t g_power_lease_deadline = 0;
bool g_power_lease_active = false;
bool g_ramp_active = false;
uint8_t g_ramp_max = 0, g_ramp_last = 0;
uint32_t g_ramp_start = 0, g_ramp_duration = 0;
const char* g_ramp_state = "idle";
// Power-saver/shutdown fade: an output gain that ends by switching LED power off.
bool g_fading = false;
uint32_t g_fade_start = 0, g_fade_ms = 0, g_fade_frame_ms = 0;
// Power iris: opening on power-on, closing on power-off. Each key's distance
// from the board center (0-255) is computed once at begin(), in SRAM.
uint8_t g_key_radius[kLedCount] = {};
const uint8_t* g_overlay=nullptr;
// Key lights: a short list, found through one bit per key.
uint8_t g_key_light_key[LedDiagnostics::kKeyLights]={};
uint16_t g_key_light_color[LedDiagnostics::kKeyLights]={};
uint32_t g_key_light_mask[(kLedCount+31)/32]={};
unsigned g_key_lights=0;
uint32_t g_key_shade_mask[(kLedCount+31)/32]={};
enum class Iris : uint8_t { None, Pending, Opening, Closing };
Iris g_iris = Iris::None;
uint32_t g_iris_start = 0, g_iris_ms = 0, g_iris_frame_ms = 0, g_iris_armed = 0;
// Power-on keeps the keys black this long after the rail settles (or after the
// iris is armed, if the rail is already up) before opening. Black frames go out
// meanwhile, so whatever the LEDs show at power-up is overwritten unseen.
constexpr uint32_t kIrisDarkMs = 40;
int g_iris_front = 0;
constexpr int kIrisBand = 56;      // Radius units of bright leading edge.
constexpr unsigned kIrisGlow = 210; // Edge mix toward white, of 256.
// A closing iris ends with LED power off, or (USB idle) with the rail asleep.
enum class CloseTo : uint8_t { Off, Sleep };
CloseTo g_close_to = CloseTo::Off;
uint32_t g_iris_open_ms = LedDiagnostics::kLightsOpenMs;
// Measurement fixtures keep exact, immediate output: no iris.
bool fixtureActive() { return g_power_sample || g_ramp_active; }
uint32_t isqrt64(uint64_t value);
// Start the opening (closing) iris where the current front is, so a reversal
// mid-animation continues from what is lit instead of jumping.
void startIris(Iris mode, uint32_t ms, uint32_t now) {
  const bool moving = g_iris == Iris::Opening || g_iris == Iris::Closing;
  const int travel = 255 + 2 * kIrisBand;
  const int front = !moving ? (mode == Iris::Opening ? -kIrisBand : 255 + kIrisBand)
                            : std::max(-kIrisBand, std::min(255 + kIrisBand, g_iris_front));
  uint32_t p = 0;  // Progress 0..1024 that puts the new curve at `front`.
  if (mode == Iris::Opening) {
    // front = -B + T*(1-(1-p)^2): 1-p = sqrt(1-(front+B)/T).
    const uint64_t rest = uint64_t(travel - (front + kIrisBand)) * 1024 * 1024 / travel;
    p = 1024 - std::min<uint32_t>(1024, isqrt64(rest));
  } else {
    // front = 255+B - T*p^2: p = sqrt((255+B-front)/T).
    const uint64_t done = uint64_t(255 + kIrisBand - front) * 1024 * 1024 / travel;
    p = std::min<uint32_t>(1024, isqrt64(done));
  }
  g_iris = mode; g_iris_ms = ms; g_iris_start = now - uint32_t(uint64_t(p) * ms / 1024);
  g_iris_frame_ms = now - LedDiagnostics::kAnimationFrameMs; g_dirty = true;
}
struct KeyNoise {
  int64_t sum = 0;
  uint64_t squares = 0;
  int16_t min = 0, max = 0;
};
// Noise qualification only: allocated by the first `led baseline`, then kept until reboot.
struct NoiseWorkspace { uint16_t baseline[kMainKeyCount] = {}; KeyNoise noise[kMainKeyCount]; };
NoiseWorkspace* g_noise_workspace = nullptr;

struct Accumulator {
  uint32_t frames = 0;
  uint32_t samples = 0;
  int64_t sum_delta = 0;
  uint64_t sum_sq_delta = 0;
  int32_t min_delta = 0;
  int32_t max_delta = 0;
  uint32_t max_abs_delta = 0;
  uint16_t worst_key = 0;
  uint32_t jitter_pp_us = 0;
  uint32_t settle_overruns = 0;
  uint32_t frame_gaps = 0;
};

Accumulator g_acc;

uint32_t absDelta(int32_t value) {
  return value < 0 ? static_cast<uint32_t>(-value) : static_cast<uint32_t>(value);
}

uint32_t isqrt64(uint64_t value) {
  uint64_t bit = 1ull << 62;
  while (bit > value) {
    bit >>= 2;
  }

  uint64_t root = 0;
  while (bit != 0) {
    if (value >= root + bit) {
      value -= root + bit;
      root = (root >> 1) + bit;
    } else {
      root >>= 1;
    }
    bit >>= 2;
  }
  return static_cast<uint32_t>(root);
}

using LedColor=LedColorMath::Rgb16;
LedColor rgb(uint8_t r,uint8_t g,uint8_t b){return LedColorMath::drive(LedTransport::Color(r,g,b),g_config.brightness);}
LedColor white(){return rgb(255,255,255);}

LedColor colorWheel(uint8_t pos) {
  pos = 255u - pos;
  if (pos < 85u) {
    return rgb(static_cast<uint8_t>(255u - pos * 3u), 0, static_cast<uint8_t>(pos * 3u));
  }
  if (pos < 170u) {
    pos -= 85u;
    return rgb(0, static_cast<uint8_t>(pos * 3u), static_cast<uint8_t>(255u - pos * 3u));
  }
  pos -= 170u;
  return rgb(static_cast<uint8_t>(pos * 3u), static_cast<uint8_t>(255u - pos * 3u), 0);
}

void fillAll(LedColor color) {
  for (uint16_t i = 0; i < kLedCount; ++i) {
    g_strip.setPixelColor(i, color);
  }
}

void clearStrip() {
  fillAll(0);
  g_strip.show();
}

void latchIris(uint32_t now) {
  if (g_iris != Iris::Opening && g_iris != Iris::Closing) return;
  const uint32_t elapsed = now - g_iris_start;
  const int p = elapsed >= g_iris_ms ? 1024 : int(elapsed * 1024 / g_iris_ms);
  const int travel = 255 + 2 * kIrisBand;
  const int q = 1024 - p;
  g_iris_front = g_iris == Iris::Opening
      ? -kIrisBand + travel * (1024 - q*q/1024) / 1024
      : 255 + kIrisBand - travel * (p*p/1024) / 1024;
}

void __not_in_flash_func(renderWebPixel)(unsigned i,unsigned animationHeadroom) {
  if(g_power_sample){
    // Spread the powered pixels along the chain. The last pixel always belongs
    // to a nonempty patch and is the readback point for its emitted PWM.
    const bool lit=(i+1)*g_sample_pixels/kLedCount!=i*g_sample_pixels/kLedCount;
    g_strip.setPixelColor(i,lit?g_sample_color:LedColor{});return;
  }
  LedColor color;
  if(g_calibration_colors){const auto c=g_calibration_palette[i];color=LedColorMath::hsv(c.hue,c.saturation,c.value);}
  else if(g_animation_bench)color=LedColorMath::hsv(i*3600/kLedCount,255,255);
  else if(g_sampler_colors&&!(g_web_colors&&g_iris==Iris::Opening)){const auto* c=g_sampler_palette[i];color=LedTransport::Color(c[0],c[1],c[2]);}
  else if(g_web_colors){const auto c=g_web_palette[i];color=LedColorMath::hsv(c.hue,c.saturation,c.value);}
  else color=LedTransport::Color(80,180,255);
  {
    // Content always rests at the Glow/Splash floor, so animation Off, previews
    // and the calibration overlay keep the brightness of the lights at idle.
    const unsigned level=animationHeadroom?LedAnimation::engine.level16(i,animationHeadroom):g_rest_level16;
    color={uint16_t((uint32_t(color.r)*level+32767)/65535),
           uint16_t((uint32_t(color.g)*level+32767)/65535),
           uint16_t((uint32_t(color.b)*level+32767)/65535)};
  }
  if(g_overlay&&g_overlay[i]){
    // Sketchbook paper #F4E4C1.
    const unsigned t=g_overlay[i];constexpr LedColor paper=LedTransport::Color(244,228,193);
    color={uint16_t(color.r+(int(paper.r)-int(color.r))*int(t)/255),uint16_t(color.g+(int(paper.g)-int(color.g))*int(t)/255),uint16_t(color.b+(int(paper.b)-int(color.b))*int(t)/255)};
  }
  if((g_key_shade_mask[i>>5]>>(i&31))&1)
    color={uint16_t(color.r*LedDiagnostics::kKeyShade>>8),uint16_t(color.g*LedDiagnostics::kKeyShade>>8),uint16_t(color.b*LedDiagnostics::kKeyShade>>8)};
  if((g_key_light_mask[i>>5]>>(i&31))&1){
    for(unsigned n=0;n<g_key_lights;++n)if(g_key_light_key[n]==i){
      const unsigned c=g_key_light_color[n];
      color=LedTransport::Color(uint8_t((c>>11)*255/31),uint8_t(((c>>5)&63)*255/63),uint8_t((c&31)*255/31));
      break;
    }
  }
  if(g_iris==Iris::Pending)color={};
  else if(g_iris==Iris::Opening||g_iris==Iris::Closing){
    // The front moves through the radius; keys behind it are lit, keys at it
    // glow toward white, and keys past it are dark.
    const int front=g_iris_front;
    const int r=g_key_radius[i];
    if(r>front)color={};
    else if(r>front-kIrisBand){
      const unsigned glow=unsigned(kIrisBand-(front-r))*kIrisGlow/kIrisBand;
      color={uint16_t(color.r+(65535u-color.r)*glow/256),uint16_t(color.g+(65535u-color.g)*glow/256),uint16_t(color.b+(65535u-color.b)*glow/256)};
    }
  }
  g_strip.setPixelColor(HexBoardLeds::pixelForKey(i),LedColorMath::drive(color,g_config.brightness));
}

// Diagnostic patterns have no per-key content for the iris glow: pending
// power-on keeps them black, and an opening or closing iris darkens keys
// beyond its front.
void showPattern() {
  if (g_iris != Iris::None)
    for (unsigned key = 0; key < kLedCount; ++key)
      if (g_iris == Iris::Pending || int(g_key_radius[key]) > g_iris_front)
        g_strip.setPixelColor(HexBoardLeds::pixelForKey(key), LedColor{});
  g_strip.show();
}

void renderPattern(const HallScanFrame& frame, uint32_t now_ms) {
  if (!g_web_colors && !g_sampler_colors && (g_config.pattern == LedDiagnostics::Pattern::CalibrationPeaks ||
      g_config.pattern == LedDiagnostics::Pattern::CalibrationRest ||
      g_config.pattern == LedDiagnostics::Pattern::CalibrationLive)) {
    const bool live = g_config.pattern == LedDiagnostics::Pattern::CalibrationLive;
    const bool rest = live || g_config.pattern == LedDiagnostics::Pattern::CalibrationRest;
    uint16_t low = 4095, high = 0;
    if (rest) for (unsigned key = 0; key < kMainKeyCount; ++key) {
      const uint16_t value = live ? frame.raw[key] : Calibration::capturedRestRaw(key);
      if ((live || value) && value < low) low = value;
      if (value > high) high = value;
    }
    for (unsigned key = 0; key < kMainKeyCount; ++key) {
      const uint16_t value = rest ? (live ? frame.raw[key] : Calibration::capturedRestRaw(key)) : Calibration::capturedRawDelta(key);
      LedColor color = rgb(64,64,64);
      if ((rest && (live || value)) || (!rest && value > 8)) {
        const unsigned position = rest ? (high == low ? 512u : (value-low)*1024u/(high-low))
                                      : (value >= 1600 ? 1024u : value*1024u/1600u);
        // Shared, non-wrapping blue -> cyan -> green -> yellow -> red scale.
        const unsigned segment = position / 256u, t = position % 256u;
        color = segment == 0 ? rgb(0,t,255) : segment == 1 ? rgb(0,255,255-t)
              : segment == 2 ? rgb(t,255,0) : segment == 3 ? rgb(255,255-t,0) : rgb(255,0,0);
      }
      g_strip.setPixelColor(HexBoardLeds::pixelForKey(key), color);
    }
    showPattern();
    return;
  }
  if (g_web_colors || g_sampler_colors) {
    const unsigned animationHeadroom=animated()?g_animation_headroom:0;
    for(unsigned i=0;i<kLedCount;++i)renderWebPixel(i,animationHeadroom);
    showPattern();
    return;
  }
  const uint32_t tick = now_ms / kLedUpdateMs;

  switch (g_config.pattern) {
    case LedDiagnostics::Pattern::Off:
      fillAll(0);
      break;

    case LedDiagnostics::Pattern::White:
      fillAll(white());
      break;

    case LedDiagnostics::Pattern::Rainbow:
      for (uint16_t i = 0; i < kLedCount; ++i) {
        const uint8_t pos = static_cast<uint8_t>(((static_cast<uint32_t>(i) * 256u) / kLedCount) + tick);
        g_strip.setPixelColor(i, colorWheel(pos));
      }
      break;

    case LedDiagnostics::Pattern::Blink:
      fillAll(((now_ms / 500u) & 1u) ? white() : 0);
      break;

    case LedDiagnostics::Pattern::Sweep: {
      fillAll(0);
      const uint16_t head = static_cast<uint16_t>(tick % kLedCount);
      for (uint8_t i = 0; i < 10; ++i) {
        const uint8_t level = static_cast<uint8_t>(255u - (i * 22u));
        g_strip.setPixelColor((head + i) % kLedCount, rgb(level, level, level));
      }
      break;
    }

    case LedDiagnostics::Pattern::Burst:
      fillAll(((now_ms / 80u) % 8u) == 0u ? white() : 0);
      break;

    case LedDiagnostics::Pattern::Random:
      for (uint16_t i = 0; i < kLedCount; ++i) {
        g_prng = 1664525u * g_prng + 1013904223u;
        const uint8_t r = static_cast<uint8_t>(g_prng >> 24);
        g_prng = 1664525u * g_prng + 1013904223u;
        const uint8_t g = static_cast<uint8_t>(g_prng >> 24);
        g_prng = 1664525u * g_prng + 1013904223u;
        const uint8_t b = static_cast<uint8_t>(g_prng >> 24);
        g_strip.setPixelColor(i, rgb(r, g, b));
      }
      break;

    case LedDiagnostics::Pattern::Scan: {
      fillAll(0);
      const uint16_t phase = static_cast<uint16_t>(frame.frame_id % kLedCount);
      for (uint16_t i = 0; i < kLedCount; ++i) {
        if (((i + phase) % 6u) == 0u) {
          g_strip.setPixelColor(i, white());
        }
      }
      break;
    }
  }

  showPattern();
}

void accumulateStats(const HallScanFrame& frame) {
  if (!g_baseline_valid || !g_noise_workspace || frame.frame_id == g_last_stats_frame) {
    return;
  }
  if (g_acc.frames != 0) {
    const uint32_t distance = frame.frame_id - g_last_stats_frame;
    if (distance > 1u) g_acc.frame_gaps += distance - 1u;
  }
  g_last_stats_frame = frame.frame_id;

  int32_t frame_min = 0;
  int32_t frame_max = 0;
  bool first = true;

  for (uint16_t key = 0; key < kMainKeyCount; ++key) {
    const int32_t delta = static_cast<int32_t>(frame.raw[key]) - static_cast<int32_t>(g_noise_workspace->baseline[key]);
    if (first) {
      frame_min = delta;
      frame_max = delta;
      first = false;
    } else {
      if (delta < frame_min) {
        frame_min = delta;
      }
      if (delta > frame_max) {
        frame_max = delta;
      }
    }

    const uint32_t abs_delta = absDelta(delta);
    if (abs_delta > g_acc.max_abs_delta) {
      g_acc.max_abs_delta = abs_delta;
      g_acc.worst_key = key;
    }

    auto& noise = g_noise_workspace->noise[key];
    noise.sum += delta;
    noise.squares += static_cast<uint64_t>(abs_delta) * abs_delta;
    if (g_acc.frames == 0 || delta < noise.min) noise.min = delta;
    if (g_acc.frames == 0 || delta > noise.max) noise.max = delta;
    g_acc.sum_delta += delta;
    g_acc.sum_sq_delta += static_cast<uint64_t>(abs_delta) * abs_delta;
  }

  if (g_acc.frames == 0) {
    g_acc.min_delta = frame_min;
    g_acc.max_delta = frame_max;
  } else {
    if (frame_min < g_acc.min_delta) {
      g_acc.min_delta = frame_min;
    }
    if (frame_max > g_acc.max_delta) {
      g_acc.max_delta = frame_max;
    }
  }

  ++g_acc.frames;
  g_acc.samples += kMainKeyCount;
  g_acc.jitter_pp_us = frame.frame_period_jitter_us;
  g_acc.settle_overruns += frame.settle_overruns;
}

void resetAccumulator() {
  g_acc = {};
  if (g_noise_workspace) for (auto& noise : g_noise_workspace->noise) noise = {};
  g_last_stats_frame = 0;
}

LedDiagnostics::Stats buildStats() {
  LedDiagnostics::Stats out;
  out.baseline_valid = g_baseline_valid;
  out.baseline_frame = g_baseline_frame;
  out.frames = g_acc.frames;
  out.samples = g_acc.samples;
  out.max_abs_delta = g_acc.max_abs_delta;
  out.worst_key = g_acc.worst_key;
  out.jitter_pp_us = g_acc.jitter_pp_us;
  out.settle_overruns = g_acc.settle_overruns;
  out.frame_gaps = g_acc.frame_gaps;

  if (g_acc.samples > 0 && g_noise_workspace) {
    double variance_sum = 0;
    for (const auto& noise : g_noise_workspace->noise) {
      const double mean = static_cast<double>(noise.sum) / g_acc.frames;
      const double variance = static_cast<double>(noise.squares) / g_acc.frames - mean * mean;
      if (variance > 0) variance_sum += variance;
      const uint32_t pp = noise.max - noise.min;
      if (pp > out.max_key_pp) out.max_key_pp = pp;
    }
    out.noise_rms_x100 = isqrt64(static_cast<uint64_t>(variance_sum * 10000 / kMainKeyCount));
    const int64_t half = static_cast<int64_t>(g_acc.samples / 2u);
    out.mean_delta = static_cast<int32_t>(
      g_acc.sum_delta >= 0
        ? ((g_acc.sum_delta + half) / static_cast<int64_t>(g_acc.samples))
        : ((g_acc.sum_delta - half) / static_cast<int64_t>(g_acc.samples))
    );
    out.rms_delta = isqrt64(g_acc.sum_sq_delta / g_acc.samples);
    out.peak_to_peak_delta = static_cast<uint32_t>(g_acc.max_delta - g_acc.min_delta);
  }

  return out;
}

void printConfig(Stream& out) {
  out.print("led,status,power=");
  out.print(g_config.power_enabled ? 1 : 0);
  out.print(",idle_sleep=");out.print(g_config.power_enabled && LedPower::idle.asleep());
  out.print(",idle_ms=");out.print(LedPower::idle.elapsedMs(millis()));
  out.print(",pattern=");
  out.print(LedDiagnostics::patternName(g_config.pattern));
  out.print(",animation=");out.print(unsigned(g_config.animation));
  out.print(",animation_contrast=");out.print(g_config.animationContrast);
  out.print(",animation_setup_max_us=");out.print(g_animation_setup_max);
  out.print(",animation_render_max_us=");out.print(g_animation_render_max);
  out.print(",transport_max_us=");out.print(g_led_transport_max);
  out.print(",animation_frames=");out.print(g_animation_frames);
  out.print(",animation_interval_max_ms=");out.print(g_animation_interval_max_ms);
  out.print(",animation_late_frames=");out.print(g_animation_late_frames);
  out.print(",animation_output_interval_max_ms=");out.print(g_animation_output_interval_max);
  out.print(",animation_compose_max_us=");out.print(g_animation_compose_max);
  out.print(",animation_bench=");out.print(g_animation_bench);
  out.print(",brightness=");
  out.print(g_config.brightness);
  out.print(",sent_frames=");out.print(g_strip.frames());out.print(",unchanged_frames=");out.print(g_strip.unchanged());
  out.print(",source_ma=");out.print(g_budget.source);out.print(",charger_reserved_ma=");out.print(g_budget.reserved);
  out.print(",led_available_ma=");out.print(g_budget.available);
  out.print(",led_reserve_ma=");out.print(LedDiagnostics::chargeReserveMa(g_budget.source));
  out.print(",led_budget_ma=");out.print(g_last_budget);out.print(",estimated_ma=");out.print(g_rail_on?g_strip.estimatedMa():0);
  out.print(",limit_scale16=");out.print(g_strip.scale16());out.print(",rail_on=");out.print(g_rail_on);out.print(",rgb_bits=16,dither=0");
  out.print(",fading=");out.print(g_fading?1:0);out.print(",fade_scale16=");out.print(g_strip.fadeGain());
  out.print(",iris=");out.print(g_iris==Iris::Opening?"opening":g_iris==Iris::Closing?(g_close_to==CloseTo::Sleep?"closing_sleep":"closing"):g_iris==Iris::Pending?"pending":"none");
  out.print(",web_colors=");
  out.print(g_web_colors ? 1 : 0);out.print(",sampler_colors=");out.print(g_sampler_colors ? 1 : 0);
  out.print(",calibration_colors=");out.print(g_calibration_colors?1:0);
}

void printStats(Stream& out, const LedDiagnostics::Stats& s) {
  out.print(",baseline=");
  out.print(s.baseline_valid ? 1 : 0);
  out.print(",baseline_frame=");
  out.print(s.baseline_frame);
  out.print(",frames=");
  out.print(s.frames);
  out.print(",samples=");
  out.print(s.samples);
  out.print(",mean_delta=");
  out.print(s.mean_delta);
  out.print(",rms_delta=");
  out.print(s.rms_delta);
  out.print(",pp_delta=");
  out.print(s.peak_to_peak_delta);
  out.print(",max_abs_delta=");
  out.print(s.max_abs_delta);
  out.print(",noise_rms_x100=");
  out.print(s.noise_rms_x100);
  out.print(",max_key_pp=");
  out.print(s.max_key_pp);
  out.print(",frame_gaps=");
  out.print(s.frame_gaps);
  out.print(",worst_key=");
  out.print(s.worst_key);
  out.print(",jitter_pp_us=");
  out.print(s.jitter_pp_us);
  out.print(",settle_overruns=");
  out.print(s.settle_overruns);
}

}  // namespace

namespace LedDiagnostics {

void setCalibrationColors(const HexBoardContent::Color* colors){
  if(!colors){if(!g_calibration_colors)return;g_calibration_colors=false;}
  else {if(g_calibration_colors&&!memcmp(g_calibration_palette,colors,sizeof(g_calibration_palette)))return;
    memcpy(g_calibration_palette,colors,sizeof(g_calibration_palette));g_calibration_colors=true;}
  LedPower::idle.activity(millis());
  g_rendering=false;g_dirty=true;
}

uint16_t keyLight565(unsigned key){
  if(key>=kLedCount)return 0;
  LedColor color=LedTransport::Color(80,180,255);
  if(g_sampler_colors){const auto* c=g_sampler_palette[key];color=LedTransport::Color(c[0],c[1],c[2]);}
  else if(g_web_colors){const auto c=g_web_palette[key];color=LedColorMath::hsv(c.hue,c.saturation,c.value);}
  return uint16_t((color.r>>11)<<11|(color.g>>10)<<5|color.b>>11);
}
uint16_t keyColor565(unsigned key){
  if(key>=kLedCount)return 0;
  LedColor color;
  if(g_sampler_colors){
    // Sampler colours are RGB at their own strength: bring the brightest channel to full.
    const auto* c=g_sampler_palette[key];const unsigned top=std::max<unsigned>({c[0],c[1],c[2]});
    if(!top)return 0;
    color={uint16_t(c[0]*65535u/top),uint16_t(c[1]*65535u/top),uint16_t(c[2]*65535u/top)};
  }else if(g_web_colors){const auto c=g_web_palette[key];if(!c.value)return 0;color=LedColorMath::hsv(c.hue,c.saturation,255);}
  else color=LedTransport::Color(80,180,255);
  return uint16_t((color.r>>11)<<11|(color.g>>10)<<5|color.b>>11);
}
void setSamplerColors(const uint8_t* colors){
  if(g_sampler_colors&&!memcmp(g_sampler_palette,colors,sizeof(g_sampler_palette)))return;
  g_rendering=false;g_sampler_colors=false;
  for(unsigned key=0;key<kLedCount;++key){memcpy(g_sampler_palette[key],colors+key*4,4);if(colors[key*4+3]&1)g_sampler_colors=true;else memset(g_sampler_palette[key],0,4);}
  g_dirty=true;
}
void clearSamplerColors(){if(!g_sampler_colors)return;g_rendering=false;g_sampler_colors=false;g_dirty=true;}
void setAnimation(LedAnimation::Mode mode){
  if(unsigned(mode)>unsigned(LedAnimation::Mode::Splash)||mode==g_config.animation)return;
  LedPower::idle.activity(millis());
  g_config.animation=mode;g_animation_contiguous=g_animation_output_contiguous=false;LedAnimation::engine.mode(animation());g_rendering=false;g_dirty=true;
}
void setIncomingLights(bool on){
  if(on==g_incoming_lights)return;
  const auto was=animation();g_incoming_lights=on;if(animation()==was)return;
  g_animation_contiguous=g_animation_output_contiguous=false;LedAnimation::engine.mode(animation());g_rendering=false;g_dirty=true;
}
void setOverlay(const uint8_t* levels){if(levels!=g_overlay)g_dirty=true;g_overlay=levels;}
uint8_t keyRadius(unsigned key){return key<kLedCount?g_key_radius[key]:255;}
void setKeyShade(const uint8_t* keys,unsigned count){
  uint32_t mask[(kLedCount+31)/32]={};
  for(unsigned n=0;n<count;++n)if(keys[n]<kLedCount)mask[keys[n]>>5]|=1u<<(keys[n]&31);
  if(!memcmp(mask,g_key_shade_mask,sizeof(mask)))return;
  memcpy(g_key_shade_mask,mask,sizeof(mask));g_rendering=false;g_dirty=true;
}
void printKeyLights(Stream& out){
  out.print("led_keys,count=");out.print(g_key_lights);out.print(",rail_on=");out.print(g_rail_on);
  for(unsigned n=0;n<g_key_lights;++n){
    const uint32_t pwm=g_strip.outputColor(HexBoardLeds::pixelForKey(g_key_light_key[n]));
    out.print(',');out.print(g_key_light_key[n]);out.print('=');
    for(int shift=20;shift>=0;shift-=4)out.print("0123456789abcdef"[(pwm>>shift)&15]);
  }
  out.println();
}
void setKeyLights(const uint8_t* keys,const uint16_t* rgb565,unsigned count){
  count=std::min(count,kKeyLights);
  if(count==g_key_lights&&(!count||(!memcmp(keys,g_key_light_key,count)&&!memcmp(rgb565,g_key_light_color,count*sizeof(uint16_t)))))return;
  // The frame being composed may hold either list: start it again.
  g_rendering=false;g_dirty=true;
  memset(g_key_light_mask,0,sizeof(g_key_light_mask));g_key_lights=0;
  for(unsigned n=0;n<count;++n){
    if(keys[n]>=kLedCount)continue;
    g_key_light_key[g_key_lights]=keys[n];g_key_light_color[g_key_lights++]=rgb565[n];
    g_key_light_mask[keys[n]>>5]|=1u<<(keys[n]&31);
  }
}
void setAnimationContrast(uint8_t contrast) {
  if (contrast > LedAnimation::kMaxContrast || contrast == g_config.animationContrast) return;
  g_config.animationContrast = contrast;
  g_animation_headroom = LedAnimation::contrastHeadroom(contrast);
  g_rest_level16 = LedAnimation::restLevel16(g_animation_headroom);
  // Contrast sets the resting level of every content mode, animated or not.
  g_rendering = false;
  g_dirty = true;
}
void setWebColors(const HexBoardContent::Color* colors, bool allowAnimation) {
  if(g_allow_animation!=allowAnimation){g_allow_animation=allowAnimation;g_dirty=true;g_rendering=false;}
  if(g_web_colors&&!memcmp(g_web_palette,colors,sizeof(g_web_palette)))return;
  LedPower::idle.activity(millis());
  g_rendering=false;
  for (unsigned i = 0; i < kLedCount; ++i)
    g_web_palette[i] = colors[i];
  g_web_colors = true;
  g_dirty = true;
}
void clearWebColors() {
  if(!g_web_colors)return;
  g_rendering=false;
  g_web_colors = false;g_allow_animation=true;
  g_dirty = true;
}

void begin() {
  pinMode(kPinLedSwitchEnable, OUTPUT);
  digitalWrite(kPinLedSwitchEnable, LOW);
  LedAnimation::engine.mode(animation());
  g_strip.begin();
  clearStrip();
  LedPower::idle.activity(millis());
  // Hex centers in half-key columns (x100) and rows of sqrt(3) half-keys.
  uint32_t distance[kLedCount] = {}, farthest = 1;
  for (unsigned key = 0; key < kLedCount; ++key) {
    uint8_t row = 0, col = 0;
    if (!HexBoardKeyMap::keyIdToRowCol(uint16_t(key), row, col)) continue;
    const int32_t x = (2 * int32_t(col) + (HexBoardKeyMap::rowLength(row) == 9 ? 1 : 0)) * 100 - 900;
    const int32_t y = int32_t(row) * 173 - (int32_t(kRowCount) - 1) * 173 / 2;
    distance[key] = isqrt64(uint64_t(int64_t(x) * x + int64_t(y) * y));
    farthest = std::max(farthest, distance[key]);
  }
  for (unsigned key = 0; key < kLedCount; ++key) g_key_radius[key] = uint8_t(distance[key] * 255 / farthest);
}

unsigned servicePeriodUs(){return g_rail_on&&animated()?100:500;}
unsigned requestedCurrentMa(){return g_strip.requestedMa();}
static unsigned brightnessAllowance(unsigned source){
  // Power Lab fixtures hold the whole source with the charger off.
  if(g_power_sample)return LedPower::ledAvailableMa(source);
  return LedPower::brightnessBudgetMa(source,g_config.brightness,kLedCount);
}
unsigned usbSourceMa(){return g_raw_source?g_source_limit.current():0;}
unsigned chargeReserveMa(unsigned source){
  const bool requested=LedPower::idle.requested(g_config.power_enabled)||g_iris==Iris::Closing;
  const unsigned allowance=requested?brightnessAllowance(source):0;
  // A brightness decrease frees charger headroom once the dimmer frame latches.
  return g_rail_on?std::max(allowance,g_strip.committedMa()):allowance;
}
bool startAnimationBench(){
  if(!g_config.power_enabled||!animated()||g_config.animation!=LedAnimation::Mode::Splash||g_baseline_valid)return false;
  LedPower::idle.activity(millis());
  LedAnimation::engine.reset();g_animation_bench=true;
  g_animation_bench_seed=0;g_animation_bench_next=millis();g_animation_bench_end=millis()+10000;return true;
}

// A scanner frame is about half a KiB. service() also runs inside long audio
// waits (the opening iris) on core 0's 3.6 KiB stack, so only these out-of-line
// diagnostic helpers hold one.
static bool diagnosticFrame() {
  return g_baseline_valid || g_config.pattern == Pattern::Scan || g_config.pattern == Pattern::CalibrationLive;
}
static __attribute__((noinline)) void sampleStats() {
  HallScanFrame frame = {};
  if (HallScannerRuntime::copyLatestFrame(frame)) accumulateStats(frame);
}
static __attribute__((noinline)) void renderDiagnostic(uint32_t now_ms) {
  HallScanFrame frame = {};
  if (diagnosticFrame()) HallScannerRuntime::copyLatestFrame(frame);
  renderPattern(frame, now_ms);
}
void service() {
  if (g_power_lease_active && static_cast<int32_t>(millis() - g_power_lease_deadline) >= 0) {
    const bool interrupted = g_ramp_active;
    setPowerEnabled(false);
    if (interrupted) g_ramp_state = "lease_expired";
    g_power_lease_active = false;
  }
  // Musical animations use captured events, not raw ADC frames. Avoid copying
  // the full scanner publication on every LED tick unless a diagnostic needs it.
  if (diagnosticFrame()) sampleStats();

  const uint32_t now_ms = millis();
  const bool out1 = digitalRead(kPinUsbCurrentOut1), out2 = digitalRead(kPinUsbCurrentOut2);
  const unsigned rawSource=LedPower::sourceMa(out1,out2);
  g_raw_source=rawSource;
  const unsigned source=g_source_limit.accept(rawSource,now_ms);
  const bool usb=source!=0;
  if (usb && g_config.power_enabled && LedPower::idle.due(now_ms) && g_iris != Iris::Closing) {
    if (g_ramp_active || MidiOutput::anyHeld()) {
      LedPower::idle.activity(now_ms);
    } else if (g_rail_on && !fixtureActive()) {
      g_close_to = CloseTo::Sleep;  // The rail sleeps once the iris has closed.
      startIris(Iris::Closing, kLightsCloseMs, now_ms);
    } else {
      if (g_rail_on) digitalWrite(kPinLedSwitchEnable, LOW);
      g_rail_on = false;
      g_rendering = false;
      // Publish sleep only after the switched rail is off.
      LedPower::idle.sleep();
    }
  }
  // Activity while closing for sleep opens the lights again from where they are.
  if (g_iris == Iris::Closing && g_close_to == CloseTo::Sleep && (!usb || !LedPower::idle.due(now_ms)))
    startIris(Iris::Opening, g_iris_open_ms, now_ms);
  if (g_iris == Iris::Pending && g_rail_on && int32_t(now_ms - g_power_ready_ms) >= 0) {
    const uint32_t from = int32_t(g_power_ready_ms - g_iris_armed) > 0 ? g_power_ready_ms : g_iris_armed;
    if (now_ms - from >= kIrisDarkMs) {
      g_iris = Iris::Opening; g_iris_start = now_ms; g_iris_frame_ms = now_ms - kAnimationFrameMs;
    } else if (now_ms - g_iris_frame_ms >= kAnimationFrameMs) {
      g_iris_frame_ms = now_ms; g_dirty = true; // Keep sending black frames.
    }
  }
  if (g_iris == Iris::Opening || g_iris == Iris::Closing) {
    const uint32_t elapsed = now_ms - g_iris_start;
    if (g_iris == Iris::Closing && elapsed >= g_iris_ms) {
      // Fully closed: switch the rail off (LED power is already off, or the
      // rail is going to sleep with LED power still selected).
      g_iris = Iris::None; g_rendering = false;
      clearStrip(); g_strip.clearDemand();
      digitalWrite(kPinLedSwitchEnable, LOW); g_rail_on = false;
      if (g_close_to == CloseTo::Sleep) LedPower::idle.sleep();
    } else if (g_iris == Iris::Opening && (elapsed >= g_iris_ms + kAnimationFrameMs || !g_config.power_enabled)) {
      g_iris = Iris::None; g_dirty = true;  // One last frame at full color.
    } else if (now_ms - g_iris_frame_ms >= kAnimationFrameMs) {
      g_iris_frame_ms = now_ms; g_dirty = true;
    }
  }
  if (g_fading) {
    const uint32_t elapsed = now_ms - g_fade_start;
    if (elapsed >= g_fade_ms || !g_config.power_enabled) {
      setPowerEnabled(false);  // Rail off first; the next enable starts at full gain.
    } else if (now_ms - g_fade_frame_ms >= kAnimationFrameMs) {
      // Squared remaining time reads as an even fade on the LEDs.
      const uint32_t left = uint32_t(uint64_t(g_fade_ms - elapsed) * 65535u / g_fade_ms);
      g_strip.fade(uint16_t(left * left / 65535u));
      g_fade_frame_ms = now_ms; g_dirty = true;
    }
  }
  if(g_animation_bench&&(!animated()||!g_config.power_enabled||int32_t(now_ms-g_animation_bench_end)>=0)){
    g_animation_bench=false;LedAnimation::engine.reset();g_rendering=false;g_dirty=true;
  }
  if (g_ramp_active) {
    const uint32_t elapsed = now_ms - g_ramp_start;
    if (elapsed >= 5000u + g_ramp_duration + 5000u) {
      setPowerEnabled(false);
      g_ramp_state = "complete";
    } else {
      g_ramp_state = elapsed < 5000u ? "countdown" : elapsed < 5000u + g_ramp_duration ? "ramping" : "holding";
      const uint32_t rampMs = elapsed < 5000u ? 0 : elapsed - 5000u;
      g_ramp_last = rampMs >= g_ramp_duration ? g_ramp_max : static_cast<uint8_t>(rampMs * g_ramp_max / g_ramp_duration);
      setBrightness(g_ramp_last);
    }
  }
  // A closing iris keeps the rail powered until it has closed.
  const bool powerRequested = LedPower::idle.requested(g_config.power_enabled) || g_iris == Iris::Closing;
  const bool animation=animated();
  if(!animation||!powerRequested)g_animation_contiguous=g_animation_output_contiguous=false;
  const unsigned available=g_budget.update(source,now_ms);
  const unsigned budget=std::min(available,brightnessAllowance(g_budget.source));
  g_strip.currentLimit(budget);
  // Power Lab fixtures measure the board's absolute LED load: no LED budget
  // or limiter applies to them. A source change or a charger reservation ends
  // the fixture instead of changing its population or PWM.
  const bool bypass=g_power_sample;
  if(g_power_sample&&(rawSource!=g_sample_source||g_budget.reserved!=0)){
    setPowerEnabled(false);
    return;
  }
  // True supply losses still cut the rail when the current frame is over the
  // electrical cap. An ordinary brightness edit replaces the frame in place.
  if(!bypass&&available<g_last_available&&g_rail_on&&!g_strip.fitsBudget(available)){
    digitalWrite(kPinLedSwitchEnable,LOW);g_rail_on=false;
  }
  g_last_available=available;
  if(budget!=g_last_budget){g_last_budget=budget;g_dirty=true;}
  const uint32_t transport_start=time_us_32();
  const bool wasEncoding=g_strip.encoding();
  const bool busy=g_strip.busy(); // At most 16 output pixels per call; DMA stays asynchronous.
  g_led_transport_max=std::max(g_led_transport_max,uint32_t(time_us_32()-transport_start));
  const uint32_t completed=g_strip.frames()+g_strip.unchanged();
  if(completed!=g_animation_output_count){
    if(animation&&powerRequested){
      if(g_animation_output_contiguous)g_animation_output_interval_max=std::max(g_animation_output_interval_max,now_ms-g_animation_output_last);
      g_animation_output_last=now_ms;g_animation_output_contiguous=true;
    }
    g_animation_output_count=completed;
  }
  if(!powerRequested||(!bypass&&budget<LedColorMath::idleMa(kLedCount))){
    if(!powerRequested)g_strip.clearDemand();
    if(g_rail_on){digitalWrite(kPinLedSwitchEnable,LOW);g_rail_on=false;}
    return;
  }
  // Keep encoding and composition in separate slices. Once encoded, pixels_
  // can hold the next frame while DMA reads the immutable wire_ buffer.
  if(wasEncoding)return;
  if(!g_rail_on&&busy)return; // Drain the old frame in the dark before restoring power.
  if(!g_rail_on){
    // A black frame follows the rail at once; content waits for it to settle,
    // then opens from the center (fixtures excepted). Every rail-on, whether
    // power-on, LED power, idle wake or a restored budget, gets the same start.
    g_strip.invalidate();fillAll(0);digitalWrite(kPinLedSwitchEnable,HIGH);g_rail_on=true;
    g_power_ready_ms=now_ms+kPowerRailSettleMs;g_rendering=false;g_dirty=true;g_strip.show();
    if(!fixtureActive()){g_iris=Iris::Pending;g_iris_ms=g_iris_open_ms;g_iris_armed=g_iris_frame_ms=now_ms;}
    return;
  }
  if(int32_t(now_ms-g_power_ready_ms)<0)return;
  if(!g_rendering&&!g_dirty){
    if(g_power_sample)return;
    if(animation||g_overlay){if(now_ms-g_last_led_update_ms<kAnimationFrameMs)return;}
    else {
      if(g_strip.recoveryDue(now_ms)){if(!busy)g_strip.show();return;}
      if(g_calibration_colors||g_web_colors||g_sampler_colors)return;
      const auto pattern=g_config.pattern;if(pattern==Pattern::Off||pattern==Pattern::White)return;
      const unsigned period=pattern==Pattern::Blink?500:pattern==Pattern::Burst?80:kLedUpdateMs;
      if(now_ms/period==g_last_led_update_ms/period)return;
    }
  }
  if(g_power_sample || animation || g_calibration_colors || g_web_colors || g_sampler_colors) {
    if(!g_rendering){g_rendering=true;g_render_cursor=0;g_last_led_update_ms=now_ms;latchIris(now_ms);g_dirty=false;if(animation){
      const uint32_t start=time_us_32();g_animation_compose_start=start;
      if(g_animation_contiguous){const uint32_t interval=now_ms-g_animation_last_start;
        g_animation_interval_max_ms=std::max(g_animation_interval_max_ms,interval);
        if(interval>kAnimationFrameMs+2)++g_animation_late_frames;}
      g_animation_contiguous=true;g_animation_last_start=now_ms;++g_animation_frames;
      if(g_animation_bench&&int32_t(now_ms-g_animation_bench_next)>=0){
        const unsigned n=g_animation_bench_seed++%8;
        HallVelocityEvent e;e.type=HallVelocityEventType::NoteOn;e.key_id=n*(kMainKeyCount-1)/7;e.velocity=127;LedAnimation::engine.event(e,now_ms);
        g_animation_bench_next=now_ms+60;
      }
      LedAnimation::engine.beginFrame(now_ms);g_animation_setup_max=std::max(g_animation_setup_max,uint32_t(time_us_32()-start));return;
    }}
    const uint32_t start=time_us_32();
    const unsigned animationHeadroom=animation?g_animation_headroom:0;
    const bool unfinished=g_render_cursor<kLedCount;
    for(unsigned n=0;n<(animation?kAnimationSlicePixels:16u) && g_render_cursor<kLedCount;++n){
      renderWebPixel(g_render_cursor++,animationHeadroom);
      if(animation&&time_us_32()-start>=kAnimationSliceBudgetUs)break;
    }
    if(animation)g_animation_render_max=std::max(g_animation_render_max,uint32_t(time_us_32()-start));
    if(g_render_cursor==kLedCount){
      if(animation&&unfinished)g_animation_compose_max=std::max(g_animation_compose_max,uint32_t(time_us_32()-g_animation_compose_start));
      // A complete next frame waits here until the previous wire frame drains.
      if(!busy&&g_strip.show(!g_power_sample,!g_power_sample))g_rendering=false;
    }
    return;
  }
  if(busy)return;
  g_last_led_update_ms = now_ms;
  g_dirty = false;
  latchIris(now_ms);
  renderDiagnostic(now_ms);
}

bool startRamp(uint8_t maximum, uint32_t durationMs) {
  if (!maximum || durationMs < 10000u || durationMs > 300000u) return false;
  setPowerEnabled(false);
  setBrightness(0);
  setPattern(Pattern::White);
  resetStats();
  setPowerLeaseMs(10000);
  setPowerEnabled(true);
  g_ramp_start = millis();
  g_ramp_duration = durationMs;
  g_ramp_max = maximum;
  g_ramp_last = 0;
  g_ramp_state = "countdown";
  g_ramp_active = true;
  return true;
}

void stopRamp() { setPowerEnabled(false); }

void printRamp(Stream& out) {
  out.print("ramp,state="); out.print(g_ramp_state);
  out.print(",active="); out.print(g_ramp_active);
  out.print(",brightness="); out.print(g_ramp_last);
  out.print(",maximum="); out.print(g_ramp_max);
  out.print(",elapsed_ms="); out.print(g_ramp_active ? millis() - g_ramp_start : 0);
  out.print(",duration_ms="); out.print(g_ramp_duration);
  out.println();
}

void setPowerLeaseMs(uint32_t ms) {
  g_power_lease_deadline = millis() + ms;
  g_power_lease_active = ms != 0;
}

bool setPowerSample(uint8_t brightness, uint8_t red, uint8_t green, uint8_t blue,
                    bool direct,bool whole) {
  const unsigned sum=unsigned(red)+green+blue;
  // Every fixture needs USB with the charger reservation released, so the
  // meter reads the LEDs alone. A PWM patch is a measurement shape: as many
  // pixels as the source carries at full drive. Nothing caps the output.
  // The detector must have settled, so the fixture keeps the source it started on.
  if(!g_budget.source||g_budget.reserved||g_raw_source!=g_budget.source)return false;
  const bool patch=direct&&!whole;
  const unsigned pixels=patch&&sum?std::min<uint32_t>(kLedCount,LedColorMath::allowedSum(g_budget.available,kLedCount)/sum):kLedCount;
  if(patch&&(!sum||!pixels||g_budget.source<1500))return false;
  const auto pwm=[brightness](uint8_t channel){return uint8_t(unsigned(channel)*brightness/255);};
  g_sample_brightness=brightness;
  g_sample_rgb[0]=red;g_sample_rgb[1]=green;g_sample_rgb[2]=blue;
  g_sample_direct=direct;g_sample_all=direct&&whole;g_sample_pixels=pixels;
  g_sample_source=g_raw_source;
  g_sample_color=direct?LedTransport::Color(pwm(red),pwm(green),pwm(blue)):
                       LedColorMath::drive(LedTransport::Color(red,green,blue),brightness);
  g_power_sample=true;
  g_rendering=false;
  g_dirty=true;
  setPowerEnabled(true);
  setPowerLeaseMs(10000);
  return true;
}

void printPowerSample(Stream& out) {
  out.print("led_sample,active=");out.print(g_power_sample);
  out.print(",settled=");out.print(g_power_sample&&g_rail_on&&!g_dirty&&!g_rendering&&!g_strip.framePending());
  out.print(",brightness=");out.print(g_sample_brightness);
  out.print(",red=");out.print(g_sample_rgb[0]);out.print(",green=");out.print(g_sample_rgb[1]);out.print(",blue=");out.print(g_sample_rgb[2]);
  const auto output=g_strip.outputColor(kLedCount-1);
  out.print(",pwm_red=");out.print((output>>16)&255);
  out.print(",pwm_green=");out.print((output>>8)&255);
  out.print(",pwm_blue=");out.print(output&255);
  out.print(",mode=");out.print(!g_sample_direct?"full":g_sample_all?"pwm_full":"pwm");
  out.print(",pixels=");out.print(g_sample_pixels);
  out.print(",total_pixels=");out.println(kLedCount);
}

void fadeOut(uint32_t ms, bool iris) {
  // Nothing lit yet (dark power-on hold) or a fixture: switch off at once.
  if (!g_config.power_enabled || !g_rail_on || !ms || fixtureActive() || g_iris == Iris::Pending) { setPowerEnabled(false); return; }
  if (g_fading || (g_iris == Iris::Closing && g_close_to == CloseTo::Off)) return;
  if (iris) {
    // LED power reads Off at once; the rail stays up until the iris closes.
    g_close_to = CloseTo::Off; startIris(Iris::Closing, ms, millis());
    g_config.power_enabled = false; g_animation_contiguous = g_animation_output_contiguous = false;
    return;
  }
  g_fading = true; g_fade_start = g_fade_frame_ms = millis(); g_fade_ms = ms;
}
void setLightsOn(bool on) {
  if (on) setPowerEnabled(true);
  else fadeOut(kLightsCloseMs, true);
}
bool fading() { return g_fading || g_iris == Iris::Closing; }
void powerOn(uint32_t ms) {
  // The rail-on (or a closing iris reversing) opens the lights at this speed.
  g_iris_open_ms = ms;
  setPowerEnabled(true);
}
bool opening() {
  return g_config.power_enabled && (!g_rail_on || g_iris == Iris::Pending || g_iris == Iris::Opening);
}

void setPowerEnabled(bool enabled) {
  if (enabled) LedPower::idle.activity(millis());
  if (g_fading) { g_fading = false; g_strip.fade(65535); g_dirty = true; }
  if (enabled && g_iris == Iris::Closing && g_rail_on) {
    // Re-enabled while closing: open again from where the iris is.
    g_config.power_enabled = true; startIris(Iris::Opening, g_iris_open_ms, millis());
    return;
  }
  if (!enabled && g_iris != Iris::None) { g_iris = Iris::None; g_dirty = true; }
  if (!enabled) g_power_sample=false;
  if (!enabled && g_ramp_active) {
    g_ramp_active = false;
    g_ramp_state = "stopped";
  }
  if (g_config.power_enabled == enabled) {
    return;
  }

  g_rendering=false;
  g_config.power_enabled = enabled;
  if(!enabled)g_animation_contiguous=g_animation_output_contiguous=false;
  if (enabled) {
    // The service callback admits the rail only after computing its budget
    // and draining any old frame. Keep the user's requested power state.
    g_dirty = true;
    g_strip.clearDemand();
  } else {
    clearStrip();
    g_strip.clearDemand();
    digitalWrite(kPinLedSwitchEnable, LOW);g_rail_on=false;
  }
}

void setBrightness(uint8_t brightness) {
  if (g_config.brightness == brightness) {
    return;
  }
  LedPower::idle.activity(millis());
  g_rendering=false;
  g_config.brightness = brightness;
  g_dirty = true;
}

void setPattern(Pattern pattern) {
  if(g_power_sample){g_power_sample=false;g_rendering=false;g_dirty=true;}
  clearWebColors();  // An explicit diagnostic pattern takes LED ownership.
  if (static_cast<uint8_t>(pattern) > kPatternMax) {
    pattern = Pattern::Off;
  }
  if (g_config.pattern == pattern) {
    return;
  }
  LedPower::idle.activity(millis());
  g_config.pattern = pattern;
  g_dirty = true;
}

Config config() {
  return g_config;
}
bool webColorsActive() {
  return g_web_colors;
}

Stats stats() {
  return buildStats();
}

bool captureBaseline() {
  HallScanFrame frame;
  if (!HallScannerRuntime::copyLatestFrame(frame)) {
    return false;
  }

  if (!g_noise_workspace && !(g_noise_workspace = new (std::nothrow) NoiseWorkspace)) {
    return false;
  }
  for (uint16_t key = 0; key < kMainKeyCount; ++key) {
    g_noise_workspace->baseline[key] = frame.raw[key];
  }
  g_baseline_valid = true;
  g_baseline_frame = frame.frame_id;
  resetAccumulator();
  return true;
}

void resetStats() {
  resetAccumulator();
}

const char* patternName(Pattern pattern) {
  switch (pattern) {
    case Pattern::Off: return "off";
    case Pattern::White: return "white";
    case Pattern::Rainbow: return "rainbow";
    case Pattern::Blink: return "blink";
    case Pattern::Sweep: return "sweep";
    case Pattern::Burst: return "burst";
    case Pattern::Random: return "random";
    case Pattern::Scan: return "scan";
    case Pattern::CalibrationPeaks: return "cal_peaks";
    case Pattern::CalibrationRest: return "cal_rest";
    case Pattern::CalibrationLive: return "cal_live";
    default: return "unknown";
  }
}

bool parsePattern(const char* text, Pattern& out) {
  if (!text) {
    return false;
  }
  if (strcmp(text, "cal_peaks") == 0) { out = Pattern::CalibrationPeaks; return true; }
  if (strcmp(text, "cal_live") == 0) { out = Pattern::CalibrationLive; return true; }
  if (strcmp(text, "cal_rest") == 0) { out = Pattern::CalibrationRest; return true; }
  if (strcmp(text, "off") == 0) {
    out = Pattern::Off;
    return true;
  }
  if (strcmp(text, "white") == 0) {
    out = Pattern::White;
    return true;
  }
  if (strcmp(text, "rainbow") == 0) {
    out = Pattern::Rainbow;
    return true;
  }
  if (strcmp(text, "blink") == 0) {
    out = Pattern::Blink;
    return true;
  }
  if (strcmp(text, "sweep") == 0) {
    out = Pattern::Sweep;
    return true;
  }
  if (strcmp(text, "burst") == 0 || strcmp(text, "strobe") == 0) {
    out = Pattern::Burst;
    return true;
  }
  if (strcmp(text, "random") == 0 || strcmp(text, "pseudo") == 0) {
    out = Pattern::Random;
    return true;
  }
  if (strcmp(text, "scan") == 0) {
    out = Pattern::Scan;
    return true;
  }
  return false;
}

void printStatus(Stream& out) {
  printConfig(out);
  printStats(out, buildStats());
  out.println();
}

void printReport(Stream& out) {
  printConfig(out);
  printStats(out, buildStats());
  out.println();
}

}  // namespace LedDiagnostics
