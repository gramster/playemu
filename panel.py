#!/usr/bin/env python3
"""Unbranded live Play faceplate for the three stock QEMU machines."""

from __future__ import annotations

import argparse
import json
import os
import subprocess
import threading
import zlib
from functools import lru_cache
from pathlib import Path

from eve_frame import HEIGHT, WIDTH, EveRenderer, load_snapshot, render
from qemu_env import snapshot_env
from skin.layout import (PAD_H, PAD_W, PAD_X, PAD_Y, PANEL_H, PANEL_W,
                         SCREEN_X, SCREEN_Y, ENCODER, KNOB_X, KNOB_Y,
                         KNOB_SIZE, hit_pad, scaled)


MACHINES = ("play-k66", "play-rt", "play-plus")
FACEPLATE = Path(__file__).resolve().parent / "skin" / "faceplate.rgb.zlib"


@lru_cache(maxsize=1)
def base_pixels() -> bytes:
    data = FACEPLATE.read_bytes()
    if data[:16] != b"PSKIN001" + PANEL_W.to_bytes(4, "little") + PANEL_H.to_bytes(4, "little"):
        raise ValueError(f"invalid faceplate: {FACEPLATE}")
    pixels = zlib.decompress(data[16:])
    if len(pixels) != PANEL_W * PANEL_H * 3:
        raise ValueError(f"invalid faceplate pixels: {FACEPLATE}")
    return pixels


def compose(screen: bytes, pressed_pad: int | None = None,
            leds: bytes | None = None) -> bytes:
    if len(screen) != WIDTH * HEIGHT * 3:
        raise ValueError("expected a 320x240 RGB screen")
    pixels = bytearray(base_pixels())
    if leds is not None:
        if len(leds) != 322 * 3:
            raise ValueError("expected 322 RGB LED colors")
        for pad in range(160):
            a, b = leds[pad * 6:pad * 6 + 3], leds[pad * 6 + 3:pad * 6 + 6]
            color = tuple((a[i] + b[i]) // 2 for i in range(3))
            if not any(color):
                continue
            row, col = divmod(pad, 20)
            x, y = scaled(PAD_X[col]), scaled(PAD_Y[row])
            w, h = scaled(PAD_W), scaled(PAD_H)
            for py in range(y + 4, y + h - 4):
                for px in range(x + 4, x + w - 4):
                    dst = (py * PANEL_W + px) * 3
                    for channel in range(3):
                        pixels[dst + channel] = min(255,
                            (pixels[dst + channel] * 3 + color[channel] * 5) // 8)
    for y in range(HEIGHT):
        dst = ((SCREEN_Y + y) * PANEL_W + SCREEN_X) * 3
        src = y * WIDTH * 3
        pixels[dst:dst + WIDTH * 3] = screen[src:src + WIDTH * 3]
    if pressed_pad is not None:
        row, col = divmod(pressed_pad, 20)
        x, y = scaled(PAD_X[col]), scaled(PAD_Y[row])
        w, h = scaled(PAD_W), scaled(PAD_H)
        for py in range(y + 3, y + h - 3):
            dst = (py * PANEL_W + x + 3) * 3
            pixels[dst:dst + (w - 6) * 3] = bytes((232, 150, 108)) * (w - 6)
    return bytes(pixels)


def write_ppm(path: Path, pixels: bytes, height: int = PANEL_H) -> None:
    temporary = path.with_suffix(path.suffix + ".tmp")
    temporary.write_bytes(f"P6\n{PANEL_W} {height}\n255\n".encode() + pixels)
    temporary.replace(path)


class Panel:
    def __init__(self, args: argparse.Namespace) -> None:
        import tkinter as tk

        self.tk = tk
        self.args = args
        args.out_dir.mkdir(parents=True, exist_ok=True)
        self.prefix = args.out_dir / args.machine
        self.snapshot = Path(f"{self.prefix}.latest.peve")
        self.snapshot.unlink(missing_ok=True)
        for swap in range(2, 33):
            Path(f"{self.prefix}.swap{swap}.peve").unlink(missing_ok=True)
        self.next_swap = 2
        self.eve_renderer = EveRenderer()
        self.led_snapshot = Path(f"{self.prefix}.latest.pled")
        self.led_snapshot.unlink(missing_ok=True)
        self.ppm = args.out_dir / f"{args.machine}.panel.ppm"
        self.screen = bytes(WIDTH * HEIGHT * 3)
        self.leds = None
        self.pressed_pad = None
        self.held_keys: set[str] = set()
        self.frame_mtime = 0
        self.led_mtime = 0
        self.qmp_errors: list[str] = []
        self.closed = False
        self.midi_proc = None
        self.midi_stderr = None
        self.midi_pipes = ()
        self.root = tk.Tk()
        screen_width = self.root.winfo_screenwidth()
        screen_height = self.root.winfo_screenheight()
        compact_native = (screen_width >= PANEL_W + 30 and
                          screen_height >= PANEL_H - 88 + 35)
        self.crop_top = (80 if compact_native and
                         screen_height < PANEL_H + 70 and
                         not args.full_size else 0)
        self.crop_bottom = 8 if self.crop_top else 0
        self.view_divisor = (1 if args.full_size or self.crop_top or
                             (screen_width >= PANEL_W + 30 and
                              screen_height >= PANEL_H + 70) else 2)
        self.root.title(f"Play CE stock firmware — {args.machine}")
        # Aqua Tk 8/9 can leave a Canvas image item blank even when the
        # PhotoImage contains pixels. A Label presents the same image and
        # still receives the panel's pointer and wheel events.
        self.canvas = tk.Label(self.root, borderwidth=0, highlightthickness=0)
        self.canvas.pack()
        self.image = None
        self.canvas.bind("<ButtonPress-1>", self.mouse_down)
        self.canvas.bind("<ButtonRelease-1>", self.mouse_up)
        self.canvas.bind("<MouseWheel>", self.mouse_wheel)
        self.canvas.bind("<Button-4>", self.mouse_wheel)
        self.canvas.bind("<Button-5>", self.mouse_wheel)
        self.root.bind("<KeyPress>", self.key_down)
        self.root.bind("<KeyRelease>", self.key_up)
        self.root.protocol("WM_DELETE_WINDOW", self.close)
        self.redraw()

        env = snapshot_env(args.out_dir)
        env["PLAY_EVE_SNAPSHOT"] = str(self.prefix)
        env["PLAY_EVE_SNAPSHOT_LATEST"] = "1"
        env["PLAY_EVE_SNAPSHOT_MAX"] = "32"
        machine_spec = args.machine
        audiodev = None
        if args.audio:
            machine_spec += ",audiodev=play"
            audiodev = ("coreaudio,id=play,out.buffer-length=30000,"
                        "out.buffer-count=8")
            env["PLAY_AUDIO_PREFILL"] = "8192"
        elif args.record_wav:
            machine_spec += ",audiodev=play"
            args.record_wav.parent.mkdir(parents=True, exist_ok=True)
            audiodev = f"wav,id=play,path={args.record_wav}"
        cmd = [str(args.qemu), "-M", machine_spec, "-nographic", "-qmp",
               "stdio", "-serial", "none", "-kernel", str(args.firmware),
               "-drive", f"if=sd,format=raw,file={args.card},snapshot=on"]
        if args.usb_midi:
            midi_prefix = args.out_dir / f"{args.machine}.usb-midi"
            self.midi_pipes = (Path(f"{midi_prefix}.in"),
                               Path(f"{midi_prefix}.out"))
            for pipe in self.midi_pipes:
                pipe.unlink(missing_ok=True)
                os.mkfifo(pipe)
            self.midi_stderr = (args.out_dir / f"{args.machine}.midi.stderr").open("w")
            self.midi_proc = subprocess.Popen(
                [str(args.midi_bridge), str(midi_prefix),
                 f"Play CE {args.machine}"], stderr=self.midi_stderr)
            cmd += ["-serial", f"pipe:{midi_prefix}"]
        if audiodev:
            cmd += ["-audiodev", audiodev]
        self.stderr = (args.out_dir / f"{args.machine}.stderr").open("w")
        self.proc = subprocess.Popen(cmd, env=env, stdin=subprocess.PIPE,
                                     stdout=subprocess.PIPE, stderr=self.stderr,
                                     text=True, bufsize=1)
        threading.Thread(target=self.read_qmp, daemon=True).start()
        self.send({"execute": "qmp_capabilities"})
        self.root.after(100, self.poll)

    def read_qmp(self) -> None:
        for line in self.proc.stdout:
            try:
                item = json.loads(line)
            except json.JSONDecodeError:
                continue
            if "error" in item:
                self.qmp_errors.append(str(item["error"]))

    def send(self, command: dict) -> None:
        if self.proc.poll() is None:
            self.proc.stdin.write(json.dumps(command) + "\n")
            self.proc.stdin.flush()

    def input_events(self, events: list[dict]) -> None:
        self.send({"execute": "input-send-event", "arguments": {"events": events}})

    def pointer(self, x: int, y: int, down: bool) -> None:
        events = [
            {"type": "abs", "data": {"axis": "x", "value":
             round(max(0, min(PANEL_W - 1, x)) * 32767 / (PANEL_W - 1))}},
            {"type": "abs", "data": {"axis": "y", "value":
             round(max(0, min(PANEL_H - 1, y)) * 32767 / (PANEL_H - 1))}},
            {"type": "btn", "data": {"button": "left", "down": down}},
        ]
        self.input_events(events)

    def mouse_down(self, event) -> None:
        x = event.x * self.view_divisor
        y = event.y * self.view_divisor + self.crop_top
        self.pressed_pad = hit_pad(x, y)
        self.pointer(x, y, True)
        self.redraw()

    def mouse_up(self, event) -> None:
        self.pointer(event.x * self.view_divisor,
                     event.y * self.view_divisor + self.crop_top, False)
        self.pressed_pad = None
        self.redraw()

    def mouse_wheel(self, event) -> None:
        x = event.x * self.view_divisor
        y = event.y * self.view_divisor + self.crop_top
        sx, sy = x * 3 // 2, y * 3 // 2
        bx, by, bw, bh = ENCODER
        over_encoder = bx <= sx < bx + bw and by <= sy < by + bh
        over_knob = any(kx <= sx < kx + KNOB_SIZE and
                        ky <= sy < ky + KNOB_SIZE
                        for ky in KNOB_Y for kx in KNOB_X)
        if not (over_encoder or over_knob):
            return
        direction = (event.delta if hasattr(event, "delta") and event.delta
                     else (1 if event.num == 4 else -1))
        button = "wheel-up" if direction > 0 else "wheel-down"
        self.input_events([
            {"type": "abs", "data": {"axis": "x", "value":
             round(x * 32767 / (PANEL_W - 1))}},
            {"type": "abs", "data": {"axis": "y", "value":
             round(y * 32767 / (PANEL_H - 1))}},
            {"type": "btn", "data": {"button": button, "down": True}},
            {"type": "btn", "data": {"button": button, "down": False}},
        ])

    def key_down(self, event) -> None:
        key = event.char
        if key not in "1234567890" or key in self.held_keys:
            return
        self.held_keys.add(key)
        self.input_events([{"type": "key", "data": {
            "key": {"type": "qcode", "data": key}, "down": True}}])

    def key_up(self, event) -> None:
        key = event.char
        if key not in self.held_keys:
            return
        self.held_keys.remove(key)
        self.input_events([{"type": "key", "data": {
            "key": {"type": "qcode", "data": key}, "down": False}}])

    def redraw(self) -> None:
        pixels = compose(self.screen, self.pressed_pad, self.leds)
        height = PANEL_H - self.crop_top - self.crop_bottom
        if self.crop_top:
            row_bytes = PANEL_W * 3
            pixels = pixels[self.crop_top * row_bytes:
                            (PANEL_H - self.crop_bottom) * row_bytes]
        write_ppm(self.ppm, pixels, height)
        full_image = self.tk.PhotoImage(file=str(self.ppm))
        self.image = (full_image if self.view_divisor == 1 else
                      full_image.subsample(self.view_divisor))
        self.canvas.configure(image=self.image)

    def poll(self) -> None:
        if self.proc.poll() is not None:
            self.root.title(f"Play emulator exited ({self.proc.returncode})")
            return
        if self.midi_proc is not None and self.midi_proc.poll() is not None:
            error_log = self.args.out_dir / f"{self.args.machine}.midi.stderr"
            self.root.title(f"CoreMIDI bridge exited: {error_log.read_text().strip()}")
        redraw = False
        while self.next_swap <= 32:
            numbered = Path(f"{self.prefix}.swap{self.next_swap}.peve")
            try:
                ram_g, dl = load_snapshot(numbered)
            except (FileNotFoundError, ValueError):
                break
            self.screen = self.eve_renderer.render(ram_g, dl)
            self.next_swap += 1
            redraw = True
        try:
            mtime = self.snapshot.stat().st_mtime_ns
            if mtime != self.frame_mtime:
                ram_g, dl = load_snapshot(self.snapshot)
                self.screen = self.eve_renderer.render(ram_g, dl)
                self.frame_mtime = mtime
                redraw = True
        except FileNotFoundError:
            pass
        try:
            mtime = self.led_snapshot.stat().st_mtime_ns
            if mtime != self.led_mtime:
                data = self.led_snapshot.read_bytes()
                if data[:8] == b"PLED0001" and len(data) == 8 + 322 * 3:
                    self.leds = data[8:]
                    self.led_mtime = mtime
                    redraw = True
        except FileNotFoundError:
            pass
        if redraw:
            self.redraw()
        if self.qmp_errors:
            self.root.title(f"Play input error: {self.qmp_errors[-1]}")
        self.root.after(100, self.poll)

    def close(self) -> None:
        if self.closed:
            return
        self.closed = True
        if self.proc.poll() is None:
            self.proc.terminate()
            try:
                self.proc.wait(timeout=3)
            except subprocess.TimeoutExpired:
                self.proc.kill()
                self.proc.wait()
        self.stderr.close()
        if self.midi_proc is not None:
            self.midi_proc.terminate()
            self.midi_proc.wait(timeout=3)
            self.midi_stderr.close()
            for pipe in self.midi_pipes:
                pipe.unlink(missing_ok=True)
        self.root.destroy()


def main() -> None:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--machine", choices=MACHINES, default="play-rt")
    parser.add_argument("--qemu", type=Path, default=Path(".qemu-src/build/qemu-system-arm"))
    parser.add_argument("--firmware", type=Path)
    parser.add_argument("--card", type=Path)
    parser.add_argument("--out-dir", type=Path, default=Path(".build/panel"))
    parser.add_argument("--usb-midi", action="store_true",
                        help="expose virtual macOS CoreMIDI input/output ports")
    parser.add_argument("--midi-bridge", type=Path,
                        default=Path(".build/usb_midi_coremidi"))
    audio = parser.add_mutually_exclusive_group()
    audio.add_argument("--audio", action="store_true",
                       help="play stock audio through macOS CoreAudio")
    audio.add_argument("--record-wav", type=Path,
                       help="record stock audio to a WAV file")
    parser.add_argument("--full-size", action="store_true",
                        help="show the native 1536x1128 skin even on a small desktop")
    parser.add_argument("--preview", type=Path,
                        help="render a saved EVE snapshot to a panel PPM and exit")
    args = parser.parse_args()
    args.out_dir.mkdir(parents=True, exist_ok=True)
    if args.preview:
        write_ppm(args.out_dir / f"{args.machine}.panel.ppm",
                  compose(render(*load_snapshot(args.preview))))
        return
    args.firmware = args.firmware or Path(f".build/firmware/{args.machine}.bin")
    args.card = args.card or Path(f".build/card/{args.machine}-stock-fat32.img")
    for path in (args.qemu, args.firmware, args.card):
        if not path.exists():
            parser.error(f"missing {path}; build QEMU and run make fat32-smoke")
    if args.usb_midi and not args.midi_bridge.exists():
        parser.error("missing CoreMIDI bridge; run make midi-bridge")
    panel = Panel(args)
    try:
        panel.root.mainloop()
    finally:
        panel.close()


if __name__ == "__main__":
    main()
