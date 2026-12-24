# Build and install the firmware

The build runs on macOS and Linux.

## Set up

You need:

- Git, `make`, Python 3 and a C++17 compiler
- [arduino-cli](https://arduino.github.io/arduino-cli/latest/)
- Arduino-Pico **6.2.0**. The build stops if another version is installed.
- Adafruit GFX Library 1.12.6 and Adafruit BusIO 1.17.4

```sh
arduino-cli config init
arduino-cli config add board_manager.additional_urls https://github.com/earlephilhower/arduino-pico/releases/download/global/package_rp2040_index.json
arduino-cli core update-index
arduino-cli core install rp2040:rp2040@6.2.0
arduino-cli lib install "Adafruit GFX Library@1.12.6" "Adafruit BusIO@1.17.4"
```

Keep the repository folder named `HexBoard_Advanced`. Arduino needs it to match
the sketch.

## Build

```sh
make compile-bundle
```

This writes `build/bundle/HexBoard_Advanced.ino.uf2`, one file with the firmware
for both processors. The first build also downloads the Pico SDK. The build ends
with checks that time-critical code stayed in fast memory and that enough memory
is left; a failed check names what moved.

`make compile-main` and `make compile-audio` build one processor, which is a
quicker way to find compile errors. Install the combined file, so that the two
processors always match.

## Install

1. In HexBoard Sync, back up the sounds and settings you care about.
2. On the HexBoard, choose **Setup → Firmware**. It restarts as a USB drive.
3. Copy `HexBoard_Advanced.ino.uf2` onto the drive.
4. Wait for the board to restart and for its display to finish updating the
   audio processor.

A normal install leaves calibration, settings, tunings and sounds in place.
Firmware that changes how those are stored can make them unreadable to the
official firmware, so keep the backup.

With the board running, you can also install from the command line on macOS:

```sh
make upload-picotool PORT=/dev/cu.usbmodemXXXX
```

To go back, install the official firmware file from the
[latest release](https://github.com/shapingthesilence/HexBoard_Advanced/releases/latest) the same way.

## If the firmware won't start

You can always reach the USB drive with the bootloader button, whatever is
installed. Of the two small buttons next to the USB port, it is the one closer to
the top edge of the board than to the left edge. The other, which is easier to
press, is the power button.

1. Unplug USB.
2. Hold the bootloader button while you plug USB back in.
3. The board appears on your computer as a USB drive. Copy a working `.uf2` file
   onto it, such as the official firmware.

## Test

The tests run on your computer. Some share code with HexBoard Sync and need
Node.js 22 or later and a copy of the HexBoard repository's `development` branch
beside this one:

```sh
git clone --branch development https://github.com/shapingthesilence/HexBoard.git ../HexBoard
make test
python3 tests/run_host_tests.py --list            # every suite
python3 tests/run_host_tests.py --suite dynamic_ji  # just one
```

After changing the key scanner or anything it shares time with, check its timing
on a board with `make test-hardware PORT=/dev/cu.usbmodemXXXX`.
