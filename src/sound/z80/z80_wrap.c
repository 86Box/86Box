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
#include <stdlib.h>

#define CHIPS_IMPL
#include "z80.h"
#include "z80_wrap.h"

struct z80_cpu_t {
    z80_t           chip;
    uint64_t        pins;
    int             irq_line;
    int             nmi_line;
    z80_callbacks_t cb;
};

z80_cpu_t *
z80_cpu_create(const z80_callbacks_t *cb)
{
    z80_cpu_t *cpu = (z80_cpu_t *) calloc(1, sizeof(z80_cpu_t));
    if (cpu == NULL)
        return NULL;

    if (cb != NULL)
        cpu->cb = *cb;

    cpu->pins = z80_init(&cpu->chip);
    return cpu;
}

void
z80_cpu_destroy(z80_cpu_t *cpu)
{
    free(cpu);
}

void
z80_cpu_reset(z80_cpu_t *cpu)
{
    if (cpu == NULL)
        return;

    cpu->irq_line = 0;
    cpu->nmi_line = 0;
    cpu->pins     = z80_reset(&cpu->chip);
}

void
z80_cpu_set_irq(z80_cpu_t *cpu, int state)
{
    if (cpu == NULL)
        return;

    cpu->irq_line = state ? 1 : 0;
    if (cpu->irq_line)
        cpu->pins |= Z80_INT;
    else
        cpu->pins &= ~Z80_INT;
}

void
z80_cpu_set_nmi(z80_cpu_t *cpu, int state)
{
    if (cpu == NULL)
        return;

    cpu->nmi_line = state ? 1 : 0;
    if (cpu->nmi_line)
        cpu->pins |= Z80_NMI;
    else
        cpu->pins &= ~Z80_NMI;
}

uint16_t
z80_cpu_get_pc(const z80_cpu_t *cpu)
{
    return (cpu != NULL) ? cpu->chip.pc : 0;
}

int
z80_cpu_execute(z80_cpu_t *cpu, int cycles)
{
    uint64_t pins;
    int      i;

    if ((cpu == NULL) || (cycles <= 0))
        return 0;

    if ((cpu->pins & Z80_HALT) && !cpu->irq_line && !cpu->nmi_line)
        return cycles;

    pins = cpu->pins;
    for (i = 0; i < cycles; i++) {
        if (cpu->irq_line)
            pins |= Z80_INT;
        else
            pins &= ~Z80_INT;

        if (cpu->nmi_line)
            pins |= Z80_NMI;
        else
            pins &= ~Z80_NMI;

        pins = z80_tick(&cpu->chip, pins);

        if (pins & Z80_MREQ) {
            const uint16_t addr = Z80_GET_ADDR(pins);
            if (pins & Z80_RD) {
                const uint8_t data = cpu->cb.read_mem ? cpu->cb.read_mem(cpu->cb.priv, addr) : 0xff;
                Z80_SET_DATA(pins, data);
            } else if (pins & Z80_WR) {
                if (cpu->cb.write_mem)
                    cpu->cb.write_mem(cpu->cb.priv, addr, Z80_GET_DATA(pins));
            }
        } else if (pins & Z80_IORQ) {
            if (pins & Z80_M1) {
                const uint8_t vec = cpu->cb.int_ack ? cpu->cb.int_ack(cpu->cb.priv) : 0xff;
                Z80_SET_DATA(pins, vec);
            } else if (pins & Z80_RD) {
                const uint16_t port = Z80_GET_ADDR(pins);
                const uint8_t  data = cpu->cb.read_io ? cpu->cb.read_io(cpu->cb.priv, port) : 0xff;
                Z80_SET_DATA(pins, data);
            } else if (pins & Z80_WR) {
                const uint16_t port = Z80_GET_ADDR(pins);
                if (cpu->cb.write_io)
                    cpu->cb.write_io(cpu->cb.priv, port, Z80_GET_DATA(pins));
            }
        }

        if ((pins & Z80_HALT) && !cpu->irq_line && !cpu->nmi_line) {
            cpu->pins = pins;
            return cycles;
        }
    }

    cpu->pins = pins;
    return cycles;
}
