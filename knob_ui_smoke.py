#!/usr/bin/env python3
"""Verify that physical knob ADC samples drive each stock UI."""

import argparse
import subprocess
import time
from pathlib import Path

from eve_frame import load_snapshot, render
from panel_input_smoke import SNAPSHOT_SIZE, send
from qemu_env import snapshot_env
from skin.layout import KNOB_SIZE, KNOB_X, KNOB_Y, PANEL_H, PANEL_W, scaled


def check(machine: str, qemu: Path, firmware: Path, card: Path,
          out_dir: Path) -> None:
    prefix = out_dir / f"{machine}-knob-ui"
    latest = Path(f"{prefix}.latest.peve")
    latest.unlink(missing_ok=True)
    env = snapshot_env(out_dir)
    env["PLAY_EVE_SNAPSHOT"] = str(prefix)
    env["PLAY_EVE_SNAPSHOT_LATEST"] = "1"
    cmd = [str(qemu), "-M", machine, "-nographic", "-qmp", "stdio",
           "-serial", "none", "-kernel", str(firmware),
           "-drive", f"if=sd,format=raw,file={card},snapshot=on"]
    with (out_dir / f"{machine}-knob-ui.stderr").open("w") as err:
        proc = subprocess.Popen(cmd, env=env, stdin=subprocess.PIPE,
                                stdout=subprocess.PIPE, stderr=err, text=True)
        try:
            send(proc, {"execute": "qmp_capabilities"})
            deadline = time.monotonic() + 50
            while time.monotonic() < deadline and proc.poll() is None:
                if latest.exists() and latest.stat().st_size == SNAPSHOT_SIZE:
                    _, dl = load_snapshot(latest)
                    handles = {(word >> 7) & 31 for word in dl if word >> 30 == 2}
                    if len(dl) >= 150 and {8, 11, 12} <= handles:
                        break
                time.sleep(0.1)
            else:
                raise RuntimeError(f"{machine} did not reach the main UI")

            # K66 can publish its main UI several seconds after swap five.
            time.sleep(6)
            idle = latest.read_bytes()
            time.sleep(1)
            if latest.read_bytes() != idle:
                raise RuntimeError(f"{machine} UI was still changing before input")
            before = render(*load_snapshot(latest))

            # Middle-row, leftmost knob is Tempo/Swing (logical knob 5).
            x = scaled(KNOB_X[0] + KNOB_SIZE // 2)
            y = scaled(KNOB_Y[1] + KNOB_SIZE // 2)
            axes = [{"type": "abs", "data": {"axis": axis, "value":
                     round(value * 32767 / (extent - 1))}}
                    for axis, value, extent in (("x", x, PANEL_W),
                                                ("y", y, PANEL_H))]
            for _ in range(3):
                send(proc, {"execute": "input-send-event", "arguments": {
                    "events": axes + [
                        {"type": "btn", "data": {"button": "wheel-up",
                                                 "down": True}},
                        {"type": "btn", "data": {"button": "wheel-up",
                                                 "down": False}}]}})
                time.sleep(0.5)
            time.sleep(2)
            after = render(*load_snapshot(latest))
            changed = sum(a != b for a, b in zip(before, after))
            if changed < 100:
                raise RuntimeError(f"{machine} did not show knob input: "
                                   f"{changed} RGB changes")
            print(f"Stock {machine} changed {changed} RGB channels after "
                  "knob 5 turns; idle frame stayed fixed")
        finally:
            if proc.poll() is None:
                proc.terminate()
            proc.wait(timeout=3)


def main() -> None:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--qemu", type=Path, required=True)
    parser.add_argument("--firmware-dir", type=Path, required=True)
    parser.add_argument("--card-dir", type=Path, required=True)
    parser.add_argument("--out-dir", type=Path, required=True)
    args = parser.parse_args()
    args.out_dir.mkdir(parents=True, exist_ok=True)
    for machine in ("play-k66", "play-rt", "play-plus"):
        check(machine, args.qemu, args.firmware_dir / f"{machine}.bin",
              args.card_dir / f"{machine}-stock-fat32.img", args.out_dir)


if __name__ == "__main__":
    main()
