/*
 * 86Box    A hypervisor and IBM PC system emulator that specializes in
 *          running old operating systems and software designed for IBM
 *          PC systems and compatibles from 1981 through fairly recent
 *          system designs based on the PCI bus.
 *
 *          This file is part of the 86Box distribution.
 *
 *          Generic Lattice GAL16V8 (DIP20) pin-level device.
 *
 *          Model: 2194 JEDEC fuses -> 64 product-term rows -> eight OLMCs.
 *          Complex, simple and registered modes follow the Lattice 1996
 *          GAL16V8 data book (non-Z part).  This is a logic-level model:
 *          no propagation delays, drive strengths or analogue pin faults.
 *
 *          SPDX-License-Identifier: GPL-2.0-or-later
 */
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <86box/device.h>
#include <86box/gal16v8.h>

#define GAL16V8_PINS      20
#define GAL16V8_FUSE_COUNT 2194
#define GAL16V8_ROWS      64

/* Product-term rows start at 8 * (19 - pin), pin 19 first. */
struct gal16v8 {
    uint8_t fuse[GAL16V8_FUSE_COUNT];
    uint8_t mode;
    uint8_t ext[GAL16V8_PINS + 1];
    uint8_t pin[GAL16V8_PINS + 1];
    /* Registered outputs (registered mode, AC1 = 0).  This is the /Q
       state, which is the logical pin level: Q is inverted at the pin.
       On power-up Q is cleared, hence /Q and enabled registered pins are
       high regardless of the XOR polarity fuse. */
    uint8_t q[GAL16V8_PINS + 1];
    uint8_t driven[GAL16V8_PINS + 1];
    char    name[64];
};

/* Column numbers are the even (true) members of the literal pairs; the
   odd column next to each is the complement.  -1 means the pin has no
   feedback column in that mode.  Index is pin - 1. */
static const int8_t gal16v8_col[4][GAL16V8_PINS] = {
    { 0 },
    /* Simple: output feedback enters via the adjacent pin; 15/16 have none. */
    { 2, 0, 4, 8, 12, 16, 20, 24, 28, -1, 30, 26, 22, 18, -1, -1, 14, 10, 6, -1 },
    /* Complex: pins 13-18 feedback; pin 1 and 11 take over the rows that
       would otherwise be pin 19 and 12 feedback. */
    { 2, 0, 4, 8, 12, 16, 20, 24, 28, -1, 30, -1, 26, 22, 18, 14, 10, 6, -1, -1 },
    /* Registered: pin 1 is clock and pin 11 is /OE; pin 19's feedback
       takes over column 2.  Combinational I/O (AC1 = 1) also uses these. */
    { -1, 0, 4, 8, 12, 16, 20, 24, 28, -1, -1, 30, 26, 22, 18, 14, 10, 6, 2, -1 }
};

/* Parse the small JEDEC text subset used by GAL programmers.  The default
   fuse state (*F0 / *F1) applies to every fuse not named by a *L field;
   *L fields are decimal, bit strings are MSB-first within a field. */
static int
gal16v8_parse_jed(gal16v8_t *dev, const char *text)
{
    const char *p;
    int         qf = -1;
    int         def = 0;

    for (p = text; (p = strchr(p, '*')) != NULL;) {
        p++;
        if ((p[0] == 'Q') && (p[1] == 'F'))
            qf = atoi(p + 2);
        else if ((p[0] == 'F') && ((p[1] == '0') || (p[1] == '1')))
            def = p[1] - '0';
    }

    if (qf != GAL16V8_FUSE_COUNT)
        return 0;

    memset(dev->fuse, def, sizeof(dev->fuse));

    for (p = text; (p = strchr(p, '*')) != NULL;) {
        p++;
        if (*p == 'L') {
            char *end = NULL;
            long  addr = strtol(p + 1, &end, 10);

            if (end == p + 1)
                return 0;
            p = end;
            while ((*p == ' ') || (*p == '\t'))
                p++;
            while ((*p == '0') || (*p == '1')) {
                if ((addr < 0) || (addr >= GAL16V8_FUSE_COUNT))
                    return 0;
                dev->fuse[addr++] = (uint8_t) (*p - '0');
                p++;
            }
        }
    }

    return 1;
}

/* Product term row: PTD = 1 enables it.  A fuse bit of 0 selects its
   literal; both true and complement selected is impossible (so a row
   left at the *F0 default is false).  No literal at all is TRUE. */
static int
gal16v8_term(const gal16v8_t *dev, unsigned row, const uint8_t *val)
{
    const int8_t *col = gal16v8_col[dev->mode];
    int           result = 1;

    if (row >= GAL16V8_ROWS)
        return 0;
    if (dev->fuse[2128 + row] == 0)
        return 0;

    for (unsigned pin = 1; pin <= 19; pin++) {
        int c = col[pin - 1];
        uint8_t t, n;

        if (c < 0)
            continue;
        t = dev->fuse[row * 32 + (unsigned) c];
        n = dev->fuse[row * 32 + (unsigned) c + 1];
        if ((t == 0) && (n == 0))
            return 0;
        if (t == 0)
            result &= val[pin];
        else if (n == 0)
            result &= (uint8_t) !val[pin];
        if (result == 0)
            return 0;
    }
    return result;
}

static int
gal16v8_or_rows(const gal16v8_t *dev, unsigned first, unsigned count, const uint8_t *val)
{
    for (unsigned row = first; row < first + count; row++) {
        if (gal16v8_term(dev, row, val))
            return 1;
    }
    return 0;
}

/* Settle the combinational network.  Combinational I/O and simple-mode
   outputs feed back through their pin levels, so iterate to a fixed point.
   Registered outputs instead feed back their internal /Q state: the output
   enable only tri-states the pin and never removes that feedback.
   Thirty-two passes is far more than the eight the reference GAL simulator
   needs; a restless network stops. */
static void
gal16v8_settle(gal16v8_t *dev)
{
    uint8_t prev[GAL16V8_PINS + 1];
    uint8_t val[GAL16V8_PINS + 1];

    for (int pass = 0; pass < 32; pass++) {
        memcpy(prev, dev->pin, sizeof(prev));

        for (unsigned pin = 1; pin <= 19; pin++) {
            if (pin < 12)
                val[pin] = dev->ext[pin];
            else if ((dev->mode == GAL16V8_REGISTERED) && (dev->fuse[2120 + (19 - pin)] == 0))
                val[pin] = dev->q[pin];
            else
                val[pin] = prev[pin];
        }
        val[0] = 0;
        val[10] = 0; /* GND */
        val[20] = 1; /* VCC */

        for (unsigned pin = 12; pin <= 19; pin++) {
            unsigned  idx  = 19 - pin;
            unsigned  base = idx * 8;
            int       ac1  = dev->fuse[2120 + idx];
            int       xr   = dev->fuse[2048 + idx];
            int       oe   = 0;
            int       logic = 0;
            int       is_registered = 0;

            switch (dev->mode) {
                case GAL16V8_SIMPLE:
                    if ((pin == 15) || (pin == 16) || (ac1 == 0)) {
                        oe    = 1;
                        logic = gal16v8_or_rows(dev, base, 8, val);
                    }
                    break;

                case GAL16V8_COMPLEX:
                    if (gal16v8_term(dev, base, val)) {
                        oe    = 1;
                        logic = gal16v8_or_rows(dev, base + 1, 7, val);
                    }
                    break;

                case GAL16V8_REGISTERED:
                    if (ac1 == 0) {
                        if (!val[11]) {
                            oe            = 1;
                            logic         = dev->q[pin];
                            is_registered = 1;
                        }
                    } else if (gal16v8_term(dev, base, val)) {
                        oe    = 1;
                        logic = gal16v8_or_rows(dev, base + 1, 7, val);
                    }
                    break;

                default:
                    break;
            }

            dev->driven[pin] = (uint8_t) oe;
            if (oe)
                dev->pin[pin] = (uint8_t) (is_registered ? logic : (logic ^ (xr ? 0 : 1)));
            else
                dev->pin[pin] = dev->ext[pin];
        }

        for (unsigned pin = 1; pin <= 11; pin++) {
            dev->pin[pin]    = dev->ext[pin];
            dev->driven[pin] = 0;
        }
        val[10] = dev->pin[10] = 0;
        dev->pin[20] = 1;
        dev->driven[20] = 0;

        if (memcmp(prev, dev->pin, sizeof(prev)) == 0)
            break;
    }
}

void
gal16v8_set_pin(gal16v8_t *dev, unsigned pin, int level)
{
    if (dev == NULL)
        return;
    if ((pin >= 1) && (pin <= 19))
        dev->ext[pin] = level ? 1 : 0;
}

void
gal16v8_set_pins(gal16v8_t *dev, uint32_t levels)
{
    if (dev == NULL)
        return;
    for (unsigned pin = 1; pin <= 19; pin++)
        dev->ext[pin] = (levels & (1U << (pin - 1))) ? 1 : 0;
}

void
gal16v8_eval(gal16v8_t *dev)
{
    if (dev != NULL)
        gal16v8_settle(dev);
}

int
gal16v8_get_pin(const gal16v8_t *dev, unsigned pin)
{
    if (dev == NULL)
        return 0;
    if (pin == 20)
        return 1;
    if ((pin >= 1) && (pin <= 19))
        return dev->pin[pin] ? 1 : 0;
    return 0;
}

int
gal16v8_pin_driven(const gal16v8_t *dev, unsigned pin)
{
    if ((dev == NULL) || (pin < 1) || (pin > 19))
        return 0;
    return dev->driven[pin] ? 1 : 0;
}

int
gal16v8_mode(const gal16v8_t *dev)
{
    return (dev != NULL) ? dev->mode : 0;
}

/* POS edge on pin 1 (registered mode).  All registered macrocells sample
   their D terms from the values present just before the edge and update
   together.  The XOR polarity is applied before the register input, so the
   stored /Q state (the logical pin level) is the sum XOR'd with active-low.
   Registered feedback uses that internal state, not the (possibly tri-stated)
   external pin level. */
void
gal16v8_clock_rise(gal16v8_t *dev)
{
    uint8_t val[GAL16V8_PINS + 1];

    if ((dev == NULL) || (dev->mode != GAL16V8_REGISTERED))
        return;

    gal16v8_settle(dev);

    for (unsigned pin = 1; pin <= 19; pin++) {
        if (pin < 12)
            val[pin] = dev->ext[pin];
        else if (dev->fuse[2120 + (19 - pin)] == 0)
            val[pin] = dev->q[pin];
        else
            val[pin] = dev->pin[pin];
    }
    val[0]  = 0;
    val[10] = 0;
    val[20] = 1;

    for (unsigned pin = 12; pin <= 19; pin++) {
        unsigned idx = 19 - pin;
        int      ac1 = dev->fuse[2120 + idx];
        int      xr  = dev->fuse[2048 + idx];
        if (ac1 == 0)
            dev->q[pin] = (uint8_t) (gal16v8_or_rows(dev, idx * 8, 8, val) ^ (xr ? 0 : 1));
    }

    gal16v8_settle(dev);
}

void
gal16v8_reset(gal16v8_t *dev)
{
    if (dev == NULL)
        return;

    /* Power-up clears the register (Q = 0); the pin inverter makes /Q, and
       therefore every enabled registered output pin, high regardless of
       the polarity fuses. */
    for (unsigned pin = 1; pin <= 19; pin++) {
        dev->q[pin]    = 1;
        dev->pin[pin] = dev->ext[pin];
    }
    dev->pin[10] = 0;
    dev->pin[20] = 1;
    memset(dev->driven, 0, sizeof(dev->driven));
    gal16v8_settle(dev);
}

void
gal16v8_free(gal16v8_t *dev)
{
    free(dev);
}

gal16v8_t *
gal16v8_new(const gal16v8_params_t *params)
{
    gal16v8_t *dev;
    int        syn, ac0;

    if ((params == NULL) || (params->jed == NULL))
        return NULL;

    dev = calloc(1, sizeof(*dev));
    if (dev == NULL)
        return NULL;

    if (params->name != NULL)
        snprintf(dev->name, sizeof(dev->name), "%s", params->name);

    if (!gal16v8_parse_jed(dev, params->jed)) {
        free(dev);
        return NULL;
    }

    syn = dev->fuse[2192];
    ac0 = dev->fuse[2193];
    if ((syn == 1) && (ac0 == 0))
        dev->mode = GAL16V8_SIMPLE;
    else if ((syn == 1) && (ac0 == 1))
        dev->mode = GAL16V8_COMPLEX;
    else if ((syn == 0) && (ac0 == 1))
        dev->mode = GAL16V8_REGISTERED;
    else {
        free(dev);
        return NULL;
    }

    /* An unconnected pin is pulled high on the board (TTL input). */
    for (unsigned pin = 0; pin <= GAL16V8_PINS; pin++)
        dev->ext[pin] = 1;
    dev->ext[10] = 0;
    dev->ext[20] = 1;

    gal16v8_reset(dev);
    return dev;
}

static void *
gal16v8_init(const device_t *info)
{
    return gal16v8_new((const gal16v8_params_t *) (uintptr_t) info->local);
}

static void
gal16v8_close(void *priv)
{
    gal16v8_free((gal16v8_t *) priv);
}

static void
gal16v8_device_reset(void *priv)
{
    gal16v8_reset((gal16v8_t *) priv);
}

const device_t gal16v8_device = {
    .name          = "Lattice GAL16V8",
    .internal_name = "gal16v8",
    .flags         = 0,
    .local         = 0,
    .init          = gal16v8_init,
    .close         = gal16v8_close,
    .reset         = gal16v8_device_reset,
    .available     = NULL,
    .speed_changed = NULL,
    .force_redraw  = NULL,
    .config        = NULL,
    .short_name    = "GAL16V8"
};
