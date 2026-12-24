# Play stock firmware boot milestones

This file describes Play and Play+ firmware. For Synth v2.0.1 boot and input
verification, see the [SynthEmu guide](docs/SYNTH.md#verify-boot-and-pad-audio).

The local fixture builder checks the SHA-256 of each vendor update before
extracting images. The firmware files and extracted binaries stay outside Git.

| Machine | Source | Image base | Initial SP | Reset PC | Image bytes |
| --- | --- | ---: | ---: | ---: | ---: |
| `play-k66` | Play 1.6.0 | `0x00000000` | `0x20030000` | `0x000001d1` | 722588 |
| `play-rt` | Play 1.6.0 | `0x60020000` | `0x20060000` | `0x6002032d` | 757860 |
| `play-plus` | Play+ 1.3.0 | `0x60030000` | `0x20060000` | `0x6003032d` | 1444452 |

The generated `.build/firmware/manifest.json` also records the exact source
and extracted-image hashes. `make fixtures` regenerates and
validates it from locally supplied update files.

## Observed milestones

The `play-k66` QEMU machine executes the stock reset vector. The first
deterministic trace includes writes of `0xc520` and `0xd928` to WDOG unlock at
`0x4005200e`. Its MCG, SMC, oscillator, and FTFE ready bits are now modeled
enough for the stock image to configure I2C0 and I2C2. A byte-register
model supplies transfer flags and receive clocking. K66 programs audio eDMA
channel 1 into I2S0 TDR0 at `0x4002f022`; a 44.1 kHz half-buffer timer
advances the source address and raises IRQ1. The stock handler runs. The image
then writes the SGTL5000 initialization sequence on I2C0 and accesses I2C2
targets at addresses `0x34` and `0x28`. Both ADCs complete calibration and
ADC1 produces conversion-ready status. `make smoke` checks the
watchdog, both I2C controllers, first audio IRQ, codec write, and ADC1
conversion. The SPI2 model handles FT81x transactions through GPIOD pin 15
chip select. The stock image reads `REG_ID=0x7c`, configures the display, and
submits its first `REG_DLSWAP`. The first display list is a clear-to-black
frame (`02000000 26000007 00000000`) on all three boards. A minimal SDHC
model reports a stable clock and no card at `0x400b1024`, letting the K66
image proceed into its main loop. All three images then publish drawing
commands through FT81x `RAM_CMD` and `REG_CMD_WRITE`. The emulator now consumes
`CMD_DLSTART`, raw display-list words, custom-font `CMD_TEXT` drawing,
`CMD_MEMCPY`, `CMD_APPEND`, `CMD_MEMZERO`, `CMD_MEMSET`, and `CMD_SWAP`. The
parser records `CMD_SETFONT2` (`0xffffff3b`) font metadata and recognizes
`CMD_SETBITMAP` (`0xffffff43`) framing. It updates `REG_CMD_DL` as the
coprocessor generates display-list words, so stock firmware can cache its
text and graphics in RAM_G. The
second swap on every board contains the same 136-byte display list, with
bitmap setup, a bitmap draw, and text command. `make smoke` checks K66's
post-swap SDHC checkpoint and the second command swap on all three boards. These are boot
checkpoints; I2C target register contents,
audio samples, ADC values, and full EVE pixels remain incomplete. The
command interpreter skips `CMD_SETBITMAP` side effects; the headless renderer
supports the observed bitmap, text, line, and rectangle paths but not the
complete EVE graphics pipeline.
`make frames` captures EVE RAM_G and RAM_DL at the second swap,
renders the observed L8 bitmap path, and verifies identical nonblack
320×240 pixels on all three stock images. The common pixel SHA-256 is
`88c5be96f76f7c05db02d75817e4617500b52b87d35ab995e5d5bc807fcec169`.
The result is the centered Polyend startup bitmap without version text.

The `play-rt` and `play-plus` QEMU machines execute their own stock reset
vectors and watchdog unlocks. Play+ copies a nonempty section into ITCM at
`0x00000008`; the machine keeps only the first eight reset vector bytes aliased
to FlexSPI so that copy targets RAM. Both images pass XTALOSC24M, ARM/system/USB
PLL, SEMC command and reset, DCDC ready, USDHC clock stable, and DWT delay
checks in the current early peripheral model. The LPI2C buses respond as an
SGTL5000 at address `0x0a` and two TCA8418 keypads at `0x34`. The codec's
first two writes match the stock sequence (`0x0030 = 0x4060`, then
`0x0026 = 0x006c`). The EVE SPI model returns FT81x ID `0x7c` at `0x302000`.
Both images write `REG_DLSWAP` and reach their first display swap. This proves
display initialization and frame submission in headless QEMU, not correct
screen pixels, input behavior, SD contents, audio, or device timing.

Pinned QEMU also provides `fsl-esdhc-le` and `imx-usdhc` controllers with an
SD-card bus. A direct substitution failed because the stock NXP `SYSCTL`
clock bits do not match QEMU's standard SDHCI clock bits. The machine now
retains its verified no-card register path and selects QEMU's card-backed
controller when `-drive if=sd` is supplied. Its adapter supplies the NXP
clock-stable status, maps the clock enable, and connects K66 IRQ81 or RT
USDHC1 IRQ110. `make card-smoke` gives each board a blank 64 MiB
card: all three send CMD0, CMD8, CMD55/ACMD41, CMD2, CMD3, CMD9, CMD7,
CMD55/ACMD51, CMD6, CMD16, and CMD17.
The adapter returns a nonzero PIO watermark where QEMU's eSDHC model reports
zero; Tracker CE's K66 SD driver uses that register to decide how many words
to read from the data port. On RT, stock writes IRQSTATEN before a controller
reset, but QEMU clears it during reset. Retaining the guest setting lets CMD0
complete. RT USDHC also uses MIX_CTRL at offset `0x48` for DMA, block, and read
flags, whereas QEMU's generic SDHCI model expects those flags in XFERTYP at
`0x0c`; the adapter translates the low six bits. Both RT images now complete
ADMA transfers and issue CMD17 and CMD24. `make fat32-smoke` gives
each stock image a fresh, writable 64 MiB MBR/FAT32 card and verifies that it
creates `FIRMWARE`, `SAMPLES`, and `PROJECTS` in the root directory. Play+ also
creates `PATCHES`. All three have therefore mounted and written to emulated
media. The same check reboots each image against its populated card and
observes at least ten CMD17 reads while preserving the root directories.
RT stock also reads GPIO2 pin 20 before deciding whether to request a system
reset. The previously unimplemented GPIO2 returned zero, causing repeated
startup splashes and software resets. A register-backed GPIO2 with pin 20
initially high models the released button. The second-boot check now runs for
at least eight seconds and rejects a guest SYSRESETREQ on all three boards.
Play+ later faulted because USB1 `DCCPARAMS` at `0x402e0124` returned zero:
its USB initialization failed, leaving a null context that the card-backed
path eventually used. The [RT1060 reference manual](https://www.pjrc.com/teensy/IMXRT1060RM_rev3_annotations.pdf#page=2453)
describes a device-capable USB controller with eight endpoints. Returning `0x88` for this read-only
capability lets initialization complete. The second-boot check now also
rejects Play+ MemManage and HardFault exceptions.

With a populated FAT32 card, all three stock images now build main-screen
display lists. K66 emits labels including `Project`, `Overdrive`, `Bit Depth`,
`Live Rec`, `Play`, and `Perform`; RT Play and Play+ emit `Project`, `Tempo`,
`Track Swing`, and related controls. A no-card RT snapshot renders the stock
`Insert SD Card` prompt from the guest's custom font data. The captured
main-screen lists contain hundreds of bytes rather than the earlier 16-byte
black clear list. The current renderer still shows only parts of those lists,
so this is evidence of firmware progress, not a complete interactive UI.
Font handle 8 is registered at RAM_G address zero and uses first character 32;
its glyphs require interpreting that address as a valid font table and
subtracting the first character from each bitmap cell. `make -C emulator
ui-smoke` checks that all three main-screen lists include handles 8, 11, and
12 and yield visible pixels on both halves of the panel.

## Next checkpoints

1. Test more stock workflows: project save/reload, multi-sample sequencing,
   MIDI and USB, and sustained playback beyond a short tone.
2. Complete the EVE command interpreter and renderer for every graphic layer
   of the main screen on each board. Setting
   `PLAY_EVE_SNAPSHOT_MAX` above two captures later swaps (up to 32) for
   diagnosis. The previous Play+ MemManage fault at `0x600c4c5c` no longer
   occurs after USB1 capability modeling.
3. Verify the behavior of every screen key, knob, and encoder action in the
   stock UI, and model the pad and button LEDs.
4. Complete the graphic skin with the full EVE display and LED state.

These are observable emulator checkpoints, not evidence that the real devices
behave identically. Hardware validation remains a separate step.

The first live input path now exists on all three boards. Number keys in the
QEMU input stream enqueue press and release scancodes in the left TCA8418
model. K66's PORTE.26 raises IRQ63, and the stock driver reads KEY_LCK_EC and
KEY_EVENT_A over I2C0. RT's GPIO2.30 raises IRQ83 for the equivalent LPI2C1
path. `make input-smoke` verifies both events, a new EVE swap,
and no reset request on all three machines. This is an initial keyboard route,
not yet the complete Play control map. Moth's K66 160-pad mapping occurs
byte-for-byte in all three stock firmware images. The unbranded graphic panel
uses that mapping to convert 20 by 8 mouse positions to left or right TCA8418
scancodes. `make panel-input-smoke` confirms a press and release
on each keypad bus for K66, RT Play, and Play+. The live panel reads an
atomically published EVE RAM_G/RAM_DL snapshot on each swap and uses the same
headless renderer as the screenshot checks. The measured 1536×1128 faceplate
places the 320×240 screen at native 1:1 pixels, with pad and control locations
derived from the supplied 2304×1692 line image and colors from the supplied
photo. Its display is still partial; wheel input over each knob reaches the ADC
model, and pad colors now come from stock LED DMA frames.

K66 stock also polls the 12-way function-button mux through GPIOA. Moth's
tested select table maps five screen keys, six right buttons, and encoder push
to PTA25–28 select bits and active-low PTA29. The QEMU GPIOA model now returns
the measured skin's held button on the matching mux code. RT Play and Play+
contain the exact same 12-entry mux table as 32-bit words in their stock
images. Their firmware writes mux-code bits 0–3 to GPIO2 pins 25, 24, 16,
and 17, then samples active-low GPIO1 pin 14. The RT QEMU model reproduces
that wiring. `panel-input-smoke` verifies a screen key (channel 0, code 2),
encoder push (channel 6, code 12), and a right key (channel 10, code 10) in
each stock image, along with pad events on both keypad buses and no reset.
The guest GPIO poll is verified; full behavioral effects of every button
still need coverage.

The K66 model now supplies the main rotary encoder's pulled-up PTA12/PTA13
quadrature inputs. Scrolling over the encoder in the graphic panel schedules
50 ms Gray-code phases until the stock decoder accepts one step. The extended
`panel-input-smoke` observes the stock image reading both directional pin
sequences through GPIOA PDIR. Stock disassembly at `0x7430` registers a change callback on
both encoder pins; `0x74ac` compares the sampled history with `0x0309` and
`0x0c09`, matching Moth's decoder. The Port A model now preserves PCR12/13,
latches ISFR on both edges, and raises IRQ59. A trace shows the interrupt
callback reading GPIOA with return address `0x74c5`. The first positive step
needs seven edges to reach the stock `0x0c09` history match; subsequent steps
need four. The stock menu now visibly moves its highlight from `File` to
`Samples` on one wheel-up event. The RT Play and Play+ stock images use
the RT1062 ENC1 position counter at `0x403c8000`, matching Tracker CE's IMX
encoder HAL. The emulator now exposes its 16-bit registers, snapshots the
32-bit position on an UPOS read, and applies four counter pulses per graphic
panel wheel step. `panel-input-smoke` observes both stock images reading
positions `+4` and `-4` from ENC1. The exact on-screen action remains to be
identified.
An exploratory before/after render with a populated card showed 53,370 RGB
channel changes after one encoder step on each RT image. K66's idle screen
showed no repeatable pixel change after one step; a control may need to be
selected first.

The stock K66 firmware samples ADC1 channels 11 and 7 for the two analog
axes of the 15-way knob mux; RT Play and Play+ sample ADC1 channels 13 and 5.
The emulator supplies four stable quadrature phase pairs to the selected
mux slot and advances a slot when the user scrolls over its knob. The panel
input check observes updated ADC samples for slots 0 and 14 on all three
boards. `knob-ui-smoke` waits for the main UI to settle, checks that its
rendered pixels stay fixed without input, and then turns knob 5 three times.
The resulting RGB channel differences are 50,106 on K66, 9,279 on RT Play,
and 53,370 on Play+. This verifies visible stock UI response for a
representative parameter knob on each device; other knob actions and touch
sensing remain to be checked.
RT stock also polls GPIO3 pin 2 for active-low SD card detect, as recorded by
FreePlay's virtual device. The QEMU GPIO3 model now reports the pin low when
a card is attached and high otherwise. This keeps Play+ input tracing from
flooding its log with repeated unimplemented GPIO3 reads.

All three stock images expand 322 WS2812 LEDs into a 7,728-byte SPI frame.
K66 uses eDMA channel 0 with SPI0 at `0x4002c034`; RT Play and Play+ use
eDMA transmit channel 5 and receive channel 4 with LPSPI4 at `0x403a0064`.
The emulator captures the transmit buffer, decodes the green-blue-red wire
order into RGB, advances the DMA descriptors, and raises the stock completion
interrupt (IRQ0 on K66, IRQ4 on RT). The faceplate tints each pad using its
two physical LEDs. `make led-smoke` checks that all three images
produce the same frame with 64/322 physical LEDs lit after mounting FAT32;
its RGB SHA-256 is
`3273c2a8bf8cf264dcb100c00669c365345e95b60df6b23d0fabec9fe960463f`.
This verifies the initial LED state and DMA callback. Later sequencer colors,
LED timing, and audio/MIDI transport still need validation.

RT Play and Play+ configure eDMA channel 0 to feed SAI at `0x40384020`.
Its 32-byte minor loops complete a half buffer every 512 bytes, and the
descriptor links back to a guest RAM TCD at `0x20000000`. The emulator now
advances the descriptor at a 44.1 kHz half-buffer cadence, raises IRQ0, and
reloads the guest descriptor on full completion. `audio-smoke` observes the
stock callbacks executing at `0x60021240` (RT Play) and `0x00013a18` (Play+
ITCM), followed by display swap 2. K66 already takes its DMA1 audio IRQ.
Both K66 and RT DMA streams now feed QEMU's optional audio backend as signed
16-bit stereo at 44.1 kHz. `audio-output-smoke` checks valid WAV output from
all three boards; its empty FAT32 cards yield silence. An exit notifier closes
the audio voice so QEMU writes the WAV length fields on shutdown.
`make sample-import-smoke` now checks all three stock images with
a 44.1 kHz mono WAV in `/SAMPLES`. Each image reaches the stock browser,
creates `/workspace/SAMPLES/000 TONE.WAV`, and copies all 88,200 PCM bytes
exactly. The stock importer changes the RIFF length field by eight bytes. A Play+
trace around this operation recorded 205 CMD17 reads and 202 CMD24 writes
without an SDHCI error. The earlier observation of a full `Loading samples`
bar after 60 seconds did not reproduce with the corrected input sequence.
This verifies sustained card writes and file import on all three boards.
`make sample-playback-smoke` reboots each imported card, presses
the first step pad and the stock Play button, and records the audio backend.
Each stock image produces 88,160 nonzero stereo frames; the first 44,100
active frames contain 440 positive zero crossings, matching the one-second
440 Hz fixture. The first-second PCM SHA-256 is identical on all three:
`44c9c94ee3b3075c200605a8f27ce82bc942dea058ef9e2a4a76999a41e254c8`.
This is end-to-end sample playback through the stock UI, SD stack, sequencer,
audio callback, DMA model, and QEMU WAV backend on K66 Play, RT Play, and
Play+; it does not establish timing fidelity or cover all stock features.
The audio clock also changes which startup swap first contains the main UI;
the UI checks now identify that screen from its display list rather than a
fixed swap number.

## FreePlay reference

`../freeplay` includes a Unicorn virtual device, not only a patcher. Its
`cfw/vdev/hle.py` has stock Play RT 1.6.0 and Play+ 1.3.0 profiles with
matching input-listener slots for pad, button, knob, touch, and encoder.
Its `cfw/vdev/flows.py` drives the stock Play+ menu through `Samples > Load
Files or Folders`, selects a WAV, presses soft key 3 for Auto Name, and uses
button 0 to confirm; the virtual-device tests allow 3 seconds for the import.
The virtual device hooks the firmware's `disk_read` and `disk_write` functions
and serves sectors directly from a FAT32 file, so its passing import tests
help validate the UI sequence while leaving our lower-level USDHC path open.
FreePlay reports hardware use on Play+; its RT Play build has only virtual
testing and its K66 target is still incomplete.
`docs/FIRMWARE_NOTES.md` records button IDs, the 15 knob labels, and menu
layout. Its virtual device injects events at that listener and substitutes
SD, USB, and LED functions, whereas this QEMU model exercises the stock
peripheral drivers. It does not cover K66. Its `eve_render.py` is a useful
graphics reference: on our fifth-swap captures it draws about 18,270 visible
pixels versus about 17,490 from `eve_frame.py` on each board, with no unknown
display-list opcode. The remaining difference is a rendering fidelity lead,
not proof of a missing boot step.
