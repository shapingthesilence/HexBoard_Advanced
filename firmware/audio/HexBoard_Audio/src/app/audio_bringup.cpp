#include "../synth/asset_library.h"
#include "audio_bringup.h"
#include "audio_updater.h"
#include "audio_power_lab.h"
#include "audio_output_test.h"
#include "wavetable_bench.h"
#include "battery_wake.h"
#include "battery_monitor.h"
#include "../update/battery_status.h"
#include "charge_current.h"
#include "stack_watermark.h"
#include "../synth/synth_engine.h"
#include "../synth/sampler_engine.h"
#include "../synth/wavetable_engine.h"
#include "../synth/failure_probe.h"
#include "../synth/wavetable_store.h"
#include "../synth/rack.h"
#include "../synth/engine_memory.h"
#include "../config/hardware.h"
#include <Arduino.h>
#include <hardware/clocks.h>
#include <Wire.h>
#include <SPI.h>
#include "../storage/sampler_sd.h"
#include "../storage/audio_assets.h"
#include <hardware/gpio.h>
#include <hardware/sync.h>
#include <hardware/structs/qmi.h>
#include <hardware/regs/qmi.h>
#include <string.h>
#include <initializer_list>

#if !defined(RP2350_PSRAM_CS) || RP2350_PSRAM_CS != 0
#error "Audio PSRAM must use GPIO0"
#endif

extern "C" {
extern char __scratch_x_end__, __scratch_y_end__, __StackTop;
}

namespace {
using namespace HexBoardAudioHardware;
char g_line[96];
size_t g_length = 0;
bool g_overflow = false;
volatile uint32_t* stackBase = nullptr;
unsigned stackWords = 0, stackCapacity = 0;
uintptr_t stackFloorAddress = 0;

void paintCore0Stack() {
  // Core 1 has a separate stack in ordinary SRAM. Leave any linked scratch
  // objects and the live core-0 frames above the paint intact.
  const auto scratchY = reinterpret_cast<uintptr_t>(&__scratch_y_start__);
  const auto scratchYEnd = reinterpret_cast<uintptr_t>(&__scratch_y_end__);
  const auto scratchEnd = scratchYEnd > scratchY ? scratchYEnd : reinterpret_cast<uintptr_t>(&__scratch_x_end__);
  const auto base = (scratchEnd + 3u) & ~uintptr_t(3);
  const auto top = reinterpret_cast<uintptr_t>(&__StackTop);
  const uint32_t saved = save_and_disable_interrupts();
  const uintptr_t sp = rp2040.getStackPointer();
  constexpr unsigned guard = 64;
  if (sp <= top && sp > base + guard) {
    stackBase = reinterpret_cast<volatile uint32_t*>(base);stackFloorAddress = base;
    stackWords = (sp - base - guard) / sizeof(uint32_t);
    stackCapacity = top - base;
    StackWatermark::paint(stackBase, stackWords);
  }
  restore_interrupts(saved);
}

void stackStatus(Stream& out) {
  const unsigned freeMin = StackWatermark::untouched(stackBase, stackWords) * sizeof(uint32_t);
  out.print("audio_stack,capacity_bytes="); out.print(stackCapacity);
  out.print(",painted_bytes="); out.print(stackWords * sizeof(uint32_t));
  out.print(",free_min_bytes="); out.print(freeMin);
  out.print(",used_max_bytes="); out.print(stackCapacity - freeMin);
  AudioOutputTest::stackReport(out);
}

uint32_t freeSramBytes();
// The free heap as contiguous spans, largest first. Total free space hides a
// small block that splits the span an engine needs.
struct HeapSpan { uint8_t* at; size_t bytes; };
constexpr unsigned kHeapSpans = 8;
// Takes the free spans of at least `least` bytes, largest first, and keeps them.
unsigned holdSpans(HeapSpan* spans, unsigned limit, size_t least) {
  unsigned count = 0;
  for (; count < limit; ++count) {
    size_t fits = 0, refused = freeSramBytes() + 1;
    while (refused - fits > 8) {
      const size_t middle = fits + (refused - fits) / 2;
      // Volatile: the compiler may otherwise drop a malloc/free pair and assume it succeeded.
      void* volatile probe = malloc(middle);
      if (probe) { free(probe); fits = middle; } else refused = middle;
    }
    if (fits < least || !(spans[count].at = static_cast<uint8_t*>(malloc(fits)))) break;
    spans[count].bytes = fits;
  }
  return count;
}
void releaseSpans(HeapSpan* spans, unsigned count) { for (unsigned i = 0; i < count; ++i) free(spans[i].at); }
unsigned heapSpans(HeapSpan* spans) {
  const unsigned count = holdSpans(spans, kHeapSpans, 64);
  releaseSpans(spans, count);
  return count;
}
// While one exists the heap has no other free span, so the block freed next is
// the only place the next allocations can go.
struct HeapPlug {
  HeapSpan spans[24];
  unsigned count = holdSpans(spans, 24, 16);
  ~HeapPlug() { releaseSpans(spans, count); }
};
// The heap as the last refused warm prepare left it, with the outgoing engine
// already freed: whatever still splits it is what was in the way.
HeapSpan refusedSpans[kHeapSpans];
unsigned refusedCount = 0;
uint32_t refusedFree = 0;
// What was free at the step where an engine start stopped (FailureProbe).
uint32_t failureFree = 0, failureLargest = 0, failureWorkspace = 0;
// What each completed step of the last engine start left free.
struct StartMark { uint8_t stage; uint32_t free, workspace; };
StartMark startMarks[10]; unsigned startMarkCount = 0;
void noteMark(uint8_t stage) {
  if (!stage) { startMarkCount = 0; return; }
  if (startMarkCount < 10) startMarks[startMarkCount++] = {stage, freeSramBytes(), uint32_t(EngineMemory::capacity() - EngineMemory::usedBytes())};
}
void printStartTrace(Stream& out) {
  out.print(",start_trace=");
  for (unsigned i = 0; i < startMarkCount; ++i) { if (i) out.print(';'); out.print(startMarks[i].stage); out.print(':'); out.print(startMarks[i].free); out.print('/'); out.print(startMarks[i].workspace); }
}
void noteFailure() {
  HeapSpan spans[kHeapSpans]; const unsigned count = heapSpans(spans);
  failureFree = freeSramBytes(); failureLargest = 0;
  for (unsigned i = 0; i < count; ++i) failureLargest = std::max<uint32_t>(failureLargest, spans[i].bytes);
  failureWorkspace = uint32_t(EngineMemory::capacity() - EngineMemory::usedBytes());
}
void printSpans(Stream& out, const char* label, uint32_t total, const HeapSpan* spans, unsigned count) {
  out.print(label); out.print(",free_sram_bytes="); out.print(total);
  out.print(",largest="); out.print(count ? spans[0].bytes : 0);
  out.print(",spans="); out.print(count);
  for (unsigned i = 0; i < count; ++i) {
    out.print(i ? ";" : ",map="); out.print(uintptr_t(spans[i].at), HEX); out.print(":"); out.print(spans[i].bytes);
  }
  out.println();
}
void heapStatus(Stream& out, bool dump) {
  HeapSpan spans[kHeapSpans] = {};
  const uint32_t total = freeSramBytes();
  const unsigned count = heapSpans(spans);
  printSpans(out, "audio_heap", total, spans, count);
  if (refusedCount) printSpans(out, "audio_heap_refused", refusedFree, refusedSpans, refusedCount);
  if (dump) for (unsigned i = 0; i < count; ++i) {
    // What follows each free span is somebody's live block.
    const uint8_t* after = spans[i].at + spans[i].bytes;
    out.print("audio_heap_after,at="); out.print(uintptr_t(after), HEX); out.print(",bytes=");
    for (unsigned b = 0; b < 96; ++b) { if (after[b] < 16) out.print('0'); out.print(after[b], HEX); }
    out.println();
  }
}

uint32_t freeSramBytes() {
  // Arduino-Pico computes total heap from __bss_end__, while its allocator
  // starts at end. Our post-BSS overlay is reserved between those symbols.
  const int reported = rp2040.getFreeHeap();
  const int reserved = int(EngineMemory::systemHeapReservation());
  return reported > reserved ? uint32_t(reported-reserved) : 0;
}

void samplerLoadingStatus(Stream& out){
  const auto loading=SamplerEngine::loading();out.print("sampler_load,phase=");out.print(loading.phase);out.print(",ready=");out.print(loading.readyAssets);out.print(",total=");out.print(loading.totalAssets);out.print(",pending=");out.print(loading.pending);out.print(",voices=");out.print(loading.voiceLimit);out.print(",streaming=");out.print(loading.streaming?1:0);out.print(",prepared=");out.print(loading.prepared?1:0);out.print(",first_playable_ms=");out.print(loading.firstPlayableMs);out.print(",service_max_us=");out.print(loading.serviceMaxUs);out.print(",canceled=");out.print(loading.canceled);out.print(",delayed=");out.print(loading.delayed);out.print(",early_notes=");out.print(loading.earlyNotes);out.print(",first_note_ms=");out.print(loading.firstNoteMs);out.print(",wait_max_ms=");out.print(loading.waitMaxMs);const auto gain=SamplerEngine::outputGain();out.print(",peak=");out.print(gain.peak,4);out.print(",minimum_gain=");out.print(gain.minimum,4);out.print(",limited_blocks=");out.print(gain.limitedBlocks);const auto sampler=SamplerEngine::telemetry();out.print(",miss_page=");out.print(sampler.missedPage);out.print(",miss_epoch=");out.print(sampler.missedEpoch);out.print(",miss_requested=");out.print(sampler.missedRequested);out.print(",miss_needed=");out.print(sampler.missedNeeded);out.print(",miss_deadline_ms=");out.print(sampler.missedDeadlineMs);out.print(",error=");out.println(SamplerEngine::error());
}

void output(uint8_t pin, bool high) {
  gpio_init(pin);
  gpio_put(pin, high);
  gpio_set_dir(pin, GPIO_OUT);
}

void status(Stream& out) {
  out.print("board,firmware=p2-audio-engine-17,production=2026-09-11,flash_configured_bytes=");
  out.print(kFlashBytes);
  out.print(",psram_detected_bytes="); out.print(rp2040.getPSRAMSize());
  out.print(",psram_expected_bytes="); out.print(kPsramBytes);
  out.print(",synth=live_8,sample_hz=44100,render_cores=2,cpu_hz=");
  out.print(rp2040.f_cpu());
  const unsigned divider = (qmi_hw->m[1].timing & QMI_M1_TIMING_CLKDIV_BITS) >> QMI_M1_TIMING_CLKDIV_LSB;
  out.print(",psram_sck_hz="); out.print(divider ? rp2040.f_cpu() / divider : 0);
  out.print(",free_sram_bytes="); out.print(freeSramBytes());
  const auto& writer=AudioAssets::upload();
  out.print(",asset_writer_bytes=");out.print(writer.workspaceBytes());
  out.print(",asset_writer_peak_bytes=");out.print(writer.allocations?writer.kCapacity:0);
  out.print(",asset_writer_allocations=");out.print(writer.allocations);
  out.print(",asset_writer_frees=");out.print(writer.frees);
  const auto assets=AudioUpdater::assetStats();
  out.print(",asset_buffer_bytes=");out.print(assets.bufferBytes);out.print(",asset_peak_bytes=");out.print(assets.peakBytes);
  out.print(",asset_allocations=");out.print(assets.allocations);out.print(",asset_frees=");out.print(assets.frees);
  out.print(",asset_blocks=");out.print(assets.blocks);out.print(",asset_process_max_us=");out.print(assets.maxProcessUs);
  out.print(",free_psram_bytes="); out.print(rp2040.getFreePSRAMHeap());
  out.print(",spi_peripheral_hz=");out.print(clock_get_hz(clk_peri));
  out.print(",sd_type=");out.print(SD.card.type());
  out.print(",sd_error=");out.print(SD.card.errorCode());
  out.print(",sd_error_line=");out.print(SD.card.errorLine());
  out.print(",sd_error_data=");out.print(SD.card.errorData());
  out.print(",musical_spi=");
  for (unsigned shift=0;shift<32;shift+=8) out.write(uint8_t(MusicalSpi::kMagic >> shift));
  out.println(",spi_service=bench_updater_v1,diagnostic_relay=1");
  BatteryWake::status(out);
}

void inputs(Stream& out) {
  out.print("inputs,joystick_x="); out.print(analogRead(kPinJoystickX));
  out.print(",joystick_y="); out.print(analogRead(kPinJoystickY));
  out.print(",pedal_tip="); out.print(analogRead(kPinPedalTip));
  out.print(",pedal_ring="); out.print(analogRead(kPinPedalRing));
  out.print(",joystick_button_raw="); out.print(digitalRead(kPinJoystickButton));
  out.print(",volume_down_raw="); out.print(digitalRead(kPinVolumeDown));
  out.print(",mute_raw="); out.print(digitalRead(kPinMute));
  out.print(",volume_up_raw="); out.print(digitalRead(kPinVolumeUp));
  out.print(",card_detect_raw="); out.print(digitalRead(kPinCardDetect));
  out.print(",charger_status_raw="); out.print(digitalRead(kPinChargerStatus));
  out.print(",main_irq_raw="); out.println(digitalRead(kPinMainIrq));
}

void beginI2c() {
  static bool initialized = false;
  if (initialized) return;
  Wire.setSDA(kPinSda);
  Wire.setSCL(kPinScl);
  Wire.begin();
  Wire.setClock(100000);
  Wire.setTimeout(10, true);
  initialized = true;
}

void probeI2c(Stream& out, bool slow = false) {
  beginI2c();
  Wire.setClock(slow ? 10000 : 100000);
  out.print("i2c,bus_hz="); out.print(slow ? 10000 : 100000);
  out.print(",sda_idle="); out.print(digitalRead(kPinSda));
  out.print(",scl_idle="); out.println(digitalRead(kPinScl));
  for (uint8_t address : {0x18, 0x36}) {
    // Use a real register-address transaction. A zero-byte probe can exercise
    // a different path in Wire than the transfers we actually need to test.
    Wire.beginTransmission(address);
    Wire.write(address == 0x18 ? 0x00 : 0x08); // DAC page / MAX17048 version
    const uint8_t error = Wire.endTransmission();
    const size_t received = error ? 0 : Wire.requestFrom(address, size_t(1));
    out.print("i2c,address=0x"); out.print(address, HEX);
    out.print(",ack="); out.print(error == 0);
    out.print(",error="); out.print(error);
    out.print(",read_bytes="); out.print(received);
    if (received) { out.print(",register_value="); out.print(Wire.read()); }
    out.println();
  }
  Wire.setClock(100000);
  out.println("i2c,done");
}

bool readFuelRegister(uint8_t reg, uint16_t& value) {
  beginI2c();
  Wire.beginTransmission(0x36);
  Wire.write(reg);
  if (Wire.endTransmission() || Wire.requestFrom(uint8_t(0x36), size_t(2)) != 2) return false;
  value = static_cast<uint16_t>(Wire.read()) << 8;
  value |= Wire.read();
  return true;
}

uint32_t fuelMillivolts(uint16_t raw) { return (uint32_t(raw) * 5 + 32) / 64; }

void fuelGauge(Stream& out) {
  uint16_t voltage, soc;
  // MAX17048 reads are separate 16-bit register transactions.
  if (!readFuelRegister(0x02, voltage) || !readFuelRegister(0x04, soc)) {
    out.println("fuel,result=no_response,hint=battery_power_required_or_bus_fault");
    return;
  }
  out.print("fuel,vcell_raw="); out.print(voltage);
  out.print(",soc_raw="); out.print(soc);
  out.print(",vcell_mv="); out.print(fuelMillivolts(voltage));
  out.print(",soc_pct_x100="); out.print((uint32_t(soc) * 100 + 128) / 256);
  uint16_t rate;
  if (readFuelRegister(0x16, rate)) {
    out.print(",crate_raw="); out.print(int16_t(rate));
    out.print(",crate_pct_per_hr_x10="); out.print(BatteryStatus::rateTenthsPerHour(int16_t(rate)));
  }
  out.println(",result=read,charging_validated=0");
}

void wakeBattery(Stream& out) {
  if (BatteryWake::active()) { out.println("battery_wake,result=refused,reason=stop_charging_first"); return; }
  if (AudioOutputTest::active()) { out.println("battery_wake,result=refused,reason=stop_tone_first"); return; }
  uint16_t raw;
  if (readFuelRegister(0x02, raw)) {
    const auto mv = fuelMillivolts(raw);
    if (mv > 4250) { out.println("battery_wake,result=refused,reason=pack_overvoltage"); return; }
    if (mv >= 2500 && mv < 2800) { out.println("battery_wake,result=refused,reason=pack_undervoltage"); return; }
  }
  BatteryWake::pulse(out);
  delay(100);
  fuelGauge(out); // USB-side voltage alone cannot prove protection has latched on.
}

void testPsram(Stream& out) {
  const size_t size = rp2040.getPSRAMSize();
  if (size != kPsramBytes) {
    out.println("psram,result=fail,reason=unexpected_size");
    return;
  }
  // TLSF can reject a near-heap-sized request because of size-class rounding.
  // Retain every allocation until both full passes finish, so aliases between
  // blocks are tested too. Leave room for USB/library work during the test.
  constexpr size_t chunk = 64 * 1024, reserve = 64 * 1024;
  uint32_t* blocks[128] = {};
  size_t count = 0;
  const size_t freeBefore = rp2040.getFreePSRAMHeap();
  while (count < 128 && rp2040.getFreePSRAMHeap() > chunk + reserve) {
    auto* block = static_cast<uint32_t*>(pmalloc(chunk));
    if (!block) break;
    blocks[count++] = block;
  }
  const size_t bytes = count * chunk;
  out.print("psram,detected_bytes="); out.print(size);
  out.print(",free_before="); out.print(freeBefore);
  out.print(",testing_bytes="); out.println(bytes);
  uint32_t errors = 0;
  size_t first_error = 0;
  for (uint32_t pass = 0; pass < 2; ++pass) {
    const uint32_t mask = pass ? 0xA5A5A5A5u : 0x5A5A5A5Au;
    for (size_t b = 0; b < count; ++b) {
      volatile uint32_t* memory = blocks[b];
      for (size_t i = 0; i < chunk / 4; ++i)
        memory[i] = static_cast<uint32_t>(b * chunk / 4 + i) ^ mask;
      yield();
    }
    for (size_t b = 0; b < count; ++b) {
      volatile uint32_t* memory = blocks[b];
      for (size_t i = 0; i < chunk / 4; ++i) {
        if (memory[i] != (static_cast<uint32_t>(b * chunk / 4 + i) ^ mask)) {
          if (!errors) first_error = b * chunk + i * 4;
          ++errors;
        }
      }
      yield();
    }
  }
  for (size_t b = 0; b < count; ++b) free(blocks[b]);
  // Require substantial coverage, not just a successful tiny allocation.
  const bool covered = bytes >= kPsramBytes * 9 / 10;
  out.print("psram,result="); out.print(errors || !covered ? "fail" : "pass");
  out.print(",reason="); out.print(errors ? "data_mismatch" : !count ? "allocation" : !covered ? "insufficient_coverage" : "verified");
  out.print(",tested_bytes="); out.print(bytes);
  out.print(",coverage_pct="); out.print(bytes * 100 / size);
  out.print(",errors="); out.print(errors);
  out.print(",first_error_offset="); out.println(first_error);
}

void testSd(Stream& out) {

  if (!SD.begin()) {
    out.println("sd,result=fail,reason=mount");
    SD.end();
    return;
  }
  SamplerSD::File root = SD.open("/", FILE_READ);
  const bool ok = root && root.isDirectory();
  out.println(ok ? "sd,result=pass,scope=mount_and_root_read" : "sd,result=fail,reason=root_read");
  root.close();
  SD.end();
  // No file writes or formatting in the first-stage SD check.
}

// Five 1 KiB I2S DMA buffers (four plus silence), their descriptors and PIO
// program objects, with headroom.
// Four 1 KiB DMA buffers, one of silence and the driver's records: what the
// output checks for before it opens.
constexpr size_t kI2sReserveBytes=6*1024;
void help(Stream& out) {
  out.println("HexBoard audio service (synth engines, bounded USB charger wake)");
  out.println("Commands: help | status | stack | heap [dump] | inputs | i2c [slow] | fuel | battery status|wake | charge off|low|high|auto1500|auto3000|status | tone clocks|left|right|stereo|speaker|status|stop | engine physical-live|sampler-live|wavetable-live|physical|sine|piano|status|stop | racksplit on|off | psram test | sd test | bootloader");
  out.println("ADC inputs are raw 12-bit readings. Main owns DAC reset.");
}

// wt                 list the wavetable patch
// wt NAME=VALUE      set a parameter (0-65535) or a selector choice (0..n-1)
// wt route=N,SRC,DEST,DEPTH  set route N (SRC 0-10, DEST parameter id, DEPTH -65536..65536)
// wt mod1|mod2=I,VALUE       set envelope/LFO setting I (Physical layout)
// Applies at the next audio block. Main relays diagnostics only outside a
// music session; live editing during play arrives with the patch transport.
void wavetableCommand(const char* arg, Stream& out) {
  using namespace WavetableSynth; auto& p = WavetableEngine::patch();
  if (!arg) {
    out.print("wt");
    for (unsigned i = 0; i < kParameters; ++i) { out.print(','); out.print(kNames[i]); out.print('='); if (discrete(i)) out.print(option(i, p.parameters[i])); else out.print(p.parameters[i]); }
    for (unsigned i = 0; i < kRoutes; ++i) if (p.routes[i].source != SourceCount) { out.print(",route"); out.print(i); out.print('='); out.print(p.routes[i].source); out.print(':'); out.print(kNames[p.routes[i].destination]); out.print(':'); out.print(p.routes[i].depth); }
    out.println(); return;
  }
  const char* eq = strchr(arg, '='); if (!eq) { out.println("wt,result=refused,reason=use_name_equals_value"); return; }
  const size_t length = size_t(eq - arg); const char* text = eq + 1;
  if (length == 5 && !strncmp(arg, "route", 5)) {
    unsigned n = 0, source = 0, destination = 0; long depth = 0;
    if (sscanf(text, "%u,%u,%u,%ld", &n, &source, &destination, &depth) != 4 || n >= kRoutes || source >= SourceEnd || destination >= kParameters || depth < -65536 || depth > 65536) { out.println("wt,result=refused,reason=route"); return; }
    const auto key=source==SourceCount?routeKey(SourceCount,0):routeKey(source,destination);
    if(!setRoute(p,n,key,source==SourceCount?0:int32_t(depth))){
      out.println("wt,result=refused,reason=route");return;
    }
    out.println("wt,result=ok");return;
  }
  if (length == 4 && (!strncmp(arg, "mod1", 4) || !strncmp(arg, "mod2", 4))) {
    unsigned index = 0, value = 0;
    if (sscanf(text, "%u,%u", &index, &value) != 2 || index >= kModSettings || value > 65535 || !validModSetting(index,value)) { out.println("wt,result=refused,reason=mod"); return; }
    p.mod[arg[3] - '1'][index] = uint16_t(value); out.println("wt,result=ok"); return;
  }
  // Bench: any word by number (wN=value), the attack settings included.
  if (arg[0] == 'w' && length > 1 && isdigit((unsigned char)arg[1])) {
    const unsigned id = unsigned(atoi(arg + 1)); char* end = nullptr; const unsigned long value = strtoul(text, &end, 10);
    if (id >= ParameterCount || !end || *end || value > 65535 || !setWord(p, id, uint32_t(value))) { out.println("wt,result=refused,reason=word"); return; }
    if (attackSetting(id)) WavetableEngine::bakeAttack();
    out.println("wt,result=ok"); return;
  }
  for (unsigned i = 0; i < kParameters; ++i) if (strlen(kNames[i]) == length && !strncmp(arg, kNames[i], length)) {
    char* end = nullptr; const unsigned long value = strtoul(text, &end, 10);
    if (!end || *end || (discrete(i) ? value >= options(i) : value > 65535)) { out.println("wt,result=refused,reason=value"); return; }
    p.parameters[i] = discrete(i) ? optionValue(i, unsigned(value)) : uint16_t(value);
    if (attackSetting(i)) WavetableEngine::bakeAttack();
    out.println("wt,result=ok"); return;
  }
  out.println("wt,result=refused,reason=unknown_parameter");
}

// Every engine renders 24-bit blocks; the output's 16-bit entry and its
// out-of-memory count belong to other sources and stay empty here.
AudioOutputTest::Source synthSource() {
  return {SynthEngine::name(), SynthEngine::kSampleRate, SynthEngine::kBlockFrames,
          []() -> const int16_t* { return nullptr; }, SynthEngine::allocationCount, []() -> uint32_t { return 0; }, SynthEngine::stop,
          SynthEngine::render, true};
}
void powerSample(const char* arg,Stream& out) {
  if(!strcmp(arg,"status")){AudioOutputTest::status(out);return;}
  const bool speaker=!strncmp(arg,"speaker-",8),headphones=!strncmp(arg,"headphones-",11);
  if(!speaker&&!headphones){out.println("error,power_sample_route");return;}
  const char* level=arg+(speaker?8:11);
  const bool notes=strcmp(level,"idle")!=0;
  char* end=nullptr;
  const unsigned step=notes?strtoul(level,&end,10):0;
  if(notes&&(end==level||*end||step>16)){out.println("error,power_sample_volume");return;}
  if(BatteryWake::active()){out.println("error,power_sample_stop_charging_first");return;}
  constexpr auto sound=SynthEngine::Sound::Physical;
  AudioOutputTest::stop(out,"power_sample_load");
  if(freeSramBytes()<128*1024){out.println("error,power_sample_sram");return;}
  void* volatile reserve=malloc(kI2sReserveBytes); // Volatile: see the engine start below.
  if(!reserve){out.println("error,power_sample_i2s_sram");return;}
  const bool ready=SynthEngine::prepare(sound);
  free(reserve);
  if(!ready){out.println("error,power_sample_prepare");return;}
  if(notes){
    constexpr unsigned chord[]={45,52,57,60,64,67,69,76};
    for(unsigned i=0;i<sizeof(chord)/sizeof(*chord);++i){
      MusicalSpi::Event event;
      event.kind=MusicalSpi::On;event.id=i+1;event.generation=1;event.velocity=85;
      event.value=MusicalSpi::logHzForMidi(chord[i]);
      SynthEngine::event(event);
    }
  }
  beginI2c();
  if(AudioOutputTest::startPowerSample(synthSource(),speaker,step,notes,out))
    out.println("audio_power,result=started");
}
void dispatch(char* line, Stream& out) {
  BatteryMonitor::cancel();
  char* state = nullptr;
  char* command = strtok_r(line, " \t", &state);
  if (!command) return;
  char* arg = strtok_r(nullptr, " \t", &state);
  if (strtok_r(nullptr, " \t", &state)) {
    out.println("error,extra_argument");
    return;
  }
  if (AudioOutputTest::active() && (strcmp(command, "i2c") == 0 || strcmp(command, "psram") == 0 || strcmp(command, "sd") == 0)) {
    out.println("error,stop_tone_before_bus_or_memory_test"); return;
  }
  if (arg && strcmp(command, "charge") == 0) {
    if (strcmp(arg, "off") == 0) { BatteryWake::stop(); BatteryWake::status(out); }
    else if (strcmp(arg, "status") == 0) BatteryWake::status(out);
    else if (strcmp(arg, "low") == 0 || strcmp(arg, "high") == 0 || strcmp(arg, "auto1500") == 0 || strcmp(arg, "auto3000") == 0) {
      if (AudioOutputTest::active()) { out.println("battery_charge,result=refused,reason=stop_tone_first"); return; }
      uint16_t raw;
      if (!readFuelRegister(0x02, raw) || fuelMillivolts(raw) < 2800 || fuelMillivolts(raw) > 4250) {
        BatteryWake::stop();
        out.println("battery_charge,result=refused,reason=valid_pack_voltage_required_use_wake_first"); return;
      }
      if (strncmp(arg, "auto", 4) == 0) {
        const uint16_t source = strcmp(arg, "auto3000") == 0 ? 3000 : 1500;
        const uint16_t ma = ChargeCurrent::standbyMa(source, fuelMillivolts(raw));
        out.print("charge_budget,source_ma="); out.print(source);
        out.print(",reserve_ma="); out.print(PowerBudget::kSystemReserveMa);
        out.print(",input_budget_ma="); out.print(PowerBudget::standbyReserveMa(source));
        out.print(",input_assumed_mv="); out.print(PowerBudget::kChargeInputMv);
        out.print(",efficiency_assumed_pct="); out.print(PowerBudget::kChargeEfficiencyPct);
        out.print(",target_ma="); out.println(ma);
        BatteryWake::chargeMa(ma, out);
      } else BatteryWake::charge(strcmp(arg, "high") == 0, out);
    } else out.println("battery_charge,result=refused,reason=use_off_low_high_status");
  }
  else if (arg && strcmp(command, "tone") == 0) {
    if (BatteryWake::active() && strcmp(arg, "stop") != 0 && strcmp(arg, "status") != 0) {
      out.println("audio_test,result=fail,reason=stop_charging_first"); return;
    }
    beginI2c();
    if (strcmp(arg, "stop") == 0) AudioOutputTest::stop(out);
    else if (strcmp(arg, "status") == 0) AudioOutputTest::status(out);
    else AudioOutputTest::start(arg, out);
  }
  else if(arg && !strcmp(command,"power-sample")) powerSample(arg,out);
  else if(arg && strcmp(command,"volume")==0) {
    if(!strcmp(arg,"mute")||!strcmp(arg,"unmute")||!strcmp(arg,"toggle")){
      AudioOutputTest::setMuted(!strcmp(arg,"toggle")?!AudioOutputTest::muted():!strcmp(arg,"mute"));
      out.print("volume,step=");out.print(AudioOutputTest::volumeStep());out.print(",muted=");out.println(AudioOutputTest::muted()?1:0);return;
    }
    char* end=nullptr;const unsigned step=strtoul(arg,&end,10);
    if(!end || *end || !AudioOutputTest::setVolume(step))out.println("volume,result=refused,reason=use_0_to_16");
    else {out.print("volume,step=");out.println(step);}
  }
  else if(arg && strcmp(command,"memtaps")==0){char* end=nullptr;unsigned taps=strtoul(arg,&end,10);if(!end||*end||taps>16||AudioOutputTest::active()){out.println("memory,result=refused");return;}SynthEngine::memoryForNextPrepare(taps);out.print("memory,next_taps=");out.println(taps);}
  // A/B timing of the FX rack's left/right core split; output is identical.
  else if(arg && strcmp(command,"racksplit")==0){if(strcmp(arg,"on")&&strcmp(arg,"off")){out.println("racksplit,result=refused,reason=use_on_or_off");return;}SynthRack::split(!strcmp(arg,"on"));out.print("racksplit,state=");out.println(arg);}
  else if(arg && strcmp(command,"fxmask")==0) {
    char* end=nullptr; const unsigned mask=strtoul(arg,&end,10);
    if(!end || *end || mask>63 || AudioOutputTest::active()) {out.println("effects,result=refused,reason=stop_audio_or_invalid_mask");return;}
    SynthEngine::effectsForNextPrepare(mask);out.print("effects,next_mask=");out.println(mask);
  }
  else if(arg && strcmp(command,"sampler")==0){
    if(!strcmp(arg,"status")){samplerLoadingStatus(out);return;}
    if(!strcmp(arg,"cache")){
      const uint32_t began=millis();
      const bool ok=SamplerEngine::savePianoCache([](void* p){AudioOutputTest::stop(*static_cast<Stream*>(p),"sampler_cache");SynthEngine::stop();},&out);
      out.print("sampler,cache=");out.print(ok?"ok":"failed");out.print(",ms=");out.print(millis()-began);const auto gain=SamplerEngine::outputGain();out.print(",peak=");out.print(gain.peak,4);out.print(",minimum_gain=");out.print(gain.minimum,4);out.print(",limited_blocks=");out.print(gain.limitedBlocks);out.print(",error=");out.println(SamplerEngine::error());return;
    }
    if(AudioOutputTest::active()||SamplerEngine::ready()){out.println("sampler,result=refused,reason=stop_audio_first");return;}
    if(!strcmp(arg,"piano")||!strcmp(arg,"patch")){SamplerEngine::selectPiano(!strcmp(arg,"piano"));out.print("sampler,source=");if(SamplerEngine::selectedInstrument()>1){out.print(!strncmp(SamplerEngine::selectedPath(),"/@flash/",8)?"flash_library_":"sd_library_");out.println(SamplerEngine::selectedInstrument());}else out.println(SamplerEngine::pianoSelected()?"kw_compact":"active_patch");}
    else if(!strcmp(arg,"inspect")){char directory[240];if(SamplerEngine::discoverPiano(directory,sizeof(directory))){out.print("sampler,piano_samples=");out.println(directory);}else{out.print("sampler,piano_error=");out.println(SamplerEngine::error());}}
    else out.println("error,sampler_source");
  }
  else if (arg && strcmp(command, "engine") == 0) {
    if (strcmp(arg,"prep-status")==0) {
      const auto prep=SynthEngine::preparation();
      out.print("engine_prepare,engine=");out.print(SynthEngine::name());
      out.print(",setup_us=");out.print(prep.setupUs);out.print(",warmup_us=");out.print(prep.warmupUs);
      out.print(",warmup_blocks=");out.print(prep.warmupBlocks);out.print(",finalize_us=");out.print(prep.finalizeUs);
      out.print(",warmup_allocations=");out.println(prep.warmupAllocations);
      return;
    }
    if (strcmp(arg, "status") == 0) {
      AudioOutputTest::status(out);
      const auto stats = SynthEngine::telemetry();
      out.print("engine_expression,held_limit=");out.print(stats.heldLimit);out.print(",voice_slots=");out.print(stats.voiceSlots);out.print(",held_peak=");out.print(stats.heldPeak);out.print(",active_peak=");out.print(stats.activePeak);out.print(",retunes="); out.print(stats.retunes);
      out.print(",bends="); out.print(stats.bends);
      out.print(",pressures="); out.print(stats.pressures);
      out.print(",rejected="); out.print(stats.rejected);
      out.print(",event_max_us="); out.print(stats.maxEventUs);
      out.print(",overlay_code_bytes=");out.print(stats.overlayCodeBytes);
      out.print(",exciter_image=");out.print(stats.exciter);out.print(",exciter_loads=");out.print(stats.exciterLoads);out.print(",exciter_load_us=");out.print(stats.exciterLoadUs);
      out.print(",workspace_bytes=");out.print(stats.workspaceBytes);
      out.print(",workspace_used_bytes=");out.print(stats.workspaceUsedBytes);
      out.print(",model_memory_bytes="); out.print(stats.modelMemoryBytes);
      out.print(",model_delay_allocations="); out.print(stats.modelDelayAllocations);
      out.print(",model_bass_loans=");out.print(stats.modelBassLoans);
      out.print(",bounded_samples="); out.print(stats.boundedSamples);
      out.print(",modulation_mask=");out.print(stats.modulationMask);
      out.print(",modulation_blocks=");out.print(stats.modulationBlocks);
      out.print(",body_blocks=");out.print(stats.bodyBlocks);out.print(",body_peak=");out.print(stats.bodyPeak,6);
      out.print(",pin_hits=");out.print(stats.pinHits);out.print(",wander_blocks=");out.print(stats.wanderBlocks);
      out.print(",lower_at_peak_us=");out.print(stats.lowerUs);
      out.print(",upper_at_peak_us=");out.print(stats.upperUs);
      out.print(",join_at_peak_us=");out.print(stats.joinUs);
      out.print(",body_at_peak_us=");out.print(stats.bodyUs);
      out.print(",rack_at_peak_us=");out.print(stats.rackUs);
      out.print(",sample_tier_blocks=");out.print(stats.sampleTierBlocks);
      out.print(",stage_peak_us=");out.print(stats.stagePeakUs);out.print(",stage_peak_block=");out.print(stats.stagePeakBlock);out.print(",settle_at_peak_us=");out.print(stats.settleAtPeakUs);out.print(",physics_at_peak_us=");out.print(stats.physicsAtPeakUs);out.print(",mix_at_peak_us=");out.print(stats.mixAtPeakUs);
      out.print(",quality_tier=");out.print(stats.qualityTier);out.print(",shed_tails=");out.print(stats.shedTails);out.print(",steals=");out.print(stats.steals);out.print(",sample_blocks=");out.print(stats.sampleBlocks);out.print(",sample_frames=");out.print(stats.sampleFrames);out.print(",sample_crc=");out.print(stats.sampleCrc);out.print(",sample_enabled=");out.print(stats.sampleEnabled);
      out.print(",contact_collisions="); out.print(stats.contactCollisions);
      out.print(",limited_blocks="); out.print(stats.limitedBlocks);
      out.print(",limiter_min_gain="); out.print(stats.limiterMinimumGain);
      out.print(",normalization_gain="); out.print(stats.normalizationGain);
      out.print(",psram_taps=");out.print(stats.psramTaps);out.print(",psram_bytes=");out.print(stats.psramBytes);out.print(",psram_blocks=");out.print(stats.psramBlocks);out.print(",psram_mean_us=");out.print(stats.psramBlocks?uint32_t(stats.psramTotalUs/stats.psramBlocks):0);out.print(",psram_max_us=");out.print(stats.psramMaxUs);
      out.print(",fx_order=");out.print(stats.fxOrder);out.print(",fx_blocks=");out.print(stats.fxBlocks);out.print(",fx_input_peak=");out.print(stats.fxInputPeak);
      for(unsigned i=0;i<SynthFx::kEffects;++i){out.print(",fx_peak_");out.print(i+1);out.print("=");out.print(stats.fxPeaks[i]);}
      out.print(",limiter_input_peak="); out.print(stats.limiterInputPeak);
      out.print(",bend_semitones="); out.println(stats.bendSemitones);
      const auto sampler=SamplerEngine::telemetry();
      out.print("sampler,notes=");out.print(sampler.notes);out.print(",steals=");out.print(sampler.steals);out.print(",held_peak=");out.print(sampler.heldPeak);out.print(",active_peak=");out.print(sampler.activePeak);out.print(",starved=");out.print(sampler.starved);out.print(",rejected=");out.print(sampler.rejected);out.print(",level_changes=");out.print(sampler.levelChanges);out.print(",pcm_bytes=");out.print(sampler.pcmBytes);out.print(",sram_bytes=");out.print(sampler.sramBytes);out.print(",load_ms=");out.print(sampler.loadMs);out.print(",stage_max_us=");out.print(sampler.stageMax);out.print(",core0_max_us=");out.print(sampler.core0Max);out.print(",core1_max_us=");out.print(sampler.core1Max);out.print(",page_reads=");out.print(sampler.pageReads);out.print(",read_bytes=");out.print(sampler.readBytes);out.print(",read_max_us=");out.print(sampler.readMaxUs);out.print(",crc_errors=");out.print(sampler.crcErrors);out.print(",evictions=");out.print(sampler.evictions);out.print(",queue_overflows=");out.print(sampler.queueOverflows);out.print(",first_miss_zone=");out.print(sampler.firstStarvedZone);out.print(",first_miss_frame=");out.print(sampler.firstStarvedFrame);out.print(",poll_max_us=");out.print(sampler.pollMaxUs);out.print(",verify_max_us=");out.print(sampler.verifyMaxUs);out.print(",plan_max_us=");out.print(sampler.planMaxUs);out.print(",dma_pages=");out.print(sampler.dmaPages);out.print(",head_pages=");out.print(sampler.headPages);out.print(",cache_pages=");out.print(sampler.cachePages);out.print(",payload_pages=");out.print(sampler.payloadPages);out.print(",post_mix_max_us=");out.print(sampler.postMixMaxUs);out.print(",rack_max_us=");out.print(sampler.rackMaxUs);out.print(",key_damper_updates=");out.print(sampler.keyDamperUpdates);out.print(",tuning_steps=");out.print(sampler.tuningSteps);out.print(",tuning_revision=");out.print(sampler.tuningRevision);out.print(",resonance_peak=");out.print(sampler.resonancePeak,6);out.print(",accent_clips=");out.print(sampler.accentClips);out.print(",accent_bytes=");out.print(sampler.accentBytes);static const char* names[]={",pedal_down_clips=",",pedal_up_clips=",",key_return_clips=",",string_release_clips="};for(unsigned i=0;i<4;++i){out.print(names[i]);out.print(sampler.accentStarts[i]);}const auto lifetime=SamplerEngine::lifetimeStatus();out.print(",arenas=");out.print(lifetime.arenas);out.print(",kernel_builds=");out.print(lifetime.kernelBuilds);out.print(",kernel_prepare_us=");out.print(lifetime.kernelPrepareUs);out.print(",instrument_loads=");out.print(lifetime.instruments);out.print(",engine_stops=");out.print(lifetime.stops);out.print(",source=");if(SamplerEngine::selectedInstrument()>1){out.print(!strncmp(SamplerEngine::selectedPath(),"/@flash/",8)?"flash_library_":"sd_library_");out.println(SamplerEngine::selectedInstrument());}else out.println(SamplerEngine::pianoSelected()?"kw_compact":"active_patch");

      if(!strcmp(SynthEngine::name(),"wavetable")){const auto w=WavetableEngine::telemetry();
        out.print("wavetable,notes=");out.print(w.notes);out.print(",rejected=");out.print(w.rejected);out.print(",steals=");out.print(w.steals);out.print(",shed=");out.print(w.shed);
        out.print(",held_peak=");out.print(w.heldPeak);out.print(",active_peak=");out.print(w.activePeak);out.print(",blocks=");out.print(w.blocks);
        out.print(",render_max_us=");out.print(w.renderMaxUs);out.print(",core0_max_us=");out.print(w.core0MaxUs);out.print(",core1_max_us=");out.print(w.core1MaxUs);
        out.print(",mix_max_us=");out.print(w.mixMaxUs);out.print(",level_changes=");out.print(w.levelChanges);out.print(",limited_blocks=");out.print(w.limitedBlocks);
        out.print(",limiter_min_gain=");out.print(w.limiterMinimumGain,4);out.print(",table_bytes=");out.print(w.tableBytes);out.print(",work_bytes=");out.print(w.workBytes);
        out.print(",tuning_revision=");out.print(w.tuningRevision);out.print(",tuning_steps=");out.print(w.tuningSteps);out.print(",attack_frames=");out.print(w.attackFrames);out.print(",attack_crc=");out.print(w.attackCrc);
        out.print(",prepare_ms=");out.print(w.prepareMs);out.print(",asset_media=");out.println(WavetableStore::selectedMedia());}
      const auto music=AudioUpdater::musicStats();
      out.print("music_transport,frames=");out.print(music.frames);
      out.print(",events=");out.print(music.events);out.print(",notes=");out.print(music.notes);
      out.print(",controls=");out.print(music.controls);out.print(",errors=");out.print(music.errors);
      out.print(",receive_max_us=");out.print(music.receiveMaxUs);out.print(",queue_max=");out.print(music.queueMax);
      out.print(",notes_per_block_max=");out.print(music.notesPerBlockMax);out.print(",note_wait_max_us=");out.print(music.noteWaitMaxUs);
      out.print(",dispatch_max_us=");out.print(music.dispatchMaxUs);out.print(",control_wait_max_us=");out.print(music.controlWaitMaxUs);
      out.print(",coalesced=");out.print(music.coalesced);out.print(",underrun_notes=");out.println(music.underrunNotes);
      return;
    }
    if (strcmp(arg, "stop") == 0) { AudioOutputTest::stop(out); return; }
    SynthEngine::Sound sound;
    if (strcmp(arg, "physical-live") == 0) sound = SynthEngine::Sound::Physical;
    else if(strcmp(arg,"sampler-live")==0)sound=SynthEngine::Sound::Sampler;
    else if(strcmp(arg,"wavetable-live")==0)sound=SynthEngine::Sound::Wavetable;
    else { out.println("error,engine_sound"); return; }
    if(BatteryWake::automaticActive())BatteryWake::stop();
    if (BatteryWake::active()) { out.println("engine,result=refused,reason=stop_charging_first"); return; }
    AudioOutputTest::stop(out, "synth_load");
    // Leave substantial SRAM for the updater, USB and the bounded DSP setup.
    if (freeSramBytes() < 128 * 1024) { out.println("engine,result=fail,reason=sram_headroom"); return; }
    // I2S allocates its DMA buffers with new[], which aborts the chip on
    // failure, after the engine has prepared. Hold their space during
    // preparation so an engine that fills the heap fails gracefully instead.
    // Volatile: the compiler removes an allocation that is only freed, and
    // did, so the buffers used to land above the engine instead.
    void* volatile i2sReserve=malloc(kI2sReserveBytes);
    if(!i2sReserve){out.println("engine,result=fail,reason=i2s_headroom");return;}
    if (!SynthEngine::prepare(sound)) { free(i2sReserve); out.print("engine,result=fail,reason=prepare,stage=");out.print(FailureProbe::stage);out.print(",free_at_failure=");out.print(failureFree);out.print(",largest_at_failure=");out.print(failureLargest);out.print(",workspace_at_failure=");out.print(failureWorkspace);printStartTrace(out);out.print(",sampler_error=");out.println(SamplerEngine::error()); return; }
    beginI2c();
    out.print("engine,sound="); out.print(SynthEngine::name());
    out.print(",free_sram_bytes="); out.print(freeSramBytes());
    out.print(",workspace_available_bytes=");out.print(EngineMemory::capacity()-EngineMemory::usedBytes());printStartTrace(out);
    out.println(sound==SynthEngine::Sound::Wavetable?",voices=8,tail_slots=2,fx=rack,output=auto":sound==SynthEngine::Sound::Sampler?",voices=16,tail_slots=4,fx=none,output=auto":",voices=8,tail_slots=2,fx=rack,output=auto");
    {
      // The output's buffers stay allocated across warm switches. Above this
      // engine they would split the heap for a larger one. With every other
      // span plugged they take the reserve's place, the lowest block in the heap.
      HeapPlug plug;
      free(i2sReserve);
      AudioOutputTest::startSource(synthSource(), "stereo", out);
    }
  }
  else if (strcmp(command, "wtbench") == 0) WavetableBench::command(arg, out);
  else if (strcmp(command, "wt") == 0) wavetableCommand(arg, out);
  else if (arg && strcmp(command, "battery") == 0 && strcmp(arg, "wake") == 0) wakeBattery(out);
  else if (arg && strcmp(command, "battery") == 0 && strcmp(arg, "status") == 0) {
    BatteryWake::status(out);
    fuelGauge(out);
  }
  else if (!arg && strcmp(command, "help") == 0) help(out);
  else if (!arg && strcmp(command, "status") == 0) status(out);
  else if (!arg && strcmp(command, "stack") == 0) stackStatus(out);
  else if (!arg && strcmp(command, "bake") == 0) {
    const auto& b = WavetableEngine::bakeTiming;
    out.print("audio_bake,count="); out.print(b.count); out.print(",last_us="); out.print(b.lastUs);
    out.print(",max_us="); out.print(b.maxUs); out.print(",frames="); out.println(b.frames);
  }
  else if (!arg && strcmp(command, "assets") == 0) AssetLibrary::status(out);
  else if (arg && strcmp(command, "stack") == 0 && strcmp(arg, "render") == 0) {AudioOutputTest::measureRenderStack(!AudioOutputTest::measuringRenderStack());stackStatus(out);}
  else if (strcmp(command, "heap") == 0 && (!arg || strcmp(arg, "dump") == 0)) heapStatus(out, arg != nullptr);
  else if (!arg && strcmp(command, "inputs") == 0) inputs(out);
  else if (!arg && strcmp(command, "i2c") == 0) probeI2c(out);
  else if (arg && strcmp(command, "i2c") == 0 && strcmp(arg, "slow") == 0) probeI2c(out, true);
  else if (!arg && strcmp(command, "fuel") == 0) fuelGauge(out);
  else if (arg && strcmp(arg, "test") == 0 && strcmp(command, "psram") == 0) testPsram(out);
  else if (arg && strcmp(arg, "test") == 0 && strcmp(command, "sd") == 0) testSd(out);
  else if (!arg && strcmp(command, "bootloader") == 0) {
    BatteryWake::stop();
    AudioOutputTest::stop(out, "bootloader");
    out.println("bootloader,rebooting_audio");
    out.flush();
    delay(25);
    rp2040.rebootToBootloader();
  } else out.println("error,unknown_command");
}
}  // namespace

namespace AudioBringup {
uintptr_t stackFloor(){return stackFloorAddress;}
void repaintStack(uintptr_t top){
  if(!stackBase||top<=stackFloorAddress+64)return;
  const unsigned words=std::min<unsigned>(stackWords,unsigned((top-64-stackFloorAddress)/sizeof(uint32_t)));
  StackWatermark::paint(stackBase,words);
}
unsigned stackUntouched(){return stackBase?StackWatermark::untouched(stackBase,stackWords)*sizeof(uint32_t):0;}
}
namespace AudioBringup {
MusicalSpi::Instrument liveInstrument() {
  switch (SynthEngine::sound()) {
    case SynthEngine::Sound::Physical: return MusicalSpi::Instrument::Physical;
    case SynthEngine::Sound::Wavetable: return MusicalSpi::Instrument::Wavetable;
    case SynthEngine::Sound::Sampler: return MusicalSpi::Instrument::Sampler;
    default: return MusicalSpi::Instrument::None;
  }
}
AudioUpdateProtocol::WarmFailure warmEngine(MusicalSpi::Instrument target, const SamplerStore::Source& sampler, Stream& out) {
  using Instrument = MusicalSpi::Instrument;
  using Sound = SynthEngine::Sound;
  using Failure = AudioUpdateProtocol::WarmFailure;
  if (!AudioOutputTest::pausedForSwitch()) return Failure::OutputNotPaused;
  AudioOutputTest::releasePausedSource();
  AudioOutputTest::refill();
  const auto sound = target == Instrument::Physical ? Sound::Physical :
                     target == Instrument::Sampler ? Sound::Sampler : Sound::Wavetable;
  SamplerStore::Source previousSampler;
  if (target==Instrument::Sampler) {
    previousSampler.id=SamplerEngine::selectedInstrument();
    snprintf(previousSampler.path,sizeof(previousSampler.path),"%s",SamplerEngine::selectedPath());
    SamplerEngine::selectInstrument(sampler.id,sampler.path);
  }
  const bool prepared=SynthEngine::prepare(sound, AudioOutputTest::refill);
  if (prepared && AudioOutputTest::stageSource(synthSource())) return Failure::None;
  if (!prepared) { refusedFree = freeSramBytes(); refusedCount = heapSpans(refusedSpans); }
  AudioOutputTest::stop(out, "switch_prepare_failed");
  SynthEngine::stop();
  if (target==Instrument::Sampler) SamplerEngine::selectInstrument(previousSampler.id,previousSampler.path);
  return prepared ? Failure::OutputStage : Failure::EnginePrepare;
}
void diagnostic(char* command, Stream& out) {
  const char* token = command + strspn(command, " \t");
  if (strncmp(token, "bootloader", 10) == 0 && (token[10] == 0 || token[10] == ' ' || token[10] == '\t')) { out.println("error,use_main_updater_for_audio_recovery"); return; }
  dispatch(command, out);
}
void begin() {
  FailureProbe::hook = noteFailure; FailureProbe::markHook = noteMark;
  paintCore0Stack();
  BatteryWake::begin();
  output(kPinAudioIrq, false);
  output(kPinSdCs, true);
  output(kPinDacBclk, false);
  output(kPinDacWclk, false);
  output(kPinDacData, false);
  pinMode(kPinMainMiso, INPUT);  // Do not drive the shared SPI return until selected.
  pinMode(kPinMainMosi, INPUT);
  pinMode(kPinMainSck, INPUT);
  pinMode(kPinMainCs, INPUT);
  pinMode(kPinMainIrq, INPUT);
  pinMode(kPinChargerStatus, INPUT);
  for (uint8_t pin : {kPinJoystickButton, kPinVolumeDown, kPinMute, kPinVolumeUp, kPinCardDetect}) {
    pinMode(pin, INPUT_PULLUP);
  }
  analogReadResolution(12);
  Serial.begin(HexBoardHardware::kSerialBaud);
  // Library state that is allocated on first use and never freed must sit at
  // the bottom of the heap. Wavetable leaves about 3 KB spare, so one small
  // block between an earlier engine's allocations stops it from fitting until
  // reset. The C library's random state is one; `audio heap` shows any other.
  (void)rand();
  AudioOutputTest::prime();
  // Main SPI and storage readiness must not depend on a USB serial host.
  beginI2c();
  BatteryMonitor::begin();
  AudioUpdater::begin();
  // The on-board pickers' names, read from storage now so playing never waits on it.
  AssetLibrary::begin();
  help(Serial);
  status(Serial);
}

void loop() {
  BatteryWake::service(Serial);
  AudioOutputTest::service(Serial);
  AudioUpdater::service();
  AudioPowerLab::serviceUsb();
  SamplerEngine::service();
  // Storage work can consume the next buffer opportunity. Refill immediately
  // without repeating codec/ADC/updater housekeeping before servicing USB.
  if(SamplerEngine::ready()){
    AudioOutputTest::refill();
    // The refill can render a full block while SD DMA completes. Publish that
    // page/start the next read now, before the next loop's audio refill, so
    // card service never waits behind two consecutive render opportunities.
    SamplerEngine::service();
  }
  while (Serial.available()) {
    const char c = static_cast<char>(Serial.read());
    if (c == '\r') continue;
    if (c == '\n') {
      g_line[g_length] = '\0';
      if (g_overflow) Serial.println("error,command_too_long");
      else if(!strncmp(g_line,"lab ",4))AudioPowerLab::submit(g_line+4,AudioUpdater::musicActive(),Serial);
      else dispatch(g_line, Serial);
      g_length = 0;
      g_overflow = false;
      return;
    }
    if (g_length + 1 < sizeof(g_line)) g_line[g_length++] = c;
    else g_overflow = true;
  }
}
}  // namespace AudioBringup
