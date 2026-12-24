#pragma once
#include <Arduino.h>
#include "threshold_strike.h"
#include "device_calibration.h"
#include "../musical/arpeggiator.h"
#include "menu_where.h"

namespace DeviceMenu {

// Shown only once an update is needed: checking audio that is current shows nothing.
enum class AudioStage : uint8_t { Loader, Transfer, Verify, Complete, Failed };
// Update-only display pump: never polls the audio-owned SPI/joystick bus.
void audioUpdate(AudioStage stage,uint32_t done=0,uint32_t total=0,const char* detail="");
bool serviceAudioUpdate();
// Sync's long transfers: a full-screen label and bar while it works, so the
// board shows why it is not playing. total 0 ends it; it also ends by itself
// when Sync stops reporting for a few seconds.
void syncProgress(const char* label,uint32_t done,uint32_t total);
void samplerLoadRequested();
bool samplerLoadFeedbackReady();
void begin();
void deferPresetPerformance(const Arpeggio::Config&);
void deferPresetVelocity(const ThresholdStrike::Config&);
bool pendingPresetVelocity(ThresholdStrike::Config&);
bool pendingPresetPerformance(Arpeggio::Config&);
bool playMode();
// Sketchbook keep, as a double-click on Performance would (bench and tools).
bool keepSketch();
struct SoundLoad {
  uint32_t revision=0;
  uint8_t engine=0;
  char name[76]={};
};
SoundLoad soundLoad();
bool openSynth(bool refreshLibrary=true);
bool openSampler();
// Bench: open the sound editor, and hold the stick at an offset from centre
// (+-2047, down and right positive) for up to five seconds.
bool editSound();
void benchStick(int x,int y,bool pressed,uint32_t ms);
// Bench: strike one of the editor's control keys. False: that key is not borrowed now.
bool benchKey(unsigned key);
bool requestPreset(unsigned slot,bool save); // Empty-slot saves only; overwrite uses OLED confirmation.
void loop();
// Where the player is, for Sync's manual: page, row and what the screen shows.
void where(MenuWhere::Report& out);
bool nextVisit(uint32_t now,uint32_t& at); // A strip in flight names when to return.
void printStatus(Stream& out);
void benchmark(); // 45-second visual workload; does not inject navigation/actions.
void resetTiming(); // Start the status report's input, format and display maxima again.
bool calibrate(DeviceCalibration::Mode mode = DeviceCalibration::Mode::All); // Opens the first page only; measuring still needs a right flick.
bool browseContent(unsigned category,unsigned ordinal); // Normal centered-stick preview path.
bool calibrateJoystick(); // Raw-input guided workflow; click confirms, hold cancels.
bool openPower(); // Settings → Power, for bench checks of the gauge.
void cancelCalibration();

}  // namespace DeviceMenu
