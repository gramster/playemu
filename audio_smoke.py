#!/usr/bin/env python3
"""Verify RT audio DMA IRQ0 reaches the stock firmware's render callback."""

import argparse
import os
import select
import subprocess
import time
from pathlib import Path


CALLBACKS = {"play-rt": b"0x60021240:", "play-plus": b"0x00013a18:"}


def check(qemu: Path, firmware: Path, machine: str) -> None:
    cmd = [str(qemu), "-M", machine, "-nographic", "-monitor", "none",
           "-serial", "none", "-kernel", str(firmware), "-d", "in_asm,unimp"]
    proc = subprocess.Popen(cmd, stdout=subprocess.DEVNULL,
                            stderr=subprocess.PIPE)
    seen = bytearray()
    required = (CALLBACKS[machine], b"play-rt.audio: DMA0 half interrupt 2",
                b"display swap 2 (CMD_SWAP")
    try:
        deadline = time.monotonic() + 30
        while time.monotonic() < deadline and proc.poll() is None:
            ready, _, _ = select.select([proc.stderr], [], [], 0.1)
            if ready:
                seen.extend(os.read(proc.stderr.fileno(), 65536))
                if all(marker in seen for marker in required):
                    break
        else:
            raise RuntimeError(f"{machine} audio callback or UI checkpoint missing")
        if not all(marker in seen for marker in required):
            raise RuntimeError(f"{machine} audio callback or UI checkpoint missing")
        print(f"Stock {machine} ran audio DMA0 callback and display swap 2")
    finally:
        if proc.poll() is None:
            proc.terminate()
        proc.wait(timeout=2)
        proc.stderr.close()


def main() -> None:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--qemu", type=Path, required=True)
    parser.add_argument("--firmware-dir", type=Path, required=True)
    args = parser.parse_args()
    for machine in CALLBACKS:
        check(args.qemu, args.firmware_dir / f"{machine}.bin", machine)


if __name__ == "__main__":
    main()
