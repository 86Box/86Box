/* SPDX-License-Identifier: GPL-2.0-or-later
 * AArch64 (ARM64) Dynamic Recompiler Backend for Rendition Verite V2200 RISC.
 * Features:
 *   - 17-GPR register cache (6 callee-saved + 11 caller-saved) with LRU & dirty tracking
 *   - Zero-spill register-resident inner self-loops
 *   - Direct B rel26 block chaining (single 4-byte branch, ±128 MiB range!)
 *   - Single-instruction SMULL + LSR, BIC (ANDN), REV/REV16 BE load/store, CSEL min/max/abs
 *   - Inline 256-byte page SMC bitmap check (LDRB [X22, W1, UXTW] + CBNZ)
 */
#include "a64_emit.h"
#include "a64_regalloc.h"
#include "vrd_jit.h"
#include <stddef.h>

#define A64_FRAME_BYTES 192u /* 96B temp spill [0..95] + 96B saved regs [96..191] */

static inline uint32_t off_cpu(size_t off) { return (uint32_t)off; }

uint8_t *vrd_a64_emit_epilogue(vrd_jit *jit) {
    a64_buf b = {jit->code_buf, jit->code_used, jit->code_cap, false};
    uint8_t *entry = a64_cur(&b);

    a64_ldp_x(&b, A64_X27, A64_X28, A64_SP, 176);
    a64_ldp_x(&b, A64_X25, A64_X26, A64_SP, 160);
    a64_ldp_x(&b, A64_X23, A64_X24, A64_SP, 144);
    a64_ldp_x(&b, A64_X21, A64_X22, A64_SP, 128);
    a64_ldp_x(&b, A64_X19, A64_X20, A64_SP, 112);
    a64_ldp_x(&b, A64_X29, A64_X30, A64_SP, 96);
    a64_add_rri64(&b, A64_SP, A64_SP, A64_FRAME_BYTES);
    a64_ret(&b);

    if (b.overflow)
        return NULL;
    jit->code_used = b.pos;
    return entry;
}

void vrd_a64_patch_branch(uint8_t *patch_addr, const uint8_t *target_addr) {
    intptr_t delta = ((intptr_t)target_addr - (intptr_t)patch_addr) >> 2;
    uint32_t insn  = 0x14000000u | ((uint32_t)delta & 0x03ffffffu);
    memcpy(patch_addr, &insn, 4u);
}

static void emit_load_helper(a64_buf *b, vrd_helper_id id) {
    uint32_t h_off = off_cpu(offsetof(vrd_cpu, helpers) + (size_t)id * sizeof(uint64_t));
    a64_ldr_x(b, A64_X16, A64_X19, h_off);
}

static void emit_call_helper(a64_buf *b, vrd_helper_id id) {
    emit_load_helper(b, id);
    a64_blr(b, A64_X16);
}

static void emit_add_offset(a64_buf *b, int dst, int src, uint32_t offset) {
    if (!offset) {
        a64_mov_rr32(b, dst, src);
    } else if (offset <= 0xfffu) {
        a64_add_rri32(b, dst, src, offset);
    } else if (0u - offset <= 0xfffu) {
        a64_sub_rri32(b, dst, src, 0u - offset);
    } else {
        a64_mov_wi(b, A64_X16, offset);
        a64_add_rrr32(b, dst, src, A64_X16);
    }
}

static void emit_memory_address(a64_buf *b, int base, uint32_t offset, unsigned width) {
    emit_add_offset(b, A64_X1, base, offset);
    if (width > 1u)
        a64_and_rri32(b, A64_X1, A64_X1, ~(width - 1u));
}

static void emit_add_mem64_imm(a64_buf *b, uint32_t byte_off, uint32_t imm) {
    a64_ldr_x(b, A64_X16, A64_X19, byte_off);
    a64_add_rri64(b, A64_X16, A64_X16, imm & 0xfffu);
    a64_str_x(b, A64_X16, A64_X19, byte_off);
}

static void emit_store_mem32_imm(a64_buf *b, uint32_t byte_off, uint32_t imm) {
    if (imm == 0u) {
        a64_str_w(b, A64_ZR, A64_X19, byte_off);
    } else {
        a64_mov_wi(b, A64_X16, imm);
        a64_str_w(b, A64_X16, A64_X19, byte_off);
    }
}

static void emit_progress(a64_buf *b, unsigned cycles, unsigned insns) {
    a64_ldr_w(b, A64_X16, A64_X19, off_cpu(offsetof(vrd_cpu, cycles_left)));
    a64_sub_rri32(b, A64_X16, A64_X16, cycles & 0xfffu);
    a64_str_w(b, A64_X16, A64_X19, off_cpu(offsetof(vrd_cpu, cycles_left)));

    emit_add_mem64_imm(b, off_cpu(offsetof(vrd_cpu, cycles)), cycles);
    emit_add_mem64_imm(b, off_cpu(offsetof(vrd_cpu, retired)), insns);
}

static void emit_account(a64_buf *b, unsigned cycles, unsigned insns) {
    emit_progress(b, cycles, insns);
    emit_add_mem64_imm(b, off_cpu(offsetof(vrd_cpu, block_execs)), 1u);
}

static void emit_account_block(a64_buf *b, const vrd_ir_block *ir) {
    emit_account(b, ir->guest_cycles, ir->guest_insns);
}

static int branch_op_to_cc(uint8_t op) {
    switch (op) {
    case 0x60u: return A64_CC_EQ;
    case 0x61u: return A64_CC_NE;
    case 0x62u: return A64_CC_GE;
    case 0x63u: return A64_CC_LT;
    case 0x64u: return A64_CC_GT;
    case 0x65u: return A64_CC_LE;
    default:    return A64_CC_NE;
    }
}

static size_t emit_branch_zero(a64_buf *b, int reg, int cc) {
    if (cc == A64_CC_EQ)
        return a64_cbz_w(b, reg, 0);
    if (cc == A64_CC_NE)
        return a64_cbnz_w(b, reg, 0);
    a64_cmp_ri32(b, reg, 0u);
    return a64_b_cond(b, cc, 0);
}

static bool block_has_helpers_or_early_exit(const vrd_ir_block *ir) {
    for (uint32_t i = 0u; i < ir->op_count; ++i) {
        const vrd_ir_node *n = &ir->ops[i];
        if (n->dead)
            continue;
        switch (n->op) {
        case VRD_IR_LOAD: case VRD_IR_STORE: case VRD_IR_STORE_YUV: case VRD_IR_SMC_CHECK:
        case VRD_IR_PREFETCH_TIMED:
        case VRD_IR_F2I: case VRD_IR_F2II: case VRD_IR_SEEDSR: case VRD_IR_SEEDSRI:
        case VRD_IR_SORT: case VRD_IR_READ_SPEC: case VRD_IR_WRITE_SPEC:
        case VRD_IR_FIFO_POP: case VRD_IR_FIFO_PUSH: case VRD_IR_FIFO_CHECK: case VRD_IR_TRI_SHADOW:
        case VRD_IR_SPR: case VRD_IR_GFX_CMD:
        case VRD_IR_GRAPHICS_EXIT: case VRD_IR_HALT:
            return true;
        default:
            break;
        }
    }
    return false;
}

static unsigned count_distinct_gprs(const vrd_ir_block *ir) {
    unsigned n = 0u;
    for (unsigned r = 128u; r < 256u; ++r)
        if (ir->gpr_reads[r] || ir->gpr_writes[r])
            ++n;
    return n;
}

static unsigned count_needed_temps(const vrd_ir_block *ir) {
    bool used[VRD_MAX_TEMPS];
    memset(used, 0, sizeof(used));
    if (ir->cond_reg >= VRD_REG_TEMP_BASE && ir->cond_reg < VRD_IR_REG_LIMIT)
        used[ir->cond_reg - VRD_REG_TEMP_BASE] = true;
    for (uint32_t i = 0u; i < ir->op_count; ++i) {
        const vrd_ir_node *n = &ir->ops[i];
        if (n->dead) continue;
        if (n->dst >= VRD_REG_TEMP_BASE && n->dst < VRD_IR_REG_LIMIT)
            used[n->dst - VRD_REG_TEMP_BASE] = true;
        if (n->src1 >= VRD_REG_TEMP_BASE && n->src1 < VRD_IR_REG_LIMIT)
            used[n->src1 - VRD_REG_TEMP_BASE] = true;
        if (n->src2 >= VRD_REG_TEMP_BASE && n->src2 < VRD_IR_REG_LIMIT)
            used[n->src2 - VRD_REG_TEMP_BASE] = true;
    }
    unsigned n = 0u;
    for (unsigned t = 0u; t < VRD_MAX_TEMPS; ++t)
        if (used[t]) ++n;
    return n;
}

static void emit_flush_pinned_written(a64_buf *b, const a64_ra *ra, const vrd_ir_block *ir) {
    for (unsigned i = 0u; i < A64_POOL_SIZE; ++i) {
        uint16_t v = ra->slots[i].vreg;
        if (v >= 128u && v < 256u && ir->gpr_writes[v])
            a64_ra_store_vreg(b, a64_pool_regs[i], v);
    }
}

/* W3 holds the original budget; W4 holds the remaining budget. */
static void emit_settle_loop_stats(a64_buf *b, const vrd_ir_block *ir) {
    a64_str_w(b, A64_X4, A64_X19, off_cpu(offsetof(vrd_cpu, cycles_left)));
    a64_sub_rrr32(b, A64_X16, A64_X3, A64_X4);
    a64_ldr_x(b, A64_X17, A64_X19, off_cpu(offsetof(vrd_cpu, cycles)));
    a64_add_rrr64(b, A64_X17, A64_X17, A64_X16);
    a64_str_x(b, A64_X17, A64_X19, off_cpu(offsetof(vrd_cpu, cycles)));

    if (ir->guest_cycles > 1u) {
        a64_mov_wi(b, A64_X17, ir->guest_cycles);
        a64_udiv32(b, A64_X16, A64_X16, A64_X17);
    }
    a64_ldr_x(b, A64_X17, A64_X19, off_cpu(offsetof(vrd_cpu, branches)));
    a64_add_rrr64(b, A64_X17, A64_X17, A64_X16);
    a64_str_x(b, A64_X17, A64_X19, off_cpu(offsetof(vrd_cpu, branches)));

    if (ir->guest_insns > 1u) {
        a64_mov_wi(b, A64_X17, ir->guest_insns);
        a64_mul32(b, A64_X16, A64_X16, A64_X17);
    }
    a64_ldr_x(b, A64_X17, A64_X19, off_cpu(offsetof(vrd_cpu, retired)));
    a64_add_rrr64(b, A64_X17, A64_X17, A64_X16);
    a64_str_x(b, A64_X17, A64_X19, off_cpu(offsetof(vrd_cpu, retired)));
    emit_add_mem64_imm(b, off_cpu(offsetof(vrd_cpu, block_execs)), 1u);
}

bool vrd_a64_compile_block(vrd_jit *jit, const vrd_ir_block *ir, vrd_block *blk) {
    a64_buf b = {jit->code_buf, jit->code_used, jit->code_cap, false};
    a64_ra  ra;
    a64_ra_init(&ra);

    /* ---- 1. AAPCS64 Entry Prologue (blk->code) ---- */
    blk->code = a64_cur(&b);
    a64_sub_rri64(&b, A64_SP, A64_SP, A64_FRAME_BYTES);
    a64_stp_x(&b, A64_X29, A64_X30, A64_SP, 96);
    a64_stp_x(&b, A64_X19, A64_X20, A64_SP, 112);
    a64_stp_x(&b, A64_X21, A64_X22, A64_SP, 128);
    a64_stp_x(&b, A64_X23, A64_X24, A64_SP, 144);
    a64_stp_x(&b, A64_X25, A64_X26, A64_SP, 160);
    a64_stp_x(&b, A64_X27, A64_X28, A64_SP, 176);

    a64_mov_rr64(&b, A64_X19, A64_X0);
    a64_ldr_x(&b, A64_X20, A64_X19, off_cpu(offsetof(vrd_cpu, vram)));
    a64_ldr_w(&b, A64_X21, A64_X19, off_cpu(offsetof(vrd_cpu, vram_mask)));
    a64_ldr_x(&b, A64_X22, A64_X19, off_cpu(offsetof(vrd_cpu, smc_bitmap)));

    /* ---- 2. Direct-Chained Body Entry (blk->body) ---- */
    blk->body = a64_cur(&b);

    const bool zero_spill_loop = ir->has_self_loop &&
                                 ir->guest_cycles > 0u && ir->guest_cycles <= 0xfffu &&
                                 (count_distinct_gprs(ir) + count_needed_temps(ir)) <= A64_POOL_SIZE &&
                                 !block_has_helpers_or_early_exit(ir);

    /* A chained entry can arrive after the previous block exhausted its budget. */
    const int budget_reg = zero_spill_loop ? A64_X4 : A64_X16;
    a64_ldr_w(&b, budget_reg, A64_X19, off_cpu(offsetof(vrd_cpu, cycles_left)));
    a64_cmp_ri32(&b, budget_reg, 0u);
    size_t ble_budget = a64_b_cond(&b, A64_CC_LE, 0);
    emit_store_mem32_imm(&b, off_cpu(offsetof(vrd_cpu, current_block_id)), blk->id);
    if (zero_spill_loop) {
        a64_mov_rr32(&b, A64_X3, A64_X4);
        a64_ra_preload_loop(&ra, &b, ir);
    }
    const size_t loop_head_pos = b.pos;
    size_t b_loop_budget = 0u;

    /* ---- 3. Lower IR Ops ---- */
    for (uint32_t i = 0u; i < ir->op_count; ++i) {
        const vrd_ir_node *n = &ir->ops[i];
        if (n->dead || n->op == VRD_IR_NOP)
            continue;

        switch (n->op) {
        case VRD_IR_MOVI: {
            int hd = a64_ra_write(&ra, &b, n->dst, VRD_REG_NONE, VRD_REG_NONE);
            a64_mov_wi(&b, hd, n->imm);
            break;
        }
        case VRD_IR_MOV: {
            int hs = a64_ra_read(&ra, &b, n->src1, n->dst);
            int hd = a64_ra_write(&ra, &b, n->dst, n->src1, VRD_REG_NONE);
            a64_mov_rr32(&b, hd, hs);
            break;
        }
        case VRD_IR_ADD: case VRD_IR_SUB: case VRD_IR_SUBF:
        case VRD_IR_AND: case VRD_IR_ANDN: case VRD_IR_OR:
        case VRD_IR_NOR: case VRD_IR_XOR: {
            int h1 = a64_ra_read(&ra, &b, n->src1, n->src2);
            int h2 = a64_ra_read(&ra, &b, n->src2, n->src1);
            int hd = a64_ra_write(&ra, &b, n->dst, n->src1, n->src2);
            if (n->op == VRD_IR_ADD)       a64_add_rrr32(&b, hd, h1, h2);
            else if (n->op == VRD_IR_SUB)  a64_sub_rrr32(&b, hd, h1, h2);
            else if (n->op == VRD_IR_SUBF) a64_sub_rrr32(&b, hd, h2, h1);
            else if (n->op == VRD_IR_AND)  a64_and_rrr32(&b, hd, h1, h2);
            else if (n->op == VRD_IR_ANDN) a64_bic_rrr32(&b, hd, h1, h2);
            else if (n->op == VRD_IR_OR)   a64_orr_rrr32(&b, hd, h1, h2);
            else if (n->op == VRD_IR_NOR) { a64_orr_rrr32(&b, hd, h1, h2); a64_mvn_rr32(&b, hd, hd); }
            else                           a64_eor_rrr32(&b, hd, h1, h2);
            break;
        }
        case VRD_IR_ADDI: case VRD_IR_SUBI: case VRD_IR_SUBFI:
        case VRD_IR_ANDI: case VRD_IR_ANDNI: case VRD_IR_ORI:
        case VRD_IR_NORI: case VRD_IR_XORI: {
            int h1 = a64_ra_read(&ra, &b, n->src1, n->dst);
            int hd = a64_ra_write(&ra, &b, n->dst, n->src1, VRD_REG_NONE);
            if (n->op == VRD_IR_ADDI || n->op == VRD_IR_SUBI) {
                emit_add_offset(&b, hd, h1, n->op == VRD_IR_ADDI ? n->imm : 0u - n->imm);
                break;
            }
            if (n->op == VRD_IR_SUBFI) {
                a64_mov_wi(&b, A64_X16, n->imm);
                a64_sub_rrr32(&b, hd, A64_X16, h1);
                break;
            }
            if (n->op == VRD_IR_ANDI || n->op == VRD_IR_ANDNI) {
                a64_and_rri32(&b, hd, h1, n->op == VRD_IR_ANDI ? n->imm : ~n->imm);
            } else if (n->op == VRD_IR_XORI) {
                if (!a64_logic_rri32(&b, 0x52000000u, hd, h1, n->imm)) {
                    a64_mov_wi(&b, A64_X16, n->imm);
                    a64_eor_rrr32(&b, hd, h1, A64_X16);
                }
            } else {
                if (!a64_logic_rri32(&b, 0x32000000u, hd, h1, n->imm)) {
                    a64_mov_wi(&b, A64_X16, n->imm);
                    a64_orr_rrr32(&b, hd, h1, A64_X16);
                }
                if (n->op == VRD_IR_NORI)
                    a64_mvn_rr32(&b, hd, hd);
            }
            break;
        }
        case VRD_IR_MUL: {
            int h1 = a64_ra_read(&ra, &b, n->src1, n->src2);
            int h2 = a64_ra_read(&ra, &b, n->src2, n->src1);
            int hd = a64_ra_write(&ra, &b, n->dst, n->src1, n->src2);
            if (n->imm) {
                a64_smull(&b, hd, h1, h2);
                a64_lsr_rri64(&b, hd, hd, (uint8_t)n->imm);
            } else {
                a64_mul32(&b, hd, h1, h2);
            }
            break;
        }
        case VRD_IR_MULI: {
            int h1 = a64_ra_read(&ra, &b, n->src1, n->dst);
            int hd = a64_ra_write(&ra, &b, n->dst, n->src1, VRD_REG_NONE);
            a64_mov_wi(&b, A64_X17, n->imm2);
            if (n->imm) {
                a64_smull(&b, hd, h1, A64_X17);
                a64_lsr_rri64(&b, hd, hd, (uint8_t)n->imm);
            } else {
                a64_mul32(&b, hd, h1, A64_X17);
            }
            break;
        }
        case VRD_IR_SHL: case VRD_IR_SHR: case VRD_IR_SAR: case VRD_IR_ROR: {
            int h1 = a64_ra_read(&ra, &b, n->src1, n->src2);
            int h2 = a64_ra_read(&ra, &b, n->src2, n->src1);
            int hd = a64_ra_write(&ra, &b, n->dst, n->src1, n->src2);
            if (n->op == VRD_IR_SHL)      a64_lslv32(&b, hd, h1, h2);
            else if (n->op == VRD_IR_SHR) a64_lsrv32(&b, hd, h1, h2);
            else if (n->op == VRD_IR_SAR) a64_asrv32(&b, hd, h1, h2);
            else                          a64_rorv32(&b, hd, h1, h2);
            break;
        }
        case VRD_IR_SHLI: case VRD_IR_SHRI: case VRD_IR_SARI: case VRD_IR_RORI: {
            int h1 = a64_ra_read(&ra, &b, n->src1, n->dst);
            int hd = a64_ra_write(&ra, &b, n->dst, n->src1, VRD_REG_NONE);
            uint8_t sh = (uint8_t)(n->imm & 31u);
            if (n->op == VRD_IR_SHLI)      a64_lsl_rri32(&b, hd, h1, sh);
            else if (n->op == VRD_IR_SHRI) a64_lsr_rri32(&b, hd, h1, sh);
            else if (n->op == VRD_IR_SARI) a64_asr_rri32(&b, hd, h1, sh);
            else                           a64_ror_rri32(&b, hd, h1, sh);
            break;
        }
        case VRD_IR_SLT: case VRD_IR_SLTU: case VRD_IR_SEQ: {
            int h1 = a64_ra_read(&ra, &b, n->src1, n->src2);
            int h2 = a64_ra_read(&ra, &b, n->src2, n->src1);
            int hd = a64_ra_write(&ra, &b, n->dst, n->src1, n->src2);
            int cc = (n->op == VRD_IR_SLT) ? A64_CC_LT : (n->op == VRD_IR_SLTU) ? A64_CC_CC : A64_CC_EQ;
            a64_cmp_rr32(&b, h1, h2);
            a64_cset32(&b, hd, cc);
            break;
        }
        case VRD_IR_SLTI: case VRD_IR_SLTUI: case VRD_IR_SEQI: {
            int h1 = a64_ra_read(&ra, &b, n->src1, n->dst);
            int hd = a64_ra_write(&ra, &b, n->dst, n->src1, VRD_REG_NONE);
            int cc = (n->op == VRD_IR_SLTI) ? A64_CC_LT : (n->op == VRD_IR_SLTUI) ? A64_CC_CC : A64_CC_EQ;
            if (n->imm <= 0xfffu) {
                a64_cmp_ri32(&b, h1, n->imm);
            } else {
                a64_mov_wi(&b, A64_X16, n->imm);
                a64_cmp_rr32(&b, h1, A64_X16);
            }
            a64_cset32(&b, hd, cc);
            break;
        }
        case VRD_IR_MIN: case VRD_IR_MAX: {
            int h1 = a64_ra_read(&ra, &b, n->src1, n->src2);
            int h2 = a64_ra_read(&ra, &b, n->src2, n->src1);
            int hd = a64_ra_write(&ra, &b, n->dst, n->src1, n->src2);
            a64_cmp_rr32(&b, h1, h2);
            a64_csel32(&b, hd, h1, h2, (n->op == VRD_IR_MIN) ? A64_CC_LT : A64_CC_GT);
            break;
        }
        case VRD_IR_MINI: case VRD_IR_MAXI: {
            int h1 = a64_ra_read(&ra, &b, n->src1, n->dst);
            int hd = a64_ra_write(&ra, &b, n->dst, n->src1, VRD_REG_NONE);
            a64_mov_wi(&b, A64_X16, n->imm);
            a64_cmp_rr32(&b, h1, A64_X16);
            a64_csel32(&b, hd, h1, A64_X16, (n->op == VRD_IR_MINI) ? A64_CC_LT : A64_CC_GT);
            break;
        }
        case VRD_IR_AT: {
            int h1 = a64_ra_read(&ra, &b, n->src1, n->src2);
            int h2 = a64_ra_read(&ra, &b, n->src2, n->src1);
            int hd = a64_ra_write(&ra, &b, n->dst, n->src1, n->src2);
            a64_add_rrr32(&b, hd, h1, h2);
            a64_and_rri32(&b, hd, hd, 0xffff0000u);
            break;
        }
        case VRD_IR_ABS: {
            int h1 = a64_ra_read(&ra, &b, n->src1, n->dst);
            int hd = a64_ra_write(&ra, &b, n->dst, n->src1, VRD_REG_NONE);
            a64_cmp_ri32(&b, h1, 0u);
            a64_cneg32(&b, hd, h1, A64_CC_LT);
            break;
        }
        case VRD_IR_CLIP:
        case VRD_IR_CLIPI: {
            if (n->op == VRD_IR_CLIP) {
                int h1 = a64_ra_read(&ra, &b, n->src1, n->src2);
                int h2 = a64_ra_read(&ra, &b, n->src2, n->src1);
                a64_cmp_rr32(&b, h1, h2);
            } else {
                int h1 = a64_ra_read(&ra, &b, n->src1, VRD_REG_NONE);
                a64_mov_wi(&b, A64_X16, n->imm);
                a64_cmp_rr32(&b, h1, A64_X16);
            }
            a64_cset32(&b, A64_X16, A64_CC_GT);
            a64_lsl_rri32(&b, A64_X16, A64_X16, 2u);
            a64_ldr_w(&b, A64_X17, A64_X19, off_cpu(offsetof(vrd_cpu, clip)));
            a64_lsl_rri32(&b, A64_X17, A64_X17, 1u);
            a64_and_rri32(&b, A64_X17, A64_X17, 0xfcu);
            a64_orr_rrr32(&b, A64_X17, A64_X17, A64_X16);
            a64_str_w(&b, A64_X17, A64_X19, off_cpu(offsetof(vrd_cpu, clip)));
            break;
        }
        case VRD_IR_LOAD: {
            int hb = a64_ra_read(&ra, &b, n->src1, VRD_REG_NONE);
            emit_memory_address(&b, hb, n->imm, n->aux);

            a64_ldr_w(&b, A64_X16, A64_X19, off_cpu(offsetof(vrd_cpu, vram_fast_limit)));
            a64_cmp_rr32(&b, A64_X1, A64_X16);
            size_t bcs_slow = a64_b_cond(&b, A64_CC_CS, 0);
            size_t bne_line_miss = 0u;
            if (ir->timed_loads) {
                a64_and_rrr32(&b, A64_X0, A64_X1, A64_X21);
                a64_lsr_rri32(&b, A64_X0, A64_X0, ir->timed_d_line_shift);
                a64_ldr_w(&b, A64_X16, A64_X19, off_cpu(offsetof(vrd_cpu, last_timed_data_line)));
                a64_cmp_rr32(&b, A64_X0, A64_X16);
                bne_line_miss = a64_b_cond(&b, A64_CC_NE, 0);
            }

            /* Fast path: BE VRAM load via [X20, W1, UXTW] + REV/REV16 */
            a64_and_rrr32(&b, A64_X1, A64_X1, A64_X21);
            if (n->aux == 4u) {
                a64_ldr_w_uxtw(&b, A64_X0, A64_X20, A64_X1);
                a64_rev32(&b, A64_X0, A64_X0);
            } else if (n->aux == 2u) {
                a64_ldrh_w_uxtw(&b, A64_X0, A64_X20, A64_X1);
                a64_rev16_32(&b, A64_X0, A64_X0);
            } else {
                a64_ldrb_w_uxtw(&b, A64_X0, A64_X20, A64_X1);
            }
            size_t b_done = a64_b_rel(&b, 0);

            /* Slow path: ROM / MMIO */
            a64_patch_branch_pos(&b, bcs_slow, b.pos);
            if (bne_line_miss)
                a64_patch_branch_pos(&b, bne_line_miss, b.pos);
            a64_ra_save_memory_call(&ra, &b, false);
            a64_mov_rr64(&b, A64_X0, A64_X19);
            a64_mov_wi(&b, A64_X2, n->aux);
            emit_call_helper(&b, VRD_H_READ_MEM_SLOW);
            a64_ra_restore_memory_call(&ra, &b);

            a64_patch_branch_pos(&b, b_done, b.pos);
            int hd = a64_ra_write(&ra, &b, n->dst, VRD_REG_NONE, VRD_REG_NONE);
            a64_mov_rr32(&b, hd, A64_X0);
            break;
        }
        case VRD_IR_STORE: {
            int hb = a64_ra_read(&ra, &b, n->src1, n->src2);
            int hv = a64_ra_read(&ra, &b, n->src2, n->src1);
            emit_memory_address(&b, hb, n->imm, n->aux);

            a64_ldr_w(&b, A64_X16, A64_X19, off_cpu(offsetof(vrd_cpu, vram_fast_limit)));
            a64_cmp_rr32(&b, A64_X1, A64_X16);
            size_t bcs_slow = a64_b_cond(&b, A64_CC_CS, 0);

            /* Fast path: local VRAM BE store */
            a64_and_rrr32(&b, A64_X1, A64_X1, A64_X21);
            if (n->aux == 4u) {
                a64_rev32(&b, A64_X2, hv);
                a64_str_w_uxtw(&b, A64_X2, A64_X20, A64_X1);
            } else if (n->aux == 2u) {
                a64_rev16_32(&b, A64_X2, hv);
                a64_strh_w_uxtw(&b, A64_X2, A64_X20, A64_X1);
            } else {
                a64_strb_w_uxtw(&b, hv, A64_X20, A64_X1);
            }

            /* Inline 256-byte page SMC check (3 instructions!) */
            a64_lsr_rri32(&b, A64_X2, A64_X1, VRD_SMC_PAGE_SHIFT);
            a64_ldrb_w_uxtw(&b, A64_X0, A64_X22, A64_X2);
            size_t cbz_no_smc = a64_cbz_w(&b, A64_X0, 0);

            /* Invalidate translated code that overlaps the committed store. */
            emit_load_helper(&b, VRD_H_SMC_WRITE);
            size_t b_call = a64_b_rel(&b, 0);

            /* Slow path: MMIO write. Both helpers use the same call frame. */
            a64_patch_branch_pos(&b, bcs_slow, b.pos);
            emit_load_helper(&b, VRD_H_WRITE_MEM_SLOW);
            a64_patch_branch_pos(&b, b_call, b.pos);
            a64_ra_save_memory_call(&ra, &b, true);
            a64_mov_rr64(&b, A64_X0, A64_X19);
            a64_mov_wi(&b, A64_X2, n->aux);
            a64_mov_rr32(&b, A64_X3, hv);
            a64_blr(&b, A64_X16);
            a64_ra_restore_memory_call(&ra, &b);

            a64_patch_branch_pos(&b, cbz_no_smc, b.pos);
            break;
        }
        case VRD_IR_STORE_YUV: {
            int hb = a64_ra_read(&ra, &b, n->src1, n->src2);
            int hv = a64_ra_read(&ra, &b, n->src2, n->src1);
            emit_add_offset(&b, A64_X2, hb, n->imm);
            a64_mov_rr32(&b, A64_X3, hv);
            a64_ra_prepare_call(&ra, &b, true);
            a64_mov_rr64(&b, A64_X0, A64_X19);
            a64_mov_wi(&b, A64_X1, n->aux);
            emit_call_helper(&b, VRD_H_STORE_YUV);
            break;
        }
        case VRD_IR_BSWAP: {
            int hs = a64_ra_read(&ra, &b, n->src1, VRD_REG_NONE);
            int hd = a64_ra_write(&ra, &b, n->dst, n->src1, VRD_REG_NONE);
            a64_rev32(&b, hd, hs);
            break;
        }
        case VRD_IR_SMC_CHECK: {
            a64_ldr_w(&b, A64_X0, A64_X19, off_cpu(offsetof(vrd_cpu, active_block_invalidated)));
            size_t cbz_valid = a64_cbz_w(&b, A64_X0, 0);
            a64_ra cold = ra;
            a64_ra_flush_gprs(&cold, &b, false);
            emit_account(&b, ir->cycles_at[n->aux], n->aux);
            emit_store_mem32_imm(&b, off_cpu(offsetof(vrd_cpu, pc)), n->imm);
            emit_store_mem32_imm(&b, off_cpu(offsetof(vrd_cpu, exit_reason)), VRD_EXIT_SMC);
            a64_b_abs_ptr(&b, jit->epilogue_code);
            a64_patch_branch_pos(&b, cbz_valid, b.pos);
            break;
        }
        case VRD_IR_PREFETCH: {
            const int base = a64_ra_read(&ra, &b, n->src1, VRD_REG_NONE);
            emit_memory_address(&b, base, n->imm, 8u);
            a64_str_w(&b, A64_X1, A64_X19, off_cpu(offsetof(vrd_cpu, last_prefetch_address)));
            emit_add_mem64_imm(&b, off_cpu(offsetof(vrd_cpu, prefetch_requests)), 1u);
            break;
        }
        case VRD_IR_PREFETCH_TIMED: {
            const int base = a64_ra_read(&ra, &b, n->src1, VRD_REG_NONE);
            emit_memory_address(&b, base, n->imm, 8u);
            a64_ra_prepare_call(&ra, &b, true);
            a64_mov_rr64(&b, A64_X0, A64_X19);
            a64_mov_wi(&b, A64_X2, n->imm2);
            a64_mov_wi(&b, A64_X3, ir->guest_cycles - 1u);
            emit_call_helper(&b, VRD_H_TIMED_PREFETCH);
            size_t cbz_ok = a64_cbz_w(&b, A64_X0, 0);
            if (n->aux)
                emit_progress(&b, ir->cycles_at[n->aux], n->aux);
            a64_b_abs_ptr(&b, jit->epilogue_code);
            a64_patch_branch_pos(&b, cbz_ok, b.pos);
            break;
        }
        case VRD_IR_F2I: case VRD_IR_F2II:
        case VRD_IR_SEEDSR: case VRD_IR_SEEDSRI: {
            bool is_imm = (n->op == VRD_IR_F2II || n->op == VRD_IR_SEEDSRI);
            vrd_helper_id hid = (n->op == VRD_IR_F2I || n->op == VRD_IR_F2II) ? VRD_H_F2I : VRD_H_SEEDSR;
            int h1 = a64_ra_read(&ra, &b, n->src1, is_imm ? VRD_REG_NONE : n->src2);
            a64_mov_rr32(&b, A64_X1, h1);
            if (!is_imm) {
                int h2 = a64_ra_read(&ra, &b, n->src2, n->src1);
                a64_mov_rr32(&b, A64_X2, h2);
            } else {
                a64_mov_wi(&b, A64_X2, n->imm);
            }
            a64_ra_prepare_call(&ra, &b, false);
            a64_mov_rr64(&b, A64_X0, A64_X19);
            emit_call_helper(&b, hid);
            int hd = a64_ra_write(&ra, &b, n->dst, VRD_REG_NONE, VRD_REG_NONE);
            a64_mov_rr32(&b, hd, A64_X0);
            break;
        }
        case VRD_IR_SORT: {
            int h1 = a64_ra_read(&ra, &b, n->src1, n->src2);
            a64_mov_rr32(&b, A64_X2, h1);
            int h2 = a64_ra_read(&ra, &b, n->src2, n->dst);
            a64_mov_rr32(&b, A64_X3, h2);
            int h3 = a64_ra_read(&ra, &b, n->dst, VRD_REG_NONE);
            a64_mov_rr32(&b, A64_X4, h3);
            a64_ra_prepare_call(&ra, &b, true);
            a64_mov_rr64(&b, A64_X0, A64_X19);
            a64_mov_wi(&b, A64_X1, n->imm);
            emit_call_helper(&b, VRD_H_SORT);
            break;
        }
        case VRD_IR_READ_SPEC: {
            a64_ra_prepare_call(&ra, &b, false);
            a64_mov_rr64(&b, A64_X0, A64_X19);
            a64_mov_wi(&b, A64_X1, n->imm);
            emit_call_helper(&b, VRD_H_READ_SPECIAL);
            int hd = a64_ra_write(&ra, &b, n->dst, VRD_REG_NONE, VRD_REG_NONE);
            a64_mov_rr32(&b, hd, A64_X0);
            if (n->imm == 39u) {
                if (n->aux)
                    a64_add_rri32(&b, hd, hd, n->aux);
                if (ir->timed_loads && ir->start_pc < VRD_LOCAL_MAX) {
                    a64_ldr_w(&b, A64_X16, A64_X19,
                              off_cpu(offsetof(vrd_cpu, timer_fetch_tail) + n->imm2 * 4u));
                    a64_sub_rrr32(&b, hd, hd, A64_X16);
                }
            }
            break;
        }
        case VRD_IR_WRITE_SPEC: {
            int h1 = a64_ra_read(&ra, &b, n->src1, VRD_REG_NONE);
            a64_mov_rr32(&b, A64_X2, h1);
            a64_ra_prepare_call(&ra, &b, true);
            a64_mov_rr64(&b, A64_X0, A64_X19);
            a64_mov_wi(&b, A64_X1, n->imm);
            emit_call_helper(&b, VRD_H_WRITE_SPECIAL);
            if (n->imm == 39u) {
                const uint32_t epoch = off_cpu(offsetof(vrd_cpu, timer_epoch_cycle));
                if (n->aux)
                    emit_add_mem64_imm(&b, epoch, n->aux);
                if (ir->timed_loads && ir->start_pc < VRD_LOCAL_MAX) {
                    a64_ldr_x(&b, A64_X16, A64_X19, epoch);
                    a64_ldr_w(&b, A64_X17, A64_X19,
                              off_cpu(offsetof(vrd_cpu, timer_fetch_tail) + n->imm2 * 4u));
                    a64_sub_rrr64(&b, A64_X16, A64_X16, A64_X17);
                    a64_str_x(&b, A64_X16, A64_X19, epoch);
                }
            }
            break;
        }
        case VRD_IR_TRI_SHADOW: {
            int h1 = a64_ra_read(&ra, &b, n->src1, VRD_REG_NONE);
            a64_mov_rr32(&b, A64_X2, h1);
            a64_ra_prepare_call(&ra, &b, false);
            a64_mov_rr64(&b, A64_X0, A64_X19);
            a64_mov_wi(&b, A64_X1, n->imm);
            emit_call_helper(&b, VRD_H_TRI_SHADOW);
            break;
        }
        case VRD_IR_FIFO_POP: {
            a64_ra_prepare_call(&ra, &b, true);
            a64_mov_rr64(&b, A64_X0, A64_X19);
            a64_mov_wi(&b, A64_X1, n->imm);
            emit_call_helper(&b, VRD_H_FIFO_POP);
            a64_ldr_w(&b, A64_X16, A64_X19, off_cpu(offsetof(vrd_cpu, exit_reason)));
            size_t cbz_ok = a64_cbz_w(&b, A64_X16, 0);
            if (n->aux)
                emit_progress(&b, ir->cycles_at[n->aux], n->aux);
            emit_store_mem32_imm(&b, off_cpu(offsetof(vrd_cpu, pc)), n->imm2);
            a64_b_abs_ptr(&b, jit->epilogue_code);
            a64_patch_branch_pos(&b, cbz_ok, b.pos);
            int hd = a64_ra_write(&ra, &b, n->dst, VRD_REG_NONE, VRD_REG_NONE);
            a64_mov_rr32(&b, hd, A64_X0);
            break;
        }
        case VRD_IR_FIFO_PUSH: {
            int h1 = a64_ra_read(&ra, &b, n->src1, VRD_REG_NONE);
            a64_mov_rr32(&b, A64_X1, h1);
            a64_ra_prepare_call(&ra, &b, true);
            a64_mov_rr64(&b, A64_X0, A64_X19);
            emit_call_helper(&b, VRD_H_FIFO_PUSH);
            size_t cbz_ok = a64_cbz_w(&b, A64_X0, 0);
            if (n->aux)
                emit_progress(&b, ir->cycles_at[n->aux], n->aux);
            emit_store_mem32_imm(&b, off_cpu(offsetof(vrd_cpu, pc)), n->imm2);
            a64_b_abs_ptr(&b, jit->epilogue_code);
            a64_patch_branch_pos(&b, cbz_ok, b.pos);
            break;
        }
        case VRD_IR_FIFO_CHECK: {
            a64_ra_prepare_call(&ra, &b, true);
            a64_mov_rr64(&b, A64_X0, A64_X19);
            a64_mov_wi(&b, A64_X1, n->imm);
            emit_call_helper(&b, VRD_H_FIFO_CHECK);
            size_t cbz_ok = a64_cbz_w(&b, A64_X0, 0);
            if (n->aux)
                emit_progress(&b, ir->cycles_at[n->aux], n->aux);
            emit_store_mem32_imm(&b, off_cpu(offsetof(vrd_cpu, pc)), n->imm2);
            a64_b_abs_ptr(&b, jit->epilogue_code);
            a64_patch_branch_pos(&b, cbz_ok, b.pos);
            break;
        }
        case VRD_IR_SPR: {
            if (n->src1 != VRD_REG_NONE) {
                int hi = a64_ra_read(&ra, &b, n->src1, n->src2);
                a64_mov_rr32(&b, A64_X1, hi);
            }
            if (n->src2 != VRD_REG_NONE) {
                int hv = a64_ra_read(&ra, &b, n->src2, n->src1);
                a64_mov_rr32(&b, A64_X2, hv);
            }
            a64_ra_prepare_call(&ra, &b, false);
            a64_mov_rr64(&b, A64_X0, A64_X19);
            if (n->src1 == VRD_REG_NONE)
                a64_mov_wi(&b, A64_X1, n->imm);
            if (n->src2 == VRD_REG_NONE)
                a64_mov_wi(&b, A64_X2, n->imm2);
            emit_call_helper(&b, VRD_H_SPR);
            break;
        }
        case VRD_IR_GFX_CMD: {
            a64_ra_prepare_call(&ra, &b, true);
            for (unsigned u = 0u; u < A64_CALLEE_SAVED_N; ++u) {
                uint16_t v = ra.slots[u].vreg;
                if (v >= 128u && v < 256u) {
                    ra.slots[u].vreg   = VRD_REG_NONE;
                    ra.slots[u].dirty  = false;
                    ra.slots[u].pinned = false;
                }
            }
            a64_mov_rr64(&b, A64_X0, A64_X19);
            a64_mov_wi(&b, A64_X1, n->imm);
            a64_mov_wi(&b, A64_X2, n->imm2);
            if (n->dst == VRD_REG_NONE) {
                emit_call_helper(&b, VRD_H_GFX_CMD);
            } else {
                a64_mov_wi(&b, A64_X3, n->dst);
                emit_call_helper(&b, VRD_H_GFX_LINK);
            }
            size_t cbz_ok = a64_cbz_w(&b, A64_X0, 0);
            if (n->aux)
                emit_progress(&b, ir->cycles_at[n->aux], n->aux);
            a64_b_abs_ptr(&b, jit->epilogue_code);
            a64_patch_branch_pos(&b, cbz_ok, b.pos);
            break;
        }
        case VRD_IR_GRAPHICS_EXIT: {
            a64_ra_flush_gprs(&ra, &b, false);
            a64_ra_prepare_call(&ra, &b, true);
            a64_mov_rr64(&b, A64_X0, A64_X19);
            a64_mov_wi(&b, A64_X1, n->imm);
            a64_mov_wi(&b, A64_X2, n->imm2);
            emit_call_helper(&b, VRD_H_GRAPHICS_EXIT);
            emit_account_block(&b, ir);
            a64_b_abs_ptr(&b, jit->epilogue_code);
            break;
        }
        case VRD_IR_HALT: {
            a64_ra_flush_gprs(&ra, &b, false);
            emit_account_block(&b, ir);
            emit_store_mem32_imm(&b, off_cpu(offsetof(vrd_cpu, pc)), n->imm);
            emit_store_mem32_imm(&b, off_cpu(offsetof(vrd_cpu, exit_reason)), VRD_EXIT_HALT);
            a64_mov_wi(&b, A64_X16, 1u);
            a64_str_b(&b, A64_X16, A64_X19, off_cpu(offsetof(vrd_cpu, halted)));
            a64_b_abs_ptr(&b, jit->epilogue_code);
            break;
        }
        default:
            return false;
        }
    }

    /* ---- 4. Block Terminator & Direct B rel26 Chaining Sites ---- */
    if (ir->term == VRD_TERM_FALLTHROUGH) {
        a64_ra_flush_gprs(&ra, &b, false);
        emit_account_block(&b, ir);
        blk->exits[0].target_pc  = ir->fallthrough_pc;
        blk->exits[0].valid      = true;
        blk->exits[0].patch_addr = a64_cur(&b);
        size_t b_ex0 = a64_b_rel(&b, 0);
        blk->exits[0].stub_addr  = a64_cur(&b);
        a64_patch_branch_pos(&b, b_ex0, b.pos);
        emit_store_mem32_imm(&b, off_cpu(offsetof(vrd_cpu, pc)), ir->fallthrough_pc);
        emit_store_mem32_imm(&b, off_cpu(offsetof(vrd_cpu, exit_reason)), VRD_EXIT_DISPATCH);
        emit_store_mem32_imm(&b, off_cpu(offsetof(vrd_cpu, last_exit_tag)),
                             0x80000000u | (blk->id << 2u) | 0u);
        a64_b_abs_ptr(&b, jit->epilogue_code);
    } else if (ir->term == VRD_TERM_JUMP_DIRECT) {
        if (zero_spill_loop && ir->target_pc == ir->start_pc) {
            a64_subs_rri32(&b, A64_X4, A64_X4, ir->guest_cycles);
            size_t b_back = a64_b_cond(&b, A64_CC_GT, 0);
            a64_patch_branch_pos(&b, b_back, loop_head_pos);
            emit_settle_loop_stats(&b, ir);
            emit_flush_pinned_written(&b, &ra, ir);
        } else {
            emit_account_block(&b, ir);
            emit_add_mem64_imm(&b, off_cpu(offsetof(vrd_cpu, branches)), 1u);
            a64_ra_flush_gprs(&ra, &b, false);
            blk->exits[0].target_pc  = ir->target_pc;
            blk->exits[0].valid      = true;
            blk->exits[0].patch_addr = a64_cur(&b);
            size_t b_ex0 = a64_b_rel(&b, 0);
            blk->exits[0].stub_addr  = a64_cur(&b);
            a64_patch_branch_pos(&b, b_ex0, b.pos);
            emit_store_mem32_imm(&b, off_cpu(offsetof(vrd_cpu, pc)), ir->target_pc);
            emit_store_mem32_imm(&b, off_cpu(offsetof(vrd_cpu, exit_reason)), VRD_EXIT_DISPATCH);
            emit_store_mem32_imm(&b, off_cpu(offsetof(vrd_cpu, last_exit_tag)),
                                 0x80000000u | (blk->id << 2u) | 0u);
            a64_b_abs_ptr(&b, jit->epilogue_code);
        }
    } else if (ir->term == VRD_TERM_BRANCH_COND) {
        int hc = a64_ra_read(&ra, &b, ir->cond_reg, VRD_REG_NONE);
        const int cc = branch_op_to_cc(ir->branch_op);

        if (zero_spill_loop && ir->target_pc == ir->start_pc) {
            a64_subs_rri32(&b, A64_X4, A64_X4, ir->guest_cycles);
            size_t b_fallthrough = emit_branch_zero(&b, hc, cc ^ 1);
            /* CBZ and CBNZ preserve the flags from the budget decrement. */
            if (cc != A64_CC_EQ && cc != A64_CC_NE)
                a64_cmp_ri32(&b, A64_X4, 0u);
            size_t b_loop = a64_b_cond(&b, A64_CC_GT, 0);
            a64_patch_branch_pos(&b, b_loop, loop_head_pos);
            a64_patch_branch_pos(&b, b_fallthrough, b.pos);

            emit_settle_loop_stats(&b, ir);
            emit_flush_pinned_written(&b, &ra, ir);
            b_loop_budget = emit_branch_zero(&b, hc, cc);
            blk->exits[1].target_pc  = ir->fallthrough_pc;
            blk->exits[1].valid      = true;
            blk->exits[1].patch_addr = a64_cur(&b);
            size_t b_ex1 = a64_b_rel(&b, 0);
            blk->exits[1].stub_addr  = a64_cur(&b);
            a64_patch_branch_pos(&b, b_ex1, b.pos);
            emit_store_mem32_imm(&b, off_cpu(offsetof(vrd_cpu, pc)), ir->fallthrough_pc);
            emit_store_mem32_imm(&b, off_cpu(offsetof(vrd_cpu, exit_reason)), VRD_EXIT_DISPATCH);
            emit_store_mem32_imm(&b, off_cpu(offsetof(vrd_cpu, last_exit_tag)),
                                 0x80000000u | (blk->id << 2u) | 1u);
            a64_b_abs_ptr(&b, jit->epilogue_code);
        } else {
            emit_account_block(&b, ir);
            emit_add_mem64_imm(&b, off_cpu(offsetof(vrd_cpu, branches)), 1u);
            a64_ra_flush_gprs(&ra, &b, false);
            size_t b_taken = emit_branch_zero(&b, hc, cc);

            /* Exit 1: fallthrough */
            blk->exits[1].target_pc  = ir->fallthrough_pc;
            blk->exits[1].valid      = true;
            blk->exits[1].patch_addr = a64_cur(&b);
            size_t b_ex1 = a64_b_rel(&b, 0);

            /* Exit 0: taken */
            a64_patch_branch_pos(&b, b_taken, b.pos);
            blk->exits[0].target_pc  = ir->target_pc;
            blk->exits[0].valid      = true;
            blk->exits[0].patch_addr = a64_cur(&b);
            size_t b_ex0 = a64_b_rel(&b, 0);

            /* Stub 1 */
            blk->exits[1].stub_addr = a64_cur(&b);
            a64_patch_branch_pos(&b, b_ex1, b.pos);
            emit_store_mem32_imm(&b, off_cpu(offsetof(vrd_cpu, pc)), ir->fallthrough_pc);
            emit_store_mem32_imm(&b, off_cpu(offsetof(vrd_cpu, exit_reason)), VRD_EXIT_DISPATCH);
            emit_store_mem32_imm(&b, off_cpu(offsetof(vrd_cpu, last_exit_tag)),
                                 0x80000000u | (blk->id << 2u) | 1u);
            a64_b_abs_ptr(&b, jit->epilogue_code);

            /* Stub 0 */
            blk->exits[0].stub_addr = a64_cur(&b);
            a64_patch_branch_pos(&b, b_ex0, b.pos);
            emit_store_mem32_imm(&b, off_cpu(offsetof(vrd_cpu, pc)), ir->target_pc);
            emit_store_mem32_imm(&b, off_cpu(offsetof(vrd_cpu, exit_reason)), VRD_EXIT_DISPATCH);
            emit_store_mem32_imm(&b, off_cpu(offsetof(vrd_cpu, last_exit_tag)),
                                 0x80000000u | (blk->id << 2u) | 0u);
            a64_b_abs_ptr(&b, jit->epilogue_code);
        }
    } else if (ir->term == VRD_TERM_JUMP_INDIRECT) {
        int ht = a64_ra_read(&ra, &b, ir->cond_reg, VRD_REG_NONE);
        a64_mov_rr32(&b, A64_X0, ht);
        a64_ra_flush_gprs(&ra, &b, false);
        emit_account_block(&b, ir);
        emit_add_mem64_imm(&b, off_cpu(offsetof(vrd_cpu, branches)), 1u);
        a64_str_w(&b, A64_X0, A64_X19, off_cpu(offsetof(vrd_cpu, pc)));
        emit_store_mem32_imm(&b, off_cpu(offsetof(vrd_cpu, exit_reason)), VRD_EXIT_DISPATCH);
        a64_b_abs_ptr(&b, jit->epilogue_code);
    }

    /* ---- 5. Budget-Exhausted Cold Exit ---- */
    a64_patch_branch_pos(&b, ble_budget, b.pos);
    if (b_loop_budget)
        a64_patch_branch_pos(&b, b_loop_budget, b.pos);
    emit_store_mem32_imm(&b, off_cpu(offsetof(vrd_cpu, pc)), ir->start_pc);
    emit_store_mem32_imm(&b, off_cpu(offsetof(vrd_cpu, exit_reason)), VRD_EXIT_BUDGET);
    a64_b_abs_ptr(&b, jit->epilogue_code);

    if (b.overflow)
        return false;
    jit->code_used = b.pos;
    return true;
}
