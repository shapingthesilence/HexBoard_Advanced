#pragma once
#include <Arduino.h>
#include <stdint.h>
#include "midi_in_config.h"

namespace HexBoardContent { class Preview; }

// The MIDI IN jack and USB MIDI's incoming notes, controls and clock. An
// incoming note is one more held key to the synth, MIDI output, arpeggiator and
// Dynamic JI (note_sources.h), at the pitch the tuning gives it. Core 0 only.
namespace MidiIn {
void begin();
const Config& config();
void configure(const Config& next);  // A changed input's notes end first.
// The tuning incoming notes play in, from the next one; it must outlive its
// use here. Null: twelve equal steps.
void tuning(const HexBoardContent::Preview* preview);
void service();                              // Urgent: reads the jack.
void usbPacket(const uint8_t message[3]);    // A channel message from USB.
void usbRealtime(uint8_t byte);
void release();                              // Ends every incoming note and control.
// The input whose clock sets the tempo now, or Ports.
Port clockSource();
void printStatus(Stream& out);
}  // namespace MidiIn
