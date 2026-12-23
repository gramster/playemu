/* Native Play faceplate. EVE raster coverage follows the MIT-licensed
 * FreePlay renderer and the former Python panel; see third_party/FreePlay-LICENSE.
 * Copyright (c) 2026 play-ce contributors
 * SPDX-License-Identifier: GPL-2.0-or-later
 */
#include "qemu/osdep.h"
#include "qapi/error.h"
#include "ui/console.h"
#include "ui/vgafont.h"
#include "qemu/error-report.h"
#include "qemu/main-loop.h"
#include "qemu/timer.h"
#include "qemu/units.h"
#include "play_skin.h"
#include "synth-panel-layout.h"
#include <math.h>
#include <zlib.h>

#define SKIN_W 1536
#define SKIN_H 1128
#define CROP_TOP 0
#define VIEW_H SKIN_H
#define EVE_W 320
#define EVE_H 240
#define EVE_DISPLAY_SCALE 2
#define SCREEN_X 183
#define SCREEN_Y 107

typedef struct PlayBitmap {
    unsigned source, fmt, stride, height, width;
} PlayBitmap;

typedef struct PlayEveContext {
    unsigned handle, primitive, frac, line_width;
    int32_t matrix[6];
    int sx, sy, sw, sh;
    uint8_t clear[3], tint[3], opacity, blend_src, blend_dst;
} PlayEveContext;

struct PlaySkin {
    QemuConsole *con;
    const char *model_label;
    uint8_t *background;
    uint32_t *background_argb;
    uint8_t *ram_g;
    uint32_t dl[2048];
    unsigned dl_words;
    PlayBitmap handles[32];
    uint8_t screen[EVE_W * EVE_H * 3];
    uint8_t display_lut[256];
    uint8_t leds[322 * 3];
    bool pad_active[160];
    bool button_active[12];
    QEMUTimer *rotary_timer;
    QEMUBH *repaint_bh;
    int rotary_knob;
    int rotary_direction;
    bool rotary_active;
    bool rotary_held;
    bool synth;
    bool dirty;
    bool eve_dirty;
};

static inline uint32_t play_skin_word(const uint8_t *p)
{
    return p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) |
           ((uint32_t)p[3] << 24);
}

static inline int play_skin_signed15(unsigned v)
{
    v &= 0x7fff;
    return v & 0x4000 ? (int)v - 0x8000 : (int)v;
}

static void play_skin_plot(PlaySkin *s, const PlayEveContext *c,
                           int x, int y, double coverage)
{
    if ((unsigned)x >= EVE_W || (unsigned)y >= EVE_H ||
        x < c->sx || y < c->sy || x >= c->sx + c->sw ||
        y >= c->sy + c->sh) {
        return;
    }
    uint8_t *dst = &s->screen[(y * EVE_W + x) * 3];
    double alpha = MIN(1., MAX(0., c->opacity * coverage / 255.));
    double remain = c->blend_src == 2 && c->blend_dst == 0 ? 0 : 1 - alpha;
    for (int i = 0; i < 3; i++) {
        dst[i] = MIN(255, (int)(c->tint[i] * alpha + dst[i] * remain));
    }
}

static void play_skin_bitmap(PlaySkin *s, const PlayEveContext *c,
                             int x, int y, unsigned cell)
{
    const PlayBitmap *b = &s->handles[c->handle];
    if (b->source == PLAY_ROM_FONT_SOURCE && c->handle >= 16u) {
        unsigned width = play_rom_font_width(c->handle);
        unsigned height = play_rom_font_height(c->handle);
        for (unsigned by = 0; by < height; ++by) {
            uint8_t bits = vgafont16[(cell & 127u) * 16u + by * 16u / height];
            for (unsigned bx = 0; bx < width; ++bx) {
                if (bits & (0x80u >> (bx * 8u / width))) {
                    play_skin_plot(s, c, x + bx, y + by, 1.0);
                }
            }
        }
        return;
    }
    uint64_t base = (uint64_t)b->source + (uint64_t)cell * b->stride * b->height;
    bool transformed = c->matrix[0] != 256 || c->matrix[1] ||
                       c->matrix[2] || c->matrix[3] ||
                       c->matrix[4] != 256 || c->matrix[5];
    for (unsigned by = 0; by < b->height; by++) {
        int py = y + by;
        if ((unsigned)py >= EVE_H || py < c->sy || py >= c->sy + c->sh) {
            continue;
        }
        for (unsigned bx = 0; bx < b->width; bx++) {
            int px = x + bx;
            if ((unsigned)px >= EVE_W || px < c->sx || px >= c->sx + c->sw) {
                continue;
            }
            int sx = bx, sy = by;
            if (transformed) {
                sx = (c->matrix[0] * (int)bx + c->matrix[1] * (int)by +
                      c->matrix[2]) / 256;
                sy = (c->matrix[3] * (int)bx + c->matrix[4] * (int)by +
                      c->matrix[5]) / 256;
            }
            unsigned pixels_per_row = b->fmt == 3 ? b->stride :
                                      b->fmt == 2 ? b->stride * 2 :
                                      b->stride * 8;
            if (sx < 0 || sy < 0 || (unsigned)sx >= pixels_per_row ||
                (unsigned)sy >= b->height) {
                continue;
            }
            unsigned bit = b->fmt == 3 ? sx : b->fmt == 2 ? sx / 2 : sx / 8;
            uint64_t addr = base + (uint64_t)sy * b->stride + bit;
            if (addr >= 1 * MiB) {
                continue;
            }
            unsigned alpha;
            if (b->fmt == 3) {
                alpha = s->ram_g[addr];
            } else if (b->fmt == 2) {
                alpha = (sx & 1 ? s->ram_g[addr] & 15 : s->ram_g[addr] >> 4) * 17;
            } else if (b->fmt == 1) {
                alpha = s->ram_g[addr] & (128 >> (sx & 7)) ? 255 : 0;
            } else {
                continue;
            }
            if (alpha) {
                play_skin_plot(s, c, px, py, alpha / 255.);
            }
        }
    }
}

static void play_skin_shape(PlaySkin *s, const PlayEveContext *c,
                            double ax, double ay, double x, double y)
{
    double radius = MAX(c->line_width / 16., 1.);
    int x0 = MAX(0, floor(MIN(ax, x) - radius - 2));
    int x1 = MIN(EVE_W, ceil(MAX(ax, x) + radius + 2));
    int y0 = MAX(0, floor(MIN(ay, y) - radius - 2));
    int y1 = MIN(EVE_H, ceil(MAX(ay, y) + radius + 2));
    double dx = x - ax, dy = y - ay;
    double length2 = dx * dx + dy * dy;

    if (c->primitive == 9) {
        double rx0 = MIN(ax, x) - radius + 1;
        double rx1 = MAX(ax, x) + radius - 1;
        double ry0 = MIN(ay, y) - radius + 1;
        double ry1 = MAX(ay, y) + radius - 1;
        for (int py = y0; py < y1; py++) {
            for (int px = x0; px < x1; px++) {
                double xx = px + .5, yy = py + .5;
                double qx = MAX(0., MAX(rx0 + radius - xx, xx - (rx1 - radius)));
                double qy = MAX(0., MAX(ry0 + radius - yy, yy - (ry1 - radius)));
                double coverage = qx > 0 && qy > 0 ? .5 + radius - hypot(qx, qy) :
                    MIN(MIN(xx - rx0, rx1 - xx), MIN(yy - ry0, ry1 - yy)) + .5;
                if (coverage > 0) {
                    play_skin_plot(s, c, px, py, MIN(1., coverage));
                }
            }
        }
    } else if (c->primitive == 3 || c->primitive == 4) {
        for (int py = y0; py < y1; py++) {
            for (int px = x0; px < x1; px++) {
                double xx = px + .5, yy = py + .5;
                double t = length2 ? MAX(0., MIN(1.,
                    ((xx - ax) * dx + (yy - ay) * dy) / length2)) : 0;
                double coverage = radius + .5 - hypot(xx - ax - t * dx,
                                                       yy - ay - t * dy);
                if (coverage > 0) {
                    play_skin_plot(s, c, px, py, MIN(1., coverage));
                }
            }
        }
    }
}

static void play_skin_render_eve(PlaySkin *s)
{
    PlayEveContext c = {
        .frac = 4, .line_width = 16, .sw = EVE_W, .sh = EVE_H,
        .tint = {255, 255, 255}, .opacity = 255,
        .blend_src = 2, .blend_dst = 4,
        .matrix = {256, 0, 0, 0, 256, 0},
    };
    PlayEveContext stack[16];
    unsigned depth = 0;
    double previous_x = 0, previous_y = 0;
    bool has_previous = false;

    memset(s->screen, 0, sizeof(s->screen));
    for (unsigned i = 0; i < s->dl_words; i++) {
        uint32_t word = s->dl[i];
        unsigned op = word >> 24;
        if (op == 0) {
            break;
        }
        if (word >> 30 == 1) {
            double x = play_skin_signed15(word >> 15) / (double)(1 << c.frac);
            double y = play_skin_signed15(word) / (double)(1 << c.frac);
            if (c.primitive == 1) {
                play_skin_bitmap(s, &c, round(x), round(y), 0);
            } else {
                if (has_previous) {
                    play_skin_shape(s, &c, previous_x, previous_y, x, y);
                }
                has_previous = (c.primitive == 4) ||
                               (!has_previous && c.primitive != 0);
                previous_x = x;
                previous_y = y;
            }
            continue;
        }
        if (word >> 30 == 2) {
            if (c.primitive == 1) {
                c.handle = (word >> 7) & 31;
                play_skin_bitmap(s, &c, (word >> 21) & 511,
                                 (word >> 12) & 511, word & 127);
            }
            continue;
        }
        PlayBitmap *b = &s->handles[c.handle];
        switch (op) {
        case 1: b->source = word & 0x3fffff; break;
        case 2:
            c.clear[0] = word >> 16; c.clear[1] = word >> 8; c.clear[2] = word;
            break;
        case 4:
            c.tint[0] = word >> 16; c.tint[1] = word >> 8; c.tint[2] = word;
            break;
        case 5: c.handle = word & 31; break;
        case 7:
            b->fmt = (word >> 19) & 31;
            b->stride = (word >> 9) & 1023;
            b->height = word & 511;
            break;
        case 8: b->width = (word >> 9) & 511; break;
        case 11: c.blend_src = (word >> 3) & 7; c.blend_dst = word & 7; break;
        case 14: c.line_width = word & 4095; break;
        case 16: c.opacity = word; break;
        case 21: c.matrix[0] = (int32_t)(word << 15) >> 15; break;
        case 22: c.matrix[1] = (int32_t)(word << 15) >> 15; break;
        case 23: c.matrix[2] = (int32_t)(word << 8) >> 8; break;
        case 24: c.matrix[3] = (int32_t)(word << 15) >> 15; break;
        case 25: c.matrix[4] = (int32_t)(word << 15) >> 15; break;
        case 26: c.matrix[5] = (int32_t)(word << 8) >> 8; break;
        case 27: c.sx = (word >> 11) & 2047; c.sy = word & 2047; break;
        case 28: c.sw = (word >> 12) & 4095; c.sh = word & 4095; break;
        case 31: c.primitive = word & 15; has_previous = false; break;
        case 33: c.primitive = 0; has_previous = false; break;
        case 34: if (depth < ARRAY_SIZE(stack)) stack[depth++] = c; break;
        case 35: if (depth) { c = stack[--depth]; has_previous = false; } break;
        case 38:
            if (word & 4) {
                for (int y = MAX(0, c.sy); y < MIN(EVE_H, c.sy + c.sh); y++) {
                    for (int x = MAX(0, c.sx); x < MIN(EVE_W, c.sx + c.sw); x++) {
                        memcpy(&s->screen[(y * EVE_W + x) * 3], c.clear, 3);
                    }
                }
            }
            break;
        case 39: c.frac = word & 7; break;
        default: break;
        }
    }
    s->eve_dirty = false;
}

static const uint16_t pad_x[20] = {
    127, 232, 336, 440, 544, 649, 753, 857, 961, 1065,
    1170, 1274, 1373, 1477, 1581, 1685, 1790, 1894, 1998, 2102,
};
static const uint16_t pad_y[8] = {758, 862, 966, 1071, 1178, 1282, 1386, 1490};
static const uint16_t knob_x[5] = {839, 1049, 1259, 1470, 1680};
static const uint16_t knob_y[3] = {175, 370, 565};
static const struct { uint16_t x, y, w, h; } buttons[12] = {
    {110, 176, 132, 133}, {1862, 159, 133, 132},
    {2071, 159, 132, 132}, {110, 375, 132, 133},
    {1862, 354, 133, 132}, {2071, 354, 132, 132},
    {118, 557, 116, 116}, {284, 548, 133, 133},
    {444, 548, 132, 133}, {603, 548, 132, 133},
    {2071, 548, 132, 133}, {1862, 548, 133, 133},
};

static inline int scaled(int value)
{
    return (value * 2 + 1) / 3;
}

static void play_skin_rect(uint32_t *dst, int stride, int x, int y, int w, int h,
                            uint8_t r, uint8_t g, uint8_t b)
{
    for (int py = MAX(y, CROP_TOP); py < MIN(y + h, CROP_TOP + VIEW_H); py++) {
        for (int px = MAX(x, 0); px < MIN(x + w, SKIN_W); px++) {
            dst[(py - CROP_TOP) * stride + px] = 0xff000000u | r << 16 | g << 8 | b;
        }
    }
}

static void play_skin_model_label(uint32_t *dst, int stride, const char *label)
{
    const int x = 40, y = 1077;
    size_t chars = strlen(label);
    int width = 16 * chars + 16;
    play_skin_rect(dst, stride, x, y, width, 38, 14, 18, 21);
    play_skin_rect(dst, stride, x, y, width, 2, 105, 116, 120);
    for (size_t i = 0; i < chars; i++) {
        unsigned char ch = (unsigned char)label[i] & 127u;
        for (int row = 0; row < 16; row++) {
            uint8_t bits = vgafont16[ch * 16u + row];
            for (int col = 0; col < 8; col++) {
                if (bits & (0x80u >> col)) {
                    play_skin_rect(dst, stride, x + 8 + i * 16 + col * 2,
                                   y + 4 + row * 2, 2, 2, 232, 236, 237);
                }
            }
        }
    }
}

static void play_skin_rotary_highlight(PlaySkin *s, uint32_t *dst, int stride)
{
    if (!s->rotary_active) return;
    int cx, cy, radius, center_gap;
    if (s->rotary_knob < 0) {
        cx = scaled(118 + 58);
        cy = scaled(557 + 58);
        radius = scaled(116) / 2 - 5;
        center_gap = scaled(15);
    } else {
        int knob = s->rotary_knob;
        cx = scaled(knob_x[knob % 5] + 50);
        cy = scaled(knob_y[knob / 5] + 50);
        radius = scaled(100) / 2 - 5;
        center_gap = 1;
    }
    for (int y = cy - radius; y <= cy + radius; y++) {
        if (y < CROP_TOP || y >= CROP_TOP + VIEW_H) continue;
        for (int x = cx - radius; x <= cx + radius; x++) {
            int dx = x - cx, dy = y - cy;
            if (x < 0 || x >= SKIN_W || dx * dx + dy * dy > radius * radius ||
                (s->rotary_direction < 0 ? dx >= -center_gap : dx <= center_gap)) {
                continue;
            }
            uint32_t old = dst[(y - CROP_TOP) * stride + x];
            unsigned r = ((((old >> 16) & 255u) * 2u) + 232u * 3u) / 5u;
            unsigned g = ((((old >> 8) & 255u) * 2u) + 134u * 3u) / 5u;
            unsigned b = (((old & 255u) * 2u) + 69u * 3u) / 5u;
            dst[(y - CROP_TOP) * stride + x] =
                0xff000000u | r << 16 | g << 8 | b;
        }
    }
}

static void synth_skin_knob_highlight(uint32_t *dst, int stride, int x, int y,
                                      int radius, int left, int right)
{
    for (int dy = -radius; dy <= radius; dy++) {
        for (int dx = left; dx <= right; dx++) {
            if (dx * dx + dy * dy <= radius * radius) {
                uint32_t *pixel = &dst[(y + dy) * stride + x + dx];
                unsigned r = (((*pixel >> 16) & 255) * 2 + 232 * 3) / 5;
                unsigned g = (((*pixel >> 8) & 255) * 2 + 134 * 3) / 5;
                unsigned b = ((*pixel & 255) * 2 + 69 * 3) / 5;
                *pixel = 0xff000000u | r << 16 | g << 8 | b;
            }
        }
    }
}

static void synth_skin_draw_lcd(PlaySkin *s, uint32_t *dst, int stride)
{
    QEMU_BUILD_BUG_ON(SYNTH_DISPLAY_W != EVE_W || SYNTH_DISPLAY_H != EVE_H);

    for (int y = 0; y < SYNTH_DISPLAY_H; y++) {
        for (int x = 0; x < SYNTH_DISPLAY_W; x++) {
            const uint8_t *p = &s->screen[(y * EVE_W + x) * 3];
            dst[(y + SYNTH_DISPLAY_Y) * stride + x + SYNTH_DISPLAY_X] =
                0xff000000u | (uint32_t)p[0] << 16 |
                (uint32_t)p[1] << 8 | p[2];
        }
    }
}

static void synth_skin_update(PlaySkin *s, uint32_t *dst, int stride)
{
    for (int y = 0; y < SYNTH_PANEL_H; y++) {
        memcpy(dst + y * stride, s->background_argb + y * SYNTH_PANEL_W,
               SYNTH_PANEL_W * sizeof(*dst));
    }
    synth_skin_draw_lcd(s, dst, stride);
    for (unsigned i = 0; i < SYNTH_PAD_ROWS * SYNTH_PAD_COLS; i++) {
        const uint8_t *led = s->leds + i * 3;
        if (!(led[0] || led[1] || led[2] || s->pad_active[i])) {
            continue;
        }
        int x = SYNTH_PAD_X + (i % SYNTH_PAD_COLS) * SYNTH_PAD_STEP;
        int y = SYNTH_PAD_Y + (i / SYNTH_PAD_COLS) * SYNTH_PAD_STEP;
        for (int dy = 1; dy < SYNTH_PAD_SIZE - 1; dy++) {
            for (int dx = 1; dx < SYNTH_PAD_SIZE - 1; dx++) {
                int border = MIN(MIN(dx, SYNTH_PAD_SIZE - 1 - dx),
                                 MIN(dy, SYNTH_PAD_SIZE - 1 - dy));
                if ((dx < 5 || dx > SYNTH_PAD_SIZE - 6) &&
                    (dy < 5 || dy > SYNTH_PAD_SIZE - 6)) {
                    continue;
                }
                int rx = dx - SYNTH_PAD_SIZE / 2, ry = dy - SYNTH_PAD_SIZE / 2;
                int gain = 100 - (rx * rx + ry * ry) / 72;
                uint32_t pixel = 0xff000000u;
                for (unsigned c = 0; c < 3; ++c) {
                    unsigned value = 25 + s->display_lut[led[c]] * gain / 100;
                    if (s->pad_active[i]) {
                        value = border < 3 ? 245 : value + 32;
                    }
                    pixel |= MIN(255u, value) << ((2 - c) * 8);
                }
                dst[(y + dy) * stride + x + dx] = pixel;
            }
        }
    }
    for (unsigned i = 0; i < ARRAY_SIZE(synth_panel_buttons); i++) {
        const SynthPanelBox *b = &synth_panel_buttons[i];
        if (!s->button_active[i]) {
            continue;
        }
        if (!b->w) {
            synth_skin_knob_highlight(dst, stride, SYNTH_ENCODER_X,
                                      SYNTH_ENCODER_Y, SYNTH_ENCODER_RADIUS - 3,
                                      1 - SYNTH_ENCODER_PUSH_HALF_WIDTH,
                                      SYNTH_ENCODER_PUSH_HALF_WIDTH - 1);
            continue;
        }
        for (unsigned x = b->x + 7; x < b->x + b->w - 7; x++) {
            dst[(b->y + 3) * stride + x] = 0xffd6e1edu;
            dst[(b->y + b->h - 4) * stride + x] = 0xffd6e1edu;
        }
        for (unsigned y = b->y + 7; y < b->y + b->h - 7; y++) {
            dst[y * stride + b->x + 3] = 0xffd6e1edu;
            dst[y * stride + b->x + b->w - 4] = 0xffd6e1edu;
        }
    }
    if (s->rotary_active) {
        int knob = s->rotary_knob;
        int x = knob < 0 ? SYNTH_ENCODER_X :
                          SYNTH_KNOB_X + (knob % 5) * SYNTH_KNOB_STEP_X;
        int y = knob < 0 ? SYNTH_ENCODER_Y :
                          SYNTH_KNOB_Y + (knob / 5) * SYNTH_KNOB_STEP_Y;
        int radius = (knob < 0 ? SYNTH_ENCODER_RADIUS : SYNTH_KNOB_RADIUS) - 3;
        int split = knob < 0 ? SYNTH_ENCODER_PUSH_HALF_WIDTH : 1;
        int left = s->rotary_direction < 0 ? -radius : split;
        int right = s->rotary_direction < 0 ? -split : radius;
        synth_skin_knob_highlight(dst, stride, x, y, radius, left, right);
    }
    dpy_gfx_update(s->con, 0, 0, SYNTH_PANEL_W, SYNTH_PANEL_H);
}

static void play_skin_update(void *opaque)
{
    PlaySkin *s = opaque;
    DisplaySurface *surface = qemu_console_surface(s->con);
    if ((!s->dirty && !s->eve_dirty) || !surface ||
        surface_bits_per_pixel(surface) != 32) {
        return;
    }
    if (s->eve_dirty) {
        play_skin_render_eve(s);
    }
    uint8_t *base = surface_data(surface);
    int stride = surface_stride(surface) / 4;
    if (s->synth && s->background_argb) {
        uint32_t *dst = (uint32_t *)base;

        if (s->dirty) {
            s->dirty = false;
            synth_skin_update(s, dst, stride);
        } else {
            synth_skin_draw_lcd(s, dst, stride);
            dpy_gfx_update(s->con, SYNTH_DISPLAY_X, SYNTH_DISPLAY_Y,
                           SYNTH_DISPLAY_W, SYNTH_DISPLAY_H);
        }
        return;
    }
    if (!s->background_argb) {
        uint32_t *dst = (uint32_t *)base;
        for (int y = 0; y < EVE_H * EVE_DISPLAY_SCALE; y++) {
            for (int x = 0; x < EVE_W * EVE_DISPLAY_SCALE; x++) {
                const uint8_t *pixel = &s->screen[
                    ((y / EVE_DISPLAY_SCALE) * EVE_W + x / EVE_DISPLAY_SCALE) * 3];
                dst[y * stride + x] = 0xff000000u |
                    (uint32_t)pixel[0] << 16 | (uint32_t)pixel[1] << 8 | pixel[2];
            }
        }
        s->dirty = false;
        dpy_gfx_update(s->con, 0, 0, EVE_W * EVE_DISPLAY_SCALE,
                       EVE_H * EVE_DISPLAY_SCALE);
        return;
    }
    for (int y = 0; y < VIEW_H; y++) {
        memcpy((uint32_t *)base + y * stride,
               s->background_argb + y * SKIN_W, SKIN_W * sizeof(uint32_t));
    }
    uint32_t *dst = (uint32_t *)base;
    for (int y = 0; y < EVE_H; y++) {
        int oy = y + SCREEN_Y - CROP_TOP;
        for (int x = 0; x < EVE_W; x++) {
            const uint8_t *p = &s->screen[(y * EVE_W + x) * 3];
            dst[oy * stride + SCREEN_X + x] =
                0xff000000u | s->display_lut[p[0]] << 16 |
                s->display_lut[p[1]] << 8 | s->display_lut[p[2]];
        }
    }
    for (int pad = 0; pad < 160; pad++) {
        int row = pad / 20, col = pad % 20;
        int x = scaled(pad_x[col]), y = scaled(pad_y[row]);
        int w = scaled(84), h = scaled(83);
        const uint8_t *a = &s->leds[pad * 6];
        const uint8_t *b = a + 3;
        uint8_t rgb[3] = {(a[0] + b[0]) / 2, (a[1] + b[1]) / 2,
                          (a[2] + b[2]) / 2};
        unsigned peak = MAX(rgb[0], MAX(rgb[1], rgb[2]));
        if (peak >= 8u) {
            unsigned lit_r = MIN(255u, (unsigned)rgb[0] * 8u);
            unsigned lit_g = MIN(255u, (unsigned)rgb[1] * 8u);
            unsigned lit_b = MIN(255u, (unsigned)rgb[2] * 8u);
            for (int py = MAX(y + 4, CROP_TOP);
                 py < MIN(y + h - 4, CROP_TOP + VIEW_H); py++) {
                for (int px = x + 4; px < x + w - 4; px++) {
                    uint32_t old = dst[(py - CROP_TOP) * stride + px];
                    unsigned r = (((old >> 16) & 255) + lit_r * 7u) / 8u;
                    unsigned g = (((old >> 8) & 255) + lit_g * 7u) / 8u;
                    unsigned bl = ((old & 255) + lit_b * 7u) / 8u;
                    dst[(py - CROP_TOP) * stride + px] =
                        0xff000000u | r << 16 | g << 8 | bl;
                }
            }
        }
        if (s->pad_active[pad]) {
            play_skin_rect(dst, stride, x + 3, y + 3, w - 6, h - 6, 232, 150, 108);
        }
    }
    for (int i = 0; i < 12; i++) {
        if (!s->button_active[i] || i == 6) continue;
        int x = scaled(buttons[i].x), y = scaled(buttons[i].y);
        int w = scaled(buttons[i].w), h = scaled(buttons[i].h);
        play_skin_rect(dst, stride, x + 4, y + 4, w - 8, h - 8, 208, 104, 57);
        play_skin_rect(dst, stride, x + 4, y + 4, w - 8, 3, 255, 197, 113);
        play_skin_rect(dst, stride, x + 4, y + h - 7, w - 8, 3, 255, 197, 113);
        play_skin_rect(dst, stride, x + 4, y + 4, 3, h - 8, 255, 197, 113);
        play_skin_rect(dst, stride, x + w - 7, y + 4, 3, h - 8, 255, 197, 113);
    }
    play_skin_rotary_highlight(s, dst, stride);
    /* The outlined center is the push target; either outer side rotates. */
    int push_x = scaled(118 + 116 / 2 - 15);
    int push_w = scaled(30);
    int push_y = scaled(557 + 8);
    int push_h = scaled(100);
    if (s->button_active[6]) {
        play_skin_rect(dst, stride, push_x + 2, push_y + 2,
                       push_w - 4, push_h - 4, 224, 117, 60);
    }
    play_skin_rect(dst, stride, push_x, push_y, 2, push_h, 218, 131, 75);
    play_skin_rect(dst, stride, push_x + push_w - 2, push_y, 2, push_h, 218, 131, 75);
    play_skin_rect(dst, stride, push_x, push_y, push_w, 2, 218, 131, 75);
    play_skin_rect(dst, stride, push_x, push_y + push_h - 2, push_w, 2, 218, 131, 75);
    play_skin_model_label(dst, stride, s->model_label);
    dpy_gfx_update(s->con, 0, 0, SKIN_W, VIEW_H);
    s->dirty = false;
}

static void play_skin_request_update(PlaySkin *s)
{
    s->dirty = true;
    if (s->repaint_bh) {
        qemu_bh_schedule(s->repaint_bh);
    }
}

static void play_skin_invalidate(void *opaque)
{
    play_skin_request_update(opaque);
}

static const GraphicHwOps play_skin_ops = {
    .invalidate = play_skin_invalidate,
    .gfx_update = play_skin_update,
};

static void play_skin_rotary_timeout(void *opaque)
{
    PlaySkin *s = opaque;
    s->rotary_active = false;
    play_skin_request_update(s);
}

static PlaySkin *play_skin_create(DeviceState *owner, const char *path,
                                  const char *model_label, bool synth)
{
    g_autofree char *compressed = NULL;
    gsize size = 0;
    unsigned width = synth ? SYNTH_PANEL_W : SKIN_W;
    unsigned height = synth ? SYNTH_PANEL_H : SKIN_H;
    g_autoptr(GError) error = NULL;
    if (path &&
        (!g_file_get_contents(path, &compressed, &size, &error) || size < 16 ||
         memcmp(compressed, "PSKIN001", 8) ||
         play_skin_word((uint8_t *)compressed + 8) != width ||
         play_skin_word((uint8_t *)compressed + 12) != height)) {
        error_report("Play skin: invalid faceplate %s: %s", path,
                     error ? error->message : "bad header");
        return NULL;
    }
    PlaySkin *s = g_new0(PlaySkin, 1);
    s->model_label = model_label;
    s->synth = synth;
    s->rotary_timer = timer_new_ms(QEMU_CLOCK_VIRTUAL,
                                   play_skin_rotary_timeout, s);
    /* The stock UI uses #111111 for its selected-row fill. Preserve black
     * and white while lifting dark EVE output enough to distinguish it on a
     * desktop display. The raw values remain in RAM_G and EVE snapshots. */
    double gamma = 0.55;
    const char *gamma_text = getenv("PLAY_DISPLAY_GAMMA");
    if (gamma_text && *gamma_text) {
        char *end = NULL;
        double requested = g_ascii_strtod(gamma_text, &end);
        if (end && !*end && isfinite(requested) &&
            requested >= 0.4 && requested <= 2.0) {
            gamma = requested;
        }
    }
    for (unsigned i = 0; i < 256; ++i) {
        s->display_lut[i] = (uint8_t)lround(pow(i / 255.0, gamma) * 255.0);
    }
    s->ram_g = g_malloc0(1 * MiB);
    if (!path) {
        s->con = graphic_console_init(owner, 0, &play_skin_ops, s);
        qemu_console_resize(s->con, EVE_W * EVE_DISPLAY_SCALE,
                            EVE_H * EVE_DISPLAY_SCALE);
        s->dirty = true;
        return s;
    }
    s->background = g_malloc(width * height * 3);
    uLongf pixels = width * height * 3;
    if (uncompress(s->background, &pixels, (Bytef *)compressed + 16,
                   size - 16) != Z_OK || pixels != width * height * 3) {
        error_report("Play skin: cannot decompress %s", path);
        g_free(s->background);
        g_free(s->ram_g);
        timer_free(s->rotary_timer);
        g_free(s);
        return NULL;
    }
    unsigned crop = synth ? 0 : CROP_TOP;
    unsigned view_height = synth ? height : VIEW_H;
    s->background_argb = g_malloc(width * view_height * sizeof(uint32_t));
    for (unsigned y = 0; y < view_height; y++) {
        const uint8_t *src = s->background + (y + crop) * width * 3;
        for (unsigned x = 0; x < width; x++, src += 3) {
            s->background_argb[y * width + x] =
                0xff000000u | src[0] << 16 | src[1] << 8 | src[2];
        }
    }
    g_free(s->background);
    s->background = NULL;
    s->con = graphic_console_init(owner, 0, &play_skin_ops, s);
    qemu_console_resize(s->con, width, view_height);
    if (synth) {
        s->repaint_bh = qemu_bh_new(play_skin_update, s);
    }
    play_skin_request_update(s);
    return s;
}

PlaySkin *play_skin_new(DeviceState *owner, const char *path,
                        const char *model_label)
{
    return play_skin_create(owner, path, model_label, false);
}

PlaySkin *play_skin_new_synth(DeviceState *owner, const char *path)
{
    return play_skin_create(owner, path, "SYNTH EMULATOR", true);
}

void play_skin_synth_led(PlaySkin *s, unsigned pad, const uint8_t rgb[3])
{
    if (s && s->synth && pad < SYNTH_PAD_ROWS * SYNTH_PAD_COLS) {
        memcpy(s->leds + pad * 3, rgb, 3);
        play_skin_request_update(s);
    }
}

void play_skin_eve_swap(PlaySkin *s, const uint8_t *mem, unsigned dl_bytes)
{
    if (!s) return;
    memcpy(s->ram_g, mem, 1 * MiB);
    s->dl_words = MIN(dl_bytes / 4, ARRAY_SIZE(s->dl));
    for (unsigned i = 0; i < s->dl_words; i++) {
        s->dl[i] = play_skin_word(mem + 0x300000 + i * 4);
    }
    s->eve_dirty = true;
    if (s->repaint_bh) {
        qemu_bh_schedule(s->repaint_bh);
    }
}

void play_skin_set_font(PlaySkin *s, unsigned handle, unsigned source,
                        unsigned fmt, unsigned stride, unsigned width,
                        unsigned height)
{
    if (!s || handle >= ARRAY_SIZE(s->handles)) return;
    s->handles[handle] = (PlayBitmap){
        .source = source, .fmt = fmt, .stride = stride,
        .width = width, .height = height,
    };
}


void play_skin_leds(PlaySkin *s, const uint8_t rgb[322 * 3])
{
    if (!s) return;
    if (memcmp(s->leds, rgb, sizeof(s->leds))) {
        memcpy(s->leds, rgb, sizeof(s->leds));
        s->dirty = true;
    }
}

void play_skin_pad(PlaySkin *s, int pad, bool down)
{
    if (!s || (unsigned)pad >= 160) return;
    if (s->pad_active[pad] != down) {
        s->pad_active[pad] = down;
        play_skin_request_update(s);
    }
}

void play_skin_button(PlaySkin *s, unsigned channel, bool down)
{
    if (!s || channel >= 12) return;
    if (s->button_active[channel] != down) {
        s->button_active[channel] = down;
        play_skin_request_update(s);
    }
}

void play_skin_rotary(PlaySkin *s, int knob, int direction, bool held)
{
    if (!s || knob < -1 || knob >= 15 || !direction) return;
    bool changed = !s->rotary_active || s->rotary_knob != knob ||
                   s->rotary_direction != direction;
    s->rotary_knob = knob;
    s->rotary_direction = direction;
    s->rotary_active = true;
    s->rotary_held = held;
    if (changed) {
        play_skin_request_update(s);
    }
    if (held) {
        timer_del(s->rotary_timer);
    } else {
        timer_mod(s->rotary_timer,
                  qemu_clock_get_ms(QEMU_CLOCK_VIRTUAL) + 220);
    }
}

void play_skin_rotary_release(PlaySkin *s)
{
    if (!s || !s->rotary_held) return;
    s->rotary_held = false;
    timer_mod(s->rotary_timer,
              qemu_clock_get_ms(QEMU_CLOCK_VIRTUAL) + 220);
}
