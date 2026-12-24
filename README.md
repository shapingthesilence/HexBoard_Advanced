# HexBoard Advanced

The firmware source and 3D-printable case for the HexBoard Advanced, so you can
modify your board and share what you make.

You can [order a HexBoard](https://shapingthesilence.com/) if you are interested
in the hardware. The original HexBoard and HexBoard Sync, the web app that works
with both boards, live in [shapingthesilence/HexBoard](https://github.com/shapingthesilence/HexBoard).

To update your board, download the firmware file from the
[latest release](https://github.com/shapingthesilence/HexBoard_Advanced/releases/latest).
Each release lists what changed and how to install it.

If an update fails or the board won't start, hold the bootloader button while you
plug in USB, then copy the file onto the drive that appears. Of the two small
buttons next to the USB port, it is the one closer to the top edge of the board
than to the left edge.

## What is here

| Folder | Contents |
| --- | --- |
| `HexBoard_Advanced.ino`, `src/` | Firmware for the main processor: keys, tuning, MIDI, lights, display and menu |
| `firmware/` | Firmware for the audio processor: the synth engines, effects, SD card and audio output |
| `hardware/case/` | The case as a FreeCAD model and STL files |
| `tests/`, `tools/` | Tests that run on your computer, and the build scripts |
| `docs/` | [Build and install the firmware](docs/building.md), [how it fits together](docs/firmware.md) and [making changes](docs/making-changes.md) |
| `AGENTS.md` | The rules in brief, for coding agents and people |

Schematics, circuit board files and the parts list are not published. The
factory sounds are not part of this repository either, and nothing here
licenses them. Installing firmware leaves the sounds on your board in place.

## Make it yours

You are welcome to change the firmware, publish your version and sell or share
it under the GPL. You are welcome to remix the case and share it, for
noncommercial use.

- If you share a firmware file, share its source too. The GPL requires it.
- Give your version its own name or version number (`src/config/version.h`), so
  players can tell it from the official firmware. HexBoard Sync offers official
  updates to boards whose version is three numbers, such as 1.0.6. It leaves a
  version like `1.0.6-yourname` alone.
- The licenses cover the files, not the names. Please don't use the HexBoard or
  Shaping The Silence names or logos in a way that suggests your product or
  firmware is made or endorsed by Shaping The Silence. Saying it is "for
  HexBoard Advanced" is fine.

## Licenses

| What | License |
| --- | --- |
| Firmware, tests, tools and documentation | [GNU GPL version 3](LICENSE.md) |
| Everything in `hardware/`, except the display model | [CC BY-NC-SA 4.0](hardware/LICENSE.md) |
| Code from other projects | Its own license, listed in [third-party code](third_party/README.md) |

Copyright © 2026 Jared DeCook, Shaping The Silence.

For commercial use of the case, [contact Shaping The Silence](https://shapingthesilence.com/).
