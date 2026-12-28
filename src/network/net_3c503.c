/*
 * 86Box    A hypervisor and IBM PC system emulator that specializes in
 *          running old operating systems and software designed for IBM
 *          PC systems and compatibles from 1981 through fairly recent
 *          system designs based on the PCI bus.
 *
 *          This file is part of the 86Box distribution.
 *
 *          Implementation of the following network controllers:
 *            - 3Com Etherlink II 3c503 (ISA 8-bit).
 *
 * Based on @(#)3c503.cpp Carl (MAME)
 *
 * Authors: TheCollector1995, <mariogplayer@gmail.com>
 *          Miran Grca, <mgrca8@gmail.com>
 *          Fred N. van Kempen, <decwiz@yahoo.com>
 *          Carl, <unknown e-mail address>
 *
 *          Copyright 2018 TheCollector1995.
 *          Copyright 2018 Miran Grca.
 *          Copyright 2017-2018 Fred N. van Kempen.
 *          Portions Copyright (C) 2018  MAME Project
 *
 * This program is free software; you can redistribute it and/or modify
 * it under the terms of the GNU General Public License as published by
 * the Free  Software  Foundation; either  version 2 of the License, or
 * (at your option) any later version.
 *
 * This program is  distributed in the hope that it will be useful, but
 * WITHOUT   ANY  WARRANTY;  without  even   the  implied  warranty  of
 * MERCHANTABILITY  or FITNESS  FOR A PARTICULAR  PURPOSE. See  the GNU
 * General Public License for more details.
 *
 * You should have received a copy of the GNU General Public License
 * along with this program; if not, write to the:
 *
 *   Free Software Foundation, Inc.
 *   59 Temple Place - Suite 330
 *   Boston, MA 02111-1307
 *   USA.
 */
#include <stdio.h>
#include <stdint.h>
#include <string.h>
#include <stdlib.h>
#include <stdbool.h>
#include <stdarg.h>
#include <wchar.h>
#include <time.h>
#define HAVE_STDARG_H
#include "cpu.h"
#include <86box/86box.h>
#include <86box/io.h>
#include <86box/dma.h>
#include <86box/pic.h>
#include <86box/mem.h>
#include <86box/random.h>
#include <86box/device.h>
#include <86box/thread.h>
#include <86box/timer.h>
#include <86box/network.h>
#include <86box/net_dp8390.h>
#include <86box/plat_unused.h>

/* Bits of the control and status registers. */
#define CTRL_START  0x80 /* DMA is running */
#define CTRL_DDIR   0x40 /* its direction: 1 = to the card */
#define STREG_DPRDY 0x80 /* the data port is ready */
#define STREG_DTC   0x10 /* terminal count */
#define STREG_DIP   0x08 /* DMA in progress */

/*
   About how long a byte takes on the ISA bus, in us, with an 8237 at 4 to 5
   MHz. Getting the bus takes about as long again: once per burst in demand and
   block mode, and for every byte in single mode.
 */
#define DMA_BYTE_TIME 1

typedef struct threec503_t {
    dp8390_t     *dp8390;
    mem_mapping_t ram_mapping;
    uint32_t      base_address;
    int           nic_irq;  /* the DP8390's interrupt output */
    int           irq_line; /* the ISA IRQ the card is driving, 0 = none */
    int           irq_out;  /* and what it is driving it to */
    int           drq_line; /* the ISA DRQ the card is asserting, 0 = none */
    int           dma_done; /* terminal count ended the transfer */
    pc_timer_t    dma_timer;
    uint32_t      bios_addr;
    uint8_t       maclocal[6]; /* configured MAC (local) address */

    struct {
        uint8_t  pstr;
        uint8_t  pspr;
        uint8_t  dqtr;
        uint8_t  bcfr;
        uint8_t  pcfr;
        uint8_t  gacfr;
        uint8_t  ctrl;
        uint8_t  streg;
        uint8_t  idcfr;
        uint16_t da;
        uint32_t vptr;
        uint8_t  rfmsb;
        uint8_t  rflsb;
    } regs;
} threec503_t;

#ifdef ENABLE_3COM503_LOG
int threec503_do_log = ENABLE_3COM503_LOG;

static void
threec503_log(const char *fmt, ...)
{
    va_list ap;

    if (threec503_do_log) {
        va_start(ap, fmt);
        pclog_ex(fmt, ap);
        va_end(ap);
    }
}
#else
#    define threec503_log(fmt, ...)
#endif

/*
   There are no jumpers for the IRQ: the guest picks it in IDCFR, and the card
   drives only that line, with the DP8390's interrupt and that of the DMA's
   terminal count, unless GACFR masks them.
   With none picked, it drives none, and the pull-up on the line it lets go of
   takes that high. Drivers look for a free IRQ by watching for that edge.
 */
static void
threec503_update_irq(threec503_t *dev)
{
    int line = 0;
    int out  = (dev->nic_irq && !(dev->regs.gacfr & 0x80)) ||
               ((dev->regs.streg & STREG_DTC) && !(dev->regs.gacfr & 0x40));

    switch (dev->regs.idcfr & 0xf0) {
        case 0x10:
            line = 2;
            break;

        case 0x20:
            line = 3;
            break;

        case 0x40:
            line = 4;
            break;

        case 0x80:
            line = 5;
            break;

        default:
            break;
    }

    if (dev->irq_line && (dev->irq_line != line) && !dev->irq_out)
        picint(1 << dev->irq_line);

    if (line && ((dev->irq_line != line) || (dev->irq_out != out))) {
        if (out)
            picint(1 << line);
        else
            picintc(1 << line);
    }

    dev->irq_line = line;
    dev->irq_out  = out;
}

static void
threec503_interrupt(void *priv, int set)
{
    threec503_t *dev = (threec503_t *) priv;

    dev->nic_irq = set;
    threec503_update_irq(dev);
}

/*
   The gate array's address in the packet buffer steps with every byte, and
   goes on from the page start register when it gets to the page stop register,
   like the DP8390's in the receive ring. Drivers count on that to read a frame
   that wraps in one go.
 */
static uint16_t
threec503_next_addr(threec503_t *dev)
{
    const uint16_t addr = dev->regs.da++;

    if (dev->regs.da == (dev->regs.pspr << 8))
        dev->regs.da = dev->regs.pstr << 8;

    return addr;
}

/* The DRQ timer has 5 bits. All clear are 32, the highest count in the manual. */
static int
threec503_burst_len(const threec503_t *dev)
{
    const int bytes = dev->regs.dqtr & 0x1f;

    return bytes ? bytes : 32;
}

/* How long the next burst takes on the bus, in timer units. */
static uint64_t
threec503_burst_time(threec503_t *dev)
{
    const int bytes  = threec503_burst_len(dev);
    const int single = ((dma_mode(dev->drq_line) >> 6) & 3) == 1;

    return (single ? (bytes * 2) : (bytes + 1)) * DMA_BYTE_TIME * TIMER_USEC;
}

/*
   While the start bit is set, the card asserts DRQ on the channel picked in
   IDCFR until terminal count, whether or not the 8237 is set up yet. With no
   channel picked it asserts none, and only programmed I/O moves data.
 */
static void
threec503_update_drq(threec503_t *dev)
{
    int line = 0;

    if ((dev->regs.ctrl & CTRL_START) && !dev->dma_done) {
        switch (dev->regs.idcfr & 0x0f) {
            case 0x01:
                line = 1;
                break;

            case 0x02:
                line = 2;
                break;

            case 0x04:
                line = 3;
                break;

            default:
                break;
        }
    }

    if (line == dev->drq_line)
        return;

    if (dev->drq_line)
        dma_set_drq(dev->drq_line, 0);
    dev->drq_line = line;

    if (line) {
        dma_set_drq(line, 1);
        timer_set_delay_u64(&dev->dma_timer, threec503_burst_time(dev));
    } else
        timer_disable(&dev->dma_timer);
}

/*
   One burst of DMA. The register files are not emulated: what comes from the
   bus is in the packet buffer at once, so there is nothing to flush when the
   start bit is cleared.
 */
static void
threec503_dma_callback(void *priv)
{
    threec503_t *dev  = (threec503_t *) priv;
    const int    line = dev->drq_line;
    int          left = threec503_burst_len(dev);

    while ((left > 0) && !dev->dma_done) {
        int ret;

        if (dev->regs.ctrl & CTRL_DDIR)
            ret = dma_channel_read(line);
        else
            ret = dma_channel_write(line, dp8390_chipmem_read(dev->dp8390, dev->regs.da, 1));

        /* The 8237 is masked, or not set up for this. DRQ stays on. */
        if (ret == DMA_NODATA)
            break;

        const uint16_t addr = threec503_next_addr(dev);

        if (dev->regs.ctrl & CTRL_DDIR)
            dp8390_chipmem_write(dev->dp8390, addr, ret & 0xff, 1);

        if (ret & DMA_OVER) {
            dev->dma_done = 1;
            dev->regs.streg |= STREG_DTC;
            threec503_update_irq(dev);
        }
        left--;
    }

    threec503_update_drq(dev);

    if (dev->drq_line) {
        if (!left) {
            /* DRQ goes off between bursts, for other devices to get their turn. */
            dma_set_drq(line, 0);
            dma_set_drq(line, 1);
        }
        timer_advance_u64(&dev->dma_timer, threec503_burst_time(dev));
    }
}

static void
threec503_ram_write(uint32_t addr, uint8_t val, void *priv)
{
    threec503_t *dev = (threec503_t *) priv;

    if ((addr & 0x3fff) >= 0x2000)
        return;

    dev->dp8390->mem[addr & 0x1fff] = val;
}

static uint8_t
threec503_ram_read(uint32_t addr, void *priv)
{
    const threec503_t *dev = (threec503_t *) priv;

    if ((addr & 0x3fff) >= 0x2000)
        return 0xff;

    return dev->dp8390->mem[addr & 0x1fff];
}

/* reset - restore state to power-up, cancelling all i/o */
static void
threec503_reset(void *priv)
{
    threec503_t *dev = (threec503_t *) priv;

#ifdef ENABLE_3COM503_LOG
    threec503_log("3Com503: reset\n");
#endif

    dp8390_reset(dev->dp8390);

    memset(&dev->regs, 0, sizeof(dev->regs));

    dev->regs.ctrl = 0x0a;

    /* GACFR is clear now, so the RAM is not mapped until the driver asks for it. */
    mem_mapping_disable(&dev->ram_mapping);

    threec503_update_irq(dev);
    threec503_update_drq(dev);
}

static uint8_t
threec503_nic_lo_read(uint16_t addr, void *priv)
{
    threec503_t *dev    = (threec503_t *) priv;
    uint8_t      retval = 0;
    int          off    = addr - dev->base_address;

    switch ((dev->regs.ctrl >> 2) & 3) {
        case 0x00:
            threec503_log("Read offset=%04x\n", off);
            if (off == 0x00)
                retval = dp8390_read_cr(dev->dp8390);
            else
                switch (dev->dp8390->CR.pgsel) {
                    case 0x00:
                        retval = dp8390_page0_read(dev->dp8390, off, 1);
                        break;

                    case 0x01:
                        retval = dp8390_page1_read(dev->dp8390, off, 1);
                        break;

                    case 0x02:
                        retval = dp8390_page2_read(dev->dp8390, off, 1);
                        break;

                    case 0x03:
                        retval = 0xff;
                        break;

                    default:
                        break;
                }
            break;

        case 0x01:
            retval = dev->dp8390->macaddr[off];
            break;

        case 0x02:
            retval = dev->dp8390->macaddr[off + 0x10];
            break;

        case 0x03:
            retval = 0xff;
            break;

        default:
            break;
    }

    return retval;
}

static void
threec503_nic_lo_write(uint16_t addr, uint8_t val, void *priv)
{
    threec503_t *dev = (threec503_t *) priv;
    int          off = addr - dev->base_address;

    switch ((dev->regs.ctrl >> 2) & 3) {
        case 0x00:
            /* The high 16 bytes of i/o space are for the ne2000 asic -
               the low 16 bytes are for the DS8390, with the current
               page being selected by the PS0,PS1 registers in the
               command register */
            if (off == 0x00)
                dp8390_write_cr(dev->dp8390, val);
            else
                switch (dev->dp8390->CR.pgsel) {
                    case 0x00:
                        dp8390_page0_write(dev->dp8390, off, val, 1);
                        break;

                    case 0x01:
                        dp8390_page1_write(dev->dp8390, off, val, 1);
                        break;

                    case 0x02:
                        dp8390_page2_write(dev->dp8390, off, val, 1);
                        break;

                    case 0x03:
                        break;

                    default:
                        break;
                }
            break;

        case 0x01:
        case 0x02:
        case 0x03:
            break;

        default:
            break;
    }

    threec503_log("3Com503: write addr %x, value %x\n", addr, val);
}

static uint8_t
threec503_nic_hi_read(uint16_t addr, void *priv)
{
    threec503_t *dev = (threec503_t *) priv;

    threec503_log("3Com503: Read GA address=%04x\n", addr);

    switch (addr & 0x0f) {
        case 0x00:
            return dev->regs.pstr;

        case 0x01:
            return dev->regs.pspr;

        case 0x02:
            return dev->regs.dqtr;

        case 0x03:
            switch (dev->base_address) {
                default:
                case 0x300:
                    dev->regs.bcfr = 0x80;
                    break;

                case 0x310:
                    dev->regs.bcfr = 0x40;
                    break;

                case 0x330:
                    dev->regs.bcfr = 0x20;
                    break;

                case 0x350:
                    dev->regs.bcfr = 0x10;
                    break;

                case 0x250:
                    dev->regs.bcfr = 0x08;
                    break;

                case 0x280:
                    dev->regs.bcfr = 0x04;
                    break;

                case 0x2a0:
                    dev->regs.bcfr = 0x02;
                    break;

                case 0x2e0:
                    dev->regs.bcfr = 0x01;
                    break;
            }

            return dev->regs.bcfr;

        case 0x04:
            switch (dev->bios_addr) {
                case 0xdc000:
                    dev->regs.pcfr = 0x80;
                    break;

                case 0xd8000:
                    dev->regs.pcfr = 0x40;
                    break;

                case 0xcc000:
                    dev->regs.pcfr = 0x20;
                    break;

                case 0xc8000:
                    dev->regs.pcfr = 0x10;
                    break;

                default:
                    break;
            }

            return dev->regs.pcfr;

        case 0x05:
            return dev->regs.gacfr;

        case 0x06:
            return dev->regs.ctrl;

        case 0x07:
            /* DMA holds the bus, so a driver that polls for its end waits for
               a byte of it, and then for its own cycle. This is what lets a
               fixed number of polls, as in 3Com's diagnostics, last long
               enough on a fast CPU. The 16 is an estimate: with 8 they are
               over too soon in single mode. */
            if (dev->drq_line)
                cycles -= ISA_CYCLES(16);

            return dev->regs.streg;

        case 0x08:
            return dev->regs.idcfr;

        case 0x09:
            return (dev->regs.da >> 8);

        case 0x0a:
            return (dev->regs.da & 0xff);

        case 0x0b:
            return (dev->regs.vptr >> 12) & 0xff;

        case 0x0c:
            return (dev->regs.vptr >> 4) & 0xff;

        case 0x0d:
            return (dev->regs.vptr & 0x0f) << 4;

        case 0x0e:
        case 0x0f:
            if (!(dev->regs.ctrl & 0x80))
                return 0xff;

            return dp8390_chipmem_read(dev->dp8390, threec503_next_addr(dev), 1);

        default:
            break;
    }

    return 0;
}

static void
threec503_nic_hi_write(uint16_t addr, uint8_t val, void *priv)
{
    threec503_t *dev = (threec503_t *) priv;

    threec503_log("3Com503: Write GA address=%04x, val=%04x\n", addr, val);

    switch (addr & 0x0f) {
        case 0x00:
            dev->regs.pstr = val;
            break;

        case 0x01:
            dev->regs.pspr = val;
            break;

        case 0x02:
            dev->regs.dqtr = val;
            break;

        case 0x05:
            if ((dev->regs.gacfr & 0x0f) != (val & 0x0f)) {
                switch (val & 0x0f) {
                    case 0: /*ROM mapping*/
                        /* FIXME: Implement this when a BIOS is found/generated. */
                        mem_mapping_disable(&dev->ram_mapping);
                        break;

                    case 9: /*RAM mapping*/
                        mem_mapping_enable(&dev->ram_mapping);
                        break;

                    default: /*No ROM mapping*/
                        mem_mapping_disable(&dev->ram_mapping);
                        break;
                }
            }

            dev->regs.gacfr = val;
            threec503_update_irq(dev);
            break;

        case 0x06:
            if (val & 1) {
                threec503_reset(dev);
                dev->dp8390->ISR.reset = 1;
                dev->regs.ctrl         = 0x0b;
                return;
            }

            if ((val & CTRL_START) != (dev->regs.ctrl & CTRL_START)) {
                /* These two stay on after terminal count, until the start bit
                   is cleared: 3Com's diagnostics check that. */
                if (val & CTRL_START)
                    dev->regs.streg |= STREG_DPRDY | STREG_DIP;
                else
                    dev->regs.streg &= ~(STREG_DPRDY | STREG_DIP);
                dev->regs.streg &= ~STREG_DTC;
                dev->dma_done = 0;
            }
            dev->regs.ctrl = val;
            threec503_update_irq(dev);
            threec503_update_drq(dev);
            break;

        case 0x07:
            /* Any value will do. A transfer that is over stays so. */
            dev->regs.streg &= ~STREG_DTC;
            threec503_update_irq(dev);
            break;

        case 0x08:
            switch (val & 0xf0) {
                case 0x00:
                case 0x10:
                case 0x20:
                case 0x40:
                case 0x80:
                    dev->regs.idcfr = (dev->regs.idcfr & 0x0f) | (val & 0xf0);
                    threec503_update_irq(dev);
                    break;

                default:
                    threec503_log("Trying to set multiple IRQs: %02x\n", val);
                    break;
            }

            /* Bit 3 is not used. */
            switch (val & 0x07) {
                case 0x00:
                case 0x01:
                case 0x02:
                case 0x04:
                    dev->regs.idcfr = (dev->regs.idcfr & 0xf0) | (val & 0x07);
                    break;

                default:
                    threec503_log("Trying to set multiple DMA channels: %02x\n", val);
                    break;
            }
            threec503_update_drq(dev);
            break;

        case 0x09:
            dev->regs.da = (val << 8) | (dev->regs.da & 0xff);
            break;

        case 0x0a:
            dev->regs.da = (dev->regs.da & 0xff00) | val;
            break;

        case 0x0b:
            dev->regs.vptr = (val << 12) | (dev->regs.vptr & 0xfff);
            break;

        case 0x0c:
            dev->regs.vptr = (val << 4) | (dev->regs.vptr & 0xff00f);
            break;

        case 0x0d:
            dev->regs.vptr = (val >> 4) | (dev->regs.vptr & 0xffff0);
            break;

        case 0x0e:
        case 0x0f:
            if (!(dev->regs.ctrl & 0x80))
                return;

            dp8390_chipmem_write(dev->dp8390, threec503_next_addr(dev), val, 1);
            break;

        default:
            break;
    }
}

static void
threec503_nic_ioset(threec503_t *dev, uint16_t addr)
{
    io_sethandler(addr, 0x10,
                  threec503_nic_lo_read, NULL, NULL,
                  threec503_nic_lo_write, NULL, NULL, dev);

    io_sethandler(addr + 0x400, 0x10,
                  threec503_nic_hi_read, NULL, NULL,
                  threec503_nic_hi_write, NULL, NULL, dev);
}

static void *
threec503_nic_init(UNUSED(const device_t *info))
{
    uint32_t     mac;
    threec503_t *dev;
    uint8_t      prom[16];

    dev = calloc(1, sizeof(threec503_t));
    dev->maclocal[0] = 0x02; /* 02:60:8C (3Com OID) */
    dev->maclocal[1] = 0x60;
    dev->maclocal[2] = 0x8C;

    dev->base_address = device_get_config_hex16("base");
    dev->bios_addr    = device_get_config_hex20("bios_addr");

    /* See if we have a local MAC address configured. */
    mac = device_get_config_mac("mac", -1);

    /*
     * Make this device known to the I/O system.
     * PnP and PCI devices start with address spaces inactive.
     */
    threec503_nic_ioset(dev, dev->base_address);

    /* Set up our BIA. */
    if (mac & 0xff000000) {
        /* Generate new local MAC. */
        dev->maclocal[3] = random_generate();
        dev->maclocal[4] = random_generate();
        dev->maclocal[5] = random_generate();
        mac              = (((int) dev->maclocal[3]) << 16);
        mac |= (((int) dev->maclocal[4]) << 8);
        mac |= ((int) dev->maclocal[5]);
        device_set_config_mac("mac", mac);
    } else {
        dev->maclocal[3] = (mac >> 16) & 0xff;
        dev->maclocal[4] = (mac >> 8) & 0xff;
        dev->maclocal[5] = (mac & 0xff);
    }

    dev->dp8390            = device_add_inst(&dp8390_device, dp3890_inst++);
    dev->dp8390->priv      = dev;
    dev->dp8390->interrupt = threec503_interrupt;
    dp8390_set_defaults(dev->dp8390, DP8390_FLAG_CHECK_CR | DP8390_FLAG_CLEAR_IRQ);
    dp8390_mem_alloc(dev->dp8390, 0x2000, 0x2000);

    memcpy(dev->dp8390->physaddr, dev->maclocal, sizeof(dev->maclocal));

    /* The PROM keeps this address, whatever the guest has the DP8390 use. */
    memset(prom, 0x57, sizeof(prom));
    memcpy(prom, dev->maclocal, sizeof(dev->maclocal));
    dp8390_set_prom(dev->dp8390, prom, sizeof(prom));

    threec503_log("I/O=%04x, MAC=%02x:%02x:%02x:%02x:%02x:%02x\n",
                  dev->base_address,
                  dev->dp8390->physaddr[0], dev->dp8390->physaddr[1], dev->dp8390->physaddr[2],
                  dev->dp8390->physaddr[3], dev->dp8390->physaddr[4], dev->dp8390->physaddr[5]);

    /* Map this system into the memory map. */
    mem_mapping_add(&dev->ram_mapping, dev->bios_addr, 0x4000,
                    threec503_ram_read, NULL, NULL,
                    threec503_ram_write, NULL, NULL,
                    NULL, MEM_MAPPING_EXTERNAL, dev);

    timer_add(&dev->dma_timer, threec503_dma_callback, dev, 0);

    /* Reset the board. */
    threec503_reset(dev);

    /* Attach ourselves to the network module. */
    dev->dp8390->card = network_attach(dev->dp8390, dev->dp8390->physaddr, dp8390_rx, NULL);

    return dev;
}

static void
threec503_nic_close(void *priv)
{
    threec503_t *dev = (threec503_t *) priv;

#ifdef ENABLE_3COM503_LOG
    threec503_log("3Com503: closed\n");
#endif

    timer_disable(&dev->dma_timer);
    if (dev->drq_line)
        dma_set_drq(dev->drq_line, 0);

    free(dev);
}

static const device_config_t threec503_config[] = {
    // clang-format off
    {
        .name           = "base",
        .description    = "Address",
        .type           = CONFIG_HEX16,
        .default_string = NULL,
        .default_int    = 0x300,
        .file_filter    = NULL,
        .spinner        = { 0 },
        .selection      = {
            { .description = "0x250", .value = 0x250 },
            { .description = "0x280", .value = 0x280 },
            { .description = "0x2a0", .value = 0x2a0 },
            { .description = "0x2e0", .value = 0x2e0 },
            { .description = "0x300", .value = 0x300 },
            { .description = "0x310", .value = 0x310 },
            { .description = "0x330", .value = 0x330 },
            { .description = "0x350", .value = 0x350 },
            { .description = "",      .value =     0 }
        },
        .bios           = { { 0 } }
    },
    {
        .name           = "mac",
        .description    = "MAC Address",
        .type           = CONFIG_MAC,
        .default_string = NULL,
        .default_int    = -1,
        .file_filter    = NULL,
        .spinner        = { 0 },
        .selection      = { { 0 } },
        .bios           = { { 0 } }
    },
    {
        .name           = "bios_addr",
        .description    = "BIOS address",
        .type           = CONFIG_HEX20,
        .default_string = NULL,
        .default_int    = 0xCC000,
        .file_filter    = NULL,
        .spinner        = { 0 },
        .selection      = {
            { .description = "DC00", .value = 0xDC000 },
            { .description = "D800", .value = 0xD8000 },
            { .description = "C800", .value = 0xC8000 },
            { .description = "CC00", .value = 0xCC000 },
            { .description = "",     .value =       0 }
        },
        .bios           = { { 0 } }
    },
    { .name = "", .description = "", .type = CONFIG_END }
// clang-format off
};

const device_t threec503_device = {
    .name          = "3Com EtherLink II",
    .internal_name = "3c503",
    .flags         = DEVICE_ISA,
    .local         = 0,
    .init          = threec503_nic_init,
    .close         = threec503_nic_close,
    .reset         = threec503_reset,
    .available     = NULL,
    .speed_changed = NULL,
    .force_redraw  = NULL,
    .config        = threec503_config
};
