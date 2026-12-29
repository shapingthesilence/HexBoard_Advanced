#ifdef HEXBOARD_TWO_BOARD_BENCH
#include "two_board_bench.h"
#endif
#include "motion.h"
#include "main_scheduler.h"
#include "device_menu.h"
#include "device_calibration.h"
#include "joystick.h"
#include "board_link.h"
#include "serial_console.h"
#include "serial_asset.h"
#include "../sampler/settings.h"
#include "../update/power_lab_bridge.h"

#include <Arduino.h>
#include <stdlib.h>
#include <stdio.h>
#include <string.h>
#include <cmath>
#if defined(ARDUINO_ARCH_RP2040)
#include <hardware/adc.h>
#include <hardware/gpio.h>
#include <hardware/structs/padsbank0.h>
#endif
#include "../calibration/calibration.h"
#include "../calibration/linearization_lut.h"
#include "../config/hardware.h"
#include "led_diagnostics.h"
#include "menu_display.h"
#include "sketchbook.h"
#include "midi_output.h"
#include "midi_in.h"
#include "midi_jack_test.h"
#include "dynamic_tuning.h"
#include "user_settings.h"
#include "web_control.h"
#include "calibration_lab.h"
#include "board_bringup.h"
#include "audio_update.h"
#include "synth_output.h"
#include "sampler_library.h"
#include "performance.h"
#include "audio_swd.h"
#include "power_control.h"
#include "threshold_strike.h"
#include "../scanner/hall_scanner.h"
#include "../scanner/key_map.h"
#include "../scanner/pressure_mapping.h"

#include "console_output.h"
#if defined(ARDUINO_ARCH_RP2040)
#define Serial ConsoleOutput::stream()
#endif

namespace {

using namespace HexBoardHardware;
using namespace HexBoardKeyMap;

enum class StreamMode : uint8_t {
  Off,
  Summary,
  Changes,
  Full
};

StreamMode g_mode = StreamMode::Off;
uint32_t g_report_interval_ms = 100;
uint16_t g_change_threshold = 8;
uint32_t g_next_report_ms = 0;
uint16_t g_last_printed_raw[kMainKeyCount] = {};
bool g_have_last_printed = false;
char g_command_buffer[192] = {};
uint8_t g_command_len = 0;
bool g_command_overflow = false;
int16_t g_pressure_watch_key = -1;
uint32_t g_pressure_watch_ms = 0;
uint32_t g_pressure_watch_frame = 0;
// Developer override of the fixed sensor smoothing; not saved.
uint32_t g_pressure_smoothing_us = kHallPressureSmoothingUs;
uint16_t g_pressure_threshold16 = kHallPressureThreshold16;
uint8_t g_pressure_landing_frames = kHallPressureLandingFrames;

const char* modeName(StreamMode mode) {
  switch (mode) {
    case StreamMode::Off: return "off";
    case StreamMode::Summary: return "summary";
    case StreamMode::Changes: return "changes";
    case StreamMode::Full: return "full";
    default: return "unknown";
  }
}

StreamMode parseMode(const char* text, bool& ok) {
  ok = true;
  if (strcmp(text, "off") == 0) return StreamMode::Off;
  if (strcmp(text, "summary") == 0) return StreamMode::Summary;
  if (strcmp(text, "changes") == 0) return StreamMode::Changes;
  if (strcmp(text, "full") == 0) return StreamMode::Full;
  ok = false;
  return g_mode;
}

bool parsePressureMode(const char* text, HallPressureMode& mode) {
  if (strcmp(text, "off") == 0 || strcmp(text, "0") == 0) {
    mode = HallPressureMode::Off;
    return true;
  }
  if (strcmp(text, "full") == 0 || strcmp(text, "fullrange") == 0 || strcmp(text, "1") == 0) {
    mode = HallPressureMode::FullRange;
    return true;
  }
  if (strcmp(text, "damper") == 0 || strcmp(text, "bottom") == 0 || strcmp(text, "2") == 0) {
    mode = HallPressureMode::Damper;
    return true;
  }
  return false;
}

void printHelp() {
  Serial.println("HexBoard Advanced scanner");
  Serial.println("Commands:");
  Serial.println("  help");
  Serial.println("  status");
  Serial.println("  board status|inputs|accel|audio-reset|dac-reset|dac-release|power-off|power-hold");
  Serial.println("  power | power charge auto|off (main-owned USB charging; no browser required)");
  Serial.println("  power sleep 1|2|5|10|15|30|60|off (auto sleep minutes; battery powers off)");
  Serial.println("  power limit 80|85|90|95|100 | power saver off|5|10|15|20|25|30 (apply now; save shortly on USB or at power-off)");
  Serial.println("  power save (write changed settings now)");
  Serial.println("  Power button: 500 ms hold to run; 2 s hold to stop; release between actions");
  Serial.println("  arp status|on|off|clear|demo|demo8");
  Serial.println("  synth start|physical|sampler|wavetable|stop|panic|status|recall");
  Serial.println("  synth bend SEMITONES | retune KEY TONE HZ | param ID VALUE16 | route ID SOURCE DEPTH");
  Serial.println("  sampler piano|patch|inspect|status|cache|catalog [FOLDER] | sampler select ID | synth bench-sampler-loading | bench-sampler-expression 100 piano|soft|mid");
  Serial.println("  synth bench|bench-physical|bench-expression|bench-wavetable-expression | synth wavetable");
  Serial.println("  audio status|stack|heap|inputs|i2c|fuel|battery status|wake|charge off|low|high|auto1500|auto3000|status|tone clocks|left|right|stereo|speaker|status|stop (main USB relay)");
  Serial.println("  scan start  (sensing starts after the boot firmware check; safe to repeat)");
  Serial.println("  bootloader");
  Serial.println("  mode off|summary|changes|full");
  Serial.println("  rate <milliseconds>");
  Serial.println("  threshold <adc_counts>");
  Serial.println("  dump");
  Serial.println("  scan [status]");
  Serial.println("  scan settle <microseconds>");
  Serial.println("  scan reset");
  Serial.println("  scan identity (read-only ADC, lookup, pins and free heap)");
  Serial.println("  scan adc-reset (explicit ADC-only diagnostic recovery)");
  Serial.println("  velocity status|reset|mode param|manual");
  Serial.println("  velocity curve_speed_xy on|off count speed_um_s velocity ... (4..8 points)");
  Serial.println("  velocity curve_begin on|off count (4..32) | curve_add on|off speed_um_s velocity ... (up to 8 per command)");
  Serial.println("  velocity curve_handles on|off count speed_um_s velocity bend(-100..100) ... | curve_commit on|off");
  Serial.println("  velocity use sound|threshold|fixed (each sound's engine, or one engine for every sound; each keeps its own thresholds and pressure)");
  Serial.println("  velocity defaults threshold|fixed (a fresh board's settings for that engine; the other engine's stay)");
  Serial.println("  velocity pressure off|full|damper");
  Serial.println("  velocity pressure_config off|full|damper start16 [full_end16 damper_end16]");
  Serial.println("  velocity pressure_curve q16 h16 t16 (pressure at a quarter, half and three quarters of the range)");
  Serial.println("  velocity pressure_curve_begin count (2..32) | pressure_curve_add input16 output16 ... (up to 8 per command)");
  Serial.println("  velocity pressure_curve_handles count input16 output16 bend(-100..100) ... | pressure_curve_commit");
  Serial.println("  velocity pressure_watch key|off");
  Serial.println("  velocity cal start|cancel");
  Serial.println("  velocity thresholds <low16> <high16> <release16>");
  Serial.println("  capture config");
  Serial.println("  velocity points <4-8>");
  Serial.println("  velocity samples <1-8>");
  Serial.println("  velocity point <1-8> <speed_um_s>");
  Serial.println("  velocity profile <1-8>");
  Serial.println("  velocity save|load|erase [1-8]");
  Serial.println("  led status|report|baseline|reset");
  Serial.println("  led power on|off");
  Serial.println("  led animation off|glow|splash|bench");
  Serial.println("  led brightness <0-255>");
  Serial.println("  led ramp start <max 1-255> <seconds 10-300> | status | stop; renew led lease 10000");
  Serial.println("  led pattern off|white|rainbow|blink|sweep|burst|random|scan");
  Serial.println("  led sample [brightness red green blue [pwm|pwm-full]] (renew led lease 10000)");
  Serial.println("  oled sample [normal|off|black|sparse|quarter|full|refresh [contrast 0-255]]");
  Serial.println("  midi status|in|panic|on|off");
  Serial.println("  midi jacktest send [count]|listen|status|stop  (factory test of the MIDI jacks)");
  Serial.println("  web status|stop|use tuning|layout|scale INDEX|save (explicit content setup save)");
  Serial.println("  strike status|reset  (alias)");
  Serial.println("  cal start [KEYS]|finish|save|load|restore [KEYS]|protected|save_factory|clear|erase|dump|pressed");
  Serial.println("  metronome status|on|off (shares arpeggiator tempo)");
  Serial.print("  menu status|reset|synth|edit|stick X Y [P] [MS]|preset save|load ID(1-");Serial.print(PresetCatalog::kCapacity);
  Serial.println(")|bench|calibrate|joystick|power|cancel|browse tuning|layout|scale INDEX");
  Serial.println("  pressed");
  Serial.println();
  Serial.println("CSV:");
  Serial.println("  frame,id,t_us,scan_us,period_us,period_min_us,period_max_us,jitter_pp_us,valid,min,max,processed,moving,process_us,process_step_max_us,adc_step_max_us,settle_slack_min_us,settle_overruns");
  Serial.println("  key,frame,key_id,row,col,raw,delta");
  Serial.println("  press,frame,key_id,value10,mm100,raw");
  Serial.println("  velocity,key,vel8,cross_us,low_t_us,high_t_us,travel16,frame,flags,speed_um_s");
  Serial.println("  velocity_off,key,frame,travel16,velocity,cross_us,start_us,end_us,flags,speed_um_s");
}

void printStatus() {
  BoardBringup::printStatus(Serial);
  Serial.print("status,mode=");
  Serial.print(modeName(g_mode));
  Serial.print(",rate_ms=");
  Serial.print(g_report_interval_ms);
  Serial.print(",threshold=");
  Serial.print(g_change_threshold);
  Serial.print(",scanner_ready=");
  Serial.print(HallScannerRuntime::isReady() ? 1 : 0);
  Serial.print(",scanner_backend=");
  Serial.println(HallScannerRuntime::backendName());
}

void printFrameSummary(const HallScanFrame& frame) {
  Serial.print("frame,");
  Serial.print(frame.frame_id);
  Serial.print(",");
  Serial.print(frame.t_us);
  Serial.print(",");
  Serial.print(frame.scan_us);
  Serial.print(",");
  Serial.print(frame.frame_period_us);
  Serial.print(",");
  Serial.print(frame.frame_period_min_us);
  Serial.print(",");
  Serial.print(frame.frame_period_max_us);
  Serial.print(",");
  Serial.print(frame.frame_period_jitter_us);
  Serial.print(",");
  Serial.print(frame.valid_count);
  Serial.print(",");
  Serial.print(frame.min_raw);
  Serial.print(",");
  Serial.print(frame.max_raw);
  Serial.print(",");
  Serial.print(frame.processed_count);
  Serial.print(",");
  Serial.print(frame.moving_count);
  Serial.print(",");
  Serial.print(frame.process_us);
  Serial.print(",");
  Serial.print(frame.max_process_step_us);
  Serial.print(",");
  Serial.print(frame.max_adc_step_us);
  Serial.print(",");
  Serial.print(frame.min_settle_slack_us);
  Serial.print(",");
  Serial.println(frame.settle_overruns);
}

void printScanStatus(Stream& out = Serial) {
  const HallScannerTimingConfig config = HallScannerRuntime::timingConfig();
  out.print("scan,backend=");
  out.print(HallScannerRuntime::backendName());
  out.print(",settle_us=");
  out.print(config.settle_us);

  HallScanFrame frame;
  if (!HallScannerRuntime::copyLatestFrame(frame)) {
    out.println(",frame=waiting");
    return;
  }

  out.print(",frame=");
  out.print(frame.frame_id);
  out.print(",scan_us=");
  out.print(frame.scan_us);
  out.print(",period_us=");
  out.print(frame.frame_period_us);
  out.print(",period_min_us=");
  out.print(frame.frame_period_min_us);
  out.print(",period_max_us=");
  out.print(frame.frame_period_max_us);
  out.print(",jitter_pp_us=");
  out.print(frame.frame_period_jitter_us);
  out.print(",timing_state=");
  out.print(frame.frame_period_samples ? "measuring" : "warming_up");
  out.print(",jitter_samples=");
  out.print(frame.frame_period_samples);
  out.print(",timing_epoch="); out.print(frame.timing_epoch);
  out.print(",window_frames="); out.print(frame.window_frames);
  out.print(",window_overruns="); out.print(frame.window_settle_overruns);
  out.print(",window_invalid_frames="); out.print(frame.window_invalid_frames);
  out.print(",window_scan_max_us="); out.print(frame.window_scan_max_us);
  out.print(",window_process_step_max_us="); out.print(frame.window_process_step_max_us);
  out.print(",window_adc_step_max_us="); out.print(frame.window_adc_step_max_us);
  out.print(",window_slack_min_us="); out.print(frame.window_settle_slack_min_us);
  out.print(",valid=");
  out.print(frame.valid_count);
  out.print(",min=");
  out.print(frame.min_raw);
  out.print(",max=");
  out.print(frame.max_raw);
  out.print(",processed=");
  out.print(frame.processed_count);
  out.print(",moving=");
  out.print(frame.moving_count);
  out.print(",process_us=");
  out.print(frame.process_us);
  out.print(",process_step_max_us=");
  out.print(frame.max_process_step_us);
  out.print(",adc_step_max_us=");
  out.print(frame.max_adc_step_us);
  out.print(",settle_slack_min_us=");
  out.print(frame.min_settle_slack_us);
  out.print(",settle_overruns=");
  out.print(frame.settle_overruns);

  const HallScannerQueueDiagnostics queue = HallScannerRuntime::queueDiagnostics();
  out.print(",queue_depth=");
  out.print(queue.current_depth);
  out.print(",queue_max_depth=");
  out.print(queue.max_depth);
  out.print(",queue_pushed=");
  out.print(queue.pushed_frames);
  out.print(",queue_popped=");
  out.print(queue.popped_frames);
  out.print(",queue_dropped=");
  out.print(queue.dropped_frames);
  out.print(",queue_gaps=");
  out.println(queue.frame_gaps);
}

void printKeyLine(const HallScanFrame& frame, uint16_t key_id, int16_t delta) {
  uint8_t row = 0;
  uint8_t col = 0;
  keyIdToRowCol(key_id, row, col);

  Serial.print("key,");
  Serial.print(frame.frame_id);
  Serial.print(",");
  Serial.print(key_id);
  Serial.print(",");
  Serial.print(row);
  Serial.print(",");
  Serial.print(col);
  Serial.print(",");
  Serial.print(frame.raw[key_id]);
  Serial.print(",");
  Serial.println(delta);
}

void printFullFrame(const HallScanFrame& frame) {
  printFrameSummary(frame);
  for (uint16_t key = 0; key < kMainKeyCount; ++key) {
    const int16_t delta = g_have_last_printed
                            ? static_cast<int16_t>(frame.raw[key]) - static_cast<int16_t>(g_last_printed_raw[key])
                            : 0;
    printKeyLine(frame, key, delta);
    g_last_printed_raw[key] = frame.raw[key];
  }
  g_have_last_printed = true;
}

void printChangedKeys(const HallScanFrame& frame) {
  printFrameSummary(frame);
  for (uint16_t key = 0; key < kMainKeyCount; ++key) {
    const int16_t delta = g_have_last_printed
                            ? static_cast<int16_t>(frame.raw[key]) - static_cast<int16_t>(g_last_printed_raw[key])
                            : static_cast<int16_t>(frame.raw[key]);
    const uint16_t abs_delta = delta < 0 ? static_cast<uint16_t>(-delta) : static_cast<uint16_t>(delta);
    if (!g_have_last_printed || abs_delta >= g_change_threshold) {
      printKeyLine(frame, key, delta);
    }
    g_last_printed_raw[key] = frame.raw[key];
  }
  g_have_last_printed = true;
}

bool copyLatestFrameForCommand(HallScanFrame& frame, Stream& out = Serial) {
  if (!HallScannerRuntime::copyLatestFrame(frame)) {
    out.println("error,no_frame");
    return false;
  }
  return true;
}

// 34 hex digits, one for each four keys from key 0: bit 0 of the first is key 0.
bool parseKeySet(const char* text, HallKeySet& keys) {
  constexpr unsigned kDigits = (HexBoardHardware::kMainKeyCount + 3u) / 4u;
  if (!text || strlen(text) != kDigits) return false;
  keys = {};
  for (unsigned i = 0; i < kDigits; ++i) {
    const char c = text[i];
    const int digit = c >= '0' && c <= '9' ? c - '0' : c >= 'a' && c <= 'f' ? c - 'a' + 10 : -1;
    if (digit < 0) return false;
    for (unsigned bit = 0; bit < 4; ++bit) if (digit >> bit & 1) {
      if (i * 4 + bit >= HexBoardHardware::kMainKeyCount) return false;
      keys.add(i * 4 + bit);
    }
  }
  return keys.count() != 0;
}

void dispatchCalibrationCommand(char* subcommand, Stream& out = Serial, const char* chosen = nullptr) {
  HallKeySet keys;
  if (chosen && !parseKeySet(chosen, keys)) { out.println("error,cal_keys"); return; }
  if(DeviceCalibration::active()&&subcommand&&strcmp(subcommand,"status")&&strcmp(subcommand,"dump")&&strcmp(subcommand,"progress")&&strcmp(subcommand,"protected")){
    out.println("error,device_calibration_busy");return;
  }
  if (!subcommand) {
    out.println("error,cal_command_missing");
    return;
  }

  if (strcmp(subcommand, "start") == 0) {
    HallScanFrame frame;
    if (!copyLatestFrameForCommand(frame, out) || !Calibration::start(frame, chosen ? &keys : nullptr)) {
      out.println("cal,start_failed");
      return;
    }
    out.print("cal,start,rest_ms=");
    out.println(Calibration::restSampleMs());
    LedDiagnostics::setPattern(LedDiagnostics::Pattern::CalibrationPeaks);
    LedDiagnostics::setBrightness(4);
    LedDiagnostics::setPowerEnabled(true);
    return;
  }

  if (strcmp(subcommand, "finish") == 0 || strcmp(subcommand, "end") == 0) {
    if (!Calibration::finish()) {
      out.print("cal,finish_failed,status=");
      out.println(Calibration::statusText());
      return;
    }
    Calibration::printSummary(out);
    return;
  }

  if (strcmp(subcommand, "save") == 0) {
    out.println(Calibration::save() ? "cal,save" : "cal,save_failed");
    return;
  }

  if (strcmp(subcommand, "load") == 0) {
    if (!Calibration::load()) {
      out.println("cal,load_failed");
      return;
    }
    Calibration::printSummary(out);
    return;
  }

  // The factory (or first) calibration, into RAM: all keys or those named.
  if (strcmp(subcommand, "restore") == 0) {
    if (!Calibration::restoreProtected(chosen ? &keys : nullptr)) { out.println("cal,restore_failed"); return; }
    Calibration::printSummary(out);
    return;
  }

  // Bench console only: HexBoard Setup, after its own capture is saved.
  if (strcmp(subcommand, "save_factory") == 0) {
    out.println(Calibration::saveFactory() ? "cal,save_factory" : "cal,save_factory_failed");
    return;
  }

  if (strcmp(subcommand, "protected") == 0) {
    Calibration::printProtected(out);
    return;
  }

  if (strcmp(subcommand, "clear") == 0) {
    Calibration::clear();
    out.println("cal,clear");
    return;
  }

  if (strcmp(subcommand, "erase") == 0) {
    out.println(Calibration::eraseSaved() ? "cal,erase" : "cal,erase_failed");
    return;
  }

  if (strcmp(subcommand, "progress") == 0) {
    Calibration::printProgress(out);
    return;
  }

  if (strcmp(subcommand, "dump") == 0 || strcmp(subcommand, "status") == 0) {
    Calibration::printSummary(out);
    return;
  }

  if (strcmp(subcommand, "pressed") == 0) {
    HallScanFrame frame;
    if (copyLatestFrameForCommand(frame, out)) {
      Calibration::printPressed(out, frame);
    }
    return;
  }

  out.println("error,cal_command_unknown");
}

void dispatchScanCommand(char* subcommand, char*& saveptr) {
  if (subcommand && strcmp(subcommand, "adc-reset") == 0) {
    if (strtok_r(nullptr, " \t", &saveptr)) {
      Serial.println("error,scan_adc_reset_extra_argument"); return;
    }
    if (!HallScannerRuntime::isReady()) {
      Serial.println("error,scanner_not_ready"); return;
    }
    HallScannerRuntime::requestAdcReset();
    Serial.println("scan,adc_reset=requested"); return;
  }
  if (subcommand && strcmp(subcommand, "identity") == 0) {
    const auto d = HallScannerRuntime::identityDiagnostics();
    Serial.print("scan_identity,ready="); Serial.print(d.ready);
    Serial.print(",lookup_mismatches="); Serial.print(d.lookup_mismatches);
    Serial.print(",input_mismatches="); Serial.print(d.input_mismatches);
    Serial.print(",stored_mask="); Serial.print(d.stored_mask);
    Serial.print(",expected_mask="); Serial.print(d.expected_mask);
    Serial.print(",adc_cs="); Serial.print(d.adc_cs);
    Serial.print(",adc_fcs="); Serial.print(d.adc_fcs);
    Serial.print(",adc_div="); Serial.print(d.adc_div);
    Serial.print(",adc_resets="); Serial.print(d.adc_resets);
    Serial.print(",last_adc_reset_us="); Serial.print(d.last_reset_us);
    Serial.print(",adc_reset_pending="); Serial.print(d.adc_reset_pending);
    Serial.print(",automatic_adc_resets="); Serial.print(d.automatic_resets);
    Serial.print(",last_adc_fault="); Serial.print(d.last_fault);
#if defined(ARDUINO_ARCH_RP2040)
    Serial.print(",live_mask="); Serial.print((d.adc_cs & ADC_CS_RROBIN_BITS) >> ADC_CS_RROBIN_LSB);
    Serial.print(",free_heap="); Serial.print(rp2040.getFreeHeap());
    for (unsigned i = 0; i < kHallAdcCount; ++i) {
      Serial.print(",adc_pin_"); Serial.print(i); Serial.print("=");
      Serial.print(gpio_get_function(kHallAdcPins[i])); Serial.print(":");
      Serial.print(pads_bank0_hw->io[kHallAdcPins[i]]);
    }
#endif
    Serial.println();
    return;
  }
  if (subcommand && strcmp(subcommand, "start") == 0) {
    if (strtok_r(nullptr, " \t", &saveptr)) {
      Serial.println("error,scan_start_extra_argument");
      return;
    }
    BoardBringup::requestScannerStart();
    Serial.println("scan,start=requested");
    return;
  }
  if (!subcommand || strcmp(subcommand, "status") == 0) {
    printScanStatus();
    return;
  }

  if (strcmp(subcommand, "reset") == 0 || strcmp(subcommand, "jitter_reset") == 0) {
    Serial.print("scan,reset=requested,epoch=");
    Serial.println(HallScannerRuntime::resetTimingStats());
    return;
  }

  if (strcmp(subcommand, "jitter") == 0) {
    char* action = strtok_r(nullptr, " \t", &saveptr);
    if (action && strcmp(action, "reset") == 0) {
      Serial.print("scan,reset=requested,epoch=");
      Serial.println(HallScannerRuntime::resetTimingStats());
      return;
    }
    Serial.println("error,scan_jitter_command_unknown");
    return;
  }

  char* value = strtok_r(nullptr, " \t", &saveptr);
  if (!value) {
    Serial.println("error,scan_value_missing");
    return;
  }

  if (strcmp(subcommand, "settle") == 0) {
    HallScannerRuntime::setSettleUs(static_cast<uint16_t>(strtoul(value, nullptr, 10)));
    printScanStatus();
    return;
  }

  Serial.println("error,scan_command_unknown");
}

bool parseUnsigned(const char* text, uint32_t maximum, uint32_t& out);

void dispatchVelocityCommand(char* subcommand, const char* command_name, char*& saveptr, Stream& out = Serial) {
  if (!subcommand || strcmp(subcommand, "status") == 0) {
    ThresholdStrike::printStatus(out);
    return;
  }

  if (strcmp(subcommand, "engine") == 0) {
    uint32_t values[17];
    for (uint8_t i=0;i<17;++i) {
      if (!parseUnsigned(strtok_r(nullptr, " \t", &saveptr), 65535000, values[i])) { out.println("error,engine_parameters"); return; }
    }
    // Only Threshold Strike (0) and Fixed Velocity (4) are offered.
    if (strtok_r(nullptr, " \t", &saveptr) || (values[0]!=0 && values[0]!=4) || values[1]<1 || values[1]>4 ||
        values[2]<1 || values[2]>127 || values[3]>8 || values[6]>65535 || values[7]>65535 ||
        values[8]>65535 || values[9]>65535 || values[10]>65535 || values[12]>=values[13] ||
        values[13]>65535 || values[14]>=values[12] || values[15]<1 || values[16]>127 || values[15]>values[16]) {
      out.println("error,engine_parameters"); return;
    }
    // Another engine brings its own pressure settings; the thresholds come from this command.
    auto config = ThresholdStrike::configForEngine(static_cast<VelocityEngine>(values[0]));auto& e=config.engine;
    e.kind=static_cast<VelocityEngine>(values[0]);e.window=values[1];e.fixed_velocity=values[2];e.curve=values[3];
    e.soft_speed=values[4];e.hard_speed=values[5];e.soft_distance=values[6];e.hard_distance=values[7];
    e.soft_peak=values[8];e.hard_peak=values[9];e.gesture_drop=values[10];e.pulse_us=values[11];
    if (!validVelocityEngine(e)) { out.println("error,engine_parameters"); return; }
    config.low_travel16=values[12];config.high_travel16=values[13];config.release_travel16=values[14];
    config.min_velocity=values[15];config.max_velocity=values[16];
    ThresholdStrike::cancelManualCalibration();ThresholdStrike::configure(config);
    out.println("velocity,engine");return;
  }

  if (strcmp(subcommand, "pressure_curve") == 0) {
    uint32_t points[3];
    for (uint8_t i=0; i<3; ++i) {
      if (!parseUnsigned(strtok_r(nullptr, " \t", &saveptr), 65535, points[i]) ||
          (i && points[i] < points[i-1])) { out.println("error,pressure_curve"); return; }
    }
    if (strtok_r(nullptr, " \t", &saveptr)) { out.println("error,pressure_curve"); return; }
    // Straight lines through the three points, from none at the start of the range to full at its end.
    // Static: core 0's stack is too small for curve-sized locals under the calibration commands.
    static HallPressureCurve curve;
    curve = {};
    const uint32_t input[5] = {0, 16384, 32768, 49151, 65535}, output[5] = {0, points[0], points[1], points[2], 65535};
    curve.count = 5;
    for (uint8_t i = 0; i < 5; ++i) { curve.input[i] = input[i]; curve.output[i] = output[i]; }
    out.println(ThresholdStrike::setPressureCurve(curve) ? "velocity,pressure_curve" : "error,pressure_curve");
    return;
  }
  // A pressure curve longer than one command line: begin, add points, then commit.
  if (!strcmp(subcommand, "pressure_curve_begin") || !strcmp(subcommand, "pressure_curve_add") ||
      !strcmp(subcommand, "pressure_curve_handles") || !strcmp(subcommand, "pressure_curve_commit")) {
    bool valid = true;
    if (!strcmp(subcommand, "pressure_curve_begin")) {
      uint32_t count = 0;
      valid = parseUnsigned(strtok_r(nullptr, " \t", &saveptr), kHallPressureCurvePointMax, count) &&
              !strtok_r(nullptr, " \t", &saveptr) && ThresholdStrike::beginPressureCurve(count);
    } else if (!strcmp(subcommand, "pressure_curve_add")) {
      uint8_t added = 0;
      for (const char* word; valid && (word = strtok_r(nullptr, " \t", &saveptr)); ++added) {
        uint32_t input = 0, output = 0;
        valid = added < 8 && parseUnsigned(word, 65535, input) &&
                parseUnsigned(strtok_r(nullptr, " \t", &saveptr), 65535, output) &&
                ThresholdStrike::addPressurePoint(input, output);
      }
      valid = valid && added;
      if (!valid) ThresholdStrike::beginPressureCurve(0);  // Drop the partial curve.
    } else if (!strcmp(subcommand, "pressure_curve_handles")) {
      static ThresholdStrike::PressureHandles handles;
      handles = {};
      uint32_t count = 0;
      valid = parseUnsigned(strtok_r(nullptr, " \t", &saveptr), ThresholdStrike::kPressureHandleMax, count);
      handles.count = count;
      for (uint8_t i = 0; valid && i < count; ++i) {
        uint32_t input = 0, output = 0; int32_t bend = 0;
        const char* bendText = nullptr;
        valid = parseUnsigned(strtok_r(nullptr, " \t", &saveptr), 65535, input) &&
                parseUnsigned(strtok_r(nullptr, " \t", &saveptr), 65535, output) &&
                (bendText = strtok_r(nullptr, " \t", &saveptr)) != nullptr;
        if (valid) {
          char* end = nullptr; bend = strtol(bendText, &end, 10);
          valid = end && !*end && end != bendText && bend >= -100 && bend <= 100;
        }
        handles.input[i] = input; handles.output[i] = output; handles.bend[i] = static_cast<int8_t>(bend);
      }
      valid = valid && !strtok_r(nullptr, " \t", &saveptr) && ThresholdStrike::stagePressureHandles(handles);
    } else {
      valid = !strtok_r(nullptr, " \t", &saveptr) && ThresholdStrike::commitPressureCurve();
    }
    if (!valid) { out.println("error,pressure_curve_points"); return; }
    out.print("velocity,"); out.println(subcommand);
    return;
  }
  if (strcmp(subcommand, "pressure_config") == 0) {
    HallPressureMode mode;
    uint32_t start;
    const char* mode_text = strtok_r(nullptr, " \t", &saveptr);
    if (!mode_text || !parsePressureMode(mode_text, mode) ||
        !parseUnsigned(strtok_r(nullptr, " \t", &saveptr), 65534, start)) { out.println("error,pressure_config"); return; }
    auto config = ThresholdStrike::config();
    config.pressure_mode = mode;
    config.pressure_start_travel16 = start;
    const char* end_text = strtok_r(nullptr, " \t", &saveptr);
    if (end_text) {
      uint32_t full_end, damper_end;
      if (!parseUnsigned(end_text, 65535, full_end) || !full_end ||
          !parseUnsigned(strtok_r(nullptr, " \t", &saveptr), 65535, damper_end) || damper_end == 0 ||
          strtok_r(nullptr, " \t", &saveptr)) { out.println("error,pressure_endpoints"); return; }
      config.pressure_full_end16 = full_end;
      config.pressure_damper_end16 = damper_end;
    }
    if (config.pressure_damper_end16 == 0) { out.println("error,pressure_endpoints"); return; }
    ThresholdStrike::configure(config);
    out.println("velocity,pressure_config");
    return;
  }
  // Developer tuning of the fixed sensor smoothing: live, not saved, and reset
  // to kHallPressureSmoothingUs / kHallPressureThreshold16 at restart.
  if (strcmp(subcommand, "pressure_smoothing") == 0) {
    // An optional third value is the landing window in ms (0 = off).
    uint32_t time_us, threshold, landing_ms = 0;
    if (!parseUnsigned(strtok_r(nullptr, " \t", &saveptr), kHallPressureSmoothingMaxUs, time_us) ||
        !parseUnsigned(strtok_r(nullptr, " \t", &saveptr), kHallPressureThresholdMax16, threshold)) { out.println("error,pressure_smoothing"); return; }
    const char* landing = strtok_r(nullptr, " \t", &saveptr);
    if (landing && (!parseUnsigned(landing, kHallPressureLandingMaxFrames * kHallNominalFramePeriodUs / 1000u, landing_ms) ||
        strtok_r(nullptr, " \t", &saveptr))) { out.println("error,pressure_smoothing"); return; }
    if (landing) g_pressure_landing_frames = static_cast<uint8_t>((landing_ms * 1000u + kHallNominalFramePeriodUs / 2u) / kHallNominalFramePeriodUs);
    HallPressureSmoothing smoothing;
    smoothing.alpha_q16 = hallPressureSmoothingAlpha(time_us);
    smoothing.threshold16 = static_cast<uint16_t>(threshold);
    smoothing.landing_frames = g_pressure_landing_frames;
    HallScannerRuntime::setPressureSmoothing(smoothing);
    g_pressure_smoothing_us = time_us; g_pressure_threshold16 = smoothing.threshold16;
    out.print("velocity,pressure_smoothing,"); out.print(time_us);
    out.print(","); out.print(threshold);
    out.print(",landing_frames="); out.print(g_pressure_landing_frames);
    out.print(",alpha_q16="); out.println(smoothing.alpha_q16);
    return;
  }
  // Every frame of one key's pressure path, for measuring sensor noise. Serial
  // prints ptrace,frame,key,raw,input,smoothed,sent (linear input/smoothed,
  // curved sent); an open calibration lab sends it in its live replies instead.
  if (strcmp(subcommand, "pressure_trace") == 0) {
    const char* key = strtok_r(nullptr, " \t", &saveptr);
    uint32_t id;
    if (key && !strcmp(key, "off")) HallScannerRuntime::watchPressure(-1);
    else if (parseUnsigned(key, kMainKeyCount-1, id)) {
      if (!HallScannerRuntime::watchPressure(static_cast<int16_t>(id))) { out.println("error,pressure_trace_memory"); return; }
    }
    else { out.println("error,pressure_trace_key"); return; }
    out.println("velocity,pressure_trace");
    return;
  }
  if (strcmp(subcommand, "pressure_watch") == 0) {
    const char* key = strtok_r(nullptr, " \t", &saveptr);
    uint32_t id;
    if (key && !strcmp(key, "off")) g_pressure_watch_key = -1;
    else if (parseUnsigned(key, kMainKeyCount-1, id)) g_pressure_watch_key = id;
    else { out.println("error,pressure_watch_key"); return; }
    g_pressure_watch_frame = 0;
    out.println("velocity,pressure_watch");
    return;
  }

  if (strcmp(subcommand, "curve_speed_xy") == 0) {
    const char* kind = strtok_r(nullptr, " \t", &saveptr);
    uint32_t count = 0;
    HallResponseCurve curve;
    bool valid = kind && (!strcmp(kind, "on") || !strcmp(kind, "off")) &&
                 parseUnsigned(strtok_r(nullptr, " \t", &saveptr), 8, count) && count >= 4;
    curve.count = count;
    for (uint8_t i = 0; valid && i < count; ++i) {
      uint32_t velocity = 0;
      valid = parseUnsigned(strtok_r(nullptr, " \t", &saveptr), kHallCurveMaxSpeed, curve.speed_um_s[i]) &&
              parseUnsigned(strtok_r(nullptr, " \t", &saveptr), 127, velocity);
      curve.velocity[i] = velocity;
    }
    if (strtok_r(nullptr, " \t", &saveptr)) valid = false;
    out.println(valid && ThresholdStrike::setResponseCurve(!strcmp(kind, "off"), curve)
                   ? "velocity,curve_speed_xy" : "error,velocity_curve_points");
    return;
  }

  // A curve longer than one command line: begin, add points, then commit.
  if (!strcmp(subcommand, "curve_begin") || !strcmp(subcommand, "curve_add") ||
      !strcmp(subcommand, "curve_handles") || !strcmp(subcommand, "curve_commit")) {
    const char* kind = strtok_r(nullptr, " \t", &saveptr);
    if (!kind || (strcmp(kind, "on") && strcmp(kind, "off"))) { out.println("error,velocity_curve_kind"); return; }
    const bool off = !strcmp(kind, "off");
    bool valid = true;
    if (!strcmp(subcommand, "curve_begin")) {
      uint32_t count = 0;
      valid = parseUnsigned(strtok_r(nullptr, " \t", &saveptr), kHallResponseCurvePointMax, count) &&
              !strtok_r(nullptr, " \t", &saveptr) && ThresholdStrike::beginResponseCurve(off, count);
    } else if (!strcmp(subcommand, "curve_add")) {
      uint8_t added = 0;
      for (const char* word; valid && (word = strtok_r(nullptr, " \t", &saveptr)); ++added) {
        uint32_t speed = 0, velocity = 0;
        valid = added < 8 && parseUnsigned(word, kHallCurveMaxSpeed, speed) &&
                parseUnsigned(strtok_r(nullptr, " \t", &saveptr), 127, velocity) &&
                ThresholdStrike::addResponsePoint(off, speed, velocity);
      }
      valid = valid && added;
      if (!valid) ThresholdStrike::beginResponseCurve(off, 0);  // Drop the partial curve.
    } else if (!strcmp(subcommand, "curve_handles")) {
      static ThresholdStrike::ResponseHandles handles;
      handles = {};
      uint32_t count = 0;
      valid = parseUnsigned(strtok_r(nullptr, " \t", &saveptr), ThresholdStrike::kResponseHandleMax, count);
      handles.count = count;
      for (uint8_t i = 0; valid && i < count; ++i) {
        uint32_t velocity = 0; int32_t bend = 0;
        const char* bendText = nullptr;
        valid = parseUnsigned(strtok_r(nullptr, " \t", &saveptr), kHallCurveMaxSpeed, handles.speed_um_s[i]) &&
                parseUnsigned(strtok_r(nullptr, " \t", &saveptr), 127, velocity) &&
                (bendText = strtok_r(nullptr, " \t", &saveptr)) != nullptr;
        if (valid) {
          char* end = nullptr; bend = strtol(bendText, &end, 10);
          valid = end && !*end && end != bendText && bend >= -100 && bend <= 100;
        }
        handles.velocity[i] = velocity; handles.bend[i] = static_cast<int8_t>(bend);
      }
      valid = valid && !strtok_r(nullptr, " \t", &saveptr) && ThresholdStrike::stageResponseHandles(off, handles);
    } else {
      valid = !strtok_r(nullptr, " \t", &saveptr) && ThresholdStrike::commitResponseCurve(off);
    }
    if (!valid) { out.println("error,velocity_curve_points"); return; }
    out.print("velocity,"); out.println(subcommand);
    return;
  }

  if (strcmp(subcommand, "use") == 0) {
    const char* kind = strtok_r(nullptr, " \t", &saveptr);
    if (!kind || (strcmp(kind, "sound") && strcmp(kind, "threshold") && strcmp(kind, "fixed")) || strtok_r(nullptr, " \t", &saveptr)) {
      out.println("error,velocity_use"); return;
    }
    // The player's choice, kept with their other preferences.
    const uint8_t choice = !strcmp(kind, "sound") ? ThresholdStrike::kEachSound
                         : uint8_t(!strcmp(kind, "fixed") ? VelocityEngine::Fixed : VelocityEngine::Threshold);
    ThresholdStrike::cancelManualCalibration();
    ThresholdStrike::choosePlayerEngine(choice);
    UserSettings::set(&UserSettings::Values::engine, choice);
    // Asked for in Sync, whose calibration page holds the background write back
    // for as long as it is open: written now. If something else is in the way,
    // the change stays pending for the board's own quiet write.
    PowerControl::saveLabChoice();
    out.println("velocity,use");
    return;
  }
  if (strcmp(subcommand, "defaults") == 0) {
    const char* kind = strtok_r(nullptr, " \t", &saveptr);
    if (!kind || (strcmp(kind, "threshold") && strcmp(kind, "fixed")) || strtok_r(nullptr, " \t", &saveptr)) {
      out.println("error,velocity_defaults"); return;
    }
    ThresholdStrike::cancelManualCalibration();
    ThresholdStrike::restoreDefaults(strcmp(kind, "fixed") ? VelocityEngine::Threshold : VelocityEngine::Fixed);
    out.println("velocity,defaults");
    return;
  }

  if (strcmp(subcommand, "curve_speed") == 0) {
    uint32_t count = 0;
    uint32_t points[8] = {};
    bool valid = parseUnsigned(strtok_r(nullptr, " \t", &saveptr), 8, count) && count >= 4;
    for (uint8_t i = 0; valid && i < count; ++i) {
      valid = parseUnsigned(strtok_r(nullptr, " \t", &saveptr), kHallCurveMaxSpeed, points[i]);
    }
    if (strtok_r(nullptr, " \t", &saveptr)) valid = false;
    out.println(valid && ThresholdStrike::setManualCurve(count, points)
                     ? "velocity,curve_speed" : "error,velocity_curve_points");
    return;
  }

  if (strcmp(subcommand, "thresholds") == 0) {
    uint32_t low = 0, high = 0, release = 0;
    const bool low_ok = parseUnsigned(strtok_r(nullptr, " \t", &saveptr), 65534, low);
    const bool high_ok = parseUnsigned(strtok_r(nullptr, " \t", &saveptr), 65535, high);
    const bool release_ok = parseUnsigned(strtok_r(nullptr, " \t", &saveptr), 65533, release);
    if (!low_ok || !high_ok || !release_ok || release >= low || low >= high) {
      out.println("error,velocity_threshold_order"); return;
    }
    auto config = ThresholdStrike::config();
    config.low_travel16 = low; config.high_travel16 = high; config.release_travel16 = release;
    ThresholdStrike::configure(config);
    out.println("velocity,thresholds");
    return;
  }

  if (strcmp(subcommand, "reset") == 0) {
    ThresholdStrike::reset();
    out.print(command_name);
    out.println(",reset");
    return;
  }

  if (strcmp(subcommand, "mode") == 0) {
    char* value = strtok_r(nullptr, " \t", &saveptr);
    if (!value) {
      out.println("error,velocity_mode_missing");
      return;
    }
    if (strcmp(value, "manual") == 0) {
      ThresholdStrike::setCurveMode(ThresholdStrike::CurveMode::Manual);
      ThresholdStrike::printStatus(out);
      return;
    }
    if (strcmp(value, "param") == 0 || strcmp(value, "parametric") == 0) {
      ThresholdStrike::setCurveMode(ThresholdStrike::CurveMode::Parametric);
      ThresholdStrike::printStatus(out);
      return;
    }
    out.println("error,velocity_mode_unknown");
    return;
  }

  if (strcmp(subcommand, "pressure") == 0) {
    char* value = strtok_r(nullptr, " \t", &saveptr);
    if (!value) {
      out.println("error,velocity_pressure_missing");
      return;
    }
    HallPressureMode mode = HallPressureMode::Off;
    if (!parsePressureMode(value, mode)) {
      out.println("error,velocity_pressure_unknown");
      return;
    }
    ThresholdStrike::Config config = ThresholdStrike::config();
    config.pressure_mode = mode;
    ThresholdStrike::configure(config);
    ThresholdStrike::printStatus(out);
    return;
  }

  if (strcmp(subcommand, "cal") == 0) {
    char* action = strtok_r(nullptr, " \t", &saveptr);
    if (!action || strcmp(action, "start") == 0) {
      ThresholdStrike::startManualCalibration();
      return;
    }
    if (strcmp(action, "cancel") == 0 || strcmp(action, "stop") == 0) {
      ThresholdStrike::cancelManualCalibration();
      return;
    }
    out.println("error,velocity_cal_command_unknown");
    return;
  }

  if (strcmp(subcommand, "points") == 0) {
    char* value = strtok_r(nullptr, " \t", &saveptr);
    if (!value) {
      out.println("error,velocity_points_missing");
      return;
    }
    ThresholdStrike::setManualPointCount(static_cast<uint8_t>(strtoul(value, nullptr, 10)));
    ThresholdStrike::printStatus(out);
    return;
  }

  if (strcmp(subcommand, "samples") == 0) {
    char* value = strtok_r(nullptr, " \t", &saveptr);
    if (!value) {
      out.println("error,velocity_samples_missing");
      return;
    }
    ThresholdStrike::setManualSamplesPerPoint(static_cast<uint8_t>(strtoul(value, nullptr, 10)));
    ThresholdStrike::printStatus(out);
    return;
  }

  if (strcmp(subcommand, "point") == 0) {
    char* index_text = strtok_r(nullptr, " \t", &saveptr);
    char* speed_text = strtok_r(nullptr, " \t", &saveptr);
    if (!index_text || !speed_text) {
      out.println("error,velocity_point_args");
      return;
    }
    const uint8_t index = static_cast<uint8_t>(strtoul(index_text, nullptr, 10));
    if (index == 0) {
      out.println("error,velocity_point_index");
      return;
    }
    ThresholdStrike::setManualPointSpeed(static_cast<uint8_t>(index - 1u), strtoul(speed_text, nullptr, 10));
    ThresholdStrike::printStatus(out);
    return;
  }

  if (strcmp(subcommand, "profile") == 0) {
    char* value = strtok_r(nullptr, " \t", &saveptr);
    if (!value) {
      out.println("error,velocity_profile_missing");
      return;
    }
    const uint8_t profile = static_cast<uint8_t>(strtoul(value, nullptr, 10));
    if (profile == 0 || profile > ThresholdStrike::kVelocityProfileCount) {
      out.println("error,velocity_profile_range");
      return;
    }
    ThresholdStrike::setActiveProfile(static_cast<uint8_t>(profile - 1u));
    ThresholdStrike::printStatus(out);
    return;
  }

  if (strcmp(subcommand, "save") == 0) {
    char* profile_text = strtok_r(nullptr, " \t", &saveptr);
    uint8_t profile = ThresholdStrike::activeProfile();
    if (profile_text) {
      const uint8_t parsed = static_cast<uint8_t>(strtoul(profile_text, nullptr, 10));
      if (parsed == 0 || parsed > ThresholdStrike::kVelocityProfileCount) {
        out.println("error,velocity_profile_range");
        return;
      }
      profile = static_cast<uint8_t>(parsed - 1u);
    }
    out.println(ThresholdStrike::saveProfile(profile) ? "velocity,save" : "velocity,save_failed");
    return;
  }

  if (strcmp(subcommand, "load") == 0) {
    char* profile_text = strtok_r(nullptr, " \t", &saveptr);
    uint8_t profile = ThresholdStrike::activeProfile();
    if (profile_text) {
      const uint8_t parsed = static_cast<uint8_t>(strtoul(profile_text, nullptr, 10));
      if (parsed == 0 || parsed > ThresholdStrike::kVelocityProfileCount) {
        out.println("error,velocity_profile_range");
        return;
      }
      profile = static_cast<uint8_t>(parsed - 1u);
    }
    out.println(ThresholdStrike::loadProfile(profile) ? "velocity,load" : "velocity,load_failed");
    return;
  }

  if (strcmp(subcommand, "erase") == 0) {
    char* profile_text = strtok_r(nullptr, " \t", &saveptr);
    uint8_t profile = ThresholdStrike::activeProfile();
    if (profile_text) {
      const uint8_t parsed = static_cast<uint8_t>(strtoul(profile_text, nullptr, 10));
      if (parsed == 0 || parsed > ThresholdStrike::kVelocityProfileCount) {
        out.println("error,velocity_profile_range");
        return;
      }
      profile = static_cast<uint8_t>(parsed - 1u);
    }
    out.println(ThresholdStrike::eraseProfile(profile) ? "velocity,erase" : "velocity,erase_failed");
    return;
  }

  out.print("error,");
  out.print(command_name);
  out.println("_command_unknown");
}

void printJackTest() {
  const auto s=MidiJackTest::status();
  Serial.print("midi_jack,listening=");Serial.print(s.listening);
  Serial.print(",queued=");Serial.print(s.queued);Serial.print(",sent=");Serial.print(s.sent);
  Serial.print(",bytes=");Serial.print(s.checker.bytes);Serial.print(",messages=");Serial.print(s.checker.messages);
  Serial.print(",matched=");Serial.print(s.checker.matched);Serial.print(",sequence_errors=");Serial.print(s.checker.sequenceErrors);
  Serial.print(",stray=");Serial.print(s.checker.stray);Serial.print(",uart_errors=");Serial.print(s.uartErrors);
  Serial.print(",dropped=");Serial.println(s.dropped);
}

void dispatchMidiCommand(char* subcommand, char*& saveptr) {
  if (subcommand && strcmp(subcommand, "jacktest") == 0) {
    const char* action=strtok_r(nullptr," \t",&saveptr);
    if(action&&!strcmp(action,"send")){
      uint32_t count=256;const char* n=strtok_r(nullptr," \t",&saveptr);
      if(n&&!parseUnsigned(n,MidiJackTest::kMaxMessages,count)){Serial.println("error,midi_jacktest_count");return;}
      MidiJackTest::send(count);
    }else if(action&&!strcmp(action,"listen"))MidiJackTest::listen();
    else if(action&&!strcmp(action,"stop"))MidiJackTest::stop();
    else if(action&&strcmp(action,"status")){Serial.println("error,midi_jacktest_unknown");return;}
    printJackTest();
    return;
  }
  if (subcommand && strcmp(subcommand, "in") == 0) { MidiIn::printStatus(Serial); return; }
  if (!subcommand || strcmp(subcommand, "status") == 0) {
    MidiOutput::printStatus(Serial);
    const auto input=Joystick::inputStats();
    Serial.print("joystick,samples=");Serial.print(input.samples);
    Serial.print(",last_gap_ms=");Serial.print(input.lastGapMs);
    Serial.print(",max_gap_ms=");Serial.println(input.maxGapMs);
    return;
  }

  if (strcmp(subcommand, "panic") == 0) {
    MidiOutput::panic();
    Serial.println("midi,panic");
    return;
  }

  if (strcmp(subcommand, "on") == 0) {
    // Both outputs, until the next start; the saved switches are the menu's.
    MidiOutput::setUsb(true);
    MidiOutput::setTrs(true);
    MidiOutput::setEnabled(true);
    MidiOutput::printStatus(Serial);
    return;
  }

  if (strcmp(subcommand, "off") == 0) {
    MidiOutput::setUsb(false);
    MidiOutput::setTrs(false);
    MidiOutput::printStatus(Serial);
    return;
  }

  Serial.println("error,midi_command_unknown");
}

void dispatchLedCommand(char* subcommand, char*& saveptr, Stream& out = Serial) {
  if (!subcommand || strcmp(subcommand, "status") == 0) {
    LedDiagnostics::printStatus(out);
    return;
  }

  if (strcmp(subcommand, "animation") == 0) {
    const char* value=strtok_r(nullptr," ",&saveptr);
    if(!value){out.println("error,led_animation_missing");return;}
    if(!strcmp(value,"bench")){out.println(LedDiagnostics::startAnimationBench()?"led,animation_bench=started":"error,led_animation_bench_busy");return;}
    const int mode=!strcmp(value,"off")?0:!strcmp(value,"glow")?1:!strcmp(value,"splash")?2:-1;
    if(mode<0){out.println("error,led_animation_unknown");return;}
    LedDiagnostics::setAnimation(static_cast<LedAnimation::Mode>(mode));
    LedDiagnostics::printStatus(out);return;
  }

  if (strcmp(subcommand, "report") == 0) {
    LedDiagnostics::printReport(out);
    return;
  }

  if (strcmp(subcommand, "baseline") == 0) {
    out.println(LedDiagnostics::captureBaseline() ? "led,baseline" : "led,baseline_failed");
    LedDiagnostics::printReport(out);
    return;
  }

  if (strcmp(subcommand, "reset") == 0) {
    LedDiagnostics::resetStats();
    out.println("led,reset");
    return;
  }

  if (strcmp(subcommand, "ramp") == 0) {
    char* action = strtok_r(nullptr, " \t", &saveptr);
    if (action && strcmp(action, "stop") == 0) LedDiagnostics::stopRamp();
    else if (action && strcmp(action, "status") == 0) {}
    else if (action && strcmp(action, "start") == 0) {
      uint32_t maximum = 0, seconds = 0;
      if (!parseUnsigned(strtok_r(nullptr, " \t", &saveptr), 255, maximum) ||
          !parseUnsigned(strtok_r(nullptr, " \t", &saveptr), 300, seconds) ||
          strtok_r(nullptr, " \t", &saveptr) || !LedDiagnostics::startRamp(maximum, seconds * 1000u)) {
        out.println("error,ramp_range_max_1_255_seconds_10_300"); return;
      }
    } else { out.println("error,ramp_command"); return; }
    LedDiagnostics::printRamp(out);
    return;
  }

  if (strcmp(subcommand, "lease") == 0) {
    uint32_t ms = 0;
    if (!parseUnsigned(strtok_r(nullptr, " \t", &saveptr), 10000, ms)) {
      out.println("error,led_lease_range"); return;
    }
    LedDiagnostics::setPowerLeaseMs(ms);
    out.println("led,lease");
    return;
  }

  if (strcmp(subcommand, "power") == 0) {
    char* value = strtok_r(nullptr, " \t", &saveptr);
    if (!value) {
      out.println("error,led_power_missing");
      return;
    }
    if (strcmp(value, "on") == 0 || strcmp(value, "1") == 0) {
      LedDiagnostics::setPowerEnabled(true);
      LedDiagnostics::printStatus(out);
      return;
    }
    if (strcmp(value, "off") == 0 || strcmp(value, "0") == 0) {
      LedDiagnostics::setPowerEnabled(false);
      LedDiagnostics::printStatus(out);
      return;
    }
    out.println("error,led_power_unknown");
    return;
  }

  if (strcmp(subcommand, "brightness") == 0 || strcmp(subcommand, "bright") == 0) {
    char* value = strtok_r(nullptr, " \t", &saveptr);
    if (!value) {
      out.println("error,led_brightness_missing");
      return;
    }
    uint32_t brightness = strtoul(value, nullptr, 10);
    if (brightness > 255u) {
      brightness = 255u;
    }
    LedDiagnostics::setBrightness(static_cast<uint8_t>(brightness));
    LedDiagnostics::printStatus(out);
    return;
  }

  if (strcmp(subcommand, "pattern") == 0 || strcmp(subcommand, "mode") == 0) {
    char* value = strtok_r(nullptr, " \t", &saveptr);
    LedDiagnostics::Pattern pattern = LedDiagnostics::Pattern::Off;
    if (!LedDiagnostics::parsePattern(value, pattern)) {
      out.println("error,led_pattern_unknown");
      return;
    }
    LedDiagnostics::setPattern(pattern);
    LedDiagnostics::printStatus(out);
    return;
  }

  out.println("error,led_command_unknown");
}

bool parseUnsigned(const char* text, uint32_t maximum, uint32_t& out) {
  if (!text || !*text) return false;
  for (const char* p = text; *p; ++p) if (*p < '0' || *p > '9') return false;
  char* end = nullptr;
  unsigned long parsed = strtoul(text, &end, 10);
  if (*end || parsed > maximum) return false;
  out = parsed;
  return true;
}

void printCaptureConfig(Stream& out) {
    const auto config = ThresholdStrike::config();
    const auto manual = ThresholdStrike::manualCurve();
    char line[192];
    snprintf(line, sizeof(line), "tr,c,%u,%u,%u", config.low_travel16, config.high_travel16, config.release_travel16);
    out.println(line);
    snprintf(line, sizeof(line), "tr,p,%lu,%lu,%u,%u,%u,%u,%u", static_cast<unsigned long>(config.hard_speed_um_s),
             static_cast<unsigned long>(config.soft_speed_um_s), config.curve, static_cast<unsigned>(config.curve_mode),
             config.min_velocity, config.max_velocity, manual.point_count);
    out.println(line);
    for (uint8_t i = 0; i < manual.point_count; ++i) {
      snprintf(line, sizeof(line), "tr,v,%u,%lu", i, static_cast<unsigned long>(manual.point_speed_um_s[i]));
      out.println(line);
    }
    out.println("tr,cap,curve_speed,curve_dense,engine_settings,pressure_dense,release_velocity,pressure_watch,pressure_ends,pressure_curve,engines,raw_damper,cal_peaks,cal_live,cal_peak_edit,cal_keys,pressure_smoothing");
    snprintf(line, sizeof(line), "tr,pressure,%u,%u,%u,%u", static_cast<unsigned>(config.pressure_mode), config.pressure_start_travel16, config.pressure_full_end16, config.pressure_damper_end16);
    out.println(line);
    // The engine in use's pressure curve, and the points and bends it was drawn from.
    const auto& pressure = ThresholdStrike::pressureCurve();
    snprintf(line, sizeof(line), "tr,pressure_curve,%u", pressure.count);
    out.println(line);
    for (uint8_t i = 0; i < pressure.count; ++i) {
      snprintf(line, sizeof(line), "tr,pxy,%u,%u,%u", i, pressure.input[i], pressure.output[i]);
      out.println(line);
    }
    const auto& pressure_handles = ThresholdStrike::pressureHandles();
    for (uint8_t i = 0; i < pressure_handles.count; ++i) {
      snprintf(line, sizeof(line), "tr,phandle,%u,%u,%u,%d", i, pressure_handles.input[i], pressure_handles.output[i], pressure_handles.bend[i]);
      out.println(line);
    }
    snprintf(line, sizeof(line), "tr,pressure_smoothing,%lu,%u,%lu,%lu", static_cast<unsigned long>(g_pressure_smoothing_us), g_pressure_threshold16,
             static_cast<unsigned long>(kHallNominalFramePeriodUs), 8000ul);
    out.println(line);
    // Who chooses the engine: 255 each sound, else the engine every sound plays; then the sound's.
    const auto& choice = ThresholdStrike::engineChoice();
    snprintf(line, sizeof(line), "tr,engine_choice,%u,%u", choice.player, static_cast<unsigned>(choice.sound));
    out.println(line);
    const auto& e = config.engine;
    snprintf(line, sizeof(line), "tr,engine,%u,%u,%u,%u,%lu,%lu,%u,%u,%u,%u,%u,%lu",
      static_cast<unsigned>(e.kind),e.window,e.fixed_velocity,e.curve,
      static_cast<unsigned long>(e.soft_speed),static_cast<unsigned long>(e.hard_speed),
      e.soft_distance,e.hard_distance,e.soft_peak,e.hard_peak,e.gesture_drop,static_cast<unsigned long>(e.pulse_us));
    out.println(line);
    for (uint8_t off = 0; off < 2; ++off) {
      const auto& response = ThresholdStrike::responseCurve(off);
      snprintf(line, sizeof(line), "tr,curve,%s,%u", off ? "off" : "on", response.count);
      out.println(line);
      for (uint8_t i = 0; i < response.count; ++i) {
        snprintf(line, sizeof(line), "tr,xy,%s,%u,%lu,%u", off ? "off" : "on", i,
                 static_cast<unsigned long>(response.speed_um_s[i]), response.velocity[i]);
        out.println(line);
      }
      // The points and bends it was drawn from; none when only the board's own curve is known.
      const auto& handles = ThresholdStrike::responseHandles(off);
      for (uint8_t i = 0; i < handles.count; ++i) {
        snprintf(line, sizeof(line), "tr,handle,%s,%u,%lu,%u,%d", off ? "off" : "on", i,
                 static_cast<unsigned long>(handles.speed_um_s[i]), handles.velocity[i], handles.bend[i]);
        out.println(line);
      }
    }
    out.println("tr,config_end");
}

void dispatchCapture(char*& saveptr) {
  char* action = strtok_r(nullptr, " \t", &saveptr);
  if (action && strcmp(action, "config") == 0) {
    printCaptureConfig(Serial);
  } else {
    Serial.println("tr,error,command");
  }
}

void dispatchLedSample(char*& saveptr,Stream& out) {
  const char* level = strtok_r(nullptr," \t",&saveptr);
  if(level){
    uint32_t brightness,red,green,blue;
    if(!parseUnsigned(level,255,brightness)||
       !parseUnsigned(strtok_r(nullptr," \t",&saveptr),255,red)||
       !parseUnsigned(strtok_r(nullptr," \t",&saveptr),255,green)||
       !parseUnsigned(strtok_r(nullptr," \t",&saveptr),255,blue)){out.println("error,led_sample_arguments");return;}
    const char* mode=strtok_r(nullptr," \t",&saveptr);
    const bool whole=mode&&!strcmp(mode,"pwm-full");
    if((mode&&!whole&&strcmp(mode,"pwm"))||strtok_r(nullptr," \t",&saveptr)){
      out.println("error,led_sample_arguments");return;
    }
    // Only a PWM patch needs 1.5 A: it is sized to the source. Other fixtures run on any USB.
    if((mode&&!whole&&digitalRead(kPinUsbCurrentOut1))||Calibration::summary().active||DeviceCalibration::active()){
      out.println("error,led_sample_source_or_calibration_busy");return;
    }
    if(!LedDiagnostics::setPowerSample(brightness,red,green,blue,mode!=nullptr,whole)){
      out.println("error,led_sample_needs_usb_and_charger_off");return;
    }
  }
  LedDiagnostics::printPowerSample(out);
}

void dispatchOledSample(char*& saveptr,Stream& out) {
  const char* action = strtok_r(nullptr," \t",&saveptr);
  const char* mode = strtok_r(nullptr," \t",&saveptr);
  const char* level = strtok_r(nullptr," \t",&saveptr);
  constexpr const char* names[]={"normal","off","black","sparse","quarter","full","refresh"};
  if(!action||strcmp(action,"sample")||strtok_r(nullptr," \t",&saveptr)){
    out.println("error,oled_sample_arguments");return;
  }
  if(mode){
    unsigned i=0;
    while(i<sizeof(names)/sizeof(*names)&&strcmp(names[i],mode))++i;
    uint32_t contrast=0;
    if(i>=sizeof(names)/sizeof(*names)||(i<2?level!=nullptr:!parseUnsigned(level,255,contrast))){
      out.println("error,oled_sample_arguments");return;
    }
    MenuDisplay::setPowerSample(static_cast<MenuDisplay::PowerSample>(i),contrast);
  }
  const auto status=MenuDisplay::status();
  out.print("oled_sample,mode=");out.print(names[static_cast<unsigned>(MenuDisplay::powerSample())]);
  out.print(",settled=");out.print(MenuDisplay::powerSampleReady());
  out.print(",blanked=");out.print(status.blanked);
  out.print(",contrast=");out.print(status.contrast);
  out.print(",frames=");out.print(status.frames);
  out.print(",fault=");out.println(status.fault);
}

void dispatchAudioDiagnostic(const char* text,Stream& out) {
  text+=strspn(text," \t");
  char command[16]={},arg[16]={};
  if(sscanf(text,"%15s %15s",command,arg)==2&&!strcmp(command,"charge")&&strcmp(arg,"status"))
    PowerControl::manualChargeOverride();
  AudioUpdate::diagnostic(text,out);
}

void dispatchCharge(bool automatic,Stream& out) {
  if(automatic)PowerControl::startUsbCharging();
  else dispatchAudioDiagnostic("charge off",out);
  PowerControl::status(out);
}

void stopSynth(Stream& out) {
  SamplerLibrary::cancel();
  SynthOutput::cancelRecovery();
  SynthOutput::stop();
  out.println("synth,state=off");
}

void dispatchPowerLab(char* text,Stream& out) {
  if(!strcmp(text,"board status"))BoardBringup::printStatus(out);
  else if(!strcmp(text,"menu status"))DeviceMenu::printStatus(out);
  else if(!strcmp(text,"power"))PowerControl::status(out);
  else if(!strcmp(text,"power charge off")||!strcmp(text,"power charge auto"))dispatchCharge(!strcmp(text+13,"auto"),out);
  else if(!strcmp(text,"synth stop"))stopSynth(out);
  else if(!strcmp(text,"board dac-reset")||!strcmp(text,"board dac-release")){
    BoardBringup::setDacReleased(!strcmp(text+10,"release"));BoardBringup::printStatus(out);
  }else if(!strcmp(text,"led status")||!strcmp(text,"led power off")){
    if(!strcmp(text,"led power off"))LedDiagnostics::setPowerEnabled(false);
    LedDiagnostics::printStatus(out);
  }else if(!strcmp(text,"led lease 10000")||!strcmp(text,"led lease 0")){
    const bool renew=text[10]=='1';
    if(!renew&&LedDiagnostics::config().power_enabled){out.println("error,led_sample_stop_first");return;}
    LedDiagnostics::setPowerLeaseMs(renew?10000:0);out.println("led,lease");
  }else if(!strcmp(text,"led sample")||!strncmp(text,"led sample ",11)){
    char* args=text+10;dispatchLedSample(args,out);
  }else if(!strcmp(text,"oled sample")||!strncmp(text,"oled sample ",12)){
    char* args=text+5;dispatchOledSample(args,out);
  }else if(!strcmp(text,"audio tone status")||!strcmp(text,"audio engine stop")||
     !strcmp(text,"audio battery status")||!strcmp(text,"audio charge status")||
     !strcmp(text,"audio charge low")||!strcmp(text,"audio charge high")||
     !strcmp(text,"audio charge auto1500")||!strcmp(text,"audio charge auto3000")||
     !strncmp(text,"audio power-sample ",19)){
    dispatchAudioDiagnostic(text+6,out);
  }else out.println("error,lab_command");
}

class PowerLabOutput : public Stream {
 public:
  uint8_t bytes[PowerLabBridge::kReplyBytes];
  unsigned size=0;
  bool overflow=false;
  size_t write(uint8_t byte) override {
    if(size>=sizeof(bytes)){overflow=true;return 0;}
    bytes[size++]=byte;return 1;
  }
  int available() override {return 0;}
  int read() override {return -1;}
  int peek() override {return -1;}
  void flush() override {}
};
void servicePowerLab() {
  if(SynthOutput::active()||SynthOutput::pending()||AudioUpdate::storageBusy())return;
  char text[PowerLabBridge::kCommandBytes+1];
  const uint32_t ticket=Joystick::takePowerLabCommand(text);
  if(!ticket)return;
  static PowerLabOutput reply;
  reply.size=0;reply.overflow=false;
  dispatchPowerLab(text,reply);
  constexpr uint8_t tooLong[]="error,lab_reply_too_long\n";
  AudioUpdate::powerLabReply(ticket,reply.overflow?tooLong:reply.bytes,
                             reply.overflow?sizeof(tooLong)-1:reply.size);
}

// Unbounded recursion the optimizer cannot flatten.
__attribute__((noinline)) unsigned overrunStack(unsigned depth){
  volatile uint8_t fill[128];fill[depth%sizeof(fill)]=uint8_t(depth);
  return overrunStack(depth+1)+fill[depth%sizeof(fill)];
}

void dispatchCommand(char* line) {
  char* saveptr = nullptr;
  char* command = strtok_r(line, " \t", &saveptr);
  if (!command) {
    return;
  }
  if(!strcmp(command,"link")) {
    const char* value=strtok_r(nullptr," \t",&saveptr);
    if(value && !strcmp(value,"receiver"))BoardLink::setRole(BoardLink::Role::Receiver);
    else if(value && !strcmp(value,"peer"))BoardLink::setRole(BoardLink::Role::Peer);
    else if(value && !strcmp(value,"off"))BoardLink::setRole(BoardLink::Role::Off);
    BoardLink::printStatus(Serial);return;
  }
#ifdef HEXBOARD_TWO_BOARD_BENCH
  if (TwoBoardBench::command(command, saveptr)) return;
#endif

  if (!strcmp(command,"sketch")) {
    const char* action=strtok_r(nullptr," \t",&saveptr);uint32_t id=0;
    if(!action||!strcmp(action,"status"))Sketchbook::printStatus(Serial);
    else if(!strcmp(action,"list"))Sketchbook::printIdeas(Serial);
    else if(!strcmp(action,"demo")){Sketchbook::demo(millis());Serial.println("sketch,demo=1");}
    else if(!strcmp(action,"keep"))Serial.println(DeviceMenu::keepSketch()?"sketch,kept=1":"error,sketch_keep");
    else if(!strcmp(action,"stop")){Sketchbook::stop();Serial.println("sketch,stopped=1");}
    else if(!strcmp(action,"play")&&parseUnsigned(strtok_r(nullptr," \t",&saveptr),65535,id))Serial.println(Sketchbook::play(uint16_t(id),false)?"sketch,playing=1":"error,sketch_play");
    else if(!strcmp(action,"delete")&&parseUnsigned(strtok_r(nullptr," \t",&saveptr),65535,id)){
      // Bench: the same write as the menu's Delete, timed (held keys allowed).
      const uint32_t started=micros();const bool ok=Sketchbook::remove(uint16_t(id));const uint32_t us=micros()-started;
      if(ok){Serial.print("sketch,deleted=");Serial.print(id);Serial.print(",us=");Serial.println(us);}else Serial.println("error,sketch_delete");
    }
    else Serial.println("error,sketch_usage=status|list|demo|keep|play <id>|stop|delete <id>");
    return;
  }
  if (!strcmp(command,"menu")) {
    const char* action=strtok_r(nullptr," \t",&saveptr);
    if(action&&!strcmp(action,"synth")){if(!DeviceMenu::openSynth())Serial.println("error,menu_busy");}
    else if(action&&!strcmp(action,"sampler")){if(!DeviceMenu::openSampler())Serial.println("error,menu_busy");}
    else if(action&&!strcmp(action,"preset")){
      const char* operation=strtok_r(nullptr," \t",&saveptr);uint32_t slot=0;
      if(!operation||(strcmp(operation,"save")&&strcmp(operation,"load"))||!parseUnsigned(strtok_r(nullptr," \t",&saveptr),PresetCatalog::kCapacity,slot)||!slot||!DeviceMenu::requestPreset(slot-1,!strcmp(operation,"save")))Serial.println("error,preset_busy_invalid_or_overwrite");
    }
    else if(action&&!strcmp(action,"bench"))DeviceMenu::benchmark();
    else if(action&&!strcmp(action,"reset"))DeviceMenu::resetTiming();
    else if(action&&!strcmp(action,"edit")){if(!DeviceMenu::editSound())Serial.println("error,menu_edit_needs_lunawave_or_skybow");}
    else if(action&&!strcmp(action,"stick")){
      // Bench: hold the stick at X Y (+-2047 from centre, down and right positive), optionally pressed, for MS.
      const char* xs=strtok_r(nullptr," \t",&saveptr);const char* ys=strtok_r(nullptr," \t",&saveptr);const char* ps=strtok_r(nullptr," \t",&saveptr);const char* ms=strtok_r(nullptr," \t",&saveptr);
      if(!xs||!ys)Serial.println("error,menu_stick_usage=X Y [pressed 0|1] [ms]");
      else DeviceMenu::benchStick(atoi(xs),atoi(ys),ps&&atoi(ps)!=0,ms?uint32_t(atoi(ms)):200);
    }
    else if(action&&!strcmp(action,"key")){
      // Bench: strike a key the sound editor has borrowed (its key controls). Never plays a note.
      uint32_t key=0;
      if(!parseUnsigned(strtok_r(nullptr," \t",&saveptr),HexBoardHardware::kMainKeyCount-1,key)||!DeviceMenu::benchKey(key))Serial.println("error,menu_key_not_an_editor_control");
    }
    else if(action&&!strcmp(action,"browse")){
      const char* kind=strtok_r(nullptr," \t",&saveptr);uint32_t index=0;
      const unsigned category=kind&&!strcmp(kind,"layout")?1:kind&&!strcmp(kind,"tuning")?2:kind&&!strcmp(kind,"scale")?3:0;
      if(!category||!parseUnsigned(strtok_r(nullptr," \t",&saveptr),255,index)||!DeviceMenu::browseContent(category,index))Serial.println("error,menu_content_busy_or_invalid");
    }
    else if(action&&!strcmp(action,"calibrate")&&!DeviceMenu::calibrate())Serial.println("error,device_calibration_busy");
    else if(action&&!strcmp(action,"joystick")&&!DeviceMenu::calibrateJoystick())Serial.println("error,joystick_calibration_busy");
    else if(action&&!strcmp(action,"power")&&!DeviceMenu::openPower())Serial.println("error,menu_busy");
    else if(action&&!strcmp(action,"cancel"))DeviceMenu::cancelCalibration();
    DeviceMenu::printStatus(Serial);return;
  }

  if (!strcmp(command,"scheduler")) {
    char* action=strtok_r(nullptr," \t",&saveptr);
    if(action && !strcmp(action,"reset")) MainScheduler::reset();
    MainScheduler::printStatus(Serial);
    return;
  }

  // Bench check of the stack guard: overruns core 0's stack on purpose. The
  // board reboots and `scheduler` then reports scheduler_fault,kind=stack_overflow.
  if (!strcmp(command,"fault")) {
    const char* action=strtok_r(nullptr," \t",&saveptr);
    if(action&&!strcmp(action,"stack")){Serial.println("fault,stack_overrun_requested");Serial.flush();overrunStack(0);}
    else Serial.println("error,usage=fault stack");
    return;
  }

  // Dynamic JI bench: status, the switch, and keys pressed or released through
  // the normal key path (arpeggiator included).
  if(!strcmp(command,"ji")){
    const char* action=strtok_r(nullptr," \t",&saveptr);
    if(action&&(!strcmp(action,"on")||!strcmp(action,"off"))){
      UserSettings::set(&UserSettings::Values::dynamicJi, !strcmp(action,"on"));
      DynamicTuning::configure(UserSettings::get().dynamicJi);
    }else if(action&&(!strcmp(action,"press")||!strcmp(action,"release"))){
      const bool press=!strcmp(action,"press");
      for(const char* k=strtok_r(nullptr," \t",&saveptr);k;k=strtok_r(nullptr," \t",&saveptr)){
        const long key=strtol(k,nullptr,10);if(key<0||key>=long(kMainKeyCount)){Serial.println("error,ji_key");return;}
        HallVelocityEvent e;e.key_id=uint16_t(key);e.type=press?HallVelocityEventType::NoteOn:HallVelocityEventType::NoteOff;
        e.velocity=90;e.travel16=press?40000:0;e.high_t_us=time_us_32();MidiOutput::handleVelocityEvent(e);
      }
    }else if(action&&!strcmp(action,"ratios")){
      const char* limit=strtok_r(nullptr," \t",&saveptr);
      if(!limit||!DynamicTuning::chooseRatios(uint8_t(strtol(limit,nullptr,10)))){Serial.println("error,ji_ratios");return;}
    }else if(action&&!strcmp(action,"tune")){
      // The tuner alone, without sound: each MIDI note pressed in turn, and what its solve took.
      if(DynamicTuning::engine().count()){Serial.println("error,ji_notes_sounding");return;}
      Serial.print("ji_tune,solve_us=");unsigned n=0;
      for(const char* k=strtok_r(nullptr," \t",&saveptr);k&&n<DynamicJI::kMaxNotes;k=strtok_r(nullptr," \t",&saveptr),++n){
        DynamicTuning::press(n,0,MusicalSpi::logHzForMidi(strtod(k,nullptr)),millis());
        if(n)Serial.print('/');Serial.print(DynamicTuning::solveLastUs());
      }
      static DynamicTuning::View tuned;DynamicTuning::view(tuned);
      Serial.print(",reading=");Serial.print(tuned.label[0]?tuned.label:"-");Serial.print(",offsets_c100=");
      for(unsigned k=0;k<tuned.count;++k){if(k)Serial.print('/');Serial.print(tuned.centi[k]);}
      Serial.println();DynamicTuning::reset();return;
    }else if(action&&strcmp(action,"status")){Serial.println("error,usage=ji [on|off|status|ratios LIMIT|press KEY...|release KEY...|tune MIDI_NOTE...]");return;}
    DynamicTuning::View v;DynamicTuning::view(v);const auto& ji=DynamicTuning::settings();
    Serial.print("ji,enabled=");Serial.print(DynamicTuning::enabled());Serial.print(",ratios=");Serial.print(DynamicTuning::ratioName(DynamicTuning::ratios()));Serial.print(",own=");Serial.print(DynamicTuning::own());
    Serial.print(",movement=");Serial.print(ji.movement);Serial.print(",drift=");Serial.print(ji.drift);Serial.print(",purity=");Serial.print(ji.purity);Serial.print(",share_comma=");Serial.print(ji.shareComma);
    Serial.print(",glide_ms=");Serial.print(DynamicTuning::glideMs());Serial.print(",notes=");Serial.print(DynamicTuning::engine().count());
    Serial.print(",held=");Serial.print(v.count);Serial.print(",reading=");Serial.print(v.label[0]?v.label:"-");
    Serial.print(",offsets_c100=");for(unsigned k=0;k<v.count;++k){if(k)Serial.print('/');Serial.print(v.centi[k]);}
    Serial.print(",drift_c100=");Serial.print(v.drift);Serial.print(",retunes=");Serial.print(DynamicTuning::retunesSent());
    Serial.print(",solve_us=");Serial.print(DynamicTuning::solveLastUs());Serial.print(",solve_max_us=");Serial.println(DynamicTuning::solveMaxUs());
    return;
  }
  if(!strcmp(command,"metronome")){
    const char* action=strtok_r(nullptr," \t",&saveptr);auto c=Performance::metronome();
    if(action&&!strcmp(action,"on")){c.enabled=true;if(!SynthOutput::active()&&!SynthOutput::pending())SynthOutput::requestStart(SynthOutput::selectedInstrument());}
    else if(action&&!strcmp(action,"off"))c.enabled=false;
    else if(action&&strcmp(action,"status")){Serial.println("error,metronome_command");return;}
    Performance::configureMetronome(c);Serial.print("metronome,enabled=");Serial.print(c.enabled);Serial.print(",bpm10=");Serial.print(Performance::status().bpm10);Serial.print(",beats=");Serial.print(c.beats);Serial.print(",level=");Serial.println(c.level);return;
  }
  if (strcmp(command, "arp") == 0) {
    const char* action=strtok_r(nullptr," \t",&saveptr);
    if(action&&(!strcmp(action,"demo")||!strcmp(action,"demo8")||!strcmp(action,"on")||!strcmp(action,"off"))){
      auto config=Performance::config();config.values[Arpeggio::Enabled]=strcmp(action,"off")!=0;
      if(!strcmp(action,"demo")||!strcmp(action,"demo8")){config.values[Arpeggio::Latch]=1;}
      if(!Performance::configure(config)){Serial.println("error,arp_release_keys_or_finish_test");return;}
      if(!strcmp(action,"demo")||!strcmp(action,"demo8"))Performance::audition(!strcmp(action,"demo8")?2:1);
    }else if(action&&!strcmp(action,"clear"))Performance::clear();
    else if(action&&!strcmp(action,"timing-reset"))Performance::resetTimings();
    else if(action&&strcmp(action,"status")){Serial.println("error,arp_command");return;}
    const auto s=Performance::status();Serial.print("arp,enabled=");Serial.print(Performance::config().values[Arpeggio::Enabled]);Serial.print(",running=");Serial.print(s.running);Serial.print(",notes=");Serial.print(s.notes);Serial.print(",step=");Serial.print(s.step);Serial.print(",bpm10=");Serial.print(s.bpm10);Serial.print(",steps=");Serial.print(s.steps);Serial.print(",skipped=");Serial.print(s.skipped);Serial.print(",full=");Serial.print(s.full);const auto timing=Performance::timings();Serial.print(",engine_max_us=");Serial.print(timing.engine);Serial.print(",synth_on_max_us=");Serial.print(timing.synthOn);Serial.print(",midi_on_max_us=");Serial.print(timing.midiOn);Serial.print(",clock_max_us=");Serial.println(timing.clock);
    return;
  }
  if (strcmp(command, "synth") == 0) {
    char* action = strtok_r(nullptr, " \t", &saveptr);
    char* a = strtok_r(nullptr, " \t", &saveptr);
    char* b = strtok_r(nullptr, " \t", &saveptr);
    char* c = strtok_r(nullptr, " \t", &saveptr);
    if (strtok_r(nullptr, " \t", &saveptr)) { Serial.println("error,synth_extra_argument"); return; }
    if (action && !strcmp(action, "assets")) { SynthOutput::printAssetCache(Serial); return; }
    const auto parseFloat = [](const char* text, float low, float high, float& result) {
      if (!text || !*text) return false;
      char* end = nullptr; result = strtof(text, &end);
      return !*end && std::isfinite(result) && result >= low && result <= high;
    };
    uint32_t id = 0, source = 0; float value = 0;
    using Instrument = MusicalSpi::Instrument;
    if(action&&!strcmp(action,"bench-preset")){
      if(c||!parseUnsigned(a,PresetCatalog::kCapacity-1,id)||!parseUnsigned(b,2,source)||
         MidiOutput::anyHeld()||Performance::status().notes||Performance::metronome().enabled||
         !SynthOutput::requestPresetTiming(id,source))Serial.println("preset_timing,result=refused");
    }else if(action&&!strcmp(action,"bench-sampler-loading")){
      if(a||b||c)Serial.println("error,synth_expression_rate");else SynthOutput::benchmark(Serial,Instrument::Sampler,true,100,5,4);
    }else if(action&&(!strcmp(action,"bench-sampler-expression")||!strcmp(action,"bench-sampler-analog")||!strcmp(action,"bench-sampler-key-damping"))){
      uint32_t hz=100,voices=16,velocity=0;unsigned mode=0;bool valid=true;
      if(b){if(!strcmp(b,"piano"))mode=3;else if(!strcmp(b,"soft"))mode=4;else if(!strcmp(b,"mid"))mode=6;else if(!strcmp(b,"grand-pp"))mode=7;else if(!strcmp(b,"grand-p"))mode=8;else if(!strcmp(b,"grand-mf"))mode=9;else if(!strcmp(b,"grand-ff"))mode=10;else if(!strcmp(b,"chord"))mode=11;else if(!strcmp(b,"single"))mode=12;else if(!strcmp(b,"stereo"))mode=16;else if(!strcmp(b,"piano-steals"))mode=17;else if(!strncmp(b,"grand-",6)){mode=8;valid=parseUnsigned(b+6,127,velocity)&&velocity;}else valid=false;}
      if((c&&(!parseUnsigned(c,Sampler::kHeld,voices)||!voices))||!valid||(a&&(!parseUnsigned(a,200,hz)||(hz!=50&&hz!=100&&hz!=200))))Serial.println("error,synth_expression_rate");else SynthOutput::benchmark(Serial,Instrument::Sampler,true,hz,mode,voices,velocity,strcmp(action,"bench-sampler-expression")!=0,!strcmp(action,"bench-sampler-key-damping"));
    }else if (action && !strcmp(action, "bend")) {
      if (b || !parseFloat(a, -2, 2, value) || !SynthOutput::bend(value)) Serial.println("error,synth_bend");
      else SynthOutput::status(Serial);
    } else if(action&&!strcmp(action,"sampler-param")){
      if(c||!parseUnsigned(a,Sampler::kLastSamplerParameter,id)||!parseUnsigned(b,65535,source)||!SynthOutput::setSamplerParameter(id,source))Serial.println("error,sampler_parameter");else SynthOutput::status(Serial);
    } else if (action && !strcmp(action, "retune")) {
      if (!parseUnsigned(a, 132, id) || !parseUnsigned(b, 3, source) ||
          !parseFloat(c, 0.0000152587890625f, 65536, value) || !SynthOutput::retuneHz(id, source, value)) Serial.println("error,synth_retune");
      else SynthOutput::status(Serial);
    } else if (action && !strcmp(action, "param")) {
      if (c || !parseUnsigned(a, MusicalSpi::kPhysicalParameters - 1, id) || !parseUnsigned(b, 65535, source) ||
          !SynthOutput::setParameter(id, source)) Serial.println("error,synth_parameter");
      else SynthOutput::status(Serial);
    } else if (action && !strcmp(action, "route")) {
      if (!parseUnsigned(a, MusicalSpi::kPhysicalParameters - 1, id) || !parseUnsigned(b, 2, source) || !parseFloat(c, -1, 1, value) ||
          !SynthOutput::setRoute(id, source, int32_t(std::round(value * 65536)))) Serial.println("error,synth_route");
      else SynthOutput::status(Serial);
    } else if(action&&(!strcmp(action,"bench-expression")||!strcmp(action,"bench-wavetable-expression"))){
      uint32_t hz=50;
      if(c||(b&&strcmp(b,"mixed")&&strcmp(b,"low")&&strcmp(b,"high")&&strcmp(b,"crossover")&&strcmp(b,"bass-crossover")&&strcmp(b,"sub"))||(a&&(!parseUnsigned(a,200,hz)||(hz!=50&&hz!=100&&hz!=200))))Serial.println("error,synth_expression_rate");
      else SynthOutput::benchmark(Serial,!strcmp(action,"bench-wavetable-expression")?Instrument::Wavetable:Instrument::Physical,true,hz,b&&!strcmp(b,"low")?1:b&&!strcmp(b,"high")?2:b&&!strcmp(b,"crossover")?13:b&&!strcmp(b,"bass-crossover")?14:b&&!strcmp(b,"sub")?15:0);
    } else if (a) Serial.println("error,synth_extra_argument");
    else if (!action || strcmp(action, "status") == 0) SynthOutput::status(Serial);
    else if (strcmp(action, "recall") == 0 && !a) {
      if(SynthOutput::pending() || Calibration::summary().active){Serial.println("error,synth_recall_busy");return;}
      if(SynthOutput::restorePresetReference()){Serial.println("synth,startup_recall=library_queued");return;}
      SynthOutput::stop();
      auto config=ThresholdStrike::config();
      if(!SynthOutput::loadStartup(config)){Serial.println("error,synth_recall_no_valid_patch");return;}
      if(MidiOutput::anyHeld()||Performance::status().notes||Performance::status().running)DeviceMenu::deferPresetVelocity(config);else ThresholdStrike::useSoundEngine(config.engine.kind);
      Serial.println("synth,startup_recall=ok");
    }
    else if (strcmp(action, "start") == 0) SynthOutput::start(Serial, SynthOutput::selectedInstrument());
    else if(strcmp(action,"sampler")==0)SynthOutput::start(Serial,Instrument::Sampler);
    else if(strcmp(action,"wavetable")==0)SynthOutput::start(Serial,Instrument::Wavetable);
    else if (strcmp(action, "physical") == 0) SynthOutput::start(Serial, Instrument::Physical);
    else if (strcmp(action, "bench") == 0 || strcmp(action, "bench-physical") == 0) SynthOutput::benchmark(Serial, Instrument::Physical);
    else if (strcmp(action, "stop") == 0) stopSynth(Serial);
    else if (strcmp(action, "panic") == 0) SynthOutput::panic();
    else Serial.println("error,synth_command");
    return;
  }
  if (strcmp(command, "power") == 0) {
    char* action = strtok_r(nullptr, " \t", &saveptr);
    char* mode = strtok_r(nullptr, " \t", &saveptr);
    if (strtok_r(nullptr, " \t", &saveptr)) Serial.println("error,power_extra_argument");
    else if (!action && !mode) PowerControl::status(Serial);
    else if (action && !strcmp(action,"charge") && mode && (!strcmp(mode,"auto")||!strcmp(mode,"off"))) {
      dispatchCharge(!strcmp(mode,"auto"),Serial);
    } else if (action && strcmp(action, "sleep") == 0 && mode) {
      char* end = nullptr;
      const unsigned long minutes = strcmp(mode, "off") == 0 ? 0 : strtoul(mode, &end, 10);
      if ((end && (*end || end == mode)) || minutes > 255 || !PowerControl::setSleepMinutes(unsigned(minutes)))
        Serial.println("error,power_sleep_use_1_2_5_10_15_30_60_or_off");
      else PowerControl::status(Serial);
    } else if (action && (!strcmp(action, "limit") || !strcmp(action, "saver")) && mode) {
      const bool limit = !strcmp(action, "limit");
      char* end = nullptr;
      const unsigned long pct = !limit && !strcmp(mode, "off") ? 0 : strtoul(mode, &end, 10);
      const uint8_t* choices = limit ? BatteryPolicy::kChargeLimits : BatteryPolicy::kSaverLevels;
      const unsigned count = limit ? BatteryPolicy::kChargeLimitChoices : BatteryPolicy::kSaverChoices;
      unsigned choice = count;
      if (!end || (*end == 0 && end != mode)) for (unsigned i = 0; i < count; ++i) if (choices[i] == pct) choice = i;
      if (choice == count) Serial.println(limit ? "error,power_limit_use_80_85_90_95_or_100" : "error,power_saver_use_off_5_10_15_20_25_or_30");
      else {
        auto settings = PowerControl::settings();
        (limit ? settings.chargeLimit : settings.saver) = uint8_t(choice);
        PowerControl::setSettings(settings);
        PowerControl::status(Serial);
      }
    } else if (action && !strcmp(action, "save") && !mode) {
      if (SynthOutput::pending()) Serial.println("error,power_save_instrument_switching");
      else if (!PowerControl::saveSettings()) Serial.println("error,power_save_failed");
      else PowerControl::status(Serial);
    } else Serial.println("error,power_use_charge_sleep_limit_saver_or_save");
    return;
  }
  if(strcmp(command,"sampler")==0){
    char* action=strtok_r(nullptr," \t",&saveptr);char* a=strtok_r(nullptr," \t",&saveptr);char* b=strtok_r(nullptr," \t",&saveptr);
    uint32_t offset=0,checksum=0,received=0;uint8_t bytes[64];unsigned count=0,operation=0;
    if(action&&!strcmp(action,"status")&&!a&&!b){
      if(SynthOutput::active()||SynthOutput::pending()){
        const auto s=SynthOutput::samplerStatus();Serial.print("sampler_load,phase=");Serial.print(s.phase);Serial.print(",ready=");Serial.print(s.ready);Serial.print(",total=");Serial.print(s.total);Serial.print(",voices=");Serial.print(s.voices);Serial.print(",loaded_bytes=");Serial.print(s.loadedBytes);Serial.print(",total_bytes=");Serial.print(s.totalBytes);Serial.println(",cached=1");
      }else AudioUpdate::diagnostic("sampler status",Serial);
      return;
    }
    if(action&&!strcmp(action,"catalog-status")&&!a&&!b){const auto& c=SamplerLibrary::catalog();Serial.print("sampler_catalog,base=");Serial.print(c.base);Serial.print(",loaded=");Serial.print(c.loaded);Serial.print(",ready=");Serial.print(c.ready);Serial.print(",failed=");Serial.print(c.failed);Serial.print(",busy=");Serial.print(SamplerLibrary::busy());Serial.print(",notice=");Serial.println(SamplerLibrary::notice());return;}
    if(action&&!strcmp(action,"catalog")&&!b){uint32_t folder=0;if(a&&!parseUnsigned(a,31,folder)){Serial.println("error,sampler_folder");return;}const auto& cache=a?SamplerLibrary::catalog():SamplerLibrary::directory();if(cache.ready&&(!a||cache.base==folder*32)){for(unsigned row=0;row<cache.count();++row){Serial.print(a?"sampler_instrument,id=":"sampler_folder,id=");Serial.print(cache.source(row));Serial.print(",name=");Serial.println(cache.name(row));}}else if(!(a?SamplerLibrary::refreshFolder(folder):SamplerLibrary::refresh()))Serial.println("error,sampler_library_busy");else Serial.println("sampler,catalog=loading");return;}
    if(action&&!strcmp(action,"select")&&!b){uint32_t source;if(!parseUnsigned(a,SamplerLibrary::kCapacity+1,source)||!SamplerLibrary::select(source))Serial.println("error,sampler_instrument_unavailable");else Serial.println("sampler,selection=loading");return;}

    if(action&&!a&&!b&&(!strcmp(action,"piano")||!strcmp(action,"patch"))){
      if(SynthOutput::pending()||Calibration::summary().active||SamplerLibrary::busy()){Serial.println("error,sampler_busy");return;}
      SynthOutput::stop();const bool piano=!strcmp(action,"piano");
      if(!AudioUpdate::samplerSource(piano))Serial.println("error,sampler_instrument_unavailable");else Serial.println(piano?"sampler,source=kw_compact":"sampler,source=active_patch");return;
    }
    if(!action||SynthOutput::active()||SynthOutput::pending()||MidiOutput::anyHeld()||Calibration::summary().active||SamplerLibrary::busy()){Serial.println("error,sampler_stop_and_release_keys");return;}
    if(!strcmp(action,"settings")){
      uint8_t header[Sampler::kHeaderBytes];unsigned id=0,value=0;
      if(!AudioUpdate::samplerSettings(header)){Serial.println("error,sampler_settings_read");return;}
      if(a||b){uint32_t parsedId=0,parsedValue=0;if(!parseUnsigned(a,Sampler::kLastSamplerParameter,parsedId)||!parseUnsigned(b,65535,parsedValue)||strtok_r(nullptr," \t",&saveptr)||!Sampler::editHeaderSetting(header,parsedId,parsedValue)||!AudioUpdate::samplerSettings(header,true)){Serial.println("error,sampler_settings_write");return;}id=parsedId;value=parsedValue;}
      Serial.print("sampler_settings,header=");for(auto byte:header){if(byte<16)Serial.print('0');Serial.print(byte,HEX);}Serial.print(",id=");Serial.print(id);Serial.print(",value=");Serial.println(value);return;
    }
    if(!strcmp(action,"cache")&&!a&&!b){AudioUpdate::diagnostic("sampler cache",Serial);return;}
    if(!strcmp(action,"inspect")&&!a&&!b){char text[32];snprintf(text,sizeof(text),"sampler %s",action);AudioUpdate::diagnostic("engine stop",Serial);AudioUpdate::diagnostic(text,Serial);return;}
    if(!strcmp(action,"begin")){if(!parseUnsigned(a,0x40000000,offset)||!parseUnsigned(b,0xffffffffu,checksum)){Serial.println("error,sampler_size_crc");return;}operation=12;}
    else if(!strcmp(action,"data")){if(!parseUnsigned(a,0x40000000,offset)||!b||strlen(b)%2||strlen(b)>128){Serial.println("error,sampler_chunk");return;}count=strlen(b)/2;auto hex=[](char c)->int{return c>='0'&&c<='9'?c-'0':c>='a'&&c<='f'?c-'a'+10:c>='A'&&c<='F'?c-'A'+10:-1;};for(unsigned i=0;i<count;++i){const int high=hex(b[2*i]),low=hex(b[2*i+1]);if(high<0||low<0){Serial.println("error,sampler_hex");return;}bytes[i]=(high<<4)|low;}operation=13;}
    else if(!strcmp(action,"commit")&&!a&&!b)operation=14;
    else if(!strcmp(action,"abort")&&!a&&!b)operation=15;
    if(!operation||strtok_r(nullptr," \t",&saveptr)){Serial.println("error,sampler_command");return;}
    const bool ok=AudioUpdate::samplerAsset(operation,offset,checksum,bytes,count,received);Serial.print("sampler,transfer=");Serial.print(ok?"ok":"failed");Serial.print(",received=");Serial.println(received);return;
  }
  if(!strcmp(command,"assets")){
    char* action=strtok_r(nullptr," \t",&saveptr);char* medium=strtok_r(nullptr," \t",&saveptr);
    if(action&&!strcmp(action,"metrics")&&!medium){
      const auto serial=SerialAsset::metrics();const auto spi=AudioUpdate::bulkMetrics();const unsigned blocks=std::max<uint32_t>(1,spi.blocks);
      Serial.print("asset_metrics,blocks=");Serial.print(spi.blocks);Serial.print(",usb_receive_mean_us=");Serial.print(serial.blocks?uint32_t(serial.rxUs/serial.blocks):0);
      Serial.print(",process_mean_us=");Serial.print(serial.blocks?uint32_t(serial.processUs/serial.blocks):0);Serial.print(",process_max_us=");Serial.print(serial.maxProcessUs);
      Serial.print(",begin_mean_us=");Serial.print(uint32_t(spi.beginUs/blocks));Serial.print(",stage_mean_us=");Serial.print(uint32_t(spi.stageUs/blocks));
      Serial.print(",wire_mean_us=");Serial.print(uint32_t(spi.wireUs/blocks));Serial.print(",reply_mean_us=");Serial.println(uint32_t(spi.replyUs/blocks));return;
    }
    if(action&&!strcmp(action,"serial")){
      uint32_t token=0,kind=0;char* target=strtok_r(nullptr," \t",&saveptr);
      if(!parseUnsigned(medium,0xffffffffu,token)||!parseUnsigned(target,2,kind)||strtok_r(nullptr," \t",&saveptr)||!SerialAsset::begin(token,kind))Serial.println("error,bulk_unavailable");
      return;
    }
    if(!action||!medium||strtok_r(nullptr," \t",&saveptr)||(strcmp(action,"status")&&strcmp(action,"format"))||(strcmp(medium,"sd")&&strcmp(medium,"flash"))){Serial.println("error,assets_syntax");return;}
    const bool format=!strcmp(action,"format");const unsigned id=!strcmp(medium,"flash");uint32_t free=0,total=0;
    if((format&&!id)||!AudioUpdate::assetStorage(id,format,free,total)){Serial.println("error,assets_unavailable");return;}
    Serial.print("assets,medium=");Serial.print(medium);Serial.print(",free_bytes=");Serial.print(free);Serial.print(",total_bytes=");Serial.println(total);return;
  }
  if (strcmp(command, "audio") == 0) {
    dispatchAudioDiagnostic(saveptr,Serial);
    return;
  }
  if (strcmp(command, "updater") == 0) {
    char* action = strtok_r(nullptr, " \t", &saveptr);
    if (strtok_r(nullptr, " \t", &saveptr)) Serial.println("error,updater_extra_argument");
    else if (!action || strcmp(action, "status") == 0) AudioUpdate::status(Serial);
    else if (strcmp(action, "probe") == 0) AudioUpdate::probe(Serial);
    else if (strcmp(action, "swd") == 0) AudioSwd::probe(Serial);
    else if (strcmp(action, "diagnose") == 0) AudioSwd::diagnose(Serial);
    else if (strcmp(action, "install") == 0) AudioUpdate::install(Serial);
    else if (strcmp(action, "recover") == 0) AudioUpdate::install(Serial, false, true);
    else Serial.println("error,updater_command");
    return;
  }
  if (strcmp(command, "board") == 0) {
    char* action = strtok_r(nullptr, " \t", &saveptr);
    if (strtok_r(nullptr, " \t", &saveptr)) {
      Serial.println("error,board_extra_argument");
      return;
    }
    if (!action || strcmp(action, "status") == 0) BoardBringup::printStatus(Serial);
    else if (strcmp(action, "inputs") == 0) BoardBringup::printInputs(Serial);
    else if (strcmp(action, "accel") == 0) { BoardBringup::probeAccelerometer(Serial);Motion::status(Serial); }
    else if (strcmp(action,"motion")==0) Motion::status(Serial);
    else if (strcmp(action,"motion-zero")==0){Motion::zero();Motion::status(Serial);}
    else if (strcmp(action, "audio-reset") == 0) {
      BoardBringup::resetAudio();
      Serial.println("board,audio_reset=done,dac_released=0");
    } else if (strcmp(action, "dac-reset") == 0 || strcmp(action, "dac-release") == 0) {
      BoardBringup::setDacReleased(strcmp(action, "dac-release") == 0);
      BoardBringup::printStatus(Serial);
    } else if (strcmp(action, "power-off") == 0) {
      LedDiagnostics::setPowerEnabled(false);
      MidiOutput::setEnabled(false);
      BoardBringup::setDacReleased(false);
      Serial.println("board,power_hold=0,usb_power_remains_if_attached=1");
      Serial.flush();
      BoardBringup::setPowerHold(false);
    } else if (strcmp(action, "power-hold") == 0) {
      BoardBringup::setPowerHold(true);
      Serial.println("board,power_hold=1");
    } else Serial.println("error,board_unknown_action");
    return;
  }
  if (strcmp(command, "bootloader") == 0) {
    if (strtok_r(nullptr, " \t", &saveptr)) {
      Serial.println("error,bootloader_extra_argument");
      return;
    }
    MidiOutput::setEnabled(false);
    LedDiagnostics::setPowerEnabled(false);
    Serial.println("bootloader,rebooting_main");
    BoardBringup::rebootToBootloader();
  }

  if (strcmp(command, "capture") == 0) { dispatchCapture(saveptr); return; }

  if (strcmp(command, "help") == 0) {
    printHelp();
    return;
  }

  if (strcmp(command, "status") == 0) {
    printStatus();
    return;
  }

  if (strcmp(command, "mode") == 0) {
    char* value = strtok_r(nullptr, " \t", &saveptr);
    if (!value) {
      Serial.println("error,mode_missing");
      return;
    }
    bool ok = false;
    const StreamMode next = parseMode(value, ok);
    if (!ok) {
      Serial.println("error,mode_unknown");
      return;
    }
    g_mode = next;
    g_have_last_printed = false;
    printStatus();
    return;
  }

  if (strcmp(command, "rate") == 0) {
    char* value = strtok_r(nullptr, " \t", &saveptr);
    if (!value) {
      Serial.println("error,rate_missing");
      return;
    }
    const uint32_t next = static_cast<uint32_t>(strtoul(value, nullptr, 10));
    g_report_interval_ms = next < 10u ? 10u : next;
    printStatus();
    return;
  }

  if (strcmp(command, "threshold") == 0) {
    char* value = strtok_r(nullptr, " \t", &saveptr);
    if (!value) {
      Serial.println("error,threshold_missing");
      return;
    }
    g_change_threshold = static_cast<uint16_t>(strtoul(value, nullptr, 10));
    printStatus();
    return;
  }

  if (strcmp(command, "dump") == 0) {
    HallScanFrame frame;
    if (copyLatestFrameForCommand(frame)) {
      printFullFrame(frame);
    }
    return;
  }

  if (strcmp(command, "scan") == 0) {
    dispatchScanCommand(strtok_r(nullptr, " \t", &saveptr), saveptr);
    return;
  }

  if (strcmp(command, "velocity") == 0 || strcmp(command, "strike") == 0) {
    dispatchVelocityCommand(strtok_r(nullptr, " \t", &saveptr), command, saveptr);
    return;
  }

  if (strcmp(command, "midi") == 0) {
    char* subcommand=strtok_r(nullptr, " \t", &saveptr);
    dispatchMidiCommand(subcommand, saveptr);
    return;
  }

  if (strcmp(command, "web") == 0) {
    const char* action = strtok_r(nullptr, " \t", &saveptr);
    if (action && strcmp(action, "stop") == 0) WebControl::stop();
    else if(action&&!strcmp(action,"color")){
      const char* direction=strtok_r(nullptr," \t",&saveptr);
      if(!direction||(strcmp(direction,"next")&&strcmp(direction,"previous"))||!WebControl::adjustContentColorMode(!strcmp(direction,"next")?1:-1))Serial.println("error,content_color_busy_or_invalid");
    }else if(action&&!strcmp(action,"use")){
      const char* kind=strtok_r(nullptr," \t",&saveptr);uint32_t index=0;
      const unsigned category=kind&&!strcmp(kind,"layout")?1:kind&&!strcmp(kind,"tuning")?2:kind&&!strcmp(kind,"scale")?3:0;
      if(!category||!parseUnsigned(strtok_r(nullptr," \t",&saveptr),255,index)||index>=WebControl::contentCount(category)||!WebControl::selectContent(category,index))Serial.println("error,content_selection_busy_or_invalid");
    }else if(action&&!strcmp(action,"save")&&!WebControl::saveSettings())Serial.println("error,content_save_busy");
    WebControl::printStatus(Serial);
    return;
  }

  if (strcmp(command, "led") == 0) {
    char* action = strtok_r(nullptr, " \t", &saveptr);
    if (action && !strcmp(action,"sample")) dispatchLedSample(saveptr,Serial);
    else dispatchLedCommand(action, saveptr);
    return;
  }
  if (strcmp(command, "oled") == 0) {
    dispatchOledSample(saveptr,Serial);
    return;
  }

  if (strcmp(command, "pressed") == 0) {
    HallScanFrame frame;
    if (copyLatestFrameForCommand(frame)) {
      Calibration::printPressed(Serial, frame);
    }
    return;
  }

  if (strcmp(command, "cal") == 0) {
    char* const action = strtok_r(nullptr, " \t", &saveptr);
    const char* const chosen = action && (!strcmp(action, "start") || !strcmp(action, "restore")) ? strtok_r(nullptr, " \t", &saveptr) : nullptr;
    dispatchCalibrationCommand(action, Serial, chosen);
    return;
  }

  Serial.println("error,unknown_command");
}

void pollSerial() {
  for(unsigned n=0;n<32 && Serial.available()>0;++n) {
    const char c = static_cast<char>(Serial.read());
    if (c == '\r') {
      continue;
    }
    if (c == '\n') {
      g_command_buffer[g_command_len] = '\0';
      if (g_command_overflow) Serial.println("error,command_too_long");
      else dispatchCommand(g_command_buffer);
      g_command_len = 0;
      g_command_overflow = false;
      return;
    }
    if (g_command_len + 1u < sizeof(g_command_buffer)) {
      g_command_buffer[g_command_len++] = c;
    } else g_command_overflow = true;
  }
}

void servicePressureTrace() {
  const int16_t watched = HallScannerRuntime::watchedPressure();
  if (watched < 0) return;
  if (CalibrationLab::active() || !Serial) {  // The lab owns the watched key while open.
    HallPressureTrace trace;
    while (!CalibrationLab::active() && HallScannerRuntime::popPressureTrace(trace)) {}
    return;
  }
  HallPressureTrace trace;
  char line[64];
  for (unsigned n = 0; n < 32 && Serial.availableForWrite() >= 48 && HallScannerRuntime::popPressureTrace(trace); ++n) {
    if (trace.key_id != watched) continue;
    const int length = snprintf(line, sizeof(line), "ptrace,%lu,%u,%u,%u,%u,%u\n", static_cast<unsigned long>(trace.frame_id),
        trace.key_id, trace.raw, trace.input16, trace.smoothed16, trace.sent16);
    if (length > 0 && length < static_cast<int>(sizeof(line))) Serial.write(reinterpret_cast<const uint8_t*>(line), length);
  }
}

void servicePressureWatch() {
  if (g_pressure_watch_key < 0 || !Serial ||
      millis()-g_pressure_watch_ms < 50u) return;
  g_pressure_watch_ms = millis();
  HallScanFrame frame;
  if (!HallScannerRuntime::copyLatestFrame(frame) || frame.frame_id == g_pressure_watch_frame) return;
  const auto config = ThresholdStrike::config();
  uint16_t travel = 0;
  const bool valid = Calibration::travel16(g_pressure_watch_key, frame.raw[g_pressure_watch_key], travel);
  const auto& calibration = Calibration::key(g_pressure_watch_key);
  const uint16_t pressure = valid ? hallPressureCurve16(config.pressure_mode == HallPressureMode::Damper
    ? hallDamperRawPressure16(frame.raw[g_pressure_watch_key], calibration.baseline, calibration.polarity,
      HallLinearization::travel16ToAdcDelta(config.pressure_start_travel16), hallDamperEndAdc(calibration.firm_raw_delta, config.pressure_damper_end16))
    : hallPressure16(travel, config.pressure_mode, config.pressure_start_travel16, hallFullTravelEnd(calibration.firm_endpoint, config.pressure_full_end16), config.pressure_damper_end16), ThresholdStrike::pressureCurve()) : 0;
  char line[112];
  const int length = snprintf(line, sizeof(line), "pressure,%u,%lu,%lu,%u,%u,%u,%u,%u,%u,%u,%u,%u\n",
      g_pressure_watch_key, static_cast<unsigned long>(frame.frame_id), static_cast<unsigned long>(frame.t_us),
      frame.raw[g_pressure_watch_key], travel, pressure, valid ? 1 : 0,
      static_cast<unsigned>(config.pressure_mode), config.pressure_start_travel16, config.pressure_full_end16, config.pressure_damper_end16, calibration.firm_endpoint);
  if (length > 0 && length < static_cast<int>(sizeof(line)) && Serial.availableForWrite() >= length) {
    Serial.write(reinterpret_cast<const uint8_t*>(line), length);
    g_pressure_watch_frame = frame.frame_id;
  }
}

void periodicReport() {
  if (g_mode == StreamMode::Off || millis() < g_next_report_ms) {
    return;
  }
  g_next_report_ms = millis() + g_report_interval_ms;

  HallScanFrame frame;
  if (!HallScannerRuntime::copyLatestFrame(frame)) {
    Serial.println("frame,waiting");
    return;
  }

  switch (g_mode) {
    case StreamMode::Summary:
      printFrameSummary(frame);
      break;
    case StreamMode::Changes:
      printChangedKeys(frame);
      break;
    case StreamMode::Full:
      printFullFrame(frame);
      break;
    case StreamMode::Off:
    default:
      break;
  }
}

}  // namespace

namespace SerialConsole {


// Restricted calibration grammar, shared by the bench console and Sync SysEx.
// This is intentionally not a general terminal: no reboot, scanner timing,
// updater, synth, charger, or raw peripheral operations are accepted here.
// Kept out of calibrationCommand(): the scan frame copy would otherwise sit on
// the stack under every command Calibration sends from the web job.
__attribute__((noinline)) void printLiveRaw(Stream& out) {
  HallScanFrame frame;
  if (!HallScannerRuntime::copyLatestFrame(frame)) { out.println("cal,raw,waiting"); return; }
  out.print("cal,raw");
  for (unsigned key = 0; key < HexBoardHardware::kMainKeyCount; ++key) {
    out.print(','); out.print(frame.raw[key]);
  }
  out.println();
}

void calibrationCommand(char* text, Stream& out) {
  if(DeviceCalibration::active()){out.println("error,device_calibration_busy");return;}
  char* tail = nullptr;
  char* command = strtok_r(text, " \t", &tail);
  char* action = strtok_r(nullptr, " \t", &tail);
  if (!command || !action) { out.println("error,calibration_command"); return; }
  const auto allowed = [](const char* word, const char* list) {
    char pattern[40]; snprintf(pattern, sizeof(pattern), "|%s|", word);
    return strstr(list, pattern) != nullptr;
  };
  if (!strcmp(command, "velocity") && allowed(action,
      "|status||mode||thresholds||engine||curve_speed_xy||curve_begin||curve_add||curve_handles||curve_commit||use||defaults||pressure_config||pressure_curve||pressure_curve_begin||pressure_curve_add||pressure_curve_handles||pressure_curve_commit||pressure_smoothing||pressure_trace||cal||points||samples||save||load||erase|")) {
    dispatchVelocityCommand(action, command, tail, out);
    if (!strcmp(action, "cal")) ThresholdStrike::printStatus(out);
  } else if (!strcmp(command, "cal") && allowed(action,
      "|status||progress||dump||start||finish||save||load||clear||erase||restore||protected|")) {
    // Start and restore may name the keys they are for.
    const char* chosen = strcmp(action, "start") && strcmp(action, "restore") ? nullptr : strtok_r(nullptr, " \t", &tail);
    if (strtok_r(nullptr, " \t", &tail)) { out.println("error,cal_extra_argument"); return; }
    dispatchCalibrationCommand(action, out, chosen);
  } else if (!strcmp(command, "cal") && !strcmp(action, "peak")) {
    const char* keyText = strtok_r(nullptr, " \t", &tail);
    const char* deltaText = strtok_r(nullptr, " \t", &tail);
    const auto digits = [](const char* value) {
      if (!value || !*value || strlen(value) > 4) return false;
      for (; *value; ++value) if (*value < '0' || *value > '9') return false;
      return true;
    };
    if (!digits(keyText) || !digits(deltaText) || strtok_r(nullptr, " \t", &tail) ||
        !Calibration::setRawPeak(atoi(keyText), atoi(deltaText))) {
      out.println("error,cal_peak_invalid_or_active"); return;
    }
    out.println("cal,peak,applied");
  } else if (!strcmp(command, "cal") && !strcmp(action, "live")) {
    if (strtok_r(nullptr, " \t", &tail)) { out.println("error,cal_extra_argument"); return; }
    printLiveRaw(out);
  } else if (!strcmp(command, "cal") && !strcmp(action, "lights")) {
    const char* view = strtok_r(nullptr, " \t", &tail);
    if (!view || strtok_r(nullptr, " \t", &tail) ||
        (strcmp(view, "peaks") && strcmp(view, "rest") && strcmp(view, "live") && strcmp(view, "off"))) {
      out.println("error,cal_lights_view"); return;
    }
    if (!strcmp(view, "off")) LedDiagnostics::setPowerEnabled(false);
    else {
      LedDiagnostics::setPattern(!strcmp(view, "live") ? LedDiagnostics::Pattern::CalibrationLive : !strcmp(view, "rest") ? LedDiagnostics::Pattern::CalibrationRest : LedDiagnostics::Pattern::CalibrationPeaks);
      LedDiagnostics::setBrightness(4); LedDiagnostics::setPowerEnabled(true);
    }
    out.println("cal,lights");
  } else if (!strcmp(command, "capture") && !strcmp(action, "config") && !*tail) printCaptureConfig(out);
  else if (!strcmp(command, "scan") && !strcmp(action, "status") && !*tail) printScanStatus(out);
  else if (!strcmp(command, "scan") && !strcmp(action, "reset") && !*tail) {
    out.print("scan,reset=requested,epoch="); out.println(HallScannerRuntime::resetTimingStats());
  } else if (!strcmp(command, "led") && allowed(action, "|status||baseline||report||reset||power||brightness||pattern||animation||lease|"))
    dispatchLedCommand(action, tail, out);
  else out.println("error,calibration_command");
}

void begin() {
  Serial.begin(kSerialBaud);
  // ConsoleOutput buffers startup text without a host. Never run power-button
  // actions here: playback must start only after setup's updater/transport work
  // has finished and the musical scheduler can keep its lease alive.
  printHelp();
  printStatus();
}

void loop() {
  if(SerialAsset::active()){SerialAsset::service();return;}
  servicePowerLab();
  MidiJackTest::service();
  // A synth start runs across scheduler visits and owns the audio link. Later
  // commands wait for it, so serial output keeps its order and a diagnostic
  // cannot interrupt the start.
  if(!SynthOutput::pending())pollSerial();
  servicePressureWatch();
  servicePressureTrace();
  periodicReport();
}

}  // namespace SerialConsole
