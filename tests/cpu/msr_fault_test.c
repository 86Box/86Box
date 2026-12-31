// SPDX-License-Identifier: GPL-2.0-or-later
/* RDMSR and WRMSR of a register that is refused: the op must answer nonzero,
   or a recompiled block runs on behind it before the #GP is taken. */
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <wchar.h>
#include <86box/86box.h>
#include "cpu.h"
#include <86box/timer.h>
#include "x86.h"
#include "x86_ops.h"
#include "x86seg_common.h"
#include "x86seg.h"
#include "x86_flags.h"
#include <86box/io.h>
#include <86box/mem.h>
#include <86box/nmi.h>
#include <86box/pic.h>
#include <86box/plat_unused.h>
#include <86box/plat_fallthrough.h>

#define CPU_BLOCK_END()
#include "386_common.h"
#define fetch_ea_16(rmdat)
#define fetch_ea_32(rmdat)
#define PREFETCH_RUN(instr_cycles, bytes, modrm, reads, read_ls, writes, write_ls, ea32)
#define PREFETCH_PREFIX()
#define PREFETCH_FLUSH()
#define CLOCK_CYCLES(c)
#define CLOCK_CYCLES_ALWAYS(c)
#define ILLEGAL_ON(cond) (void) (cond)
#include "x86_ops_misc.h"

cpu_state_t cpu_state;

static int refuse;

int
cpu_has_feature(UNUSED(int feature))
{
    return 1;
}

void
cpu_RDMSR(void)
{
    if (refuse)
        cpu_state.abrt = ABRT_GPF;
}

void
cpu_WRMSR(void)
{
    cpu_RDMSR();
}

void
x86illegal(void)
{
}

int
main(void)
{
    int failed = 0;

    for (refuse = 0; refuse < 2; refuse++) {
        cpu_state.abrt = 0;
        if (!!opRDMSR(0) != refuse) {
            printf("RDMSR %s: wrong answer\n", refuse ? "refused" : "taken");
            failed = 1;
        }
        cpu_state.abrt = 0;
        if (!!opWRMSR(0) != refuse) {
            printf("WRMSR %s: wrong answer\n", refuse ? "refused" : "taken");
            failed = 1;
        }
    }
    return failed;
}
