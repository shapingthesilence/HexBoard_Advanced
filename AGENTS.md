# HexBoard Advanced firmware

Instructions for coding agents, and a short version of the rules for everyone.
Read [how the firmware fits together](docs/firmware.md) before changing code, and
[making changes](docs/making-changes.md) for step-by-step recipes.

## The machine

Two processors with two cores each. Give each responsibility one owner.

- Main (RP2350B) core 1 reads the keys and does bounded work per key. Core 0 owns
  notes and tuning, MIDI, USB, HexBoard Sync, lights, display, menu and storage.
- Audio (RP2350A): both cores render at 44.1 kHz in blocks of 128 frames. Core 0
  also takes events and settings, reads the SD card and runs hardware services.

One UF2 holds the firmware for both, and they must match. Ship them together.

## Hard limits

- **Key scanning** has an 893 µs period with 30 µs of settling. Code on main core 1
  must not allocate, print, parse, or touch storage, lights, display or the synth.
  New settings reach it at complete-frame boundaries.
- **Audio** has 2,902 µs for each block. Rendering must not allocate, take locks,
  wait for storage or read slow memory for every sample.
- **Main core 0 has about 3.7 KiB of stack.** Make large buffers static. Split
  long work into short visits, because every job on that core shares it.
- **Flash writes stop the main processor for up to a few hundred milliseconds.**
  Settings are saved together, 5–10 seconds after the last change, with keys released.
  If playing or a tool fills that time, they are saved once the board has been left
  alone for five seconds. Never write in the background while someone plays. A save the player asks for may
  pause briefly.
- **Audio SRAM is nearly full.** The build checks what is left. Prefer flash for
  code that does not run in the render path.

## Keep what players have

- Add settings at the end of `UserSettings::Values` and sound settings at the end of
  their section in `src/app/sound_file.h`. The default must be how the board behaved
  before the setting existed.
- Never reuse or renumber stored IDs: section tags, engines, sources, controls,
  effects and error numbers.
- Do not regenerate or edit `tests/fixtures/release-1.0`. Those files came from a
  released version and prove that players' files still load.
- When the main–audio message layout in `src/synth/protocol.h` changes, change its
  magic number too.

## Take extra care

Battery, charging and power code can damage the battery or the board. Do not change
charge currents, voltage limits, pin assignments or processor voltages unless the
person you work for asked for exactly that, and tell them what you changed.

## Check your work

```sh
python3 tests/run_host_tests.py --list           # every suite
python3 tests/run_host_tests.py --suite NAME     # just one
make compile-main                                # main processor only
make compile-audio                               # audio processor only
make check-bundle                                # all tests and the full firmware
```

- Run the suites for what you touched, build what you changed, and run
  `make check-bundle` before sharing a firmware file.
- Some suites need HexBoard Sync's source. See [testing](docs/building.md#test).
- If a build check fails after a change, find out why. Do not lower a limit to pass.
- After changing key scanning or anything that shares its time, run
  `make test-hardware PORT=...` on a board.
- Tests on a computer cannot judge sound, feel or timing on the board. Say which of
  these you did not try.
- Do not install firmware on a board unless you were asked to.

## Style

- Match the code around you. Keep one implementation of each responsibility, and
  comment on why rather than what.
- Name things on the display the way a musician would, and use one name for each.
- Give a modified version its own name or number in `src/config/version.h`.
