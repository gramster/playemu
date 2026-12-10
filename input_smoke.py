#!/usr/bin/env python3
"""Send a QEMU key through each stock Play keypad interrupt path."""

import argparse
import subprocess
import time
from pathlib import Path

from qemu_env import snapshot_env

from eve_frame import RAM_DL_BYTES, RAM_G_BYTES, load_snapshot


SNAPSHOT_SIZE = 12 + RAM_G_BYTES + RAM_DL_BYTES


def check_machine(qemu: Path, firmware: Path, card: Path, machine: str,
                  out_dir: Path) -> None:
    prefix = out_dir / f"{machine}-input"
    fifth = Path(f"{prefix}.swap5.peve")
    later = [Path(f"{prefix}.swap{swap}.peve") for swap in range(6, 13)]
    trace = out_dir / f"{machine}-input.trace"
    event_source = ("play-k66.i2c0" if machine == "play-k66" else
                    "play-rt.lpi2c1")
    for path in (fifth, *later, trace):
        path.unlink(missing_ok=True)
    env = snapshot_env(out_dir)
    env["PLAY_EVE_SNAPSHOT"] = str(prefix)
    env["PLAY_EVE_SNAPSHOT_MAX"] = "12"
    cmd = [str(qemu), "-M", machine, "-nographic", "-monitor", "stdio",
           "-serial", "none", "-kernel", str(firmware),
           "-drive", f"if=sd,format=raw,file={card},snapshot=on",
           "-d", "unimp",
           "-trace", f"enable=nvic_sysreg_write,file={trace}"]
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
            before_key = max((swap for swap, snapshot in enumerate(later, 6)
                              if snapshot.exists() and
                              snapshot.stat().st_size == SNAPSHOT_SIZE),
                             default=5)
            proc.stdin.write("sendkey 1\n")
            proc.stdin.flush()
            deadline = time.monotonic() + 10
            post_ui = None
            while time.monotonic() < deadline and proc.poll() is None:
                for swap, snapshot in enumerate(later, 6):
                    if swap <= before_key:
                        continue
                    if (snapshot.exists() and snapshot.stat().st_size == SNAPSHOT_SIZE
                            and len(load_snapshot(snapshot)[1]) >= 150):
                        post_ui = snapshot
                        break
                if (post_ui and f"{event_source}: keypad event 01" in
                        trace.read_text(errors="replace")):
                    break
                time.sleep(0.1)
        finally:
            if proc.poll() is None:
                proc.terminate()
            proc.wait(timeout=3)
    log = trace.read_text(errors="replace")
    reset_requests = log.count("addr 0xd0c data 0x5fa0004")
    if (not post_ui or
            f"{event_source}: keypad event 81" not in log or
            f"{event_source}: keypad event 01" not in log or reset_requests):
        raise RuntimeError(f"{machine} did not drain keypad press/release "
                           f"and publish another UI frame without reset "
                           f"({reset_requests} reset requests)")
    print(f"Stock {machine} handled keypad press and release; "
          f"published UI frame {post_ui.stem.rsplit('swap', 1)[-1]}")


def main() -> None:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--qemu", type=Path, required=True)
    parser.add_argument("--firmware-dir", type=Path, required=True)
    parser.add_argument("--card-dir", type=Path, required=True)
    parser.add_argument("--out-dir", type=Path, required=True)
    args = parser.parse_args()
    args.out_dir.mkdir(parents=True, exist_ok=True)
    for machine in ("play-k66", "play-rt", "play-plus"):
        check_machine(args.qemu, args.firmware_dir / f"{machine}.bin",
                      args.card_dir / f"{machine}-stock-fat32.img",
                      machine, args.out_dir)


if __name__ == "__main__":
    main()
