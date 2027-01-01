// SPDX-License-Identifier: GPL-2.0-or-later
// IRETD in real mode, in x86_ops_ret.h or, with IRETD_2386, in
// x86_ops_ret_2386.h: VM, VIF and VIP keep their values, RF, AC and ID come
// from the stack (Intel Architecture Software Developer's Manual, Volume 2,
// 1999, IRET).
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <wchar.h>

#include <86box/86box.h>
#include "cpu.h"
#include "x86.h"
#include "x86_ops.h"
#include "x86_flags.h"
#include "x86seg_common.h"
#include "x86seg.h"
#include <86box/mem.h>
#include <86box/plat_unused.h>
#include "386_common.h"

#undef readmemw
#undef readmeml
#define readmemw(s, a) stack_read((s) + (a), 2)
#define readmeml(s, a) stack_read((s) + (a), 4)
#undef op_loadcs
#undef op_pmodeiret
#undef op_pmoderetf
#define op_loadcs(seg)          (CS = (seg))
#define op_pmodeiret(is32)      ((void) (is32))
#define op_pmoderetf(is32, off) ((void) (off))
#undef x86gpf
#undef x86gpf_expected
#define x86gpf(s, error)          ((void) (error))
#define x86gpf_expected(s, error) ((void) (error))
#define CPU_BLOCK_END()
#define PREFETCH_RUN(instr_cycles, bytes, modrm, reads, read_ls, writes, write_ls, ea32)
#define PREFETCH_FLUSH()

cpu_state_t cpu_state;
uint16_t    cpu_cur_status;
int         stack32;
int         is486;
int         isibm486;
int         CPUID;
uint64_t    cpu_CR4_mask;
int         nmi_enable;
int         optype;
int         rf_flag_no_clear;
int         timing_iret_rm;

static uint8_t stack[0x20000];

static uint32_t
stack_read(uint32_t addr, int len)
{
    uint32_t val = 0;

    memcpy(&val, &stack[addr], len);
    return val;
}

#ifdef IRETD_2386
#    include "x86_ops_ret_2386.h"
#else
#    include "x86_ops_ret.h"
#endif

// before: EFLAGS bits 16 to 31 at the IRETD, popped: those on its stack
static int
check(const char *cpu, uint16_t before, uint16_t popped, uint16_t expected)
{
    const uint32_t frame[3] = { 0x1234, 0x5678, ((uint32_t) popped << 16) | 0x0ed7 };
    int            failures = 0;

    for (int i = 0; i < 3; i++) {
        // The second frame passes the end of the 16-bit stack
        static const uint32_t esps[3] = { 0x0100, 0xfff8, 0x10100 };
        const uint32_t        esp     = esps[i];
        const uint32_t        mask    = (i == 2) ? 0x1ffff : 0xffff;

        stack32 = (i == 2);
        memset(stack, 0, sizeof(stack));
        for (int j = 0; j < 3; j++)
            memcpy(&stack[(esp + j * 4) & mask], &frame[j], 4);
        cr0              = 0;
        cpu_state.abrt   = 0;
        cpu_state.eflags = before;
        ESP              = esp;
        opIRETD(0);
        if ((cpu_state.eflags != expected) || (cpu_state.flags != 0x0ed7) || (cpu_state.pc != 0x1234) || (CS != 0x5678) || (ESP != ((esp + 12) & mask))) {
            fprintf(stderr, "failed: %s, %d-bit stack, ESP %05x, %04x popped over %04x: %04x, expected %04x\n",
                    cpu, stack32 ? 32 : 16, esp, popped, before, cpu_state.eflags, expected);
            failures++;
        }
    }
    return failures;
}

int
main(void)
{
    const uint16_t virt     = VM_FLAG | VIF_FLAG | VIP_FLAG;
    int            failures = 0;

    failures += check("386", 0, RF_FLAG | VM_FLAG, RF_FLAG);
    failures += check("386", VM_FLAG, 0, VM_FLAG);
#ifndef IRETD_2386
    // No AC and ID on a CPU without them
    failures += check("386", 0, RF_FLAG | AC_FLAG | VID_FLAG, RF_FLAG);
#endif

    is486        = 1;
    CPUID        = 1;
    cpu_CR4_mask = CR4_VME;
    failures += check("Pentium", 0, virt, 0);
    failures += check("Pentium", 0, virt | RF_FLAG | AC_FLAG | VID_FLAG, RF_FLAG | AC_FLAG | VID_FLAG);
    failures += check("Pentium", VIF_FLAG | VIP_FLAG | AC_FLAG, 0, VIF_FLAG | VIP_FLAG);
    failures += check("Pentium", VIF_FLAG, VIP_FLAG | VID_FLAG, VIF_FLAG | VID_FLAG);

    printf("IRETD in real mode: %d failure(s)\n", failures);
    return failures != 0;
}
