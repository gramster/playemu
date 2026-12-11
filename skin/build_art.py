#!/usr/bin/env python3
"""Build the unbranded static faceplate from measured geometry and texture.

Requires OpenCV only when regenerating the artwork. The emulator reads the
result with Python's standard library and needs no image processing package.
"""

import argparse
import struct
import zlib
from pathlib import Path

import cv2
import numpy as np

from layout import (DISPLAY_OUTLINE, ENCODER, KNOB_SIZE, KNOB_X, KNOB_Y,
                    LEFT_BUTTONS, PAD_H, PAD_W, PAD_X, PAD_Y, PANEL_H,
                    PANEL_W, RIGHT_BUTTONS, SCREEN_BUTTONS, SCREEN_H,
                    SCREEN_W, SCREEN_X, SCREEN_Y, scaled, scaled_box)


ROOT = Path(__file__).resolve().parent


def bgr(rgb):
    return rgb[::-1]


def round_rect(img, box, radius, color, thickness=-1):
    x, y, w, h = box
    r = min(radius, w // 2, h // 2)
    c = bgr(color)
    if thickness < 0:
        cv2.rectangle(img, (x + r, y), (x + w - r - 1, y + h - 1), c, -1)
        cv2.rectangle(img, (x, y + r), (x + w - 1, y + h - r - 1), c, -1)
        for cx in (x + r, x + w - r - 1):
            for cy in (y + r, y + h - r - 1):
                cv2.circle(img, (cx, cy), r, c, -1, cv2.LINE_AA)
    else:
        cv2.line(img, (x + r, y), (x + w - r - 1, y), c, thickness, cv2.LINE_AA)
        cv2.line(img, (x + r, y + h - 1), (x + w - r - 1, y + h - 1), c, thickness, cv2.LINE_AA)
        cv2.line(img, (x, y + r), (x, y + h - r - 1), c, thickness, cv2.LINE_AA)
        cv2.line(img, (x + w - 1, y + r), (x + w - 1, y + h - r - 1), c, thickness, cv2.LINE_AA)
        for cx, cy, start, end in ((x + r, y + r, 180, 270),
                                   (x + w - r - 1, y + r, 270, 360),
                                   (x + w - r - 1, y + h - r - 1, 0, 90),
                                   (x + r, y + h - r - 1, 90, 180)):
            cv2.ellipse(img, (cx, cy), (r, r), 0, start, end, c,
                        thickness, cv2.LINE_AA)


def label(img, text, cx, y, scale=0.62, max_width=130):
    thickness = 2
    width = cv2.getTextSize(text, cv2.FONT_HERSHEY_SIMPLEX,
                            scale, thickness)[0][0]
    if width > max_width:
        scale *= max_width / width
        width = cv2.getTextSize(text, cv2.FONT_HERSHEY_SIMPLEX,
                                scale, thickness)[0][0]
    cv2.putText(img, text, (cx - width // 2, y), cv2.FONT_HERSHEY_SIMPLEX,
                scale, bgr((250, 250, 250)), thickness, cv2.LINE_AA)


def label_lines(img, lines, cx, y, scale=0.62, gap=17, max_width=130):
    for line in lines:
        label(img, line, cx, y, scale, max_width)
        y += gap


def button(img, source_box, accent=False):
    x, y, w, h = scaled_box(source_box)
    round_rect(img, (x + 2, y + 3, w, h), 7, (8, 11, 13))
    round_rect(img, (x, y, w, h), 7, (10, 13, 15))
    round_rect(img, (x + 3, y + 3, w - 6, h - 7), 5,
               (229, 146, 105) if accent else (42, 48, 51))
    cv2.line(img, (x + 7, y + 4), (x + w - 8, y + 4),
             bgr((241, 178, 138) if accent else (67, 73, 77)), 1, cv2.LINE_AA)


def build(texture_path: Path) -> np.ndarray:
    texture = cv2.imread(str(texture_path), cv2.IMREAD_COLOR)
    if texture is None:
        raise RuntimeError(f"cannot read {texture_path}")
    texture = cv2.resize(texture, (PANEL_W, PANEL_H), interpolation=cv2.INTER_LINEAR)
    img = np.full((PANEL_H, PANEL_W, 3), 245, dtype=np.uint8)
    mask = np.zeros((PANEL_H, PANEL_W), dtype=np.uint8)
    round_rect(mask, (16, 10, PANEL_W - 32, PANEL_H - 20), 27, (255, 255, 255))
    img[mask != 0] = texture[mask != 0]
    round_rect(img, (16, 10, PANEL_W - 32, PANEL_H - 20), 27, (11, 14, 16), 3)

    dx, dy, dw, dh = scaled_box(DISPLAY_OUTLINE)
    round_rect(img, (dx, dy, dw, dh), 5, (5, 7, 9))
    cv2.rectangle(img, (SCREEN_X - 1, SCREEN_Y - 1),
                  (SCREEN_X + SCREEN_W, SCREEN_Y + SCREEN_H),
                  bgr((46, 53, 54)), 1)

    for box in (*LEFT_BUTTONS, *SCREEN_BUTTONS, *RIGHT_BUTTONS):
        button(img, box, accent=(box == SCREEN_BUTTONS[1]))
    right_labels = (("Fill", "Delete"), ("Patterns", "Audio/MIDI"),
                    ("Save", "Reset"), ("Copy", "Paste"),
                    ("View", "Master FX"), ("Shift",))
    for box, lines in zip(RIGHT_BUTTONS, right_labels):
        x, y, w, h = scaled_box(box)
        label_lines(img, lines, x + w // 2, y + h + 15)

    ex, ey, ew, eh = scaled_box(ENCODER)
    ec = (ex + ew // 2, ey + eh // 2)
    cv2.circle(img, (ec[0] + 2, ec[1] + 3), ew // 2, bgr((8, 10, 12)), -1, cv2.LINE_AA)
    cv2.circle(img, ec, ew // 2 - 3, bgr((37, 42, 44)), -1, cv2.LINE_AA)
    cv2.circle(img, ec, ew // 2 - 8, bgr((47, 53, 55)), 2, cv2.LINE_AA)

    names = ((("Master Volume", "Limiter"), ("Note", "Microtune"),
              ("Sample", "Folder"), ("Reverb Send", "Delay Send"),
              ("Chance", "Action")),
             (("Tempo", "Swing"), ("Volume", "Panning"),
              ("Sample Start", "Sample End"), ("Overdrive", "Bit Depth"),
              ("Randomize", "Randomize Type")),
             (("Track Length", "Play Mode"), ("Filter Cutoff", "Resonance"),
              ("Sample Attack", "Sample Decay"),
              ("Repeat Type", "Repeat Grid"), ("Move", "Micromove")))
    for row, sy in enumerate(KNOB_Y):
        for col, sx in enumerate(KNOB_X):
            x, y = scaled(sx), scaled(sy)
            r = scaled(KNOB_SIZE) // 2
            cx, cy = x + r, y + r
            cv2.circle(img, (cx + 2, cy + 3), r, bgr((8, 10, 12)), -1, cv2.LINE_AA)
            cv2.circle(img, (cx, cy), r - 2, bgr((30, 35, 38)), -1, cv2.LINE_AA)
            cv2.circle(img, (cx, cy), r - 7, bgr((47, 53, 55)), 2, cv2.LINE_AA)
            # A fixed diameter marks the two click halves without implying
            # that the knob's value or physical angle is being tracked.
            cv2.line(img, (cx, cy - r + 9), (cx, cy + r - 9),
                     bgr((121, 130, 132)), 2, cv2.LINE_AA)
            label_lines(img, names[row][col], cx, y + 83)

    for row, py in enumerate(PAD_Y):
        for col, px in enumerate(PAD_X):
            x, y = scaled(px), scaled(py)
            w, h = scaled(PAD_W), scaled(PAD_H)
            round_rect(img, (x, y, w, h), 4, (8, 11, 13))
            round_rect(img, (x + 2, y + 2, w - 4, h - 4), 3, (220, 230, 236))
            cv2.line(img, (x + 5, y + 4), (x + w - 6, y + 4),
                     bgr((248, 250, 251)), 1, cv2.LINE_AA)
    for col in (4, 8, 12, 16):
        sx = scaled((PAD_X[col - 1] + PAD_W + PAD_X[col]) // 2)
        cv2.line(img, (sx, scaled(PAD_Y[0]) - 2),
                 (sx, scaled(PAD_Y[-1] + PAD_H) + 2), bgr((198, 208, 211)), 1)
    bottom_labels = (("Mute", "16"), ("Solo", "32"),
                     ("Variation", "48"), ("Select", "64"))
    for col, lines in enumerate(bottom_labels, 16):
        cx = scaled(PAD_X[col]) + scaled(PAD_W) // 2
        label_lines(img, lines, cx, scaled(PAD_Y[-1] + PAD_H) + 16,
                    scale=0.56, gap=16, max_width=55)
    return img


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--texture", type=Path, default=ROOT / "charcoal_texture.png")
    parser.add_argument("--output", type=Path, default=ROOT / "faceplate.rgb.zlib")
    parser.add_argument("--preview", type=Path,
                        default=ROOT.parent / ".build/panel/faceplate-static.png")
    args = parser.parse_args()
    img = build(args.texture)
    rgb = cv2.cvtColor(img, cv2.COLOR_BGR2RGB).tobytes()
    args.output.write_bytes(b"PSKIN001" + struct.pack("<II", PANEL_W, PANEL_H)
                            + zlib.compress(rgb, level=9))
    args.preview.parent.mkdir(parents=True, exist_ok=True)
    cv2.imwrite(str(args.preview), img)
    print(f"wrote {args.output} ({PANEL_W}x{PANEL_H})")


if __name__ == "__main__":
    main()
