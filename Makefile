PYTHON ?= python3
QEMU := .qemu-src
QEMU_BINARY := $(QEMU)/build/qemu-system-arm
FIRMWARE := .build/firmware

.PHONY: setup build fixtures smoke

setup:
	./setup-qemu.sh

build: setup
	./build-qemu.sh

fixtures:
	$(PYTHON) prepare_firmware.py --source-dir .. --out-dir $(FIRMWARE)

smoke: fixtures
	@test -x $(QEMU_BINARY) || { echo 'Build QEMU first: make -C emulator build' >&2; exit 1; }
	@$(QEMU_BINARY) -machine help | rg -q '^play-k66 ' || { echo 'play-k66 machine is missing' >&2; exit 1; }
	@$(PYTHON) smoke.py --qemu $(QEMU_BINARY) --firmware $(FIRMWARE)/play-k66.bin
