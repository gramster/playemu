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
#include "system/address-spaces.h"

typedef struct PlayK66Machine {
    MachineState parent;
    ARMv7MState armv7m;
    MemoryRegion flash;
    MemoryRegion sram_l;
    MemoryRegion sram_u;
    MemoryRegion sdram;
} PlayK66Machine;

#define TYPE_PLAY_K66_MACHINE MACHINE_TYPE_NAME("play-k66")
OBJECT_DECLARE_SIMPLE_TYPE(PlayK66Machine, PLAY_K66_MACHINE)

static void play_ram(MemoryRegion *region, const char *name,
                     hwaddr base, uint64_t bytes)
{
    memory_region_init_ram(region, NULL, name, bytes, &error_fatal);
    memory_region_add_subregion(get_system_memory(), base, region);
}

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
    armv7m_load_kernel(s->armv7m.cpu, machine->kernel_filename, 0, 2 * MiB);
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

static void play_k66_register(void)
{
    type_register_static(&play_k66_machine_info);
}

type_init(play_k66_register)
