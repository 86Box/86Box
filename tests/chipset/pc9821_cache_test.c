/*
 * 86Box    A hypervisor and IBM PC system emulator that specializes in
 *          running old operating systems and software designed for IBM
 *          PC systems and compatibles from 1981 through fairly recent
 *          system designs based on the PCI bus.
 *
 *          This file is part of the 86Box distribution.
 *
 *          Tests of the PC-9821An cache-test window with and without the AMD
 *          K6 data prefetch.
 *
 *          The reads and the 043Dh/043Fh accesses are those of the An's ITF
 *          (bank 4, 3070h-308Dh for the L1 and 30D4h-3108h for the L2): one
 *          dword at a time, expecting the miss bit on the first dword of each
 *          32-byte line and on no other.
 */
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <wchar.h>
#define HAVE_STDARG_H
#include <86box/86box.h>
#include "cpu.h"
#include <86box/device.h>
#include <86box/io.h>
#include <86box/mem.h>
#include <86box/chipset.h>
#include <86box/plat_unused.h>

/* ---- The machine, as stubs ---- */

cpu_state_t cpu_state;
msr_t       msr;
int         is_k6;

static int k6_cache_error = 1;

int
machine_get_config_int(char *str)
{
    return !strcmp(str, "k6_cache_error") && k6_cache_error;
}

static uint8_t (*status_in)(uint16_t port, void *priv);
static void (*ctrl_out)(uint16_t port, uint8_t val, void *priv);
static uint8_t (*window_read)(uint32_t addr, void *priv);
static mem_mapping_t *window;

void
io_sethandler(uint16_t base, UNUSED(uint16_t size),
              uint8_t (*inb)(uint16_t addr, void *priv),
              UNUSED(uint16_t (*inw)(uint16_t addr, void *priv)),
              UNUSED(uint32_t (*inl)(uint16_t addr, void *priv)),
              void (*outb)(uint16_t addr, uint8_t val, void *priv),
              UNUSED(void (*outw)(uint16_t addr, uint16_t val, void *priv)),
              UNUSED(void (*outl)(uint16_t addr, uint32_t val, void *priv)),
              UNUSED(void *priv))
{
    if (base == 0x043d)
        status_in = inb;
    else if (base == 0x043f)
        ctrl_out = outb;
}

void
mem_mapping_add(mem_mapping_t *map, UNUSED(uint32_t base), UNUSED(uint32_t size),
                uint8_t (*read_b)(uint32_t addr, void *priv),
                UNUSED(uint16_t (*read_w)(uint32_t addr, void *priv)),
                UNUSED(uint32_t (*read_l)(uint32_t addr, void *priv)),
                UNUSED(void (*write_b)(uint32_t addr, uint8_t val, void *priv)),
                UNUSED(void (*write_w)(uint32_t addr, uint16_t val, void *priv)),
                UNUSED(void (*write_l)(uint32_t addr, uint32_t val, void *priv)),
                UNUSED(uint8_t *exec), UNUSED(uint32_t flags), UNUSED(void *priv))
{
    window      = map;
    window_read = read_b;
    map->enable = 1;
}

void
mem_mapping_enable(mem_mapping_t *map)
{
    map->enable = 1;
}

void
mem_mapping_disable(mem_mapping_t *map)
{
    map->enable = 0;
}

void
flushmmucache(void)
{
}

uint8_t
mem_readb_phys(UNUSED(uint32_t addr))
{
    return 0x5a;
}

/* ---- The ITF's test ---- */

/* The offset of the first dword whose miss bit is not the expected one, or -1. */
static int
itf_scan(void *dev, uint32_t base, uint32_t size)
{
    ctrl_out(0x043f, 0xa0, dev);
    status_in(0x043d, dev);

    for (uint32_t offs = 0; offs < size; offs += 4) {
        for (uint32_t i = 0; (i < 4) && window->enable; i++)
            window_read(base + offs + i, dev);

        const int miss = !!(status_in(0x043d, dev) & 0x04);
        if (miss != !(offs & 0x1c))
            return (int) offs;
    }

    return -1;
}

/* Whether a read of the second line of a sector also fills the first. */
static int
fills_backward(void *dev)
{
    ctrl_out(0x043f, 0xa0, dev);
    status_in(0x043d, dev);
    window_read(0x48020, dev);
    status_in(0x043d, dev);
    window_read(0x48000, dev);

    return !(status_in(0x043d, dev) & 0x04);
}

static int failures;

static void
check(const char *name, int k6, uint64_t efer, uint32_t cr0_val, int want_l1, int want_l2)
{
    void *dev = pc9821an_cache_device.init(&pc9821an_cache_device);

    is_k6        = k6;
    msr.amd_efer = efer;
    cr0          = cr0_val;

    const int l1 = itf_scan(dev, 0x48000, 0x2000);
    const int l2 = itf_scan(dev, 0x08000, 0x40000);

    const int back = fills_backward(dev);

    if ((l1 != want_l1) || (l2 != want_l2) || (back != (want_l1 >= 0))) {
        printf("FAIL %s: L1 %d (want %d), L2 %d (want %d), backward %d\n", name, l1, want_l1, l2, want_l2, back);
        failures++;
    } else
        printf("ok   %s\n", name);

    pc9821an_cache_device.close(dev);
}

int
main(void)
{
    check("Pentium passes", 0, 0, 0x10, -1, -1);
    check("old-core K6-2 (no DPE bit) passes", 1, 0, 0x10, -1, -1);
    check("new core with prefetch fails on the second line", 1, 2, 0x10, 0x20, 0x20);
    check("SCE and EWBEC do not matter", 1, 0x0d, 0x10, -1, -1);
    check("no prefetch with the cache disabled", 1, 2, 0x60000010, -1, -1);
    check("not a K6: the same MSR value means nothing", 0, 2, 0x10, -1, -1);

    k6_cache_error = 0;
    check("new core passes with the machine setting off", 1, 2, 0x10, -1, -1);

    return failures ? EXIT_FAILURE : EXIT_SUCCESS;
}
