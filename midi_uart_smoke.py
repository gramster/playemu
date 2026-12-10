#!/usr/bin/env python3
"""Exercise both Play MIDI DIN UARTs through QEMU qtest and a host socket."""

import argparse
import os
import subprocess
import time
from pathlib import Path


PORTS = {
    "play-k66": ("readb", "writeb", 0x400ea004, 0x400ea007, 0x20),
    "play-rt": ("readl", "writel", 0x40190014, 0x4019001c, 0x200000),
    "play-plus": ("readl", "writel", 0x40190014, 0x4019001c, 0x200000),
}


def command(proc, line):
    proc.stdin.write(line + "\n")
    proc.stdin.flush()
    reply = proc.stdout.readline().strip()
    if not reply.startswith("OK"):
        raise RuntimeError(f"qtest {line}: {reply}")
    return int(reply.split()[1], 0) if len(reply.split()) > 1 else None


def run(machine, qemu, firmware, out_dir):
    read, write, status, data, ready = PORTS[machine]
    pipe = out_dir / f"{machine}-midi-uart"
    incoming, outgoing = Path(f"{pipe}.in"), Path(f"{pipe}.out")
    for path in (incoming, outgoing):
        path.unlink(missing_ok=True)
        os.mkfifo(path)
    try:
        in_fd = os.open(incoming, os.O_RDWR | os.O_NONBLOCK)
        out_fd = os.open(outgoing, os.O_RDWR | os.O_NONBLOCK)
        cmd = [str(qemu), "-M", machine, "-qtest", "stdio", "-nographic",
               "-monitor", "none", "-serial", f"pipe:{pipe}",
               "-kernel", str(firmware)]
        with (out_dir / f"{machine}-midi-uart.stderr").open("w") as errors:
            proc = subprocess.Popen(cmd, stdin=subprocess.PIPE,
                                    stdout=subprocess.PIPE, stderr=errors,
                                    text=True, bufsize=1)
            try:
                command(proc, f"{read} {status:#x}")
                for value in (0x90, 0x40, 0x7f):
                    command(proc, f"{write} {data:#x} {value:#x}")
                deadline = time.monotonic() + 5
                transmitted = b""
                while len(transmitted) < 3 and time.monotonic() < deadline:
                    try:
                        transmitted += os.read(out_fd, 3 - len(transmitted))
                    except BlockingIOError:
                        time.sleep(.01)
                if transmitted != b"\x90\x40\x7f":
                    raise RuntimeError(f"{machine}: TX {transmitted!r}")
                os.write(in_fd, b"\xb0\x07\x64")
                deadline = time.monotonic() + 5
                while time.monotonic() < deadline:
                    if command(proc, f"{read} {status:#x}") & ready:
                        break
                    time.sleep(.01)
                else:
                    raise RuntimeError(f"{machine}: RX status stayed empty")
                received = bytes(command(proc, f"{read} {data:#x}")
                                 for _ in range(3))
                if received != b"\xb0\x07\x64":
                    raise RuntimeError(f"{machine}: RX {received!r}")
                if command(proc, f"{read} {status:#x}") & ready:
                    raise RuntimeError(f"{machine}: RX status did not clear")
            finally:
                proc.terminate()
                proc.wait(timeout=5)
    finally:
        os.close(in_fd)
        os.close(out_fd)
        incoming.unlink(missing_ok=True)
        outgoing.unlink(missing_ok=True)
    print(f"{machine}: MIDI DIN UART sent and received three raw bytes")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--qemu", type=Path, required=True)
    parser.add_argument("--firmware-dir", type=Path, required=True)
    parser.add_argument("--out-dir", type=Path, required=True)
    args = parser.parse_args()
    args.out_dir.mkdir(parents=True, exist_ok=True)
    for machine in PORTS:
        run(machine, args.qemu, args.firmware_dir / f"{machine}.bin",
            args.out_dir)


if __name__ == "__main__":
    main()
