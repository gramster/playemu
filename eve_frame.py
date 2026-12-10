#!/usr/bin/env python3
"""Render the observed FT81x startup bitmap from a Play QEMU snapshot."""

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
    frac = 4
    clear = (0, 0, 0)
    tint = (255, 255, 255)

    for word in dl:
        if word == 0:
            break
        if word >> 30 == 1:  # VERTEX2F
            if primitive != 1:
                continue
            x = ((word >> 15) & 0x7fff) >> frac
            y = (word & 0x7fff) >> frac
            bitmap = handles[handle]
            source = bitmap["source"]
            stride = bitmap["stride"]
            fmt = bitmap["fmt"]
            for by in range(bitmap["height"]):
                py = y + by
                if py < 0 or py >= HEIGHT:
                    continue
                for bx in range(bitmap["width"]):
                    px = x + bx
                    if px < 0 or px >= WIDTH:
                        continue
                    addr = source + by * stride + (bx if fmt == 3 else bx // 2)
                    if addr >= len(ram_g):
                        continue
                    if fmt == 3:  # L8
                        level = ram_g[addr]
                    elif fmt == 2:  # L4
                        byte = ram_g[addr]
                        level = ((byte >> 4) if bx % 2 == 0 else (byte & 15)) * 17
                    else:
                        continue
                    dst = (py * WIDTH + px) * 3
                    pixels[dst:dst + 3] = bytes(level * channel // 255 for channel in tint)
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
        elif op == 31:  # BEGIN
            primitive = word & 15
        elif op == 33:  # END
            primitive = 0
        elif op == 38 and word & 4:  # CLEAR color
            pixels[:] = bytes(clear) * (WIDTH * HEIGHT)
        elif op == 39:  # VERTEX_FORMAT
            frac = word & 7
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
