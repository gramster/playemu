# Play firmware emulator

This directory contains a QEMU machine for the Play family. It boots Arm
firmware bytes; it is separate from Moth's host-compiled `play-sim` UI simulator.
The machines are `play-k66` (Cortex-M4F) and `play-rt`/`play-plus`
(Cortex-M7), each with a minimal CPU, memory map, and early peripheral model.
Unmodeled accesses are logged. The current smoke checkpoints do **not** show
that stock firmware reaches the UI or validate physical hardware.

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
checks all three stock reset paths: K66 initializes I2C0 and I2C2, handles
an audio DMA interrupt, configures the codec, starts ADC conversion, and reads
FT81x ID over SPI2; RT Play and Play+ initialize their codec
and keypad buses, read FT81x ID `0x7c`, and submit a first display swap. K66
also submits its first display swap. The
first lists clear the panel to black, then all three submit drawing commands
and a second display swap through the FT81x command FIFO. With an attached
FAT32 card, all three build main-screen display lists and issue menu labels.
The local graphic panel displays EVE output and sends pad clicks to the stock
firmware. Its renderer retains bitmap handle state across the first 32 swaps
and draws the stock rounded rectangles and lines with subpixel coverage.

`make -C emulator frames` captures the second EVE swap from each stock image
and writes `emulator/.build/frames/play-*.ppm`. Its headless renderer handles
the observed bitmap, custom-font text, lines, rectangles, and clear
instructions. All three second frames show the same centered Polyend startup
bitmap. Later swaps can contain stock menu text. In a captured Play+
main-screen sequence, the first two swaps matched FreePlay's EVE renderer
exactly; the next two differed by at most one RGB level in 488 of 76,800
pixels. Other graphics paths still need validation.
An audit of 505 locally captured stock display lists found no unsupported
opcode before the first `DISPLAY` instruction. The renderer now stops at that
instruction even when stale bytes occupy its reserved argument bits; this
removes stray left-edge glyphs from the Play+ text-entry screen.
The binary `*.swap2.peve` files beside the PPMs contain the 1 MiB EVE RAM_G
and 8 KiB RAM_DL snapshot for further renderer work.

`make -C emulator ui-smoke` boots the three stock images with populated FAT32
cards, captures their main-screen EVE swap, and checks that the lists
contain custom-font glyphs and visible pixels on both sides of the panel.
The generated `emulator/.build/frames/play-*-ui.ppm` files are headless
previews; EVE effects and input are still incomplete.

QEMU number keys `1` through `0` enter the first ten left-keypad scancodes.
On K66, the TCA8418 event FIFO is read over I2C0 after a PORTE IRQ63; on RT
Play and Play+, it is read over LPI2C1 after a GPIO2 IRQ83. `make -C emulator
input-smoke` sends `sendkey 1` through the QEMU monitor and checks that press
and release reach each stock firmware, cause another display swap, and do not
request a reset. Moth's tested 160-pad keymap is also present byte-for-byte
in all three stock images. `make -C emulator panel-input-smoke` clicks the
first and last pads and verifies both keypad buses on all three boards.

Run the unbranded graphic panel after `make -C emulator build` and
`make -C emulator fat32-smoke`:

```sh
make -C emulator panel MACHINE=play-k66
make -C emulator panel MACHINE=play-rt
make -C emulator panel MACHINE=play-plus
```

The panel runs the selected stock firmware in QEMU, displays the latest EVE
frame, and sends mouse clicks on the 20 by 8 pad grid as press and release
events. Number keys 1 through 0 send the original ten left-keypad scancodes.
The faceplate uses measured control positions from the supplied line image and
colors/material from the supplied photo; see [skin measurements](skin/README.md).
Its native 1536×1128 image contains a pixel-exact 320×240 screen. On a
1920×1080 desktop the window trims the unused top and bottom margins to keep
the controls and display at native resolution; it halves the preview if the
desktop is smaller. `python3 panel.py --full-size` forces the complete native
image when run from the emulator directory. Screen/right buttons and
encoder push now reach the stock 12-way GPIO mux on all three boards: GPIOA
on K66, GPIO2 selects plus GPIO1 input on RT Play and Play+. Scroll over the
main encoder or any of the 15 knobs to turn it. K66 receives encoder pin
interrupts; RT Play and Play+ read the ENC1 position counter. The knobs feed
the stock ADC channels behind the shared 15-slot mux. The panel also displays
the stock RGB pad colors decoded from each board's 322-LED SPI DMA frame.
Knob graphics remain placeholders. Display workflows outside the captured
stock screens still need visual validation.
Closing the window terminates its QEMU process. The panel and its local
snapshots are under `emulator/.build/panel/`.
QEMU's copy-on-write SD overlays for the panel and snapshot-based smoke checks
use `qemu-tmp` under their `.build` output directory; they do not consume the
system temp volume.

`make -C emulator card-smoke` attaches a generated blank 64 MiB card to each
profile and checks stock SD commands. The QEMU card-backed controller is
selected with `-drive if=sd,format=raw,file=<image>`; without a drive, the
fast no-card placeholder remains in use. All three stock images initialize
the card and reach CMD17. `make -C emulator fat32-smoke` generates separate
writable MBR/FAT32 cards and verifies that all three images create
`FIRMWARE`, `SAMPLES`, and `PROJECTS`; Play+ also creates `PATCHES`. The check
then reboots each image against its populated card and observes sector reads.
It also checks that none requests a software reset during the second boot.
`make -C emulator knob-ui-smoke` waits for each stock main screen to settle,
then verifies that turns on knob 5 change rendered pixels while the idle
screen remains fixed.
`make -C emulator led-smoke` mounts those FAT32 cards, waits for the stock
LED DMA interrupt, and checks that all three firmwares produce the same
colored 322-LED frame. Set `PLAY_EVE_SNAPSHOT=<prefix>` when running QEMU
directly to save the latest decoded colors in `<prefix>.latest.pled`.
`make -C emulator midi-uart-smoke` checks three-byte receive and transmit
through the K66 UART4 and RT LPUART4 register models, each connected to a
QEMU host pipe. This verifies the DIN register and byte transport, but does
not exercise the stock firmware's MIDI parser.
`make -C emulator usb-midi-smoke` attaches a virtual USB host to serial port
1, enumerates all three stock images, and sends separate USB MIDI note on/off
packets. The K66 USB FS model uses its BDT and IRQ53; the RT boards use their
USB1 queue heads and IRQ113. K66's stock configuration descriptor places MIDI
OUT on endpoint 5 and MIDI IN on endpoint 4. The RT boards use endpoint 1.
The second serial pipe carries raw four-byte USB MIDI event packets in both
directions; for example, `-serial none -serial pipe:/path/to/usb-midi`.
On macOS, `make -C emulator midi-bridge` builds a small CoreMIDI bridge.
Launch the graphic panel with `--usb-midi` to expose virtual CoreMIDI input
and output ports named `Play CE <machine>`; desktop MIDI apps can then send
notes to the stock firmware and receive its USB MIDI output. Run
`make -C emulator midi-bridge-smoke` to check note and SysEx traffic in both
directions through the bridge. The ports exist while the panel is open.
`make -C emulator usb-midi-loopback-smoke` also builds the Play+ USB loopback
app with the repo-local Arm toolchain and checks that note on/off packets return
byte for byte through USB IN. With `../moth-sdk` available,
`make -C emulator usb-midi-moth-smoke` builds a K66 loopback fixture from
Moth's SDK, keeping all compiler outputs in ignored `emulator/.build/`, and
checks the same round trip on endpoints 3 OUT and 4 IN. Stock firmware accepts
and rearms the OUT endpoint in all three models. Its MIDI parser and stock
USB IN behavior still need direct verification.
`make -C emulator audio-smoke` verifies RT Play and Play+ take periodic eDMA0
half-buffer interrupts, execute their stock audio callbacks, and keep drawing
the display. K66's DMA1 audio interrupt is covered by `smoke`.
The panel accepts `--audio` to play the stock 44.1 kHz stereo stream through
macOS CoreAudio, or `--record-wav <path>` to save it through QEMU's WAV backend.
The local QEMU build carries the Delugemu CoreAudio patch for host sample-rate
and multichannel layouts. The panel also uses an audio staging queue and a
larger CoreAudio buffer for steadier live playback. Both board models schedule
their 128-frame DMA blocks from an absolute 44.1 kHz sample clock, keeping
playback speed stable when a QEMU callback runs late.
`make -C emulator audio-output-smoke` checks a valid WAV stream from each
board. The empty test cards contain no samples, so those recordings are silent.
`make -C emulator sample-import-smoke` copies each populated test card, adds
a one-second WAV, imports it through the stock menu, and verifies that the
imported PCM payload matches on K66 Play, RT Play, and Play+.
`make -C emulator sample-playback-smoke` then places a stock step trigger,
presses Play, and verifies matching 440 Hz output from all three QEMU WAV
recordings.

For a local test with full factory projects, run `make -C emulator fat32-smoke`
and then:

```sh
python3 emulator/factory_project_smoke.py \
  --play-zip "$HOME/Downloads/Polyend_Play_SD_1.4-20231117.zip" \
  --plus-zip "$HOME/Downloads/Play_Plus_SD_1.3.0.zip"
```

This opt-in check uses the neighboring `freeplay` repository's FAT32 writer.
It opens House on K66 Play and RT Play, and Play+ Beatz on Play+, through the
stock project browser, checks that every project pattern and sample reaches
the workspace, presses Play, and verifies nonzero stereo output. It only
writes extracted factory files, card images, and recordings to ignored
`emulator/.build/` paths; do not add those files to Git.

The `play-k66` machine maps 2 MiB flash, 64 KiB lower SRAM, 192 KiB upper
SRAM, 32 MiB external SDRAM, and the K66 peripheral window. The RT machines
map FlexSPI flash, ITCM, DTCM, OCRAM, and two 16 MiB SDRAM windows. Play+ also
copies code into ITCM during startup. These are candidate addresses from the
stock and Moth SDK analyses. Moth images remain an epic task.

The pinned QEMU commit is `6e9a825c1d4e7b62d072e99a89ecd1a74c7f0d55`.
The emulator's machine source is GPL-2.0-or-later because it links into QEMU.

See [BOOT_MILESTONES.md](BOOT_MILESTONES.md) for the observed reset trace and
the next stock firmware checkpoints. The graphic skin now uses the same EVE
snapshot and keypad event paths as the headless checks.
For display diagnosis, set `PLAY_EVE_SNAPSHOT_MAX` to a value from 2 through 32
alongside `PLAY_EVE_SNAPSHOT=<prefix>` to capture later EVE swaps, or set
`PLAY_EVE_SNAPSHOT_LATEST=1` to atomically publish a live
`<prefix>.latest.peve` snapshot at every swap.
