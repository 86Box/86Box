/*
 * 86Box    A hypervisor and IBM PC system emulator that specializes in
 *          running old operating systems and software designed for IBM
 *          PC systems and compatibles from 1981 through fairly recent
 *          system designs based on the PCI bus.
 *
 *          This file is part of the 86Box distribution.
 *
 *          The divides of the other timing models by precision, as
 *          pentium_fdiv_test.c has them for the Pentium.
 *
 *          Every divide is fed to a model eight and nine times under each
 *          precision control, and the ninth has to cost the clocks below.
 *          They come from the makers' manuals and from InstLatx64's
 *          measurements; in 64 bits some are the model's own, a few clocks
 *          off, FIDIV on a 486 12 to 14. On the WinChip 2 integer work
 *          goes on beside a divide, so one alone has to cost the same under
 *          each.
 *
 *          The models have one time for every other x87 instruction, so none
 *          may follow the precision. For FSQRT that is a simplification: a
 *          K6 and a Pentium Pro take less time for it in fewer bits.
 *
 *          Runs headless. No VM, no hardware.
 */
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <wchar.h>

#include <86box/86box.h>
#include "cpu.h"
#include <86box/mem.h>
#include <86box/plat_unused.h>
#include "codegen.h"
#include "codegen_ops.h"
#include "codegen_timing_common.h"

/* What the models reach outside themselves */
int codegen_block_cycles = 0;

int timing_rr  = 1;
int timing_rm  = 2;
int timing_mr  = 3;
int timing_mm  = 3;
int timing_int = 4;
int timing_bnt = 1;
int timing_lock = 0;

cpu_state_t cpu_state;
uint32_t    pccache;
uint8_t    *pccache2;
uint16_t    cpu_cur_status = 0;

static CPU harness_cpu;
CPU       *cpu_s = &harness_cpu;

int codegen_timing_peek      = 0;
int mem_a20_reset_line       = 0;
int mem_a20_reset_line_fetch = 0;

static uint8_t code[4096];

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
cpu_has_feature(UNUSED(int feature))
{
    return 0;
}

uint8_t *
getpccache(UNUSED(uint32_t a))
{
    return code;
}

uint8_t
readmembl_nh(UNUSED(uint32_t addr))
{
    return 0;
}

uint8_t
codegen_peekb(UNUSED(uint32_t addr))
{
    return 0;
}

typedef struct {
    const char             *name;
    const codegen_timing_t *timing;
    int                     cpu_type;
    int                     clocks[3]; /* register forms in 24, 53 and 64 bits */
    int                     more[4];   /* for m32, m64, FIDIV m32 and FIDIV m16 */
} processor_t;

static const processor_t processors[] = {
    { "i486SX with 487SX", &codegen_timing_486,      CPU_i486SX,       { 35, 62, 73 }, { 0, 0, 0, 0 }  },
    { "i486SX-S",          &codegen_timing_486,      CPU_i486SX_SLENH, { 35, 62, 73 }, { 0, 0, 0, 0 }  },
    { "i486DX",            &codegen_timing_486,      CPU_i486DX,       { 35, 62, 73 }, { 0, 0, 0, 0 }  },
    { "i486DX-S",          &codegen_timing_486,      CPU_i486DX_SLENH, { 35, 62, 73 }, { 0, 0, 0, 0 }  },
    { "Am486SX",           &codegen_timing_486,      CPU_Am486SX,      { 35, 62, 73 }, { 0, 0, 0, 0 }  },
    { "Am486DX",           &codegen_timing_486,      CPU_Am486DX,      { 35, 62, 73 }, { 0, 0, 0, 0 }  },
    { "Am486DXL",          &codegen_timing_486,      CPU_Am486DXL,     { 35, 62, 73 }, { 0, 0, 0, 0 }  },
    { "Enhanced Am486DX",  &codegen_timing_486,      CPU_ENH_Am486DX,  { 35, 62, 73 }, { 0, 0, 0, 0 }  },
    { "Cx486DX",           &codegen_timing_486,      CPU_Cx486DX,      { 29, 29, 29 }, { 2, 5, 5, 5 }  },
    { "STPC",              &codegen_timing_486,      CPU_STPC,         { 34, 34, 34 }, { 5, 7, 10, 9 } },
    { "WinChip C6",        &codegen_timing_winchip,  CPU_WINCHIP,      { 38, 72, 72 }, { 6, 2, 6, 6 }  },
    { "Cyrix III",         &codegen_timing_winchip,  CPU_CYRIX3S,      { 37, 65, 72 }, { 6, 2, 6, 6 }  },
    { "WinChip 2",         &codegen_timing_winchip2, CPU_WINCHIP2,     { 18, 32, 39 }, { 0, 0, 3, 3 }  },
    /* FIDIV m16 has no price of its own in the P6 model */
    { "Pentium Pro",       &codegen_timing_p6,       CPU_PENTIUMPRO,   { 17, 31, 37 }, { 0, 0, 0, -1 } },
    { "Pentium II",        &codegen_timing_p6,       CPU_PENTIUM2,     { 17, 31, 37 }, { 0, 0, 0, -1 } },
    { "K6",                &codegen_timing_k6,       CPU_K6,           { 20, 34, 40 }, { 1, 1, 1, 1 }  },
    { "K6-2",              &codegen_timing_k6,       CPU_K6_2,         { 20, 34, 40 }, { 1, 1, 1, 1 }  },
    { "6x86",              &codegen_timing_686,      CPU_Cx6x86,       { 34, 34, 34 }, { 0, 0, 4, 4 }  }
};

/* One time at every precision: no figures were found for the first two, and a K5
   was measured at 71 clocks in 24 bits and 78 in the others */
static const processor_t others[] = {
    { "RapidCAD",          &codegen_timing_486,      CPU_RAPIDCAD },
    { "Cx5x86",            &codegen_timing_486,      CPU_Cx5x86   },
    { "K5",                &codegen_timing_k5,       CPU_K5       }
};

#define COUNT_OF(a) ((int) (sizeof(a) / sizeof((a)[0])))

static int
run(const processor_t *cpu, uint8_t escape, uint8_t modrm, int count, int pc)
{
    harness_cpu.cpu_type  = cpu->cpu_type;
    codegen_timing_x87_pc = pc << 8;
    codegen_block_cycles  = 0;
    if (cpu->timing->load)
        cpu->timing->load(NULL);
    cpu->timing->block_start();
    while (count--) {
        cpu->timing->start();
        cpu->timing->prefix(escape, modrm);
        cpu->timing->opcode(modrm, modrm, 0x300, 0);
    }
    cpu->timing->block_end();
    return codegen_block_cycles;
}

static int cases;
static int failures;

/* /6 and /7 of D8, DA, DC and DE, but not the register forms of DA */
static int
is_divide(int escape, int modrm)
{
    return !(escape & 1) && ((modrm & 0x30) == 0x30) && ((escape != 0xda) || (modrm < 0xc0));
}

static void
check_divides(const processor_t *cpu)
{
    /* By precision control; 01b is reserved and taken as 64 bits */
    static const int     index[4]  = { 0, 2, 1, 2 };
    static const uint8_t modrms[4] = { 0x36, 0x3e, 0xf1, 0xf9 }; /* [ESI] and ST(1) */

    for (int i = 0; i < 4; i++) { /* m32, m64, FIDIV m32 and FIDIV m16 */
        static const uint8_t escapes[4] = { 0xd8, 0xdc, 0xda, 0xde };

        for (int j = 0; j < 4; j++) {
            int more = (modrms[j] < 0xc0) ? cpu->more[i] : 0;

            if (!is_divide(escapes[i], modrms[j]) || more < 0)
                continue;
            for (int pc = 0; pc < 4; pc++) {
                int wanted = cpu->clocks[index[pc]] + more;
                int got    = run(cpu, escapes[i], modrms[j], 9, pc) - run(cpu, escapes[i], modrms[j], 8, pc);

                cases++;
                if (got != wanted) {
                    printf("FAIL %s: %02X %02X, precision control %i = %i clocks, expected %i\n", cpu->name, escapes[i], modrms[j], pc, got, wanted);
                    failures++;
                }

                if (cpu->timing != &codegen_timing_winchip2)
                    continue;
                cases++;
                if (run(cpu, escapes[i], modrms[j], 1, pc) != run(cpu, escapes[i], modrms[j], 1, 3)) {
                    printf("FAIL %s: one %02X %02X follows precision control %i\n", cpu->name, escapes[i], modrms[j], pc);
                    failures++;
                }
            }
        }
    }
}

static void
check_others(const processor_t *cpu, int divides_too)
{
    for (int escape = 0xd8; escape < 0xe0; escape++) {
        for (int modrm = 0; modrm < 256; modrm++) {
            if (!divides_too && is_divide(escape, modrm))
                continue;
            for (int pc = 0; pc < 3; pc++) {
                cases++;
                if (run(cpu, escape, modrm, 2, pc) != run(cpu, escape, modrm, 2, 3)) {
                    printf("FAIL %s: %02X %02X follows precision control %i\n", cpu->name, escape, modrm, pc);
                    failures++;
                }
            }
        }
    }
}

/* On a Cx486DX the integer unit goes on during the last 27 of the 29 clocks of an
   FDIV: what it does there is free, and WAIT or the next FDIV waits for the rest */
static void
check_overlap(void)
{
    static const struct {
        int     adds;
        uint8_t last; /* WAIT, or F1h for FDIV ST,ST(1) */
        int     clocks;
    } rows[] = {
        { 0, 0xf1, 58 }, { 10, 0xf1, 58 }, { 27, 0xf1, 58 }, { 30, 0xf1, 61 },
        { 0, 0x9b, 33 }, { 10, 0x9b, 33 }, { 30, 0x9b, 36 }
    };
    const codegen_timing_t *timing = &codegen_timing_486;

    harness_cpu.cpu_type = CPU_Cx486DX;
    for (int i = 0; i < COUNT_OF(rows); i++) {
        codegen_block_cycles = 0;
        timing->load(NULL);
        timing->block_start();
        timing->start();
        timing->prefix(0xd8, 0xf1);
        timing->opcode(0xf1, 0xf1, 0x300, 0);
        for (int j = 0; j < rows[i].adds; j++) {
            timing->start();
            timing->opcode(0x01, 0xc0, 0x300, 0); /* ADD EAX,EAX */
        }
        timing->start();
        if (rows[i].last == 0xf1)
            timing->prefix(0xd8, 0xf1);
        timing->opcode(rows[i].last, 0xf1, 0x300, 0);
        timing->block_end();
        /* The second FDIV still has 27 clocks to go */
        if (rows[i].last == 0xf1)
            codegen_block_cycles += 27;

        cases++;
        if (codegen_block_cycles != rows[i].clocks) {
            printf("FAIL Cx486DX: FDIV, %i ADD and %s = %i clocks, expected %i\n", rows[i].adds, (rows[i].last == 0xf1) ? "FDIV" : "WAIT", codegen_block_cycles, rows[i].clocks);
            failures++;
        }
    }
}

int
main(void)
{
    for (int i = 0; i < COUNT_OF(processors); i++) {
        check_divides(&processors[i]);
        check_others(&processors[i], 0);
    }
    for (int i = 0; i < COUNT_OF(others); i++)
        check_others(&others[i], 1);
    check_overlap();

    printf("divides by precision, other processors: %i cases, %i failure(s)\n", cases, failures);
    return !!failures;
}
