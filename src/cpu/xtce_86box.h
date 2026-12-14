/*
 * 86Box    A hypervisor and IBM PC system emulator that specializes in
 *          running old operating systems and software designed for IBM
 *          PC systems and compatibles from 1981 through fairly recent
 *          system designs based on the PCI bus.
 *
 *          This file is part of the 86Box distribution.
 *
 *          Glue between 86Box and the XTCE-Blue 8088/8086/V20/V30 cores.
 *
 * Authors: Copilot, for the 86Box project.
 *
 *          Copyright 2026 The 86Box contributors.
 */
#ifndef EMU_XTCE_86BOX_H
#define EMU_XTCE_86BOX_H

#include <stdbool.h>
#include <stdint.h>

/* Whether the 8088, 8086, V20 or V30 is currently run by the XTCE cores. */
extern bool xtce_active(void);
extern void xtce_reset(int hard);
extern void execxtce(int32_t cycs);

/* External cycle deductions, as sub_cycles(). */
extern void xtce_sub_cycles(int c);

/* DMA channel 0 (DRAM refresh) bus cycle. */
extern void xtce_refresh(void);
extern bool xtce_dma_try_request_ex(unsigned wait_clocks, void (*ack_callback)(void *opaque), void *opaque);
extern bool xtce_dma_cancel_request_ex(void (*ack_callback)(void *opaque), void *opaque);

/* Debugger hooks. */
extern uint16_t xtce_ip(void);
extern void     xtce_flush_prefetch(void);
extern int      xtce_queue_peek(uint8_t *buf, int max);
extern void     xtce_set_ip(uint16_t new_ip);
extern int      xtce_i8080_state(uint16_t *pc, uint16_t *sp, uint8_t *r, uint8_t *flags);

#endif /* EMU_XTCE_86BOX_H */
