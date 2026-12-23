/* Minimal Polyend Play K66 machine. Peripheral models follow in later steps.
 * Copyright (c) 2026 play-ce contributors
 * SPDX-License-Identifier: GPL-2.0-or-later
 */
#include "qemu/osdep.h"
#include "qapi/error.h"
#include "hw/arm/armv7m.h"
#include "target/arm/cpu.h"
#include "hw/arm/boot.h"
#include "hw/arm/machines-qom.h"
#include "hw/core/boards.h"
#include "hw/core/clock.h"
#include "hw/core/qdev-clock.h"
#include "hw/core/qdev-properties.h"
#include "hw/misc/unimp.h"
#include "hw/core/sysbus.h"
#include "hw/core/irq.h"
#include "hw/sd/sd.h"
#include "hw/sd/sdhci.h"
#include "qemu/units.h"
#include "qemu/timer.h"
#include "qemu/host-utils.h"
#include "qemu/log.h"
#include "qemu/audio.h"
#include "chardev/char-fe.h"
#include "system/address-spaces.h"
#include "system/block-backend.h"
#include "system/blockdev.h"
#include "system/system.h"
#include "ui/input.h"
#include "play_skin.h"
#include "synth-panel-layout.h"
#include <math.h>
#include <math.h>

/* Only one machine is instantiated per QEMU process. */
static PlaySkin *play_skin;

/* Moth's tested K66 pad map appears byte-for-byte in all three stock images.
 * Source: moth-sdk/libplay/src/hal_keypad_map.c (MIT), keymap_left/right.
 * Index is TCA8418 scancode - 1; value is row * 20 + panel column. */
static const uint8_t play_pad_ids[2][80] = {
    {
        0x8c, 0x78, 0x64, 0x50, 0x3c, 0x28, 0x14, 0x00, 0x9c, 0x4c,
        0x8d, 0x79, 0x65, 0x51, 0x3d, 0x29, 0x15, 0x01, 0x9d, 0x4d,
        0x8e, 0x7a, 0x66, 0x52, 0x3e, 0x2a, 0x16, 0x02, 0x88, 0x38,
        0x8f, 0x7b, 0x67, 0x53, 0x3f, 0x2b, 0x17, 0x03, 0x89, 0x39,
        0x90, 0x7c, 0x68, 0x54, 0x40, 0x2c, 0x18, 0x04, 0x74, 0x24,
        0x91, 0x7d, 0x69, 0x55, 0x41, 0x2d, 0x19, 0x05, 0x75, 0x25,
        0x92, 0x7e, 0x6a, 0x56, 0x42, 0x2e, 0x1a, 0x06, 0x60, 0x10,
        0x93, 0x7f, 0x6b, 0x57, 0x43, 0x2f, 0x1b, 0x07, 0x61, 0x11,
    }, {
        0x94, 0x80, 0x6c, 0x58, 0x44, 0x30, 0x1c, 0x08, 0x9e, 0x4e,
        0x95, 0x81, 0x6d, 0x59, 0x45, 0x31, 0x1d, 0x09, 0x9f, 0x4f,
        0x96, 0x82, 0x6e, 0x5a, 0x46, 0x32, 0x1e, 0x0a, 0x8a, 0x3a,
        0x97, 0x83, 0x6f, 0x5b, 0x47, 0x33, 0x1f, 0x0b, 0x8b, 0x3b,
        0x98, 0x84, 0x70, 0x5c, 0x48, 0x34, 0x20, 0x0c, 0x76, 0x26,
        0x99, 0x85, 0x71, 0x5d, 0x49, 0x35, 0x21, 0x0d, 0x77, 0x27,
        0x9a, 0x86, 0x72, 0x5e, 0x4a, 0x36, 0x22, 0x0e, 0x62, 0x12,
        0x9b, 0x87, 0x73, 0x5f, 0x4b, 0x37, 0x23, 0x0f, 0x63, 0x13,
    },
};

#define PLAY_PANEL_W 1536
#define PLAY_PANEL_H 1128
/* Original 2304x1692 line-image measurements, displayed at 2/3 scale. */
static const uint16_t play_pad_x[20] = {
    127, 232, 336, 440, 544, 649, 753, 857, 961, 1065,
    1170, 1274, 1373, 1477, 1581, 1685, 1790, 1894, 1998, 2102,
};
static const uint16_t play_pad_y[8] = {
    758, 862, 966, 1071, 1178, 1282, 1386, 1490,
};

/* Moth K66 button-mux channels: five screen keys, six right keys, encoder.
 * Source: moth-sdk/libplay/src/hal_buttons_mux.c (MIT), select_table. */
static const struct {
    uint16_t x, y, w, h;
    uint8_t channel;
} play_panel_buttons[] = {
    {110, 176, 132, 133, 0}, {1862, 159, 133, 132, 1},
    {2071, 159, 132, 132, 2}, {110, 375, 132, 133, 3},
    {1862, 354, 133, 132, 4}, {2071, 354, 132, 132, 5},
    {118, 557, 116, 116, 6}, {284, 548, 133, 133, 7},
    {444, 548, 132, 133, 8}, {603, 548, 132, 133, 9},
    {2071, 548, 132, 133, 10}, {1862, 548, 133, 133, 11},
};
static const uint8_t play_button_mux_code[12] = {
    2, 3, 4, 5, 11, 6, 12, 7, 8, 9, 10, 13,
};

static int play_button_channel_for_code(unsigned code)
{
    for (unsigned i = 0; i < ARRAY_SIZE(play_button_mux_code); i++) {
        if (play_button_mux_code[i] == code) {
            return i;
        }
    }
    return -1;
}

static bool play_button_active(uint8_t held_button, uint16_t latched_buttons,
                               bool shift_down, int channel)
{
    return channel >= 0 &&
           ((held_button == channel + 1) ||
            (latched_buttons & (1u << channel)) ||
            (shift_down && channel == 10));
}
/* Stock K66 compares PTA12's four-sample history against 0x9 and PTA13's
 * against 0x3/0xc. These are the two Gray-code directions from pulled-up 11. */
static const uint8_t play_encoder_cw[5] = {3, 1, 0, 2, 3};
static const uint8_t play_encoder_ccw[5] = {3, 2, 0, 1, 3};
static const uint16_t play_knob_a[4] = {0, 0x800, 0xfff, 0x800};
static const uint16_t play_knob_b[4] = {0x800, 0xfff, 0x800, 0};
static const uint16_t play_knob_x[5] = {839, 1049, 1259, 1470, 1680};
static const uint16_t play_knob_y[3] = {175, 370, 565};

static int play_panel_knob_at(int x, int y)
{
    int sx = x * 3 / 2;
    int sy = y * 3 / 2;

    for (unsigned row = 0; row < 3; row++) {
        if (sy >= play_knob_y[row] && sy < play_knob_y[row] + 100) {
            for (unsigned col = 0; col < 5; col++) {
                if (sx >= play_knob_x[col] && sx < play_knob_x[col] + 100) {
                    return row * 5 + col;
                }
            }
        }
    }
    return -1;
}

static int play_panel_button_at(int x, int y)
{
    int sx = x * 3 / 2;
    int sy = y * 3 / 2;

    for (unsigned i = 0; i < ARRAY_SIZE(play_panel_buttons); i++) {
        if (sx >= play_panel_buttons[i].x &&
            sx < play_panel_buttons[i].x + play_panel_buttons[i].w &&
            sy >= play_panel_buttons[i].y &&
            sy < play_panel_buttons[i].y + play_panel_buttons[i].h) {
            return play_panel_buttons[i].channel;
        }
    }
    return -1;
}

/* Main encoder center is a push; its outer halves and all knob halves turn. */
static bool play_panel_rotary_at(int x, int y, int *knob, int *direction)
{
    int sx = x * 3 / 2, sy = y * 3 / 2;
    if (sx >= 118 && sx < 234 && sy >= 557 && sy < 673) {
        int offset = sx - 176;
        if (abs(offset) < 15) {
            return false;
        }
        *knob = -1;
        *direction = offset < 0 ? -1 : 1;
        return true;
    }
    *knob = play_panel_knob_at(x, y);
    if (*knob < 0) {
        return false;
    }
    *direction = sx < play_knob_x[*knob % 5] + 50 ? -1 : 1;
    return true;
}

static int play_rotary_drag_steps(int x, int y, int start_x, int start_y)
{
    return 1 + MAX(abs(x - start_x), abs(y - start_y)) / 18;
}

static bool play_panel_pad_at(int x, int y, unsigned *bus, uint8_t *code)
{
    int sx = x * 3 / 2;
    int sy = y * 3 / 2;

    for (unsigned row = 0; row < 8; row++) {
        if (sy >= play_pad_y[row] && sy < play_pad_y[row] + 83) {
            for (unsigned col = 0; col < 20; col++) {
                if (sx >= play_pad_x[col] && sx < play_pad_x[col] + 84) {
                    unsigned id = row * 20 + col;
                    for (unsigned side = 0; side < 2; side++) {
                        for (unsigned i = 0; i < 80; i++) {
                            if (play_pad_ids[side][i] == id) {
                                *bus = side;
                                *code = i + 1;
                                return true;
                            }
                        }
                    }
                }
            }
        }
    }
    return false;
}

typedef struct PlayK66I2CBus {
    MemoryRegion mr;
    struct PlayK66Machine *machine;
    unsigned index;
    uint8_t regs[12];
    uint8_t status;
    unsigned tx_count;
    unsigned enable_count;
    unsigned status_read_count;
    bool expect_address;
    bool key_selected;
    bool key_read;
    bool key_expect_register;
    bool key_dummy_read;
    uint8_t key_ptr;
    uint8_t key_regs[256];
    uint8_t key_events[10];
    unsigned key_head;
    unsigned key_count;
} PlayK66I2CBus;

typedef struct PlayK66ADC {
    MemoryRegion mr;
    struct PlayK66Machine *machine;
    unsigned index;
    uint32_t regs[28];
    unsigned conversions;
    uint8_t sampled_mux;
    uint8_t sampled_axis;
} PlayK66ADC;

typedef struct PlaySDController {
    MemoryRegion mr;
    DeviceState *device;
    uint32_t no_card_regs[64];
    unsigned no_card_commands;
    uint32_t guest_sysctl;
    uint32_t guest_wml;
    uint32_t guest_irqstaten;
    uint32_t guest_mix_ctrl;
    bool is_k66;
    bool clock_logged;
} PlaySDController;

typedef struct PlayMidiUart {
    MemoryRegion mr;
    CharFrontend chr;
    qemu_irq irq;
    bool rt;
    uint32_t baud;
    uint32_t ctrl;
    uint32_t fifo;
    uint32_t water;
    uint8_t rx[256];
    unsigned rx_head;
    unsigned rx_count;
} PlayMidiUart;

typedef struct PlayAudioQueue {
    AudioBackend *backend;
    SWVoiceOut *voice;
    uint8_t data[64 * KiB];
    size_t read_pos;
    size_t count;
    size_t prefill;
    bool started;
    uint64_t dropped;
    uint64_t emitted;
    int64_t trace_start_us;
    int64_t trace_last_us;
} PlayAudioQueue;

typedef struct PlayDWT {
    MemoryRegion mr;
    uint32_t ctrl;
    uint32_t base_count;
    uint32_t cycles_per_us;
    int64_t base_ns;
} PlayDWT;

static void play_dwt_init(MachineState *machine, ARMv7MState *armv7m,
                          PlayDWT *dwt, uint32_t cycles_per_us);

typedef struct PlayK66Machine {
    MachineState parent;
    ARMv7MState armv7m;
    MemoryRegion flash;
    MemoryRegion sram_l;
    MemoryRegion sram_u;
    MemoryRegion sdram;
    MemoryRegion mcg;
    MemoryRegion osc;
    MemoryRegion smc;
    MemoryRegion ftfe;
    PlayDWT dwt;
    PlayK66I2CBus i2c[2];
    PlayK66ADC adc[2];
    MemoryRegion spi2;
    MemoryRegion gpio_a;
    MemoryRegion port_a;
    MemoryRegion gpio_d;
    MemoryRegion port_e;
    MemoryRegion gpio_e;
    uint8_t port_e_regs[0x100];
    uint8_t gpio_e_regs[0x18];
    QemuInputHandlerState *input_handler;
    int pointer_x;
    int pointer_y;
    uint8_t held_code;
    uint8_t held_button; /* mux channel plus one; zero means released. */
    unsigned held_bus;
    bool latched_pad[2][128];
    uint16_t latched_buttons;
    bool shift_down;
    bool gesture_active;
    int gesture_x, gesture_y, gesture_steps, gesture_knob, gesture_direction;
    PlaySDController sdhc;
    PlayMidiUart midi;
    MemoryRegion usb0;
    qemu_irq usb0_irq;
    QEMUTimer *usb0_host_timer;
    CharFrontend usb0_chr;
    uint8_t usb0_regs[0x160];
    uint8_t usb0_rx[256];
    size_t usb0_rx_count;
    bool usb0_host_present;
    bool usb0_host_reset_sent;
    unsigned usb0_host_stage;
    unsigned usb0_midi_out_ep;
    unsigned usb0_midi_in_ep;
    uint8_t usb0_device_descriptor[18];
    uint32_t spi2_regs[32];
    uint32_t spi2_rx;
    bool spi2_rx_valid;
    unsigned spi2_tx_count;
    uint32_t gpio_d_pdor;
    uint32_t gpio_d_pddr;
    uint32_t gpio_a_pdor;
    uint32_t gpio_a_pddr;
    uint32_t port_a_pcr[32];
    uint32_t port_a_isfr;
    unsigned button_sample_logs;
    QEMUTimer *encoder_timer;
    int encoder_steps;
    unsigned encoder_pin_bits;
    unsigned encoder_sampled_bits;
    uint8_t encoder_hist_a;
    uint8_t encoder_hist_b;
    uint8_t knob_phase[15];
    int last_knob;
    unsigned knob_sample_logs;
    bool spi2_cs_active;
    unsigned spi2_transaction_byte;
    uint32_t spi2_transaction_addr;
    bool spi2_transaction_write;
    uint8_t *eve_mem;
    unsigned eve_swaps;
    unsigned eve_log_count;
    unsigned eve_cmd_updates;
    uint16_t eve_cmd_read;
    uint16_t eve_dl_offset;
    MemoryRegion dma;
    MemoryRegion dmamux;
    MemoryRegion i2s0;
    uint8_t dma_regs[0x1040];
    uint8_t dmamux_regs[16];
    uint32_t i2s_tcsr;
    QEMUTimer *audio_timer;
    int64_t audio_next_ns;
    qemu_irq dma1_irq;
    AudioBackend *audio_be;
    SWVoiceOut *audio_voice;
    PlayAudioQueue audio_queue;
    Notifier audio_exit;
    QEMUTimer *led_dma_timer;
    qemu_irq dma0_irq;
    unsigned led_frames;
    bool audio_second_half;
    unsigned audio_irqs;
    uint8_t mcg_regs[8];
    uint8_t osc_regs[4];
    uint8_t smc_regs[4];
} PlayK66Machine;

typedef struct PlayRTI2CBus {
    MemoryRegion mr;
    unsigned bus_index;
    uint32_t lpi2c_regs[32];
    uint32_t lpi2c_status;
    unsigned lpi2c_log_count;
    bool codec_selected;
    bool codec_read;
    bool key_selected;
    bool key_read;
    bool key_expect_register;
    uint8_t key_ptr;
    uint8_t key_regs[256];
    uint8_t key_events[10];
    unsigned key_head;
    unsigned key_count;
    uint8_t codec_tx[4];
    unsigned codec_tx_len;
    uint16_t codec_ptr;
    uint16_t codec_regs[128];
    uint16_t touch_state;
    bool touch_present;
    bool touch_selected;
    unsigned codec_rx_count;
    unsigned codec_rx_phase;
} PlayRTI2CBus;

typedef struct PlayRTADC {
    MemoryRegion mr;
    struct PlayRTMachine *machine;
    unsigned index;
    uint16_t result;
    uint8_t sampled_mux;
    uint8_t sampled_axis;
    uint32_t regs[24];
} PlayRTADC;

#define SYNTH_PAD_COUNT 60
#define SYNTH_PANEL_READY (1u << 8)
#define SYNTH_PANEL_RESET (1u << 11)
#define SYNTH_PANEL_IRQ 82

typedef struct PlayRTLPSPI {
    MemoryRegion mr;
    uint32_t regs[32];
    uint32_t rx[32];
    unsigned rx_head;
    unsigned rx_count;
    unsigned log_count;
    bool cs_active;
    unsigned transaction_byte;
    uint32_t transaction_addr;
    bool transaction_write;
    uint8_t *eve_mem;
    unsigned swaps;
    unsigned eve_log_count;
    unsigned eve_cmd_updates;
    uint16_t eve_cmd_read;
    uint16_t eve_dl_offset;
    QEMUTimer *eve_swap_timer;
    int64_t eve_scanout_origin;
    uint16_t eve_pending_dl;
    bool trace_cs;
    uint8_t (*transfer)(struct PlayRTLPSPI *spi, uint8_t byte);
} PlayRTLPSPI;

#include "synth-panel-boot.inc"

typedef struct SynthPanel {
    SynthPanelBoot boot;
    PlayRTLPSPI spi;
    QEMUTimer *ready_timer;
    uint8_t pads[SYNTH_PAD_COUNT];
    uint8_t snapshot[SYNTH_PAD_COUNT];
    uint8_t leds[SYNTH_PAD_COUNT][3];
    uint8_t command;
    unsigned position;
    uint8_t led_request[4];
    uint16_t knob_adc[15][2];
    uint64_t keyboard_pads;
    uint64_t latched_pads;
    QEMUTimer *touch_timer;
    QEMUTimer *encoder_push_timer;
    bool encoder_push;
    bool rotary_dragged;
    int64_t next_knob_step_ms;
    int pending_knob;
    int pending_steps;
    bool ready;
} SynthPanel;

typedef struct PlayRTMachine {
    MachineState parent;
    ARMv7MState armv7m;
    MemoryRegion qspi;
    MemoryRegion itcm;
    MemoryRegion boot_alias;
    MemoryRegion dtcm;
    MemoryRegion ocram;
    MemoryRegion sdram;
    MemoryRegion osc;
    MemoryRegion misc0;
    MemoryRegion analog;
    uint32_t analog_regs[18];
    MemoryRegion ccm;
    uint32_t ccm_regs[0x90 / 4];
    MemoryRegion iomuxc_gpr;
    MemoryRegion synth_iomuxc;
    uint32_t iomuxc_gpr_regs[0x48 / 4];
    MemoryRegion semc;
    uint32_t semc_regs[64];
    bool semc_ip_done;
    bool semc_ip_error;
    unsigned semc_ip_stage;
    MemoryRegion dcdc;
    uint32_t dcdc_regs[4];
    MemoryRegion usb1;
    uint32_t usb1_regs[0x200 / 4];
    qemu_irq usb1_irq;
    QEMUTimer *usb1_host_timer;
    bool usb1_host_present;
    bool usb1_host_reset_sent;
    bool usb1_host_setup_sent;
    unsigned usb1_host_stage;
    uint32_t usb1_host_ep0_done;
    bool usb1_host_configured;
    uint8_t usb1_device_descriptor[18];
    bool usb1_device_descriptor_seen;
    CharFrontend usb1_chr;
    uint8_t usb1_midi_rx[64];
    unsigned usb1_midi_rx_count;
    PlayMidiUart midi;
    PlaySDController usdhc1;
    PlayDWT dwt;
    MemoryRegion gpt1;
    uint32_t gpt1_cr;
    uint32_t gpt1_pr;
    uint32_t gpt1_sr;
    uint32_t gpt1_ir;
    uint32_t gpt1_ocr1;
    QEMUTimer *gpt1_compare_timer;
    uint32_t gpt1_base_count;
    int64_t gpt1_base_ns;
    PlayRTI2CBus i2c[2];
    PlayRTADC adc[2];
    MemoryRegion enc1;
    uint16_t enc1_regs[0x28 / 2];
    uint32_t enc1_position;
    uint32_t enc1_snapshot;
    unsigned enc1_sample_logs;
    PlayRTLPSPI lpspi3;
    SynthPanel synth_panel;
    MemoryRegion dma;
    uint8_t dma_regs[0x1400];
    QEMUTimer *audio_dma_timer;
    int64_t audio_next_ns;
    qemu_irq audio_dma_irq;
    AudioBackend *audio_be;
    SWVoiceOut *audio_voice;
    PlayAudioQueue audio_queue;
    Notifier audio_exit;
    bool audio_second_half;
    unsigned audio_irqs;
    QEMUTimer *led_dma_timer;
    qemu_irq led_dma_irq;
    unsigned led_frames;
    MemoryRegion gpio1;
    uint32_t gpio1_regs[36];
    MemoryRegion gpio2;
    uint32_t gpio2_regs[36];
    MemoryRegion gpio3;
    uint32_t gpio3_regs[36];
    QemuInputHandlerState *input_handler;
    int pointer_x;
    int pointer_y;
    uint8_t held_code;
    uint8_t held_button;
    unsigned held_bus;
    bool latched_pad[2][128];
    uint16_t latched_buttons;
    bool shift_down;
    bool is_plus;
    bool direct_button12_down;
    bool gesture_active;
    int gesture_x, gesture_y, gesture_steps, gesture_knob, gesture_direction;
    unsigned button_sample_logs;
    uint8_t knob_phase[15];
    int last_knob;
    unsigned knob_sample_logs;
} PlayRTMachine;

#define TYPE_PLAY_K66_MACHINE MACHINE_TYPE_NAME("play-k66")
OBJECT_DECLARE_SIMPLE_TYPE(PlayK66Machine, PLAY_K66_MACHINE)
#define TYPE_PLAY_RT_MACHINE MACHINE_TYPE_NAME("play-rt")
#define TYPE_SYNTH_MACHINE MACHINE_TYPE_NAME("synth")
#define SYNTH_IMAGE_BASE 0x60040000u
#define TYPE_PLAY_PLUS_MACHINE MACHINE_TYPE_NAME("play-plus")

static void play_ram(MemoryRegion *region, const char *name,
                     hwaddr base, uint64_t bytes)
{
    memory_region_init_ram(region, NULL, name, bytes, &error_fatal);
    memory_region_add_subregion(get_system_memory(), base, region);
}

/* Both boards use a 31250-baud MIDI DIN UART.  -serial supplies a raw byte
 * stream: QEMU's chardev handles the host transport while these registers
 * retain the status and interrupt behavior expected by the stock drivers. */
static void play_midi_irq(PlayMidiUart *s)
{
    bool receive = s->rx_count && (s->ctrl & (s->rt ? 0x200000 : 0x20));
    bool transmit = s->ctrl & (s->rt ? 0x800000 : 0x80);
    qemu_set_irq(s->irq, receive || transmit);
}

static int play_midi_can_receive(void *opaque)
{
    PlayMidiUart *s = opaque;
    return sizeof(s->rx) - s->rx_count;
}

static void play_midi_receive(void *opaque, const uint8_t *buf, int size)
{
    PlayMidiUart *s = opaque;

    for (int i = 0; i < size && s->rx_count < sizeof(s->rx); i++) {
        s->rx[(s->rx_head + s->rx_count++) % sizeof(s->rx)] = buf[i];
    }
    play_midi_irq(s);
}

static uint8_t play_midi_pop(PlayMidiUart *s)
{
    uint8_t value = 0;

    if (s->rx_count) {
        value = s->rx[s->rx_head];
        s->rx_head = (s->rx_head + 1) % sizeof(s->rx);
        s->rx_count--;
        if (s->chr.chr) {
            qemu_chr_fe_accept_input(&s->chr);
        }
    }
    play_midi_irq(s);
    return value;
}

static void play_midi_transmit(PlayMidiUart *s, uint8_t value)
{
    if (s->chr.chr) {
        qemu_chr_fe_write_all(&s->chr, &value, 1);
    }
    play_midi_irq(s);
}

static uint64_t play_midi_read(void *opaque, hwaddr offset, unsigned size)
{
    PlayMidiUart *s = opaque;

    if (s->rt) {
        switch (offset) {
        case 0x00: return 0x04010003; /* VERID */
        case 0x04: return 0;          /* one-byte FIFOs */
        case 0x10: return s->baud;
        case 0x14: return 0xc00000 | (s->rx_count ? 0x200000 : 0);
        case 0x18: return s->ctrl;
        case 0x1c: return play_midi_pop(s);
        case 0x28: return s->fifo;
        case 0x2c: return (s->water & 0x00ff00ff) |
                          (MIN(s->rx_count, 255u) << 24);
        default: return 0;
        }
    }
    switch (offset) {
    case 0x02: return 0;             /* C1: 8N1 */
    case 0x03: return s->ctrl;
    case 0x04: return 0xc0 | (s->rx_count ? 0x20 : 0); /* S1 */
    case 0x07: return play_midi_pop(s);
    default: return 0;
    }
}

static void play_midi_write(void *opaque, hwaddr offset, uint64_t value,
                            unsigned size)
{
    PlayMidiUart *s = opaque;

    if (s->rt) {
        switch (offset) {
        case 0x08:
            if (value & 2) {
                s->rx_count = 0;
                s->rx_head = 0;
                s->ctrl = 0;
            }
            break;
        case 0x10: s->baud = value; break;
        case 0x18: s->ctrl = value; break;
        case 0x1c: play_midi_transmit(s, value); break;
        case 0x28: s->fifo = value; break;
        case 0x2c: s->water = value; break;
        default: break;
        }
    } else {
        if (offset == 0x03) {
            s->ctrl = value;
        } else if (offset == 0x07) {
            play_midi_transmit(s, value);
        }
    }
    play_midi_irq(s);
}

static const MemoryRegionOps play_midi_k66_ops = {
    .read = play_midi_read, .write = play_midi_write,
    .endianness = DEVICE_LITTLE_ENDIAN,
    .valid.min_access_size = 1, .valid.max_access_size = 1,
};

static const MemoryRegionOps play_midi_rt_ops = {
    .read = play_midi_read, .write = play_midi_write,
    .endianness = DEVICE_LITTLE_ENDIAN,
    .valid.min_access_size = 4, .valid.max_access_size = 4,
};

static void play_midi_init(PlayMidiUart *s, MachineState *machine,
                           DeviceState *core, bool rt)
{
    s->rt = rt;
    s->irq = qdev_get_gpio_in(core, rt ? 23 : 66);
    memory_region_init_io(&s->mr, OBJECT(machine),
                          rt ? &play_midi_rt_ops : &play_midi_k66_ops,
                          s, rt ? "play-rt.lpuart4" : "play-k66.uart4",
                          rt ? 0x30 : 0x10);
    memory_region_add_subregion_overlap(get_system_memory(),
                                        rt ? 0x40190000 : 0x400ea000,
                                        &s->mr, 1);
    if (serial_hd(0)) {
        qemu_chr_fe_init(&s->chr, serial_hd(0), &error_fatal);
        qemu_chr_fe_set_handlers(&s->chr, play_midi_can_receive,
                                 play_midi_receive, NULL, NULL, s, NULL, true);
    }
}

static uint32_t play_eve_dl_word(const uint8_t *mem, unsigned word)
{
    unsigned addr = 0x300000 + word * 4;
    return mem[addr] | ((uint32_t)mem[addr + 1] << 8) |
           ((uint32_t)mem[addr + 2] << 16) |
           ((uint32_t)mem[addr + 3] << 24);
}

static uint32_t play_eve_cmd_word(const uint8_t *mem, uint16_t pos)
{
    unsigned addr = 0x308000 + (pos & 0xffc);
    return mem[addr] | ((uint32_t)mem[addr + 1] << 8) |
           ((uint32_t)mem[addr + 2] << 16) |
           ((uint32_t)mem[addr + 3] << 24);
}

static uint32_t play_eve_ram_word(const uint8_t *mem, uint32_t addr)
{
    if (addr > 1 * MiB - 4) {
        return 0;
    }
    return mem[addr] | ((uint32_t)mem[addr + 1] << 8) |
           ((uint32_t)mem[addr + 2] << 16) |
           ((uint32_t)mem[addr + 3] << 24);
}

static void play_eve_emit_dl(uint8_t *mem, uint16_t *offset, uint32_t word)
{
    unsigned addr = 0x300000 + *offset;

    if (*offset > 8 * KiB - 4) {
        return;
    }
    for (unsigned i = 0; i < 4; i++) {
        mem[addr + i] = word >> (i * 8);
    }
    *offset += 4;
}

static void play_eve_write_snapshot(const uint8_t *mem, uint16_t dl_bytes,
                                    const char *path)
{
    FILE *file;
    uint8_t size[4];

    file = fopen(path, "wb");
    if (!file) {
        qemu_log_mask(LOG_UNIMP, "play.eve: cannot write snapshot %s\n", path);
        return;
    }
    for (unsigned i = 0; i < 4; i++) {
        size[i] = dl_bytes >> (8 * i);
    }
    if (fwrite("PEVE0001", 1, 8, file) != 8 ||
        fwrite(size, 1, sizeof(size), file) != sizeof(size) ||
        fwrite(mem, 1, 1 * MiB, file) != 1 * MiB ||
        fwrite(mem + 0x300000, 1, 8 * KiB, file) != 8 * KiB) {
        qemu_log_mask(LOG_UNIMP, "play.eve: incomplete snapshot %s\n", path);
    }
    fclose(file);
}

static void play_eve_snapshot(const uint8_t *mem, uint16_t dl_bytes,
                              unsigned swap)
{
    const char *prefix = getenv("PLAY_EVE_SNAPSHOT");
    const char *max_text = getenv("PLAY_EVE_SNAPSHOT_MAX");
    unsigned max_swap = max_text ? MIN(strtoul(max_text, NULL, 10), 32ul) : 2;

    if (!prefix || !*prefix) {
        return;
    }
    if (swap >= 2 && swap <= max_swap) {
        g_autofree char *path = g_strdup_printf("%s.swap%u.peve", prefix,
                                                swap);
        play_eve_write_snapshot(mem, dl_bytes, path);
    }
    if (getenv("PLAY_EVE_SNAPSHOT_LATEST")) {
        g_autofree char *path = g_strdup_printf("%s.latest.peve", prefix);
        g_autofree char *temporary = g_strdup_printf("%s.tmp", path);

        play_eve_write_snapshot(mem, dl_bytes, temporary);
        if (rename(temporary, path) != 0) {
            qemu_log_mask(LOG_UNIMP, "play.eve: cannot publish %s\n", path);
        }
    }
}

/* Keep decoded LED colors separate from EVE display snapshots. */
static void play_led_snapshot(hwaddr source)
{
    const char *prefix = getenv("PLAY_EVE_SNAPSHOT");
    uint8_t wire[322 * 24];
    uint8_t rgb[322 * 3];
    g_autofree char *path = NULL;
    g_autofree char *temporary = NULL;
    FILE *file;

    if ((!prefix || !*prefix) && !play_skin) {
        return;
    }
    cpu_physical_memory_read(source, wire, sizeof(wire));
    if (getenv("PLAY_LED_RAW") && memchr(wire, 0x07, sizeof(wire))) {
        g_autofree char *raw_path = g_strdup_printf("%s.active.pwire", prefix);
        FILE *raw = fopen(raw_path, "wb");
        if (raw) {
            fwrite(wire, 1, sizeof(wire), raw);
            fclose(raw);
        }
    }
    /* All three stock images encode 161 indexed outputs in three 16-byte
     * channel runs. The skin keeps a 322-entry overlay, so mirror each
     * indexed color into its two display slots. Physical RGB order remains
     * unverified; retain the raw channel order here. */
    for (unsigned led = 0; led < 161; led++) {
        uint8_t color[3] = {0};
        for (unsigned component = 0; component < 3; component++) {
            for (unsigned bit = 1; bit <= 8; bit++) {
                color[component] = (color[component] << 1) |
                    (wire[led * 48 + component * 16 + bit] == 0x07);
            }
        }
        for (unsigned copy = 0; copy < 2; copy++) {
            memcpy(&rgb[(led * 2 + copy) * 3], color, 3);
        }
    }
    play_skin_leds(play_skin, rgb);
    if (!prefix || !*prefix) {
        return;
    }
    path = g_strdup_printf("%s.latest.pled", prefix);
    temporary = g_strdup_printf("%s.tmp", path);
    file = fopen(temporary, "wb");
    if (!file) {
        return;
    }
    if (fwrite("PLED0001", 1, 8, file) == 8 &&
        fwrite(rgb, 1, sizeof(rgb), file) == sizeof(rgb)) {
        fclose(file);
        rename(temporary, path);
    } else {
        fclose(file);
        unlink(temporary);
    }
}

static void play_audio_flush(PlayAudioQueue *queue)
{
    while (queue->count && queue->voice) {
        size_t n = MIN(queue->count, sizeof(queue->data) - queue->read_pos);
        size_t written = audio_be_write(queue->backend, queue->voice,
                                        queue->data + queue->read_pos, n);
        if (!written) {
            break;
        }
        queue->read_pos = (queue->read_pos + written) % sizeof(queue->data);
        queue->count -= written;
    }
}

static void play_audio_callback(void *opaque, int free_bytes)
{
    PlayAudioQueue *queue = opaque;

    if (queue->started) {
        play_audio_flush(queue);
    }
}

static void play_audio_open(MachineState *machine, AudioBackend **backend,
                            SWVoiceOut **voice, PlayAudioQueue *queue)
{
    struct audsettings settings = {
        .freq = 44100,
        .nchannels = 2,
        .fmt = AUDIO_FORMAT_S16,
        .big_endian = false,
    };

    if (!machine->audiodev) {
        return;
    }
    if (getenv("PLAY_AUDIO_PREFILL")) {
        queue->prefill = MIN(strtoul(getenv("PLAY_AUDIO_PREFILL"), NULL, 10),
                             sizeof(queue->data));
    }
    *backend = audio_be_by_name(machine->audiodev, &error_fatal);
    *voice = audio_be_open_out(*backend, NULL, "play.out", queue,
                               play_audio_callback, &settings);
    queue->backend = *backend;
    queue->voice = *voice;
    if (!queue->prefill) {
        audio_be_set_active_out(*backend, *voice, true);
        queue->started = true;
    }
}

static void play_audio_emit(PlayAudioQueue *queue, hwaddr source, bool q31)
{
    uint8_t pcm[512];
    size_t tail;

    if (!queue->voice) {
        return;
    }
    if (q31) {
        uint8_t samples[2 * sizeof(pcm)];

        cpu_physical_memory_read(source, samples, sizeof(samples));
        for (unsigned i = 0; i < sizeof(pcm) / 2; ++i) {
            stw_le_p(pcm + 2 * i, ldl_le_p(samples + 4 * i) >> 16);
        }
    } else {
        cpu_physical_memory_read(source, pcm, sizeof(pcm));
    }
    queue->emitted += sizeof(pcm);
    if (getenv("PLAY_AUDIO_TRACE")) {
        int64_t now_us = g_get_monotonic_time();

        if (!queue->trace_start_us) {
            queue->trace_start_us = now_us;
            queue->trace_last_us = now_us;
        } else if (now_us - queue->trace_last_us >= 5000000) {
            double seconds = (now_us - queue->trace_start_us) / 1000000.0;
            fprintf(stderr, "play.audio: %.1fs emitted=%" PRIu64
                    " rate=%.0f bytes/s queued=%zu dropped=%" PRIu64 "\n",
                    seconds, queue->emitted, queue->emitted / seconds,
                    queue->count, queue->dropped);
            queue->trace_last_us = now_us;
        }
    }
    if (queue->started) {
        play_audio_flush(queue);
    }
    if (sizeof(queue->data) - queue->count < sizeof(pcm)) {
        size_t drop = sizeof(pcm) - (sizeof(queue->data) - queue->count);
        queue->read_pos = (queue->read_pos + drop) % sizeof(queue->data);
        queue->count -= drop;
        queue->dropped += drop;
    }
    tail = (queue->read_pos + queue->count) % sizeof(queue->data);
    size_t first = MIN(sizeof(pcm), sizeof(queue->data) - tail);
    memcpy(queue->data + tail, pcm, first);
    memcpy(queue->data, pcm + first, sizeof(pcm) - first);
    queue->count += sizeof(pcm);
    if (!queue->started && queue->count >= queue->prefill) {
        audio_be_set_active_out(queue->backend, queue->voice, true);
        queue->started = true;
    }
    if (queue->started) {
        play_audio_flush(queue);
    }
}

static void play_k66_audio_exit(Notifier *notifier, void *data)
{
    PlayK66Machine *s = container_of(notifier, PlayK66Machine, audio_exit);

    if (s->audio_voice) {
        audio_be_close_out(s->audio_be, s->audio_voice);
        s->audio_voice = NULL;
    }
}

static void play_rt_audio_exit(Notifier *notifier, void *data)
{
    PlayRTMachine *s = container_of(notifier, PlayRTMachine, audio_exit);

    if (s->audio_voice) {
        audio_be_close_out(s->audio_be, s->audio_voice);
        s->audio_voice = NULL;
    }
}

static void play_eve_present(uint8_t *mem, uint16_t dl_offset, unsigned *swaps,
                             const char *name)
{
    (*swaps)++;
    play_skin_eve_swap(play_skin, mem, dl_offset);
    play_eve_snapshot(mem, dl_offset, *swaps);
    qemu_log_mask(LOG_UNIMP, "%s: display swap %u (CMD_SWAP, DL bytes %u)\n",
                  name, *swaps, dl_offset);
    if (*swaps <= 3) {
        qemu_log_mask(LOG_UNIMP, "%s: DL %08x %08x %08x %08x\n", name,
                      play_eve_dl_word(mem, 0), play_eve_dl_word(mem, 1),
                      play_eve_dl_word(mem, 2), play_eve_dl_word(mem, 3));
    }
}

static bool synth_eve_queue_swap(PlayRTLPSPI *spi, uint16_t dl_offset)
{
    const uint8_t *mem = spi->eve_mem;
    uint32_t frequency = ldl_le_p(mem + 0x30200c);
    uint64_t clocks = (uint64_t)lduw_le_p(mem + 0x30202c) *
                      lduw_le_p(mem + 0x302040) * mem[0x302070];

    if (!frequency || !clocks) {
        return false;
    }
    int64_t frame_ns = MAX(1, clocks * NANOSECONDS_PER_SECOND / frequency);
    int64_t now = qemu_clock_get_ns(QEMU_CLOCK_VIRTUAL);
    int64_t elapsed = now - spi->eve_scanout_origin;
    spi->eve_pending_dl = dl_offset;
    spi->eve_mem[0x302054] = 2; /* REG_DLSWAP: swap at the next frame. */
    timer_mod_ns(spi->eve_swap_timer, now + frame_ns - elapsed % frame_ns);
    return true;
}

static void play_eve_process_cmd(uint8_t *mem, uint16_t *read_pos,
                                 uint16_t write_pos, uint16_t *dl_offset,
                                 unsigned *swaps, const char *name,
                                 PlayRTLPSPI *spi)
{
    unsigned limit = 1024;
    static uint32_t font_addr[32];
    static uint32_t font_first[32];
    static bool font_set[32];
    /* FT81x coprocessor bitmap matrix, in pixel coordinates. */
    static double matrix[6] = {1, 0, 0, 0, 1, 0};

    while (*read_pos != write_pos && limit--) {
        unsigned available = (write_pos - *read_pos) & 0xfff;
        if (available < 4) {
            break;
        }
        uint32_t word = play_eve_cmd_word(mem, *read_pos);
        if (spi && spi->eve_swap_timer && timer_pending(spi->eve_swap_timer) &&
            (word == 0xffffff00 || word == 0xffffff01)) {
            /* CMD_DLSTART waits for the current display list to scan out. */
            break;
        }
        unsigned needed = 4;
        switch (word) {
        case 0xffffff1d: /* CMD_MEMCPY */
        case 0xffffff1b: /* CMD_MEMSET */
        case 0xffffff3b: /* CMD_SETFONT2 */
        case 0xffffff43: /* CMD_SETBITMAP */
            needed = 16;
            break;
        case 0xffffff1e: /* CMD_APPEND */
        case 0xffffff1c: /* CMD_MEMZERO */
        case 0xffffff27: /* CMD_TRANSLATE */
        case 0xffffff28: /* CMD_SCALE */
            needed = 12;
            break;
        case 0xffffff29: /* CMD_ROTATE */
            needed = 8;
            break;
        case 0xffffff0c: { /* CMD_TEXT has a padded NUL string. */
            needed = 0;
            if (available >= 16) {
                for (unsigned i = 12; i < available && i < 268; i++) {
                    if (!mem[0x308000 + ((*read_pos + i) & 0xfff)]) {
                        needed = (i + 4) & ~3u;
                        break;
                    }
                }
            }
            break;
        }
        default:
            break;
        }
        if (!needed || available < needed) {
            break;
        }
        *read_pos = (*read_pos + 4) & 0xfff;
        if (word == 0xffffff00) { /* CMD_DLSTART */
            *dl_offset = 0;
        } else if (word == 0xffffff26) { /* CMD_LOADIDENTITY */
            matrix[0] = matrix[4] = 1;
            matrix[1] = matrix[2] = matrix[3] = matrix[5] = 0;
        } else if (word == 0xffffff27) { /* CMD_TRANSLATE: 16.16 pixels */
            double x = (int32_t)play_eve_cmd_word(mem, *read_pos) / 65536.0;
            double y = (int32_t)play_eve_cmd_word(mem, (*read_pos + 4) & 0xfff) / 65536.0;
            *read_pos = (*read_pos + 8) & 0xfff;
            matrix[2] += matrix[0] * x + matrix[1] * y;
            matrix[5] += matrix[3] * x + matrix[4] * y;
        } else if (word == 0xffffff28) { /* CMD_SCALE: 16.16 factors */
            double x = (int32_t)play_eve_cmd_word(mem, *read_pos) / 65536.0;
            double y = (int32_t)play_eve_cmd_word(mem, (*read_pos + 4) & 0xfff) / 65536.0;
            *read_pos = (*read_pos + 8) & 0xfff;
            matrix[0] *= x; matrix[3] *= x;
            matrix[1] *= y; matrix[4] *= y;
        } else if (word == 0xffffff29) { /* CMD_ROTATE: 65536 units/rev */
            double angle = (int32_t)play_eve_cmd_word(mem, *read_pos) *
                           (2.0 * M_PI / 65536.0);
            *read_pos = (*read_pos + 4) & 0xfff;
            double co = cos(angle), si = sin(angle);
            double a = matrix[0], b = matrix[1];
            double d = matrix[3], e = matrix[4];
            matrix[0] = a * co + b * si;
            matrix[1] = b * co - a * si;
            matrix[3] = d * co + e * si;
            matrix[4] = e * co - d * si;
        } else if (word == 0xffffff2a) { /* CMD_SETMATRIX */
            static const unsigned op[6] = {21, 22, 23, 24, 25, 26};
            for (unsigned i = 0; i < 6; i++) {
                unsigned mask = (i == 2 || i == 5) ? 0xffffffu : 0x1ffffu;
                play_eve_emit_dl(mem, dl_offset, (op[i] << 24) |
                                 ((uint32_t)lround(matrix[i] * 256) & mask));
            }
        } else if (word == 0xffffff01) { /* CMD_SWAP */
            if (!spi || !spi->eve_swap_timer || !synth_eve_queue_swap(spi, *dl_offset)) {
                play_eve_present(mem, *dl_offset, swaps, name);
            }
        } else if (word == 0xffffff1d) { /* CMD_MEMCPY */
            uint32_t dst = play_eve_cmd_word(mem, *read_pos);
            uint32_t src = play_eve_cmd_word(mem, (*read_pos + 4) & 0xfff);
            uint32_t bytes = play_eve_cmd_word(mem, (*read_pos + 8) & 0xfff);
            *read_pos = (*read_pos + 12) & 0xfff;
            if (dst < 4 * MiB && src < 4 * MiB &&
                bytes <= 4 * MiB - dst && bytes <= 4 * MiB - src) {
                memmove(mem + dst, mem + src, bytes);
            }
        } else if (word == 0xffffff1e) { /* CMD_APPEND */
            uint32_t src = play_eve_cmd_word(mem, *read_pos);
            uint32_t bytes = play_eve_cmd_word(mem, (*read_pos + 4) & 0xfff);
            *read_pos = (*read_pos + 8) & 0xfff;
            if (src < 4 * MiB && bytes <= 4 * MiB - src &&
                bytes <= 8 * KiB - *dl_offset) {
                memcpy(mem + 0x300000 + *dl_offset, mem + src, bytes);
                *dl_offset += bytes;
            }
        } else if (word == 0xffffff1c) { /* CMD_MEMZERO */
            uint32_t dst = play_eve_cmd_word(mem, *read_pos);
            uint32_t bytes = play_eve_cmd_word(mem, (*read_pos + 4) & 0xfff);
            *read_pos = (*read_pos + 8) & 0xfff;
            if (dst < 4 * MiB && bytes <= 4 * MiB - dst) {
                memset(mem + dst, 0, bytes);
            }
        } else if (word == 0xffffff1b) { /* CMD_MEMSET */
            uint32_t dst = play_eve_cmd_word(mem, *read_pos);
            uint8_t value = play_eve_cmd_word(mem, (*read_pos + 4) & 0xfff);
            uint32_t bytes = play_eve_cmd_word(mem, (*read_pos + 8) & 0xfff);
            *read_pos = (*read_pos + 12) & 0xfff;
            if (dst < 4 * MiB && bytes <= 4 * MiB - dst) {
                memset(mem + dst, value, bytes);
            }
        } else if (word == 0xffffff3b) { /* CMD_SETFONT2. */
            unsigned handle = play_eve_cmd_word(mem, *read_pos) & 31;
            font_addr[handle] = play_eve_cmd_word(mem, (*read_pos + 4) & 0xfff);
            font_first[handle] = play_eve_cmd_word(mem, (*read_pos + 8) & 0xfff);
            font_set[handle] = true;
            uint32_t fa = font_addr[handle];
            if (fa < 1 * MiB - 0x94) {
                unsigned fmt = play_eve_ram_word(mem, fa + 0x80);
                unsigned stride = play_eve_ram_word(mem, fa + 0x84);
                unsigned width = play_eve_ram_word(mem, fa + 0x88);
                unsigned height = play_eve_ram_word(mem, fa + 0x8c);
                unsigned source = play_eve_ram_word(mem, fa + 0x90);
                if (fmt <= 7 && stride <= 1023 && width <= 511 &&
                    height <= 511 && source < 1 * MiB) {
                    source = (source - font_first[handle] * stride * height) &
                             0x3fffff;
                    play_skin_set_font(play_skin, handle, source, fmt,
                                       stride, width, height);
                }
            }
            *read_pos = (*read_pos + 12) & 0xfff;
        } else if (word == 0xffffff43) { /* CMD_SETBITMAP. */
            *read_pos = (*read_pos + 12) & 0xfff;
        } else if (word == 0xffffff0c) { /* CMD_TEXT: x/y, font/options, NUL string. */
            uint32_t xy = play_eve_cmd_word(mem, *read_pos);
            uint32_t font_options = play_eve_cmd_word(mem, (*read_pos + 4) & 0xfff);
            char label[256] = {0};
            uint16_t string_pos = (*read_pos + 8) & 0xfff;
            static unsigned text_logs;
            for (unsigned i = 0; i < sizeof(label) - 1; i++) {
                char ch = mem[0x308000 + ((string_pos + i) & 0xfff)];
                if (!ch) {
                    break;
                }
                label[i] = ch;
            }
            if (text_logs++ < 60) {
                qemu_log_mask(LOG_UNIMP,
                              "%s: CMD_TEXT x=%u y=%u font=%u opts=%u text=%s\n",
                              name, xy & 0xffff, xy >> 16,
                              font_options & 0xffff, font_options >> 16,
                              label);
            }
            unsigned font = font_options & 31;
            uint32_t fa = font_addr[font];
            if (font_set[font] && fa < 1 * MiB - 256) {
                unsigned fmt = play_eve_ram_word(mem, fa + 0x80);
                unsigned stride = play_eve_ram_word(mem, fa + 0x84);
                unsigned width = play_eve_ram_word(mem, fa + 0x88);
                unsigned height = play_eve_ram_word(mem, fa + 0x8c);
                unsigned source = play_eve_ram_word(mem, fa + 0x90);
                int x = (int16_t)xy;
                int y = (int16_t)(xy >> 16);
                unsigned opts = font_options >> 16;
                int total = 0;
                for (const unsigned char *p = (void *)label; *p; p++) {
                    total += mem[fa + *p];
                }
                if (opts & 2048) { /* OPT_RIGHTX */
                    x -= total;
                } else if (opts & 512) { /* OPT_CENTERX */
                    x -= total / 2;
                }
                if (opts & 1024) { /* OPT_CENTERY */
                    y -= height / 2;
                }
                if (fmt <= 7 && stride <= 1023 && width <= 511 &&
                    height <= 511 && source < 1 * MiB) {
                    play_eve_emit_dl(mem, dl_offset, 0x05000000 | font);
                    /* CMD_TEXT resolves firstchar while producing glyph
                     * vertices. Keep its bitmap source at the glyph base;
                     * direct VERTEX2II uses the persistent SETFONT2 handle. */
                    play_eve_emit_dl(mem, dl_offset, 0x01000000 | source);
                    play_eve_emit_dl(mem, dl_offset, 0x07000000 |
                                     (fmt << 19) | (stride << 9) | height);
                    play_eve_emit_dl(mem, dl_offset, 0x08000000 |
                                     (width << 9) | height);
                    play_eve_emit_dl(mem, dl_offset, 0x1f000001);
                    for (const unsigned char *p = (void *)label; *p; p++) {
                        if (*p >= font_first[font] &&
                            *p - font_first[font] <= 127 &&
                            x >= 0 && x <= 511 && y >= 0 && y <= 511) {
                            play_eve_emit_dl(mem, dl_offset, 0x80000000 |
                                             ((uint32_t)x << 21) |
                                             ((uint32_t)y << 12) |
                                             (font << 7) |
                                             (*p - font_first[font]));
                        }
                        x += mem[fa + *p];
                    }
                    play_eve_emit_dl(mem, dl_offset, 0x21000000);
                    /* CMD_TEXT leaves the SETFONT2 handle available for
                     * subsequent direct VERTEX2II glyphs (including the
                     * stock firmware's rotated side labels). */
                    unsigned adjusted = (source - font_first[font] *
                                         stride * height) & 0x3fffff;
                    play_eve_emit_dl(mem, dl_offset, 0x01000000 | adjusted);
                }
            } else if (font >= 16u && font <= 31u) {
                /* The FT81x supplies these fonts from ROM. The panel draws
                 * their glyphs from QEMU's built-in VGA font approximation;
                 * the sentinel source keeps custom RAM_G handles distinct. */
                int x = (int16_t)xy;
                int y = (int16_t)(xy >> 16);
                unsigned opts = font_options >> 16;
                unsigned width = play_rom_font_width(font);
                unsigned height = play_rom_font_height(font);
                unsigned length = strlen(label);
                if (opts & 2048) x -= length * width;
                else if (opts & 512) x -= length * width / 2u;
                if (opts & 1024) y -= height / 2u;
                play_eve_emit_dl(mem, dl_offset, 0x05000000u | font);
                play_eve_emit_dl(mem, dl_offset,
                                 0x01000000u | PLAY_ROM_FONT_SOURCE);
                play_eve_emit_dl(mem, dl_offset, 0x1f000001u);
                for (const unsigned char *p = (void *)label; *p; ++p) {
                    if (x >= 0 && x <= 511 && y >= 0 && y <= 511) {
                        play_eve_emit_dl(mem, dl_offset, 0x80000000u |
                                         ((uint32_t)x << 21) |
                                         ((uint32_t)y << 12) |
                                         (font << 7) | (*p & 127u));
                    }
                    x += width;
                }
                play_eve_emit_dl(mem, dl_offset, 0x21000000u);
            }
            *read_pos = (*read_pos + 8) & 0xfff;
            for (unsigned i = 0; i < 256 && *read_pos != write_pos; i++) {
                uint32_t chars = play_eve_cmd_word(mem, *read_pos);
                *read_pos = (*read_pos + 4) & 0xfff;
                if ((chars & 0xff) == 0 || (chars & 0xff00) == 0 ||
                    (chars & 0xff0000) == 0 || (chars & 0xff000000) == 0) {
                    break;
                }
            }
        } else if ((word & 0xffffff00) == 0xffffff00) {
            qemu_log_mask(LOG_UNIMP, "%s: unhandled CMD 0x%08x\n",
                          name, word);
        } else if (*dl_offset < 8 * KiB) {
            play_eve_emit_dl(mem, dl_offset, word);
        }
        /* REG_CMD_DL lets the guest measure coprocessor-generated DL data. */
        for (unsigned i = 0; i < 4; i++) {
            mem[0x302100 + i] = *dl_offset >> (8 * i);
        }
    }
    mem[0x3020f8] = *read_pos;
    mem[0x3020f9] = *read_pos >> 8;
    mem[0x3020fa] = 0;
    mem[0x3020fb] = 0;
}

/* FT81x REG_CMDB_WRITE is a byte stream into the same RAM_CMD ring. The
 * controller owns REG_CMD_WRITE and consumes complete commands as they
 * arrive; REG_CMDB_SPACE reports the ring's remaining room. */
static void play_eve_set_command_space(uint8_t *mem, uint16_t read_pos,
                                       uint16_t write_pos)
{
    stl_le_p(mem + 0x302574, 4092 - ((write_pos - read_pos) & 0xfff));
}

static void play_eve_cmdb_byte(uint8_t *mem, uint16_t *read_pos,
                               uint16_t *dl_offset, unsigned *swaps,
                               const char *name, uint32_t address,
                               uint8_t value, PlayRTLPSPI *spi)
{
    unsigned index = address - 0x302578;
    uint16_t write_pos = mem[0x3020fc] | (mem[0x3020fd] << 8);
    mem[0x308000 + ((write_pos + index) & 0xfff)] = value;
    if (index != 3) {
        return;
    }
    write_pos = (write_pos + 4) & 0xfff;
    mem[0x3020fc] = write_pos;
    mem[0x3020fd] = write_pos >> 8;
    play_eve_process_cmd(mem, read_pos, write_pos, dl_offset, swaps, name, spi);
    play_eve_set_command_space(mem, *read_pos, write_pos);
}

static uint64_t play_k66_mcg_read(void *opaque, hwaddr offset, unsigned size)
{
    PlayK66Machine *s = opaque;

    if (offset == 6) {
        uint8_t status = 0x02; /* OSCINIT0 */
        uint8_t clks = (s->mcg_regs[0] >> 6) & 3;

        status |= clks == 2 ? 0x08 :
                  (s->mcg_regs[5] & 0x40 ? 0x0c : 0x00);
        if (s->mcg_regs[5] & 0x40) {
            status |= 0x60; /* PLLST and LOCK0 */
        }
        return status;
    }
    return s->mcg_regs[offset];
}

static void play_k66_mcg_write(void *opaque, hwaddr offset,
                               uint64_t value, unsigned size)
{
    PlayK66Machine *s = opaque;
    if (offset != 6) {
        s->mcg_regs[offset] = value;
    }
}

static const MemoryRegionOps play_k66_mcg_ops = {
    .read = play_k66_mcg_read,
    .write = play_k66_mcg_write,
    .endianness = DEVICE_NATIVE_ENDIAN,
    .valid.min_access_size = 1,
    .valid.max_access_size = 1,
};

static uint64_t play_k66_osc_read(void *opaque, hwaddr offset, unsigned size)
{
    PlayK66Machine *s = opaque;
    return s->osc_regs[offset];
}

static void play_k66_osc_write(void *opaque, hwaddr offset,
                               uint64_t value, unsigned size)
{
    PlayK66Machine *s = opaque;
    s->osc_regs[offset] = value;
}

static const MemoryRegionOps play_k66_osc_ops = {
    .read = play_k66_osc_read,
    .write = play_k66_osc_write,
    .endianness = DEVICE_NATIVE_ENDIAN,
    .valid.min_access_size = 1,
    .valid.max_access_size = 1,
};

static uint64_t play_k66_smc_read(void *opaque, hwaddr offset, unsigned size)
{
    PlayK66Machine *s = opaque;
    if (offset == 3) {
        return (s->smc_regs[1] & 0x60) == 0x60 ? 0x80 : 0x01;
    }
    return s->smc_regs[offset];
}

static void play_k66_smc_write(void *opaque, hwaddr offset,
                               uint64_t value, unsigned size)
{
    PlayK66Machine *s = opaque;
    s->smc_regs[offset] = value;
}

static const MemoryRegionOps play_k66_smc_ops = {
    .read = play_k66_smc_read,
    .write = play_k66_smc_write,
    .endianness = DEVICE_NATIVE_ENDIAN,
    .valid.min_access_size = 1,
    .valid.max_access_size = 1,
};

static uint64_t play_k66_ftfe_read(void *opaque, hwaddr offset,
                                    unsigned size)
{
    return 0x80; /* FSTAT.CCIF: flash controller idle. */
}

static void play_k66_ftfe_write(void *opaque, hwaddr offset,
                                 uint64_t value, unsigned size)
{
}

static const MemoryRegionOps play_k66_ftfe_ops = {
    .read = play_k66_ftfe_read,
    .write = play_k66_ftfe_write,
    .endianness = DEVICE_NATIVE_ENDIAN,
    .valid.min_access_size = 1,
    .valid.max_access_size = 1,
};

static uint64_t play_k66_i2c_read(void *opaque, hwaddr offset,
                                  unsigned size)
{
    PlayK66I2CBus *bus = opaque;

    if (offset == 3) { /* S: transfer complete and interrupt flag. */
        if (bus->status_read_count++ < 8) {
            qemu_log_mask(LOG_UNIMP,
                          "play-k66.i2c%u: S -> 0x%02x (C1=0x%02x)\n",
                          bus->index, bus->status, bus->regs[2]);
        }
        return bus->status;
    }
    if (offset == 4 && !(bus->regs[2] & 0x10)) {
        /* In receive mode, reading D clocks the following byte. */
        bus->status |= 0x82;
        if (bus->key_selected && bus->key_read) {
            if (bus->key_dummy_read) {
                bus->key_dummy_read = false;
            } else if (bus->key_ptr == 3) { /* KEY_LCK_EC. */
                if (!(bus->regs[2] & 0x20)) {
                    bus->key_selected = false;
                }
                return (bus->key_regs[3] & 0xf0) | bus->key_count;
            } else if (bus->key_ptr == 4 && bus->key_count) {
                uint8_t event = bus->key_events[bus->key_head];
                bus->key_head = (bus->key_head + 1) % 10;
                bus->key_count--;
                qemu_log_mask(LOG_UNIMP,
                              "play-k66.i2c%u: keypad event %02x\n",
                              bus->index, event);
                if (!(bus->regs[2] & 0x20)) {
                    bus->key_selected = false;
                }
                return event;
            } else {
                uint8_t byte = bus->key_regs[bus->key_ptr];
                if (!(bus->regs[2] & 0x20)) {
                    bus->key_selected = false;
                }
                return byte;
            }
        }
    }
    return bus->regs[offset];
}

static void play_k66_i2c_write(void *opaque, hwaddr offset,
                               uint64_t value, unsigned size)
{
    PlayK66I2CBus *bus = opaque;
    uint8_t old_c1 = bus->regs[2];

    if (offset == 3) { /* W1C IICIF and ARBL. */
        bus->status &= ~(value & 0x12);
    } else {
        bus->regs[offset] = value;
        if (offset == 2) {
            /* Kinetis C1.RSTA triggers a repeated START on each write and
             * clears in hardware. Keeping it latched made the next SDK
             * register read send its read address as TCA8418 register data. */
            bus->regs[offset] &= ~0x04u;
            if ((value & 0x20) && (!(old_c1 & 0x20) || (value & 0x04))) {
                bus->expect_address = true;
            }
            if (!(value & 0x20) && !bus->key_read) {
                bus->key_selected = false;
            }
            if (bus->key_selected && bus->key_read &&
                (old_c1 & 0x10) && !(value & 0x10)) {
                bus->key_dummy_read = true;
            }
            bus->status = (bus->status & ~0x20) |
                          ((value & 0x20) ? 0x20 : 0);
            if ((value & 0x80) && bus->enable_count++ < 4) {
                qemu_log_mask(LOG_UNIMP, "play-k66.i2c%u: enabled\n",
                              bus->index);
            }
        } else if (offset == 4) {
            if (bus->expect_address) {
                bus->expect_address = false;
                bus->key_selected = (value >> 1) == 0x34;
                bus->key_read = value & 1;
                if (bus->key_selected && !bus->key_read) {
                    bus->key_expect_register = true;
                }
            } else if (bus->key_selected && !bus->key_read) {
                if (bus->key_expect_register) {
                    bus->key_ptr = value;
                    bus->key_expect_register = false;
                } else if (bus->key_ptr == 2) { /* INT_STAT is W1C. */
                    bus->key_regs[2] &= ~value;
                    if (!bus->key_count) {
                        unsigned pin = 26 + (bus->index == 2);
                        bus->machine->gpio_e_regs[0x10 + pin / 8] |=
                            1u << (pin % 8);
                    }
                } else {
                    bus->key_regs[bus->key_ptr] = value;
                }
            }
            bus->status |= 0x82; /* TCF, IICIF; slave ACK. */
            if (bus->tx_count++ < 32) {
                qemu_log_mask(LOG_UNIMP, "play-k66.i2c%u: D <- 0x%02x\n",
                              bus->index,
                              (unsigned)value & 0xff);
            }
        }
    }
}

static const MemoryRegionOps play_k66_i2c_ops = {
    .read = play_k66_i2c_read,
    .write = play_k66_i2c_write,
    .endianness = DEVICE_NATIVE_ENDIAN,
    .valid.min_access_size = 1,
    .valid.max_access_size = 1,
};

static uint32_t play_k66_dma_reg(PlayK66Machine *s, unsigned offset,
                                 unsigned size)
{
    uint32_t value = 0;
    for (unsigned i = 0; i < size; i++) {
        value |= (uint32_t)s->dma_regs[offset + i] << (i * 8);
    }
    return value;
}

static void play_k66_dma_set(PlayK66Machine *s, unsigned offset,
                             uint32_t value, unsigned size)
{
    for (unsigned i = 0; i < size; i++) {
        s->dma_regs[offset + i] = value >> (i * 8);
    }
}

static void play_k66_audio_schedule(PlayK66Machine *s)
{
    if ((s->i2s_tcsr & 0x80000001) == 0x80000001 &&
        (play_k66_dma_reg(s, 0xc, 4) & 2) &&
        s->dmamux_regs[1] == 0x8d && !timer_pending(s->audio_timer)) {
        /* 256 16-bit samples = 128 stereo frames per half at 44.1 kHz. */
        if (!s->audio_next_ns) {
            s->audio_next_ns = qemu_clock_get_ns(QEMU_CLOCK_VIRTUAL) + 2902494;
        }
        timer_mod(s->audio_timer, s->audio_next_ns);
    }
}

static void play_k66_led_dma_complete(void *opaque)
{
    PlayK66Machine *s = opaque;
    uint32_t source = play_k66_dma_reg(s, 0x1000, 4);
    uint32_t dest = play_k66_dma_reg(s, 0x1010, 4);
    uint16_t count = play_k66_dma_reg(s, 0x101e, 2);

    if (dest != 0x4002c034 || count != 322 * 24) {
        return;
    }
    if (getenv("PLAY_LED_RAW") && s->led_frames == 0) {
        fprintf(stderr, "play-k66.led: SOFF=%d NBYTES=%u ATTR=0x%x\n",
                (int16_t)play_k66_dma_reg(s, 0x1004, 2),
                play_k66_dma_reg(s, 0x1008, 4),
                play_k66_dma_reg(s, 0x1006, 2));
    }
    play_led_snapshot(source);
    play_k66_dma_set(s, 0x1000, source + count, 4);
    play_k66_dma_set(s, 0x1016, 0, 2);
    play_k66_dma_set(s, 0x101c,
                     play_k66_dma_reg(s, 0x101c, 2) | 0x80, 2);
    play_k66_dma_set(s, 0x24, play_k66_dma_reg(s, 0x24, 4) | 1, 4);
    qemu_set_irq(s->dma0_irq, 1);
    if (s->led_frames++ < 4) {
        qemu_log_mask(LOG_UNIMP, "play-k66.led: DMA0 frame %u from 0x%08x\n",
                      s->led_frames, source);
    }
}

static void play_k66_audio_tick(void *opaque)
{
    PlayK66Machine *s = opaque;
    uint32_t src = play_k66_dma_reg(s, 0x1020, 4);
    uint32_t dst = play_k66_dma_reg(s, 0x1030, 4);
    uint32_t nbytes = play_k66_dma_reg(s, 0x1028, 4);

    if (dst != 0x4002f022 || nbytes != 2) {
        return;
    }
    play_audio_emit(&s->audio_queue, src, false);
    src += 512;
    if (s->audio_second_half) {
        src += (int32_t)play_k66_dma_reg(s, 0x102c, 4);
    }
    play_k66_dma_set(s, 0x1020, src, 4);
    play_k66_dma_set(s, 0x1036, s->audio_second_half ? 512 : 256, 2);
    s->audio_second_half = !s->audio_second_half;
    play_k66_dma_set(s, 0x24, play_k66_dma_reg(s, 0x24, 4) | 2, 4);
    qemu_set_irq(s->dma1_irq, 1);
    if (s->audio_irqs++ < 8) {
        qemu_log_mask(LOG_UNIMP, "play-k66.audio: DMA1 half interrupt %u\n",
                      s->audio_irqs);
    }
    s->audio_next_ns += 2902494;
    play_k66_audio_schedule(s);
}

static uint64_t play_k66_dma_read(void *opaque, hwaddr offset, unsigned size)
{
    PlayK66Machine *s = opaque;
    return play_k66_dma_reg(s, offset, size);
}

static void play_k66_dma_write(void *opaque, hwaddr offset,
                               uint64_t value, unsigned size)
{
    PlayK66Machine *s = opaque;
    if (offset == 0x1f) { /* CINT: acknowledge DMA channel interrupt. */
        uint32_t mask = (value & 0x40) ? UINT32_MAX : (1u << (value & 31));
        play_k66_dma_set(s, 0x24,
                         play_k66_dma_reg(s, 0x24, 4) & ~mask, 4);
        qemu_set_irq(s->dma0_irq, !!(play_k66_dma_reg(s, 0x24, 4) & 1));
        qemu_set_irq(s->dma1_irq, !!(play_k66_dma_reg(s, 0x24, 4) & 2));
    } else if (offset == 0x1b) { /* SERQ */
        play_k66_dma_set(s, 0xc,
                         play_k66_dma_reg(s, 0xc, 4) | (1u << (value & 31)), 4);
        if ((value & 31) == 0 && !timer_pending(s->led_dma_timer)) {
            timer_mod(s->led_dma_timer,
                      qemu_clock_get_ns(QEMU_CLOCK_VIRTUAL) + 1000000);
        }
    } else if (offset == 0x1a) { /* CERQ */
        play_k66_dma_set(s, 0xc,
                         play_k66_dma_reg(s, 0xc, 4) & ~(1u << (value & 31)), 4);
    } else {
        play_k66_dma_set(s, offset, value, size);
    }
    play_k66_audio_schedule(s);
}

static const MemoryRegionOps play_k66_dma_ops = {
    .read = play_k66_dma_read,
    .write = play_k66_dma_write,
    .endianness = DEVICE_LITTLE_ENDIAN,
    .valid.min_access_size = 1,
    .valid.max_access_size = 8,
};

static uint64_t play_k66_dmamux_read(void *opaque, hwaddr offset, unsigned size)
{
    PlayK66Machine *s = opaque;
    return s->dmamux_regs[offset];
}

static void play_k66_dmamux_write(void *opaque, hwaddr offset,
                                  uint64_t value, unsigned size)
{
    PlayK66Machine *s = opaque;
    s->dmamux_regs[offset] = value;
    play_k66_audio_schedule(s);
}

static const MemoryRegionOps play_k66_dmamux_ops = {
    .read = play_k66_dmamux_read,
    .write = play_k66_dmamux_write,
    .endianness = DEVICE_LITTLE_ENDIAN,
    .valid.min_access_size = 1,
    .valid.max_access_size = 1,
};

static uint64_t play_k66_i2s_read(void *opaque, hwaddr offset, unsigned size)
{
    PlayK66Machine *s = opaque;
    return offset == 0 ? s->i2s_tcsr : 0;
}

static void play_k66_i2s_write(void *opaque, hwaddr offset,
                               uint64_t value, unsigned size)
{
    PlayK66Machine *s = opaque;
    if (offset == 0) {
        s->i2s_tcsr = value;
        play_k66_audio_schedule(s);
    }
}

static const MemoryRegionOps play_k66_i2s_ops = {
    .read = play_k66_i2s_read,
    .write = play_k66_i2s_write,
    .endianness = DEVICE_LITTLE_ENDIAN,
    .valid.min_access_size = 2,
    .valid.max_access_size = 4,
};

static uint64_t play_k66_adc_read(void *opaque, hwaddr offset, unsigned size)
{
    PlayK66ADC *adc = opaque;
    PlayK66Machine *s = adc->machine;

    if (offset == 0x10 && adc->index == 1 &&
        s->last_knob == adc->sampled_mux &&
        s->knob_sample_logs++ < 8) {
        qemu_log_mask(LOG_UNIMP,
                      "play-k66.adc1: knob %u axis %u raw %u\n",
                      adc->sampled_mux, adc->sampled_axis,
                      adc->regs[4]);
    }
    return adc->regs[offset / 4];
}

static void play_k66_adc_write(void *opaque, hwaddr offset,
                               uint64_t value, unsigned size)
{
    PlayK66ADC *adc = opaque;
    if (offset == 0 || offset == 4) {
        adc->regs[offset / 4] = value | 0x80; /* SC1.COCO: result ready. */
        if (adc->index == 1 && offset == 0) {
            unsigned channel = value & 31;
            unsigned mux = (adc->machine->gpio_a_pdor >> 25) & 15;
            if (mux < 15 && (channel == 11 || channel == 7)) {
                adc->sampled_mux = mux;
                adc->sampled_axis = channel == 7;
                adc->regs[4] = (channel == 11 ?
                                play_knob_a[adc->machine->knob_phase[mux]] :
                                play_knob_b[adc->machine->knob_phase[mux]]) << 4;
            }
        }
        if (adc->conversions++ < 4) {
            qemu_log_mask(LOG_UNIMP,
                          "play-k66.adc%u: conversion complete channel %u\n",
                          adc->index, (unsigned)value & 31);
        }
    } else if (offset == 0x24) {
        adc->regs[offset / 4] = value & ~0x80; /* SC3.CAL completes. */
    } else {
        adc->regs[offset / 4] = value;
    }
}

static const MemoryRegionOps play_k66_adc_ops = {
    .read = play_k66_adc_read,
    .write = play_k66_adc_write,
    .endianness = DEVICE_LITTLE_ENDIAN,
    .valid.min_access_size = 4,
    .valid.max_access_size = 4,
};

static uint8_t play_k66_eve_transfer(PlayK66Machine *s, uint8_t byte)
{
    unsigned index;
    uint32_t addr;

    if (!s->spi2_cs_active) {
        return 0xff;
    }
    index = s->spi2_transaction_byte++;
    if (index == 0) {
        s->spi2_transaction_write = !!(byte & 0x80);
        s->spi2_transaction_addr = (byte & 0x3f) << 16;
    } else if (index == 1) {
        s->spi2_transaction_addr |= byte << 8;
    } else if (index == 2) {
        s->spi2_transaction_addr |= byte;
    } else if (s->spi2_transaction_write) {
        addr = s->spi2_transaction_addr + index - 3;
        if (addr < 4 * MiB) {
            if (addr >= 0x302578 && addr <= 0x30257b) {
                play_eve_cmdb_byte(s->eve_mem, &s->eve_cmd_read,
                                   &s->eve_dl_offset, &s->eve_swaps,
                                   "play-k66.eve", addr, byte, NULL);
                return 0;
            }
            s->eve_mem[addr] = byte;
            if (addr == 0x302054 && byte) {
                s->eve_swaps++;
                s->eve_mem[addr] = 0;
                play_skin_eve_swap(play_skin, s->eve_mem, 8 * KiB);
                qemu_log_mask(LOG_UNIMP,
                              "play-k66.eve: display swap %u\n",
                              s->eve_swaps);
                if (s->eve_swaps <= 2) {
                    qemu_log_mask(LOG_UNIMP,
                                  "play-k66.eve: DL %08x %08x %08x %08x\n",
                                  play_eve_dl_word(s->eve_mem, 0),
                                  play_eve_dl_word(s->eve_mem, 1),
                                  play_eve_dl_word(s->eve_mem, 2),
                                  play_eve_dl_word(s->eve_mem, 3));
                }
            }
            if (addr >= 0x3020fc && addr < 0x302100) {
                if (addr == 0x3020ff && s->eve_cmd_updates++ < 20) {
                    qemu_log_mask(LOG_UNIMP,
                                  "play-k66.eve: CMD_WRITE=%04x CMD0=%08x CMD1=%08x\n",
                                  s->eve_mem[0x3020fc] |
                                  (s->eve_mem[0x3020fd] << 8),
                                  play_eve_dl_word(s->eve_mem + 0x8000, 0),
                                  play_eve_dl_word(s->eve_mem + 0x8000, 1));
                }
                if (addr == 0x3020ff) {
                    uint16_t write = s->eve_mem[0x3020fc] |
                                     (s->eve_mem[0x3020fd] << 8);
                    play_eve_process_cmd(s->eve_mem, &s->eve_cmd_read,
                                         write & 0xfff, &s->eve_dl_offset,
                                         &s->eve_swaps, "play-k66.eve", NULL);
                }
            }
            if (addr >= 0x302000 && addr < 0x303000 &&
                s->eve_log_count++ < 80) {
                qemu_log_mask(LOG_UNIMP,
                              "play-k66.eve: reg[0x%06x] = 0x%02x\n",
                              addr, byte);
            }
        }
    } else if (index >= 4) {
        addr = s->spi2_transaction_addr + index - 4;
        if (addr < 4 * MiB) {
            if (addr == 0x302000 && s->eve_log_count++ < 80) {
                qemu_log_mask(LOG_UNIMP,
                              "play-k66.eve: REG_ID -> 0x%02x\n",
                              s->eve_mem[addr]);
            }
            return s->eve_mem[addr];
        }
    }
    return 0;
}

static uint64_t play_k66_spi2_read(void *opaque, hwaddr offset, unsigned size)
{
    PlayK66Machine *s = opaque;

    if (offset == 0x2c) { /* SR: TX FIFO empty, RX FIFO data ready. */
        return 0x02000000 | (s->spi2_rx_valid ? 0x80020010 : 0);
    }
    if (offset == 0x38) { /* POPR */
        s->spi2_rx_valid = false;
        return s->spi2_rx;
    }
    return s->spi2_regs[offset / 4];
}

static void play_k66_spi2_write(void *opaque, hwaddr offset,
                                uint64_t value, unsigned size)
{
    PlayK66Machine *s = opaque;

    if (offset == 0) { /* MCR: retain configuration, clear RX FIFO. */
        s->spi2_regs[0] = value & ~0x600;
        if (value & 0x400) {
            s->spi2_rx_valid = false;
        }
    } else if (offset == 0x34) { /* PUSHR */
        uint8_t byte = value;
        s->spi2_rx = play_k66_eve_transfer(s, byte);
        s->spi2_rx_valid = true;
        if (s->spi2_tx_count++ < 512) {
            qemu_log_mask(LOG_UNIMP,
                          "play-k66.spi2: PUSHR byte 0x%02x command 0x%08x\n",
                          byte, (unsigned)value & 0xffff0000);
        }
    } else if (offset != 0x2c) { /* SR is W1C. */
        s->spi2_regs[offset / 4] = value;
    }
}

static const MemoryRegionOps play_k66_spi2_ops = {
    .read = play_k66_spi2_read,
    .write = play_k66_spi2_write,
    .endianness = DEVICE_LITTLE_ENDIAN,
    .valid.min_access_size = 4,
    .valid.max_access_size = 4,
};

static uint64_t play_k66_gpio_a_read(void *opaque, hwaddr offset,
                                     unsigned size)
{
    PlayK66Machine *s = opaque;
    unsigned reg = offset & ~3u;
    uint32_t value = 0;

    if (reg == 0) {
        value = s->gpio_a_pdor;
    } else if (reg == 0x10) { /* PDIR: muxed button is active low on PTA29. */
        value = s->gpio_a_pdor & s->gpio_a_pddr;
        /* Moth's tested K66 main encoder uses PTA12/PTA13 with pull-ups. */
        value |= s->encoder_pin_bits << 12;
        if (s->encoder_sampled_bits != s->encoder_pin_bits) {
            s->encoder_sampled_bits = s->encoder_pin_bits;
            qemu_log_mask(LOG_UNIMP,
                          "play-k66.gpio-a: encoder pins %u, lr 0x%08x\n",
                          s->encoder_pin_bits,
                          current_cpu ? ARM_CPU(current_cpu)->env.regs[14] : 0);
        }
        unsigned code = (s->gpio_a_pdor >> 25) & 15;
        int channel = play_button_channel_for_code(code);
        if (!play_button_active(s->held_button, s->latched_buttons,
                                s->shift_down, channel)) {
            value |= 1u << 29;
        } else if (s->button_sample_logs++ < 8) {
            qemu_log_mask(LOG_UNIMP,
                          "play-k66.gpio-a: active button channel %d, mux code %u\n",
                          channel, code);
        }
    } else if (reg == 0x14) {
        value = s->gpio_a_pddr;
    }
    return (value >> ((offset & 3) * 8)) & ((1ull << (size * 8)) - 1);
}

static void play_k66_gpio_a_write(void *opaque, hwaddr offset,
                                  uint64_t value, unsigned size)
{
    PlayK66Machine *s = opaque;
    unsigned reg = offset & ~3u;
    unsigned shift = (offset & 3) * 8;
    uint32_t bits = value << shift;
    uint32_t mask = ((1ull << (size * 8)) - 1) << shift;

    if (reg == 0) {
        s->gpio_a_pdor = (s->gpio_a_pdor & ~mask) | bits;
    } else if (reg == 4) {
        s->gpio_a_pdor |= bits;
    } else if (reg == 8) {
        s->gpio_a_pdor &= ~bits;
    } else if (reg == 0xc) {
        s->gpio_a_pdor ^= bits;
    } else if (reg == 0x14) {
        s->gpio_a_pddr = (s->gpio_a_pddr & ~mask) | bits;
    }
}

static const MemoryRegionOps play_k66_gpio_a_ops = {
    .read = play_k66_gpio_a_read,
    .write = play_k66_gpio_a_write,
    .endianness = DEVICE_LITTLE_ENDIAN,
    .valid.min_access_size = 1,
    .valid.max_access_size = 4,
};

static uint64_t play_k66_port_a_read(void *opaque, hwaddr offset,
                                     unsigned size)
{
    PlayK66Machine *s = opaque;
    unsigned shift = (offset & 3) * 8;
    uint32_t value = 0;

    if (offset < 0x80) {
        unsigned pin = offset >> 2;
        /* Other pins retain the earlier unimplemented-register behavior;
         * stock startup uses their zero readback during pin setup. */
        value = pin == 12 || pin == 13 ? s->port_a_pcr[pin] : 0;
    } else if ((offset & ~3u) == 0xa0) {
        value = s->port_a_isfr;
    }
    return (value >> shift) & ((1ull << (size * 8)) - 1);
}

static void play_k66_port_a_write(void *opaque, hwaddr offset,
                                  uint64_t value, unsigned size)
{
    PlayK66Machine *s = opaque;
    unsigned shift = (offset & 3) * 8;
    uint32_t bits = value << shift;
    uint32_t mask = ((1ull << (size * 8)) - 1) << shift;

    if (offset < 0x80) {
        unsigned pin = offset >> 2;
        if (pin == 12 || pin == 13) {
            s->port_a_pcr[pin] = (s->port_a_pcr[pin] & ~mask) |
                                 (bits & mask & ~(1u << 24));
        }
        if (bits & (1u << 24)) {
            s->port_a_isfr &= ~(1u << pin);
        }
    } else if ((offset & ~3u) == 0xa0) {
        s->port_a_isfr &= ~bits; /* ISFR is W1C. */
    }
}

static const MemoryRegionOps play_k66_port_a_ops = {
    .read = play_k66_port_a_read,
    .write = play_k66_port_a_write,
    .endianness = DEVICE_LITTLE_ENDIAN,
    .valid.min_access_size = 1,
    .valid.max_access_size = 4,
};

static void play_k66_encoder_tick(void *opaque)
{
    PlayK66Machine *s = opaque;
    const uint8_t *sequence;
    unsigned old_bits, new_bits;
    unsigned changed;
    unsigned phase;
    uint16_t history;

    if (!s->encoder_steps) {
        return;
    }
    /* A wheel event requests one decoded stock step. The first positive
     * step needs seven edges before the four-bit history reaches 0x0c09;
     * subsequent steps need four. Keep the pin state between events. */
    sequence = s->encoder_steps > 0 ? play_encoder_ccw : play_encoder_cw;
    old_bits = s->encoder_pin_bits;
    for (phase = 0; phase < 4 && sequence[phase] != old_bits; phase++) {
    }
    g_assert(phase < 4);
    new_bits = sequence[phase + 1];
    s->encoder_pin_bits = new_bits;
    s->encoder_hist_a = ((s->encoder_hist_a << 1) | (new_bits & 1)) & 15;
    s->encoder_hist_b = ((s->encoder_hist_b << 1) | (new_bits >> 1)) & 15;
    history = s->encoder_hist_a | (s->encoder_hist_b << 8);
    if ((s->encoder_steps > 0 && history == 0x0c09) ||
        (s->encoder_steps < 0 && history == 0x0309)) {
        s->encoder_steps += s->encoder_steps > 0 ? -1 : 1;
    }
    changed = old_bits ^ new_bits;
    for (unsigned bit = 0; bit < 2; bit++) {
        unsigned pin = 12 + bit;
        if ((changed & (1u << bit)) &&
            ((s->port_a_pcr[pin] >> 16) & 15) == 11) {
            s->port_a_isfr |= 1u << pin;
        }
    }
    if (s->port_a_isfr & (3u << 12)) {
        qemu_log_mask(LOG_UNIMP,
                      "play-k66.port-a: encoder IRQ flags 0x%08x PCR12 0x%08x PCR13 0x%08x\n",
                      s->port_a_isfr, s->port_a_pcr[12], s->port_a_pcr[13]);
        qemu_irq_pulse(qdev_get_gpio_in(DEVICE(&s->armv7m), 59));
    }
    timer_mod(s->encoder_timer, qemu_clock_get_ms(QEMU_CLOCK_VIRTUAL) + 50);
}

static uint64_t play_k66_gpio_d_read(void *opaque, hwaddr offset,
                                     unsigned size)
{
    PlayK66Machine *s = opaque;
    uint32_t value = 0;
    unsigned reg = offset & ~3u;

    if (reg == 0 || reg == 0x10) {
        value = s->gpio_d_pdor;
    } else if (reg == 0x14) {
        value = s->gpio_d_pddr;
    }
    return (value >> ((offset & 3) * 8)) & ((1ull << (size * 8)) - 1);
}

static void play_k66_gpio_d_write(void *opaque, hwaddr offset,
                                  uint64_t value, unsigned size)
{
    PlayK66Machine *s = opaque;
    uint32_t bits = value << ((offset & 3) * 8);
    unsigned reg = offset & ~3u;
    bool was_active = s->spi2_cs_active;

    if (reg == 0) {
        uint32_t mask = ((1ull << (size * 8)) - 1) << ((offset & 3) * 8);
        s->gpio_d_pdor = (s->gpio_d_pdor & ~mask) | bits;
    } else if (reg == 4) {
        s->gpio_d_pdor |= bits;
    } else if (reg == 8) {
        s->gpio_d_pdor &= ~bits;
    } else if (reg == 0xc) {
        s->gpio_d_pdor ^= bits;
    } else if (reg == 0x14) {
        uint32_t mask = ((1ull << (size * 8)) - 1) << ((offset & 3) * 8);
        s->gpio_d_pddr = (s->gpio_d_pddr & ~mask) | bits;
    }
    s->spi2_cs_active = !(s->gpio_d_pdor & (1u << 15));
    if (s->spi2_cs_active != was_active) {
        s->spi2_transaction_byte = 0;
        if (s->spi2_tx_count < 512) {
            qemu_log_mask(LOG_UNIMP, "play-k66.eve: CS %s\n",
                          s->spi2_cs_active ? "low" : "high");
        }
    }
}

static const MemoryRegionOps play_k66_gpio_d_ops = {
    .read = play_k66_gpio_d_read,
    .write = play_k66_gpio_d_write,
    .endianness = DEVICE_LITTLE_ENDIAN,
    .valid.min_access_size = 1,
    .valid.max_access_size = 4,
};

static uint64_t play_k66_port_e_read(void *opaque, hwaddr offset,
                                     unsigned size)
{
    PlayK66Machine *s = opaque;
    uint64_t value = 0;

    for (unsigned i = 0; i < size; i++) {
        value |= (uint64_t)s->port_e_regs[offset + i] << (8 * i);
    }
    return value;
}

static void play_k66_port_e_write(void *opaque, hwaddr offset,
                                  uint64_t value, unsigned size)
{
    PlayK66Machine *s = opaque;

    for (unsigned i = 0; i < size; i++) {
        uint8_t *reg = &s->port_e_regs[offset + i];
        uint8_t byte = value >> (8 * i);
        *reg = offset + i >= 0xa0 && offset + i < 0xa4 ?
               *reg & ~byte : byte; /* ISFR W1C. */
    }
}

static const MemoryRegionOps play_k66_port_e_ops = {
    .read = play_k66_port_e_read,
    .write = play_k66_port_e_write,
    .endianness = DEVICE_LITTLE_ENDIAN,
    .valid.min_access_size = 1,
    .valid.max_access_size = 4,
};

static uint64_t play_k66_gpio_e_read(void *opaque, hwaddr offset,
                                     unsigned size)
{
    PlayK66Machine *s = opaque;
    uint64_t value = 0;

    for (unsigned i = 0; i < size; i++) {
        value |= (uint64_t)s->gpio_e_regs[offset + i] << (8 * i);
    }
    return value;
}

static void play_k66_gpio_e_write(void *opaque, hwaddr offset,
                                  uint64_t value, unsigned size)
{
    PlayK66Machine *s = opaque;

    for (unsigned i = 0; i < size; i++) {
        if (offset + i < 0x10 || offset + i >= 0x14) {
            s->gpio_e_regs[offset + i] = value >> (8 * i);
        }
    }
}

static const MemoryRegionOps play_k66_gpio_e_ops = {
    .read = play_k66_gpio_e_read,
    .write = play_k66_gpio_e_write,
    .endianness = DEVICE_LITTLE_ENDIAN,
    .valid.min_access_size = 1,
    .valid.max_access_size = 4,
};

static void play_k66_key_event(PlayK66Machine *s, unsigned bus_index,
                               uint8_t event)
{
    PlayK66I2CBus *bus = &s->i2c[bus_index];
    unsigned pin = 26 + bus_index;

    if (bus->key_count == 10) {
        return;
    }
    if ((event & 0x7f) >= 1 && (event & 0x7f) <= 80) {
        play_skin_pad(play_skin, play_pad_ids[bus_index][(event & 0x7f) - 1],
                      !!(event & 0x80));
    }
    bus->key_events[(bus->key_head + bus->key_count) % 10] = event;
    bus->key_count++;
    bus->key_regs[2] |= 1;
    s->port_e_regs[0xa0 + pin / 8] |= 1u << (pin % 8);
    s->gpio_e_regs[0x10 + pin / 8] &= ~(1u << (pin % 8));
    qemu_irq_pulse(qdev_get_gpio_in(DEVICE(&s->armv7m), 63));
}

static void play_k66_rotate(PlayK66Machine *s, int knob, int direction)
{
    play_skin_rotary(play_skin, knob, direction, s->gesture_active);
    if (knob < 0) {
        s->encoder_steps += direction;
        qemu_log_mask(LOG_UNIMP, "play-k66.encoder: queued step %d\n",
                      direction);
        if (!timer_pending(s->encoder_timer)) {
            play_k66_encoder_tick(s);
        }
    } else {
        s->knob_phase[knob] = (s->knob_phase[knob] +
                               (direction > 0 ? 1 : 3)) & 3;
        s->last_knob = knob;
        s->knob_sample_logs = 0;
    }
}

static void play_k66_input_event(DeviceState *dev, QemuConsole *src,
                                 InputEvent *event)
{
    PlayK66Machine *s = PLAY_K66_MACHINE(OBJECT(dev)->parent);

    if (event->type == INPUT_EVENT_KIND_KEY) {
        InputKeyEvent *key = event->u.key.data;
        int qcode = qemu_input_key_value_to_qcode(key->key);
        unsigned code;

        if (qcode == Q_KEY_CODE_SHIFT || qcode == Q_KEY_CODE_SHIFT_R) {
            s->shift_down = key->down;
            s->button_sample_logs = 0;
            play_skin_button(play_skin, 10,
                             play_button_active(s->held_button,
                                 s->latched_buttons, s->shift_down, 10));
            return;
        }
        if (qcode == Q_KEY_CODE_ESC && key->down) {
            for (unsigned bus = 0; bus < 2; bus++) {
                for (unsigned code = 1; code < 128; code++) {
                    if (s->latched_pad[bus][code]) {
                        s->latched_pad[bus][code] = false;
                        if (s->held_code != code || s->held_bus != bus) {
                            play_k66_key_event(s, bus, code);
                        }
                    }
                }
            }
            s->latched_buttons = 0;
            s->button_sample_logs = 0;
            for (unsigned channel = 0; channel < 12; channel++) {
                play_skin_button(play_skin, channel,
                    play_button_active(s->held_button, 0, s->shift_down,
                                       channel));
            }
            return;
        }
        if (qcode >= Q_KEY_CODE_1 && qcode <= Q_KEY_CODE_9) {
            code = qcode - Q_KEY_CODE_1 + 1;
        } else if (qcode == Q_KEY_CODE_0) {
            code = 10;
        } else {
            return;
        }
        play_k66_key_event(s, 0, code | (key->down ? 0x80 : 0));
    } else if (event->type == INPUT_EVENT_KIND_ABS) {
        InputMoveEvent *move = event->u.abs.data;
        int value = qemu_input_scale_axis(move->value, INPUT_EVENT_ABS_MIN,
                                          INPUT_EVENT_ABS_MAX, 0,
                                          (move->axis == INPUT_AXIS_X ?
                                           PLAY_PANEL_W :
                                           PLAY_PANEL_H) - 1);
        if (move->axis == INPUT_AXIS_X) {
            s->pointer_x = value;
        } else if (move->axis == INPUT_AXIS_Y) {
            s->pointer_y = value;
        }
        if (s->gesture_active) {
            int target = play_rotary_drag_steps(s->pointer_x, s->pointer_y,
                                                s->gesture_x, s->gesture_y);
            int remaining = MIN(16, target - s->gesture_steps);
            while (remaining-- > 0) {
                play_k66_rotate(s, s->gesture_knob, s->gesture_direction);
                s->gesture_steps++;
            }
        }
    } else if (event->type == INPUT_EVENT_KIND_BTN) {
        InputBtnEvent *btn = event->u.btn.data;
        unsigned bus;
        uint8_t code;

        if (btn->down && (btn->button == INPUT_BUTTON_WHEEL_UP ||
                          btn->button == INPUT_BUTTON_WHEEL_DOWN)) {
            int knob = play_panel_button_at(s->pointer_x, s->pointer_y) == 6 ?
                       -1 : play_panel_knob_at(s->pointer_x, s->pointer_y);
            if (knob >= 0 || play_panel_button_at(s->pointer_x, s->pointer_y) == 6) {
                play_k66_rotate(s, knob,
                    btn->button == INPUT_BUTTON_WHEEL_UP ? 1 : -1);
            }
            return;
        }
        if (btn->button == INPUT_BUTTON_RIGHT) {
            if (!btn->down) {
                return;
            }
            if (play_panel_pad_at(s->pointer_x, s->pointer_y, &bus, &code)) {
                bool held_left = s->held_code == code && s->held_bus == bus;
                s->latched_pad[bus][code] = !s->latched_pad[bus][code];
                if (!held_left) {
                    play_k66_key_event(s, bus, code |
                                       (s->latched_pad[bus][code] ? 0x80 : 0));
                }
            } else {
                int channel = play_panel_button_at(s->pointer_x, s->pointer_y);
                if (channel >= 0) {
                    s->latched_buttons ^= 1u << channel;
                    s->button_sample_logs = 0;
                    play_skin_button(play_skin, channel,
                        play_button_active(s->held_button, s->latched_buttons,
                                           s->shift_down, channel));
                }
            }
            return;
        }
        if (btn->button != INPUT_BUTTON_LEFT) {
            return;
        }
        if (btn->down &&
            play_panel_rotary_at(s->pointer_x, s->pointer_y,
                                 &s->gesture_knob, &s->gesture_direction)) {
            s->gesture_active = true;
            s->gesture_x = s->pointer_x;
            s->gesture_y = s->pointer_y;
            play_k66_rotate(s, s->gesture_knob, s->gesture_direction);
            s->gesture_steps = 1;
            return;
        }
        if (!btn->down && s->gesture_active) {
            s->gesture_active = false;
            play_skin_rotary_release(play_skin);
            return;
        }
        if (s->held_code) {
            if (!s->latched_pad[s->held_bus][s->held_code]) {
                play_k66_key_event(s, s->held_bus, s->held_code);
            }
            s->held_code = 0;
        }
        if (s->held_button) {
            unsigned channel = s->held_button - 1;
            s->held_button = 0;
            play_skin_button(play_skin, channel,
                play_button_active(0, s->latched_buttons, s->shift_down, channel));
        }
        if (btn->down && play_panel_pad_at(s->pointer_x, s->pointer_y,
                                           &bus, &code)) {
            if (!s->latched_pad[bus][code]) {
                play_k66_key_event(s, bus, code | 0x80);
            }
            s->held_bus = bus;
            s->held_code = code;
        } else if (btn->down) {
            int channel = play_panel_button_at(s->pointer_x, s->pointer_y);
            if (channel >= 0) {
                s->held_button = channel + 1;
                s->button_sample_logs = 0;
                play_skin_button(play_skin, channel, true);
            }
        }
    }
}

static const QemuInputHandler play_k66_input_handler = {
    .name = "Play K66 keypad",
    .mask = INPUT_EVENT_MASK_KEY | INPUT_EVENT_MASK_ABS |
            INPUT_EVENT_MASK_BTN,
    .event = play_k66_input_event,
};

static uint64_t play_sd_read(void *opaque, hwaddr offset, unsigned size)
{
    PlaySDController *sd = opaque;
    MemoryRegion *mr;
    uint64_t value = 0;

    if (!sd->device) {
        if (offset == 0x24) {
            if (!sd->clock_logged && sd->is_k66) {
                sd->clock_logged = true;
                qemu_log_mask(LOG_UNIMP,
                              "play-k66.sdhc: clock stable, no card\n");
            }
            return 0x8;
        }
        return sd->no_card_regs[offset >> 2];
    }
    mr = sysbus_mmio_get_region(SYS_BUS_DEVICE(sd->device), 0);
    memory_region_dispatch_read(mr, offset, &value,
                                size_memop(size) | MO_LE,
                                MEMTXATTRS_UNSPECIFIED);
    if (offset == 0x24) {
        value |= 0x8; /* SDCLK stable after Play's divider setup. */
        if (!sd->clock_logged) {
            sd->clock_logged = true;
            qemu_log_mask(LOG_UNIMP, "play.sd: clock stable\n");
        }
    } else if (offset == 0x2c) {
        value = sd->guest_sysctl;
    } else if (offset == 0x30 && sd->is_k66) {
        uint64_t present = 0;

        /* The K66 eSDHC reasserts BRR/BWR after each 16-word watermark.
         * QEMU's generic SDHCI raises each only once per 512-byte block,
         * although its data port remains ready for the remaining words. */
        memory_region_dispatch_read(mr, 0x24, &present, MO_32 | MO_LE,
                                    MEMTXATTRS_UNSPECIFIED);
        if (present & 0x800u) {
            value |= 0x20u;
        }
        if (present & 0x400u) {
            value |= 0x10u;
        }
    } else if (offset == 0x44) {
        value = sd->guest_wml;
    } else if (offset == 0x34 && !sd->is_k66) {
        value = sd->guest_irqstaten;
    } else if (offset == 0x48 && !sd->is_k66) {
        value = sd->guest_mix_ctrl;
    }
    return value;
}

static void play_sd_write(void *opaque, hwaddr offset,
                          uint64_t value, unsigned size)
{
    PlaySDController *sd = opaque;
    MemoryRegion *mr;
    uint32_t translated = value;

    if (!sd->device) {
        if (sd->is_k66 && offset == 0x2c) {
            sd->no_card_regs[offset >> 2] = value & ~0x07000000u;
        } else if (sd->is_k66 && offset == 0x30) {
            sd->no_card_regs[offset >> 2] &= ~value;
        } else {
            sd->no_card_regs[offset >> 2] = value;
            if (sd->is_k66 && offset == 0xc) {
                unsigned cmd = (value >> 24) & 0x3f;
                sd->no_card_regs[0x30 >> 2] |= 0x10000;
                if (sd->no_card_commands++ < 24) {
                    qemu_log_mask(LOG_UNIMP,
                                  "play-k66.sdhc: CMD%u no card\n", cmd);
                }
            }
        }
        return;
    }
    mr = sysbus_mmio_get_region(SYS_BUS_DEVICE(sd->device), 0);
    if (offset == 0x2c) {
        /* NXP IPGEN/HCKEN/PEREN/SDCLKEN differ from SDHCI INT_EN/SDCLK_EN. */
        sd->guest_sysctl = value & ~0x0f000000u;
        translated &= ~0xffu;
        if (!(value & 0x07000000u)) {
            translated |= 0x5; /* QEMU needs its internal/output clock bits. */
        }
    } else if (offset == 0x44) {
        sd->guest_wml = value;
    } else if (offset == 0x34 && !sd->is_k66) {
        sd->guest_irqstaten = value;
    } else if (offset == 0x48 && !sd->is_k66) {
        sd->guest_mix_ctrl = value;
    } else if (offset == 0x0c && !sd->is_k66) {
        /* USDHC moved DMA, block, and read flags to MIX_CTRL at 0x48. */
        translated = (value & ~0xffffu) | (sd->guest_mix_ctrl & 0x3fu);
    }
    memory_region_dispatch_write(mr, offset, translated,
                                 size_memop(size) | MO_LE,
                                 MEMTXATTRS_UNSPECIFIED);
    if (!sd->is_k66 && offset == 0x2c && (value & 0x01000000u)) {
        /* Stock configures IRQSTATEN before reset; QEMU's SDHCI reset clears it. */
        memory_region_dispatch_write(mr, 0x34, sd->guest_irqstaten,
                                     MO_32 | MO_LE, MEMTXATTRS_UNSPECIFIED);
    }
}

static const MemoryRegionOps play_sd_ops = {
    .read = play_sd_read,
    .write = play_sd_write,
    .endianness = DEVICE_LITTLE_ENDIAN,
    .valid.min_access_size = 4,
    .valid.max_access_size = 4,
};

static void play_sd_controller_init(MachineState *machine,
                                    PlaySDController *sd,
                                    const char *type, hwaddr base,
                                    qemu_irq irq, bool is_k66)
{
    DriveInfo *drive = drive_get(IF_SD, 0, 0);
    DeviceState *controller;
    DeviceState *card;
    SysBusDevice *sysbus;

    sd->is_k66 = is_k66;
    sd->guest_wml = 0x00800080; /* Nonzero PIO watermarks for stock reads. */
    memory_region_init_io(&sd->mr, OBJECT(machine), &play_sd_ops,
                          sd, "play.sd", 0x100);
    memory_region_add_subregion_overlap(get_system_memory(), base,
                                        &sd->mr, 1);
    if (!drive) {
        return;
    }
    controller = qdev_new(type);
    sysbus = SYS_BUS_DEVICE(controller);
    object_property_add_child(OBJECT(machine), "sd-controller",
                              OBJECT(controller));
    sysbus_realize(sysbus, &error_fatal);
    sd->device = controller;
    sysbus_connect_irq(sysbus, 0, irq);
    card = qdev_new(TYPE_SD_CARD);
    qdev_prop_set_drive_err(card, "drive", blk_by_legacy_dinfo(drive),
                            &error_fatal);
    qdev_realize_and_unref(card, qdev_get_child_bus(controller, "sd-bus"),
                           &error_fatal);
}

/* K66 USB FS uses four eight-byte BDT entries per endpoint. The optional
 * second serial port carries raw four-byte USB MIDI event packets. */
static uint32_t play_k66_usb0_bdt(PlayK66Machine *s)
{
    return ((uint32_t)s->usb0_regs[0xb4] << 24) |
           ((uint32_t)s->usb0_regs[0xb0] << 16) |
           ((uint32_t)s->usb0_regs[0x9c] << 8);
}

static void play_k66_usb0_irq(PlayK66Machine *s)
{
    qemu_set_irq(s->usb0_irq,
                 !!(s->usb0_regs[0x80] & s->usb0_regs[0x84]));
}

static bool play_k66_usb0_token(PlayK66Machine *s, unsigned ep, bool tx,
                                const uint8_t *out, unsigned out_len,
                                uint8_t *in, unsigned *in_len, uint8_t pid)
{
    uint32_t base = play_k66_usb0_bdt(s);
    if (!base || ep >= 16 || !(s->usb0_regs[0xc0 + ep * 4] &
                               (tx ? 4 : 8))) {
        return false;
    }
    for (unsigned odd = 0; odd < 2; odd++) {
        unsigned idx = (ep << 2) | ((unsigned)tx << 1) | odd;
        uint32_t bdt[2], count;
        cpu_physical_memory_read(base + idx * 8, bdt, sizeof(bdt));
        if (!(bdt[0] & 0x80)) {
            continue;
        }
        count = bdt[0] >> 16;
        if (tx) {
            if (in && in_len) {
                *in_len = MIN(count, *in_len);
                cpu_physical_memory_read(bdt[1], in, *in_len);
            }
        } else if (out_len <= count) {
            if (out_len) {
                cpu_physical_memory_write(bdt[1], out, out_len);
            }
            count = out_len;
        } else {
            continue;
        }
        bdt[0] = (count << 16) | (pid << 2) | (bdt[0] & 0x40);
        cpu_physical_memory_write(base + idx * 8, bdt, 4);
        s->usb0_regs[0x90] = idx << 2;
        s->usb0_regs[0x80] |= 8; /* TOKDNE */
        if (getenv("PLAY_USB_TRACE")) {
            fprintf(stderr, "play-k66.usb0: ep%u %s %u bytes pid=%x\n",
                    ep, tx ? "IN" : "OUT", count, pid);
        }
        play_k66_usb0_irq(s);
        return true;
    }
    return false;
}

static void play_k66_usb0_host_tick(void *opaque)
{
    PlayK66Machine *s = opaque;
    static const uint8_t setup[3][8] = {
        {0x80, 6, 0, 1, 0, 0, 18, 0},
        {0, 5, 1, 0, 0, 0, 0, 0},
        {0, 9, 1, 0, 0, 0, 0, 0},
    };
    unsigned length = sizeof(s->usb0_device_descriptor);

    if (!s->usb0_host_reset_sent) {
        s->usb0_regs[0x80] |= 1;
        s->usb0_host_reset_sent = true;
        play_k66_usb0_irq(s);
    } else if (s->usb0_host_stage < 9 && !(s->usb0_regs[0x80] & 8)) {
        switch (s->usb0_host_stage) {
        case 0: case 3: case 5:
            if (play_k66_usb0_token(s, 0, false,
                    setup[s->usb0_host_stage == 0 ? 0 :
                          s->usb0_host_stage == 3 ? 1 : 2], 8,
                    NULL, NULL, 0xd)) {
                s->usb0_host_stage++;
            }
            break;
        case 1:
            if (play_k66_usb0_token(s, 0, true, NULL, 0,
                    s->usb0_device_descriptor, &length, 9)) {
                if (getenv("PLAY_USB_TRACE")) {
                    fprintf(stderr, "play-k66.usb0: device descriptor");
                    for (unsigned i = 0; i < length; i++) {
                        fprintf(stderr, " %02x", s->usb0_device_descriptor[i]);
                    }
                    fprintf(stderr, "\n");
                }
                /* Stock K66 and Moth's composite expose different MIDI
                 * endpoint numbers in their configuration descriptors. */
                if (s->usb0_device_descriptor[8] == 0x09 &&
                    s->usb0_device_descriptor[9] == 0x12) {
                    s->usb0_midi_out_ep = 3;
                    s->usb0_midi_in_ep = 4;
                } else {
                    s->usb0_midi_out_ep = 5;
                    s->usb0_midi_in_ep = 4;
                }
                s->usb0_host_stage++;
            }
            break;
        case 2:
            if (play_k66_usb0_token(s, 0, false, NULL, 0,
                    NULL, NULL, 1)) s->usb0_host_stage++;
            break;
        case 4: case 6:
            if (play_k66_usb0_token(s, 0, true, NULL, 0,
                    NULL, NULL, 9)) s->usb0_host_stage +=
                        s->usb0_host_stage == 4 ? 1 : 3;
            break;
        }
    }
    if (s->usb0_host_stage == 9 && getenv("PLAY_USB_TRACE")) {
        fprintf(stderr, "play-k66.usb0: host configured device\n");
        s->usb0_host_stage++;
    }
    if (s->usb0_host_stage >= 9 && !(s->usb0_regs[0x80] & 8)) {
        if (s->usb0_rx_count >= 4) {
            unsigned n = MIN(s->usb0_rx_count & ~3u, 64u);
            if (play_k66_usb0_token(s, s->usb0_midi_out_ep, false,
                                    s->usb0_rx, n,
                                    NULL, NULL, 1)) {
                memmove(s->usb0_rx, s->usb0_rx + n,
                        s->usb0_rx_count - n);
                s->usb0_rx_count -= n;
            }
        } else {
            uint8_t packet[64];
            unsigned n = sizeof(packet);
            if (play_k66_usb0_token(s, s->usb0_midi_in_ep, true, NULL, 0,
                                    packet, &n, 9) && n) {
                qemu_chr_fe_write_all(&s->usb0_chr, packet, n);
            }
        }
    }
    timer_mod(s->usb0_host_timer,
              qemu_clock_get_ns(QEMU_CLOCK_VIRTUAL) + 1000000);
}

static int play_k66_usb0_can_receive(void *opaque)
{
    PlayK66Machine *s = opaque;
    return sizeof(s->usb0_rx) - s->usb0_rx_count;
}

static void play_k66_usb0_receive(void *opaque, const uint8_t *buf, int size)
{
    PlayK66Machine *s = opaque;
    size_t n = MIN(size, sizeof(s->usb0_rx) - s->usb0_rx_count);
    memcpy(s->usb0_rx + s->usb0_rx_count, buf, n);
    s->usb0_rx_count += n;
}

static uint64_t play_k66_usb0_read(void *opaque, hwaddr offset, unsigned size)
{
    PlayK66Machine *s = opaque;
    return offset < sizeof(s->usb0_regs) ? s->usb0_regs[offset] : 0;
}

static void play_k66_usb0_write(void *opaque, hwaddr offset,
                                uint64_t value, unsigned size)
{
    PlayK66Machine *s = opaque;
    if (offset >= sizeof(s->usb0_regs)) return;
    if (getenv("PLAY_USB_TRACE")) {
        fprintf(stderr, "play-k66.usb0: write +%03" HWADDR_PRIx
                "=%02" PRIx64 "\n", offset, value & 0xff);
    }
    if (offset == 0x80 || offset == 0x88 || offset == 0x10) {
        s->usb0_regs[offset] &= ~(uint8_t)value;
    } else {
        s->usb0_regs[offset] = value;
    }
    if (offset == 0x84 && (value & 1) && s->usb0_host_present &&
        !s->usb0_host_reset_sent) {
        timer_mod(s->usb0_host_timer,
                  qemu_clock_get_ns(QEMU_CLOCK_VIRTUAL) + 10000000);
    }
    play_k66_usb0_irq(s);
}

static const MemoryRegionOps play_k66_usb0_ops = {
    .read = play_k66_usb0_read,
    .write = play_k66_usb0_write,
    .endianness = DEVICE_LITTLE_ENDIAN,
    .valid.min_access_size = 1,
    .valid.max_access_size = 1,
};

static void play_k66_init(MachineState *machine)
{
    PlayK66Machine *s = PLAY_K66_MACHINE(machine);
    DeviceState *core;
    Clock *clock = clock_new(OBJECT(machine), "coreclk");

    memset(s->knob_phase, 1, sizeof(s->knob_phase));
    s->last_knob = -1;

    play_ram(&s->flash, "play-k66.flash", 0, 2 * MiB);
    play_ram(&s->sram_l, "play-k66.sram-l",
             0x1fff0000, 64 * KiB);
    play_ram(&s->sram_u, "play-k66.sram-u",
             0x20000000, 192 * KiB);
    play_ram(&s->sdram, "play-k66.sdram",
             0x70000000, 32 * MiB);

    object_initialize_child(OBJECT(machine), "armv7m", &s->armv7m, TYPE_ARMV7M);
    core = DEVICE(&s->armv7m);
    clock_set_hz(clock, 180000000);
    qdev_connect_clock_in(core, "cpuclk", clock);
    qdev_connect_clock_in(core, "refclk", clock);
    qdev_prop_set_string(core, "cpu-type", machine->cpu_type);
    qdev_prop_set_uint32(core, "num-irq", 128);
    qdev_prop_set_bit(core, "enable-bitband", true);
    object_property_set_link(OBJECT(core), "memory",
                             OBJECT(get_system_memory()), &error_abort);
    sysbus_realize(SYS_BUS_DEVICE(core), &error_fatal);

    s->dma0_irq = qdev_get_gpio_in(core, 0);
    s->dma1_irq = qdev_get_gpio_in(core, 1);
    play_audio_open(machine, &s->audio_be, &s->audio_voice,
                    &s->audio_queue);
    if (s->audio_voice) {
        s->audio_exit.notify = play_k66_audio_exit;
        qemu_add_exit_notifier(&s->audio_exit);
    }
    s->led_dma_timer = timer_new_ns(QEMU_CLOCK_VIRTUAL,
                                     play_k66_led_dma_complete, s);
    s->audio_timer = timer_new_ns(QEMU_CLOCK_VIRTUAL,
                                  play_k66_audio_tick, s);
    s->encoder_timer = timer_new_ms(QEMU_CLOCK_VIRTUAL,
                                    play_k66_encoder_tick, s);
    s->encoder_pin_bits = 3;
    s->encoder_sampled_bits = 3;
    s->gpio_d_pdor = 1u << 15; /* EVE CS# deasserted at reset. */
    s->eve_mem = g_malloc0(4 * MiB);
    s->eve_mem[0x302000] = 0x7c; /* FT81x REG_ID. */
    s->eve_mem[0x302574] = 0xfc; /* REG_CMDB_SPACE = 4092. */
    s->eve_mem[0x302575] = 0x0f;

    create_unimplemented_device("play-k66.peripherals", 0x40000000, 0x01000000);
    play_midi_init(&s->midi, machine, core, false);
    s->usb0_irq = qdev_get_gpio_in(core, 53);
    s->usb0_host_present = serial_hd(1) != NULL;
    if (s->usb0_host_present) {
        qemu_chr_fe_init(&s->usb0_chr, serial_hd(1), &error_fatal);
        qemu_chr_fe_set_handlers(&s->usb0_chr, play_k66_usb0_can_receive,
                                 play_k66_usb0_receive, NULL, NULL, s, NULL,
                                 true);
    }
    s->usb0_host_timer = timer_new_ns(QEMU_CLOCK_VIRTUAL,
                                      play_k66_usb0_host_tick, s);
    memory_region_init_io(&s->usb0, OBJECT(machine), &play_k66_usb0_ops, s,
                          "play-k66.usb0", sizeof(s->usb0_regs));
    memory_region_add_subregion_overlap(get_system_memory(), 0x40072000,
                                        &s->usb0, 1);
    memory_region_init_io(&s->dma, OBJECT(machine), &play_k66_dma_ops,
                          s, "play-k66.dma", sizeof(s->dma_regs));
    memory_region_add_subregion_overlap(get_system_memory(), 0x40008000,
                                        &s->dma, 1);
    memory_region_init_io(&s->dmamux, OBJECT(machine), &play_k66_dmamux_ops,
                          s, "play-k66.dmamux", sizeof(s->dmamux_regs));
    memory_region_add_subregion_overlap(get_system_memory(), 0x40021000,
                                        &s->dmamux, 1);
    memory_region_init_io(&s->i2s0, OBJECT(machine), &play_k66_i2s_ops,
                          s, "play-k66.i2s0", 0x100);
    memory_region_add_subregion_overlap(get_system_memory(), 0x4002f000,
                                        &s->i2s0, 1);
    memory_region_init_io(&s->spi2, OBJECT(machine), &play_k66_spi2_ops,
                          s, "play-k66.spi2", sizeof(s->spi2_regs));
    memory_region_add_subregion_overlap(get_system_memory(), 0x400ac000,
                                        &s->spi2, 1);
    memory_region_init_io(&s->gpio_a, OBJECT(machine), &play_k66_gpio_a_ops,
                          s, "play-k66.gpio-a", 0x18);
    memory_region_add_subregion_overlap(get_system_memory(), 0x400ff000,
                                        &s->gpio_a, 1);
    memory_region_init_io(&s->port_a, OBJECT(machine), &play_k66_port_a_ops,
                          s, "play-k66.port-a", 0xa4);
    memory_region_add_subregion_overlap(get_system_memory(), 0x40049000,
                                        &s->port_a, 1);
    memory_region_init_io(&s->gpio_d, OBJECT(machine), &play_k66_gpio_d_ops,
                          s, "play-k66.gpio-d", 0x18);
    memory_region_add_subregion_overlap(get_system_memory(), 0x400ff0c0,
                                        &s->gpio_d, 1);
    memory_region_init_io(&s->port_e, OBJECT(machine), &play_k66_port_e_ops,
                          s, "play-k66.port-e", sizeof(s->port_e_regs));
    memory_region_add_subregion_overlap(get_system_memory(), 0x4004d000,
                                        &s->port_e, 1);
    s->gpio_e_regs[0x13] = 0x0c; /* TCA8418 INT# pins 26/27 idle high. */
    memory_region_init_io(&s->gpio_e, OBJECT(machine), &play_k66_gpio_e_ops,
                          s, "play-k66.gpio-e", sizeof(s->gpio_e_regs));
    memory_region_add_subregion_overlap(get_system_memory(), 0x400ff100,
                                        &s->gpio_e, 1);
    play_sd_controller_init(machine, &s->sdhc, TYPE_FSL_ESDHC_LE,
                            0x400b1000, qdev_get_gpio_in(core, 81), true);
    play_dwt_init(machine, &s->armv7m, &s->dwt, 180);
    memory_region_init_io(&s->mcg, OBJECT(machine), &play_k66_mcg_ops,
                          s, "play-k66.mcg", 8);
    memory_region_add_subregion_overlap(get_system_memory(), 0x40064000,
                                        &s->mcg, 1);
    memory_region_init_io(&s->osc, OBJECT(machine), &play_k66_osc_ops,
                          s, "play-k66.osc", 4);
    memory_region_add_subregion_overlap(get_system_memory(), 0x40065000,
                                        &s->osc, 1);
    memory_region_init_io(&s->smc, OBJECT(machine), &play_k66_smc_ops,
                          s, "play-k66.smc", 4);
    memory_region_add_subregion_overlap(get_system_memory(), 0x4007e000,
                                        &s->smc, 1);
    memory_region_init_io(&s->ftfe, OBJECT(machine), &play_k66_ftfe_ops,
                          s, "play-k66.ftfe", 1);
    memory_region_add_subregion_overlap(get_system_memory(), 0x40020000,
                                        &s->ftfe, 1);
    for (unsigned i = 0; i < 2; i++) {
        PlayK66I2CBus *bus = &s->i2c[i];
        bus->machine = s;
        bus->index = i ? 2 : 0;
        bus->status = 0x80; /* S.TCF resets with no transfer in progress. */
        memory_region_init_io(&bus->mr, OBJECT(machine), &play_k66_i2c_ops,
                              bus, i ? "play-k66.i2c2" : "play-k66.i2c0", 12);
        memory_region_add_subregion_overlap(get_system_memory(),
                                            i ? 0x400e6000 : 0x40066000,
                                            &bus->mr, 1);
    }
    for (unsigned i = 0; i < 2; i++) {
        PlayK66ADC *adc = &s->adc[i];
        adc->machine = s;
        adc->index = i;
        memory_region_init_io(&adc->mr, OBJECT(machine), &play_k66_adc_ops,
                              adc, i ? "play-k66.adc1" : "play-k66.adc0",
                              sizeof(adc->regs));
        memory_region_add_subregion_overlap(get_system_memory(),
                                            i ? 0x400bb000 : 0x4003b000,
                                            &adc->mr, 1);
    }
    armv7m_load_kernel(s->armv7m.cpu, machine->kernel_filename, 0, 2 * MiB);
    s->input_handler = qemu_input_handler_register(core, &play_k66_input_handler);
    qemu_input_handler_activate(s->input_handler);
    if (getenv("PLAY_SKIN_PATH")) {
        play_skin = play_skin_new(core, getenv("PLAY_SKIN_PATH"),
                                  "PLAY K66 EMULATOR");
    }
}

static uint64_t play_rt_osc_read(void *opaque, hwaddr offset, unsigned size)
{
    /* XTALOSC24M LOWPWR_CTRL: the 24 MHz oscillator is stable. */
    return 0x00010000;
}

static void play_rt_osc_write(void *opaque, hwaddr offset,
                              uint64_t value, unsigned size)
{
}

static const MemoryRegionOps play_rt_osc_ops = {
    .read = play_rt_osc_read,
    .write = play_rt_osc_write,
    .endianness = DEVICE_NATIVE_ENDIAN,
    .valid.min_access_size = 4,
    .valid.max_access_size = 4,
};

static uint64_t play_rt_misc0_read(void *opaque, hwaddr offset, unsigned size)
{
    /* XTALOSC24M MISC0.OSC_XTALOK is asserted once the crystal is ready. */
    return 0x00008000;
}

static const MemoryRegionOps play_rt_misc0_ops = {
    .read = play_rt_misc0_read,
    .write = play_rt_osc_write,
    .endianness = DEVICE_NATIVE_ENDIAN,
    .valid.min_access_size = 4,
    .valid.max_access_size = 4,
};

static uint64_t play_rt_iomuxc_gpr_read(void *opaque, hwaddr offset,
                                        unsigned size)
{
    PlayRTMachine *s = opaque;
    return s->iomuxc_gpr_regs[offset >> 2];
}

static void play_rt_iomuxc_gpr_write(void *opaque, hwaddr offset,
                                     uint64_t value, unsigned size)
{
    PlayRTMachine *s = opaque;
    s->iomuxc_gpr_regs[offset >> 2] = value;
}

static const MemoryRegionOps play_rt_iomuxc_gpr_ops = {
    .read = play_rt_iomuxc_gpr_read,
    .write = play_rt_iomuxc_gpr_write,
    .endianness = DEVICE_NATIVE_ENDIAN,
    .valid.min_access_size = 4,
    .valid.max_access_size = 4,
};

static bool play_rt_is_pll(hwaddr group)
{
    switch (group) {
    case 0x00: case 0x10: case 0x20: case 0x30:
    case 0x70: case 0xa0: case 0xe0:
        return true;
    default:
        return false;
    }
}

static uint64_t play_rt_analog_read(void *opaque, hwaddr offset,
                                    unsigned size)
{
    PlayRTMachine *s = opaque;
    hwaddr group = offset & ~0xf;
    uint32_t value = s->analog_regs[group >> 4];

    if (group == 0x100) {
        /* PFD outputs become stable when their fraction is valid and ungated. */
        for (unsigned i = 0; i < 4; i++) {
            uint32_t shift = i * 8u;
            uint32_t frac = (value >> shift) & 0x3fu;
            if (frac >= 12u && frac <= 35u && !(value & (0x80u << shift))) {
                value |= 0x40u << shift;
            }
        }
    }

    bool powered = (group == 0x10 || group == 0x20) ?
                   (value & 0x1000) : !(value & 0x1000);
    if (group == 0x30) {
        powered = (value & 0x2000) && !(value & 0x1000);
    }

    if (play_rt_is_pll(group) && powered) {
        value |= 0x80000000; /* LOCK once powered. */
    }
    return value;
}

static void play_rt_analog_write(void *opaque, hwaddr offset,
                                 uint64_t value, unsigned size)
{
    PlayRTMachine *s = opaque;
    hwaddr group = offset & ~0xf;
    uint32_t *reg = &s->analog_regs[group >> 4];

    switch (offset & 0xf) {
    case 0: *reg = value; break;
    case 4: *reg |= value; break;
    case 8: *reg &= ~value; break;
    case 12: *reg ^= value; break;
    }
    if (play_rt_is_pll(group)) {
        *reg &= ~0x80000000; /* LOCK is read-only. */
    } else if (group == 0x100) {
        *reg &= ~0x40404040u; /* PFD STABLE bits are read-only. */
    }
}

static const MemoryRegionOps play_rt_analog_ops = {
    .read = play_rt_analog_read,
    .write = play_rt_analog_write,
    .endianness = DEVICE_NATIVE_ENDIAN,
    .valid.min_access_size = 4,
    .valid.max_access_size = 4,
};

static uint64_t play_rt_ccm_read(void *opaque, hwaddr offset, unsigned size)
{
    PlayRTMachine *s = opaque;
    if (offset == 0x48) {
        return 0; /* Divider handshake completes synchronously. */
    }
    return s->ccm_regs[offset >> 2];
}

static void play_rt_ccm_write(void *opaque, hwaddr offset,
                              uint64_t value, unsigned size)
{
    PlayRTMachine *s = opaque;
    if (offset != 0x48) {
        s->ccm_regs[offset >> 2] = value;
    }
}

static const MemoryRegionOps play_rt_ccm_ops = {
    .read = play_rt_ccm_read,
    .write = play_rt_ccm_write,
    .endianness = DEVICE_NATIVE_ENDIAN,
    .valid.min_access_size = 4,
    .valid.max_access_size = 4,
};

static uint64_t play_rt_semc_read(void *opaque, hwaddr offset, unsigned size)
{
    PlayRTMachine *s = opaque;

    if (offset == 0x3c) {
        return (s->semc_ip_done ? 1u : 0u) |
               (s->semc_ip_error ? 2u : 0u);
    }
    if (offset == 0xc0) {
        return 1; /* STS0.IDLE */
    }
    if (offset == 0xfc && getenv("PLAY_SEMC_STRICT")) {
        return s->semc_ip_stage; /* Emulator-only probe counter. */
    }
    return s->semc_regs[offset >> 2];
}

static void play_rt_semc_write(void *opaque, hwaddr offset,
                               uint64_t value, unsigned size)
{
    PlayRTMachine *s = opaque;

    if (offset == 0x3c) {
        if (value & 1) {
            s->semc_ip_done = false; /* W1C */
        }
        if (value & 2) {
            s->semc_ip_error = false;
        }
    } else {
        s->semc_regs[offset >> 2] = value;
        if (offset == 0) {
            s->semc_regs[0] &= ~1u; /* MCR software reset self-clears. */
            if (value & 1u) {
                s->semc_ip_stage = 0;
                s->semc_ip_error = false;
            }
        }
        if (offset == 0x9c && (value >> 16) == 0xa55a) {
            s->semc_ip_done = true;
            if (getenv("PLAY_SEMC_STRICT")) {
                static const uint8_t expected[4] = { 15u, 12u, 12u, 10u };
                unsigned stage = s->semc_ip_stage;
                uint32_t address = stage < 4u ? 0x80000000u : 0x81000000u;
                if (stage >= 8u || s->semc_regs[0x90 / 4] != address ||
                    (value & 0xffffu) != expected[stage & 3u] ||
                    ((stage & 3u) == 3u &&
                     s->semc_regs[0xa0 / 4] != 0x30u)) {
                    s->semc_ip_error = true;
                } else {
                    s->semc_ip_stage++;
                }
            }
        }
    }
}

static const MemoryRegionOps play_rt_semc_ops = {
    .read = play_rt_semc_read,
    .write = play_rt_semc_write,
    .endianness = DEVICE_NATIVE_ENDIAN,
    .valid.min_access_size = 4,
    .valid.max_access_size = 4,
};

static uint64_t play_rt_dcdc_read(void *opaque, hwaddr offset, unsigned size)
{
    PlayRTMachine *s = opaque;
    uint32_t value = s->dcdc_regs[offset >> 2];

    if (offset == 0) {
        value |= 0xa0000000; /* 24 MHz XTAL and DC output are ready. */
    }
    return value;
}

static void play_rt_dcdc_write(void *opaque, hwaddr offset,
                               uint64_t value, unsigned size)
{
    PlayRTMachine *s = opaque;
    s->dcdc_regs[offset >> 2] = value;
}

static const MemoryRegionOps play_rt_dcdc_ops = {
    .read = play_rt_dcdc_read,
    .write = play_rt_dcdc_write,
    .endianness = DEVICE_NATIVE_ENDIAN,
    .valid.min_access_size = 4,
    .valid.max_access_size = 4,
};


static uint64_t play_dwt_read(void *opaque, hwaddr offset, unsigned size)
{
    PlayDWT *dwt = opaque;

    if (offset == 0) {
        return dwt->ctrl;
    }
    if (!(dwt->ctrl & 1u)) {
        return dwt->base_count;
    }
    int64_t elapsed = qemu_clock_get_ns(QEMU_CLOCK_VIRTUAL) - dwt->base_ns;
    return dwt->base_count + (uint32_t)((uint64_t)(elapsed < 0 ? 0 : elapsed) *
                                        dwt->cycles_per_us / 1000u);
}

static void play_dwt_write(void *opaque, hwaddr offset,
                           uint64_t value, unsigned size)
{
    PlayDWT *dwt = opaque;
    if (offset == 0) {
        dwt->base_count = play_dwt_read(dwt, 4, 4);
        dwt->base_ns = qemu_clock_get_ns(QEMU_CLOCK_VIRTUAL);
        dwt->ctrl = value;
    } else if (offset == 4) {
        dwt->base_count = value;
        dwt->base_ns = qemu_clock_get_ns(QEMU_CLOCK_VIRTUAL);
    }
}

static const MemoryRegionOps play_dwt_ops = {
    .read = play_dwt_read,
    .write = play_dwt_write,
    .endianness = DEVICE_NATIVE_ENDIAN,
    .valid.min_access_size = 4,
    .valid.max_access_size = 4,
};

static void play_dwt_init(MachineState *machine, ARMv7MState *armv7m,
                          PlayDWT *dwt, uint32_t cycles_per_us)
{
    dwt->cycles_per_us = cycles_per_us;
    memory_region_init_io(&dwt->mr, OBJECT(machine), &play_dwt_ops,
                          dwt, "play.dwt", 8);
    memory_region_add_subregion_overlap(&armv7m->container, 0xe0001000,
                                        &dwt->mr, 2);
}

static uint32_t play_rt_gpt1_clock_hz(PlayRTMachine *s)
{
    uint32_t source = (s->gpt1_cr >> 6) & 7u;
    if (source == 5u) {
        uint32_t divider = s->gpt1_compare_timer ?
                           ((s->gpt1_pr >> 12) & 15u) + 1u : 1u;
        return (s->gpt1_cr & (1u << 10)) ? 24000000u / divider : 0u;
    }
    if (source == 4u) {
        return 32768u;
    }
    if (source != 1u) {
        return 0u;
    }
    uint32_t cbcdr = s->ccm_regs[0x14 / 4];
    uint32_t cbcmr = s->ccm_regs[0x18 / 4];
    uint32_t pll2 = 24000000u *
                    ((s->analog_regs[0x30 / 16] & 1u) ? 22u : 20u);
    uint32_t periph;
    if (cbcdr & (1u << 25)) {
        switch ((cbcmr >> 12) & 3u) {
        case 0u: periph = 24000000u *
            ((s->analog_regs[0x10 / 16] & 1u) ? 22u : 20u); break;
        case 1u: periph = 24000000u; break;
        case 2u: periph = pll2; break;
        default: return 0u;
        }
        periph /= ((cbcdr >> 27) & 7u) + 1u;
    } else {
        switch ((cbcmr >> 18) & 3u) {
        case 0u: periph = pll2; break;
        case 1u:
        case 2u: {
            uint32_t pfd = s->analog_regs[0x100 / 16];
            uint32_t frac = ((cbcmr >> 18) & 3u) == 1u ?
                            ((pfd >> 16) & 0x3fu) : (pfd & 0x3fu);
            if (frac == 0u) return 0u;
            periph = (uint32_t)((uint64_t)pll2 * 18u / frac);
            break;
        }
        default:
            periph = 12000000u * (s->analog_regs[0] & 0x7fu) /
                     ((s->ccm_regs[0x10 / 4] & 7u) + 1u);
            break;
        }
    }
    return periph / (((cbcdr >> 10) & 7u) + 1u) /
           (((cbcdr >> 8) & 3u) + 1u);
}

static uint32_t play_rt_gpt1_count(PlayRTMachine *s)
{
    if (!(s->gpt1_cr & 1u)) {
        return s->gpt1_base_count;
    }
    int64_t elapsed = qemu_clock_get_ns(QEMU_CLOCK_VIRTUAL) -
                      s->gpt1_base_ns;
    uint32_t hz = play_rt_gpt1_clock_hz(s);
    uint64_t ticks = muldiv64((uint64_t)(elapsed < 0 ? 0 : elapsed) / 1000u,
                              hz, 1000000u * (1u + (s->gpt1_pr & 0xfffu)));
    return s->gpt1_base_count + (uint32_t)ticks;
}

static void synth_gpt1_update_irq(PlayRTMachine *s)
{
    qemu_set_irq(qdev_get_gpio_in(DEVICE(&s->armv7m), 100),
                 !!(s->gpt1_sr & s->gpt1_ir & 1u));
}

static void synth_gpt1_compare(void *opaque)
{
    PlayRTMachine *s = opaque;

    s->gpt1_sr |= 1u;
    synth_gpt1_update_irq(s);
}

static void synth_gpt1_schedule(PlayRTMachine *s)
{
    timer_del(s->gpt1_compare_timer);
    uint32_t hz = play_rt_gpt1_clock_hz(s) / (1u + (s->gpt1_pr & 0xfffu));
    if (!(s->gpt1_cr & 1u) || !(s->gpt1_ir & 1u) || !hz) {
        return;
    }

    uint32_t ticks = s->gpt1_ocr1 - play_rt_gpt1_count(s);
    uint64_t delay = (ticks * 1000000000ull + hz - 1u) / hz;
    timer_mod_ns(s->gpt1_compare_timer,
                 qemu_clock_get_ns(QEMU_CLOCK_VIRTUAL) + delay);
}

static uint64_t play_rt_gpt1_read(void *opaque, hwaddr offset, unsigned size)
{
    PlayRTMachine *s = opaque;
    switch (offset) {
    case 0: return s->gpt1_cr;
    case 4: return s->gpt1_pr;
    case 8: return s->gpt1_sr;
    case 0xc: return s->gpt1_ir;
    case 0x10: return s->gpt1_ocr1;
    case 0x24: return play_rt_gpt1_count(s);
    default: return 0;
    }
}

static void play_rt_gpt1_write(void *opaque, hwaddr offset,
                               uint64_t value, unsigned size)
{
    PlayRTMachine *s = opaque;
    if (offset == 0) {
        uint32_t old_count = play_rt_gpt1_count(s);
        if (s->gpt1_compare_timer && (value & 0x8000)) {
            s->gpt1_pr = s->gpt1_sr = s->gpt1_ir = 0;
            s->gpt1_ocr1 = UINT32_MAX;
            value = 0;
        }
        s->gpt1_cr = value;
        s->gpt1_base_count = value & 1u ? old_count : 0u;
        s->gpt1_base_ns = qemu_clock_get_ns(QEMU_CLOCK_VIRTUAL);
    } else if (offset == 4) {
        s->gpt1_base_count = play_rt_gpt1_count(s);
        s->gpt1_base_ns = qemu_clock_get_ns(QEMU_CLOCK_VIRTUAL);
        s->gpt1_pr = value;
    } else if (s->gpt1_compare_timer) {
        switch (offset) {
        case 8: s->gpt1_sr &= ~value; break; /* SR is W1C. */
        case 0xc: s->gpt1_ir = value & 1u; break;
        case 0x10: s->gpt1_ocr1 = value; break;
        }
    }
    if (s->gpt1_compare_timer) {
        synth_gpt1_update_irq(s);
        synth_gpt1_schedule(s);
    }
}

static const MemoryRegionOps play_rt_gpt1_ops = {
    .read = play_rt_gpt1_read,
    .write = play_rt_gpt1_write,
    .endianness = DEVICE_NATIVE_ENDIAN,
    .valid.min_access_size = 4,
    .valid.max_access_size = 4,
};

static uint64_t play_rt_lpi2c_read(void *opaque, hwaddr offset,
                                   unsigned size)
{
    PlayRTI2CBus *s = opaque;

    if (offset == 0x14) {
        return s->lpi2c_status | 1 |
               (s->codec_rx_count ? 2 : 0); /* TDF and optional RDF. */
    }
    if (offset == 0x5c) {
        return s->codec_rx_count << 16; /* RXCOUNT; TXCOUNT is zero. */
    }
    if (offset == 0x70) {
        if (s->codec_rx_count) {
            uint8_t byte;

            if (s->touch_selected && s->key_read) {
                switch (s->key_ptr++) {
                case 3: byte = s->touch_state & 0x3f; break;
                case 4: byte = s->touch_state >> 6; break;
                case 0xfd: byte = 0x3a; break;
                default: byte = s->key_regs[(uint8_t)(s->key_ptr - 1)]; break;
                }
            } else if (s->key_selected && s->key_read) {
                if (s->key_ptr == 3) { /* KEY_LCK_EC. */
                    byte = (s->key_regs[3] & 0xf0) | s->key_count;
                } else if (s->key_ptr == 4 && s->key_count) { /* FIFO. */
                    byte = s->key_events[s->key_head];
                    s->key_head = (s->key_head + 1) % 10;
                    s->key_count--;
                    qemu_log_mask(LOG_UNIMP,
                                  "play-rt.lpi2c%u: keypad event %02x\n",
                                  s->bus_index, byte);
                } else {
                    byte = s->key_regs[s->key_ptr];
                }
            } else {
                uint16_t reg = s->codec_regs[(s->codec_ptr >> 1) & 127];
                byte = s->codec_rx_phase ? reg & 0xff : reg >> 8;
                s->codec_rx_phase ^= 1;
                if (!s->codec_rx_phase) {
                    s->codec_ptr += 2;
                }
            }
            s->codec_rx_count--;
            return byte;
        }
        return 0x4000; /* MRDR.RXEMPTY */
    }
    return s->lpi2c_regs[offset >> 2];
}

static void play_rt_lpi2c_write(void *opaque, hwaddr offset,
                                uint64_t value, unsigned size)
{
    PlayRTI2CBus *s = opaque;

    if (offset == 0x14) {
        s->lpi2c_status &= ~value; /* MSR flags are write-one-to-clear. */
        return;
    }
    s->lpi2c_regs[offset >> 2] = value;
    if (offset == 0x10) {
        s->lpi2c_regs[offset >> 2] &= ~0x6u; /* FIFO/software reset bits. */
    }
    if (offset == 0x60) {
        unsigned cmd = (value >> 8) & 7;

        if (s->lpi2c_log_count++ < 64) {
            qemu_log_mask(LOG_UNIMP, "play-rt.lpi2c%u: MTDR cmd=%u data=0x%02x\n",
                          s->bus_index, cmd, (unsigned)value & 0xff);
        }

        if (cmd == 4) { /* START with seven-bit target address. */
            qemu_log_mask(LOG_UNIMP, "play-rt.lpi2c%u: START address 0x%02x %s\n",
                          s->bus_index, (unsigned)(value >> 1) & 0x7f,
                          value & 1 ? "read" : "write");
            s->codec_selected = s->bus_index == 1 &&
                                ((value >> 1) & 0x7f) == 0x0a;
            s->codec_read = !!(value & 1);
            s->touch_selected = s->touch_present && ((value >> 1) & 0x7f) == 0x28;
            s->key_selected = !s->touch_present && ((value >> 1) & 0x7f) == 0x34 &&
                              !(s->bus_index == 1 &&
                                getenv("PLAY_I2C1_NO_KEYPAD"));
            s->key_read = !!(value & 1);
            if ((s->key_selected || s->touch_selected) && !s->key_read) {
                s->key_expect_register = true;
            }
            if (!s->codec_read) {
                s->codec_tx_len = 0;
            }
            if (!s->codec_selected && !s->key_selected && !s->touch_selected) {
                s->lpi2c_status |= 0x400; /* NDF: no target model yet. */
            }
        } else if (cmd == 0 && s->codec_selected && !s->codec_read) {
            if (s->codec_tx_len < sizeof(s->codec_tx)) {
                s->codec_tx[s->codec_tx_len++] = value;
            }
            if (s->codec_tx_len == 2) {
                s->codec_ptr = (s->codec_tx[0] << 8) | s->codec_tx[1];
            } else if (s->codec_tx_len == 4) {
                s->codec_regs[(s->codec_ptr >> 1) & 127] =
                    (s->codec_tx[2] << 8) | s->codec_tx[3];
            }
        } else if (cmd == 0 && (s->key_selected || s->touch_selected) &&
                   !s->key_read) {
            if (s->key_expect_register) {
                s->key_ptr = value;
                s->key_expect_register = false;
            } else {
                s->key_regs[s->key_ptr] = value;
            }
        } else if (cmd == 1 && ((s->codec_selected && s->codec_read) ||
                                ((s->key_selected || s->touch_selected) &&
                                 s->key_read))) {
            s->codec_rx_count = ((unsigned)value & 0xff) + 1;
            s->codec_rx_phase = 0;
        } else if (cmd == 2) {
            s->lpi2c_status |= 0x200; /* SDF: STOP detected. */
            s->codec_selected = false;
            s->key_selected = false;
            s->touch_selected = false;
        }
    }
}

static const MemoryRegionOps play_rt_lpi2c_ops = {
    .read = play_rt_lpi2c_read,
    .write = play_rt_lpi2c_write,
    .endianness = DEVICE_NATIVE_ENDIAN,
    .valid.min_access_size = 4,
    .valid.max_access_size = 4,
};

static uint64_t play_rt_adc_read(void *opaque, hwaddr offset, unsigned size)
{
    PlayRTADC *adc = opaque;
    PlayRTMachine *s = adc->machine;

    if (offset == 0x20) {
        return 1; /* HS.COCO0: software conversion complete. */
    }
    if (offset >= 0x24 && offset < 0x44) {
        if (offset == 0x24 && adc->index == 1 &&
            s->last_knob == adc->sampled_mux &&
            s->knob_sample_logs++ < 8) {
            qemu_log_mask(LOG_UNIMP,
                          "play-rt.adc1: knob %u axis %u raw %u\n",
                          adc->sampled_mux, adc->sampled_axis, adc->result);
        }
        return offset == 0x24 && adc->index == 1 ? adc->result : 0x800;
    }
    return adc->regs[offset >> 2];
}

static void synth_input_step_knob(PlayRTMachine *s, unsigned knob);

static void play_rt_adc_write(void *opaque, hwaddr offset,
                              uint64_t value, unsigned size)
{
    PlayRTADC *adc = opaque;
    adc->regs[offset >> 2] = value;
    if (offset == 0 && adc->index == 1) {
        PlayRTMachine *s = adc->machine;
        uint32_t select = s->gpio2_regs[0];
        unsigned mux = ((select >> 25) & 1) |
                       (((select >> 24) & 1) << 1) |
                       (((select >> 16) & 1) << 2) |
                       (((select >> 17) & 1) << 3);
        unsigned channel = value & 31;
        if (mux < 15 && (channel == 13 || channel == 5)) {
            if (s->synth_panel.touch_timer && channel == 13 &&
                (adc->sampled_mux != mux || adc->sampled_axis)) {
                synth_input_step_knob(s, mux);
            }
            adc->sampled_mux = mux;
            adc->sampled_axis = channel == 5;
            if (s->synth_panel.touch_timer) {
                adc->result = s->synth_panel.knob_adc[mux][channel == 5];
            } else {
                adc->result = channel == 13 ?
                              play_knob_a[s->knob_phase[mux]] :
                              play_knob_b[s->knob_phase[mux]];
            }
        } else {
            adc->result = 0x800;
        }
    }
    if (offset == 0x48) {
        adc->regs[offset >> 2] &= ~0x80u; /* GC.CAL self-clears. */
    }
}

static const MemoryRegionOps play_rt_adc_ops = {
    .read = play_rt_adc_read,
    .write = play_rt_adc_write,
    .endianness = DEVICE_NATIVE_ENDIAN,
    .valid.min_access_size = 4,
    .valid.max_access_size = 4,
};

static uint64_t play_rt_enc1_read(void *opaque, hwaddr offset, unsigned size)
{
    PlayRTMachine *s = opaque;

    if (offset == 0x0e) { /* UPOS latches the 32-bit position. */
        s->enc1_snapshot = s->enc1_position;
        if (s->enc1_position && s->enc1_sample_logs++ < 8) {
            qemu_log_mask(LOG_UNIMP, "play-rt.enc1: position %d\n",
                          (int32_t)s->enc1_position);
        }
        return s->enc1_snapshot >> 16;
    }
    if (offset == 0x10) {
        return s->enc1_position & 0xffff;
    }
    if (offset == 0x12) {
        return s->enc1_snapshot >> 16;
    }
    if (offset == 0x14) { /* LPOSH is the low half latched by UPOS. */
        return s->enc1_snapshot & 0xffff;
    }
    return s->enc1_regs[offset >> 1];
}

static void play_rt_enc1_write(void *opaque, hwaddr offset,
                               uint64_t value, unsigned size)
{
    PlayRTMachine *s = opaque;

    s->enc1_regs[offset >> 1] = value;
    if (offset == 0 && (value & 0x800)) { /* CTRL.SWIP: load initial position. */
        s->enc1_position = ((uint32_t)s->enc1_regs[0x16 >> 1] << 16) |
                           s->enc1_regs[0x18 >> 1];
        s->enc1_snapshot = s->enc1_position;
        s->enc1_regs[0] &= ~0x800;
    }
}

static const MemoryRegionOps play_rt_enc1_ops = {
    .read = play_rt_enc1_read,
    .write = play_rt_enc1_write,
    .endianness = DEVICE_LITTLE_ENDIAN,
    .valid.min_access_size = 2,
    .valid.max_access_size = 2,
};

static void play_rt_eve_consume(PlayRTLPSPI *spi)
{
    uint16_t write = lduw_le_p(spi->eve_mem + 0x3020fc) & 0xfff;
    play_eve_process_cmd(spi->eve_mem, &spi->eve_cmd_read, write,
                         &spi->eve_dl_offset, &spi->swaps, "play-rt.eve", spi);
    if (spi->eve_swap_timer) {
        play_eve_set_command_space(spi->eve_mem, spi->eve_cmd_read, write);
    }
}

static void synth_eve_vblank(void *opaque)
{
    PlayRTLPSPI *spi = opaque;

    spi->eve_mem[0x302054] = 0;
    play_eve_present(spi->eve_mem, spi->eve_pending_dl, &spi->swaps, "play-rt.eve");
    play_rt_eve_consume(spi);
}

static void play_rt_eve_write(PlayRTLPSPI *spi, uint32_t addr, uint8_t byte)
{
    if (addr >= 4 * MiB) {
        return;
    }
    if (addr >= 0x302578 && addr <= 0x30257b) {
        play_eve_cmdb_byte(spi->eve_mem, &spi->eve_cmd_read,
                           &spi->eve_dl_offset, &spi->swaps,
                           "play-rt.eve", addr, byte, spi);
        return;
    }
    if (spi->eve_swap_timer && addr == 0x302070 && spi->eve_mem[addr] != byte) {
        spi->eve_scanout_origin = qemu_clock_get_ns(QEMU_CLOCK_VIRTUAL);
    }
    uint8_t old_byte = spi->eve_mem[addr];
    spi->eve_mem[addr] = byte;
    if (spi->eve_swap_timer && addr == 0x302020 && ((old_byte ^ byte) & 1)) {
        /* REG_CPURESET bit 0 holds the coprocessor while the host resets
         * the command pointers. Cancel any swap from the previous list. */
        if (byte & 1) {
            timer_del(spi->eve_swap_timer);
            spi->eve_mem[0x302054] = 0;
            spi->eve_dl_offset = 0;
            stl_le_p(spi->eve_mem + 0x302100, 0);
        } else {
            spi->eve_cmd_read = lduw_le_p(spi->eve_mem + 0x3020f8) & 0xffc;
            play_rt_eve_consume(spi);
        }
    }
    if (addr == 0x302054 && byte) { /* REG_DLSWAP */
        if (byte == 2 && spi->eve_swap_timer && synth_eve_queue_swap(spi, 8 * KiB)) {
            return;
        }
        spi->swaps++;
        spi->eve_mem[addr] = 0; /* Hardware completes the swap. */
        play_skin_eve_swap(play_skin, spi->eve_mem, 8 * KiB);
        qemu_log_mask(LOG_UNIMP, "play-rt.eve: display swap %u\n", spi->swaps);
        if (spi->swaps <= 2) {
            qemu_log_mask(LOG_UNIMP,
                          "play-rt.eve: DL %08x %08x %08x %08x\n",
                          play_eve_dl_word(spi->eve_mem, 0),
                          play_eve_dl_word(spi->eve_mem, 1),
                          play_eve_dl_word(spi->eve_mem, 2),
                          play_eve_dl_word(spi->eve_mem, 3));
        }
    }
    if (addr >= 0x3020fc && addr < 0x302100) {
        if (addr == 0x3020ff && spi->eve_cmd_updates++ < 20) {
            qemu_log_mask(LOG_UNIMP,
                          "play-rt.eve: CMD_WRITE=%04x CMD0=%08x CMD1=%08x\n",
                          spi->eve_mem[0x3020fc] |
                          (spi->eve_mem[0x3020fd] << 8),
                          play_eve_dl_word(spi->eve_mem + 0x8000, 0),
                          play_eve_dl_word(spi->eve_mem + 0x8000, 1));
        }
        if (addr == 0x3020ff &&
            (!spi->eve_swap_timer || !(spi->eve_mem[0x302020] & 1))) {
            play_rt_eve_consume(spi);
        }
    }
    if (addr >= 0x302000 && addr < 0x303000 &&
        spi->eve_log_count++ < 80) {
        qemu_log_mask(LOG_UNIMP, "play-rt.eve: reg[0x%06x] = 0x%02x\n",
                      addr, byte);
    }
}

static uint8_t play_rt_eve_transfer(PlayRTLPSPI *spi, uint8_t byte)
{
    unsigned index = spi->transaction_byte++;

    if (!spi->cs_active) {
        return 0;
    }
    if (index == 0) {
        spi->transaction_write = !!(byte & 0x80);
        spi->transaction_addr = (byte & 0x3f) << 16;
    } else if (index == 1) {
        spi->transaction_addr |= byte << 8;
    } else if (index == 2) {
        spi->transaction_addr |= byte;
    } else if (spi->transaction_write) {
        uint32_t addr = spi->transaction_addr + index - 3;

        /* FT81x wraps a write burst that starts inside the 4 KiB RAM_CMD. */
        if (spi->transaction_addr >= 0x308000 &&
            spi->transaction_addr < 0x309000) {
            addr = 0x308000 + (addr & 0xfff);
        }
        play_rt_eve_write(spi, addr, byte);
    } else if (index >= 4) {
        uint32_t addr = spi->transaction_addr + index - 4;

        if (addr < 4 * MiB) {
            if (addr == 0x302000 && spi->eve_log_count++ < 80) {
                qemu_log_mask(LOG_UNIMP, "play-rt.eve: REG_ID -> 0x%02x\n",
                              spi->eve_mem[addr]);
            }
            return spi->eve_mem[addr];
        }
    }
    return 0;
}

/* Each byte is an individual PCS3 transfer. The panel command position
 * therefore persists across chip-select assertions. */
static uint8_t synth_panel_transfer(PlayRTLPSPI *spi, uint8_t byte)
{
    SynthPanel *panel = container_of(spi, SynthPanel, spi);

    if (!panel->ready || extract32(spi->regs[0x60 / 4], 24, 2) != 3) {
        return 0;
    }
    if (panel->command == 0) {
        if (byte == 1 || byte == 2) {
            panel->command = byte;
            panel->position = 0;
            if (byte == 2) {
                memcpy(panel->snapshot, panel->pads, sizeof(panel->pads));
            }
        }
        return 0;
    }
    if (panel->command == 2) {
        unsigned pos = panel->position++;

        if (pos == 0) {
            return 0xab;
        }
        if (pos == 1) {
            return SYNTH_PAD_COUNT;
        }
        if (pos == SYNTH_PAD_COUNT + 1) {
            panel->command = 0;
            qemu_log_mask(LOG_UNIMP, "synth.panel: returned 60 pad states\n");
        }
        return panel->snapshot[pos - 2];
    }

    panel->led_request[panel->position++] = byte;
    if (panel->position == sizeof(panel->led_request)) {
        unsigned index = panel->led_request[0];

        panel->command = 0;
        if (index < SYNTH_PAD_COUNT &&
            memcmp(panel->leds[index], panel->led_request + 1, 3) != 0) {
            memcpy(panel->leds[index], panel->led_request + 1, 3);
            play_skin_synth_led(play_skin, index, panel->leds[index]);
            qemu_log_mask(LOG_UNIMP, "synth.panel: LED %u = %02x %02x %02x\n",
                          index, panel->leds[index][0], panel->leds[index][1],
                          panel->leds[index][2]);
        }
    }
    return 0;
}

static uint64_t play_rt_lpspi_read(void *opaque, hwaddr offset,
                                   unsigned size)
{
    PlayRTLPSPI *spi = opaque;

    switch (offset) {
    case 0x04: return 0x0404; /* Four-entry TX and RX FIFOs. */
    case 0x14: return 0x401 | (spi->rx_count ? 2 : 0);
    case 0x5c: return spi->rx_count << 16;
    case 0x70: return spi->rx_count ? 0 : 2; /* RSR.RXEMPTY */
    case 0x74:
        if (spi->rx_count) {
            uint32_t value = spi->rx[spi->rx_head];
            spi->rx_head = (spi->rx_head + 1) & 31;
            spi->rx_count--;
            return value;
        }
        return 0;
    default: return spi->regs[offset >> 2];
    }
}

static void play_rt_lpspi_write(void *opaque, hwaddr offset,
                                uint64_t value, unsigned size)
{
    PlayRTLPSPI *spi = opaque;

    if (offset == 0x14) {
        return; /* W1C status bits; immediate transfers leave TX ready. */
    }
    spi->regs[offset >> 2] = value;
    if (offset == 0x10 && (value & (0x2 | 0x200))) {
        spi->rx_head = spi->rx_count = 0;
    }
    if (offset == 0x64 && spi->rx_count < 32) {
        if (spi->eve_mem && spi->log_count++ < 128) {
            qemu_log_mask(LOG_UNIMP,
                          "play-rt.lpspi3: CS=%u byte=%u TDR=0x%08x TCR=0x%08x\n",
                          spi->cs_active, spi->transaction_byte,
                          (unsigned)value, spi->regs[0x60 >> 2]);
        }
        spi->rx[(spi->rx_head + spi->rx_count) & 31] =
            spi->transfer(spi, value);
        spi->rx_count++;
    }
}

static const MemoryRegionOps play_rt_lpspi_ops = {
    .read = play_rt_lpspi_read,
    .write = play_rt_lpspi_write,
    .endianness = DEVICE_NATIVE_ENDIAN,
    .valid.min_access_size = 4,
    .valid.max_access_size = 4,
};

static uint32_t play_rt_dma_reg(PlayRTMachine *s, unsigned offset,
                                unsigned size)
{
    uint32_t value = 0;
    for (unsigned i = 0; i < size; i++) {
        value |= (uint32_t)s->dma_regs[offset + i] << (i * 8);
    }
    return value;
}

static void play_rt_dma_set(PlayRTMachine *s, unsigned offset,
                            uint32_t value, unsigned size)
{
    for (unsigned i = 0; i < size; i++) {
        s->dma_regs[offset + i] = value >> (i * 8);
    }
}

static void play_rt_audio_dma_complete(void *opaque)
{
    PlayRTMachine *s = opaque;
    uint32_t source = play_rt_dma_reg(s, 0x1000, 4);
    uint32_t dest = play_rt_dma_reg(s, 0x1010, 4);
    uint32_t nbytes = play_rt_dma_reg(s, 0x1008, 4);
    uint16_t count = play_rt_dma_reg(s, 0x101e, 2);

    bool q31 = s->synth_panel.ready_timer != NULL;

    if (!(play_rt_dma_reg(s, 0xc, 4) & 1) ||
        dest != 0x40384020 || nbytes != (q31 ? 64 : 32) || count != 32) {
        return;
    }
    play_audio_emit(&s->audio_queue, source, q31);
    if (s->audio_second_half) {
        uint32_t next = play_rt_dma_reg(s, 0x1018, 4);
        uint8_t descriptor[0x20];

        cpu_physical_memory_read(next, descriptor, sizeof(descriptor));
        memcpy(s->dma_regs + 0x1000, descriptor, sizeof(descriptor));
    } else {
        play_rt_dma_set(s, 0x1000, source + (q31 ? 1024 : 512), 4);
        play_rt_dma_set(s, 0x1016, 16, 2);
    }
    s->audio_second_half = !s->audio_second_half;
    play_rt_dma_set(s, 0x24, play_rt_dma_reg(s, 0x24, 4) | 1, 4);
    qemu_set_irq(s->audio_dma_irq, 1);
    if (s->audio_irqs++ < 8) {
        qemu_log_mask(LOG_UNIMP, "play-rt.audio: DMA0 half interrupt %u\n",
                      s->audio_irqs);
    }
    s->audio_next_ns += 2902494;
    timer_mod(s->audio_dma_timer, s->audio_next_ns);
}

static void play_rt_led_dma_complete(void *opaque)
{
    PlayRTMachine *s = opaque;
    const unsigned tcd = 0x1000 + 5 * 0x20;
    uint32_t source = play_rt_dma_reg(s, tcd, 4);
    uint32_t dest = play_rt_dma_reg(s, tcd + 0x10, 4);
    uint16_t count = play_rt_dma_reg(s, tcd + 0x1e, 2);

    if (dest != 0x403a0064 || count != 322 * 24) {
        qemu_log_mask(LOG_UNIMP,
                      "play-rt.led: DMA5 skipped src=0x%08x dst=0x%08x count=%u\n",
                      source, dest, count);
        return;
    }
    if (getenv("PLAY_LED_RAW") && s->led_frames == 0) {
        fprintf(stderr, "play-rt.led: SOFF=%d NBYTES=%u ATTR=0x%x\n",
                (int16_t)play_rt_dma_reg(s, tcd + 4, 2),
                play_rt_dma_reg(s, tcd + 8, 4),
                play_rt_dma_reg(s, tcd + 6, 2));
    }
    play_led_snapshot(source);
    play_rt_dma_set(s, tcd + 0x16, 0, 2); /* TX CITER exhausted. */
    play_rt_dma_set(s, tcd, source + count, 4);
    play_rt_dma_set(s, tcd + 0x1c,
                    play_rt_dma_reg(s, tcd + 0x1c, 2) | 0x80, 2);
    play_rt_dma_set(s, 0x1090,
                    play_rt_dma_reg(s, 0x1090, 4) + count, 4);
    play_rt_dma_set(s, 0x1096, 0, 2); /* RX channel 4 signals completion. */
    play_rt_dma_set(s, 0x109c,
                    play_rt_dma_reg(s, 0x109c, 2) | 0x80, 2);
    play_rt_dma_set(s, 0x24, play_rt_dma_reg(s, 0x24, 4) | (1u << 4), 4);
    qemu_set_irq(s->led_dma_irq, 1);
    if (s->led_frames++ < 4) {
        qemu_log_mask(LOG_UNIMP, "play-rt.led: DMA5 frame %u from 0x%08x\n",
                      s->led_frames, source);
    }
}

static uint64_t play_rt_dma_read(void *opaque, hwaddr offset, unsigned size)
{
    PlayRTMachine *s = opaque;
    return play_rt_dma_reg(s, offset, size);
}

static void play_rt_dma_write(void *opaque, hwaddr offset,
                              uint64_t value, unsigned size)
{
    PlayRTMachine *s = opaque;

    if (offset == 0x24 || offset == 0x2c) { /* INT/ERR are write-one-clear. */
        play_rt_dma_set(s, offset,
                        play_rt_dma_reg(s, offset, 4) & ~(uint32_t)value, 4);
    } else if (offset == 0x1f) { /* CINT */
        unsigned channel = value & 31;
        uint32_t mask = (value & 0x40) ? UINT32_MAX : (1u << channel);
        play_rt_dma_set(s, 0x24, play_rt_dma_reg(s, 0x24, 4) & ~mask, 4);
        qemu_set_irq(s->audio_dma_irq,
                     !!(play_rt_dma_reg(s, 0x24, 4) & 1));
        qemu_set_irq(s->led_dma_irq,
                     !!(play_rt_dma_reg(s, 0x24, 4) & (1u << 4)));
    } else if (offset == 0x1b) { /* SERQ: enable peripheral DMA request. */
        unsigned channel = value & 31;
        play_rt_dma_set(s, 0xc,
                        play_rt_dma_reg(s, 0xc, 4) | (1u << channel), 4);
        if (channel == 0 && !timer_pending(s->audio_dma_timer)) {
            if (!s->audio_next_ns) {
                s->audio_next_ns = qemu_clock_get_ns(QEMU_CLOCK_VIRTUAL) +
                                   2902494;
            }
            timer_mod(s->audio_dma_timer, s->audio_next_ns);
        }
        if (channel == 5 && !timer_pending(s->led_dma_timer)) {
            timer_mod(s->led_dma_timer,
                      qemu_clock_get_ns(QEMU_CLOCK_VIRTUAL) + 1000000);
        }
    } else if (offset == 0x1a) { /* CERQ */
        unsigned channel = value & 31;
        play_rt_dma_set(s, 0xc,
                        play_rt_dma_reg(s, 0xc, 4) & ~(1u << channel), 4);
    } else {
        play_rt_dma_set(s, offset, value, size);
    }
}

static const MemoryRegionOps play_rt_dma_ops = {
    .read = play_rt_dma_read,
    .write = play_rt_dma_write,
    .endianness = DEVICE_LITTLE_ENDIAN,
    .valid.min_access_size = 1,
    .valid.max_access_size = 4,
};

static bool play_rt_button_is_down(PlayRTMachine *s, int channel)
{
    return (channel == 6 && s->synth_panel.encoder_push) ||
           play_button_active(s->held_button, s->latched_buttons,
                              s->shift_down, channel);
}

static uint64_t play_rt_gpio1_read(void *opaque, hwaddr offset, unsigned size)
{
    PlayRTMachine *s = opaque;
    uint32_t value = s->gpio1_regs[offset >> 2];

    if (offset == 0 || offset == 8) {
        /* Stock scans the shared 12-way button mux using GPIO2 select pins
         * 25,24,16,17, then reads active-low GPIO1 pin 14. The SDK reads
         * PSR (+8), while the older modeled stock path reads DR (+0). */
        unsigned code = ((s->gpio2_regs[0] >> 25) & 1) |
                        (((s->gpio2_regs[0] >> 24) & 1) << 1) |
                        (((s->gpio2_regs[0] >> 16) & 1) << 2) |
                        (((s->gpio2_regs[0] >> 17) & 1) << 3);
        value |= 1u << 14;
        int channel = play_button_channel_for_code(code);
        if (play_rt_button_is_down(s, channel)) {
            value &= ~(1u << 14);
            if (s->button_sample_logs++ < 8) {
                qemu_log_mask(LOG_UNIMP,
                              "play-rt.gpio1: active button channel %d, mux code %u\n",
                              channel, code);
            }
        }
        if (s->is_plus) {
            if (s->direct_button12_down) value |= 1u << 20;
            else value &= ~(1u << 20);
        }
    }
    return value;
}

static void play_rt_gpio1_write(void *opaque, hwaddr offset,
                                uint64_t value, unsigned size)
{
    PlayRTMachine *s = opaque;
    uint32_t old_dr = s->gpio1_regs[0];

    switch (offset) {
    case 0x00: s->gpio1_regs[0] = value; break;
    case 0x84: s->gpio1_regs[0] |= value; break;
    case 0x88: s->gpio1_regs[0] &= ~value; break;
    case 0x8c: s->gpio1_regs[0] ^= value; break;
    default: s->gpio1_regs[offset >> 2] = value; break;
    }
    if ((old_dr ^ s->gpio1_regs[0]) & (1u << 28)) {
        s->lpspi3.cs_active = !(s->gpio1_regs[0] & (1u << 28));
        s->lpspi3.transaction_byte = 0;
        if (s->lpspi3.trace_cs) {
            qemu_log_mask(LOG_UNIMP, "play-rt.eve: CS %s\n",
                          s->lpspi3.cs_active ? "low" : "high");
        }
    }
}

static const MemoryRegionOps play_rt_gpio1_ops = {
    .read = play_rt_gpio1_read,
    .write = play_rt_gpio1_write,
    .endianness = DEVICE_NATIVE_ENDIAN,
    .valid.min_access_size = 4,
    .valid.max_access_size = 4,
};

static uint64_t play_rt_gpio2_read(void *opaque, hwaddr offset, unsigned size)
{
    PlayRTMachine *s = opaque;
    if (offset == 0x08) { /* PSR: driven outputs read back at the pad. */
        uint32_t outputs = s->gpio2_regs[1]; /* GDIR */
        return (s->gpio2_regs[2] & ~outputs) |
               (s->gpio2_regs[0] & outputs);
    }
    uint32_t value = s->gpio2_regs[offset >> 2];
    if (offset == 0 && s->synth_panel.ready_timer &&
        !(s->gpio2_regs[1] & SYNTH_SWDIO)) {
        value &= ~SYNTH_SWDIO;
        if (s->synth_panel.boot.input_bit) {
            value |= SYNTH_SWDIO;
        }
    }
    return value;
}

static void synth_panel_update_irq(PlayRTMachine *s)
{
    qemu_set_irq(qdev_get_gpio_in(DEVICE(&s->armv7m), SYNTH_PANEL_IRQ),
                 !!(s->gpio2_regs[5] & s->gpio2_regs[6] & SYNTH_PANEL_READY));
}

static void synth_panel_signal(PlayRTMachine *s)
{
    s->gpio2_regs[6] |= SYNTH_PANEL_READY;
    synth_panel_update_irq(s);
}

static void synth_panel_power_on(void *opaque)
{
    PlayRTMachine *s = opaque;

    s->synth_panel.ready = true;
    qemu_log_mask(LOG_UNIMP, "synth.panel: ready after reset\n");
    synth_panel_signal(s);
}

static void play_rt_gpio2_write(void *opaque, hwaddr offset,
                                uint64_t value, unsigned size)
{
    PlayRTMachine *s = opaque;
    SynthPanel *panel = &s->synth_panel;
    uint32_t old_dr = s->gpio2_regs[0];
    uint32_t old_gdir = s->gpio2_regs[1];

    switch (offset) {
    case 0x00: s->gpio2_regs[0] = value; break;
    case 0x18: s->gpio2_regs[6] &= ~value; break; /* ISR is W1C. */
    case 0x84: s->gpio2_regs[0] |= value; break;
    case 0x88: s->gpio2_regs[0] &= ~value; break;
    case 0x8c: s->gpio2_regs[0] ^= value; break;
    default: s->gpio2_regs[offset >> 2] = value; break;
    }
    if (!panel->ready_timer) {
        return;
    }
    uint32_t dr = s->gpio2_regs[0];
    uint32_t gdir = s->gpio2_regs[1];
    if ((old_gdir ^ gdir) & SYNTH_SWDIO) {
        synth_boot_turnaround(&panel->boot, !(gdir & SYNTH_SWDIO));
    }
    if ((gdir & SYNTH_SWCLK) && !(old_dr & SYNTH_SWCLK) &&
        (dr & SYNTH_SWCLK)) {
        synth_boot_clock(&panel->boot, !(gdir & SYNTH_SWDIO), dr & SYNTH_SWDIO);
    }
    if ((old_dr ^ dr) & SYNTH_PANEL_RESET) {
        if (s->gpio2_regs[0] & SYNTH_PANEL_RESET) {
            timer_mod(panel->ready_timer,
                      qemu_clock_get_ms(QEMU_CLOCK_VIRTUAL) + 1);
        } else {
            timer_del(panel->ready_timer);
            panel->ready = false;
            panel->command = 0;
            memset(panel->leds, 0, sizeof(panel->leds));
            for (unsigned i = 0; i < ARRAY_SIZE(panel->leds); i++) {
                play_skin_synth_led(play_skin, i, panel->leds[i]);
            }
            s->gpio2_regs[6] &= ~SYNTH_PANEL_READY;
            synth_panel_update_irq(s);
        }
    } else if (offset == 0x14 || offset == 0x18) {
        synth_panel_update_irq(s);
    }
}

static const MemoryRegionOps play_rt_gpio2_ops = {
    .read = play_rt_gpio2_read,
    .write = play_rt_gpio2_write,
    .endianness = DEVICE_NATIVE_ENDIAN,
    .valid.min_access_size = 4,
    .valid.max_access_size = 4,
};

static uint64_t play_rt_gpio3_read(void *opaque, hwaddr offset, unsigned size)
{
    PlayRTMachine *s = opaque;

    if (offset == 0) {
        uint32_t inputs = s->usdhc1.device ? ~(1u << 2) : UINT32_MAX;
        uint32_t direction = s->gpio3_regs[1];
        return (s->gpio3_regs[0] & direction) | (inputs & ~direction);
    }
    return s->gpio3_regs[offset >> 2];
}

static void play_rt_gpio3_write(void *opaque, hwaddr offset,
                                uint64_t value, unsigned size)
{
    PlayRTMachine *s = opaque;

    switch (offset) {
    case 0x00: s->gpio3_regs[0] = value; break;
    case 0x84: s->gpio3_regs[0] |= value; break;
    case 0x88: s->gpio3_regs[0] &= ~value; break;
    case 0x8c: s->gpio3_regs[0] ^= value; break;
    default: s->gpio3_regs[offset >> 2] = value; break;
    }
}

static const MemoryRegionOps play_rt_gpio3_ops = {
    .read = play_rt_gpio3_read,
    .write = play_rt_gpio3_write,
    .endianness = DEVICE_NATIVE_ENDIAN,
    .valid.min_access_size = 4,
    .valid.max_access_size = 4,
};

static void play_rt_key_event(PlayRTMachine *s, unsigned bus_index,
                              uint8_t event)
{
    PlayRTI2CBus *bus = &s->i2c[bus_index];

    if (bus->key_count == 10) {
        return;
    }
    if ((event & 0x7f) >= 1 && (event & 0x7f) <= 80) {
        play_skin_pad(play_skin, play_pad_ids[bus_index][(event & 0x7f) - 1],
                      !!(event & 0x80));
    }
    bus->key_events[(bus->key_head + bus->key_count) % 10] = event;
    bus->key_count++;
    bus->key_regs[2] |= 1; /* INT_STAT: key event. */
    s->gpio2_regs[6] |= 1u << (30 + bus_index);
    qemu_irq_pulse(qdev_get_gpio_in(DEVICE(&s->armv7m), 83));
}

static void play_rt_rotate(PlayRTMachine *s, int knob, int direction)
{
    play_skin_rotary(play_skin, knob, direction, s->gesture_active);
    if (knob < 0) {
        s->enc1_position += direction > 0 ? 4u : -4u;
        qemu_log_mask(LOG_UNIMP, "play-rt.enc1: rotated to %d\n",
                      (int32_t)s->enc1_position);
    } else {
        s->knob_phase[knob] = (s->knob_phase[knob] +
                               (direction > 0 ? 1 : 3)) & 3;
        s->last_knob = knob;
        s->knob_sample_logs = 0;
    }
}

static void synth_input_update_pad(PlayRTMachine *s, unsigned index)
{
    SynthPanel *panel = &s->synth_panel;
    bool down = !!((panel->keyboard_pads | panel->latched_pads) & (1ull << index)) ||
                s->held_code == index + 1;
    uint8_t value = down ? 128 : 0;

    if (panel->pads[index] != value) {
        panel->pads[index] = value;
        play_skin_pad(play_skin, index, down);
        qemu_log_mask(LOG_UNIMP, "synth.input: pad %u = %u\n", index, value);
        if (panel->ready) {
            synth_panel_signal(s);
        }
    }
}

static bool synth_input_in_circle(int x, int y, int cx, int cy, int radius)
{
    int dx = x - cx, dy = y - cy;

    return dx * dx + dy * dy <= radius * radius;
}

static int synth_input_knob_at(int x, int y)
{
    for (int i = 0; i < 15; i++) {
        int cx = SYNTH_KNOB_X + (i % 5) * SYNTH_KNOB_STEP_X;
        int cy = SYNTH_KNOB_Y + (i / 5) * SYNTH_KNOB_STEP_Y;

        if (synth_input_in_circle(x, y, cx, cy, SYNTH_KNOB_RADIUS)) {
            return i;
        }
    }
    return -1;
}

static int synth_input_button_at(int x, int y)
{
    for (unsigned i = 0; i < ARRAY_SIZE(synth_panel_buttons); i++) {
        const SynthPanelBox *b = &synth_panel_buttons[i];

        if (x >= b->x && x < b->x + b->w &&
            y >= b->y && y < b->y + b->h) {
            return i;
        }
    }
    return -1;
}

static void synth_input_refresh_button(PlayRTMachine *s, unsigned button)
{
    play_skin_button(play_skin, button, play_rt_button_is_down(s, button));
}

static void synth_input_release_encoder_push(void *opaque)
{
    PlayRTMachine *s = opaque;

    s->synth_panel.encoder_push = false;
    synth_input_refresh_button(s, 6);
}

static void synth_input_release_touch(void *opaque)
{
    PlayRTMachine *s = opaque;

    if (s->gesture_active && s->gesture_knob >= 0) {
        timer_mod(s->synth_panel.touch_timer,
                  qemu_clock_get_ms(QEMU_CLOCK_VIRTUAL) + 150);
        return;
    }
    s->i2c[0].touch_state = s->i2c[1].touch_state = 0;
}

static void synth_input_touch(PlayRTMachine *s, unsigned knob)
{
    static const uint8_t bank[] = {0, 0, 1, 1, 1, 0, 0, 0, 1, 1, 0, 0, 0, 1, 1};
    static const uint8_t bit[] = {4, 0, 1, 5, 3, 5, 3, 1, 0, 6, 8, 6, 2, 2, 7};
    s->i2c[0].touch_state = s->i2c[1].touch_state = 0;
    s->i2c[bank[knob]].touch_state = 1u << bit[knob];
    timer_mod(s->synth_panel.touch_timer,
              qemu_clock_get_ms(QEMU_CLOCK_VIRTUAL) + 150);
}

static void synth_input_set_knob_phase(PlayRTMachine *s, unsigned knob,
                                      unsigned phase)
{
    phase &= 63;
    s->knob_phase[knob] = phase;

    /* Stock decodes the ADC pair in eight linear segments, switching the
     * measured channel as it nears a rail. Match those segments so each
     * click produces one 64-unit detent, including across quadrant seams. */
    unsigned angle = phase * 64 + 32;
    uint16_t *adc = s->synth_panel.knob_adc[knob];
    switch (phase / 8) {
    case 0:
        adc[0] = 0;
        adc[1] = 2047 + DIV_ROUND_UP(angle * 2048, 974);
        break;
    case 1:
        adc[0] = DIV_ROUND_UP((angle - 50) * 2047, 974);
        adc[1] = 4095;
        break;
    case 2:
        adc[0] = 2047 + DIV_ROUND_UP((angle - 1024) * 2048, 974);
        adc[1] = 4095;
        break;
    case 3:
        adc[0] = 4095;
        adc[1] = 4095 - DIV_ROUND_UP((angle - 1074) * 2048, 974);
        break;
    case 4:
        adc[0] = 4095;
        adc[1] = 2047 - DIV_ROUND_UP((angle - 2048) * 2047, 974);
        break;
    case 5:
        adc[0] = 4095 - DIV_ROUND_UP((angle - 2098) * 2048, 974);
        adc[1] = 0;
        break;
    case 6:
        adc[0] = 2047 - DIV_ROUND_UP((angle - 3072) * 2047, 973);
        adc[1] = 0;
        break;
    case 7:
        adc[0] = 0;
        adc[1] = DIV_ROUND_UP((angle - 3122) * 2047, 973);
        break;
    }
}

static void synth_input_step_knob(PlayRTMachine *s, unsigned knob)
{
    SynthPanel *panel = &s->synth_panel;

    if (!panel->pending_steps || panel->pending_knob != knob) {
        return;
    }
    int64_t now = qemu_clock_get_ms(QEMU_CLOCK_VIRTUAL);
    if (now < panel->next_knob_step_ms) {
        return;
    }
    /* The firmware averages 16 readings of each channel. Update only
     * when a new A/B scan starts so both channels see the same detent. */
    panel->next_knob_step_ms = now + 12;
    int direction = panel->pending_steps > 0 ? 1 : -1;
    panel->pending_steps -= direction;
    synth_input_touch(s, knob);
    synth_input_set_knob_phase(s, knob, s->knob_phase[knob] + direction);
    s->last_knob = knob;
    s->knob_sample_logs = 0;
}

static void synth_input_rotate(PlayRTMachine *s, int knob, int steps)
{
    SynthPanel *panel = &s->synth_panel;

    if (knob < 0) {
        int direction = steps > 0 ? 1 : -1;

        for (int i = 0; i < abs(steps); i++) {
            play_rt_rotate(s, knob, direction);
        }
        return;
    }
    /* Only the selected knob can be touched. Drop any queued motion
     * from the previous knob when the user moves to another control. */
    if (panel->pending_knob != knob) {
        panel->pending_knob = knob;
        panel->pending_steps = 0;
    }
    panel->pending_steps = CLAMP(panel->pending_steps + steps, -32, 32);
    play_skin_rotary(play_skin, knob, steps > 0 ? 1 : -1,
                     s->gesture_active && s->gesture_knob == knob);
}

static void synth_input_key(PlayRTMachine *s, InputKeyEvent *event)
{
    SynthPanel *panel = &s->synth_panel;
    int key = qemu_input_key_value_to_qcode(event->key);

    if (key >= Q_KEY_CODE_1 && key <= Q_KEY_CODE_0) {
        unsigned pad = key - Q_KEY_CODE_1;
        uint64_t mask = 1ull << pad;

        panel->keyboard_pads = event->down ? panel->keyboard_pads | mask :
                                             panel->keyboard_pads & ~mask;
        synth_input_update_pad(s, pad);
    } else if (key == Q_KEY_CODE_SHIFT || key == Q_KEY_CODE_SHIFT_R) {
        s->shift_down = event->down;
        synth_input_refresh_button(s, 10);
    } else if (key == Q_KEY_CODE_ESC && event->down) {
        panel->latched_pads = 0;
        s->latched_buttons = 0;
        for (unsigned i = 0; i < ARRAY_SIZE(panel->pads); i++) {
            synth_input_update_pad(s, i);
        }
        for (unsigned i = 0; i < ARRAY_SIZE(synth_panel_buttons); i++) {
            synth_input_refresh_button(s, i);
        }
    }
}

static void synth_input_motion(PlayRTMachine *s, InputMoveEvent *move)
{
    bool horizontal = move->axis == INPUT_AXIS_X;
    int value = qemu_input_scale_axis(move->value, INPUT_EVENT_ABS_MIN,
                                     INPUT_EVENT_ABS_MAX, 0,
                                     (horizontal ? SYNTH_PANEL_W : SYNTH_PANEL_H) - 1);
    if (horizontal) {
        s->pointer_x = value;
    } else {
        s->pointer_y = value;
    }
}

static void synth_input_drag(PlayRTMachine *s)
{
    SynthPanel *panel = &s->synth_panel;
    const int pixels_per_detent = 18;

    if (!s->gesture_active) {
        return;
    }
    int dx = s->pointer_x - s->gesture_x;
    int dy = s->pointer_y - s->gesture_y;
    if (MAX(abs(dx), abs(dy)) >= 7) {
        panel->rotary_dragged = true;
    }
    int steps = dx / pixels_per_detent;
    if (steps) {
        s->gesture_x += steps * pixels_per_detent;
        synth_input_rotate(s, s->gesture_knob, steps);
    }
}

static void synth_input_finish_rotary(PlayRTMachine *s)
{
    SynthPanel *panel = &s->synth_panel;

    synth_input_drag(s);
    s->gesture_active = false;
    if (panel->rotary_dragged) {
        play_skin_rotary_release(play_skin);
    } else if (s->gesture_direction) {
        synth_input_rotate(s, s->gesture_knob, s->gesture_direction);
    } else {
        /* A center click is known only on release. Keep the resulting
         * push active long enough for the firmware's button scan. */
        panel->encoder_push = true;
        s->button_sample_logs = 0;
        synth_input_refresh_button(s, 6);
        timer_mod(panel->encoder_push_timer,
                  qemu_clock_get_ms(QEMU_CLOCK_VIRTUAL) + 100);
    }
}

static void synth_input_button(PlayRTMachine *s, InputBtnEvent *event)
{
    SynthPanel *panel = &s->synth_panel;
    int x = s->pointer_x, y = s->pointer_y;
    int px = x - SYNTH_PAD_X, py = y - SYNTH_PAD_Y;
    int pad = -1;
    int knob = synth_input_knob_at(x, y);
    bool encoder = synth_input_in_circle(x, y, SYNTH_ENCODER_X,
                                        SYNTH_ENCODER_Y, SYNTH_ENCODER_RADIUS);
    bool encoder_push = encoder &&
                        abs(x - SYNTH_ENCODER_X) < SYNTH_ENCODER_PUSH_HALF_WIDTH;
    int button = encoder ? 6 : synth_input_button_at(x, y);

    if (px >= 0 && py >= 0 && px / SYNTH_PAD_STEP < SYNTH_PAD_COLS &&
        py / SYNTH_PAD_STEP < SYNTH_PAD_ROWS &&
        px % SYNTH_PAD_STEP < SYNTH_PAD_SIZE && py % SYNTH_PAD_STEP < SYNTH_PAD_SIZE) {
        pad = (py / SYNTH_PAD_STEP) * SYNTH_PAD_COLS + px / SYNTH_PAD_STEP;
    }
    if (event->button == INPUT_BUTTON_WHEEL_UP ||
        event->button == INPUT_BUTTON_WHEEL_DOWN) {
        if (event->down && (knob >= 0 || encoder)) {
            synth_input_rotate(s, knob, event->button == INPUT_BUTTON_WHEEL_UP ? 1 : -1);
        }
        return;
    }
    if (event->button == INPUT_BUTTON_RIGHT && event->down) {
        if (pad >= 0) {
            panel->latched_pads ^= 1ull << pad;
            synth_input_update_pad(s, pad);
        } else if (button >= 0) {
            s->latched_buttons ^= 1u << button;
            synth_input_refresh_button(s, button);
        }
        return;
    }
    if (event->button != INPUT_BUTTON_LEFT) {
        return;
    }
    if (!event->down) {
        if (s->held_code) {
            unsigned released = s->held_code - 1;
            s->held_code = 0;
            synth_input_update_pad(s, released);
        }
        if (s->held_button) {
            unsigned released = s->held_button - 1;
            s->held_button = 0;
            synth_input_refresh_button(s, released);
        }
        if (s->gesture_active) {
            synth_input_finish_rotary(s);
        }
        return;
    }
    if (knob >= 0 || encoder) {
        int center = encoder ? SYNTH_ENCODER_X :
                     SYNTH_KNOB_X + (knob % 5) * SYNTH_KNOB_STEP_X;
        s->gesture_active = true;
        s->gesture_knob = knob;
        s->gesture_direction = encoder_push ? 0 : (x < center ? -1 : 1);
        panel->rotary_dragged = false;
        if (panel->pending_knob != knob) {
            panel->pending_steps = 0;
        }
        s->gesture_x = x;
        s->gesture_y = y;
    } else if (pad >= 0) {
        s->held_code = pad + 1;
        synth_input_update_pad(s, pad);
    } else if (button >= 0) {
        s->held_button = button + 1;
        s->button_sample_logs = 0;
        synth_input_refresh_button(s, button);
    }
}

static void synth_input_event(PlayRTMachine *s, InputEvent *event)
{
    switch (event->type) {
    case INPUT_EVENT_KIND_KEY:
        synth_input_key(s, event->u.key.data);
        break;
    case INPUT_EVENT_KIND_ABS:
        synth_input_motion(s, event->u.abs.data);
        break;
    case INPUT_EVENT_KIND_BTN:
        synth_input_button(s, event->u.btn.data);
        break;
    default:
        break;
    }
}

static void play_rt_input_event(DeviceState *dev, QemuConsole *src,
                                InputEvent *event)
{
    PlayRTMachine *s = (PlayRTMachine *)OBJECT(dev)->parent;

    if (s->synth_panel.ready_timer) {
        synth_input_event(s, event);
        return;
    }

    if (event->type == INPUT_EVENT_KIND_KEY) {
        InputKeyEvent *key = event->u.key.data;
        int qcode = qemu_input_key_value_to_qcode(key->key);
        unsigned code;

        /* The stock Play+ has a direct GPIO input with logical button ID
         * 12. Its faceplate label is unknown, so F12 is a test input only. */
        if (s->is_plus && qcode == Q_KEY_CODE_F12) {
            s->direct_button12_down = key->down;
            return;
        }

        if (qcode == Q_KEY_CODE_SHIFT || qcode == Q_KEY_CODE_SHIFT_R) {
            s->shift_down = key->down;
            s->button_sample_logs = 0;
            play_skin_button(play_skin, 10,
                             play_button_active(s->held_button,
                                 s->latched_buttons, s->shift_down, 10));
            return;
        }
        if (qcode == Q_KEY_CODE_ESC && key->down) {
            for (unsigned bus = 0; bus < 2; bus++) {
                for (unsigned code = 1; code < 128; code++) {
                    if (s->latched_pad[bus][code]) {
                        s->latched_pad[bus][code] = false;
                        if (s->held_code != code || s->held_bus != bus) {
                            play_rt_key_event(s, bus, code);
                        }
                    }
                }
            }
            s->latched_buttons = 0;
            s->button_sample_logs = 0;
            for (unsigned channel = 0; channel < 12; channel++) {
                play_skin_button(play_skin, channel,
                    play_button_active(s->held_button, 0, s->shift_down,
                                       channel));
            }
            return;
        }
        if (qcode >= Q_KEY_CODE_1 && qcode <= Q_KEY_CODE_9) {
            code = qcode - Q_KEY_CODE_1 + 1;
        } else if (qcode == Q_KEY_CODE_0) {
            code = 10;
        } else {
            return;
        }
        play_rt_key_event(s, 0, code | (key->down ? 0x80 : 0));
    } else if (event->type == INPUT_EVENT_KIND_ABS) {
        InputMoveEvent *move = event->u.abs.data;
        int value = qemu_input_scale_axis(move->value, INPUT_EVENT_ABS_MIN,
                                          INPUT_EVENT_ABS_MAX, 0,
                                          (move->axis == INPUT_AXIS_X ?
                                           PLAY_PANEL_W :
                                           PLAY_PANEL_H) - 1);
        if (move->axis == INPUT_AXIS_X) {
            s->pointer_x = value;
        } else if (move->axis == INPUT_AXIS_Y) {
            s->pointer_y = value;
        }
        if (s->gesture_active) {
            int target = play_rotary_drag_steps(s->pointer_x, s->pointer_y,
                                                s->gesture_x, s->gesture_y);
            int remaining = MIN(16, target - s->gesture_steps);
            while (remaining-- > 0) {
                play_rt_rotate(s, s->gesture_knob, s->gesture_direction);
                s->gesture_steps++;
            }
        }
    } else if (event->type == INPUT_EVENT_KIND_BTN) {
        InputBtnEvent *btn = event->u.btn.data;
        unsigned bus;
        uint8_t code;

        if (btn->down && (btn->button == INPUT_BUTTON_WHEEL_UP ||
                          btn->button == INPUT_BUTTON_WHEEL_DOWN)) {
            int knob = play_panel_button_at(s->pointer_x, s->pointer_y) == 6 ?
                       -1 : play_panel_knob_at(s->pointer_x, s->pointer_y);
            if (knob >= 0 || play_panel_button_at(s->pointer_x, s->pointer_y) == 6) {
                play_rt_rotate(s, knob,
                    btn->button == INPUT_BUTTON_WHEEL_UP ? 1 : -1);
            }
            return;
        }
        if (btn->button == INPUT_BUTTON_RIGHT) {
            if (!btn->down) {
                return;
            }
            if (play_panel_pad_at(s->pointer_x, s->pointer_y, &bus, &code)) {
                bool held_left = s->held_code == code && s->held_bus == bus;
                s->latched_pad[bus][code] = !s->latched_pad[bus][code];
                if (!held_left) {
                    play_rt_key_event(s, bus, code |
                                      (s->latched_pad[bus][code] ? 0x80 : 0));
                }
            } else {
                int channel = play_panel_button_at(s->pointer_x, s->pointer_y);
                if (channel >= 0) {
                    s->latched_buttons ^= 1u << channel;
                    s->button_sample_logs = 0;
                    play_skin_button(play_skin, channel,
                        play_button_active(s->held_button, s->latched_buttons,
                                           s->shift_down, channel));
                }
            }
            return;
        }
        if (btn->button != INPUT_BUTTON_LEFT) {
            return;
        }
        if (btn->down &&
            play_panel_rotary_at(s->pointer_x, s->pointer_y,
                                 &s->gesture_knob, &s->gesture_direction)) {
            s->gesture_active = true;
            s->gesture_x = s->pointer_x;
            s->gesture_y = s->pointer_y;
            play_rt_rotate(s, s->gesture_knob, s->gesture_direction);
            s->gesture_steps = 1;
            return;
        }
        if (!btn->down && s->gesture_active) {
            s->gesture_active = false;
            play_skin_rotary_release(play_skin);
            return;
        }
        if (s->held_code) {
            if (!s->latched_pad[s->held_bus][s->held_code]) {
                play_rt_key_event(s, s->held_bus, s->held_code);
            }
            s->held_code = 0;
        }
        if (s->held_button) {
            unsigned channel = s->held_button - 1;
            s->held_button = 0;
            play_skin_button(play_skin, channel,
                play_button_active(0, s->latched_buttons, s->shift_down, channel));
        }
        if (btn->down && play_panel_pad_at(s->pointer_x, s->pointer_y,
                                           &bus, &code)) {
            if (!s->latched_pad[bus][code]) {
                play_rt_key_event(s, bus, code | 0x80);
            }
            s->held_bus = bus;
            s->held_code = code;
        } else if (btn->down) {
            int channel = play_panel_button_at(s->pointer_x, s->pointer_y);
            if (channel >= 0) {
                s->held_button = channel + 1;
                s->button_sample_logs = 0;
                play_skin_button(play_skin, channel, true);
            }
        }
    }
}

static void play_rt_input_sync(DeviceState *dev)
{
    PlayRTMachine *s = (PlayRTMachine *)OBJECT(dev)->parent;

    if (s->synth_panel.ready_timer) {
        synth_input_drag(s);
    }
}

static const QemuInputHandler play_rt_input_handler = {
    .name = "Play RT keypad",
    .mask = INPUT_EVENT_MASK_KEY | INPUT_EVENT_MASK_ABS |
            INPUT_EVENT_MASK_BTN,
    .event = play_rt_input_event,
    .sync = play_rt_input_sync,
};

/* USB1 is a ChipIdea device controller on the RT boards. These registers
 * retain the guest's endpoint schedule and interrupt state; host transfers
 * will consume the queue heads through this same controller model. */
static void play_rt_usb1_irq(PlayRTMachine *s)
{
    qemu_set_irq(s->usb1_irq,
                 !!(s->usb1_regs[0x144 / 4] & s->usb1_regs[0x148 / 4]));
}

static void play_rt_usb1_host_reset(void *opaque)
{
    PlayRTMachine *s = opaque;

    if (!s->usb1_host_reset_sent) {
        s->usb1_regs[0x184 / 4] |= 0x201; /* connected, high speed */
        s->usb1_regs[0x144 / 4] |= 0x40;  /* USB reset interrupt */
        s->usb1_host_reset_sent = true;
        timer_mod(s->usb1_host_timer,
                  qemu_clock_get_ns(QEMU_CLOCK_VIRTUAL) + 1000000);
        play_rt_usb1_irq(s);
        return;
    }
    if (s->usb1_host_stage < 3) {
        if (s->usb1_regs[0x144 / 4] & 0x40u) {
            /* Let the guest acknowledge bus reset and rebuild endpoint
             * queue heads before writing the first SETUP packet. A busy
             * application may service the reset much later than a probe. */
            timer_mod(s->usb1_host_timer,
                      qemu_clock_get_ns(QEMU_CLOCK_VIRTUAL) + 1000000);
            return;
        }
        uint32_t qh = s->usb1_regs[0x158 / 4] & ~0x7ffu;
        static const uint8_t setup[3][8] = {
            { 0x80, 6, 0, 1, 0, 0, 18, 0 }, /* device descriptor */
            { 0, 5, 1, 0, 0, 0, 0, 0 },    /* address 1 */
            { 0, 9, 1, 0, 0, 0, 0, 0 },    /* configuration 1 */
        };

        if (!(s->usb1_regs[0x1c0 / 4] & 0x80)) {
            timer_mod(s->usb1_host_timer,
                      qemu_clock_get_ns(QEMU_CLOCK_VIRTUAL) + 1000000);
            return;
        }
        cpu_physical_memory_write(qh + 0x28,
                                  setup[s->usb1_host_stage], 8);
        s->usb1_regs[0x1ac / 4] |= 1; /* EP0 setup packet pending */
        s->usb1_regs[0x144 / 4] |= 1; /* USB interrupt */
        s->usb1_host_setup_sent = true;
        s->usb1_host_ep0_done = 0;
        s->usb1_host_stage++;
    }
    play_rt_usb1_irq(s);
}

static uint64_t play_rt_usb1_read(void *opaque, hwaddr offset, unsigned size)
{
    PlayRTMachine *s = opaque;

    switch (offset) {
    case 0x120: return 1;    /* DCIVERSION */
    case 0x124: return 0x88; /* DCCPARAMS: device, eight endpoints */
    case 0x1b0: return 0;    /* EPPRIME has accepted the schedule */
    case 0x1b4: return 0;    /* EPFLUSH is synchronous in this model */
    default: return s->usb1_regs[offset / 4];
    }
}

static void play_rt_usb1_complete_ep0(PlayRTMachine *s, uint32_t prime)
{
    uint32_t base = s->usb1_regs[0x158 / 4] & ~0x7ffu;

    for (unsigned dir = 0; dir < 2; dir++) {
        uint32_t mask = 1u << (dir * 16);
        uint32_t qh[4], dtd[4];
        uint32_t address, token, length;

        if (!(prime & mask)) {
            continue;
        }
        cpu_physical_memory_read(base + dir * 64, qh, sizeof(qh));
        address = qh[2] & ~31u;
        if (!address) {
            continue;
        }
        cpu_physical_memory_read(address, dtd, sizeof(dtd));
        token = dtd[1];
        if (!(token & 0x80)) {
            continue;
        }
        length = (token >> 16) & 0x7fff;
        if (dir && length == sizeof(s->usb1_device_descriptor) &&
            !s->usb1_device_descriptor_seen) {
            cpu_physical_memory_read(dtd[2], s->usb1_device_descriptor,
                                     sizeof(s->usb1_device_descriptor));
            s->usb1_device_descriptor_seen = true;
            if (getenv("PLAY_USB_TRACE")) {
                fprintf(stderr, "play-rt.usb1: device descriptor");
                for (unsigned i = 0; i < sizeof(s->usb1_device_descriptor);
                     i++) {
                    fprintf(stderr, " %02x", s->usb1_device_descriptor[i]);
                }
                fprintf(stderr, "\n");
            }
        }
        dtd[1] = token & ~0x7fff0080u; /* all bytes transferred, not active */
        cpu_physical_memory_write(address + 4, &dtd[1], 4);
        s->usb1_regs[0x1b8 / 4] &= ~mask;
        s->usb1_regs[0x1bc / 4] |= mask;
        s->usb1_regs[0x144 / 4] |= 1;
    }
}

static void play_rt_usb1_midi_out(PlayRTMachine *s)
{
    uint32_t mask = 1u << 1;
    uint32_t base, qh[4], dtd[4], address, token, requested, transferred;

    if (!s->usb1_host_configured || s->usb1_midi_rx_count < 4 ||
        !(s->usb1_regs[0x1b8 / 4] & mask)) {
        return;
    }
    base = s->usb1_regs[0x158 / 4] & ~0x7ffu;
    cpu_physical_memory_read(base + 128, qh, sizeof(qh));
    address = qh[2] & ~31u;
    if (!address) {
        return;
    }
    cpu_physical_memory_read(address, dtd, sizeof(dtd));
    token = dtd[1];
    if (!(token & 0x80)) {
        return;
    }
    requested = (token >> 16) & 0x7fff;
    transferred = MIN(requested, s->usb1_midi_rx_count & ~3u);
    if (!transferred) {
        return;
    }
    cpu_physical_memory_write(dtd[2], s->usb1_midi_rx, transferred);
    memmove(s->usb1_midi_rx, s->usb1_midi_rx + transferred,
            s->usb1_midi_rx_count - transferred);
    s->usb1_midi_rx_count -= transferred;
    dtd[1] = (token & ~0x7fff0080u) |
             ((requested - transferred) << 16);
    cpu_physical_memory_write(address + 4, &dtd[1], 4);
    s->usb1_regs[0x1b8 / 4] &= ~mask;
    s->usb1_regs[0x1bc / 4] |= mask;
    s->usb1_regs[0x144 / 4] |= 1;
    if (getenv("PLAY_USB_TRACE")) {
        fprintf(stderr, "play-rt.usb1: MIDI OUT %u bytes\n", transferred);
    }
    play_rt_usb1_irq(s);
}

static void play_rt_usb1_complete_in(PlayRTMachine *s, unsigned ep)
{
    uint32_t mask = 1u << (16 + ep);
    uint32_t base, qh[4], dtd[4], address, token, requested;
    uint8_t packet[1024];

    if (!s->usb1_host_configured ||
        !(s->usb1_regs[0x1b8 / 4] & mask)) {
        return;
    }
    base = s->usb1_regs[0x158 / 4] & ~0x7ffu;
    cpu_physical_memory_read(base + ep * 128 + 64, qh, sizeof(qh));
    address = qh[2] & ~31u;
    if (!address) {
        return;
    }
    cpu_physical_memory_read(address, dtd, sizeof(dtd));
    token = dtd[1];
    requested = (token >> 16) & 0x7fff;
    if (!(token & 0x80) || requested > sizeof(packet)) {
        return;
    }
    if (requested) {
        cpu_physical_memory_read(dtd[2], packet, requested);
        if (ep == 1) {
            qemu_chr_fe_write_all(&s->usb1_chr, packet, requested);
        }
    }
    dtd[1] = token & ~0x7fff0080u;
    cpu_physical_memory_write(address + 4, &dtd[1], 4);
    s->usb1_regs[0x1b8 / 4] &= ~mask;
    s->usb1_regs[0x1bc / 4] |= mask;
    s->usb1_regs[0x144 / 4] |= 1;
    if (getenv("PLAY_USB_TRACE")) {
        fprintf(stderr, "play-rt.usb1: %s IN ep%u %u bytes\n",
                ep == 1 ? "MIDI" : "host", ep, requested);
    }
    play_rt_usb1_irq(s);
}

static int play_rt_usb1_can_receive(void *opaque)
{
    PlayRTMachine *s = opaque;
    return sizeof(s->usb1_midi_rx) - s->usb1_midi_rx_count;
}

static void play_rt_usb1_receive(void *opaque, const uint8_t *buf, int size)
{
    PlayRTMachine *s = opaque;
    size_t n = MIN(size, sizeof(s->usb1_midi_rx) - s->usb1_midi_rx_count);

    memcpy(s->usb1_midi_rx + s->usb1_midi_rx_count, buf, n);
    s->usb1_midi_rx_count += n;
    play_rt_usb1_midi_out(s);
}

static void play_rt_usb1_write(void *opaque, hwaddr offset,
                               uint64_t value, unsigned size)
{
    PlayRTMachine *s = opaque;
    uint32_t *reg = &s->usb1_regs[offset / 4];

    if (getenv("PLAY_USB_TRACE") && offset >= 0x140 && offset < 0x200) {
        fprintf(stderr, "play-rt.usb1: write +0x%03" HWADDR_PRIx
                " = 0x%08" PRIx64 "\n", offset, value);
    }

    switch (offset) {
    case 0x140: /* USBCMD: controller reset self-clears. */
        if (value & 2) {
            memset(s->usb1_regs, 0, sizeof(s->usb1_regs));
        } else {
            *reg = value;
        }
        break;
    case 0x144: /* USBSTS and EPCOMPLETE are write-one-to-clear. */
    case 0x1ac: /* EPSETUPSR */
        *reg &= ~value;
        break;
    case 0x1bc: /* EPCOMPLETE */
        *reg &= ~value;
        s->usb1_host_ep0_done |= value & 0x10001u;
        if (s->usb1_host_present && s->usb1_host_stage < 3 &&
            ((s->usb1_host_stage == 1 &&
              (s->usb1_host_ep0_done & 0x10001u) == 0x10001u) ||
             (s->usb1_host_stage == 2 &&
              (s->usb1_host_ep0_done & 0x10000u)))) {
            timer_mod(s->usb1_host_timer,
                      qemu_clock_get_ns(QEMU_CLOCK_VIRTUAL) + 1000000);
        } else if (s->usb1_host_stage == 3 && (value & 0x10000)) {
            s->usb1_host_configured = true;
            play_rt_usb1_midi_out(s);
            for (unsigned ep = 1; ep < 8; ep++) {
                play_rt_usb1_complete_in(s, ep);
            }
            if (getenv("PLAY_USB_TRACE")) {
                fprintf(stderr, "play-rt.usb1: host configured device\n");
            }
        }
        break;
    case 0x1b0: /* EPPRIME accepts queued endpoint descriptors. */
        s->usb1_regs[0x1b8 / 4] |= value;
        if (getenv("PLAY_USB_TRACE")) {
            uint32_t base = s->usb1_regs[0x158 / 4] & ~0x7ffu;
            for (unsigned ep = 0; ep < 8; ep++) {
                for (unsigned dir = 0; dir < 2; dir++) {
                    if (!(value & (1u << (ep + dir * 16)))) {
                        continue;
                    }
                    uint32_t qh[4], dtd[4];
                    cpu_physical_memory_read(base + ep * 128 + dir * 64,
                                             qh, sizeof(qh));
                    cpu_physical_memory_read(qh[2] & ~31u, dtd,
                                             sizeof(dtd));
                    fprintf(stderr, "play-rt.usb1: ep%u %s qh=%08x dtd=%08x"
                            " token=%08x buf=%08x\n", ep,
                            dir ? "IN" : "OUT", base + ep * 128 + dir * 64,
                            qh[2], dtd[1], dtd[2]);
                }
            }
        }
        if (s->usb1_host_setup_sent) {
            play_rt_usb1_complete_ep0(s, value);
        }
        if (value & 2) {
            play_rt_usb1_midi_out(s);
        }
        for (unsigned ep = 1; ep < 8; ep++) {
            if (value & (1u << (16 + ep))) {
                play_rt_usb1_complete_in(s, ep);
            }
        }
        break;
    case 0x1b4: /* EPFLUSH */
        s->usb1_regs[0x1b8 / 4] &= ~value;
        break;
    case 0x120:
    case 0x124:
        break; /* read-only capability registers */
    default:
        *reg = value;
        break;
    }
    if (offset == 0x140 && (value & 1) && s->usb1_host_present &&
        !s->usb1_host_reset_sent && !timer_pending(s->usb1_host_timer)) {
        timer_mod(s->usb1_host_timer,
                  qemu_clock_get_ns(QEMU_CLOCK_VIRTUAL) + 10000000);
    }
    play_rt_usb1_irq(s);
}

static const MemoryRegionOps play_rt_usb1_ops = {
    .read = play_rt_usb1_read,
    .write = play_rt_usb1_write,
    .endianness = DEVICE_LITTLE_ENDIAN,
    .valid.min_access_size = 4,
    .valid.max_access_size = 4,
};

static void play_rt_common_init(MachineState *machine, hwaddr image_base)
{
    PlayRTMachine *s = (PlayRTMachine *)machine;
    DeviceState *core;
    Clock *clock = clock_new(OBJECT(machine), "coreclk");

    s->is_plus = image_base == 0x60030000u;

    memset(s->knob_phase, 1, sizeof(s->knob_phase));
    s->last_knob = -1;

    s->i2c[0].codec_regs[0] = 0xa011; /* SGTL5000 CHIP_ID, revision 0x11. */
    s->gpio1_regs[0] = 1u << 28; /* FT81x chip select idles high. */
    s->lpspi3.transfer = play_rt_eve_transfer;
    s->lpspi3.eve_mem = g_malloc0(4 * MiB);
    s->lpspi3.eve_mem[0x302000] = 0x7c; /* FT81x REG_ID. */
    s->lpspi3.eve_mem[0x302574] = 0xfc; /* REG_CMDB_SPACE = 4092. */
    s->lpspi3.eve_mem[0x302575] = 0x0f;
    s->lpspi3.trace_cs = image_base != SYNTH_IMAGE_BASE || getenv("PLAY_EVE_SPI_TRACE");
    if (image_base == SYNTH_IMAGE_BASE) {
        stl_le_p(s->lpspi3.eve_mem + 0x30200c, 60000000);
        s->lpspi3.eve_swap_timer = timer_new_ns(QEMU_CLOCK_VIRTUAL,
                                               synth_eve_vblank, &s->lpspi3);
    }

    play_ram(&s->qspi, "play-rt.qspi", 0x60000000, 32 * MiB);
    play_ram(&s->itcm, "play-rt.itcm", 0, 512 * KiB);
    /* Boot vectors mirror flash, while startup can copy code into ITCM at 8. */
    memory_region_init_alias(&s->boot_alias, NULL, "play-rt.boot-alias",
                             &s->qspi, image_base - 0x60000000, 8);
    memory_region_add_subregion_overlap(get_system_memory(), 0,
                                        &s->boot_alias, 1);
    play_ram(&s->dtcm, "play-rt.dtcm", 0x20000000, 512 * KiB);
    play_ram(&s->ocram, "play-rt.ocram", 0x20200000, 512 * KiB);
    play_ram(&s->sdram, "play-rt.sdram", 0x80000000, 32 * MiB);

    object_initialize_child(OBJECT(machine), "armv7m", &s->armv7m, TYPE_ARMV7M);
    core = DEVICE(&s->armv7m);
    clock_set_hz(clock, 600000000);
    qdev_connect_clock_in(core, "cpuclk", clock);
    qdev_connect_clock_in(core, "refclk", clock);
    qdev_prop_set_string(core, "cpu-type", machine->cpu_type);
    qdev_prop_set_uint32(core, "num-irq", 240);
    qdev_prop_set_uint32(core, "mpu-ns-regions", 16);
    object_property_set_link(OBJECT(core), "memory",
                             OBJECT(get_system_memory()), &error_abort);
    sysbus_realize(SYS_BUS_DEVICE(core), &error_fatal);

    create_unimplemented_device("play-rt.peripherals", 0x40000000, 0x04000000);
    if (image_base == SYNTH_IMAGE_BASE) {
        memory_region_init_ram(&s->synth_iomuxc, NULL,
                               "synth.iomuxc", 4 * KiB, &error_fatal);
        memory_region_add_subregion_overlap(get_system_memory(), 0x401f8000,
                                            &s->synth_iomuxc, 1);
    }
    play_midi_init(&s->midi, machine, core, true);
    play_audio_open(machine, &s->audio_be, &s->audio_voice,
                    &s->audio_queue);
    if (s->audio_voice) {
        s->audio_exit.notify = play_rt_audio_exit;
        qemu_add_exit_notifier(&s->audio_exit);
    }
    s->audio_dma_irq = qdev_get_gpio_in(core, 0);
    s->audio_dma_timer = timer_new_ns(QEMU_CLOCK_VIRTUAL,
                                       play_rt_audio_dma_complete, s);
    s->led_dma_irq = qdev_get_gpio_in(core, 4); /* RX DMA4/DMA20 IRQ. */
    s->led_dma_timer = timer_new_ns(QEMU_CLOCK_VIRTUAL,
                                     play_rt_led_dma_complete, s);
    memory_region_init_io(&s->dma, OBJECT(machine), &play_rt_dma_ops,
                          s, "play-rt.dma", sizeof(s->dma_regs));
    memory_region_add_subregion_overlap(get_system_memory(), 0x400e8000,
                                        &s->dma, 1);
    memory_region_init_io(&s->osc, OBJECT(machine), &play_rt_osc_ops,
                          s, "play-rt.xtalosc24m", 4);
    memory_region_add_subregion_overlap(get_system_memory(), 0x400d8270,
                                        &s->osc, 1);
    memory_region_init_io(&s->misc0, OBJECT(machine), &play_rt_misc0_ops,
                          s, "play-rt.xtalosc24m-misc0", 4);
    memory_region_add_subregion_overlap(get_system_memory(), 0x400d8150,
                                        &s->misc0, 1);
    memory_region_init_io(&s->analog, OBJECT(machine), &play_rt_analog_ops,
                          s, "play-rt.analog-plls", 0x120);
    memory_region_add_subregion_overlap(get_system_memory(), 0x400d8000,
                                        &s->analog, 1);
    memory_region_init_io(&s->ccm, OBJECT(machine), &play_rt_ccm_ops,
                          s, "play-rt.ccm", sizeof(s->ccm_regs));
    memory_region_add_subregion_overlap(get_system_memory(), 0x400fc000,
                                        &s->ccm, 1);
    memory_region_init_io(&s->iomuxc_gpr, OBJECT(machine),
                          &play_rt_iomuxc_gpr_ops, s, "play-rt.iomuxc-gpr",
                          sizeof(s->iomuxc_gpr_regs));
    memory_region_add_subregion_overlap(get_system_memory(), 0x400ac000,
                                        &s->iomuxc_gpr, 1);
    if (getenv("PLAY_BOOTLOADER_CLOCKS")) {
        /* Development images entered through the Polyend loader inherit a
         * safe FlexSPI clock root and gated PFD2. A raw -kernel image has no
         * loader, so opt in to that handoff state for application probes. */
        s->ccm_regs[0x1c / 4] = 1u << 29;
        s->analog_regs[0x100 / 16] = 0x800000u;
    }
    memory_region_init_io(&s->semc, OBJECT(machine), &play_rt_semc_ops,
                          s, "play-rt.semc", 0x100);
    memory_region_add_subregion_overlap(get_system_memory(), 0x402f0000,
                                        &s->semc, 1);
    memory_region_init_io(&s->dcdc, OBJECT(machine), &play_rt_dcdc_ops,
                          s, "play-rt.dcdc", 16);
    memory_region_add_subregion_overlap(get_system_memory(), 0x40080000,
                                        &s->dcdc, 1);
    play_sd_controller_init(machine, &s->usdhc1, TYPE_IMX_USDHC,
                            0x402c0000,
                            qdev_get_gpio_in(DEVICE(&s->armv7m), 110), false);
    play_dwt_init(machine, &s->armv7m, &s->dwt, 600);
    if (image_base == SYNTH_IMAGE_BASE) {
        s->gpt1_compare_timer = timer_new_ns(QEMU_CLOCK_VIRTUAL,
                                            synth_gpt1_compare, s);
        s->gpt1_ocr1 = UINT32_MAX;
    }
    memory_region_init_io(&s->gpt1, OBJECT(machine), &play_rt_gpt1_ops,
                          s, "play-rt.gpt1", 0x28);
    memory_region_add_subregion_overlap(get_system_memory(), 0x401ec000,
                                        &s->gpt1, 1);
    for (unsigned i = 0; i < 2; i++) {
        PlayRTI2CBus *bus = &s->i2c[i];
        bus->bus_index = i + 1;
        memory_region_init_io(&bus->mr, OBJECT(machine), &play_rt_lpi2c_ops,
                              bus, i ? "play-rt.lpi2c2" : "play-rt.lpi2c1", 0x80);
        memory_region_add_subregion_overlap(get_system_memory(),
                                            0x403f0000 + i * 0x4000,
                                            &bus->mr, 1);
        PlayRTADC *adc = &s->adc[i];
        adc->machine = s;
        adc->index = i + 1;
        adc->result = 0x800;
        memory_region_init_io(&adc->mr, OBJECT(machine), &play_rt_adc_ops,
                              adc, i ? "play-rt.adc2" : "play-rt.adc1", 0x60);
        memory_region_add_subregion_overlap(get_system_memory(),
                                            0x400c4000 + i * 0x4000,
                                            &adc->mr, 1);
    }
    memory_region_init_io(&s->lpspi3.mr, OBJECT(machine), &play_rt_lpspi_ops,
                          &s->lpspi3, "play-rt.lpspi3", 0x80);
    memory_region_add_subregion_overlap(get_system_memory(), 0x4039c000,
                                        &s->lpspi3.mr, 1);
    if (image_base == SYNTH_IMAGE_BASE) {
        SynthPanel *panel = &s->synth_panel;
        memset(panel->boot.flash, 0xff, sizeof(panel->boot.flash));
        panel->boot.flash_status = 0x80;
        panel->spi.transfer = synth_panel_transfer;
        panel->touch_timer = timer_new_ms(QEMU_CLOCK_VIRTUAL,
                                          synth_input_release_touch, s);
        panel->encoder_push_timer = timer_new_ms(QEMU_CLOCK_VIRTUAL,
                                                 synth_input_release_encoder_push, s);
        s->i2c[0].touch_present = s->i2c[1].touch_present = true;
        for (unsigned knob = 0; knob < ARRAY_SIZE(s->knob_phase); knob++) {
            synth_input_set_knob_phase(s, knob, 0);
        }
        panel->ready_timer = timer_new_ms(QEMU_CLOCK_VIRTUAL,
                                          synth_panel_power_on, s);
        memory_region_init_io(&panel->spi.mr, OBJECT(machine),
                              &play_rt_lpspi_ops, &panel->spi,
                              "synth.lpspi4", 0x80);
        memory_region_add_subregion_overlap(get_system_memory(), 0x403a0000,
                                            &panel->spi.mr, 1);
    }
    memory_region_init_io(&s->enc1, OBJECT(machine), &play_rt_enc1_ops,
                          s, "play-rt.enc1", 0x28);
    memory_region_add_subregion_overlap(get_system_memory(), 0x403c8000,
                                        &s->enc1, 1);
    memory_region_init_io(&s->gpio1, OBJECT(machine), &play_rt_gpio1_ops,
                          s, "play-rt.gpio1", 0x90);
    memory_region_add_subregion_overlap(get_system_memory(), 0x401b8000,
                                        &s->gpio1, 1);
    s->gpio2_regs[0] = 1u << 20; /* Released reset button, active low. */
    memory_region_init_io(&s->gpio2, OBJECT(machine), &play_rt_gpio2_ops,
                          s, "play-rt.gpio2", 0x90);
    memory_region_add_subregion_overlap(get_system_memory(), 0x401bc000,
                                        &s->gpio2, 1);
    memory_region_init_io(&s->gpio3, OBJECT(machine), &play_rt_gpio3_ops,
                          s, "play-rt.gpio3", 0x90);
    memory_region_add_subregion_overlap(get_system_memory(), 0x401c0000,
                                        &s->gpio3, 1);
    s->usb1_irq = qdev_get_gpio_in(core, 113);
    s->usb1_host_present = serial_hd(1) != NULL;
    if (s->usb1_host_present) {
        qemu_chr_fe_init(&s->usb1_chr, serial_hd(1), &error_fatal);
        qemu_chr_fe_set_handlers(&s->usb1_chr, play_rt_usb1_can_receive,
                                 play_rt_usb1_receive, NULL, NULL, s, NULL,
                                 true);
    }
    s->usb1_host_timer = timer_new_ns(QEMU_CLOCK_VIRTUAL,
                                      play_rt_usb1_host_reset, s);
    memory_region_init_io(&s->usb1, OBJECT(machine), &play_rt_usb1_ops, s,
                          "play-rt.usb1", 0x200);
    memory_region_add_subregion_overlap(get_system_memory(), 0x402e0000,
                                        &s->usb1, 1);
    armv7m_load_kernel(s->armv7m.cpu, machine->kernel_filename, image_base,
                       image_base == SYNTH_IMAGE_BASE ? 4 * MiB : 2 * MiB);
    s->input_handler = qemu_input_handler_register(core, &play_rt_input_handler);
    qemu_input_handler_activate(s->input_handler);
    if (image_base == SYNTH_IMAGE_BASE) {
        const char *path = getenv("PLAY_SYNTH_SKIN_PATH");
        const char *local = "skin/synth-faceplate.rgb.zlib";

        if (!path && g_file_test(local, G_FILE_TEST_IS_REGULAR)) {
            path = local;
        }
        play_skin = play_skin_new_synth(core, path);
    } else if (getenv("PLAY_SKIN_PATH")) {
        play_skin = play_skin_new(core, getenv("PLAY_SKIN_PATH"),
                                  image_base == 0x60030000u ?
                                  "PLAY+ EMULATOR" : "PLAY RT EMULATOR");
    }
}

static void play_rt_init(MachineState *machine)
{
    play_rt_common_init(machine, 0x60020000);
}

static void play_plus_init(MachineState *machine)
{
    play_rt_common_init(machine, 0x60030000);
}

static void synth_init(MachineState *machine)
{
    play_rt_common_init(machine, SYNTH_IMAGE_BASE);
}

static void play_rt_class_init(ObjectClass *oc, const void *data)
{
    MachineClass *mc = MACHINE_CLASS(oc);
    static const char * const cpu_types[] = {
        ARM_CPU_TYPE_NAME("cortex-m7"), NULL
    };
    mc->desc = "Polyend Play RT1062 (minimal peripheral model)";
    mc->init = play_rt_init;
    mc->default_cpu_type = ARM_CPU_TYPE_NAME("cortex-m7");
    mc->valid_cpu_types = cpu_types;
    mc->default_ram_size = 0;
    machine_add_audiodev_property(mc);
}

static void play_plus_class_init(ObjectClass *oc, const void *data)
{
    play_rt_class_init(oc, data);
    MachineClass *mc = MACHINE_CLASS(oc);
    mc->desc = "Polyend Play+ RT1062 (minimal peripheral model)";
    mc->init = play_plus_init;
}

static void synth_class_init(ObjectClass *oc, const void *data)
{
    play_rt_class_init(oc, data);
    MachineClass *mc = MACHINE_CLASS(oc);
    mc->desc = "Polyend Synth RT1062 (display bring-up)";
    mc->init = synth_init;
}

static void play_k66_class_init(ObjectClass *oc, const void *data)
{
    MachineClass *mc = MACHINE_CLASS(oc);
    static const char * const cpu_types[] = {
        ARM_CPU_TYPE_NAME("cortex-m4"), NULL
    };
    mc->desc = "Polyend Play K66 (minimal peripheral model)";
    mc->init = play_k66_init;
    mc->default_cpu_type = ARM_CPU_TYPE_NAME("cortex-m4");
    mc->valid_cpu_types = cpu_types;
    mc->default_ram_size = 0;
    machine_add_audiodev_property(mc);
}

static void play_rt_finalize(Object *obj)
{
    PlayRTMachine *s = (PlayRTMachine *)obj;
    if (s->audio_exit.notify) {
        qemu_remove_exit_notifier(&s->audio_exit);
        play_rt_audio_exit(&s->audio_exit, NULL);
    }
    timer_free(s->audio_dma_timer);
    timer_free(s->led_dma_timer);
    timer_free(s->usb1_host_timer);
    timer_free(s->synth_panel.ready_timer);
    timer_free(s->synth_panel.touch_timer);
    timer_free(s->synth_panel.encoder_push_timer);
    timer_free(s->gpt1_compare_timer);
    timer_free(s->lpspi3.eve_swap_timer);
    g_free(s->lpspi3.eve_mem);
}

static void play_k66_finalize(Object *obj)
{
    PlayK66Machine *s = (PlayK66Machine *)obj;
    if (s->audio_exit.notify) {
        qemu_remove_exit_notifier(&s->audio_exit);
        play_k66_audio_exit(&s->audio_exit, NULL);
    }
    timer_free(s->audio_timer);
    timer_free(s->led_dma_timer);
    timer_free(s->encoder_timer);
    timer_free(s->usb0_host_timer);
    g_free(s->eve_mem);
}

static const TypeInfo play_k66_machine_info = {
    .name = TYPE_PLAY_K66_MACHINE,
    .parent = TYPE_MACHINE,
    .instance_size = sizeof(PlayK66Machine),
    .instance_finalize = play_k66_finalize,
    .class_init = play_k66_class_init,
    .interfaces = arm_machine_interfaces,
};

static const TypeInfo play_rt_machine_info = {
    .name = TYPE_PLAY_RT_MACHINE,
    .parent = TYPE_MACHINE,
    .instance_size = sizeof(PlayRTMachine),
    .instance_finalize = play_rt_finalize,
    .class_init = play_rt_class_init,
    .interfaces = arm_machine_interfaces,
};

static const TypeInfo play_plus_machine_info = {
    .name = TYPE_PLAY_PLUS_MACHINE,
    .parent = TYPE_MACHINE,
    .instance_size = sizeof(PlayRTMachine),
    .instance_finalize = play_rt_finalize,
    .class_init = play_plus_class_init,
    .interfaces = arm_machine_interfaces,
};

static const TypeInfo synth_machine_info = {
    .name = TYPE_SYNTH_MACHINE,
    .parent = TYPE_MACHINE,
    .instance_size = sizeof(PlayRTMachine),
    .instance_finalize = play_rt_finalize,
    .class_init = synth_class_init,
    .interfaces = arm_machine_interfaces,
};

static void play_k66_register(void)
{
    type_register_static(&play_k66_machine_info);
    type_register_static(&play_rt_machine_info);
    type_register_static(&play_plus_machine_info);
    type_register_static(&synth_machine_info);
}

type_init(play_k66_register)
