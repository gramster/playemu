# Play firmware emulator

This directory contains a QEMU machine for the Play family. It boots Arm
firmware bytes; it is separate from Moth's host-compiled `play-sim` UI simulator.
The first machine is `play-k66`, a minimal Cortex-M4F/CPU-and-memory skeleton.
Its peripheral window currently logs unimplemented accesses. It is **not** a
claim that stock firmware reaches the UI, nor a hardware validation.

## Set up on the repository volume

```sh
make -C emulator setup
make -C emulator build
make -C emulator fixtures
make -C emulator smoke
```

`setup` clones pinned QEMU v11.0.1 into `emulator/.qemu-src/`, preferring the
local `../delugemu/qemu` source if present. This is an independent checkout;
the dirty Delugemu source and build directories are never modified. Set
`QEMU_SEED=/path/to/qemu` to use another local source. The scripts and source
here are tracked, while QEMU and its build outputs stay in the repository's
ignored directories. No part of the build uses `/private/tmp`.
`build` can copy the Python packages from Delugemu's existing QEMU build into
`emulator/.build/python-site/` when package installation is unavailable; this
copy is local to this repo and does not alter Delugemu.

`fixtures` checks the exact SHA-256 of each user-provided stock PPF, splits the
original Play's two Intel HEX streams, and emits flat local binaries plus a
manifest into `.build/firmware/`. Firmware bytes are never tracked. `smoke`
checks that stock K66 reset executes its watchdog unlock and reaches the first
MCG clock-status poll. It stops there because MCG is not modeled yet.

The `play-k66` skeleton maps 2 MiB flash, 64 KiB lower SRAM, 192 KiB upper
SRAM, 32 MiB external SDRAM, and the K66 peripheral window. These are candidate
addresses from the stock and Moth SDK analyses. The early MMIO trace determines
which real peripheral behavior to add next. Subsequent epic tasks add i.MX RT
Play/Play+ machines, EVE, controls, SD, audio, MIDI and Moth images.

The pinned QEMU commit is `6e9a825c1d4e7b62d072e99a89ecd1a74c7f0d55`.
The emulator's machine source is GPL-2.0-or-later because it links into QEMU.

See [BOOT_MILESTONES.md](BOOT_MILESTONES.md) for the observed reset trace and
the next stock firmware checkpoints. An interactive Play graphic skin is a
later epic task, after the panel input, display, and LED devices exist. It can
then render the same device state used by headless runs.
