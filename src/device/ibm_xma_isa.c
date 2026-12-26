/*
 * 86Box    A hypervisor and IBM PC system emulator that specializes in
 *          running old operating systems and software designed for IBM
 *          PC systems and compatibles from 1981 through fairly recent
 *          system designs based on the PCI bus.
 *
 *          This file is part of the 86Box distribution.
 *
 *          Emulation of the IBM 2Mb Expanded Memory Adapter (XMA),
 *          P/N 1497250, for the PC/XT, AT and 3270 PC.
 *
 *          The card holds 2 MB of memory in 512 blocks of 4 KB. It
 *          has two modes, selected by bit 1 of the mode register:
 *
 *          - Real mode (the power-on state): the card backfills
 *            conventional memory from 256 KB to 640 KB with its blocks
 *            40h-9Fh, at the same addresses. The system board must be
 *            set for 256 KB of memory; here the card simply takes that
 *            range over from any system board memory there.
 *
 *          - Virtual mode: every 4 KB page of the first megabyte is
 *            translated through a 4096-entry translate table, indexed
 *            by the 4-bit bank ID register and the page number. Each
 *            entry holds a 4 KB block number, or has bit 11 set to
 *            inhibit translation, leaving the page to the system.
 *            A block that is not installed reads as an empty bus.
 *
 *          The DMA capture registers latch the bank ID whenever a DMA
 *          channel's request or mode register is written, and in virtual
 *          mode that channel's transfers are translated through the bank
 *          it captured rather than the current one. This keeps a transfer
 *          going to the task that set it up when the bank is switched
 *          while it runs, as the 3270 Workstation Program does.
 *
 *          The card's parallel printer port is not emulated here; use
 *          a port from the Ports settings instead.
 *
 *          NOTE: The register interface is from the MS-DOS 4.0 XMA2EMS.SYS
 *                (XMA1DIAG.INC) and 80386 XMA emulator (INDEXMA.ASM)
 *                sources. For copyright information, see
 *                https://github.com/microsoft/MS-DOS/blob/main/v4.0/LICENSE
 *                for more details.
 *
 * Authors: Cacodemon345
 *
 *          Copyright 2026 Cacodemon345.
 */
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <wchar.h>
#define HAVE_STDARG_H
#include <86box/86box.h>
#include <86box/device.h>
#include <86box/dma.h>
#include <86box/io.h>
#include <86box/mem.h>
#include <86box/isamem.h>
#include <86box/plat_unused.h>

#define XMA_IO_BASE    0x31a0
#define XMA_SIZE       (2048 << 10)
#define XMA_BLOCKS     (XMA_SIZE >> 12)
#define XMA_TT_SIZE    4096
#define XMA_TT_INHIBIT 0x0800
#define XMA_TT_BLOCK   0x07ff
#define XMA_MODE_VIRT  0x02
#define XMA_PAGES      256            /* 4 KB pages in the first megabyte */
#define XMA_FILL_START (256 >> 2)     /* first backfilled page (256 KB) */
#define XMA_FILL_END   (640 >> 2)     /* end of conventional memory */
#define XMA_NONE       (-1)

typedef struct xma_t xma_t;

typedef struct xma_page_t {
    xma_t  *dev;
    uint8_t idx;
} xma_page_t;

struct xma_t {
    uint8_t *ram;

    uint16_t tt[XMA_TT_SIZE]; /* translate table, 12 bits per entry */
    uint16_t ttptr;           /* 31A0h/31A1h: 12-bit table pointer */
    uint8_t  bank;            /* 31A6h: bank (task) ID */
    uint8_t  mode;            /* 31A7h: mode register */
    uint8_t  capt_idx;        /* 31A8h: DMA capture register select */
    uint8_t  capt[8];         /* DMA capture register file */

    int16_t       cur_block[XMA_PAGES]; /* block a page is on, or XMA_NONE */
    mem_mapping_t mapping[XMA_PAGES];
    xma_page_t    page[XMA_PAGES];
};

#ifdef ENABLE_XMA_LOG
int xma_do_log = ENABLE_XMA_LOG;

static void
xma_log(const char *fmt, ...)
{
    va_list ap;

    if (xma_do_log) {
        va_start(ap, fmt);
        pclog_ex(fmt, ap);
        va_end(ap);
    }
}
#else
#    define xma_log(fmt, ...)
#endif

static uint8_t
xma_mem_readb(uint32_t addr, void *priv)
{
    const xma_page_t *page = (xma_page_t *) priv;
    const int16_t     blk  = page->dev->cur_block[page->idx];

    if ((blk < 0) || (blk >= XMA_BLOCKS))
        return 0xff;

    return page->dev->ram[(blk << 12) | (addr & 0x0fff)];
}

static void
xma_mem_writeb(uint32_t addr, uint8_t val, void *priv)
{
    const xma_page_t *page = (xma_page_t *) priv;
    const int16_t     blk  = page->dev->cur_block[page->idx];

    if ((blk < 0) || (blk >= XMA_BLOCKS))
        return;

    page->dev->ram[(blk << 12) | (addr & 0x0fff)] = val;
}

/* Which block, if any, the card puts at a page of the first megabyte. */
static int16_t
xma_page_block(const xma_t *dev, uint8_t idx)
{
    uint16_t entry;

    if (dev->mode & XMA_MODE_VIRT) {
        entry = dev->tt[(dev->bank << 8) | idx];
        if (entry & XMA_TT_INHIBIT)
            return XMA_NONE;
        return entry & XMA_TT_BLOCK;
    }

    if ((idx >= XMA_FILL_START) && (idx < XMA_FILL_END))
        return idx;

    return XMA_NONE;
}

static void
xma_update_page(xma_t *dev, uint8_t idx)
{
    const int16_t  blk  = xma_page_block(dev, idx);
    const int16_t  old  = dev->cur_block[idx];
    const uint32_t addr = idx << 12;

    if (blk == old)
        return;

    dev->cur_block[idx] = blk;

    if (blk == XMA_NONE) {
        mem_mapping_disable(&dev->mapping[idx]);

        /* Hand conventional memory back to the system board. */
        if ((idx < XMA_FILL_END) && (addr < (mem_size << 10)))
            mem_set_mem_state_both(addr, 0x1000, MEM_READ_INTERNAL | MEM_WRITE_INTERNAL);
        return;
    }

    /* A block that is not installed has no memory to execute from. */
    dev->mapping[idx].exec = (blk < XMA_BLOCKS) ? (dev->ram + (blk << 12)) : NULL;

    if (old == XMA_NONE) {
        /* The card answers instead of the system board here. */
        if (idx < XMA_FILL_END)
            mem_set_mem_state_both(addr, 0x1000, MEM_READ_EXTERNAL | MEM_WRITE_EXTERNAL);
        mem_mapping_enable(&dev->mapping[idx]);
    } else
        mem_mapping_set_exec(&dev->mapping[idx], dev->mapping[idx].exec);
}

static void
xma_update_all(xma_t *dev)
{
    for (int i = 0; i < XMA_PAGES; i++)
        xma_update_page(dev, i);
}

/* A translate table entry changed: remap its page if it is in view. */
static void
xma_update_entry(xma_t *dev, uint16_t entry)
{
    if ((dev->mode & XMA_MODE_VIRT) && ((entry >> 8) == dev->bank))
        xma_update_page(dev, entry & 0xff);
}

static void
xma_write_tt(xma_t *dev, int high, uint8_t val)
{
    uint16_t *entry = &dev->tt[dev->ttptr];

    if (high)
        *entry = (*entry & 0x00ff) | ((val & 0x0f) << 8);
    else
        *entry = (*entry & 0x0f00) | val;

    xma_update_entry(dev, dev->ttptr);
}

static void
xma_out(uint16_t port, uint8_t val, void *priv)
{
    xma_t *dev = (xma_t *) priv;

    xma_log("XMA: [%04X] = %02X\n", port, val);

    switch (port - XMA_IO_BASE) {
        case 0x00: /* Translate table pointer, low byte */
            dev->ttptr = (dev->ttptr & 0x0f00) | val;
            break;
        case 0x01: /* Translate table pointer, high nibble */
            dev->ttptr = (dev->ttptr & 0x00ff) | ((val & 0x0f) << 8);
            break;
        case 0x02: /* Translate table data */
        case 0x04: /* Translate table data, auto-increment */
            xma_write_tt(dev, 0, val);
            break;
        case 0x03:
            xma_write_tt(dev, 1, val);
            break;
        case 0x05: /* The pointer moves on after the high byte. */
            xma_write_tt(dev, 1, val);
            dev->ttptr = (dev->ttptr + 1) & (XMA_TT_SIZE - 1);
            break;
        case 0x06: /* Bank ID */
            dev->bank = val & 0x0f;
            if (dev->mode & XMA_MODE_VIRT)
                xma_update_all(dev);
            break;
        case 0x07: /* Mode: bit 1 = virtual mode, bit 0 = warm start flag */
            dev->mode = val & 0x0f;
            xma_update_all(dev);
            break;
        case 0x08: /* DMA capture register select */
            dev->capt_idx = val & 0x07;
            break;

        default:
            break;
    }
}

static uint8_t
xma_in(uint16_t port, void *priv)
{
    xma_t  *dev = (xma_t *) priv;
    uint8_t ret = 0xff;

    switch (port - XMA_IO_BASE) {
        case 0x00:
            ret = dev->ttptr & 0xff;
            break;
        case 0x01:
            ret = dev->ttptr >> 8;
            break;
        case 0x02:
        case 0x04:
            ret = dev->tt[dev->ttptr] & 0xff;
            break;
        case 0x03:
            ret = dev->tt[dev->ttptr] >> 8;
            break;
        case 0x05:
            ret        = dev->tt[dev->ttptr] >> 8;
            dev->ttptr = (dev->ttptr + 1) & (XMA_TT_SIZE - 1);
            break;
        case 0x06:
            ret = dev->bank;
            break;
        case 0x07:
            ret = dev->mode;
            break;
        case 0x08:
            ret = dev->capt[dev->capt_idx];
            break;

        default:
            break;
    }

    xma_log("XMA: [%04X] -> %02X\n", port, ret);

    return ret;
}

/* Writes to the DMA request and mode registers latch the bank ID. */
static void
xma_dma_capture(uint16_t port, uint8_t val, void *priv)
{
    xma_t *dev = (xma_t *) priv;

    if (port < 0xc0)
        dev->capt[val & 0x03] = dev->bank;
    else
        dev->capt[0x04 | (val & 0x03)] = dev->bank;
}

/*
 * 8237 transfers in virtual mode go through the bank their channel captured.
 * When that is the current bank, the bus already shows what they should see.
 */
static int
xma_dma_mem(int channel, uint32_t addr, uint8_t *val, int write, void *priv)
{
    const xma_t *dev = (xma_t *) priv;
    uint8_t      idx;
    uint16_t     entry;
    uint16_t     blk;
    uint8_t     *ptr;

    if (!(dev->mode & XMA_MODE_VIRT) || (addr >= 0x100000) ||
        (dev->capt[channel & 0x07] == dev->bank))
        return 0;

    idx   = addr >> 12;
    entry = dev->tt[(dev->capt[channel & 0x07] << 8) | idx];

    if (entry & XMA_TT_INHIBIT) {
        /* The captured bank leaves this page to the system, as the bus does. */
        if (dev->cur_block[idx] == XMA_NONE)
            return 0;

        /*
         * The current bank covers this page with card memory, so the bus
         * cannot reach what is underneath: system board RAM is reached
         * directly, anything else is left alone.
         */
        if ((addr < 0xa0000) && (addr < (mem_size << 10)))
            ptr = &ram[addr];
        else
            ptr = NULL;
    } else {
        blk = entry & XMA_TT_BLOCK;
        ptr = (blk < XMA_BLOCKS) ? &dev->ram[(blk << 12) | (addr & 0x0fff)] : NULL;
    }

    if (write) {
        if (ptr != NULL)
            *ptr = *val;
    } else
        *val = (ptr != NULL) ? *ptr : 0xff;

    return 1;
}

static void *
xma_init(UNUSED(const device_t *info))
{
    xma_t *dev = (xma_t *) calloc(1, sizeof(xma_t));

    dev->ram = (uint8_t *) calloc(1, XMA_SIZE);

    /* Power-on: real mode, translate table unset. */
    for (int i = 0; i < XMA_TT_SIZE; i++)
        dev->tt[i] = 0x0fff;

    for (int i = 0; i < XMA_PAGES; i++) {
        dev->page[i].dev  = dev;
        dev->page[i].idx  = i;
        dev->cur_block[i] = XMA_NONE;

        mem_mapping_add(&dev->mapping[i], i << 12, 0x1000,
                        xma_mem_readb, NULL, NULL,
                        xma_mem_writeb, NULL, NULL,
                        NULL, MEM_MAPPING_EXTERNAL, &dev->page[i]);
        mem_mapping_disable(&dev->mapping[i]);
    }

    io_sethandler(XMA_IO_BASE, 9,
                  xma_in, NULL, NULL, xma_out, NULL, NULL, dev);

    io_sethandler(0x0009, 1, NULL, NULL, NULL, xma_dma_capture, NULL, NULL, dev);
    io_sethandler(0x000b, 1, NULL, NULL, NULL, xma_dma_capture, NULL, NULL, dev);
    io_sethandler(0x00d2, 1, NULL, NULL, NULL, xma_dma_capture, NULL, NULL, dev);
    io_sethandler(0x00d6, 1, NULL, NULL, NULL, xma_dma_capture, NULL, NULL, dev);
    dma_set_mem_hook(xma_dma_mem, dev);

    /* Backfill 256-640 KB. */
    xma_update_all(dev);

    /* The system board is meant to be set for 256 KB. */
    if (mem_size < 640)
        isa_mem_size += 640 - ((mem_size > 256) ? mem_size : 256);

    return dev;
}

static void
xma_close(void *priv)
{
    xma_t *dev = (xma_t *) priv;

    dma_set_mem_hook(NULL, NULL);

    free(dev->ram);
    free(dev);
}

const device_t ibm_xma_isa_2mb_device = {
    .name          = "IBM 2MB Expanded Memory Adapter (XMA)",
    .internal_name = "ibm_xma_isa_2mb",
    .flags         = DEVICE_ISA,
    .local         = 0,
    .init          = xma_init,
    .close         = xma_close,
    .reset         = NULL,
    .available     = NULL,
    .speed_changed = NULL,
    .force_redraw  = NULL,
    .config        = NULL
};
