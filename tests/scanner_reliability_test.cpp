// Compile the actual scanner with inert hardware stubs, then exercise its
// state machine and cross-core contracts. This does not simulate ADC timing.
#include <cassert>
#include <array>
#include <iostream>
#include <thread>
#include <tuple>
#include <vector>
#include "../src/scanner/hall_scanner.cpp"

unsigned diagnosticGpioWrites = 0;
void countDiagnosticGpioWrite(unsigned, bool) { ++diagnosticGpioWrites; }
unsigned channelReads[7] = {};
unsigned deferredFlashPauses = 0;
void acknowledgeFlashPause() {
  assert(!(adc_hw->cs & ADC_CS_START_MANY_BITS));
  ++deferredFlashPauses;
}
void distinctAdcChannels(unsigned channel) {
  assert(channel < 7); assert(fake_interrupts_disabled); ++channelReads[channel];
  adc_hw->result = 1000 + channel * 100;
}
void erroneousAdcConversion(unsigned) {
  adc_hw->cs |= ADC_CS_ERR_BITS;
  adc_hw->result = 4095;
}
void failedAdcConversion(unsigned) {
  adc_hw->cs = ADC_CS_EN_BITS; // Never READY: bounded conversion timeout.
  adc_hw->result = 4095; // Must never reach velocity processing.
}

void expectEvent(HallVelocityEventType type) {
  HallVelocityEvent event;
  assert(HallScannerRuntime::popVelocityEvent(event));
  assert(event.type == type);
}
void expectEmpty() {
  HallVelocityEvent event;
  assert(!HallScannerRuntime::popVelocityEvent(event));
}
void emit(HallVelocityEventType type) {
  pushVelocityEvent(type, 1, 0, 64, 20000, 1000, 1, 1001, 0);
}
void sample(uint16_t raw, uint32_t t) { processVelocityKey(0, raw, t, 1); }

// Replay the optimized entry against every complete velocity state machine.
// This checks resting noise, crossings, pressure/release and timestamp wrap
// through actual scanner code, including every emitted event and state field.
void testVelocityReplayEquivalence() {
  auto state = [](const VelocityKeyProcessState& k) {
    return std::make_tuple(k.state, k.previous_travel16, k.previous_t_us, k.low_t_us,
                          k.last_pressure16, k.last_pressure_t_us, k.have_previous,
                          k.pressure_sent, k.releasing, k.release_start_us,
                          k.smoothed_q16, k.pressure_input16, k.pressure_smoothing, k.last_linear16,
                          k.alternate.phase, std::array<uint16_t,4>{k.alternate.history[0],k.alternate.history[1],k.alternate.history[2],k.alternate.history[3]},
                          std::array<uint32_t,4>{k.alternate.times[0],k.alternate.times[1],k.alternate.times[2],k.alternate.times[3]},
                          k.alternate.count,k.alternate.peak,k.alternate.start_us,k.alternate.maximum_speed,
                          k.alternate.pulse_start,k.alternate.release_start,k.alternate.samples,k.alternate.releasing);
  };
  auto events = [] {
    std::vector<decltype(std::make_tuple(uint8_t{}, uint32_t{}, uint32_t{},
        HallVelocityEventType{}, uint32_t{}, uint32_t{}, uint16_t{}, uint8_t{},
        uint16_t{}, uint32_t{}, uint32_t{}, uint32_t{}, uint8_t{}))> result;
    HallVelocityEvent e;
    while (HallScannerRuntime::popVelocityEvent(e)) {
      result.emplace_back(e.engine, e.measurement, e.duration_us, e.type,
          e.generation, e.frame_id, e.key_id, e.velocity, e.travel16,
          e.cross_us, e.low_t_us, e.high_t_us, e.flags);
    }
    return result;
  };
  for (uint8_t kind=0;kind<=4;++kind) {
  HallVelocityConfig config; config.engine.kind=static_cast<VelocityEngine>(kind);
  config.pressure_mode = HallPressureMode::FullRange;
  HallScannerRuntime::configureVelocity(config);
  latchVelocityControl();
  expectEvent(HallVelocityEventType::Reset);
  VelocityKeyProcessState optimized = g_velocity_keys[0], complete = optimized;
  uint32_t random = 42, time = 0xffff0000u;
  for (uint32_t i = 0; i < 10000; ++i) {
    random ^= random << 13; random ^= random >> 17; random ^= random << 5;
    const uint16_t raw = i % 16 < 4 ? 1000 + random % 5 : 1000 + random % 1000;
    time += random % 2000; // Includes duplicate timestamps and timer wrap.
    uint16_t travel = 0;
    assert(travel16FromRaw(0, raw, travel));
    g_velocity_keys[0] = optimized;
    processVelocityKey(0, raw, time, i);
    optimized = g_velocity_keys[0];
    const auto actual = events();
    g_velocity_keys[0] = complete;
    processActiveVelocityKey(0, raw, travel, time, i);
    complete = g_velocity_keys[0];
    assert(actual == events());
    assert(state(optimized) == state(complete));
  }
  }
  HallScannerRuntime::configureVelocity(HallVelocityConfig{});
  latchVelocityControl();
  expectEvent(HallVelocityEventType::Reset);
}

// With smoothing off, admission matches the original calculate-then-rate-check
// rule (threshold now on linear pressure, before the curve), including the
// exact interval edge, timer wrap, zero, flat curve stretches and shaped curves.
void testPressureAdmissionEquivalence() {
  // Ships with the fixed 12 ms, one-count smoothing; compare with it off.
  assert(g_pressure_alpha_q16 == kHallPressureSmoothingAlphaQ16 && g_pressure_threshold16 == kHallPressureThreshold16);
  assert(hallPressureSmoothingAlpha(kHallPressureSmoothingUs) == kHallPressureSmoothingAlphaQ16);
  assert(hallPressureSmoothingAlpha(0) == 65536 && hallPressureSmoothingAlpha(1) == 65536);
  assert(hallPressureSmoothingAlpha(10000) == 5599 && hallPressureSmoothingAlpha(100000) == 583);
  HallScannerRuntime::setPressureSmoothing({65536, 384, 0});
  latchVelocityControl();
  assert(g_pressure_alpha_q16 == 65536 && g_pressure_threshold16 == 384);
  for (auto mode : {HallPressureMode::Off, HallPressureMode::FullRange, HallPressureMode::Damper}) {
    for (unsigned shape = 0; shape < 3; ++shape) {
      g_velocity_config.pressure_mode = mode;
      // Linear, a curve through three points, and one flat until the last stretch.
      const uint16_t curves[3][3] = {{16384, 32768, 49151}, {5000, 18000, 42000}, {0, 0, 65535}};
      HallPressureCurve& curve = g_velocity_config.pressure_curve;
      curve = {};
      const uint16_t knots[5] = {0, 16384, 32768, 49151, 65535};
      for (unsigned i = 0; i < 5; ++i) { curve.input[i] = knots[i]; curve.output[i] = i == 0 ? 0 : i == 4 ? 65535 : curves[shape][i - 1]; }
      curve.count = shape ? 5 : 0;
      assert(hallPressureCurveValid(curve));
      VelocityKeyProcessState expected, actual;
      uint16_t expected_linear = 0;
      uint32_t random = 42, time = 0xffff0000u;
      for (uint32_t n = 0; n < 10000; ++n) {
        random ^= random << 13; random ^= random >> 17; random ^= random << 5;
        time += n % 3 == 0 ? 8000 : random % 10000;
        const uint16_t raw = 2200 + random % 1600;
        const uint16_t travel = random & 65535;
        bool send = false;
        uint16_t pressure = 0;
        if (mode == HallPressureMode::Off) {
          send = expected.pressure_sent && expected.last_pressure16 != 0;
          clearPressureState(expected);
        } else {
          const uint16_t linear = linearPressure16(0, raw, travel);
          pressure = hallPressureCurve16(linear, g_velocity_config.pressure_curve);
          const bool open = !expected.pressure_sent || (time - expected.last_pressure_t_us >= kPressureMinIntervalUs &&
              absDiffU16(linear, expected_linear) >= g_pressure_threshold16);
          send = open && (expected.pressure_sent ? pressure != expected.last_pressure16 : pressure != 0);
          if (open && expected.pressure_sent) expected_linear = linear;
          if (send) {
            expected.pressure_sent = true;
            expected.last_pressure16 = pressure;
            expected.last_pressure_t_us = time;
            expected_linear = linear;
          }
        }
        maybePublishPressure(0, actual, raw, travel, time, n);
        HallVelocityEvent event;
        assert(HallScannerRuntime::popVelocityEvent(event) == send);
        if (send) {
          assert(event.type == HallVelocityEventType::Pressure);
          assert(event.travel16 == pressure && event.frame_id == n);
        }
        assert(actual.pressure_sent == expected.pressure_sent);
        assert(actual.last_pressure16 == expected.last_pressure16);
        assert(actual.last_pressure_t_us == expected.last_pressure_t_us);
        if (actual.pressure_sent) assert(actual.last_linear16 == expected_linear);
      }
    }
  }
  g_velocity_config = HallVelocityConfig{};
  HallScannerRuntime::setPressureSmoothing(HallPressureSmoothing{});
  latchVelocityControl();
}

// For its first 60 ms a hold reports the deepest point reached, without the
// filter's delay, and its first value is the landing rather than the first
// touch; then the filter takes over from there.
void testPressureLanding() {
  assert(g_pressure_landing_frames == kHallPressureLandingFrames);
  g_velocity_config = HallVelocityConfig{};
  g_velocity_config.pressure_mode = HallPressureMode::FullRange;
  g_velocity_calibration.keys[0].firm_travel16 = 65535;
  expectEmpty();
  VelocityKeyProcessState key;
  HallVelocityEvent event;
  uint32_t time = 0, frame = 0;
  auto step = [&](uint16_t travel) { time += 893; maybePublishPressure(0, key, 0, travel, time, ++frame); };
  // Note-on before the damper, first touch, the landing, then a bounce.
  step(0); step(0); step(1400); step(52000);
  assert(!HallScannerRuntime::popVelocityEvent(event));
  step(50000);  // No longer climbing: the landing goes out at once, whole.
  assert(HallScannerRuntime::popVelocityEvent(event) && event.travel16 == 52000 && event.frame_id == 5);
  for (unsigned n = 0; n < 20; ++n) step(30000);  // The bounce is not followed down.
  assert(!HallScannerRuntime::popVelocityEvent(event) && hallPressureSmoothed16(key.smoothed_q16) == 52000);
  step(56000);  // Deeper is followed at once,
  assert(HallScannerRuntime::popVelocityEvent(event) && event.travel16 == 56000);
  step(57000); step(58000);  // and again every third frame while the window is open.
  assert(!HallScannerRuntime::popVelocityEvent(event));
  step(59000);
  assert(HallScannerRuntime::popVelocityEvent(event) && event.travel16 == 59000);
  // After the window the filter eases down from the deepest point to the hold.
  for (unsigned n = 0; n < kHallPressureLandingFrames; ++n) step(40000);
  assert(!key.landing_frames);
  uint16_t last = 59000; unsigned sent = 0;
  while (HallScannerRuntime::popVelocityEvent(event)) { assert(event.travel16 < last && event.travel16 >= 40000); last = event.travel16; ++sent; }
  assert(sent > 1 && last > 40000);
  for (unsigned n = 0; n < 400; ++n) step(40000);
  while (HallScannerRuntime::popVelocityEvent(event)) last = event.travel16;
  assert(last - 40000 < kHallPressureThreshold16);

  // A landing still climbing when the window ends is sent then.
  clearPressureState(key);
  for (unsigned n = 0; n <= kHallPressureLandingFrames; ++n) step(static_cast<uint16_t>(1000 + n * 400));
  assert(HallScannerRuntime::popVelocityEvent(event) && event.travel16 == 1000 + kHallPressureLandingFrames * 400);
  // A strike that never reaches the pressure range sends nothing.
  clearPressureState(key);
  g_velocity_config.pressure_mode = HallPressureMode::Damper;
  for (unsigned n = 0; n < 200; ++n) step(0);
  assert(!HallScannerRuntime::popVelocityEvent(event));
  clearPressureState(key);
  g_velocity_config = HallVelocityConfig{};
}

// The sensor filter runs every frame of a hold, starts from the first sample,
// and leaves the curve, threshold and 8 ms gate to the smoothed value.
void testPressureSmoothing() {
  // Q16 one-pole: exact steady state, monotone approach, no overshoot.
  uint32_t state = 0;
  for (unsigned n = 0; n < 2000; ++n) {
    const uint32_t next = hallPressureSmooth(state, 40000, 3000);
    assert(next >= state && hallPressureSmoothed16(next) <= 40000);
    state = next;
  }
  assert(hallPressureSmoothed16(state) == 40000);
  for (unsigned n = 0; n < 2000; ++n) state = hallPressureSmooth(state, 100, 3000);
  assert(hallPressureSmoothed16(state) == 100);
  assert(hallPressureSmooth(123u << 16, 50000, 65536) == 50000u << 16);
  assert(hallPressureSmoothed16(0xffffffffu) == 65535);

  g_velocity_config = HallVelocityConfig{};
  g_velocity_config.pressure_mode = HallPressureMode::FullRange;
  g_velocity_calibration.keys[0].firm_travel16 = 65535;
  HallScannerRuntime::setPressureSmoothing({6000, 0, 0});
  latchVelocityControl();
  expectEmpty();
  assert(g_pressure_alpha_q16 == 6000 && g_pressure_threshold16 == 0);
  VelocityKeyProcessState key;
  // A hold seeds from its first sample: no ramp from zero.
  maybePublishPressure(0, key, 0, 30000, 0, 1);
  HallVelocityEvent event;
  assert(HallScannerRuntime::popVelocityEvent(event) && event.travel16 == 30000);
  // Alternating noise around 30000 (+-600) is filtered on every frame,
  // including frames the 8 ms gate holds back.
  uint32_t time = 0, sent = 0, peak = 0;
  for (unsigned n = 0; n < 4000; ++n) {
    time += 893;
    maybePublishPressure(0, key, 0, n & 1 ? 30600 : 29400, time, n + 2);
    while (HallScannerRuntime::popVelocityEvent(event)) {
      ++sent; const uint32_t error = absDiffU16(event.travel16, 30000); if (error > peak) peak = error;
    }
  }
  assert(peak <= 60 && sent <= 4000u * 893u / 8000u + 1u);
  // A step is followed at the filter's rate and reaches the target exactly.
  for (unsigned n = 0; n < 400; ++n) { time += 893; maybePublishPressure(0, key, 0, 50000, time, n); }
  while (HallScannerRuntime::popVelocityEvent(event)) sent = event.travel16;
  assert(sent == 50000 && hallPressureSmoothed16(key.smoothed_q16) == 50000 && key.pressure_input16 == 50000);
  // The threshold applies to smoothed linear pressure; equal values never repeat.
  HallScannerRuntime::setPressureSmoothing({65536, 2000, 0});
  latchVelocityControl();
  time += 9000; maybePublishPressure(0, key, 0, 51000, time, 1); assert(!HallScannerRuntime::popVelocityEvent(event));
  time += 9000; maybePublishPressure(0, key, 0, 52000, time, 2); assert(HallScannerRuntime::popVelocityEvent(event) && event.travel16 == 52000);
  HallScannerRuntime::setPressureSmoothing({65536, 0, 0});
  latchVelocityControl();
  time += 9000; maybePublishPressure(0, key, 0, 52000, time, 3); assert(!HallScannerRuntime::popVelocityEvent(event));
  // Release clears the hold; the next starts fresh.
  clearPressureState(key);
  assert(!key.pressure_smoothing && !key.smoothed_q16 && !key.pressure_sent);

  // The trace reports the watched key's raw sample, unsmoothed and smoothed
  // input and the value last sent, once per frame.
  HallPressureTrace trace;
  while (HallScannerRuntime::popPressureTrace(trace)) {}
  HallScanFrame frame; frame.frame_id = 77; frame.raw[5] = 3123;
  pushPressureTrace(frame); assert(!HallScannerRuntime::popPressureTrace(trace));
  HallScannerRuntime::watchPressure(5);
  g_velocity_keys[5].pressure_smoothing = true; g_velocity_keys[5].pressure_input16 = 1234;
  g_velocity_keys[5].smoothed_q16 = 1000u << 16; g_velocity_keys[5].pressure_sent = true; g_velocity_keys[5].last_pressure16 = 999;
  pushPressureTrace(frame);
  assert(HallScannerRuntime::popPressureTrace(trace) && trace.frame_id == 77 && trace.key_id == 5 && trace.raw == 3123 &&
         trace.active && trace.input16 == 1234 && trace.smoothed16 == 1000 && trace.sent16 == 999);
  for (unsigned n = 0; n < kPressureTraceCapacity + 3; ++n) pushPressureTrace(frame);
  assert(HallScannerRuntime::droppedPressureTraces() == 3);
  while (HallScannerRuntime::popPressureTrace(trace)) {}
  HallScannerRuntime::watchPressure(-1);
  pushPressureTrace(frame); assert(!HallScannerRuntime::popPressureTrace(trace));
  resetVelocityKeyState(g_velocity_keys[5]);
  HallScannerRuntime::setPressureSmoothing({});
  latchVelocityControl();
  g_velocity_config = HallVelocityConfig{};
  g_velocity_calibration = HallVelocityCalibration{};
}

void testSnapshotOwnership() {
  struct Payload { uint32_t serial = 0; uint32_t words[133] = {}; };
  LatestSnapshot<Payload> mailbox;
  assert(!mailbox.acquireLatest() && !mailbox.hasValue());
  constexpr uint32_t count = 100000;
  std::thread writer([&] {
    for (uint32_t n = 1; n <= count; ++n) {
      auto& p = mailbox.writable();
      p.serial = n;
      for (auto& word : p.words) word = n;
      mailbox.publish();
    }
  });
  uint32_t seen = 0;
  while (seen < count) {
    if (!mailbox.acquireLatest()) continue;
    const auto& p = mailbox.readable();
    assert(p.serial > seen);
    seen = p.serial;
    // Slow reader: producer must not overwrite this slot after publication.
    std::this_thread::yield();
    for (auto word : p.words) assert(word == seen);
  }
  writer.join();
  assert(mailbox.hasValue() && mailbox.readable().serial == count);
}

void testCrossingArithmetic() {
  const uint32_t intervals[] = {1, 893, 65534, 65535, 65536, 1000000, 0x7fffffffu};
  for (const auto dt : intervals) {
    for (uint32_t span = 1; span <= 65535; ++span) {
      for (const uint16_t distance : {uint16_t(0), uint16_t(span / 2), uint16_t(span)}) {
        const uint32_t expected = (uint64_t(dt) * distance + span / 2) / span;
        assert(crossingOffsetUs(dt, distance, span) == expected);
      }
    }
  }
  uint32_t random = 42;
  for (unsigned i = 0; i < 100000; ++i) {
    random ^= random << 13; random ^= random >> 17; random ^= random << 5;
    const uint16_t span = 1 + random % 65535;
    const uint16_t distance = random % (unsigned(span) + 1);
    const uint32_t dt = i & 1 ? random & 65535u : random & 0x7fffffffu;
    const uint32_t expected = (uint64_t(dt) * distance + span / 2) / span;
    assert(crossingOffsetUs(dt, distance, span) == expected);
    // Both directions retain exact timestamps, including wrapping time.
    const uint32_t start = 0xfffffff0u;
    uint32_t actual = 0;
    if(dt && distance) {
      assert(interpolateRising(0, span, start, start + dt, distance, actual));
      assert(actual == start + expected);
    }
    if(dt && distance < span) {
      assert(interpolateFalling(span, 0, start, start + dt, span-distance, actual));
      assert(actual == start + expected);
    }
  }
}

void testStartupTiming() {
  FrameTiming timing;
  const uint32_t start = 0xffff0000u; // Warm-up must handle microsecond rollover.
  auto sample = [&](uint32_t offset) { HallScanFrame f{}; timing.sample(f,start+offset); return f; };
  assert(sample(0).frame_period_samples == 0);
  assert(sample(300000).frame_period_samples == 0);
  assert(sample(999999).frame_period_samples == 0);
  assert(sample(1000000).frame_period_samples == 0);
  auto f = sample(1001000);
  assert(f.frame_period_samples == 1 && f.frame_period_jitter_us == 0);
  f = sample(1002005);
  assert(f.frame_period_min_us == 1000 && f.frame_period_max_us == 1005 && f.frame_period_jitter_us == 5);
  timing.reset();
  assert(sample(1010000).frame_period_samples == 0);
  f = sample(1011000);
  assert(f.frame_period_samples == 1 && f.frame_period_jitter_us == 0);
}

void testTimingWindow() {
  FrameTiming timing;
  timing.timing_warm_ = true;
  timing.epoch_ = 42;
  auto finish = [&](uint32_t t, uint16_t overruns, uint16_t valid) {
    HallScanFrame f{};
    timing.sample(f, t);
    f.valid_count = valid; f.processed_count = 133;
    f.scan_us = 1090; f.max_process_step_us = 22;
    f.max_adc_step_us = 17; f.min_settle_slack_us = 8;
    f.settle_overruns = overruns;
    timing.finish(f);
    return f;
  };
  assert(finish(1000, 0, 133).window_frames == 0);
  finish(2000, 3, 132); // A bad frame skipped by the core-0 reader.
  auto f = finish(3000, 0, 133);
  assert(f.window_frames == 2 && f.window_settle_overruns == 3);
  assert(f.window_invalid_frames == 1 && f.window_settle_slack_min_us == 0);
  assert(f.window_scan_max_us == 1090 && f.window_process_step_max_us == 22);
  HallScanFrame copy; copyScanFrame(copy, f);
  assert(copy.timing_epoch == 42 && copy.window_settle_overruns == 3);
  timing.reset();
  assert(finish(4000, 0, 133).window_frames == 0);
  f = finish(5000, 0, 133);
  assert(f.window_frames == 1 && f.window_settle_overruns == 0);
  assert(f.window_invalid_frames == 0 && f.window_settle_slack_min_us == 8);
  assert(HallScannerRuntime::resetTimingStats() == 1);
  assert(HallScannerRuntime::resetTimingStats() == 2);
}
int main() {
  // Identity can be wrong even with 133 populated frame slots. Diagnose a
  // permutation, duplicate assignment and changed ADC input independently.
  {
    HallStepMap map[kHallColumnSteps]; buildHallStepMap(map);
    uint16_t keys[kHallColumnSteps][kHallAdcCount];
    uint8_t inputs[kHallAdcCount];
    for (unsigned adc=0; adc<kHallAdcCount; ++adc) {
      inputs[adc]=adcInputForGpio(kHallAdcPins[adc]);
      for (unsigned step=0; step<kHallColumnSteps; ++step)
        assert(hallAdcStepToKey(adc,step,map,keys[step][adc]));
    }
    auto d=inspectIdentity(keys,inputs,127);
    assert(d.ready && !d.lookup_mismatches && !d.input_mismatches);
    assert(d.expected_mask==127 && d.stored_mask==127);
    std::swap(keys[0][0],keys[0][1]);
    assert(inspectIdentity(keys,inputs,127).lookup_mismatches==2);
    keys[1][0]=keys[1][1]; inputs[0]=2;
    d=inspectIdentity(keys,inputs,126);
    assert(d.lookup_mismatches==3 && d.input_mismatches==1);
    assert(d.expected_mask==127 && d.stored_mask==126);
  }
  g_velocity_config.pressure_mode = HallPressureMode::Damper;
  g_velocity_config.damper_start_adc = 965;
  g_velocity_calibration.keys[0].baseline = 2200;
  g_velocity_calibration.keys[0].polarity = 1;
  g_velocity_calibration.keys[0].firm_raw_delta = 1450;
  g_velocity_calibration.keys[1].baseline = 2200;
  g_velocity_calibration.keys[1].polarity = 1;
  g_velocity_calibration.keys[1].firm_raw_delta = 1275;
  assert(pressure16FromTravel(0, 3650, 65535) == 65535);
  assert(pressure16FromTravel(1, 3475, 63000) == 65535);
  assert(pressure16FromTravel(0, 3519, 65535) < 65535);
  g_velocity_calibration.keys[0].firm_raw_delta = 0;
  assert(pressure16FromTravel(0, 3650, 65535) == 0);

  g_velocity_config.pressure_mode = HallPressureMode::FullRange;
  g_velocity_calibration.keys[0].firm_travel16 = 60000;
  g_velocity_calibration.keys[1].firm_travel16 = 48000;
  assert(pressure16FromTravel(0, 0, 30000) == 32768);
  assert(pressure16FromTravel(1, 0, 24000) == 32768);
  assert(pressure16FromTravel(1, 0, 48000) == 65535);
  g_velocity_config.pressure_full_end16 = 40000;
  assert(pressure16FromTravel(0, 0, 40000) == 65535);
  g_velocity_config.pressure_full_end16 = 65535;
  g_velocity_calibration.keys[1].firm_travel16 = 0;
  assert(pressure16FromTravel(1, 0, 48000) == 0);

  testPressureAdmissionEquivalence();
  testPressureLanding();
  testPressureSmoothing();
  testCrossingArithmetic();
  testStartupTiming();
  testTimingWindow();
  testSnapshotOwnership();
  // Pressure curves: empty and two-point curves are linear; a dense one is
  // straight between its points, never falls and reaches full pressure.
  HallPressureCurve linear_pressure, straight_pressure, shaped_pressure, dense_pressure;
  straight_pressure.count = 2; straight_pressure.input[1] = straight_pressure.output[1] = 65535;
  const uint16_t knots[5] = {0, 16384, 32768, 49151, 65535}, shaped[5] = {0, 5000, 18000, 42000, 65535};
  shaped_pressure.count = 5;
  for (unsigned i = 0; i < 5; ++i) { shaped_pressure.input[i] = knots[i]; shaped_pressure.output[i] = shaped[i]; }
  dense_pressure.count = kHallPressureCurvePointMax;
  for (unsigned i = 0; i < kHallPressureCurvePointMax; ++i) {
    dense_pressure.input[i] = i == kHallPressureCurvePointMax - 1 ? 65535 : i * 2047;
    dense_pressure.output[i] = i == kHallPressureCurvePointMax - 1 ? 65535 : i * i * 64;
  }
  assert(hallPressureCurveValid(linear_pressure) && hallPressureCurveValid(straight_pressure) && hallPressureCurveValid(shaped_pressure) && hallPressureCurveValid(dense_pressure));
  uint16_t previous_pressure = 0, previous_dense = 0;
  for (uint32_t input=0; input<=65535; ++input) {
    assert(hallPressureCurve16(input, linear_pressure)==input && hallPressureCurve16(input, straight_pressure)==input);
    const uint16_t output=hallPressureCurve16(input, shaped_pressure);
    assert(output>=previous_pressure); previous_pressure=output;
    const uint16_t dense=hallPressureCurve16(input, dense_pressure);
    assert(dense>=previous_dense); previous_dense=dense;
    // Every point is played exactly.
    if (input % 2047 == 0 && input / 2047 < kHallPressureCurvePointMax - 1u) assert(dense == (input / 2047) * (input / 2047) * 64);
  }
  assert(previous_pressure==65535 && previous_dense==65535);
  assert(hallPressureCurve16(32768, shaped_pressure)==18000);
  assert(hallPressureCurve16(8192, shaped_pressure)==2500);
  // A curve that does not run from (0, 0) to full, or that falls, is refused.
  HallPressureCurve bad = shaped_pressure; bad.output[4] = 60000; assert(!hallPressureCurveValid(bad));
  bad = shaped_pressure; bad.output[2] = 4000; assert(!hallPressureCurveValid(bad));
  bad = shaped_pressure; bad.input[2] = bad.input[1]; assert(!hallPressureCurveValid(bad));
  bad = shaped_pressure; bad.count = 1; assert(!hallPressureCurveValid(bad));
  assert(hallPressure16(24000, HallPressureMode::FullRange, 52000, 48000, 60000)==32768);
  assert(hallPressure16(56000, HallPressureMode::Damper, 52000, 48000, 60000)==32768);
  assert(hallPressure16(62000, HallPressureMode::Damper, 52000, 48000, 60000)==65535);
  assert(hallPressure16(50000, HallPressureMode::FullRange, 52000, 48000, 60000)==65535);
  assert(hallPressure16(52000, HallPressureMode::Damper, 52000, 48000, 52000)==0);
  assert(hallPressure16(30000, HallPressureMode::FullRange, 55705)==30000);
  assert(hallPressure16(55705, HallPressureMode::Damper, 55705)==0);
  assert(hallPressure16(65535, HallPressureMode::Damper, 55705)==65535);
  assert(hallPressure16(65535, HallPressureMode::Off, 0)==0);
  assert(hallPressure16(32768, HallPressureMode::Damper, 0)==32768);
  assert(hallPressure16(65535, HallPressureMode::Damper, 65535)==0);
  assert(hallPressure16(60000, HallPressureMode::Damper, 50000)>hallPressure16(60000, HallPressureMode::Damper, 55705));
  HallScanFrame frame, copy;
  assert(!HallScannerRuntime::copyLatestFrame(copy));
  frame.frame_id = 1;
  frame.raw[132] = 1234;
  copyScanFrame(g_frame_mailbox.writable(), frame);
  publishFrame();
  assert(HallScannerRuntime::copyLatestFrame(copy));
  assert(copy.frame_id == 1 && copy.raw[132] == 1234);
  assert(HallScannerRuntime::copyLatestFrame(copy));

  buildVelocityTravelLut();
  HallVelocityCalibration calibration;
  calibration.calibrated = true;
  calibration.valid_keys = 1;
  calibration.keys[0] = {1000, 1, true};
  HallScannerRuntime::setVelocityCalibration(calibration);
  HallScannerRuntime::configureVelocity(HallVelocityConfig{});
  latchVelocityControl();
  expectEvent(HallVelocityEventType::Reset);
  testVelocityReplayEquivalence();
  sample(1000, 1000);
  sample(1000, 2000);  // Released: ready for a fresh press.
  sample(1200, 3000);
  sample(1700, 4000);
  expectEvent(HallVelocityEventType::NoteOn);
  sample(1000, 5000);
  expectEvent(HallVelocityEventType::NoteOff);
  expectEmpty();

  // Arbitrary speed/velocity coordinates apply to both directions, including rollover.
  for (uint8_t kind=1;kind<=4;++kind) {
    HallVelocityConfig model;model.engine.kind=static_cast<VelocityEngine>(kind);
    model.engine.window=3;model.engine.pulse_us=5000;
    HallScannerRuntime::configureVelocity(model);latchVelocityControl();expectEvent(HallVelocityEventType::Reset);
    sample(1000,10000);sample(1200,11000);sample(1400,12000);sample(1700,13000);
    if(kind==3){expectEmpty();sample(1000,14000);}
    HallVelocityEvent native;
    assert(HallScannerRuntime::popVelocityEvent(native));assert(native.type==HallVelocityEventType::NoteOn);
    assert(native.engine==kind&&native.measurement>0&&native.cross_us==0);
    sample(1000,20000);HallVelocityEvent released;assert(HallScannerRuntime::popVelocityEvent(released));assert(released.type==HallVelocityEventType::NoteOff);if(kind==4)assert(native.velocity==model.engine.fixed_velocity && released.velocity==native.velocity);expectEmpty();
    // A pending active model switch must publish Reset and suppress held retriggers.
    HallScannerRuntime::configureVelocity(HallVelocityConfig{});latchVelocityControl();expectEvent(HallVelocityEventType::Reset);
    sample(1700,22000);sample(1700,23000);expectEmpty();
  }

  // Arbitrary speed/velocity coordinates apply to both directions, including rollover.
  HallVelocityConfig xy;
  xy.note_on.count=xy.note_off.count=4;
  for (unsigned i=0;i<4;i++) {xy.note_on.speed_um_s[i]=xy.note_off.speed_um_s[i]=10000+i*10000;xy.note_on.velocity[i]=10+i*30;xy.note_off.velocity[i]=20+i*25;}
  assert(mapResponseCurve(xy.note_on,25000)==55);
  assert(mapResponseCurve(xy.note_on,100000)==100);
  assert(mapResponseCurve(xy.note_on,100)==10);
  HallScannerRuntime::configureVelocity(xy);latchVelocityControl();expectEvent(HallVelocityEventType::Reset);
  sample(1000,0xFFFF0000u);sample(1700,0xFFFF1000u);
  HallVelocityEvent xyEvent;assert(HallScannerRuntime::popVelocityEvent(xyEvent));assert(xyEvent.velocity==100);
  sample(1700,0xFFFFF000u);sample(1000,0x00005000u);
  assert(HallScannerRuntime::popVelocityEvent(xyEvent));assert(xyEvent.type==HallVelocityEventType::NoteOff);
  assert(xyEvent.cross_us>0&&xyEvent.cross_us<0x6000u);
  assert(xyEvent.velocity==mapResponseCurve(xy.note_off,xyEvent.measurement));
  uint32_t falling=0;assert(interpolateFalling(45874,40000,10,100,45874,falling)&&falling==10);
  xy.note_on.speed_um_s[1]=xy.note_on.speed_um_s[0];sanitizeVelocityConfig(xy);assert(xy.note_on.count==0);
  HallScannerRuntime::configureVelocity(HallVelocityConfig{});latchVelocityControl();expectEvent(HallVelocityEventType::Reset);

  // Equal physical speed must survive threshold/window edits, in both directions,
  // whether the crossings share a sample segment or span many samples.
  assert(hallSpeedNumerator(65535)==4000000000u);
  assert(hallAverageSpeed(hallSpeedNumerator(65535),1000)==4000000u);
  assert(hallAverageSpeed(1,0)==UINT32_MAX);
  assert(hallAverageSpeed(0,0)==0);
  uint8_t referenceOn=0,referenceOff=0;
  for (bool oneSegment : {false,true}) for (uint16_t scale : {1,2}) {
    HallVelocityConfig c;
    c.low_travel16=10000*scale;c.high_travel16=20000*scale;c.release_travel16=5000*scale;
    c.note_on.count=c.note_off.count=4;
    for(unsigned i=0;i<4;++i){c.note_on.speed_um_s[i]=c.note_off.speed_um_s[i]=10000+i*100000;
      c.note_on.velocity[i]=c.note_off.velocity[i]=1+42*i;}
    HallScannerRuntime::configureVelocity(c);latchVelocityControl();expectEvent(HallVelocityEventType::Reset);
    auto travel=[](uint16_t x,uint32_t t){processActiveVelocityKey(0,1000,x,t,1);};
    travel(0,1000);
    if(!oneSegment)for(uint16_t x=2000;x<60000;x+=2000)travel(x,1000+x/2);
    travel(60000,31000);
    HallVelocityEvent on;assert(HallScannerRuntime::popVelocityEvent(on));
    assert(on.type==HallVelocityEventType::NoteOn);
    if(!oneSegment)for(uint16_t x=58000;x>0;x-=2000)travel(x,31000+(60000-x)/2);
    travel(0,61000);
    HallVelocityEvent off;assert(HallScannerRuntime::popVelocityEvent(off));
    assert(off.type==HallVelocityEventType::NoteOff);
    assert(on.measurement>=122070&&on.measurement<=122073);
    assert(off.measurement>=122070&&off.measurement<=122073);
    if(!referenceOn){referenceOn=on.velocity;referenceOff=off.velocity;}
    assert(on.velocity==referenceOn&&off.velocity==referenceOff);
    expectEmpty();
  }
  // One-segment is diagnostic, not a reason to force maximum parametric velocity.
  HallVelocityConfig slow;
  HallScannerRuntime::configureVelocity(slow);latchVelocityControl();expectEvent(HallVelocityEventType::Reset);
  processActiveVelocityKey(0,1000,0,1000,1);processActiveVelocityKey(0,1000,60000,31000,1);
  HallVelocityEvent estimated;assert(HallScannerRuntime::popVelocityEvent(estimated));
  assert(estimated.flags & kVelocityFlagOneSegment);assert(estimated.velocity<127);
  HallScannerRuntime::configureVelocity(HallVelocityConfig{});latchVelocityControl();expectEvent(HallVelocityEventType::Reset);

  // Both crossings in one segment that straddles the 32-bit microsecond wrap.
  uint32_t crossed = 0;
  assert(interpolateRising(0, 60000, 0xFFFFFF00u, 0x100u, 30000, crossed));
  assert(crossed == 0u);
  assert(!interpolateRising(0, 60000, 100, 99, 30000, crossed));
  recoverVelocityStream();
  expectEvent(HallVelocityEventType::Reset);
  sample(1000, 0xFFFFF000u);
  sample(1000, 0xFFFFFF00u);
  sample(1700, 0x100u);
  HallVelocityEvent event;
  assert(HallScannerRuntime::popVelocityEvent(event));
  assert(event.type == HallVelocityEventType::NoteOn);
  assert(event.cross_us > 0 && event.cross_us < 512);
  sample(1000, 0x500u);
  expectEvent(HallVelocityEventType::NoteOff);

  // Reset cannot be hidden behind stale NoteOn entries, and held keys do not
  // retrigger until they return through the release threshold.
  emit(HallVelocityEventType::NoteOn);
  HallScannerRuntime::resetVelocity();
  latchVelocityControl();
  expectEvent(HallVelocityEventType::Reset);
  expectEmpty();
  sample(1700, 2000);
  sample(1700, 3000);
  sample(1100, 4000);
  sample(1700, 5000);
  expectEmpty();
  sample(1000, 6000);
  sample(1700, 7000);
  expectEvent(HallVelocityEventType::NoteOn);

  // Pressure overflow is counted without restarting notes. Lost transitions
  // force a generation change even with a completely full event queue.
  for (unsigned i = 0; i < kVelocityEventCapacity; ++i) emit(HallVelocityEventType::Pressure);
  emit(HallVelocityEventType::Pressure);
  assert(!g_velocity_recovery_pending);
  emit(HallVelocityEventType::NoteOff);
  assert(g_velocity_recovery_pending);
  latchVelocityControl();
  expectEvent(HallVelocityEventType::Reset);
  expectEmpty();
  assert(HallScannerRuntime::velocityDiagnostics().dropped_events == 2);

  // Calibration invalidation and setting changes also invalidate old notes.
  emit(HallVelocityEventType::NoteOn);
  calibration.calibrated = false;
  HallScannerRuntime::setVelocityCalibration(calibration);
  latchVelocityControl();
  expectEvent(HallVelocityEventType::Reset);
  expectEmpty();
  assert(g_velocity_keys[0].state == VelocityKeyState::AwaitRelease);
  assert(!g_velocity_keys[0].have_previous);
  sample(1000, 8000);
  sample(1700, 9000);
  assert(g_velocity_keys[0].state == VelocityKeyState::AwaitRelease);
  assert(!g_velocity_keys[0].have_previous);
  expectEmpty();
  HallVelocityConfig config;
  config.low_travel16 = 9000;
  HallScannerRuntime::configureVelocity(config);
  latchVelocityControl();
  expectEvent(HallVelocityEventType::Reset);
  expectEmpty();
  // Exercise actual acquisition into rotating snapshot slots. Holding a reader
  // slot while several frames are produced must never expose partial updates.
  HallScanner scanner;
  scanner.begin(g_frame_mailbox.writable());
  HallScannerRuntime::enableFrameQueue();
  for (unsigned i = 0; i <= kHallColumnSteps; ++i) scanner.service();
  assert(g_frame_mailbox.acquireLatest());
  const HallScanFrame& owned = g_frame_mailbox.readable();
  HallScanFrame saved;
  copyScanFrame(saved, owned);
  assert(owned.valid_count == kMainKeyCount && owned.processed_count == kMainKeyCount);
  for (unsigned i = 0; i < kHallColumnSteps * 4; ++i) scanner.service();
  assert(owned.frame_id == saved.frame_id && owned.t_us == saved.t_us);
  for (unsigned i = 0; i < kHallColumnSteps; ++i) assert(owned.step_t_us[i] == saved.step_t_us[i]);
  for (unsigned i = 0; i < kMainKeyCount; ++i) assert(owned.raw[i] == saved.raw[i]);
  assert(g_frame_mailbox.acquireLatest());
  const auto& newest = g_frame_mailbox.readable();
  assert(newest.frame_id == saved.frame_id + 4);
  assert(newest.valid_count == kMainKeyCount && newest.processed_count == kMainKeyCount);
  for (unsigned i = 0; i < kMainKeyCount; ++i) assert(newest.raw[i] == 0);
  for (unsigned i = 0; i < kHallColumnSteps; ++i) {
    assert(newest.step_t_us[i] > saved.step_t_us[i]);
    if (i) assert(newest.step_t_us[i] > newest.step_t_us[i-1]);
  }
  HallScanFrame queued;
  unsigned queued_count = 0;
  while (HallScannerRuntime::popQueuedFrame(queued)) {
    assert(queued.frame_id == ++queued_count);
    assert(queued.valid_count == kMainKeyCount && queued.processed_count == kMainKeyCount);
    for (unsigned i = 0; i < kMainKeyCount; ++i) assert(queued.raw[i] == 0);
    for (unsigned i = 1; i < kHallColumnSteps; ++i) assert(queued.step_t_us[i] > queued.step_t_us[i-1]);
  }
  assert(queued_count == 5);
  // Explicit ADC reset is deferred to a complete-frame boundary. It must not
  // reseed columns, rebuild the map or reset historical telemetry.
  fake_gpio_write_hook = countDiagnosticGpioWrite;
  diagnosticGpioWrites = 0;
  for (unsigned i=0;i<kHallColumnSteps;++i) scanner.service();
  const auto ordinaryWrites = diagnosticGpioWrites;
  const auto resetsBefore = fake_adc_block_resets;
  const auto triggersBefore = g_velocity_trigger_count.load();
  const auto epochBefore = g_timing_epoch.load();
  HallVelocityEvent discard;
  while (HallScannerRuntime::popVelocityEvent(discard)) {}
  HallScannerRuntime::requestAdcReset();
  HallScannerRuntime::requestAdcReset(); // Coalesces pending requests.
  assert(fake_adc_block_resets == resetsBefore);
  diagnosticGpioWrites = 0;
  for (unsigned i=0;i<kHallColumnSteps;++i) scanner.service();
  assert(fake_adc_block_resets == resetsBefore+1);
  assert(diagnosticGpioWrites == ordinaryWrites);
  assert(g_velocity_trigger_count.load() == triggersBefore);
  assert(g_timing_epoch.load() == epochBefore);
  auto identity = scanner.identityDiagnostics();
  assert(identity.adc_resets == 1 && !identity.adc_reset_pending);
  assert(!identity.lookup_mismatches && !identity.input_mismatches);
  expectEvent(HallVelocityEventType::Reset);
  for (unsigned i=0;i<kHallColumnSteps;++i) scanner.service();
  assert(fake_adc_block_resets == resetsBefore+1);
  assert(g_frame_mailbox.acquireLatest());
  assert(g_frame_mailbox.readable().valid_count == kMainKeyCount);
  assert(g_frame_mailbox.readable().processed_count == kMainKeyCount);
  fake_gpio_write_hook = nullptr;
  fake_interrupt_restore_hook = acknowledgeFlashPause;
  fake_adc_start_hook = distinctAdcChannels;
  for (unsigned i=0;i<kHallColumnSteps*2;++i) scanner.service();
  assert(g_frame_mailbox.acquireLatest());
  HallStepMap physicalMap[kHallColumnSteps]; buildHallStepMap(physicalMap);
  for (unsigned adc=0;adc<kHallAdcCount;++adc) {
    assert(channelReads[adc] == kHallColumnSteps*2);
    for (unsigned step=0;step<kHallColumnSteps;++step) {
      uint16_t key;assert(hallAdcStepToKey(adc,step,physicalMap,key));
      assert(g_frame_mailbox.readable().raw[key] == 1000+adc*100);
    }
  }
  assert(adc_hw->fcs & ADC_FCS_EN_BITS);
  assert(!(adc_hw->cs & ADC_CS_START_MANY_BITS));
  const auto frameBeforeFault = g_frame_mailbox.readable().frame_id;
  adc_hw->fcs |= ADC_FCS_EN_BITS | ADC_FCS_OVER_BITS;
  for (unsigned i=0;i<kHallColumnSteps;++i) scanner.service();
  assert(!g_frame_mailbox.acquireLatest()); // No partially acquired publication.
  assert(scanner.identityDiagnostics().automatic_resets == 1);
  assert(scanner.identityDiagnostics().last_fault == 1);
  assert(!(adc_hw->fcs & ADC_FCS_OVER_BITS));
  for (unsigned i=0;i<kHallColumnSteps;++i) scanner.service();
  assert(g_frame_mailbox.acquireLatest());
  assert(g_frame_mailbox.readable().frame_id == frameBeforeFault+2);
  while (HallScannerRuntime::popVelocityEvent(discard)) {}
  fake_adc_start_hook = failedAdcConversion;
  scanner.service(); // Must return despite READY never arriving.
  assert(scanner.identityDiagnostics().last_fault == 2);
  assert(!HallScannerRuntime::popVelocityEvent(discard));
  fake_adc_start_hook = distinctAdcChannels;
  for (unsigned i=0;i<kHallColumnSteps*2;++i) scanner.service();
  assert(g_frame_mailbox.acquireLatest());
  assert(g_frame_mailbox.readable().valid_count == kMainKeyCount);
  fake_adc_start_hook = erroneousAdcConversion;
  scanner.service();
  assert(scanner.identityDiagnostics().last_fault == 3);
  fake_adc_start_hook = nullptr;
  fake_interrupt_restore_hook = nullptr;
  assert(deferredFlashPauses >= kHallColumnSteps*2);
  fake_adc_enable_fails = true;
  HallScannerRuntime::requestAdcReset();
  for (unsigned i=0;i<kHallColumnSteps;++i) scanner.service();
  assert(g_adc_stopped.load());
  assert(g_adc_last_fault.load() == 4);
  for (unsigned i=0;i<kHallColumnSteps;++i) scanner.service(); // Remains stopped.
  fake_adc_enable_fails = false;
  std::cout << "Scanner reliability tests passed\n";
}
