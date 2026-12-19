/*
 * 86Box    A hypervisor and IBM PC system emulator that specializes in
 *          running old operating systems and software designed for IBM
 *          PC systems and compatibles from 1981 through fairly recent
 *          system designs based on the PCI bus.
 *
 *          This file is part of the 86Box distribution.
 *
 *          Portable Intel 8031/8052 microcontroller core (adapted from MAME).
 *
 * License: BSD-3-Clause
 * Copyright holders (MAME): Steve Ellenoff, Manuel Abadia, Couriersud
 */
#ifndef SOUND_MCS51_H
#define SOUND_MCS51_H

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

enum {
    MCS51_INT0_LINE = 0, /* P3.2: External Interrupt 0 */
    MCS51_INT1_LINE = 1, /* P3.3: External Interrupt 1 */
    MCS51_T0_LINE   = 2, /* P3.4: Timer 0 External Input */
    MCS51_T1_LINE   = 3, /* P3.5: Timer 1 External Input */
    MCS51_T2_LINE   = 4, /* P1.0: Timer 2 External Input (8052) */
    MCS51_T2EX_LINE = 5  /* P1.1: Timer 2 Capture/Reload (8052) */
};

typedef struct mcs51_callbacks_t {
    uint8_t (*read_code)(void *priv, uint16_t addr);
    uint8_t (*read_xdata)(void *priv, uint16_t addr);
    void    (*write_xdata)(void *priv, uint16_t addr, uint8_t val);
    uint8_t (*read_port)(void *priv, int port);
    void    (*write_port)(void *priv, int port, uint8_t val);
    void    (*tick_cycle)(void *priv); /* Called once per machine cycle (12 osc clocks) */
    void    (*serial_tx)(void *priv, uint8_t data); /* UART sets TI after the data bits */
    void     *priv;
} mcs51_callbacks_t;

typedef struct mcs51_t mcs51_t;

extern mcs51_t *mcs51_create(const mcs51_callbacks_t *cb);
extern mcs51_t *mcs51_create_8052(const mcs51_callbacks_t *cb);
extern void     mcs51_destroy(mcs51_t *cpu);
extern void     mcs51_reset(mcs51_t *cpu);
extern void     mcs51_reset_keep_ram(mcs51_t *cpu);
extern int      mcs51_execute(mcs51_t *cpu, int cycles);
extern void     mcs51_set_irq_line(mcs51_t *cpu, int line, int state);

#ifdef __cplusplus
}
#endif

#endif /* SOUND_MCS51_H */
