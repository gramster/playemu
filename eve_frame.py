#!/usr/bin/env python3
"""Render supported FT81x display-list graphics from a Play QEMU snapshot."""

import argparse
import struct
from pathlib import Path


WIDTH = 320
HEIGHT = 240
RAM_G_BYTES = 1024 * 1024
RAM_DL_BYTES = 8 * 1024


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


def render(ram_g: bytes, dl: list[int]) -> bytes:
    pixels = bytearray(WIDTH * HEIGHT * 3)
    handles = [dict(source=0, fmt=0, stride=0, height=0, width=0) for _ in range(32)]
    handle = 0
    primitive = 0
    previous = None
    frac = 4
    line_width = 1
    scissor = (0, 0, WIDTH, HEIGHT)
    clear = (0, 0, 0)
    tint = (255, 255, 255)
    opacity = 255
    context = []

    def plot(x: int, y: int) -> None:
        sx, sy, sw, sh = scissor
        if 0 <= x < WIDTH and 0 <= y < HEIGHT and sx <= x < sx + sw and sy <= y < sy + sh:
            dst = (y * WIDTH + x) * 3
            for channel in range(3):
                old = pixels[dst + channel]
                pixels[dst + channel] = (tint[channel] * opacity +
                                         old * (255 - opacity)) // 255

    def shape_vertex(x: int, y: int) -> None:
        nonlocal previous
        if previous is not None:
            ax, ay = previous
            if primitive == 9:  # RECTS
                grow = max(0, line_width - 1)
                for py in range(min(ay, y) - grow, max(ay, y) + grow + 1):
                    for px in range(min(ax, x) - grow, max(ax, x) + grow + 1):
                        plot(px, py)
                previous = None
                return
            if primitive in (3, 4):  # LINES, LINE_STRIP
                dx, dy = abs(x - ax), -abs(y - ay)
                sx = 1 if ax < x else -1
                sy = 1 if ay < y else -1
                err = dx + dy
                while True:
                    for oy in range(line_width):
                        for ox in range(line_width):
                            plot(ax + ox, ay + oy)
                    if ax == x and ay == y:
                        break
                    twice = 2 * err
                    if twice >= dy:
                        err += dy
                        ax += sx
                    if twice <= dx:
                        err += dx
                        ay += sy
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
                addr = source + by * stride + (bx if fmt == 3 else bx // 2 if fmt == 2 else bx // 8)
                if addr >= len(ram_g) or addr < 0:
                    continue
                if fmt == 3:  # L8
                    alpha = ram_g[addr]
                elif fmt == 2:  # L4
                    byte = ram_g[addr]
                    alpha = ((byte >> 4) if bx % 2 == 0 else (byte & 15)) * 17
                elif fmt == 1:  # L1
                    alpha = 255 if ram_g[addr] & (128 >> (bx & 7)) else 0
                else:
                    continue
                coverage = alpha * opacity // 255
                if not coverage:
                    continue
                dst = (py * WIDTH + px) * 3
                for channel in range(3):
                    old = pixels[dst + channel]
                    pixels[dst + channel] = (tint[channel] * coverage +
                                             old * (255 - coverage)) // 255

    for word in dl:
        if word == 0:
            break
        if word >> 30 == 1:  # VERTEX2F
            x = ((word >> 15) & 0x7fff) >> frac
            y = (word & 0x7fff) >> frac
            if primitive == 1:
                bitmap_at(x, y)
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
        elif op == 16:  # COLOR_A
            opacity = word & 255
        elif op == 31:  # BEGIN
            primitive = word & 15
            previous = None
        elif op == 33:  # END
            primitive = 0
            previous = None
        elif op == 14:  # LINE_WIDTH, in sixteenths of a pixel
            line_width = max(1, (word & 4095) // 16)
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
                            scissor, clear, tint, opacity))
        elif op == 35 and context:  # RESTORE_CONTEXT
            (handle, primitive, previous, frac, line_width,
             scissor, clear, tint, opacity) = context.pop()
    return bytes(pixels)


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
