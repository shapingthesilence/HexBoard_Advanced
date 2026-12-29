#include "dynamic_tuning.h"
#include "performance_controls.h"
#include "power_control.h"
#include "activity.h"
#include "led_power.h"
#include "power_button.h"
#include "board_bringup.h"
#include "led_diagnostics.h"
#include "midi_output.h"
#include "midi_in.h"
#include "synth_output.h"
#include "sampler_library.h"
#include "charging_policy.h"
#include "web_control.h"
#include "sketchbook.h"
#include "user_settings.h"
#include "device_calibration.h"
#include "performance.h"
#include "../calibration/calibration.h"
#include "../update/automatic_charge.h"
#include "../update/battery_status.h"
#include "../musical/layout.h"
#include "../config/hardware.h"

#include "console_output.h"
#if defined(ARDUINO_ARCH_RP2040)
#define Serial ConsoleOutput::stream()
#endif

namespace PowerControl {
namespace {
PowerButtonTiming button;
bool initialized = false;
bool automaticCharging = true;
bool buttonPressed = false;
// USB attach and detach can pass through H/H briefly. Only a stable reading
// counts as battery power, so a USB board never drops into standby.
constexpr uint32_t kBatteryStableMs = 2000;
bool unattached = false;
uint32_t sourceAt = 0;
bool bootStartPending = true;
bool startingLights = false, startingSound = false;
uint32_t poweredAt = 0;
BatteryPolicy::ChargeCap cap;
BatteryPolicy::Monitor monitor;
BatteryPolicy::DrainWatch drain;
// The saver darkened lights the user had on; a USB return restores them.
bool saverDimmed = false;
Notice card = Notice::None;
uint8_t noticeSerial = 0;
uint32_t noticeAt = 0;
enum class OffReason { None, Button, Idle, Depleted };
OffReason offReason = OffReason::None;
uint32_t offAt = 0;
bool offLocked = false; // The power-off came from a completed button hold.
bool restoreLights = false;
// The physical button can still supply boost after we release the firmware hold.
bool standbyScreenBlack = false;

const char* reasonName(OffReason reason) {
  switch (reason) {
    case OffReason::Button: return "button";
    case OffReason::Idle: return "idle";
    case OffReason::Depleted: return "battery_depleted";
    default: return "none";
  }
}
static_assert(kPowerHoldShowMs + kPowerHoldProgressMs == PowerButtonTiming::kOffHoldMs, "The hold display ends at the off threshold");
void applySleep(uint32_t now) {
  if (LedPower::idle.choice() != settings().sleep) LedPower::idle.setChoice(settings().sleep, now);
}
void rememberVolume() {
  UserSettings::rememberLevels(ListeningLevels::link.levels);
}
bool writeSettings() {
  if (!UserSettings::pending()) return true;
  const bool ok = UserSettings::save();
  Serial.print("power,event=settings_saved,ok="); Serial.println(ok ? 1 : 0);
  return ok;
}
bool onBattery(uint32_t now) { return unattached && now - sourceAt >= kBatteryStableMs; }
void trackSource(uint32_t now) {
  using namespace HexBoardHardware;
  const bool reading = LedPower::battery(digitalRead(kPinUsbCurrentOut1), digitalRead(kPinUsbCurrentOut2));
  if (reading != unattached) {
    unattached = reading;
    sourceAt = now;
    if (!unattached) UserSettings::usbAttached(now);
  }
}
void standby() {
  const char* reason = reasonName(offReason);
  // Battery power decays over milliseconds after the hold is released, and a
  // held button keeps it up: either way the panel must not redraw the menu.
  standbyScreenBlack = unattached;
  startingLights = startingSound = false;
  button.stop(buttonPressed);
  LedDiagnostics::setPowerEnabled(false);
  if (!MidiOutput::enabled()) MidiOutput::panic();
  MidiOutput::setEnabled(false);
  WebControl::endContentPreview();
  // Reset immediately disables charger GPIO, aborts audio and clears its lease.
  // No SPI response is required to turn off; USB permits audio to reboot in standby.
#if defined(ARDUINO_ARCH_RP2040)
  SamplerLibrary::cancel();
#endif
  SynthOutput::cancelPresetJob();
  SynthOutput::cancelRecovery();
  SynthOutput::stop();
  WebControl::restorePerformanceSettings();
  BoardBringup::resetAudio();
  // Last chance before power may go: playback is already stopped.
  writeSettings();
  Sketchbook::standby();
  ListeningLevels::link.load(UserSettings::get().levels);
  BoardBringup::setPowerHold(false);
  automaticCharging = true;
  monitor.reset(); saverDimmed = false; offReason = OffReason::None;
  SynthOutput::fadeOutput(0); // A later instrument start plays at full level.
  Serial.print("power,state=standby,reason=");Serial.print(reason);
  Serial.println(",standby_charge_auto=1,power_hold=0,charger_enabled=0,release_button_to_remove_battery_power=1");
}

unsigned chargeInputBudget() {
  using namespace HexBoardHardware;
  const unsigned source=LedDiagnostics::usbSourceMa();
  if(!source)return 0;
  // Reserve the restore brightness while the rail is still dark at startup.
  const bool opening=(bootStartPending||startingLights)&&UserSettings::get().lights;
  const unsigned restore=opening?LedPower::brightnessBudgetMa(source,UserSettings::get().brightness,kLedCount):0;
  return ChargingPolicy::automaticInputMa(source,
      std::max(restore,LedDiagnostics::chargeReserveMa(source)));
}
void serviceAutomaticCharge() {
  if (!automaticCharging) return;
  // Publish only a budget; the ordinary asynchronous input/music link leases it
  // to audio. No diagnostic transaction, delay or charger work in this callback.
  const auto now=millis();
  const bool capped=cap.update(BatteryStatus::cache.sample(now).percent,settings().chargeLimitPct(),now);
  // A battery fault stops charging until USB is unplugged.
  const unsigned desired=capped||drain.active()?0:chargeInputBudget();
  const unsigned grant=LedPower::publishAutomatic(desired,now);
  AutomaticCharge::requestedGrant=AutomaticCharge::encode(grant);
}
}
namespace {
void beginPowerOff(OffReason reason, uint32_t now) {
  const bool depleted = reason == OffReason::Depleted;
  offReason = reason;
  offAt = now;
  offLocked = reason == OffReason::Button;
  const bool lit = LedDiagnostics::config().power_enabled;
  restoreLights = lit && !saverDimmed;
  if (lit) LedDiagnostics::fadeOut(depleted ? BatteryPolicy::kShutdownFadeMs : BatteryPolicy::kPowerOffLedMs, true);
  SynthOutput::fadeOutput(depleted ? BatteryPolicy::kShutdownFadeMs : BatteryPolicy::kPowerOffAudioMs);
  Serial.print(depleted ? "power,event=battery_depleted" : "power,event=powering_off");
  Serial.print(",reason="); Serial.print(reasonName(reason));
  Serial.print(",shutdown_ms="); Serial.println(depleted ? BatteryPolicy::kShutdownMs : BatteryPolicy::kPowerOffMs);
}

void cancelPowerOff(const char* cause) {
  offReason = OffReason::None;
  SynthOutput::fadeOutput(0);
  if (restoreLights) LedDiagnostics::powerOn(BatteryPolicy::kPowerOnLedMs);
  Serial.print("power,event=shutdown_cancelled,reason="); Serial.println(cause);
}

void serviceBattery(uint32_t now) {
  const auto battery = BatteryStatus::cache.sample(now);
  // Turning the lights back on during saver keeps them on.
  if (saverDimmed && LedDiagnostics::config().power_enabled && !LedDiagnostics::fading()) saverDimmed = false;
  const bool running = button.running();
  switch (monitor.update(running && onBattery(now), {battery.percent, battery.depleted}, settings().saverPct())) {
    case BatteryPolicy::Event::Warning:
      card = Notice::Warning; ++noticeSerial; noticeAt = now;
      Serial.print("power,event=low_battery_warning,battery_pct="); Serial.print(battery.percent);
      Serial.print(",saver_pct="); Serial.println(settings().saverPct());
      break;
    case BatteryPolicy::Event::Saver:
      saverDimmed = LedDiagnostics::config().power_enabled;
      if (saverDimmed) LedDiagnostics::fadeOut(BatteryPolicy::kSaverFadeMs, true);
      card = Notice::Saver; ++noticeSerial; noticeAt = now;
      Serial.print("power,event=saver,battery_pct="); Serial.print(battery.percent);
      Serial.print(",saver_pct="); Serial.print(settings().saverPct()); Serial.print(",lights_faded="); Serial.println(saverDimmed ? 1 : 0);
      break;
    case BatteryPolicy::Event::SaverEnd:
      if (saverDimmed && running) LedDiagnostics::powerOn(BatteryPolicy::kPowerOnLedMs);
      Serial.print("power,event=saver_end,lights_restored="); Serial.println(saverDimmed && running ? 1 : 0);
      saverDimmed = false;
      break;
    case BatteryPolicy::Event::Depleted: beginPowerOff(OffReason::Depleted, now); break;
    case BatteryPolicy::Event::None: break;
  }
}
// Runs in standby too: a board left charging is where this matters most.
void serviceDrain(uint32_t now) {
  // Wait out the brief H/H readings around attach and detach.
  if (unattached && !onBattery(now)) return;
  const auto battery = BatteryStatus::cache.sample(now);
  const bool known = battery.rate != BatteryStatus::kRateUnknown;
  const int rate = known ? BatteryStatus::rateTenthsPerHour(battery.rate) : 0;
  const bool was = drain.active();
  if (drain.update(!unattached, battery.percent, known, rate, battery.chargeKnown && battery.charging,
                   AutomaticCharge::inputMa(AutomaticCharge::requestedGrant), now)) {
    ++noticeSerial; noticeAt = now;
    Serial.print("power,event=usb_drain_warning,battery_pct="); Serial.print(battery.percent);
    Serial.print(",battery_rate_pct_per_hr_x10="); Serial.print(rate);
    Serial.print(",charging="); Serial.print(battery.charging ? 1 : 0); Serial.println(",charging_stopped=1");
  } else if (was && !drain.active()) Serial.println("power,event=usb_drain_end");
}
// USB pays the flash pause in the edit window. If play or a tool filled the whole
// window, the write waits until the board has been left alone for a while, so it
// never lands inside a phrase. Standby flushes any remaining dirty settings
// before releasing the battery hold.
constexpr uint32_t kOverdueQuietMs = 5000;
void serviceSave(uint32_t now) {
  const bool preferencesDue = UserSettings::due(now);
  const auto performance = Performance::status();
  const uint32_t quiet = LedPower::idle.elapsedMs(now);
  if (quiet < 300 || MidiOutput::anyHeld() ||
      performance.notes || performance.running || Sketchbook::playingId() ||
      !flashAvailable()) return;
  if (!unattached && (preferencesDue || (UserSettings::overdueSave() && quiet >= kOverdueQuietMs))) writeSettings();
  else Sketchbook::saveQuietIdea(now);
}
// Kept out of line: its 532-byte palette must not sit under the startup sound's
// deep audio-load path on core 0's 3.6 KiB stack.
__attribute__((noinline)) void showDefaultLayout() {
  Sketchbook::setupChanged();
  MidiOutput::restoreDefaultLayout();
  MidiIn::tuning(nullptr);
  HexBoardContent::Color colors[HexBoardHardware::kLedCount];
  for (unsigned key = 0; key < HexBoardHardware::kLedCount; ++key) {
    const auto note = HexBoardLayout::noteForKey(key);
    colors[key].hue = uint16_t(((int(note.steps_from_c) % 12 + 12) % 12) * 300);
    colors[key].value = note.valid ? 255 : 0;
  }
  LedDiagnostics::setWebColors(colors);
}
void serviceStartup(uint32_t now) {
  if (startingLights && !WebControl::startupContentPending()) {
    startingLights = false;
    LedDiagnostics::setPattern(LedDiagnostics::Pattern::Rainbow);
    if (!WebControl::restoreContent()) showDefaultLayout();
    if (UserSettings::get().lights) LedDiagnostics::powerOn(BatteryPolicy::kPowerOnLedMs);
    MidiOutput::setUsb(UserSettings::get().usbMidi);
    MidiOutput::setTrs(!UserSettings::get().trsMidiOff);
    MidiOutput::configure(UserSettings::get().midi);
    MidiIn::configure(UserSettings::get().midiIn);
    MidiOutput::setEnabled(true);
  }
  if (startingSound && !startingLights &&
      (!ListeningLevels::link.restore || now - poweredAt >= 100)) {
    if (SynthOutput::pending() || SynthOutput::active() || SynthOutput::presetJobState().phase == 1) {
      startingSound = false;
      return;
    }
    startingSound = false;
    SynthOutput::restoreStartupSound();
  }
}
}
void applyPreferences() {
  applySleep(millis());
  LedDiagnostics::setBrightness(UserSettings::get().brightness);
  LedDiagnostics::setAnimation(static_cast<LedAnimation::Mode>(UserSettings::get().animation));
  LedDiagnostics::setAnimationContrast(UserSettings::get().animationContrast);
  DynamicTuning::configure(UserSettings::get().dynamicJi);
  PerformanceControls::useForGlide(UserSettings::get().glidePedal);
  PerformanceControls::configureStick(UserSettings::get().stick);
  DynamicTuning::useOwn(UserSettings::get().jiOwn,UserSettings::get().jiMine);
}
void begin() {
  standbyScreenBlack = false;
  // Keep the rail dark through the audio check and startup layout load.
  LedDiagnostics::setPowerEnabled(false);
  UserSettings::begin();
  applyPreferences();
  bootStartPending = true;
  startingLights = startingSound = false;
  buttonPressed = digitalRead(HexBoardHardware::kPinPowerButton);
  button.begin(buttonPressed, millis());
  unattached = LedPower::battery(digitalRead(HexBoardHardware::kPinUsbCurrentOut1),
      digitalRead(HexBoardHardware::kPinUsbCurrentOut2));
  sourceAt = millis();
  initialized = true;
  automaticCharging=true;
  serviceAutomaticCharge();
  // The switch itself supplies boost enable until the battery start latches it.
  BoardBringup::setPowerHold(false);
}
void service() {
  if (!initialized) return;
  const uint32_t now = millis();
  const bool pressed = digitalRead(HexBoardHardware::kPinPowerButton);
  if (pressed != buttonPressed) LedPower::idle.activity(now);
  buttonPressed = pressed;
  trackSource(now);
  rememberVolume();
  if (!unattached) standbyScreenBlack = false;
  const bool depleted = offReason == OffReason::Depleted;
  // Once depletion is confirmed, only a returning USB supply cancels it.
  auto event = depleted ? PowerButtonTiming::Event::None : button.update(pressed, now);
  // The current detector can report no USB during initial attachment. Accept
  // its first valid USB advertisement until the instrument has started once.
  if (bootStartPending && !unattached) {
    button.start(pressed, now);
    event = PowerButtonTiming::Event::On;
  }
  if (offReason != OffReason::None) {
    if (!unattached && offReason != OffReason::Button) {
      cancelPowerOff("usb");
      serviceBattery(now); // End the saver now that USB is supplying power.
    } else if (event == PowerButtonTiming::Event::On ||
               (offReason == OffReason::Idle && (!LedPower::idle.expired(now) || MidiOutput::anyHeld()))) {
      cancelPowerOff("activity");
    } else if (now - offAt >= (depleted ? BatteryPolicy::kShutdownMs : BatteryPolicy::kPowerOffMs)) {
      standby();
    }
  } else if (event == PowerButtonTiming::Event::On) {
    bootStartPending = false;
    standbyScreenBlack = false;
    monitor.reset(); saverDimmed = false;
    LedPower::idle.activity(now);
    BoardBringup::setPowerHold(true); // Latch at the threshold before waiting for SPI.
    LedDiagnostics::setPowerLeaseMs(0);
    poweredAt = now;
    startingLights = startingSound = true;
    Serial.println("power,state=running");
  } else if (event == PowerButtonTiming::Event::Off) {
    beginPowerOff(OffReason::Button, now);
  } else {
    serviceBattery(now);
    if (offReason == OffReason::None && button.running() && !pressed && onBattery(now) &&
        LedPower::idle.expired(now) && !MidiOutput::anyHeld())
      beginPowerOff(OffReason::Idle, now);
  }
  if (offReason == OffReason::None) { serviceStartup(now); serviceSave(now); }
  serviceDrain(now); // First, so a fault withdraws this visit's charge grant.
  serviceAutomaticCharge();
}
void manualChargeOverride() { automaticCharging = false; AutomaticCharge::requestedGrant=0; }
bool setSleepMinutes(unsigned minutes) {
  for (unsigned i = 0; i < LedPower::kSleepChoices; ++i)
    if (LedPower::kSleepMinutes[i] == minutes) {
      auto next = settings(); next.sleep = uint8_t(i); setSettings(next);
      // Choosing the current length again still restarts the timer.
      LedPower::idle.setChoice(i, millis()); return true;
    }
  return false;
}
void startUsbCharging() {
  automaticCharging = true;
  serviceAutomaticCharge();
}
void status(Stream& out) {
  out.print("power,state="); out.print(offReason != OffReason::None ? "powering_off" : button.running() ? "running" : "standby");
  out.print(",standby_charge_auto="); out.print(automaticCharging ? 1 : 0);
  out.print(",battery=");out.print(onBattery(millis()) ? 1 : 0);
  out.print(",auto_sleep_min=");out.print(LedPower::kSleepMinutes[settings().sleep]);
  out.print(",idle_ms=");out.print(LedPower::idle.elapsedMs(millis()));
  out.print(",charge_limit_pct=");out.print(settings().chargeLimitPct());
  out.print(",charge_termination=");out.print(settings().chargeLimitPct()>=100?"hardware":"gauge");
  out.print(",charge_held=");out.print(cap.capped()?1:0);
  {const auto battery=BatteryStatus::cache.sample(millis());out.print(",battery_absent=");out.print(battery.absent?1:0);out.print(",battery_pct=");out.print(battery.percent);
   out.print(",battery_rate_pct_per_hr_x10=");if(battery.rate==BatteryStatus::kRateUnknown)out.print("unknown");else out.print(BatteryStatus::rateTenthsPerHour(battery.rate));}
  out.print(",saver_pct=");out.print(settings().saverPct());out.print(",saver_active=");out.print(monitor.saving()?1:0);
  out.print(",saver_lights_dimmed=");out.print(saverDimmed?1:0);
  out.print(",shutting_down=");out.print(offReason==OffReason::Depleted?1:0);out.print(",powering_off=");out.print(offReason!=OffReason::None?1:0);
  out.print(",warning_pct=");out.print(BatteryPolicy::warningPct(settings().saverPct()));out.print(",warned=");out.print(monitor.warned()?1:0);out.print(",usb_drain=");out.print(drain.active()?1:0);
  out.print(",settings_stored=");out.print(UserSettings::pending()?0:1);out.print(",settings_writes=");out.print(UserSettings::writes());
  out.print(",settings_max_us=");out.print(UserSettings::maxWriteUs());
  out.print(",charge_input_budget_ma=");out.print(AutomaticCharge::inputMa(AutomaticCharge::requestedGrant));
  out.println(",on_hold_ms=500,off_hold_ms=2000,release_required_between_actions=1");
}
const BatteryPolicy::Settings& settings() { return UserSettings::get().power; }
void setSettings(const BatteryPolicy::Settings& value) {
  const BatteryPolicy::Settings defaults;
  BatteryPolicy::Settings next = value;
  if (next.sleep >= LedPower::kSleepChoices) next.sleep = defaults.sleep;
  if (next.chargeLimit >= BatteryPolicy::kChargeLimitChoices) next.chargeLimit = defaults.chargeLimit;
  if (next.saver >= BatteryPolicy::kSaverChoices) next.saver = defaults.saver;
  if (next == settings()) return;
  UserSettings::rememberPower(next);
  applySleep(millis());
}
bool settingsStored() { return UserSettings::powerStored(); }
bool poweringOff() { return offReason != OffReason::None; }
bool storageAvailable() {
  using namespace Activity;
  return idle(PoweringOff | SynthSwitch | PresetJob | KeyWizard | KeyCapture | kLibrary);
}
// Settings and startup saves capture the sound, so they also wait out a preview.
bool flashAvailable() { return storageAvailable() && Activity::idle(Activity::Preview); }
bool saveSettings() { return flashAvailable() && writeSettings(); }
// A choice made in Sync's calibration lab, which is open for as long as its page
// is: the lab alone does not hold the write back, a key capture still does.
bool saveLabChoice() {
  return Activity::idle(uint16_t((Activity::PoweringOff | Activity::SynthSwitch | Activity::PresetJob | Activity::KeyWizard |
                                  Activity::KeyCapture | Activity::kLibrary | Activity::Preview) & ~Activity::Lab)) && writeSettings();
}
bool chargeHeld() { return cap.capped(); }
bool batteryPowered() { return onBattery(millis()); }
NoticeState notice() {
  if (offReason == OffReason::Depleted) return {Notice::Shutdown, noticeSerial, offAt};
  if (standbyScreenBlack || (offReason != OffReason::None && unattached))
    return {Notice::PowerOff, noticeSerial, offAt, offLocked};
  if (unattached && button.holding() && millis() - button.heldSince() >= kPowerHoldShowMs)
    return {Notice::PowerHold, noticeSerial, button.heldSince() + kPowerHoldShowMs};
  if (drain.active()) return {Notice::Drain, noticeSerial, noticeAt};
  const Notice kind = monitor.saving() ? Notice::Saver : card == Notice::Warning && monitor.warned() ? Notice::Warning : Notice::None;
  return {kind, noticeSerial, noticeAt};
}
}
