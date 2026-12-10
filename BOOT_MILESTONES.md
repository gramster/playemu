# Stock firmware boot milestones

The local fixture builder checks the SHA-256 of each vendor update before
extracting images. The firmware files and extracted binaries stay outside Git.

| Machine | Source | Image base | Initial SP | Reset PC | Image bytes |
| --- | --- | ---: | ---: | ---: | ---: |
| `play-k66` | Play 1.6.0 | `0x00000000` | `0x20030000` | `0x000001d1` | 722588 |
| `play-rt` | Play 1.6.0 | `0x60020000` | `0x20060000` | `0x6002032d` | 757860 |
| `play-plus` | Play+ 1.3.0 | `0x60030000` | `0x20060000` | `0x6003032d` | 1444452 |

The generated `.build/firmware/manifest.json` also records the exact source
and extracted-image hashes. `make -C emulator fixtures` regenerates and
validates it from locally supplied update files.

## Observed milestones

The `play-k66` QEMU machine executes the stock reset vector. The first
deterministic trace includes writes of `0xc520` and `0xd928` to WDOG unlock at
`0x4005200e`. Its MCG, SMC, oscillator, and FTFE ready bits are now modeled
enough for the stock image to reach I2C0 status at `0x40066003`.
`make -C emulator smoke` checks the watchdog and I2C0 markers. The attached
I2C devices are not yet modeled.

The `play-rt` and `play-plus` QEMU machines execute their own stock reset
vectors and watchdog unlocks. Play+ copies a nonempty section into ITCM at
`0x00000008`; the machine keeps only the first eight reset vector bytes aliased
to FlexSPI so that copy targets RAM. Both images pass XTALOSC24M, ARM/system/USB
PLL, SEMC command and reset, DCDC ready, USDHC clock stable, and DWT delay
checks in the current early peripheral model. They reach LPI2C1 master status
at `0x403f0014`. The I2C bus and attached devices are not yet modeled, so
this is an early boot checkpoint rather than a running UI.

## Next checkpoints

1. Model K66 I2C0 and attached devices, then drive the image to display
   initialization and its first EVE swap.
2. Model RT/Play+ LPI2C1 and attached devices, then advance to SD and EVE.
3. Model RT/Play+ I2C devices, SD transactions, EVE display, and control
   inputs; record the first display swap for each image.
4. Once the panel devices exist, use the same display and LED state as the
   graphic skin and headless screenshot path.

These are observable emulator checkpoints, not evidence that the real devices
behave identically. Hardware validation remains a separate step.
