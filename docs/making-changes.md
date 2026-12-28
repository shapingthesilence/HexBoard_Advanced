# Making changes

Recipes for common changes, and how to find out what the board is doing. Read
[how the firmware fits together](firmware.md) first, and
[build the firmware unchanged](building.md) once before you edit it.

## Add a setting to the menu

`src/app/menu_rows.h` describes the settings pages. Each row is one line: its name,
what it shows and what a flick does. Scrolling, drawing and editing follow by
themselves. This row switches a stored preference:

```cpp
toggle("Turn screen", []{ return !UserSettings::get().upright; },
       []{ UserSettings::set(&Preferences::upright, !UserSettings::get().upright); }),
```

To remember a new preference:

1. Add a field at the **end** of `Values` in `src/app/user_settings.h`. Its default is
   what boards with older settings get, so make it the old behavior. Never insert,
   remove or reorder fields.
2. Reject values out of range beside the other checks in `src/app/user_settings.cpp`.
   That file also has compile-time checks of the layout to extend.
3. Add the row, and read the setting where you need it with `UserSettings::get()`.
4. Run the `main_storage`, `device_menu` and `menu_navigation` suites.

Saving is automatic, a few seconds after the last change.

## Add a control to a sound

A stored sound is a list of sections, described at the top of
`src/app/sound_file.h`.

| Change | What to do |
| --- | --- |
| A new setting | Add it at the end of its section, with a default that sounds like it did before |
| A new kind of thing | Give it a new tag. Older firmware skips tags it does not know |
| A setting that changes meaning | Give it a new tag, and convert the old one when reading |

The control also has to travel to the audio processor (`src/synth/protocol.h`), be
used by the engine, and appear in an editor. The on-board editor is
`src/app/sound_editor.*`. HexBoard Sync's editors are in the
[HexBoard repository](https://github.com/shapingthesilence/HexBoard) under
`web/src/advanced/synth`. The two processors only talk to firmware from the same
build, so change the protocol's magic number when its layout changes.

Start with the `sound_file`, `startup_patch`, `musical_spi` and `synth_engine` suites.

## Change how an engine sounds

The engines are in `firmware/audio/HexBoard_Audio/src/synth/`. In the code they
have working names:

| On the board | In the code |
| --- | --- |
| SkyBow | Physical Strings, `physical_*` |
| LunaWave | Wavetable, `wavetable_*` |
| EmberTape | Sampler, `sampler_*` |

- `tests/synth_engine_test.cpp` runs the real engines on your computer. It is a good
  starting point for a program that writes sound to a file, so you can listen before
  you install anything.
- Work that only follows a knob belongs once per block, not once per sample.
- Every engine must stay stable at the ends of every control. Try the lowest and
  highest notes, full modulation, and eight held notes.
- Changing a formula changes the sounds people already saved. Consider a new control
  or mode with the old behavior as its default.

## Change effects

`rack.*` runs the effects in the order the player chose, and `src/synth/fx_rack.h`
defines their controls, defaults and IDs. SkyBow and LunaWave use the rack.
EmberTape has its own chain in `sampler_effects.h` and shares the reverb.

- The Delay is `rack_delay.h`. Its two three-second lines live in the audio
  processor's external RAM, which is a serial bus: read and write it in whole
  runs, one line at a time, as that file does.
- The rack's code runs from RAM, and its image has under two hundred bytes to
  spare before every engine loses a 4 KiB page of heap: `make check-bundle`
  prints `rack_bytes` and `heap_pages`. `RackDelay::process` is built for size
  for that reason. Built that way, library helpers such as `std::clamp` and
  array initializers become calls into flash, which the render audit refuses,
  so its limits are written out.
- A new control that takes motion goes at the end of `kTargetIds`. Saved sounds
  and SkyBow's matrix name targets by their place there.
- Sync's rack write must stay within 750 bytes, because firmware 1.0.8 also
  takes it and loses a byte from longer messages sent by a Mac. It is 707, and
  each new target adds 21. `web_control.cpp` refuses to build past the limit.
  Later firmware receives longer messages whole, so a new message need not
  stay within it.

## Change lights

`src/app/led_animation.h` holds the animations and `led_color.h` the colors.
`src/app/led_diagnostics.cpp` draws each frame on main core 0. The `led_animation`
and `led_pipeline` suites check the results. Leave the limit on total light power in
place: it protects the power supply.

## Talk to the board from your own software

- **MIDI** is the simplest way. See [MIDI input](midi-input.md) and
  [MIDI output and MPE](midi-output.md).
- **HexBoard Sync** uses MIDI System Exclusive messages. The
  [framing and stored objects](https://github.com/shapingthesilence/HexBoard/blob/development/docs/preset-sync-sysex.md)
  are shared with the original HexBoard. `src/app/web_control.cpp` handles what the
  Advanced adds.

## Memory and speed

The build ends with checks that read the finished firmware:

| Check | What a failure means |
| --- | --- |
| Scanner and scheduler RAM | Time-critical code calls something in flash, which can be slow or unavailable |
| Main memory | Too little memory is left for buffers used on demand |
| Engine memory | Fixed memory grew into what the engines need to start, or engine code landed in the wrong image |
| Render memory | The audio path reaches new code or data in flash |

Code runs from flash unless you mark it. `__not_in_flash_func` keeps a function in
fast memory on the main processor. `hot_path.h` in the synth folder has the markers
for each engine. Only the selected engine's code is loaded, so mark code for the
engine that uses it.

Memory is limited, so move code only when a deadline or a measurement calls for it.
If the render check lists a new call that is safe, because it runs only when a
control moves or a note starts, add it to `tools/render_memory_review.txt`. Calls
into an engine from outside it go in `tools/engine_image_entries.txt`, with a comment
saying why the engine is always loaded by then.

Timings on the board move by several percent between builds, just from where code
lands. Repeat a measurement before you trust a small difference.

## See what the board is doing

Open a serial connection to the board at 115,200 baud, or use
`make monitor PORT=...`. Type `help` for every command. These are the most useful:

| Command | Shows |
| --- | --- |
| `status` | An overview of the board and scanner |
| `scan` | Key scanning: period, jitter and missed deadlines |
| `scheduler` | How long each job on main core 0 takes, free stack and memory, and what was running if the last start followed a crash |
| `synth status` | The playing sound, voices, render time and underruns |
| `audio heap` | Free memory on the audio processor. Stops the synth |
| `midi status`, `midi in` | MIDI output and input |

Commands that begin with `audio` generally stop the synth while they run. Leave the
`charge`, `audio-reset`, `dac-reset` and power commands alone unless you know what
they do.

A core that crashes records what it was doing and restarts the board. If a change
makes the board restart, `scheduler` is the first place to look. If it no longer
starts, [use the bootloader button](building.md#if-the-firmware-wont-start).

## Before you share it

- Run `make check-bundle`.
- Play it: every engine, held chords, the menu while notes sound, and a restart.
- Load sounds saved with the official firmware.
- Give it its own version in `src/config/version.h`, and publish its source as the
  [license](../LICENSE.md) asks.
