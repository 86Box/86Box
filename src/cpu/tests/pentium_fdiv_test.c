/*
 * 86Box    A hypervisor and IBM PC system emulator that specializes in
 *          running old operating systems and software designed for IBM
 *          PC systems and compatibles from 1981 through fairly recent
 *          system designs based on the PCI bus.
 *
 *          This file is part of the 86Box distribution.
 *
 *          The Pentium timing model's divides by precision.
 *
 *          The clocks of FDIV and FIDIV depend on the precision control of
 *          the x87 control word: 39 and 42 in 64 bits, 6 less in 53 and 20
 *          less in 24 (Pentium Processor Family Developer's Manual Vol. 3,
 *          241430, FDIV and FIDIV). Every divide is fed to the model eight
 *          and nine times, and the ninth has to cost that much. An FXCH or
 *          an FLD behind it must not change what the precision saves. No
 *          other instruction may follow the precision, FSQRT neither.
 *
 *          FBLD and FRNDINT, which the precision does not change, are held to
 *          the clocks measured on a Pentium MMX.
 *
 *          The precision is set by hand here. That codegen.c passes on the
 *          one of the guest is outside this test.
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
#include "codegen.h"
#include "codegen_ops.h"
#include "codegen_timing_common.h"

/* What the model reaches outside itself */
int codegen_block_cycles = 0;
int timing_lock          = 0;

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

/* An escape, a ModR/M byte (memory operands are [ESI]), and an instruction
   ahead of it that keeps the stack level, or 0 */
typedef struct {
    const char *text;
    uint8_t     escape;
    uint8_t     modrm;
    uint8_t     fld;
    int         clocks; /* in 64 bits, the FLD included */
} form_t;

static const form_t divides[] = {
    {  "FDIV m32",       0xd8, 0x36, 0, 39 },
    {  "FDIVR m32",      0xd8, 0x3e, 0, 39 },
    {  "FDIV ST,ST(1)",  0xd8, 0xf1, 0, 39 },
    {  "FDIVR ST,ST(1)", 0xd8, 0xf9, 0, 39 },
    {  "FDIV m64",       0xdc, 0x36, 0, 39 },
    {  "FDIVR m64",      0xdc, 0x3e, 0, 39 },
    {  "FDIVR ST(1),ST", 0xdc, 0xf1, 0, 39 },
    {  "FDIV ST(1),ST",  0xdc, 0xf9, 0, 39 },
    {  "FLD ; FDIVRP",   0xde, 0xf1, 1, 40 },
    {  "FLD ; FDIVP",    0xde, 0xf9, 1, 40 },
    {  "FIDIV m32",      0xda, 0x36, 0, 42 },
    {  "FIDIVR m32",     0xda, 0x3e, 0, 42 },
    {  "FIDIV m16",      0xde, 0x36, 0, 42 },
    {  "FIDIVR m16",     0xde, 0x3e, 0, 42 }
};

#define NR_DIVIDES ((int) (sizeof(divides) / sizeof(divides[0])))

/* The clocks depend on the value: FBLD 49 to 53 (the manual: 48 to 58),
   FRNDINT 19, and 9 for a number too large to have a fraction (9 to 20) */
static const form_t others[] = {
    {  "FBLD",           0xdf, 0x26, 0, 49 },
    {  "FRNDINT",        0xd9, 0xfc, 0, 19 }
};

/* Behind a divide: FXCH pairs with FDIV, and FLD can start before the divide
   ends, as it does not need the result */
static const struct {
    const char *text;
    uint8_t     modrm; /* of D9 */
} followers[] = {
    { "FXCH ST(1)", 0xc9 },
    { "FLD m32",    0x06 }
};

/* What a divide saves, by precision control. 01b is reserved: a Pentium MMX
   divides as in 64 bits */
static const int saves[4] = { 20, 0, 6, 0 };

static void
feed(uint8_t escape, uint8_t modrm)
{
    codegen_timing_pentium.start();
    codegen_timing_pentium.prefix(escape, modrm);
    codegen_timing_pentium.opcode(modrm, modrm, 0x300, 0);
}

static int
run(const form_t *form, uint8_t follower, int count, int pc)
{
    codegen_timing_x87_pc = pc << 8;
    codegen_block_cycles  = 0;
    codegen_timing_pentium.load(NULL);
    codegen_timing_pentium.block_start();
    while (count--) {
        if (form->fld)
            feed(0xd9, 0xc0);
        feed(form->escape, form->modrm);
        if (follower)
            feed(0xd9, follower);
    }
    codegen_timing_pentium.block_end();
    return codegen_block_cycles;
}

/* FDIV ; NEG EBX or NEG ESI ; MOV EAX,[EBX] or FADD [EBX] ; FIDIV. Behind NEG EBX
   the third waits for its address, while the divide goes on */
static int
run_wait(int x87, int wait)
{
    codegen_timing_x87_pc = 0x300;
    codegen_block_cycles  = 0;
    codegen_timing_pentium.load(NULL);
    codegen_timing_pentium.block_start();
    feed(0xd8, 0xf1);
    codegen_timing_pentium.start();
    codegen_timing_pentium.opcode(0xf7, wait ? 0xdb : 0xde, 0x300, 0);
    if (x87)
        feed(0xd8, 0x03);
    else {
        codegen_timing_pentium.start();
        codegen_timing_pentium.opcode(0x8b, 0x03, 0x300, 0);
    }
    feed(0xda, 0x36);
    codegen_timing_pentium.block_end();
    return codegen_block_cycles;
}

/* The opcode and the ModR/M of instructions */
#define BLOCK_END 1
#define FADD      0xd8c1
#define FDIV      0xd8f1
#define FLD_M32   0xd906
#define NOT_MEM   0xf716 /* 3 clocks */
#define NEG       0xf7df /* 1 clock, not held back to pair */

/* At the end of a block an x87 instruction is held back to pair. It waits for no
   result, the next block does not wait for its own, and it takes nothing off the
   one before it */
static const struct {
    const char *text;
    int         clocks;
    uint16_t    code[6];
} ends[] = {
    { "FADD ; FADD ; NEG",         1 + 3 + 1,  { FADD, FADD, NEG }               },
    { "FADD | FADD ; NEG",         1 + 1 + 1,  { FADD, BLOCK_END, FADD, NEG }    },
    { "FADD ; FADD |",             1 + 1,      { FADD, FADD }                    },
    { "FDIV ; FLD ; NEG",          1 + 37 + 1, { FDIV, FLD_M32, NEG }            },
    { "FDIV | FLD ; NEG",          1 + 1 + 1,  { FDIV, BLOCK_END, FLD_M32, NEG } },
    /* The wait for the one before it goes on in the next block */
    { "FDIV ; FADD | FLD ; NEG",   2 + 37 + 1, { FDIV, FADD, BLOCK_END, FLD_M32, NEG } },
    { "NOT [ESI] ; FADD |",        3 + 1,      { NOT_MEM, FADD }                 }
};

static int
run_end(const uint16_t *code)
{
    codegen_timing_x87_pc = 0x300;
    codegen_block_cycles  = 0;
    codegen_timing_pentium.load(NULL);
    codegen_timing_pentium.block_start();
    for (; *code; code++) {
        const uint8_t modrm = *code & 0xff;

        if (*code == BLOCK_END) {
            codegen_timing_pentium.block_end();
            codegen_timing_pentium.block_start();
        } else if ((*code >> 8) == 0xf7) {
            codegen_timing_pentium.start();
            codegen_timing_pentium.opcode(0xf7, modrm, 0x300, 0);
        } else
            feed(*code >> 8, modrm);
    }
    codegen_timing_pentium.block_end();
    return codegen_block_cycles;
}

int
main(void)
{
    int cases    = 0;
    int failures = 0;

    if ((codegen_timing_x87_pc & 0x300) != 0x300) {
        printf("FAIL without a control word the precision is not 64 bits\n");
        failures++;
    }

    for (int i = 0; i < NR_DIVIDES; i++) {
        for (int pc = 0; pc < 4; pc++) {
            int wanted = divides[i].clocks - saves[pc];
            int got    = run(&divides[i], 0, 9, pc) - run(&divides[i], 0, 8, pc);

            cases++;
            if (got != wanted) {
                printf("FAIL %s, precision control %i = %i clocks, expected %i\n", divides[i].text, pc, got, wanted);
                failures++;
            }

            /* The clocks before integer work can go on are the same in each */
            cases++;
            if (run(&divides[i], 0, 1, pc) != run(&divides[i], 0, 1, 3)) {
                printf("FAIL one %s follows precision control %i\n", divides[i].text, pc);
                failures++;
            }

            for (int j = 0; j < 2; j++) {
                const uint8_t modrm = followers[j].modrm;

                wanted = run(&divides[i], modrm, 9, 3) - run(&divides[i], modrm, 8, 3) - saves[pc];
                got    = run(&divides[i], modrm, 9, pc) - run(&divides[i], modrm, 8, pc);
                cases++;
                if (got != wanted) {
                    printf("FAIL %s ; %s, precision control %i = %i clocks, expected %i\n", divides[i].text, followers[j].text, pc, got, wanted);
                    failures++;
                }
            }
        }
    }

    /* Integer work cannot run beside them, so one alone costs all its clocks */
    for (int i = 0; i < 2; i++) {
        int alone = run(&others[i], 0, 1, 3);
        int next  = run(&others[i], 0, 9, 3) - run(&others[i], 0, 8, 3);

        cases++;
        if (alone != others[i].clocks || next != others[i].clocks) {
            printf("FAIL %s = %i clocks alone and %i in a row, expected %i\n", others[i].text, alone, next, others[i].clocks);
            failures++;
        }
    }

    /* Every other x87 form, the ones that are no instruction included */
    for (int escape = 0xd8; escape < 0xe0; escape++) {
        for (int modrm = 0; modrm < 256; modrm++) {
            const form_t form = { "", (uint8_t) escape, (uint8_t) modrm, 0, 0 };

            if (!(escape & 1) && ((modrm & 0x30) == 0x30) && ((escape != 0xda) || (modrm < 0xc0)))
                continue;
            for (int pc = 0; pc < 3; pc++) {
                cases++;
                if (run(&form, 0, 2, pc) != run(&form, 0, 2, 3)) {
                    printf("FAIL %02X %02X follows precision control %i\n", escape, modrm, pc);
                    failures++;
                }
            }
        }
    }

    for (int x87 = 0; x87 < 2; x87++) {
        cases++;
        if (run_wait(x87, 1) != run_wait(x87, 0)) {
            printf("FAIL %s waits for its address behind FDIV = %i clocks, without the wait %i\n",
                   x87 ? "FADD" : "MOV", run_wait(x87, 1), run_wait(x87, 0));
            failures++;
        }
    }

    for (int i = 0; i < (int) (sizeof(ends) / sizeof(ends[0])); i++) {
        int got = run_end(ends[i].code);

        cases++;
        if (got != ends[i].clocks) {
            printf("FAIL %s = %i clocks, expected %i\n", ends[i].text, got, ends[i].clocks);
            failures++;
        }
    }

    printf("x87 clocks: %i cases, %i failure(s)\n", cases, failures);
    return !!failures;
}
