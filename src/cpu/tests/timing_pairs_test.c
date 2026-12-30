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

int
main(void)
{
    check_setcc();
    check_addr16();
    check_sib();
    check_wait_once();

    if (failures) {
        printf("%i failure(s)\n", failures);
        return 1;
    }
    printf("all pass\n");
    return 0;
}
