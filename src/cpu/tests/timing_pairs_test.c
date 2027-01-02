/*
 * 86Box    A hypervisor and IBM PC system emulator that specializes in
 *          running old operating systems and software designed for IBM
 *          PC systems and compatibles from 1981 through fairly recent
 *          system designs based on the PCI bus.
 *
 *          This file is part of the 86Box distribution.
 *
 *          Register dependencies between two instructions, per timing
 *          model.
 *
 *          timing_regression.c shows what a table change does to whole
 *          blocks and has no right answer. This holds the shared dependency
 *          tables to answers that do exist: which register an instruction
 *          writes, and whether the next instruction waits on it. Each case
 *          is a pair run through a model's codegen_timing_t vtable, the
 *          same calls the recompiler makes, and compared against a second
 *          pair whose figure is known to be right.
 *
 *          SETcc r/m8 (0F 90-9F) writes one byte register. Every model
 *          derives byte width from the opcode's parity, which says nothing
 *          in the 0F map, so an odd SETcc has to be marked to decode
 *          AH..BH rather than ESP..EDI. The mask is checked directly for
 *          every SETcc register form in the extended tables, and each model
 *          is checked to time an odd SETcc exactly as the even one next to
 *          it.
 *
 *          A memory operand is addressed through one or two registers, and
 *          several models wait for one that was just written. The mask is
 *          checked for every 16-bit and SIB form, and each model is checked
 *          to wait for the registers of the form, and for no other, as it
 *          does for [reg] with 32 bits. A model that holds an instruction
 *          back to pair it must charge its wait once, whether it pairs or
 *          not.
 *
 *          Runs headless. No VM, no hardware.
 *
 * Authors: skiretic.
 *
 *          Copyright 2026 skiretic.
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

int codegen_block_cycles = 0;

/* Read by the K5 model; cpu.c is not linked here. Real mode. */
uint16_t cpu_cur_status = 0;

void
fatal(const char *fmt, ...)
{
    va_list ap;

    va_start(ap, fmt);
    vfprintf(stderr, fmt, ap);
    va_end(ap);
    exit(2);
}

/* ------------------------------------------------------------------ */
/* Machine state the models read                                       */
/* ------------------------------------------------------------------ */

/* The 486DX2 bus figures timing_regression.c fixes, for the same reason:
   every case compares two pairs on one model, so they cancel out. */
int timing_rr  = 1;
int timing_rm  = 2;
int timing_mr  = 3;
int timing_mm  = 3;
int timing_int = 4;
int timing_bnt = 1;
/* A Pentium MMX 233's */
int timing_lock = 16;

cpu_state_t cpu_state;
uint32_t    pccache;
uint8_t    *pccache2;

static CPU  harness_cpu;
CPU        *cpu_s = &harness_cpu;

int
cpu_has_feature(UNUSED(int feature))
{
    return 0;
}

static uint8_t pccache_backing[4096];

uint8_t *
getpccache(UNUSED(uint32_t a))
{
    return pccache_backing;
}

int codegen_timing_peek      = 0;
int mem_a20_reset_line       = 0;
int mem_a20_reset_line_fetch = 0;

uint8_t
readmembl_nh(UNUSED(uint32_t addr))
{
    return 0;
}

/* ------------------------------------------------------------------ */
/* The models                                                          */
/* ------------------------------------------------------------------ */

static const struct {
    const char       *name;
    codegen_timing_t *timing;
    int               cpu_type;
} models[] = {
    {  "486",       &codegen_timing_486,      CPU_i486DX      },
    {  "pentium",   &codegen_timing_pentium,  CPU_PENTIUM     },
    {  "686",       &codegen_timing_686,      CPU_Cx6x86      },
    {  "p6",        &codegen_timing_p6,       CPU_PENTIUMPRO  },
    {  "k6",        &codegen_timing_k6,       CPU_K6          },
    {  "winchip",   &codegen_timing_winchip,  CPU_WINCHIP     },
    {  "winchip2",  &codegen_timing_winchip2, CPU_WINCHIP2    },
    {  "k5",        &codegen_timing_k5,       CPU_K5          },
};

#define NR_MODELS ((int) (sizeof(models) / sizeof(models[0])))

/* ------------------------------------------------------------------ */
/* Running a pair                                                      */
/* ------------------------------------------------------------------ */

#define BLOCK_BASE 0x1000
#define OP_32      0x300

static uint8_t image[BLOCK_BASE + 64];

static uint32_t
read32(uint32_t addr)
{
    return image[addr] | ((uint32_t) image[addr + 1] << 8) | ((uint32_t) image[addr + 2] << 16)
        | ((uint32_t) image[addr + 3] << 24);
}

/* The K5 model reads an operand byte past fetchdat's bytes from the code, as
   it does in the emulator: here from the image (cs is 0). */
uint8_t
codegen_peekb(uint32_t addr)
{
    return (addr < sizeof(image)) ? image[addr] : 0;
}

typedef struct {
    int     len;
    uint8_t bytes[8];
} insn_t;

/* Feed one instruction at addr to the model, the way the recompiler does: a
   0F goes through the prefix hook and the byte after it is the opcode. */
static uint32_t
feed(const codegen_timing_t *timing, uint32_t addr, const insn_t *ins, int op_32)
{
    timing->start();
    if (image[addr] == 0x0f) {
        timing->prefix(0x0f, read32(addr + 1));
        timing->opcode(image[addr + 1], read32(addr + 2), op_32, addr + 2);
    } else
        timing->opcode(image[addr], read32(addr + 1), op_32, addr + 1);
    return addr + ins->len;
}

/* The cycles one model charges for three instructions as one block. */
static int
run_three(int m, int cpu_type, const insn_t *first, const insn_t *second, const insn_t *third, int op_32)
{
    const codegen_timing_t *timing = models[m].timing;
    uint32_t                addr   = BLOCK_BASE;

    memset(image, 0x90, sizeof(image));
    memcpy(&image[BLOCK_BASE], first->bytes, first->len);
    memcpy(&image[BLOCK_BASE + first->len], second->bytes, second->len);
    memcpy(&image[BLOCK_BASE + first->len + second->len], third->bytes, third->len);

    harness_cpu.cpu_type = cpu_type;
    k5_model_1_2 = 0;

    /* Some models keep the registers of the block before. */
    if (timing->load)
        timing->load(NULL);
    codegen_block_cycles = 0;
    timing->block_start();
    addr = feed(timing, addr, first, op_32);
    addr = feed(timing, addr, second, op_32);
    if (third->len)
        (void) feed(timing, addr, third, op_32);
    timing->block_end();

    return codegen_block_cycles;
}

/* The same for two. */
static int
run_pair(int m, int cpu_type, const insn_t *first, const insn_t *second, int op_32)
{
    static const insn_t none = { 0 };

    return run_three(m, cpu_type, first, second, &none, op_32);
}

static const char *reg8_names[8]  = { "AL", "CL", "DL", "BL", "AH", "CH", "DH", "BH" };
static const char *reg32_names[8] = { "EAX", "ECX", "EDX", "EBX", "ESP", "EBP", "ESI", "EDI" };

/* MOV EAX,[reg], in the shortest form that addresses through reg alone. */
static insn_t
load_through(int reg)
{
    insn_t ins = { 0 };

    ins.bytes[0] = 0x8b;
    if (reg == 4) { /* [ESP] needs a SIB byte */
        ins.bytes[1] = 0x04;
        ins.bytes[2] = 0x24;
        ins.len      = 3;
    } else if (reg == 5) { /* [EBP] needs a displacement */
        ins.bytes[1] = 0x45;
        ins.bytes[2] = 0x00;
        ins.len      = 3;
    } else {
        ins.bytes[1] = (uint8_t) reg;
        ins.len      = 2;
    }
    return ins;
}

static int failures;

static void
fail(const char *fmt, ...)
{
    va_list ap;

    va_start(ap, fmt);
    vprintf(fmt, ap);
    va_end(ap);
    failures++;
}

/* ------------------------------------------------------------------ */
/* The Pentium                                                         */
/* ------------------------------------------------------------------ */

typedef struct {
    const char *text;
    insn_t      ins[2];
    int         clocks;
} priced_t;

/* An instruction with LOCK, 0F or both in front of its opcode, or with none */
static void
pentium_feed(uint32_t addr)
{
    const codegen_timing_t *timing = &codegen_timing_pentium;

    timing->start();
    for (; image[addr] == 0xf0 || image[addr] == 0x0f; addr++)
        timing->prefix(image[addr], read32(addr + 1));
    timing->opcode(image[addr], read32(addr + 1), OP_32, addr + 1);
}

/* The cycles of one or two instructions on the Pentium. They stand between
   two CDQ, which pair with nothing and hide the clock of a 0F prefix. */
static int
pentium_clocks(const insn_t *ins)
{
    const codegen_timing_t *timing = &codegen_timing_pentium;
    const insn_t            cdq    = { 1, { 0x99 } };
    const insn_t           *all[4] = { &cdq, &ins[0], &ins[1], &cdq };
    uint32_t                addr   = BLOCK_BASE;

    memset(image, 0x90, sizeof(image));
    for (int i = 0; i < 4; i++) {
        memcpy(&image[addr], all[i]->bytes, all[i]->len);
        addr += all[i]->len;
    }

    harness_cpu.cpu_type = CPU_PENTIUM;
    codegen_block_cycles = 0;
    timing->load(NULL);
    timing->block_start();
    addr = BLOCK_BASE;
    for (int i = 0; i < 4; i++) {
        if (!all[i]->len)
            continue;
        pentium_feed(addr);
        addr += all[i]->len;
    }
    timing->block_end();

    return codegen_block_cycles - 4;
}

static void
check_priced(const char *what, const priced_t *cases, int count)
{
    for (int i = 0; i < count; i++) {
        int clocks = pentium_clocks(cases[i].ins);

        if (clocks != cases[i].clocks)
            fail("FAIL pentium: %s = %i cycles, expected %i\n", cases[i].text, clocks, cases[i].clocks);
    }

    printf("Pentium, %s: %i cases\n", what, count);
}

/* Two instructions pair or not by the registers each one uses, read with its own
   address size: r/m 3 is EBX with 32 bits, BP and DI with 16. MUL is 9 clocks and
   hides the one of the prefix 67h. */
static void
check_pentium_address_sizes(void)
{
    static const struct {
        const char *text;
        insn_t      ins[2];
        int         op_32[2];
        int         clocks;
    } rows[] = {
        { "MOV EBX,[SI] ; MOV ECX,[EBX]",  { { 2, { 0x8b, 0x1c } }, { 2, { 0x8b, 0x0b } } }, { 0x100, 0x300 }, 12 },
        { "MOV EBP,[SI] ; MOV ECX,[EBX]",  { { 2, { 0x8b, 0x2c } }, { 2, { 0x8b, 0x0b } } }, { 0x100, 0x300 }, 10 },
        { "MOV EBX,EDX ; MOV ECX,[BP+DI]", { { 2, { 0x8b, 0xda } }, { 2, { 0x8b, 0x0b } } }, { 0x300, 0x100 }, 10 }
    };
    const codegen_timing_t *timing = &codegen_timing_pentium;

    harness_cpu.cpu_type = CPU_PENTIUM;
    for (int i = 0; i < (int) (sizeof(rows) / sizeof(rows[0])); i++) {
        codegen_block_cycles = 0;
        timing->load(NULL);
        timing->block_start();
        timing->start();
        timing->opcode(0xf7, 0xe1, OP_32, 0); /* MUL ECX */
        for (int c = 0; c < 2; c++) {
            timing->start();
            if (rows[i].op_32[c] != OP_32)
                timing->prefix(0x67, rows[i].ins[c].bytes[0]);
            timing->opcode(rows[i].ins[c].bytes[0], rows[i].ins[c].bytes[1], rows[i].op_32[c], 0);
        }
        timing->block_end();

        if (codegen_block_cycles != rows[i].clocks)
            fail("FAIL pentium: MUL ECX ; %s = %i cycles, expected %i\n", rows[i].text,
                 codegen_block_cycles, rows[i].clocks);
    }

    printf("Pentium, address size of each: %i cases\n", (int) (sizeof(rows) / sizeof(rows[0])));
}

/* Measured on a Pentium MMX, unless marked. Intel's manual has the same
   figures, but 10 for the 32-bit multiply and 4 for a shift or rotate of
   memory by CL. */
static void
check_pentium_clocks(void)
{
    static const priced_t cases[] = {
        { "NOT EBX",                       { { 2, { 0xf7, 0xd3 } } },                                         1 },
        { "NEG BL",                        { { 2, { 0xf6, 0xdb } } },                                         1 },
        { "NOT [ESI]",                     { { 2, { 0xf7, 0x16 } } },                                         3 },
        { "SETZ BL",                       { { 3, { 0x0f, 0x94, 0xc3 } } },                                   1 },
        { "SETZ [ESI]",                    { { 3, { 0x0f, 0x94, 0x06 } } },                                   2 },
        { "SHL EBX,CL",                    { { 2, { 0xd3, 0xe3 } } },                                         4 },
        { "SAR BL,CL",                     { { 2, { 0xd2, 0xfb } } },                                         4 },
        { "ROL [ESI],CL",                  { { 2, { 0xd3, 0x06 } } },                                         5 },
        { "CALL EBX",                      { { 2, { 0xff, 0xd3 } } },                                         2 },
        { "CALL [ESI]",                    { { 2, { 0xff, 0x16 } } },                                         2 },
        { "MUL ECX",                       { { 2, { 0xf7, 0xe1 } } },                                         9 },
        { "IMUL [ESI]",                    { { 2, { 0xf7, 0x2e } } },                                         9 },
        { "IMUL EBX,ECX",                  { { 3, { 0x0f, 0xaf, 0xd9 } } },                                   9 },
        { "IMUL EBX,ECX,5",                { { 3, { 0x6b, 0xd9, 0x05 } } },                                   9 },
        { "MOV EBX,EDI ; SHL EDX,CL",      { { 2, { 0x8b, 0xdf } }, { 2, { 0xd3, 0xe2 } } },                  5 },
        { "SHL EDX,CL ; MOV EBX,EDI",      { { 2, { 0xd3, 0xe2 } }, { 2, { 0x8b, 0xdf } } },                  5 },
        /* No figure of the chip: RCL and RCR add a clock for each step when they
           run, and these are the clocks without the steps */
        { "RCL EDX,CL ; MOV EBX,EDI",      { { 2, { 0xd3, 0xd2 } }, { 2, { 0x8b, 0xdf } } },                  2 },
        { "RCR [ESI],CL ; MOV EBX,EDI",    { { 2, { 0xd3, 0x1e } }, { 2, { 0x8b, 0xdf } } },                  4 },
        { "MOV EBX,EDI ; TEST EDX,1",      { { 2, { 0x8b, 0xdf } }, { 6, { 0xf7, 0xc2, 0x01, 0, 0, 0 } } },   2 },
        { "TEST EDX,1 ; MOV EBX,EDI",      { { 6, { 0xf7, 0xc2, 0x01, 0, 0, 0 } }, { 2, { 0x8b, 0xdf } } },   2 },
        { "TEST BYTE [ESI],1 ; MOV EBX,EDI", { { 3, { 0xf6, 0x06, 0x01 } }, { 2, { 0x8b, 0xdf } } },          3 },
        { "MOV EBX,EDI ; ADD EDX,1",       { { 2, { 0x8b, 0xdf } }, { 3, { 0x83, 0xc2, 0x01 } } },            1 },
        { "MOV EBX,EDI ; ADC EDX,1",       { { 2, { 0x8b, 0xdf } }, { 3, { 0x83, 0xd2, 0x01 } } },            2 },
        { "ADC EDX,1 ; MOV EBX,EDI",       { { 3, { 0x83, 0xd2, 0x01 } }, { 2, { 0x8b, 0xdf } } },            1 },
        { "MOV EBX,EDI ; SBB DWORD [ESI],1", { { 2, { 0x8b, 0xdf } }, { 6, { 0x81, 0x1e, 0x01, 0, 0, 0 } } }, 4 }
    };

    check_priced("clocks and pairs", cases, sizeof(cases) / sizeof(cases[0]));
}

/* XCHG with memory locks the bus by itself, with or without the prefix. A
   Pentium MMX 233 takes 19 clocks for XCHG with other work behind it; LOCK has
   the same price here, and does not pair in the U pipe, which is not measured.
   LOCK and 0F are two prefixes to decode. Without a price for the lock, as on
   the OverDrive, nothing changes. */
static void
check_pentium_locks(void)
{
    static const priced_t cases[] = {
        { "XCHG [ESI],EBX",                 { { 2, { 0x87, 0x1e } } },                                     19 },
        { "XCHG [ESI],BL",                  { { 2, { 0x86, 0x1e } } },                                     19 },
        { "XCHG ECX,EBX",                   { { 2, { 0x87, 0xd9 } } },                                     3  },
        { "LOCK XCHG [ESI],EBX",            { { 3, { 0xf0, 0x87, 0x1e } } },                               19 },
        { "ADD [ESI],EBX",                  { { 2, { 0x01, 0x1e } } },                                     3  },
        { "LOCK ADD [ESI],EBX",             { { 3, { 0xf0, 0x01, 0x1e } } },                               19 },
        { "LOCK INC [ESI]",                 { { 3, { 0xf0, 0xff, 0x06 } } },                               19 },
        { "XADD [ESI],EBX",                 { { 3, { 0x0f, 0xc1, 0x1e } } },                               4  },
        { "LOCK XADD [ESI],EBX",            { { 4, { 0xf0, 0x0f, 0xc1, 0x1e } } },                         21 },
        { "MOV EDX,ECX ; LOCK ADD [ESI],EBX", { { 2, { 0x8b, 0xd1 } }, { 3, { 0xf0, 0x01, 0x1e } } },      21 },
        { "LOCK ADD [ESI],EBX ; MOV EDX,ECX", { { 3, { 0xf0, 0x01, 0x1e } }, { 2, { 0x8b, 0xd1 } } },      20 },
        { "LOCK ADD [ESI],EBX ; ADD [EDI],EBX", { { 3, { 0xf0, 0x01, 0x1e } }, { 2, { 0x01, 0x1f } } },    22 },
        { "XCHG [ESI],EBX ; ADD [EDI],EBX", { { 2, { 0x87, 0x1e } }, { 2, { 0x01, 0x1f } } },              22 },
        { "MOV ESI,EDI ; LOCK ADD [ESI],EBX", { { 2, { 0x8b, 0xf7 } }, { 3, { 0xf0, 0x01, 0x1e } } },      22 }
    };
    static const priced_t unpriced[] = {
        { "XCHG [ESI],EBX",                 { { 2, { 0x87, 0x1e } } },                                     3  },
        { "LOCK ADD [ESI],EBX",             { { 3, { 0xf0, 0x01, 0x1e } } },                               3  },
        { "MOV EDX,ECX ; LOCK ADD [ESI],EBX", { { 2, { 0x8b, 0xd1 } }, { 3, { 0xf0, 0x01, 0x1e } } },      3  },
        { "LOCK ADD [ESI],EBX ; MOV EDX,ECX", { { 3, { 0xf0, 0x01, 0x1e } }, { 2, { 0x8b, 0xd1 } } },      3  },
        { "LOCK ADD [ESI],EBX ; ADD [EDI],EBX", { { 3, { 0xf0, 0x01, 0x1e } }, { 2, { 0x01, 0x1f } } },    5  }
    };
    const int priced = timing_lock;

    check_priced("locked accesses", cases, sizeof(cases) / sizeof(cases[0]));
    timing_lock = 0;
    check_priced("locked accesses without a price", unpriced, sizeof(unpriced) / sizeof(unpriced[0]));
    timing_lock = priced;
}

/* The cycles of an instruction alone, of a register or [ESI], or behind MOV
   EBX,EDI. */
static void
check_member(int behind, const insn_t *ins, int clocks)
{
    static const insn_t mov = { 2, { 0x8b, 0xdf } };
    const insn_t        pair[2] = { behind ? mov : *ins, behind ? *ins : (insn_t) { 0 } };
    int                 got  = pentium_clocks(pair);

    if (got != clocks)
        fail("FAIL pentium: %s%02X %02X %02X = %i cycles, expected %i\n", behind ? "MOV EBX,EDI ; " : "",
             ins->bytes[0], ins->bytes[1], ins->bytes[2], got, clocks);
}

/* Every member of the groups above, for a register and for memory. */
static void
check_pentium_groups(void)
{
    static const uint8_t alu[3]    = { 0x80, 0x81, 0x83 };
    static const uint8_t length[3] = { 3, 6, 3 };
    int                  cases     = 0;

    for (int memory = 0; memory < 2; memory++) {
        uint8_t modrm = memory ? 0x06 : 0xc2; /* [ESI], or EDX or DL */

        /* SETcc */
        for (int cc = 0; cc < 16; cc++) {
            const insn_t set = { 3, { 0x0f, (uint8_t) (0x90 | cc), modrm } };

            check_member(0, &set, memory ? 2 : 1);
            cases++;
        }

        /* ROL, ROR, SHL, SHR, SAL and SAR by CL, 8 and 32 bits */
        for (int op = 0; op < 16; op++) {
            const insn_t shift = { 2, { (uint8_t) (0xd2 | (op & 1)), (uint8_t) (modrm | ((op >> 1) << 3)) } };

            if ((op >> 1) == 2 || (op >> 1) == 3) /* RCL and RCR */
                continue;
            check_member(0, &shift, memory ? 5 : 4);
            check_member(1, &shift, memory ? 6 : 5);
            cases += 2;
        }

        /* ADD, OR, ADC, SBB, AND, SUB, XOR and CMP with a number: ADC and SBB do
           not go into the V pipe */
        for (int form = 0; form < 3; form++) {
            for (int op = 0; op < 8; op++) {
                const insn_t number = { length[form], { alu[form], (uint8_t) (modrm | (op << 3)), 1 } };
                int          alone  = !memory ? 1 : ((op == 7) ? 2 : 3);

                check_member(0, &number, alone);
                check_member(1, &number, alone + (op == 2 || op == 3));
                cases += 2;
            }
        }

        /* TEST, NOT, NEG, MUL and IMUL, 8 and 32 bits */
        for (int wide = 0; wide < 2; wide++) {
            const insn_t test = { wide ? 6 : 3, { (uint8_t) (0xf6 | wide), modrm, 1 } };
            const insn_t inv  = { 2, { (uint8_t) (0xf6 | wide), (uint8_t) (modrm | (2 << 3)) } };
            const insn_t neg  = { 2, { (uint8_t) (0xf6 | wide), (uint8_t) (modrm | (3 << 3)) } };
            const insn_t mul  = { 2, { (uint8_t) (0xf6 | wide), (uint8_t) (modrm | (4 << 3)) } };
            const insn_t imul = { 2, { (uint8_t) (0xf6 | wide), (uint8_t) (modrm | (5 << 3)) } };

            check_member(1, &test, memory ? 3 : 2);
            check_member(0, &inv, memory ? 3 : 1);
            check_member(0, &neg, memory ? 3 : 1);
            check_member(0, &mul, wide ? 9 : 11);
            check_member(0, &imul, wide ? 9 : 11);
            cases += 5;
        }
    }

    printf("Pentium, every member of the groups: %i cases\n", cases);
}

/* Two writes to one register, AL and AH too, do not pair. Flags do not count,
   nor does ESP between two PUSH, PUSH and CALL, or two POP. PUSH and POP do not
   pair with each other. An instruction that names ESP as its target makes the
   use of the stack behind it wait as well. */
static void
check_pentium_writes(void)
{
    static const priced_t cases[] = {
        { "MOV EAX,ECX ; MOV EAX,EDX",     { { 2, { 0x8b, 0xc1 } }, { 2, { 0x8b, 0xc2 } } },             2 },
        { "MOV EAX,ECX ; MOV EBX,EDX",     { { 2, { 0x8b, 0xc1 } }, { 2, { 0x8b, 0xda } } },             1 },
        { "MOV EAX,[ESI] ; MOV EAX,[EDI]",  { { 2, { 0x8b, 0x06 } }, { 2, { 0x8b, 0x07 } } },             2 },
        { "MOV AL,1 ; MOV AH,2",           { { 2, { 0xb0, 0x01 } }, { 2, { 0xb4, 0x02 } } },             2 },
        { "MOV AL,1 ; MOV BH,2",           { { 2, { 0xb0, 0x01 } }, { 2, { 0xb7, 0x02 } } },             1 },
        { "XOR EAX,EAX ; MOV AL,1",        { { 2, { 0x33, 0xc0 } }, { 2, { 0xb0, 0x01 } } },             2 },
        { "ADD EAX,ECX ; SUB EBX,EDX",     { { 2, { 0x03, 0xc1 } }, { 2, { 0x2b, 0xda } } },             1 },
        { "ADD EAX,ECX ; CMP EBX,EDX",     { { 2, { 0x03, 0xc1 } }, { 2, { 0x3b, 0xda } } },             1 },
        { "PUSH EAX ; PUSH EBX",           { { 1, { 0x50 } }, { 1, { 0x53 } } },                         1 },
        { "POP EAX ; POP EBX",             { { 1, { 0x58 } }, { 1, { 0x5b } } },                         1 },
        { "POP EAX ; POP EAX",             { { 1, { 0x58 } }, { 1, { 0x58 } } },                         2 },
        { "PUSH EAX ; CALL",               { { 1, { 0x50 } }, { 5, { 0xe8 } } },                         1 },
        { "PUSH 1 ; PUSH EBX",             { { 2, { 0x6a, 0x01 } }, { 1, { 0x53 } } },                   1 },
        { "PUSH EAX ; POP EBX",            { { 1, { 0x50 } }, { 1, { 0x5b } } },                         2 },
        { "PUSH 1 ; POP EBX",              { { 2, { 0x6a, 0x01 } }, { 1, { 0x5b } } },                   2 },
        { "POP EAX ; PUSH EBX",            { { 1, { 0x58 } }, { 1, { 0x53 } } },                         2 },
        /* Not measured, but not among the pairs of Intel's manual */
        { "POP EAX ; CALL",                { { 1, { 0x58 } }, { 5, { 0xe8 } } },                         2 },
        { "SUB ESP,4 ; PUSH EAX",          { { 3, { 0x83, 0xec, 0x04 } }, { 1, { 0x50 } } },             3 },
        { "MOV ESP,EBP ; POP EBX",         { { 2, { 0x8b, 0xe5 } }, { 1, { 0x5b } } },                   3 },
        { "ADD ESP,4 ; CALL",              { { 3, { 0x83, 0xc4, 0x04 } }, { 5, { 0xe8 } } },             3 }
    };

    check_priced("two writes to one register", cases, sizeof(cases) / sizeof(cases[0]));
}

typedef struct {
    const char *text;
    insn_t      ins;
    uint8_t     writes; /* one bit per register, EAX to EDI */
} writer_t;

/* A load through a register the instruction before it wrote waits one clock.
   One through any other register does not, and may pair. */
static void
check_writers(const char *what, const writer_t *writers, int count)
{
    for (int i = 0; i < count; i++) {
        insn_t ins[2] = { writers[i].ins };
        int    alone  = pentium_clocks(ins);

        for (int reg = 0; reg < 8; reg++) {
            int expected = !!(writers[i].writes & (1 << reg));

            ins[1] = load_through(reg);
            if ((pentium_clocks(ins) - alone == 2) != expected)
                fail("FAIL pentium: %s ; MOV EAX,[%s] %s\n", writers[i].text, reg32_names[reg],
                     expected ? "does not wait" : "waits");
        }
    }

    printf("Pentium, %s: %i cases\n", what, count * 8);
}

#define EAX_ (1 << 0)
#define ECX_ (1 << 1)
#define EDX_ (1 << 2)
#define EBX_ (1 << 3)
#define ESP_ (1 << 4)
#define EBP_ (1 << 5)
#define ESI_ (1 << 6)
#define EDI_ (1 << 7)

static void
check_pentium_targets_0f(void)
{
    static const writer_t writers[] = {
        { "MOVZX EBP,CL",     { 3, { 0x0f, 0xb6, 0xe9 } },       EBP_                      },
        { "MOVZX EDI,[EBX]",  { 3, { 0x0f, 0xb7, 0x3b } },       EDI_                      },
        { "MOVSX EDI,CX",     { 3, { 0x0f, 0xbf, 0xf9 } },       EDI_                      },
        { "BSWAP ESI",        { 2, { 0x0f, 0xce } },             ESI_                      },
        { "SHLD EBP,ECX,4",   { 4, { 0x0f, 0xa4, 0xcd, 0x04 } }, EBP_                      },
        { "SHRD EDI,ECX,CL",  { 3, { 0x0f, 0xad, 0xcf } },       EDI_                      },
        { "MOVD ESI,MM0",     { 3, { 0x0f, 0x7e, 0xc6 } },       ESI_                      },
        { "MOVD MM0,ESI",     { 3, { 0x0f, 0x6e, 0xc6 } },       0                         },
        { "IMUL EBP,ECX",     { 3, { 0x0f, 0xaf, 0xe9 } },       EBP_                      },
        { "SETZ CH",          { 3, { 0x0f, 0x94, 0xc5 } },       ECX_                      },
        { "BSF EDI,ECX",      { 3, { 0x0f, 0xbc, 0xf9 } },       EDI_                      },
        { "BT ESI,ECX",       { 3, { 0x0f, 0xa3, 0xce } },       0                         },
        { "BTS ESI,ECX",      { 3, { 0x0f, 0xab, 0xce } },       ESI_                      },
        { "CMPXCHG8B [ESI]",  { 3, { 0x0f, 0xc7, 0x0e } },       EAX_ | EDX_               },
        { "LFS EDI,[EBX]",    { 3, { 0x0f, 0xb4, 0x3b } },       EDI_                      },
        { "LAR EBP,ECX",      { 3, { 0x0f, 0x02, 0xe9 } },       EBP_                      },
        { "MOV EDI,CR0",      { 3, { 0x0f, 0x20, 0xc7 } },       EDI_                      },
        { "MOV CR0,EDI",      { 3, { 0x0f, 0x22, 0xc7 } },       0                         },
        { "RDTSC",            { 2, { 0x0f, 0x31 } },             EAX_ | EDX_               },
        { "CPUID",            { 2, { 0x0f, 0xa2 } },             EAX_ | ECX_ | EDX_ | EBX_ }
    };

    check_writers("registers written, 0F map", writers, sizeof(writers) / sizeof(writers[0]));

    /* PUSH FS, POP FS, PUSH GS and POP GS use the stack: they wait behind SUB
       ESP,4, not behind SUB EBX,4 */
    for (int i = 0; i < 4; i++) {
        static const uint8_t opcodes[4] = { 0xa0, 0xa1, 0xa8, 0xa9 };
        const insn_t         ins        = { 2, { 0x0f, opcodes[i] } };
        const insn_t         esp[2]     = { { 3, { 0x83, 0xec, 0x04 } }, ins };
        const insn_t         ebx[2]     = { { 3, { 0x83, 0xeb, 0x04 } }, ins };

        if (pentium_clocks(esp) != pentium_clocks(ebx) + 1)
            fail("FAIL pentium: SUB ESP,4 ; 0F %02X does not wait\n", opcodes[i]);
    }
}

/* An entry against the registers the instruction reads and writes, in every
   table that has it. For an instruction without a ModR/M byte the first byte of
   the next one selects the table, so both must say the same. */
typedef struct {
    const char     *text;
    const uint64_t *tables[4];
    int             index;
    uint8_t         modrm;
    int             bit8;
    uint8_t         reads;
    uint8_t         writes;
} entry_t;

static void
check_entries(const char *what, const entry_t *entries, int count)
{
    int cases = 0;

    for (int i = 0; i < count; i++) {
        const entry_t *entry = &entries[i];

        for (int t = 0; t < 4 && entry->tables[t]; t++) {
            uint64_t deps   = entry->tables[t][entry->index];
            uint8_t  reads  = (uint8_t) get_srcdep_mask(deps, entry->modrm, entry->bit8, OP_32);
            uint8_t  writes = (uint8_t) get_dstdep_mask(deps, entry->modrm, entry->bit8);

            cases++;
            if (reads != entry->reads || writes != entry->writes)
                fail("FAIL mask: %s, table %i reads %02x and writes %02x, expected %02x and %02x\n",
                     entry->text, t, reads, writes, entry->reads, entry->writes);
        }
    }

    printf("table entries, %s: %i cases\n", what, cases);
}

/* A byte MUL or DIV uses AX only, and IDIV reads its operand. SALC writes AL. */
static void
check_accumulator(void)
{
#define ONE_BYTE { opcode_deps, opcode_deps_mod3, opcode_xdeps, opcode_xdeps_mod3 }
#define F6_REG   { opcode_deps_f6_mod3, opcode_xdeps_f6_mod3 }
#define F6_MEM   { opcode_deps_f6, opcode_xdeps_f6 }
#define F7_REG   { opcode_deps_f7_mod3, opcode_xdeps_f7_mod3 }
    static const entry_t entries[] = {
        { "SALC",       ONE_BYTE, 0xd6, 0,    0, 0,                  EAX_        },
        { "MUL CL",     F6_REG,   4,    0xe1, 1, EAX_ | ECX_,        EAX_        },
        { "IMUL CL",    F6_REG,   5,    0xe9, 1, EAX_ | ECX_,        EAX_        },
        { "DIV CL",     F6_REG,   6,    0xf1, 1, EAX_ | ECX_,        EAX_        },
        { "IDIV CL",    F6_REG,   7,    0xf9, 1, EAX_ | ECX_,        EAX_        },
        { "MUL [ESI]",  F6_MEM,   4,    0x26, 1, EAX_ | ESI_,        EAX_        },
        { "IMUL [ESI]", F6_MEM,   5,    0x2e, 1, EAX_ | ESI_,        EAX_        },
        { "DIV [ESI]",  F6_MEM,   6,    0x36, 1, EAX_ | ESI_,        EAX_        },
        { "IDIV [ESI]", F6_MEM,   7,    0x3e, 1, EAX_ | ESI_,        EAX_        },
        { "MUL EBX",    F7_REG,   4,    0xe3, 0, EAX_ | EBX_,        EAX_ | EDX_ },
        { "DIV EBX",    F7_REG,   6,    0xf3, 0, EAX_ | EDX_ | EBX_, EAX_ | EDX_ },
        { "IDIV EBX",   F7_REG,   7,    0xfb, 0, EAX_ | EDX_ | EBX_, EAX_ | EDX_ }
    };

    check_entries("MUL, DIV and SALC", entries, sizeof(entries) / sizeof(entries[0]));
}

/* The registers a string instruction works with, XLAT and POPA. */
static void
check_strings(void)
{
#define XDEPS { opcode_xdeps, opcode_xdeps_mod3 }
    static const entry_t entries[] = {
        { "INSB",  XDEPS, 0x6c, 0, 1, EDX_ | EDI_, EDI_        },
        { "INSD",  XDEPS, 0x6d, 0, 0, EDX_ | EDI_, EDI_        },
        { "OUTSB", XDEPS, 0x6e, 0, 1, EDX_ | ESI_, ESI_        },
        { "OUTSD", XDEPS, 0x6f, 0, 0, EDX_ | ESI_, ESI_        },
        { "MOVSB", XDEPS, 0xa4, 0, 1, ESI_ | EDI_, ESI_ | EDI_ },
        { "MOVSD", XDEPS, 0xa5, 0, 0, ESI_ | EDI_, ESI_ | EDI_ },
        { "CMPSB", XDEPS, 0xa6, 0, 1, ESI_ | EDI_, ESI_ | EDI_ },
        { "CMPSD", XDEPS, 0xa7, 0, 0, ESI_ | EDI_, ESI_ | EDI_ },
        { "STOSB", XDEPS, 0xaa, 0, 1, EAX_ | EDI_, EDI_        },
        { "STOSD", XDEPS, 0xab, 0, 0, EAX_ | EDI_, EDI_        },
        { "LODSB", XDEPS, 0xac, 0, 1, ESI_,        EAX_ | ESI_ },
        { "LODSD", XDEPS, 0xad, 0, 0, ESI_,        EAX_ | ESI_ },
        { "SCASB", XDEPS, 0xae, 0, 1, EAX_ | EDI_, EDI_        },
        { "SCASD", XDEPS, 0xaf, 0, 0, EAX_ | EDI_, EDI_        },
        { "XLAT",  XDEPS, 0xd7, 0, 0, EAX_ | EBX_, EAX_        },
        { "POPA",  XDEPS, 0x61, 0, 0, 0,           0xff        }
    };

    check_entries("strings, XLAT and POPA", entries, sizeof(entries) / sizeof(entries[0]));
}

/* Not every register written makes the next load wait: the ones that do, as
   measured on a Pentium MMX. BTS and BTC were not, they are taken to be like
   BTR. And who waits for ESP behind LEAVE. */
static void
check_pentium_waits(void)
{
    static const writer_t writers[] = {
        { "XADD EBP,ECX",    { 3, { 0x0f, 0xc1, 0xcd } },       EBP_        },
        { "CMPXCHG EBP,ECX", { 3, { 0x0f, 0xb1, 0xcd } },       EBP_        },
        { "BT ESI,5",        { 4, { 0x0f, 0xba, 0xe6, 0x05 } }, 0           },
        { "BTS ESI,5",       { 4, { 0x0f, 0xba, 0xee, 0x05 } }, ESI_        },
        { "BTR ESI,5",       { 4, { 0x0f, 0xba, 0xf6, 0x05 } }, ESI_        },
        { "BTC ESI,5",       { 4, { 0x0f, 0xba, 0xfe, 0x05 } }, ESI_        },
        { "BTR [ESI],5",     { 4, { 0x0f, 0xba, 0x36, 0x05 } }, 0           },
        { "MUL ECX",         { 2, { 0xf7, 0xe1 } },             EAX_ | EDX_ },
        { "DIV ECX",         { 2, { 0xf7, 0xf1 } },             EDX_        },
        { "IDIV ECX",        { 2, { 0xf7, 0xf9 } },             EAX_        },
        { "DIV CL",          { 2, { 0xf6, 0xf1 } },             EAX_        },
        { "LEAVE",           { 1, { 0xc9 } },                   ESP_ | EBP_ },
        { "ENTER 0,0",       { 4, { 0xc8, 0x00, 0x00, 0x00 } }, ESP_        }
    };
    static const priced_t cases[] = {
        { "POPA ; MOV EAX,[EAX]",  { { 1, { 0x61 } }, { 2, { 0x8b, 0x00 } } },             7 },
        { "POPA ; MOV EAX,[ECX]",  { { 1, { 0x61 } }, { 2, { 0x8b, 0x01 } } },             7 },
        { "POPA ; MOV EAX,[EDX]",  { { 1, { 0x61 } }, { 2, { 0x8b, 0x02 } } },             6 },
        { "POPA ; MOV EAX,[EBX]",  { { 1, { 0x61 } }, { 2, { 0x8b, 0x03 } } },             6 },
        { "POPA ; MOV EAX,[EBP]",  { { 1, { 0x61 } }, { 3, { 0x8b, 0x45, 0x00 } } },       6 },
        { "POPA ; MOV EAX,[ESI]",  { { 1, { 0x61 } }, { 2, { 0x8b, 0x06 } } },             6 },
        { "POPA ; MOV EAX,[EDI]",  { { 1, { 0x61 } }, { 2, { 0x8b, 0x07 } } },             6 },
        { "LEAVE ; RET",           { { 1, { 0xc9 } }, { 1, { 0xc3 } } },                   6 },
        { "LEAVE ; RET 4",         { { 1, { 0xc9 } }, { 3, { 0xc2, 0x04, 0x00 } } },       7 },
        { "LEAVE ; POP EBX",       { { 1, { 0xc9 } }, { 1, { 0x5b } } },                   5 },
        { "LEAVE ; LEAVE",         { { 1, { 0xc9 } }, { 1, { 0xc9 } } },                   6 },
        { "POP EBP ; RET",         { { 1, { 0x5d } }, { 1, { 0xc3 } } },                   3 },
        { "POP EBP ; RET 4",       { { 1, { 0x5d } }, { 3, { 0xc2, 0x04, 0x00 } } },       4 },
        { "ADD ESP,4 ; RET",       { { 3, { 0x83, 0xc4, 0x04 } }, { 1, { 0xc3 } } },       4 }
    };

    check_writers("registers waited for", writers, sizeof(writers) / sizeof(writers[0]));
    check_priced("waits behind POPA, for the stack", cases, sizeof(cases) / sizeof(cases[0]));

    /* ENTER does not wait behind LEAVE. */
    const insn_t leave[2]       = { { 1, { 0xc9 } } };
    const insn_t enter[2]       = { { 4, { 0xc8, 0x00, 0x00, 0x00 } } };
    const insn_t leave_enter[2] = { leave[0], enter[0] };

    if (pentium_clocks(leave_enter) != pentium_clocks(leave) + pentium_clocks(enter))
        fail("FAIL pentium: LEAVE ; ENTER 0,0 waits\n");
}

/* LES and MOV from and to a segment register have even opcodes, but full
   registers. A byte MUL or DIV writes only AX. */
static void
check_targets(void)
{
    static const writer_t writers[] = {
        { "LES EDI,[EBX]", { 2, { 0xc4, 0x3b } }, EDI_ },
        { "LES EBX,[ESI]", { 2, { 0xc4, 0x1e } }, EBX_ },
        { "MOV EBP,DS",    { 2, { 0x8c, 0xdd } }, EBP_ },
        { "MUL CL",        { 2, { 0xf6, 0xe1 } }, EAX_ },
        { "IDIV CL",       { 2, { 0xf6, 0xf9 } }, EAX_ },
        { "SALC",          { 1, { 0xd6 } },       EAX_ },
        { "XLAT",          { 1, { 0xd7 } },       EAX_ },
        { "INSB",          { 1, { 0x6c } },       EDI_ },
        { "OUTSB",         { 1, { 0x6e } },       ESI_ },
        { "MOVSD",         { 1, { 0xa5 } },       ESI_ | EDI_ },
        { "CMPSD",         { 1, { 0xa7 } },       ESI_ | EDI_ },
        { "STOSD",         { 1, { 0xab } },       EDI_ },
        { "LODSD",         { 1, { 0xad } },       EAX_ | ESI_ },
        { "SCASD",         { 1, { 0xaf } },       EDI_ }
    };
    int cases = 0;

    const insn_t popa_load[2] = { { 1, { 0x61 } }, load_through(0) };

    check_writers("registers written", writers, sizeof(writers) / sizeof(writers[0]));

    /* POPA is 5 clocks. */
    if (pentium_clocks(popa_load) != 7)
        fail("FAIL pentium: POPA ; MOV EAX,[EAX] does not wait\n");

    /* The other models read the same entries, or the K5's. */
    for (int reg = 0; reg < 8; reg++) {
        const uint64_t les[2]  = { opcode_deps[0xc4], opcode_xdeps[0xc4] };
        const uint64_t from[2] = { opcode_deps_mod3[0x8c], opcode_xdeps_mod3[0x8c] };
        const uint64_t to[2]   = { opcode_deps_mod3[0x8e], opcode_xdeps_mod3[0x8e] };

        for (int i = 0; i < 2; i++) {
            cases += 3;
            if (get_dstdep_mask(les[i], (reg << 3) | 6, 1) != (1u << reg))
                fail("FAIL mask: LES %s is not marked as writing it\n", reg32_names[reg]);
            if (get_dstdep_mask(from[i], 0xc0 | reg, 1) != (1u << reg))
                fail("FAIL mask: MOV %s,ES is not marked as writing it\n", reg32_names[reg]);
            if (get_srcdep_mask(to[i], 0xc0 | reg, 1, OP_32) != (1u << reg))
                fail("FAIL mask: MOV ES,%s is not marked as reading it\n", reg32_names[reg]);
        }
    }

    printf("full registers of even opcodes: %i cases\n", cases);
}

/* ------------------------------------------------------------------ */
/* SETcc r8                                                            */
/* ------------------------------------------------------------------ */

static void
check_setcc(void)
{
    int cases = 0;

    /* The register written, straight from the shared mask. */
    for (int op = 0x90; op <= 0x9f; op++) {
        for (int reg = 0; reg < 8; reg++) {
            uint32_t mask = get_dstdep_mask(opcode_xdeps_0f_mod3[op], 0xc0 | reg, !(op & 1));

            cases++;
            if (mask != (1u << (reg & 3)))
                fail("FAIL mask: 0F %02X with r/m %s marks %03x written, expected %s (%03x)\n",
                     op, reg8_names[reg], mask, reg32_names[reg & 3], 1u << (reg & 3));
        }
    }

    /* Every model: SETNO (odd) times as SETO (even) for each high byte
       register, addressed through the register it belongs to and through
       the one the same field names at full width. */
    for (int m = 0; m < NR_MODELS; m++) {
        for (int reg = 4; reg < 8; reg++) {
            const insn_t seto  = { 3, { 0x0f, 0x90, (uint8_t) (0xc0 | reg) } };
            const insn_t setno = { 3, { 0x0f, 0x91, (uint8_t) (0xc0 | reg) } };

            for (int i = 0; i < 2; i++) {
                int    base = i ? reg : (reg & 3);
                insn_t load = load_through(base);
                int    even = run_pair(m, models[m].cpu_type, &seto, &load, OP_32);
                int    odd  = run_pair(m, models[m].cpu_type, &setno, &load, OP_32);

                cases++;
                if (odd != even)
                    fail("FAIL %s: SETNO %s ; MOV EAX,[%s] = %i cycles, SETO %s ; MOV EAX,[%s] = %i\n",
                         models[m].name, reg8_names[reg], reg32_names[base], odd,
                         reg8_names[reg], reg32_names[base], even);
            }
        }
    }

    printf("SETcc r8: %i cases\n", cases);
}

/* ------------------------------------------------------------------ */
/* Address registers                                                   */
/* ------------------------------------------------------------------ */

/* The registers a memory operand names, against the shared mask, and against
   what each model charges for a load behind a write to each register: as much
   as with [reg] if the form names it, as with another register if not. */
static int
check_form(const insn_t *load, int op_32, uint32_t expected)
{
    uint32_t modrm = load->bytes[1] | ((uint32_t) load->bytes[2] << 8);
    int      cases = 0;

    /* 200h is the address size. 100h is the operand size, which must not matter. */
    for (int size = 0; size <= 0x100; size += 0x100) {
        uint32_t mask = get_addr_regmask(opcode_deps[0x8b], modrm, op_32 ^ size);

        cases++;
        if (mask != expected)
            fail("FAIL mask: %i-bit address, %i-bit operand, ModR/M %02X, SIB %02X names %03x, expected %03x\n",
                 (op_32 & 0x200) ? 32 : 16, ((op_32 ^ size) & 0x100) ? 32 : 16,
                 load->bytes[1], load->bytes[2], mask, expected);
    }

    for (int m = 0; m < NR_MODELS; m++) {
        for (int reg = 0; reg < 8; reg++) {
            const insn_t add    = { 2, { 0x03, (uint8_t) (0xc0 | (reg << 3) | reg) } };
            int          named  = !!(expected & (1u << reg));
            insn_t       known  = load_through(named ? reg : ((reg == 6) ? 7 : 6));
            int          wanted = run_pair(m, models[m].cpu_type, &add, &known, OP_32);
            int          got    = run_pair(m, models[m].cpu_type, &add, load, op_32);

            cases++;
            if (got != wanted)
                fail("FAIL %s: ADD %s ; load with %i-bit address, ModR/M %02X, SIB %02X = %i cycles, expected %i\n",
                     models[m].name, reg32_names[reg], (op_32 & 0x200) ? 32 : 16,
                     load->bytes[1], load->bytes[2], got, wanted);
        }
    }
    return cases;
}

/* MOV AX,[...] with every 16-bit form. Mod 0 with r/m 6 is a plain offset. */
static void
check_addr16(void)
{
    static const uint8_t regs[8] = {
        (1 << 3) | (1 << 6), (1 << 3) | (1 << 7), /* BX+SI, BX+DI */
        (1 << 5) | (1 << 6), (1 << 5) | (1 << 7), /* BP+SI, BP+DI */
        1 << 6, 1 << 7, 1 << 5, 1 << 3            /* SI, DI, BP, BX */
    };
    int cases = 0;

    for (int mod = 0; mod < 3; mod++) {
        for (int rm = 0; rm < 8; rm++) {
            int          offset = (mod == 0 && rm == 6);
            const insn_t load   = { offset ? 4 : (2 + mod), { 0x8b, (uint8_t) ((mod << 6) | rm) } };

            cases += check_form(&load, 0, offset ? 0 : regs[rm]);
        }
    }

    printf("16-bit addresses: %i cases\n", cases);
}

/* MOV EAX,[...] with every SIB form. Index 4 is none; base 5 is EBP, but none
   with mod 0. */
static void
check_sib(void)
{
    static const uint8_t len[3] = { 3, 4, 7 };
    int                  cases  = 0;

    for (int mod = 0; mod < 3; mod++) {
        for (int sib = 0; sib < 256; sib++) {
            int          base     = sib & 7;
            int          index    = (sib >> 3) & 7;
            int          no_base  = (mod == 0 && base == 5);
            uint32_t     expected = (no_base ? 0 : (1 << base)) | ((index == 4) ? 0 : (1 << index));
            const insn_t load     = { no_base ? 7 : len[mod], { 0x8b, (uint8_t) ((mod << 6) | 4), (uint8_t) sib } };

            cases += check_form(&load, OP_32, expected);
        }
    }

    printf("SIB addresses: %i cases\n", cases);
}

/* The Pentium and the WinChip 2 wait one clock for an address register. Each
   row runs twice: behind the write it waits for, and behind the same write to
   another register. NEG and CDQ pair with nothing, so that only the wait tells
   the two runs apart. */
static void
check_wait_once(void)
{
    static const struct {
        const char *model;
        const char *text;
        insn_t      write;
        insn_t      other;
        insn_t      load;
        insn_t      next;
    } rows[] = {
        /* The load is held back, but CDQ cannot pair with it */
        { "pentium",  "NEG EBX ; MOV EAX,[EBX] ; CDQ",
          { 2, { 0xf7, 0xdb } }, { 2, { 0xf7, 0xde } }, { 2, { 0x8b, 0x03 } }, { 1, { 0x99 } }       },
        { "winchip2", "NEG EBX ; PADDB MM0,[EBX] ; CDQ",
          { 2, { 0xf7, 0xdb } }, { 2, { 0xf7, 0xde } }, { 3, { 0x0f, 0xfc, 0x03 } }, { 1, { 0x99 } } },
        /* The load waits and pairs */
        { "pentium",  "NEG EBX ; MOV EAX,[EBX] ; MOV ECX,EDX",
          { 2, { 0xf7, 0xdb } }, { 2, { 0xf7, 0xde } }, { 2, { 0x8b, 0x03 } }, { 2, { 0x89, 0xd1 } } },
        /* The write is held back, the one that waits is not */
        { "pentium",  "MOV EBX,[EBX] ; NEG [EBX]",
          { 2, { 0x8b, 0x1b } }, { 2, { 0x8b, 0x0b } }, { 2, { 0xf7, 0x1b } }, { 0 }                 }
    };
    int cases = 0;

    for (int i = 0; i < (int) (sizeof(rows) / sizeof(rows[0])); i++) {
        for (int m = 0; m < NR_MODELS; m++) {
            if (strcmp(models[m].name, rows[i].model))
                continue;

            int wait = run_three(m, models[m].cpu_type, &rows[i].write, &rows[i].load, &rows[i].next, OP_32);
            int none = run_three(m, models[m].cpu_type, &rows[i].other, &rows[i].load, &rows[i].next, OP_32);

            cases++;
            if (wait != none + 1)
                fail("FAIL %s: %s = %i cycles, without the wait %i, expected one apart\n",
                     models[m].name, rows[i].text, wait, none);
        }
    }

    printf("one wait: %i cases\n", cases);
}

/* A load in the next block waits for its address as in the same one, whether the
   write before the border was held back to pair or not. */
static void
check_wait_across_blocks(void)
{
    static const struct {
        const char *text;
        insn_t      ins[2];
        int         clocks;
    } rows[] = {
        { "NEG EBX",               { { 2, { 0xf7, 0xdb } }, { 0 } },                 3 },
        { "MOV EBX,ECX",           { { 2, { 0x8b, 0xd9 } }, { 0 } },                 3 },
        { "MOV ESI,ECX",           { { 2, { 0x8b, 0xf1 } }, { 0 } },                 2 },
        /* The write is a clock further away */
        { "NEG EBX ; MOV ESI,ECX", { { 2, { 0xf7, 0xdb } }, { 2, { 0x8b, 0xf1 } } }, 3 }
    };
    const codegen_timing_t *timing = &codegen_timing_pentium;
    const insn_t            load   = load_through(3);

    harness_cpu.cpu_type = CPU_PENTIUM;
    for (int i = 0; i < (int) (sizeof(rows) / sizeof(rows[0])); i++) {
        const insn_t *ins  = rows[i].ins;
        uint32_t      addr = BLOCK_BASE;

        memcpy(&image[addr], ins[0].bytes, ins[0].len);
        memcpy(&image[addr + ins[0].len], ins[1].bytes, ins[1].len);
        memcpy(&image[addr + ins[0].len + ins[1].len], load.bytes, load.len);

        codegen_block_cycles = 0;
        timing->load(NULL);
        timing->block_start();
        addr = feed(timing, addr, &ins[0], OP_32);
        if (ins[1].len)
            addr = feed(timing, addr, &ins[1], OP_32);
        timing->block_end();
        timing->block_start();
        (void) feed(timing, addr, &load, OP_32);
        timing->block_end();

        if (codegen_block_cycles != rows[i].clocks)
            fail("FAIL pentium: %s, next block MOV EAX,[EBX] = %i cycles, expected %i\n",
                 rows[i].text, codegen_block_cycles, rows[i].clocks);
    }

    printf("Pentium, a wait across blocks: %i cases\n", (int) (sizeof(rows) / sizeof(rows[0])));
}

/* The last instruction of a block can be held back to pair. It must not take
   anything off what the one before it costs. */
static void
check_pentium_block_end(void)
{
    static const priced_t rows[] = {
        { "LOCK ADD [ESI],EBX ; MOV EDX,ECX", { { 3, { 0xf0, 0x01, 0x1e } }, { 2, { 0x8b, 0xd1 } } }, 1 + 19 + 1 },
        { "XCHG [ESI],EBX ; MOV EDX,ECX",     { { 2, { 0x87, 0x1e } }, { 2, { 0x8b, 0xd1 } } },       19 + 1     },
        { "MUL ECX ; MOV EBX,EDI",            { { 2, { 0xf7, 0xe1 } }, { 2, { 0x8b, 0xdf } } },       9 + 1      },
        { "NOT [ESI] ; MOV EBX,EDI",          { { 2, { 0xf7, 0x16 } }, { 2, { 0x8b, 0xdf } } },       3 + 1      }
    };
    const codegen_timing_t *timing = &codegen_timing_pentium;

    harness_cpu.cpu_type = CPU_PENTIUM;
    for (int i = 0; i < (int) (sizeof(rows) / sizeof(rows[0])); i++) {
        const insn_t *ins = rows[i].ins;

        memset(image, 0x90, sizeof(image));
        memcpy(&image[BLOCK_BASE], ins[0].bytes, ins[0].len);
        memcpy(&image[BLOCK_BASE + ins[0].len], ins[1].bytes, ins[1].len);

        codegen_block_cycles = 0;
        timing->load(NULL);
        timing->block_start();
        pentium_feed(BLOCK_BASE);
        pentium_feed(BLOCK_BASE + ins[0].len);
        timing->block_end();

        if (codegen_block_cycles != rows[i].clocks)
            fail("FAIL pentium: a block of %s = %i cycles, expected %i\n",
                 rows[i].text, codegen_block_cycles, rows[i].clocks);
    }

    printf("Pentium, the end of a block: %i cases\n", (int) (sizeof(rows) / sizeof(rows[0])));
}

int
main(void)
{
    check_pentium_clocks();
    check_pentium_locks();
    check_pentium_address_sizes();
    check_pentium_groups();
    check_pentium_writes();
    check_pentium_targets_0f();
    check_pentium_waits();
    check_targets();
    check_accumulator();
    check_strings();
    check_setcc();
    check_addr16();
    check_sib();
    check_wait_once();
    check_wait_across_blocks();
    check_pentium_block_end();

    if (failures) {
        printf("%i failure(s)\n", failures);
        return 1;
    }
    printf("all pass\n");
    return 0;
}
