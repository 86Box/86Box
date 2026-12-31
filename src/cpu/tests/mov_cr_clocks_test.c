/*
 * 86Box    A hypervisor and IBM PC system emulator that specializes in
 *          running old operating systems and software designed for IBM
 *          PC systems and compatibles from 1981 through fairly recent
 *          system designs based on the PCI bus.
 *
 *          This file is part of the 86Box distribution.
 *
 *          What MOV to a control register charges.
 *
 *          MOV to CR0 and CR3 cost timing_mov_cr0, timing_mov_cr3 or, with
 *          paging on, timing_mov_cr3_paging on top of what every MOV to a
 *          control register costs, and MOV to CR2 nothing. The interpreter's
 *          ops run here with a price of its own for each. dynarec_mov_cr0()
 *          and dynarec_mov_cr3(), the recompiler's, are outside this test,
 *          and so are the prices cpu_set() gives a processor.
 *
 *          Runs headless. No VM, no hardware.
 */
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <wchar.h>

#include <86box/86box.h>
#include "cpu.h"
#include "x86.h"
#include "x86_ops.h"
#include "x86seg_common.h"
#include "x86seg.h"
#include <86box/mem.h>
#include <86box/plat_unused.h>
#include <86box/plat_fallthrough.h>

#define OWN_CLOCKS 10 /* every MOV to a control register */
#define PG         0x80000000u

#define fetch_ea_16(rmdat) (cpu_state.rm_data.rm_mod_reg_data = 0, cpu_rm = (rmdat) & 7, cpu_reg = ((rmdat) >> 3) & 7)
#define fetch_ea_32(rmdat) fetch_ea_16(rmdat)
#define PREFETCH_RUN(instr_cycles, bytes, modrm, reads, read_ls, writes, write_ls, ea32)
#define CLOCK_CYCLES(c)        cycles -= (c)
#define CLOCK_CYCLES_ALWAYS(c) cycles -= (c)
#define CPU_BLOCK_END()
#define cpu_cr0_write_value(v) (v)
#define cpu_cr0_invalid(v)     0

/* What the ops reach outside the header */
int          timing_mov_cr0        = 100;
int          timing_mov_cr3        = 200;
int          timing_mov_cr3_paging = 400;
cpu_state_t  cpu_state;
cpu_events_t cpu_events;
uint32_t     cr2;
uint32_t     cr3;
uint32_t     cr4;
uint32_t     dr[8];
uint64_t     cpu_CR4_mask;
uint64_t     cpu_CR4_ignore;
uint16_t     cpu_cur_status;
int          cpu_16bitbus;
int          cpu_cache_int_enabled;
int          cpu_debug_regs_486;
int          cpu_use_dynarec;
int          hascache;
int          mem_held_num;
int          is386    = 1;
int          is486    = 1;
int          is586    = 1;
int          is_p6    = 0;
int          isibm486 = 0;

static int faults;

int      cpu_has_feature(UNUSED(int feature)) { return 1; }
uint32_t cpu_tr_read(UNUSED(int reg)) { return 0; }
void     cpu_tr_write(UNUSED(int reg), UNUSED(uint32_t val)) { }
void     cpu_car_update(void) { }
void     cpu_dr7_update(void) { }
void     cpu_update_waitstates(void) { }
void     flushmmucache(void) { }
void     flushmmucache_nopc(void) { }
void     flushmmucache_write(void) { }
void     mem_held_promote(void) { }
int      pae_check_load(UNUSED(uint32_t cr3_val)) { return 0; }
void     x86gen(void) { faults++; }
void     x86gpf(UNUSED(char *s), UNUSED(uint16_t error)) { faults++; }
void     x86illegal(void) { faults++; }

/* Most of its ops are not used here */
#pragma GCC diagnostic ignored "-Wunused-function"
#include "x86_ops_mov_ctrl.h"

typedef struct {
    const char *name;
    int         reg;
    uint32_t    cr0_before;
    uint32_t    value;
    int         price;
} case_t;

static const case_t cases[] = {
    { "MOV CR0, paging off",   0, 0x11,      0x11,      100 },
    { "MOV CR0, paging on",    0, PG | 0x11, PG | 0x11, 100 },
    { "MOV CR0, sets paging",  0, 0x11,      PG | 0x11, 100 },
    { "MOV CR2, paging on",    2, PG | 0x11, 0x1000,    0   },
    { "MOV CR3, paging off",   3, 0x11,      0x1000,    200 },
    { "MOV CR3, paging on",    3, PG | 0x11, 0x1000,    400 }
};

int
main(void)
{
    int failures = 0;

    for (size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); i++) {
        for (int a32 = 0; a32 < 2; a32++) {
            const case_t  *c     = &cases[i];
            const uint32_t modrm = 0xc0 | (c->reg << 3) | 1; /* from ECX */
            int            got;

            memset(&cpu_state, 0, sizeof(cpu_state));
            faults = 0;
            cr0    = c->cr0_before;
            ECX    = c->value;
            if (a32)
                opMOV_CRx_r_a32(modrm);
            else
                opMOV_CRx_r_a16(modrm);
            got = -cycles - OWN_CLOCKS;
            if ((got != c->price) || faults) {
                printf("FAIL: %s, a%i: %i clocks more than its own, want %i, %i faults\n",
                       c->name, a32 ? 32 : 16, got, c->price, faults);
                failures++;
            }
        }
    }

    printf("%i failures\n", failures);
    return failures != 0;
}
