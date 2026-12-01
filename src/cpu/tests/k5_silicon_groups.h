/*
 * 86Box    A hypervisor and IBM PC system emulator that specializes in
 *          running old operating systems and software designed for IBM
 *          PC systems and compatibles from 1981 through fairly recent
 *          system designs based on the PCI bus.
 *
 *          This file is part of the 86Box distribution.
 *
 *          AMD-K5 timing model -- the group encoders' shared vocabulary.
 *
 *          A row of the silicon replay is a GROUP: the handful of x86
 *          instructions one of the disk harness's templates holds, encoded
 *          as the recompiler sees them. The encoders live in two files --
 *          k5_silicon_test.c for disks 1, 3 and 4, k5_silicon_disk5.c for
 *          disk 5 -- so the types and the byte-level shorthands they both
 *          use are here rather than duplicated.
 *
 * Authors: skiretic.
 *
 *          Copyright 2026 skiretic.
 */
#ifndef K5_SILICON_GROUPS_H
#define K5_SILICON_GROUPS_H

#include <stdint.h>

#define MODE_REAL16 0
#define MODE_PROT32 1

/* One x86 instruction, as the recompiler sees it: the prefixes it carries and
   then the opcode and everything after. nr_prefixes counts the 0F escape,
   which 86Box's decoder drives through the prefix entry point exactly as it
   drives 66h. */
#define MAX_INSN_BYTES 8

typedef struct {
    uint8_t len;
    uint8_t nr_prefixes;
    /* An x87 escape. 86Box drives D8..DF through the prefix entry point and
       hands the model the ModR/M byte as its opcode, with fetchdat starting
       AT that byte rather than after it -- the escape arm of codegen.c's
       prefix switch sets pc_off = -1 so fetchdat is not shifted past it.
       op_pc addresses the byte after the ModR/M either way. */
    uint8_t x87;
    /* Bytes after this instruction that the disk's template holds and the
       part never executes -- the NOPs a taken branch jumps over. They are
       not fed to the model, but they move the next instruction's address,
       which the model reads for its 16-byte byte-queue window. */
    uint8_t gap;
    /* A conditional branch whose outcome the disk row fixes: the model is
       told it after the opcode, as the part's predictor would learn it. A
       row's every conditional must say, or the model reads it as having
       fallen through. */
    uint8_t cond;
    uint8_t taken;
    uint8_t byte[MAX_INSN_BYTES];
} k5_insn_t;

/* Sixteen, not eight: disk 5's spaced-branch rows are four taken branches with
   three NOPs between each pair, and the group is the whole sixteen. */
#define MAX_GROUP_INSNS 16

typedef struct {
    int       nr_insns;
    k5_insn_t insn[MAX_GROUP_INSNS];
} k5_group_t;

/* The disks' operand buffer, symbol by symbol, at the offsets the disk
   sources assign (disk 7's; disk 4's for the FD_ and FW_DST rows). The
   model relates two memory operands by their addresses -- same location,
   same cache bank (bits 3:2), same line -- so a template with two operands
   must encode them where the disk had them. SYM_BASE is 32-aligned, as the
   buffers were on the disks that printed their load segment. SL and LINE
   are the seventh disk's own 32-aligned scratch lines. Every template here
   uses a 16-bit absolute displacement, which is what nasm produces for
   `[GEN + 20]` in 16-bit code, and its LENGTH moves the following
   instruction inside the 16-byte byte-queue window. */
enum {
    FQ_ONE   = 0,
    FQ_A     = 8,
    FQ_C     = 16,
    FQ_SQ    = 24,
    FQ_BIG   = 32,
    FQ_PI    = 40,
    FD_PI    = 56,
    FD_ONE   = 60,
    FI_A     = 64,
    FI_B     = 68,
    FD_A     = 76,
    FQ_DST   = 80,
    FD_DST   = 96,
    FD_C     = 100,
    FI_DST   = 104,
    FW_DST   = 120,
    FT_SRC   = 128,
    FT_DST   = 144,
    FQ_TWO   = 160,
    FW_B     = 168,
    BCD_SRC  = 176,
    BCD_DST  = 192,
    GEN      = 208,
    FQ_SMALL = 304,
    FQ_TINY  = 312,
    FQ_NEAR1 = 320,
    FQ_1E5   = 328,
    GEN2     = 344,
    SL       = 0x1000,
    LINE     = 0x1100
};
#define SYM_BASE    0x1000
#define SYM_LO(sym) ((uint8_t) ((SYM_BASE + (sym)) & 0xff))
#define SYM_HI(sym) ((uint8_t) (((SYM_BASE + (sym)) >> 8) & 0xff))
/* The operand of a template that has only one. */
#define DISP16_LO SYM_LO(GEN)
#define DISP16_HI SYM_HI(GEN)

/* The same for a 32-bit absolute address, which is mod = 00 with r/m = 101
   in a 32-bit segment. Four displacement bytes, not two. */
#define DISP32_0  0x34
#define DISP32_1  0x12
#define DISP32_2  0x00
#define DISP32_3  0x00
#define MEM32(reg) (uint8_t) (0x05 | ((reg) << 3))

/* Memory operand at a 16-bit absolute address: mod = 00, r/m = 110. */
#define MEM16(reg) (uint8_t) (0x06 | ((reg) << 3))

extern void add_insn(k5_group_t *g, int nr_prefixes, int len, ...);
extern void add_x87(k5_group_t *g, int len, ...);

/* Shorthands for the shapes that recur. P is the number of leading prefix
   bytes, which is 0 for everything the templates assemble except the 32-bit
   operand forms (66h) and LSS and LFS (the 0F escape). */
#define I1(g, a)                add_insn(g, 0, 1, a)
#define I2(g, a, b)             add_insn(g, 0, 2, a, b)
#define I3(g, a, b, c)          add_insn(g, 0, 3, a, b, c)
#define I4(g, a, b, c, d)       add_insn(g, 0, 4, a, b, c, d)
#define I5(g, a, b, c, d, e)    add_insn(g, 0, 5, a, b, c, d, e)
#define I66_1(g, a)             add_insn(g, 1, 2, 0x66, a)
#define I66_2(g, a, b)          add_insn(g, 1, 3, 0x66, a, b)
#define I66_3(g, a, b, c)       add_insn(g, 1, 4, 0x66, a, b, c)
#define I66_5(g, a, b, c, d, e) add_insn(g, 1, 6, 0x66, a, b, c, d, e)
/* The 0F escape reaches the model through the prefix entry point exactly as
   66h does, so it counts as a prefix and the byte after it is the opcode. */
#define I0F_2(g, a, b)          add_insn(g, 1, 3, 0x0f, a, b)
#define I0F_4(g, a, b, c, d)    add_insn(g, 1, 5, 0x0f, a, b, c, d)
#define I66_0F_2(g, a, b)       add_insn(g, 2, 4, 0x66, 0x0f, a, b)

/* Register form: escape and ModR/M. */
#define X2(g, esc, modrm)       add_x87(g, 2, esc, modrm)
/* Memory form at a 16-bit absolute address: escape, ModR/M, two displacement
   bytes. The reg field carries the opcode extension. */
#define XM(g, esc, ext)         add_x87(g, 4, esc, MEM16(ext), DISP16_LO, DISP16_HI)
/* The same at a named operand of the disk's buffer. */
#define XMS(g, esc, ext, sym)   add_x87(g, 4, esc, MEM16(ext), SYM_LO(sym), SYM_HI(sym))

typedef void (*k5_build_t)(k5_group_t *g, int param);

typedef struct {
    const char *name;
    int         mode;
    k5_build_t  build;
} k5_builder_t;

extern const k5_builder_t k5_disk5_builders[];
extern const int          k5_disk5_nr_builders;
extern const k5_builder_t k5_disk7_builders[];
extern const int          k5_disk7_nr_builders;

#endif /* K5_SILICON_GROUPS_H */
