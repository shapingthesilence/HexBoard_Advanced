#pragma once

#include <Arduino.h>
#include <stdint.h>
#include "../scanner/hall_scanner.h"
#include "../content/preview.h"
#include "../musical/voice.h"
#include "midi_config.h"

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
  uint32_t ji_retunes = 0;  // Pitch bends that moved a note Dynamic JI tunes.
};

void begin();
void restoreDefaultLayout();
void publishMap(const HexBoardContent::Key* keys);
// The tuning of the map published next, for MPE Off: its steps in a period, the
// note number of step 0, and the period in cents.
void setSteps(unsigned divisions, int zero, double periodCents);
const HexBoardContent::Key* currentMap(); // Core-0 read-only view until the next publication.
bool anyHeld();
bool holds(unsigned key); // This key's note on was delivered and its note off has not been.
// The keys held now that play through the map, lowest key first, for the note
// display, as NoteSources numbers them: this board's keys, then a linked board's
// from kLinkedKey, then MIDI In's. Returns how many.
static constexpr unsigned kLinkedKey=133;
unsigned heldKeys(uint16_t* keys,unsigned capacity);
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
// A note from MIDI In: its key_id is a NoteSources source, which has its pitch
// and where it plays.
void handleIncomingEvent(const HallVelocityEvent& event);
// Sees every message as it leaves over USB; null for none.
using UsbMonitor=void(*)(uint8_t status,uint8_t a,uint8_t b);
void monitorUsb(UsbMonitor monitor);
void onPanic(void (*listener)()); // After every note has ended.
// source and toneLogHzQ24 name the key tone an arpeggiated note comes from, so
// it plays at that tone's Dynamic JI pitch.
bool performanceOnPrepared(unsigned slot,int32_t midiQ24,uint8_t velocity,uint16_t pressure,uint8_t channel,uint16_t source=0,int32_t toneLogHzQ24=0);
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
// How notes are laid out for the receiver. A change ends the MIDI notes, not the
// synth's, and tells the receiver shortly after the last one, or before the next note.
const Config& config();
void configure(const Config& next);
void announceSetup(); // Tells the receiver again, for one turned on after the board.
Status status();
void printStatus(Stream& out);

}  // namespace MidiOutput
