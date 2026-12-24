/*
 * 86Box    A hypervisor and IBM PC system emulator that specializes in
 *          running old operating systems and software designed for IBM
 *          PC systems and compatibles from 1981 through fairly recent
 *          system designs based on the PCI bus.
 *
 *          This file is part of the 86Box distribution.
 *
 *          SARC RC2016A system controller.
 */
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <wchar.h>

#include <86box/86box.h>
#include "cpu.h"
#include <86box/device.h>
#include <86box/io.h>
#include <86box/mem.h>
#include <86box/plat_unused.h>

typedef struct sarc_rc2016_t {
    uint8_t index;
    uint8_t regs[0x11];
} sarc_rc2016_t;

static void
sarc_rc2016_shadow(const sarc_rc2016_t *dev)
{
    const uint8_t *regs = dev->regs;
    const int      sys_shadow = regs[1] & 1;

    for (unsigned group = 0; group < 3; group++) {
        const uint8_t mode = regs[3 + group];
        for (unsigned i = 0; i < 4; i++) {
            const unsigned shift = 3 - i;
            const unsigned addr = 0xc0000u + group * 0x10000u + i * 0x4000u;
            /* Award sets the high nibble before copying from ROM to RAM. */
            const int read = (mode & (1u << shift)) ? MEM_READ_INTERNAL : MEM_READ_EXTANY;
            const int write = (mode & (0x10u << shift)) ? MEM_WRITE_INTERNAL : MEM_WRITE_EXTANY;
            mem_set_mem_state_both(addr, 0x4000, read | write);
        }
    }

    const int read = (sys_shadow && (regs[2] & 0x10)) ? MEM_READ_INTERNAL : MEM_READ_EXTANY;
    const int write = (sys_shadow && (regs[2] & 0x20)) ? MEM_WRITE_INTERNAL : MEM_WRITE_EXTANY;
    mem_set_mem_state_both(0xf0000, 0x10000, read | write);
    flushmmucache();
}

static uint8_t
sarc_rc2016_read(uint16_t port, void *priv)
{
    const sarc_rc2016_t *dev = priv;
    if (port == 0x22)
        return dev->index;
    if (dev->index < 0x80 || dev->index > 0x90)
        return 0xff;
    if (dev->index == 0x80)
        return 0x01 | (hasfpu ? 0x08 : 0);
    if (dev->index == 0x90)
        return dev->regs[0x10] | 0x40;
    return dev->regs[dev->index - 0x80];
}

static void
sarc_rc2016_write(uint16_t port, uint8_t value, void *priv)
{
    sarc_rc2016_t *dev = priv;
    if (port == 0x22) {
        dev->index = value;
        return;
    }
    if (dev->index < 0x81 || dev->index > 0x90)
        return;

    dev->regs[dev->index - 0x80] = value;
    if (dev->index <= 0x85)
        sarc_rc2016_shadow(dev);
    else if (dev->index == 0x87) {
        dev->regs[7] &= 0xfe;
        /* The keyboard controller has its own GATE_A20 input to the SARC. */
        mem_a20_chipset = value & 2;
        mem_a20_recalc();
        if (value & 1)
            softresetx86();
    }
}

static void
sarc_rc2016_reset(void *priv)
{
    sarc_rc2016_t *dev = priv;
    dev->index = 0;
    memset(dev->regs, 0, sizeof(dev->regs));
    sarc_rc2016_shadow(dev);
    mem_a20_chipset = 0;
    mem_a20_recalc();
}

static void *
sarc_rc2016_init(UNUSED(const device_t *info))
{
    sarc_rc2016_t *dev = calloc(1, sizeof(sarc_rc2016_t));
    sarc_rc2016_reset(dev);
    io_sethandler(0x0022, 0x0002, sarc_rc2016_read, NULL, NULL,
                  sarc_rc2016_write, NULL, NULL, dev);
    return dev;
}

static void
sarc_rc2016_close(void *priv)
{
    io_removehandler(0x0022, 0x0002, sarc_rc2016_read, NULL, NULL,
                     sarc_rc2016_write, NULL, NULL, priv);
    free(priv);
}

const device_t sarc_rc2016a_device = {
    .name          = "SARC RC2016A",
    .internal_name = "sarc_rc2016a",
    .flags         = 0,
    .local         = 0,
    .init          = sarc_rc2016_init,
    .close         = sarc_rc2016_close,
    .reset         = sarc_rc2016_reset,
    .available     = NULL,
    .speed_changed = NULL,
    .force_redraw  = NULL,
    .config        = NULL
};
