/*
 * 86Box    A hypervisor and IBM PC system emulator that specializes in
 *          running old operating systems and software designed for IBM
 *          PC systems and compatibles from 1981 through fairly recent
 *          system designs based on the PCI bus.
 *
 *          This file is part of the 86Box distribution.
 *
 *          Characterization harness for the shared instruction timing
 *          models.
 *
 *          Every timing model in src/cpu is driven from the dependency
 *          tables in codegen_timing_common.c. Changing those tables changes
 *          emulated timing for all of them at once, so a change there needs
 *          a before-and-after that covers more than the model it was made
 *          for.
 *
 *          This runs a fixed corpus of instruction blocks through every
 *          model's codegen_timing_t vtable -- the same calls the recompiler
 *          makes -- and prints the cycle count each model produces for each
 *          block. The output is the artifact: commit it, change the tables,
 *          run again, and diff. Nothing here asserts that timing must not
 *          change, because the point of a dependency fix is that it does.
 *          What it gives is every changed block, named, so the change can
 *          be read rather than trusted.
 *
 *          Deliberately not asserted: that cycle counts may only rise.
 *          Supplying a destination dependency where there was none can
 *          lower a later stall, by rewriting a register's availability
 *          timestamp to an earlier one, so "never faster" is not a sound
 *          invariant and a test that assumed it would fire falsely.
 *
 *          One thing IS asserted. A model that implements jump_cycles()
 *          prices its decode buffer at a branch by flushing it and putting
 *          the state back, because the recompiler keeps decoding past a
 *          branch it saw fall through. The state it puts back is a written
 *          list, and a list goes stale when the model grows a field. So
 *          every block is run a second time with that hook taken after
 *          every instruction, and the cycles must come out identical. A
 *          field missing from the list moves a cycle here and the run
 *          fails, naming the model and the block.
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

/* The timing models are not self-contained: some read the bus timing globals
   the CPU table normally fills in, and two of them branch on the selected CPU
   type. Fixing those here is what makes a run reproducible -- the numbers
   below are held constant across the baseline and the comparison, so they
   cancel out of the diff even though they are not any single real part.

   These are the 486DX2 bus figures from cpu_table.c, chosen because they are
   the only ones every model can be driven with; a model that wanted its own
   would read them from the CPU entry rather than from these globals. */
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

/* Set per model before its run, so that the two models which branch on the
   CPU type take the branch belonging to the model being measured rather than
   whatever happened to be left behind. */
static CPU  harness_cpu;
CPU        *cpu_s = &harness_cpu;

/* No feature bits. MMX and 3DNow! forms are outside this corpus, and claiming
   them would send the Pentium model down its MMX pairing paths for a corpus
   that contains no MMX. */
int
cpu_has_feature(UNUSED(int feature))
{
    return 0;
}

/* Only the 3DNow! 0F 0F path reads this, which this corpus does not reach. It
   exists so the models link, and returns a pointer into the block image so
   that a stray read cannot fault. */
static uint8_t pccache_backing[4096];

uint8_t *
getpccache(UNUSED(uint32_t a))
{
    return pccache_backing;
}

/* The K6 model's 0F 0F suffix read goes through fastreadb() and, inside an
   illegal LOCK chain, codegen_peekb(); neither is reached here, and these
   stand in for the emulator's definitions so the model links. */
int codegen_timing_peek      = 0;
int mem_a20_reset_line       = 0;
int mem_a20_reset_line_fetch = 0;

uint8_t
codegen_peekb(UNUSED(uint32_t addr))
{
    return 0;
}

uint8_t
readmembl_nh(UNUSED(uint32_t addr))
{
    return 0;
}

/* ------------------------------------------------------------------ */
/* The models under test                                               */
/* ------------------------------------------------------------------ */

/* cpu_type matters for two of these: the P6 model splits Pentium Pro from
   Pentium II and the K6 model splits the original K6 from the later cores, so
   each is driven as the part its file is named for rather than as whatever
   cpu_s happened to hold. */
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
};

#define NR_MODELS ((int) (sizeof(models) / sizeof(models[0])))

/* ------------------------------------------------------------------ */
/* The corpus                                                          */
/* ------------------------------------------------------------------ */

/* How the recompiler reaches the opcode, which decides what it hands the
   timing model. ESC_NONE: opcode is the first byte. ESC_0F: the 0F goes
   through the prefix entry point and the opcode is the byte after it.
   ESC_X87: the D8-DF escape goes through the prefix entry point and the
   "opcode" the model receives is the ModR/M byte, with fetchdat starting at
   that same byte rather than one past it. */
typedef enum {
    ESC_NONE = 0,
    ESC_0F,
    ESC_X87
} escape_t;

typedef struct {
    const char *text;
    escape_t    escape;
    int         len;
    uint8_t     bytes[8];
} insn_t;

#define I(text, ...)   { text, ESC_NONE, sizeof((uint8_t[]) { __VA_ARGS__ }), { __VA_ARGS__ } }
#define I0F(text, ...) { text, ESC_0F,   sizeof((uint8_t[]) { __VA_ARGS__ }), { __VA_ARGS__ } }
#define IX87(text, ...) { text, ESC_X87, sizeof((uint8_t[]) { __VA_ARGS__ }), { __VA_ARGS__ } }

/* 32-bit encodings. Memory operands use [ESI+ECX*4] and [EDI+ECX*4] so that
   address registers participate in dependencies, which is what makes the
   blocks interesting rather than a list of independent instructions. */
static const insn_t corpus[] = {
    /* --- one-byte ALU, the forms the deps tables already describe --- */
    I("ADD EAX,[ESI+ECX*4]",  0x03, 0x04, 0x8e),
    I("ADD [ESI+ECX*4],EAX",  0x01, 0x04, 0x8e),
    I("ADD EDX,EAX",          0x03, 0xd0),
    I("ADD ECX,2",            0x83, 0xc1, 0x02),
    I("OR  EBX,ECX",          0x0b, 0xd9),
    I("ADC EDX,EBX",          0x13, 0xd3),
    I("SBB EAX,EDX",          0x1b, 0xc2),
    I("AND EBP,ESI",          0x23, 0xee),
    I("SUB EDI,EBP",          0x2b, 0xfd),
    I("XOR EAX,EAX",          0x33, 0xc0),
    I("CMP ECX,20",           0x83, 0xf9, 0x14),
    I("CMP EDX,[EDI+ECX*4]",  0x3b, 0x14, 0x8f),
    I("TEST EAX,EBX",         0x85, 0xd8),
    I("TEST EAX,imm32",       0xa9, 0x00, 0x01, 0x00, 0x00),
    I("INC ECX",              0x41),
    I("DEC EBX",              0x4b),
    I("NEG EAX",              0xf7, 0xd8),
    I("NOT EDX",              0xf7, 0xd2),

    /* --- moves and addressing --- */
    I("MOV EAX,[ESI+ECX*4]",  0x8b, 0x04, 0x8e),
    I("MOV EBX,[ESI+ECX*4]+4",0x8b, 0x5c, 0x8e, 0x04),
    I("MOV [EDI+ECX*4],EAX",  0x89, 0x04, 0x8f),
    I("MOV EDX,EAX",          0x8b, 0xd0),
    I("MOV ECX,imm32",        0xb9, 0x14, 0x00, 0x00, 0x00),
    I("LEA EAX,[ESI+ECX*4]",  0x8d, 0x04, 0x8e),
    I("XCHG EAX,EBX",         0x93),
    I("PUSH EAX",             0x50),
    I("POP  EBX",             0x5b),
    I("PUSH [ESI+ECX*4]",     0xff, 0x34, 0x8e),

    /* --- shifts and rotates: flag producers with a group encoding --- */
    I("SHL EAX,3",            0xc1, 0xe0, 0x03),
    I("SHR EBX,1",            0xd1, 0xeb),
    I("SAR EDX,CL",           0xd3, 0xfa),
    I("ROL ECX,4",            0xc1, 0xc1, 0x04),
    I("RCR EBX,1",            0xd1, 0xdb),

    /* --- multiply and divide, which run long enough to expose stalls --- */
    I("MUL  EBX",             0xf7, 0xe3),
    I("IMUL EBX",             0xf7, 0xeb),
    I("DIV  ECX",             0xf7, 0xf1),
    I("IDIV ECX",             0xf7, 0xf9),
    I("IMUL EAX,EBX,imm8",    0x6b, 0xc3, 0x07),

    /* --- control flow --- */
    I("JL   short",           0x7c, 0x02),
    I("JNZ  short",           0x75, 0x02),
    I("JMP  short",           0xeb, 0x00),
    I("LOOP short",           0xe2, 0xfe),

    /* --- the 0F space this change is about --- */
    I0F("IMUL EAX,[EDI+ECX*4]", 0x0f, 0xaf, 0x04, 0x8f),
    I0F("IMUL EBX,EDX",         0x0f, 0xaf, 0xda),
    I0F("MOVZX EAX,BL",         0x0f, 0xb6, 0xc3),
    I0F("MOVZX EDX,[ESI+ECX*4]",0x0f, 0xb7, 0x14, 0x8e),
    I0F("MOVSX EBX,AL",         0x0f, 0xbe, 0xd8),
    I0F("BSF EAX,EBX",          0x0f, 0xbc, 0xc3),
    I0F("BSR EDX,ECX",          0x0f, 0xbd, 0xd1),
    I0F("BT  EAX,EDX",          0x0f, 0xa3, 0xd0),
    I0F("BTS EBX,3",            0x0f, 0xba, 0xeb, 0x03),
    I0F("BSWAP EAX",            0x0f, 0xc8),
    I0F("SHLD EAX,EBX,4",       0x0f, 0xa4, 0xd8, 0x04),
    I0F("SETL AL",              0x0f, 0x9c, 0xc0),
    I0F("SETNZ BL",             0x0f, 0x95, 0xc3),
    I0F("JL   long",            0x0f, 0x8c, 0x02, 0x00, 0x00, 0x00),
    I0F("JNZ  long",            0x0f, 0x85, 0x02, 0x00, 0x00, 0x00),
    I0F("XADD EBX,EAX",         0x0f, 0xc1, 0xc3),
    I0F("CMPXCHG EBX,ECX",      0x0f, 0xb1, 0xcb),

    /* 0F instructions whose destination is one of the registers the memory
       operands above address through. Without these the 486 and WinChip
       models are never reached by anything in this file: their only use of
       these tables is the address-register interlock, which compares the
       previous instruction's destinations against the next one's address
       registers, and every other 0F entry here writes EAX, EBX or EDX.
       BSF EDI,EAX doubles as the check on WIDE_REG -- opcode BC is even, so
       every model derives bit8 = 1 from its parity, and without that flag the
       destination would fold from EDI down to EBX. */
    I0F("MOVZX ECX,BL",         0x0f, 0xb6, 0xcb),
    I0F("BSF EDI,EAX",          0x0f, 0xbc, 0xf8),
    I0F("XADD ESI,EAX",         0x0f, 0xc1, 0xc6),
    I0F("BSWAP ESI",            0x0f, 0xce),

    /* The three 0F opcodes that select an instruction from ModR/M[5:3] and so
       need a group table rather than one entry: 0F BA is BT, BTS, BTR or BTC,
       0F 00 is Grp6 and 0F 01 is Grp7. One per distinct dependency shape, and
       the ones that write pick ECX, ESI or EDI so the address-register
       interlock in the 486 and WinChip models can see them.

       BT reads its operand and writes only the carry; the other three also
       write it back, which is the whole reason the group cannot be one entry.
       In Grp6 SLDT and STR write their operand where LLDT and LTR read theirs,
       and VERR and VERW read theirs and write ZF. In Grp7 SMSW writes and LMSW
       reads. Opcodes 00 and BA are even, so every model derives bit8 = 1 from
       their parity and these fold EBP..EDI onto EAX..EBX without WIDE_RM. */
    I0F("BT  EDX,4",            0x0f, 0xba, 0xe2, 0x04),
    I0F("BTR EDI,7",            0x0f, 0xba, 0xf7, 0x07),
    I0F("BTC ESI,1",            0x0f, 0xba, 0xfe, 0x01),
    I0F("SLDT CX",              0x0f, 0x00, 0xc1),
    I0F("STR SI",               0x0f, 0x00, 0xce),
    I0F("LLDT AX",              0x0f, 0x00, 0xd0),
    I0F("VERR AX",              0x0f, 0x00, 0xe0),
    I0F("SMSW ESI",             0x0f, 0x01, 0xe6),
    I0F("LMSW AX",              0x0f, 0x01, 0xf0),

    /* --- x87, driven through the D8-DF escape --- */
    IX87("FADD ST,ST(1)",     0xd8, 0xc1),
    IX87("FMUL ST,ST(2)",     0xd8, 0xca),
    IX87("FLD  real_32",      0xd9, 0x04, 0x8e),
    IX87("FSTP real_32",      0xd9, 0x1c, 0x8e),
    IX87("FILD int_32",       0xdb, 0x04, 0x8e),
    IX87("FADD real_64",      0xdc, 0x04, 0x8e),
    IX87("FDIV ST,ST(1)",     0xd8, 0xf1),
    IX87("FSQRT",             0xd9, 0xfa),
    IX87("FXCH ST(1)",        0xd9, 0xc9),
    IX87("FCOM ST(1)",        0xd8, 0xd1),
    /* D9 E0-FF, one per distinct stack-dependency shape in that range, so a
       change to opcode_deps_d9_mod3[] is visible here rather than reaching
       only FSQRT. FCHS reads and writes ST(0); FTST only reads it; FYL2X
       reads both ST(0) and ST(1) and leaves its result in the slot the pop
       makes ST(0); FPTAN writes ST(0) and pushes; FPREM reads ST(1) while
       reading and writing ST(0). */
    IX87("FCHS",              0xd9, 0xe0),
    IX87("FTST",              0xd9, 0xe4),
    IX87("FYL2X",             0xd9, 0xf1),
    IX87("FPTAN",             0xd9, 0xf2),
    IX87("FPREM",             0xd9, 0xf8),
    IX87("FDECSTP",           0xd9, 0xf6),
    IX87("FINCSTP",           0xd9, 0xf7)
};

#define CORPUS_SIZE ((int) (sizeof(corpus) / sizeof(corpus[0])))

/* ------------------------------------------------------------------ */
/* Block construction                                                  */
/* ------------------------------------------------------------------ */

/* Blocks are built by a fixed linear congruential generator rather than by
   hand, so the corpus is combined into dependency patterns nobody chose. The
   generator is written out here rather than taken from the C library so that
   the corpus is identical on every host and the committed baseline means
   something across machines. */
static uint32_t rng_state;

static uint32_t
rng_next(void)
{
    rng_state = (rng_state * 1103515245u) + 12345u;
    return (rng_state >> 16) & 0x7fff;
}

#define NR_BLOCKS       200
#define BLOCK_MIN_INSNS 2
#define BLOCK_MAX_INSNS 12
#define BLOCK_BASE      0x1000
#define OP_32           0x300

static uint8_t image[BLOCK_BASE + 256];

/* The casts are load-bearing. image is uint8_t, so each byte promotes to int
   and a top byte over 0x7f shifted 24 places overflows a signed int. That is
   undefined, and at -O3 the compiler acts on it: the 6x86 model charges 102
   more cycles over this corpus than it does at -O1. */
static uint32_t
read32(uint32_t addr)
{
    return image[addr] | ((uint32_t) image[addr + 1] << 8) | ((uint32_t) image[addr + 2] << 16)
        | ((uint32_t) image[addr + 3] << 24);
}

/* Lay one block into the image and return the instruction indices used. */
static int
build_block(int *picks, int *nr_picks)
{
    int len = 0;
    int n   = BLOCK_MIN_INSNS + (rng_next() % (BLOCK_MAX_INSNS - BLOCK_MIN_INSNS + 1));

    *nr_picks = 0;
    for (int i = 0; i < n; i++) {
        const insn_t *ins = &corpus[rng_next() % CORPUS_SIZE];

        if (len + ins->len > 200)
            break;
        memcpy(&image[BLOCK_BASE + len], ins->bytes, ins->len);
        picks[(*nr_picks)++] = (int) (ins - corpus);
        len += ins->len;
    }
    return len;
}

/* Feed one block to one model and return the cycles it charged. With price
   set, the model's jump_cycles() hook is taken after every instruction and
   its figure dropped: the hook prices the decode buffer by flushing it and
   restoring the state, so if the restore is complete the cycles come out the
   same as without it. codegen.c takes the hook only at a branch; after every
   instruction is the strongest form of the same question. */
static int
run_block(const codegen_timing_t *timing, int cpu_type, const int *picks, int nr_picks, int price)
{
    uint32_t addr = BLOCK_BASE;

    harness_cpu.cpu_type = cpu_type;

    codegen_block_cycles = 0;
    timing->block_start();

    for (int i = 0; i < nr_picks; i++) {
        const insn_t *ins = &corpus[picks[i]];
        uint32_t      op_pc;
        uint8_t       opcode;

        timing->start();

        switch (ins->escape) {
            case ESC_NONE:
                opcode = image[addr];
                op_pc  = addr + 1;
                timing->opcode(opcode, read32(op_pc), OP_32, op_pc);
                break;

            case ESC_0F:
                timing->prefix(image[addr], read32(addr + 1));
                opcode = image[addr + 1];
                op_pc  = addr + 2;
                timing->opcode(opcode, read32(op_pc), OP_32, op_pc);
                break;

            case ESC_X87:
                /* The escape byte goes through the prefix hook, and what the
                   model is then handed as its opcode is the ModR/M byte, with
                   fetchdat starting at that byte rather than past it. */
                timing->prefix(image[addr], read32(addr + 1));
                opcode = image[addr + 1];
                op_pc  = addr + 2;
                timing->opcode(opcode, read32(addr + 1), OP_32, op_pc);
                break;
        }

        if (price && timing->jump_cycles)
            (void) timing->jump_cycles();

        addr += ins->len;
    }

    timing->block_end();
    return codegen_block_cycles;
}

int
main(int argc, char **argv)
{
    const char *label = (argc > 1) ? argv[1] : "baseline";
    long        totals[NR_MODELS];

    memset(totals, 0, sizeof(totals));

    printf("# 86Box instruction timing characterization -- %s\n", label);
    printf("# %i blocks from a %i-instruction corpus, fixed generator seed.\n",
           NR_BLOCKS, CORPUS_SIZE);
    printf("# Cycles charged per block by each model. Diff two runs of this to\n");
    printf("# see what a change to codegen_timing_common.c did to every model.\n");
    printf("#\n");
    printf("block");
    for (int m = 0; m < NR_MODELS; m++)
        printf(",%s", models[m].name);
    printf(",instructions\n");

    for (int b = 0; b < NR_BLOCKS; b++) {
        int picks[BLOCK_MAX_INSNS];
        int nr_picks;

        /* Reseed per block so that a block's content does not depend on how
           many models ran before it, and so blocks can be compared one by one
           across runs even if the corpus grows at the end. */
        rng_state = 0x5eed0000u + (uint32_t) b;
        build_block(picks, &nr_picks);

        printf("%i", b);
        for (int m = 0; m < NR_MODELS; m++) {
            int block_cycles = run_block(models[m].timing, models[m].cpu_type, picks, nr_picks, 0);

            totals[m] += block_cycles;
            printf(",%i", block_cycles);
        }

        printf(",\"");
        for (int i = 0; i < nr_picks; i++)
            printf("%s%s", i ? " ; " : "", corpus[picks[i]].text);
        printf("\"\n");
    }

    printf("#\n# totals");
    for (int m = 0; m < NR_MODELS; m++)
        printf(",%s=%ld", models[m].name, totals[m]);
    printf("\n");

    /* The restore check, as a second pass so that the characterization
       above ran every model in exactly the baseline's sequence. Only the
       models that implement the hook have anything to prove; a model with
       no hook is not run twice, because not every block_start() resets all
       of a model's state -- the Pentium keeps its FPU pipeline latency
       across blocks -- and two runs of the same block need not agree. */
    for (int b = 0; b < NR_BLOCKS; b++) {
        int picks[BLOCK_MAX_INSNS];
        int nr_picks;

        rng_state = 0x5eed0000u + (uint32_t) b;
        build_block(picks, &nr_picks);

        for (int m = 0; m < NR_MODELS; m++) {
            int plain;
            int priced;

            if (!models[m].timing->jump_cycles)
                continue;

            plain  = run_block(models[m].timing, models[m].cpu_type, picks, nr_picks, 0);
            priced = run_block(models[m].timing, models[m].cpu_type, picks, nr_picks, 1);

            if (priced != plain)
                fatal("pricing the decode buffer changed the %s model's schedule on block %i:\n"
                      "%i cycles with the hook taken after every instruction, %i without.\n"
                      "codegen_timing_%s_jump_cycles() is not restoring the state it saves --\n"
                      "its flush-state list is missing a field.\n",
                      models[m].name, b, priced, plain, models[m].name);
        }
    }

    return 0;
}
