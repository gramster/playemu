#!/usr/bin/env python3
"""Run Synth firmware to the first graphical frame and trace its EVE commands."""

import argparse
import os
import subprocess
import tempfile
import time
from pathlib import Path

HERE = Path(__file__).resolve().parent
SNAPSHOT_SIZE = 12 + 0x100000 + 0x2000


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("firmware", type=Path, help="Raw Synth v2.0.1 image at 0x60040000")
    parser.add_argument("--qemu", type=Path, default=HERE.parents[1] / ".qemu-src/build/qemu-system-arm")
    args = parser.parse_args()
    firmware = args.firmware.resolve()
    image = firmware.read_bytes()
    if image[:8] != bytes.fromhex("00 80 05 20 2d 03 04 60"):
        parser.error("expected the decoded Synth v2.0.1 reset vector")

    output = HERE.parents[1] / ".build"
    output.mkdir(exist_ok=True)
    capture = Path(tempfile.mkdtemp(prefix="splash-", dir=output))
    log = capture / "qemu.log"
    snapshot = capture / "synth.swap2.peve"
    env = {
        **os.environ,
        "PLAY_EVE_SNAPSHOT": str(capture / "synth"),
        "PLAY_EVE_SNAPSHOT_MAX": "2",
    }
    cmd = [
        str(args.qemu.resolve()), "-M", "synth", "-display", "none", "-serial", "none",
        "-monitor", "none", "-audiodev", "none,id=none", "-kernel", str(firmware),
        "-d", "unimp,guest_errors", "-D", str(log),
    ]
    proc = subprocess.Popen(cmd, env=env)
    try:
        deadline = time.monotonic() + 10
        while time.monotonic() < deadline and proc.poll() is None:
            if snapshot.is_file() and snapshot.stat().st_size == SNAPSHOT_SIZE:
                break
            time.sleep(0.05)
    finally:
        if proc.poll() is None:
            proc.terminate()
            try:
                proc.wait(timeout=2)
            except subprocess.TimeoutExpired:
                proc.kill()
                proc.wait()

    if not snapshot.is_file():
        raise SystemExit(f"No splash snapshot. See {log}")
    data = snapshot.read_bytes()
    logo = data[12 + 0x36f70 : 12 + 0x39680]
    if (
        len(data) != SNAPSHOT_SIZE
        or data[:8] != b"PEVE0001"
        or int.from_bytes(data[8:12], "little") != 176
        or logo != image[0x8384:0xaa94]
    ):
        raise SystemExit(f"Invalid snapshot or logo mismatch. See {snapshot}")
    markers = (
        "REG_ID -> 0x7c", "display swap 1", "reg[0x302070] = 0x09",
        "CMD_TEXT x=10 y=220 font=21 opts=0 text=v2.0.1", "display swap 2 (CMD_SWAP",
    )
    next_marker = 0
    with log.open() as stream:
        for line in stream:
            if markers[next_marker] in line:
                print(line.rstrip())
                next_marker += 1
                if next_marker == len(markers):
                    break
    if next_marker != len(markers):
        raise SystemExit(f"Missing trace marker {markers[next_marker]!r}. See {log}")
    print(f"Verified 10,000 splash bitmap bytes and 176-byte display list from {snapshot}")


if __name__ == "__main__":
    main()
