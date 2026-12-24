# PlayEmu

PlayEmu runs Polyend Play and Play+ firmware in custom QEMU machines.
The same build includes SynthEmu, experimental support for Polyend Synth.
Both run stock firmware with an interactive faceplate, display, LEDs, and audio.

- [Run PlayEmu](#run-playemu) for Play K66, Play RT, or Play+.
- [Run SynthEmu](#run-synthemu) for Synth v2.0.1.

QEMU and the faceplates run without a Python process. The build, test tools,
and blank Synth SD image generator use Python.

**Independent project.** PlayEmu is not affiliated with, endorsed by, or
supported by Polyend. Polyend, Play, and Play+ are trademarks of Polyend.
Product names are used here only to identify compatible hardware.

![Moth running in the Play+ emulator with the native faceplate](docs/images/playemu-play-plus.png)

The screenshot uses Moth's generated test project and contains no Polyend
firmware or factory SD content.

The project supplies emulator code and an unbranded faceplate. It does **not**
ship Polyend firmware, factory SD files, projects, samples, or presets. Owners
obtain those files through their own Polyend account. The launcher never
downloads them. All local firmware and SD files are ignored by Git.

## Status

| Machine | CPU | Stock UI and controls | Audio | USB MIDI |
| --- | --- | --- | --- | --- |
| `play-k66` | Cortex-M4F | Boots and accepts pads, buttons, encoders | System audio modeled | MIDI bridge available |
| `play-rt` | Cortex-M7 | Boots and accepts pads, buttons, encoders | System audio modeled | MIDI bridge available |
| `play-plus` | Cortex-M7 | Boots and accepts pads, buttons, encoders | System audio modeled | MIDI input and output tested |
| `synth` (experimental) | Cortex-M7 | v2.0.1 boots to Oscillator with 60 pads and encoder input | Pad audio tested at 44.1 kHz stereo | Unverified |

The three Play stock images reach their main screens on FAT32 cards in
automated tests. A Play+ run also received MIDI notes from a Yamaha MODX
through CoreMIDI. See the [Play boot milestones](BOOT_MILESTONES.md) and
[Synth verification](docs/SYNTH.md#verify-boot-and-pad-audio).

## Build from a clean checkout

The checked build uses QEMU 11.0.1, pinned by commit in `setup-qemu.sh`.
`make build` keeps its QEMU checkout, Python build environment, and outputs
under this repository's ignored `.qemu-src/` and `.build/` directories.
`../delugemu` is an optional local source seed for faster offline setup; no
sibling repository is required. No build step uses `/private/tmp` for its
working directory.

### macOS

Install Apple's Command Line Tools and Homebrew build dependencies:

```sh
xcode-select --install
brew install git python meson ninja pkg-config glib pixman sdl2 zlib
```

QEMU's configure step may install its pinned Python build packages into a
repo-local virtual environment. If network access is blocked, set
`QEMU_SEED=/path/to/an/existing/qemu` to reuse its source and Python build
packages, or install the packages named by `build-qemu.sh` yourself. A local
seed is an optimization, not a runtime dependency.

```sh
make setup
make build
make .build/ppf-extract
```

### Linux

Install a C compiler and QEMU's build dependencies. On Debian or Ubuntu:

```sh
sudo apt install build-essential git python3 python3-venv python3-pip \
  meson ninja-build pkg-config libglib2.0-dev libpixman-1-dev \
  libsdl2-dev zlib1g-dev libpulse-dev dosfstools mtools rsync libarchive-tools
make setup
make build
make .build/ppf-extract
```

The Play launcher uses Cocoa and Core Audio on macOS, and SDL and PulseAudio
on Linux. SynthEmu has been tested on macOS and has a separate Linux QEMU
command in its guide.

## Run PlayEmu

Select a firmware image you own. `.bin` and `.elf` images run directly. A
Polyend `.ppf` is extracted by the included **C** tool on launch; the resulting
local `.bin` files stay under `.build/user/firmware/`.

```sh
# The original Play update contains both K66 and RT firmware streams.
./run-panel.sh play-k66 --firmware /path/to/PolyendPlay_v1.6.0.ppf
./run-panel.sh play-rt  --firmware /path/to/PolyendPlay_v1.6.0.ppf

# Play+ uses its own image and SD content.
./run-panel.sh play-plus --firmware /path/to/PlayPlus_v1.3.0.ppf
```

The first run creates a local 256 MiB or larger FAT32 card in the user data
directory. To import a **previously downloaded** factory SD ZIP, pass it on
the first launch while the selected card folder is empty:

```sh
./run-panel.sh play-rt --firmware /path/to/PolyendPlay_v1.6.0.ppf \
  --factory-zip /path/to/Polyend_Play_SD_1.4-20231117.zip
./run-panel.sh play-plus --firmware /path/to/PlayPlus_v1.3.0.ppf \
  --factory-zip /path/to/Play_Plus_SD_1.3.0.zip
```

K66 and RT Play share the Play SD folder; Play+ has a separate one. Automatic
first run import happens only when the selected firmware matches one of the
three verified stock binaries and the card folder is empty. The ZIP is
extracted into the ignored user data folder, preserving its projects, samples,
and Play+ patches. Later launches reuse the image and do not reimport or
replace existing files. An empty ZIP choice creates a blank FAT32 card.

`make panel MACHINE=play-rt` runs the configured firmware, and `make menu`
opens a launcher menu. On macOS the menu uses native file and folder pickers;
on Linux it uses the terminal. It offers device selection, a firmware image,
the firmware folder, an SD folder or raw image, a factory ZIP, audio, and USB
MIDI. These settings are stored as plain data in `.build/user/settings.conf`.
Set `PLAYEMU_DATA_DIR` to move settings, card folders, cached images, and MIDI
pipes to another durable location. For an installed app, use a user data
directory rather than the application bundle.

The CLI overrides menu settings without changing them:

```sh
./run-panel.sh --help
./run-panel.sh play-plus --firmware /path/to/custom.bin --sd /path/to/card_rw
./run-panel.sh play-rt --no-audio --headless
```

## Run SynthEmu

SynthEmu uses the `synth` QEMU machine. Follow the [SynthEmu guide](docs/SYNTH.md#build-and-run)
to extract your `Synth_v2.0.1.psf`, create a blank FAT32 card image, and launch
the faceplate on macOS or Linux. Run those commands directly with QEMU.
`run-panel.sh`, `make panel`, and `make menu` select Play models.

After the virtual grid update finishes, click a pad or press a number key to
play a note. Click an encoder half for one step, or drag horizontally from
anywhere on the encoder to turn in either direction. The [Synth controls](docs/SYNTH.md#controls)
cover the screen encoder push, scrolling, and keyboard input.

## PlayEmu SD folders and images

SynthEmu takes a [raw FAT32 card image](docs/SYNTH.md#using-your-own-synth-card)
directly in its QEMU launch command. The folder import and write-back options
below belong to the Play launcher.

Raw third-party RT/Play+ application images may expect the clock state left
by the device bootloader. For Moth development images, opt in to that handoff
when running without the Polyend bootloader:

```sh
PLAY_BOOTLOADER_CLOCKS=1 ./run-panel.sh play-rt --firmware /path/to/moth-rt.bin
PLAY_BOOTLOADER_CLOCKS=1 ./run-panel.sh play-plus --firmware /path/to/moth-plus.bin
```

This sets the FlexSPI root and gates SEMC PFD2 before the image starts. Stock
firmware can continue to use the default emulator clock state.

`--sd` accepts an existing raw FAT image or a folder. A folder is formatted
into a power of two sized FAT32 image (minimum 256 MiB) under the durable user
data directory. QEMU sees a real SD card. On macOS, the formatter uses the
built-in `hdiutil`, `newfs_msdos`, `diskutil`, and `rsync`; on Linux it uses
`mkfs.fat`, `mcopy`, and `rsync`. No system temp volume is used for these
images. Stock RT Play reached its UI on a card produced by this formatter.

An ordinary folder is treated as a read-only source: guest changes are
discarded after the run. If its name ends in `_rw`, guest changes are mirrored
back when QEMU closes normally. If you edit the host folder while QEMU runs,
write-back merges additions and changes without deleting host files. If QEMU
crashes, the cached image remains in `images/` for recovery and the source
folder is left alone. An explicit raw image is directly writable and persists
guest changes. Only run one emulator against a given image at a time.

To build an image manually:

```sh
./mk-sd.sh /path/to/card-folder /path/to/play-sd.img
./run-panel.sh play-rt --sd /path/to/play-sd.img \
  --firmware /path/to/custom.bin
```

## PlayEmu faceplate controls

See [SynthEmu controls](docs/SYNTH.md#controls) for its horizontal encoder drags,
60-pad grid, and keyboard bindings.

- Left click and hold a pad or button to press it. Right click toggles a
  latch; right click again or press Escape to release it. Pressed or latched
  pads fill orange, and active buttons fill orange with a bright border.
- Computer Shift holds the Play Shift button. Number keys `1` through `0`
  trigger the first ten left keypad scancodes. The Shift button on the
  faceplate lights while computer Shift is held.
- Click the left or right half of an encoder for one step. Hold and drag for
  repeated steps; the mouse wheel also turns it. The **outlined center of the
  main encoder** is its push area. Fixed vertical lines on the fifteen knobs
  mark their left and right click halves; they do not show a knob value.
  The clicked half lights orange during a drag and briefly after a turn.
  Pushing the main encoder lights its outlined center.
- The lower-left faceplate label identifies the emulated Play model.

The faceplate uses measured geometry from the supplied line art, a
logo-free redraw, and photo-derived colors. The complete faceplate is
1536×1128. The EVE display is exactly
320×240 physical pixels within it. The panel lifts dark display colors so
stock menu selections remain visible; set `PLAY_DISPLAY_GAMMA=1` for the raw
EVE colors. Lit pads are brightened for visibility while unlit pads keep their
faceplate color. On macOS, Cocoa sizes the initial window and fullscreen panel
to the largest integer pixel scale that fits the available area. The panel
uses absolute pointer input without capturing the macOS cursor, so the menu
bar remains reachable. See
[skin measurements](skin/README.md).

## Audio and MIDI

SynthEmu uses its QEMU audio backend and has a [pad-audio verification test](docs/SYNTH.md#verify-boot-and-pad-audio).
The USB MIDI bridge instructions below are for Play models.

System audio is enabled by default; pass `--no-audio` if no output device is
available. The project previously verified clean, correct-speed stock audio
on macOS. USB MIDI via CoreMIDI uses a small native C bridge:

```sh
make midi-bridge
./run-panel.sh play-plus --usb-midi --firmware /path/to/PlayPlus_v1.3.0.ppf
```

Route a physical MIDI keyboard to the `PlayEmu play-plus` virtual input in a
CoreMIDI routing tool. In stock Play+ settings, select USB as the Notes In
source. The emulator can expose USB MIDI input and output, but the firmware's
own settings determine what it listens to and transmits.

## Tests and debugging

Tests use Python for orchestration and comparison; they are not part of the
interactive emulator. Put the owner-supplied Play and Play+ `.ppf` files in
ignored `firmware-sources/`, then run:

```sh
make fixtures
make smoke
make fat32-smoke
make panel-input-smoke
make ui-smoke
```

`make fixtures` verifies the two known PPF hashes and emits local binaries.
`make panel-input-smoke` exercises both pad buses, Shift, latches, buttons,
encoder directions, and knobs on all three stock images. `make ui-smoke`
checks stock main-screen display lists. Some specialized tests need optional
owner content or a custom firmware and are described in
[debugging](DEBUGGING.md). Factory downloads and generated images stay in
ignored directories and must never be added to Git.

For Synth, run the [stock firmware and pad-audio test](docs/SYNTH.md#verify-boot-and-pad-audio)
or the independent panel probe. See [debugging](DEBUGGING.md) for logs, EVE
snapshots, QMP, and GDB on either emulator.

## Source layout

- `qemu/play_ce.c` defines the Play K66, Play RT, Play+, and Synth machines and peripherals.
- `qemu/play_skin.c`: native faceplate, EVE renderer and LED composite.
- `run-panel.sh`, `sd-folder.sh`, `mk-sd.sh`: launch, SD folder import and
  write-back.
- `ppf-extract.c`: native owner-supplied firmware extractor.
- `skin/`: measured layout, generated unbranded art, and design notes.
- `*_smoke.py`: optional headless regression tests.

Code is GPL-2.0-or-later. EVE raster coverage derived from FreePlay's
MIT-licensed renderer is noted in `third_party/FreePlay-LICENSE`.
Moth SDK keypad and button mappings are credited in the source and
`third_party/Moth-LICENSE`.
