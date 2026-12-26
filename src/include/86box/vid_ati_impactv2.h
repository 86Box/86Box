/*
 * 86Box    A hypervisor and IBM PC system emulator that specializes in
 *          running old operating systems and software designed for IBM
 *          PC systems and compatibles from 1981 through fairly recent
 *          system designs based on the PCI bus.
 *
 *          This file is part of the 86Box distribution.
 *
 *          ATI ImpacTV2 TV encoder (MPP port register model).
 *
 * Authors: skiretic.
 *
 *          Copyright 2026 skiretic.
 */
#ifndef EMU_VID_ATI_IMPACTV2_H
#define EMU_VID_ATI_IMPACTV2_H

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* MPP port addresses the chip answers. */
#define IMPACTV2_PORT_INDEX_LO 0x08u /* register index, bits 7:0 */
#define IMPACTV2_PORT_INDEX_HI 0x09u /* register index, bits 15:8 */
#define IMPACTV2_PORT_ID       0x0bu /* chip ID, read-only */
#define IMPACTV2_PORT_DATA     0x18u /* 0x18-0x1b: bytes 0-3 of the register */

#define IMPACTV2_CHIP_ID 0x1bu

/* Register indexes with behavior beyond store and read back. 60h-62h and
   A0h are named by xf86-video-mach64 atiregs.h for the first ImpacTV; 41h
   takes its name from the same TV-out core in the Rage Theatre. */
#define IMPACTV2_SYNC_LOCK_CNTL   0x41u
#define IMPACTV2_HOST_READ_DATA   0x60u
#define IMPACTV2_HOST_WRITE_DATA  0x61u
#define IMPACTV2_HOST_RD_WT_CNTL  0x62u
#define IMPACTV2_TV_DAC_CNTL      0xa0u

#define IMPACTV2_HOST_RD_WT_ADDR   0x000001ffu /* timing FIFO word address */
#define IMPACTV2_HOST_RD_WT_RD     (1u << 12)
#define IMPACTV2_HOST_RD_WT_RD_ACK (1u << 13)
#define IMPACTV2_HOST_RD_WT_WT     (1u << 14)
#define IMPACTV2_HOST_RD_WT_WT_ACK (1u << 15)
#define IMPACTV2_TV_DAC_CNTL_CMPOUT (1u << 5)
#define IMPACTV2_SYNC_LOCK_BUSY     (1u << 20)

#define IMPACTV2_REGS      0x200u /* register indexes 0x000-0x1ff */
#define IMPACTV2_FIFO_SIZE 0x200u /* timing FIFO words */

typedef struct impactv2_t {
    uint16_t index;
    uint32_t regs[IMPACTV2_REGS];
    uint32_t fifo[IMPACTV2_FIFO_SIZE];
} impactv2_t;

impactv2_t *impactv2_init(void);
void        impactv2_close(impactv2_t *dev);

/* One MPP bus cycle at an 8-bit port address. */
uint8_t impactv2_mpp_read(void *priv, uint8_t port);
void    impactv2_mpp_write(void *priv, uint8_t port, uint8_t val);

#ifdef __cplusplus
}
#endif

#endif /*EMU_VID_ATI_IMPACTV2_H*/
