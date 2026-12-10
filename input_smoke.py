#!/usr/bin/env python3
"""Send a QEMU key through the stock RT Play keypad interrupt path."""

import argparse
import os
import subprocess
import time
from pathlib import Path

from eve_frame import RAM_DL_BYTES, RAM_G_BYTES


SNAPSHOT_SIZE = 12 + RAM_G_BYTES + RAM_DL_BYTES


def check_machine(qemu: Path, firmware: Path, card: Path, machine: str,
                  out_dir: Path) -> None:
    prefix = out_dir / f"{machine}-input"
    fifth = Path(f"{prefix}.swap5.peve")
    sixth = Path(f"{prefix}.swap6.peve")
    trace = out_dir / f"{machine}-input.trace"
    for path in (fifth, sixth, trace):
        path.unlink(missing_ok=True)
    env = os.environ.copy()
    env["PLAY_EVE_SNAPSHOT"] = str(prefix)
    env["PLAY_EVE_SNAPSHOT_MAX"] = "6"
    cmd = [str(qemu), "-M", machine, "-nographic", "-monitor", "stdio",
           "-serial", "none", "-kernel", str(firmware),
           "-drive", f"if=sd,format=raw,file={card},snapshot=on",
           "-d", "unimp", "-D", str(trace)]
    with (out_dir / f"{machine}-input.stderr").open("w") as err, \
            (out_dir / f"{machine}-input.monitor").open("w") as monitor:
        proc = subprocess.Popen(cmd, env=env, stdin=subprocess.PIPE,
                                stdout=monitor, stderr=err, text=True)
        try:
            deadline = time.monotonic() + 50
            while time.monotonic() < deadline and proc.poll() is None:
                if fifth.exists() and fifth.stat().st_size == SNAPSHOT_SIZE:
                    break
                time.sleep(0.1)
            if not fifth.exists() or fifth.stat().st_size != SNAPSHOT_SIZE:
                raise RuntimeError(f"{machine} did not reach its stock UI")
            proc.stdin.write("sendkey 1\n")
            proc.stdin.flush()
            deadline = time.monotonic() + 10
            while time.monotonic() < deadline and proc.poll() is None:
                if (sixth.exists() and sixth.stat().st_size == SNAPSHOT_SIZE
                        and "keypad event 01" in trace.read_text(errors="replace")):
                    break
                time.sleep(0.1)
        finally:
            if proc.poll() is None:
                proc.terminate()
            proc.wait(timeout=3)
    log = trace.read_text(errors="replace")
    if (not sixth.exists() or sixth.stat().st_size != SNAPSHOT_SIZE or
            "keypad event 81" not in log or "keypad event 01" not in log):
        raise RuntimeError(f"{machine} did not drain keypad press/release "
                           "and publish another frame")
    print(f"Stock {machine} handled keypad press and release; "
          "published a sixth EVE frame")


def main() -> None:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--qemu", type=Path, required=True)
    parser.add_argument("--firmware-dir", type=Path, required=True)
    parser.add_argument("--card-dir", type=Path, required=True)
    parser.add_argument("--out-dir", type=Path, required=True)
    args = parser.parse_args()
    args.out_dir.mkdir(parents=True, exist_ok=True)
    for machine in ("play-rt", "play-plus"):
        check_machine(args.qemu, args.firmware_dir / f"{machine}.bin",
                      args.card_dir / f"{machine}-stock-fat32.img",
                      machine, args.out_dir)


if __name__ == "__main__":
    main()
