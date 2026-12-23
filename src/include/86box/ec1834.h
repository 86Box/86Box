/*
 * 86Box    A hypervisor and IBM PC system emulator that specializes in
 *          running old operating systems and software designed for IBM
 *          PC systems and compatibles from 1981 through fairly recent
 *          system designs based on the PCI bus.
 *
 *          This file is part of the 86Box distribution.
 *
 *          Shared definitions of the Robotron EC 1834.
 *
 * Authors: Falk Ahlendorf
 *
 *          Copyright 2026 Falk Ahlendorf.
 */
#ifndef EMU_EC1834_H
#define EMU_EC1834_H

#define EC1834_CPU_CLOCK 4915200 /* 14.7456 MHz crystal / 3 */

/* For an adapter that pulls /IOCHCK low on accesses to I/O ports it does not
   allow. Returns 0, and does nothing, if the machine is not an EC 1834; a size
   of 0 only asks that. */
extern int ec1834_iochck_range(uint16_t base, uint16_t size);

#ifdef EMU_DEVICE_H
/* KR580IK57 (8257) DMA controller with the board's page registers. */
extern const device_t dma_i8257_ec1834_device;
/* System board PPI: DIP switches, keyboard interface, NMI sources. */
extern const device_t kbc_ec1834_device;
/* K 7673 keyboard. kbc_ec1834_device emulates it, this only names it. */
extern const device_t keyboard_k7673_device;
/* Floppy adapter: 765 at 3F0h/3F1h, control 3F4h, motors 3F6h. local = 1 for
   the 8 MHz version of the controller. */
extern const device_t fdc_ec1834_device;
/* COL colour graphics adapter. */
extern const device_t ec1834_col_device;
#endif

#endif /*EMU_EC1834_H*/
