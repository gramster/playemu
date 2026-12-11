#!/usr/bin/env python3
"""Render supported FT81x display-list graphics from a Play QEMU snapshot.

Rounded primitive coverage is adapted from FreePlay's MIT-licensed EVE
renderer; see third_party/FreePlay-LICENSE.
"""

from __future__ import annotations

import argparse
import math
import struct
from pathlib import Path


WIDTH = 320
HEIGHT = 240
RAM_G_BYTES = 1024 * 1024
RAM_DL_BYTES = 8 * 1024


def signed15(value: int) -> int:
    value &= 0x7fff
    return value - 0x8000 if value & 0x4000 else value


def load_snapshot(path: Path) -> tuple[bytes, list[int]]:
    data = path.read_bytes()
    if len(data) != 12 + RAM_G_BYTES + RAM_DL_BYTES or data[:8] != b"PEVE0001":
        raise ValueError("invalid Play EVE snapshot")
    dl_bytes = int.from_bytes(data[8:12], "little")
    if dl_bytes > RAM_DL_BYTES or dl_bytes % 4:
        raise ValueError("invalid display-list length")
    ram_g = data[12:12 + RAM_G_BYTES]
    dl = data[12 + RAM_G_BYTES:12 + RAM_G_BYTES + dl_bytes]
    return ram_g, list(struct.unpack(f"<{dl_bytes // 4}I", dl))


def render(ram_g: bytes, dl: list[int],
           handles: list[dict] | None = None) -> bytes:
    pixels = bytearray(WIDTH * HEIGHT * 3)
    if handles is None:
        handles = [dict(source=0, fmt=0, stride=0, height=0, width=0)
                   for _ in range(32)]
    handle = 0
    primitive = 0
    previous = None
    frac = 4
    line_width = 16
    scissor = (0, 0, WIDTH, HEIGHT)
    clear = (0, 0, 0)
    tint = (255, 255, 255)
    opacity = 255
    blend = (2, 4)  # SRC_ALPHA, ONE_MINUS_SRC_ALPHA
    matrix = [256, 0, 0, 0, 256, 0]  # bitmap transform, signed 8.8
    context = []

    def plot(x: int, y: int, coverage: float = 1.0) -> None:
        sx, sy, sw, sh = scissor
        if 0 <= x < WIDTH and 0 <= y < HEIGHT and sx <= x < sx + sw and sy <= y < sy + sh:
            dst = (y * WIDTH + x) * 3
            alpha = min(1.0, max(0.0, opacity * coverage / 255))
            destination = 0.0 if blend == (2, 0) else 1 - alpha
            for channel in range(3):
                old = pixels[dst + channel]
                pixels[dst + channel] = int(tint[channel] * alpha +
                                            old * destination)

    def shape_vertex(x: float, y: float) -> None:
        nonlocal previous
        if previous is not None:
            ax, ay = previous
            if primitive == 9:  # RECTS
                radius = max(line_width / 16, 1)
                x0, x1 = sorted((ax, x))
                y0, y1 = sorted((ay, y))
                rx0, ry0 = x0 - radius + 1, y0 - radius + 1
                rx1, ry1 = x1 + radius - 1, y1 + radius - 1
                for py in range(max(0, math.floor(ry0 - 1)),
                                min(HEIGHT, math.ceil(ry1 + 1) + 1)):
                    for px in range(max(0, math.floor(rx0 - 1)),
                                    min(WIDTH, math.ceil(rx1 + 1) + 1)):
                        X, Y = px + .5, py + .5
                        qx = max(rx0 + radius - X, X - (rx1 - radius), 0)
                        qy = max(ry0 + radius - Y, Y - (ry1 - radius), 0)
                        if qx > 0 and qy > 0:
                            coverage = .5 + radius - math.hypot(qx, qy)
                        else:
                            coverage = min(X - rx0, rx1 - X, Y - ry0, ry1 - Y) + .5
                        if coverage > 0:
                            plot(px, py, min(1, coverage))
                previous = None
                return
            if primitive in (3, 4):  # LINES, LINE_STRIP
                half_width = line_width / 16
                dx, dy = x - ax, y - ay
                length2 = dx * dx + dy * dy or 1e-9
                for py in range(max(0, math.floor(min(ay, y) - half_width - 1)),
                                min(HEIGHT, math.ceil(max(ay, y) + half_width + 1) + 1)):
                    for px in range(max(0, math.floor(min(ax, x) - half_width - 1)),
                                    min(WIDTH, math.ceil(max(ax, x) + half_width + 1) + 1)):
                        X, Y = px + .5, py + .5
                        t = max(0, min(1, ((X - ax) * dx + (Y - ay) * dy) / length2))
                        coverage = half_width + .5 - math.hypot(X - ax - t * dx, Y - ay - t * dy)
                        if coverage > 0:
                            plot(px, py, min(1, coverage))
                if primitive == 3:
                    previous = None
                    return
        previous = (x, y)

    def bitmap_at(x: int, y: int, cell: int = 0) -> None:
        bitmap = handles[handle]
        stride = bitmap["stride"]
        height = bitmap["height"]
        source = bitmap["source"] + cell * stride * height
        fmt = bitmap["fmt"]
        sx, sy, sw, sh = scissor
        for by in range(height):
            py = y + by
            if py < 0 or py >= HEIGHT or py < sy or py >= sy + sh:
                continue
            for bx in range(bitmap["width"]):
                px = x + bx
                if px < 0 or px >= WIDTH or px < sx or px >= sx + sw:
                    continue
                u = math.trunc((matrix[0] * bx + matrix[1] * by + matrix[2]) / 256)
                v = math.trunc((matrix[3] * bx + matrix[4] * by + matrix[5]) / 256)
                row_width = stride * (1 if fmt == 3 else 2 if fmt == 2 else 8)
                if u < 0 or v < 0 or u >= row_width or v >= height:
                    continue
                addr = source + v * stride + (u if fmt == 3 else u // 2 if fmt == 2 else u // 8)
                if addr >= len(ram_g) or addr < 0:
                    continue
                if fmt == 3:  # L8
                    alpha = ram_g[addr]
                elif fmt == 2:  # L4
                    byte = ram_g[addr]
                    alpha = ((byte >> 4) if u % 2 == 0 else (byte & 15)) * 17
                elif fmt == 1:  # L1
                    alpha = 255 if ram_g[addr] & (128 >> (u & 7)) else 0
                else:
                    continue
                if alpha:
                    plot(px, py, alpha / 255)

    for word in dl:
        # DISPLAY terminates the list; FT81x ignores its argument bits.
        if word >> 24 == 0:
            break
        if word >> 30 == 1:  # VERTEX2F
            x = signed15(word >> 15) / (1 << frac)
            y = signed15(word) / (1 << frac)
            if primitive == 1:
                bitmap_at(round(x), round(y))
            else:
                shape_vertex(x, y)
            continue
        if word >> 30 == 2:  # VERTEX2II
            if primitive == 1:
                handle = (word >> 7) & 31
                bitmap_at((word >> 21) & 511, (word >> 12) & 511, word & 127)
            continue
        op = word >> 24
        if op == 1:  # BITMAP_SOURCE
            handles[handle]["source"] = word & 0x3fffff
        elif op == 2:  # CLEAR_COLOR_RGB
            clear = ((word >> 16) & 255, (word >> 8) & 255, word & 255)
        elif op == 4:  # COLOR_RGB
            tint = ((word >> 16) & 255, (word >> 8) & 255, word & 255)
        elif op == 5:  # BITMAP_HANDLE
            handle = word & 31
        elif op == 7:  # BITMAP_LAYOUT
            handles[handle]["fmt"] = (word >> 19) & 31
            handles[handle]["stride"] = (word >> 9) & 1023
            handles[handle]["height"] = word & 511
        elif op == 8:  # BITMAP_SIZE
            handles[handle]["width"] = (word >> 9) & 511
        elif op == 11:  # BLEND_FUNC
            blend = ((word >> 3) & 7, word & 7)
        elif op == 16:  # COLOR_A
            opacity = word & 255
        elif op in (21, 22, 24, 25):  # BITMAP_TRANSFORM_A/B/D/E
            value = word & 0x1ffff
            matrix[{21: 0, 22: 1, 24: 3, 25: 4}[op]] = \
                value - (0x20000 if value & 0x10000 else 0)
        elif op in (23, 26):  # BITMAP_TRANSFORM_C/F
            value = word & 0xffffff
            matrix[2 if op == 23 else 5] = value - (0x1000000 if value & 0x800000 else 0)
        elif op == 31:  # BEGIN
            primitive = word & 15
            previous = None
        elif op == 33:  # END
            primitive = 0
            previous = None
        elif op == 14:  # LINE_WIDTH, in sixteenths of a pixel
            line_width = word & 4095
        elif op == 27:  # SCISSOR_XY
            scissor = ((word >> 11) & 2047, word & 2047, scissor[2], scissor[3])
        elif op == 28:  # SCISSOR_SIZE
            scissor = (scissor[0], scissor[1], (word >> 12) & 4095, word & 4095)
        elif op == 38 and word & 4:  # CLEAR color
            sx, sy, sw, sh = scissor
            for py in range(max(0, sy), min(HEIGHT, sy + sh)):
                for px in range(max(0, sx), min(WIDTH, sx + sw)):
                    dst = (py * WIDTH + px) * 3
                    pixels[dst:dst + 3] = bytes(clear)
        elif op == 39:  # VERTEX_FORMAT
            frac = word & 7
        elif op == 34:  # SAVE_CONTEXT
            context.append((handle, primitive, previous, frac, line_width,
                            scissor, clear, tint, opacity, blend, matrix.copy()))
        elif op == 35 and context:  # RESTORE_CONTEXT
            (handle, primitive, previous, frac, line_width,
             scissor, clear, tint, opacity, blend, matrix) = context.pop()
    return bytes(pixels)


class EveRenderer:
    """Keep FT81x bitmap handle registers across consecutive display lists."""

    def __init__(self) -> None:
        self.handles = [dict(source=0, fmt=0, stride=0, height=0, width=0)
                        for _ in range(32)]

    def render(self, ram_g: bytes, dl: list[int]) -> bytes:
        return render(ram_g, dl, self.handles)


def main() -> None:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("snapshot", type=Path)
    parser.add_argument("output", type=Path)
    args = parser.parse_args()
    ram_g, dl = load_snapshot(args.snapshot)
    pixels = render(ram_g, dl)
    args.output.write_bytes(f"P6\n{WIDTH} {HEIGHT}\n255\n".encode() + pixels)
    print(f"Rendered {len(dl)} EVE words to {args.output}")


if __name__ == "__main__":
    main()
