#!/usr/bin/env python3
"""Check stock reset reaches a board-specific peripheral checkpoint."""
import argparse
import os
import select
import subprocess
import time
from pathlib import Path


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("--qemu", type=Path, required=True)
    parser.add_argument("--machine", choices=("play-k66", "play-rt", "play-plus"), required=True)
    parser.add_argument("--firmware", type=Path, required=True)
    args = parser.parse_args()
    cmd = [str(args.qemu), "-M", args.machine, "-nographic", "-monitor", "none",
           "-serial", "none", "-kernel", str(args.firmware),
           "-d", "unimp,guest_errors"]
    proc = subprocess.Popen(cmd, stdout=subprocess.DEVNULL,
                            stderr=subprocess.PIPE)
    lines = []
    pending = b""
    reached = False
    try:
        deadline = time.monotonic() + 45
        markers = {
            "play-k66": ("offset 0x05200e, value 0xc520",
                         "offset 0x05200e, value 0xd928", "play-k66.i2c0: enabled",
                         "play-k66.i2c2: enabled", "play-k66.audio: DMA1 half interrupt 1",
                         "play-k66.i2c0: D <- 0x30",
                         "play-k66.adc1: conversion complete channel 11",
                         "play-k66.eve: REG_ID -> 0x7c",
                         "play-k66.eve: display swap 1",
                         "play-k66.eve: display swap 2 (CMD_SWAP",
                         "play-k66.sdhc: clock stable, no card"),
            "play-rt": ("offset 0x00bc004, value 0x0000c520",
                        "offset 0x00bc004, value 0x0000d928",
                        "REG_ID -> 0x7c", "display swap 1",
                        "display swap 2 (CMD_SWAP"),
            "play-plus": ("offset 0x00bc004, value 0x0000c520",
                          "offset 0x00bc004, value 0x0000d928",
                          "REG_ID -> 0x7c", "display swap 1",
                          "display swap 2 (CMD_SWAP"),
        }[args.machine]
        while time.monotonic() < deadline and len(lines) < 20000:
            ready, _, _ = select.select([proc.stderr], [], [], 0.1)
            if ready:
                pending += os.read(proc.stderr.fileno(), 65536)
                while b"\n" in pending:
                    raw, pending = pending.split(b"\n", 1)
                    line = raw.decode(errors="replace").rstrip("\r")
                    lines.append(line)
                    if markers[-1] in line:
                        reached = True
                        break
                if reached:
                    break
            if proc.poll() is not None:
                break
    finally:
        if proc.poll() is None:
            proc.terminate()
        try:
            proc.wait(timeout=1)
        except subprocess.TimeoutExpired:
            proc.kill()
            proc.wait()
        proc.stderr.close()
    output = "\n".join(lines)
    if not all(marker in output for marker in markers):
        raise SystemExit(f"Stock {args.machine} did not reach its checkpoint "
                         f"after {len(lines)} trace lines:\n" +
                         "\n".join(lines[-25:]))
    print(f"Stock {args.machine} reached watchdog unlock and {markers[-1]}.")


if __name__ == "__main__":
    main()
