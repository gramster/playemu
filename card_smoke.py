#!/usr/bin/env python3
"""Check stock SD command progress with a blank card on all Play boards."""

import argparse
import subprocess
import time
from pathlib import Path

from qemu_env import snapshot_env


COMMANDS = {
    "play-k66": [0, 8, 55, 41, 2, 3, 9, 7, 55, 51,
                 55, 6, 16, 6, 6, 13, 55, 13, 13, 17],
    "play-rt": [0, 8, 55, 41, 2, 3, 9, 7, 55, 51,
                55, 6, 13, 55, 13, 16, 6, 6, 13, 17],
    "play-plus": [0, 8, 55, 41, 2, 3, 9, 7, 55, 51,
                  55, 6, 13, 55, 13, 16, 6, 6, 13, 17],
}


def observe(qemu: Path, firmware: Path, card: Path,
            machine: str, out_dir: Path) -> list[int]:
    trace = out_dir / f"{machine}.sd.trace"
    trace.unlink(missing_ok=True)
    cmd = [str(qemu), "-M", machine, "-nographic", "-monitor", "none",
           "-serial", "none", "-kernel", str(firmware), "-drive",
           f"if=sd,format=raw,file={card},snapshot=on", "-trace",
           f"enable=sdhci_send_command,file={trace}"]
    with (out_dir / f"{machine}.sd.log").open("w") as log:
        proc = subprocess.Popen(cmd, env=snapshot_env(out_dir),
                                stdout=subprocess.DEVNULL, stderr=log)
        try:
            deadline = time.monotonic() + 45
            expected = COMMANDS[machine]
            while time.monotonic() < deadline and proc.poll() is None:
                if trace.exists():
                    commands = parse_commands(trace)
                    if commands[:len(expected)] == expected:
                        break
                time.sleep(0.1)
        finally:
            if proc.poll() is None:
                proc.terminate()
            try:
                proc.wait(timeout=2)
            except subprocess.TimeoutExpired:
                proc.kill()
                proc.wait()
    commands = parse_commands(trace) if trace.exists() else []
    if commands[:len(expected)] != expected:
        raise RuntimeError(f"{machine} SD commands {commands}; expected {expected}")
    return commands


def parse_commands(trace: Path) -> list[int]:
    commands = []
    for line in trace.read_text().splitlines():
        if line.startswith("sdhci_send_command CMD"):
            number = line.split("CMD", 1)[1][:2]
            if len(number) == 2 and number.isdigit():
                commands.append(int(number))
    return commands


def main() -> None:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--qemu", type=Path, required=True)
    parser.add_argument("--firmware-dir", type=Path, required=True)
    parser.add_argument("--out-dir", type=Path, required=True)
    args = parser.parse_args()
    args.out_dir.mkdir(parents=True, exist_ok=True)
    card = args.out_dir / "blank-64m.img"
    with card.open("wb") as file:
        file.truncate(64 * 1024 * 1024)
    for machine in COMMANDS:
        commands = observe(args.qemu, args.firmware_dir / f"{machine}.bin",
                           card, machine, args.out_dir)
        print(f"{machine} stock SD commands: {commands[:len(COMMANDS[machine])]}")


if __name__ == "__main__":
    main()
