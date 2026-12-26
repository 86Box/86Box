/*
 * 86Box    A hypervisor and IBM PC system emulator that specializes in
 *          running old operating systems and software designed for IBM
 *          PC systems and compatibles from 1981 through fairly recent
 *          system designs based on the PCI bus.
 *
 *          This file is part of the 86Box distribution.
 *
 *          Definitions for the Distributed DMA emulation.
 *
 * Authors: Miran Grca, <mgrca8@gmail.com>
 *
 *          Copyright 2020 Miran Grca.
 */
#ifndef DDMA_H
#define DDMA_H

#ifdef __cplusplus
extern "C" {
#endif

typedef struct ddma_channel_s {
    uint16_t io_base;
    uint8_t  channel;
    uint8_t  enable;
} ddma_channel_t;

typedef struct ddma_s {
    ddma_channel_t channels[8];
} ddma_t;

/* Global variables. */
extern const device_t ddma_device;

/* Functions. */
extern void ddma_update_io_mapping(ddma_t *dev, uint8_t ch, uint8_t base_l, uint8_t base_h, uint8_t enable);
/* a PCI device decoding a DDMA slave of its own at base (16 bytes)
   claims it, so the chipset's stand-in slave keeps off that range. */
extern void ddma_claim_slave(uint16_t base, int claim);
/* whether the chipset's DDMA master sends the given legacy channel to a
   slave at base: what a DDMA slave needs to receive its channel's
   transfers. */
extern int  ddma_channel_is_mapped(uint8_t ch, uint16_t base);

#ifdef __cplusplus
}
#endif

#endif /*DDMA_H*/
