# Find your way around the firmware

The board has two processors, and each has two cores with one job each:

| Processor | Core | Job |
| --- | --- | --- |
| Main (RP2350B) | 1 | Reads the 133 key sensors and measures velocity and pressure |
| Main | 0 | Tuning and layout, MIDI, USB, HexBoard Sync, lights, display, menu and storage |
| Audio (RP2350A) | 0 and 1 | Render sound together at 44.1 kHz. Core 0 also handles the SD card, sound files, battery and audio output |

The main firmware carries a copy of the audio firmware and updates the audio
processor when they differ.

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
| Settings pages | `src/app/menu_rows.h`: one line for each row |
| Menu, display and joystick | `src/app/device_menu.cpp`, `menu_display.*`, `joystick.*` |
| On-board sound editor | `src/app/sound_editor.*` |
| Lights and animations | `src/app/led_animation.h`, `led_color.h`, `led_diagnostics.*` |
| Sketchbook | `src/app/sketchbook.*`, `sketchbook_core.h`, `sketch_setup.*` |
| Messages to and from HexBoard Sync | `src/app/web_control.*` |
| What a saved sound holds | `src/app/sound_file.h` |
| Power, charging and battery | `src/app/power_control.*`, `battery_policy.h`, `charging_policy.h` |
| SkyBow (strings) | `firmware/audio/HexBoard_Audio/src/synth/physical_engine.*`, `physical_model.*` |
| LunaWave (wavetable) | `wavetable_engine.*`, `wavetable_dsp.h` in the same folder |
| EmberTape (sampler) | `sampler_engine.*`, `sampler_reader.*` in the same folder |
| Effects | `rack.*`, `reverb.h` in the same folder |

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
