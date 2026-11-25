/*
 * 86Box    A hypervisor and IBM PC system emulator that specializes in
 *          running old operating systems and software designed for IBM
 *          PC systems and compatibles from 1981 through fairly recent
 *          system designs based on the PCI bus.
 *
 *          This file is part of the 86Box distribution.
 *
 *          InstLatx64 replay: emitting one instruction form and charging it
 *          through a timing model.
 *
 *          The method is the InstLatx64 harness's own, run against a model
 *          instead of against silicon:
 *
 *            latency     N copies chained through one register, so each
 *                        waits on the one before it. Cycles / N.
 *            throughput  N copies across disjoint register pairs, so
 *                        nothing waits on anything. Cycles / N.
 *
 *          Both read `codegen_block_cycles`, which is what the recompiler
 *          actually consumes, so this measures the shipping path and not a
 *          test-only view of it. The instruction stream is fed through the
 *          real codegen_timing_t entry points, prefixes included, in the
 *          order the recompiler drives them.
 *
 * Authors: skiretic.
 *
 *          Copyright 2026 skiretic.
 */
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <wchar.h>

#include <86box/86box.h>
#include "cpu.h"
#include <86box/mem.h>
#include "codegen.h"
#include "codegen_ops.h"
#include "codegen_timing_common.h"
#include "throughput_emit.h"

/* ------------------------------------------------------------------ */
/* Operand sets                                                        */
/* ------------------------------------------------------------------ */

/* Independent destination registers and sources that are never written, so a
   throughput run has no dependency of any kind in it.

   Eight architectural registers allow four disjoint pairs at 16 and 32 bits.
   At 8 bits only four registers are addressable at all -- AH..BH alias onto
   EAX..EBX, which is what the models' register masking does with them -- so
   the disjoint set is two pairs, not four. Rotating a byte form through the
   32-bit sets would put AH on top of EAX and make a "throughput" run four
   dependency chains wearing eight register names. */
static const int dst_regs[4]  = { 0, 1, 2, 3 }; /* EAX ECX EDX EBX */
static const int src_regs[4]  = { 4, 5, 6, 7 }; /* ESP EBP ESI EDI */
static const int dst_regs8[2] = { 0, 1 };       /* AL CL */
static const int src_regs8[2] = { 2, 3 };       /* DL BL */

/* The same, less ECX, for a form that takes its shift count from CL. Rotating
   such a form through ECX puts one copy's destination on the count every later
   copy reads, so the "independent" run is a dependency chain wearing four
   register names -- the byte case worst of all, where half the copies write
   it. The group encodings have no register source, so the byte form gives up
   nothing by taking DL and BL as destinations. */
static const int dst_regs_no_cl[3]  = { 0, 2, 3 }; /* EAX EDX EBX */
static const int src_regs_no_cl[3]  = { 5, 6, 7 }; /* EBP ESI EDI */
static const int dst_regs8_no_cl[3] = { 0, 2, 3 }; /* AL DL BL */
static const int src_regs8_no_cl[3] = { 0, 2, 3 }; /* unused: no register source */

/* Whether a form's count comes from CL, by encoding rather than by name:
   D2 and D3 are the shift and rotate group by CL, 0F A5 and 0F AD are SHLD
   and SHRD by CL. Same keying the timing-table generator departs on. */
static int
form_reads_cl(const throughput_form_t *form)
{
    if (form->enc == ENC_RM_EXT)
        return (form->opcode == 0xd2) || (form->opcode == 0xd3);
    if (form->enc == ENC_0F_REG_RM)
        return (form->opcode == 0xa5) || (form->opcode == 0xad);
    return 0;
}

/* The stack slots an x87 form with an explicit ST(i) operand rotates through
   for its independent run.

   ST(0) is excluded: it is the implicit operand of every such form, and it is
   only read by them, so it is this file's equivalent of a source register
   nothing writes. That leaves seven disjoint destinations. 64 does not divide
   by seven, which costs nothing -- the block is charged in full and divided by
   the number of copies, not by the number of sets.

   No rotation exists for the forms that write ST(0), rotate the whole stack,
   or have no destination; for those the two runs emit the same bytes, which
   is what the InstLatx64 harness itself measures for them. */
#define NR_ST_SLOTS 7
/* The slot the chained run of an x87 form runs through, where the form's
   result goes to ST(i) rather than ST(0). Any non-zero slot serves. */
#define X87_CHAIN_SLOT 1

#define BLOCK_BASE 0x1000
/* Longest form here is eight operand-size prefixes and a NOP. */
#define MAX_INSN   16
/* Operand-size prefixes ahead of one opcode, plus the 0F escape. */
#define MAX_PREFIX 9

static uint8_t image[BLOCK_BASE + (NR_COPIES * MAX_INSN) + MAX_INSN];

/* Where each emitted instruction's opcode byte sits, and the prefixes ahead of
   it, so the block can be replayed through the model's entry points the way
   the recompiler drives them. */
static struct {
    uint32_t opcode_at;
    int      nr_prefixes;
    uint8_t  prefix[MAX_PREFIX];
} emitted[NR_COPIES];

/* The casts are load-bearing: image is uint8_t, each byte promotes to int, and
   a top byte over 0x7f shifted 24 places overflows a signed int. Undefined,
   and the optimizer does act on it at -O3. */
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

static void
add_prefix(int index, uint32_t addr, uint8_t prefix)
{
    if (emitted[index].nr_prefixes == MAX_PREFIX)
        fatal("add_prefix: more than %i prefixes at %08x\n", MAX_PREFIX, addr);

    emitted[index].prefix[emitted[index].nr_prefixes++] = prefix;
}

/* Emit an immediate of the form's operand width: one byte at 8, two at 16,
   four at 32. The value is arbitrary -- the models read instruction length
   and register fields, never operand values. */
static uint32_t
emit_immz(uint32_t addr, int width)
{
    image[addr++] = 0x01;
    if (width == 8)
        return addr;
    image[addr++] = 0x00;
    if (width == 16)
        return addr;
    image[addr++] = 0x00;
    image[addr++] = 0x00;
    return addr;
}

/* SIB shapes. scale is the two-bit field, so 3 is a factor of eight. */
static uint8_t
sib(int scale, int index, int base)
{
    return (uint8_t) ((scale << 6) | (index << 3) | base);
}

/* Index 100 is the encoding for "no index register", so ESP cannot be one.
   The sources are never written, so two copies sharing an index is harmless. */
static int
lea_index(int src)
{
    return (src == 4) ? 5 : src;
}

/* Emit one copy at addr, returning the address just past it. */
static uint32_t
emit(const throughput_form_t *form, uint32_t addr, int index, int dst, int src)
{
    emitted[index].nr_prefixes = 0;

    for (int c = 0; c < form->nr66; c++) {
        image[addr] = 0x66;
        add_prefix(index, addr++, 0x66);
    }

    if (form->width == 16) {
        image[addr] = 0x66;
        add_prefix(index, addr++, 0x66);
    }

    switch (form->enc) {
        case ENC_0F_NONE:
        case ENC_0F_REG_RM:
        case ENC_0F_RM_REG:
        case ENC_0F_REG_RM_IMM8:
        case ENC_0F_RM_EXT:
        case ENC_0F_RM_IMM8:
        case ENC_0F_SHORT_REG:
            image[addr] = 0x0f;
            add_prefix(index, addr++, 0x0f);
            break;

        /* The x87 escape is a prefix to the model, and the ModR/M byte after
           it is what the model is then handed as an opcode. */
        case ENC_X87_NONE:
        case ENC_X87_STI:
            image[addr] = form->opcode;
            add_prefix(index, addr++, form->opcode);
            break;

        default:
            break;
    }

    emitted[index].opcode_at = addr;

    switch (form->enc) {
        case ENC_NONE:
        case ENC_0F_NONE:
            image[addr++] = form->opcode;
            break;

        case ENC_NONE_IMM8:
            image[addr++] = form->opcode;
            image[addr++] = 0x0a;
            break;

        /* Destination in the reg field, source in r/m. */
        case ENC_REG_RM:
        case ENC_0F_REG_RM:
            image[addr++] = form->opcode;
            image[addr++] = 0xc0 | (dst << 3) | src;
            break;

        case ENC_REG_RM_IMM8:
            image[addr++] = form->opcode;
            image[addr++] = 0xc0 | (dst << 3) | src;
            image[addr++] = 0x01;
            break;

        case ENC_REG_RM_IMMZ:
            image[addr++] = form->opcode;
            image[addr++] = 0xc0 | (dst << 3) | src;
            addr          = emit_immz(addr, form->width);
            break;

        /* Destination in the r/m field, source in reg. */
        case ENC_RM_REG:
        case ENC_0F_RM_REG:
            image[addr++] = form->opcode;
            image[addr++] = 0xc0 | (src << 3) | dst;
            break;

        case ENC_0F_REG_RM_IMM8:
            image[addr++] = form->opcode;
            image[addr++] = 0xc0 | (src << 3) | dst;
            image[addr++] = 0x01;
            break;

        /* Group encodings: the extension sits in reg, the operand in r/m. */
        case ENC_RM_EXT:
        case ENC_0F_RM_EXT:
            image[addr++] = form->opcode;
            image[addr++] = 0xc0 | (form->ext << 3) | dst;
            break;

        case ENC_RM_IMM8:
        case ENC_0F_RM_IMM8:
            image[addr++] = form->opcode;
            image[addr++] = 0xc0 | (form->ext << 3) | dst;
            image[addr++] = 0x01;
            break;

        case ENC_RM_IMMZ:
            image[addr++] = form->opcode;
            image[addr++] = 0xc0 | (form->ext << 3) | dst;
            addr          = emit_immz(addr, form->width);
            break;

        case ENC_ACC_IMM:
            image[addr++] = form->opcode;
            addr          = emit_immz(addr, form->width);
            break;

        case ENC_SHORT_REG:
        case ENC_0F_SHORT_REG:
            image[addr++] = form->opcode + dst;
            break;

        case ENC_SHORT_REG_IMM:
            image[addr++] = form->opcode + dst;
            addr          = emit_immz(addr, form->width);
            break;

        /* x87. The escape byte is already emitted, as a prefix; what is left
           is the ModR/M byte, every bit of which the opcode map fixes except
           the stack index in its low three bits. `dst` carries that index. */
        case ENC_X87_NONE:
            image[addr++] = form->ext;
            break;

        case ENC_X87_STI:
            image[addr++] = (uint8_t) (form->ext + dst);
            break;

        /* LEA. mod selects whether a displacement follows, r/m = 100 selects
           the SIB byte, and the base is the register the chain runs through.
           Base 101 means a 32-bit displacement instead of a register when mod
           is 0, so EBP is never a base here -- dst_regs stops at EBX. Index
           100 means no index at all, so ESP is never an index: without the
           swap one copy in four would carry a different addressing form from
           the one the dump row names. */
        case ENC_LEA_BI:
            image[addr++] = form->opcode;
            image[addr++] = 0x04 | (dst << 3);
            image[addr++] = sib(0, lea_index(src), dst);
            break;

        case ENC_LEA_BI_D8:
            image[addr++] = form->opcode;
            image[addr++] = 0x44 | (dst << 3);
            image[addr++] = sib(0, lea_index(src), dst);
            image[addr++] = 0x08;
            break;

        case ENC_LEA_BI8:
            image[addr++] = form->opcode;
            image[addr++] = 0x04 | (dst << 3);
            image[addr++] = sib(3, lea_index(src), dst);
            break;

        case ENC_LEA_BI8_D8:
            image[addr++] = form->opcode;
            image[addr++] = 0x44 | (dst << 3);
            image[addr++] = sib(3, lea_index(src), dst);
            image[addr++] = 0x08;
            break;

        default:
            fatal("emit: unhandled encoding %i for %s\n", form->enc, form->form);
    }

    return addr;
}

/* ------------------------------------------------------------------ */
/* Running one form                                                    */
/* ------------------------------------------------------------------ */

/* Address size 32 throughout. Operand size follows the form: a 16-bit form
   carries the operand-size prefix, and the model is told the same thing the
   recompiler would tell it. */
#define OP_32(width) ((width) == 16 ? 0x200 : 0x300)

double
throughput_measure(const codegen_timing_t *timing, const throughput_form_t *form, int chained)
{
    uint32_t   addr    = BLOCK_BASE;
    int        x87     = ENC_IS_X87(form->enc);
    int        byte    = (form->width == 8);
    int        no_cl   = form_reads_cl(form);
    const int *dsts    = no_cl ? (byte ? dst_regs8_no_cl : dst_regs_no_cl)
                               : (byte ? dst_regs8 : dst_regs);
    const int *srcs    = no_cl ? (byte ? src_regs8_no_cl : src_regs_no_cl)
                               : (byte ? src_regs8 : src_regs);
    int        nr_sets = no_cl ? 3 : (byte ? 2 : 4);

    memset(image, 0x90, sizeof(image));

    for (int c = 0; c < NR_COPIES; c++) {
        int dst;
        int src;

        if (chained) {
            /* One register for both operands, so every copy reads what the
               copy before it wrote. Where the dump names the register its own
               chain runs through, use that one instead. */
            if (x87)
                dst = (form->chain_reg >= 0) ? form->chain_reg : X87_CHAIN_SLOT;
            else
                dst = (form->chain_reg >= 0) ? form->chain_reg : dsts[0];
            src = dst;
        } else if (x87) {
            /* ST(1)..ST(7). ST(0) is the shared operand these forms only
               read, so it is left out of the rotation. */
            dst = 1 + (c % NR_ST_SLOTS);
            src = dst;
        } else {
            dst = dsts[c % nr_sets];
            src = srcs[c % nr_sets];
        }

        addr = emit(form, addr, c, dst, src);
    }

    codegen_block_cycles = 0;
    timing->block_start();

    for (int c = 0; c < NR_COPIES; c++) {
        uint32_t at = emitted[c].opcode_at;
        /* 86Box hands the model the four bytes at op_pc, which for an ordinary
           instruction is the byte after the opcode and for an x87 escape is
           the ModR/M byte the model was handed as its opcode -- the escape
           arm of codegen.c's prefix switch sets pc_off = -1, so fetchdat is
           not shifted past it. op_pc addresses the byte after the ModR/M
           either way. */
        uint32_t fetchdat = read32(at + (x87 ? 0 : 1));

        timing->start();

        for (int p = 0; p < emitted[c].nr_prefixes; p++)
            timing->prefix(emitted[c].prefix[p], read32(at));

        timing->opcode(image[at], fetchdat, OP_32(form->width), at + 1);
    }

    timing->block_end();

    return (double) codegen_block_cycles / (double) NR_COPIES;
}
