#!/usr/bin/env python3
"""Check that stock K66 reset reaches its first unmodeled clock poll."""
import argparse
import select
import subprocess
import time
from pathlib import Path


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("--qemu", type=Path, required=True)
    parser.add_argument("--firmware", type=Path, required=True)
    args = parser.parse_args()
    cmd = [str(args.qemu), "-M", "play-k66", "-nographic", "-monitor", "none",
           "-serial", "none", "-kernel", str(args.firmware),
           "-d", "unimp,guest_errors"]
    proc = subprocess.Popen(cmd, stdout=subprocess.DEVNULL,
                            stderr=subprocess.PIPE, text=True, bufsize=1)
    lines = []
    try:
        deadline = time.monotonic() + 3
        while time.monotonic() < deadline and len(lines) < 80:
            ready, _, _ = select.select([proc.stderr], [], [], 0.1)
            if ready:
                line = proc.stderr.readline()
                if line:
                    lines.append(line.rstrip())
                    if "offset 0x064006" in line:
                        break
            if proc.poll() is not None:
                break
    finally:
        if proc.poll() is None:
            proc.terminate()
        try:
            proc.wait(timeout=1)
        except subprocess.TimeoutExpired:
            proc.kill()
            proc.wait()
        proc.stderr.close()
    output = "\n".join(lines)
    expected = ("offset 0x05200e, value 0xc520",
                "offset 0x05200e, value 0xd928", "offset 0x064006")
    if not all(marker in output for marker in expected):
        raise SystemExit("Stock K66 reset did not reach watchdog unlock and MCG poll:\n" + output)
    print("Stock K66 reached watchdog unlock and MCG status poll:")
    print("\n".join(lines[:24]))


if __name__ == "__main__":
    main()
