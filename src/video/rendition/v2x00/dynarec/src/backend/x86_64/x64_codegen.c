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
#if defined(__x86_64__) || defined(_M_X64)
#include <stdatomic.h>
#if defined(_MSC_VER)
#include <intrin.h>
#elif defined(__GNUC__) || defined(__clang__)
#include <cpuid.h>
#endif
#endif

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

static bool host_has_movbe(void) {
#if defined(__x86_64__) || defined(_M_X64)
    static atomic_uint cached;
    const unsigned known = atomic_load_explicit(&cached, memory_order_relaxed);
    if (known)
        return known == 2u;
    bool supported = false;
#if defined(_MSC_VER)
    int regs[4];
    __cpuid(regs, 1);
    supported = (regs[2] & (1 << 22)) != 0;
#elif defined(__GNUC__) || defined(__clang__)
    unsigned eax, ebx, ecx, edx;
    supported = __get_cpuid(1u, &eax, &ebx, &ecx, &edx) && (ecx & (1u << 22u));
#endif
    atomic_store_explicit(&cached, supported ? 2u : 1u, memory_order_relaxed);
    return supported;
#else
    return false;
#endif
}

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

static void emit_progress(x64_buf *b, const vrd_ir_block *ir, unsigned cycles, unsigned insns) {
    x64_sub_mem32_imm(b, X64_RBP, off_cpu(offsetof(vrd_cpu, cycles_left)), (int32_t)cycles);
    x64_add_mem64_imm(b, X64_RBP, off_cpu(offsetof(vrd_cpu, cycles)), (int32_t)cycles);
    x64_add_mem64_imm(b, X64_RBP, off_cpu(offsetof(vrd_cpu, retired)), (int32_t)insns);
    if (ir->timed_loads && insns)
        x64_store32_imm(b, X64_RBP, off_cpu(offsetof(vrd_cpu, pending_load)), ir->load_at[insns]);
}

static void emit_account(x64_buf *b, const vrd_ir_block *ir, unsigned cycles, unsigned insns) {
    emit_progress(b, ir, cycles, insns);
    x64_add_mem64_imm(b, X64_RBP, off_cpu(offsetof(vrd_cpu, block_execs)), 1);
}

static void emit_account_block(x64_buf *b, const vrd_ir_block *ir) {
    emit_account(b, ir, ir->guest_cycles, ir->guest_insns);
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

/* Keep reads that can call out to replenish FIFO data out of pinned loops. */
static bool inline_special_read(uint32_t reg) {
    return reg == 34u || reg == 35u || reg == 36u || reg == 38u || reg == 39u ||
           reg == 46u || reg == 47u;
}

static void emit_special_read(x64_buf *b, uint32_t reg, int dst, int budget_reg) {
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
    case 39u:
        x64_load32(b, dst, X64_RBP, off_cpu(offsetof(vrd_cpu, timer_base)));
        x64_load32(b, X64_RAX, X64_RBP, off_cpu(offsetof(vrd_cpu, cycles)));
        x64_load32(b, X64_RDX, X64_RBP, off_cpu(offsetof(vrd_cpu, timer_epoch_cycle)));
        x64_sub_rr32(b, X64_RAX, X64_RDX);
        if (budget_reg >= 0) {
            /* Include earlier iterations whose cycles are still in the budget register. */
            x64_load32(b, X64_RDX, X64_RBP, off_cpu(offsetof(vrd_cpu, cycles_left)));
            x64_sub_rr32(b, X64_RDX, budget_reg);
            x64_add_rr32(b, X64_RAX, X64_RDX);
        }
        x64_add_rr32(b, dst, X64_RAX);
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

static bool block_can_pin_loop(const vrd_ir_block *ir, bool *has_vram) {
    for (uint32_t i = 0u; i < ir->op_count; ++i) {
        const vrd_ir_node *n = &ir->ops[i];
        if (n->dead)
            continue;
        switch (n->op) {
        case VRD_IR_READ_SPEC:
            if (inline_special_read(n->imm))
                break;
            return false;
        case VRD_IR_LOAD:
        case VRD_IR_STORE:
            if (ir->timed_loads)
                return false;
            *has_vram = true;
            break;
        case VRD_IR_SMC_CHECK:
            if (ir->timed_loads)
                return false;
            break;
        case VRD_IR_FIFO_POP:
            if (ir->timed_loads)
                return false;
            break;
        case VRD_IR_FIFO_CHECK:
            if (ir->timed_loads || !n->imm || (n->imm >> 16u) != 0u)
                return false;
            break;
        case VRD_IR_STORE_YUV:
        case VRD_IR_PREFETCH_TIMED:
        case VRD_IR_SORT:
        case VRD_IR_WRITE_SPEC:
        case VRD_IR_FIFO_PUSH:
        case VRD_IR_SPR:
        case VRD_IR_GFX_CMD:
        case VRD_IR_GRAPHICS_EXIT:
        case VRD_IR_HALT:
            return false;
        default:
            break;
        }
    }
    return true;
}

static unsigned count_distinct_gprs(const vrd_ir_block *ir) {
    unsigned n = 0u;
    for (unsigned r = 128u; r < 256u; ++r)
        if (ir->gpr_reads[r] || ir->gpr_writes[r])
            ++n;
    return n;
}

static const vrd_ir_node *tail_branch_capture(const vrd_ir_block *ir,
                                             bool *reuses_zero_flag) {
    if (ir->term != VRD_TERM_BRANCH_COND || !x64_temp_bit(ir->cond_reg))
        return NULL;
    const vrd_ir_node *capture = NULL;
    for (uint32_t i = ir->op_count; i > 0u; ) {
        const vrd_ir_node *n = &ir->ops[--i];
        if (n->dead || n->op == VRD_IR_NOP)
            continue;
        if (!capture) {
            /* A live delay-slot operation still needs the captured value. */
            if (n->op != VRD_IR_MOV || n->dst != ir->cond_reg || n->src1 >= 256u)
                return NULL;
            capture = n;
            continue;
        }
        /* Signed branches require TEST to clear OF after a wrapped result. */
        *reuses_zero_flag = (ir->branch_op == 0x60u || ir->branch_op == 0x61u) &&
                            (n->op == VRD_IR_ADDI || n->op == VRD_IR_SUBI) &&
                            n->imm != 0u && n->dst == capture->src1 && n->src1 == n->dst;
        break;
    }
    return capture;
}

static unsigned temp_liveness(const vrd_ir_block *ir, const vrd_ir_node *capture,
                              uint32_t *live_after) {
    uint32_t live = capture ? 0u : x64_temp_bit(ir->cond_reg);
    unsigned peak = 0u;
    for (uint32_t i = ir->op_count; i > 0u; ) {
        const vrd_ir_node *n = &ir->ops[--i];
        live_after[i] = live;
        if (n->dead || n->op == VRD_IR_NOP || n == capture)
            continue;
        uint32_t reads = x64_temp_bit(n->src1) | x64_temp_bit(n->src2);
        uint32_t writes = x64_temp_bit(n->dst);
        if (n->op == VRD_IR_SORT) {
            reads |= writes;
            writes = 0u;
        }
        unsigned needed = 0u;
        /* Lowering can allocate the output while both inputs are still live. */
        for (uint32_t used = live | reads | writes; used; used &= used - 1u)
            ++needed;
        if (needed > peak)
            peak = needed;
        live = (live & ~writes) | reads;
    }
    return peak;
}

/* Put the signed mantissa in bits 30..7. A single arithmetic right shift
 * then implements floor throughout the normal result range, including when
 * the original 24-bit mantissa would have required a left shift. */
static void emit_f2i(x64_buf *b, int dst, int bits, int scale_reg, uint32_t scale) {
    x64_mov_rr32(b, X64_RCX, bits);
    x64_shr_ri32(b, X64_RCX, 23u);
    x64_and_ri32(b, X64_RCX, 255u);
    if (scale_reg >= 0) {
        x64_mov_rr32(b, X64_RDX, scale_reg);
        x64_and_ri32(b, X64_RDX, 31u);
        x64_add_rr32(b, X64_RCX, X64_RDX);
    }
    x64_neg32(b, X64_RCX);
    x64_add_ri32(b, X64_RCX, 157u - (scale & 31u));
    x64_cmp_ri32(b, X64_RCX, 30u);
    const size_t exceptional = x64_jcc_rel32(b, X64_CC_A, 0);

    x64_mov_rr32(b, X64_RAX, bits);
    x64_or_ri32(b, X64_RAX, 0x800000u);
    x64_shl_ri32(b, X64_RAX, 8u);
    x64_shr_ri32(b, X64_RAX, 1u);
    x64_mov_rr32(b, X64_RDX, bits);
    x64_sar_ri32(b, X64_RDX, 31u);
    x64_xor_rr32(b, X64_RAX, X64_RDX);
    x64_sub_rr32(b, X64_RAX, X64_RDX);
    x64_sar_cl32(b, X64_RAX);
    const size_t normal_done = x64_jmp_rel32(b, 0);

    x64_patch_rel32(b, exceptional, b->pos);
    x64_test_rr32(b, X64_RCX, X64_RCX);
    const size_t tiny = x64_jcc_rel32(b, X64_CC_NS, 0);
    x64_mov_rr32(b, X64_RAX, bits);
    x64_shr_ri32(b, X64_RAX, 31u);
    x64_add_ri32(b, X64_RAX, 0x7fffffffu);
    const size_t saturated = x64_jmp_rel32(b, 0);
    x64_patch_rel32(b, tiny, b->pos);
    x64_mov_rr32(b, X64_RAX, bits);
    x64_and_ri32(b, X64_RAX, 0x7fffffffu);
    const size_t zero = x64_jcc_rel32(b, X64_CC_E, 0);
    x64_mov_rr32(b, X64_RAX, bits);
    x64_sar_ri32(b, X64_RAX, 31u);
    x64_patch_rel32(b, zero, b->pos);
    x64_patch_rel32(b, saturated, b->pos);
    x64_patch_rel32(b, normal_done, b->pos);
    x64_mov_rr32(b, dst, X64_RAX);
}

/* Normalize the input exactly as the seed ROM lookup does. Scale and the
 * unshifted seed remain visible even when the requested shift yields zero. */
static void emit_seedsr(x64_buf *b, int dst, int value, int shift_reg, uint32_t shift,
                        const vrd_ir_block *ir) {
    x64_bsr32(b, X64_RDX, value);
    const size_t zero_input = x64_jcc_rel32(b, X64_CC_E, 0);
    x64_add_ri32(b, X64_RDX, 1u); /* width */
    x64_mov_ri32(b, X64_RCX, 32u);
    x64_sub_rr32(b, X64_RCX, X64_RDX);
    x64_mov_rr32(b, X64_RAX, value);
    x64_shl_cl32(b, X64_RAX);
    x64_shr_ri32(b, X64_RAX, 19u); /* seed index */
    const size_t normalized = x64_jmp_rel32(b, 0);
    x64_patch_rel32(b, zero_input, b->pos);
    x64_mov_ri32(b, X64_RDX, 0u);
    x64_mov_ri32(b, X64_RAX, ir->zero_seed_index);
    x64_patch_rel32(b, normalized, b->pos);

    x64_store32(b, X64_RBP, off_cpu(offsetof(vrd_cpu, scale)), X64_RDX);
    x64_store32(b, X64_RBP, off_cpu(offsetof(vrd_cpu, seed_index)), X64_RAX);
    x64_load64(b, X64_RCX, X64_RBP, off_cpu(offsetof(vrd_cpu, seed_rom)));
    x64_alu_ri(b, true, 7, X64_RCX, 0); /* cmp seed_rom, 0 */
    const size_t missing = x64_jcc_rel32(b, X64_CC_E, 0);
    x64_shl_ri32(b, X64_RAX, 2u);
    x64_load32_idx(b, X64_RAX, X64_RCX, X64_RAX);
    const size_t loaded = x64_jmp_rel32(b, 0);
    x64_patch_rel32(b, missing, b->pos);
    x64_mov_ri32(b, X64_RAX, 0u);
    x64_patch_rel32(b, loaded, b->pos);
    x64_store32(b, X64_RBP, off_cpu(offsetof(vrd_cpu, seed)), X64_RAX);

    x64_mov_rr32(b, X64_RCX, X64_RDX);
    size_t overflow = 0;
    size_t unsigned_overflow = 0;
    if (shift_reg >= 0) {
        if (ir->unsigned_seed_shift) {
            x64_cmp_ri32(b, shift_reg, 63u);
            unsigned_overflow = x64_jcc_rel32(b, X64_CC_A, 0);
        }
        x64_sub_rr32(b, X64_RCX, shift_reg);
        overflow = x64_jcc_rel32(b, X64_CC_O, 0);
    } else {
        x64_sub_ri32(b, X64_RCX, shift);
    }
    x64_test_rr32(b, X64_RCX, X64_RCX);
    const size_t left = x64_jcc_rel32(b, X64_CC_S, 0);
    x64_cmp_ri32(b, X64_RCX, 32u);
    const size_t too_far_right = x64_jcc_rel32(b, X64_CC_AE, 0);
    x64_shr_cl32(b, X64_RAX);
    const size_t right_done = x64_jmp_rel32(b, 0);

    x64_patch_rel32(b, left, b->pos);
    x64_neg32(b, X64_RCX);
    x64_cmp_ri32(b, X64_RCX, 32u);
    const size_t too_far_left = x64_jcc_rel32(b, X64_CC_AE, 0);
    x64_shl_cl32(b, X64_RAX);
    const size_t left_done = x64_jmp_rel32(b, 0);

    if (shift_reg >= 0)
        x64_patch_rel32(b, overflow, b->pos);
    if (unsigned_overflow)
        x64_patch_rel32(b, unsigned_overflow, b->pos);
    x64_patch_rel32(b, too_far_right, b->pos);
    x64_patch_rel32(b, too_far_left, b->pos);
    x64_mov_ri32(b, X64_RAX, 0u);
    x64_patch_rel32(b, right_done, b->pos);
    x64_patch_rel32(b, left_done, b->pos);
    x64_mov_rr32(b, dst, X64_RAX);
}

static void emit_flush_pinned_written(x64_buf *b, const x64_ra *ra, const vrd_ir_block *ir) {
    for (unsigned i = 0u; i < X64_POOL_SIZE; ++i) {
        uint16_t v = ra->slots[i].vreg;
        if (v >= 128u && v < 256u && ir->gpr_writes[v])
            x64_ra_store_vreg(b, x64_pool_regs[i], v);
    }
}

/* Account for completed iterations before leaving the loop or calling out. */
static void emit_settle_loop_stats(x64_buf *b, const vrd_ir_block *ir, int budget_reg,
                                   bool is_checkpoint) {
    const int32_t cycles_left_off = off_cpu(offsetof(vrd_cpu, cycles_left));
    x64_load32(b, X64_RAX, X64_RBP, cycles_left_off);
    x64_sub_rr32(b, X64_RAX, budget_reg);
    x64_store32(b, X64_RBP, cycles_left_off, budget_reg);
    x64_add_mem64_reg(b, X64_RBP, off_cpu(offsetof(vrd_cpu, cycles)), X64_RAX);
    if (ir->guest_cycles == ir->guest_insns)
        x64_add_mem64_reg(b, X64_RBP, off_cpu(offsetof(vrd_cpu, retired)), X64_RAX);
    uint8_t shift = 0u;
    uint32_t odd_cycles = ir->guest_cycles;
    for (; !(odd_cycles & 1u); odd_cycles >>= 1u)
        ++shift;
    if (shift)
        x64_shr_ri32(b, X64_RAX, shift);
    if (odd_cycles != 1u) {
        /* The delta is an exact multiple of guest_cycles. After removing
         * powers of two, recover the iteration count modulo 2^32. */
        uint32_t inverse = 1u;
        for (unsigned i = 0u; i < 5u; ++i)
            inverse *= 2u - odd_cycles * inverse;
        x64_imul_ri(b, false, X64_RAX, X64_RAX, (int32_t)inverse);
    }
    if (ir->timed_loads && ir->start_pc < VRD_LOCAL_MAX) {
        /* The first iteration's fetch was charged by the block entry.
         * Every subsequent iteration hit the same ready instruction line. */
        if (is_checkpoint) {
            x64_add_mem64_reg(b, X64_RBP, off_cpu(offsetof(vrd_cpu, extra_loop_fetch_hits)), X64_RAX);
        } else {
            x64_lea_disp32(b, X64_RDX, X64_RAX, -1);
            x64_add_mem64_reg(b, X64_RBP, off_cpu(offsetof(vrd_cpu, extra_loop_fetch_hits)), X64_RDX);
        }
    }
    x64_add_mem64_reg(b, X64_RBP, off_cpu(offsetof(vrd_cpu, branches)), X64_RAX);
    x64_add_mem64_reg(b, X64_RBP, off_cpu(offsetof(vrd_cpu, block_execs)), X64_RAX);
    if (ir->guest_cycles != ir->guest_insns) {
        x64_imul_ri(b, false, X64_RAX, X64_RAX, (int32_t)ir->guest_insns);
        x64_add_mem64_reg(b, X64_RBP, off_cpu(offsetof(vrd_cpu, retired)), X64_RAX);
    }
}

static void emit_leave_loop(x64_buf *b, const x64_ra *ra, const vrd_ir_block *ir, int budget_reg) {
    emit_settle_loop_stats(b, ir, budget_reg, false);
    if (ir->timed_loads)
        x64_store32_imm(b, X64_RBP, off_cpu(offsetof(vrd_cpu, pending_load)), 0u);
    emit_flush_pinned_written(b, ra, ir);
    if (budget_reg == X64_RBX)
        x64_load64(b, X64_RBX, X64_RBP, off_cpu(offsetof(vrd_cpu, vram)));
}

static void emit_loop_backedge(x64_buf *b, bool timed_fetch, size_t head) {
    if (timed_fetch) {
        const size_t exhausted = x64_jcc_rel32(b, X64_CC_LE, 0);
        x64_cmp_mem32_imm0(b, X64_RBP, off_cpu(offsetof(vrd_cpu, timed_loop_ready)));
        x64_patch_rel32(b, x64_jcc_rel32(b, X64_CC_NE, 0), head);
        x64_patch_rel32(b, exhausted, b->pos);
    } else {
        x64_patch_rel32(b, x64_jcc_rel32(b, X64_CC_G, 0), head);
    }
}

static void emit_memory_loop_checkpoint(x64_buf *b, const vrd_ir_block *ir, int budget_reg,
                                        bool has_value) {
    /* Memory helpers have at most four arguments, leaving these slots free. */
    x64_store32(b, X64_RSP, 32, X64_RDX);
    if (has_value)
        x64_store32(b, X64_RSP, 36, X64_RAX);
    emit_settle_loop_stats(b, ir, budget_reg, true);
    x64_load32(b, X64_RDX, X64_RSP, 32);
    if (has_value)
        x64_load32(b, X64_RAX, X64_RSP, 36);
}

static bool ir_is_pure_poll_loop(const vrd_ir_block *ir) {
    if (ir->has_timer || ir->mutates_keys || !ir->guest_cycles)
        return false;
    uint64_t written[2] = {0u, 0u};
    uint64_t read_before_write[2] = {0u, 0u};
    uint8_t last_writer_is_load[128];
    memset(last_writer_is_load, 0, sizeof(last_writer_is_load));
    unsigned load_count = 0u;
    uint16_t load_dst = VRD_REG_NONE;
    uint16_t load_base = VRD_REG_NONE;

    for (uint32_t i = 0u; i < ir->op_count; ++i) {
        const vrd_ir_node *n = &ir->ops[i];
        if (n->dead || n->op == VRD_IR_NOP)
            continue;
        if (!((n->op >= VRD_IR_MOV && n->op <= VRD_IR_BSWAP) ||
              n->op == VRD_IR_F2I || n->op == VRD_IR_F2II || n->op == VRD_IR_LOAD))
            return false;
        const uint16_t srcs[2] = {n->src1, n->src2};
        for (unsigned s = 0u; s < 2u; ++s) {
            if (srcs[s] >= 128u && srcs[s] < 256u) {
                const unsigned idx = srcs[s] - 128u;
                if (!(written[idx >> 6u] & (UINT64_C(1) << (idx & 63u))))
                    read_before_write[idx >> 6u] |= UINT64_C(1) << (idx & 63u);
            }
        }
        if (n->op == VRD_IR_LOAD) {
            if (++load_count > 1u || n->dst < 128u || n->dst >= 256u)
                return false;
            load_dst = n->dst;
            load_base = n->src1;
        }
        if (n->dst >= 128u && n->dst < 256u) {
            const unsigned idx = n->dst - 128u;
            written[idx >> 6u] |= UINT64_C(1) << (idx & 63u);
            last_writer_is_load[idx] = (n->op == VRD_IR_LOAD) ? 1u : 0u;
        }
    }
    if (load_count != 1u)
        return false;
    if (load_base >= 128u && load_base < 256u) {
        const unsigned idx = load_base - 128u;
        if (written[idx >> 6u] & (UINT64_C(1) << (idx & 63u)))
            return false;
    }
    if (ir->term == VRD_TERM_BRANCH_COND && ir->cond_reg >= 128u && ir->cond_reg < 256u) {
        const unsigned idx = ir->cond_reg - 128u;
        if (!(written[idx >> 6u] & (UINT64_C(1) << (idx & 63u))))
            read_before_write[idx >> 6u] |= UINT64_C(1) << (idx & 63u);
    }
    for (unsigned g = 0u; g < 128u; ++g) {
        const uint64_t bit = UINT64_C(1) << (g & 63u);
        if ((written[g >> 6u] & bit) && (read_before_write[g >> 6u] & bit)) {
            if (g + 128u != load_dst || !last_writer_is_load[g])
                return false;
        }
    }
    return true;
}

static void gfx_cmd_written_range(uint32_t raw_ir, uint16_t *lo, uint16_t *hi) {
    const uint8_t op = (uint8_t)(raw_ir >> 24u);
    const uint8_t d  = (uint8_t)(raw_ir >> 16u);
    if (d < 64u) {
        *lo = 256u;
        *hi = 0u;
        return;
    }
    if (d < 128u) {
        *lo = 128u;
        *hi = 255u;
        return;
    }
    if ((op >= 0xd0u && op <= 0xd7u) || (op >= 0xe7u && op <= 0xefu)) {
        *lo = d;
        *hi = d;
        return;
    }
    if ((op >= 0xd8u && op <= 0xdfu) || op == 0xfeu) {
        *lo = d;
        *hi = (uint16_t)(d + 1u);
        return;
    }
    if ((op >= 0xe0u && op <= 0xe5u) || (op >= 0xf0u && op <= 0xfdu)) {
        unsigned pairs = 0u;
        if (op == 0xf0u || op == 0xf1u) pairs = 1u;
        else if (op == 0xf2u || op == 0xf3u) pairs = 2u;
        else if (op == 0xf8u || op == 0xf9u) pairs = 3u;
        else if (op == 0xfau || op == 0xfbu) pairs = 4u;
        else if (op == 0xfcu || op == 0xfdu) pairs = 5u;
        const unsigned count = pairs ? 2u * pairs : 2u;
        const unsigned align = count <= 2u ? 2u : count <= 4u ? 4u : count <= 8u ? 8u : 16u;
        const unsigned base  = d & ~(align - 1u);
        *lo = (uint16_t)base;
        *hi = (uint16_t)(base + count - 1u);
        return;
    }
    *lo = 128u;
    *hi = 255u;
}

typedef struct x64_slow_load {
    x64_ra registers;
    size_t outside_vram;
    size_t line_miss;
    size_t resume;
    unsigned width;
} x64_slow_load;

static void emit_slow_load(x64_buf *b, const vrd_ir_block *ir, const x64_slow_load *load,
                           bool zero_spill_loop, int budget_reg) {
    x64_patch_rel32(b, load->outside_vram, b->pos);
    if (load->line_miss)
        x64_patch_rel32(b, load->line_miss, b->pos);
    x64_ra cold = load->registers;
    x64_ra_prepare_call(&cold, b, false);
    if (zero_spill_loop)
        emit_memory_loop_checkpoint(b, ir, budget_reg, false);
    /* ARG0=RBP, ARG1=RDX (address), ARG2=width. */
    x64_mov_rr32(b, X64_ARG1, X64_RDX);
    x64_mov_rr64(b, X64_ARG0, X64_RBP);
    x64_mov_ri32(b, X64_ARG2, load->width);
    emit_call_helper(b, VRD_H_READ_MEM_SLOW);
    if (zero_spill_loop)
        x64_load32(b, budget_reg, X64_RBP, off_cpu(offsetof(vrd_cpu, cycles_left)));
    x64_ra_restore_call(&load->registers, b);
    x64_patch_rel32(b, x64_jmp_rel32(b, 0), load->resume);
}

typedef struct x64_slow_fifo {
    x64_ra registers;
    const vrd_ir_node *node;
    size_t branch;
    size_t resume;
} x64_slow_fifo;

static void emit_slow_fifo(x64_buf *b, const vrd_jit *jit, const vrd_ir_block *ir,
                           const x64_slow_fifo *fifo, bool zero_spill_loop, int budget_reg) {
    const vrd_ir_node *n = fifo->node;
    x64_patch_rel32(b, fifo->branch, b->pos);
    x64_ra cold = fifo->registers;
    x64_ra_prepare_call(&cold, b, true);
    if (zero_spill_loop)
        emit_memory_loop_checkpoint(b, ir, budget_reg, false);
    x64_mov_rr64(b, X64_ARG0, X64_RBP);
    x64_mov_ri32(b, X64_ARG1, n->imm);
    if (n->op == VRD_IR_FIFO_POP) {
        emit_call_helper(b, VRD_H_FIFO_POP);
        x64_cmp_mem32_imm0(b, X64_RBP, off_cpu(offsetof(vrd_cpu, exit_reason)));
    } else {
        emit_call_helper(b, VRD_H_FIFO_CHECK);
        x64_test_rr32(b, X64_RAX, X64_RAX);
    }
    size_t je_ok = x64_jcc_rel32(b, X64_CC_E, 0);
    if (n->aux)
        emit_progress(b, ir, ir->cycles_at[n->aux], n->aux);
    x64_store32_imm(b, X64_RBP, off_cpu(offsetof(vrd_cpu, pc)), n->imm2);
    x64_jmp_abs_ptr(b, jit->epilogue_code);
    x64_patch_rel32(b, je_ok, b->pos);
    if (zero_spill_loop)
        x64_load32(b, budget_reg, X64_RBP, off_cpu(offsetof(vrd_cpu, cycles_left)));
    x64_ra_restore_call(&fifo->registers, b);
    x64_patch_rel32(b, x64_jmp_rel32(b, 0), fifo->resume);
}

bool vrd_x64_compile_block(vrd_jit *jit, const vrd_ir_block *ir, vrd_block *blk) {
    x64_buf b = {jit->code_buf, jit->code_used, jit->code_cap, false};
    x64_ra  ra;
    x64_ra_init(&ra);
    const bool movbe = host_has_movbe();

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
    bool reuses_zero_flag = false;
    const vrd_ir_node *capture = tail_branch_capture(ir, &reuses_zero_flag);
    const uint16_t cond_reg = capture ? capture->src1 : ir->cond_reg;
    uint32_t live_after[VRD_MAX_IR_OPS];
    const unsigned peak_temps = temp_liveness(ir, capture, live_after);
    bool has_vram = false;
    const bool timed_fetch = ir->timed_loads && ir->start_pc < VRD_LOCAL_MAX;
    const unsigned i_line_bytes = 1u << ir->timed_i_line_shift;
    const bool zero_spill_loop = ir->has_self_loop &&
                                 ir->guest_cycles != 0u &&
                                 (!timed_fetch ||
                                  ir->guest_insns * 4u <= i_line_bytes - (ir->start_pc & (i_line_bytes - 1u))) &&
                                 block_can_pin_loop(ir, &has_vram) &&
                                 count_distinct_gprs(ir) + peak_temps <=
                                     X64_POOL_SIZE - (has_vram ? 1u : 0u);
    blk->timed_fetch_loop = zero_spill_loop && timed_fetch;
    blk->pure_poll_loop = zero_spill_loop && (!ir->timed_loads || blk->timed_fetch_loop) &&
                          ir_is_pure_poll_loop(ir);
    const int budget_reg = has_vram ? X64_R15 : X64_RBX;

    /* Chained entry can arrive with an exhausted budget. */
    x64_cmp_mem32_imm0(&b, X64_RBP, off_cpu(offsetof(vrd_cpu, cycles_left)));
    size_t jle_budget = x64_jcc_rel32(&b, X64_CC_LE, 0);

    size_t jz_timing_budget = 0u;
    size_t slow_timed_jumps[4u + 3u * VRD_INLINE_ICACHE_LINES];
    unsigned slow_timed_jump_count = 0u;
    size_t after_timed_entry_pos = 0u;
    if (ir->timed_loads) {
        if (ir->timed_i_line_count) {
            /* Account for the block only after every fetch line is ready.
             * A miss or pending fill leaves all reservations to the scheduler. */
            x64_test_mem32_imm(&b, X64_RBP, off_cpu(offsetof(vrd_cpu, flag)), 8u);
            slow_timed_jumps[slow_timed_jump_count++] = x64_jcc_rel32(&b, X64_CC_NE, 0);
            x64_cmp_mem32_imm(&b, X64_RBP, off_cpu(offsetof(vrd_cpu, prefetched_pc)), -1);
            slow_timed_jumps[slow_timed_jump_count++] = x64_jcc_rel32(&b, X64_CC_NE, 0);
            if (ir->entry_reads[0] || ir->entry_reads[1]) {
                x64_cmp_mem32_imm0(&b, X64_RBP, off_cpu(offsetof(vrd_cpu, pending_load)));
                slow_timed_jumps[slow_timed_jump_count++] = x64_jcc_rel32(&b, X64_CC_NE, 0);
            }
            x64_load64(&b, X64_RAX, X64_RBP, off_cpu(offsetof(vrd_cpu, icache_lines)));
            x64_test_rr64(&b, X64_RAX, X64_RAX);
            slow_timed_jumps[slow_timed_jump_count++] = x64_jcc_rel32(&b, X64_CC_E, 0);
            x64_load64(&b, X64_RDX, X64_RBP, off_cpu(offsetof(vrd_cpu, cycles)));
            for (unsigned line = 0u; line < ir->timed_i_line_count; ++line) {
                const uint32_t tag = ir->timed_i_line_tag + line;
                const int32_t slot = (int32_t)((tag & ir->icache_set_mask) * ir->line_stride);
                x64_cmp_mem8_imm0(&b, X64_RAX, slot + (int32_t)ir->line_off_valid);
                slow_timed_jumps[slow_timed_jump_count++] = x64_jcc_rel32(&b, X64_CC_E, 0);
                x64_cmp_mem32_imm(&b, X64_RAX, slot + (int32_t)ir->line_off_tag, (int32_t)tag);
                slow_timed_jumps[slow_timed_jump_count++] = x64_jcc_rel32(&b, X64_CC_NE, 0);
                x64_cmp_rm64(&b, X64_RDX, X64_RAX, slot + (int32_t)ir->line_off_ready);
                slow_timed_jumps[slow_timed_jump_count++] = x64_jcc_rel32(&b, X64_CC_B, 0);
            }
            x64_add_mem64_imm(&b, X64_RBP, off_cpu(offsetof(vrd_cpu, extra_loop_fetch_hits)),
                              ir->timed_i_line_count);
            if (blk->timed_fetch_loop)
                x64_store32_imm(&b, X64_RBP, off_cpu(offsetof(vrd_cpu, timed_loop_ready)), 1u);
            after_timed_entry_pos = b.pos;
        } else {
            x64_mov_rr64(&b, X64_ARG0, X64_RBP);
            x64_mov_ri32(&b, X64_ARG1, blk->id);
            emit_call_helper(&b, VRD_H_TIMED_BLOCK_ENTRY);
            x64_test_rr32(&b, X64_RAX, X64_RAX);
            jz_timing_budget = x64_jcc_rel32(&b, X64_CC_E, 0);
        }
    }

    if (zero_spill_loop) {
        x64_ra_preload_loop(&ra, &b, ir, budget_reg);
        x64_load32(&b, budget_reg, X64_RBP, off_cpu(offsetof(vrd_cpu, cycles_left)));
    }
    if (!zero_spill_loop || has_vram) {
        /* A helper may invalidate the active block while it runs. */
        x64_store32_imm(&b, X64_RBP, off_cpu(offsetof(vrd_cpu, current_block_id)), blk->id);
    }
    const size_t loop_head_pos = b.pos;
    size_t jmp_loop_budget = 0u;
    /* A guest load can read two words. Emit its conditional call out of line
     * so the VRAM hit path can flow directly into the next instruction. */
    x64_slow_load slow_loads[VRD_MAX_BLOCK_INSNS * 2u];
    unsigned slow_load_count = 0u;
    x64_slow_fifo slow_fifos[VRD_MAX_IR_OPS];
    unsigned slow_fifo_count = 0u;

    /* ---- 3. Lower IR Ops ---- */
    bool pending_smc_store = false;
    for (uint32_t i = 0u; i < ir->op_count; ++i) {
        const vrd_ir_node *n = &ir->ops[i];
        if (n->dead || n->op == VRD_IR_NOP || n == capture)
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
            if (n->op == VRD_IR_ADD && hd != h1 && hd != h2) {
                x64_lea_sum32(&b, hd, h1, h2);
            } else if (hd == h2 && (n->op == VRD_IR_SUB)) {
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
            if (hd == h1 && hd != h2) {
                x64_neg32(&b, hd);
                x64_add_rr32(&b, hd, h2);
            } else {
                x64_mov_rr32(&b, hd, h2);
                x64_sub_rr32(&b, hd, h1);
            }
            break;
        }
        case VRD_IR_ANDN: {
            int h1 = x64_ra_read(&ra, &b, n->src1, n->src2);
            int h2 = x64_ra_read(&ra, &b, n->src2, n->src1);
            int hd = x64_ra_write(&ra, &b, n->dst, n->src1, n->src2);
            if (hd == h1) {
                x64_mov_rr32(&b, X64_RAX, h2);
                x64_not32(&b, X64_RAX);
                x64_and_rr32(&b, hd, X64_RAX);
            } else {
                x64_mov_rr32(&b, hd, h2);
                x64_not32(&b, hd);
                x64_and_rr32(&b, hd, h1);
            }
            break;
        }
        case VRD_IR_NOR: {
            int h1 = x64_ra_read(&ra, &b, n->src1, n->src2);
            int h2 = x64_ra_read(&ra, &b, n->src2, n->src1);
            int hd = x64_ra_write(&ra, &b, n->dst, n->src1, n->src2);
            if (hd == h2)
                x64_or_rr32(&b, hd, h1);
            else {
                x64_mov_rr32(&b, hd, h1);
                x64_or_rr32(&b, hd, h2);
            }
            x64_not32(&b, hd);
            break;
        }
        case VRD_IR_ADDI: case VRD_IR_SUBI: case VRD_IR_ANDI:
        case VRD_IR_ORI:  case VRD_IR_XORI: case VRD_IR_ANDNI:
        case VRD_IR_NORI: case VRD_IR_SUBFI: {
            int h1 = x64_ra_read(&ra, &b, n->src1, n->dst);
            int hd = x64_ra_write(&ra, &b, n->dst, n->src1, VRD_REG_NONE);
            if (n->op == VRD_IR_SUBFI) {
                if (hd == h1) {
                    x64_neg32(&b, hd);
                    if (n->imm)
                        x64_add_ri32(&b, hd, n->imm);
                } else {
                    x64_mov_ri32(&b, hd, n->imm);
                    x64_sub_rr32(&b, hd, h1);
                }
            } else if (hd != h1 && (n->op == VRD_IR_ADDI || n->op == VRD_IR_SUBI)) {
                const uint32_t disp = n->op == VRD_IR_ADDI ? n->imm : 0u - n->imm;
                x64_lea_disp32(&b, hd, h1, (int32_t)disp);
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
            if (n->imm) {
                x64_movsxd(&b, X64_RAX, h1);
                x64_movsxd(&b, X64_RDX, h2);
                x64_imul_rr(&b, true, X64_RAX, X64_RDX);
                x64_shr_ri64(&b, X64_RAX, (uint8_t)n->imm);
                x64_mov_rr32(&b, hd, X64_RAX);
            } else if (hd == h2) {
                x64_imul_rr(&b, false, hd, h1);
            } else {
                x64_mov_rr32(&b, hd, h1);
                x64_imul_rr(&b, false, hd, h2);
            }
            break;
        }
        case VRD_IR_MULI: {
            int h1 = x64_ra_read(&ra, &b, n->src1, n->dst);
            int hd = x64_ra_write(&ra, &b, n->dst, n->src1, VRD_REG_NONE);
            if (n->imm) {
                x64_movsxd(&b, hd, h1);
                x64_imul_ri(&b, true, hd, hd, (int32_t)n->imm2);
                x64_shr_ri64(&b, hd, (uint8_t)n->imm);
            } else {
                x64_imul_ri(&b, false, hd, h1, (int32_t)n->imm2);
            }
            break;
        }
        case VRD_IR_SHL: case VRD_IR_SHR: case VRD_IR_SAR: case VRD_IR_ROR: {
            int h1 = x64_ra_read(&ra, &b, n->src1, n->src2);
            int h2 = x64_ra_read(&ra, &b, n->src2, n->src1);
            int hd = x64_ra_write(&ra, &b, n->dst, n->src1, n->src2);
            x64_mov_rr32(&b, X64_RCX, h2);
            x64_mov_rr32(&b, hd, h1);
            if (n->op == VRD_IR_SHL)      x64_shl_cl32(&b, hd);
            else if (n->op == VRD_IR_SHR) x64_shr_cl32(&b, hd);
            else if (n->op == VRD_IR_SAR) x64_sar_cl32(&b, hd);
            else                          x64_ror_cl32(&b, hd);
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
            x64_cmp_rr32(&b, h1, h2);
            if (hd == h2) {
                x64_cmovcc32(&b, (n->op == VRD_IR_MIN) ? X64_CC_L : X64_CC_G, hd, h1);
            } else {
                x64_mov_rr32(&b, hd, h1);
                x64_cmovcc32(&b, (n->op == VRD_IR_MIN) ? X64_CC_G : X64_CC_L, hd, h2);
            }
            break;
        }
        case VRD_IR_MINI: case VRD_IR_MAXI: {
            int h1 = x64_ra_read(&ra, &b, n->src1, n->dst);
            int hd = x64_ra_write(&ra, &b, n->dst, n->src1, VRD_REG_NONE);
            x64_mov_ri32(&b, X64_RDX, n->imm);
            x64_mov_rr32(&b, hd, h1);
            x64_cmp_rr32(&b, hd, X64_RDX);
            x64_cmovcc32(&b, (n->op == VRD_IR_MINI) ? X64_CC_G : X64_CC_L, hd, X64_RDX);
            break;
        }
        case VRD_IR_AT: {
            int h1 = x64_ra_read(&ra, &b, n->src1, n->src2);
            int h2 = x64_ra_read(&ra, &b, n->src2, n->src1);
            int hd = x64_ra_write(&ra, &b, n->dst, n->src1, n->src2);
            if (hd == h2) {
                x64_add_rr32(&b, hd, h1);
            } else {
                x64_mov_rr32(&b, hd, h1);
                x64_add_rr32(&b, hd, h2);
            }
            x64_and_ri32(&b, hd, 0xffff0000u);
            break;
        }
        case VRD_IR_ABS: {
            int h1 = x64_ra_read(&ra, &b, n->src1, n->dst);
            int hd = x64_ra_write(&ra, &b, n->dst, n->src1, VRD_REG_NONE);
            x64_mov_rr32(&b, X64_RDX, h1);
            x64_neg32(&b, X64_RDX);
            x64_mov_rr32(&b, hd, h1);
            x64_test_rr32(&b, hd, hd);
            x64_cmovcc32(&b, X64_CC_S, hd, X64_RDX);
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
            if (slow_load_count == sizeof(slow_loads) / sizeof(slow_loads[0]))
                return false;
            x64_slow_load *load = &slow_loads[slow_load_count++];
            /* Compute effective address in RDX, fast-path local BE VRAM, slow-path ROM/MMIO */
            int hb = x64_ra_read(&ra, &b, n->src1, VRD_REG_NONE);
            if (n->imm)
                x64_lea_disp32(&b, X64_RDX, hb, (int32_t)n->imm);
            else
                x64_mov_rr32(&b, X64_RDX, hb);
            if (n->aux > 1u)
                x64_and_ri32(&b, X64_RDX, ~(uint32_t)(n->aux - 1u));
            x64_cmp_rm32(&b, X64_RDX, X64_RBP, off_cpu(offsetof(vrd_cpu, vram_fast_limit)));
            load->outside_vram = x64_jcc_rel32(&b, X64_CC_AE, 0);
            load->line_miss = 0u;
            if (ir->timed_loads) {
                x64_mov_rr32(&b, X64_RAX, X64_RDX);
                x64_and_rm32(&b, X64_RAX, X64_RBP, off_cpu(offsetof(vrd_cpu, vram_mask)));
                x64_shr_ri32(&b, X64_RAX, ir->timed_d_line_shift);
                x64_cmp_rm32(&b, X64_RAX, X64_RBP, off_cpu(offsetof(vrd_cpu, last_timed_data_line)));
                if (ir->dcache_set_mask && ir->line_stride) {
                    size_t je_same = x64_jcc_rel32(&b, X64_CC_E, 0);
                    x64_cmp_mem32_imm0(&b, X64_RBP, off_cpu(offsetof(vrd_cpu, dcache_inline_ok)));
                    size_t j_miss0 = x64_jcc_rel32(&b, X64_CC_E, 0);
                    x64_mov_rr32(&b, X64_RCX, X64_RAX);
                    x64_and_ri32(&b, X64_RCX, ir->dcache_set_mask);
                    x64_imul_ri(&b, true, X64_RCX, X64_RCX, (int32_t)ir->line_stride);
                    x64_add_rm64(&b, X64_RCX, X64_RBP, off_cpu(offsetof(vrd_cpu, dcache_lines)));
                    x64_cmp_mem8_imm0(&b, X64_RCX, (int32_t)ir->line_off_valid);
                    size_t j_miss1 = x64_jcc_rel32(&b, X64_CC_E, 0);
                    x64_cmp_rm32(&b, X64_RAX, X64_RCX, (int32_t)ir->line_off_tag);
                    size_t j_miss2 = x64_jcc_rel32(&b, X64_CC_NE, 0);
                    x64_load64(&b, X64_RAX, X64_RBP, off_cpu(offsetof(vrd_cpu, cycles)));
                    x64_cmp_rm64(&b, X64_RAX, X64_RCX, (int32_t)ir->line_off_ready);
                    size_t j_miss3 = x64_jcc_rel32(&b, X64_CC_B, 0);
                    x64_add_mem64_imm(&b, X64_RBP, off_cpu(offsetof(vrd_cpu, extra_d_hits)), 1);
                    x64_load32(&b, X64_RAX, X64_RCX, (int32_t)ir->line_off_tag);
                    x64_store32(&b, X64_RBP, off_cpu(offsetof(vrd_cpu, last_timed_data_line)),
                                X64_RAX);
                    size_t jmp_hit = x64_jmp_rel32(&b, 0);
                    x64_patch_rel32(&b, j_miss0, b.pos);
                    x64_patch_rel32(&b, j_miss1, b.pos);
                    x64_patch_rel32(&b, j_miss2, b.pos);
                    x64_patch_rel32(&b, j_miss3, b.pos);
                    load->line_miss = x64_jmp_rel32(&b, 0);
                    x64_patch_rel32(&b, je_same, b.pos);
                    x64_patch_rel32(&b, jmp_hit, b.pos);
                } else {
                    load->line_miss = x64_jcc_rel32(&b, X64_CC_NE, 0);
                }
            }

            /* Fast path: local VRAM [RBX + (addr & vram_mask)] */
            x64_and_rm32(&b, X64_RDX, X64_RBP, off_cpu(offsetof(vrd_cpu, vram_mask)));
            if (n->aux == 4u) {
                if (movbe) {
                    x64_movbe32_idx(&b, X64_RAX, X64_RBX, X64_RDX, false);
                } else {
                    x64_load32_idx(&b, X64_RAX, X64_RBX, X64_RDX);
                    x64_bswap32(&b, X64_RAX);
                }
            } else if (n->aux == 2u) {
                x64_load16z_idx(&b, X64_RAX, X64_RBX, X64_RDX);
                x64_rol16_8(&b, X64_RAX);
            } else {
                x64_load8z_idx(&b, X64_RAX, X64_RBX, X64_RDX);
            }
            load->registers = ra;
            load->resume = b.pos;
            load->width = n->aux;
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
            x64_cmp_rm32(&b, X64_RDX, X64_RBP, off_cpu(offsetof(vrd_cpu, vram_fast_limit)));
            size_t jae_slow = x64_jcc_rel32(&b, X64_CC_AE, 0);

            /* Fast path: local VRAM BE store */
            x64_and_rm32(&b, X64_RDX, X64_RBP, off_cpu(offsetof(vrd_cpu, vram_mask)));
            if (n->aux == 4u) {
                if (movbe) {
                    x64_movbe32_idx(&b, hv, X64_RBX, X64_RDX, true);
                } else {
                    x64_mov_rr32(&b, X64_RAX, hv);
                    x64_bswap32(&b, X64_RAX);
                    x64_store32_idx(&b, X64_RBX, X64_RDX, X64_RAX);
                }
            } else if (n->aux == 2u) {
                x64_mov_rr32(&b, X64_RAX, hv);
                x64_rol16_8(&b, X64_RAX);
                x64_store16_idx(&b, X64_RBX, X64_RDX, X64_RAX);
            } else {
                x64_store8_idx(&b, X64_RBX, X64_RDX, hv);
            }

            /* Inline 256-byte page SMC bitmap check! */
            x64_mov_rr32(&b, X64_RAX, X64_RDX);
            x64_shr_ri32(&b, X64_RAX, VRD_SMC_PAGE_SHIFT);
            x64_load64(&b, X64_RCX, X64_RBP, off_cpu(offsetof(vrd_cpu, smc_bitmap)));
            x64_cmp_mem8_imm0_idx(&b, X64_RCX, X64_RAX);
            size_t je_no_smc = x64_jcc_rel32(&b, X64_CC_E, 0);

            /* Invalidate translated code that overlaps the committed store. */
            x64_ra cold = ra;
            x64_ra_prepare_call(&cold, &b, true);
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
            size_t jmp_restore = x64_jmp_rel32(&b, 0);

            /* Slow path: MMIO write (addr in RDX, val in RAX) */
            x64_patch_rel32(&b, jae_slow, b.pos);
            x64_mov_rr32(&b, X64_RAX, hv);
            cold = ra;
            x64_ra_prepare_call(&cold, &b, true);
            if (zero_spill_loop)
                emit_memory_loop_checkpoint(&b, ir, budget_reg, true);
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
            if (zero_spill_loop)
                x64_load32(&b, budget_reg, X64_RBP, off_cpu(offsetof(vrd_cpu, cycles_left)));

            x64_patch_rel32(&b, jmp_restore, b.pos);
            x64_ra_restore_call(&ra, &b);
            if (!pending_smc_store && i + 1u < ir->op_count && !ir->ops[i + 1u].dead &&
                ir->ops[i + 1u].op == VRD_IR_SMC_CHECK) {
                const vrd_ir_node *smc_n = &ir->ops[i + 1u];
                x64_cmp_mem32_imm0(&b, X64_RBP, off_cpu(offsetof(vrd_cpu, active_block_invalidated)));
                size_t jz_valid = x64_jcc_rel32(&b, X64_CC_E, 0);
                if (zero_spill_loop)
                    emit_settle_loop_stats(&b, ir, budget_reg, true);
                x64_ra smc_cold = ra;
                x64_ra_flush_gprs(&smc_cold, &b, false);
                emit_account(&b, ir, ir->cycles_at[smc_n->aux], smc_n->aux);
                x64_store32_imm(&b, X64_RBP, off_cpu(offsetof(vrd_cpu, pc)), smc_n->imm);
                x64_store32_imm(&b, X64_RBP, off_cpu(offsetof(vrd_cpu, exit_reason)), VRD_EXIT_SMC);
                x64_jmp_abs_ptr(&b, jit->epilogue_code);
                x64_patch_rel32(&b, jz_valid, b.pos);
                x64_ra_discard_temp(&ra, n->src1, live_after[i]);
                x64_ra_discard_temp(&ra, n->src2, live_after[i]);
                ++i;
            } else {
                pending_smc_store = true;
            }
            x64_patch_rel32(&b, je_no_smc, b.pos);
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
            pending_smc_store = false;
            x64_cmp_mem32_imm0(&b, X64_RBP, off_cpu(offsetof(vrd_cpu, active_block_invalidated)));
            size_t jz_valid = x64_jcc_rel32(&b, X64_CC_E, 0);
            if (zero_spill_loop)
                emit_settle_loop_stats(&b, ir, budget_reg, true);
            x64_ra cold = ra;
            x64_ra_flush_gprs(&cold, &b, false);
            emit_account(&b, ir, ir->cycles_at[n->aux], n->aux);
            x64_store32_imm(&b, X64_RBP, off_cpu(offsetof(vrd_cpu, pc)), n->imm);
            x64_store32_imm(&b, X64_RBP, off_cpu(offsetof(vrd_cpu, exit_reason)), VRD_EXIT_SMC);
            x64_jmp_abs_ptr(&b, jit->epilogue_code);
            x64_patch_rel32(&b, jz_valid, b.pos);
            break;
        }
        case VRD_IR_PREFETCH: {
            const int base = x64_ra_read(&ra, &b, n->src1, VRD_REG_NONE);
            x64_lea_disp32(&b, X64_RAX, base, (int32_t)n->imm);
            x64_and_ri32(&b, X64_RAX, ~7u);
            x64_store32(&b, X64_RBP, off_cpu(offsetof(vrd_cpu, last_prefetch_address)), X64_RAX);
            x64_add_mem64_imm(&b, X64_RBP, off_cpu(offsetof(vrd_cpu, prefetch_requests)), 1);
            break;
        }
        case VRD_IR_PREFETCH_TIMED: {
            const int base = x64_ra_read(&ra, &b, n->src1, VRD_REG_NONE);
            x64_lea_disp32(&b, X64_ARG1, base, (int32_t)n->imm);
            x64_and_ri32(&b, X64_ARG1, ~7u);
            x64_ra_prepare_call(&ra, &b, true);
            x64_mov_rr64(&b, X64_ARG0, X64_RBP);
            x64_mov_ri32(&b, X64_ARG2, n->imm2);
            x64_mov_ri32(&b, X64_ARG3, ir->guest_cycles - 1u);
            emit_call_helper(&b, VRD_H_TIMED_PREFETCH);
            x64_test_rr32(&b, X64_RAX, X64_RAX);
            size_t jz_ok = x64_jcc_rel32(&b, X64_CC_E, 0);
            if (n->aux)
                emit_progress(&b, ir, ir->cycles_at[n->aux], n->aux);
            x64_jmp_abs_ptr(&b, jit->epilogue_code);
            x64_patch_rel32(&b, jz_ok, b.pos);
            break;
        }
        case VRD_IR_F2I:
        case VRD_IR_F2II: {
            const bool immediate = n->op == VRD_IR_F2II;
            const int bits = x64_ra_read(&ra, &b, n->src1, n->src2);
            const int scale = immediate ? -1 : x64_ra_read(&ra, &b, n->src2, n->src1);
            const int dst = x64_ra_write(&ra, &b, n->dst, n->src1, n->src2);
            emit_f2i(&b, dst, bits, scale, immediate ? n->imm : 0u);
            break;
        }
        case VRD_IR_SEEDSR:
        case VRD_IR_SEEDSRI: {
            const bool immediate = n->op == VRD_IR_SEEDSRI;
            const int value = x64_ra_read(&ra, &b, n->src1, n->src2);
            const int shift = immediate ? -1 : x64_ra_read(&ra, &b, n->src2, n->src1);
            const int dst = x64_ra_write(&ra, &b, n->dst, n->src1, n->src2);
            emit_seedsr(&b, dst, value, shift, n->imm, ir);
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
                emit_special_read(&b, n->imm, hd, zero_spill_loop ? budget_reg : -1);
                if (n->imm == 39u) {
                    if (n->aux)
                        x64_add_ri32(&b, hd, n->aux);
                    if (ir->timed_loads && ir->start_pc < VRD_LOCAL_MAX) {
                        x64_load32(&b, X64_RAX, X64_RBP,
                                   off_cpu(offsetof(vrd_cpu, timer_fetch_tail) + n->imm2 * 4u));
                        x64_sub_rr32(&b, hd, X64_RAX);
                    }
                }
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
            if (n->imm == 35u) {
                int h1 = x64_ra_read(&ra, &b, n->src1, VRD_REG_NONE);
                x64_mov_rr32(&b, X64_RAX, h1);
                x64_and_ri32(&b, X64_RAX, 0x7777u);
                x64_store32(&b, X64_RBP, off_cpu(offsetof(vrd_cpu, seg)), X64_RAX);
                x64_load32(&b, X64_RDX, X64_RBP, off_cpu(offsetof(vrd_cpu, ic_key)));
                x64_and_ri32(&b, X64_RDX, 0xffff0000u);
                x64_or_rr32(&b, X64_RDX, X64_RAX);
                x64_store32(&b, X64_RBP, off_cpu(offsetof(vrd_cpu, ic_key)), X64_RDX);
                break;
            }
            if (n->imm == 40u) {
                int h1 = x64_ra_read(&ra, &b, n->src1, VRD_REG_NONE);
                x64_store32(&b, X64_RBP, off_cpu(offsetof(vrd_cpu, drawctl)), h1);
                x64_mov_rr32(&b, X64_RAX, h1);
                x64_and_ri32(&b, X64_RAX, 0x400fu);
                x64_shl_ri32(&b, X64_RAX, 16u);
                x64_load32(&b, X64_RDX, X64_RBP, off_cpu(offsetof(vrd_cpu, ic_key)));
                x64_and_ri32(&b, X64_RDX, 0x0000ffffu);
                x64_or_rr32(&b, X64_RDX, X64_RAX);
                x64_store32(&b, X64_RBP, off_cpu(offsetof(vrd_cpu, ic_key)), X64_RDX);
                break;
            }
            if (n->imm == 47u) {
                int h1 = x64_ra_read(&ra, &b, n->src1, VRD_REG_NONE);
                x64_load32(&b, X64_RAX, X64_RBP, off_cpu(offsetof(vrd_cpu, riscintr)));
                x64_and_ri32(&b, X64_RAX, ~0x003f0000u);
                x64_mov_rr32(&b, X64_RDX, h1);
                x64_and_ri32(&b, X64_RDX, 0x003f0000u);
                x64_or_rr32(&b, X64_RAX, X64_RDX);
                x64_mov_rr32(&b, X64_RDX, h1);
                x64_and_ri32(&b, X64_RDX, 0x3fu);
                x64_not32(&b, X64_RDX);
                x64_and_rr32(&b, X64_RAX, X64_RDX);
                x64_store32(&b, X64_RBP, off_cpu(offsetof(vrd_cpu, riscintr)), X64_RAX);
                break;
            }
            int h1 = x64_ra_read(&ra, &b, n->src1, VRD_REG_NONE);
            x64_mov_rr32(&b, X64_RAX, h1);
            x64_ra_prepare_call(&ra, &b, true);
            x64_mov_rr32(&b, X64_ARG2, X64_RAX);
            x64_mov_ri32(&b, X64_ARG1, n->imm);
            x64_mov_rr64(&b, X64_ARG0, X64_RBP);
            emit_call_helper(&b, VRD_H_WRITE_SPECIAL);
            if (n->imm == 39u) {
                const int32_t epoch = off_cpu(offsetof(vrd_cpu, timer_epoch_cycle));
                if (n->aux)
                    x64_add_mem64_imm(&b, X64_RBP, epoch, n->aux);
                if (ir->timed_loads && ir->start_pc < VRD_LOCAL_MAX) {
                    x64_load32(&b, X64_RAX, X64_RBP,
                               off_cpu(offsetof(vrd_cpu, timer_fetch_tail) + n->imm2 * 4u));
                    x64_sub_mem64_reg(&b, X64_RBP, epoch, X64_RAX);
                }
            }
            break;
        }
        case VRD_IR_TRI_SHADOW: {
            const int value = x64_ra_read(&ra, &b, n->src1, VRD_REG_NONE);
            unsigned index = n->imm - 128u;
            unsigned mask = 1u;
            /* The block key covers DrawCtl mode and Mono. The alias groups
             * repeat in the start, span-gradient and edge-gradient banks. */
            const unsigned lane = index & 15u;
            if ((ir->drawctl_key & 0x4000u) && lane >= 4u && lane < 12u && (lane & 3u) != 1u) {
                index &= ~3u;
                mask = 13u;
            }
            const int32_t shadow = off_cpu(offsetof(vrd_cpu, triangle_shadow) + index * 4u);
            x64_store32(&b, X64_RBP, shadow, value);
            if (mask == 13u) {
                x64_store32(&b, X64_RBP, shadow + 8, value);
                x64_store32(&b, X64_RBP, shadow + 12, value);
            }
            x64_or_mem32_imm(&b, X64_RBP,
                             off_cpu(offsetof(vrd_cpu, triangle_shadow_valid) + (index >> 5u) * 4u),
                             mask << (index & 31u));
            if (index >= 4u && index <= 7u) {
                const uint32_t clear_bits = (mask == 13u) ? 0x0du : (1u << (index - 4u));
                x64_and_mem32_imm(&b, X64_RBP,
                                  off_cpu(offsetof(vrd_cpu, triangle_shadow_iter_color)),
                                  ~clear_bits);
            }
            break;
        }
        case VRD_IR_FIFO_POP: {
            const int32_t size_off = off_cpu(offsetof(vrd_cpu, in_size));
            const int32_t head_off = off_cpu(offsetof(vrd_cpu, in_head));
            x64_cmp_mem32_imm0(&b, X64_RBP, size_off);
            size_t empty = x64_jcc_rel32(&b, X64_CC_E, 0);
            x64_load32(&b, X64_RDX, X64_RBP, head_off);
            x64_load32_scaled_disp(&b, X64_RAX, X64_RBP, X64_RDX, off_cpu(offsetof(vrd_cpu, in_fifo)));
            if (!(n->imm & 2u)) {
                x64_add_ri32(&b, X64_RDX, 1u);
                x64_and_ri32(&b, X64_RDX, 31u);
                x64_store32(&b, X64_RBP, head_off, X64_RDX);
                x64_sub_mem32_imm(&b, X64_RBP, size_off, 1);
            }
            if (n->imm & 1u)
                x64_bswap32(&b, X64_RAX);
            slow_fifos[slow_fifo_count++] = (x64_slow_fifo){ra, n, empty, b.pos};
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
            if (n->aux)
                emit_progress(&b, ir, ir->cycles_at[n->aux], n->aux);
            x64_store32_imm(&b, X64_RBP, off_cpu(offsetof(vrd_cpu, pc)), n->imm2);
            x64_jmp_abs_ptr(&b, jit->epilogue_code);
            x64_patch_rel32(&b, je_ok, b.pos);
            break;
        }
        case VRD_IR_FIFO_CHECK: {
            if (n->imm && !(n->imm >> 16u)) {
                /* A populated input FIFO satisfies the check without a refill. */
                x64_cmp_mem32_imm(&b, X64_RBP, off_cpu(offsetof(vrd_cpu, in_size)), (int32_t)n->imm);
                size_t short_input = x64_jcc_rel32(&b, X64_CC_B, 0);
                slow_fifos[slow_fifo_count++] = (x64_slow_fifo){ra, n, short_input, b.pos};
                break;
            }
            x64_ra_prepare_call(&ra, &b, true);
            x64_mov_rr64(&b, X64_ARG0, X64_RBP);
            x64_mov_ri32(&b, X64_ARG1, n->imm);
            emit_call_helper(&b, VRD_H_FIFO_CHECK);
            x64_test_rr32(&b, X64_RAX, X64_RAX);
            size_t je_ok = x64_jcc_rel32(&b, X64_CC_E, 0);
            if (n->aux)
                emit_progress(&b, ir, ir->cycles_at[n->aux], n->aux);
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
            /* Fast direct call to cpu->spr_write(cpu->spr_user, idx & 0x3f, val) */
            x64_load64(&b, X64_R11, X64_RBP, off_cpu(offsetof(vrd_cpu, spr_write)));
            x64_test_rr64(&b, X64_R11, X64_R11);
            size_t jz_no_spr = x64_jcc_rel32(&b, X64_CC_E, 0);
#ifdef _WIN32
            if (n->src2 != VRD_REG_NONE)
                x64_mov_rr32(&b, X64_ARG2, X64_RAX);
            else
                x64_mov_ri32(&b, X64_ARG2, n->imm2);
            if (n->src1 != VRD_REG_NONE)
                x64_and_ri32(&b, X64_ARG1, 0xffu);
            else
                x64_mov_ri32(&b, X64_ARG1, n->imm & 0xffu);
            x64_load64(&b, X64_ARG0, X64_RBP, off_cpu(offsetof(vrd_cpu, spr_user)));
#else
            if (n->src1 != VRD_REG_NONE) {
                x64_mov_rr32(&b, X64_ARG1, X64_RDX);
                x64_and_ri32(&b, X64_ARG1, 0xffu);
            } else {
                x64_mov_ri32(&b, X64_ARG1, n->imm & 0xffu);
            }
            if (n->src2 != VRD_REG_NONE)
                x64_mov_rr32(&b, X64_ARG2, X64_RAX);
            else
                x64_mov_ri32(&b, X64_ARG2, n->imm2);
            x64_load64(&b, X64_ARG0, X64_RBP, off_cpu(offsetof(vrd_cpu, spr_user)));
#endif
            x64_call_r64(&b, X64_R11);
            x64_patch_rel32(&b, jz_no_spr, b.pos);
            break;
        }
        case VRD_IR_GFX_CMD: {
            /* Flush dirty GPRs + caller-saved temps, and invalidate only the guest
             * GPRs that STEP/DRAW/FILL/TRI (or its link) actually overwrite in cpu->gpr[].
             * Unwritten callee-saved GPRs and IR temps stay live across graphics ops! */
            x64_ra_prepare_call(&ra, &b, true);
            uint16_t inv_lo = 128u, inv_hi = 255u;
            gfx_cmd_written_range(n->imm2, &inv_lo, &inv_hi);
            for (unsigned u = 0u; u < X64_CALLEE_SAVED_N; ++u) {
                uint16_t v = ra.slots[u].vreg;
                if ((v >= inv_lo && v <= inv_hi) || (n->dst != VRD_REG_NONE && v == n->dst)) {
                    ra.slots[u].vreg   = VRD_REG_NONE;
                    ra.slots[u].dirty  = false;
                    ra.slots[u].pinned = false;
                }
            }
            if (n->dst == VRD_REG_NONE) {
                x64_load64(&b, X64_RAX, X64_RBP, off_cpu(offsetof(vrd_cpu, gfx_exec)));
                x64_test_rr64(&b, X64_RAX, X64_RAX);
                size_t jz_no_cb = x64_jcc_rel32(&b, X64_CC_E, 0);
                x64_load64(&b, X64_ARG0, X64_RBP, off_cpu(offsetof(vrd_cpu, gfx_user)));
                x64_mov_rr64(&b, X64_ARG1, X64_RBP);
                x64_mov_ri32(&b, X64_ARG2, n->imm);
                x64_mov_ri32(&b, X64_ARG3, n->imm2);
                x64_call_r64(&b, X64_RAX);
                x64_test_rr32(&b, X64_RAX, X64_RAX);
                size_t jz_ok = x64_jcc_rel32(&b, X64_CC_E, 0);
                x64_patch_rel32(&b, jz_no_cb, b.pos);
                x64_store32_imm(&b, X64_RBP, off_cpu(offsetof(vrd_cpu, exit_pc)), n->imm);
                x64_store32_imm(&b, X64_RBP, off_cpu(offsetof(vrd_cpu, exit_ir)), n->imm2);
                x64_store32_imm(&b, X64_RBP, off_cpu(offsetof(vrd_cpu, pc)), n->imm);
                x64_store32_imm(&b, X64_RBP, off_cpu(offsetof(vrd_cpu, exit_reason)), VRD_EXIT_GRAPHICS);
                if (n->aux)
                    emit_progress(&b, ir, ir->cycles_at[n->aux], n->aux);
                x64_jmp_abs_ptr(&b, jit->epilogue_code);
                x64_patch_rel32(&b, jz_ok, b.pos);
                break;
            }
            x64_mov_rr64(&b, X64_ARG0, X64_RBP);
            x64_mov_ri32(&b, X64_ARG1, n->imm);
            x64_mov_ri32(&b, X64_ARG2, n->imm2);
            x64_mov_ri32(&b, X64_ARG3, n->dst);
            emit_call_helper(&b, VRD_H_GFX_LINK);
            x64_test_rr32(&b, X64_RAX, X64_RAX);
            size_t jz_ok = x64_jcc_rel32(&b, X64_CC_E, 0);
            if (n->aux)
                emit_progress(&b, ir, ir->cycles_at[n->aux], n->aux);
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
            return false;
        }
        x64_ra_discard_temp(&ra, n->dst, live_after[i]);
        x64_ra_discard_temp(&ra, n->src1, live_after[i]);
        x64_ra_discard_temp(&ra, n->src2, live_after[i]);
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
        if (zero_spill_loop) {
            x64_sub_ri32(&b, budget_reg, ir->guest_cycles);
            emit_loop_backedge(&b, blk->timed_fetch_loop, loop_head_pos);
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
        int hc = x64_ra_read(&ra, &b, cond_reg, VRD_REG_NONE);

        if (zero_spill_loop) {
            if (!reuses_zero_flag)
                x64_test_rr32(&b, hc, hc);
            size_t jcc_fallthrough = x64_jcc_rel32(&b, branch_op_to_cc(ir->branch_op) ^ 1, 0);
            x64_sub_ri32(&b, budget_reg, ir->guest_cycles);
            emit_loop_backedge(&b, blk->timed_fetch_loop, loop_head_pos);
            jmp_loop_budget = x64_jmp_rel32(&b, 0);

            /* Fallthrough exits loop -> settle stats & flush all modified loop GPRs */
            x64_patch_rel32(&b, jcc_fallthrough, b.pos);
            x64_sub_ri32(&b, budget_reg, ir->guest_cycles);
            emit_leave_loop(&b, &ra, ir, budget_reg);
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
            x64_test_rr32(&b, hc, hc);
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
        if (jit->enable_chaining) {
            _Static_assert(sizeof(vrd_ic_entry) == 16u, "vrd_ic_entry must be 16 bytes");
            x64_cmp_mem32_imm0(&b, X64_RBP, off_cpu(offsetof(vrd_cpu, cycles_left)));
            size_t jle_miss = x64_jcc_rel32(&b, X64_CC_LE, 0);
            x64_mov_rr32(&b, X64_RDX, X64_RAX);
            x64_shr_ri32(&b, X64_RDX, 2u);
            x64_and_ri32(&b, X64_RDX, VRD_IC_TABLE_SIZE - 1u);
            x64_shl_ri32(&b, X64_RDX, 4u);
            x64_load64(&b, X64_RCX, X64_RBP, off_cpu(offsetof(vrd_cpu, ic_table)));
            x64_add_rr64(&b, X64_RCX, X64_RDX);
            x64_cmp_rm32(&b, X64_RAX, X64_RCX, (int32_t)offsetof(vrd_ic_entry, pc));
            size_t jne_pc = x64_jcc_rel32(&b, X64_CC_NE, 0);
            x64_load32(&b, X64_RDX, X64_RBP, off_cpu(offsetof(vrd_cpu, ic_key)));
            x64_cmp_rm32(&b, X64_RDX, X64_RCX, (int32_t)offsetof(vrd_ic_entry, key));
            size_t jne_key = x64_jcc_rel32(&b, X64_CC_NE, 0);
            x64_load64(&b, X64_RCX, X64_RCX, (int32_t)offsetof(vrd_ic_entry, body));
            x64_test_rr64(&b, X64_RCX, X64_RCX);
            size_t jz_body = x64_jcc_rel32(&b, X64_CC_E, 0);
            x64_jmp_r64(&b, X64_RCX);
            x64_patch_rel32(&b, jle_miss, b.pos);
            x64_patch_rel32(&b, jne_pc, b.pos);
            x64_patch_rel32(&b, jne_key, b.pos);
            x64_patch_rel32(&b, jz_body, b.pos);
        }
        x64_store32(&b, X64_RBP, off_cpu(offsetof(vrd_cpu, pc)), X64_RAX);
        x64_store32_imm(&b, X64_RBP, off_cpu(offsetof(vrd_cpu, exit_reason)), VRD_EXIT_DISPATCH);
        x64_jmp_abs_ptr(&b, jit->epilogue_code);
    }

    /* ---- 5. Budget-Exhausted Cold Exit ---- */
    if (zero_spill_loop) {
        if (jmp_loop_budget)
            x64_patch_rel32(&b, jmp_loop_budget, b.pos);
        emit_leave_loop(&b, &ra, ir, budget_reg);
    }
    const size_t budget_exit_pos = b.pos;
    x64_patch_rel32(&b, jle_budget, budget_exit_pos);
    if (jz_timing_budget)
        x64_patch_rel32(&b, jz_timing_budget, budget_exit_pos);
    x64_store32_imm(&b, X64_RBP, off_cpu(offsetof(vrd_cpu, pc)), ir->start_pc);
    x64_store32_imm(&b, X64_RBP, off_cpu(offsetof(vrd_cpu, exit_reason)), VRD_EXIT_BUDGET);
    x64_jmp_abs_ptr(&b, jit->epilogue_code);

    if (slow_timed_jump_count) {
        for (unsigned i = 0u; i < slow_timed_jump_count; ++i)
            x64_patch_rel32(&b, slow_timed_jumps[i], b.pos);
        x64_mov_rr64(&b, X64_ARG0, X64_RBP);
        x64_mov_ri32(&b, X64_ARG1, blk->id);
        emit_call_helper(&b, VRD_H_TIMED_BLOCK_ENTRY);
        x64_test_rr32(&b, X64_RAX, X64_RAX);
        x64_patch_rel32(&b, x64_jcc_rel32(&b, X64_CC_E, 0), budget_exit_pos);
        x64_patch_rel32(&b, x64_jmp_rel32(&b, 0), after_timed_entry_pos);
    }

    for (unsigned i = 0u; i < slow_load_count; ++i)
        emit_slow_load(&b, ir, &slow_loads[i], zero_spill_loop, budget_reg);
    for (unsigned i = 0u; i < slow_fifo_count; ++i)
        emit_slow_fifo(&b, jit, ir, &slow_fifos[i], zero_spill_loop, budget_reg);

    if (b.overflow)
        return false;
    jit->code_used = b.pos;
    return true;
}
