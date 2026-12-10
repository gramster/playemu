#!/usr/bin/env python3
"""Schematic live panel for the three stock Play QEMU machines."""

from __future__ import annotations

import argparse
import json
import os
import subprocess
import threading
from pathlib import Path

from eve_frame import HEIGHT, WIDTH, load_snapshot, render


PANEL_W = 1250
PANEL_H = 600
SCREEN_X = 20
SCREEN_Y = 20
PAD_X = 380
PAD_Y = 20
PAD_PITCH = 34
PAD_SIZE = 32
MACHINES = ("play-k66", "play-rt", "play-plus")


def hit_pad(x: int, y: int) -> int | None:
    dx = x - PAD_X
    dy = y - PAD_Y
    if (dx < 0 or dy < 0 or dx >= 20 * PAD_PITCH or dy >= 8 * PAD_PITCH
            or dx % PAD_PITCH >= PAD_SIZE or dy % PAD_PITCH >= PAD_SIZE):
        return None
    return (dy // PAD_PITCH) * 20 + dx // PAD_PITCH


def compose(screen: bytes, pressed_pad: int | None = None) -> bytes:
    if len(screen) != WIDTH * HEIGHT * 3:
        raise ValueError("expected a 320x240 RGB screen")
    pixels = bytearray(bytes((21, 24, 29)) * (PANEL_W * PANEL_H))

    def fill(x0: int, y0: int, x1: int, y1: int,
             color: tuple[int, int, int]) -> None:
        x0, y0 = max(0, x0), max(0, y0)
        x1, y1 = min(PANEL_W, x1), min(PANEL_H, y1)
        row = bytes(color) * (x1 - x0)
        for y in range(y0, y1):
            start = (y * PANEL_W + x0) * 3
            pixels[start:start + len(row)] = row

    def disc(cx: int, cy: int, radius: int,
             color: tuple[int, int, int]) -> None:
        for y in range(max(0, cy - radius), min(PANEL_H, cy + radius + 1)):
            span = int((radius * radius - (y - cy) ** 2) ** 0.5)
            fill(cx - span, y, cx + span + 1, y + 1, color)

    fill(8, 8, 352, 272, (48, 53, 61))
    fill(SCREEN_X - 2, SCREEN_Y - 2, SCREEN_X + WIDTH + 2,
         SCREEN_Y + HEIGHT + 2, (4, 6, 9))
    for y in range(HEIGHT):
        dst = ((SCREEN_Y + y) * PANEL_W + SCREEN_X) * 3
        src = y * WIDTH * 3
        pixels[dst:dst + WIDTH * 3] = screen[src:src + WIDTH * 3]

    for row in range(8):
        for col in range(20):
            pad = row * 20 + col
            x = PAD_X + col * PAD_PITCH
            y = PAD_Y + row * PAD_PITCH
            color = ((244, 145, 67) if pad == pressed_pad else
                     (58, 64, 73) if col < 16 else (72, 76, 83))
            fill(x, y, x + PAD_SIZE, y + PAD_SIZE, color)
            fill(x + 3, y + 3, x + PAD_SIZE - 3, y + PAD_SIZE - 3,
                 tuple(max(0, channel - 10) for channel in color))

    for key in range(5):
        x = 24 + key * 65
        fill(x, 288, x + 55, 320, (66, 72, 81))
        fill(x + 3, 291, x + 52, 317, (42, 47, 56))
    for key in range(6):
        x = 1092 + (key % 2) * 70
        y = 28 + (key // 2) * 82
        fill(x, y, x + 56, y + 56, (67, 72, 80))
        fill(x + 4, y + 4, x + 52, y + 52, (43, 48, 56))
    for knob in range(15):
        cx = 425 + (knob % 5) * 130
        cy = 365 + (knob // 5) * 78
        disc(cx, cy, 25, (78, 82, 89))
        disc(cx, cy, 20, (42, 45, 52))
        fill(cx - 2, cy - 18, cx + 2, cy - 5, (176, 181, 187))
    disc(177, 413, 48, (80, 86, 94))
    disc(177, 413, 40, (43, 48, 56))
    fill(174, 378, 180, 393, (178, 184, 189))
    return bytes(pixels)


def write_ppm(path: Path, pixels: bytes) -> None:
    temporary = path.with_suffix(path.suffix + ".tmp")
    temporary.write_bytes(f"P6\n{PANEL_W} {PANEL_H}\n255\n".encode() + pixels)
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
        self.ppm = args.out_dir / f"{args.machine}.panel.ppm"
        self.screen = bytes(WIDTH * HEIGHT * 3)
        self.pressed_pad = None
        self.held_keys: set[str] = set()
        self.frame_mtime = 0
        self.qmp_errors: list[str] = []
        self.closed = False
        self.root = tk.Tk()
        self.root.title(f"Polyend Play stock firmware — {args.machine}")
        self.canvas = tk.Canvas(self.root, width=PANEL_W, height=PANEL_H,
                                highlightthickness=0)
        self.canvas.pack()
        self.image = None
        self.image_item = self.canvas.create_image(0, 0, anchor="nw")
        self.canvas.create_text(20, 336, anchor="nw", fill="#d2d6dc",
                                text="Play panel · click pads · number keys 1–0")
        self.canvas.create_text(20, 353, anchor="nw", fill="#89919c",
                                text="Screen keys, knobs, and LEDs are pending")
        self.canvas.bind("<ButtonPress-1>", self.mouse_down)
        self.canvas.bind("<ButtonRelease-1>", self.mouse_up)
        self.root.bind("<KeyPress>", self.key_down)
        self.root.bind("<KeyRelease>", self.key_up)
        self.root.protocol("WM_DELETE_WINDOW", self.close)
        self.redraw()

        env = os.environ.copy()
        env["PLAY_EVE_SNAPSHOT"] = str(self.prefix)
        env["PLAY_EVE_SNAPSHOT_LATEST"] = "1"
        cmd = [str(args.qemu), "-M", args.machine, "-nographic", "-qmp",
               "stdio", "-serial", "none", "-kernel", str(args.firmware),
               "-drive", f"if=sd,format=raw,file={args.card},snapshot=on"]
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
        self.pressed_pad = hit_pad(event.x, event.y)
        self.pointer(event.x, event.y, True)
        self.redraw()

    def mouse_up(self, event) -> None:
        self.pointer(event.x, event.y, False)
        self.pressed_pad = None
        self.redraw()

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
        write_ppm(self.ppm, compose(self.screen, self.pressed_pad))
        self.image = self.tk.PhotoImage(file=str(self.ppm))
        self.canvas.itemconfigure(self.image_item, image=self.image)

    def poll(self) -> None:
        if self.proc.poll() is not None:
            self.root.title(f"Play emulator exited ({self.proc.returncode})")
            return
        try:
            mtime = self.snapshot.stat().st_mtime_ns
            if mtime != self.frame_mtime:
                ram_g, dl = load_snapshot(self.snapshot)
                self.screen = render(ram_g, dl)
                self.frame_mtime = mtime
                self.redraw()
        except FileNotFoundError:
            pass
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
        self.root.destroy()


def main() -> None:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--machine", choices=MACHINES, default="play-rt")
    parser.add_argument("--qemu", type=Path, default=Path(".qemu-src/build/qemu-system-arm"))
    parser.add_argument("--firmware", type=Path)
    parser.add_argument("--card", type=Path)
    parser.add_argument("--out-dir", type=Path, default=Path(".build/panel"))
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
    panel = Panel(args)
    try:
        panel.root.mainloop()
    finally:
        panel.close()


if __name__ == "__main__":
    main()
