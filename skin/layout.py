"""Measured Play faceplate coordinates from the supplied 2304x1692 line image.

The emulator draws at 2/3 of that image's size. Its 480x360 display outline
therefore contains an exact 320x240 screen: one skin pixel per EVE pixel.
"""

from __future__ import annotations

SOURCE_W = 2304
SOURCE_H = 1692
PANEL_W = 1536
PANEL_H = 1128
SCREEN_X = 183
SCREEN_Y = 107
SCREEN_W = 320
SCREEN_H = 240

# Outer black contours, measured with thresholded connected components.
DISPLAY_OUTLINE = (272, 158, 482, 367)
PAD_X = (127, 232, 336, 440, 544, 649, 753, 857, 961, 1065,
         1170, 1274, 1373, 1477, 1581, 1685, 1790, 1894, 1998, 2102)
PAD_Y = (758, 862, 966, 1071, 1178, 1282, 1386, 1490)
PAD_W = 84
PAD_H = 83
KNOB_X = (839, 1049, 1259, 1470, 1680)
KNOB_Y = (175, 370, 565)
KNOB_SIZE = 100
ENCODER = (118, 557, 116, 116)
LEFT_BUTTONS = ((110, 176, 132, 133), (110, 375, 132, 133))
SCREEN_BUTTONS = ((284, 548, 133, 133), (444, 548, 132, 133),
                  (603, 548, 132, 133))
RIGHT_BUTTONS = tuple((x, y, 133 if x == 1862 else 132, 133 if y == 548 else 132)
                      for y in (159, 354, 548) for x in (1862, 2071))
BUTTONS = LEFT_BUTTONS + SCREEN_BUTTONS + RIGHT_BUTTONS + (ENCODER,)
BUTTON_CHANNELS = (0, 3, 7, 8, 9, 1, 2, 4, 5, 11, 10, 6)
CHANNEL_BUTTONS = tuple(BUTTONS[BUTTON_CHANNELS.index(channel)]
                        for channel in range(12))


def scaled(value: int) -> int:
    return round(value * 2 / 3)


def scaled_box(box: tuple[int, int, int, int]) -> tuple[int, int, int, int]:
    x, y, w, h = box
    return scaled(x), scaled(y), scaled(w), scaled(h)


def hit_pad(x: int, y: int) -> int | None:
    sx, sy = x * 3 // 2, y * 3 // 2
    for row, py in enumerate(PAD_Y):
        if py <= sy < py + PAD_H:
            for col, px in enumerate(PAD_X):
                if px <= sx < px + PAD_W:
                    return row * 20 + col
    return None


def hit_button(x: int, y: int) -> int | None:
    sx, sy = x * 3 // 2, y * 3 // 2
    for index, (bx, by, bw, bh) in enumerate(BUTTONS):
        if bx <= sx < bx + bw and by <= sy < by + bh:
            return BUTTON_CHANNELS[index]
    return None


def hit_rotary(x: int, y: int) -> tuple[str, int, int] | None:
    """Return kind, index, direction: -1/1 for rotation, 0 for push."""
    sx, sy = x * 3 // 2, y * 3 // 2
    bx, by, bw, bh = ENCODER
    if bx <= sx < bx + bw and by <= sy < by + bh:
        offset = sx - (bx + bw // 2)
        return "main", 0, 0 if abs(offset) < 15 else (-1 if offset < 0 else 1)
    for row, ky in enumerate(KNOB_Y):
        if ky <= sy < ky + KNOB_SIZE:
            for col, kx in enumerate(KNOB_X):
                if kx <= sx < kx + KNOB_SIZE:
                    return "knob", row * 5 + col, -1 if sx < kx + KNOB_SIZE // 2 else 1
    return None
