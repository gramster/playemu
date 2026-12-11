#!/usr/bin/env python3
"""Enable USB clock/transport in stock Play menus and verify MIDI output."""

import argparse
import os
import subprocess
import time
from pathlib import Path

from eve_frame import load_snapshot
from factory_project_smoke import tap, wheel_up
from panel_input_smoke import send
from qemu_env import snapshot_env
from skin.layout import ENCODER, SCREEN_BUTTONS


def wait_main(snapshot: Path, seconds: int = 45) -> None:
    deadline = time.monotonic() + seconds
    while time.monotonic() < deadline:
        try:
            _, dl = load_snapshot(snapshot)
        except (FileNotFoundError, ValueError):
            time.sleep(.2)
            continue
        handles = {(word >> 7) & 31 for word in dl if word >> 30 == 2}
        if len(dl) > 150 and {8, 11, 12} <= handles:
            return
        time.sleep(.2)
    raise RuntimeError("stock main screen did not appear")


def drain(fd: int) -> bytes:
    data = bytearray()
    while True:
        try:
            chunk = os.read(fd, 8192)
        except BlockingIOError:
            return bytes(data)
        if not chunk:
            return bytes(data)
        data.extend(chunk)


def run(machine: str, args) -> None:
    prefix = args.out_dir / f"{machine}-stock-usb-clock"
    snapshot = Path(f"{prefix}.latest.peve")
    snapshot.unlink(missing_ok=True)
    incoming, outgoing = Path(f"{prefix}.in"), Path(f"{prefix}.out")
    for fifo in (incoming, outgoing):
        fifo.unlink(missing_ok=True)
        os.mkfifo(fifo)
    in_fd = os.open(incoming, os.O_RDWR | os.O_NONBLOCK)
    out_fd = os.open(outgoing, os.O_RDWR | os.O_NONBLOCK)
    env = snapshot_env(args.out_dir)
    env.update(PLAY_EVE_SNAPSHOT=str(prefix), PLAY_EVE_SNAPSHOT_LATEST="1")
    cmd = [str(args.qemu), "-M", machine, "-nographic", "-qmp", "stdio",
           "-serial", "none", "-serial", f"pipe:{prefix}",
           "-kernel", str(args.firmware_dir / f"{machine}.bin"),
           "-drive", f"if=sd,format=raw,file={args.card_dir}/{machine}-{args.card_suffix}.img,snapshot=on"]
    try:
        with Path(f"{prefix}.log").open("w") as log:
            proc = subprocess.Popen(cmd, stdin=subprocess.PIPE,
                                    stdout=subprocess.PIPE, stderr=log,
                                    text=True, env=env)
            try:
                send(proc, {"execute": "qmp_capabilities"})
                wait_main(snapshot)
                time.sleep(1)
                tap(proc, ENCODER)
                for _ in range(4 if machine == "play-plus" else 3):
                    wheel_up(proc)
                tap(proc, ENCODER)  # MIDI settings
                for _ in range(3):
                    wheel_up(proc)
                tap(proc, ENCODER)  # Clock Out choices
                wheel_up(proc)
                wheel_up(proc)
                tap(proc, ENCODER)  # MIDI Out USB
                wheel_up(proc)
                tap(proc, ENCODER)  # Transport Out choices
                wheel_up(proc)
                wheel_up(proc)
                tap(proc, ENCODER)  # MIDI Out USB
                drain(out_fd)
                tap(proc, SCREEN_BUTTONS[1])  # Play
                time.sleep(3)
                data = drain(out_fd)
                if len(data) % 4:
                    raise RuntimeError(f"{machine}: incomplete USB MIDI packet")
                packets = [data[i:i + 4] for i in range(0, len(data), 4)]
                start = packets.count(bytes.fromhex("0f fa 00 00"))
                clock = packets.count(bytes.fromhex("0f f8 00 00"))
                if start < 1 or clock < 48:
                    raise RuntimeError(f"{machine}: USB Start={start}, Clock={clock}")
                print(f"{machine}: stock USB MIDI Start={start}, Clock={clock}")
            finally:
                proc.terminate()
                proc.wait(timeout=5)
    finally:
        os.close(in_fd)
        os.close(out_fd)
        incoming.unlink(missing_ok=True)
        outgoing.unlink(missing_ok=True)


def main() -> None:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--qemu", type=Path, required=True)
    parser.add_argument("--firmware-dir", type=Path, required=True)
    parser.add_argument("--card-dir", type=Path, required=True)
    parser.add_argument("--card-suffix", default="stock-fat32")
    parser.add_argument("--out-dir", type=Path, required=True)
    parser.add_argument("--machine", choices=("play-k66", "play-rt", "play-plus", "all"),
                        default="all")
    args = parser.parse_args()
    args.out_dir.mkdir(parents=True, exist_ok=True)
    machines = ("play-k66", "play-rt", "play-plus") if args.machine == "all" else (args.machine,)
    for machine in machines:
        run(machine, args)


if __name__ == "__main__":
    main()
