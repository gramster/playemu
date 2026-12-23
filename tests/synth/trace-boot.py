#!/usr/bin/env python3
"""Run stock Synth v2.0.1 to its application loop and capture the trace."""

import argparse
import json
import os
import re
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


def panel_geometry():
    header = (ROOT / "qemu/synth-panel-layout.h").read_text()
    return {name: int(value) for name, value in
            re.findall(r"^#define SYNTH_(\w+) (\d+)$", header, re.M)}


def pointer(proc, geometry, x, y, event="left", down=True):
    axes = (("x", x, geometry["PANEL_W"]), ("y", y, geometry["PANEL_H"]))
    events = [
        {"type": "abs", "data": {"axis": axis, "value": round(value * 32767 / (extent - 1))}}
        for axis, value, extent in axes
    ]
    if event is not None:
        events.append({"type": "btn", "data": {"button": event, "down": down}})
    qmp(proc, "input-send-event", events=events)


def check_screen_encoder(proc, geometry):
    center, y = geometry["ENCODER_X"], geometry["ENCODER_Y"]
    push_half = geometry["ENCODER_PUSH_HALF_WIDTH"]

    def position():
        return int(monitor(proc, "xp /1hx 0x403c8010").split()[-1], 16)

    def expect_turn(start, detents):
        actual = (position() - start) & 0xffff
        if actual != (detents * 4) & 0xffff:
            raise RuntimeError(f"screen encoder expected {detents} detents, count changed by {actual:#x}")

    for direction in (-1, 1):
        x = center + direction * (push_half + 4)
        start = position()
        pointer(proc, geometry, x, y)
        expect_turn(start, 0)
        pointer(proc, geometry, x + 2, y, down=False)
        expect_turn(start, direction)

        # Start on either side and drag against the click direction.
        start = position()
        pointer(proc, geometry, x, y)
        pointer(proc, geometry, x - direction * 37, y, event=None)
        expect_turn(start, -2 * direction)
        pointer(proc, geometry, x + direction * 19, y, down=False)
        expect_turn(start, direction)

    start = position()
    pointer(proc, geometry, center, y)
    pointer(proc, geometry, center + 37, y, event=None)
    expect_turn(start, 2)
    pointer(proc, geometry, center - 37, y, down=False)
    expect_turn(start, -2)

    start = position()
    pointer(proc, geometry, center + push_half + 4, y)
    pointer(proc, geometry, center + push_half + 4, y + 50, down=False)
    expect_turn(start, 0)
    pointer(proc, geometry, center, y)
    pointer(proc, geometry, center, y, down=False)
    time.sleep(0.14)
    expect_turn(start, 0)
    pointer(proc, geometry, center, y, event="wheel-up")
    pointer(proc, geometry, center, y, event="wheel-up", down=False)
    expect_turn(start, 1)


def check_parameter_knob(proc, geometry):
    knob = 2
    center = geometry["KNOB_X"] + knob * geometry["KNOB_STEP_X"]
    y = geometry["KNOB_Y"]

    def read(address, size):
        return int(monitor(proc, f"xp /1{size}x {address:#x}").split()[-1], 16)

    # Synth v2.0.1 stores the decoder's last accepted position here.
    panel = read(0x20006068, "w")
    accepted_angle = panel + 0x308 + 0x24 + knob * 2
    angle = read(accepted_angle, "h")

    def expect_rotation(detents):
        nonlocal angle
        expected = (angle + detents * 64) & 0xfff
        deadline = time.monotonic() + 0.35
        while True:
            actual = read(accepted_angle, "h")
            if actual == expected:
                angle = expected
                return
            if time.monotonic() >= deadline:
                raise RuntimeError(f"firmware angle {actual}, expected {expected} after {detents} detents")
            time.sleep(0.01)

    # A full turn in both directions crosses every ADC segment and wraps
    # the decoded angle. Check firmware steps rather than raw ADC changes.
    for direction in (-1, 1):
        x = center + direction * 2
        for _ in range(64):
            pointer(proc, geometry, x, y)
            pointer(proc, geometry, x, y, down=False)
            expect_rotation(direction)
        pointer(proc, geometry, x, y)
        pointer(proc, geometry, x - direction * 37, y, event=None)
        expect_rotation(-2 * direction)
        pointer(proc, geometry, x + direction * 19, y, down=False)
        expect_rotation(3 * direction)

    pointer(proc, geometry, center, y)
    pointer(proc, geometry, center - 37, y, down=False)
    expect_rotation(-2)
    print("Verified uniform firmware encoder steps and direction changes during a drag.")


def check_display_updates(proc, geometry, output):
    screenshot = output / "page.ppm"

    def screen():
        qmp(proc, "screendump", filename=str(screenshot))
        pixels = screenshot.read_bytes().split(b"\n", 3)[3]
        stride = geometry["PANEL_W"] * 3
        x = geometry["DISPLAY_X"] * 3
        y = geometry["DISPLAY_Y"]
        width = geometry["DISPLAY_W"] * 3
        return b"".join(pixels[row * stride + x:row * stride + x + width]
                        for row in range(y, y + geometry["DISPLAY_H"]))

    # Repeated page switches push several kilobytes through the EVE ring.
    # Compare the LCD itself so the faceplate's button highlights cannot
    # hide a frozen display when a command burst reaches the end of RAM_CMD.
    for attempt in range(24):
        before = screen()
        x, y = (1130, 235) if attempt % 2 == 0 else (1130, 127)
        pointer(proc, geometry, x, y)
        time.sleep(0.12)
        pointer(proc, geometry, x, y, down=False)
        deadline = time.monotonic() + 0.9
        while screen() == before:
            if time.monotonic() >= deadline:
                raise RuntimeError(f"LCD stopped responding on page switch {attempt + 1}")
            time.sleep(0.02)
        # Allow the remaining layers of the current page to present.
        time.sleep(0.12)
    screenshot.unlink()
    print("Verified 24 LCD page changes across EVE command FIFO wraps.")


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
    geometry = panel_geometry()
    env = {
        **os.environ,
        "PLAY_SYNTH_SKIN_PATH": str(ROOT / "skin/synth-faceplate.rgb.zlib"), "PLAY_EVE_SNAPSHOT": str(output / "synth"),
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
                x = geometry["PAD_X"] + geometry["PAD_SIZE"] // 2
                y = geometry["PAD_Y"] + geometry["PAD_SIZE"] // 2
                pointer(proc, geometry, x, y)
                time.sleep(0.8)
                pointer(proc, geometry, x, y, down=False)
                time.sleep(0.3)
                pad_end = audio.stat().st_size
                packets = sum("synth.panel: returned 60 pad states" in line for line in trace)
            if packets < 2:
                raise RuntimeError("the running application did not read both pad transitions")
            if not (output / "synth.latest.peve").is_file():
                raise RuntimeError("no display snapshot generated")
            qmp(proc, "screendump", filename=str(output / "faceplate.ppm"))

            check_parameter_knob(proc, geometry)
            with log.open() as trace:
                trace.seek(0, os.SEEK_END)
                # Exercise a pad across the grid, the screen encoder and Filter.
                # Let the guest scan each button and pad press.
                last_x = x + (geometry["PAD_COLS"] - 1) * geometry["PAD_STEP"]
                last_y = y + (geometry["PAD_ROWS"] - 1) * geometry["PAD_STEP"]
                pointer(proc, geometry, last_x, last_y)
                time.sleep(0.15)
                pointer(proc, geometry, last_x, last_y, down=False)
                check_screen_encoder(proc, geometry)
                pointer(proc, geometry, 1130, 127)
                time.sleep(0.25)
                pointer(proc, geometry, 1130, 127, down=False)
                time.sleep(0.35)
                events = trace.read()
            for marker in ("synth.input: pad 59 = 128", "synth.input: pad 59 = 0",
                           "active button channel 6", "active button channel 2, mux code 4"):
                if marker not in events:
                    raise RuntimeError(f"missing panel input {marker!r}")
            print("Verified pads, encoder clicks and drags, screen encoder push, Filter button, and faceplate.")
            check_display_updates(proc, geometry, output)
            qmp(proc, "quit")
        finally:
            if proc.poll() is None:
                proc.terminate()
            proc.wait(timeout=5)
    check_audio(audio, idle_end, pad_end)


if __name__ == "__main__":
    main()
