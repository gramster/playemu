# Polyend Synth emulation

PlayEmu's experimental `synth` machine boots an owner-supplied Synth v2.0.1 firmware image to the Oscillator screen. Number keys `1` through `0` map to the first ten pads, with a fixed press value of 128. The window shows the firmware display. The Synth faceplate and the remaining controls are still under development.

The repository does not include firmware, card contents, or audio captures. The instructions below use an empty test card. For scenes or presets, use a FAT32 MBR image from your own Synth card.

## Build and run

Run from the repository root. Use `make build` after checking out this branch so QEMU includes the Synth machine.

```sh
make build .build/ppf-extract
mkdir -p .build/firmware
.build/ppf-extract "/path/to/Synth_v2.0.1.psf" .build/firmware
python3 make_test_sd.py .build/synth-card.img
```

On macOS, launch the window with Core Audio. Click it to focus the window, then press or hold `1` or `2` once the Oscillator screen appears.

```sh
PLAY_AUDIO_PREFILL=8192 .qemu-src/build/qemu-system-arm \
  -M synth,audiodev=synth \
  -audiodev coreaudio,id=synth,out.buffer-length=30000,out.buffer-count=8 \
  -display cocoa,zoom-to-fit=on -serial none -monitor none \
  -kernel .build/firmware/synth.bin \
  -drive if=sd,format=raw,file=.build/synth-card.img,snapshot=on
```

On Linux, use `-display sdl` and replace `coreaudio` with `pa`. That host configuration has yet to be verified for Synth. The stock image programs the virtual grid at startup. The progress display can take about a minute on the tested Mac. The SD overlay keeps the base card image read-only from the guest's perspective, and changes are discarded when QEMU exits.

## Verify boot and pad audio

```sh
python3 tests/synth/trace-boot.py .build/firmware/synth.bin .build/synth-card.img
```

The test checks that the stock firmware reached the main loop and read both transitions of an emulated pad. It writes the final display snapshot and a 44.1 kHz stereo WAV under `.build/synth-boot-*/`, and checks that quiet idle output is followed by audible PCM after the press.

The hardware probe exercises GPT1 compare, the GPIO2 ready interrupt, LPSPI4 pad packets, and one RGB write independently of the stock image. It requires `arm-none-eabi-gcc` and `arm-none-eabi-objcopy`.

```sh
python3 tests/synth/test-panel.py
```

## Model

Synth uses the shared Cortex-M7 and EVE models with its raw image loaded at `0x60040000`. The main firmware runs unmodified. The companion MCU is modeled at its SWD, SRAM, flash controller, and pad interfaces. The stock updater sends its ordinary FTFA commands to virtual flash. At runtime, the model exchanges 60 pad states and indexed RGB values over LPSPI4. GPT1 compare interrupts drive deferred pad reads. The audio model consumes the stock SAI1 DMA ring and converts its signed Q31 samples to the shared 16-bit stereo output.
