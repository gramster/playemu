#!/usr/bin/env python3
"""Enumerate all stock Play USB devices and send MIDI event packets."""

import argparse
import os
import subprocess
import time
from pathlib import Path


MACHINES = ("play-k66", "play-rt", "play-plus")
NOTE_ON_OFF = bytes.fromhex("09 90 3c 64 08 80 3c 00")


def wait_for(log: Path, needle: str, seconds: float) -> str:
    deadline = time.monotonic() + seconds
    while time.monotonic() < deadline:
        contents = log.read_text()
        if needle in contents:
            return contents
        time.sleep(.1)
    raise RuntimeError(f"{log}: did not reach {needle!r}\n{log.read_text()[-1500:]}")


def run(machine: str, qemu: Path, firmware: Path, card: Path,
        out_dir: Path) -> None:
    prefix = out_dir / f"{machine}-usb-midi"
    incoming, outgoing = Path(f"{prefix}.in"), Path(f"{prefix}.out")
    log = Path(f"{prefix}.log")
    for pipe in (incoming, outgoing):
        pipe.unlink(missing_ok=True)
        os.mkfifo(pipe)
    in_fd = os.open(incoming, os.O_RDWR | os.O_NONBLOCK)
    out_fd = os.open(outgoing, os.O_RDWR | os.O_NONBLOCK)
    cmd = [str(qemu), "-M", machine, "-nographic", "-monitor", "none",
           "-serial", "none", "-serial", f"pipe:{prefix}",
           "-kernel", str(firmware), "-drive",
           f"if=sd,format=raw,file={card},snapshot=on"]
    try:
        with log.open("w") as output:
            proc = subprocess.Popen(cmd, stdout=output, stderr=subprocess.STDOUT,
                                    env=dict(os.environ, PLAY_USB_TRACE="1"))
            try:
                wait_for(log, "host configured device", 25)
                contents = log.read_text()
                if "device descriptor 12 01" not in contents:
                    raise RuntimeError(f"{machine}: missing descriptor or MIDI endpoint")
                marker = "ep5 OUT 4 bytes" if machine == "play-k66" else "MIDI OUT 4 bytes"
                os.write(in_fd, NOTE_ON_OFF[:4])
                contents = wait_for(log, marker, 10)
                os.write(in_fd, NOTE_ON_OFF[4:])
                deadline = time.monotonic() + 10
                while time.monotonic() < deadline and log.read_text().count(marker) < 2:
                    time.sleep(.1)
                contents = log.read_text()
                if contents.count(marker) < 2:
                    raise RuntimeError(f"{machine}: MIDI OUT did not rearm\n{contents[-1500:]}")
                if machine != "play-k66" and contents.count("ep1 OUT") < 2:
                    deadline = time.monotonic() + 2
                    while time.monotonic() < deadline and \
                            log.read_text().count("ep1 OUT") < 2:
                        time.sleep(.1)
                    if log.read_text().count("ep1 OUT") < 2:
                        raise RuntimeError(f"{machine}: MIDI OUT did not rearm")
            finally:
                proc.terminate()
                proc.wait(timeout=5)
    finally:
        os.close(in_fd)
        os.close(out_fd)
        incoming.unlink(missing_ok=True)
        outgoing.unlink(missing_ok=True)
    print(f"{machine}: stock USB enumerated and accepted MIDI note on/off")


def run_loopback(machine: str, qemu: Path, firmware: Path,
                 out_dir: Path) -> None:
    """A source-built app echoes received USB MIDI packets to USB IN."""
    prefix = out_dir / f"{machine}-usb-loopback"
    incoming, outgoing = Path(f"{prefix}.in"), Path(f"{prefix}.out")
    log = Path(f"{prefix}.log")
    for pipe in (incoming, outgoing):
        pipe.unlink(missing_ok=True)
        os.mkfifo(pipe)
    in_fd = os.open(incoming, os.O_RDWR | os.O_NONBLOCK)
    out_fd = os.open(outgoing, os.O_RDWR | os.O_NONBLOCK)
    cmd = [str(qemu), "-M", machine, "-nographic", "-monitor", "none",
           "-serial", "none", "-serial", f"pipe:{prefix}",
           "-kernel", str(firmware)]
    try:
        with log.open("w") as output:
            proc = subprocess.Popen(cmd, stdout=output, stderr=subprocess.STDOUT,
                                    env=dict(os.environ, PLAY_USB_TRACE="1"))
            try:
                wait_for(log, "host configured device", 25)
                os.write(in_fd, NOTE_ON_OFF)
                received = bytearray()
                deadline = time.monotonic() + 10
                while time.monotonic() < deadline and len(received) < len(NOTE_ON_OFF):
                    try:
                        received.extend(os.read(out_fd, 64))
                    except BlockingIOError:
                        pass
                    time.sleep(.05)
                if received != NOTE_ON_OFF:
                    raise RuntimeError(f"USB IN echo {received.hex()} != "
                                       f"{NOTE_ON_OFF.hex()}\n{log.read_text()[-1500:]}")
            finally:
                proc.terminate()
                proc.wait(timeout=5)
    finally:
        os.close(in_fd)
        os.close(out_fd)
        incoming.unlink(missing_ok=True)
        outgoing.unlink(missing_ok=True)
    print(f"{machine}: source-built USB MIDI note on/off echo matched exactly")


def main() -> None:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--qemu", type=Path, required=True)
    parser.add_argument("--firmware-dir", type=Path, required=True)
    parser.add_argument("--card-dir", type=Path, required=True)
    parser.add_argument("--out-dir", type=Path, required=True)
    parser.add_argument("--loopback-firmware", type=Path)
    parser.add_argument("--moth-loopback-firmware", type=Path)
    args = parser.parse_args()
    args.out_dir.mkdir(parents=True, exist_ok=True)
    for machine in MACHINES:
        run(machine, args.qemu, args.firmware_dir / f"{machine}.bin",
            args.card_dir / f"{machine}-stock-fat32.img", args.out_dir)
    if args.loopback_firmware:
        run_loopback("play-plus", args.qemu, args.loopback_firmware, args.out_dir)
    if args.moth_loopback_firmware:
        run_loopback("play-k66", args.qemu, args.moth_loopback_firmware,
                     args.out_dir)


if __name__ == "__main__":
    main()
