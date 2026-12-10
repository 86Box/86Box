/* SPDX-License-Identifier: GPL-2.0-or-later
 * Native X1 operations for the clocked pipeline. Inputs and outputs are
 * latches, so the common scheduler can forward and retire each lane at its
 * own deadline. Kernels depend on the opcode, never on a PC or a profile.
 */
#include "backend/arm64/a64_emit.h"
#include "backend/x86_64/x64_emit.h"
#include "vrd_jit.h"
#include "../../../src/graphics/internal.h"
#include "../../../src/risc/pipeline_internal.h"
#include "../../../src/risc/special_internal.h"

typedef struct x1_emitter {
    bool arm64;
    union {
        a64_buf arm;
        x64_buf x64;
    } buf;
} x1_emitter;

enum { TMP0, TMP1, TMP2 };
#ifdef _WIN32
#define X64_LATCH X64_RDX
#else
#define X64_LATCH X64_RSI
#endif

#define LATCH(field) offsetof(rdv_latch, field)
#define RAW LATCH(ir.raw)

static void load(x1_emitter *e, int reg, size_t offset) {
    if (e->arm64)
        a64_ldr_w(&e->buf.arm, A64_X2 + reg, A64_X1, (uint32_t)offset);
    else
        x64_load32(&e->buf.x64, X64_R8 + reg, X64_LATCH, (int32_t)offset);
}

static void store(x1_emitter *e, int reg, size_t offset) {
    if (e->arm64)
        a64_str_w(&e->buf.arm, A64_X2 + reg, A64_X1, (uint32_t)offset);
    else
        x64_store32(&e->buf.x64, X64_LATCH, (int32_t)offset, X64_R8 + reg);
}

static void store_byte(x1_emitter *e, int reg, size_t offset) {
    if (e->arm64) {
        a64_str_b(&e->buf.arm, A64_X2 + reg, A64_X1, (uint32_t)offset);
    } else {
        const int src = X64_R8 + reg;
        x64_rex(&e->buf.x64, false, src, 0, X64_LATCH);
        x64_b(&e->buf.x64, 0x88u);
        x64_modrm_disp(&e->buf.x64, src, X64_LATCH, (int32_t)offset);
    }
}

static void immediate(x1_emitter *e, int reg, uint32_t value) {
    if (e->arm64)
        a64_mov_wi(&e->buf.arm, A64_X2 + reg, value);
    else
        x64_mov_ri32(&e->buf.x64, X64_R8 + reg, value);
}

static void mask(x1_emitter *e, int reg, uint32_t value) {
    if (e->arm64)
        a64_and_rri32(&e->buf.arm, A64_X2 + reg, A64_X2 + reg, value);
    else
        x64_and_ri32(&e->buf.x64, X64_R8 + reg, value);
}

#define BINARY(name, x86, arm_op) \
    static void name(x1_emitter *e, int dst, int src) { \
        if (e->arm64) \
            arm_op(&e->buf.arm, A64_X2 + dst, A64_X2 + dst, A64_X2 + src); \
        else \
            x86(&e->buf.x64, X64_R8 + dst, X64_R8 + src); \
    }
BINARY(add, x64_add_rr32, a64_add_rrr32)
BINARY(subtract, x64_sub_rr32, a64_sub_rrr32)
BINARY(and_regs, x64_and_rr32, a64_and_rrr32)
BINARY(or_regs, x64_or_rr32, a64_orr_rrr32)
BINARY(xor_regs, x64_xor_rr32, a64_eor_rrr32)
#undef BINARY

#define SHIFT(name, x86, arm_op) \
    static void name(x1_emitter *e, int reg, uint8_t amount) { \
        if (e->arm64) \
            arm_op(&e->buf.arm, A64_X2 + reg, A64_X2 + reg, amount); \
        else \
            x86(&e->buf.x64, X64_R8 + reg, amount); \
    }
SHIFT(shift_left, x64_shl_ri32, a64_lsl_rri32)
SHIFT(shift_right, x64_shr_ri32, a64_lsr_rri32)
SHIFT(shift_signed, x64_sar_ri32, a64_asr_rri32)
#undef SHIFT

enum comparison { EQ, NE, GE, LT, GT, LE, LTU };

static void compare(x1_emitter *e, int dst, int left, int right, enum comparison condition) {
    if (e->arm64) {
        static const int cc[] = { A64_CC_EQ, A64_CC_NE, A64_CC_GE, A64_CC_LT,
                                  A64_CC_GT, A64_CC_LE, A64_CC_CC };
        a64_cmp_rr32(&e->buf.arm, A64_X2 + left, A64_X2 + right);
        a64_cset32(&e->buf.arm, A64_X2 + dst, cc[condition]);
    } else {
        static const int cc[] = { X64_CC_E, X64_CC_NE, X64_CC_GE, X64_CC_L,
                                  X64_CC_G, X64_CC_LE, X64_CC_B };
        const int reg = X64_R8 + dst;
        x64_cmp_rr32(&e->buf.x64, X64_R8 + left, X64_R8 + right);
        x64_setcc(&e->buf.x64, cc[condition], reg);
        x64_movzx_r32_r8(&e->buf.x64, reg, reg);
    }
}

static int emit_scalar(x1_emitter *e, unsigned op) {
    if (op <= 0x0du)
        op += 0x10u;
    if (op == 0x40u || op == 0x41u || op == 0x43u || op == 0x4bu) {
        shift_left(e, TMP1, op == 0x4bu ? 8u : 16u);
        op = op == 0x4bu ? 0x10u : op - 0x30u;
    } else if (op >= 0x44u && op <= 0x4du) {
        op += 0x10u;
    }

    switch (op) {
    case 0x10u: add(e, TMP0, TMP1); break;
    case 0x11u: subtract(e, TMP0, TMP1); break;
    case 0x12u:
        if (e->arm64)
            a64_bic_rrr32(&e->buf.arm, A64_X2, A64_X2, A64_X3);
        else {
            x64_not32(&e->buf.x64, X64_R9);
            and_regs(e, TMP0, TMP1);
        }
        break;
    case 0x13u: subtract(e, TMP1, TMP0); return TMP1;
    case 0x14u: and_regs(e, TMP0, TMP1); break;
    case 0x15u: or_regs(e, TMP0, TMP1); break;
    case 0x16u:
        or_regs(e, TMP0, TMP1);
        if (e->arm64)
            a64_mvn_rr32(&e->buf.arm, A64_X2, A64_X2);
        else
            x64_not32(&e->buf.x64, X64_R8);
        break;
    case 0x17u: xor_regs(e, TMP0, TMP1); break;
    case 0x18u: case 0x19u: case 0x1au: case 0x1bu: case 0x1cu: case 0x1du: {
        static const uint8_t shifts[] = { 0u, 8u, 16u, 24u, 32u, 31u };
        const uint8_t shift = shifts[op - 0x18u];
        if (e->arm64) {
            a64_smull(&e->buf.arm, A64_X2, A64_X2, A64_X3);
            if (shift)
                a64_lsr_rri64(&e->buf.arm, A64_X2, A64_X2, shift);
        } else {
            x64_movsxd(&e->buf.x64, X64_R8, X64_R8);
            x64_movsxd(&e->buf.x64, X64_R9, X64_R9);
            x64_imul_rr(&e->buf.x64, true, X64_R8, X64_R9);
            if (shift)
                x64_shr_ri64(&e->buf.x64, X64_R8, shift);
        }
        break;
    }
    case 0x52u:
        if (e->arm64) {
            a64_cmp_ri32(&e->buf.arm, A64_X2, 0u);
            a64_cneg32(&e->buf.arm, A64_X2, A64_X2, A64_CC_LT);
        } else {
            x64_mov_rr32(&e->buf.x64, X64_R9, X64_R8);
            x64_neg32(&e->buf.x64, X64_R9);
            x64_test_rr32(&e->buf.x64, X64_R8, X64_R8);
            x64_cmovcc32(&e->buf.x64, X64_CC_S, X64_R8, X64_R9);
        }
        break;
    case 0x54u: case 0x55u: case 0x56u: case 0x57u:
        if (e->arm64) {
            static void (*const shifts[])(a64_buf *, int, int, int) = {
                a64_rorv32, a64_lslv32, a64_asrv32, a64_lsrv32
            };
            shifts[op - 0x54u](&e->buf.arm, A64_X2, A64_X2, A64_X3);
        } else {
            static const int shift_ops[] = { 1, 4, 7, 5 };
            /* Integer kernels have no helper call after using CL. */
            x64_mov_rr32(&e->buf.x64, X64_RCX, X64_R9);
            x64_shift_cl32(&e->buf.x64, shift_ops[op - 0x54u], X64_R8);
        }
        break;
    case 0x58u: compare(e, TMP0, TMP0, TMP1, LT); break;
    case 0x59u: compare(e, TMP0, TMP0, TMP1, LTU); break;
    case 0x5au: compare(e, TMP0, TMP0, TMP1, EQ); break;
    case 0x5cu: case 0x5du:
        if (e->arm64) {
            a64_cmp_rr32(&e->buf.arm, A64_X2, A64_X3);
            a64_csel32(&e->buf.arm, A64_X2, A64_X2, A64_X3,
                       op == 0x5cu ? A64_CC_LT : A64_CC_GT);
        } else {
            x64_cmp_rr32(&e->buf.x64, X64_R8, X64_R9);
            x64_cmovcc32(&e->buf.x64, op == 0x5cu ? X64_CC_G : X64_CC_L, X64_R8, X64_R9);
        }
        break;
    case 0x5eu:
        add(e, TMP0, TMP1);
        mask(e, TMP0, 0xffff0000u);
        break;
    default: return -1;
    }
    return TMP0;
}

static void emit_return(x1_emitter *e, vrd_x1_kernel helper) {
    /* Tail call retains the incoming RISC/latch arguments and the host ABI.
     * Device operations and special arithmetic share their existing helpers. */
    if (e->arm64) {
        if (helper) {
            uint64_t address = (uintptr_t)helper;
            a64_emit(&e->buf.arm, 0xd2800010u | ((uint32_t)(address & 0xffffu) << 5u));
            for (unsigned i = 1u; i < 4u; ++i) {
                address >>= 16u;
                a64_emit(&e->buf.arm, 0xf2800010u | (i << 21u) |
                                     ((uint32_t)(address & 0xffffu) << 5u));
            }
            a64_emit(&e->buf.arm, 0xd61f0200u); /* br x16 */
        } else {
            a64_mov_wi(&e->buf.arm, A64_X0, RDV_OK);
            a64_ret(&e->buf.arm);
        }
    } else if (helper) {
        x64_mov_ri64(&e->buf.x64, X64_RAX, (uintptr_t)helper);
        x64_b(&e->buf.x64, 0xffu);
        x64_modrm_rr(&e->buf.x64, 4, X64_RAX); /* jmp rax */
    } else {
        x64_mov_ri32(&e->buf.x64, X64_RAX, RDV_OK);
        x64_ret(&e->buf.x64);
    }
}

static void emit_pc_relative(x1_emitter *e, size_t base) {
    /* TMP0 is the signed byte offset. Keep the region byte from the base. */
    load(e, TMP1, base);
    add(e, TMP0, TMP1);
    mask(e, TMP0, 0x00ffffffu);
    mask(e, TMP1, 0xff000000u);
    or_regs(e, TMP0, TMP1);
}

static bool emit_alu(x1_emitter *e, unsigned op, bool paired, vrd_x1_kernel *helper) {
    if (op == 0x0fu || op == 0x1fu) {
        *helper = rdv_x1_f2i;
    } else if (op == 0x42u || op == 0x53u) {
        *helper = rdv_x1_seed;
    } else if (op == 0xc4u) {
        *helper = rdv_x1_sort;
    } else if (op >= 0xc0u && op <= 0xc3u) {
        static const uint8_t even_shift[] = { 0u, 16u, 0u, 8u };
        load(e, TMP0, LATCH(a));
        if (even_shift[op - 0xc0u])
            shift_left(e, TMP0, even_shift[op - 0xc0u]);
        if (op != 0xc1u)
            mask(e, TMP0, op == 0xc0u ? 0xffff0000u : 0x00ff0000u);
        store(e, TMP0, LATCH(result));
        load(e, TMP0, LATCH(a));
        if (op == 0xc0u || op == 0xc3u)
            shift_left(e, TMP0, 16u);
        if (op == 0xc2u)
            shift_right(e, TMP0, 8u);
        if (op != 0xc0u)
            mask(e, TMP0, op == 0xc1u ? 0xffff0000u : 0x00ff0000u);
        store(e, TMP0, LATCH(result_odd));
    } else if (op == 0x76u || op == 0x77u) {
        load(e, TMP0, paired ? LATCH(paired_raw) : RAW);
        if (op == 0x76u)
            mask(e, TMP0, 0xffffu);
        else
            shift_left(e, TMP0, 16u);
        store(e, TMP0, paired ? LATCH(result_odd) : LATCH(result));
    } else if (op == 0x0eu || op == 0x1eu || op == 0x2eu || op == 0x3eu) {
        const bool vector = op >= 0x20u;
        load(e, TMP0, LATCH(a));
        load(e, TMP1, LATCH(b));
        compare(e, TMP2, TMP0, TMP1, GT);
        if (vector) {
            load(e, TMP0, LATCH(a_odd));
            load(e, TMP1, LATCH(b_odd));
            compare(e, TMP0, TMP0, TMP1, GT);
            shift_left(e, TMP0, 1u);
            or_regs(e, TMP2, TMP0);
        }
        store_byte(e, TMP2, LATCH(clip_bits));
        immediate(e, TMP0, vector ? 2u : 1u);
        store_byte(e, TMP0, LATCH(clip_count));
        immediate(e, TMP0, 1u);
        store_byte(e, TMP0, LATCH(writes_clip));
    } else {
        const bool vector = (op >= 0x20u && op <= 0x2du) || (op >= 0x30u && op <= 0x3du);
        const unsigned scalar = vector ? op - (op < 0x30u ? 0x10u : 0x20u) : op;
        for (unsigned lane = paired; lane < (vector || paired ? 2u : 1u); ++lane) {
            load(e, TMP0, lane ? LATCH(a_odd) : LATCH(a));
            load(e, TMP1, lane ? LATCH(b_odd) : LATCH(b));
            const int result = emit_scalar(e, scalar);
            if (result < 0)
                return false;
            store(e, result, lane ? LATCH(result_odd) : LATCH(result));
        }
    }
    return true;
}

size_t vrd_emit_x1_kernel(vrd_arch arch, uint8_t *code, size_t capacity, unsigned op, bool paired) {
    x1_emitter e = { .arm64 = arch == VRD_ARCH_ARM64 };
    if (e.arm64)
        e.buf.arm = (a64_buf){ .base = code, .cap = capacity };
    else
        e.buf.x64 = (x64_buf){ .base = code, .cap = capacity };
    vrd_x1_kernel helper = NULL;
    const rdv_class cls = rdv_opcode_info(op)->cls;
    switch (cls) {
    case RDV_IC_ALU:
        if (!emit_alu(&e, op, paired, &helper))
            return 0u;
        break;
    case RDV_IC_LOAD: case RDV_IC_STORE: {
        load(&e, TMP0, RAW);
        shift_right(&e, TMP0, cls == RDV_IC_STORE ? 16u : 8u);
        mask(&e, TMP0, 0xffu);
        const unsigned scale = rdv_x1_memory_scale(op);
        if (scale > 1u)
            shift_left(&e, TMP0, scale == 8u ? 3u : scale == 4u ? 2u : 1u);
        load(&e, TMP1, LATCH(a));
        add(&e, TMP0, TMP1);
        store(&e, TMP0, LATCH(address));
        helper = rdv_x1_finish_address;
        break;
    }
    case RDV_IC_BRANCH:
        load(&e, TMP0, LATCH(a));
        immediate(&e, TMP1, 0u);
        compare(&e, TMP0, TMP0, TMP1, (enum comparison)(op - 0x60u));
        store_byte(&e, TMP0, LATCH(branch_taken));
        load(&e, TMP0, RAW);
        shift_left(&e, TMP0, 8u);
        shift_signed(&e, TMP0, 16u);
        shift_left(&e, TMP0, 2u);
        emit_pc_relative(&e, LATCH(next_pc));
        store(&e, TMP0, LATCH(target));
        break;
    case RDV_IC_JUMP:
        if (op == 0x6du)
            break;
        if (op == 0x6bu || op == 0x6au || op == 0x6eu || op == 0x6fu) {
            immediate(&e, TMP0, 8u);
            emit_pc_relative(&e, LATCH(pc));
            store(&e, TMP0, LATCH(result));
        }
        if (op != 0x6bu) {
            immediate(&e, TMP0, 1u);
            store_byte(&e, TMP0, LATCH(branch_taken));
            if (op == 0x6fu) {
                load(&e, TMP0, LATCH(a));
            } else {
                load(&e, TMP0, RAW);
                shift_left(&e, TMP0, 8u);
                shift_signed(&e, TMP0, 6u);
                if (op == 0x68u || op == 0x6au)
                    emit_pc_relative(&e, LATCH(next_pc));
            }
            store(&e, TMP0, LATCH(target));
        }
        break;
    case RDV_IC_STEP: helper = rdv_graphics_step_x1; break;
    case RDV_IC_FILL: helper = rdv_graphics_fill_x1; break;
    case RDV_IC_DRAW: helper = rdv_graphics_draw_x1; break;
    case RDV_IC_TRIANGLE: helper = rdv_graphics_triangle_x1; break;
    case RDV_IC_SYSTEM: break; /* D captures the SPR operands, X2 performs the write. */
    default: return 0u;
    }
    emit_return(&e, helper);
    return e.arm64 ? (e.buf.arm.overflow ? 0u : e.buf.arm.pos)
                   : (e.buf.x64.overflow ? 0u : e.buf.x64.pos);
}
