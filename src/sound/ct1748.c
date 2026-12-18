/* SPDX-License-Identifier: BSD-3-Clause
 * Creative CT1748 host memory interface, measured on a CT3990 / DSP 4.13.
 * See doc/hardware/ct1748.md for the measurements and unsupported functions.
 * This is a peripheral of the original 8052 firmware, not a host command parser.
 */
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include "ct1748.h"

struct ct1748_t {
    uint8_t  ram[2048];
    uint8_t  write_latch[4];
    uint16_t index;
    uint8_t  mode;
};

ct1748_t *
ct1748_create(void)
{
    return calloc(1, sizeof(ct1748_t));
}

void
ct1748_destroy(ct1748_t *csp)
{
    free(csp);
}

uint8_t
ct1748_read(ct1748_t *csp, uint8_t addr)
{
    if (addr == 0x82 && !(csp->mode & 8))
        return 0x10;
    if (addr == 0x83 && (csp->mode & 0x88) == 0x88) {
        const uint8_t data = csp->ram[csp->index];
        if ((csp->mode & 5) == 1)
            csp->index = (csp->index + 1) & 2047;
        return data;
    }
    /* Mailbox replies require execution of the separate signal processor.
       In particular, never synthesize AA/55 upload/initialization success. */
    return 0xff;
}

void
ct1748_write(ct1748_t *csp, uint8_t addr, uint8_t data)
{
    if (addr == 0x82) {
        csp->mode = data;
        if (data & 4)
            csp->index = 0;
    } else if (addr == 0x83 && (csp->mode & 0x8e) == 0x8a) {
        /* FA/FB write and advance. FC/F8/F9/FE/FF leave RAM unchanged. */
        csp->write_latch[csp->index & 3] = data;
        if ((csp->index & 3) == 3)
            memcpy(&csp->ram[csp->index & ~3], csp->write_latch, 4);
        csp->index = (csp->index + 1) & 2047;
    }
}
