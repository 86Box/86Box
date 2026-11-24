/* SPDX-License-Identifier: GPL-2.0-or-later
 * x86-64 Dynamic Recompiler Backend for Rendition Verite V2200 RISC.
 * Features:
 *   - 10-GPR register cache with ABI-aware spills, LRU & dirty tracking
 *   - Zero-spill register-resident inner self-loops
 *   - Direct JMP rel32 block chaining (zero prologue/epilogue overhead on chained hops!)
 *   - Inline big-endian VRAM load/store + 256-byte page SMC bitmap check
 *   - Windows x64 ABI (and SysV x64 ABI) compliant helper call marshaling
 */
#include "vrd_jit.h"
#include "x64_emit.h"
#include "x64_regalloc.h"
#include <stddef.h>

#define X64_FRAME_BYTES 152 /* 8 pushes (64B) + ret (8B) + 152B = 224B (16B-aligned) */

#ifdef _WIN32
#define X64_ARG0 X64_RCX
#define X64_ARG1 X64_RDX
#define X64_ARG2 X64_R8
#define X64_ARG3 X64_R9
#else
#define X64_ARG0 X64_RDI
#define X64_ARG1 X64_RSI
#define X64_ARG2 X64_RDX
#define X64_ARG3 X64_RCX
#endif

static inline int32_t off_cpu(size_t off) { return (int32_t)off; }

/* Emit shared epilogue stub once at start of code buffer */
uint8_t *vrd_x64_emit_epilogue(vrd_jit *jit) {
    x64_buf b = {jit->code_buf, jit->code_used, jit->code_cap, false};
    uint8_t *entry = x64_cur(&b);

    x64_add_ri64(&b, X64_RSP, X64_FRAME_BYTES);
    x64_pop(&b, X64_R15);
    x64_pop(&b, X64_R14);
    x64_pop(&b, X64_R13);
    x64_pop(&b, X64_R12);
    x64_pop(&b, X64_RDI);
    x64_pop(&b, X64_RSI);
    x64_pop(&b, X64_RBX);
    x64_pop(&b, X64_RBP);
    x64_ret(&b);

    if (b.overflow)
        return NULL;
    jit->code_used = b.pos;
    return entry;
}

void vrd_x64_patch_jump(uint8_t *patch_addr, const uint8_t *target_addr) {
    intptr_t rel = (intptr_t)target_addr - (intptr_t)(patch_addr + 5);
    int32_t r32  = (int32_t)rel;
    patch_addr[0] = 0xE9u;
    memcpy(patch_addr + 1, &r32, 4u);
}

static void emit_call_helper(x64_buf *b, vrd_helper_id id) {
    int32_t h_off = off_cpu(offsetof(vrd_cpu, helpers) + (size_t)id * sizeof(uint64_t));
    x64_call_mem64(b, X64_RBP, h_off);
}

static void emit_account(x64_buf *b, unsigned cycles, unsigned insns) {
    x64_sub_mem32_imm(b, X64_RBP, off_cpu(offsetof(vrd_cpu, cycles_left)), (int32_t)cycles);
    x64_add_mem64_imm(b, X64_RBP, off_cpu(offsetof(vrd_cpu, cycles)), (int32_t)cycles);
    x64_add_mem64_imm(b, X64_RBP, off_cpu(offsetof(vrd_cpu, retired)), (int32_t)insns);
    x64_add_mem64_imm(b, X64_RBP, off_cpu(offsetof(vrd_cpu, block_execs)), 1);
}

static void emit_account_block(x64_buf *b, const vrd_ir_block *ir) {
    emit_account(b, ir->guest_cycles, ir->guest_insns);
}

static int branch_op_to_cc(uint8_t op) {
    switch (op) {
    case 0x60u: return X64_CC_E;  /* == 0 */
    case 0x61u: return X64_CC_NE; /* != 0 */
    case 0x62u: return X64_CC_GE; /* >= 0 */
    case 0x63u: return X64_CC_L;  /* < 0  */
    case 0x64u: return X64_CC_G;  /* > 0  */
    case 0x65u: return X64_CC_LE; /* <= 0 */
    default:    return X64_CC_NE;
    }
}

/* The remaining special reads can call out to replenish FIFO data or depend
 * on per-block cycle accounting. Keep those out of register-resident loops. */
static bool inline_special_read(uint32_t reg) {
    return reg == 34u || reg == 35u || reg == 36u || reg == 38u || reg == 46u || reg == 47u;
}

static void emit_special_read(x64_buf *b, uint32_t reg, int dst) {
    switch (reg) {
    case 34u:
        x64_load32(b, dst, X64_RBP, off_cpu(offsetof(vrd_cpu, seed)));
        break;
    case 35u:
        x64_load32(b, dst, X64_RBP, off_cpu(offsetof(vrd_cpu, seg)));
        x64_load32(b, X64_RAX, X64_RBP, off_cpu(offsetof(vrd_cpu, seed_index)));
        x64_shl_ri32(b, X64_RAX, 19u);
        x64_or_ri32(b, dst, 0x8888u);
        x64_or_rr32(b, dst, X64_RAX);
        break;
    case 36u:
        x64_load32(b, dst, X64_RBP, off_cpu(offsetof(vrd_cpu, scale)));
        break;
    case 38u:
    case 46u:
        x64_load32(b, dst, X64_RBP, off_cpu(offsetof(vrd_cpu, clip)));
        if (reg == 46u)
            x64_and_ri32(b, dst, 0x3cu);
        break;
    case 47u:
        x64_load32(b, dst, X64_RBP, off_cpu(offsetof(vrd_cpu, riscintr)));
        x64_and_ri32(b, dst, 0x003fc03fu);
        x64_mov_rr32(b, X64_RAX, dst);
        x64_shr_ri32(b, X64_RAX, 16u);
        x64_and_rr32(b, X64_RAX, dst);
        x64_and_ri32(b, X64_RAX, 0x3fu);
        x64_setcc(b, X64_CC_NE, X64_RAX);
        x64_shl_ri32(b, X64_RAX, 31u);
        x64_or_rr32(b, dst, X64_RAX);
        break;
    }
}

static bool block_has_helpers_or_early_exit(const vrd_ir_block *ir) {
    for (uint32_t i = 0u; i < ir->op_count; ++i) {
        const vrd_ir_node *n = &ir->ops[i];
        if (n->dead)
            continue;
        switch (n->op) {
        case VRD_IR_READ_SPEC:
            if (inline_special_read(n->imm))
                break;
            return true;
        case VRD_IR_LOAD:
        case VRD_IR_STORE:
        case VRD_IR_STORE_YUV:
        case VRD_IR_PREFETCH:
        case VRD_IR_F2I:
        case VRD_IR_F2II:
        case VRD_IR_SEEDSR:
        case VRD_IR_SEEDSRI:
        case VRD_IR_SORT:
        case VRD_IR_WRITE_SPEC:
        case VRD_IR_FIFO_POP:
        case VRD_IR_FIFO_PUSH:
        case VRD_IR_FIFO_CHECK:
        case VRD_IR_TRI_SHADOW:
        case VRD_IR_SPR:
        case VRD_IR_GFX_CMD:
        case VRD_IR_GRAPHICS_EXIT:
        case VRD_IR_HALT:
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

static void emit_flush_pinned_written(x64_buf *b, const x64_ra *ra, const vrd_ir_block *ir) {
    for (unsigned i = 0u; i < X64_POOL_SIZE; ++i) {
        uint16_t v = ra->slots[i].vreg;
        if (v >= 128u && v < 256u && ir->gpr_writes[v])
            x64_ra_store_vreg(b, x64_pool_regs[i], v);
    }
}

/* On exit from a zero-spill self-loop, settle cycles & retired in one shot from [RSP+40]. */
static void emit_settle_loop_stats(x64_buf *b) {
    x64_load32(b, X64_RAX, X64_RSP, 40);
    x64_load32(b, X64_RDX, X64_RBP, off_cpu(offsetof(vrd_cpu, cycles_left)));
    x64_sub_rr32(b, X64_RAX, X64_RDX); /* EAX = cycles elapsed across all loop iterations */
    x64_mov_rr32(b, X64_RAX, X64_RAX); /* zero-extend to RAX */
    /* cpu->cycles += rax; cpu->retired += rax; cpu->block_execs++ */
    x64_rex(b, true, X64_RAX, 0, X64_RBP);
    x64_b(b, 0x01u);
    x64_modrm_disp(b, X64_RAX, X64_RBP, off_cpu(offsetof(vrd_cpu, cycles)));
    x64_rex(b, true, X64_RAX, 0, X64_RBP);
    x64_b(b, 0x01u);
    x64_modrm_disp(b, X64_RAX, X64_RBP, off_cpu(offsetof(vrd_cpu, retired)));
    x64_add_mem64_imm(b, X64_RBP, off_cpu(offsetof(vrd_cpu, block_execs)), 1);
}

bool vrd_x64_compile_block(vrd_jit *jit, const vrd_ir_block *ir, vrd_block *blk) {
    x64_buf b = {jit->code_buf, jit->code_used, jit->code_cap, false};
    x64_ra  ra;
    x64_ra_init(&ra);

    /* ---- 1. C-ABI Entry Prologue (blk->code) ---- */
    blk->code = x64_cur(&b);
    x64_push(&b, X64_RBP);
    x64_push(&b, X64_RBX);
    x64_push(&b, X64_RSI);
    x64_push(&b, X64_RDI);
    x64_push(&b, X64_R12);
    x64_push(&b, X64_R13);
    x64_push(&b, X64_R14);
    x64_push(&b, X64_R15);
    x64_sub_ri64(&b, X64_RSP, X64_FRAME_BYTES);
    x64_mov_rr64(&b, X64_RBP, X64_ARG0);
    x64_load64(&b, X64_RBX, X64_RBP, off_cpu(offsetof(vrd_cpu, vram)));

    /* ---- 2. Direct-Chained Body Entry (blk->body) ---- */
    blk->body = x64_cur(&b);

    /* Decide if we can run this self-loop 100% register-resident with ZERO spills! */
    const unsigned distinct_gprs = count_distinct_gprs(ir);
    const unsigned needed_temps  = count_needed_temps(ir);
    const bool zero_spill_loop = ir->has_self_loop &&
                                 ir->guest_cycles == ir->guest_insns &&
                                 (distinct_gprs + needed_temps) <= X64_POOL_SIZE &&
                                 !block_has_helpers_or_early_exit(ir);

    if (zero_spill_loop) {
        x64_ra_preload_loop(&ra, &b, ir, distinct_gprs);
        /* Snapshot entry cycles_left in [RSP+40] so loop body skips 4 memory RMWs/iter! */
        x64_load32(&b, X64_RAX, X64_RBP, off_cpu(offsetof(vrd_cpu, cycles_left)));
        x64_store32(&b, X64_RSP, 40, X64_RAX);
    }

    size_t loop_head_pos = b.pos;

    /* Budget down-counter check on entry / loop back-edge */
    x64_cmp_mem32_imm0(&b, X64_RBP, off_cpu(offsetof(vrd_cpu, cycles_left)));
    size_t jle_budget = x64_jcc_rel32(&b, X64_CC_LE, 0);

    /* Record current block range for self-modifying store detection (only if block has stores) */
    x64_store32_imm(&b, X64_RBP, off_cpu(offsetof(vrd_cpu, current_block_id)), blk->id);

    /* ---- 3. Lower IR Ops ---- */
    for (uint32_t i = 0u; i < ir->op_count; ++i) {
        const vrd_ir_node *n = &ir->ops[i];
        if (n->dead || n->op == VRD_IR_NOP)
            continue;

        switch (n->op) {
        case VRD_IR_MOVI: {
            int hd = x64_ra_write(&ra, &b, n->dst, VRD_REG_NONE, VRD_REG_NONE);
            x64_mov_ri32(&b, hd, n->imm);
            break;
        }
        case VRD_IR_MOV: {
            int hs = x64_ra_read(&ra, &b, n->src1, n->dst);
            int hd = x64_ra_write(&ra, &b, n->dst, n->src1, VRD_REG_NONE);
            x64_mov_rr32(&b, hd, hs);
            break;
        }
        case VRD_IR_ADD: case VRD_IR_SUB: case VRD_IR_AND:
        case VRD_IR_OR:  case VRD_IR_XOR: {
            int h1 = x64_ra_read(&ra, &b, n->src1, n->src2);
            int h2 = x64_ra_read(&ra, &b, n->src2, n->src1);
            int hd = x64_ra_write(&ra, &b, n->dst, n->src1, n->src2);
            if (hd == h2 && (n->op == VRD_IR_SUB)) {
                x64_mov_rr32(&b, X64_RAX, h1);
                x64_sub_rr32(&b, X64_RAX, h2);
                x64_mov_rr32(&b, hd, X64_RAX);
            } else if (hd == h2) {
                /* Commutative: hd already holds h2 */
                if (n->op == VRD_IR_ADD)      x64_add_rr32(&b, hd, h1);
                else if (n->op == VRD_IR_AND) x64_and_rr32(&b, hd, h1);
                else if (n->op == VRD_IR_OR)  x64_or_rr32(&b, hd, h1);
                else                          x64_xor_rr32(&b, hd, h1);
            } else {
                x64_mov_rr32(&b, hd, h1);
                if (n->op == VRD_IR_ADD)      x64_add_rr32(&b, hd, h2);
                else if (n->op == VRD_IR_SUB) x64_sub_rr32(&b, hd, h2);
                else if (n->op == VRD_IR_AND) x64_and_rr32(&b, hd, h2);
                else if (n->op == VRD_IR_OR)  x64_or_rr32(&b, hd, h2);
                else                          x64_xor_rr32(&b, hd, h2);
            }
            break;
        }
        case VRD_IR_SUBF: {
            int h1 = x64_ra_read(&ra, &b, n->src1, n->src2);
            int h2 = x64_ra_read(&ra, &b, n->src2, n->src1);
            int hd = x64_ra_write(&ra, &b, n->dst, n->src1, n->src2);
            x64_mov_rr32(&b, X64_RAX, h2);
            x64_sub_rr32(&b, X64_RAX, h1);
            x64_mov_rr32(&b, hd, X64_RAX);
            break;
        }
        case VRD_IR_ANDN: {
            int h1 = x64_ra_read(&ra, &b, n->src1, n->src2);
            int h2 = x64_ra_read(&ra, &b, n->src2, n->src1);
            int hd = x64_ra_write(&ra, &b, n->dst, n->src1, n->src2);
            x64_mov_rr32(&b, X64_RAX, h2);
            x64_not32(&b, X64_RAX);
            x64_and_rr32(&b, X64_RAX, h1);
            x64_mov_rr32(&b, hd, X64_RAX);
            break;
        }
        case VRD_IR_NOR: {
            int h1 = x64_ra_read(&ra, &b, n->src1, n->src2);
            int h2 = x64_ra_read(&ra, &b, n->src2, n->src1);
            int hd = x64_ra_write(&ra, &b, n->dst, n->src1, n->src2);
            x64_mov_rr32(&b, X64_RAX, h1);
            x64_or_rr32(&b, X64_RAX, h2);
            x64_not32(&b, X64_RAX);
            x64_mov_rr32(&b, hd, X64_RAX);
            break;
        }
        case VRD_IR_ADDI: case VRD_IR_SUBI: case VRD_IR_ANDI:
        case VRD_IR_ORI:  case VRD_IR_XORI: case VRD_IR_ANDNI:
        case VRD_IR_NORI: case VRD_IR_SUBFI: {
            int h1 = x64_ra_read(&ra, &b, n->src1, n->dst);
            int hd = x64_ra_write(&ra, &b, n->dst, n->src1, VRD_REG_NONE);
            if (n->op == VRD_IR_SUBFI) {
                x64_mov_ri32(&b, X64_RAX, n->imm);
                x64_sub_rr32(&b, X64_RAX, h1);
                x64_mov_rr32(&b, hd, X64_RAX);
            } else {
                x64_mov_rr32(&b, hd, h1);
                if (n->op == VRD_IR_ADDI)       x64_add_ri32(&b, hd, n->imm);
                else if (n->op == VRD_IR_SUBI)  x64_sub_ri32(&b, hd, n->imm);
                else if (n->op == VRD_IR_ANDI)  x64_and_ri32(&b, hd, n->imm);
                else if (n->op == VRD_IR_ANDNI) x64_and_ri32(&b, hd, ~n->imm);
                else if (n->op == VRD_IR_ORI)   x64_or_ri32(&b, hd, n->imm);
                else if (n->op == VRD_IR_NORI) { x64_or_ri32(&b, hd, n->imm); x64_not32(&b, hd); }
                else                            x64_xor_ri32(&b, hd, n->imm);
            }
            break;
        }
        case VRD_IR_MUL: {
            int h1 = x64_ra_read(&ra, &b, n->src1, n->src2);
            int h2 = x64_ra_read(&ra, &b, n->src2, n->src1);
            int hd = x64_ra_write(&ra, &b, n->dst, n->src1, n->src2);
            x64_movsxd(&b, X64_RAX, h1);
            x64_movsxd(&b, X64_RDX, h2);
            x64_imul_rr64(&b, X64_RAX, X64_RDX);
            if (n->imm)
                x64_shr_ri64(&b, X64_RAX, (uint8_t)n->imm);
            x64_mov_rr32(&b, hd, X64_RAX);
            break;
        }
        case VRD_IR_MULI: {
            int h1 = x64_ra_read(&ra, &b, n->src1, n->dst);
            int hd = x64_ra_write(&ra, &b, n->dst, n->src1, VRD_REG_NONE);
            x64_movsxd(&b, X64_RAX, h1);
            x64_mov_ri32(&b, X64_RDX, n->imm2);
            x64_movsxd(&b, X64_RDX, X64_RDX);
            x64_imul_rr64(&b, X64_RAX, X64_RDX);
            if (n->imm)
                x64_shr_ri64(&b, X64_RAX, (uint8_t)n->imm);
            x64_mov_rr32(&b, hd, X64_RAX);
            break;
        }
        case VRD_IR_SHL: case VRD_IR_SHR: case VRD_IR_SAR: case VRD_IR_ROR: {
            int h1 = x64_ra_read(&ra, &b, n->src1, n->src2);
            int h2 = x64_ra_read(&ra, &b, n->src2, n->src1);
            int hd = x64_ra_write(&ra, &b, n->dst, n->src1, n->src2);
            x64_mov_rr32(&b, X64_RAX, h1);
            x64_mov_rr32(&b, X64_RCX, h2);
            if (n->op == VRD_IR_SHL)      x64_shl_cl32(&b, X64_RAX);
            else if (n->op == VRD_IR_SHR) x64_shr_cl32(&b, X64_RAX);
            else if (n->op == VRD_IR_SAR) x64_sar_cl32(&b, X64_RAX);
            else                          x64_ror_cl32(&b, X64_RAX);
            x64_mov_rr32(&b, hd, X64_RAX);
            break;
        }
        case VRD_IR_SHLI: case VRD_IR_SHRI: case VRD_IR_SARI: case VRD_IR_RORI: {
            int h1 = x64_ra_read(&ra, &b, n->src1, n->dst);
            int hd = x64_ra_write(&ra, &b, n->dst, n->src1, VRD_REG_NONE);
            uint8_t sh = (uint8_t)(n->imm & 31u);
            x64_mov_rr32(&b, hd, h1);
            if (sh) {
                if (n->op == VRD_IR_SHLI)      x64_shl_ri32(&b, hd, sh);
                else if (n->op == VRD_IR_SHRI) x64_shr_ri32(&b, hd, sh);
                else if (n->op == VRD_IR_SARI) x64_sar_ri32(&b, hd, sh);
                else                           x64_ror_ri32(&b, hd, sh);
            }
            break;
        }
        case VRD_IR_SLT: case VRD_IR_SLTU: case VRD_IR_SEQ: {
            int h1 = x64_ra_read(&ra, &b, n->src1, n->src2);
            int h2 = x64_ra_read(&ra, &b, n->src2, n->src1);
            int hd = x64_ra_write(&ra, &b, n->dst, n->src1, n->src2);
            int cc = (n->op == VRD_IR_SLT) ? X64_CC_L : (n->op == VRD_IR_SLTU) ? X64_CC_B : X64_CC_E;
            x64_cmp_rr32(&b, h1, h2);
            x64_setcc(&b, cc, X64_RAX);
            x64_movzx_r32_r8(&b, hd, X64_RAX);
            break;
        }
        case VRD_IR_SLTI: case VRD_IR_SLTUI: case VRD_IR_SEQI: {
            int h1 = x64_ra_read(&ra, &b, n->src1, n->dst);
            int hd = x64_ra_write(&ra, &b, n->dst, n->src1, VRD_REG_NONE);
            int cc = (n->op == VRD_IR_SLTI) ? X64_CC_L : (n->op == VRD_IR_SLTUI) ? X64_CC_B : X64_CC_E;
            x64_cmp_ri32(&b, h1, n->imm);
            x64_setcc(&b, cc, X64_RAX);
            x64_movzx_r32_r8(&b, hd, X64_RAX);
            break;
        }
        case VRD_IR_MIN: case VRD_IR_MAX: {
            int h1 = x64_ra_read(&ra, &b, n->src1, n->src2);
            int h2 = x64_ra_read(&ra, &b, n->src2, n->src1);
            int hd = x64_ra_write(&ra, &b, n->dst, n->src1, n->src2);
            x64_mov_rr32(&b, X64_RAX, h1);
            x64_cmp_rr32(&b, h1, h2);
            x64_cmovcc32(&b, (n->op == VRD_IR_MIN) ? X64_CC_G : X64_CC_L, X64_RAX, h2);
            x64_mov_rr32(&b, hd, X64_RAX);
            break;
        }
        case VRD_IR_MINI: case VRD_IR_MAXI: {
            int h1 = x64_ra_read(&ra, &b, n->src1, n->dst);
            int hd = x64_ra_write(&ra, &b, n->dst, n->src1, VRD_REG_NONE);
            x64_mov_ri32(&b, X64_RDX, n->imm);
            x64_mov_rr32(&b, X64_RAX, h1);
            x64_cmp_rr32(&b, h1, X64_RDX);
            x64_cmovcc32(&b, (n->op == VRD_IR_MINI) ? X64_CC_G : X64_CC_L, X64_RAX, X64_RDX);
            x64_mov_rr32(&b, hd, X64_RAX);
            break;
        }
        case VRD_IR_AT: {
            int h1 = x64_ra_read(&ra, &b, n->src1, n->src2);
            int h2 = x64_ra_read(&ra, &b, n->src2, n->src1);
            int hd = x64_ra_write(&ra, &b, n->dst, n->src1, n->src2);
            x64_mov_rr32(&b, X64_RAX, h1);
            x64_add_rr32(&b, X64_RAX, h2);
            x64_and_ri32(&b, X64_RAX, 0xffff0000u);
            x64_mov_rr32(&b, hd, X64_RAX);
            break;
        }
        case VRD_IR_ABS: {
            int h1 = x64_ra_read(&ra, &b, n->src1, n->dst);
            int hd = x64_ra_write(&ra, &b, n->dst, n->src1, VRD_REG_NONE);
            x64_mov_rr32(&b, X64_RAX, h1);
            x64_mov_rr32(&b, X64_RDX, h1);
            x64_neg32(&b, X64_RDX);
            x64_test_rr32(&b, X64_RAX, X64_RAX);
            x64_cmovcc32(&b, X64_CC_S, X64_RAX, X64_RDX);
            x64_mov_rr32(&b, hd, X64_RAX);
            break;
        }
        case VRD_IR_CLIP:
        case VRD_IR_CLIPI: {
            if (n->op == VRD_IR_CLIP) {
                int h1 = x64_ra_read(&ra, &b, n->src1, n->src2);
                int h2 = x64_ra_read(&ra, &b, n->src2, n->src1);
                x64_cmp_rr32(&b, h1, h2);
            } else {
                int h1 = x64_ra_read(&ra, &b, n->src1, VRD_REG_NONE);
                x64_cmp_ri32(&b, h1, n->imm);
            }
            x64_setcc(&b, X64_CC_G, X64_RAX);
            x64_movzx_r32_r8(&b, X64_RAX, X64_RAX);
            x64_shl_ri32(&b, X64_RAX, 2u);
            x64_load32(&b, X64_RDX, X64_RBP, off_cpu(offsetof(vrd_cpu, clip)));
            x64_shl_ri32(&b, X64_RDX, 1u);
            x64_and_ri32(&b, X64_RDX, 0xfcu);
            x64_or_rr32(&b, X64_RDX, X64_RAX);
            x64_store32(&b, X64_RBP, off_cpu(offsetof(vrd_cpu, clip)), X64_RDX);
            break;
        }
        case VRD_IR_LOAD: {
            /* Compute effective address in RDX, fast-path local BE VRAM, slow-path ROM/MMIO */
            int hb = x64_ra_read(&ra, &b, n->src1, VRD_REG_NONE);
            if (n->imm)
                x64_lea_disp32(&b, X64_RDX, hb, (int32_t)n->imm);
            else
                x64_mov_rr32(&b, X64_RDX, hb);
            if (n->aux > 1u)
                x64_and_ri32(&b, X64_RDX, ~(uint32_t)(n->aux - 1u));
            /* Prepare caller-saved slots BEFORE branching so both paths share identical RA state! */
            x64_ra_prepare_call(&ra, &b, false);
            x64_cmp_rm32(&b, X64_RDX, X64_RBP, off_cpu(offsetof(vrd_cpu, vram_fast_limit)));
            size_t jae_slow = x64_jcc_rel32(&b, X64_CC_AE, 0);

            /* Fast path: local VRAM [RBX + (addr & vram_mask)] */
            x64_and_rm32(&b, X64_RDX, X64_RBP, off_cpu(offsetof(vrd_cpu, vram_mask)));
            if (n->aux == 4u) {
                x64_load32_idx(&b, X64_RAX, X64_RBX, X64_RDX);
                x64_bswap32(&b, X64_RAX);
            } else if (n->aux == 2u) {
                x64_load16z_idx(&b, X64_RAX, X64_RBX, X64_RDX);
                x64_rol16_8(&b, X64_RAX);
            } else {
                x64_load8z_idx(&b, X64_RAX, X64_RBX, X64_RDX);
            }
            size_t jmp_done = x64_jmp_rel32(&b, 0);

            /* Slow path: ROM / MMIO */
            x64_patch_rel32(&b, jae_slow, b.pos);
            /* Move args: ARG0=RBP, ARG1=RDX(addr), ARG2=width */
#ifdef _WIN32
            x64_mov_rr64(&b, X64_ARG0, X64_RBP);
            /* X64_ARG1 is already X64_RDX! */
            x64_mov_ri32(&b, X64_ARG2, n->aux);
#else
            x64_mov_rr32(&b, X64_ARG1, X64_RDX);
            x64_mov_rr64(&b, X64_ARG0, X64_RBP);
            x64_mov_ri32(&b, X64_ARG2, n->aux);
#endif
            emit_call_helper(&b, VRD_H_READ_MEM_SLOW);

            x64_patch_rel32(&b, jmp_done, b.pos);
            int hd = x64_ra_write(&ra, &b, n->dst, VRD_REG_NONE, VRD_REG_NONE);
            x64_mov_rr32(&b, hd, X64_RAX);
            break;
        }
        case VRD_IR_STORE: {
            int hb = x64_ra_read(&ra, &b, n->src1, n->src2);
            int hv = x64_ra_read(&ra, &b, n->src2, n->src1);
            if (n->imm)
                x64_lea_disp32(&b, X64_RDX, hb, (int32_t)n->imm);
            else
                x64_mov_rr32(&b, X64_RDX, hb);
            if (n->aux > 1u)
                x64_and_ri32(&b, X64_RDX, ~(uint32_t)(n->aux - 1u));
            x64_mov_rr32(&b, X64_RAX, hv);
            /* Flush dirty GPRs + caller-saved BEFORE branching so SMC self-hit can exit cleanly! */
            x64_ra_prepare_call(&ra, &b, true);

            x64_cmp_rm32(&b, X64_RDX, X64_RBP, off_cpu(offsetof(vrd_cpu, vram_fast_limit)));
            size_t jae_slow = x64_jcc_rel32(&b, X64_CC_AE, 0);

            /* Fast path: local VRAM BE store */
            x64_and_rm32(&b, X64_RDX, X64_RBP, off_cpu(offsetof(vrd_cpu, vram_mask)));
            if (n->aux == 4u) {
                x64_bswap32(&b, X64_RAX);
                x64_store32_idx(&b, X64_RBX, X64_RDX, X64_RAX);
            } else if (n->aux == 2u) {
                x64_rol16_8(&b, X64_RAX);
                x64_store16_idx(&b, X64_RBX, X64_RDX, X64_RAX);
            } else {
                x64_store8_idx(&b, X64_RBX, X64_RDX, X64_RAX);
            }

            /* Inline 256-byte page SMC bitmap check! */
            x64_mov_rr32(&b, X64_RAX, X64_RDX);
            x64_shr_ri32(&b, X64_RAX, VRD_SMC_PAGE_SHIFT);
            x64_load64(&b, X64_RCX, X64_RBP, off_cpu(offsetof(vrd_cpu, smc_bitmap)));
            x64_cmp_mem8_imm0_idx(&b, X64_RCX, X64_RAX);
            size_t je_no_smc = x64_jcc_rel32(&b, X64_CC_E, 0);

            /* Invalidate translated code that overlaps the committed store. */
#ifdef _WIN32
            x64_mov_rr64(&b, X64_ARG0, X64_RBP);
            /* X64_ARG1 is already X64_RDX! */
            x64_mov_ri32(&b, X64_ARG2, n->aux);
#else
            x64_mov_rr32(&b, X64_ARG1, X64_RDX);
            x64_mov_rr64(&b, X64_ARG0, X64_RBP);
            x64_mov_ri32(&b, X64_ARG2, n->aux);
#endif
            emit_call_helper(&b, VRD_H_SMC_WRITE);
            size_t jmp_done = x64_jmp_rel32(&b, 0);

            /* Slow path: MMIO write (addr in RDX, val in RAX) */
            x64_patch_rel32(&b, jae_slow, b.pos);
#ifdef _WIN32
            x64_mov_rr32(&b, X64_ARG3, X64_RAX);
            x64_mov_rr64(&b, X64_ARG0, X64_RBP);
            x64_mov_ri32(&b, X64_ARG2, n->aux);
#else
            x64_mov_rr32(&b, X64_ARG3, X64_RAX);
            x64_mov_rr32(&b, X64_ARG1, X64_RDX);
            x64_mov_rr64(&b, X64_ARG0, X64_RBP);
            x64_mov_ri32(&b, X64_ARG2, n->aux);
#endif
            emit_call_helper(&b, VRD_H_WRITE_MEM_SLOW);

            x64_patch_rel32(&b, je_no_smc, b.pos);
            x64_patch_rel32(&b, jmp_done, b.pos);
            break;
        }
        case VRD_IR_STORE_YUV: {
            int hb = x64_ra_read(&ra, &b, n->src1, n->src2);
            int hv = x64_ra_read(&ra, &b, n->src2, n->src1);
            x64_mov_rr32(&b, X64_RDX, hb);
            if (n->imm) x64_add_ri32(&b, X64_RDX, n->imm);
            x64_mov_rr32(&b, X64_RAX, hv);
            x64_ra_prepare_call(&ra, &b, true);
#ifdef _WIN32
            x64_mov_rr32(&b, X64_ARG2, X64_RDX);
            x64_mov_rr32(&b, X64_ARG3, X64_RAX);
            x64_mov_rr64(&b, X64_ARG0, X64_RBP);
            x64_mov_ri32(&b, X64_ARG1, n->aux);
#else
            x64_mov_rr32(&b, X64_ARG3, X64_RAX);
            x64_mov_rr64(&b, X64_ARG0, X64_RBP);
            x64_mov_ri32(&b, X64_ARG1, n->aux);
#endif
            emit_call_helper(&b, VRD_H_STORE_YUV);
            break;
        }
        case VRD_IR_BSWAP: {
            int hs = x64_ra_read(&ra, &b, n->src1, VRD_REG_NONE);
            int hd = x64_ra_write(&ra, &b, n->dst, n->src1, VRD_REG_NONE);
            if (hd != hs)
                x64_mov_rr32(&b, hd, hs);
            x64_bswap32(&b, hd);
            break;
        }
        case VRD_IR_SMC_CHECK: {
            x64_cmp_mem32_imm0(&b, X64_RBP, off_cpu(offsetof(vrd_cpu, active_block_invalidated)));
            size_t jz_valid = x64_jcc_rel32(&b, X64_CC_E, 0);
            x64_ra cold = ra;
            x64_ra_flush_gprs(&cold, &b, false);
            emit_account(&b, n->aux, n->aux);
            x64_store32_imm(&b, X64_RBP, off_cpu(offsetof(vrd_cpu, pc)), n->imm);
            x64_store32_imm(&b, X64_RBP, off_cpu(offsetof(vrd_cpu, exit_reason)), VRD_EXIT_SMC);
            x64_jmp_abs_ptr(&b, jit->epilogue_code);
            x64_patch_rel32(&b, jz_valid, b.pos);
            break;
        }
        case VRD_IR_PREFETCH:
            break;
        case VRD_IR_F2I:
        case VRD_IR_F2II:
        case VRD_IR_SEEDSR:
        case VRD_IR_SEEDSRI: {
            bool is_imm = (n->op == VRD_IR_F2II || n->op == VRD_IR_SEEDSRI);
            vrd_helper_id hid = (n->op == VRD_IR_F2I || n->op == VRD_IR_F2II) ? VRD_H_F2I : VRD_H_SEEDSR;
            int h1 = x64_ra_read(&ra, &b, n->src1, is_imm ? VRD_REG_NONE : n->src2);
            x64_mov_rr32(&b, X64_RAX, h1);
            if (!is_imm) {
                int h2 = x64_ra_read(&ra, &b, n->src2, n->src1);
                x64_mov_rr32(&b, X64_RDX, h2);
            }
            x64_ra_prepare_call(&ra, &b, false);
            if (!is_imm)
                x64_mov_rr32(&b, X64_ARG2, X64_RDX);
            else
                x64_mov_ri32(&b, X64_ARG2, n->imm);
            x64_mov_rr32(&b, X64_ARG1, X64_RAX);
            x64_mov_rr64(&b, X64_ARG0, X64_RBP);
            emit_call_helper(&b, hid);
            int hd = x64_ra_write(&ra, &b, n->dst, VRD_REG_NONE, VRD_REG_NONE);
            x64_mov_rr32(&b, hd, X64_RAX);
            break;
        }
        case VRD_IR_SORT: {
            /* 5 args: (cpu, packed_regs, s1v, s2v, s3v) */
            int h1 = x64_ra_read(&ra, &b, n->src1, n->src2);
            x64_mov_rr32(&b, X64_RAX, h1);
            int h2 = x64_ra_read(&ra, &b, n->src2, n->dst);
            x64_mov_rr32(&b, X64_RDX, h2);
            int h3 = x64_ra_read(&ra, &b, n->dst, VRD_REG_NONE);
            x64_mov_rr32(&b, X64_RCX, h3);
            x64_ra_prepare_call(&ra, &b, true);
#ifdef _WIN32
            x64_store32(&b, X64_RSP, 32, X64_RCX);   /* 5th arg on stack */
            x64_mov_rr32(&b, X64_ARG3, X64_RDX);     /* R9 = s2v */
            x64_mov_rr32(&b, X64_ARG2, X64_RAX);     /* R8 = s1v */
            x64_mov_ri32(&b, X64_ARG1, n->imm);      /* RDX = packed_regs */
            x64_mov_rr64(&b, X64_ARG0, X64_RBP);     /* RCX = cpu */
#else
            x64_mov_rr32(&b, X64_R8, X64_RCX);
            x64_mov_rr32(&b, X64_ARG3, X64_RDX);
            x64_mov_rr32(&b, X64_ARG2, X64_RAX);
            x64_mov_ri32(&b, X64_ARG1, n->imm);
            x64_mov_rr64(&b, X64_ARG0, X64_RBP);
#endif
            emit_call_helper(&b, VRD_H_SORT);
            break;
        }
        case VRD_IR_READ_SPEC: {
            if (inline_special_read(n->imm)) {
                const int hd = x64_ra_write(&ra, &b, n->dst, VRD_REG_NONE, VRD_REG_NONE);
                emit_special_read(&b, n->imm, hd);
                break;
            }
            x64_ra_prepare_call(&ra, &b, false);
            x64_mov_rr64(&b, X64_ARG0, X64_RBP);
            x64_mov_ri32(&b, X64_ARG1, n->imm);
            emit_call_helper(&b, VRD_H_READ_SPECIAL);
            int hd = x64_ra_write(&ra, &b, n->dst, VRD_REG_NONE, VRD_REG_NONE);
            x64_mov_rr32(&b, hd, X64_RAX);
            break;
        }
        case VRD_IR_WRITE_SPEC: {
            int h1 = x64_ra_read(&ra, &b, n->src1, VRD_REG_NONE);
            x64_mov_rr32(&b, X64_RAX, h1);
            x64_ra_prepare_call(&ra, &b, true);
            x64_mov_rr32(&b, X64_ARG2, X64_RAX);
            x64_mov_ri32(&b, X64_ARG1, n->imm);
            x64_mov_rr64(&b, X64_ARG0, X64_RBP);
            emit_call_helper(&b, VRD_H_WRITE_SPECIAL);
            break;
        }
        case VRD_IR_TRI_SHADOW: {
            int h1 = x64_ra_read(&ra, &b, n->src1, VRD_REG_NONE);
            x64_mov_rr32(&b, X64_RAX, h1);
            x64_ra_prepare_call(&ra, &b, false);
            x64_mov_rr32(&b, X64_ARG2, X64_RAX);
            x64_mov_ri32(&b, X64_ARG1, n->imm);
            x64_mov_rr64(&b, X64_ARG0, X64_RBP);
            emit_call_helper(&b, VRD_H_TRI_SHADOW);
            break;
        }
        case VRD_IR_FIFO_POP: {
            x64_ra_prepare_call(&ra, &b, true);
            x64_mov_rr64(&b, X64_ARG0, X64_RBP);
            x64_mov_ri32(&b, X64_ARG1, n->imm);
            emit_call_helper(&b, VRD_H_FIFO_POP);
            x64_cmp_mem32_imm0(&b, X64_RBP, off_cpu(offsetof(vrd_cpu, exit_reason)));
            size_t je_ok = x64_jcc_rel32(&b, X64_CC_E, 0);
            if (n->aux) {
                x64_sub_mem32_imm(&b, X64_RBP, off_cpu(offsetof(vrd_cpu, cycles_left)), (int32_t)n->aux);
                x64_add_mem64_imm(&b, X64_RBP, off_cpu(offsetof(vrd_cpu, cycles)), (int32_t)n->aux);
                x64_add_mem64_imm(&b, X64_RBP, off_cpu(offsetof(vrd_cpu, retired)), (int32_t)n->aux);
            }
            x64_store32_imm(&b, X64_RBP, off_cpu(offsetof(vrd_cpu, pc)), n->imm2);
            x64_jmp_abs_ptr(&b, jit->epilogue_code);
            x64_patch_rel32(&b, je_ok, b.pos);
            int hd = x64_ra_write(&ra, &b, n->dst, VRD_REG_NONE, VRD_REG_NONE);
            x64_mov_rr32(&b, hd, X64_RAX);
            break;
        }
        case VRD_IR_FIFO_PUSH: {
            int h1 = x64_ra_read(&ra, &b, n->src1, VRD_REG_NONE);
            x64_mov_rr32(&b, X64_RAX, h1);
            x64_ra_prepare_call(&ra, &b, true);
            x64_mov_rr32(&b, X64_ARG1, X64_RAX);
            x64_mov_rr64(&b, X64_ARG0, X64_RBP);
            emit_call_helper(&b, VRD_H_FIFO_PUSH);
            x64_test_rr32(&b, X64_RAX, X64_RAX);
            size_t je_ok = x64_jcc_rel32(&b, X64_CC_E, 0);
            if (n->aux) {
                x64_sub_mem32_imm(&b, X64_RBP, off_cpu(offsetof(vrd_cpu, cycles_left)), (int32_t)n->aux);
                x64_add_mem64_imm(&b, X64_RBP, off_cpu(offsetof(vrd_cpu, cycles)), (int32_t)n->aux);
                x64_add_mem64_imm(&b, X64_RBP, off_cpu(offsetof(vrd_cpu, retired)), (int32_t)n->aux);
            }
            x64_store32_imm(&b, X64_RBP, off_cpu(offsetof(vrd_cpu, pc)), n->imm2);
            x64_jmp_abs_ptr(&b, jit->epilogue_code);
            x64_patch_rel32(&b, je_ok, b.pos);
            break;
        }
        case VRD_IR_FIFO_CHECK: {
            x64_ra_prepare_call(&ra, &b, true);
            x64_mov_rr64(&b, X64_ARG0, X64_RBP);
            x64_mov_ri32(&b, X64_ARG1, n->imm);
            emit_call_helper(&b, VRD_H_FIFO_CHECK);
            x64_test_rr32(&b, X64_RAX, X64_RAX);
            size_t je_ok = x64_jcc_rel32(&b, X64_CC_E, 0);
            if (n->aux) {
                x64_sub_mem32_imm(&b, X64_RBP, off_cpu(offsetof(vrd_cpu, cycles_left)), (int32_t)n->aux);
                x64_add_mem64_imm(&b, X64_RBP, off_cpu(offsetof(vrd_cpu, cycles)), (int32_t)n->aux);
                x64_add_mem64_imm(&b, X64_RBP, off_cpu(offsetof(vrd_cpu, retired)), (int32_t)n->aux);
            }
            x64_store32_imm(&b, X64_RBP, off_cpu(offsetof(vrd_cpu, pc)), n->imm2);
            x64_jmp_abs_ptr(&b, jit->epilogue_code);
            x64_patch_rel32(&b, je_ok, b.pos);
            break;
        }
        case VRD_IR_SPR: {
            if (n->src1 != VRD_REG_NONE) {
                int hi = x64_ra_read(&ra, &b, n->src1, n->src2);
                x64_mov_rr32(&b, X64_RDX, hi);
            }
            if (n->src2 != VRD_REG_NONE) {
                int hv = x64_ra_read(&ra, &b, n->src2, n->src1);
                x64_mov_rr32(&b, X64_RAX, hv);
            }
            x64_ra_prepare_call(&ra, &b, false);
#ifdef _WIN32
            if (n->src2 != VRD_REG_NONE)
                x64_mov_rr32(&b, X64_ARG2, X64_RAX);
            else
                x64_mov_ri32(&b, X64_ARG2, n->imm2);
            if (n->src1 == VRD_REG_NONE)
                x64_mov_ri32(&b, X64_ARG1, n->imm);
            x64_mov_rr64(&b, X64_ARG0, X64_RBP);
#else
            if (n->src1 != VRD_REG_NONE)
                x64_mov_rr32(&b, X64_ARG1, X64_RDX);
            else
                x64_mov_ri32(&b, X64_ARG1, n->imm);
            if (n->src2 != VRD_REG_NONE)
                x64_mov_rr32(&b, X64_ARG2, X64_RAX);
            else
                x64_mov_ri32(&b, X64_ARG2, n->imm2);
            x64_mov_rr64(&b, X64_ARG0, X64_RBP);
#endif
            emit_call_helper(&b, VRD_H_SPR);
            break;
        }
        case VRD_IR_GFX_CMD: {
            /* Flush all dirty GPRs + caller-saved temps, and invalidate cached guest GPRs
             * because STEP/DRAW/FILL/TRI write destination GPRs directly in cpu->gpr[].
             * Callee-saved IR temps (e.g. delay-slot branch condition T0) stay live! */
            x64_ra_prepare_call(&ra, &b, true);
            for (unsigned u = 0u; u < X64_CALLEE_SAVED_N; ++u) {
                uint16_t v = ra.slots[u].vreg;
                if (v >= 128u && v < 256u) {
                    ra.slots[u].vreg   = VRD_REG_NONE;
                    ra.slots[u].dirty  = false;
                    ra.slots[u].pinned = false;
                }
            }
            x64_mov_rr64(&b, X64_ARG0, X64_RBP);
            x64_mov_ri32(&b, X64_ARG1, n->imm);
            x64_mov_ri32(&b, X64_ARG2, n->imm2);
            emit_call_helper(&b, VRD_H_GFX_CMD);
            x64_test_rr32(&b, X64_RAX, X64_RAX);
            size_t jz_ok = x64_jcc_rel32(&b, X64_CC_E, 0);
            if (n->aux) {
                x64_sub_mem32_imm(&b, X64_RBP, off_cpu(offsetof(vrd_cpu, cycles_left)), (int32_t)n->aux);
                x64_add_mem64_imm(&b, X64_RBP, off_cpu(offsetof(vrd_cpu, cycles)), (int32_t)n->aux);
                x64_add_mem64_imm(&b, X64_RBP, off_cpu(offsetof(vrd_cpu, retired)), (int32_t)n->aux);
            }
            x64_jmp_abs_ptr(&b, jit->epilogue_code);
            x64_patch_rel32(&b, jz_ok, b.pos);
            break;
        }
        case VRD_IR_GRAPHICS_EXIT: {
            x64_ra_flush_gprs(&ra, &b, false);
            x64_ra_prepare_call(&ra, &b, true);
            x64_mov_rr64(&b, X64_ARG0, X64_RBP);
            x64_mov_ri32(&b, X64_ARG1, n->imm);
            x64_mov_ri32(&b, X64_ARG2, n->imm2);
            emit_call_helper(&b, VRD_H_GRAPHICS_EXIT);
            emit_account_block(&b, ir);
            x64_jmp_abs_ptr(&b, jit->epilogue_code);
            break;
        }
        case VRD_IR_HALT: {
            x64_ra_flush_gprs(&ra, &b, false);
            emit_account_block(&b, ir);
            x64_store32_imm(&b, X64_RBP, off_cpu(offsetof(vrd_cpu, pc)), n->imm);
            x64_store32_imm(&b, X64_RBP, off_cpu(offsetof(vrd_cpu, exit_reason)), VRD_EXIT_HALT);
            x64_store8_imm(&b, X64_RBP, off_cpu(offsetof(vrd_cpu, halted)), 1u);
            x64_jmp_abs_ptr(&b, jit->epilogue_code);
            break;
        }
        default:
            break;
        }
    }

    /* ---- 4. Block Terminator & Direct Chaining Sites ---- */
    if (ir->term == VRD_TERM_FALLTHROUGH) {
        x64_ra_flush_gprs(&ra, &b, false);
        emit_account_block(&b, ir);
        blk->exits[0].target_pc  = ir->fallthrough_pc;
        blk->exits[0].valid      = true;
        blk->exits[0].patch_addr = x64_cur(&b);
        size_t jmp_ex0 = x64_jmp_rel32(&b, 0);
        blk->exits[0].stub_addr  = x64_cur(&b);
        x64_patch_rel32(&b, jmp_ex0, b.pos);
        x64_store32_imm(&b, X64_RBP, off_cpu(offsetof(vrd_cpu, pc)), ir->fallthrough_pc);
        x64_store32_imm(&b, X64_RBP, off_cpu(offsetof(vrd_cpu, exit_reason)), VRD_EXIT_DISPATCH);
        x64_store32_imm(&b, X64_RBP, off_cpu(offsetof(vrd_cpu, last_exit_tag)),
                        0x80000000u | (blk->id << 2u) | 0u);
        x64_jmp_abs_ptr(&b, jit->epilogue_code);
    } else if (ir->term == VRD_TERM_JUMP_DIRECT) {
        if (zero_spill_loop && ir->target_pc == ir->start_pc) {
            x64_sub_mem32_imm(&b, X64_RBP, off_cpu(offsetof(vrd_cpu, cycles_left)), (int32_t)ir->guest_cycles);
            x64_jmp_rel32(&b, (int32_t)((intptr_t)loop_head_pos - (intptr_t)(b.pos + 5u)));
        } else {
            emit_account_block(&b, ir);
            x64_add_mem64_imm(&b, X64_RBP, off_cpu(offsetof(vrd_cpu, branches)), 1);
            x64_ra_flush_gprs(&ra, &b, false);
            blk->exits[0].target_pc  = ir->target_pc;
            blk->exits[0].valid      = true;
            blk->exits[0].patch_addr = x64_cur(&b);
            size_t jmp_ex0 = x64_jmp_rel32(&b, 0);
            blk->exits[0].stub_addr  = x64_cur(&b);
            x64_patch_rel32(&b, jmp_ex0, b.pos);
            x64_store32_imm(&b, X64_RBP, off_cpu(offsetof(vrd_cpu, pc)), ir->target_pc);
            x64_store32_imm(&b, X64_RBP, off_cpu(offsetof(vrd_cpu, exit_reason)), VRD_EXIT_DISPATCH);
            x64_store32_imm(&b, X64_RBP, off_cpu(offsetof(vrd_cpu, last_exit_tag)),
                            0x80000000u | (blk->id << 2u) | 0u);
            x64_jmp_abs_ptr(&b, jit->epilogue_code);
        }
    } else if (ir->term == VRD_TERM_BRANCH_COND) {
        /* Read captured condition BEFORE flushing (flush may clobber non-GPR temps? No, flush_gprs keeps temps) */
        int hc = x64_ra_read(&ra, &b, ir->cond_reg, VRD_REG_NONE);
        x64_mov_rr32(&b, X64_RAX, hc);

        if (zero_spill_loop && ir->target_pc == ir->start_pc) {
            /* Zero-spill tight self-loop! Only 1 down-counter sub + jcc back to loop_head! */
            x64_sub_mem32_imm(&b, X64_RBP, off_cpu(offsetof(vrd_cpu, cycles_left)), (int32_t)ir->guest_cycles);
            x64_test_rr32(&b, X64_RAX, X64_RAX);
            size_t jcc_loop = x64_jcc_rel32(&b, branch_op_to_cc(ir->branch_op), 0);
            x64_patch_rel32(&b, jcc_loop, loop_head_pos);

            /* Fallthrough exits loop -> settle stats & flush all modified loop GPRs */
            emit_settle_loop_stats(&b);
            emit_flush_pinned_written(&b, &ra, ir);
            blk->exits[1].target_pc  = ir->fallthrough_pc;
            blk->exits[1].valid      = true;
            blk->exits[1].patch_addr = x64_cur(&b);
            size_t jmp_ex1 = x64_jmp_rel32(&b, 0);
            blk->exits[1].stub_addr  = x64_cur(&b);
            x64_patch_rel32(&b, jmp_ex1, b.pos);
            x64_store32_imm(&b, X64_RBP, off_cpu(offsetof(vrd_cpu, pc)), ir->fallthrough_pc);
            x64_store32_imm(&b, X64_RBP, off_cpu(offsetof(vrd_cpu, exit_reason)), VRD_EXIT_DISPATCH);
            x64_store32_imm(&b, X64_RBP, off_cpu(offsetof(vrd_cpu, last_exit_tag)),
                            0x80000000u | (blk->id << 2u) | 1u);
            x64_jmp_abs_ptr(&b, jit->epilogue_code);
        } else {
            emit_account_block(&b, ir);
            x64_add_mem64_imm(&b, X64_RBP, off_cpu(offsetof(vrd_cpu, branches)), 1);
            x64_ra_flush_gprs(&ra, &b, false);
            x64_test_rr32(&b, X64_RAX, X64_RAX);
            size_t jcc_taken = x64_jcc_rel32(&b, branch_op_to_cc(ir->branch_op), 0);

            /* Exit 1: fallthrough (patchable JMP rel32) */
            blk->exits[1].target_pc  = ir->fallthrough_pc;
            blk->exits[1].valid      = true;
            blk->exits[1].patch_addr = x64_cur(&b);
            size_t jmp_ex1 = x64_jmp_rel32(&b, 0);

            /* Exit 0: taken (patchable JMP rel32) */
            x64_patch_rel32(&b, jcc_taken, b.pos);
            blk->exits[0].target_pc  = ir->target_pc;
            blk->exits[0].valid      = true;
            blk->exits[0].patch_addr = x64_cur(&b);
            size_t jmp_ex0 = x64_jmp_rel32(&b, 0);

            /* Unchained stub 1 (fallthrough) */
            blk->exits[1].stub_addr = x64_cur(&b);
            x64_patch_rel32(&b, jmp_ex1, b.pos);
            x64_store32_imm(&b, X64_RBP, off_cpu(offsetof(vrd_cpu, pc)), ir->fallthrough_pc);
            x64_store32_imm(&b, X64_RBP, off_cpu(offsetof(vrd_cpu, exit_reason)), VRD_EXIT_DISPATCH);
            x64_store32_imm(&b, X64_RBP, off_cpu(offsetof(vrd_cpu, last_exit_tag)),
                            0x80000000u | (blk->id << 2u) | 1u);
            x64_jmp_abs_ptr(&b, jit->epilogue_code);

            /* Unchained stub 0 (taken) */
            blk->exits[0].stub_addr = x64_cur(&b);
            x64_patch_rel32(&b, jmp_ex0, b.pos);
            x64_store32_imm(&b, X64_RBP, off_cpu(offsetof(vrd_cpu, pc)), ir->target_pc);
            x64_store32_imm(&b, X64_RBP, off_cpu(offsetof(vrd_cpu, exit_reason)), VRD_EXIT_DISPATCH);
            x64_store32_imm(&b, X64_RBP, off_cpu(offsetof(vrd_cpu, last_exit_tag)),
                            0x80000000u | (blk->id << 2u) | 0u);
            x64_jmp_abs_ptr(&b, jit->epilogue_code);
        }
    } else if (ir->term == VRD_TERM_JUMP_INDIRECT) {
        int ht = x64_ra_read(&ra, &b, ir->cond_reg, VRD_REG_NONE);
        x64_mov_rr32(&b, X64_RAX, ht);
        x64_ra_flush_gprs(&ra, &b, false);
        emit_account_block(&b, ir);
        x64_add_mem64_imm(&b, X64_RBP, off_cpu(offsetof(vrd_cpu, branches)), 1);
        x64_store32(&b, X64_RBP, off_cpu(offsetof(vrd_cpu, pc)), X64_RAX);
        x64_store32_imm(&b, X64_RBP, off_cpu(offsetof(vrd_cpu, exit_reason)), VRD_EXIT_DISPATCH);
        x64_jmp_abs_ptr(&b, jit->epilogue_code);
    }

    /* ---- 5. Budget-Exhausted Cold Exit ---- */
    x64_patch_rel32(&b, jle_budget, b.pos);
    if (zero_spill_loop) {
        emit_settle_loop_stats(&b);
        emit_flush_pinned_written(&b, &ra, ir);
    }
    x64_store32_imm(&b, X64_RBP, off_cpu(offsetof(vrd_cpu, pc)), ir->start_pc);
    x64_store32_imm(&b, X64_RBP, off_cpu(offsetof(vrd_cpu, exit_reason)), VRD_EXIT_BUDGET);
    x64_jmp_abs_ptr(&b, jit->epilogue_code);

    if (b.overflow)
        return false;
    jit->code_used = b.pos;
    return true;
}
