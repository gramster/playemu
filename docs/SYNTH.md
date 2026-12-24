# SynthEmu

SynthEmu runs owner-supplied Polyend Synth v2.0.1 firmware in PlayEmu's
experimental `synth` QEMU machine. Its faceplate includes the stock LCD,
60 pads and their LEDs, 15 parameter encoders, and the large screen encoder.
For Play and Play+, use the [PlayEmu launcher](../README.md#run-playemu).

## Build and run

Run these commands from the repository root after installing the
[build dependencies](../README.md#build-from-a-clean-checkout). Supply your
own `Synth_v2.0.1.psf` update file. The extractor checks the Intel HEX
records and writes `.build/firmware/synth.bin`. The blank card generator uses
Python 3.9 or newer.

```sh
make build .build/ppf-extract
mkdir -p .build/firmware
.build/ppf-extract "/path/to/Synth_v2.0.1.psf" .build/firmware
test -e .build/synth-card.img || python3 make_test_sd.py .build/synth-card.img
```

### macOS

```sh
PLAY_AUDIO_PREFILL=4096 .qemu-src/build/qemu-system-arm \
  -M synth,audiodev=synth \
  -audiodev coreaudio,id=synth,timer-period=5000,out.buffer-length=12000,out.buffer-count=4 \
  -display cocoa,show-cursor=on,zoom-to-fit=on -serial none -monitor none \
  -kernel .build/firmware/synth.bin \
  -drive if=sd,format=raw,file=.build/synth-card.img,snapshot=on
```

Wait for the grid update to finish. It can take about a minute on the tested
Mac. When the Oscillator screen appears, click a pad or press a number key to
hear a note. The window opens at a whole-number scale when space permits.
Drag an edge to resize, or press Control–Command–F for fullscreen. Cocoa
scales the LCD and faceplate together and leaves the pointer free.

### Linux

The equivalent launch uses SDL and PulseAudio. This configuration is
untested for SynthEmu.

```sh
.qemu-src/build/qemu-system-arm \
  -M synth,audiodev=synth -audiodev pa,id=synth \
  -display sdl -serial none -monitor none \
  -kernel .build/firmware/synth.bin \
  -drive if=sd,format=raw,file=.build/synth-card.img,snapshot=on
```

## Using your own Synth card

The blank card is enough to boot and play. To load your own scenes or
presets, substitute the path to a raw SD image with an MBR and FAT32
partition in the `-drive` option. The Play launcher's folder import and
factory ZIP options are specific to Play.

With `snapshot=on`, QEMU sends guest writes to a temporary overlay and
discards them on exit. To keep Synth edits, make a separate working copy of
your card image, point QEMU at that copy, and remove `,snapshot=on`.
Use one emulator at a time per writable image.

## Controls

- Click and hold a pad or button to press it. Right-click toggles a hold, and
  Escape clears latched controls.
- Number keys `1` through `0` press the first ten pads. Keyboard Shift operates
  the faceplate Shift button. Pad presses use a fixed velocity input of 128.
- Click the left half of an encoder to turn counterclockwise one step or the
  right half to turn clockwise. The step happens when you release the click.
- Start a horizontal drag anywhere on an encoder, including its center. Move
  left to decrease the value or right to increase it. You can reverse
  direction during the same drag. The active side lights orange.
- Click the outlined center of the large screen encoder to push it. Scroll
  over any encoder to turn it.

## Troubleshooting

- If the window shows only the LCD, launch from the repository root or set
  `PLAY_SYNTH_SKIN_PATH` to the absolute path of `skin/synth-faceplate.rgb.zlib`.
  See the [faceplate notes](../skin/README.md#synth-faceplate) to regenerate the
  artwork.
- If a parameter knob's first step after a pause has no effect, try one more
  step. The stock firmware can ignore the first step after idle.
- If audio breaks up on a heavy patch or chord, try fewer simultaneous notes.
  The stock audio engines run on the emulated Cortex-M7.

## Verify boot and pad audio

```sh
python3 tests/synth/trace-boot.py .build/firmware/synth.bin .build/synth-card.img
```

The test checks stock firmware boot, pad presses and releases, the screen encoder position, and uniform decoded parameter-knob steps over full turns and drags. It also switches between firmware pages repeatedly to check that the display keeps responding when the EVE command FIFO wraps. It writes the final display snapshot, a faceplate screenshot, and a 44.1 kHz stereo WAV under `.build/synth-boot-*/`, and checks that quiet idle output is followed by audible PCM after the press.

The hardware probe exercises GPT1 compare, the GPIO2 ready interrupt, LPSPI4 pad packets, and one RGB write independently of the stock image. It requires `arm-none-eabi-gcc` and `arm-none-eabi-objcopy`.

```sh
python3 tests/synth/test-panel.py
```

## Model

Synth uses the shared Cortex-M7 and EVE models with its raw image loaded at `0x60040000`. The main firmware runs unmodified. The companion MCU is modeled at its SWD, SRAM, flash controller, and pad interfaces. The stock updater sends its ordinary FTFA commands to virtual flash. At runtime, the model exchanges 60 pad states and indexed RGB values over LPSPI4. GPT1 compare interrupts drive deferred pad reads. The audio model consumes the stock SAI1 DMA ring and converts its signed Q31 samples to the shared 16-bit stereo output. The macOS command uses a shorter audio buffer for lower pad-to-sound latency.

The EVE model presents frames at scanout boundaries derived from the firmware’s display timing. Display updates redraw the LCD region, and input highlights trigger a faceplate redraw without waiting for the host’s display polling interval. On macOS, passive pointer motion stays on the host without taking QEMU’s main lock.
