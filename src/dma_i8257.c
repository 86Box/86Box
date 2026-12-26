/*
 * 86Box    A hypervisor and IBM PC system emulator that specializes in
 *          running old operating systems and software designed for IBM
 *          PC systems and compatibles from 1981 through fairly recent
 *          system designs based on the PCI bus.
 *
 *          This file is part of the 86Box distribution.
 *
 *          Emulation of the KR580IK57 (Intel 8257) DMA controller.
 *
 *          Four channels, each with a 16-bit address and a 14-bit terminal
 *          count, whose top two bits give the direction of the transfer.
 *          The registers are not split into base and current copies as an
 *          8237's are: the CPU reads and writes the ones the channel counts
 *          in. The terminal count is the number of bytes less one, and TC
 *          comes with the byte that finds it at zero; the channel stays
 *          enabled after that unless TC STOP is set (Intel 8257/8257-5 data
 *          sheet).
 *
 *          The EC 1834 (manual, sections 3.1.5 and 3.3.2) adds write-only
 *          page registers for channels 1 to 3, which supply A16 to A19 and
 *          do not count. Channel 0 refreshes the DRAM, at the request of
 *          timer channel 1.
 *
 *          Devices transfer through a synchronous call, which stands for
 *          the acknowledged cycle, and a refresh request is served at once.
 *          So requests never wait for each other, and rotating priority and
 *          extended write have no effect here.
 *
 * Authors: Falk Ahlendorf
 *
 *          Copyright 2026 Falk Ahlendorf.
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
#include <86box/dma.h>
#include <86box/ec1834.h>
#include <86box/io.h>
#include <86box/mem.h>
#include <86box/plat_unused.h>

/* Mode set register. Bits 0 to 3 enable the channels. */
#define MODE_EN(ch) (0x01 << (ch))
#define MODE_TCS    0x40 /* TC disables the channel */
#define MODE_AL     0x80 /* channel 3 reloads channel 2 after TC */

/* Status register. Bits 0 to 3 are the channels' TC bits. */
#define STAT_TC(ch) (0x01 << (ch))
#define STAT_TC_ALL 0x0f
#define STAT_UP     0x10 /* channel 2 is due for its reload */

/* Terminal count register. */
#define TC_RD       0x8000 /* memory read, I/O write */
#define TC_WR       0x4000 /* I/O read, memory write */
#define TC_DIR      (TC_RD | TC_WR)
#define TC_COUNT    0x3fff

/* A DMA cycle takes four clocks at 2.4576 MHz, half the CPU's clock. */
#define CYCLE_CPU_CLOCKS 8
/* The part of it refreshread() charges. */
#define REFRESH_CPU_CLOCKS 4

typedef struct i8257_chan_t {
    uint16_t addr;
    uint16_t tc;
    uint8_t  page;
    uint8_t  drq;
    uint8_t  adv; /* A read_only transfer is owed its count. */
} i8257_chan_t;

typedef struct i8257_t {
    i8257_chan_t ch[4];

    uint8_t mode;
    uint8_t stat;
    uint8_t fl; /* First/Last flip-flop, one for all the channel registers. */
} i8257_t;

#ifdef ENABLE_I8257_LOG
int i8257_do_log = ENABLE_I8257_LOG;

static void
i8257_log(const char *fmt, ...)
{
    va_list ap;

    if (i8257_do_log) {
        va_start(ap, fmt);
        pclog_ex(fmt, ap);
        va_end(ap);
    }
}
#else
#    define i8257_log(fmt, ...)
#endif

static void
i8257_write(uint16_t addr, uint8_t val, void *priv)
{
    i8257_t      *dev = (i8257_t *) priv;
    i8257_chan_t *ch;
    uint16_t     *reg;

    i8257_log("8257: [W] %02X = %02X\n", addr, val);

    if (addr & 0x08) {
        dev->mode = val;
        dev->fl   = 0;
        if (!(val & MODE_AL))
            dev->stat &= ~STAT_UP;
        return;
    }

    ch  = &dev->ch[(addr >> 1) & 3];
    reg = (addr & 0x01) ? &ch->tc : &ch->addr;

    if (dev->fl)
        *reg = (*reg & 0x00ff) | (val << 8);
    else
        *reg = (*reg & 0xff00) | val;

    /* Under auto load, what is written to channel 2 goes to channel 3 too. */
    if ((dev->mode & MODE_AL) && (ch == &dev->ch[2])) {
        if (addr & 0x01)
            dev->ch[3].tc = ch->tc;
        else
            dev->ch[3].addr = ch->addr;
    }

    dev->fl ^= 1;
}

static uint8_t
i8257_read(uint16_t addr, void *priv)
{
    i8257_t            *dev = (i8257_t *) priv;
    const i8257_chan_t *ch;
    uint16_t            reg;
    uint8_t             ret;

    if (addr & 0x08) {
        /* The read clears the TC bits only; First/Last stays as it is. */
        ret = dev->stat;
        dev->stat &= ~STAT_TC_ALL;
    } else {
        ch  = &dev->ch[(addr >> 1) & 3];
        reg = (addr & 0x01) ? ch->tc : ch->addr;
        ret = dev->fl ? (reg >> 8) : (reg & 0xff);
        dev->fl ^= 1;
    }

    i8257_log("8257: [R] %02X = %02X\n", addr, ret);

    return ret;
}

static void
i8257_page_write(uint16_t addr, uint8_t val, void *priv)
{
    static const uint8_t channel[3] = { 2, 3, 1 }; /* 081h to 083h */
    i8257_t             *dev        = (i8257_t *) priv;

    dev->ch[channel[addr - 0x81]].page = val & 0x0f;
}

static int
i8257_enabled(const i8257_t *dev, int channel)
{
    return (channel >= 0) && (channel <= 3) && (dev->mode & MODE_EN(channel));
}

/* Whether the channel can move a byte in the direction dir. A verify cycle
   suits both, and Rd and Wr together are not allowed. */
static int
i8257_ready(const i8257_t *dev, int channel, uint16_t dir)
{
    uint16_t set;

    if (!i8257_enabled(dev, channel))
        return 0;

    set = dev->ch[channel].tc & TC_DIR;

    /* Refresh cycles have no data, so the direction doesn't matter. */
    return (channel == 0) || (set == dir) || (set == 0);
}

static uint32_t
i8257_addr(const i8257_chan_t *ch)
{
    return ((uint32_t) ch->page << 16) | ch->addr;
}

/* Starts a DMA cycle: the CPU loses the bus, and channel 2 gets the reload
   that has been due since its last TC. */
static void
i8257_cycle_begin(i8257_t *dev, int channel)
{
    if (channel == 0) {
        refreshread();
        sub_cycles(CYCLE_CPU_CLOCKS - REFRESH_CPU_CLOCKS);
    } else
        sub_cycles(CYCLE_CPU_CLOCKS);

    if ((channel == 2) && (dev->stat & STAT_UP)) {
        dev->ch[2].addr = dev->ch[3].addr;
        dev->ch[2].tc   = dev->ch[3].tc;
        dev->stat &= ~STAT_UP;
    }
}

/* Takes a byte off the count; returns whether it was the last one. */
static int
i8257_count(i8257_t *dev, int channel)
{
    i8257_chan_t *ch    = &dev->ch[channel];
    uint16_t      count = ch->tc & TC_COUNT;

    ch->tc = (ch->tc & TC_DIR) | ((count - 1) & TC_COUNT);
    if (count != 0)
        return 0;

    dev->stat |= STAT_TC(channel);
    if ((channel == 2) && (dev->mode & MODE_AL))
        dev->stat |= STAT_UP; /* TC STOP doesn't apply here. */
    else if (dev->mode & MODE_TCS)
        dev->mode &= ~MODE_EN(channel);

    return 1;
}

static int
i8257_channel_advance(int channel, void *priv)
{
    i8257_t *dev = (i8257_t *) priv;

    if ((channel < 0) || (channel > 3) || !dev->ch[channel].adv)
        return 0;

    dev->ch[channel].adv = 0;

    return i8257_count(dev, channel);
}

static int
i8257_channel_read_only(int channel, void *priv)
{
    i8257_t      *dev = (i8257_t *) priv;
    i8257_chan_t *ch;
    int           ret = 0;

    (void) i8257_channel_advance(channel, priv);

    if (!i8257_ready(dev, channel, TC_RD))
        return DMA_NODATA;

    ch = &dev->ch[channel];
    i8257_cycle_begin(dev, channel);

    /* A refresh cycle only puts the address on the bus. */
    if (channel != 0)
        ret = (ch->tc & TC_RD) ? mem_readb_phys(i8257_addr(ch)) : DMA_VERIFY;

    ch->addr++;
    ch->adv = 1;

    return ret;
}

static int
i8257_channel_read(int channel, void *priv)
{
    int ret = i8257_channel_read_only(channel, priv);

    if ((ret != DMA_NODATA) && i8257_channel_advance(channel, priv))
        ret |= DMA_OVER;

    return ret;
}

static int
i8257_channel_write(int channel, uint16_t val, void *priv)
{
    i8257_t      *dev = (i8257_t *) priv;
    i8257_chan_t *ch;

    (void) i8257_channel_advance(channel, priv);

    if (!i8257_ready(dev, channel, TC_WR))
        return DMA_NODATA;

    ch = &dev->ch[channel];
    i8257_cycle_begin(dev, channel);

    if ((channel != 0) && (ch->tc & TC_WR))
        mem_writeb_phys(i8257_addr(ch), val & 0xff);

    ch->addr++;

    return i8257_count(dev, channel) ? DMA_OVER : 0;
}

static int
i8257_channel_readable(int channel, void *priv)
{
    return i8257_ready((i8257_t *) priv, channel, TC_RD);
}

static int
i8257_channel_writable(int channel, void *priv)
{
    return i8257_ready((i8257_t *) priv, channel, TC_WR);
}

static void
i8257_set_drq(int channel, int set, void *priv)
{
    i8257_t *dev = (i8257_t *) priv;

    if ((channel >= 0) && (channel <= 3))
        dev->ch[channel].drq = !!set;
}

static int
i8257_get_drq(int channel, void *priv)
{
    const i8257_t *dev = (i8257_t *) priv;

    return ((channel >= 0) && (channel <= 3)) ? dev->ch[channel].drq : 0;
}

/* The channel's direction and auto load as an 8237 mode register has them,
   which is what the devices look at. */
static int
i8257_mode(int channel, void *priv)
{
    const i8257_t *dev = (i8257_t *) priv;
    int            ret = 0x00;

    if ((channel < 0) || (channel > 3))
        return ret;

    if (dev->ch[channel].tc & TC_RD)
        ret |= 0x08;
    if (dev->ch[channel].tc & TC_WR)
        ret |= 0x04;
    if ((channel == 2) && (dev->mode & MODE_AL))
        ret |= 0x10;

    return ret;
}

/* set_service_handler stays out: the devices move the data on their own. */
static const dma_ctrl_t i8257_ops = {
    .channel_readable    = i8257_channel_readable,
    .channel_writable    = i8257_channel_writable,
    .channel_read_only   = i8257_channel_read_only,
    .channel_advance     = i8257_channel_advance,
    .channel_read        = i8257_channel_read,
    .channel_write       = i8257_channel_write,
    .set_service_handler = NULL,
    .set_drq             = i8257_set_drq,
    .get_drq             = i8257_get_drq,
    .mode                = i8257_mode
};

/* RESET clears the mode set and status registers and First/Last. */
static void
i8257_reset(void *priv)
{
    i8257_t *dev = (i8257_t *) priv;

    dev->mode = 0x00;
    dev->stat = 0x00;
    dev->fl   = 0;
    for (int i = 0; i < 4; i++)
        dev->ch[i].adv = 0;
}

static void *
i8257_init(UNUSED(const device_t *info))
{
    i8257_t *dev = (i8257_t *) calloc(1, sizeof(i8257_t));

    io_sethandler(0x0000, 9,
                  i8257_read, NULL, NULL, i8257_write, NULL, NULL, dev);
    /* Reads at these ports belong to other parts of the board. */
    io_sethandler(0x0081, 3,
                  NULL, NULL, NULL, i8257_page_write, NULL, NULL, dev);

    dma_set_controller(&i8257_ops, dev);

    return dev;
}

static void
i8257_close(void *priv)
{
    dma_set_controller(NULL, NULL);

    free(priv);
}

const device_t dma_i8257_ec1834_device = {
    .name          = "EC 1834 DMA Controller (8257)",
    .internal_name = "dma_i8257_ec1834",
    .flags         = 0,
    .local         = 0,
    .init          = i8257_init,
    .close         = i8257_close,
    .reset         = i8257_reset,
    .available     = NULL,
    .speed_changed = NULL,
    .force_redraw  = NULL,
    .config        = NULL
};
