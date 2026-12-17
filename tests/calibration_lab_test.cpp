#include "../src/app/calibration_lab.cpp"
#include <cassert>
#include <string>
#include <vector>
#include <iostream>
static bool held = false, rail = false;
static unsigned finishes = 0, cancellations = 0;
static std::vector<std::vector<uint8_t>> sent;
namespace SerialConsole {
void calibrationCommand(char* command, Stream& out) {
  if (!strcmp(command, "capture config")) { for (unsigned i = 0; i < 700; ++i) out.print("x"); }
  else if (!strcmp(command, "cal live")) out.println("cal,raw,2048");
  else if (!strcmp(command, "cal progress")) out.println("cal,peaks,0");
  else if (!strcmp(command, "cal lights rest")) { rail = true; out.println("cal,lights"); }
  else if (!strcmp(command, "led power on")) { rail = true; out.println("led,status,power=1"); }
  else if (!strcmp(command, "cal save")) out.println("cal,save");
  else if (!strcmp(command, "velocity save 3")) out.println("velocity,save");
  else out.println("error,calibration_command");
}
}
namespace MidiTransport {
unsigned space = 1024;
unsigned available() { return space; }
bool sysex(const uint8_t* bytes, size_t n) { sent.emplace_back(bytes, bytes + n); return true; }
}
namespace MidiOutput { bool anyHeld() { return held; } }
namespace ThresholdStrike {
Config config() { return {}; }
// A linear pressure curve, so traced digits read as the values they came from.
const HallPressureCurve& pressureCurve() { static HallPressureCurve linear; return linear; }
ManualCurveSnapshot manualCurve() { return {}; }
void setEventObserver(void (*)(const HallVelocityEvent&)) {}
void cancelManualCalibration() { ++cancellations; }
}
namespace LedDiagnostics {
void setPowerEnabled(bool on) { rail = on; }
void setPowerLeaseMs(uint32_t) {}
}
namespace Calibration {
const KeyCalibration& key(uint16_t) { static KeyCalibration value; return value; }
CalibrationSummary summary() { return {}; }
const char* statusText() { return "ready"; }
bool finish() { ++finishes; return true; }
bool travel16(uint16_t, uint16_t, uint16_t& out) { out = 65535; return true; }
}
static std::vector<HallPressureTrace> traces;
static int16_t watched = -2;
namespace HallScannerRuntime {
bool copyLatestFrame(HallScanFrame& out) { out.frame_id = 123; return true; }
bool watchPressure(int16_t key) { watched = key; return true; }
int16_t watchedPressure() { return watched < 0 ? -1 : watched; }
bool popPressureTrace(HallPressureTrace& out) { if (traces.empty()) return false; out = traces.front(); traces.erase(traces.begin()); return true; }
uint32_t droppedPressureTraces() { return 2; }
}
std::vector<uint8_t> payload(uint32_t token, unsigned operation, const char* text = nullptr) {
  std::vector<uint8_t> p{1, 0, 0, 0, 0, uint8_t(operation)};
  encode(p.data() + 1, token, 4);
  if (text) p.insert(p.end(), text, text + strlen(text));
  return p;
}
std::string ask(std::vector<uint8_t> p, bool canAcquire = true) {
  sent.clear(); CalibrationLab::request(12, p.data(), p.size(), canAcquire);
  while (replyPending) CalibrationLab::service();
  std::string out; unsigned offset = 0;
  for (const auto& frame : sent) {
    assert(frame.size() <= 143 && frame[5] == 0x33 && number(frame.data() + 6, 2) == 12);
    assert(number(frame.data() + 10, 2) == offset);
    out.append(frame.begin() + 14, frame.end() - 1); offset = out.size();
  }
  assert(!sent.empty() && sent.back()[9] == 1);
  return out;
}
int main() {
  assert(ask(payload(1, 0), false).find("error,") == 0);
  assert(!CalibrationLab::active());
  assert(ask(payload(1, 0)) == "lab,ready\r\n");
  assert(ask(payload(2, 0)).find("error,") == 0);
  assert(ask(payload(1, 1, "capture config")).size() == 700 && sent.size() == 6);
  auto p = payload(1, 1, "capture config");
  CalibrationLab::request(12, p.data(), p.size(), true); MidiTransport::space = 599;
  auto before = sent.size(); CalibrationLab::service(); assert(sent.size() == before);
  MidiTransport::space = 1024; while (replyPending) CalibrationLab::service();
  held = true; assert(ask(payload(1, 1, "led power on")).find("release_keys_first") != std::string::npos);
  assert(ask(payload(1, 1, "cal start")).find("release_keys_first") != std::string::npos);
  // Saves the player asks for run with keys held.
  assert(ask(payload(1, 1, "cal save")) == "cal,save\r\n");
  assert(ask(payload(1, 1, "velocity save 3")) == "velocity,save\r\n");
  // LED color calibration was removed: its old save is no longer an explicit save.
  assert(ask(payload(1, 1, "led color save")).find("release_keys_first") != std::string::npos);
  assert(ask(payload(1, 1, "velocity saved")).find("release_keys_first") != std::string::npos);
  assert(ask(payload(1, 1, "cal live")) == "cal,raw,2048\r\n");
  assert(ask(payload(1, 1, "cal progress")) == "cal,peaks,0\r\n");
  assert(ask(payload(1, 1, "cal lights rest")) == "cal,lights\r\n");
  held = false; ask(payload(1, 1, "led power on")); assert(rail);
  assert(ask(payload(1, 1, "capture arm 61")).find("error,") == 0);
  p = payload(1, 2); p.push_back(0); p.push_back(0);
  assert(ask(p).find("error,calibration_operation") == 0);
  HallVelocityEvent event; event.type = HallVelocityEventType::NoteOn; event.velocity = 90;
  event.measurement=123456;
  for (unsigned i = 0; i < 40; ++i) observe(event);
  assert(dropped == 8); p = payload(1, 3); p.push_back(0); p.push_back(61);
  const auto liveEvents=ask(p);
  assert(liveEvents.find("lab,dropped=8") != std::string::npos && eventCount == 16);
  assert(liveEvents.find("velocity,0,90,0,0,0,0,0,0,123456\n") != std::string::npos);
  // No pressure trace until a developer asks for one.
  assert(watched == -2 && liveEvents.find("ptrace") == std::string::npos);
  watched = 61;
  // The watched key's frames follow, six 6-bit digits each, with a new line
  // at each frame gap or sent change; other keys' leftover records are skipped.
  auto trace = [](uint32_t frame, uint16_t key, uint16_t value, uint16_t sent = 0x1234) {
    HallPressureTrace t; t.frame_id = frame; t.key_id = key; t.raw = 0xabc; t.input16 = value;
    t.smoothed16 = value / 2; t.sent16 = sent; t.active = true; return t;
  };
  traces = {trace(9, 5, 1), trace(100, 61, 0x2000), trace(101, 61, 0x2002), trace(103, 61, 0xffff), trace(104, 61, 0xffff, 0x1235)};
  const auto traced = ask(p);
  // 0x2000 = 2,0,0 and 0x1000 = 1,0,0; 0x2002 = 2,0,2 and 0x1001 = 1,0,1; 0xffff = ?oo; 0x7fff = 7oo.
  assert(traced.find("psent,61,100,4660\n") != std::string::npos);
  assert(traced.find("ptrace,61,100,200100202101\r\n") != std::string::npos);
  assert(traced.find("ptrace,61,103,?oo7oo\r\npsent,61,104,4661\nptrace,61,104,?oo7oo\r\n") != std::string::npos);
  assert(traced.find("ptrace_dropped,2\r\n") != std::string::npos && traces.empty());
  eventCount=0;event.type=HallVelocityEventType::NoteOff;observe(event);
  assert(ask(p).find("velocity_off,0,0,0,90,0,0,0,0,123456\n") != std::string::npos);
  fake_millis += 5000; CalibrationLab::service(); assert(!CalibrationLab::active() && !rail && watched == -1);
  assert(ask(payload(1, 1, "capture config")).find("error,") == 0);
  std::cout << "Calibration SysEx ownership, pacing, bounded live events, lease and load guard passed\n";
}
