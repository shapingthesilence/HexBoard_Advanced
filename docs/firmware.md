# How the firmware fits together

The board has two processors, and each has two cores with one job each:

| Processor | Core | Job |
| --- | --- | --- |
| Main (RP2350B) | 1 | Reads the 133 key sensors and measures velocity and pressure |
| Main | 0 | Tuning and layout, MIDI, USB, HexBoard Sync, lights, display, menu and storage |
| Audio (RP2350A) | 0 and 1 | Render sound together at 44.1 kHz. Core 0 also handles the SD card, sound files, battery and audio output |

The main firmware carries a copy of the audio firmware and updates the audio
processor when they differ.

## From a key to a sound

1. The scanner on main core 1 reads the keys, times each strike and release, and
   queues the events.
2. `src/app/threshold_strike.*` on core 0 takes them from the queue. The tuning and
   layout turn a key into a pitch, and Dynamic JI may adjust it.
3. `src/app/midi_output.*` keeps what each key started, so its release ends the
   same notes even if the layout has changed since. Notes go out over USB and the
   MIDI jack.
4. `src/app/synth_output.*` sends the same notes to the audio processor. Pitch travels
   as an exact frequency, not a MIDI note number, so any tuning plays in tune.
5. The audio processor gives each note a voice. Both of its cores render the voices,
   then the effects and the limiter run and the block goes to the output.

Notes arriving at the MIDI input join at step 3, as if they were keys.

Main core 0 has no operating system. `src/app/main_scheduler.cpp` lists its jobs and
calls each in turn. Urgent jobs such as key events, MIDI and the synth link are
visited between all the others, so a slow job delays everything. Do a little work on
each visit and return.

## Where to change things

| To change | Look in |
| --- | --- |
| Pins and fixed hardware values | `src/config/hardware.h` |
| The version the board shows | `src/config/version.h` |
| Key positions and scan order | `src/scanner/key_map.h` |
| Key sensing, velocity and pressure | `src/scanner/`, `src/app/threshold_strike.*` |
| Calibration | `src/calibration/`, `src/app/device_calibration.*` |
| Tunings, layouts and scales | `src/content/`, `src/musical/` |
| Dynamic JI | `src/musical/dynamic_ji.*`, `src/app/dynamic_tuning.*` |
| Arpeggiator | `src/musical/arpeggiator.h`, `src/app/performance.*` |
| MIDI output | `src/app/midi_output.*`, `midi_transport.*`, `wired_midi.*` |
| MIDI input and clock | `src/app/midi_in.*`, `src/musical/midi_input.h` |
| Settings pages | `src/app/menu_rows.h`: one line for each row |
| Menu, display and joystick | `src/app/device_menu.cpp`, `menu_display.*`, `joystick.*`, `stick_jobs.h` |
| Player profiles | `src/app/profiles.*` |
| On-board sound editor | `src/app/sound_editor.*` |
| Lights and animations | `src/app/led_animation.h`, `led_color.h`, `led_diagnostics.*` |
| Sketchbook | `src/app/sketchbook.*`, `sketchbook_core.h`, `sketch_setup.*` |
| Synth settings and events between the processors | `src/synth/protocol.h` |
| Messages to and from HexBoard Sync | `src/app/web_control.*` |
| What a saved sound holds | `src/app/sound_file.h` |
| Power, charging and battery | `src/app/power_control.*`, `battery_policy.h`, `charging_policy.h` |
| SkyBow (strings) | `firmware/audio/HexBoard_Audio/src/synth/physical_engine.*`, `physical_model.*` |
| LunaWave (wavetable) | `wavetable_engine.*`, `wavetable_dsp.h` in the same folder |
| EmberTape (sampler) | `sampler_engine.*`, `sampler_reader.*` in the same folder |
| Effects | `rack.*`, `reverb.h`, `rack_delay.h` in the same folder |

## More detail

- [Making changes](making-changes.md): recipes, memory, speed and debugging
- [MIDI input](midi-input.md) and [MIDI output and MPE](midi-output.md)
- [Player profiles](profiles.md): what they keep, and their files
- [Sampler file format](sampler-format.md)

## Rules that keep it playing

- **Key scanning has a deadline.** Core 1 of the main processor reads every key
  each 893 µs. Nothing there may allocate memory, print, or touch storage, the
  display or the lights.
- **So does audio.** Each block of 128 samples has 2.9 ms to render. Storage must
  never hold it up.
- **Core 0 of the main processor has a small stack**, about 3.7 KiB. Make large
  working buffers static.
- **Keep saved files readable.** Add new sound settings to the end of their
  section with a default for older sounds, and leave existing ID numbers alone.
  The tests load files saved by version 1.0.
- **Take care with power and charging code.** It sets battery charge current and
  decides when charging is allowed. A mistake there can damage the battery or
  the board.
