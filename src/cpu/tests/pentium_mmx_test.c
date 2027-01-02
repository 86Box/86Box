/*
 * 86Box    A hypervisor and IBM PC system emulator that specializes in
 *          running old operating systems and software designed for IBM
 *          PC systems and compatibles from 1981 through fairly recent
 *          system designs based on the PCI bus.
 *
 *          This file is part of the 86Box distribution.
 *
 *          The change between x87 and MMX on the Pentium MMX.
 *
 *          EMMS takes 1 clock. The first MMX instruction behind x87 takes 38
 *          more, the first x87 one behind MMX 58 more, less what EMMS takes
 *          off (measured on a Pentium MMX). The timing model has the clocks
 *          of the instructions, x87_to_mmx() and x87_from_mmx() those of the
 *          change. That the recompiler charges them where the interpreter
 *          does is outside this test.
 *
 *          Runs headless. No VM, no hardware.
 */
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <wchar.h>

#include <86box/86box.h>
#include "cpu.h"
#include <86box/mem.h>
#include <86box/plat_unused.h>
#include "x87_sf.h"
#include "x87.h"
#include "codegen.h"
#include "codegen_ops.h"
#include "codegen_timing_common.h"

/* What the model and x87.h reach outside themselves */
int         codegen_block_cycles = 0;
int         timing_x87_to_mmx;
int         timing_lock;
cpu_state_t cpu_state;
fpu_state_t fpu_state;
int         fpu_softfloat;

void
fatal(const char *fmt, ...)
{
    va_list ap;

    va_start(ap, fmt);
    vfprintf(stderr, fmt, ap);
    va_end(ap);
    exit(2);
}

int
cpu_has_feature(int feature)
{
    return feature == CPU_FEATURE_MMX;
}

/* M: PADDW MM0,MM1  E: EMMS  F: EMMS with FLDZ behind it, whose bytes the
   model takes for a ModR/M of register form */
static int
run(const char *code)
{
    codegen_block_cycles = 0;
    codegen_timing_pentium.load(NULL);
    codegen_timing_pentium.block_start();
    for (; *code; code++) {
        codegen_timing_pentium.start();
        switch (*code) {
            case 'M':
                codegen_timing_pentium.prefix(0x0f, 0xc1fd);
                codegen_timing_pentium.opcode(0xfd, 0xc1, 0x300, 0);
                break;
            case 'E':
                codegen_timing_pentium.prefix(0x0f, 0x77);
                codegen_timing_pentium.opcode(0x77, 0x00, 0x300, 0);
                break;
            default:
                codegen_timing_pentium.prefix(0x0f, 0xeed977);
                codegen_timing_pentium.opcode(0x77, 0xeed9, 0x300, 0);
                break;
        }
    }
    codegen_timing_pentium.block_end();
    return codegen_block_cycles;
}

/* The clocks of the changes alone. X: an x87 instruction */
static int
changes(const char *code)
{
    cycles               = 0;
    cpu_state.mmx_to_x87 = 0;
    for (; *code; code++) {
        if (*code == 'X')
            x87_from_mmx();
        else
            x87_to_mmx(*code == 'E');
    }
    return -cycles;
}

static int failures;

static void
check(const char *what, const char *code, int got, int wanted)
{
    if (got != wanted) {
        printf("FAIL %s of %s = %i clocks, expected %i\n", what, code, got, wanted);
        failures++;
    }
}

int
main(void)
{
    static const struct {
        const char *code;
        int         clocks;
    } mixed[] = {
        { "XX",     0       },
        { "XM",     38      },
        { "XMM",    38      },
        { "XE",     38      },
        { "XEE",    38      },
        { "XMEM",   38      },
        { "XMX",    38 + 58 },
        { "XMEX",   38 + 57 },
        { "XEX",    38 + 56 },
        { "XMEMEX", 38 + 57 },
        { "XMEXXM", 38 + 57 + 38 }
    };

    check("The block", "EMMS", run("E"), 1);
    check("The block", "EMMS before FLDZ", run("F"), 1);
    check("The block", "EMMS ; PADDW", run("EM"), 2);
    check("The block", "PADDW ; EMMS ; PADDW", run("MEM"), 3);

    for (size_t i = 0; i < sizeof(mixed) / sizeof(mixed[0]); i++) {
        timing_x87_to_mmx = 38;
        check("The changes", mixed[i].code, changes(mixed[i].code), mixed[i].clocks);
        timing_x87_to_mmx = 0; /* every other processor */
        check("Without a cost, the changes", mixed[i].code, changes(mixed[i].code), 0);
    }

    printf("Pentium MMX, x87 and MMX: %i failure(s)\n", failures);
    return !!failures;
}
