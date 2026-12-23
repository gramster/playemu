#!/usr/bin/env python3
"""Pack the Synth generator's RGB data for the QEMU faceplate."""
import re
import struct
import sys
import zlib
from pathlib import Path

root = Path(__file__).resolve().parent.parent
layout = (root / "qemu/synth-panel-layout.h").read_text()
width, height = (int(re.search(rf"^#define SYNTH_PANEL_{axis} (\d+)$", layout, re.M)[1])
                 for axis in ("W", "H"))
pixels = sys.stdin.buffer.read()
if len(pixels) != width * height * 3:
    raise SystemExit("unexpected Synth artwork dimensions")
(root / "skin/synth-faceplate.rgb.zlib").write_bytes(
    struct.pack("<8sII", b"PSKIN001", width, height) + zlib.compress(pixels, 9)
)
