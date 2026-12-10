#!/usr/bin/env python3
"""Capture and compare the stock Play EVE startup bitmap on all boards."""

import argparse
import hashlib
import os
import subprocess
import time
from pathlib import Path

from eve_frame import HEIGHT, RAM_DL_BYTES, RAM_G_BYTES, WIDTH, load_snapshot, render


def capture(qemu: Path, firmware: Path, machine: str, out_dir: Path) -> bytes:
    prefix = out_dir / machine
    snapshot = Path(f"{prefix}.swap2.peve")
    snapshot.unlink(missing_ok=True)
    env = os.environ.copy()
    env["PLAY_EVE_SNAPSHOT"] = str(prefix)
    cmd = [str(qemu), "-M", machine, "-nographic", "-monitor", "none",
           "-serial", "none", "-kernel", str(firmware)]
    with (out_dir / f"{machine}.log").open("w") as log:
        proc = subprocess.Popen(cmd, env=env, stdout=subprocess.DEVNULL,
                                stderr=log)
        try:
            deadline = time.monotonic() + 30
            expected_size = 12 + RAM_G_BYTES + RAM_DL_BYTES
            while time.monotonic() < deadline and proc.poll() is None:
                if snapshot.exists() and snapshot.stat().st_size == expected_size:
                    break
                time.sleep(0.1)
        finally:
            if proc.poll() is None:
                proc.terminate()
            proc.wait(timeout=2)
    if not snapshot.exists() or snapshot.stat().st_size != expected_size:
        raise RuntimeError(f"{machine} did not produce a complete EVE snapshot")
    ram_g, dl = load_snapshot(snapshot)
    if len(dl) != 34 or 0x4037003c not in dl:
        raise RuntimeError(f"{machine} startup display list changed")
    pixels = render(ram_g, dl)
    (out_dir / f"{machine}.ppm").write_bytes(
        f"P6\n{WIDTH} {HEIGHT}\n255\n".encode() + pixels)
    if sum(pixels) == 0:
        raise RuntimeError(f"{machine} rendered only black pixels")
    return pixels


def main() -> None:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--qemu", type=Path, required=True)
    parser.add_argument("--firmware-dir", type=Path, required=True)
    parser.add_argument("--out-dir", type=Path, required=True)
    args = parser.parse_args()
    args.out_dir.mkdir(parents=True, exist_ok=True)
    frames = {
        machine: capture(args.qemu, args.firmware_dir / f"{machine}.bin",
                         machine, args.out_dir)
        for machine in ("play-k66", "play-rt", "play-plus")
    }
    if len(set(frames.values())) != 1:
        raise RuntimeError("stock startup bitmaps differ across Play boards")
    pixels = frames["play-k66"]
    print(f"Three stock EVE bitmaps match: {WIDTH}x{HEIGHT}, "
          f"SHA-256 {hashlib.sha256(pixels).hexdigest()}")


if __name__ == "__main__":
    main()
