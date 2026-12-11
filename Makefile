PYTHON ?= python3
QEMU := .qemu-src
QEMU_BINARY := $(QEMU)/build/qemu-system-arm
FIRMWARE := .build/firmware
SOURCE_DIR ?= firmware-sources

.PHONY: setup build fixtures smoke frames card-smoke fat32-smoke ui-smoke input-smoke panel-input-smoke knob-ui-smoke led-smoke audio-smoke audio-output-smoke sample-import-smoke sample-playback-smoke midi-uart-smoke usb-midi-smoke midi-bridge midi-bridge-smoke panel menu

.build/ppf-extract: ppf-extract.c
	@mkdir -p .build
	$(CC) -std=c11 -Wall -Wextra -Werror $< -o $@

setup:
	./setup-qemu.sh

build: setup
	./build-qemu.sh

fixtures:
	$(PYTHON) prepare_firmware.py --source-dir $(SOURCE_DIR) --out-dir $(FIRMWARE)

smoke: fixtures
	@test -x $(QEMU_BINARY) || { echo 'Build QEMU first: make build' >&2; exit 1; }
	@$(QEMU_BINARY) -machine help | grep -q '^play-k66 ' || { echo 'play-k66 machine is missing' >&2; exit 1; }
	@$(QEMU_BINARY) -machine help | grep -q '^play-rt ' || { echo 'play-rt machine is missing' >&2; exit 1; }
	@$(QEMU_BINARY) -machine help | grep -q '^play-plus ' || { echo 'play-plus machine is missing' >&2; exit 1; }
	@$(PYTHON) smoke.py --qemu $(QEMU_BINARY) --machine play-k66 --firmware $(FIRMWARE)/play-k66.bin
	@$(PYTHON) smoke.py --qemu $(QEMU_BINARY) --machine play-rt --firmware $(FIRMWARE)/play-rt.bin
	@$(PYTHON) smoke.py --qemu $(QEMU_BINARY) --machine play-plus --firmware $(FIRMWARE)/play-plus.bin

frames: fixtures
	@test -x $(QEMU_BINARY) || { echo 'Build QEMU first: make build' >&2; exit 1; }
	@$(PYTHON) frame_smoke.py --qemu $(QEMU_BINARY) --firmware-dir $(FIRMWARE) --out-dir .build/frames

card-smoke: fixtures
	@test -x $(QEMU_BINARY) || { echo 'Build QEMU first: make build' >&2; exit 1; }
	@$(PYTHON) card_smoke.py --qemu $(QEMU_BINARY) --firmware-dir $(FIRMWARE) --out-dir .build/card

fat32-smoke: fixtures
	@test -x $(QEMU_BINARY) || { echo 'Build QEMU first: make build' >&2; exit 1; }
	@$(PYTHON) fat32_smoke.py --qemu $(QEMU_BINARY) --firmware-dir $(FIRMWARE) --out-dir .build/card

ui-smoke: fat32-smoke
	@$(PYTHON) ui_smoke.py --qemu $(QEMU_BINARY) --firmware-dir $(FIRMWARE) --card-dir .build/card --out-dir .build/frames

input-smoke: fat32-smoke
	@$(PYTHON) input_smoke.py --qemu $(QEMU_BINARY) --firmware-dir $(FIRMWARE) --card-dir .build/card --out-dir .build/frames

panel-input-smoke: fat32-smoke
	@$(PYTHON) panel_input_smoke.py --qemu $(QEMU_BINARY) --firmware-dir $(FIRMWARE) --card-dir .build/card --out-dir .build/frames

knob-ui-smoke: fat32-smoke
	@$(PYTHON) knob_ui_smoke.py --qemu $(QEMU_BINARY) --firmware-dir $(FIRMWARE) --card-dir .build/card --out-dir .build/frames

led-smoke: fat32-smoke
	@$(PYTHON) led_smoke.py --qemu $(QEMU_BINARY) --firmware-dir $(FIRMWARE) --card-dir .build/card --out-dir .build/frames

audio-smoke: fixtures
	@$(PYTHON) audio_smoke.py --qemu $(QEMU_BINARY) --firmware-dir $(FIRMWARE)

audio-output-smoke: fixtures
	@$(PYTHON) audio_output_smoke.py --qemu $(QEMU_BINARY) --firmware-dir $(FIRMWARE) --out-dir .build/frames

sample-import-smoke: fat32-smoke
	@$(PYTHON) sample_import_smoke.py --qemu $(QEMU_BINARY) --firmware-dir $(FIRMWARE) --card-dir .build/card --out-dir .build/frames

sample-playback-smoke: sample-import-smoke
	@$(PYTHON) sample_playback_smoke.py --qemu $(QEMU_BINARY) --firmware-dir $(FIRMWARE) --card-dir .build/frames --out-dir .build/frames

midi-uart-smoke: fixtures
	@$(PYTHON) midi_uart_smoke.py --qemu $(QEMU_BINARY) --firmware-dir $(FIRMWARE) --out-dir .build/frames

usb-midi-smoke: fat32-smoke
	@$(PYTHON) usb_midi_smoke.py --qemu $(QEMU_BINARY) --firmware-dir $(FIRMWARE) --card-dir .build/card --out-dir .build/frames

midi-bridge: .build/usb_midi_coremidi

.build/usb_midi_coremidi: usb_midi_coremidi.c
	@mkdir -p .build
	clang -std=c11 -Wall -Wextra -Werror -framework CoreMIDI -framework CoreFoundation $< -o $@

midi-bridge-smoke: midi-bridge .build/usb_midi_bridge_smoke
	@$(PYTHON) usb_midi_bridge_smoke.py --bridge .build/usb_midi_coremidi --tester .build/usb_midi_bridge_smoke --out-dir .build/frames

.build/usb_midi_bridge_smoke: usb_midi_bridge_smoke.c
	@mkdir -p .build
	clang -std=c11 -Wall -Wextra -Werror -framework CoreMIDI -framework CoreFoundation $< -o $@

panel: .build/ppf-extract
	@./run-panel.sh $(or $(MACHINE),play-rt)

menu: .build/ppf-extract
	@./run-panel.sh --menu
