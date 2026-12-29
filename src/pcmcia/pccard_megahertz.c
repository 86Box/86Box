/*
 * 86Box       A hypervisor and IBM PC system emulator.
 *
 *             Megahertz XJ5560 and XJ1560 (U.S. Robotics; "XJ/CC5560" and
 *             "XJ/CC1560" to themselves), PC Card modems with an XJACK.
 *
 *             IBM sold the XJ5560 as its 56K PC Card Modem, with firmware of its
 *             own that differs in little but the name.
 *
 *             A single TMS320C5x is both the modem's controller and its signal
 *             processor, and runs its firmware from flash: the modem itself is
 *             in src/char/courier, with the Courier's telephone line and
 *             settings (char_courier.c). What the socket sees is a 16550 behind
 *             the PC Card configuration registers. In the card that is a part of
 *             the same gate array that the processor talks to; here the UART is
 *             86Box's, and the modem is at the other end of it.
 *
 *             A RESET or a power-off resets the UART, which drops DTR and so
 *             ends a call. The modem itself runs on, while a real one would
 *             start again.
 *
 * Authors:    Cryan209
 *
 *             Copyright 2026 Cryan209.
 */
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <86box/86box.h>
#include <86box/device.h>
#include <86box/timer.h>
#include <86box/char.h>
#include <86box/char_courier.h>
#include <86box/modem/modem_common.h>
#include <86box/modem/modem_sound.h>
#include <86box/pcmcia.h>
#include <86box/serial.h>

#define COR_SRESET 0x80
#define COR_INDEX  0x3f

#define CCSR_INTR  0x02

typedef struct {
    pccard_t    pccard;
    int         socket;
    serial_t   *uart;
    void       *modem;
    char_port_t port;
    uint8_t     cor;
    uint8_t     ccsr;
    int         ireq; /* the UART's interrupt output */
    uint32_t    cfg_base;
    int         cis_len;
    uint8_t     cis[256];
} megahertz_t;

/* The configurations of the CIS: a COM port's address on ten lines, or any on three. */
static int
megahertz_decodes(const megahertz_t *dev, uint16_t port)
{
    static const uint16_t com[4] = { 0x3f8, 0x2f8, 0x3e8, 0x2e8 };
    const int             index  = (dev->cor & COR_SRESET) ? 0 : (dev->cor & COR_INDEX);

    return (index == 5) || ((index >= 1) && (index <= 4) && ((port & 0x3f8) == com[index - 1]));
}

/* Without a configuration it is a memory card, whose IREQ pin is READY. */
static void
megahertz_irq_update(const megahertz_t *dev)
{
    pcmcia_card_irq(dev->socket, dev->ireq && !(dev->cor & COR_SRESET) && (dev->cor & COR_INDEX));
}

static void
megahertz_irq(int level, void *priv)
{
    megahertz_t *dev = (megahertz_t *) priv;

    dev->ireq = level;
    megahertz_irq_update(dev);
}

static uint8_t
megahertz_attr_read(uint32_t addr, void *priv)
{
    const megahertz_t *dev = (megahertz_t *) priv;

    if (addr == dev->cfg_base)
        return dev->cor;
    if (addr == (dev->cfg_base + 2))
        return dev->ccsr | (dev->ireq ? CCSR_INTR : 0);
    if (!(addr & 1) && ((addr >> 1) < (uint32_t) dev->cis_len))
        return dev->cis[addr >> 1];
    return 0xff;
}

/* Power-up, the RESET pin or SRESET. */
static void
megahertz_reset(void *priv)
{
    megahertz_t *dev = (megahertz_t *) priv;

    dev->cor = dev->ccsr = 0x00;
    serial_card_reset(dev->uart);
    dev->ireq = 0;
    megahertz_irq_update(dev);
}

static void
megahertz_attr_write(uint32_t addr, uint8_t val, void *priv)
{
    megahertz_t *dev = (megahertz_t *) priv;

    if (addr == dev->cfg_base) {
        if (val & COR_SRESET)
            megahertz_reset(dev);
        dev->cor = val;
        megahertz_irq_update(dev);
    } else if (addr == (dev->cfg_base + 2))
        dev->ccsr = val & ~CCSR_INTR;
}

static uint8_t
megahertz_io_read(uint16_t port, void *priv)
{
    const megahertz_t *dev = (megahertz_t *) priv;

    return megahertz_decodes(dev, port) ? serial_read(port, dev->uart) : 0xff;
}

static void
megahertz_io_write(uint16_t port, uint8_t val, void *priv)
{
    const megahertz_t *dev = (megahertz_t *) priv;

    if (megahertz_decodes(dev, port))
        serial_write(port, val, dev->uart);
}

static void *
megahertz_init(const device_t *info)
{
    megahertz_t *dev = (megahertz_t *) calloc(1, sizeof(megahertz_t));
    char         nvr_name[40];

    dev->socket = device_get_instance() - 1;
    snprintf(dev->port.name, sizeof(dev->port.name), "Socket %c", 'A' + dev->socket);
    snprintf(nvr_name, sizeof(nvr_name), "%s_%c.nvr", info->internal_name, 'a' + dev->socket);
    dev->modem = courier_card_open(info, &dev->port, nvr_name);
    if (dev->modem == NULL) {
        free(dev);
        return NULL;
    }

    dev->uart = serial_card_open(dev->socket, megahertz_irq, dev);
    serial_endpoint_attach_chardev(&dev->uart->ep, &dev->port);

    dev->cis_len = pccard_cis_megahertz(dev->cis, info->local, &dev->cfg_base);
    dev->pccard  = (pccard_t) {
        .name       = info->name,
        .attr_read  = megahertz_attr_read,
        .attr_write = megahertz_attr_write,
        .io_read    = megahertz_io_read,
        .io_write   = megahertz_io_write,
        .reset      = megahertz_reset,
        .priv       = dev
    };
    pcmcia_insert(dev->socket, &dev->pccard);

    return dev;
}

static void
megahertz_close(void *priv)
{
    megahertz_t *dev = (megahertz_t *) priv;

    pcmcia_insert(dev->socket, NULL);
    serial_card_close(dev->uart);
    courier_close(dev->modem);
    free(dev);
}

#define MEGAHERTZ_FIRMWARE(text, id, length)                                                  \
    { .name = text, .internal_name = id, .bios_type = BIOS_NORMAL, .files_no = 2,             \
      .size = length, .files = { "roms/modem/megahertz/" id ".bin", MEGAHERTZ_ROM_DSP, "" } }

// clang-format off
static const device_config_t xj5560_config[] = {
    { .name = "firmware", .description = "Firmware", .type = CONFIG_BIOS, .default_string = "tc206",
      .bios = { MEGAHERTZ_FIRMWARE("TC206, V.90 and x2", "tc206", 524288),
                MEGAHERTZ_FIRMWARE("TC204, V.90 and x2", "tc204", 524288),
                MEGAHERTZ_FIRMWARE("TC110, x2", "tc110", 524288),
                { .files_no = 0 } } },
    COURIER_CONFIG_LINE,
    COURIER_CONFIG_CABLE,
    COURIER_CONFIG_NUMBER("5550102"),
    COURIER_CONFIG_CALLS
};

/* TC 1.10.17a has a fault: it says that it takes x2 at -6 dBm, but lacks the tables
   for it. From a server that uses that level, such as the software modem, it receives
   x2 wrong, and so connects without error control. */
static const device_config_t ibm56k_config[] = {
    { .name = "firmware", .description = "Firmware", .type = CONFIG_BIOS, .default_string = "ibm204155",
      .bios = { MEGAHERTZ_FIRMWARE("2.04.155, V.90 and x2", "ibm204155", 524288),
                MEGAHERTZ_FIRMWARE("1.10.17a, x2", "ibm11017a", 524288),
                { .files_no = 0 } } },
    COURIER_CONFIG_LINE,
    COURIER_CONFIG_CABLE,
    COURIER_CONFIG_NUMBER("5550104"),
    COURIER_CONFIG_CALLS
};

static const device_config_t xj1560_config[] = {
    { .name = "firmware", .description = "Firmware", .type = CONFIG_BIOS, .default_string = "tb01r",
      .bios = { MEGAHERTZ_FIRMWARE("TB01R, x2", "tb01r", 262144),
                { .files_no = 0 } } },
    COURIER_CONFIG_LINE,
    COURIER_CONFIG_NUMBER("5550103"),
    COURIER_CONFIG_CALLS
};
// clang-format on

const device_t xj5560_device = {
    .name          = "Megahertz XJ5560 56K Modem",
    .internal_name = "xj5560",
    .flags         = DEVICE_ISA,
    .local         = 0,
    .init          = megahertz_init,
    .close         = megahertz_close,
    .reset         = NULL,
    .available     = NULL,
    .speed_changed = NULL,
    .force_redraw  = NULL,
    .config        = xj5560_config,
    .short_name    = "XJ5560"
};

const device_t xj1560_device = {
    .name          = "Megahertz XJ1560 56K Modem",
    .internal_name = "xj1560",
    .flags         = DEVICE_ISA,
    .local         = 1,
    .init          = megahertz_init,
    .close         = megahertz_close,
    .reset         = NULL,
    .available     = NULL,
    .speed_changed = NULL,
    .force_redraw  = NULL,
    .config        = xj1560_config,
    .short_name    = "XJ1560"
};

const device_t ibm56k_device = {
    .name          = "IBM 56K PC Card Modem",
    .internal_name = "ibm56k",
    .flags         = DEVICE_ISA,
    .local         = 2,
    .init          = megahertz_init,
    .close         = megahertz_close,
    .reset         = NULL,
    .available     = NULL,
    .speed_changed = NULL,
    .force_redraw  = NULL,
    .config        = ibm56k_config,
    .short_name    = "IBM 56K"
};
