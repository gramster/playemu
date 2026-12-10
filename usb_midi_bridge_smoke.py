#!/usr/bin/env python3
"""Check CoreMIDI virtual ports against the emulator's USB MIDI pipe format."""

import argparse
import os
import subprocess
import time
from pathlib import Path


def main() -> None:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--bridge", type=Path, required=True)
    parser.add_argument("--tester", type=Path, required=True)
    parser.add_argument("--out-dir", type=Path, required=True)
    args = parser.parse_args()
    args.out_dir.mkdir(parents=True, exist_ok=True)
    prefix = args.out_dir / "coremidi-bridge-smoke"
    pipes = [Path(f"{prefix}.in"), Path(f"{prefix}.out")]
    for pipe in pipes:
        pipe.unlink(missing_ok=True)
        os.mkfifo(pipe)
    bridge = subprocess.Popen([str(args.bridge), str(prefix),
                               "Play CE Bridge Smoke"],
                              stderr=subprocess.PIPE, text=True)
    try:
        time.sleep(.3)
        result = subprocess.run([str(args.tester), str(prefix),
                                 "Play CE Bridge Smoke"],
                                capture_output=True, text=True, timeout=15)
        if result.returncode:
            raise RuntimeError(result.stderr.strip() or result.stdout.strip())
        print(result.stdout.strip())
    finally:
        bridge.terminate()
        try:
            _, errors = bridge.communicate(timeout=4)
        except subprocess.TimeoutExpired:
            bridge.kill()
            _, errors = bridge.communicate()
        for pipe in pipes:
            pipe.unlink(missing_ok=True)
        if bridge.returncode and errors:
            print(errors.strip())


if __name__ == "__main__":
    main()
