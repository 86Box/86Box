/*
 * 86Box    A hypervisor and IBM PC system emulator that specializes in
 *          running old operating systems and software designed for IBM
 *          PC systems and compatibles from 1981 through fairly recent
 *          system designs based on the PCI bus.
 *
 *          This file is part of the 86Box distribution.
 *
 *          MMX on the Pentium MMX: pairs, waits and the change from and to
 *          x87.
 *
 *          A memory operand costs nothing. The result of a multiply is ready
 *          after 3 clocks, and a store waits 1 more for any result. Two
 *          shifts, packs or unpacks do not pair, nor do two multiplies.
 *
 *          EMMS takes 1 clock. The first MMX instruction behind x87 starts
 *          up to 14 clocks before that is over and takes 38 more, the first
 *          x87 one behind MMX takes 58 more, less what EMMS takes off
 *          (measured on a Pentium MMX). The timing model has the clocks of
 *          the instructions and the wait for the x87, x87_to_mmx() and
 *          x87_from_mmx() have those of the change. That the recompiler
 *          charges them where the interpreter does is outside this test.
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
int         timing_lock = 16; /* the price at 233 MHz */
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

typedef struct {
    const char *text;
    int         clocks;
    uint8_t     bytes[32]; /* a 0 ends them */
} round_t;

/* The length of the instructions used here: the opcode, a ModR/M, and behind
   it a SIB, a displacement or an immediate. BSWAP and x87 have no ModR/M of
   their own */
static int
length(const uint8_t *p)
{
    const int prefix = (p[0] == 0x0f);
    const int modrm  = p[1 + prefix];
    int       len    = prefix + 2;

    if ((prefix && ((p[1] & 0xf8) == 0xc8)) || ((p[0] & 0xf8) == 0xd8))
        return 2;
    if (prefix && (p[1] == 0x77))
        return 2;
    if ((modrm & 0xc7) == 0x05)
        len += 4;
    if ((modrm & 0xc7) == 0x84)
        len += 5;
    if (prefix && (p[1] >= 0x71) && (p[1] <= 0x73))
        len++;
    return len;
}

static void
next_block(void)
{
    codegen_timing_state_t state;

    codegen_timing_pentium.block_end();
    codegen_timing_pentium.save(&state);
    codegen_timing_pentium.load(NULL);
    codegen_timing_pentium.load(&state);
    codegen_timing_pentium.block_start();
}

static void
emit(const uint8_t *p, int cut)
{
    while (*p) {
        uint32_t next;
        int      len;

        codegen_timing_pentium.start();
        for (; (*p == 0x26) || (*p == 0xf0); p++) {
            memcpy(&next, p + 1, 4);
            codegen_timing_pentium.prefix(*p, next);
        }
        len = length(p);
        memcpy(&next, p + 1, 4);
        if ((p[0] == 0x0f) || ((p[0] & 0xf8) == 0xd8)) {
            codegen_timing_pentium.prefix(p[0], next);
            codegen_timing_pentium.opcode(p[1], (p[0] == 0x0f) ? (next >> 8) : next, 0x300, 0);
        } else
            codegen_timing_pentium.opcode(p[0], next, 0x300, 0);
        p += len;
        if (cut)
            next_block();
    }
}

/* The clocks of a round in a long row of them. With cut 1, each round is a block
   of its own, with 2 each instruction */
static int
round_clocks(const uint8_t *bytes, int cut)
{
    int clocks[2];

    for (int i = 0; i < 2; i++) {
        codegen_block_cycles = 0;
        codegen_timing_pentium.load(NULL);
        codegen_timing_pentium.block_start();
        for (int c = 0; c < (i + 1) * 16; c++) {
            emit(bytes, cut == 2);
            if (cut == 1)
                next_block();
        }
        codegen_timing_pentium.block_end();
        clocks[i] = codegen_block_cycles;
    }

    return (clocks[1] - clocks[0]) / 16;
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

#define BSWAP 0x0f, 0xcf /* 1 clock, does not pair: the next one goes into U */

/* Measured on a Pentium MMX, unless marked */
static const round_t rounds[] = {
    { "BSWAP ; PADDW MM0,MM1 ; PADDW MM2,MM3", 2, { BSWAP, 0x0f, 0xfd, 0xc1, 0x0f, 0xfd, 0xd3 } },
    { "BSWAP ; PADDW MM0,MM1 ; PADDW MM2,MM0", 3, { BSWAP, 0x0f, 0xfd, 0xc1, 0x0f, 0xfd, 0xd0 } },
    { "BSWAP ; PADDW MM0,MM1 ; PADDW MM1,MM3", 2, { BSWAP, 0x0f, 0xfd, 0xc1, 0x0f, 0xfd, 0xcb } },
    { "BSWAP ; PADDB MM0,MM1 ; MOVQ MM0,MM3", 3, { BSWAP, 0x0f, 0xfc, 0xc1, 0x0f, 0x6f, 0xc3 } },
    { "PADDW MM0,MM1", 1, { 0x0f, 0xfd, 0xc1 } },

    /* One shifter, one multiplier */
    { "PSLLW MM0,1 ; PSLLW MM2,1", 2, { 0x0f, 0x71, 0xf0, 0x01, 0x0f, 0x71, 0xf2, 0x01 } },
    { "BSWAP ; PSLLW MM0,1 ; PACKSSWB MM2,MM4", 3, { BSWAP, 0x0f, 0x71, 0xf0, 0x01, 0x0f, 0x63, 0xd4 } },
    { "BSWAP ; PACKSSWB MM0,MM4 ; PUNPCKLBW MM2,MM4", 3, { BSWAP, 0x0f, 0x63, 0xc4, 0x0f, 0x60, 0xd4 } },
    { "BSWAP ; PSLLW MM0,1 ; PADDW MM2,MM3", 2, { BSWAP, 0x0f, 0x71, 0xf0, 0x01, 0x0f, 0xfd, 0xd3 } },
    { "BSWAP ; PADDW MM0,MM1 ; PSLLW MM2,1", 2, { BSWAP, 0x0f, 0xfd, 0xc1, 0x0f, 0x71, 0xf2, 0x01 } },
    { "BSWAP ; PMULHW MM0,MM1 ; PMADDWD MM2,MM3", 3, { BSWAP, 0x0f, 0xe5, 0xc1, 0x0f, 0xf5, 0xd3 } },

    /* A result of a multiply is ready after 3 clocks */
    { "PMULLW MM0,MM1", 3, { 0x0f, 0xd5, 0xc1 } },
    { "PMULLW MM0,[mem]", 3, { 0x0f, 0xd5, 0x05, 1, 1, 1, 1 } },
    { "BSWAP ; PMULLW MM0,MM3 ; PADDW MM0,MM1", 5, { BSWAP, 0x0f, 0xd5, 0xc3, 0x0f, 0xfd, 0xc1 } },
    { "BSWAP ; PMULLW MM0,MM3 ; BSWAP ; PADDW MM0,MM1", 5, { BSWAP, 0x0f, 0xd5, 0xc3, BSWAP, 0x0f, 0xfd, 0xc1 } },
    { "PMULLW MM0,MM7 ; PMULLW MM1,MM7 ; PMULLW MM2,MM7 ; PMULLW MM3,MM7", 4,
      { 0x0f, 0xd5, 0xc7, 0x0f, 0xd5, 0xcf, 0x0f, 0xd5, 0xd7, 0x0f, 0xd5, 0xdf } },

    /* A store, or MOVD to a register, waits 1 clock for the result */
    { "PADDW MM0,MM1 ; MOVQ [mem],MM0", 2, { 0x0f, 0xfd, 0xc1, 0x0f, 0x7f, 0x05, 1, 1, 1, 1 } },
    { "BSWAP ; PADDW MM0,MM3 ; MOVQ [mem],MM0", 4, { BSWAP, 0x0f, 0xfd, 0xc3, 0x0f, 0x7f, 0x05, 1, 1, 1, 1 } },
    { "PADDW MM0,MM1 ; MOVD EAX,MM0", 2, { 0x0f, 0xfd, 0xc1, 0x0f, 0x7e, 0xc0 } },
    /* Not measured, but so in Intel's manual (242816) */
    { "BSWAP ; PMULLW MM0,MM3 ; MOVQ [mem],MM0", 6, { BSWAP, 0x0f, 0xd5, 0xc3, 0x0f, 0x7f, 0x05, 1, 1, 1, 1 } },

    /* Not measured in this form: the shifts by a number, and which register each
       one reads and writes */
    { "PSRAD MM0,1 ; PSRAD MM2,1", 2, { 0x0f, 0x72, 0xe0, 0x01, 0x0f, 0x72, 0xe2, 0x01 } },
    { "PSRLQ MM0,1 ; PSRLQ MM2,1", 2, { 0x0f, 0x73, 0xd0, 0x01, 0x0f, 0x73, 0xd2, 0x01 } },
    { "BSWAP ; PSLLW MM0,1 ; PADDW MM1,MM0", 3, { BSWAP, 0x0f, 0x71, 0xf0, 0x01, 0x0f, 0xfd, 0xc8 } },
    { "BSWAP ; PSRAD MM0,1 ; PADDW MM1,MM0", 3, { BSWAP, 0x0f, 0x72, 0xe0, 0x01, 0x0f, 0xfd, 0xc8 } },
    { "BSWAP ; PSRLQ MM0,1 ; PADDW MM1,MM0", 3, { BSWAP, 0x0f, 0x73, 0xd0, 0x01, 0x0f, 0xfd, 0xc8 } },
    { "BSWAP ; PMULLW MM0,MM3 ; PSRLW MM0,1", 5, { BSWAP, 0x0f, 0xd5, 0xc3, 0x0f, 0x71, 0xd0, 0x01 } },
    { "BSWAP ; PMULLW MM0,MM3 ; MOVQ MM1,MM0", 5, { BSWAP, 0x0f, 0xd5, 0xc3, 0x0f, 0x6f, 0xc8 } },
    { "BSWAP ; PMULLW MM0,MM3 ; MOVQ MM1,MM0 (7F)", 5, { BSWAP, 0x0f, 0xd5, 0xc3, 0x0f, 0x7f, 0xc1 } },
    { "BSWAP ; MOVQ MM1,MM0 (7F) ; PADDW MM2,MM1", 3, { BSWAP, 0x0f, 0x7f, 0xc1, 0x0f, 0xfd, 0xd1 } },
    { "BSWAP ; MOVD MM0,EAX ; PADDW MM1,MM0", 3, { BSWAP, 0x0f, 0x6e, 0xc0, 0x0f, 0xfd, 0xc8 } },
    { "BSWAP ; MOVD MM0,[mem] ; PADDW MM1,MM0", 3, { BSWAP, 0x0f, 0x6e, 0x05, 1, 1, 1, 1, 0x0f, 0xfd, 0xc8 } },
    { "BSWAP ; MOVQ MM0,[mem] ; PADDW MM1,MM0", 3, { BSWAP, 0x0f, 0x6f, 0x05, 1, 1, 1, 1, 0x0f, 0xfd, 0xc8 } },
    { "BSWAP ; PADDW MM0,MM3 ; MOVD [mem],MM0", 4, { BSWAP, 0x0f, 0xfd, 0xc3, 0x0f, 0x7e, 0x05, 1, 1, 1, 1 } },
    /* The 5 in the ModR/M of [mem] is not MM5 */
    { "BSWAP ; PMULLW MM5,MM3 ; PADDW MM0,[mem]", 3, { BSWAP, 0x0f, 0xd5, 0xeb, 0x0f, 0xfd, 0x05, 1, 1, 1, 1 } },
    /* The one in V has to wait */
    { "PMULLW MM0,MM3 ; BSWAP ; MOV EAX,EDX ; PADDW MM0,MM1", 4,
      { 0x0f, 0xd5, 0xc3, BSWAP, 0x8b, 0xc2, 0x0f, 0xfd, 0xc1 } },

    /* Assumed: a wait for a product goes on during a slow instruction, a prefix,
       a wait for an address and a lock, which costs its whole price */
    { "BSWAP ; PMULLW MM0,MM3 ; MOVSX EAX,DX ; PADDW MM0,MM1", 6,
      { BSWAP, 0x0f, 0xd5, 0xc3, 0x0f, 0xbf, 0xc2, 0x0f, 0xfd, 0xc1 } },
    { "BSWAP ; PMULLW MM0,MM3 ; ES: BSWAP ; PADDW MM0,MM1", 5,
      { BSWAP, 0x0f, 0xd5, 0xc3, 0x26, BSWAP, 0x0f, 0xfd, 0xc1 } },
    { "BSWAP ; PMULLW MM0,MM3 ; PADDW MM0,ES:[mem]", 5,
      { BSWAP, 0x0f, 0xd5, 0xc3, 0x26, 0x0f, 0xfd, 0x05, 1, 1, 1, 1 } },
    { "BSWAP ; PMULLW MM0,MM3 ; MOV EBX,EDX ; PADDW MM0,[EBX]", 5,
      { BSWAP, 0x0f, 0xd5, 0xc3, 0x8b, 0xda, 0x0f, 0xfd, 0x03 } },
    { "PMULLW MM0,MM3 ; LOCK ADD [mem],EAX ; PADDW MM0,MM1", 22,
      { 0x0f, 0xd5, 0xc3, 0xf0, 0x01, 0x05, 1, 1, 1, 1, 0x0f, 0xfd, 0xc1 } },

    /* Memory and integer registers: no clock more, U pipe only, and no integer
       instruction behind it in V */
    { "PADDW MM0,[mem]", 1, { 0x0f, 0xfd, 0x05, 1, 1, 1, 1 } },
    { "MOVQ [mem],MM0", 1, { 0x0f, 0x7f, 0x05, 1, 1, 1, 1 } },
    { "BSWAP ; MOVQ MM0,[mem] ; PADDW MM2,MM1", 2, { BSWAP, 0x0f, 0x6f, 0x05, 1, 1, 1, 1, 0x0f, 0xfd, 0xd1 } },
    { "BSWAP ; PADDW MM0,[EBX+ECX*2+disp32] ; PADDW MM2,MM3", 2,
      { BSWAP, 0x0f, 0xfd, 0x84, 0x4b, 1, 1, 1, 1, 0x0f, 0xfd, 0xd3 } },
    { "BSWAP ; PADDW MM0,MM1 ; MOVQ MM2,[mem]", 3, { BSWAP, 0x0f, 0xfd, 0xc1, 0x0f, 0x6f, 0x15, 1, 1, 1, 1 } },
    { "BSWAP ; PADDB MM0,MM1 ; MOVD ECX,MM3", 3, { BSWAP, 0x0f, 0xfc, 0xc1, 0x0f, 0x7e, 0xd9 } },
    { "BSWAP ; MOVQ MM0,[mem] ; MOV EBX,EDX", 3, { BSWAP, 0x0f, 0x6f, 0x05, 1, 1, 1, 1, 0x8b, 0xda } },
    { "BSWAP ; MOVD MM0,EAX ; MOV ECX,EBP", 3, { BSWAP, 0x0f, 0x6e, 0xc0, 0x8b, 0xcd } },
    { "BSWAP ; MOVD EAX,MM0 ; PADDW MM2,MM3", 2, { BSWAP, 0x0f, 0x7e, 0xc0, 0x0f, 0xfd, 0xd3 } },
    { "BSWAP ; PADDW MM0,MM1 ; MOV EBX,EDX", 2, { BSWAP, 0x0f, 0xfd, 0xc1, 0x8b, 0xda } },
    { "BSWAP ; MOV EAX,EDX ; PADDW MM2,MM1", 2, { BSWAP, 0x8b, 0xc2, 0x0f, 0xfd, 0xd1 } },
    { "BSWAP ; MOV EAX,EDX ; MOVQ MM2,[mem]", 3, { BSWAP, 0x8b, 0xc2, 0x0f, 0x6f, 0x15, 1, 1, 1, 1 } }
};

/* Every opcode with a ModR/M but the shifts by a number, and the clocks of two
   that are free of each other, registers only, in a long row */
#define PLAIN    1
#define INTEGER  2 /* MOVD from or to an integer register, U pipe only */
#define SHIFT    2 /* also packs and unpacks */
#define MULTIPLY 3 /* the next round waits for the product */

static const struct {
    uint8_t opcode;
    uint8_t pair;
} opcodes[] = {
    { 0x60, SHIFT }, { 0x61, SHIFT }, { 0x62, SHIFT }, { 0x63, SHIFT },
    { 0x64, PLAIN }, { 0x65, PLAIN }, { 0x66, PLAIN }, { 0x67, SHIFT },
    { 0x68, SHIFT }, { 0x69, SHIFT }, { 0x6a, SHIFT }, { 0x6b, SHIFT },
    { 0x6e, INTEGER }, { 0x6f, PLAIN }, { 0x74, PLAIN }, { 0x75, PLAIN },
    { 0x76, PLAIN }, { 0x7e, INTEGER }, { 0x7f, PLAIN },
    { 0xd1, SHIFT }, { 0xd2, SHIFT }, { 0xd3, SHIFT }, { 0xd5, MULTIPLY },
    { 0xd8, PLAIN }, { 0xd9, PLAIN }, { 0xdb, PLAIN }, { 0xdc, PLAIN },
    { 0xdd, PLAIN }, { 0xdf, PLAIN }, { 0xe1, SHIFT }, { 0xe2, SHIFT },
    { 0xe5, MULTIPLY }, { 0xe8, PLAIN }, { 0xe9, PLAIN }, { 0xeb, PLAIN },
    { 0xec, PLAIN }, { 0xed, PLAIN }, { 0xef, PLAIN }, { 0xf1, SHIFT },
    { 0xf2, SHIFT }, { 0xf3, SHIFT }, { 0xf5, MULTIPLY }, { 0xf8, PLAIN },
    { 0xf9, PLAIN }, { 0xfa, PLAIN }, { 0xfc, PLAIN }, { 0xfd, PLAIN },
    { 0xfe, PLAIN }
};

/* An x87 instruction, BSWAPs and one that changes to MMX, which ends its block.
   Measured with the x87 in 64 bits.
   Here without the 38 clocks of the change, which x87_to_mmx() charges. Another
   FDIV behind them has nothing left to wait for */
static const struct {
    const char *text;
    int         clocks;
    uint8_t     x87[3];
    int         bswaps;
    uint8_t     mmx[4];
} behind_x87[] = {
    { "FDIV ; PADDW",            64 - 38,  { 0xd8, 0xf1 }, 0,  { 0x0f, 0xfd, 0xc1 } },
    { "FDIV ; EMMS",             64 - 38,  { 0xd8, 0xf1 }, 0,  { 0x0f, 0x77 }       },
    { "FDIV ; 20 BSWAP ; PADDW", 64 - 38,  { 0xd8, 0xf1 }, 20, { 0x0f, 0xfd, 0xc1 } },
    { "FDIV ; 38 BSWAP ; PADDW", 78 - 38,  { 0xd8, 0xf1 }, 38, { 0x0f, 0xfd, 0xc1 } }, /* the chip: 79 */
    { "FSQRT ; PADDW",           95 - 38,  { 0xd9, 0xfa }, 0,  { 0x0f, 0xfd, 0xc1 } },
    { "FADD ; PADDW",            2,        { 0xd8, 0xc1 }, 0,  { 0x0f, 0xfd, 0xc1 } }
};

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
    check("The block", "PADDW ; EMMS before FLDZ", run("MF"), 2);

    for (size_t i = 0; i < sizeof(rounds) / sizeof(rounds[0]); i++)
        check("A round", rounds[i].text, round_clocks(rounds[i].bytes, 0), rounds[i].clocks);

    for (size_t i = 0; i < sizeof(opcodes) / sizeof(opcodes[0]); i++) {
        const uint8_t op     = opcodes[i].opcode;
        const int     u_only = (op == 0x6e) || (op == 0x7e);
        uint8_t       load[64]  = { 0 };
        uint8_t       after[64] = { 0 };
        uint8_t       regs[64]  = { 0 };
        char          what[8];

        snprintf(what, sizeof(what), "0F %02X", op);
        check("Two", what, round_clocks((const uint8_t[32]) { 0x0f, op, 0xc1, 0x0f, op, 0xd3 }, 0), opcodes[i].pair);

        /* Behind BSWAP: with memory and then PADDW MM6,MM5, the two the other
           way round, and that with registers only. Four rounds with a register
           each, so that none waits for a product */
        for (uint8_t c = 0; c < 4; c++) {
            const uint8_t reg = c << 3;

            memcpy(&load[c * 12], (const uint8_t[]) { BSWAP, 0x0f, op, 0x05 | reg, 1, 1, 1, 1, 0x0f, 0xfd, 0xf5 }, 12);
            memcpy(&after[c * 12], (const uint8_t[]) { BSWAP, 0x0f, 0xfd, 0xf5, 0x0f, op, 0x05 | reg, 1, 1, 1, 1 }, 12);
            memcpy(&regs[c * 8], (const uint8_t[]) { BSWAP, 0x0f, 0xfd, 0xf5, 0x0f, op, 0xc4 | reg }, 8);
        }
        check("4 rounds from memory, then PADDW,", what, round_clocks(load, 0), 4 * 2);
        check("4 rounds of PADDW, then memory,", what, round_clocks(after, 0), 4 * 3);
        check("4 rounds of PADDW, then registers,", what, round_clocks(regs, 0), 4 * (u_only ? 3 : 2));

        /* With memory and with registers, a shift or a multiply behind it: a
           clock more if both need the same unit */
        for (int c = 0; c < 4; c++) {
            const int     multiply = c & 2;
            const int     same     = multiply ? (opcodes[i].pair == MULTIPLY) : ((opcodes[i].pair == SHIFT) && !u_only);
            const uint8_t second   = multiply ? 0xd5 : 0xf1;
            uint8_t       row[64]  = { 0 };

            for (uint8_t reg = 0; reg < 4; reg++) {
                const uint8_t modrm = (reg << 3) | ((c & 1) ? (0xc0 | reg) : 0x03);

                memcpy(&row[reg * 8], (const uint8_t[]) { BSWAP, 0x0f, op, modrm, 0x0f, second, 0xe4 | (reg << 3) | reg }, 8);
            }
            check(multiply ? "4 rounds, then PMULLW," : "4 rounds, then PSLLW,", what, round_clocks(row, 0), 4 * (2 + same));
        }
    }

    for (uint8_t reg = 0; reg < 8; reg++) {
        const uint8_t both = 0xc0 | (reg << 3) | reg;
        char          what[8];

        snprintf(what, sizeof(what), "MM%i", reg);
        check("BSWAP ; PADDW ; PADDW", what, round_clocks((const uint8_t[32]) { BSWAP, 0x0f, 0xfd, both, 0x0f, 0xfd, both }, 0), 3);
        check("BSWAP ; PMULLW ; MOVQ to memory", what,
              round_clocks((const uint8_t[32]) { BSWAP, 0x0f, 0xd5, both, 0x0f, 0x7f, 0x05 | (reg << 3), 1, 1, 1, 1 }, 0), 6);
        check("A block with PMULLW", what, round_clocks((const uint8_t[32]) { 0x0f, 0xd5, both }, 1), 3);
    }

    /* The last instruction of a block pays its wait for an address */
    check("A block", "MOV EBX,EDX ; PADDW MM0,[EBX]",
          round_clocks((const uint8_t[32]) { 0x8b, 0xda, 0x0f, 0xfd, 0x03 }, 1), 3);

    /* A wait for an MMX register goes on in the next block, one for the x87
       does not */
    check("A block", "PMULLW MM0,MM1", round_clocks((const uint8_t[32]) { 0x0f, 0xd5, 0xc1 }, 1), 3);
    check("A block", "PMULLW MM0,MM1 ; BSWAP ; MOV EAX,EDX",
          round_clocks((const uint8_t[32]) { 0x0f, 0xd5, 0xc1, BSWAP, 0x8b, 0xc2 }, 1), 3);
    check("Blocks", "PMULLW MM0,MM3, MOV EAX,EDX", round_clocks((const uint8_t[32]) { 0x0f, 0xd5, 0xc3, 0x8b, 0xc2 }, 2), 3);
    check("A block", "PMULLW MM0,MM1 ; FADD", round_clocks((const uint8_t[32]) { 0x0f, 0xd5, 0xc1, 0xd8, 0xc1 }, 1), 3);
    check("Blocks", "FSQRT, PADDW", round_clocks((const uint8_t[32]) { 0xd9, 0xfa, 0x0f, 0xfd, 0xc1 }, 2), 2);

    /* An integer instruction held back at the end of a block takes nothing off
       the MMX in front of it */
    check("A block", "PMULLW MM0,MM1 ; PADDW MM0,MM1 ; MOV EAX,EDX ; MOV ECX,ESI",
          round_clocks((const uint8_t[32]) { 0x0f, 0xd5, 0xc1, 0x0f, 0xfd, 0xc1, 0x8b, 0xc2, 0x8b, 0xce }, 1), 5);
    check("A block", "FDIV ; EMMS ; MOV EAX,EDX",
          round_clocks((const uint8_t[32]) { 0xd8, 0xf1, 0x0f, 0x77, 0x8b, 0xc2 }, 1), 64 - 38 + 1);

    /* The x87 runs on during a lock too (assumed) */
    check("A block", "FDIV ; LOCK ADD [mem],EAX ; PADDW",
          round_clocks((const uint8_t[32]) { 0xd8, 0xf1, 0xf0, 0x01, 0x05, 1, 1, 1, 1, 0x0f, 0xfd, 0xc1 }, 1), 64 - 38);

    /* Neither LOCK nor a prefix that no clock hides goes into the V pipe */
    check("A block", "MOVSX EAX,DX ; MOV ECX,ESI ; LOCK ADD [mem],EAX",
          round_clocks((const uint8_t[32]) { 0x0f, 0xbf, 0xc2, 0x8b, 0xce, 0xf0, 0x01, 0x05, 1, 1, 1, 1 }, 1), 24);
    check("A block", "MOV EAX,EDX ; ES: MOV ECX,ESI",
          round_clocks((const uint8_t[32]) { 0x8b, 0xc2, 0x26, 0x8b, 0xce }, 1), 3);

    for (size_t i = 0; i < sizeof(behind_x87) / sizeof(behind_x87[0]); i++) {
        uint8_t bytes[96] = { 0 };
        int     n         = 2;

        memcpy(bytes, behind_x87[i].x87, 2);
        for (int c = 0; c < behind_x87[i].bswaps; c++, n += 2)
            memcpy(&bytes[n], (const uint8_t[]) { BSWAP }, 2);
        memcpy(&bytes[n], behind_x87[i].mmx, 4);
        check("A block", behind_x87[i].text, round_clocks(bytes, 1), behind_x87[i].clocks);
    }

    /* The clock behind a pair with FXCH passes for the x87 too, so behind a
       divide it adds nothing (assumed) */
    check("A block", "FDIV ; FXCH ; PADDW",
          round_clocks((const uint8_t[32]) { 0xd8, 0xf1, 0xd9, 0xca, 0x0f, 0xfd, 0xc1 }, 1), 64 - 38);
    check("A block", "FADD ; FXCH ; PADDW",
          round_clocks((const uint8_t[32]) { 0xd8, 0xc1, 0xd9, 0xca, 0x0f, 0xfd, 0xc1 }, 1), 3);

    /* Integer work of more clocks runs beside an x87 instruction as BSWAP does
       (assumed): 20 MOVSX EAX,DX of 3 clocks are longer than an FDIV */
    {
        uint8_t bytes[96] = { 0xd8, 0xf1 };

        for (int c = 0; c < 20; c++)
            memcpy(&bytes[2 + c * 3], (const uint8_t[]) { 0x0f, 0xbf, 0xc2 }, 3);
        memcpy(&bytes[62], (const uint8_t[]) { 0x0f, 0xfd, 0xc1 }, 3);
        check("A block", "FDIV ; 20 MOVSX ; PADDW", round_clocks(bytes, 1), 1 + 20 * 3 + 1);
    }

    for (size_t i = 0; i < sizeof(mixed) / sizeof(mixed[0]); i++) {
        timing_x87_to_mmx = 38;
        check("The changes", mixed[i].code, changes(mixed[i].code), mixed[i].clocks);
        timing_x87_to_mmx = 0; /* every other processor */
        check("Without a cost, the changes", mixed[i].code, changes(mixed[i].code), 0);
    }

    printf("Pentium MMX: %i failure(s)\n", failures);
    return !!failures;
}
