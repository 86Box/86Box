/*
 * 86Box    A hypervisor and IBM PC system emulator that specializes in
 *          running old operating systems and software designed for IBM
 *          PC systems and compatibles from 1981 through fairly recent
 *          system designs based on the PCI bus.
 *
 *          This file is part of the 86Box distribution.
 *
 *          IBM serial board definitions.
 *
 * Authors: WNT50, <wnt2195@gmail.com>
 *
 *          Copyright 2026 WNT50.
 */
#include <stddef.h>
#include <stdint.h>
#include <86box/86box.h>
#include <86box/device.h>
#include <86box/char.h>
#include <86box/timer.h>
#include <86box/serial.h>

const device_t ibm_at_serial_16450_device = {
    .name          = "IBM PC/AT Serial/Parallel Adapter (NS16450)",
    .internal_name = "ibm_at_serial_16450",
    .flags         = DEVICE_ISA,
    .local         = SERIAL_16450,
    .init          = NULL,
    .close         = NULL,
    .reset         = NULL,
    .available     = NULL,
    .speed_changed = NULL,
    .force_redraw  = NULL,
    .config        = NULL
};

const device_t ibm_pc_serial_8250_device = {
    .name          = "IBM PC Asynchronous Communications Adapter (NS8250)",
    .internal_name = "ibm_pc_serial_8250",
    .flags         = DEVICE_ISA,
    .local         = SERIAL_8250,
    .init          = NULL,
    .close         = NULL,
    .reset         = NULL,
    .available     = NULL,
    .speed_changed = NULL,
    .force_redraw  = NULL,
    .config        = NULL
};
