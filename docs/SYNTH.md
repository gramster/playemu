# Polyend Synth emulation

PlayEmu's experimental `synth` machine boots an owner-supplied Synth v2.0.1 firmware image to the Oscillator screen. The full faceplate displays the firmware screen and all 60 pad colors. Its artwork is drawn from front-panel reference geometry and carries no Polyend logo.

The repository does not include firmware, card contents, or audio captures. The instructions below use an empty test card. For scenes or presets, use a FAT32 MBR image from your own Synth card.

## Build and run

Run from the repository root. Use `make build` after checking out this branch so QEMU includes the Synth machine.

```sh
make build .build/ppf-extract
mkdir -p .build/firmware
.build/ppf-extract "/path/to/Synth_v2.0.1.psf" .build/firmware
python3 make_test_sd.py .build/synth-card.img
```

On macOS, launch the window with Core Audio. Wait for the grid update to finish, then click a pad or use the number keys once the Oscillator screen appears.

```sh
PLAY_AUDIO_PREFILL=4096 .qemu-src/build/qemu-system-arm \
  -M synth,audiodev=synth \
  -audiodev coreaudio,id=synth,timer-period=5000,out.buffer-length=12000,out.buffer-count=4 \
  -display cocoa,show-cursor=on,zoom-to-fit=on -serial none -monitor none \
  -kernel .build/firmware/synth.bin \
  -drive if=sd,format=raw,file=.build/synth-card.img,snapshot=on
```

On Linux, use `-display sdl` and `-audiodev pa,id=synth`. That host configuration has yet to be verified for Synth. The stock image programs the virtual grid at startup. The progress display can take about a minute on the tested Mac. The SD overlay keeps the base card image read-only from the guest's perspective, and changes are discarded when QEMU exits.

On macOS, the window opens at the largest whole-number scale that fits the visible desktop. Drag an edge to snap to another scale, or press Control–Command–F for fullscreen. The native 320 × 240 LCD and the rest of the faceplate scale together in Mac backing pixels. On a desktop too small for 1×, the window fits available space. The pointer remains visible and can leave the window normally.

## Controls

- Click a pad or button to press it. Release the mouse button to release it. Right-click toggles a hold, and Escape clears latched controls.
- Number keys `1` through `0` press the first ten pads. Keyboard Shift operates the faceplate Shift button. Pad presses use a fixed velocity input of 128.
- Click the left half of any encoder to turn counterclockwise one step, or the right half to turn clockwise one step. Drag horizontally from anywhere on an encoder to turn it. Drag left to decrease or right to increase, and reverse direction during the same drag to turn back. The active direction lights orange.
- Click the outlined center of the large screen encoder to push it. Scrolling over any encoder turns it.

When launching from another directory, set `PLAY_SYNTH_SKIN_PATH` to the absolute path of `skin/synth-faceplate.rgb.zlib`. The artwork is an included asset. If you change the layout, regenerate it on macOS with `swift -module-cache-path .build/swift-cache skin/build_synth_art.swift | python3 skin/pack_synth_art.py`.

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

The EVE model presents frames at scanout boundaries derived from the firmware’s display timing. Display updates redraw the LCD region, and input highlights trigger a faceplate redraw without waiting for the host’s display polling interval. On macOS, passive pointer motion stays on the host without taking QEMU’s main lock. The emulator still runs the firmware’s audio engines on the emulated CPU, so larger chords and more demanding patches can overload it.
