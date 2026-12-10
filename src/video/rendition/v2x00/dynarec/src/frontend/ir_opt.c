/* SPDX-License-Identifier: GPL-2.0-or-later
 * Mid-level IR Optimization Passes:
 *   1. Local constant propagation & folding (including Verite %0..%31 constants)
 *   2. Algebraic strength reduction (add 0, mul pow2, mov self, xor self -> 0)
 *   3. Register access frequency profiling for multi-GPR host register allocation
 */
#include "vrd_ir.h"
#include <string.h>

static uint32_t ror32(uint32_t v, unsigned s) {
    s &= 31u;
    return s ? ((v >> s) | (v << (32u - s))) : v;
}

static uint32_t asr32(uint32_t v, unsigned s) {
    s &= 31u;
    return (uint32_t)((int32_t)v >> s);
}

static bool is_pow2(uint32_t v, unsigned *shift_out) {
    if (!v || (v & (v - 1u)) != 0u)
        return false;
    unsigned s = 0u;
    while ((v >> s) != 1u)
        ++s;
    *shift_out = s;
    return true;
}

static bool op_is_pure_alu(vrd_ir_op op) {
    switch (op) {
    case VRD_IR_MOV:   case VRD_IR_MOVI:
    case VRD_IR_ADD:   case VRD_IR_ADDI:
    case VRD_IR_SUB:   case VRD_IR_SUBI:
    case VRD_IR_SUBF:  case VRD_IR_SUBFI:
    case VRD_IR_AND:   case VRD_IR_ANDI:
    case VRD_IR_ANDN:  case VRD_IR_ANDNI:
    case VRD_IR_OR:    case VRD_IR_ORI:
    case VRD_IR_NOR:   case VRD_IR_NORI:
    case VRD_IR_XOR:   case VRD_IR_XORI:
    case VRD_IR_SHL:   case VRD_IR_SHLI:
    case VRD_IR_SHR:   case VRD_IR_SHRI:
    case VRD_IR_SAR:   case VRD_IR_SARI:
    case VRD_IR_ROR:   case VRD_IR_RORI:
    case VRD_IR_SLT:   case VRD_IR_SLTI:
    case VRD_IR_SLTU:  case VRD_IR_SLTUI:
    case VRD_IR_SEQ:   case VRD_IR_SEQI:
    case VRD_IR_MIN:   case VRD_IR_MINI:
    case VRD_IR_MAX:   case VRD_IR_MAXI:
    case VRD_IR_ABS:   case VRD_IR_BSWAP:
    case VRD_IR_MUL:   case VRD_IR_MULI:
    case VRD_IR_AT:
        return true;
    default:
        return false;
    }
}

static bool op_has_side_effect_barrier(vrd_ir_op op) {
    return op == VRD_IR_SORT || op == VRD_IR_WRITE_SPEC || op == VRD_IR_SPR ||
           op == VRD_IR_GFX_CMD || op == VRD_IR_GRAPHICS_EXIT || op == VRD_IR_TRI_SHADOW;
}

static void fold_and_prune(vrd_ir_block *blk) {
    bool     known[VRD_IR_REG_LIMIT];
    uint32_t cval[VRD_IR_REG_LIMIT];
    uint16_t copy_of[VRD_IR_REG_LIMIT];
    memset(known, 0, sizeof(known));
    memset(cval,  0, sizeof(cval));
    for (unsigned r = 0u; r < VRD_IR_REG_LIMIT; ++r)
        copy_of[r] = VRD_REG_NONE;

    /* Pass 1: Copy propagation, constant propagation, folding, and strength reduction.
     * Note: disable cross-iteration propagation on self-loops for modified registers;
     * local forward folding within a single iteration is always valid because
     * self-loops jump to block entry where known[]/copy_of[] start empty! */
    for (uint32_t i = 0u; i < blk->op_count; ++i) {
        vrd_ir_node *n = &blk->ops[i];
        if (n->dead)
            continue;

        /* Substitute known copies (skip SORT which uses physical reg indices, and
         * keep tail branch capture MOV intact for zero-flag reuse in x64_codegen). */
        if (n->op != VRD_IR_SORT &&
            !(n->op == VRD_IR_MOV && n->dst == blk->cond_reg)) {
            if (n->src1 < VRD_IR_REG_LIMIT && copy_of[n->src1] != VRD_REG_NONE)
                n->src1 = copy_of[n->src1];
            if (n->src2 < VRD_IR_REG_LIMIT && copy_of[n->src2] != VRD_REG_NONE)
                n->src2 = copy_of[n->src2];
        }

        bool k1 = (n->src1 < VRD_IR_REG_LIMIT) && known[n->src1];
        bool k2 = (n->src2 < VRD_IR_REG_LIMIT) && known[n->src2];
        uint32_t v1 = k1 ? cval[n->src1] : 0u;
        uint32_t v2 = k2 ? cval[n->src2] : 0u;

        /* Convert 2-reg ALU ops with known RHS into immediate ops */
        if (k2) {
            switch (n->op) {
            case VRD_IR_ADD:  n->op = VRD_IR_ADDI;  n->src2 = VRD_REG_NONE; n->imm = v2; break;
            case VRD_IR_SUB:  n->op = VRD_IR_SUBI;  n->src2 = VRD_REG_NONE; n->imm = v2; break;
            case VRD_IR_SUBF: n->op = VRD_IR_SUBFI; n->src2 = VRD_REG_NONE; n->imm = v2; break;
            case VRD_IR_AND:  n->op = VRD_IR_ANDI;  n->src2 = VRD_REG_NONE; n->imm = v2; break;
            case VRD_IR_ANDN: n->op = VRD_IR_ANDNI; n->src2 = VRD_REG_NONE; n->imm = v2; break;
            case VRD_IR_OR:   n->op = VRD_IR_ORI;   n->src2 = VRD_REG_NONE; n->imm = v2; break;
            case VRD_IR_NOR:  n->op = VRD_IR_NORI;  n->src2 = VRD_REG_NONE; n->imm = v2; break;
            case VRD_IR_XOR:  n->op = VRD_IR_XORI;  n->src2 = VRD_REG_NONE; n->imm = v2; break;
            case VRD_IR_SHL:  n->op = VRD_IR_SHLI;  n->src2 = VRD_REG_NONE; n->imm = v2 & 31u; break;
            case VRD_IR_SHR:  n->op = VRD_IR_SHRI;  n->src2 = VRD_REG_NONE; n->imm = v2 & 31u; break;
            case VRD_IR_SAR:  n->op = VRD_IR_SARI;  n->src2 = VRD_REG_NONE; n->imm = v2 & 31u; break;
            case VRD_IR_ROR:  n->op = VRD_IR_RORI;  n->src2 = VRD_REG_NONE; n->imm = v2 & 31u; break;
            case VRD_IR_SLT:  n->op = VRD_IR_SLTI;  n->src2 = VRD_REG_NONE; n->imm = v2; break;
            case VRD_IR_SLTU: n->op = VRD_IR_SLTUI; n->src2 = VRD_REG_NONE; n->imm = v2; break;
            case VRD_IR_SEQ:  n->op = VRD_IR_SEQI;  n->src2 = VRD_REG_NONE; n->imm = v2; break;
            case VRD_IR_MIN:  n->op = VRD_IR_MINI;  n->src2 = VRD_REG_NONE; n->imm = v2; break;
            case VRD_IR_MAX:  n->op = VRD_IR_MAXI;  n->src2 = VRD_REG_NONE; n->imm = v2; break;
            case VRD_IR_MUL:
                n->op   = VRD_IR_MULI;
                n->src2 = VRD_REG_NONE;
                n->imm2 = v2;
                break;
            case VRD_IR_CLIP:   n->op = VRD_IR_CLIPI;   n->src2 = VRD_REG_NONE; n->imm = v2; break;
            case VRD_IR_F2I:    n->op = VRD_IR_F2II;    n->src2 = VRD_REG_NONE; n->imm = v2; break;
            case VRD_IR_SEEDSR: n->op = VRD_IR_SEEDSRI; n->src2 = VRD_REG_NONE; n->imm = v2; break;
            case VRD_IR_AT:
                if (k1) {
                    n->op   = VRD_IR_MOVI;
                    n->src1 = VRD_REG_NONE;
                    n->src2 = VRD_REG_NONE;
                    n->imm  = (v1 + v2) & 0xffff0000u;
                    k1 = false;
                }
                break;
            default: break;
            }
        } else if (k1) {
            /* Commutative ops with known LHS -> move known operand to imm */
            switch (n->op) {
            case VRD_IR_ADD:  n->op = VRD_IR_ADDI;  n->src1 = n->src2; n->src2 = VRD_REG_NONE; n->imm = v1; k1 = false; break;
            case VRD_IR_AND:  n->op = VRD_IR_ANDI;  n->src1 = n->src2; n->src2 = VRD_REG_NONE; n->imm = v1; k1 = false; break;
            case VRD_IR_OR:   n->op = VRD_IR_ORI;   n->src1 = n->src2; n->src2 = VRD_REG_NONE; n->imm = v1; k1 = false; break;
            case VRD_IR_XOR:  n->op = VRD_IR_XORI;  n->src1 = n->src2; n->src2 = VRD_REG_NONE; n->imm = v1; k1 = false; break;
            case VRD_IR_SEQ:  n->op = VRD_IR_SEQI;  n->src1 = n->src2; n->src2 = VRD_REG_NONE; n->imm = v1; k1 = false; break;
            case VRD_IR_MIN:  n->op = VRD_IR_MINI;  n->src1 = n->src2; n->src2 = VRD_REG_NONE; n->imm = v1; k1 = false; break;
            case VRD_IR_MAX:  n->op = VRD_IR_MAXI;  n->src1 = n->src2; n->src2 = VRD_REG_NONE; n->imm = v1; k1 = false; break;
            case VRD_IR_MUL:
                n->op   = VRD_IR_MULI;
                n->src1 = n->src2;
                n->src2 = VRD_REG_NONE;
                n->imm2 = v1;
                k1 = false;
                break;
            default: break;
            }
        }

        /* Fold fully constant unary/immediate operations */
        if (k1) {
            bool folded = true;
            uint32_t res = 0u;
            switch (n->op) {
            case VRD_IR_MOV:   res = v1; break;
            case VRD_IR_ADDI:  res = v1 + n->imm; break;
            case VRD_IR_SUBI:  res = v1 - n->imm; break;
            case VRD_IR_SUBFI: res = n->imm - v1; break;
            case VRD_IR_ANDI:  res = v1 & n->imm; break;
            case VRD_IR_ANDNI: res = v1 & ~n->imm; break;
            case VRD_IR_ORI:   res = v1 | n->imm; break;
            case VRD_IR_NORI:  res = ~(v1 | n->imm); break;
            case VRD_IR_XORI:  res = v1 ^ n->imm; break;
            case VRD_IR_SHLI:  res = v1 << (n->imm & 31u); break;
            case VRD_IR_SHRI:  res = v1 >> (n->imm & 31u); break;
            case VRD_IR_SARI:  res = asr32(v1, n->imm & 31u); break;
            case VRD_IR_RORI:  res = ror32(v1, n->imm & 31u); break;
            case VRD_IR_SLTI:  res = (uint32_t)((int32_t)v1 < (int32_t)n->imm); break;
            case VRD_IR_SLTUI: res = (uint32_t)(v1 < n->imm); break;
            case VRD_IR_SEQI:  res = (uint32_t)(v1 == n->imm); break;
            case VRD_IR_MINI:  res = (int32_t)v1 < (int32_t)n->imm ? v1 : n->imm; break;
            case VRD_IR_MAXI:  res = (int32_t)v1 > (int32_t)n->imm ? v1 : n->imm; break;
            case VRD_IR_ABS:   res = ((int32_t)v1 < 0) ? (0u - v1) : v1; break;
            case VRD_IR_MULI: {
                int64_t p = (int64_t)(int32_t)v1 * (int64_t)(int32_t)n->imm2;
                res = (uint32_t)((uint64_t)p >> n->imm);
                break;
            }
            default: folded = false; break;
            }
            if (folded) {
                n->op   = VRD_IR_MOVI;
                n->src1 = VRD_REG_NONE;
                n->src2 = VRD_REG_NONE;
                n->imm  = res;
            }
        }

        /* Algebraic strength reductions */
        if ((n->op == VRD_IR_ADDI || n->op == VRD_IR_SUBI || n->op == VRD_IR_ORI ||
             n->op == VRD_IR_XORI || n->op == VRD_IR_SHLI || n->op == VRD_IR_SHRI ||
             n->op == VRD_IR_SARI || n->op == VRD_IR_RORI || n->op == VRD_IR_ANDNI) &&
            n->imm == 0u) {
            n->op = VRD_IR_MOV;
        } else if (n->op == VRD_IR_ANDI && n->imm == 0u) {
            n->op = VRD_IR_MOVI; n->src1 = VRD_REG_NONE; n->imm = 0u;
        } else if (n->op == VRD_IR_ANDI && n->imm == 0xffffffffu) {
            n->op = VRD_IR_MOV;
        } else if (n->op == VRD_IR_ORI && n->imm == 0xffffffffu) {
            n->op = VRD_IR_MOVI; n->src1 = VRD_REG_NONE; n->imm = 0xffffffffu;
        } else if (n->op == VRD_IR_XOR && n->src1 == n->src2) {
            n->op = VRD_IR_MOVI; n->src1 = VRD_REG_NONE; n->src2 = VRD_REG_NONE; n->imm = 0u;
        } else if (n->op == VRD_IR_SUB && n->src1 == n->src2) {
            n->op = VRD_IR_MOVI; n->src1 = VRD_REG_NONE; n->src2 = VRD_REG_NONE; n->imm = 0u;
        } else if (n->op == VRD_IR_MULI) {
            unsigned sh = 0u;
            if (n->imm2 == 0u) {
                n->op = VRD_IR_MOVI; n->src1 = VRD_REG_NONE; n->imm = 0u;
            } else if (n->imm2 < 0x80000000u && is_pow2(n->imm2, &sh)) {
                /* Signed 64-bit ((int64)(int32)x << sh) >> rshift for rshift in [0..32] */
                const unsigned rshift = n->imm;
                if (sh == rshift) {
                    n->op = VRD_IR_MOV;
                } else if (sh > rshift) {
                    n->op = VRD_IR_SHLI;
                    n->imm = sh - rshift;
                } else {
                    const unsigned diff = rshift - sh;
                    n->op = VRD_IR_SARI;
                    n->imm = diff > 31u ? 31u : diff;
                }
            }
        }

        if (n->op == VRD_IR_MOV && n->dst == n->src1) {
            n->dead = 1u;
            continue;
        }

        /* Update constant & copy knowledge */
        if (op_has_side_effect_barrier(n->op)) {
            memset(known, 0, sizeof(known));
            for (unsigned r = 0u; r < VRD_IR_REG_LIMIT; ++r)
                copy_of[r] = VRD_REG_NONE;
        } else if (n->dst < VRD_IR_REG_LIMIT) {
            for (unsigned r = 0u; r < VRD_IR_REG_LIMIT; ++r) {
                if (copy_of[r] == n->dst)
                    copy_of[r] = VRD_REG_NONE;
            }
            copy_of[n->dst] = VRD_REG_NONE;
            if (n->op == VRD_IR_MOVI) {
                known[n->dst] = true;
                cval[n->dst]  = n->imm;
            } else {
                known[n->dst] = false;
                if (n->op == VRD_IR_MOV && n->src1 >= 128u && n->src1 < VRD_IR_REG_LIMIT)
                    copy_of[n->dst] = n->src1;
            }
        }
    }

    /* Pass 2: Backward dead-temp AND intra-block dead physical-GPR store elimination */
    {
        uint16_t temp_uses[VRD_MAX_TEMPS];
        bool     live_gpr[256];
        memset(temp_uses, 0, sizeof(temp_uses));
        memset(live_gpr, 1, sizeof(live_gpr));
        if (blk->cond_reg >= VRD_REG_TEMP_BASE && blk->cond_reg < VRD_REG_TEMP_BASE + VRD_MAX_TEMPS)
            temp_uses[blk->cond_reg - VRD_REG_TEMP_BASE]++;
        for (int32_t i = (int32_t)blk->op_count - 1; i >= 0; --i) {
            vrd_ir_node *n = &blk->ops[i];
            if (n->dead)
                continue;
            if (n->dst >= VRD_REG_TEMP_BASE && n->dst < VRD_REG_TEMP_BASE + VRD_MAX_TEMPS &&
                temp_uses[n->dst - VRD_REG_TEMP_BASE] == 0u &&
                n->op != VRD_IR_FIFO_POP && n->op != VRD_IR_READ_SPEC &&
                n->op != VRD_IR_LOAD && n->op != VRD_IR_SEEDSR && n->op != VRD_IR_SEEDSRI &&
                n->op != VRD_IR_F2I && n->op != VRD_IR_F2II) {
                n->dead = 1u;
                continue;
            }
            if (op_is_pure_alu(n->op)) {
                if (n->dst >= 128u && n->dst < 256u) {
                    if (!live_gpr[n->dst]) {
                        n->dead = 1u;
                        continue;
                    }
                    live_gpr[n->dst] = false;
                }
            } else if (n->op != VRD_IR_NOP && n->op != VRD_IR_CLIP && n->op != VRD_IR_CLIPI &&
                       n->op != VRD_IR_F2I && n->op != VRD_IR_F2II &&
                       n->op != VRD_IR_SEEDSR && n->op != VRD_IR_SEEDSRI) {
                /* Any op that may early-exit, call a helper, or observe GPRs makes all GPRs live */
                memset(live_gpr, 1, sizeof(live_gpr));
            }
            if (n->src1 >= 128u && n->src1 < 256u)
                live_gpr[n->src1] = true;
            if (n->src2 >= 128u && n->src2 < 256u)
                live_gpr[n->src2] = true;
            if (n->src1 >= VRD_REG_TEMP_BASE && n->src1 < VRD_REG_TEMP_BASE + VRD_MAX_TEMPS)
                temp_uses[n->src1 - VRD_REG_TEMP_BASE]++;
            if (n->src2 >= VRD_REG_TEMP_BASE && n->src2 < VRD_REG_TEMP_BASE + VRD_MAX_TEMPS)
                temp_uses[n->src2 - VRD_REG_TEMP_BASE]++;
            if (n->op == VRD_IR_SORT && n->dst >= VRD_REG_TEMP_BASE &&
                n->dst < VRD_REG_TEMP_BASE + VRD_MAX_TEMPS)
                temp_uses[n->dst - VRD_REG_TEMP_BASE]++;
        }
    }

}

void vrd_ir_optimize(vrd_ir_block *blk, bool enable_folding) {
    if (enable_folding)
        fold_and_prune(blk);

    /* Pass 3: Profile physical GPR read/write counts for multi-GPR allocator */
    memset(blk->gpr_reads,  0, sizeof(blk->gpr_reads));
    memset(blk->gpr_writes, 0, sizeof(blk->gpr_writes));
    for (uint32_t i = 0u; i < blk->op_count; ++i) {
        const vrd_ir_node *n = &blk->ops[i];
        if (n->dead)
            continue;
        if (n->src1 >= 128u && n->src1 < 256u)
            blk->gpr_reads[n->src1]++;
        if (n->src2 >= 128u && n->src2 < 256u)
            blk->gpr_reads[n->src2]++;
        if (n->op == VRD_IR_SORT) {
            if (n->dst >= 128u && n->dst < 256u)
                blk->gpr_reads[n->dst]++;
        } else if (n->dst >= 128u && n->dst < 256u) {
            blk->gpr_writes[n->dst]++;
        }
    }
    if (blk->cond_reg >= 128u && blk->cond_reg < 256u)
        blk->gpr_reads[blk->cond_reg]++;
}
