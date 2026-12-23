#!/usr/bin/env python3
"""Run stock Synth v2.0.1 to its application loop and capture the trace."""

import argparse
import json
import os
import struct
import subprocess
import tempfile
import time
import wave
from pathlib import Path

HERE = Path(__file__).resolve().parent
ROOT = HERE.parents[1]
BUILD = ROOT / ".build"
PCM_RATE = 44100


def qmp(proc, operation, **arguments):
    request = {"execute": operation, "arguments": arguments}
    proc.stdin.write(json.dumps(request) + "\n")
    proc.stdin.flush()
    for line in proc.stdout:
        reply = json.loads(line)
        if "error" in reply:
            raise RuntimeError(reply["error"])
        if "return" in reply:
            return reply["return"]
    raise RuntimeError("QEMU disconnected")


def monitor(proc, command):
    return qmp(proc, "human-monitor-command", **{"command-line": command}).strip()


def check_audio(path, idle_end, pad_end):
    with wave.open(str(path), "rb") as record:
        if (record.getnchannels(), record.getsampwidth(), record.getframerate()) != (2, 2, PCM_RATE):
            raise RuntimeError("expected a 44.1 kHz stereo PCM capture")
        # The QEMU WAV backend writes a 44-byte PCM header and flushes in chunks.
        idle_frames = (idle_end - 44) // 4
        active_frames = (pad_end - idle_end) // 4
        if idle_frames < PCM_RATE // 2 or active_frames < PCM_RATE // 2:
            raise RuntimeError("insufficient PCM before or after the pad press")
        record.setpos(idle_frames - PCM_RATE // 2)
        idle = [sample for sample, in struct.iter_unpack("<h", record.readframes(PCM_RATE // 2))]
        active = [sample for sample, in struct.iter_unpack("<h", record.readframes(active_frames))]
    idle_peak = max(map(abs, idle))
    pad_peak = max(map(abs, active))
    if idle_peak > 8 or pad_peak < 128 or sum(abs(value) > 8 for value in active) < 2000:
        raise RuntimeError(f"expected silence followed by a note, got peaks {idle_peak} and {pad_peak}")
    print(f"Verified 44.1 kHz stereo pad audio (idle peak {idle_peak}, pad peak {pad_peak}).")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("firmware", type=Path)
    parser.add_argument("card", type=Path, help="MBR/FAT32 SD image, used with a temporary overlay")
    parser.add_argument("--timeout", type=float, default=120, help="Boot timeout in seconds")
    args = parser.parse_args()
    with args.firmware.open("rb") as image:
        if image.read(8) != bytes.fromhex("00 80 05 20 2d 03 04 60"):
            parser.error("expected a decoded Synth v2.0.1 image")

    BUILD.mkdir(exist_ok=True)
    output = Path(tempfile.mkdtemp(prefix="synth-boot-", dir=BUILD))
    print(f"Trace directory {output}", flush=True)
    log = output / "qemu.log"
    audio = output / "pads.wav"
    env = {
        **os.environ, "PLAY_EVE_SNAPSHOT": str(output / "synth"),
        "PLAY_EVE_SNAPSHOT_MAX": "0", "PLAY_EVE_SNAPSHOT_LATEST": "1",
    }
    cmd = [
        ROOT / ".qemu-src/build/qemu-system-arm", "-M", "synth,audiodev=synth",
        "-kernel", args.firmware.resolve(),
        "-drive", f"if=sd,format=raw,file={args.card.resolve()},snapshot=on",
        "-display", "none", "-serial", "none", "-monitor", "none", "-qmp", "stdio",
        "-audiodev", f"wav,id=synth,path={audio}", "-d", "unimp,guest_errors", "-D", log,
    ]
    with (output / "qemu.stderr").open("w") as stderr, subprocess.Popen(
        cmd, env=env, stdin=subprocess.PIPE, stdout=subprocess.PIPE, stderr=stderr, text=True
    ) as proc:
        try:
            if "QMP" not in json.loads(proc.stdout.readline()):
                raise RuntimeError("missing QMP handshake")
            qmp(proc, "qmp_capabilities")
            deadline = time.monotonic() + args.timeout
            while time.monotonic() < deadline:
                if monitor(proc, "xp /1bx 0x20006084").endswith("0x01"):
                    break
                time.sleep(1)
            else:
                qmp(proc, "stop")
                registers = monitor(proc, "info registers")
                raise RuntimeError(f"stock firmware did not reach the application loop\n{registers}")

            # Let the running application present a frame and process an input.
            time.sleep(1)
            idle_end = audio.stat().st_size
            with log.open() as trace:
                trace.seek(0, os.SEEK_END)
                monitor(proc, "sendkey 1 800")
                time.sleep(1.1)
                pad_end = audio.stat().st_size
                packets = sum("synth.panel: returned 60 pad states" in line for line in trace)
            if packets < 2:
                raise RuntimeError("the running application did not read both pad transitions")
            if not (output / "synth.latest.peve").is_file():
                raise RuntimeError("no display snapshot generated")
            print("Verified application loop, live pad reads, and EVE frame capture.")
            qmp(proc, "quit")
        finally:
            if proc.poll() is None:
                proc.terminate()
            proc.wait(timeout=5)
    check_audio(audio, idle_end, pad_end)


if __name__ == "__main__":
    main()
