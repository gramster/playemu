#!/usr/bin/env python3
"""Play an imported WAV through each stock sequencer and QEMU audio backend."""

import argparse
import hashlib
import subprocess
import time
import wave
from pathlib import Path

from eve_frame import load_snapshot
from panel_input_smoke import pointer, send
from qemu_env import snapshot_env
from sample_import_smoke import MACHINES
from skin.layout import PAD_H, PAD_W, PAD_X, PAD_Y, SCREEN_BUTTONS, scaled


def tap(proc, box) -> None:
    x, y, w, h = box
    x, y = scaled(x + w // 2), scaled(y + h // 2)
    pointer(proc, x, y, True)
    time.sleep(0.15)
    pointer(proc, x, y, False)
    time.sleep(0.8)


def check(machine: str, qemu: Path, firmware: Path, card: Path,
          out_dir: Path) -> str:
    output = out_dir / f"{machine}-sample-playback.wav"
    output.unlink(missing_ok=True)
    prefix = out_dir / f"{machine}-sample-playback"
    latest = Path(f"{prefix}.latest.peve")
    latest.unlink(missing_ok=True)
    env = snapshot_env(out_dir)
    env["PLAY_EVE_SNAPSHOT"] = str(prefix)
    env["PLAY_EVE_SNAPSHOT_LATEST"] = "1"
    cmd = [str(qemu), "-M", f"{machine},audiodev=play", "-audiodev",
           f"wav,id=play,path={output}", "-nographic", "-qmp", "stdio",
           "-serial", "none", "-kernel", str(firmware),
           "-drive", f"if=sd,format=raw,file={card},snapshot=on"]
    with (out_dir / f"{machine}-sample-playback.stderr").open("w") as err:
        proc = subprocess.Popen(cmd, env=env, stdin=subprocess.PIPE,
                                stdout=subprocess.PIPE, stderr=err, text=True)
        try:
            send(proc, {"execute": "qmp_capabilities"})
            deadline = time.monotonic() + 70
            while time.monotonic() < deadline and proc.poll() is None:
                if latest.exists():
                    _, dl = load_snapshot(latest)
                    handles = {(word >> 7) & 31 for word in dl if word >> 30 == 2}
                    if len(dl) >= 150 and {8, 11, 12} <= handles:
                        break
                time.sleep(0.2)
            else:
                raise RuntimeError(f"{machine} did not reach the main screen")
            tap(proc, (PAD_X[0], PAD_Y[0], PAD_W, PAD_H))
            tap(proc, SCREEN_BUTTONS[1])  # Stock bottom-bar Play button.
            time.sleep(4)
        finally:
            if proc.poll() is None:
                proc.terminate()
            proc.wait(timeout=5)

    with wave.open(str(output), "rb") as recording:
        if (recording.getnchannels(), recording.getsampwidth(),
                recording.getframerate()) != (2, 2, 44100):
            raise RuntimeError(f"{machine} audio format changed")
        samples = memoryview(recording.readframes(recording.getnframes())).cast("h")
    active = [(samples[i], samples[i + 1]) for i in range(0, len(samples), 2)
              if samples[i] or samples[i + 1]]
    if len(active) < 44100 or max(abs(value) for pair in active for value in pair) < 1000:
        raise RuntimeError(f"{machine} produced no sustained sample audio")
    left = [pair[0] for pair in active[:44100]]
    crossings = sum(a <= 0 < b for a, b in zip(left, left[1:]))
    if not 438 <= crossings <= 442:
        raise RuntimeError(f"{machine} sample pitch changed: {crossings} crossings")
    payload = b"".join(pair[0].to_bytes(2, "little", signed=True) +
                       pair[1].to_bytes(2, "little", signed=True) for pair in active[:44100])
    digest = hashlib.sha256(payload).hexdigest()
    print(f"Stock {machine} played {len(active)} nonzero stereo frames; "
          f"440 Hz, first-second SHA-256 {digest}")
    return digest


def main() -> None:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--qemu", type=Path, required=True)
    parser.add_argument("--firmware-dir", type=Path, required=True)
    parser.add_argument("--card-dir", type=Path, required=True)
    parser.add_argument("--out-dir", type=Path, required=True)
    args = parser.parse_args()
    args.out_dir.mkdir(parents=True, exist_ok=True)
    digests = [check(machine, args.qemu,
                     args.firmware_dir / f"{machine}.bin",
                     args.card_dir / f"{machine}-sample-import.img", args.out_dir)
               for machine in MACHINES]
    if len(set(digests)) != 1:
        raise RuntimeError("the three stock audio paths produced different PCM")


if __name__ == "__main__":
    main()
