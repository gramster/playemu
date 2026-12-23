/* Native Play faceplate and EVE display. */
#ifndef PLAY_SKIN_H
#define PLAY_SKIN_H

#include "hw/core/qdev.h"

typedef struct PlaySkin PlaySkin;

/* Internal bitmap source marker for EVE's built-in ROM font handles. */
#define PLAY_ROM_FONT_SOURCE 0x3ffffeu

static inline unsigned play_rom_font_height(unsigned handle)
{
    static const uint8_t heights[16] = {
        8, 8, 16, 16, 13, 17, 20, 22,
        29, 38, 16, 20, 25, 28, 36, 49
    };
    return handle >= 16u && handle <= 31u ? heights[handle - 16u] : 16u;
}

static inline unsigned play_rom_font_width(unsigned handle)
{
    return (play_rom_font_height(handle) + 1u) / 2u;
}

PlaySkin *play_skin_new(DeviceState *owner, const char *path,
                        const char *model_label);
PlaySkin *play_skin_new_synth(DeviceState *owner, const char *path);
void play_skin_synth_led(PlaySkin *skin, unsigned pad, const uint8_t rgb[3]);
void play_skin_eve_swap(PlaySkin *skin, const uint8_t *mem, unsigned dl_bytes);
void play_skin_set_font(PlaySkin *skin, unsigned handle, unsigned source,
                        unsigned fmt, unsigned stride, unsigned width,
                        unsigned height);
void play_skin_leds(PlaySkin *skin, const uint8_t rgb[322 * 3]);
void play_skin_pad(PlaySkin *skin, int pad, bool down);
void play_skin_button(PlaySkin *skin, unsigned channel, bool down);
void play_skin_rotary(PlaySkin *skin, int knob, int direction, bool held);
void play_skin_rotary_release(PlaySkin *skin);

#endif
