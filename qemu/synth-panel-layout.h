/* SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef SYNTH_PANEL_LAYOUT_H
#define SYNTH_PANEL_LAYOUT_H

#define SYNTH_PANEL_W 1200
#define SYNTH_PANEL_H 884
#define SYNTH_DISPLAY_X 132
#define SYNTH_DISPLAY_Y 90
#define SYNTH_DISPLAY_W 320
#define SYNTH_DISPLAY_H 240
#define SYNTH_PAD_X 71
#define SYNTH_PAD_Y 428
#define SYNTH_PAD_STEP 90
#define SYNTH_PAD_SIZE 76
#define SYNTH_PAD_COLS 12
#define SYNTH_PAD_ROWS 5
#define SYNTH_KNOB_X 495
#define SYNTH_KNOB_Y 121
#define SYNTH_KNOB_STEP_X 113
#define SYNTH_KNOB_STEP_Y 108
#define SYNTH_KNOB_RADIUS 24
#define SYNTH_ENCODER_X 78
#define SYNTH_ENCODER_Y 382
#define SYNTH_ENCODER_RADIUS 30
#define SYNTH_ENCODER_PUSH_HALF_WIDTH 10

/* Shared by the native renderer, input hit testing, and artwork generator. */
#define SYNTH_PANEL_BUTTONS(X) \
    X(44, 104, 68, 68, "Mixer", "Effects") \
    X(985, 93, 68, 68, "Engine", "") \
    X(1096, 93, 68, 68, "Filter", "") \
    X(44, 208, 68, 68, "Scene", "Preset") \
    X(985, 201, 68, 68, "ADSR", "") \
    X(1096, 201, 68, 68, "LFO", "") \
    X(0, 0, 0, 0, "", "") \
    X(141, 348, 68, 68, "", "") \
    X(249, 348, 68, 68, "", "") \
    X(357, 348, 68, 68, "", "") \
    X(1096, 309, 68, 68, "Shift", "") \
    X(985, 309, 68, 68, "Seq", "Mod")

typedef struct SynthPanelBox {
    unsigned x, y, w, h;
} SynthPanelBox;

#define SYNTH_BUTTON_BOX(x, y, w, h, a, b) {x, y, w, h},
static const SynthPanelBox synth_panel_buttons[] = {
    SYNTH_PANEL_BUTTONS(SYNTH_BUTTON_BOX)
};
#undef SYNTH_BUTTON_BOX

#endif
