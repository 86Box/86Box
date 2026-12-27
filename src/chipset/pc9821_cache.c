/*
 * 86Box    A hypervisor and IBM PC system emulator that specializes in
 *          running old operating systems and software designed for IBM
 *          PC systems and compatibles from 1981 through fairly recent
 *          system designs based on the PCI bus.
 *
 *          This file is part of the 86Box distribution.
 *
 *          NEC PC-9821 A-Mate L1 cache-test window (ports 043Dh, 043Fh).
 *
 *          NEC did not publish these Mate chipset cache-control registers in
 *          the PC-9800 Series Hardware Technical Databook.  Register semantics
 *          follow the NEC PC-9821Ap2 ITF / BIOS firmware and Intel i486 L1
 *          behavior (16-byte cache lines):
 *
 *            - 043Dh (W): IPL/System ROM bank select (00h/10h = ITF bank at
 *              F8000h, 02h/12h = System BIOS bank at E8000h..FFFFFh, owned by
 *              nec_pc98.c).  Switching to System BIOS disarms monitoring.
 *            - 043Dh (R): Bit 2 latches 1 on an external DRAM read (L1 miss)
 *              and clears on read.  ITF reads 8 KB at 00008000h..00009FFFh in
 *              4-byte steps after enabling CR0 cache, expecting bit 2 = 1 on
 *              each 16-byte line fill and 0 on subsequent dwords of the line
 *              (Ap2 ITF 12DAh..12F7h).
 *            - 043Fh (W): A0h..AFh flushes/invalidates cache lines around
 *              CR0.CD/NW updates (Ap2 ITF 5F07h/5F1Dh, BIOS 15F83h).
 *
 *          The PC-9821An ITF (Pentium) runs its cache tests with 32-byte
 *          lines, expecting bit 2 = 1 where SI & 1Ch = 0 (the Ap2's ITF tests
 *          SI & 0Ch, bank 4 offset 3061h).  It writes a pattern over 8000h..
 *          49FFFh, then reads the last 8 KB, 48000h..49FFFh (An ITF bank 4
 *          offsets 3022h..30C8h, CACHE ERROR otherwise).  After a 043Fh <- A0h
 *          flush it reads 8000h..47FFFh twice for its 256 KiB L2, expecting a
 *          miss on each line the first time and none the second (30CBh..
 *          3187h, 2ND CACHE ERROR otherwise).  The tests are skipped unless
 *          bit 0 of the byte read back from 56h:28h through ports A1h-A9h is
 *          set.
 *
 *          The new-core AMD K6-2 (model 8, steppings 8-F), K6-III and their "+"
 *          versions give CACHE ERROR on a real PC-9821An; the old-core K6-2
 *          does not.  Their data prefetch explains it: with EFER.DPE set, the
 *          default after reset, a read miss is "conditionally followed" by a
 *          fetch of the other line of the 64-byte sector (AMD 21850J Table 13,
 *          21918B), so the second line's first read is a hit where the ITF
 *          expects a miss.  Measured on a K6-2+ (05D4h) in a PC-9821V200: the
 *          other line, first or second, was cached after every miss with DPE
 *          set and after none with it clear.  That board has no miss latch, so
 *          the effect on the An's test is inferred from the ITF's code.  The
 *          An's "k6_cache_error" machine setting turns this off.
 *
 *          Ports 063Dh/063Fh (optional 2nd cache board) are left unclaimed so
 *          reads return FFh (no L2 cache board installed).
 *
 *          The PC-9801BX4 ITF runs the same test on another area: it reads
 *          5800:0000 upward for 8, 16 or 32 KiB (BX4 ITF F800:16CB..1764),
 *          expecting the miss bit on the first dword of each line and never
 *          on the second pass; without it the ITF reports CACHE ERROR.
 */
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#include <86box/86box.h>
#include "cpu.h"
#include <86box/device.h>
#include <86box/io.h>
#include <86box/mem.h>
#include <86box/chipset.h>
#include <86box/plat_unused.h>

/* The largest window, the An's, in its 32-byte lines; at least the BX4's
 * 32 KiB in 16-byte lines. */
#define PC9821_CACHE_MAX_LINES (0x42000u / 32u)

typedef struct pc9821_cache_t {
    uint32_t      base;
    uint32_t      size;
    uint8_t       lines[PC9821_CACHE_MAX_LINES / 8];
    uint8_t       miss;
    uint8_t       line_shift;
    uint8_t       k6_prefetch;
    mem_mapping_t mon_map;
} pc9821_cache_t;

static void
pc9821_cache_set_mon(pc9821_cache_t *dev, int enable)
{
    if (!!enable == !!dev->mon_map.enable)
        return;

    if (enable)
        mem_mapping_enable(&dev->mon_map);
    else
        mem_mapping_disable(&dev->mon_map);

    flushmmucache();
}

/* Whether a read miss on one line of a 64-byte sector also fills the other.
 * This follows the prefetch enable bit, not the CPU's signature. */
static int
pc9821_cache_prefetches(const pc9821_cache_t *dev)
{
    return dev->k6_prefetch && is_k6 && (msr.amd_efer & 0x02ULL) && !(cr0 & 0x40000000);
}

static uint8_t
pc9821_cache_read_b(uint32_t addr, void *priv)
{
    pc9821_cache_t *dev  = (pc9821_cache_t *) priv;
    const uint32_t  line = (addr - dev->base) >> dev->line_shift;
    const uint8_t   bit  = (uint8_t) (1u << (line & 7u));

    if (!(dev->lines[line >> 3] & bit)) {
        dev->lines[line >> 3] |= bit;
        dev->miss              = 1;

        /* Both lines of a sector are in the same byte. */
        if (pc9821_cache_prefetches(dev))
            dev->lines[line >> 3] |= (uint8_t) (1u << ((line ^ 1u) & 7u));
    }

    /* MEM_MAPPING_CPU_ONLY leaves read_mapping_bus on ram_low_mapping, and
     * mem_readb_phys() skips addreadlookup() so readlookup2[] stays clear. */
    return mem_readb_phys(addr);
}

static uint8_t
pc9821_cache_status_in(UNUSED(uint16_t port), void *priv)
{
    pc9821_cache_t *dev = (pc9821_cache_t *) priv;
    const uint8_t   ret = dev->miss ? 0x04u : 0x00u;

    dev->miss = 0;
    pc9821_cache_set_mon(dev, 1);
    return ret;
}

static void
pc9821_cache_bank_watch_out(UNUSED(uint16_t port), uint8_t val, void *priv)
{
    /* 043Dh <- 02h/12h leaves the ITF bank for the system BIOS (nec_pc98.c). */
    if ((val & 0xefu) == 0x02u)
        pc9821_cache_set_mon((pc9821_cache_t *) priv, 0);
}

static void
pc9821_cache_ctrl_out(UNUSED(uint16_t port), uint8_t val, void *priv)
{
    pc9821_cache_t *dev = (pc9821_cache_t *) priv;

    if ((val & 0xf0u) == 0xa0u) {
        memset(dev->lines, 0, sizeof(dev->lines));
        dev->miss = 0;
    }
}

static void
pc9821_cache_reset(void *priv)
{
    pc9821_cache_t *dev = (pc9821_cache_t *) priv;

    pc9821_cache_set_mon(dev, 0);
    memset(dev->lines, 0, sizeof(dev->lines));
    dev->miss = 0;
}

static void
pc9821_cache_close(void *priv)
{
    free(priv);
}

static void *
pc9821_cache_init(const device_t *info)
{
    pc9821_cache_t *dev = (pc9821_cache_t *) calloc(1, sizeof(*dev));
    if (!dev)
        return NULL;

    /* local 0: Ap2 ITF, 8 KiB at 8000h.  local 1: BX4 ITF, up to 32 KiB at
     * 58000h.  local 2: An ITF, 8000h..49FFFh in the Pentium's 32-byte
     * lines. */
    dev->base        = (info->local == 1) ? 0x00058000u : 0x00008000u;
    dev->size        = (info->local == 1) ? 0x00008000u : ((info->local == 2) ? 0x00042000u : 0x00002000u);
    dev->line_shift  = (info->local == 2) ? 5u : 4u;
    dev->k6_prefetch = (info->local == 2) && machine_get_config_int("k6_cache_error");
    mem_mapping_add(&dev->mon_map, dev->base, dev->size,
                    pc9821_cache_read_b, NULL, NULL,
                    NULL, NULL, NULL,
                    NULL, MEM_MAPPING_INTERNAL | MEM_MAPPING_CPU_ONLY, dev);
    mem_mapping_disable(&dev->mon_map);

    io_sethandler(0x043d, 1, pc9821_cache_status_in, NULL, NULL,
                  pc9821_cache_bank_watch_out, NULL, NULL, dev);
    io_sethandler(0x043f, 1, NULL, NULL, NULL, pc9821_cache_ctrl_out, NULL, NULL, dev);

    return dev;
}

const device_t pc9821_cache_device = {
    .name          = "NEC PC-9821 A-Mate Cache Controller",
    .internal_name = "pc9821_cache",
    .flags         = 0,
    .local         = 0,
    .init          = pc9821_cache_init,
    .close         = pc9821_cache_close,
    .reset         = pc9821_cache_reset,
    .available     = NULL,
    .speed_changed = NULL,
    .force_redraw  = NULL,
    .config        = NULL
};

const device_t pc9821an_cache_device = {
    .name          = "NEC PC-9821An Cache Controller",
    .internal_name = "pc9821an_cache",
    .flags         = 0,
    .local         = 2,
    .init          = pc9821_cache_init,
    .close         = pc9821_cache_close,
    .reset         = pc9821_cache_reset,
    .available     = NULL,
    .speed_changed = NULL,
    .force_redraw  = NULL,
    .config        = NULL
};

const device_t pc9801bx4_cache_device = {
    .name          = "NEC PC-9801BX4 Cache Controller",
    .internal_name = "pc9801bx4_cache",
    .flags         = 0,
    .local         = 1,
    .init          = pc9821_cache_init,
    .close         = pc9821_cache_close,
    .reset         = pc9821_cache_reset,
    .available     = NULL,
    .speed_changed = NULL,
    .force_redraw  = NULL,
    .config        = NULL
};
