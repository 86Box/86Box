/*
 * 86Box    A hypervisor and IBM PC system emulator that specializes in
 *          running old operating systems and software designed for IBM
 *          PC systems and compatibles from 1981 through fairly recent
 *          system designs based on the PCI bus.
 *
 *          This file is part of the 86Box distribution.
 *
 *          InstLatx64 replay: the instruction forms and the emitter that
 *          drives one of them through a timing model.
 *
 *          The InstLatx64 project runs the AIDA64/EVEREST instruction
 *          latency harness on physical parts and publishes the raw output.
 *          Every part it measures is measured by the same harness, so one
 *          replay serves every model in the tree: a form is emitted N times
 *          as a dependency chain to get its latency and N times across
 *          disjoint operands to get its throughput, and the model is driven
 *          through the same codegen_timing_t entry points the recompiler
 *          uses.
 *
 *          The measured figures themselves live in a generated header, one
 *          per model, produced by src/cpu/tests/k5/gen_throughput_table.py from
 *          the raw dumps. No figure is typed by hand.
 *
 * Authors: skiretic.
 *
 *          Copyright 2026 skiretic.
 */

#ifndef THROUGHPUT_EMIT_H
#define THROUGHPUT_EMIT_H

/* Register forms only. A memory operand would fold the load unit's timing and
   an addressing mode into the same figure, which makes a disagreement
   unattributable -- and AMD's and Intel's own tables split by addressing mode
   for the same reason. LEA is the exception that proves it: it carries an
   addressing mode and no memory access. */
typedef enum {
    /* One-byte opcode, no ModR/M and no immediate. */
    ENC_NONE,
    /* One-byte opcode with an 8-bit immediate and no ModR/M. */
    ENC_NONE_IMM8,
    /* Two-byte 0F opcode, no ModR/M. */
    ENC_0F_NONE,
    /* opcode /r, mod = 11. The destination is the r/m field. */
    ENC_RM_REG,
    /* opcode /r, mod = 11. The destination is the reg field. */
    ENC_REG_RM,
    /* opcode /r ib, mod = 11. Destination in reg, 8-bit immediate. */
    ENC_REG_RM_IMM8,
    /* opcode /r iz, mod = 11. Destination in reg, immediate sized by width. */
    ENC_REG_RM_IMMZ,
    /* Two-byte 0F opcode /r, mod = 11, destination in the reg field. */
    ENC_0F_REG_RM,
    /* Two-byte 0F opcode /r, mod = 11, destination in the r/m field. */
    ENC_0F_RM_REG,
    /* Two-byte 0F opcode /r ib, mod = 11, destination in the r/m field. */
    ENC_0F_REG_RM_IMM8,
    /* Two-byte 0F group opcode with the extension in reg, no immediate. */
    ENC_0F_RM_EXT,
    /* Two-byte 0F group opcode with the extension in reg, 8-bit immediate. */
    ENC_0F_RM_IMM8,
    /* Two-byte 0F opcode carrying the register in its low three bits. */
    ENC_0F_SHORT_REG,
    /* Group opcode with the extension in reg, an 8-bit immediate after. */
    ENC_RM_IMM8,
    /* Group opcode with the extension in reg, an immediate sized by width. */
    ENC_RM_IMMZ,
    /* Group opcode with the extension in reg and no immediate. */
    ENC_RM_EXT,
    /* Accumulator form: opcode then an immediate sized by width, no ModR/M. */
    ENC_ACC_IMM,
    /* Register encoded in the low three bits of the opcode. */
    ENC_SHORT_REG,
    /* The same, followed by an immediate sized by width. */
    ENC_SHORT_REG_IMM,
    /* LEA, one shape per addressing form the dumps measure. All four are
       SIB forms, so the base register is the one the chain runs through. */
    ENC_LEA_BI,     /* [base + index] */
    ENC_LEA_BI_D8,  /* [base + index + disp8] */
    ENC_LEA_BI8,    /* [base + index * 8] */
    ENC_LEA_BI8_D8, /* [base + index * 8 + disp8] */
    /* x87. The escape byte D8..DF is emitted as a prefix and the ModR/M byte
       is what the model receives as its opcode -- see throughput_measure().
       The opcode field carries the escape and the ext field the whole ModR/M
       byte, because for a register form every bit of it is fixed by the
       opcode map rather than by an operand. */
    ENC_X87_NONE,   /* ModR/M is ext exactly. */
    ENC_X87_STI     /* ModR/M is ext plus the stack index. */
} throughput_enc_t;

/* The x87 escape byte reaches the model through the prefix entry point, not
   the opcode one, so the encoding decides how the block is replayed. */
#define ENC_IS_X87(e) ((e) == ENC_X87_NONE || (e) == ENC_X87_STI)

typedef struct {
    /* The form string exactly as the InstLatx64 dump writes it, leading
       spaces and all, so the join back to the corpus is a string compare and
       not a guess. */
    const char      *form;
    double           silicon_latency;
    double           silicon_throughput;
    throughput_enc_t enc;
    /* The opcode byte; for the x87 encodings, the D8..DF escape byte. */
    uint8_t          opcode;
    /* Extension in the ModR/M reg field, for the group encodings; the whole
       ModR/M byte, less any stack index, for the x87 encodings. */
    uint8_t          ext;
    /* 16 emits an operand-size prefix; 8 selects the byte-wide opcode, which
       for every form here is the even opcode of the pair. */
    uint8_t          width;
    /* Operand-size prefixes emitted on their own, ahead of the opcode, for
       the NOP rows that measure decode bandwidth rather than an operation. */
    uint8_t          nr66;
    /* The register the chained run uses as the form's explicit operand, where
       the dump names one -- the one-operand multiplies, whose rows are split
       by which half of the result the chain runs through. -1 takes the
       harness's default. For the x87 encodings this is the stack index ST(i)
       instead. */
    int8_t           chain_reg;
    /* Non-zero when the dump row's figure is not the one to hold this model
       to, and why. The generated header names the reasons and says which
       apply to the model it was generated for: an operand-value shortcut and
       a count-of-zero shift are properties of what the harness fed the
       instruction and hold on every part it ran on, while a figure the K5
       disks in k5/silicon contradict is a statement about the K5 corpus and
       is not carried into another model's header. Such a row is printed and
       scored neither way. */
    uint8_t          early_out;
    /* Non-zero when one part alone measured this form, so the figure has no
       corroboration. Scored like any other -- a gap is still a gap -- but
       counted apart, because agreement between parts is the strongest thing
       this corpus has and a single reading must never be read as one. Zero
       on every row of a corpus where two or more parts agreed. */
    uint8_t          uncorroborated;
} throughput_form_t;

/* Copies per run. The same count the InstLatx64 harness reports against: the
   figure is cycles for the block divided by the number of copies, so decode
   and drain at the ends of the block are diluted rather than counted. */
#define NR_COPIES 64

/* The measured figures are good to about one cycle of accuracy:
   they come through a benchmark harness, carry its loop overhead, and are
   quantised to whole nanoseconds before conversion to cycles. So a
   disagreement inside one cycle is not evidence about the model, and is
   reported without being counted against it. */
#define TOLERANCE 1.0

/* Build NR_COPIES copies of one form and charge them through one model.
   With chained set every copy waits on the one before it, which is the
   dump's latency column; otherwise the copies rotate through disjoint
   registers or stack slots and none waits on anything, which is its
   throughput column. Returns cycles per instruction. */
double throughput_measure(const codegen_timing_t *timing, const throughput_form_t *form,
                          int chained);

#endif /* THROUGHPUT_EMIT_H */
