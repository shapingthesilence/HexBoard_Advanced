# MIDI In

`src/app/midi_in.*` owns what arrives at the MIDI In jack and over USB, on main
core 0. Its settings are `MidiIn::Config` (`midi_in_config.h`), appended to the
user settings and edited in Setup → MIDI → MIDI In. They describe the player's
other gear, so profiles and sounds leave them alone. Restore defaults resets them.

## Settings

| Row | Values | Default |
|---|---|---|
| Jack, USB | Off, Lights, Synth, Retune out, Synth + out | Synth, Off |
| Jack channel, USB channel | All, 1–16; offered while the input is on | All |
| Tuning | Nearest, Every step | Nearest |
| Clock (Arpeggiator and Metronome pages) | Auto, Jack, USB, Internal | Auto |

## Notes

An incoming note is a note source like a key: `note_sources.h` numbers local keys
0–132, linked ones 133–265 and 24 incoming notes from 266. Each has its own map
entry and says whether it goes to the synth, MIDI output or both. From there it
takes the paths a key does: the arpeggiator for the output it plays, Dynamic JI,
[MPE](midi-output.md) and the output switches.

- **Nearest** takes the tuning step closest to the note's 12-equal pitch,
  measured from the key's note. **Every step** counts steps from the tuning's
  reference MIDI note, the inverse of what MPE Off sends.
- Transpose, scale lock and a layout's direct channels do not apply.
- Every key that plays the pitch lights; the one nearest the middle of the board
  stands for it on the display.
- A twenty-fifth note, or one outside MIDI's pitches, is dropped whole. So are new
  notes while calibration mutes the keys, Sync plays them, or MIDI is off.
- Changing an input's use or channel, All notes off, controllers 120 and 123–127,
  and 400 ms without a byte after Active Sensing end its notes.
- Sustain, modulation and bend are added to the board's own for each destination.
  Program change, other controllers and SysEx are ignored. MPE input is not
  supported: a bend moves every note of the input.

## Echo protection

USB in to USB out can loop when a program sends back what it receives. While USB
in is on, `EchoGuard` remembers the last 48 notes and 128 controls sent to USB. An
arriving note equal to one the board sent is dropped if that one still sounds, or
if it was sent less than 60 ms ago. Its release is dropped with it. Such a note
proves a loop for 10 s and times it. Meanwhile a released note's echo is dropped
up to 60 ms plus twice the slowest echo after it was sent, so that one late echo
does not circle, each time shorter. That wider match does not prove the loop
again, so repeated notes are safe soon after it ends. Controls are dropped only
while a loop is proven, as a knob may repeat a value by itself. Not recognized:
echoes slower than 60 ms while every note is shorter than its echo's delay. The
jack has no guard: a loop there needs a cable from the board to itself.

## Clock

Each input's clock is tracked even when its notes are Off. Auto follows the jack
while its clock runs (500 ms without one ends it), else USB. A change of source
or setting drops the followed tempo. What the clock does to steps and beats is in
arpeggiator.

## Cost and checks

The jack is read one message a visit by the urgent `midi_in` scheduler job; with
nothing waiting it runs from SRAM. `midi in` on the console prints each input's
use, held notes, and counts of notes, drops and echoes.

Suites `midi_input` (parser, guard) and `midi_in` (inputs to voices, lights, MPE
and clock, with a simulated echoing computer) run on the host. Real keyboards,
hardware clocks and music programs have not been tried.
