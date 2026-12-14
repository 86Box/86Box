/* SPDX-License-Identifier: GPL-2.0-or-later
 * RDV-EVID-040: audit corrections.
 * RDV-EVID-035..039: stable source operand packet and engine state snapshots.
 * The packet layout is an emulator contract, not a hardware register block.
 */
#include "../risc/forward_internal.h"
#include "../risc/register_file_internal.h"
#include "internal.h"
#include "rdv2x/graphics.h"
#include "rdv2x/risc.h"
#include <string.h>

static uint8_t operand_count(uint8_t opcode) {
    switch (opcode) {
    case 0xf0:
    case 0xf1:
        return 2u;
    case 0xf2:
    case 0xf3:
        return 4u;
    case 0xf8:
    case 0xf9:
        return 6u;
    case 0xfa:
    case 0xfb:
        return 8u;
    case 0xfc:
    case 0xfd:
        return 10u;
    case 0xe0:
    case 0xe1:
    case 0xe4:
    case 0xe5:
        return 2u;
    case 0xfe:
        return 2u;
    default:
        return opcode >= 0xd8u && opcode <= 0xdfu ? 2u : 1u;
    }
}

static bool repeated(uint8_t opcode) {
    return opcode == 0xe1u || opcode == 0xe5u || opcode == 0xf1u || opcode == 0xf3u ||
           opcode == 0xf9u || opcode == 0xfbu || opcode == 0xfdu;
}

static unsigned parameter_pairs(uint8_t opcode) {
    switch (opcode) {
    case 0xf0:
    case 0xf1:
        return 1u;
    case 0xf2:
    case 0xf3:
        return 2u;
    case 0xf8:
    case 0xf9:
        return 3u;
    case 0xfa:
    case 0xfb:
        return 4u;
    case 0xfc:
    case 0xfd:
        return 5u;
    default:
        return 0u;
    }
}

static bool aligned_base(uint8_t base, unsigned number) {
    unsigned align = number <= 2u ? 2u : number <= 4u ? 4u : number <= 8u ? 8u : 16u;
    return (base & (align - 1u)) == 0u;
}

/* A V2000-mode transition has no hazard before TRI. The older write to
 * DrawCtl may still occupy X1/X2/W when the triangle is decoded. */
static uint32_t pending_drawctl(const rdv_risc *r) {
    unsigned stage;
    for (stage = RDV_W; stage >= RDV_X1; --stage) {
        const rdv_latch *candidate = r->stage[stage];
        if (candidate->valid && candidate->executed && candidate->writes_result &&
            candidate->dest == 40u)
            return candidate->result;
    }
    return r->drawctl;
}

static bool pending_shadow_write(const rdv_risc *r, unsigned physical, uint64_t *issued,
                                 bool *odd_lane) {
    unsigned stage;
    unsigned newest_stage = 0u;
    bool found = false;
    bool newest_odd = false;
    uint64_t newest = 0u;
    uint32_t drawctl = r->drawctl;
    for (stage = RDV_W; stage >= RDV_X1; --stage) {
        const rdv_latch *l = r->stage[stage];
        if (!l->valid)
            continue;
        if (l->executed && l->writes_result && l->dest == 40u)
            drawctl = l->result;
        if ((drawctl & 15u) != 11u)
            continue;
        if ((l->writes_result && l->dest_physical == physical) ||
            (l->writes_odd && l->dest_odd_physical == physical)) {
            uint64_t when = r->register_written_issued[physical];
            bool odd = l->writes_odd && l->dest_odd_physical == physical;
            if (!found || when > newest ||
                (when == newest &&
                 (stage > newest_stage || (stage == newest_stage && odd && !newest_odd)))) {
                newest = when;
                newest_stage = stage;
                newest_odd = odd;
                found = true;
            }
        }
    }
    if (found && issued)
        *issued = newest;
    if (found && odd_lane)
        *odd_lane = newest_odd;
    return found;
}

static void apply_pending_mono_group(rdv_risc *r, rdv_graphics_packet *p,
                                     const uint32_t forwarded[RDV_GRAPHICS_TRI_REGS],
                                     const unsigned group[3]) {
    unsigned lane, winner = 3u;
    bool newest_odd = false;
    uint64_t newest = 0u;
    for (lane = 0u; lane < 3u; ++lane) {
        uint64_t when = 0u;
        unsigned index = group[lane];
        bool odd = false;
        if (pending_shadow_write(r, 128u + index, &when, &odd) &&
            (winner == 3u || when > newest || (when == newest && odd && !newest_odd))) {
            newest = when;
            newest_odd = odd;
            winner = lane;
        }
    }
    if (winner < 3u) {
        /* A single vector ADD may write two members of a mono class in the
         * same issue slot. Rev B does not define the collision; use the last
         * register in the RGB group as the stable inferred tie-breaker. */
        uint32_t value = forwarded[group[winner]];
        for (lane = 0u; lane < 3u; ++lane) {
            unsigned reg = group[lane];
            p->triangle_registers[reg] = value;
            p->triangle_shadow_valid |= UINT64_C(1) << reg;
            if (reg >= 4u && reg <= 7u)
                p->triangle_shadow_iter_color &= (uint8_t)~(1u << (reg - 4u));
        }
    }
}

static bool is_fifo_register(unsigned reg) {
    return reg == 32u || reg == 33u || reg == 40u || reg == 41u;
}

rdv_result rdv_graphics_prepare(rdv_risc *r, rdv_latch *l) {
    rdv_graphics_packet *p = &l->graphics;
    uint8_t bases[3] = {l->ir.d, l->ir.s2, l->ir.s1};
    unsigned count = operand_count(l->ir.opcode);
    unsigned bank, i;
    rdv_result result;

    memset(p, 0, sizeof(*p));
    l->has_graphics = true;
    p->pc = l->pc;
    p->instruction = l->ir.raw;
    p->drawctl = pending_drawctl(r);
    p->kind = l->ir.desc->cls;
    p->opcode = l->ir.opcode;
    p->destination = l->ir.d;
    p->source2 = l->ir.s2;
    p->source1 = l->ir.s1;
    p->operand_count = (uint8_t)count;
    p->parameter_pairs = (uint8_t)parameter_pairs(l->ir.opcode);
    p->repeated = (uint8_t)repeated(l->ir.opcode);

    if (p->kind == RDV_IC_FILL) {
        /* SPEC §2.11 p21: S2 is an aligned address/length pair; FIFO cannot
         * be used as source or destination, while constant/segmented regs can. */
        if ((l->ir.s2 & 1u) || is_fifo_register(l->ir.s2) ||
            is_fifo_register((unsigned)l->ir.s2 + 1u) || is_fifo_register(l->ir.s1) ||
            is_fifo_register(l->ir.d)) {
            return RDV_ERR_ALIGNMENT;
        }
        count = 2u;
        p->operand_count = 2u;
    }
    if (p->kind == RDV_IC_TRIANGLE && (l->ir.d & 1u || l->ir.s2 & 1u || l->ir.s1 & 1u)) {
        return RDV_ERR_ALIGNMENT;
    }
    if (p->kind == RDV_IC_DRAW) {
        if ((p->drawctl & 15u) == 11u)
            return RDV_ERR_HAZARD;
        if (!aligned_base(l->ir.d, count) || !aligned_base(l->ir.s2, count) ||
            !aligned_base(l->ir.s1, count)) {
            if (r->strict_hazards)
                return RDV_ERR_HAZARD;
            unsigned align = count <= 2u ? 2u : count <= 4u ? 4u : count <= 8u ? 8u : 16u;
            uint8_t mask = (uint8_t)~(align - 1u);
            bases[0] &= mask;
            bases[1] &= mask;
            bases[2] &= mask;
        }
    }
    if (p->kind == RDV_IC_STEP && !rdv_graphics_step_mode_valid(r, p)) {
        return RDV_ERR_HAZARD;
    }
    if (p->kind == RDV_IC_TRIANGLE && (p->drawctl & 15u) != 11u) {
        return RDV_ERR_HAZARD;
    }

    /* Take a stable snapshot at issue. Source banks read forwarded values
     * (and pop FIFO/SWFIFO for RDV_IC_DRAW). Destination bank 0 only records
     * physical register indices without side-effecting FIFO reads. */
    for (bank = 0u; bank < 3u; ++bank) {
        for (i = 0u; i < count; ++i) {
            unsigned virtual = (unsigned)bases[bank] + i;
            unsigned physical;
            if (virtual > 255u)
                return RDV_ERR_ALIGNMENT;
            physical = rdv_physical_index(r, virtual);
            p->physical[bank][i] = (uint8_t)physical;
            if (bank == 0u) {
                p->operands[0][i] = rdv_risc_peek_reg(r, (uint8_t)virtual);
            } else if (p->kind == RDV_IC_DRAW || virtual >= 64u) {
                result = rdv_risc_read_forwarded(r, (uint8_t)virtual, &p->operands[bank][i]);
                if (result != RDV_OK)
                    return result;
            } else {
                p->operands[bank][i] = rdv_risc_peek_reg(r, (uint8_t)virtual);
            }
        }
    }
    if (p->kind == RDV_IC_FILL) {
        p->base_address = p->operands[1][0];
        p->length = p->operands[1][1];
        for (i = 0u; i < RDV_GRAPHICS_FILL_REGS; ++i) {
            result = rdv_risc_read_forwarded(r, (uint8_t)(128u + i), &p->fill_registers[i]);
            if (result != RDV_OK)
                return result;
        }
    }
    if (p->kind == RDV_IC_TRIANGLE) {
        uint32_t forwarded[RDV_GRAPHICS_TRI_REGS] = {0};
        static const unsigned groups[6][3] = {{4u, 6u, 7u},    {8u, 10u, 11u},  {20u, 22u, 23u},
                                              {24u, 26u, 27u}, {36u, 38u, 39u}, {40u, 42u, 43u}};
        p->triangle_shadow_tracked = 1u;
        p->triangle_shadow_valid = r->triangle_shadow_valid;
        p->triangle_shadow_iter_color = (uint8_t)(r->triangle_shadow_iter_color & 0x0fu);
        for (i = 0u; i < RDV_GRAPHICS_TRI_REGS; ++i) {
            if (pending_shadow_write(r, 128u + i, NULL, NULL)) {
                result = rdv_risc_read_forwarded(r, (uint8_t)(128u + i), &forwarded[i]);
                if (result != RDV_OK)
                    return result;
                p->triangle_registers[i] = forwarded[i];
                p->triangle_shadow_valid |= UINT64_C(1) << i;
                if (i >= 4u && i <= 7u)
                    p->triangle_shadow_iter_color &= (uint8_t)~(1u << (i - 4u));
            } else {
                /* Rev B §2.10 and RUN0017: enabling shadowing does not
                 * copy earlier writes from the RISC register file. */
                (void)rdv_risc_triangle_shadow_read(r, i, &p->triangle_registers[i]);
            }
        }
        if (p->drawctl & 0x4000u) {
            unsigned group;
            for (group = 0u; group < 6u; ++group)
                apply_pending_mono_group(r, p, forwarded, groups[group]);
        }
    }
    return RDV_OK;
}
