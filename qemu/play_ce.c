/* Minimal Polyend Play K66 machine. Peripheral models follow in later steps.
 * Copyright (c) 2026 play-ce contributors
 * SPDX-License-Identifier: GPL-2.0-or-later
 */
#include "qemu/osdep.h"
#include "qapi/error.h"
#include "hw/arm/armv7m.h"
#include "hw/arm/boot.h"
#include "hw/arm/machines-qom.h"
#include "hw/core/boards.h"
#include "hw/core/clock.h"
#include "hw/core/qdev-clock.h"
#include "hw/core/qdev-properties.h"
#include "hw/misc/unimp.h"
#include "hw/core/sysbus.h"
#include "qemu/units.h"
#include "qemu/timer.h"
#include "system/address-spaces.h"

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
    uint8_t mcg_regs[8];
    uint8_t osc_regs[4];
    uint8_t smc_regs[4];
} PlayK66Machine;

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
    uint32_t analog_regs[16];
    MemoryRegion semc;
    uint32_t semc_regs[64];
    bool semc_ip_done;
    MemoryRegion dcdc;
    uint32_t dcdc_regs[4];
    MemoryRegion usdhc1;
    uint32_t usdhc_regs[64];
    MemoryRegion dwt;
    uint32_t dwt_ctrl;
} PlayRTMachine;

#define TYPE_PLAY_K66_MACHINE MACHINE_TYPE_NAME("play-k66")
OBJECT_DECLARE_SIMPLE_TYPE(PlayK66Machine, PLAY_K66_MACHINE)
#define TYPE_PLAY_RT_MACHINE MACHINE_TYPE_NAME("play-rt")
#define TYPE_PLAY_PLUS_MACHINE MACHINE_TYPE_NAME("play-plus")

static void play_ram(MemoryRegion *region, const char *name,
                     hwaddr base, uint64_t bytes)
{
    memory_region_init_ram(region, NULL, name, bytes, &error_fatal);
    memory_region_add_subregion(get_system_memory(), base, region);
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

static void play_k66_init(MachineState *machine)
{
    PlayK66Machine *s = PLAY_K66_MACHINE(machine);
    DeviceState *core;
    Clock *clock = clock_new(OBJECT(machine), "coreclk");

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

    create_unimplemented_device("play-k66.peripherals", 0x40000000, 0x01000000);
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
    armv7m_load_kernel(s->armv7m.cpu, machine->kernel_filename, 0, 2 * MiB);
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

    bool powered = (group == 0x10 || group == 0x20) ?
                   (value & 0x1000) : !(value & 0x1000);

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
    }
}

static const MemoryRegionOps play_rt_analog_ops = {
    .read = play_rt_analog_read,
    .write = play_rt_analog_write,
    .endianness = DEVICE_NATIVE_ENDIAN,
    .valid.min_access_size = 4,
    .valid.max_access_size = 4,
};

static uint64_t play_rt_semc_read(void *opaque, hwaddr offset, unsigned size)
{
    PlayRTMachine *s = opaque;

    if (offset == 0x3c) {
        return s->semc_ip_done ? 1 : 0;
    }
    if (offset == 0xc0) {
        return 1; /* STS0.IDLE */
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
    } else {
        s->semc_regs[offset >> 2] = value;
        if (offset == 0) {
            s->semc_regs[0] &= ~1u; /* MCR software reset self-clears. */
        }
        if (offset == 0x9c && (value >> 16) == 0xa55a) {
            s->semc_ip_done = true;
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

static uint64_t play_rt_usdhc_read(void *opaque, hwaddr offset,
                                   unsigned size)
{
    PlayRTMachine *s = opaque;
    uint32_t value = s->usdhc_regs[offset >> 2];

    if (offset == 0x24) {
        value |= 0x8; /* PRES_STATE.SDSTB: SD clock stable. */
    }
    return value;
}

static void play_rt_usdhc_write(void *opaque, hwaddr offset,
                                uint64_t value, unsigned size)
{
    PlayRTMachine *s = opaque;
    s->usdhc_regs[offset >> 2] = value;
}

static const MemoryRegionOps play_rt_usdhc_ops = {
    .read = play_rt_usdhc_read,
    .write = play_rt_usdhc_write,
    .endianness = DEVICE_NATIVE_ENDIAN,
    .valid.min_access_size = 4,
    .valid.max_access_size = 4,
};

static uint64_t play_rt_dwt_read(void *opaque, hwaddr offset, unsigned size)
{
    PlayRTMachine *s = opaque;

    if (offset == 0) {
        return s->dwt_ctrl;
    }
    /* DWT_CYCCNT runs from the 600 MHz CPU clock, wrapping at 32 bits. */
    return (qemu_clock_get_ns(QEMU_CLOCK_VIRTUAL) / 1000) * 600;
}

static void play_rt_dwt_write(void *opaque, hwaddr offset,
                              uint64_t value, unsigned size)
{
    PlayRTMachine *s = opaque;
    if (offset == 0) {
        s->dwt_ctrl = value;
    }
}

static const MemoryRegionOps play_rt_dwt_ops = {
    .read = play_rt_dwt_read,
    .write = play_rt_dwt_write,
    .endianness = DEVICE_NATIVE_ENDIAN,
    .valid.min_access_size = 4,
    .valid.max_access_size = 4,
};

static void play_rt_common_init(MachineState *machine, hwaddr image_base)
{
    PlayRTMachine *s = (PlayRTMachine *)machine;
    DeviceState *core;
    Clock *clock = clock_new(OBJECT(machine), "coreclk");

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
    memory_region_init_io(&s->osc, OBJECT(machine), &play_rt_osc_ops,
                          s, "play-rt.xtalosc24m", 4);
    memory_region_add_subregion_overlap(get_system_memory(), 0x400d8270,
                                        &s->osc, 1);
    memory_region_init_io(&s->misc0, OBJECT(machine), &play_rt_misc0_ops,
                          s, "play-rt.xtalosc24m-misc0", 4);
    memory_region_add_subregion_overlap(get_system_memory(), 0x400d8150,
                                        &s->misc0, 1);
    memory_region_init_io(&s->analog, OBJECT(machine), &play_rt_analog_ops,
                          s, "play-rt.analog-plls", 0x100);
    memory_region_add_subregion_overlap(get_system_memory(), 0x400d8000,
                                        &s->analog, 1);
    memory_region_init_io(&s->semc, OBJECT(machine), &play_rt_semc_ops,
                          s, "play-rt.semc", 0x100);
    memory_region_add_subregion_overlap(get_system_memory(), 0x402f0000,
                                        &s->semc, 1);
    memory_region_init_io(&s->dcdc, OBJECT(machine), &play_rt_dcdc_ops,
                          s, "play-rt.dcdc", 16);
    memory_region_add_subregion_overlap(get_system_memory(), 0x40080000,
                                        &s->dcdc, 1);
    memory_region_init_io(&s->usdhc1, OBJECT(machine), &play_rt_usdhc_ops,
                          s, "play-rt.usdhc1", 0x100);
    memory_region_add_subregion_overlap(get_system_memory(), 0x402c0000,
                                        &s->usdhc1, 1);
    memory_region_init_io(&s->dwt, OBJECT(machine), &play_rt_dwt_ops,
                          s, "play-rt.dwt", 8);
    memory_region_add_subregion_overlap(&s->armv7m.container, 0xe0001000,
                                        &s->dwt, 2);
    armv7m_load_kernel(s->armv7m.cpu, machine->kernel_filename,
                       image_base, 2 * MiB);
}

static void play_rt_init(MachineState *machine)
{
    play_rt_common_init(machine, 0x60020000);
}

static void play_plus_init(MachineState *machine)
{
    play_rt_common_init(machine, 0x60030000);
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
}

static void play_plus_class_init(ObjectClass *oc, const void *data)
{
    play_rt_class_init(oc, data);
    MachineClass *mc = MACHINE_CLASS(oc);
    mc->desc = "Polyend Play+ RT1062 (minimal peripheral model)";
    mc->init = play_plus_init;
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
}

static const TypeInfo play_k66_machine_info = {
    .name = TYPE_PLAY_K66_MACHINE,
    .parent = TYPE_MACHINE,
    .instance_size = sizeof(PlayK66Machine),
    .class_init = play_k66_class_init,
    .interfaces = arm_machine_interfaces,
};

static const TypeInfo play_rt_machine_info = {
    .name = TYPE_PLAY_RT_MACHINE,
    .parent = TYPE_MACHINE,
    .instance_size = sizeof(PlayRTMachine),
    .class_init = play_rt_class_init,
    .interfaces = arm_machine_interfaces,
};

static const TypeInfo play_plus_machine_info = {
    .name = TYPE_PLAY_PLUS_MACHINE,
    .parent = TYPE_MACHINE,
    .instance_size = sizeof(PlayRTMachine),
    .class_init = play_plus_class_init,
    .interfaces = arm_machine_interfaces,
};

static void play_k66_register(void)
{
    type_register_static(&play_k66_machine_info);
    type_register_static(&play_rt_machine_info);
    type_register_static(&play_plus_machine_info);
}

type_init(play_k66_register)
