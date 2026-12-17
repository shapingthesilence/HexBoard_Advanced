#pragma once

#include <Arduino.h>
#include <stdint.h>
#include "../scanner/hall_scanner.h"
#include "../content/preview.h"
#include "../musical/voice.h"

namespace MidiOutput {
// Default: FIFO reuse of released MPE members. The future settings toggle can
// explicitly request lowest-available priority without changing note ownership.
void setMpeLowPriority(bool value);

struct Status {
  bool enabled = true;
  bool connected = false;
  uint8_t channel = 1;
  uint32_t note_ons = 0;
  uint32_t note_offs = 0;
  uint32_t pressure_events = 0;
  uint32_t skipped = 0;
  uint32_t panic_count = 0;
  uint16_t active_notes = 0;
  uint32_t exhausted = 0;
  uint32_t transport_rejected = 0;
  uint32_t max_event_age_us = 0;
  bool delegated = false;
};

void begin();
void restoreDefaultLayout();
void publishMap(const HexBoardContent::Key* keys);
const HexBoardContent::Key* currentMap(); // Core-0 read-only view until the next publication.
bool anyHeld();
bool holds(unsigned key); // This key's note on was delivered and its note off has not been.
bool capturedVoice(uint16_t id, MusicalVoice& out);
void setDelegated(bool active);
void handleVelocityEvent(const HallVelocityEvent& event);
// Core-0 observer of local key events with the map entry that resolves them
// (Sketchbook capture). Linked keys are not observed; Reset passes nullptr.
using KeyObserver=void(*)(const HallVelocityEvent& event,const HexBoardContent::Key* key);
void setKeyObserver(KeyObserver observer);
// One linked peer has a separate captured-voice namespace; its keys use the
// receiver's active mapping. Linked geometry/orientation is not inferred.
void handleLinkedEvent(const HallVelocityEvent& event);
void releaseLinked();
bool performanceOnPrepared(unsigned slot,int32_t midiQ24,uint8_t velocity,uint16_t pressure,uint8_t channel);
bool performanceOn(unsigned slot,double pitch,uint8_t velocity,uint16_t pressure,uint8_t channel);
void performanceOff(unsigned slot);
void performancePressure(unsigned slot,uint16_t pressure);
void panic();
void performanceControls(bool sustain,uint16_t expression,int16_t modulation,int16_t bend);
// The board's own switch for all MIDI: off at startup, in standby and while calibrating.
void setEnabled(bool enabled);
bool enabled();
// The player's switch for each output. Turning one off ends every note, here too.
void setUsb(bool on);
void setTrs(bool on); // The MIDI OUT jack.
bool usb();
bool trs();
Status status();
void printStatus(Stream& out);

}  // namespace MidiOutput
