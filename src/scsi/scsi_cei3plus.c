/*
 * 86Box    A hypervisor and IBM PC system emulator that specializes in
 *          running old operating systems and software designed for IBM
 *          PC systems and compatibles from 1981 through fairly recent
 *          system designs based on the PCI bus.
 *
 *          This file is part of the 86Box distribution.
 *
 *          Emulation of the CE-Infosys (CEI) 3Plus ISA SCSI adapter, a
 *          16-bit card that also works in an 8-bit slot: a WD33C93A that transfers to and from 64 KB of memory on the
 *          card, which the host reaches through a data port.
 *
 *          Based on Vortex286's tracing of a real board and its BIOS.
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
#include <86box/io.h>
#include <86box/machine.h>
#include <86box/mem.h>
#include <86box/pic.h>
#include <86box/plat_fallthrough.h>
#include <86box/plat_unused.h>
#include <86box/rom.h>
#include <86box/scsi.h>
#include <86box/scsi_device.h>
#include <86box/scsi_wd33c93.h>
#include <86box/scsi_cei3plus.h>
#include <86box/timer.h>

#define CEI3PLUS_ROM "roms/scsi/infosys/3plus_scsi_v3.11.bin"

#define CEI3PLUS_RAM_SIZE 0x10000

/* Command register, written at base + 4. */
#define CMD_IRQ_ENABLE 0x0002
#define CMD_ODD        0x0004 /* with CMD_ALIGN: start at the high byte */
#define CMD_ALIGN      0x0008
#define CMD_TRANSFER   0x0010 /* the chip has the bus; the host cannot reach it */
#define CMD_CHIP_RESET 0x0100

/* Bits 4 and 7 read as 1, 5 and 6 as 0. Nothing drives the others. */
#define SWITCHES_FIXED 0xff9c

/* 1.5 MB/s, an assumed rate: this board has not been measured. */
#define DMA_TICK_US    20.0
#define DMA_TICK_BYTES 30

typedef struct cei3plus_t {
    wd33c93_t wd;
    rom_t     bios_rom;

    uint16_t base;
    uint16_t command;
    uint16_t pointer; /* word address */
    uint8_t  odd;     /* the next byte is the high one of the word */
    uint8_t  slot16;
    uint8_t  irq;
    uint8_t  irq_switches;
    uint8_t  irq_pending;
    uint8_t  irq_line;
    uint8_t  dma_credit;

    uint8_t ram[CEI3PLUS_RAM_SIZE];

    pc_timer_t dma_timer;
} cei3plus_t;

#ifdef ENABLE_CEI3PLUS_LOG
int cei3plus_do_log = ENABLE_CEI3PLUS_LOG;

static void
cei3plus_log(const char *fmt, ...)
{
    va_list ap;

    if (cei3plus_do_log) {
        va_start(ap, fmt);
        pclog_ex(fmt, ap);
        va_end(ap);
    }
}
#else
#    define cei3plus_log(fmt, ...)
#endif

static void
cei3plus_update_irq(cei3plus_t *dev)
{
    const uint8_t line = dev->irq_pending && (dev->command & CMD_IRQ_ENABLE);

    /* IRQ 10, 11 and 15 are on the connector an 8-bit slot lacks. */
    if ((line == dev->irq_line) || (!dev->slot16 && (dev->irq > 7)))
        return;

    dev->irq_line = line;
    if (line)
        picint(1 << dev->irq);
    else
        picintc(1 << dev->irq);
}

static void
cei3plus_irq(void *priv, int state)
{
    cei3plus_t *dev = (cei3plus_t *) priv;

    dev->irq_pending = !!state;
    cei3plus_update_irq(dev);
}

/* The byte at the memory pointer, which then moves on. */
static uint8_t *
cei3plus_next_byte(cei3plus_t *dev)
{
    uint8_t *byte = &dev->ram[((dev->pointer << 1) | dev->odd) & (CEI3PLUS_RAM_SIZE - 1)];

    if (dev->odd)
        dev->pointer++;
    dev->odd ^= 1;

    return byte;
}

/* The chip code moves as much as the board accepts in one go; the credit is
   what spreads a transfer over emulated time. */
static int
cei3plus_dma_ready(cei3plus_t *dev)
{
    if (!(dev->command & CMD_TRANSFER))
        return 0;

    if (!dev->dma_credit) {
        if (!timer_is_enabled(&dev->dma_timer))
            timer_on_auto(&dev->dma_timer, DMA_TICK_US);
        return 0;
    }

    dev->dma_credit--;
    return 1;
}

static int
cei3plus_dma_read(void *priv, uint8_t *val)
{
    cei3plus_t *dev = (cei3plus_t *) priv;

    if (!cei3plus_dma_ready(dev))
        return -1;

    *val = *cei3plus_next_byte(dev);
    return 0;
}

static int
cei3plus_dma_write(void *priv, uint8_t val)
{
    cei3plus_t *dev = (cei3plus_t *) priv;

    if (!cei3plus_dma_ready(dev))
        return -1;

    *cei3plus_next_byte(dev) = val;
    return 0;
}

static void
cei3plus_dma_callback(void *priv)
{
    cei3plus_t *dev = (cei3plus_t *) priv;

    dev->dma_credit = DMA_TICK_BYTES;
    wd33c93_service_dma(&dev->wd);
    dev->dma_credit = 0;

    if ((dev->command & CMD_TRANSFER) && (dev->wd.state == WD_STATE_TRANSFER) &&
        (dev->wd.tx_mode != WD_TX_PIO))
        timer_on_auto(&dev->dma_timer, DMA_TICK_US);
}

static void
cei3plus_bus_timer(UNUSED(void *priv), UNUSED(double period))
{
    /* Paced by dma_timer. */
}

static void
cei3plus_reset_targets(cei3plus_t *dev)
{
    for (int i = 0; i < SCSI_ID_MAX; i++)
        scsi_device_reset(&scsi_devices[dev->wd.bus][i]);

    scsi_bus_update(&dev->wd.scsibus, BUS_ARB);
    dev->wd.scsibus.bus_out = 0;
}

static void
cei3plus_command_write(cei3plus_t *dev, uint16_t val)
{
    const uint16_t rising  = val & ~dev->command;
    const uint16_t falling = dev->command & ~val;

    dev->command = val;

    if (val & CMD_ALIGN)
        dev->odd = !!(val & CMD_ODD);

    /* One line resets the chip and the SCSI bus. The chip raises its reset
       interrupt when the line is released. */
    if (rising & CMD_CHIP_RESET) {
        timer_stop(&dev->dma_timer);
        cei3plus_reset_targets(dev);
        dev->irq_pending = 0;
    }
    if (falling & CMD_CHIP_RESET)
        wd33c93_reset(&dev->wd);

    /* The host starts the chip first and opens the path to memory after. */
    if ((rising & CMD_TRANSFER) && !timer_is_enabled(&dev->dma_timer))
        timer_on_auto(&dev->dma_timer, DMA_TICK_US);

    cei3plus_update_irq(dev);
}

static uint8_t
cei3plus_read(uint16_t port, void *priv)
{
    cei3plus_t *dev = (cei3plus_t *) priv;
    uint8_t     ret = 0xff;

    switch (port & 7) {
        case 0:
        case 1:
            if (!(dev->command & (CMD_CHIP_RESET | CMD_TRANSFER)))
                ret = wd33c93_port_read(&dev->wd, port & 1);
            break;

        case 4:
            ret = (SWITCHES_FIXED | dev->irq_switches) & 0xff;
            break;

        case 6:
        case 7:
            ret = *cei3plus_next_byte(dev);
            break;

        default:
            break;
    }

    cei3plus_log("3Plus: inb  %04x = %02x\n", port, ret);
    return ret;
}

static uint16_t
cei3plus_readw(uint16_t port, void *priv)
{
    cei3plus_t *dev = (cei3plus_t *) priv;
    uint16_t    ret;

    switch (port & 7) {
        case 4:
            ret = SWITCHES_FIXED | dev->irq_switches;
            cei3plus_log("3Plus: inw  %04x = %04x\n", port, ret);
            break;

        case 6:
            ret = dev->ram[(dev->pointer << 1) & (CEI3PLUS_RAM_SIZE - 1)] |
                  (dev->ram[((dev->pointer << 1) | 1) & (CEI3PLUS_RAM_SIZE - 1)] << 8);
            dev->pointer++;
            break;

        default:
            ret = cei3plus_read(port, priv);
            ret |= cei3plus_read(port + 1, priv) << 8;
            break;
    }

    return ret;
}

static void
cei3plus_write(uint16_t port, uint8_t val, void *priv)
{
    cei3plus_t *dev = (cei3plus_t *) priv;

    cei3plus_log("3Plus: outb %04x = %02x\n", port, val);

    switch (port & 7) {
        case 0:
        case 1:
            if (!(dev->command & (CMD_CHIP_RESET | CMD_TRANSFER)))
                wd33c93_port_write(&dev->wd, port & 1, val);
            break;

        case 2:
            dev->pointer = (dev->pointer & 0xff00) | val;
            break;

        case 3:
            dev->pointer = (dev->pointer & 0x00ff) | (val << 8);
            break;

        case 5:
            if (dev->slot16) {
                cei3plus_command_write(dev, (dev->command & 0x00ff) | (val << 8));
                break;
            }
            /* An 8-bit slot has no upper data lines, so the low half takes
               this byte too. The BIOS tells the slot width from it. */
            fallthrough;
        case 4:
            cei3plus_command_write(dev, (dev->command & 0xff00) | val);
            break;

        case 6:
        case 7:
            *cei3plus_next_byte(dev) = val;
            break;

        default:
            break;
    }
}

static void
cei3plus_writew(uint16_t port, uint16_t val, void *priv)
{
    cei3plus_t *dev = (cei3plus_t *) priv;

    switch (port & 7) {
        case 2:
            dev->pointer = val;
            cei3plus_log("3Plus: outw %04x = %04x\n", port, val);
            break;

        case 4:
            cei3plus_log("3Plus: outw %04x = %04x\n", port, val);
            cei3plus_command_write(dev, val);
            break;

        case 6:
            dev->ram[(dev->pointer << 1) & (CEI3PLUS_RAM_SIZE - 1)]       = val & 0xff;
            dev->ram[((dev->pointer << 1) | 1) & (CEI3PLUS_RAM_SIZE - 1)] = val >> 8;
            dev->pointer++;
            break;

        default:
            cei3plus_write(port, val & 0xff, priv);
            cei3plus_write(port + 1, val >> 8, priv);
            break;
    }
}

static void
cei3plus_reset(void *priv)
{
    cei3plus_t *dev = (cei3plus_t *) priv;

    timer_stop(&dev->dma_timer);
    dev->command    = 0;
    dev->odd        = 0;
    dev->dma_credit = 0;
    wd33c93_reset(&dev->wd);
    cei3plus_update_irq(dev);
}

static void *
cei3plus_init(UNUSED(const device_t *info))
{
    static const uint8_t irqs[4] = { 5, 10, 11, 15 };
    const uint8_t        bus     = scsi_get_bus();
    cei3plus_t          *dev;

    if (bus == 0xff)
        return NULL;

    dev = calloc(1, sizeof(cei3plus_t));

    dev->slot16       = !!machine_has_bus(machine, MACHINE_BUS_ISA16);
    dev->base         = device_get_config_hex16("base");
    dev->irq_switches = device_get_config_int("irq");
    dev->irq          = irqs[dev->irq_switches & 3];

    if (device_get_config_int("boot"))
        rom_init(&dev->bios_rom, CEI3PLUS_ROM, device_get_config_hex20("bios_addr"),
                 0x4000, 0x3fff, 0, MEM_MAPPING_EXTERNAL);

    dev->wd.bus         = bus;
    dev->wd.priv        = dev;
    dev->wd.iface       = WD_IFACE_INDIRECT;
    dev->wd.full_select = 1;
    dev->wd.irq_ena     = cei3plus_irq;
    dev->wd.dma_read    = cei3plus_dma_read;
    dev->wd.dma_write   = cei3plus_dma_write;

    dev->wd.scsibus.bus_device = bus;
    dev->wd.scsibus.priv       = dev;
    dev->wd.scsibus.timer      = cei3plus_bus_timer;
    dev->wd.scsibus.speed      = 0.2;
    dev->wd.scsibus.divider    = 1.0;
    dev->wd.scsibus.multi      = 1.0;
    scsi_bus_set_speed(bus, 5000000.0);

    timer_add(&dev->dma_timer, cei3plus_dma_callback, dev, 0);
    cei3plus_reset(dev);

    io_sethandler(dev->base, 0x0008,
                  cei3plus_read, dev->slot16 ? cei3plus_readw : NULL, NULL,
                  cei3plus_write, dev->slot16 ? cei3plus_writew : NULL, NULL, dev);

    return dev;
}

static void
cei3plus_close(void *priv)
{
    cei3plus_t *dev = (cei3plus_t *) priv;

    timer_disable(&dev->dma_timer);
    free(dev);
}

static int
cei3plus_available(void)
{
    return rom_present(CEI3PLUS_ROM);
}

// clang-format off
static const device_config_t cei3plus_config[] = {
    {
        .name           = "base",
        .description    = "Address",
        .type           = CONFIG_HEX16,
        .default_string = NULL,
        .default_int    = 0x320,
        .file_filter    = NULL,
        .spinner        = { 0 },
        .selection      = {
            { .description = "320H", .value = 0x320 },
            { .description = "330H", .value = 0x330 },
            { .description = "340H", .value = 0x340 },
            { .description = "350H", .value = 0x350 },
            { .description = ""                     }
        },
        .bios           = { { 0 } }
    },
    {
        .name           = "irq",
        .description    = "IRQ",
        .type           = CONFIG_SELECTION,
        .default_string = NULL,
        .default_int    = 0,
        .file_filter    = NULL,
        .spinner        = { 0 },
        .selection      = {
            { .description = "IRQ 5", .value = 0 },
            { .description = "IRQ 10", .value = 1 },
            { .description = "IRQ 11", .value = 2 },
            { .description = "IRQ 15", .value = 3 },
            { .description = ""                  }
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
            { .description = "E000H", .value = 0xe0000 },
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

const device_t scsi_cei3plus_device = {
    .name          = "CE-Infosys 3Plus SCSI",
    .internal_name = "cei3plus",
    .flags         = DEVICE_ISA,
    .local         = 0,
    .init          = cei3plus_init,
    .close         = cei3plus_close,
    .reset         = cei3plus_reset,
    .available     = cei3plus_available,
    .speed_changed = NULL,
    .force_redraw  = NULL,
    .config        = cei3plus_config,
    .short_name    = "CEI 3Plus"
};
