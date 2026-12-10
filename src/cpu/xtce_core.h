/*
 * 86Box    A hypervisor and IBM PC system emulator that specializes in
 *          running old operating systems and software designed for IBM
 *          PC systems and compatibles from 1981 through fairly recent
 *          system designs based on the PCI bus.
 *
 *          This file is part of the 86Box distribution.
 *
 *          C interface between the 86Box glue (xtce_86box.c) and the
 *          XTCE-Blue cycle-accurate 8088/8086/V20/V30 cores (xtce_core.cpp).
 *
 * Authors: Copilot, for the 86Box project.
 *
 *          Copyright 2026 The 86Box contributors.
 */
#ifndef EMU_XTCE_CORE_H
#define EMU_XTCE_CORE_H

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

enum {
    XTCE_MODEL_8088 = 0,
    XTCE_MODEL_8086 = 1,
    XTCE_MODEL_V20  = 2,
    XTCE_MODEL_V30  = 3
};

/* Value returned by xtce_core_run_instruction() when the core faulted. */
#define XTCE_RUN_FATAL  (-2)
/* ... and when the clock budget ran out before an instruction retired. */
#define XTCE_RUN_BUDGET (-1)

typedef struct xtce_regs_t {
    uint16_t r[8];   /* AX, CX, DX, BX, SP, BP, SI, DI */
    uint16_t seg[4]; /* ES, CS, SS, DS */
    uint16_t ip;
    uint16_t flags;
} xtce_regs_t;

/* Implemented by xtce_core.cpp. */
extern void xtce_core_create(int model);
extern void xtce_core_reset(void);
extern void xtce_core_clock(void);
extern int  xtce_core_run_instruction(void);
extern int  xtce_core_halted(void);
extern void xtce_core_get_regs(xtce_regs_t *regs);
extern void xtce_core_load_regs(const xtce_regs_t *regs);
extern void xtce_core_set_nmi(int level);
extern int  xtce_core_nmi_pending(void);
extern int  xtce_core_nmi_sampling(void);
extern uint64_t xtce_core_cycle_count(void);
extern uint64_t xtce_core_instruction_count(void);
extern int  xtce_core_in_vector_fetch(void);
extern int  xtce_core_queue_peek(uint8_t *buf, int max);
extern int  xtce_core_native_mode(void);

/* Implemented by xtce_86box.c, called from the cores. */
extern int      xtce_glue_budget(void);
extern void     xtce_glue_esc(uint8_t opcode, uint8_t modrm, uint16_t ea, uint32_t seg_base);
extern void     xtce_bus_start_access(uint32_t address, int status, unsigned width);
extern int      xtce_bus_ready(void);
extern void     xtce_bus_drive_write(uint16_t value);
extern uint16_t xtce_bus_read(void);
extern void     xtce_bus_write(uint16_t value);
extern void     xtce_bus_tick(void);
extern int      xtce_bus_interrupt_pending(void);
extern void     xtce_bus_set_lock(int lock);
extern void     xtce_bus_set_passive_or_halt(int passive);
extern uint8_t  xtce_bus_acknowledge(void);

#ifdef __cplusplus
}
#endif

#endif /* EMU_XTCE_CORE_H */
