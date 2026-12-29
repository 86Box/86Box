/*
 * 86Box    A hypervisor and IBM PC system emulator that specializes in
 *          running old operating systems and software designed for IBM
 *          PC systems and compatibles from 1981 through fairly recent
 *          system designs based on the PCI bus.
 *
 *          This file is part of the 86Box distribution.
 *
 *          Thin callback wrapper around floooh/chips z80.h.
 */
#ifndef SOUND_Z80_WRAP_H
#define SOUND_Z80_WRAP_H

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct z80_callbacks_t {
    uint8_t (*read_mem)(void *priv, uint16_t addr);
    void    (*write_mem)(void *priv, uint16_t addr, uint8_t val);
    uint8_t (*read_io)(void *priv, uint16_t port);
    void    (*write_io)(void *priv, uint16_t port, uint8_t val);
    uint8_t (*int_ack)(void *priv);
    void     *priv;
} z80_callbacks_t;

typedef struct z80_cpu_t z80_cpu_t;

extern z80_cpu_t *z80_cpu_create(const z80_callbacks_t *cb);
extern void       z80_cpu_destroy(z80_cpu_t *cpu);
extern void       z80_cpu_reset(z80_cpu_t *cpu);
extern int        z80_cpu_execute(z80_cpu_t *cpu, int cycles);
extern void       z80_cpu_set_irq(z80_cpu_t *cpu, int state);
extern void       z80_cpu_set_nmi(z80_cpu_t *cpu, int state);
extern uint16_t   z80_cpu_get_pc(const z80_cpu_t *cpu);

#ifdef __cplusplus
}
#endif

#endif /* SOUND_Z80_WRAP_H */
