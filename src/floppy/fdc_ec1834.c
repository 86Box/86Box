/*
 * 86Box    A hypervisor and IBM PC system emulator that specializes in
 *          running old operating systems and software designed for IBM
 *          PC systems and compatibles from 1981 through fairly recent
 *          system designs based on the PCI bus.
 *
 *          This file is part of the 86Box distribution.
 *
 *          Emulation of the EC 1834 floppy disk adapter.
 *
 *          A U 8272 D (uPD765 compatible) with the registers around it
 *          (service booklet 1, chapter FDC; manual, section 4.1):
 *
 *          3F0h R   main status register
 *          3F1h R/W data register
 *          3F4h R   configuration switches S1
 *          3F4h W   control register
 *          3F6h W   motor register, bits 0-3 for drives 0-3
 *
 *          The drives are selected by the unit number in the 765 commands,
 *          there is no drive select register, disk change line or data
 *          rate register as on the PC adapters.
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
#include <86box/timer.h>
#include <86box/fdd.h>
#include <86box/fdc.h>
#include <86box/io.h>
#include <86box/pic.h>
#include <86box/plat_unused.h>

/* Control register (3F4h write). */
#define CTRL_8MHZ       0x01 /* FDC clock: 0 = 4 MHz (5.25"), 1 = 8 MHz (8") */
#define CTRL_PRECOMP    0x06 /* precompensation 125, 250, 375 or 500 ns */
#define CTRL_PRECOMP_EN 0x08
#define CTRL_SELECT     0x10 /* enables the drive select decoder */
#define CTRL_NO_INDEX   0x20 /* keeps the index pulses away from the FDC */
#define CTRL_NRESET     0x40 /* 0 = FDC held in reset */
#define CTRL_NDMA       0x80 /* 1 = DRQ, DACK, TC and interrupt cut off */

/* Configuration switches (3F4h read). An open switch reads 1. */
#define SWITCH_8MHZ     0x01 /* S1:1 open: U 8272 D C08, closed: C04 (4 MHz) */
#define SWITCH_UNUSED   0x7e /* S1:2 to S1:7 open */
#define SWITCH_NREADY   0x80 /* S1:8 closed: /RDYL of the selected drive */

#define EC1834_FDC_IRQ  6
#define EC1834_FDC_DMA  2

/* The register offsets and digital output register bits of the 765 core. */
#define CORE_DOR        0x03f2
#define CORE_STATUS     0x03f4
#define CORE_DATA       0x03f5
#define DOR_NRESET      0x04
#define DOR_GATE        0x08

typedef struct fdc_ec1834_t {
    fdc_t  *fdc;
    uint8_t ctrl;
    uint8_t motor;
    uint8_t unit;     /* unit number of the last command */
    uint8_t switches;
    uint8_t irq;      /* INT output of the FDC */
    uint8_t irq_out;  /* IRQ 6 after the gate */
    uint8_t drq;      /* DRQ output of the FDC */
} fdc_ec1834_t;

#ifdef ENABLE_FDC_EC1834_LOG
int fdc_ec1834_do_log = ENABLE_FDC_EC1834_LOG;

static void
fdc_ec1834_log(const char *fmt, ...)
{
    va_list ap;

    if (fdc_ec1834_do_log) {
        va_start(ap, fmt);
        pclog_ex(fmt, ap);
        va_end(ap);
    }
}
#else
#    define fdc_ec1834_log(fmt, ...)
#endif

static int
fdc_ec1834_gate_open(const fdc_ec1834_t *dev)
{
    return (dev->ctrl & (CTRL_NRESET | CTRL_NDMA)) == CTRL_NRESET;
}

/* Bit 7 only cuts the lines off: an interrupt that is still pending in the
   FDC reaches the bus when the gate opens. */
static void
fdc_ec1834_update_lines(fdc_ec1834_t *dev)
{
    const int     open = fdc_ec1834_gate_open(dev);
    const uint8_t irq  = open && dev->irq;

    dma_set_drq(EC1834_FDC_DMA, open && dev->drq);

    if (irq == dev->irq_out)
        return;
    dev->irq_out = irq;
    if (irq)
        picint(1 << EC1834_FDC_IRQ);
    else
        picintc(1 << EC1834_FDC_IRQ);
}

static int
fdc_ec1834_dma_read(void *priv)
{
    const fdc_ec1834_t *dev = (const fdc_ec1834_t *) priv;

    return fdc_ec1834_gate_open(dev) ? dma_channel_read(EC1834_FDC_DMA) : DMA_NODATA;
}

static int
fdc_ec1834_dma_write(void *priv, uint8_t val)
{
    const fdc_ec1834_t *dev = (const fdc_ec1834_t *) priv;

    return fdc_ec1834_gate_open(dev) ? dma_channel_write(EC1834_FDC_DMA, val) : DMA_NODATA;
}

static void
fdc_ec1834_drq(void *priv, int set)
{
    fdc_ec1834_t *dev = (fdc_ec1834_t *) priv;

    dev->drq = !!set;
    fdc_ec1834_update_lines(dev);
}

static void
fdc_ec1834_irq(void *priv, int set)
{
    fdc_ec1834_t *dev = (fdc_ec1834_t *) priv;

    /* The seek of a drive can end while the FDC is held in reset. */
    dev->irq = set && (dev->ctrl & CTRL_NRESET);
    fdc_ec1834_update_lines(dev);
}

static const fdc_host_t fdc_ec1834_host = {
    .dma_read  = fdc_ec1834_dma_read,
    .dma_write = fdc_ec1834_dma_write,
    .drq       = fdc_ec1834_drq,
    .irq       = fdc_ec1834_irq
};

/* The 765 core takes motors, reset and drive from a PC style digital output
   register. Its interrupt and DMA gate stays open, the gate of this adapter
   sits behind the FDC. */
static void
fdc_ec1834_update_core(fdc_ec1834_t *dev)
{
    fdc_write(CORE_DOR, (dev->motor << 4) | DOR_GATE |
                        ((dev->ctrl & CTRL_NRESET) ? DOR_NRESET : 0) | dev->unit, dev->fdc);
}

static void
fdc_ec1834_control_write(fdc_ec1834_t *dev, uint8_t val)
{
    const uint8_t changed = dev->ctrl ^ val;

    dev->ctrl      = val;
    dev->fdc->rate = (val & CTRL_8MHZ) ? 0 : 2; /* 500 or 250 kbit/s MFM */

    if (!(val & CTRL_NRESET)) {
        dev->irq = 0;
        dev->drq = 0;
    }
    if (changed & CTRL_NRESET)
        fdc_ec1834_update_core(dev);

    fdc_ec1834_update_lines(dev);
}

static void
fdc_ec1834_data_write(fdc_ec1834_t *dev, uint8_t val)
{
    fdc_t *fdc = dev->fdc;

    /* The first parameter of every command but SPECIFY holds the unit. */
    if ((fdc->pnum == 0) && (fdc->ptot > 0) && ((fdc->command & 0x1f) != 0x03) &&
        ((val & 3) != dev->unit)) {
        dev->unit = val & 3;
        fdc_ec1834_update_core(dev);
    }

    fdc_write(CORE_DATA, val, fdc);

    /* A seek without steps has ended already: drop the timer of the core that
       would report its end a second time. */
    if ((fdc->command == 0x0f) && (fdc->pnum == fdc->ptot) && (fdc->interrupt == -3))
        timer_disable(&fdc->timer);
}

static uint8_t
fdc_ec1834_switches_read(const fdc_ec1834_t *dev)
{
    uint8_t ret = dev->switches;

    if (!(dev->ctrl & CTRL_SELECT) || !fdd_is_ready(dev->fdc->fdd[dev->unit]))
        ret |= SWITCH_NREADY;

    return ret;
}

static uint8_t
fdc_ec1834_read(uint16_t port, void *priv)
{
    fdc_ec1834_t *dev = (fdc_ec1834_t *) priv;
    uint8_t       ret = 0xff;

    switch (port & 7) {
        case 0:
            ret = (dev->ctrl & CTRL_NRESET) ? fdc_read(CORE_STATUS, dev->fdc) : 0x00;
            break;
        case 1:
            if (dev->ctrl & CTRL_NRESET)
                ret = fdc_read(CORE_DATA, dev->fdc);
            break;
        case 4:
            ret = fdc_ec1834_switches_read(dev);
            break;
        default:
            break;
    }

    fdc_ec1834_log("EC1834 FDC: [%04X:%04X] read %03X = %02X\n", CS, cpu_state.pc, port, ret);

    return ret;
}

static void
fdc_ec1834_write(uint16_t port, uint8_t val, void *priv)
{
    fdc_ec1834_t *dev = (fdc_ec1834_t *) priv;

    fdc_ec1834_log("EC1834 FDC: [%04X:%04X] write %03X = %02X\n", CS, cpu_state.pc, port, val);

    switch (port & 7) {
        case 1:
            if (dev->ctrl & CTRL_NRESET)
                fdc_ec1834_data_write(dev, val);
            break;
        case 4:
            fdc_ec1834_control_write(dev, val);
            break;
        case 6:
            dev->motor = val & 0x0f;
            fdc_ec1834_update_core(dev);
            break;
        default:
            break;
    }
}

/* The system reset holds the FDC in reset and stops the motors. */
static void
fdc_ec1834_reset(void *priv)
{
    fdc_ec1834_t *dev = (fdc_ec1834_t *) priv;

    dev->motor = 0;
    dev->unit  = 0;
    fdc_ec1834_control_write(dev, 0x00);
    fdc_ec1834_update_core(dev);
}

static void *
fdc_ec1834_init(const device_t *info)
{
    fdc_ec1834_t *dev = (fdc_ec1834_t *) calloc(1, sizeof(fdc_ec1834_t));

    dev->switches = SWITCH_UNUSED | (info->local ? SWITCH_8MHZ : 0);

    dev->fdc = (fdc_t *) device_add(&fdc_hosted_nec_device);
    fdc_set_host(dev->fdc, &fdc_ec1834_host, dev);
    /* The BIOS waits for the interrupt of every seek, also when the head is
       on the cylinder already. */
    fdc_set_flags(dev->fdc, FDC_FLAG_IRQ_ON_NOOP_SEEK);

    fdc_ec1834_reset(dev);

    io_sethandler(0x03f0, 0x0002, fdc_ec1834_read, NULL, NULL, fdc_ec1834_write, NULL, NULL, dev);
    io_sethandler(0x03f4, 0x0001, fdc_ec1834_read, NULL, NULL, fdc_ec1834_write, NULL, NULL, dev);
    io_sethandler(0x03f6, 0x0001, NULL, NULL, NULL, fdc_ec1834_write, NULL, NULL, dev);

    return dev;
}

static void
fdc_ec1834_close(void *priv)
{
    free(priv);
}

const device_t fdc_ec1834_device = {
    .name          = "Robotron EC 1834 FDC (K5175.10)",
    .internal_name = "fdc_ec1834",
    .flags         = 0,
    .local         = 0,
    .init          = fdc_ec1834_init,
    .close         = fdc_ec1834_close,
    .reset         = fdc_ec1834_reset,
    .available     = NULL,
    .speed_changed = NULL,
    .force_redraw  = NULL,
    .config        = NULL
};
