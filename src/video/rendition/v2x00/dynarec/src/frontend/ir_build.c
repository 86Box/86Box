/* SPDX-License-Identifier: GPL-2.0-or-later
 * Verite V2200 Basic Block -> Register IR Builder.
 * Handles Seg specialization, exact delay-slot lowering, V2000 triangle
 * shadow mirroring, vector pair ops, multiply-shifts, and self-loop detection.
 */
#include "vrd_ir.h"
#include "rdv2x/issue_pair.h"
#include <string.h>

static bool fetch_guest_word(const vrd_cpu *cpu, uint32_t pc, uint32_t *out) {
    if ((pc & 3u) != 0u)
        return false;
    if (pc <= 0x00fffffcu && cpu->vram && cpu->vram_bytes >= 4u) {
        uint32_t addr = pc;
        if ((size_t)addr + 4u > cpu->vram_bytes) {
            if (!cpu->wrap_local)
                return false;
            addr &= cpu->vram_mask;
        }
        const uint8_t *p = cpu->vram + addr;
        *out = ((uint32_t)p[0] << 24u) | ((uint32_t)p[1] << 16u) |
               ((uint32_t)p[2] << 8u)  | p[3];
        return true;
    }
    if (pc >= VRD_ROM_BASE && cpu->rom) {
        const uint8_t *p = cpu->rom + (pc - VRD_ROM_BASE);
        *out = ((uint32_t)p[0] << 24u) | ((uint32_t)p[1] << 16u) |
               ((uint32_t)p[2] << 8u)  | p[3];
        return true;
    }
    return false;
}

static bool emit_op(vrd_ir_block *b, vrd_ir_node n) {
    if (b->op_count >= VRD_MAX_IR_OPS ||
        (n.dst != VRD_REG_NONE && n.dst >= VRD_IR_REG_LIMIT) ||
        (n.src1 != VRD_REG_NONE && n.src1 >= VRD_IR_REG_LIMIT) ||
        (n.src2 != VRD_REG_NONE && n.src2 >= VRD_IR_REG_LIMIT)) {
        b->overflow = true;
        return false;
    }
    b->ops[b->op_count++] = n;
    return true;
}

static uint16_t resolve_reg_const(uint32_t seg, uint8_t reg) {
    return (uint16_t)rdv_resolve_register(seg, reg);
}

static uint16_t resolve_reg(vrd_ir_block *b, uint8_t reg) {
    if (reg >= 64u && reg <= 127u)
        b->uses_seg = true;
    return resolve_reg_const(b->seg_snapshot, reg);
}

static void note_issue_read(vrd_ir_block *b, unsigned reg) {
    if (b->timed_loads && reg >= 128u) {
        const unsigned index = reg - 128u;
        b->issue_reads[index >> 6u] |= UINT64_C(1) << (index & 63u);
    }
}

/* Materialize a source operand into an IR register (physical GPR 128..255 or temp 256..271). */
static uint16_t lower_read(vrd_ir_block *b, uint8_t reg, uint32_t insn_pc, uint16_t *next_tmp) {
    uint16_t r = resolve_reg(b, reg);
    if (r >= 128u) {
        note_issue_read(b, r);
        return r;
    }
    if (r < 32u) {
        uint16_t t = (*next_tmp)++;
        emit_op(b, (vrd_ir_node){.op = VRD_IR_MOVI, .dst = t, .src1 = VRD_REG_NONE,
                                 .src2 = VRD_REG_NONE, .imm = vrd_constants[r]});
        return t;
    }
    if (r == 56u || r == 57u) {
        uint16_t t = (*next_tmp)++;
        emit_op(b, (vrd_ir_node){.op = VRD_IR_MOVI, .dst = t, .src1 = VRD_REG_NONE,
                                 .src2 = VRD_REG_NONE,
                                 .imm = (r == 56u) ? 0xfffff000u : 0xfffff800u});
        return t;
    }
    if (r == 32u || r == 33u || r == 40u || r == 41u) {
        uint16_t t = (*next_tmp)++;
        uint32_t mode = ((r == 32u || r == 40u) ? 1u : 0u) |
                        ((r == 40u || r == 41u) ? 2u : 0u);
        emit_op(b, (vrd_ir_node){.op = VRD_IR_FIFO_POP, .dst = t, .src1 = VRD_REG_NONE,
                                 .src2 = VRD_REG_NONE, .aux = (uint8_t)b->guest_insns,
                                 .imm = mode, .imm2 = insn_pc});
        return t;
    }
    {
        uint16_t t = (*next_tmp)++;
        emit_op(b, (vrd_ir_node){.op = VRD_IR_READ_SPEC, .dst = t, .src1 = VRD_REG_NONE,
                                 .src2 = VRD_REG_NONE, .imm = r});
        return t;
    }
}

/* Commit a computed value (in val_reg) to destination guest register reg.
 * Returns true if this write changes architectural compile-time keys (Seg/DrawCtl)
 * requiring block termination after the current instruction. */
static bool lower_write(vrd_ir_block *b, uint8_t reg, uint16_t val_reg, uint32_t insn_pc,
                        bool *end_after) {
    uint16_t r = resolve_reg(b, reg);
    if (r < 32u || r == 32u || r == 34u || r == 36u || r == 38u ||
        r == 41u || r == 46u || r == 56u || r == 57u) {
        return true; /* Read-only constant/special register: write ignored */
    }
    if (r >= 128u) {
        if (val_reg != r) {
            emit_op(b, (vrd_ir_node){.op = VRD_IR_MOV, .dst = r, .src1 = val_reg,
                                     .src2 = VRD_REG_NONE});
        }
        if (r >= 128u && r < 176u) {
            /* ALWAYS specialize blocks writing a0..q15 on DrawCtl so a block compiled
             * outside V2000 triangle mode never executes as a wildcard in triangle mode! */
            b->uses_tri_shadow = true;
            if ((b->drawctl_key & 15u) == 11u) {
                emit_op(b, (vrd_ir_node){.op = VRD_IR_TRI_SHADOW, .dst = VRD_REG_NONE,
                                         .src1 = r, .src2 = VRD_REG_NONE, .imm = r});
            }
        }
        return true;
    }
    if (r == 33u) {
        emit_op(b, (vrd_ir_node){.op = VRD_IR_FIFO_PUSH, .dst = VRD_REG_NONE,
                                 .src1 = val_reg, .src2 = VRD_REG_NONE,
                                 .aux = (uint8_t)b->guest_insns, .imm2 = insn_pc});
        return true;
    }
    emit_op(b, (vrd_ir_node){.op = VRD_IR_WRITE_SPEC, .dst = VRD_REG_NONE,
                             .src1 = val_reg, .src2 = VRD_REG_NONE,
                             .imm = r, .imm2 = insn_pc});
    if (r == 35u || r == 40u) {
        b->mutates_keys = true;
        *end_after = true;
    } else if (r == 37u) {
        *end_after = true;
    }
    return true;
}

static uint16_t choose_dst_reg(vrd_ir_block *b, uint8_t dest, uint16_t *next_tmp) {
    uint16_t r = resolve_reg(b, dest);
    if (r >= 128u)
        return r;
    return (*next_tmp)++;
}

static bool emit_alu_core(vrd_ir_block *b, uint8_t base_op, uint16_t dst, uint16_t s_a,
                          bool is_imm, uint16_t s_b, uint32_t imm_val) {
    vrd_ir_node n = {.dst = dst, .src1 = s_a, .src2 = is_imm ? VRD_REG_NONE : s_b,
                     .imm = imm_val};
    switch (base_op) {
    case 0x10: n.op = is_imm ? VRD_IR_ADDI  : VRD_IR_ADD;  break;
    case 0x11: n.op = is_imm ? VRD_IR_SUBI  : VRD_IR_SUB;  break;
    case 0x12: n.op = is_imm ? VRD_IR_ANDNI : VRD_IR_ANDN; break;
    case 0x13: n.op = is_imm ? VRD_IR_SUBFI : VRD_IR_SUBF; break;
    case 0x14: n.op = is_imm ? VRD_IR_ANDI  : VRD_IR_AND;  break;
    case 0x15: n.op = is_imm ? VRD_IR_ORI   : VRD_IR_OR;   break;
    case 0x16: n.op = is_imm ? VRD_IR_NORI  : VRD_IR_NOR;  break;
    case 0x17: n.op = is_imm ? VRD_IR_XORI  : VRD_IR_XOR;  break;
    case 0x18: case 0x19: case 0x1a: case 0x1b: case 0x1c: case 0x1d: {
        static const uint8_t shifts[6] = {0u, 8u, 16u, 24u, 32u, 31u};
        n.op   = is_imm ? VRD_IR_MULI : VRD_IR_MUL;
        n.imm  = shifts[base_op - 0x18u];
        n.imm2 = imm_val;
        break;
    }
    case 0x1e:
        n.op  = is_imm ? VRD_IR_CLIPI : VRD_IR_CLIP;
        n.dst = VRD_REG_NONE;
        break;
    case 0x1f:
        n.op = is_imm ? VRD_IR_F2II : VRD_IR_F2I;
        break;
    default:
        return false;
    }
    return emit_op(b, n);
}

static inline bool is_fifo_pop_reg(uint8_t r) {
    return r == 32u || r == 33u;
}

static inline bool is_fifo_peek_reg(uint8_t r) {
    return r == 40u || r == 41u;
}

static inline bool is_fifo_read_reg(uint8_t r) {
    return is_fifo_pop_reg(r) || is_fifo_peek_reg(r);
}

static uint16_t emit_bswap32_ir(vrd_ir_block *b, uint16_t src, uint16_t *next_tmp) {
    uint16_t dst = (*next_tmp)++;
    emit_op(b, (vrd_ir_node){.op = VRD_IR_BSWAP, .dst = dst, .src1 = src, .src2 = VRD_REG_NONE});
    return dst;
}

/* Match 5-stage pipeline issue order: non-popping reads (including FIFO peek r40/r41)
 * evaluate BEFORE popping FIFO reads (r32/r33); two popping reads evaluate a then b. */
static void lower_read_pair(vrd_ir_block *b, uint8_t reg_a, uint8_t reg_b, uint32_t restart_pc,
                            uint16_t *next_tmp, uint16_t *out_a, uint16_t *out_b) {
    if (is_fifo_pop_reg(reg_a) && !is_fifo_pop_reg(reg_b)) {
        *out_b = lower_read(b, reg_b, restart_pc, next_tmp);
        *out_a = lower_read(b, reg_a, restart_pc, next_tmp);
    } else {
        *out_a = lower_read(b, reg_a, restart_pc, next_tmp);
        *out_b = lower_read(b, reg_b, restart_pc, next_tmp);
    }
}

static uint8_t draw_op_count(uint8_t op) {
    switch (op) {
    case 0xf0u: case 0xf1u: return 2u;
    case 0xf2u: case 0xf3u: return 4u;
    case 0xf8u: case 0xf9u: return 6u;
    case 0xfau: case 0xfbu: return 8u;
    case 0xfcu: case 0xfdu: return 10u;
    default:                return 2u;
    }
}

static void note_graphics_reads(vrd_ir_block *b, const vrd_insn *in) {
    if (!b->timed_loads)
        return;
    const vrd_insn_class cls = in->info->cls;
    unsigned src2 = in->s2, src1 = in->s1, lanes = 1u;
    if (cls == VRD_IC_DRAW) {
        lanes = draw_op_count(in->op);
        const unsigned align = lanes <= 2u ? 2u : lanes <= 4u ? 4u : lanes <= 8u ? 8u : 16u;
        src2 &= ~(align - 1u);
        src1 &= ~(align - 1u);
    } else if (cls == VRD_IC_TRIANGLE || cls == VRD_IC_FILL) {
        const unsigned implicit = cls == VRD_IC_TRIANGLE ? 48u : 16u;
        for (unsigned i = 0u; i < implicit; ++i)
            note_issue_read(b, 128u + i);
        lanes = 2u;
    } else if (in->op >= 0xd8u) {
        lanes = 2u;
    }
    for (unsigned i = 0u; i < lanes; ++i) {
        note_issue_read(b, resolve_reg(b, (uint8_t)(src2 + i)));
        if (i == 0u || cls != VRD_IC_FILL)
            note_issue_read(b, resolve_reg(b, (uint8_t)(src1 + i)));
    }
}

static bool is_key_special_reg(uint8_t r) {
    return r == 35u || r == 37u || r == 40u;
}

static bool gfx_writes_key_reg(const vrd_insn *in) {
    const vrd_insn_class cls = in->info->cls;
    if (cls == VRD_IC_STEP) {
        if (is_key_special_reg(in->d))
            return true;
        return in->op >= 0xd8u && is_key_special_reg((uint8_t)(in->d + 1u));
    }
    if (cls == VRD_IC_TRIANGLE)
        return is_key_special_reg(in->d) || is_key_special_reg((uint8_t)(in->d + 1u));
    if (cls == VRD_IC_FILL)
        return is_key_special_reg(in->d);
    if (cls == VRD_IC_DRAW) {
        const uint8_t count = draw_op_count(in->op);
        const uint8_t align = count <= 2u ? 2u : count <= 4u ? 4u : count <= 8u ? 8u : 16u;
        const uint8_t base = (uint8_t)(in->d & ~(align - 1u));
        for (unsigned i = 0u; i < count; ++i) {
            if (is_key_special_reg((uint8_t)(base + i)))
                return true;
        }
    }
    return false;
}

static bool gfx_touches_phys_reg(uint32_t seg, const vrd_insn *in, uint16_t phys) {
    const vrd_insn_class cls = in->info->cls;
    if (cls == VRD_IC_STEP) {
        const bool vec = in->op >= 0xd8u;
        if (resolve_reg_const(seg, in->d) == phys || resolve_reg_const(seg, in->s2) == phys ||
            resolve_reg_const(seg, in->s1) == phys)
            return true;
        if (vec && (resolve_reg_const(seg, (uint8_t)(in->d + 1u)) == phys ||
                    resolve_reg_const(seg, (uint8_t)(in->s2 + 1u)) == phys ||
                    resolve_reg_const(seg, (uint8_t)(in->s1 + 1u)) == phys))
            return true;
        return false;
    }
    if (cls == VRD_IC_TRIANGLE) {
        if (phys >= 128u && phys < 176u)
            return true; /* Triangle engine implicitly reads a0..q15 */
        return resolve_reg_const(seg, in->d) == phys ||
               resolve_reg_const(seg, (uint8_t)(in->d + 1u)) == phys ||
               resolve_reg_const(seg, in->s2) == phys ||
               resolve_reg_const(seg, (uint8_t)(in->s2 + 1u)) == phys ||
               resolve_reg_const(seg, in->s1) == phys ||
               resolve_reg_const(seg, (uint8_t)(in->s1 + 1u)) == phys;
    }
    if (cls == VRD_IC_FILL) {
        if (phys >= 128u && phys < 144u)
            return true; /* Fill engine implicitly reads a0..a15 */
        return resolve_reg_const(seg, in->d) == phys || resolve_reg_const(seg, in->s2) == phys ||
               resolve_reg_const(seg, (uint8_t)(in->s2 + 1u)) == phys ||
               resolve_reg_const(seg, in->s1) == phys;
    }
    if (cls == VRD_IC_DRAW) {
        const uint8_t count = draw_op_count(in->op);
        const uint8_t align = count <= 2u ? 2u : count <= 4u ? 4u : count <= 8u ? 8u : 16u;
        const uint8_t amask = (uint8_t)~(align - 1u);
        const uint8_t bases[3] = {(uint8_t)(in->d & amask), (uint8_t)(in->s2 & amask),
                                  (uint8_t)(in->s1 & amask)};
        for (unsigned bank = 0u; bank < 3u; ++bank) {
            for (unsigned i = 0u; i < count; ++i) {
                if (resolve_reg_const(seg, (uint8_t)(bases[bank] + i)) == phys)
                    return true;
            }
        }
        return false;
    }
    return false;
}

static void insn_fifo_needs(const vrd_insn *in, uint32_t *pops_out, uint32_t *need_in_out,
                            uint32_t *out_words_out) {
    const vrd_insn_class cls = in->info->cls;
    const uint8_t op = in->op;
    bool rs1 = false, rs2 = false, wd = false;
    uint32_t pops = 0u;
    bool peek = false;

    if (cls == VRD_IC_SYSTEM) {
        if (op == 0x4fu)
            rs2 = true;
        else if (op == 0x5fu)
            rs1 = rs2 = true;
    } else if (cls == VRD_IC_ALU) {
        if (op == 0x76u || op == 0x77u) {
            wd = true;
        } else if (op <= 0x0fu || (op >= 0x40u && op <= 0x4du)) {
            rs2 = true;
            wd = (op != 0x0eu);
        } else if (op == 0x52u || (op >= 0xc0u && op <= 0xc3u)) {
            rs1 = true;
            wd = true;
        } else if (op == 0xc4u) {
            rs1 = rs2 = true;
        } else {
            rs1 = rs2 = true;
            wd = (op != 0x1eu && op != 0x2eu && op != 0x3eu);
        }
    } else if (cls == VRD_IC_LOAD) {
        rs1 = true;
        wd = (op != 0x73u);
    } else if (cls == VRD_IC_STORE) {
        rs1 = rs2 = true;
    } else if (cls == VRD_IC_BRANCH || op == 0x6fu) {
        rs1 = true;
        wd = (op == 0x6fu);
    } else if (op == 0x6bu) {
        wd = true;
    }

    if (rs1) {
        if (is_fifo_pop_reg(in->s1)) pops++;
        else if (is_fifo_peek_reg(in->s1)) peek = true;
    }
    if (rs2) {
        if (is_fifo_pop_reg(in->s2)) pops++;
        else if (is_fifo_peek_reg(in->s2)) peek = true;
    }
    /* The pipeline reserves one extra word for any peek before allowing
     * pops, including the odd-lane peek of a vector-scalar instruction. */
    *pops_out      = pops;
    *need_in_out   = pops + (peek ? 1u : 0u);
    *out_words_out = (wd && in->d == 33u) ? 1u : 0u;
}

/* Lower one non-branch/non-jump instruction (also used for delay slots).
 * restart_pc is in->pc for standalone instructions, or the enclosing branch_pc for delay slots.
 * prechecked means a combined FIFO check verified space.
 * gfx_link identifies a physical GPR link to forward to a graphics delay slot. */
static bool lower_single_insn(const vrd_cpu *cpu, vrd_ir_block *b, const vrd_insn *in,
                              uint32_t restart_pc, bool prechecked, uint16_t gfx_link, bool *end_after,
                              bool *is_graphics_exit) {
    uint16_t next_tmp = VRD_REG_TEMP_BASE + 2u; /* reserve T0/T1 for delay-slot branch capture */
    const uint8_t op = in->op;
    const vrd_insn_class cls = in->info->cls;

    if (!prechecked && cls != VRD_IC_STEP && cls != VRD_IC_DRAW && cls != VRD_IC_FILL &&
        cls != VRD_IC_TRIANGLE) {
        uint32_t pops = 0u, need_in = 0u, need_out = 0u;
        insn_fifo_needs(in, &pops, &need_in, &need_out);
        if (need_in > 1u || (need_in > 0u && need_out > 0u)) {
            emit_op(b, (vrd_ir_node){.op = VRD_IR_FIFO_CHECK, .dst = VRD_REG_NONE,
                                     .src1 = VRD_REG_NONE, .src2 = VRD_REG_NONE,
                                     .aux = (uint8_t)b->guest_insns,
                                     .imm = (need_out << 16u) | need_in,
                                     .imm2 = restart_pc});
        }
    }

    if (cls == VRD_IC_SYSTEM && cpu->spr_write) {
        if (op == 0x4eu) { /* sprii: index = s1, value = imm16 */
            emit_op(b, (vrd_ir_node){.op = VRD_IR_SPR, .dst = VRD_REG_NONE,
                                     .src1 = VRD_REG_NONE, .src2 = VRD_REG_NONE,
                                     .imm = in->s1, .imm2 = in->imm16});
            return true;
        }
        if (op == 0x4fu) { /* spri: index = s1, value = reg[s2] */
            uint16_t val = lower_read(b, in->s2, restart_pc, &next_tmp);
            emit_op(b, (vrd_ir_node){.op = VRD_IR_SPR, .dst = VRD_REG_NONE,
                                     .src1 = VRD_REG_NONE, .src2 = val,
                                     .imm = in->s1});
            return true;
        }
        if (op == 0x5fu) { /* spr: index = reg[s1] & 0xff, value = reg[s2] */
            uint16_t idx = 0u, val = 0u;
            lower_read_pair(b, in->s1, in->s2, restart_pc, &next_tmp, &idx, &val);
            emit_op(b, (vrd_ir_node){.op = VRD_IR_SPR, .dst = VRD_REG_NONE,
                                     .src1 = idx, .src2 = val});
            return true;
        }
    }

    if ((cls == VRD_IC_STEP || cls == VRD_IC_DRAW || cls == VRD_IC_FILL ||
         cls == VRD_IC_TRIANGLE) &&
        cpu->gfx_exec) {
        note_graphics_reads(b, in);
        if (cls == VRD_IC_STEP || cls == VRD_IC_DRAW || cls == VRD_IC_TRIANGLE)
            b->uses_tri_shadow = true;
        emit_op(b, (vrd_ir_node){.op = VRD_IR_GFX_CMD, .dst = gfx_link,
                                 .src1 = VRD_REG_NONE, .src2 = VRD_REG_NONE,
                                 .aux = (uint8_t)b->guest_insns,
                                 .imm = restart_pc, .imm2 = in->raw});
        if (gfx_writes_key_reg(in)) {
            b->mutates_keys = true;
            *end_after = true;
        }
        return true;
    }

    if (cls == VRD_IC_SYSTEM || cls == VRD_IC_STEP || cls == VRD_IC_DRAW ||
        cls == VRD_IC_FILL || cls == VRD_IC_TRIANGLE) {
        emit_op(b, (vrd_ir_node){.op = VRD_IR_GRAPHICS_EXIT, .dst = VRD_REG_NONE,
                                 .src1 = VRD_REG_NONE, .src2 = VRD_REG_NONE,
                                 .imm = in->pc, .imm2 = in->raw});
        *is_graphics_exit = true;
        *end_after = true;
        return true;
    }

    if (cls == VRD_IC_ALU) {
        if (op == 0x76u || op == 0x77u) {
            uint32_t imm = (op == 0x76u) ? (uint32_t)in->imm16 : ((uint32_t)in->imm16 << 16u);
            uint16_t dst = choose_dst_reg(b, in->d, &next_tmp);
            emit_op(b, (vrd_ir_node){.op = VRD_IR_MOVI, .dst = dst, .src1 = VRD_REG_NONE,
                                     .src2 = VRD_REG_NONE, .imm = imm});
            return lower_write(b, in->d, dst, restart_pc, end_after);
        }
        if (op <= 0x0fu) {
            uint16_t sa  = lower_read(b, in->s2, restart_pc, &next_tmp);
            uint16_t dst = (op == 0x0eu) ? VRD_REG_NONE : choose_dst_reg(b, in->d, &next_tmp);
            emit_alu_core(b, (uint8_t)(op + 0x10u), dst, sa, true, VRD_REG_NONE, in->s1);
            if (op != 0x0eu)
                lower_write(b, in->d, dst, restart_pc, end_after);
            return true;
        }
        if (op >= 0x10u && op <= 0x1fu) {
            uint16_t sa = 0u, sb = 0u;
            lower_read_pair(b, in->s2, in->s1, restart_pc, &next_tmp, &sa, &sb);
            uint16_t dst = (op == 0x1eu) ? VRD_REG_NONE : choose_dst_reg(b, in->d, &next_tmp);
            emit_alu_core(b, op, dst, sa, false, sb, 0u);
            if (op != 0x1eu)
                lower_write(b, in->d, dst, restart_pc, end_after);
            return true;
        }
        if ((op >= 0x20u && op <= 0x2eu) || (op >= 0x30u && op <= 0x3eu)) {
            /* Vector pair: even lane (s2, s1) and odd lane (s2+1, s1+1 or scalar s1). */
            const bool is_vs = op >= 0x30u;
            const uint8_t base = (uint8_t)(is_vs ? op - 0x20u : op - 0x10u);
            const bool is_clip = (base == 0x1eu);
            uint16_t sa0 = 0u, sb0 = 0u, sa1 = 0u, sb1 = 0u;
            lower_read_pair(b, in->s2, in->s1, restart_pc, &next_tmp, &sa0, &sb0);
            if (in->s2 == 32u) {
                /* Vector SWFIFO pop (r32): odd lane is unswapped copy of SAME word! */
                sa1 = emit_bswap32_ir(b, sa0, &next_tmp);
            } else {
                sa1 = lower_read(b, (uint8_t)(in->s2 + 1u), restart_pc, &next_tmp);
            }
            if (is_vs) {
                sb1 = sb0;
            } else if (in->s1 == 32u) {
                sb1 = emit_bswap32_ir(b, sb0, &next_tmp);
            } else {
                sb1 = lower_read(b, (uint8_t)(in->s1 + 1u), restart_pc, &next_tmp);
            }
            if (is_clip) {
                emit_alu_core(b, base, VRD_REG_NONE, sa0, false, sb0, 0u);
                emit_alu_core(b, base, VRD_REG_NONE, sa1, false, sb1, 0u);
            } else {
                /* Compute into temps first in case d aliases s1 (for vector-scalar) */
                uint16_t r0 = next_tmp++, r1 = next_tmp++;
                emit_alu_core(b, base, r0, sa0, false, sb0, 0u);
                emit_alu_core(b, base, r1, sa1, false, sb1, 0u);
                lower_write(b, in->d, r0, restart_pc, end_after);
                lower_write(b, (uint8_t)(in->d + 1u), r1, restart_pc, end_after);
            }
            return true;
        }
        if (op >= 0x40u && op <= 0x4du) {
            uint16_t sa  = lower_read(b, in->s2, restart_pc, &next_tmp);
            uint16_t dst = choose_dst_reg(b, in->d, &next_tmp);
            vrd_ir_node n = {.dst = dst, .src1 = sa, .src2 = VRD_REG_NONE};
            switch (op) {
            case 0x40: n.op = VRD_IR_ADDI;    n.imm = (uint32_t)in->s1 << 16u; break;
            case 0x41: n.op = VRD_IR_SUBI;    n.imm = (uint32_t)in->s1 << 16u; break;
            case 0x42: n.op = VRD_IR_SEEDSRI; n.imm = in->s1;                  break;
            case 0x43: n.op = VRD_IR_SUBFI;   n.imm = (uint32_t)in->s1 << 16u; break;
            case 0x44: n.op = VRD_IR_RORI;    n.imm = in->s1 & 31u;            break;
            case 0x45: n.op = VRD_IR_SHLI;    n.imm = in->s1 & 31u;            break;
            case 0x46: n.op = VRD_IR_SARI;    n.imm = in->s1 & 31u;            break;
            case 0x47: n.op = VRD_IR_SHRI;    n.imm = in->s1 & 31u;            break;
            case 0x48: n.op = VRD_IR_SLTI;    n.imm = in->s1;                  break;
            case 0x49: n.op = VRD_IR_SLTUI;   n.imm = in->s1;                  break;
            case 0x4a: n.op = VRD_IR_SEQI;    n.imm = in->s1;                  break;
            case 0x4b: n.op = VRD_IR_ADDI;    n.imm = (uint32_t)in->s1 << 8u;  break;
            case 0x4c: n.op = VRD_IR_MINI;    n.imm = in->s1;                  break;
            case 0x4d: n.op = VRD_IR_MAXI;    n.imm = in->s1;                  break;
            default:   return false;
            }
            emit_op(b, n);
            return lower_write(b, in->d, dst, restart_pc, end_after);
        }
        if (op == 0x52u) { /* abs D, S1 */
            uint16_t sa  = lower_read(b, in->s1, restart_pc, &next_tmp);
            uint16_t dst = choose_dst_reg(b, in->d, &next_tmp);
            emit_op(b, (vrd_ir_node){.op = VRD_IR_ABS, .dst = dst, .src1 = sa, .src2 = VRD_REG_NONE});
            return lower_write(b, in->d, dst, restart_pc, end_after);
        }
        if (op >= 0x53u && op <= 0x5eu) {
            uint16_t sa = 0u, sb = 0u;
            lower_read_pair(b, in->s2, in->s1, restart_pc, &next_tmp, &sa, &sb);
            uint16_t dst = choose_dst_reg(b, in->d, &next_tmp);
            vrd_ir_node n = {.dst = dst, .src1 = sa, .src2 = sb};
            switch (op) {
            case 0x53: n.op = VRD_IR_SEEDSR; break;
            case 0x54: n.op = VRD_IR_ROR;    break;
            case 0x55: n.op = VRD_IR_SHL;    break;
            case 0x56: n.op = VRD_IR_SAR;    break;
            case 0x57: n.op = VRD_IR_SHR;    break;
            case 0x58: n.op = VRD_IR_SLT;    break;
            case 0x59: n.op = VRD_IR_SLTU;   break;
            case 0x5a: n.op = VRD_IR_SEQ;    break;
            case 0x5c: n.op = VRD_IR_MIN;    break;
            case 0x5d: n.op = VRD_IR_MAX;    break;
            case 0x5e: n.op = VRD_IR_AT;     break;
            default:   return false;
            }
            emit_op(b, n);
            return lower_write(b, in->d, dst, restart_pc, end_after);
        }
        if (op >= 0xc0u && op <= 0xc3u) { /* getxy/getyx/getra/getgb: src is S1 */
            uint16_t sa = lower_read(b, in->s1, restart_pc, &next_tmp);
            uint16_t r0 = next_tmp++, r1 = next_tmp++;
            if (op == 0xc0u) {
                emit_op(b, (vrd_ir_node){.op = VRD_IR_ANDI, .dst = r0, .src1 = sa, .src2 = VRD_REG_NONE, .imm = 0xffff0000u});
                emit_op(b, (vrd_ir_node){.op = VRD_IR_SHLI, .dst = r1, .src1 = sa, .src2 = VRD_REG_NONE, .imm = 16u});
            } else if (op == 0xc1u) {
                emit_op(b, (vrd_ir_node){.op = VRD_IR_SHLI, .dst = r0, .src1 = sa, .src2 = VRD_REG_NONE, .imm = 16u});
                emit_op(b, (vrd_ir_node){.op = VRD_IR_ANDI, .dst = r1, .src1 = sa, .src2 = VRD_REG_NONE, .imm = 0xffff0000u});
            } else if (op == 0xc2u) {
                emit_op(b, (vrd_ir_node){.op = VRD_IR_ANDI, .dst = r0, .src1 = sa, .src2 = VRD_REG_NONE, .imm = 0x00ff0000u});
                emit_op(b, (vrd_ir_node){.op = VRD_IR_SHRI, .dst = r1, .src1 = sa, .src2 = VRD_REG_NONE, .imm = 8u});
                emit_op(b, (vrd_ir_node){.op = VRD_IR_ANDI, .dst = r1, .src1 = r1, .src2 = VRD_REG_NONE, .imm = 0x00ff0000u});
            } else {
                emit_op(b, (vrd_ir_node){.op = VRD_IR_SHLI, .dst = r0, .src1 = sa, .src2 = VRD_REG_NONE, .imm = 8u});
                emit_op(b, (vrd_ir_node){.op = VRD_IR_ANDI, .dst = r0, .src1 = r0, .src2 = VRD_REG_NONE, .imm = 0x00ff0000u});
                emit_op(b, (vrd_ir_node){.op = VRD_IR_SHLI, .dst = r1, .src1 = sa, .src2 = VRD_REG_NONE, .imm = 16u});
                emit_op(b, (vrd_ir_node){.op = VRD_IR_ANDI, .dst = r1, .src1 = r1, .src2 = VRD_REG_NONE, .imm = 0x00ff0000u});
            }
            lower_write(b, in->d, r0, restart_pc, end_after);
            lower_write(b, (uint8_t)(in->d + 1u), r1, restart_pc, end_after);
            return true;
        }
        if (op == 0xc4u) { /* sort S3(d), S2, S1 */
            uint16_t p1 = resolve_reg(b, in->s1);
            uint16_t p2 = resolve_reg(b, in->s2);
            uint16_t p3 = resolve_reg(b, in->d);
            uint16_t v1 = lower_read(b, in->s1, restart_pc, &next_tmp);
            uint16_t v2 = lower_read(b, in->s2, restart_pc, &next_tmp);
            uint16_t v3 = lower_read(b, in->d,  restart_pc, &next_tmp);
            uint32_t packed = (uint32_t)(p1 & 255u) | ((uint32_t)(p2 & 255u) << 8u) |
                              ((uint32_t)(p3 & 255u) << 16u);
            emit_op(b, (vrd_ir_node){.op = VRD_IR_SORT, .dst = v3, .src1 = v1, .src2 = v2,
                                     .imm = packed});
            b->mutates_keys = true;
            *end_after = true; /* sort mutates Seg! */
            return true;
        }
        return false;
    }

    if (cls == VRD_IC_LOAD) {
        uint16_t base = lower_read(b, in->s1, restart_pc, &next_tmp);
        if (op == 0x73u) { /* pre */
            const bool timed = cpu->timed_prefetch != NULL;
            emit_op(b, (vrd_ir_node){.op = timed ? VRD_IR_PREFETCH_TIMED : VRD_IR_PREFETCH,
                                     .dst = VRD_REG_NONE,
                                     .src1 = base, .src2 = VRD_REG_NONE,
                                     .aux = (uint8_t)b->guest_insns,
                                     .imm = (uint32_t)in->s2 * 8u, .imm2 = restart_pc});
            *end_after = timed;
            return true;
        }
        if (op == 0x74u || op == 0x75u) { /* lv / lvra: 8-byte aligned pair */
            uint32_t off = (uint32_t)in->s2 * 8u;
            uint16_t aligned = next_tmp++;
            uint16_t r0 = next_tmp++, r1 = next_tmp++;
            emit_op(b, (vrd_ir_node){.op = VRD_IR_ANDI, .dst = aligned, .src1 = base,
                                     .src2 = VRD_REG_NONE, .imm = ~7u});
            emit_op(b, (vrd_ir_node){.op = VRD_IR_LOAD, .dst = r0, .src1 = aligned,
                                     .src2 = VRD_REG_NONE, .aux = 4u, .imm = off});
            emit_op(b, (vrd_ir_node){.op = VRD_IR_LOAD, .dst = r1, .src1 = aligned,
                                     .src2 = VRD_REG_NONE, .aux = 4u, .imm = off + 4u});
            if (op == 0x75u) {
                emit_op(b, (vrd_ir_node){.op = VRD_IR_PREFETCH, .dst = VRD_REG_NONE,
                                         .src1 = aligned, .src2 = VRD_REG_NONE, .imm = off + 8u});
            }
            lower_write(b, in->d, r0, restart_pc, end_after);
            lower_write(b, (uint8_t)(in->d + 1u), r1, restart_pc, end_after);
            return true;
        }
        {
            uint8_t width = (op == 0x70u) ? 1u : (op == 0x71u) ? 2u : 4u;
            uint16_t dst  = choose_dst_reg(b, in->d, &next_tmp);
            emit_op(b, (vrd_ir_node){.op = VRD_IR_LOAD, .dst = dst, .src1 = base,
                                     .src2 = VRD_REG_NONE, .aux = width,
                                     .imm = (uint32_t)in->s2 * width});
            return lower_write(b, in->d, dst, restart_pc, end_after);
        }
    }

    if (cls == VRD_IC_STORE) {
        uint16_t base = 0u, val = 0u;
        lower_read_pair(b, in->s1, in->s2, restart_pc, &next_tmp, &base, &val);
        if (op == 0x7cu) { /* sv: 8-byte aligned pair */
            uint16_t val1 = lower_read(b, (uint8_t)(in->s2 + 1u), restart_pc, &next_tmp);
            uint16_t aligned = next_tmp++;
            uint32_t off  = (uint32_t)in->d * 8u;
            emit_op(b, (vrd_ir_node){.op = VRD_IR_ANDI, .dst = aligned, .src1 = base,
                                     .src2 = VRD_REG_NONE, .imm = ~7u});
            emit_op(b, (vrd_ir_node){.op = VRD_IR_STORE, .dst = VRD_REG_NONE,
                                     .src1 = aligned, .src2 = val, .aux = 4u,
                                     .imm = off});
            emit_op(b, (vrd_ir_node){.op = VRD_IR_STORE, .dst = VRD_REG_NONE,
                                     .src1 = aligned, .src2 = val1, .aux = 4u,
                                     .imm = off + 4u});
            return true;
        }
        if (op >= 0x7du && op <= 0x7fu) { /* sy / scr / scb */
            emit_op(b, (vrd_ir_node){.op = VRD_IR_STORE_YUV, .dst = VRD_REG_NONE,
                                     .src1 = base, .src2 = val, .aux = op,
                                     .imm = (uint32_t)in->d * 8u});
            return true;
        }
        {
            uint8_t width = (op == 0x78u) ? 1u : (op == 0x79u) ? 2u : 4u;
            emit_op(b, (vrd_ir_node){.op = VRD_IR_STORE, .dst = VRD_REG_NONE,
                                     .src1 = base, .src2 = val, .aux = width,
                                     .imm = (uint32_t)in->d * width});
            return true;
        }
    }

    if (cls == VRD_IC_JUMP && op == 0x6bu) { /* getpc: no delay slot */
        uint32_t link = vrd_pc_next(vrd_pc_next(in->pc));
        uint16_t dst  = choose_dst_reg(b, in->d, &next_tmp);
        emit_op(b, (vrd_ir_node){.op = VRD_IR_MOVI, .dst = dst, .src1 = VRD_REG_NONE,
                                 .src2 = VRD_REG_NONE, .imm = link});
        return lower_write(b, in->d, dst, in->pc, end_after);
    }

    return false;
}

static bool is_graphics_insn(const vrd_insn *in) {
    return in->info->cls == VRD_IC_STEP || in->info->cls == VRD_IC_FILL ||
           in->info->cls == VRD_IC_DRAW || in->info->cls == VRD_IC_TRIANGLE;
}

/* Return true only if an instruction requires exact 5-stage pipeline fallback
 * (undefined ops, graphics ops without bound fast-mode callbacks, illegal register
 * alignment/special constraints that raise RDV_ERR_ALIGNMENT in the 5-stage core). */
static bool insn_needs_fallback(const vrd_lowering_mode *mode, const vrd_insn *in) {
    const vrd_insn_class cls = in->info->cls;
    const uint8_t op = in->op;
    const bool tri_mode = (mode->drawctl & 15u) == 11u;

    if (cls == VRD_IC_UNDEF)
        return true;

    if (mode->profile) {
        const rvux_risc_config *risc = &mode->profile->risc;
        const rvux_operation *timing = &risc->opcode[op];
        const uint32_t hazards = risc->hazard_rules & risc->hazard_overrides;
        if (timing->disabled || timing->latency || timing->odd_latency || timing->resources)
            return true;
        /* Launch waits for ordinary ALU ops stay local to the issue slot.
         * Control transfers and vector timing can affect younger stages. */
        if (timing->launch_clocks &&
            (cls != VRD_IC_ALU || in->info->is_vector || timing->launch_clocks > 32u))
            return true;
        if ((op == 0x42u || op == 0x53u) && !mode->has_seed)
            return true;
        if ((op == 0x0fu || op == 0x1fu) && risc->float_to_int == RVUX_INTEGER_STRICT)
            return true;
        if ((mode->strict_memory_bounds || (hazards & RVUX_HAZARD_MEMORY_ALIGNMENT)) &&
            (cls == VRD_IC_LOAD || cls == VRD_IC_STORE))
            return true;
        if (is_graphics_insn(in) || cls == VRD_IC_SYSTEM) {
            const rvux_pixel_operation *pixel = &mode->profile->pixel.opcode[op];
            if (pixel->disabled || pixel->startup_wait || pixel->beat_clocks ||
                (hazards & (RVUX_HAZARD_GRAPHICS_ISSUE | RVUX_HAZARD_STEP_OPERANDS |
                            RVUX_HAZARD_SPR_INDEX)))
                return true;
        }
    }

    /* A bound callback can schedule, stall or reject a hint. Preserve
     * that path even if the native block would otherwise only record it. */
    if ((op == 0x73u || op == 0x75u) && mode->prefetch_requires_interpreter)
        return true;

    /* A rejected fabric request must not replay a special-register read. */
    if (op == 0x73u && mode->timed_prefetch && in->s1 >= 32u && in->s1 < 64u)
        return true;

    if (cls == VRD_IC_SYSTEM)
        return !mode->has_spr || (op != 0x4eu && op != 0x4fu && op != 0x5fu);

    if (cls == VRD_IC_STEP) {
        const bool tri_z_clear = mode->allow_tri_z_clear && in->raw == 0xd6000000u;
        if (!mode->has_graphics || (tri_mode && !tri_z_clear))
            return true;
        if (op >= 0xd8u && (((in->d | in->s2 | in->s1) & 1u) ||
                            (in->d >= 32u && in->d < 64u)))
            return true;
        return false;
    }

    if (cls == VRD_IC_TRIANGLE)
        return !mode->has_graphics || !tri_mode || ((in->d | in->s2 | in->s1) & 1u) != 0u;

    if (cls == VRD_IC_DRAW)
        return !mode->has_graphics || tri_mode;

    if (cls == VRD_IC_FILL) {
        if (!mode->has_graphics)
            return true;
        /* Architectural FILL alignment/FIFO operand legality (pipeline.c) */
        if ((in->s2 & 1u) != 0u || is_fifo_read_reg(in->s2) ||
            is_fifo_read_reg((uint8_t)(in->s2 + 1u)) || is_fifo_read_reg(in->s1) ||
            is_fifo_read_reg(in->d))
            return true;
        return false;
    }

    if (cls == VRD_IC_ALU) {
        if (op == 0xc4u) { /* sort requires all 3 operands to be GPRs (>= 64) */
            if (in->d < 64u || in->s2 < 64u || in->s1 < 64u)
                return true;
        } else if (op >= 0xc0u && op <= 0xc3u) {
            if ((in->d & 1u) != 0u || in->d < 64u)
                return true;
        } else if ((op >= 0x20u && op <= 0x2eu) || (op >= 0x30u && op <= 0x3eu)) {
            const bool is_clip = (op == 0x2eu || op == 0x3eu);
            if ((in->s2 & 1u) != 0u)
                return true;
            if (!is_clip && ((in->d & 1u) != 0u || (in->d >= 32u && in->d < 64u)))
                return true;
            if (op < 0x30u && (in->s1 & 1u) != 0u)
                return true;
        }
    } else if (op == 0x74u || op == 0x75u) { /* lv / lvra: even GPR dest >= 64 */
        if ((in->d & 1u) != 0u || in->d < 64u)
            return true;
    } else if (op == 0x7cu) { /* sv: even GPR value >= 64 */
        if ((in->s2 & 1u) != 0u || in->s2 < 64u)
            return true;
    }

    return false;
}

static bool writes_link(const vrd_insn *in) {
    return in->op == 0x6au || in->op == 0x6eu || (in->op == 0x6fu && in->d >= 32u);
}

static uint8_t link_register(const vrd_insn *in) {
    return (in->op == 0x6au || in->op == 0x6eu) ? 254u : in->d;
}

bool vrd_ir_can_lower(const vrd_lowering_mode *mode, const vrd_insn *in, const vrd_insn *slot) {
    if (insn_needs_fallback(mode, in))
        return false;
    if (!in->info->has_delay_slot)
        return true;
    if (!slot || slot->info->has_delay_slot || slot->op == 0x6du || insn_needs_fallback(mode, slot))
        return false;
    if (slot->op == 0x6bu && mode->profile &&
        !(mode->profile->risc.delay_slot_rules & RVUX_SLOT_GETPC))
        return false;
    if (mode->timed_prefetch && slot->op == 0x73u) {
        /* Replay is safe if the branch only reads ordinary registers and
         * any link can be committed after the hint is accepted. */
        if ((in->info->cls == VRD_IC_BRANCH || in->op == 0x6fu) &&
            in->s1 >= 32u && in->s1 < 64u)
            return false;
        if (writes_link(in)) {
            const uint16_t link = resolve_reg_const(mode->seg, link_register(in));
            return link >= 128u && link != resolve_reg_const(mode->seg, slot->s1);
        }
        return true;
    }
    if (in->op == 0x6fu && is_key_special_reg(in->d)) {
        /* Commit the link after the slot only if its operands and result
         * are independent of the link. Leave timing-sensitive Seg operands,
         * triangle shadow writes and Flag links to the pipeline. */
        if ((in->d != 35u && in->d != 40u) || slot->info->cls != VRD_IC_ALU ||
            slot->op == 0xc4u || (slot->d >= 32u && slot->d < 64u))
            return false;
        if (in->d == 35u) {
            const uint8_t operands[] = {slot->d, slot->s1, slot->s2};
            for (unsigned i = 0; i < sizeof(operands); ++i)
                if (operands[i] == 35u || (operands[i] >= 64u && operands[i] < 128u))
                    return false;
            return true;
        }
        return slot->d < 32u || resolve_reg_const(mode->seg, slot->d) >= 176u;
    }
    if (!is_graphics_insn(slot))
        return true;

    /* Peeks leave the FIFO intact if the graphics command rejects. Pops and
     * output writes need the pipeline because the command can refill the FIFO. */
    uint32_t pops, need_in, need_out;
    insn_fifo_needs(in, &pops, &need_in, &need_out);
    if (pops || need_out)
        return false;
    if (writes_link(in)) {
        const uint16_t link = resolve_reg_const(mode->seg, link_register(in));
        /* Ordinary GPRs can be rolled back. A disjoint triangle-bank link
         * can still be committed afterward without copying shadow state. */
        return link >= 176u || (link >= 128u && !gfx_touches_phys_reg(mode->seg, slot, link));
    }
    return true;
}

/* Rev B §2.4: a load's next issue slot waits one clock when it needs a
 * loaded GPR. Ordinary issue clocks stay in the prefix accounting, so a
 * retry at a FIFO or graphics exit only charges completed issue slots. */
static unsigned launch_clocks(const rvux_profile *profile, unsigned opcode) {
    const unsigned configured = profile ? profile->risc.opcode[opcode].launch_clocks : 0u;
    return configured ? configured : 1u + rdv_vector_multiply(opcode);
}

static void account_issue(vrd_ir_block *b, const rvux_profile *profile, const vrd_insn *in, unsigned first,
                          unsigned count, unsigned first_op) {
    unsigned clocks = 1u;
    if (b->timed_loads) {
        if (first == 0u)
            memcpy(b->entry_reads, b->issue_reads, sizeof(b->entry_reads));
        if (vrd_load_use_conflict(b->load_at[first], b->issue_reads))
            ++clocks;
        if (in->info->cls == VRD_IC_LOAD && in->op != 0x73u && in->d >= 64u) {
            const uint16_t dest = resolve_reg(b, in->d);
            b->load_at[first + count] = dest | (in->info->is_vector ? VRD_LOAD_PAIR : 0u);
        }
    }
    /* Native blocks settle their issue clocks at exit. Timer accesses
     * inside the block need the clocks before their own issue slot. */
    const unsigned phase = b->guest_cycles + clocks - 1u;
    for (unsigned i = first_op; i < b->op_count; ++i) {
        vrd_ir_node *op = &b->ops[i];
        if ((op->op == VRD_IR_READ_SPEC || op->op == VRD_IR_WRITE_SPEC) && op->imm == 39u) {
            op->aux = (uint8_t)phase;
            op->imm2 = first;  /* instruction index for the fetch wait */
            b->has_timer = true;
        }
    }
    /* Vector multiply launches the odd lane on the second clock. Its
     * own operands, including Timer, were read before that extra clock. */
    b->guest_cycles += clocks - 1u + launch_clocks(profile, in->op);
    for (unsigned i = 1u; i <= count; ++i)
        b->cycles_at[first + i] = (uint8_t)b->guest_cycles;
}

bool vrd_ir_build(const vrd_cpu *cpu, uint32_t start_pc, bool hot_smc_page,
                  unsigned max_insns, vrd_ir_block *out) {
    uint32_t pc = start_pc;
    if (max_insns > VRD_MAX_BLOCK_INSNS)
        max_insns = VRD_MAX_BLOCK_INSNS;
    if (hot_smc_page && max_insns > 8u)
        max_insns = 8u;
    memset(out, 0, sizeof(*out));
    out->start_pc      = start_pc;
    out->seg_snapshot  = cpu->seg & 0x7777u;
    out->drawctl_key   = cpu->drawctl & 0x400fu;
    out->smc_sensitive = hot_smc_page;
    out->timed_loads   = cpu->vram_timing != NULL;
    out->zero_seed_index = cpu->profile ? cpu->profile->risc.zero_seed_index : VRD_SEED_ROM_WORDS / 2u;
    out->unsigned_seed_shift = cpu->profile && cpu->profile->risc.seed_shift == RVUX_SEED_SHIFT_UNSIGNED;
    out->cond_reg      = VRD_REG_NONE;
    const vrd_lowering_mode mode = {
        .seg = cpu->seg, .drawctl = cpu->drawctl,
        .profile = cpu->profile, .has_seed = cpu->seed_rom != NULL,
        .strict_memory_bounds = cpu->strict_memory_bounds,
        .has_spr = cpu->spr_write != NULL, .has_graphics = cpu->gfx_exec != NULL,
        .allow_tri_z_clear = cpu->allow_tri_z_clear,
        .prefetch_requires_interpreter = cpu->prefetch_requires_interpreter,
        .timed_prefetch = cpu->timed_prefetch != NULL
    };

    for (uint32_t count = 0u; count < max_insns; ++count) {
        uint32_t raw;
        vrd_insn in;
        if (out->op_count + 36u >= VRD_MAX_IR_OPS)
            break;
        if (!fetch_guest_word(cpu, pc, &raw)) {
            if (count == 0u)
                return false;
            break;
        }
        if (!vrd_decode(pc, raw, &in)) {
            if (count == 0u)
                return false;
            break;
        }

        const vrd_insn_class cls = in.info->cls;
        const uint8_t op = in.op;
        if (insn_needs_fallback(&mode, &in) ||
            out->guest_cycles + launch_clocks(mode.profile, op) + 2u > UINT8_MAX)
            break;
        const unsigned first_op = out->op_count;
        const unsigned first = out->guest_insns;
        out->issue_reads[0] = out->issue_reads[1] = 0u;

        if (cls == VRD_IC_JUMP && op == 0x6du) { /* HALT: no delay slot */
            out->guest_insns++;
            out->guest_cycles++;
            out->cycles_at[out->guest_insns] = (uint8_t)out->guest_cycles;
            out->end_pc = vrd_pc_next(pc);
            emit_op(out, (vrd_ir_node){.op = VRD_IR_HALT, .dst = VRD_REG_NONE,
                                       .src1 = VRD_REG_NONE, .src2 = VRD_REG_NONE,
                                       .imm = out->end_pc});
            out->term = VRD_TERM_HALT;
            return true;
        }

        if (cls == VRD_IC_BRANCH || (cls == VRD_IC_JUMP && in.info->has_delay_slot)) {
            if (count && max_insns - count < 2u)
                break;
            uint32_t delay_pc = vrd_pc_next(pc);
            uint32_t delay_raw;
            vrd_insn delay_in;
            bool dummy_end = false, delay_gfx = false;
            uint16_t cap_tmp = VRD_REG_TEMP_BASE; /* T0 captures branch cond / jmprl target */

            if (!fetch_guest_word(cpu, delay_pc, &delay_raw) ||
                !vrd_decode(delay_pc, delay_raw, &delay_in)) {
                if (count == 0u)
                    return false;
                break;
            }
            if (!vrd_ir_can_lower(&mode, &in, &delay_in)) {
                if (!count)
                    return false;
                break;
            }

            const uint8_t link_reg = link_register(&in);
            if (out->guest_cycles + launch_clocks(mode.profile, op) +
                launch_clocks(mode.profile, delay_in.op) + 2u > UINT8_MAX)
                break;
            const bool slot_is_gfx = is_graphics_insn(&delay_in);
            const bool slot_is_timed_prefetch = mode.timed_prefetch && delay_in.op == 0x73u;
            uint16_t gfx_link = VRD_REG_NONE;
            if (slot_is_gfx && writes_link(&in)) {
                /* A disjoint link can still be deferred. The slot's aliases
                 * can depend on the current Seg, even for a direct link. */
                out->uses_seg = true;
                const uint16_t phys = resolve_reg(out, link_reg);
                if (phys >= 176u && gfx_touches_phys_reg(mode.seg, &delay_in, phys))
                    gfx_link = phys;
            }
            const bool defer_link = writes_link(&in) &&
                (slot_is_gfx || slot_is_timed_prefetch ||
                 (op == 0x6fu && (link_reg == 35u || link_reg == 40u)));
            if (slot_is_timed_prefetch && writes_link(&in))
                out->uses_seg = true; /* Link/base disjointness may depend on Seg. */
            uint32_t br_pops = 0u, br_need = 0u, br_out = 0u;
            uint32_t slot_pops = 0u, slot_need = 0u, slot_out = 0u;
            insn_fifo_needs(&in, &br_pops, &br_need, &br_out);
            if (!slot_is_gfx)
                insn_fifo_needs(&delay_in, &slot_pops, &slot_need, &slot_out);

            /* 0. Atomic combined FIFO pre-check covering BOTH branch and delay slot!
             * Exact requirement: branch needs br_need words and consumes br_pops,
             * leaving (in_size - br_pops) words for the delay slot's slot_need. */
            bool slot_prechecked = false;
            if (!slot_is_gfx || br_need) {
                uint32_t after_br = br_pops + slot_need;
                uint32_t total_in = br_need > after_br ? br_need : after_br;
                uint32_t total_out = br_out + slot_out;
                if (total_in > 0u || total_out > 0u) {
                    emit_op(out, (vrd_ir_node){.op = VRD_IR_FIFO_CHECK, .dst = VRD_REG_NONE,
                                               .src1 = VRD_REG_NONE, .src2 = VRD_REG_NONE,
                                               .aux = (uint8_t)out->guest_insns,
                                               .imm = (total_out << 16u) | total_in,
                                               .imm2 = pc});
                    slot_prechecked = true;
                }
            }

            /* 1. Capture branch condition / jmprl target BEFORE delay slot runs! */
            const uint32_t link_pc = vrd_pc_next(delay_pc);
            if (cls == VRD_IC_BRANCH) {
                uint16_t sr = lower_read(out, in.s1, pc, &cap_tmp);
                if (sr != VRD_REG_TEMP_BASE) {
                    emit_op(out, (vrd_ir_node){.op = VRD_IR_MOV, .dst = VRD_REG_TEMP_BASE,
                                               .src1 = sr, .src2 = VRD_REG_NONE});
                }
                out->cond_reg  = VRD_REG_TEMP_BASE;
                out->branch_op = op;
                out->target_pc = vrd_pc_rel(delay_pc, vrd_sext16((uint16_t)(raw >> 8u)));
                out->fallthrough_pc = vrd_pc_next(delay_pc);
                out->term = VRD_TERM_BRANCH_COND;
            } else {
                if (op == 0x6fu) {
                    uint16_t sr = lower_read(out, in.s1, pc, &cap_tmp);
                    if (sr != VRD_REG_TEMP_BASE) {
                        emit_op(out, (vrd_ir_node){.op = VRD_IR_MOV, .dst = VRD_REG_TEMP_BASE,
                                                   .src1 = sr, .src2 = VRD_REG_NONE});
                    }
                    out->cond_reg = VRD_REG_TEMP_BASE;
                    out->term     = VRD_TERM_JUMP_INDIRECT;
                    if (!defer_link) {
                        uint16_t ltmp = VRD_REG_TEMP_BASE + 1u;
                        emit_op(out, (vrd_ir_node){.op = VRD_IR_MOVI, .dst = ltmp,
                                                   .src1 = VRD_REG_NONE, .src2 = VRD_REG_NONE,
                                                   .imm = link_pc});
                        lower_write(out, in.d, ltmp, pc, &dummy_end);
                    }
                } else {
                    int32_t off = vrd_sext24(in.imm24);
                    out->target_pc = (op == 0x68u || op == 0x6au)
                                         ? vrd_pc_rel(delay_pc, off)
                                         : (uint32_t)((int64_t)off * 4);
                    out->term = VRD_TERM_JUMP_DIRECT;
                    if ((op == 0x6au || op == 0x6eu) && !defer_link) {
                        uint16_t ltmp = VRD_REG_TEMP_BASE + 1u;
                        emit_op(out, (vrd_ir_node){.op = VRD_IR_MOVI, .dst = ltmp,
                                                   .src1 = VRD_REG_NONE, .src2 = VRD_REG_NONE,
                                                   .imm = link_pc});
                        lower_write(out, 254u, ltmp, pc, &dummy_end);
                    }
                }
            }

            account_issue(out, mode.profile, &in, first, 1u, first_op);
            out->issue_reads[0] = out->issue_reads[1] = 0u;
            const unsigned slot_op = out->op_count;
            /* 2. Lower delay slot instruction (pass branch `pc` as restart_pc!) */
            if (!lower_single_insn(cpu, out, &delay_in, pc, slot_prechecked, gfx_link, &dummy_end, &delay_gfx))
                return false;

            /* 3. Commit deferred links only after the slot has succeeded. */
            if (defer_link && gfx_link == VRD_REG_NONE) {
                uint16_t ltmp = VRD_REG_TEMP_BASE + 1u;
                emit_op(out, (vrd_ir_node){.op = VRD_IR_MOVI, .dst = ltmp,
                                           .src1 = VRD_REG_NONE, .src2 = VRD_REG_NONE,
                                           .imm = link_pc});
                lower_write(out, link_reg, ltmp, pc, &dummy_end);
            }

            account_issue(out, mode.profile, &delay_in, first + 1u, 1u, slot_op);
            out->guest_insns  += 2u;
            out->end_pc        = vrd_pc_next(delay_pc);

            /* Recognize tight self-loops (target == start_pc, no Seg/DrawCtl mutation in slot) */
            if (!hot_smc_page && !dummy_end && !delay_gfx && !slot_is_gfx &&
                delay_in.info->cls != VRD_IC_STORE &&
                (out->term == VRD_TERM_BRANCH_COND || out->term == VRD_TERM_JUMP_DIRECT) &&
                out->target_pc == out->start_pc) {
                out->has_self_loop = true;
            }
            return true;
        }

        bool end_after = false, is_gfx = false;
        vrd_insn odd;
        bool pair = false;
        const uint32_t first_regs = rdv_pair_alu_registers(raw, mode.seg);
        if (max_insns > 1u && first_regs &&
            (!mode.profile || (mode.profile->risc.issue_width > 1u &&
                               !mode.profile->risc.opcode[op].launch_clocks))) {
            const uint32_t next_pc = vrd_pc_next(pc);
            uint32_t next_word;
            pair = fetch_guest_word(cpu, next_pc, &next_word) &&
                   rdv_independent_alu_pair(raw, next_word, first_regs,
                                            rdv_pair_alu_registers(next_word, mode.seg)) &&
                   vrd_decode(next_pc, next_word, &odd) &&
                   (!mode.profile || (!insn_needs_fallback(&mode, &odd) &&
                                      !mode.profile->risc.opcode[odd.op].launch_clocks));
            if (pair && max_insns - count < 2u)
                break; /* Recompile the full pair at the next block entry. */
        }
        if (!lower_single_insn(cpu, out, &in, in.pc, false, VRD_REG_NONE, &end_after, &is_gfx))
            return false;
        out->guest_insns++;
        pc = vrd_pc_next(pc);
        if (pair) {
            if (!lower_single_insn(cpu, out, &odd, odd.pc, false, VRD_REG_NONE, &end_after, &is_gfx))
                return false;
            out->guest_insns++;
            pc = vrd_pc_next(pc);
            ++count;
        }
        account_issue(out, mode.profile, &in, first, pair ? 2u : 1u, first_op);
        out->end_pc = pc;

        /* Stores and graphics callbacks can overwrite later instructions in this
         * block. A branch's delay slot uses its normal terminator to commit instead. */
        if (cls == VRD_IC_STORE || cls == VRD_IC_FILL || cls == VRD_IC_DRAW ||
            cls == VRD_IC_TRIANGLE || cls == VRD_IC_SYSTEM) {
            emit_op(out, (vrd_ir_node){.op = VRD_IR_SMC_CHECK, .dst = VRD_REG_NONE,
                                       .src1 = VRD_REG_NONE, .src2 = VRD_REG_NONE,
                                       .aux = (uint8_t)out->guest_insns, .imm = pc});
        }

        if (is_gfx) {
            out->term = VRD_TERM_EXIT_HELPER;
            out->fallthrough_pc = pc;
            return true;
        }
        if (end_after) {
            out->term = VRD_TERM_FALLTHROUGH;
            out->fallthrough_pc = pc;
            return true;
        }
    }

    out->term = VRD_TERM_FALLTHROUGH;
    out->fallthrough_pc = pc;
    return out->guest_insns > 0u;
}
