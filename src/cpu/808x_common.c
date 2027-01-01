/*
 * 86Box    A hypervisor and IBM PC system emulator that specializes in
 *          running old operating systems and software designed for IBM
 *          PC systems and compatibles from 1981 through fairly recent
 *          system designs based on the PCI bus.
 *
 *          This file is part of the 86Box distribution.
 *
 *          808x CPU emulation common BIU/prefetch hook dispatch.
 */
#include <stdint.h>
#include "cpu.h"

void
i808x_hook_prefetch_queue_cpu(x86_cpu_t *cpu,
                              void     (*pf_set_pos)(x86_cpu_t *cpu, int pos),
                              void     (*pf_set_ip)(x86_cpu_t *cpu, uint16_t ip),
                              void     (*pf_set_prefetching)(x86_cpu_t *cpu, int p),
                              int      (*pf_get_pos)(x86_cpu_t *cpu),
                              uint16_t (*pf_get_ip)(x86_cpu_t *cpu),
                              int      (*pf_get_prefetching)(x86_cpu_t *cpu),
                              int      (*pf_get_size)(x86_cpu_t *cpu),
                              void     (*c_wait)(x86_cpu_t *cpu, int c, int bus))
{
    cpu->_x808x.pf_set_pos         = pf_set_pos;
    cpu->_x808x.pf_set_ip          = pf_set_ip;
    cpu->_x808x.pf_set_prefetching = pf_set_prefetching;
    cpu->_x808x.pf_get_pos         = pf_get_pos;
    cpu->_x808x.pf_get_ip          = pf_get_ip;
    cpu->_x808x.pf_get_prefetching = pf_get_prefetching;
    cpu->_x808x.pf_get_size        = pf_get_size;
    cpu->_x808x.wait_cycs          = c_wait;
}

void
wait_cycs_cpu(x86_cpu_t *cpu, int c, int bus)
{
    if (cpu->_x808x.wait_cycs != NULL)
        cpu->_x808x.wait_cycs(cpu, c, bus);
}

void
prefetch_queue_set_pos(int pos)
{
    cpu_cur->_x808x.pf_set_pos(cpu_cur, pos);
}

void
prefetch_queue_set_ip(uint16_t ip)
{
    cpu_cur->_x808x.pf_set_ip(cpu_cur, ip);
}

void
prefetch_queue_set_prefetching(int p)
{
    cpu_cur->_x808x.pf_set_prefetching(cpu_cur, p);
}

int
prefetch_queue_get_pos(void)
{
    return cpu_cur->_x808x.pf_get_pos(cpu_cur);
}

uint16_t
prefetch_queue_get_ip(void)
{
    return cpu_cur->_x808x.pf_get_ip(cpu_cur);
}

int
prefetch_queue_get_prefetching(void)
{
    return cpu_cur->_x808x.pf_get_prefetching(cpu_cur);
}

int
prefetch_queue_get_size(void)
{
    return cpu_cur->_x808x.pf_get_size(cpu_cur);
}

void
wait_cycs(int c, int bus)
{
    wait_cycs_cpu(cpu_cur, c, bus);
}

static uint16_t mod1_zero = 0;

void
x86_init_mod1_tables(x86_cpu_t *cpu)
{
    cpu->_mod1add[0][0] = &cpu->_state.regs[3].w; /* BX */
    cpu->_mod1add[0][1] = &cpu->_state.regs[3].w; /* BX */
    cpu->_mod1add[0][2] = &cpu->_state.regs[5].w; /* BP */
    cpu->_mod1add[0][3] = &cpu->_state.regs[5].w; /* BP */
    cpu->_mod1add[0][4] = &cpu->_state.regs[6].w; /* SI */
    cpu->_mod1add[0][5] = &cpu->_state.regs[7].w; /* DI */
    cpu->_mod1add[0][6] = &cpu->_state.regs[5].w; /* BP */
    cpu->_mod1add[0][7] = &cpu->_state.regs[3].w; /* BX */

    cpu->_mod1add[1][0] = &cpu->_state.regs[6].w; /* SI */
    cpu->_mod1add[1][1] = &cpu->_state.regs[7].w; /* DI */
    cpu->_mod1add[1][2] = &cpu->_state.regs[6].w; /* SI */
    cpu->_mod1add[1][3] = &cpu->_state.regs[7].w; /* DI */
    cpu->_mod1add[1][4] = &mod1_zero;
    cpu->_mod1add[1][5] = &mod1_zero;
    cpu->_mod1add[1][6] = &mod1_zero;
    cpu->_mod1add[1][7] = &mod1_zero;

    cpu->_mod1seg[0] = &cpu->_state.seg_ds.base;
    cpu->_mod1seg[1] = &cpu->_state.seg_ds.base;
    cpu->_mod1seg[2] = &cpu->_state.seg_ss.base;
    cpu->_mod1seg[3] = &cpu->_state.seg_ss.base;
    cpu->_mod1seg[4] = &cpu->_state.seg_ds.base;
    cpu->_mod1seg[5] = &cpu->_state.seg_ds.base;
    cpu->_mod1seg[6] = &cpu->_state.seg_ss.base;
    cpu->_mod1seg[7] = &cpu->_state.seg_ds.base;
}
