# Debugging PlayEmu and SynthEmu

The Play launcher passes every argument after `--` to QEMU. For SynthEmu,
append QEMU arguments directly to the [Synth launch command](docs/SYNTH.md#build-and-run).
Use your own firmware and a local card image.

## GDB and source symbols

Start QEMU paused at reset with its localhost GDB stub:

```sh
./run-panel.sh play-rt --firmware /path/to/my-play-rt.elf \
  --sd /path/to/card.img -- -S -gdb tcp:127.0.0.1:1234
```

For Synth, add `-S -gdb tcp:127.0.0.1:1234` to its direct QEMU command.

In another terminal:

```sh
gdb /path/to/my-play-rt.elf -ex 'target remote localhost:1234'
```

Use `break main`, `info registers`, `bt`, `x/32wx ADDRESS`, `stepi`, and
`continue` as with a hardware remote target. A matching ELF is needed for
source symbols; Polyend's release `.ppf` and extracted `.bin` files contain
no debug symbols. For a custom image you can pass its ELF directly to the
launcher. The K66 image base is `0x00000000`; RT Play starts at `0x60020000`
and Play+ at `0x60030000`. Synth v2.0.1 loads at `0x60040000`. Use
`readelf -l` on the exact ELF to confirm its sections before adding symbols
to a stripped image.

QEMU models instruction behavior, not physical Cortex pipeline timing, so
instruction traces and wall-clock measurements are useful for finding
control-flow problems but do not prove cycle counts on hardware.

## QEMU logs and peripheral traces

The machine's modeled peripherals log under the `unimp` category. Route
those logs to a durable file under `.build/`:

```sh
mkdir -p .build/debug
./run-panel.sh play-plus --firmware /path/to/PlayPlus_v1.3.0.ppf \
  -- -d unimp,guest_errors,int -D .build/debug/play-plus.log
```

For Synth, add `-d unimp,guest_errors -D .build/debug/synth.log` to its launch
command after creating `.build/debug`.

`-d help` lists QEMU log categories. `unimp` includes EVE swap and display
list checkpoints, keypad events, GPIO button mux polls, encoder steps, ADC
samples, SD transfers, audio, and USB messages. `guest_errors` reports bad
guest accesses. `int` records exceptions and can be very large. Start with
`unimp,guest_errors` and add `int` when tracking a reset or fault.

For Play RT/Play+ keypad failure testing, set `PLAY_I2C1_NO_KEYPAD=1` before
launching. The model then NACKs address `0x34` on LPI2C1 while leaving the
LPI2C2 keypad available. This tests an application's partial initialization
and recovery paths; it does not reproduce every physical bus fault. GPIO2
PSR reads also reflect driven output pins, including all four control mux
select lines.

QEMU trace events can be enabled separately:

```sh
./run-panel.sh play-rt -- -trace enable=sdhci_send_command,file=.build/debug/sd.trace
./run-panel.sh play-rt -- -trace enable=nvic_sysreg_write,file=.build/debug/irq.trace
```

The fixture tests in the [README](README.md#tests-and-debugging) are a
repeatable way to confirm whether a change still boots all three stock
images. `make panel-input-smoke` checks the control bus, while `make ui-smoke`
checks the EVE main screen. Play fixture output stays in `.build/frames/`.
For Synth, use the [stock boot, encoder and audio test](docs/SYNTH.md#verify-boot-and-pad-audio)
or the independent panel probe in that guide.

## QMP and display captures

Run with a QMP socket:

```sh
./run-panel.sh play-rt -- --qmp unix:.build/debug/qmp.sock,server=on,wait=off
```

QMP's `input-send-event` can inject keys, absolute pointer coordinates, and
mouse buttons for scripted tests. `screendump` captures QEMU's native C
faceplate, including the 320×240 EVE screen and LED colors. For a quick
interactive HMP session, use `--headless -- -monitor stdio` and enter
`screendump .build/debug/panel.ppm` at the monitor prompt.

To capture raw EVE memory and display lists for renderer diagnosis, set
environment variables before launching:

```sh
mkdir -p .build/debug/eve
PLAY_EVE_SNAPSHOT="$PWD/.build/debug/eve/play" \
PLAY_EVE_SNAPSHOT_LATEST=1 ./run-panel.sh play-rt
```

The emulator writes a `*.latest.peve` snapshot at each swap. It contains
1 MiB RAM_G plus 8 KiB RAM_DL, with a 12-byte header. `eve_frame.py` is an
optional Python reference renderer for offline comparison; the interactive
faceplate does not use it. For Play, the corresponding `*.latest.pled` file contains
322 decoded RGB LEDs. Set `PLAY_EVE_SNAPSHOT_MAX=32` to keep the first 32
swap files for startup sequence analysis.

## Audio and SD investigation

On Play+, F12 drives the separate active-high GPIO1_IO20 input used by the
stock firmware's logical button ID 12. This is a diagnostic key binding;
the physical button's label and role have not been established.

Set `PLAY_AUDIO_TRACE=1` or `PLAY_USB_TRACE=1` before launching to log the
audio queue or USB endpoint behavior. The normal launcher sends audio to the
system device. For a WAV capture, run the built QEMU binary directly with
`-M play-rt,audiodev=play -audiodev wav,id=play,path=.build/debug/audio.wav`
and the same `-kernel` and `-drive` paths shown by the launcher.

For SD problems, inspect the cached card under `.build/user/images/` or the
path supplied to `--sd`. `mk-sd.sh` makes a power-of-two FAT32 image from a
folder. On macOS, `hdiutil attach -nomount -imagekey
diskimage-class=CRawDiskImage IMAGE` exposes it as a disk; detach it when
finished. On Linux, `mdir -i IMAGE ::/` lists the root without mounting it.
The launcher keeps QEMU temporary overlays under the selected
`PLAYEMU_DATA_DIR`, so no diagnostic card data needs to go to `/private/tmp`.
