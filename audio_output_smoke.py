#!/usr/bin/env python3
"""Check all three stock DMA streams reach QEMU's 44.1 kHz stereo WAV sink."""

import argparse
import subprocess
import time
import wave
from pathlib import Path


def check(qemu: Path, firmware: Path, machine: str, out_dir: Path) -> None:
    output = out_dir / f"{machine}-audio.wav"
    output.unlink(missing_ok=True)
    cmd = [str(qemu), "-M", f"{machine},audiodev=play", "-audiodev",
           f"wav,id=play,path={output}", "-nographic", "-monitor", "none",
           "-serial", "none", "-kernel", str(firmware)]
    with (out_dir / f"{machine}-audio.log").open("w") as log:
        proc = subprocess.Popen(cmd, stdout=subprocess.DEVNULL, stderr=log)
        try:
            time.sleep(3)
        finally:
            if proc.poll() is None:
                proc.terminate()
            proc.wait(timeout=3)
    with wave.open(str(output), "rb") as wav:
        if ((wav.getnchannels(), wav.getsampwidth(), wav.getframerate()) !=
                (2, 2, 44100) or wav.getnframes() < 20000):
            raise RuntimeError(f"{machine} audio sink format or frame count changed")
        print(f"Stock {machine} delivered {wav.getnframes()} stereo frames "
              "to QEMU's WAV sink")


def main() -> None:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--qemu", type=Path, required=True)
    parser.add_argument("--firmware-dir", type=Path, required=True)
    parser.add_argument("--out-dir", type=Path, required=True)
    args = parser.parse_args()
    args.out_dir.mkdir(parents=True, exist_ok=True)
    for machine in ("play-k66", "play-rt", "play-plus"):
        check(args.qemu, args.firmware_dir / f"{machine}.bin",
              machine, args.out_dir)


if __name__ == "__main__":
    main()
