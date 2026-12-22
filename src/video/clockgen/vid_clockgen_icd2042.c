/*
 * 86Box    A hypervisor and IBM PC system emulator that specializes in
 *          running old operating systems and software designed for IBM
 *          PC systems and compatibles from 1981 through fairly recent
 *          system designs based on the PCI bus.
 *
 *          This file is part of the 86Box distribution.
 *
 *          ICD2042 clock generator emulation.
 *
 *          Used by the Compaq QVision 1024.
 *
 * Authors: TheCollector1995.
 *          BlueRain-debug.
 *
 *          Copyright 2025 TheCollector1995.
 *          Copyright 2026 BlueRain-debug.
 */
#include <stdint.h>
#include <stdlib.h>
#include <86box/device.h>

typedef struct icd2042_t {
    float freq[16];
} icd2042_t;

float
icd2042_getclock(int clock, void *priv)
{
    const icd2042_t *icd2042 = (icd2042_t *) priv;

    return icd2042->freq[clock & 15];
}

static void *
icd2042_init(const device_t *info)
{
    icd2042_t *icd2042 = (icd2042_t *) calloc(1, sizeof(icd2042_t));

    switch (info->local) {
        case 6:
            /* Nominal PCLK frequencies inferred from Compaq's display mode tables.
               ROM words absent from the available mode tables are unspecified. */
            icd2042->freq[0x00] = 25175000.0;
            icd2042->freq[0x01] = 28322000.0;
            icd2042->freq[0x02] = 41538000.0;
            icd2042->freq[0x03] = 50350000.0; /* mode 6Ah: 800x600 at 1048 x 667 dots, 72 Hz */
            icd2042->freq[0x04] =        0.0; /* unknown */
            icd2042->freq[0x05] =        0.0; /* unknown */
            icd2042->freq[0x06] =        0.0; /* unknown */
            icd2042->freq[0x07] =        0.0; /* unknown */
            icd2042->freq[0x08] = 63000000.0;
            icd2042->freq[0x09] = 72000000.0;
            icd2042->freq[0x0a] = 75000000.0;
            icd2042->freq[0x0b] = 25175000.0;
            icd2042->freq[0x0c] = 40000000.0;
            icd2042->freq[0x0d] = 20000000.0;
            icd2042->freq[0x0e] = 31334000.0;
            icd2042->freq[0x0f] =        0.0; /* unknown */
            break;

        default:
            break;
    }

    return icd2042;
}

static void
icd2042_close(void *priv)
{
    icd2042_t *icd2042 = (icd2042_t *) priv;

    if (icd2042)
        free(icd2042);
}

const device_t icd2042_6_device = {
    .name          = "ICD2042SC-6 Clock Generator",
    .internal_name = "icd2042_6",
    .flags         = 0,
    .local         = 6,
    .init          = icd2042_init,
    .close         = icd2042_close,
    .reset         = NULL,
    .available     = NULL,
    .speed_changed = NULL,
    .force_redraw  = NULL,
    .config        = NULL
};
