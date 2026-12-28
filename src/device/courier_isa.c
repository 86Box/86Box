/*
 * 86Box    A hypervisor and IBM PC system emulator that specializes in
 *          running old operating systems and software designed for IBM
 *          PC systems and compatibles from 1981 through fairly recent
 *          system designs based on the PCI bus.
 *
 *          This file is part of the 86Box distribution.
 *
 *          Internal USRobotics Courier V.Everything, an ISA Plug and Play
 *          modem.
 *
 *          The card is a TI TL16PNP550A, a 16550 with Plug and Play logic,
 *          in front of the same modem as the external Courier (see
 *          char_courier.c). The IDs are those in the drivers'
 *          MDMIDSDL.INF. The resource data has not been read from a card's
 *          EEPROM: it offers the standard COM port assignments, as the
 *          Courier I-Modem's does.
 *
 * Authors: Cryan209
 *
 *          Copyright 2026 Cryan209.
 */
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <86box/86box.h>
#include <86box/device.h>
#include <86box/timer.h>
#include <86box/isapnp.h>
#include <86box/char.h>
#include <86box/char_courier.h>
#include <86box/modem/modem_common.h>
#include <86box/modem/modem_sound.h>
#include <86box/plat_unused.h>
#include <86box/serial.h>

/* The last slot of the port table is not one of the user's COM ports. The
   guest decides which COM port the card is. */
#define COURIER_SLOT (SERIAL_MAX - 1)

/* The two places in the resource data that hold the product ID. */
#define ROM_CARD_PRODUCT   2
#define ROM_DEVICE_PRODUCT 45

/* A dependent function: one I/O base with its choice of IRQs. */
#define COM_RESOURCE(priority, lo, hi, irqs)                    \
    0x31, priority, 0x47, 0x01, lo, hi, lo, hi, 0x08, 0x08, \
    0x23, irqs, 0x00, 0x01

static const uint8_t courier_isa_rom[] = {
    // clang-format off
    0x56, 0x72, 0x00, 0x00, 0x01, 0x00, 0x00, 0x00, 0x00, /* USRxxxx, serial number 1 */
    0x0a, 0x10, 0x10, /* PnP version 1.0, vendor version 1.0 */
    0x82, 0x1b, 0x00, 'U', 'S', 'R', 'o', 'b', 'o', 't', 'i', 'c', 's', ' ',
                      'C', 'o', 'u', 'r', 'i', 'e', 'r', ' ', 'I', 'N', 'T', ' ', 'P', 'n', 'P', ' ',
    0x15, 0x56, 0x72, 0x00, 0x00, 0x01, /* logical device USRxxxx */
    0x1c, 0x41, 0xd0, 0xc1, 0x07,       /* compatible with PNPC107 */
    COM_RESOURCE(0, 0xf8, 0x02, 0x08),
    COM_RESOURCE(1, 0xf8, 0x03, 0x10),
    COM_RESOURCE(1, 0xe8, 0x03, 0x10),
    COM_RESOURCE(1, 0xe8, 0x02, 0x08),
    COM_RESOURCE(2, 0xe8, 0x03, 0xa8),
    COM_RESOURCE(2, 0xe8, 0x02, 0xb0),
    0x38,
    0x79, 0x00
    // clang-format on
};

typedef struct {
    serial_t   *uart;
    void       *card;
    void       *modem;
    char_port_t port;
    uint8_t     rom[sizeof(courier_isa_rom)];
} courier_isa_t;

static void
courier_isa_config_changed(uint8_t ld, isapnp_device_config_t *config, void *priv)
{
    courier_isa_t *dev = (courier_isa_t *) priv;

    if (ld != 0)
        return;

    if (config->activate && (config->io[0].base != ISAPNP_IO_DISABLED))
        serial_setup(dev->uart, config->io[0].base,
                     (config->irq[0].irq != ISAPNP_IRQ_DISABLED) ? config->irq[0].irq : 0xff);
    else
        serial_setup(dev->uart, 0x0000, 0xff);
}

static void
courier_isa_reset(void *priv)
{
    courier_isa_t *dev = (courier_isa_t *) priv;

    isapnp_power_up_card(dev->card);
}

static void
courier_isa_close(void *priv)
{
    courier_isa_t *dev = (courier_isa_t *) priv;

    courier_close(dev->modem);
    com_ports[COURIER_SLOT].enabled   = 0;
    com_ports[COURIER_SLOT].hotunplug = CHAR_PORT_DETACHED;

    free(dev);
}

static void *
courier_isa_init(const device_t *info)
{
    /* Some machines have a UART of their own in this slot. */
    if (com_ports[COURIER_SLOT].serial != NULL) {
        pclog("Courier: this machine has no serial port left for the internal modem\n");
        return NULL;
    }

    courier_isa_t *dev = (courier_isa_t *) calloc(1, sizeof(courier_isa_t));
    const uint16_t id  = device_get_config_hex16("pnp_id");

    snprintf(dev->port.name, sizeof(dev->port.name), "ISA");
    dev->modem = courier_internal_open(info, &dev->port, COURIER_SLOT);

    com_ports[COURIER_SLOT].enabled = 1;
    serial_set_next_inst(COURIER_SLOT);
    dev->uart = (serial_t *) device_add_inst(&ns16550_device, COURIER_SLOT + 1);
    serial_setup(dev->uart, 0x0000, 0xff); /* not decoded until the guest assigns it */

    serial_endpoint_attach_chardev(&dev->uart->ep, &dev->port);
    /* Keeps the COM port table from replacing the modem with its own device. */
    com_ports[COURIER_SLOT].hotunplug = CHAR_PORT_NOHOTUNPLUG;

    memcpy(dev->rom, courier_isa_rom, sizeof(dev->rom));
    dev->rom[ROM_CARD_PRODUCT] = dev->rom[ROM_DEVICE_PRODUCT] = id >> 8;
    dev->rom[ROM_CARD_PRODUCT + 1] = dev->rom[ROM_DEVICE_PRODUCT + 1] = id & 0xff;
    dev->card = isapnp_add_card(dev->rom, sizeof(dev->rom), courier_isa_config_changed, NULL, NULL, NULL, dev);

    return dev;
}

// clang-format off
static const device_config_t courier_isa_config[] = {
    COURIER_FIRMWARE_CONFIG,
    {
        .name           = "pnp_id",
        .description    = "Plug and Play ID",
        .type           = CONFIG_HEX16,
        .default_string = NULL,
        .default_int    = 0x0101,
        .file_filter    = NULL,
        .spinner        = { 0 },
        .selection      = {
            { .description = "USR0101", .value = 0x0101 },
            { .description = "USR0009", .value = 0x0009 },
            { .description = "" }
        },
        .bios           = { { 0 } }
    },
    COURIER_CONFIG("5550100")
};
// clang-format on

const device_t courier_isa_device = {
    .name          = "USRobotics Courier V.Everything Internal",
    .internal_name = "courier_isa",
    .flags         = DEVICE_ISA,
    .local         = 0,
    .init          = courier_isa_init,
    .close         = courier_isa_close,
    .reset         = courier_isa_reset,
    .available     = NULL,
    .speed_changed = NULL,
    .force_redraw  = NULL,
    .config        = courier_isa_config
};
