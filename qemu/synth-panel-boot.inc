/* Emulated companion-side SW-DP, AHB-AP, SRAM and FTFA. The main MCU's
 * stock image performs the transfers and any flash writes. */
#define SYNTH_SWDIO (1u << 30)
#define SYNTH_SWCLK (1u << 31)
#define SYNTH_PANEL_FLASH_SIZE (32 * KiB)
#define SYNTH_PANEL_SRAM_BASE 0x1ffff800u
#define SYNTH_PANEL_SRAM_SIZE (8 * KiB)
#define SYNTH_FTFA_BASE 0x40020000u

typedef struct SynthPanelBoot {
    uint8_t flash[SYNTH_PANEL_FLASH_SIZE];
    uint8_t sram[SYNTH_PANEL_SRAM_SIZE];
    uint32_t fccob_command;
    uint32_t fccob_data;
    uint8_t flash_status;
    unsigned programmed_words;
    uint32_t select;
    uint32_t ctrlstat;
    uint32_t csw;
    uint32_t tar;
    uint32_t pending_read;
    uint32_t core_debug;
    uint32_t vector_table;
    uint32_t core_data;
    uint32_t core_registers[32];
    uint8_t header;
    uint8_t ack;
    uint32_t response;
    unsigned response_bit;
    bool input_bit;
    bool write_pending;
    unsigned write_clocks;
    uint32_t write_word;
} SynthPanelBoot;

static uint32_t synth_boot_mem_read(SynthPanelBoot *boot, uint32_t addr)
{
    if (addr <= sizeof(boot->flash) - 4) {
        return ldl_le_p(boot->flash + addr);
    }
    if (addr >= SYNTH_PANEL_SRAM_BASE &&
        addr - SYNTH_PANEL_SRAM_BASE <= sizeof(boot->sram) - 4) {
        return ldl_le_p(boot->sram + addr - SYNTH_PANEL_SRAM_BASE);
    }
    switch (addr) {
    case SYNTH_FTFA_BASE:
        return boot->flash_status;
    case 0xe000ed00: /* CPUID, Cortex-M0+ */
        return 0x410cc601;
    case 0xe000ed08:
        return boot->vector_table;
    case 0xe000edf0: /* DHCSR, S_REGRDY and S_HALT */
        return boot->core_debug | (1u << 16) |
               ((boot->core_debug & 2) ? (1u << 17) : 0);
    case 0xe000edf8:
        return boot->core_data;
    default:
        return 0;
    }
}

static void synth_boot_flash_command(SynthPanelBoot *boot)
{
    unsigned command = boot->fccob_command >> 24;
    uint32_t addr = boot->fccob_command & 0xffffff;

    boot->flash_status = 0x80; /* CCIF */
    switch (command) {
    case 0x44: /* Erase All Blocks */
        memset(boot->flash, 0xff, sizeof(boot->flash));
        boot->programmed_words = 0;
        qemu_log_mask(LOG_UNIMP, "synth.panel.boot: erase companion flash\n");
        break;
    case 0x06: /* Program Longword */
        if ((addr & 3) || addr > sizeof(boot->flash) - 4) {
            boot->flash_status |= 0x20; /* ACCERR */
            break;
        }
        stl_le_p(boot->flash + addr,
                 boot->fccob_data & ldl_le_p(boot->flash + addr));
        boot->programmed_words++;
        if (addr % 1024 == 1020) {
            qemu_log_mask(LOG_UNIMP, "synth.panel.boot: programmed through 0x%04x\n",
                          addr + 3);
        }
        break;
    default:
        boot->flash_status |= 0x20;
        break;
    }
}

static void synth_boot_mem_write(SynthPanelBoot *boot, uint32_t addr,
                                 uint32_t value)
{
    if (addr >= SYNTH_PANEL_SRAM_BASE &&
        addr - SYNTH_PANEL_SRAM_BASE <= sizeof(boot->sram) - 4) {
        stl_le_p(boot->sram + addr - SYNTH_PANEL_SRAM_BASE, value);
        return;
    }
    switch (addr) {
    case SYNTH_FTFA_BASE:
        boot->flash_status &= ~(value & 0x70);
        if (value & 0x80) {
            synth_boot_flash_command(boot);
        }
        break;
    case SYNTH_FTFA_BASE + 4:
        boot->fccob_command = value;
        break;
    case SYNTH_FTFA_BASE + 8:
        boot->fccob_data = value;
        break;
    case 0xe000ed08:
        boot->vector_table = value;
        break;
    case 0xe000edf0:
        if (value >> 16 == 0xa05f) {
            boot->core_debug = value & 0xf;
            if (!(value & 2)) {
                qemu_log_mask(LOG_UNIMP,
                              "synth.panel.boot: release core, %u flash words written\n",
                              boot->programmed_words);
            }
        }
        break;
    case 0xe000edf4: /* DCRSR */
        if (value & 0x10000) {
            boot->core_registers[value & 31] = boot->core_data;
        } else {
            boot->core_data = boot->core_registers[value & 31];
        }
        break;
    case 0xe000edf8:
        boot->core_data = value;
        break;
    }
}

static void synth_boot_increment_tar(SynthPanelBoot *boot)
{
    if ((boot->csw & 0x30) == 0x10) {
        boot->tar = (boot->tar & ~0x3ffu) | ((boot->tar + 4) & 0x3ffu);
    }
}

static uint32_t synth_boot_ap_read(SynthPanelBoot *boot, unsigned reg)
{
    if (boot->select >> 24 == 1) {
        return reg == 0 ? 2 : 0; /* MDM-AP flash ready on the virtual board. */
    }
    switch (reg) {
    case 0:
        return boot->csw;
    case 4:
        return boot->tar;
    case 12: {
        uint32_t value = synth_boot_mem_read(boot, boot->tar);
        synth_boot_increment_tar(boot);
        return value;
    }
    case 0xfc:
        return 0x04770031; /* AHB-AP IDR */
    default:
        return 0;
    }
}

static uint32_t synth_boot_read(SynthPanelBoot *boot)
{
    unsigned reg = (boot->header >> 1) & 0xc;

    if (boot->header & 2) {
        uint32_t posted = boot->pending_read;
        boot->pending_read = synth_boot_ap_read(boot,
                                               (boot->select & 0xf0) | reg);
        return posted;
    }
    switch (reg) {
    case 0:
        return 0x0bc11477; /* Cortex-M0+ SW-DP DPIDR */
    case 4:
        return boot->ctrlstat;
    case 12:
        return boot->pending_read;
    default:
        return 0;
    }
}

static void synth_boot_write(SynthPanelBoot *boot, uint32_t value)
{
    unsigned reg = (boot->header >> 1) & 0xc;

    if (!(boot->header & 2)) {
        if (reg == 4) {
            boot->ctrlstat = (value & 0x50000000) |
                             ((value & 0x50000000) << 1);
        } else if (reg == 8) {
            boot->select = value;
        }
        return;
    }
    if (boot->select & 0xff0000f0) {
        return;
    }
    switch (reg) {
    case 0:
        boot->csw = value;
        break;
    case 4:
        boot->tar = value;
        break;
    case 12:
        synth_boot_mem_write(boot, boot->tar, value);
        synth_boot_increment_tar(boot);
        break;
    }
}

static void synth_boot_turnaround(SynthPanelBoot *boot, bool target_drives)
{
    if (!target_drives) {
        boot->write_clocks = 0;
        boot->write_word = 0;
        boot->write_pending = boot->ack == 1 && !(boot->header & 4);
        return;
    }

    boot->response_bit = 0;
    boot->input_bit = false;
    uint8_t header = boot->header;
    bool valid = (header & 0xc1) == 0x81 &&
                 (ctpop8(header & 0x3e) & 1) == 0;
    boot->ack = valid ? 1 : 4;
    boot->response = valid && (header & 4) ? synth_boot_read(boot) : 0;
    boot->write_pending = false;
}

static void synth_boot_clock(SynthPanelBoot *boot, bool target_drives, bool bit)
{
    if (target_drives) {
        unsigned pos = boot->response_bit++;

        if (pos < 3) {
            boot->input_bit = (boot->ack >> pos) & 1;
        } else if (pos < 35) {
            boot->input_bit = (boot->response >> (pos - 3)) & 1;
        } else {
            boot->input_bit = pos == 35 && (ctpop32(boot->response) & 1);
        }
    } else if (boot->write_pending) {
        unsigned pos = boot->write_clocks++;

        /* The host drives one turnaround clock before the write payload. */
        if (pos >= 1 && pos <= 32) {
            boot->write_word |= (uint32_t)bit << (pos - 1);
        } else if (pos == 33) {
            if ((ctpop32(boot->write_word) & 1) == bit) {
                synth_boot_write(boot, boot->write_word);
            }
            boot->write_pending = false;
        }
    } else {
        boot->header = (boot->header >> 1) | (bit ? 0x80 : 0);
    }
}
