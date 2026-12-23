ARDUINO_CLI ?= $(CURDIR)/tools/arduino_cli.py
SKETCH_DIR ?= $(CURDIR)
BUILD_DIR ?= $(SKETCH_DIR)/build
FQBN ?= rp2040:rp2040:generic_rp2350
BOARD_OPTIONS ?= variantchip=RP2350B,flash=16777216_2097152,freq=150,usbstack=picosdk
MAIN_BUILD_DIR = $(BUILD_DIR)/main
MAIN_SKETCH_DIR = $(BUILD_DIR)/main-sketch/HexBoard_Advanced
PORT ?=
BAUD ?= 115200
TEST_SECONDS ?= 15
HARDWARE_TEST_OUTPUT ?= $(BUILD_DIR)/bench/scanner-regression
AUDIO_BOARD_OPTIONS ?= variantchip=RP2350A,flash=16777216_12582912,freq=250,usbstack=picosdk,psramcs=GPIO0
AUDIO_SKETCH_DIR = $(BUILD_DIR)/audio-sketch/HexBoard_Audio
AUDIO_BUILD_DIR = $(BUILD_DIR)/audio
AUDIO_RUNTIME = $(BUILD_DIR)/audio-runtime
AUDIO_MATH_OBJECTS = $(AUDIO_RUNTIME)/float_math.o,$(AUDIO_RUNTIME)/float_sci.o,$(AUDIO_RUNTIME)/double_aeabi.o,$(AUDIO_RUNTIME)/double_sci.o

.PHONY: all compile compile-main compile-audio compile-bringup upload upload-audio monitor clean board-details

all: compile

.PHONY: test test-controller test-audio test-tools check check-controller check-audio check-bundle test-hardware
test:
	python3 tests/run_host_tests.py

test-controller:
	python3 tests/run_host_tests.py --group controller

test-audio:
	python3 tests/run_host_tests.py --group audio

test-tools:
	python3 tests/run_host_tests.py --group tools

check: test compile

check-controller: test-controller compile

check-audio: test-audio compile-audio

check-bundle: test compile-bundle

# Both builds share one host test run in the same export.
.PHONY: check-release
check-release: check check-bundle

# Upload is explicit; this gate uses only the already-running main USB firmware.
test-hardware:
	test -n "$(PORT)"
	python3 tools/scanner_regression.py --port "$(PORT)" --seconds "$(TEST_SECONDS)" --output "$(HARDWARE_TEST_OUTPUT)"

compile:
	python3 tools/prepare_main_sketch.py "$(MAIN_SKETCH_DIR)"
	$(ARDUINO_CLI) compile --fqbn $(FQBN) --board-options "$(BOARD_OPTIONS)" --build-path "$(MAIN_BUILD_DIR)" "$(MAIN_SKETCH_DIR)"
	python3 tools/check_scanner_ram.py "$(MAIN_BUILD_DIR)/HexBoard_Advanced.ino.elf"
	python3 tools/check_scheduler_ram.py "$(MAIN_BUILD_DIR)/HexBoard_Advanced.ino.elf"
	python3 tools/check_main_memory.py "$(MAIN_BUILD_DIR)/HexBoard_Advanced.ino.elf"

compile-main: compile

compile-audio:
	python3 tools/build_audio_loader.py "$(BUILD_DIR)/generated" "$(ARDUINO_CLI)"
	python3 tools/prepare_audio_sketch.py "$(AUDIO_SKETCH_DIR)"
	python3 tools/prepare_audio_runtime.py "$(BUILD_DIR)/audio-runtime" "$(ARDUINO_CLI)"
	$(ARDUINO_CLI) compile --fqbn $(FQBN) --board-options "$(AUDIO_BOARD_OPTIONS)" --build-property 'compiler.c.elf.extra_flags=-Wl,--emit-relocs,$(AUDIO_RUNTIME)/audio_clocks.o,$(AUDIO_MATH_OBJECTS),--wrap=_Z19psram_reinit_timingm' --build-property 'recipe.hooks.linking.prelink.3.pattern=python3 "$(CURDIR)/tools/prepare_engine_linker.py" "{build.path}/memmap_default.ld"' --build-path "$(AUDIO_BUILD_DIR)" "$(AUDIO_SKETCH_DIR)"
	python3 tools/check_audio_runtime.py "$(AUDIO_BUILD_DIR)/HexBoard_Audio.ino.elf"
	python3 tools/check_engine_memory.py "$(AUDIO_BUILD_DIR)/HexBoard_Audio.ino.elf"
	python3 tools/check_render_memory.py "$(AUDIO_BUILD_DIR)/HexBoard_Audio.ino.elf"

compile-bringup: compile-main compile-audio

upload: compile
	test -n "$(PORT)"
	$(ARDUINO_CLI) upload -p "$(PORT)" --fqbn $(FQBN) --board-options "$(BOARD_OPTIONS)" --input-dir "$(MAIN_BUILD_DIR)" "$(SKETCH_DIR)"

upload-audio: compile-audio
	test -n "$(PORT)"
	$(ARDUINO_CLI) upload -p "$(PORT)" --fqbn $(FQBN) --board-options "$(AUDIO_BOARD_OPTIONS)" --input-dir "$(AUDIO_BUILD_DIR)" "$(AUDIO_SKETCH_DIR)"

monitor:
	test -n "$(PORT)"
	$(ARDUINO_CLI) monitor -p "$(PORT)" -c baudrate=$(BAUD)

board-details:
	$(ARDUINO_CLI) board details -b $(FQBN)

clean:
	rm -rf "$(BUILD_DIR)"

# One main UF2; blank audio is bootstrapped with an embedded SWD RAM loader.
.PHONY: compile-bundle upload-bundle
compile-bundle: compile-audio
	python3 tools/build_audio_loader.py "$(BUILD_DIR)/generated" "$(ARDUINO_CLI)"
	python3 tools/prepare_bundle.py "$(AUDIO_BUILD_DIR)/HexBoard_Audio.ino.uf2" "$(BUILD_DIR)/generated"
	python3 tools/prepare_main_sketch.py "$(MAIN_SKETCH_DIR)"
	$(ARDUINO_CLI) compile --fqbn $(FQBN) --board-options "$(BOARD_OPTIONS)" --build-property 'build.extra_flags=-DHEXBOARD_BUNDLE=1 -I $(BUILD_DIR)/generated' --build-path "$(BUILD_DIR)/bundle" "$(MAIN_SKETCH_DIR)"
	python3 tools/check_scanner_ram.py "$(BUILD_DIR)/bundle/HexBoard_Advanced.ino.elf"
	python3 tools/check_scheduler_ram.py "$(BUILD_DIR)/bundle/HexBoard_Advanced.ino.elf"
	python3 tools/check_main_memory.py "$(BUILD_DIR)/bundle/HexBoard_Advanced.ino.elf"
	python3 tools/verify_bundle.py "$(AUDIO_BUILD_DIR)/HexBoard_Audio.ino.uf2" "$(BUILD_DIR)/generated/audio_loader.bin" "$(BUILD_DIR)/bundle/HexBoard_Advanced.ino.bin"

upload-bundle: compile-bundle
	test -n "$(PORT)"
	$(ARDUINO_CLI) upload -p "$(PORT)" --fqbn $(FQBN) --board-options "$(BOARD_OPTIONS)" --input-dir "$(BUILD_DIR)/bundle" "$(SKETCH_DIR)"

.PHONY: upload-picotool
upload-picotool: compile-bundle
	test -n "$(PORT)"
	python3 tools/upload_picotool.py --port "$(PORT)" --image "$(BUILD_DIR)/bundle/HexBoard_Advanced.ino.uf2"

# A checkout of https://github.com/shapingthesilence/HexBoard, for the tests that
# share code with HexBoard Sync. Building the firmware does not need it.
WEB_SOURCE ?= ../HexBoard
export WEB_SOURCE
