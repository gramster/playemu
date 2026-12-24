# Emulator faceplates

## Play faceplate

The faceplate uses the user's 2304×1692 line screenshot as a **geometry
reference** and the 1350×1003 Play photo as a **color and material reference**.
Neither source image is bundled. The generated charcoal texture has no logo,
product name, or other Polyend branding. All control outlines are redrawn from
the measured geometry in [layout.py](layout.py) and [build_art.py](build_art.py).
Functional legends are redrawn from the line image: both lines under the 15
knobs and the six right buttons, plus `Mute 16`, `Solo 32`, `Variation 48`,
and `Select 64` under the last four pads. The two left buttons and three
buttons beneath the screen are unlabeled in that reference.

| Feature | Source image bounds (x, y, width, height) | Native skin |
| --- | --- | --- |
| Faceplate | approximately (25, 15, 2259, 1662) | 1536×1128 canvas |
| Display outline | (272, 158, 482, 367) | active 320×240 at (183, 107) |
| 160 pads | x: 127…2102; y: 758…1490; each about 84×83 | 20×8 grid, about 56×55 each |
| 15 knobs | x: 839, 1049, 1259, 1470, 1680; y: 175, 370, 565; each 100×100 | five by three |
| Large encoder | (118, 557, 116, 116) | (79, 371, 77, 77) |
| Two left buttons | (110, 176, 132, 133), (110, 375, 132, 133) | about 88×89 each |
| Three screen buttons | (284, 548, 133, 133), (444, 548, 132, 133), (603, 548, 132, 133) | about 88×89 each |
| Six right buttons | x: 1862, 2071; y: 159, 354, 548; about 132×132 | two by three |

The pad x origins are `[127,232,336,440,544,649,753,857,961,1065,1170,
1274,1373,1477,1581,1685,1790,1894,1998,2102]`. The y origins are
`[758,862,966,1071,1178,1282,1386,1490]`. OpenCV contour detection on
the line image found exactly 160 rectangular pad outlines; rounded borders
and anti-aliasing make individual bounds uncertain by about 1–2 source pixels.
The display's active area is set inside its measured outline at a 480×360
source-equivalent rectangle. Scaling all geometry by 2/3 gives a 320×240 EVE
screen, so the native skin copies every display pixel exactly once. The
displayed surface is the complete 1536×1128 faceplate. Cocoa chooses an
integer scale that fits the host display. The main encoder's
push area is outlined; its left and right outer halves rotate it. The fifteen
knobs have fixed diameter guides for their click halves, with no position
indicators. QEMU adds the active model's label at the lower left at runtime.

The photo supplied charcoal brushed metal, dark button and knob tones, pale
pad caps, and the muted orange accent. Sampled median RGBs were approximately
case `(53,57,58)`, knob `(40,44,45)`, off pad `(230,234,242)`, blue lit pad
`(138,215,252)`, and orange button `(231,150,108)`. The static pads do not
claim a firmware LED state; the panel overlays colors decoded from the stock
LED DMA frame when available.
The texture was generated from the photo's material and colors, then the
controls were drawn deterministically. The original images were only read:

- Line screenshot SHA-256: `9b1d4628f379872a6db7cc134146e58c86955a822affa1cfe72b35e1bd9792d1`
- Photo SHA-256: `b8dd095ce7dd253de3c607be186df885950bda47fa06ad427eca925b2429a7b8`

The C runtime decompresses [faceplate.rgb.zlib](faceplate.rgb.zlib) with zlib.
To regenerate it after editing layout or colors, run
`python3 skin/build_art.py` from the repository
root with OpenCV and NumPy installed. The script also writes an ignored static
preview to `.build/panel/faceplate-static.png`. The live EVE screen,
LED colors, pressed and latched pad and button accents, and temporary encoder
turn highlights are composited by QEMU. Holding computer Shift lights the
faceplate Shift button. The outlined center of the main encoder lights while
its push switch is held.

## Synth faceplate

SynthEmu uses [synth-faceplate.rgb.zlib](synth-faceplate.rgb.zlib), a
1200×884 faceplate with a native 320×240 LCD and a 12×5 pad grid. The
[shared layout header](../qemu/synth-panel-layout.h) defines the geometry
used by the artwork generator, input hit testing, and runtime rendering.
The encoder guides mark click regions. Horizontal drag direction follows
the pointer movement.

After editing the layout or artwork, regenerate the bundled skin from the
repository root on macOS:

```sh
mkdir -p .build/swift-cache
swift -module-cache-path .build/swift-cache skin/build_synth_art.swift \
  | python3 skin/pack_synth_art.py
```

For normal operation, use the bundled asset and the
[SynthEmu launch guide](../docs/SYNTH.md#build-and-run).
