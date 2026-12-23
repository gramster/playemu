/* Bare-metal guest for testing the Synth panel model without stock firmware. */
#include <stdint.h>

#define REG32(address) (*(volatile uint32_t *)(address))
#define GPIO2 0x401bc000u
#define LPSPI4 0x403a0000u
#define GPT1 0x401ec000u
#define READY (1u << 8)
#define RESET (1u << 11)

static volatile unsigned interrupts;
static volatile unsigned compare_interrupts;

static void semihost(unsigned operation, const void *argument)
{
    register unsigned r0 __asm__("r0") = operation;
    register const void *r1 __asm__("r1") = argument;
    __asm__ volatile ("bkpt 0xab" : "+r"(r0) : "r"(r1) : "memory");
}

static void finish(unsigned status)
{
    const uint32_t result[] = {0x20026, status};
    semihost(0x20, result);
    for (;;) {
    }
}

static void panel_irq(void)
{
    if (REG32(GPIO2 + 0x18) & READY) {
        REG32(GPIO2 + 0x18) = READY;
        ++interrupts;
    }
}

static void wait_for_irq(unsigned count)
{
    while (interrupts < count) {
    }
}

static void gpt_irq(void)
{
    if (REG32(GPT1 + 8) & 1) {
        REG32(GPT1 + 8) = 1;
        REG32(GPT1 + 0xc) = 0;
        ++compare_interrupts;
    }
}

static void check_gpt(void)
{
    compare_interrupts = 0;
    REG32(GPT1) = 0x8000;
    if (REG32(GPT1) & 0x8000) {
        finish(3);
    }
    REG32(0xe000e10c) = 1u << (100 - 96);
    REG32(GPT1 + 4) = 0xb001;
    REG32(GPT1) = 0x741;
    REG32(GPT1 + 0x10) = REG32(GPT1 + 0x24) + 5000;
    REG32(GPT1 + 0xc) = 1;
    while (!compare_interrupts) {
    }
    if (REG32(GPT1 + 8) & 1) {
        finish(4);
    }
}

static uint8_t exchange(uint8_t byte)
{
    REG32(LPSPI4 + 0x64) = byte;
    while (!(REG32(LPSPI4 + 0x5c) & 0x1f0000)) {
    }
    return REG32(LPSPI4 + 0x74);
}

static void check_pads(uint8_t pad0)
{
    exchange(2);
    if (exchange(0) != 0xab || exchange(0) != 60) {
        finish(1);
    }
    for (unsigned i = 0; i < 60; ++i) {
        if (exchange(0) != (i == 0 ? pad0 : 0)) {
            finish(2);
        }
    }
}

void reset(void)
{
    interrupts = 0;
    REG32(0xe000ed08) = 0x60040000;
    check_gpt();
    REG32(GPIO2) = 0;
    REG32(GPIO2 + 4) = RESET;
    REG32(GPIO2 + 0x14) = READY;
    REG32(0xe000e108) = 1u << (82 - 64);
    REG32(GPIO2) = RESET;
    wait_for_irq(1);

    REG32(LPSPI4 + 0x10) = 1;
    REG32(LPSPI4 + 0x60) = (1u << 30) | (3u << 24) | 7;
    check_pads(0);

    exchange(1);
    exchange(59);
    exchange(0x01);
    exchange(0x02);
    exchange(0xab);

    semihost(4, "panel-probe: ready for key\n");
    wait_for_irq(2);
    check_pads(128);
    wait_for_irq(3);
    check_pads(0);
    finish(0);
}

__attribute__((used, section(".vectors")))
static const uintptr_t vectors[16 + 101] = {
    [0] = 0x20058000,
    [1] = (uintptr_t)reset,
    [16 + 82] = (uintptr_t)panel_irq,
    [16 + 100] = (uintptr_t)gpt_irq,
};
