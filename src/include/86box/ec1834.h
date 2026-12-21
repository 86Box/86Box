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

#ifdef EMU_DEVICE_H
/* KR580IK57 (8257) DMA controller with the board's page registers. */
extern const device_t dma_i8257_ec1834_device;
#endif

#endif /*EMU_EC1834_H*/
