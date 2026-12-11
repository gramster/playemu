/* Native Play faceplate. EVE raster coverage follows the MIT-licensed
 * FreePlay renderer and the former Python panel; see third_party/FreePlay-LICENSE.
 * Copyright (c) 2026 play-ce contributors
 * SPDX-License-Identifier: GPL-2.0-or-later
 */
#include "qemu/osdep.h"
#include "qapi/error.h"
#include "ui/console.h"
#include "qemu/error-report.h"
#include "qemu/units.h"
#include "play_skin.h"
#include <math.h>
#include <zlib.h>

#define SKIN_W 1536
#define SKIN_H 1128
#define CROP_TOP 80
#define VIEW_H 1040
#define EVE_W 320
#define EVE_H 240
#define SCREEN_X 183
#define SCREEN_Y 107

typedef struct PlayBitmap {
    unsigned source, fmt, stride, height, width;
} PlayBitmap;

typedef struct PlayEveContext {
    unsigned handle, primitive, frac, line_width;
    int sx, sy, sw, sh;
    uint8_t clear[3], tint[3], opacity, blend_src, blend_dst;
} PlayEveContext;

struct PlaySkin {
    QemuConsole *con;
    uint8_t *background;
    uint8_t *ram_g;
    uint32_t dl[2048];
    unsigned dl_words;
    PlayBitmap handles[32];
    uint8_t screen[EVE_W * EVE_H * 3];
    uint8_t leds[322 * 3];
    bool pad_active[160];
    bool button_active[12];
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
    uint64_t base = (uint64_t)b->source + (uint64_t)cell * b->stride * b->height;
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
            unsigned bit = b->fmt == 3 ? bx : b->fmt == 2 ? bx / 2 : bx / 8;
            uint64_t addr = base + (uint64_t)by * b->stride + bit;
            if (addr >= 1 * MiB) {
                continue;
            }
            unsigned alpha;
            if (b->fmt == 3) {
                alpha = s->ram_g[addr];
            } else if (b->fmt == 2) {
                alpha = (bx & 1 ? s->ram_g[addr] & 15 : s->ram_g[addr] >> 4) * 17;
            } else if (b->fmt == 1) {
                alpha = s->ram_g[addr] & (128 >> (bx & 7)) ? 255 : 0;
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

static void play_skin_update(void *opaque)
{
    PlaySkin *s = opaque;
    DisplaySurface *surface = qemu_console_surface(s->con);
    if (!s->dirty || !surface || surface_bits_per_pixel(surface) != 32) {
        return;
    }
    if (s->eve_dirty) {
        play_skin_render_eve(s);
    }
    uint8_t *base = surface_data(surface);
    int stride = surface_stride(surface) / 4;
    for (int y = 0; y < VIEW_H; y++) {
        uint32_t *dst = (uint32_t *)base + y * stride;
        const uint8_t *src = s->background + ((y + CROP_TOP) * SKIN_W) * 3;
        for (int x = 0; x < SKIN_W; x++, src += 3) {
            dst[x] = 0xff000000u | src[0] << 16 | src[1] << 8 | src[2];
        }
    }
    uint32_t *dst = (uint32_t *)base;
    for (int y = 0; y < EVE_H; y++) {
        int oy = y + SCREEN_Y - CROP_TOP;
        for (int x = 0; x < EVE_W; x++) {
            const uint8_t *p = &s->screen[(y * EVE_W + x) * 3];
            dst[oy * stride + SCREEN_X + x] =
                0xff000000u | p[0] << 16 | p[1] << 8 | p[2];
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
        if (rgb[0] || rgb[1] || rgb[2]) {
            for (int py = MAX(y + 4, CROP_TOP);
                 py < MIN(y + h - 4, CROP_TOP + VIEW_H); py++) {
                for (int px = x + 4; px < x + w - 4; px++) {
                    uint32_t old = dst[(py - CROP_TOP) * stride + px];
                    unsigned r = (((old >> 16) & 255) * 3 + rgb[0] * 5) / 8;
                    unsigned g = (((old >> 8) & 255) * 3 + rgb[1] * 5) / 8;
                    unsigned bl = ((old & 255) * 3 + rgb[2] * 5) / 8;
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
        if (!s->button_active[i]) continue;
        int x = scaled(buttons[i].x), y = scaled(buttons[i].y);
        int w = scaled(buttons[i].w), h = scaled(buttons[i].h);
        play_skin_rect(dst, stride, x + 2, y + 2, w - 4, 2, 255, 150, 55);
        play_skin_rect(dst, stride, x + 2, y + h - 4, w - 4, 2, 255, 150, 55);
        play_skin_rect(dst, stride, x + 2, y + 2, 2, h - 4, 255, 150, 55);
        play_skin_rect(dst, stride, x + w - 4, y + 2, 2, h - 4, 255, 150, 55);
    }
    /* The outlined center is the push target; either outer side rotates. */
    int push_x = scaled(118 + 116 / 2 - 15);
    int push_w = scaled(30);
    int push_y = scaled(557 + 8);
    int push_h = scaled(100);
    play_skin_rect(dst, stride, push_x, push_y, 2, push_h, 218, 131, 75);
    play_skin_rect(dst, stride, push_x + push_w - 2, push_y, 2, push_h, 218, 131, 75);
    play_skin_rect(dst, stride, push_x, push_y, push_w, 2, 218, 131, 75);
    play_skin_rect(dst, stride, push_x, push_y + push_h - 2, push_w, 2, 218, 131, 75);
    dpy_gfx_update(s->con, 0, 0, SKIN_W, VIEW_H);
    s->dirty = false;
}

static void play_skin_invalidate(void *opaque)
{
    ((PlaySkin *)opaque)->dirty = true;
}

static const GraphicHwOps play_skin_ops = {
    .invalidate = play_skin_invalidate,
    .gfx_update = play_skin_update,
};

PlaySkin *play_skin_new(DeviceState *owner, const char *path)
{
    g_autofree char *compressed = NULL;
    gsize size = 0;
    g_autoptr(GError) error = NULL;
    if (!g_file_get_contents(path, &compressed, &size, &error) || size < 16 ||
        memcmp(compressed, "PSKIN001", 8) ||
        play_skin_word((uint8_t *)compressed + 8) != SKIN_W ||
        play_skin_word((uint8_t *)compressed + 12) != SKIN_H) {
        error_report("Play skin: invalid faceplate %s: %s", path,
                     error ? error->message : "bad header");
        return NULL;
    }
    PlaySkin *s = g_new0(PlaySkin, 1);
    s->background = g_malloc(SKIN_W * SKIN_H * 3);
    s->ram_g = g_malloc0(1 * MiB);
    uLongf pixels = SKIN_W * SKIN_H * 3;
    if (uncompress(s->background, &pixels, (Bytef *)compressed + 16,
                   size - 16) != Z_OK || pixels != SKIN_W * SKIN_H * 3) {
        error_report("Play skin: cannot decompress %s", path);
        g_free(s->background);
        g_free(s->ram_g);
        g_free(s);
        return NULL;
    }
    s->con = graphic_console_init(owner, 0, &play_skin_ops, s);
    qemu_console_resize(s->con, SKIN_W, VIEW_H);
    s->dirty = true;
    return s;
}

void play_skin_eve_swap(PlaySkin *s, const uint8_t *mem, unsigned dl_bytes)
{
    if (!s) return;
    memcpy(s->ram_g, mem, 1 * MiB);
    s->dl_words = MIN(dl_bytes / 4, ARRAY_SIZE(s->dl));
    for (unsigned i = 0; i < s->dl_words; i++) {
        s->dl[i] = play_skin_word(mem + 0x300000 + i * 4);
    }
    s->eve_dirty = s->dirty = true;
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
    s->pad_active[pad] = down;
    s->dirty = true;
}

void play_skin_button(PlaySkin *s, unsigned channel, bool down)
{
    if (!s || channel >= 12) return;
    s->button_active[channel] = down;
    s->dirty = true;
}
