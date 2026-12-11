#!/usr/bin/env python3
"""Check that each stock firmware completes LED DMA and renders its startup colors."""

import argparse
import hashlib
import subprocess
import time
from pathlib import Path

from qemu_env import snapshot_env


def capture(qemu: Path, firmware: Path, card: Path, machine: str,
            out_dir: Path) -> bytes:
    prefix = out_dir / f"{machine}-led"
    snapshot = Path(f"{prefix}.latest.pled")
    snapshot.unlink(missing_ok=True)
    env = snapshot_env(out_dir)
    env["PLAY_EVE_SNAPSHOT"] = str(prefix)
    cmd = [str(qemu), "-M", machine, "-nographic", "-monitor", "none",
           "-serial", "none", "-kernel", str(firmware), "-drive",
           f"if=sd,format=raw,file={card},snapshot=on"]
    with (out_dir / f"{machine}-led.log").open("w") as log:
        proc = subprocess.Popen(cmd, env=env, stdout=subprocess.DEVNULL,
                                stderr=log)
        try:
            deadline = time.monotonic() + 30
            while time.monotonic() < deadline and proc.poll() is None:
                try:
                    data = snapshot.read_bytes()
                    if (len(data) == 8 + 322 * 3 and data[:8] == b"PLED0001"
                            and any(data[8:])):
                        return data[8:]
                except FileNotFoundError:
                    pass
                time.sleep(0.1)
        finally:
            if proc.poll() is None:
                proc.terminate()
            proc.wait(timeout=2)
    raise RuntimeError(f"{machine} did not complete a colored LED frame")


def main() -> None:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--qemu", type=Path, required=True)
    parser.add_argument("--firmware-dir", type=Path, required=True)
    parser.add_argument("--card-dir", type=Path, required=True)
    parser.add_argument("--out-dir", type=Path, required=True)
    args = parser.parse_args()
    args.out_dir.mkdir(parents=True, exist_ok=True)
    frames = {
        machine: capture(args.qemu, args.firmware_dir / f"{machine}.bin",
                         args.card_dir / f"{machine}-stock-fat32.img",
                         machine, args.out_dir)
        for machine in ("play-k66", "play-rt", "play-plus")
    }
    if frames["play-k66"] != frames["play-rt"]:
        raise RuntimeError("K66 and RT startup LED frames differ")
    plus = frames["play-plus"]
    if plus == frames["play-rt"]:
        raise RuntimeError("Play+ frame unexpectedly uses the K66/RT encoding")
    if any(plus[i:i + 3] != plus[i + 3:i + 6]
           for i in range(0, len(plus), 6)):
        raise RuntimeError("Play+ physical slots were not paired for the skin")
    for machine, pixels in frames.items():
        lit = sum(any(pixels[i:i + 3]) for i in range(0, len(pixels), 3))
        if lit == 0:
            raise RuntimeError(f"{machine} produced an unlit startup frame")
        print(f"{machine}: {lit}/322 skin LEDs lit, "
              f"SHA-256 {hashlib.sha256(pixels).hexdigest()}")


if __name__ == "__main__":
    main()
