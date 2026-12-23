# MIDI output and MPE

`src/app/midi_output.*` owns notes, channels, bends and pressure on main core 0;
`wired_midi.*` queues them for the MIDI OUT jack. The player's choices are
`MidiOutput::Config` (`midi_config.h`), kept in the user settings and edited in
Setup → MIDI. They describe the receiver, so profiles leave them alone. The
switches for each output and the reader rules are in
web control.

## Settings

| Row | Values | Default |
|---|---|---|
| MPE | Auto, On, Off | Auto |
| Bend range | ±1 to ±48 semitones on note channels | ±2 |
| Note channels | 2 up to 2–16 | 2–16 |
| Aftertouch | Auto, Channel, Poly, Off | Auto |

- **Auto** uses MPE while the published map has a pitch between the twelve, or
  Dynamic JI is on. Every note then has a channel, unbent ones too, so each keeps
  its own pressure. In standard tuning notes share channel 1.
- **On** uses it in every tuning.
- **Off** sends one note number for each step on channel 1, unbent: the tuning's
  reference MIDI note plus the steps from its reference degree, as the original
  HexBoard's Disable does, for a receiver with the tuning loaded. A step past
  0–127 is silent. The original folds those onto other channels, which few
  receivers follow. The arpeggiator's octaves move by whole periods.
- ±2 is what firmware 1.0.3 and earlier always sent, so receivers set up for it
  stay in tune, and it tunes finely: a pitch is at most 0.02 cents off. ±48, the
  most, is the range MPE's specification gives note channels and what many
  receivers assume; its bend step is 0.59 cents, so at most 0.3 cents off. The
  setup sends the range, but a receiver that ignores RPN 0 must be matched by hand.

A tone the layout gives a channel plays there whatever the settings, with the
bend range of the other note channels.

## What is sent

1. **Setup.** When MPE starts: the MPE Configuration Message (RPN 6 on channel 1,
   with the number of note channels), then for channel 1 and each note channel
   its bend range (RPN 0), a centred bend and no pressure. When MPE ends, the
   message with 0 channels. A receiver that knows it ends its notes and resets
   its ranges, so it waits until no note sounds or is held by the pedal, and for
   250 ms after the last change, or goes just before the next note. If a tuned
   note must start while others sound, its channel's range goes ahead of it.
2. **Channel 1** is MPE's main channel: always ±2 semitones, moved by the stick
   alone. Pedal, expression and modulation go to all sixteen channels, for
   receivers with one synth per channel.
3. **A note:** its bend, no pressure if the channel had some, then the note-on.
   With all note channels in use, a note that needs no bend shares channel 1 and
   one that does is refused with its whole chord.
4. **Pressure.** Auto sends channel pressure for notes the pool gave a channel,
   where MPE does not allow polyphonic pressure, and polyphonic pressure for the
   rest. A shared channel's pressure is its hardest pressed note's. Only changed
   values are sent. A released MPE note keeps its pressure through its tail.

An app that opens the USB port gets the setup again. A synth on the jack cannot
be noticed, so All notes off sends it again there too. The jack keeps only each
channel's latest waiting pressure and retune, sent when it is idle; the bend and
pressure a note starts from go in order and replace them. The whole setup is
about 380 bytes, 120 ms on the jack.

`midi status` ends with `mpe` (1 when the receiver has been told MPE is on),
`bend_range` and `note_channels`.

The `midi_mpe` suite plays it into a model receiver that obeys RPN 0 and RPN 6.
Not yet played into a real MPE synth.
