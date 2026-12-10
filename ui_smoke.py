#!/usr/bin/env python3
"""Verify stock Play main-screen display lists on populated FAT32 cards."""

import argparse
import subprocess
import time
from pathlib import Path

from eve_frame import HEIGHT, RAM_DL_BYTES, RAM_G_BYTES, WIDTH, load_snapshot, render
from qemu_env import snapshot_env


MACHINES = ("play-k66", "play-rt", "play-plus")
SNAPSHOT_SIZE = 12 + RAM_G_BYTES + RAM_DL_BYTES


def capture(qemu: Path, firmware: Path, card: Path, machine: str,
            out_dir: Path) -> None:
    prefix = out_dir / f"{machine}-ui"
    snapshot = Path(f"{prefix}.latest.peve")
    snapshot.unlink(missing_ok=True)
    env = snapshot_env(out_dir)
    env["PLAY_EVE_SNAPSHOT"] = str(prefix)
    env["PLAY_EVE_SNAPSHOT_LATEST"] = "1"
    cmd = [str(qemu), "-M", machine, "-nographic", "-monitor", "none",
           "-serial", "none", "-kernel", str(firmware),
           "-drive", f"if=sd,format=raw,file={card},snapshot=on"]
    with (out_dir / f"{machine}-ui.log").open("w") as log:
        proc = subprocess.Popen(cmd, env=env, stdout=subprocess.DEVNULL,
                                stderr=log)
        try:
            deadline = time.monotonic() + 50
            while time.monotonic() < deadline and proc.poll() is None:
                if snapshot.exists() and snapshot.stat().st_size == SNAPSHOT_SIZE:
                    _, dl = load_snapshot(snapshot)
                    handles = {(word >> 7) & 31 for word in dl if word >> 30 == 2}
                    if len(dl) >= 150 and {8, 11, 12} <= handles:
                        break
                time.sleep(0.1)
        finally:
            if proc.poll() is None:
                proc.terminate()
            proc.wait(timeout=2)
    if not snapshot.exists() or snapshot.stat().st_size != SNAPSHOT_SIZE:
        raise RuntimeError(f"{machine} did not produce its main-screen EVE swap")

    ram_g, dl = load_snapshot(snapshot)
    handles = {(word >> 7) & 31 for word in dl if word >> 30 == 2}
    if len(dl) < 150 or not {8, 11, 12} <= handles:
        raise RuntimeError(f"{machine} main-screen glyphs missing: "
                           f"{len(dl)} words, handles {handles}")
    pixels = render(ram_g, dl)
    left = sum(any(pixels[(y * WIDTH + x) * 3:(y * WIDTH + x) * 3 + 3])
               for y in range(20, 180) for x in range(10, 120))
    right = sum(any(pixels[(y * WIDTH + x) * 3:(y * WIDTH + x) * 3 + 3])
                for y in range(20, 180) for x in range(160, 310))
    if left < 30 or right < 30:
        raise RuntimeError(f"{machine} main-screen pixels missing: "
                           f"left={left}, right={right}")
    # The three bottom actions sit outside the temporary scissor rectangles
    # used for list highlights. They require EVE SAVE/RESTORE_CONTEXT to work.
    for label, x0, x1 in (("Live Rec", 8, 105), ("Play", 113, 210),
                          ("Perform", 218, 312)):
        cells = [pixels[(y * WIDTH + x) * 3:(y * WIDTH + x) * 3 + 3]
                 for y in range(222, 238) for x in range(x0, x1)]
        white = cells.count(b"\xff\xff\xff")
        black = cells.count(b"\x00\x00\x00")
        if white < 1000 or black < 50:
            raise RuntimeError(f"{machine} {label} action missing: "
                               f"white={white}, black={black}")
    (out_dir / f"{machine}-ui.ppm").write_bytes(
        f"P6\n{WIDTH} {HEIGHT}\n255\n".encode() + pixels)
    print(f"Stock {machine} built {len(dl)} UI words; "
          f"visible left/right pixels: {left}/{right}")


def main() -> None:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--qemu", type=Path, required=True)
    parser.add_argument("--firmware-dir", type=Path, required=True)
    parser.add_argument("--card-dir", type=Path, required=True)
    parser.add_argument("--out-dir", type=Path, required=True)
    args = parser.parse_args()
    args.out_dir.mkdir(parents=True, exist_ok=True)
    for machine in MACHINES:
        capture(args.qemu, args.firmware_dir / f"{machine}.bin",
                args.card_dir / f"{machine}-stock-fat32.img",
                machine, args.out_dir)


if __name__ == "__main__":
    main()
