/*
 * 86Box    A hypervisor and IBM PC system emulator that specializes in
 *          running old operating systems and software designed for IBM
 *          PC systems and compatibles from 1981 through fairly recent
 *          system designs based on the PCI bus.
 *
 *          This file is part of the 86Box distribution.
 *
 *          Definitions for the simulated ECC memory errors.
 *
 * Authors: Andreas Zdziarstek (https://github.com/gmcn42)
 *
 *          Copyright 2026 Andreas Zdziarstek.
 */
#ifndef EMU_ECC_H
#define EMU_ECC_H

/* Called with the address of each simulated correctable error, aligned to the
   64-bit word the chipset checks. */
typedef void (*ecc_report_t)(uint32_t addr, void *priv);

/* For chipsets with ECC: have the simulated errors at the configured rate
   reported to this function. */
extern void ecc_register(ecc_report_t report, void *priv);

/* The chipset checks ECC (active) or not. Errors are only simulated while it
   does; the first one comes a full interval after it starts, so that a BIOS
   that switches ECC on briefly to see whether the DIMMs have ECC finds none. */
extern void ecc_set_active(int active);

#endif /*EMU_ECC_H*/
