/*
 * 86Box    A hypervisor and IBM PC system emulator that specializes in
 *          running old operating systems and software designed for IBM
 *          PC systems and compatibles from 1981 through fairly recent
 *          system designs based on the PCI bus.
 *
 *          This file is part of the 86Box distribution.
 *
 *          Emulation of the Western Digital WDATXT-FASST 8-bit ISA SCSI
 *          adapter: a WD33C93 behind a WD83C580A bus interface chip,
 *          with a Columbia Data Products SST BIOS.
 *
 *          Based on Vortex286's tracing of a real board, the WD33C93A
 *          data sheet and the SST owner's manual.
 *
 * Authors: Mike1978uk
 *
 *          Copyright 2026 Mike1978uk.
 */
#include <stdarg.h>
#include <stdint.h>
#include <stdlib.h>
#define HAVE_STDARG_H
#include <86box/86box.h>
#include <86box/device.h>
#include <86box/dma.h>
#include <86box/io.h>
#include <86box/mem.h>
#include <86box/pic.h>
#include <86box/plat_unused.h>
#include <86box/rom.h>
#include <86box/scsi.h>
#include <86box/scsi_device.h>
#include <86box/scsi_wd33c9x.h>
#include <86box/scsi_wdatxt.h>
#include <86box/timer.h>

#define WDATXT_ROM "roms/scsi/westerndigital/wdatxt_fasst_v3.33.bin"

/* Control register, written at base + 8. The second DMA channel (bits 0-1)
   and the wait state line (bit 4) are not connected on this board. */
#define CTRL_DMA_SHIFT  2
#define CTRL_DMA_MASK   0x03
#define CTRL_SCSI_RESET 0x20
#define CTRL_IRQ_ENABLE 0x40
#define CTRL_CHIP_RESET 0x80

/* Jumper block W1, read at base + 8. A closed jumper reads as 0. */
#define JUMPER_DMA       0x01
#define JUMPER_BLIND     0x02
#define JUMPER_DMA3      0x04
#define JUMPER_IRQ_SHIFT 3

/* 650 KB/s, the host transfer rate in the card's manual. */
#define DMA_TICK_US    20.0
#define DMA_TICK_BYTES 13

typedef struct wdatxt_t {
    wd33c9x_t wd;
    rom_t     bios_rom;

    uint16_t base;
    uint8_t  irq;
    uint8_t  irq_pending;
    uint8_t  irq_line;
    uint8_t  jumpers;
    uint8_t  ctrl;
    uint8_t  dma_credit;

    pc_timer_t dma_timer;
} wdatxt_t;

#ifdef ENABLE_WDATXT_LOG
int wdatxt_do_log = ENABLE_WDATXT_LOG;

static void
wdatxt_log(const char *fmt, ...)
{
    va_list ap;

    if (wdatxt_do_log) {
        va_start(ap, fmt);
        pclog_ex(fmt, ap);
        va_end(ap);
    }
}
#else
#    define wdatxt_log(fmt, ...)
#endif

static void
wdatxt_update_irq(wdatxt_t *dev)
{
    const uint8_t line = dev->irq_pending && (dev->ctrl & CTRL_IRQ_ENABLE);

    if (line == dev->irq_line)
        return;

    dev->irq_line = line;
    if (line)
        picint(1 << dev->irq);
    else
        picintc(1 << dev->irq);
}

static void
wdatxt_irq(void *priv, int state)
{
    wdatxt_t *dev = (wdatxt_t *) priv;

    dev->irq_pending = !!state;
    wdatxt_update_irq(dev);
}

static uint8_t
wdatxt_dma_channel(const wdatxt_t *dev)
{
    return (dev->ctrl >> CTRL_DMA_SHIFT) & CTRL_DMA_MASK;
}

static int
wdatxt_dma_enabled(void *priv)
{
    return wdatxt_dma_channel((const wdatxt_t *) priv) != 0;
}

/* The chip code moves as much as the board accepts in one go; the credit is
   what spreads a transfer over emulated time. */
static int
wdatxt_dma_ready(wdatxt_t *dev)
{
    if (!wdatxt_dma_channel(dev))
        return 0;

    if (!dev->dma_credit) {
        if (!timer_is_enabled(&dev->dma_timer))
            timer_on_auto(&dev->dma_timer, DMA_TICK_US);
        return 0;
    }

    return 1;
}

static int
wdatxt_dma_read(void *priv, uint8_t *val)
{
    wdatxt_t *dev = (wdatxt_t *) priv;
    int       ret;

    if (!wdatxt_dma_ready(dev))
        return -1;

    ret = dma_channel_read(wdatxt_dma_channel(dev));
    if (ret == DMA_NODATA)
        return -1;

    dev->dma_credit--;
    *val = (uint8_t) ret;
    return 0;
}

static int
wdatxt_dma_write(void *priv, uint8_t val)
{
    wdatxt_t *dev = (wdatxt_t *) priv;

    if (!wdatxt_dma_ready(dev))
        return -1;

    if (dma_channel_write(wdatxt_dma_channel(dev), val) == DMA_NODATA)
        return -1;

    dev->dma_credit--;
    return 0;
}

static void
wdatxt_dma_callback(void *priv)
{
    wdatxt_t *dev = (wdatxt_t *) priv;

    dev->dma_credit = DMA_TICK_BYTES;
    wd33c9x_service_dma(&dev->wd);
    dev->dma_credit = 0;

    if ((dev->wd.state == WD33C9X_STATE_TRANSFER) && (dev->wd.tx_mode != WD33C9X_TX_PIO))
        timer_on_auto(&dev->dma_timer, DMA_TICK_US);
}

static void
wdatxt_bus_timer(UNUSED(void *priv), UNUSED(double period))
{
    /* DMA is paced by dma_timer, programmed I/O by the CPU. */
}

static void
wdatxt_reset_targets(wdatxt_t *dev)
{
    for (int i = 0; i < SCSI_ID_MAX; i++)
        scsi_device_reset(&scsi_devices[dev->wd.bus][i]);

    scsi_bus_update(&dev->wd.scsibus, BUS_ARB);
    dev->wd.scsibus.bus_out = 0;
}

static void
wdatxt_ctrl_write(wdatxt_t *dev, uint8_t val)
{
    const uint8_t rising = val & ~dev->ctrl;

    dev->ctrl = val;

    if (rising & CTRL_SCSI_RESET)
        wdatxt_reset_targets(dev);

    if (rising & CTRL_CHIP_RESET) {
        timer_stop(&dev->dma_timer);
        wd33c9x_reset(&dev->wd);
    }

    wdatxt_update_irq(dev);
}

/* A3 selects the chip or the board's own register, and A0 the chip's address
   or data port. A1 and A2 are ignored, so the ports repeat. */
static uint8_t
wdatxt_read(uint16_t port, void *priv)
{
    wdatxt_t *dev = (wdatxt_t *) priv;
    uint8_t   ret;

    if (port & 0x08)
        ret = ~dev->jumpers;
    else
        ret = wd33c9x_port_read(&dev->wd, port & 0x01);

    wdatxt_log("WDATXT: in  %04x = %02x\n", port, ret);
    return ret;
}

static void
wdatxt_write(uint16_t port, uint8_t val, void *priv)
{
    wdatxt_t *dev = (wdatxt_t *) priv;

    wdatxt_log("WDATXT: out %04x = %02x\n", port, val);

    if (port & 0x08)
        wdatxt_ctrl_write(dev, val);
    else if (!(dev->ctrl & CTRL_CHIP_RESET))
        wd33c9x_port_write(&dev->wd, port & 0x01, val);
}

static void
wdatxt_reset(void *priv)
{
    wdatxt_t *dev = (wdatxt_t *) priv;

    timer_stop(&dev->dma_timer);
    dev->ctrl       = 0;
    dev->dma_credit = 0;
    wd33c9x_reset(&dev->wd);
    wdatxt_update_irq(dev);
}

static void *
wdatxt_init(UNUSED(const device_t *info))
{
    const uint8_t bus = scsi_get_bus();
    wdatxt_t     *dev;

    if (bus == 0xff)
        return NULL;

    dev = calloc(1, sizeof(wdatxt_t));

    dev->base    = device_get_config_hex16("base");
    dev->irq     = device_get_config_int("irq");
    dev->jumpers = device_get_config_int("transfer") | (dev->irq << JUMPER_IRQ_SHIFT);

    if (device_get_config_int("boot"))
        rom_init(&dev->bios_rom, WDATXT_ROM, device_get_config_hex20("bios_addr"),
                 0x2000, 0x1fff, 0, MEM_MAPPING_EXTERNAL);

    wd33c9x_init_variant(&dev->wd, WD33C9X_VARIANT_A, 0);

    dev->wd.bus         = bus;
    dev->wd.priv        = dev;
    dev->wd.iface       = WD33C9X_IFACE_INDIRECT;
    dev->wd.full_select = 1;
    dev->wd.irq_ena     = wdatxt_irq;
    dev->wd.dma_enabled = wdatxt_dma_enabled;
    dev->wd.dma_read    = wdatxt_dma_read;
    dev->wd.dma_write   = wdatxt_dma_write;

    dev->wd.scsibus.bus_device = bus;
    dev->wd.scsibus.priv       = dev;
    dev->wd.scsibus.timer      = wdatxt_bus_timer;
    dev->wd.scsibus.speed      = 0.2;
    dev->wd.scsibus.divider    = 1.0;
    dev->wd.scsibus.multi      = 1.0;
    scsi_bus_set_speed(bus, 5000000.0);

    timer_add(&dev->dma_timer, wdatxt_dma_callback, dev, 0);
    wdatxt_reset(dev);

    io_sethandler(dev->base, 0x0010, wdatxt_read, NULL, NULL,
                  wdatxt_write, NULL, NULL, dev);

    return dev;
}

static void
wdatxt_close(void *priv)
{
    wdatxt_t *dev = (wdatxt_t *) priv;

    timer_disable(&dev->dma_timer);
    wd33c9x_shutdown(&dev->wd);
    free(dev);
}

static int
wdatxt_available(void)
{
    return rom_present(WDATXT_ROM);
}

// clang-format off
static const device_config_t wdatxt_config[] = {
    {
        .name           = "base",
        .description    = "Address",
        .type           = CONFIG_HEX16,
        .default_string = NULL,
        .default_int    = 0x340, /* the only one the BIOS uses */
        .file_filter    = NULL,
        .spinner        = { 0 },
        .selection      = {
            { .description = "200H", .value = 0x200 },
            { .description = "220H", .value = 0x220 },
            { .description = "240H", .value = 0x240 },
            { .description = "260H", .value = 0x260 },
            { .description = "280H", .value = 0x280 },
            { .description = "2A0H", .value = 0x2a0 },
            { .description = "2C0H", .value = 0x2c0 },
            { .description = "2E0H", .value = 0x2e0 },
            { .description = "300H", .value = 0x300 },
            { .description = "320H", .value = 0x320 },
            { .description = "340H", .value = 0x340 },
            { .description = "360H", .value = 0x360 },
            { .description = "380H", .value = 0x380 },
            { .description = "3A0H", .value = 0x3a0 },
            { .description = ""                     }
        },
        .bios           = { { 0 } }
    },
    {
        .name           = "irq",
        .description    = "IRQ",
        .type           = CONFIG_SELECTION,
        .default_string = NULL,
        .default_int    = 5,
        .file_filter    = NULL,
        .spinner        = { 0 },
        .selection      = {
            { .description = "IRQ 2", .value = 2 },
            { .description = "IRQ 3", .value = 3 },
            { .description = "IRQ 4", .value = 4 },
            { .description = "IRQ 5", .value = 5 },
            { .description = "IRQ 6", .value = 6 },
            { .description = "IRQ 7", .value = 7 },
            { .description = ""                  }
        },
        .bios           = { { 0 } }
    },
    {
        .name           = "transfer",
        .description    = "Transfer mode",
        .type           = CONFIG_SELECTION,
        .default_string = NULL,
        .default_int    = JUMPER_DMA | JUMPER_DMA3,
        .file_filter    = NULL,
        .spinner        = { 0 },
        .selection      = {
            { .description = "DMA 1",             .value = JUMPER_DMA               },
            { .description = "DMA 3",             .value = JUMPER_DMA | JUMPER_DMA3 },
            { .description = "Polled I/O",        .value = 0                        },
            { .description = "Demand-driven I/O", .value = JUMPER_BLIND             },
            { .description = ""                                                     }
        },
        .bios           = { { 0 } }
    },
    {
        .name           = "bios_addr",
        .description    = "BIOS address",
        .type           = CONFIG_HEX20,
        .default_string = NULL,
        .default_int    = 0xc8000,
        .file_filter    = NULL,
        .spinner        = { 0 },
        .selection      = {
            { .description = "C800H", .value = 0xc8000 },
            { .description = "CC00H", .value = 0xcc000 },
            { .description = "D000H", .value = 0xd0000 },
            { .description = "D400H", .value = 0xd4000 },
            { .description = "D800H", .value = 0xd8000 },
            { .description = "DC00H", .value = 0xdc000 },
            { .description = ""                        }
        },
        .bios           = { { 0 } }
    },
    {
        .name           = "boot",
        .description    = "Enable BIOS",
        .type           = CONFIG_BINARY,
        .default_string = NULL,
        .default_int    = 1,
        .file_filter    = NULL,
        .spinner        = { 0 },
        .selection      = { { 0 } },
        .bios           = { { 0 } }
    },
    { .name = "", .description = "", .type = CONFIG_END }
};
// clang-format on

const device_t scsi_wdatxt_device = {
    .name          = "Western Digital WDATXT-FASST",
    .internal_name = "wdatxt",
    .flags         = DEVICE_ISA,
    .local         = 0,
    .init          = wdatxt_init,
    .close         = wdatxt_close,
    .reset         = wdatxt_reset,
    .available     = wdatxt_available,
    .speed_changed = NULL,
    .force_redraw  = NULL,
    .config        = wdatxt_config,
    .short_name    = "WDATXT-FASST"
};
