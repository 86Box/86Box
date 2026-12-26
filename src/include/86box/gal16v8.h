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
 *          The fuse map is the JEDEC text passed through gal16v8_params_t.
 *          Pins are numbered as on the DIP20 package; pin 20 is VCC and
 *          pin 10 is GND.  Call gal16v8_set_pin()/gal16v8_set_pins() for
 *          the external levels and then gal16v8_eval().  Pin levels a
 *          GAL drives override the external level.  Registered outputs
 *          are clocked by gal16v8_clock_rise(); /Q is their logical pin
 *          level, so enabled registered pins are high at power-up and
 *          registered feedback stays valid while the pin is tri-stated.
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */
#ifndef EMU_GAL16V8_H
#define EMU_GAL16V8_H

#include <stdint.h>
#include <86box/device.h>

#ifdef __cplusplus
extern "C" {
#endif

enum {
    GAL16V8_SIMPLE     = 1,
    GAL16V8_COMPLEX    = 2,
    GAL16V8_REGISTERED = 3
};

typedef struct gal16v8_params {
    const char *jed;  /* NUL-terminated JEDEC fuse-map text (QF2194). */
    const char *name; /* Optional label for a board's instance. */
} gal16v8_params_t;

typedef struct gal16v8 gal16v8_t;

/* A device_t with flags = 0: a board adds it with device_add_params() and
   passes &gal16v8_params_t as the parameter.  It is not a bus device. */
extern const device_t gal16v8_device;

extern gal16v8_t *gal16v8_new(const gal16v8_params_t *params);
extern void gal16v8_free(gal16v8_t *dev);
extern void gal16v8_reset(gal16v8_t *dev);
extern void gal16v8_set_pin(gal16v8_t *dev, unsigned pin, int level);
extern void gal16v8_set_pins(gal16v8_t *dev, uint32_t levels);
extern void gal16v8_eval(gal16v8_t *dev);
extern int gal16v8_get_pin(const gal16v8_t *dev, unsigned pin);
extern int gal16v8_pin_driven(const gal16v8_t *dev, unsigned pin);
extern int gal16v8_mode(const gal16v8_t *dev);
extern void gal16v8_clock_rise(gal16v8_t *dev);

#ifdef __cplusplus
}
#endif

#endif /* EMU_GAL16V8_H */
