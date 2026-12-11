/* Native Play faceplate and EVE display. */
#ifndef PLAY_SKIN_H
#define PLAY_SKIN_H

#include "hw/core/qdev.h"

typedef struct PlaySkin PlaySkin;

PlaySkin *play_skin_new(DeviceState *owner, const char *path);
void play_skin_eve_swap(PlaySkin *skin, const uint8_t *mem, unsigned dl_bytes);
void play_skin_leds(PlaySkin *skin, const uint8_t rgb[322 * 3]);
void play_skin_pad(PlaySkin *skin, int pad, bool down);
void play_skin_button(PlaySkin *skin, unsigned channel, bool down);

#endif
