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
 *          FBLD, FRNDINT, FSCALE and FXAM, which the precision does not change,
 *          are held to the clocks measured on a Pentium MMX.
 *
 *          Rows of x87 and integer instructions are held to the rules found on
 *          a Pentium MMX: integer work runs beside the x87, MUL and IMUL wait
 *          for it. Most rows were measured there in this or a like form, those
 *          in two blocks were not.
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
   FRNDINT 19, and 9 for a number too large to have a fraction (9 to 20), FXAM
   18 with every kind of number (21) */
static const form_t others[] = {
    {  "FXAM",           0xd9, 0xe5, 0, 18 },
    {  "FBLD",           0xdf, 0x26, 0, 49 },
    {  "FRNDINT",        0xd9, 0xfc, 0, 19 },
    {  "FSCALE",         0xd9, 0xfd, 0, 20 }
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

/* At the end of a block an x87 instruction is held back to pair. It waits
   for its results and is waited for as inside a block, and it takes nothing off
   the one before it */
static const struct {
    const char *text;
    int         clocks;
    uint16_t    code[6];
} ends[] = {
    { "FADD ; FADD ; NEG",       1 + 3 + 1,      { FADD, FADD, NEG }                     },
    { "FADD | FADD ; NEG",       1 + 3 + 1,      { FADD, BLOCK_END, FADD, NEG }          },
    { "FADD ; FADD |",           1 + 3,          { FADD, FADD }                          },
    { "FDIV ; FLD ; NEG",        1 + 37 + 1,     { FDIV, FLD_M32, NEG }                  },
    { "FDIV | FLD ; NEG",        1 + 37 + 1,     { FDIV, BLOCK_END, FLD_M32, NEG }       },
    { "FDIV ; FADD | FLD ; NEG", 1 + 39 + 1 + 1, { FDIV, FADD, BLOCK_END, FLD_M32, NEG } },
    { "NOT [ESI] ; FADD |",      3 + 1,          { NOT_MEM, FADD }                       }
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

/* Rows of instructions, run some times with an FWAIT at the end, and the
   clocks of it all on a Pentium MMX, by precision: 24, 53 and 64 bits. NEG
   stands for any integer instruction of one clock that does not pair */
typedef struct {
    uint8_t escape; /* 0 for an integer instruction or FWAIT */
    uint8_t opcode; /* ModR/M for an escape */
    uint8_t modrm;  /* for FWAIT the byte behind it */
    uint8_t count;
} step_t;

#define X87(escape, modrm) { escape, modrm, modrm, 1 }
#define NEG_EDI(count)     { 0, 0xf7, 0xdf, count }

static const struct {
    const char *text;
    int         times;
    int         clocks[3];
    step_t      steps[6];
} rows[] = {
    { "FDIV",                                 4, { 75, 131, 155 },  { X87(0xd8, 0xf1) } },
    { "FDIV ; 17 NEG",                        4, { 76, 131, 155 },  { X87(0xd8, 0xf1), NEG_EDI(17) } },
    { "FDIV ; 18 NEG",                        4, { 77, 131, 155 },  { X87(0xd8, 0xf1), NEG_EDI(18) } },
    { "FDIV ; 32 NEG",                        4, { 133, 133, 155 }, { X87(0xd8, 0xf1), NEG_EDI(32) } },
    { "FDIV ; 38 NEG",                        4, { 157, 157, 157 }, { X87(0xd8, 0xf1), NEG_EDI(38) } },
    { "FDIV ; FWAIT ; 37 NEG",                4, { 221, 277, 301 }, { X87(0xd8, 0xf1), { 0, 0x9b, 0, 1 }, NEG_EDI(37) } },
    { "FDIV ; FSTCW ; 37 NEG",                4, { 229, 285, 309 }, { X87(0xd8, 0xf1), { 0, 0x9b, 0xd9, 1 }, X87(0xd9, 0x3e), NEG_EDI(37) } },
    { "FDIV ; 10 NEG ; FWAIT ; 27 NEG",       4, { 181, 237, 261 }, { X87(0xd8, 0xf1), NEG_EDI(10), { 0, 0x9b, 0, 1 }, NEG_EDI(27) } },
    { "FDIV ; MUL ; 37 NEG",                  4, { 249, 305, 329 }, { X87(0xd8, 0xf1), { 0, 0xf7, 0xe1, 1 }, NEG_EDI(37) } },
    { "FDIV ; IMUL ; 37 NEG",                 4, { 249, 305, 329 }, { X87(0xd8, 0xf1), { 0, 0x6b, 0xc1, 1 }, NEG_EDI(37) } },
    { "FDIV ; 10 NEG ; MUL ; 27 NEG",         4, { 209, 265, 289 }, { X87(0xd8, 0xf1), NEG_EDI(10), { 0, 0xf7, 0xe1, 1 }, NEG_EDI(27) } },
    { "FDIV ; 10 NEG ; FLD ; FSTP ; 27 NEG",  4, { 185, 241, 265 }, { X87(0xd8, 0xf1), NEG_EDI(10), X87(0xd9, 0x06), X87(0xdd, 0xd8), NEG_EDI(27) } },
    { "FDIV ; FXCH ; 20 NEG ; FLD ; FSTP",    4, { 97, 133, 157 },  { X87(0xd8, 0xf1), X87(0xd9, 0xc9), NEG_EDI(20), X87(0xd9, 0x06), X87(0xdd, 0xd8) } },
    { "FSQRT ; 68 NEG",                       4, { 280, 280, 280 }, { X87(0xd9, 0xfa), NEG_EDI(68) } },
    { "FSQRT ; 69 NEG",                       4, { 281, 281, 281 }, { X87(0xd9, 0xfa), NEG_EDI(69) } },
    { "FADD ; 2 NEG",                        16, { 49, 49, 49 },    { X87(0xd8, 0xc1), NEG_EDI(2) } },
    { "FMUL ; FXCH ; 4 NEG",                 16, { 97, 97, 97 },    { X87(0xd8, 0xc9), X87(0xd9, 0xca), NEG_EDI(4) } },
    { "FMUL ; FXCH ; FMUL ; FXCH ...",        8, { 48, 48, 48 },    { X87(0xd8, 0x0e), X87(0xd9, 0xc9), X87(0xd8, 0x0e), X87(0xd9, 0xca), X87(0xd8, 0x0e), X87(0xd9, 0xcb) } },
    { "FILD ; FCOMP",                        16, { 65, 65, 65 },    { X87(0xdb, 0x06), X87(0xd8, 0xd9) } },
    { "FILD m16 ; FCOMP",                    16, { 65, 65, 65 },    { X87(0xdf, 0x06), X87(0xd8, 0xd9) } },
    { "FILD m64 ; FCOMP",                    16, { 65, 65, 65 },    { X87(0xdf, 0x2e), X87(0xd8, 0xd9) } },
    { "FLDPI ; FCOMP",                       16, { 97, 97, 97 },    { X87(0xd9, 0xeb), X87(0xd8, 0xd9) } },
    { "FADD ; FST m64",                      16, { 97, 97, 97 },    { X87(0xd8, 0xc1), X87(0xdd, 0x16) } },
    { "FLD ; FSTP m32",                      16, { 65, 65, 65 },    { X87(0xd9, 0xc0), X87(0xd9, 0x1e) } },
    { "FLD m64 ; FSTP m64",                  16, { 65, 65, 65 },    { X87(0xdd, 0x06), X87(0xdd, 0x1e) } },
    { "FLD ; FSTP m80",                      16, { 81, 81, 81 },    { X87(0xd9, 0xc0), X87(0xdb, 0x3e) } },
    { "FLD ; FISTP m32",                     16, { 113, 113, 113 }, { X87(0xd9, 0xc0), X87(0xdb, 0x1e) } },
    { "FLD ; FST m32 ; FSTP",                16, { 81, 81, 81 },    { X87(0xd9, 0xc0), X87(0xd9, 0x16), X87(0xdd, 0xd8) } },
    { "FLD ; FIST m32 ; FSTP",               16, { 129, 129, 129 }, { X87(0xd9, 0xc0), X87(0xdb, 0x16), X87(0xdd, 0xd8) } },
    { "FLD ; FISTP m16",                     16, { 113, 113, 113 }, { X87(0xd9, 0xc0), X87(0xdf, 0x1e) } },
    { "FLD ; FISTP m64",                     16, { 113, 113, 113 }, { X87(0xd9, 0xc0), X87(0xdf, 0x3e) } },
    { "FADD ; FSTP ST(2), DD and D9",        16, { 129, 129, 129 }, { X87(0xd8, 0xc1), X87(0xdd, 0xda), X87(0xd8, 0xc1), X87(0xd9, 0xda) } },
    /* An FXCH that does not pair takes a clock and waits for no result. The
       instruction behind it reads the register it brought */
    { "FXCH ; NEG",                          16, { 33, 33, 33 },    { X87(0xd9, 0xc9), NEG_EDI(1) } },
    { "FILD ; FXCH ; FCOM ST(2)",            16, { 49, 49, 49 },    { X87(0xdb, 0x06), X87(0xd9, 0xc9), X87(0xd8, 0xd2) } },
    { "FILD ; FXCH ; FCOM ST(1)",            16, { 65, 65, 65 },    { X87(0xdb, 0x06), X87(0xd9, 0xc9), X87(0xd8, 0xd1) } },
    { "FILD ; FXCH ST(2) ; FCOM ST(2)",      16, { 65, 65, 65 },    { X87(0xdb, 0x06), X87(0xd9, 0xca), X87(0xd8, 0xd2) } },
    { "FDIV ; NEG ; FXCH ; 37 NEG",           4, { 221, 277, 301 }, { X87(0xd8, 0xf1), NEG_EDI(1), X87(0xd9, 0xc9), NEG_EDI(37) } },
    { "FXCH ; FDIV ; FXCH ; 38 NEG",          4, { 165, 165, 165 }, { X87(0xd9, 0xc9), X87(0xd8, 0xf2), X87(0xd9, 0xca), NEG_EDI(38) } },
    { "FADD ST(1) ; FCOMPP",                 16, { 65, 65, 65 },    { X87(0xdc, 0xc1), X87(0xde, 0xd9) } }
};

/* The integer multiplies and divides, and what those wait for */
static const struct {
    const char *text;
    uint8_t     prefix;
    uint8_t     opcode;
    uint8_t     modrm;
    uint8_t     waits;
} integers[] = {
    { "MUL BL",          0x00, 0xf6, 0xe3, 1 },
    { "MUL m8",          0x00, 0xf6, 0x26, 1 },
    { "IMUL BL",         0x00, 0xf6, 0xeb, 1 },
    { "IMUL m8",         0x00, 0xf6, 0x2e, 1 },
    { "MUL EBX",         0x00, 0xf7, 0xe3, 1 },
    { "MUL m32",         0x00, 0xf7, 0x26, 1 },
    { "IMUL EBX",        0x00, 0xf7, 0xeb, 1 },
    { "IMUL m32",        0x00, 0xf7, 0x2e, 1 },
    { "IMUL EAX,EBX,32", 0x00, 0x69, 0xc3, 1 },
    { "IMUL EAX,m32,32", 0x00, 0x69, 0x06, 1 },
    { "IMUL EAX,EBX,8",  0x00, 0x6b, 0xc3, 1 },
    { "IMUL EAX,m32,8",  0x00, 0x6b, 0x06, 1 },
    { "IMUL EAX,EBX",    0x0f, 0xaf, 0xc3, 1 },
    { "IMUL EAX,m32",    0x0f, 0xaf, 0x06, 1 },
    { "DIV EBX",         0x00, 0xf7, 0xf3, 0 },
    { "DIV m32",         0x00, 0xf7, 0x36, 0 },
    { "IDIV EBX",        0x00, 0xf7, 0xfb, 0 },
    { "IDIV BL",         0x00, 0xf6, 0xfb, 0 }
};

/* FMUL and FADD in the same form. Both leave ST(0) free, where needed with an
   FXCH ST(2) behind them */
static const struct {
    const char *text;
    uint8_t     escape;
    uint8_t     fmul;
    uint8_t     fadd;
    uint8_t     fxch;
} fmuls[] = {
    { "FMUL m32",       0xd8, 0x0e, 0x06, 1 },
    { "FMUL m64",       0xdc, 0x0e, 0x06, 1 },
    { "FMUL ST,ST(1)",  0xd8, 0xc9, 0xc1, 1 },
    { "FMUL ST(2),ST",  0xdc, 0xca, 0xc2, 0 },
    { "FMULP ST(2),ST", 0xde, 0xca, 0xc2, 0 }
};

/* One of them behind an FDIV, or behind a NEG of one clock */
static int
run_integer(int nr, int divide)
{
    codegen_timing_x87_pc = 0x300;
    codegen_block_cycles  = 0;
    codegen_timing_pentium.load(NULL);
    codegen_timing_pentium.block_start();
    codegen_timing_pentium.start();
    if (divide)
        feed(0xd8, 0xf1);
    else
        codegen_timing_pentium.opcode(0xf7, 0xdf, 0x300, 0);
    codegen_timing_pentium.start();
    if (integers[nr].prefix)
        codegen_timing_pentium.prefix(integers[nr].prefix, integers[nr].opcode);
    codegen_timing_pentium.opcode(integers[nr].opcode, integers[nr].modrm, 0x300, 0);
    codegen_timing_pentium.block_end();
    return codegen_block_cycles;
}

/* One of them, then FMUL m32. With saved, the state is taken and put back between
   the two, as for the copies of a loop */
static int
run_fmul(int nr, uint8_t first, int saved)
{
    codegen_timing_state_t state;

    codegen_timing_x87_pc = 0x300;
    codegen_block_cycles  = 0;
    codegen_timing_pentium.load(NULL);
    codegen_timing_pentium.block_start();
    feed(fmuls[nr].escape, first);
    if (fmuls[nr].fxch)
        feed(0xd9, 0xca);
    if (saved) {
        codegen_timing_pentium.block_end();
        codegen_timing_pentium.save(&state);
        codegen_timing_pentium.load(NULL);
        codegen_timing_pentium.load(&state);
        codegen_timing_pentium.block_start();
    }
    feed(0xd8, 0x0e);
    codegen_timing_pentium.block_end();
    return codegen_block_cycles;
}

/* FDIV ; FXCH ST(from) ; FLD m32 ; FCOM ST(with). The FLD ends one clock before
   the divide and moves the quotient to ST(from+1) */
static int
run_load(int from, int with)
{
    codegen_timing_x87_pc = 0x300;
    codegen_block_cycles  = 0;
    codegen_timing_pentium.load(NULL);
    codegen_timing_pentium.block_start();
    feed(0xd8, 0xf1);
    feed(0xd9, 0xc8 + from);
    feed(0xd9, 0x06);
    feed(0xd8, 0xd0 + with);
    codegen_timing_pentium.block_end();
    return codegen_block_cycles;
}

static void
feed_step(const step_t *step)
{
    for (int i = 0; i < step->count; i++) {
        if (step->escape)
            feed(step->escape, step->modrm);
        else {
            codegen_timing_pentium.start();
            codegen_timing_pentium.opcode(step->opcode, step->modrm, 0x300, 0);
        }
    }
}

/* With split, the block ends behind the first step of each row */
static int
run_row(int row, int pc, int split)
{
    const step_t fwait = { 0, 0x9b, 0, 1 };

    codegen_timing_x87_pc = pc << 8;
    codegen_block_cycles  = 0;
    codegen_timing_pentium.load(NULL);
    codegen_timing_pentium.block_start();
    for (int i = 0; i < rows[row].times; i++) {
        for (int j = 0; j < 6; j++) {
            feed_step(&rows[row].steps[j]);
            if (split && !j) {
                codegen_timing_pentium.block_end();
                codegen_timing_pentium.block_start();
            }
        }
    }
    feed_step(&fwait);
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
    for (int i = 0; i < (int) (sizeof(others) / sizeof(others[0])); i++) {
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

    /* An FXCH alone takes a clock with every register */
    for (int i = 0; i < 8; i++) {
        const form_t form = { "", 0xd9, (uint8_t) (0xc8 + i), 0, 0 };

        cases++;
        if (run(&form, 0, 1, 3) != 1) {
            printf("FAIL FXCH ST(%i) = %i clocks, expected 1\n", i, run(&form, 0, 1, 3));
            failures++;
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

    for (int i = 0; i < (int) (sizeof(rows) / sizeof(rows[0])); i++) {
        static const int precision[3] = { 0, 2, 3 };
        /* An FXCH in the next block can not pair */
        const int splits = (rows[i].steps[1].escape == 0xd9) ? 1 : 2;

        for (int j = 0; j < 3; j++) {
            for (int split = 0; split < splits; split++) {
                int got = run_row(i, precision[j], split);

                cases++;
                if (got != rows[i].clocks[j]) {
                    printf("FAIL %i times %s, precision control %i%s = %i clocks, expected %i\n",
                           rows[i].times, rows[i].text, precision[j], split ? ", in two blocks" : "", got, rows[i].clocks[j]);
                    failures++;
                }
            }
        }
    }

    /* A multiply begins 3 clocks before the FDIV ends, a divide of integers one
       clock behind its start. A 0F is decoded meanwhile */
    for (int i = 0; i < (int) (sizeof(integers) / sizeof(integers[0])); i++) {
        const int expected = run_integer(i, 0) + (integers[i].waits ? (integers[i].prefix ? 34 : 35) : 0);
        const int got      = run_integer(i, 1);

        cases++;
        if (got != expected) {
            printf("FAIL FDIV ; %s = %i clocks, expected %i\n", integers[i].text, got, expected);
            failures++;
        }
    }

    /* An FMUL begins one clock behind an FADD, and two behind another FMUL */
    for (int i = 0; i < (int) (sizeof(fmuls) / sizeof(fmuls[0])); i++) {
        for (int saved = 0; saved < 2; saved++) {
            const int fadd = run_fmul(i, fmuls[i].fadd, saved);
            const int fmul = run_fmul(i, fmuls[i].fmul, saved);

            cases++;
            if (fadd != 2 || fmul != 3) {
                printf("FAIL %s ; FMUL m32%s = %i clocks, expected 3, and %i with FADD first, expected 2\n",
                       fmuls[i].text, saved ? ", state taken and put back" : "", fmul, fadd);
                failures++;
            }
        }
    }

    /* Behind a load only the register with the quotient is waited for */
    for (int from = 0; from < 7; from++) {
        for (int with = 1; with < 8; with++) {
            const int expected = (with == from + 1) ? 40 : 39;
            const int got      = run_load(from, with);

            cases++;
            if (got != expected) {
                printf("FAIL FDIV ; FXCH ST(%i) ; FLD m32 ; FCOM ST(%i) = %i clocks, expected %i\n", from, with, got, expected);
                failures++;
            }
        }
    }

    /* FADD and FXCH end a block. The NEG that begins another does not wait for
       that pair */
    codegen_timing_pentium.load(NULL);
    codegen_timing_pentium.block_start();
    feed(0xd8, 0xc1);
    feed(0xd9, 0xca);
    codegen_timing_pentium.block_end();
    codegen_block_cycles = 0;
    codegen_timing_pentium.block_start();
    codegen_timing_pentium.start();
    codegen_timing_pentium.opcode(0xf7, 0xdf, 0x300, 0);
    codegen_timing_pentium.block_end();
    cases++;
    if (codegen_block_cycles != 1) {
        printf("FAIL NEG in the block behind FADD ; FXCH = %i clocks, expected 1\n", codegen_block_cycles);
        failures++;
    }

    printf("x87 clocks: %i cases, %i failure(s)\n", cases, failures);
    return !!failures;
}
