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

## Observed K66 milestone

The `play-k66` QEMU skeleton executes the stock reset vector. The first
deterministic trace includes writes of `0xc520` and `0xd928` to WDOG unlock at
`0x4005200e`, followed by clock setup and a repeated read of MCG status at
`0x40064006`. `make -C emulator smoke` checks those markers and terminates at
the first MCG read. It does not yet establish that clock setup completes.

## Next checkpoints

1. Model enough K66 MCG/oscillator behavior to complete the status poll.
2. Record the next stable peripheral checkpoint, then drive the K66 image to
   display initialization and its first EVE swap.
3. Add the RT and Play+ QEMU machines and record the equivalent reset,
   peripheral, and first display checkpoints for each image.
4. Once the panel devices exist, use the same display and LED state as the
   graphic skin and headless screenshot path.

These are observable emulator checkpoints, not evidence that the real devices
behave identically. Hardware validation remains a separate step.
