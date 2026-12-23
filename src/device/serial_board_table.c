/*
 * 86Box    A hypervisor and IBM PC system emulator that specializes in
 *          running old operating systems and software designed for IBM
 *          PC systems and compatibles from 1981 through fairly recent
 *          system designs based on the PCI bus.
 *
 *          This file is part of the 86Box distribution.
 *
 *          Standalone serial board list.
 *
 * Authors: WNT50, <wnt2195@gmail.com>
 *
 *          Copyright 2026 WNT50.
 */
#include <stddef.h>
#include <stdint.h>
#include <string.h>
#include <86box/86box.h>
#include <86box/device.h>
#include <86box/char.h>
#include <86box/timer.h>
#include <86box/serial.h>

/* The board list on the Ports settings page; entry 0 is none. */
static const struct {
    const device_t *dev;
} serial_board_devices[] = {
    // clang-format off
    { &device_none                },
    { &ibm_at_serial_16450_device },
    { &ibm_pc_serial_8250_device  },
    { &isa_serial_16550_device    },
    { &pc9861k_device             },
    { &robotron_ask_device        },
    { NULL                        }
    // clang-format on
};

int
serial_board_get_ndev(void)
{
    return (int) (sizeof(serial_board_devices) / sizeof(serial_board_devices[0])) - 1;
}

const device_t *
serial_board_get_device(int board)
{
    return serial_board_devices[board].dev;
}

const char *
serial_board_get_internal_name(int board)
{
    return device_get_internal_name(serial_board_devices[board].dev);
}

int
serial_board_get_from_internal_name(const char *s)
{
    for (int c = 0; serial_board_devices[c].dev != NULL; c++) {
        if (!strcmp(serial_board_devices[c].dev->internal_name, s))
            return c;
    }

    return 0;
}

const device_t *
serial_board_get_uart(int board)
{
    const device_t *dev;

    if ((board <= 0) || (board >= serial_board_get_ndev()))
        return NULL;

    dev = serial_board_devices[board].dev;
    /* These boards carry their own chips. */
    if ((dev == &pc9861k_device) || (dev == &robotron_ask_device))
        return NULL;

    switch (dev->local) {
        case SERIAL_8250:
            return &ns8250_device;
        case SERIAL_16450:
            return &ns16450_device;
        case SERIAL_16550:
            return &ns16550_device;
        default:
            return NULL;
    }
}
