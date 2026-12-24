#include "calibration_lab.h"
#include "serial_console.h"
#include "threshold_strike.h"
#include "midi_output.h"
#include "midi_transport.h"
#include "led_diagnostics.h"
#include "../calibration/calibration.h"
#include "../calibration/linearization_lut.h"
#include "../scanner/pressure_mapping.h"
#include <cstring>
#include <cstdio>
#include <new>

namespace {
constexpr unsigned replyCapacity = 4096, pieceCapacity = 128, eventCapacity = 32;
constexpr uint32_t leaseMs = 5000;
uint32_t owner = 0, lastRequest = 0, dropped = 0;
bool ledOwned = false, hallOwned = false, replyPending = false, finishAbandonedHall = false;
uint16_t replyTransaction = 0;
unsigned replyCursor = 0, eventCount = 0;
class Reply : public Stream {
 public:
  uint8_t bytes[replyCapacity];
  unsigned size = 0;
  bool overflow = false;
  void reset() { size = 0; overflow = false; }
  int available() override { return 0; }
  int read() override { return -1; }
  int peek() override { return -1; }
  void flush() override {}
  size_t write(uint8_t byte) override {
    if (byte >= 128 || size == replyCapacity) { overflow = true; return 0; }
    bytes[size++] = byte; return 1;
  }
};
// Diagnostic workspace: allocated by the first lab request and released once
// the lab is closed and its last reply has been sent.
// Allocated while a host holds the lab. The command text lives here, not on
// the stack: requests run in the web job on main core 0's ~3.6 KiB stack.
struct Workspace { Reply reply; HallVelocityEvent events[eventCapacity]; char command[192]; };
Workspace* lab = nullptr;
uint32_t number(const uint8_t* p, unsigned n) {
  uint32_t value = 0; for (unsigned i = 0; i < n; ++i) value = value * 128 + p[i]; return value;
}
void encode(uint8_t* p, uint32_t value, unsigned n) {
  while (n) { p[--n] = value & 127; value >>= 7; }
}
void observe(const HallVelocityEvent& event) {
  if (!owner || !lab || (event.type != HallVelocityEventType::NoteOn && event.type != HallVelocityEventType::NoteOff)) return;
  if (eventCount == eventCapacity) { ++dropped; return; }
  lab->events[eventCount++] = event;
}
void formatEvent(const HallVelocityEvent& event) {
  char line[128];
  if (event.type == HallVelocityEventType::NoteOff)
    snprintf(line, sizeof(line), "velocity_off,%u,%lu,%u,%u,%lu,%lu,%lu,%u,%lu\n", event.key_id,
      static_cast<unsigned long>(event.frame_id), event.travel16, event.velocity,
      static_cast<unsigned long>(event.cross_us), static_cast<unsigned long>(event.low_t_us),
      static_cast<unsigned long>(event.high_t_us), event.flags, static_cast<unsigned long>(event.measurement));
  else if (event.engine)
    snprintf(line, sizeof(line), "engine,%u,%u,%u,%lu,%lu,%u,%lu\n", event.key_id, event.velocity,
      event.engine, static_cast<unsigned long>(event.measurement), static_cast<unsigned long>(event.duration_us),
      event.travel16, static_cast<unsigned long>(event.frame_id));
  else
    snprintf(line, sizeof(line), "velocity,%u,%u,%lu,%lu,%lu,%u,%lu,%u,%lu\n", event.key_id, event.velocity,
      static_cast<unsigned long>(event.cross_us), static_cast<unsigned long>(event.low_t_us),
      static_cast<unsigned long>(event.high_t_us), event.travel16,
      static_cast<unsigned long>(event.frame_id), event.flags, static_cast<unsigned long>(event.measurement));
  lab->reply.print(line);
}
// Developer tuning only: after `velocity pressure_trace KEY`, every scanner
// frame of that key since the last poll, compact enough
// for the SysEx link at the full 1,120 frames/s: `ptrace,key,first frame,` then
// six characters per frame, unsmoothed then smoothed pressure after the curve,
// each as three 6-bit digits ('0' + value, most significant first). The value
// sent appears as `psent,key,frame,value` when it changes. A new `ptrace` line
// starts at any frame gap.
void digits(char* out, uint16_t value) {
  out[0] = static_cast<char>('0' + (value >> 12)); out[1] = static_cast<char>('0' + ((value >> 6) & 63)); out[2] = static_cast<char>('0' + (value & 63));
}
uint16_t tracedSent = 0;
int16_t tracedKey = -1;
void tracePressure() {
  auto& reply = lab->reply;
  const int16_t watched = HallScannerRuntime::watchedPressure();
  if (watched < 0) return;
  const unsigned key = static_cast<unsigned>(watched);
  if (tracedKey != static_cast<int16_t>(key)) { tracedKey = key; tracedSent = 0xffff; }
  const HallPressureCurve& curve = ThresholdStrike::pressureCurve();
  HallPressureTrace trace;
  uint32_t next = 0;
  unsigned count = 0;
  char group[8] = {};
  char line[48];
  // Leave room for the records that follow; one poll at 12 Hz is ~95 frames.
  while (reply.size + 80 < replyCapacity - 400 && HallScannerRuntime::popPressureTrace(trace)) {
    if (trace.key_id != key) continue;
    if (trace.sent16 != tracedSent) {
      if (count) { reply.println(); count = 0; }
      snprintf(line, sizeof(line), "psent,%u,%lu,%u\n", key, static_cast<unsigned long>(trace.frame_id), trace.sent16);
      reply.print(line); tracedSent = trace.sent16;
    }
    if (!count || trace.frame_id != next) {
      if (count) reply.println();
      snprintf(line, sizeof(line), "ptrace,%u,%lu,", key, static_cast<unsigned long>(trace.frame_id));
      reply.print(line); count = 0;
    }
    digits(group, hallPressureCurve16(trace.input16, curve));
    digits(group + 3, hallPressureCurve16(trace.smoothed16, curve));
    reply.print(group);
    next = trace.frame_id + 1; ++count;
  }
  if (count) reply.println();
  reply.print("ptrace_dropped,"); reply.println(HallScannerRuntime::droppedPressureTraces());
}
// Not inlined into request(): its scan frame copy and line buffers would
// otherwise sit on the stack under every calibration command.
__attribute__((noinline)) void live(unsigned key) {
  auto& reply = lab->reply;
  auto* events = lab->events;
  if (ledOwned) LedDiagnostics::setPowerLeaseMs(10000);
  // Bound the browser monitor independently from musical output. Expose any
  // missed diagnostic records; diagnostic congestion must never steal notes.
  const unsigned count = eventCount > 16 ? 16 : eventCount;
  for (unsigned i = 0; i < count; ++i) formatEvent(events[i]);
  eventCount -= count;
  memmove(events, events + count, eventCount * sizeof(events[0]));
  reply.print("lab,dropped="); reply.println(dropped);
  HallScanFrame frame;
  if (key < 133 && HallScannerRuntime::copyLatestFrame(frame)) {
    const auto c = ThresholdStrike::config();
    uint16_t travel = 0;
    bool valid = Calibration::travel16(key, frame.raw[key], travel);
    const auto& calibration = Calibration::key(key);
    const uint16_t start = HallLinearization::travel16ToAdcDelta(c.pressure_start_travel16);
    const uint16_t end = hallDamperEndAdc(calibration.firm_raw_delta, c.pressure_damper_end16);
    uint16_t pressure = valid ? hallPressureCurve16(c.pressure_mode == HallPressureMode::Damper
      ? hallDamperRawPressure16(frame.raw[key], calibration.baseline, calibration.polarity, start, end)
      : hallPressure16(travel, c.pressure_mode, c.pressure_start_travel16, hallFullTravelEnd(calibration.firm_endpoint, c.pressure_full_end16), c.pressure_damper_end16), ThresholdStrike::pressureCurve()) : 0;
    char line[128];
    snprintf(line, sizeof(line), "pressure,%u,%lu,%lu,%u,%u,%u,%u,%u,%u,%u,%u,%u\n", key,
      static_cast<unsigned long>(frame.frame_id), static_cast<unsigned long>(frame.t_us),
      frame.raw[key], travel, pressure, valid ? 1 : 0, static_cast<unsigned>(c.pressure_mode),
      c.pressure_start_travel16, c.pressure_full_end16, c.pressure_damper_end16, calibration.firm_endpoint);
    reply.print(line);
    snprintf(line, sizeof(line), "pressure_raw,key=%u,start=%u,end=%u,firm=%u,baseline=%u,polarity=%d,ready=%u\n", key, start, end,
      calibration.firm_raw_delta, calibration.baseline, calibration.polarity, valid && end > start && end-start >= 32 ? 1 : 0);
    reply.print(line);
  }
  tracePressure();
}
}  // namespace

namespace CalibrationLab {
bool active() { return owner != 0; }
void stop() {
  ThresholdStrike::setEventObserver(nullptr);
  HallScannerRuntime::watchPressure(-1); tracedKey = -1;
  if (ledOwned) LedDiagnostics::setPowerEnabled(false);
  if (hallOwned && Calibration::summary().active) {
    if (strcmp(Calibration::statusText(), "rest")) Calibration::finish();
    else finishAbandonedHall = true;
  }
  if (owner && ThresholdStrike::manualCurve().calibrating) ThresholdStrike::cancelManualCalibration();
  owner = 0; ledOwned = hallOwned = replyPending = false; eventCount = 0;
}
void request(uint16_t transaction, const uint8_t* p, unsigned n, bool canAcquire) {
  // v1, token U28, operation, operation data. All payload bytes are MIDI-safe.
  if (n < 6 || p[0] != 1) return;
  uint32_t token = number(p + 1, 4);
  uint8_t op = p[5];
  if (replyPending) return;  // Host must await the complete response before sending another request.
  if (!lab && !(lab = new (std::nothrow) Workspace)) return;  // No reply; the host times out.
  auto& reply = lab->reply;
  reply.reset(); replyCursor = 0; replyTransaction = transaction;
  if (!token || (op == 0 ? (!canAcquire || (owner && owner != token)) : owner != token)) {
    reply.println("error,calibration_busy_or_expired");
  } else {
    lastRequest = millis();
    if (op == 0 && n == 6) {
      owner = token; eventCount = dropped = 0; ThresholdStrike::setEventObserver(observe);
      reply.println("lab,ready");
    } else if (op == 4 && n == 6) {
      stop(); reply.println("lab,closed");
    } else if (op == 3 && n == 8) live(number(p + 6, 2));
    else if (op == 1 && n > 6 && n < 198) {
      char* command = lab->command; unsigned size = n - 6; memcpy(command, p + 6, size); command[size] = 0;
      bool ascii = true; for (unsigned i = 0; i < size; ++i) if (command[i] < 32 || command[i] > 126) ascii = false;
      const bool readOnly = !strcmp(command, "capture config") || !strcmp(command, "cal status") || !strcmp(command, "cal progress") || !strcmp(command, "cal live") || !strcmp(command, "cal protected") ||
        !strcmp(command, "velocity status") || !strcmp(command, "scan status") ||
        !strcmp(command, "led status") || !strcmp(command, "led report");
      // Saves the player asks for may run with keys held; they change no detector settings.
      const bool explicitSave = !strcmp(command, "cal save") || !strcmp(command, "velocity save") ||
        !strncmp(command, "velocity save ", 14);
      if (!ascii) reply.println("error,calibration_ascii");
      else if (!readOnly && !explicitSave && strncmp(command, "cal lights ", 11) && strcmp(command, "velocity cal cancel") &&
               strcmp(command, "led power off") && strncmp(command, "velocity pressure_smoothing ", 28) &&
               strncmp(command, "velocity pressure_trace ", 24) && MidiOutput::anyHeld()) reply.println("error,release_keys_first");
      else {
        if (!strncmp(command, "led ", 4) && !readOnly) ledOwned = true;
        if (!strcmp(command, "led power on")) LedDiagnostics::setPowerLeaseMs(10000);
        if (!strcmp(command, "led lease 0")) {
          reply.println("error,led_test_requires_lease"); replyPending = true; return;
        }
        const bool startsHall = !strncmp(command, "cal start", 9);
        if (startsHall) hallOwned = true;
        if (startsHall || !strncmp(command, "cal lights ", 11)) {
          ledOwned = true; LedDiagnostics::setPowerLeaseMs(10000);
        }
        SerialConsole::calibrationCommand(command, reply);
      }
    } else reply.println("error,calibration_operation");
  }
  if (reply.overflow) { reply.reset(); reply.println("error,calibration_reply_overflow"); }
  replyPending = true;
}
void service() {
  if (finishAbandonedHall && strcmp(Calibration::statusText(), "rest")) {
    if (Calibration::summary().active) Calibration::finish();
    finishAbandonedHall = false;
  }
  if (owner && millis() - lastRequest >= leaseMs) { stop(); return; }
  if (!replyPending && !owner && lab) { delete lab; lab = nullptr; }
  if (!replyPending || MidiTransport::available() < 600) return;
  const auto& reply = lab->reply;
  unsigned remaining = reply.size - replyCursor, count = remaining > pieceCapacity ? pieceCapacity : remaining;
  uint8_t frame[9 + 6 + pieceCapacity] = {0xf0, 0x7d, 0x10, 1, 0, 0x33};
  encode(frame + 6, replyTransaction, 2);
  frame[8] = 1; frame[9] = replyCursor + count == reply.size ? 1 : 0;
  encode(frame + 10, replyCursor, 2); encode(frame + 12, reply.size, 2);
  memcpy(frame + 14, reply.bytes + replyCursor, count); frame[14 + count] = 0xf7;
  if (!MidiTransport::sysex(frame, 15 + count)) return;
  replyCursor += count; replyPending = replyCursor != reply.size;
}
}  // namespace CalibrationLab
