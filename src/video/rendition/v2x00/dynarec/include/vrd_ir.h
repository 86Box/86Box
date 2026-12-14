/* SPDX-License-Identifier: GPL-2.0-or-later
 * Mid-level Register IR for Verite V2200 RISC Dynamic Recompiler.
 * Supports delay-slot lowering, constant folding, strength reduction,
 * self-loop recognition, and register usage frequency profiling.
 */
#ifndef VRD_IR_H
#define VRD_IR_H

#include "vrd_decode.h"
#include "vrd_types.h"

#define VRD_MAX_IR_OPS       384u
#define VRD_MAX_TEMPS        24u
#define VRD_INLINE_ICACHE_LINES 3u
#define VRD_IR_REG_LIMIT     (VRD_REG_TEMP_BASE + VRD_MAX_TEMPS)

/* IR register encoding:
 *   0..31    : Verite constant registers (usually folded to imm32)
 *   32..63   : Special registers / FIFOs
 *   128..255 : Physical Verite GPRs (Seg already resolved at compile time!)
 *   256..271 : Internal IR temporaries (used for delay-slot condition/target capture) */
#define VRD_REG_TEMP_BASE    256u
#define VRD_REG_NONE         0xffffu
#define VRD_LOAD_PAIR        0x100u

/* A pending load names a physical GPR, optionally followed by its odd lane. */
static inline bool vrd_load_use_conflict(unsigned load, const uint64_t reads[2]) {
    if (load == 0u)
        return false;
    const unsigned index = (load & 0xffu) - 128u;
    const uint64_t lanes = (load & VRD_LOAD_PAIR) ? 3u : 1u;
    return (reads[index >> 6u] & (lanes << (index & 63u))) != 0u;
}

typedef enum vrd_ir_op {
    VRD_IR_NOP = 0,
    VRD_IR_MOV,          /* dst = src1 */
    VRD_IR_MOVI,         /* dst = imm */
    VRD_IR_ADD,          /* dst = src1 + src2 */
    VRD_IR_ADDI,         /* dst = src1 + imm */
    VRD_IR_SUB,          /* dst = src1 - src2 */
    VRD_IR_SUBI,         /* dst = src1 - imm */
    VRD_IR_SUBF,         /* dst = src2 - src1 */
    VRD_IR_SUBFI,        /* dst = imm - src1 */
    VRD_IR_AND,          /* dst = src1 & src2 */
    VRD_IR_ANDI,         /* dst = src1 & imm */
    VRD_IR_ANDN,         /* dst = src1 & ~src2 */
    VRD_IR_ANDNI,        /* dst = src1 & ~imm */
    VRD_IR_OR,           /* dst = src1 | src2 */
    VRD_IR_ORI,          /* dst = src1 | imm */
    VRD_IR_NOR,          /* dst = ~(src1 | src2) */
    VRD_IR_NORI,         /* dst = ~(src1 | imm) */
    VRD_IR_XOR,          /* dst = src1 ^ src2 */
    VRD_IR_XORI,         /* dst = src1 ^ imm */
    VRD_IR_MUL,          /* dst = (uint32_t)((int64_t)(int32_t)src1 * (int32_t)src2 >> imm) */
    VRD_IR_MULI,         /* dst = (uint32_t)((int64_t)(int32_t)src1 * (int32_t)imm2 >> imm) */
    VRD_IR_SHL,          /* dst = src1 << (src2 & 31) */
    VRD_IR_SHLI,         /* dst = src1 << (imm & 31) */
    VRD_IR_SHR,          /* dst = src1 >> (src2 & 31) */
    VRD_IR_SHRI,         /* dst = src1 >> (imm & 31) */
    VRD_IR_SAR,          /* dst = (int32_t)src1 >> (src2 & 31) */
    VRD_IR_SARI,         /* dst = (int32_t)src1 >> (imm & 31) */
    VRD_IR_ROR,          /* dst = ror32(src1, src2 & 31) */
    VRD_IR_RORI,         /* dst = ror32(src1, imm & 31) */
    VRD_IR_SLT,          /* dst = (int32_t)src1 < (int32_t)src2 */
    VRD_IR_SLTI,         /* dst = (int32_t)src1 < (int32_t)imm */
    VRD_IR_SLTU,         /* dst = src1 < src2 */
    VRD_IR_SLTUI,        /* dst = src1 < imm */
    VRD_IR_SEQ,          /* dst = src1 == src2 */
    VRD_IR_SEQI,         /* dst = src1 == imm */
    VRD_IR_MIN,          /* dst = min_s32(src1, src2) */
    VRD_IR_MINI,         /* dst = min_s32(src1, imm) */
    VRD_IR_MAX,          /* dst = max_s32(src1, src2) */
    VRD_IR_MAXI,         /* dst = max_s32(src1, imm) */
    VRD_IR_AT,           /* dst = (src1 + src2) & 0xffff0000 */
    VRD_IR_ABS,          /* dst = abs_s32(src1) */
    VRD_IR_BSWAP,        /* reverse the bytes of a FIFO word */
    VRD_IR_CLIP,         /* clip = ((clip << 1) & 0xfc) | (((int32_t)src1 > (int32_t)src2) << 2) */
    VRD_IR_CLIPI,        /* clip with imm */
    VRD_IR_F2I,          /* dst = helper_f2i(src1, src2) */
    VRD_IR_F2II,         /* dst = helper_f2i(src1, imm) */
    VRD_IR_SEEDSR,       /* dst = helper_seedsr(src1, src2) */
    VRD_IR_SEEDSRI,      /* dst = helper_seedsr(src1, imm) */
    VRD_IR_SORT,         /* helper_sort(imm=packed_phys, src1, src2, dst=s3) */
    VRD_IR_LOAD,         /* dst = mem[src1 + imm], aux = width (1/2/4) */
    VRD_IR_STORE,        /* mem[src1 + imm] = src2, aux = width (1/2/4) */
    VRD_IR_SMC_CHECK,    /* stop after committing aux guest instructions if code changed */
    VRD_IR_STORE_YUV,    /* helper_store_yuv(aux=op, src1 + imm, src2) */
    VRD_IR_PREFETCH,     /* record the 8-byte aligned hint at src1 + imm */
    VRD_IR_PREFETCH_TIMED, /* schedule PRE at src1 + imm, imm2=PC, aux=prior insns */
    VRD_IR_READ_SPEC,    /* dst = helper_read_special(imm=reg), aux=Timer issue offset */
    VRD_IR_WRITE_SPEC,   /* helper_write_special(imm=reg, src1), aux=Timer issue offset */
    VRD_IR_FIFO_POP,     /* dst = helper_fifo_pop(imm=swap), imm2=pc (exits if empty) */
    VRD_IR_FIFO_PUSH,    /* helper_fifo_push(src1), imm2=pc (exits if full) */
    VRD_IR_FIFO_CHECK,   /* helper_fifo_check(imm=(need_out<<16)|need_in), aux=prior_insns, imm2=pc */
    VRD_IR_TRI_SHADOW,   /* helper_tri_shadow(imm=phys_reg, src1) */
    VRD_IR_SPR,          /* helper_spr(src1/imm=index, src2/imm2=value) */
    VRD_IR_GFX_CMD,      /* graphics at imm=pc, imm2=raw_ir, aux=prior_insns, dst=optional GPR link */
    VRD_IR_GRAPHICS_EXIT,/* helper_graphics_exit(imm=pc, imm2=raw_ir) and exit block */
    VRD_IR_HALT          /* set halted=true, exit_reason=HALT, pc=imm */
} vrd_ir_op;

typedef enum vrd_term_kind {
    VRD_TERM_FALLTHROUGH = 0, /* Unconditional exit to next_pc (chainable) */
    VRD_TERM_JUMP_DIRECT,     /* Unconditional direct jump to target_pc (chainable) */
    VRD_TERM_BRANCH_COND,     /* Conditional branch on cond_reg (op 0x60..0x65) to target_pc / fallthrough_pc (both chainable!) */
    VRD_TERM_JUMP_INDIRECT,   /* Indirect jump via target_reg (jmprl) */
    VRD_TERM_HALT,            /* HALT instruction */
    VRD_TERM_EXIT_HELPER      /* Early exit handled by IR op (graphics/special/fault) */
} vrd_term_kind;

typedef struct vrd_ir_node {
    vrd_ir_op op;
    uint16_t  dst;
    uint16_t  src1;
    uint16_t  src2;
    uint8_t   aux;       /* width (1/2/4), shift, branch cond, etc. */
    uint8_t   dead;      /* marked dead by optimizer */
    uint32_t  imm;
    uint32_t  imm2;
} vrd_ir_node;

typedef struct vrd_ir_block {
    uint32_t      start_pc;
    uint32_t      end_pc;         /* exclusive byte end of decoded guest instructions */
    uint32_t      guest_insns;    /* number of guest instructions retired by this block */
    uint32_t      guest_cycles;   /* estimated cycle cost for down-counter */
    uint8_t       cycles_at[VRD_MAX_BLOCK_INSNS + 1u]; /* prefix clocks at early exits */
    uint16_t      load_at[VRD_MAX_BLOCK_INSNS + 1u]; /* pending load after retirement */
    uint64_t      entry_reads[2];
    uint64_t      issue_reads[2];
    uint32_t      seg_snapshot;   /* seg & 0x7777 used when compiling */
    uint32_t      drawctl_key;    /* drawctl & 0x400f used when compiling */
    bool          uses_seg;       /* true if block accessed any r64..r127 */
    bool          uses_tri_shadow;/* true if block wrote r128..r175 or depends on DrawCtl */
    bool          mutates_keys;   /* true if block modifies Seg or DrawCtl (forbids chaining out!) */
    bool          has_self_loop;  /* true if conditional/direct jump loops back to start_pc */
    bool          overflow;       /* an IR node or temporary exceeded the backend limits */
    bool          smc_sensitive;  /* true if page is marked hot-SMC */
    bool          timed_loads;
    bool          has_timer;
    uint8_t       timed_i_line_shift;
    uint8_t       timed_d_line_shift;
    uint8_t       timed_i_line_count;
    uint32_t      timed_i_line_tag;
    uint32_t      icache_set_mask;
    uint32_t      dcache_set_mask;
    uint16_t      line_off_tag;
    uint16_t      line_off_ready;
    uint16_t      line_off_valid;
    uint16_t      line_stride;
    uint16_t      zero_seed_index;
    bool          unsigned_seed_shift;

    vrd_ir_node   ops[VRD_MAX_IR_OPS];
    uint32_t      op_count;

    /* Terminator (evaluated AFTER delay slot) */
    vrd_term_kind term;
    uint8_t       branch_op;      /* 0x60..0x65 for VRD_TERM_BRANCH_COND */
    uint16_t      cond_reg;       /* captured condition/target IR reg */
    uint32_t      target_pc;
    uint32_t      fallthrough_pc;

    /* Register usage frequency for multi-GPR allocator */
    uint16_t      gpr_reads[256];
    uint16_t      gpr_writes[256];
} vrd_ir_block;

typedef struct vrd_lowering_mode {
    uint32_t seg, drawctl;
    const rvux_profile *profile;
    bool has_seed;
    bool strict_memory_bounds;
    bool has_spr, has_graphics, allow_tri_z_clear;
    bool prefetch_requires_interpreter;
    bool timed_prefetch;
} vrd_lowering_mode;

bool vrd_ir_can_lower(const vrd_lowering_mode *mode, const vrd_insn *in, const vrd_insn *slot);

bool vrd_ir_build(const vrd_cpu *cpu, uint32_t pc, bool hot_smc_page, unsigned max_insns, vrd_ir_block *out);
void vrd_ir_optimize(vrd_ir_block *blk, bool enable_folding);

#endif
