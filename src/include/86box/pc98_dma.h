/*
 * 86Box    A hypervisor and IBM PC system emulator that specializes in
 *          running old operating systems and software designed for IBM
 *          PC systems and compatibles from 1981 through fairly recent
 *          system designs based on the PCI bus.
 *
 *          This file is part of the 86Box distribution.
 *
 *          NEC PC-98 DMA timing, for expansion cards.
 */
#ifndef EMU_PC98_DMA_H
#define EMU_PC98_DMA_H

/* Time one byte takes on a DMA channel, in microseconds. */
extern double pc98_dma_byte_us(int channel);

#endif /*EMU_PC98_DMA_H*/
