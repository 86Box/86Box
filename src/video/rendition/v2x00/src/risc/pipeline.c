/* SPDX-License-Identifier: GPL-2.0-or-later
 * RDV-EVID-040 / RDV-EVID-041 / RDV-EVID-042: audit corrections.
 * Vérité V2x00 RISC: explicit five-latch instruction execution foundation.
 *   RDV-EVID-001/002/003/004/007/008/009/010/013/014/021/022/023
 * F/D/X1/X2/W: Rendition 1159-001 RevB §2.12 p24.
 * THIS IS FIDELITY F2, NOT CYCLE-VALIDATED SILICON. In particular:
 * - provisional even/odd scalar ALU issue, conservative load interlock
 * - no modeled I-cache/D-cache miss timings, SIMD issue, fill/draw overlap
 * - no invented ROM or automatic microcode decoding/loader side channel
 * These are explicitly documented limitations, not implied chip behavior.
 */
#include "../graphics/hazards.h"
#include "../memory_controller/fabric_internal.h"
#include "alu_internal.h"
#include "decode_internal.h"
#include "forward_internal.h"
#include "hazard_internal.h"
#include "memory_internal.h"
#include "pipeline_internal.h"
#include "rdv2x/issue_pair.h"
#include "rdv2x/risc.h"
#include "register_file_internal.h"
#include "special_internal.h"
#include "timing_internal.h"
#include <stddef.h>
#include <stdio.h>
#include <string.h>

static inline void latch_clear(rdv_latch *l) {
    l->valid = false;
    l->has_graphics = false;
}

static inline void advance_latch(rdv_risc *r, rdv_stage_id to, rdv_stage_id from) {
    rdv_latch *vacated = r->stage[to];
    rdv_latch *dst = r->stage[from];
    r->stage[to] = dst;
    r->stage[from] = vacated;
    latch_clear(vacated);
    const unsigned extra = r->profile.risc.stage_extra_clocks[to];
    if (extra && dst->valid)
        dst->stage_ready_cycle = r->cycles + 1u + extra;
}

static void trace(rdv_risc *r, const char *what, uint32_t pc, uint32_t word) {
    if (r->log) {
        char buf[160];
        (void)snprintf(buf, sizeof(buf), "RDV2X %s cycle=%llu pc=%08X ir=%08X", what,
                       (unsigned long long)r->cycles, (unsigned)pc, (unsigned)word);
        r->log(r->log_user, buf);
    }
}
rdv_result rdv_risc_fail(rdv_risc *r, rdv_result rc, const rdv_latch *s) {
    if (r->faulted)
        return r->last_error;
    r->faulted = true;
    r->last_error = rc;
    r->fault_pc = s ? s->pc : r->fetch_pc;
    r->fault_ir = s ? s->ir.raw : 0;
    if (r->fault_callback)
        r->fault_callback(r->fault_user, r, s);
    trace(r, "FAULT", r->fault_pc, r->fault_ir);
    return rc;
}
static uint32_t pc_next(uint32_t pc) {
    /* Doc §2 p5: increment never crosses local/ROM region boundary.
       Wrap-inside-region detail is T1 and will be hardware validated. */
    return (pc & 0xff000000u) | ((pc + 4u) & 0x00ffffffu);
}
/* Use the single register-file translation routine everywhere. */
#define phys_reg rdv_physical_index_fast
static bool is_fifo_input(unsigned reg) {
    return reg == 32u || reg == 33u;
}
static bool is_fifo_peek(unsigned reg) {
    return reg == 40u || reg == 41u;
}
static bool is_fifo_any(unsigned reg) {
    return is_fifo_input(reg) || is_fifo_peek(reg);
}
static unsigned draw_operand_count(uint8_t op) {
    switch (op) {
    case 0xf0u:
    case 0xf1u:
    case 0xe0u:
    case 0xe1u:
    case 0xe4u:
    case 0xe5u:
        return 2u;
    case 0xf2u:
    case 0xf3u:
        return 4u;
    case 0xf8u:
    case 0xf9u:
        return 6u;
    case 0xfau:
    case 0xfbu:
        return 8u;
    case 0xfcu:
    case 0xfdu:
        return 10u;
    default:
        return 0u;
    }
}
/* V2200 SPEC §2.11 p24: FIFO-based Fill Engine operations share the
 * input FIFO and shifter with the RISC. Test both launched and X1-resident
 * fills; otherwise a younger CPU read can consume input before launch. */
static bool is_vector(uint8_t op) {
    return (op >= 0x20u && op <= 0x2eu) || (op >= 0x30u && op <= 0x3eu);
}
static bool is_clip(uint8_t op) {
    return op == 0x0eu || op == 0x1eu || op == 0x2eu || op == 0x3eu;
}
static bool is_special_alu(uint8_t op) {
    return is_clip(op) || op == 0x0fu || op == 0x1fu || op == 0x42u || op == 0x52u || op == 0x53u ||
           (op >= 0xc0u && op <= 0xc4u);
}
static bool is_pair_load(uint8_t op) {
    return op == 0x74u || op == 0x75u;
}
static bool is_pair_store(uint8_t op) {
    return op == 0x7cu;
}
static bool is_pixel_write(uint8_t op) {
    return op == 0x4eu || op == 0x4fu || op == 0x5fu;
}
/* SPEC §2.6: scalar STEP sub-operations select one source index by parity;
 * only vector STEP instructions use even-indexed register pairs. */
static bool scalar_step_alignment_ok(uint8_t op, uint8_t s2, uint8_t s1) {
    switch (op) {
    case 0xd0u:
        return (s2 & 1u) != 0u || (s1 & 1u) == 0u; /* x even, y odd */
    case 0xd1u:
        return true; /* q: no alignment */
    case 0xd2u:
        return (s2 & 1u) == 0u || (s1 & 1u) != 0u; /* r even, v odd */
    case 0xd3u:
        return true; /* i even, u odd */
    case 0xd4u:
        return (s2 & 1u) != 0u; /* f odd */
    case 0xd5u:
        return true; /* g even, b odd */
    case 0xd6u:
        return true; /* z even, a odd */
    case 0xd7u:
        return (s2 & 1u) == 0u; /* cnt even */
    default:
        return false;
    }
}
static uint32_t pc_relative(uint32_t base, int64_t words) {
    /* SPEC §2 pp5/11: relative branches cannot cross local/ROM boundary.
       Masking inside the selected region is the current E1/F2 approximation. */
    return (base & 0xff000000u) | ((base + (uint32_t)(words * 4)) & 0xffffffu);
}
static int32_t sign_extend24(uint32_t v) {
    return (int32_t)(v & 0x7fffffu) - (int32_t)(v & 0x800000u);
}
static bool uses_reg_source_a(const rdv_instruction *i) {
    unsigned op = i->opcode;
    if (i->desc->cls == RDV_IC_LOAD || i->desc->cls == RDV_IC_STORE ||
        i->desc->cls == RDV_IC_BRANCH || i->desc->cls == RDV_IC_STEP ||
        i->desc->cls == RDV_IC_FILL || i->desc->cls == RDV_IC_TRIANGLE)
        return true;
    if (op == 0x6fu || op == 0x4fu || op == 0x5fu)
        return true;
    if (i->desc->cls == RDV_IC_ALU && i->desc->format != RDV_FMT_IMM16)
        return true;
    return false;
}
static bool uses_reg_source_b(const rdv_instruction *i) {
    if (i->desc->cls == RDV_IC_STORE || i->opcode == 0x5fu || i->desc->cls == RDV_IC_STEP ||
        i->desc->cls == RDV_IC_FILL || i->desc->cls == RDV_IC_TRIANGLE)
        return true;
    if (i->desc->cls == RDV_IC_ALU && i->desc->format == RDV_FMT_D_S2_S1)
        return i->opcode != 0x52u && !(i->opcode >= 0xc0u && i->opcode <= 0xc3u);
    return false;
}
static uint8_t source_a(const rdv_instruction *i) {
    if (i->desc->cls == RDV_IC_LOAD || i->desc->cls == RDV_IC_STORE ||
        i->desc->cls == RDV_IC_BRANCH || i->opcode == 0x6fu || i->opcode == 0x5fu ||
        i->opcode == 0x52u || (i->opcode >= 0xc0u && i->opcode <= 0xc3u))
        return i->s1;
    return i->s2;
}
static uint8_t source_b(const rdv_instruction *i) {
    if (i->desc->cls == RDV_IC_STORE || i->opcode == 0x5fu)
        return i->s2;
    return i->s1;
}
static bool has_destination(const rdv_instruction *i) {
    if (i->desc->cls == RDV_IC_ALU)
        return !is_clip(i->opcode) && i->opcode != 0xc4u;
    if (i->desc->cls == RDV_IC_STEP || i->desc->cls == RDV_IC_FILL ||
        i->desc->cls == RDV_IC_TRIANGLE)
        return true;
    if (i->desc->cls == RDV_IC_LOAD)
        return i->opcode != 0x73u;
    return i->opcode == 0x6au || i->opcode == 0x6bu || i->opcode == 0x6eu || i->opcode == 0x6fu;
}
static uint8_t destination(const rdv_instruction *i) {
    if (i->opcode == 0x6au || i->opcode == 0x6eu)
        return 254u;
    return i->d;
}
static bool fill_uses_fifo(unsigned op) {
    return op == 0xe7u || op == 0xebu || op == 0xefu;
}
static bool uses_shared_shifter(unsigned op) {
    return op == 0x0fu || op == 0x1fu || (op >= 0x44u && op <= 0x47u) ||
           (op >= 0x54u && op <= 0x57u);
}
static bool fill_shared_resource_conflict(const rdv_instruction *i, uint8_t fill_opcode) {
    bool fifo_reader = (uses_reg_source_a(i) && is_fifo_input(source_a(i))) ||
                       (uses_reg_source_b(i) && is_fifo_input(source_b(i)));
    bool a8_writer = fill_opcode == 0xe7u && has_destination(i) && destination(i) == 136u;
    return fifo_reader || uses_shared_shifter(i->opcode) || a8_writer;
}

static bool is_load(const rdv_latch *l) {
    return l->valid && l->ir.desc->cls == RDV_IC_LOAD &&
           ((l->ir.opcode >= 0x70u && l->ir.opcode <= 0x72u) || is_pair_load(l->ir.opcode));
}
static const uint32_t pipe_constants[32] = {
    0u,          0u,       0x8000u,    0x80000000u, 0xff000000u, 0x00ff0000u, 0xff00u, 0xffu,
    0xffff0000u, 0xffffu,  0xff00ff00u, 0x00ff00ffu, 0u,         0xffffffffu, 0u,      0x10000u,
    0xffffffffu, 0x10000u, 0x7fffffu,  0x02000000u, 0x00800000u, 0x20000u,    0xb000u, 0xb800u,
    0xc000u,     0xc800u,  0xd000u,    0xd800u,     0xe000u,     0xe800u,     0xf000u, 0xf800u};

/* Producer destinations are resolved once at issue; a later Seg write cannot
 * retarget an already-issued instruction. See RDV-EVID-027. */
static inline rdv_result read_forwarded_stages(rdv_risc *r, const rdv_latch *x1,
                                               const rdv_latch *x2, uint8_t reg, uint32_t *out) {
    unsigned physical;
    rdv_result rc;
    bool provided = false;
    if (reg < 32u) {
        *out = pipe_constants[reg];
        return RDV_OK;
    }
    if (rdv_risc_hazard_enabled(r, RVUX_HAZARD_REGISTER_TIMING)) {
        rc = rdv_check_read_hazard(r, reg);
        if (rc != RDV_OK)
            return rc;
    }
    if (reg >= 64u) {
        physical = reg >= 128u ? (unsigned)reg : phys_reg(r, reg);
        /* Multiple-output draw instructions have no general ALU bypass.
         * Wait until the oldest pending draw retires to avoid stale reads. */
        if (x1->valid) {
            if (x1->graphics_write_count) {
                unsigned k;
                for (k = 0; k < x1->graphics_write_count; k++)
                    if (x1->graphics_write_physical[k] == physical)
                        return RDV_STALL_DEPENDENCY;
            }
            if (x1->writes_odd && x1->dest_odd_physical == physical) {
                if (is_load(x1) || r->profile.risc.forwarding == RVUX_FORWARD_WRITEBACK)
                    return RDV_STALL_DEPENDENCY;
                if (r->cycles < x1->odd_result_ready_cycle) {
                    r->timing_counters.multiply_dependency_cycles++;
                    return RDV_STALL_DEPENDENCY;
                }
                *out = x1->result_odd;
                return RDV_OK;
            }
            if (x1->writes_result && x1->dest_physical == physical) {
                if (is_load(x1) || r->profile.risc.forwarding == RVUX_FORWARD_WRITEBACK)
                    return RDV_STALL_DEPENDENCY;
                if (r->cycles < x1->result_ready_cycle) {
                    r->timing_counters.multiply_dependency_cycles++;
                    return RDV_STALL_DEPENDENCY;
                }
                *out = x1->result;
                return RDV_OK;
            }
        }
        if (x2->valid) {
            if (x2->graphics_write_count) {
                unsigned k;
                for (k = 0; k < x2->graphics_write_count; k++)
                    if (x2->graphics_write_physical[k] == physical)
                        return RDV_STALL_DEPENDENCY;
            }
            if (x2->writes_odd && x2->dest_odd_physical == physical) {
                if ((is_load(x2) && !x2->mem_done) || r->cycles < x2->odd_result_ready_cycle ||
                    r->profile.risc.forwarding == RVUX_FORWARD_WRITEBACK)
                    return RDV_STALL_DEPENDENCY;
                *out = x2->result_odd;
                return RDV_OK;
            }
            if (x2->writes_result && x2->dest_physical == physical) {
                if ((is_load(x2) && !x2->mem_done) || r->cycles < x2->result_ready_cycle ||
                    r->profile.risc.forwarding == RVUX_FORWARD_WRITEBACK)
                    return RDV_STALL_DEPENDENCY;
                *out = x2->result;
                return RDV_OK;
            }
        }
        *out = r->gpr[physical];
        return RDV_OK;
    }
    if (is_fifo_input(reg)) {
        if (!rdv_fifo_pop(&r->input, out))
            return RDV_STALL_INPUT;
        if (reg == 32u) {
            uint32_t v = *out;
            *out = (v >> 24) | ((v >> 8) & 0xff00u) | ((v << 8) & 0xff0000u) | (v << 24);
        }
        return RDV_OK;
    }
    rc = rdv_special_read_pending(r, reg, out, &provided);
    if (rc != RDV_OK)
        return rc;
    if (provided)
        return RDV_OK;
    *out = rdv_risc_peek_reg(r, reg);
    return RDV_OK;
}
static inline rdv_result read_forwarded_fast(rdv_risc *r, uint8_t reg, uint32_t *out) {
    return read_forwarded_stages(r, r->stage[RDV_X1], r->stage[RDV_X2], reg, out);
}

static inline bool issue_alu_pair(rdv_risc *r, rdv_latch *d, rdv_latch *f,
                                  const rdv_latch *x1, const rdv_latch *x2) {
    if (!f->valid || r->delay_slot_pending || f->fetch_error != RDV_OK ||
        f->pc != pc_next(d->pc))
        return false;
    if (r->custom_instruction_timing || r->custom_issue_rules) {
        const rvux_operation *first_op = &r->profile.risc.opcode[d->ir.opcode];
        const rvux_operation *second_op = &r->profile.risc.opcode[f->ir.opcode];
        if (first_op->launch_clocks || first_op->latency || first_op->odd_latency ||
            first_op->resources || second_op->launch_clocks || second_op->latency ||
            second_op->odd_latency || second_op->resources ||
            second_op->disabled)
            return false;
    }
    const uint32_t first = rdv_pair_alu_registers(d->ir.raw, r->seg);
    if (!first)
        return false;
    const rdv_instruction *i = &f->ir;
    const uint32_t second = rdv_pair_alu_registers(i->raw, r->seg);
    if (!rdv_independent_alu_pair(d->ir.raw, i->raw, first, second))
        return false;
    uint32_t a = 0u, b = i->s1;
    const uint64_t dependency_cycles = r->timing_counters.multiply_dependency_cycles;
    const uint64_t hazards_rejected = r->hazards_rejected;
    if ((uses_reg_source_a(i) &&
         read_forwarded_stages(r, x1, x2, source_a(i), &a) != RDV_OK) ||
        (uses_reg_source_b(i) &&
         read_forwarded_stages(r, x1, x2, source_b(i), &b) != RDV_OK)) {
        /* Only the younger instruction is waiting. It will retry in D. */
        r->timing_counters.multiply_dependency_cycles = dependency_cycles;
        r->hazards_rejected = hazards_rejected;
        return false;
    }
    d->paired_raw = i->raw;
    d->a_odd = a;
    d->b_odd = b;
    d->dest_odd_physical = (uint8_t)(second >> 16u);
    d->writes_odd = true;
    latch_clear(f);
    return true;
}

rdv_result rdv_risc_read_forwarded(rdv_risc *r, uint8_t reg, uint32_t *out) {
    return read_forwarded_fast(r, reg, out);
}
static rdv_result issue(rdv_risc *r, rdv_latch *d) {
    const rdv_instruction *i = &d->ir;
    bool need_a = uses_reg_source_a(i), need_b = uses_reg_source_b(i);
    uint8_t a = source_a(i), b = source_b(i);
    uint32_t av = 0, bv = 0;
    rdv_result rc;
    unsigned needed =
        (unsigned)(need_a && is_fifo_input(a)) + (unsigned)(need_b && is_fifo_input(b));
    /* RDV-EVID-030: a non-popping read still waits for an input word.
     * Reserve sufficient FIFO input BEFORE any side-effecting source pop;
     * mixed pop/peek ordering is deliberately conservative (E1). */
    bool has_peek = (need_a && is_fifo_peek(a)) || (need_b && is_fifo_peek(b));
    if (is_vector(i->opcode)) {
        has_peek |= (i->s2 == 40u) || (i->opcode < 0x30u && i->s1 == 40u);
    }
    if (i->desc->cls == RDV_IC_DRAW) {
        unsigned k, cnt = draw_operand_count(i->opcode);
        for (k = 0u; k < cnt; ++k) {
            if (is_fifo_input((unsigned)i->s2 + k))
                needed++;
            if (is_fifo_input((unsigned)i->s1 + k))
                needed++;
            if (is_fifo_peek((unsigned)i->s2 + k) || is_fifo_peek((unsigned)i->s1 + k))
                has_peek = true;
        }
    }
    if (has_peek)
        needed++;

    if (i->desc->cls == RDV_IC_UNDEFINED)
        return RDV_ERR_UNDEFINED;
    if (!i->desc->implemented)
        return RDV_ERR_UNIMPLEMENTED;
    /* Do not let the CPU race a FIFO-consuming Fill Engine. Waiting for
     * the X1 predecessor matters: a fill may not be submitted until X2. */
    if (r->stage[RDV_X1]->valid && r->stage[RDV_X1]->ir.desc->cls == RDV_IC_FILL &&
        fill_uses_fifo(r->stage[RDV_X1]->ir.opcode) &&
        fill_shared_resource_conflict(i, r->stage[RDV_X1]->ir.opcode))
        return RDV_STALL_DEPENDENCY;
    if (r->graphics_fill.valid && fill_uses_fifo(r->graphics_fill.opcode) &&
        fill_shared_resource_conflict(i, r->graphics_fill.opcode)) {
        rc = rdv_graphics_poll(r, &r->graphics_fill);
        if (rc != RDV_OK)
            return rc;
    }

    /* RDV-EVID-038: non-interlocked graphics hazards are diagnosed by
     * instruction distance, not by wall-clock time during fetch bubbles. */
    if (rdv_risc_hazard_enabled(r, RVUX_HAZARD_GRAPHICS_ISSUE)) {
        if (i->desc->cls == RDV_IC_FILL) {
            unsigned k;
            if (r->triangle_issued_valid && r->issued - r->last_triangle_issued < 3u)
                return RDV_ERR_HAZARD;
            for (k = 0u; k < 16u; k++) {
                unsigned reg = 128u + k;
                unsigned hazard = rdv_graphics_fill_hazard_cycles(i->opcode, reg, r->gpr[128u]);
                if (hazard && r->register_written_valid[reg] &&
                    r->issued - r->register_written_issued[reg] < hazard)
                    return RDV_ERR_HAZARD;
            }
        }
        if (i->desc->cls == RDV_IC_DRAW) {
            if (r->drawctl_issued_valid && r->issued - r->last_drawctl_issued < 3u)
                return RDV_ERR_HAZARD;
            if (r->count_issued_valid && r->issued - r->last_count_issued < 1u)
                return RDV_ERR_HAZARD;
            if (r->fill_issued_valid && r->issued - r->last_fill_issued < 1u)
                return RDV_ERR_HAZARD;
        }
        if ((i->opcode == 0x42u || i->opcode == 0x53u || i->opcode == 0xd1u ||
             i->opcode == 0xd9u) &&
            r->fill_issued_valid && r->issued - r->last_fill_issued < 3u)
            return RDV_ERR_HAZARD;
    }
    if (r->input.size < needed)
        return RDV_STALL_INPUT;
    if (has_destination(i) && destination(i) == 33u) {
        /* §3.1 p25: V2200's RISC treats six words as full in decode. */
        const unsigned threshold = rdv_risc_fifo_threshold(r, r->profile.risc.output_decode_limit);
        unsigned pending = 0u;
        if (r->profile.risc.reserve_fifo_writes) {
            for (unsigned k = RDV_X1; k <= RDV_W; ++k) {
                const rdv_latch *s = r->stage[k];
                if (s->valid && s->writes_result && s->dest == 33u)
                    pending++;
            }
        }
        if ((unsigned)r->output.size + pending >= threshold)
            return RDV_STALL_OUTPUT;
    }
    /* Source forwarding/availability is checked before any FIFO pops.
       A dependent ALU operand uses X1/X2 forwarding, but a load incurs
       the documented one-instruction interlock. */
    if (need_a && !is_fifo_input(a)) {
        rc = read_forwarded_fast(r, a, &av);
        if (rc != RDV_OK)
            return rc;
    }
    if (need_b && !is_fifo_input(b)) {
        rc = read_forwarded_fast(r, b, &bv);
        if (rc != RDV_OK)
            return rc;
    }
    if (need_a && is_fifo_input(a)) {
        rc = read_forwarded_fast(r, a, &av);
        if (rc != RDV_OK)
            return rc;
    }
    if (need_b && is_fifo_input(b)) {
        rc = read_forwarded_fast(r, b, &bv);
        if (rc != RDV_OK)
            return rc;
    }
    if (i->desc->format == RDV_FMT_D_S2_IMM8)
        bv = i->s1;
    d->a = av;
    d->b = bv;
    d->dest = destination(i);
    d->writes_result = has_destination(i);
    d->dest_physical = (uint8_t)phys_reg(r, d->dest);
    d->dest_odd_physical = (uint8_t)phys_reg(r, (uint8_t)(d->dest + 1u));
    if (i->opcode == 0xc4u) {
        /* sort S3,S2,S1: three general-purpose register operands, not D. */
        if (phys_reg(r, i->d) < 128u || phys_reg(r, i->s2) < 128u || phys_reg(r, i->s1) < 128u)
            return RDV_ERR_ALIGNMENT;
        rc = read_forwarded_fast(r, i->d, &d->c);
        if (rc != RDV_OK)
            return rc;
        d->sort_index[0] = (uint8_t)phys_reg(r, i->s1);
        d->sort_index[1] = (uint8_t)phys_reg(r, i->s2);
        d->sort_index[2] = (uint8_t)phys_reg(r, i->d);
    }
    if (is_vector(i->opcode) || (i->desc->cls == RDV_IC_STEP && i->opcode >= 0xd8u) ||
        i->desc->cls == RDV_IC_TRIANGLE) {
        uint8_t s2odd = (uint8_t)(i->s2 + 1u);
        uint8_t s1odd = (uint8_t)(i->s1 + 1u);
        bool clip = is_clip(i->opcode);
        bool graphics_pair =
            (i->desc->cls == RDV_IC_STEP && i->opcode >= 0xd8u) || i->desc->cls == RDV_IC_TRIANGLE;
        /* RDV-EVID-160: TRI may discard its optional vector ADD through
         * a constant destination pair. The genuine icon-mask routine uses
         * FE000000; parity still applies to each pair operand. */
        /* Pair operands must be even-aligned. Clip has NO GPR destination.
         * Constant destination pairs (< 32, even) discard results (used by
         * TRI, stepv, and vector ALU instructions in real microcode). */
        if ((i->s2 & 1u) ||
            (!clip && ((i->d & 1u) || (i->desc->cls != RDV_IC_TRIANGLE && i->d >= 32u &&
                                       phys_reg(r, i->d) < 128u))) ||
            ((i->opcode < 0x30u || graphics_pair) && (i->s1 & 1u)))
            return RDV_ERR_ALIGNMENT;
        /* RDV-EVID-030 / SPEC §3.1: vector SWFIFO produces swapped even + unswapped
         * odd from ONE input-FIFO word, not two separate pops. */
        if (i->s2 == 32u) {
            uint32_t v = d->a;
            d->a_odd = (v >> 24) | ((v >> 8) & 0xff00u) | ((v << 8) & 0xff0000u) | (v << 24);
        } else {
            rc = read_forwarded_fast(r, s2odd, &d->a_odd);
            if (rc != RDV_OK)
                return rc;
        }
        if (i->opcode < 0x30u || graphics_pair) {
            if (i->s1 == 32u) {
                uint32_t v = d->b;
                d->b_odd = (v >> 24) | ((v >> 8) & 0xff00u) | ((v << 8) & 0xff0000u) | (v << 24);
            } else {
                rc = read_forwarded_fast(r, s1odd, &d->b_odd);
                if (rc != RDV_OK)
                    return rc;
            }
        } else
            d->b_odd = bv;
        d->writes_odd = !clip;
    }
    if (i->desc->cls == RDV_IC_FILL) {
        if ((i->s2 & 1u) != 0u || is_fifo_any(i->s2) || is_fifo_any((unsigned)i->s2 + 1u) ||
            is_fifo_any(i->s1) || is_fifo_any(i->d))
            return RDV_ERR_ALIGNMENT;
        rc = read_forwarded_fast(r, (uint8_t)(i->s2 + 1u), &d->a_odd);
        if (rc != RDV_OK)
            return rc;
    }
    if (is_pair_load(i->opcode) || is_pair_store(i->opcode)) {
        if ((is_pair_load(i->opcode) && ((i->d & 1u) || phys_reg(r, i->d) < 128u)) ||
            (is_pair_store(i->opcode) && ((i->s2 & 1u) || phys_reg(r, i->s2) < 128u)))
            return RDV_ERR_ALIGNMENT;
        if (is_pair_store(i->opcode)) {
            rc = read_forwarded_fast(r, (uint8_t)(i->s2 + 1u), &d->b_odd);
            if (rc != RDV_OK)
                return rc;
        } else
            d->writes_odd = true;
    }
    if (i->opcode >= 0xc0u && i->opcode <= 0xc3u) {
        if ((i->d & 1u) || phys_reg(r, i->d) < 128u)
            return RDV_ERR_ALIGNMENT;
        d->writes_odd = true;
    }
    if (i->desc->cls == RDV_IC_STEP && i->opcode < 0xd8u) {
        if (rdv_risc_hazard_enabled(r, RVUX_HAZARD_STEP_OPERANDS) &&
            !scalar_step_alignment_ok(i->opcode, i->s2, i->s1))
            return RDV_ERR_ALIGNMENT;
    }
    if (i->desc->cls == RDV_IC_STEP || i->desc->cls == RDV_IC_FILL || i->desc->cls == RDV_IC_DRAW ||
        i->desc->cls == RDV_IC_TRIANGLE) {
        rc = rdv_graphics_prepare(r, d);
        if (rc != RDV_OK)
            return rc;
        if (need_a)
            d->graphics.operands[1][0] = d->a;
        if (need_b)
            d->graphics.operands[2][0] = d->b;
        if (d->writes_odd || i->desc->cls == RDV_IC_FILL) {
            d->graphics.operands[1][1] = d->a_odd;
            d->graphics.operands[2][1] = d->b_odd;
        }
    }
    if (is_pixel_write(i->opcode)) {
        d->pixel_write = true;
        /* RDV-EVID-092: SPRII is OP/immed16/reg; SPRI uses the immediate
         * low byte as the pixel-register index, not the unused D field. */
        if (i->opcode == 0x4eu) {
            d->pixel_index = i->s1;
            d->pixel_value = i->imm16;
        } else if (i->opcode == 0x4fu) {
            d->pixel_index = i->s1;
            d->pixel_value = d->a;
        } else {
            if (rdv_risc_hazard_enabled(r, RVUX_HAZARD_SPR_INDEX) && d->a > 255u)
                return RDV_ERR_CONFIG;
            d->pixel_index = (uint8_t)(d->a & 255u);
            d->pixel_value = d->b;
        }
    }
    return RDV_OK;
}
static inline void execute_paired_alu(rdv_latch *s) {
    const uint8_t op = (uint8_t)(s->paired_raw >> 24u);
    if (op == 0x76u)
        s->result_odd = (uint16_t)s->paired_raw;
    else if (op == 0x77u)
        s->result_odd = s->paired_raw << 16u;
    else if (op == 0x52u)
        s->result_odd = (int32_t)s->a_odd < 0 ? 0u - s->a_odd : s->a_odd;
    else
        s->result_odd = rdv_alu_eval_fast(op, s->a_odd, s->b_odd);
}

static inline void finish_paired_alu(rdv_risc *r, rdv_latch *s) {
    s->odd_result_ready_cycle = r->cycles + rdv_scalar_multiply(s->paired_raw >> 24u);
    r->register_written_valid[s->dest_odd_physical] = 1u;
    r->register_written_issued[s->dest_odd_physical] = r->issued;
}

rdv_result rdv_x1_finish_address(rdv_risc *r, rdv_latch *s) {
    const unsigned op = s->ir.opcode;
    const unsigned scale = rdv_x1_memory_scale(op);
    const unsigned alignment = (op == 0x7eu || op == 0x7fu) ? 16u : scale;
    if (s->address & (alignment - 1u)) {
        if (rdv_risc_hazard_enabled(r, RVUX_HAZARD_MEMORY_ALIGNMENT))
            return RDV_ERR_ALIGNMENT;
        s->address &= ~(uint32_t)(alignment - 1u);
    }
    s->width = op == 0x73u ? 0u : (uint8_t)scale;
    if (op == 0x73u || op == 0x75u) {
        s->prefetch_request = true;
        s->prefetch_address = s->address + (op == 0x75u ? 8u : 0u);
    }
    return RDV_OK;
}

static rdv_result interpret_x1(rdv_risc *r, rdv_latch *s, uint32_t next_pc) {
    const rdv_instruction *i = &s->ir;
    const uint8_t op = i->opcode;
    if (i->desc->cls == RDV_IC_ALU) {
        if (is_special_alu(op))
            return rdv_special_alu_execute(r, s);
        if (is_vector(op)) {
            const uint8_t base = (uint8_t)(op < 0x30u ? op - 0x10u : op - 0x20u);
            s->result = rdv_alu_eval_fast(base, s->a, s->b);
            s->result_odd = rdv_alu_eval_fast(base, s->a_odd, s->b_odd);
        } else if (op == 0x76u) {
            s->result = i->imm16;
        } else if (op == 0x77u) {
            s->result = (uint32_t)i->imm16 << 16;
        } else {
            s->result = rdv_alu_eval_fast(op, s->a, s->b);
        }
    } else if (i->desc->cls == RDV_IC_LOAD || i->desc->cls == RDV_IC_STORE) {
        const unsigned offset = i->desc->cls == RDV_IC_STORE ? i->d : i->s2;
        s->address = s->a + (uint32_t)offset * rdv_x1_memory_scale(op);
        return rdv_x1_finish_address(r, s);
    } else if (i->desc->cls == RDV_IC_STEP || i->desc->cls == RDV_IC_FILL ||
               i->desc->cls == RDV_IC_DRAW || i->desc->cls == RDV_IC_TRIANGLE) {
        return rdv_graphics_execute_x1(r, s);
    } else if (i->desc->cls == RDV_IC_BRANCH) {
        const int32_t v = (int32_t)s->a;
        s->branch_taken = op == 0x60u   ? v == 0
                          : op == 0x61u ? v != 0
                          : op == 0x62u ? v >= 0
                          : op == 0x63u ? v < 0
                          : op == 0x64u ? v > 0
                                        : v <= 0;
        s->target = pc_relative(next_pc, rdv_sign_extend16((uint16_t)(i->raw >> 8)));
    } else if (i->desc->cls == RDV_IC_JUMP && op != 0x6du) {
        if (op == 0x6bu || op == 0x6au || op == 0x6eu || op == 0x6fu) {
            /* RDV-EVID-133: GETPC has the same PC+8 link as a delayed jump. */
            s->result = pc_next(pc_next(s->pc));
        }
        if (op != 0x6bu) {
            s->branch_taken = true;
            if (op == 0x6fu)
                s->target = s->a;
            else if (op == 0x68u || op == 0x6au)
                s->target = pc_relative(next_pc, sign_extend24(i->imm24));
            else
                s->target = (uint32_t)((int64_t)sign_extend24(i->imm24) * 4);
        }
    }
    return RDV_OK;
}

static rdv_result execute_x1(rdv_risc *r, rdv_latch *s, bool *redirect, bool *no_slot,
                            rdv_x1_execute native, void *user) {
    const rdv_instruction *i = &s->ir;
    const uint8_t op = i->opcode;
    const uint32_t next_pc = r->custom_profile ? s->next_pc : pc_next(s->pc);
    if (s->executed)
        return RDV_OK;
    s->executed = true;
    s->branch_taken = false;
    rdv_result rc = native ? native(user, r, s, false) : interpret_x1(r, s, next_pc);
    if (rc != RDV_OK)
        return rc;
    *no_slot = op == 0x6du;
    if (!r->custom_profile && (*no_slot || op == 0x6bu))
        return *no_slot ? RDV_HALT : RDV_OK;
    *redirect = s->branch_taken;
    if (rdv_vector_multiply(op)) {
        /* Even/odd multipliers have separate availability clocks. */
        s->extra_x1_launch_cycles = 1u;
        s->result_ready_cycle = r->cycles + 1u;
        s->odd_result_ready_cycle = r->cycles + 2u;
    } else if (rdv_scalar_multiply(op)) {
        s->result_ready_cycle = r->cycles + 1u;
    }
    if (s->paired_raw) {
        if (native) {
            rc = native(user, r, s, true);
            if (rc != RDV_OK)
                return rc;
        } else {
            execute_paired_alu(s);
        }
        finish_paired_alu(r, s);
    }
    if (r->custom_instruction_timing) {
        const rvux_operation *op_timing = &r->profile.risc.opcode[op];
        if (op_timing->launch_clocks)
            s->extra_x1_launch_cycles = op_timing->launch_clocks - 1u;
        if (op_timing->latency) {
            const uint64_t ready = r->cycles + op_timing->latency;
            s->result_ready_cycle = ready;
            s->odd_result_ready_cycle = ready;
        }
        if (op_timing->odd_latency)
            s->odd_result_ready_cycle = r->cycles + op_timing->odd_latency;
    }
    /* A delayed transfer owns the architectural successor, even if an older
     * transfer selected it or its fetch has not completed yet. */
    if (i->desc->cls == RDV_IC_BRANCH ||
        (i->desc->cls == RDV_IC_JUMP && op != 0x6bu && op != 0x6du)) {
        r->branches++;
        r->delay_slot_pending = true;
        r->delay_slot_pc = next_pc;
        r->delay_slot_next_pc = *redirect ? s->target : pc_next(next_pc);
    }
    rdv_mark_special_issued_fast(r, s);
    /* SPEC §2.11: the fill engine samples a0..a15 at issue, subject to
     * per-register hazards. Keep physical indexes from issue, not W. */
    if (s->writes_result && s->dest >= 64u) {
        r->register_written_valid[s->dest_physical] = 1u;
        r->register_written_issued[s->dest_physical] = r->issued - (s->paired_raw != 0u);
    }
    if (s->writes_odd && !s->paired_raw && s->dest >= 64u) {
        r->register_written_valid[s->dest_odd_physical] = 1u;
        r->register_written_issued[s->dest_odd_physical] = r->issued;
    }
    if (s->graphics_write_count) {
        unsigned k;
        for (k = 0u; k < s->graphics_write_count; k++) {
            unsigned physical = s->graphics_write_physical[k];
            r->register_written_valid[physical] = 1u;
            r->register_written_issued[physical] = r->issued;
        }
    }
    if (i->desc->cls == RDV_IC_TRIANGLE) {
        r->last_triangle_issued = r->issued;
        r->triangle_issued_valid = true;
    }
    if (s->writes_result && s->dest == 40u) {
        r->last_drawctl_issued = r->issued;
        r->drawctl_issued_valid = true;
    }
    if (s->writes_graphics_count) {
        r->last_count_issued = r->issued;
        r->count_issued_valid = true;
    }
    if (i->desc->cls == RDV_IC_FILL) {
        r->last_fill_issued = r->issued;
        r->fill_issued_valid = true;
    }
    return RDV_OK;
}
static rdv_result memory_x2(rdv_risc *r, rdv_latch *s) {
    if (s->ir.desc->cls == RDV_IC_STEP || s->ir.desc->cls == RDV_IC_DRAW ||
        s->ir.desc->cls == RDV_IC_FILL || s->ir.desc->cls == RDV_IC_TRIANGLE)
        return rdv_graphics_execute_x2(r, s);
    return rdv_memory_instruction(r, s);
}
/* RDV-EVID-031: W commits only once. If a younger X2 transaction is
 * delayed, W must be CLEARED before the next tick, while X1/D/F hold. */
static inline void retire_gpr(rdv_risc *r, unsigned reg, uint32_t value) {
    r->gpr[reg] = value;
    if ((r->drawctl & 15u) == 11u && reg >= 128u && reg < 176u)
        rdv_risc_triangle_shadow_write(r, reg - 128u, value);
}

static rdv_result retire_latch(rdv_risc *r, rdv_latch *s) {
    rdv_result rc = RDV_OK;
    if (!s->valid)
        return RDV_OK;
    if (s->writes_result) {
        /* Hardware shadow copies a0..a31/q0..q15 during tri processing.
         * This conservative barrier is an E1 timing approximation. */
        if ((r->drawctl & 15u) == 11u &&
            (s->dest == 40u || (s->dest_physical >= 128u && s->dest_physical < 176u) ||
             (s->writes_odd && s->dest_odd_physical >= 128u && s->dest_odd_physical < 176u))) {
            rc = rdv_graphics_poll(r, &r->graphics_tri);
            if (rc != RDV_OK)
                return rc;
        }
        if (s->dest >= 64u) {
            retire_gpr(r, s->dest_physical, s->result);
        } else {
            rc = rdv_risc_write_reg(r, s->dest, s->result);
            if (rc != RDV_OK)
                return rc;
        }
        if (s->writes_odd) {
            if (s->dest >= 64u) {
                retire_gpr(r, s->dest_odd_physical, s->result_odd);
            } else {
                rc = rdv_risc_write_reg(r, (uint8_t)(s->dest + 1u), s->result_odd);
                if (rc != RDV_OK)
                    return rc;
            }
        }
    }
    if (s->has_graphics && s->graphics.kind == RDV_IC_TRIANGLE) {
        if (s->graphics.drawctl & 0x100u)
            r->triangle_shadow_iter_color |= 0x0du;
        if (s->graphics.drawctl & 0x200u)
            r->triangle_shadow_iter_color |= 0x02u;
    }
    if (s->writes_graphics_count)
        r->graphics_count = s->graphics_count_value;
    if (s->graphics_write_count) {
        unsigned k;
        for (k = 0; k < s->graphics_write_count; k++) {
            uint8_t physical = s->graphics_write_physical[k];
            if (physical < 128u) {
                if (physical < 32u || physical == 56u || physical == 57u)
                    continue;
                return RDV_ERR_CONFIG;
            }
            rdv_risc_write_gpr(r, physical, s->graphics_write_value[k]);
        }
    }
    if (s->writes_seed) {
        r->scale = s->scale_value;
        r->seed = s->seed_value;
        r->seed_index = s->seed_index;
    }
    if (s->writes_seg)
        r->seg = (r->seg & 0x7000u) | (s->seg_value & 0x0777u);
    if (s->writes_clip) {
        unsigned n;
        for (n = 0; n < s->clip_count; n++) {
            unsigned bit = ((unsigned)s->clip_bits >> n) & 1u;
            r->clip = ((r->clip << 1u) & 0xfcu) | (bit << 2u);
        }
    }
    r->retired++;
    r->timing_counters.retired_once_checks++;
    trace(r, "RETIRE", s->pc, s->ir.raw);
    if (s->paired_raw) {
        r->retired++;
        r->timing_counters.retired_once_checks++;
        trace(r, "RETIRE", pc_next(s->pc), s->paired_raw);
    }
    latch_clear(s);
    return RDV_OK;
}
static rdv_result retire_w(rdv_risc *r) {
    const rdv_latch *s = r->stage[RDV_W];
    if (r->custom_instruction_timing && s->valid) {
        const rvux_operation *op = &r->profile.risc.opcode[s->ir.opcode];
        if ((op->latency && r->cycles < s->result_ready_cycle) ||
            (s->writes_odd && (op->latency || op->odd_latency) &&
             r->cycles < s->odd_result_ready_cycle))
            return RDV_STALL_DEPENDENCY;
    }
    return retire_latch(r, r->stage[RDV_W]);
}

static inline rdv_result x2_transaction(rdv_risc *r, rdv_latch *s) {
    const rdv_class cls = s->ir.desc->cls;
    rdv_access_kind kind;
    rdv_result rc;
    unsigned bytes;
    if (!s->valid || s->mem_done)
        return RDV_OK;
    if (cls == RDV_IC_ALU || cls == RDV_IC_BRANCH || cls == RDV_IC_JUMP) {
        s->mem_done = true;
        return RDV_OK;
    }
    if (cls != RDV_IC_LOAD && cls != RDV_IC_STORE)
        return memory_x2(r, s);
    if (!s->memory_requested) {
        kind = s->ir.opcode == 0x73u   ? RDV_ACCESS_PREFETCH
               : cls == RDV_IC_STORE   ? RDV_ACCESS_WRITE
                                       : RDV_ACCESS_READ;
        bytes = s->width;
        if (kind == RDV_ACCESS_PREFETCH)
            bytes = 8u;
        rc = rdv_timing_schedule_fast(r, kind, s->pc, s->address, bytes, &s->memory_ready_cycle);
        if (rc != RDV_OK)
            return rc;
        s->memory_requested = true;
        r->timing_counters.data_requests++;
        trace(r, "DATA-REQUEST", s->pc, s->ir.raw);
    }
    if (r->cycles < s->memory_ready_cycle) {
        r->timing_counters.data_wait_cycles++;
        trace(r, "DATA-WAIT", s->pc, s->ir.raw);
        return RDV_STALL_MEMORY;
    }
    if (s->ir.opcode >= 0x70u && s->ir.opcode <= 0x72u) {
        uint32_t value;
        rc = rdv_memory_read(r->memory, s->address, s->width, &value);
        if (rc != RDV_OK)
            return rc;
        s->result = value;
        s->mem_done = true;
        return RDV_OK;
    }
    if (s->ir.opcode >= 0x78u && s->ir.opcode <= 0x7au) {
        rc = rdv_memory_write(r->memory, s->address, s->width, s->b);
        if (rc != RDV_OK)
            return rc;
        s->mem_done = true;
        return RDV_OK;
    }
    return rdv_memory_instruction(r, s);
}

static inline bool is_not_special(uint8_t reg) {
    return reg < 32u || reg >= 64u;
}
static inline bool classify_fast_scalar(const rdv_instruction *i) {
    const uint8_t op = i->opcode;
    const rdv_class cls = i->desc->cls;
    if (!i->desc->implemented)
        return false;
    if (cls == RDV_IC_ALU) {
        if (op <= 0x1du) {
            if (op == 0x0eu || op == 0x0fu)
                return false;
        } else if (op == 0x40u || op == 0x41u || (op >= 0x43u && op <= 0x4du) ||
                   (op >= 0x54u && op <= 0x5eu)) {
            /* scalar special-free ALU */
        } else if (op == 0x76u || op == 0x77u) {
            return is_not_special(i->d);
        } else {
            return false;
        }
        if (!is_not_special(i->d) || !is_not_special(i->s2))
            return false;
        if (i->desc->format == RDV_FMT_D_S2_S1 && !is_not_special(i->s1))
            return false;
        return true;
    }
    if (cls == RDV_IC_LOAD)
        return op >= 0x70u && op <= 0x72u && is_not_special(i->s1) && is_not_special(i->d);
    if (cls == RDV_IC_STORE)
        return op >= 0x78u && op <= 0x7au && is_not_special(i->s1) && is_not_special(i->s2);
    if (cls == RDV_IC_BRANCH)
        return op >= 0x60u && op <= 0x65u && is_not_special(i->s1);
    if (cls == RDV_IC_JUMP) {
        if (op == 0x68u || op == 0x6au || op == 0x6cu || op == 0x6eu)
            return true;
        if (op == 0x6bu)
            return is_not_special(i->d);
        if (op == 0x6fu)
            return is_not_special(i->s1) && is_not_special(i->d);
        return false;
    }
    return false;
}
static inline void fetch_into(rdv_risc *r, rdv_latch *s, bool native) {
    rdv_result rc;
    uint32_t raw = 0u;
    if (s->valid)
        return;
    if (!r->fetch_request_active) {
        r->fetch_request_pc = r->fetch_pc;
        if (r->timing_callback == rdv_fabric_timing) {
            uint32_t extra = 0u;
            if (rdv_fabric_icache_timing_fast((rdv_fabric *)r->timing_user, r->fetch_pc, r->cycles,
                                              &extra)) {
                r->fetch_ready_cycle = r->cycles + extra;
                rc = RDV_OK;
            } else {
                rc = rdv_timing_schedule_fast(r, RDV_ACCESS_INSTRUCTION, r->fetch_pc, r->fetch_pc,
                                              4u, &r->fetch_ready_cycle);
            }
        } else {
            rc = rdv_timing_schedule_fast(r, RDV_ACCESS_INSTRUCTION, r->fetch_pc, r->fetch_pc, 4u,
                                          &r->fetch_ready_cycle);
        }
        if (rc != RDV_OK) {
            memset(s, 0, offsetof(rdv_latch, graphics_write_physical));
            s->valid = true;
            s->pc = r->fetch_request_pc;
            s->fetch_error = rc;
            (void)rdv_decode_fast(0u, &s->ir);
            r->fetch_pc = pc_next(r->fetch_request_pc);
            return;
        }
        r->fetch_request_active = true;
        if (r->custom_profile)
            r->fetch_ready_cycle += r->profile.risc.stage_extra_clocks[RVUX_FETCH];
        r->timing_counters.fetch_requests++;
        trace(r, "FETCH-REQUEST", r->fetch_pc, 0u);
    }
    if (r->cycles < r->fetch_ready_cycle) {
        r->timing_counters.fetch_wait_cycles++;
        return; /* fetch latency doesn't freeze older instructions */
    }
    if (r->timing_callback == rdv_fabric_timing &&
        rdv_fabric_icache_fetch_fast((rdv_fabric *)r->timing_user, r->fetch_request_pc, &raw)) {
        rc = RDV_OK;
    } else {
        rc = rdv_memory_fetch(r->memory, r->fetch_request_pc, &raw);
    }
    memset(s, 0, offsetof(rdv_latch, graphics_write_physical));
    s->valid = true;
    s->pc = r->fetch_request_pc;
    s->fetch_error = rc;
    if (native && rc == RDV_OK) {
        rdv_native_decode *entry = &r->native_decode[((s->pc >> 2u) ^ (s->pc >> 12u)) & 63u];
        if (!entry->ir.desc || entry->ir.raw != raw) {
            (void)rdv_decode_fast(raw, &entry->ir);
            entry->fast_scalar = classify_fast_scalar(&entry->ir);
        }
        s->ir = entry->ir;
        s->fast_scalar = entry->fast_scalar;
    } else {
        (void)rdv_decode_fast(raw, &s->ir); /* speculative F must not fault */
        s->fast_scalar = rc == RDV_OK && classify_fast_scalar(&s->ir);
    }
    if (r->branch_redirect_pending && s->pc == r->delay_slot_pc) {
        r->fetch_pc = r->branch_redirect_target;
        r->branch_redirect_pending = false;
    } else
        r->fetch_pc = pc_next(r->fetch_request_pc);
    r->fetch_request_active = false;
}

static unsigned delay_slot_rule(const rdv_instruction *i) {
    if (i->desc->cls == RDV_IC_BRANCH)
        return RVUX_SLOT_CONDITIONAL;
    if (i->desc->cls != RDV_IC_JUMP)
        return 0u;
    if (i->opcode == 0x6du)
        return RVUX_SLOT_HALT;
    if (i->opcode == 0x6bu)
        return RVUX_SLOT_GETPC;
    return RVUX_SLOT_UNCONDITIONAL;
}

static rdv_result issue_with_resources(rdv_risc *r, rdv_latch *s) {
    const rvux_operation *op = &r->profile.risc.opcode[s->ir.opcode];
    const rdv_class cls = s->ir.desc->cls;
    if (op->disabled)
        return RDV_ERR_UNDEFINED;
    if (r->profile.pixel.opcode[s->ir.opcode].disabled &&
        (cls == RDV_IC_STEP || cls == RDV_IC_FILL || cls == RDV_IC_DRAW ||
         cls == RDV_IC_TRIANGLE || is_pixel_write(s->ir.opcode)))
        return RDV_ERR_UNIMPLEMENTED;
    if (!op->resources)
        return issue(r, s);
    for (unsigned unit = 0; unit < RVUX_RESOURCE_COUNT; ++unit)
        if ((op->resources & (1u << unit)) && r->cycles < r->resource_ready[unit])
            return RDV_STALL_DEPENDENCY;
    const rdv_result rc = issue(r, s);
    if (rc == RDV_OK && op->occupancy)
        for (unsigned unit = 0; unit < RVUX_RESOURCE_COUNT; ++unit)
            if (op->resources & (1u << unit))
                r->resource_ready[unit] = r->cycles + op->occupancy;
    return rc;
}

/* A classified scalar has no special-register, FIFO or graphics operands. */
static inline rdv_result issue_scalar(rdv_risc *r, rdv_latch *d) {
    const rdv_instruction *i = &d->ir;
    uint32_t av = 0u, bv = 0u;
    rdv_result rc;
    if (uses_reg_source_a(i)) {
        rc = read_forwarded_fast(r, source_a(i), &av);
        if (rc != RDV_OK)
            return rc;
    }
    if (uses_reg_source_b(i)) {
        rc = read_forwarded_fast(r, source_b(i), &bv);
        if (rc != RDV_OK)
            return rc;
    } else if (i->desc->format == RDV_FMT_D_S2_IMM8) {
        bv = i->s1;
    }
    d->a = av;
    d->b = bv;
    d->dest = destination(i);
    d->writes_result = has_destination(i);
    d->dest_physical = (uint8_t)phys_reg(r, d->dest);
    d->dest_odd_physical = (uint8_t)phys_reg(r, (uint8_t)(d->dest + 1u));
    return RDV_OK;
}

static inline rdv_result risc_tick(rdv_risc *r, bool single_step, rdv_x1_execute native,
                                   void *user, bool scalar) {
    rdv_latch *s;
    rdv_result rc, issued = RDV_OK;
    bool redirect = false, no_slot = false, has_d, hold_x1 = false, paired = false;
    rdv_fifo input_snapshot;
    if (!scalar) {
        if (!r || !r->memory)
            return RDV_ERR_CONFIG;
        if (r->faulted)
            return r->last_error;
        if (r->halted)
            return RDV_HALT;
    }
    r->cycles++;
    if (!scalar) {
        const bool gfx_busy = r->graphics_fill.valid || r->graphics_tri.valid ||
                              r->graphics_draw.valid ||
                              (r->stage[RDV_X2]->valid && r->stage[RDV_X2]->graphics_submitted);
        if (r->graphics.tick && (gfx_busy || !r->graphics_tick_only_when_busy)) {
            rc = r->graphics.tick(r->graphics.user, r->cycles);
            if (rc != RDV_OK)
                return rdv_risc_fail(r, rc, NULL);
        }
        /* Completed asynchronous commands must retire their tokens even while
         * HoldRISC drains the CPU. Otherwise the hold waits forever for a token
         * whose engine already finished, and never enters the held clock path. */
        if (gfx_busy) {
            rc = rdv_risc_graphics_poll(r);
            if (rc != RDV_OK)
                return rdv_risc_fail(r, rc, NULL);
        }
    }

    /* W may block due to external consumption. Never overwrite a full W. */
    s = r->stage[RDV_W];
    if (s->valid) {
        if (r->cycles < s->stage_ready_cycle) {
            r->stalls++;
            return RDV_STALL_DEPENDENCY;
        }
        rc = retire_w(r);
        if (rc == RDV_STALL_OUTPUT || rc == RDV_STALL_DEPENDENCY) {
            r->stalls++;
            if (rc == RDV_STALL_OUTPUT)
                r->timing_counters.output_backpressure_cycles++;
            return rc;
        }
        if (rc != RDV_OK)
            return rdv_risc_fail(r, rc, s);
    }

    /* A pending X2 transaction holds X2/X1/D/F, not older W.
     * Memory callbacks are scheduled exactly once per request. */
    s = r->stage[RDV_X2];
    if (s->valid) {
        if (r->cycles < s->stage_ready_cycle) {
            r->stalls++;
            return RDV_STALL_DEPENDENCY;
        }
        rc = x2_transaction(r, s);
        if (rc == RDV_STALL_MEMORY || rc == RDV_STALL_DEPENDENCY || rc == RDV_STALL_INPUT ||
            rc == RDV_STALL_OUTPUT) {
            r->stalls++;
            return rc;
        }
        if (rc != RDV_OK)
            return rdv_risc_fail(r, rc, s);
    }

    s = r->stage[RDV_X1];
    if (s->valid) {
        if (r->cycles < s->stage_ready_cycle) {
            hold_x1 = true;
        } else if (s->extra_x1_launch_cycles) {
            s->extra_x1_launch_cycles--;
            if (rdv_vector_multiply(s->ir.opcode))
                r->timing_counters.vector_multiply_hold_cycles++;
            hold_x1 = s->extra_x1_launch_cycles != 0u;
        } else {
            rc = execute_x1(r, s, &redirect, &no_slot, native, user);
            if (rc != RDV_OK && rc != RDV_HALT)
                return rdv_risc_fail(r, rc, s);
            hold_x1 = s->extra_x1_launch_cycles != 0;
        }
    }

    has_d = r->stage[RDV_D]->valid;
    const bool decode_ready = r->cycles >= r->stage[RDV_D]->stage_ready_cycle;
    /* RDV-EVID-084: HALT and no-slot transfers squash younger decode
     * before operand reads, faults or FIFO pops can have side effects. */
    if (has_d && decode_ready && !hold_x1 && (scalar || (!no_slot && !r->host_hold))) {
        s = r->stage[RDV_D];
        if (s->fetch_error != RDV_OK)
            return rdv_risc_fail(r, s->fetch_error, s);
        /* A delay slot may arrive arbitrarily late from instruction memory.
         * Never infer its legality solely from whether the branch still
         * occupies X1. A saved slot token persists until successful issue. */
        if (r->delay_slot_pending && s->pc != r->delay_slot_pc)
            return rdv_risc_fail(r, RDV_ERR_CONFIG, s);
        if (r->delay_slot_pending &&
            (delay_slot_rule(&s->ir) & ~r->profile.risc.delay_slot_rules))
            return rdv_risc_fail(r, RDV_ERR_HAZARD, s);
        /* Roll back all input FIFO pops if issue fails halfway through
         * source operand collection (non-invasive, local transaction). */
        const rdv_latch *producer = r->stage[RDV_X1];
        /* Regular native clocks can use the same narrow operand collector.
         * A FIFO fill can still contend for the shifter or a8. */
        const bool scalar_issue = scalar ||
            (native && s->fast_scalar && r->profile.risc.issue_width == 1u &&
             !r->custom_issue_rules &&
             !(r->graphics_fill.valid && fill_uses_fifo(r->graphics_fill.opcode)) &&
             !(producer->valid && producer->ir.desc->cls == RDV_IC_FILL &&
               fill_uses_fifo(producer->ir.opcode)));
        if (scalar_issue) {
            issued = issue_scalar(r, s);
        } else {
            const bool may_pop_fifo = is_fifo_input(s->ir.s1) || is_fifo_input(s->ir.s2) ||
                                      s->ir.desc->cls == RDV_IC_DRAW ||
                                      (is_vector(s->ir.opcode) &&
                                       (s->ir.s1 == 32u || s->ir.s2 == 32u));
            if (may_pop_fifo)
                input_snapshot = r->input;
            issued = r->custom_issue_rules ? issue_with_resources(r, s) : issue(r, s);
            if (may_pop_fifo && issued != RDV_OK)
                r->input = input_snapshot;
        }
        if (issued == RDV_OK) {
            s->next_pc = r->delay_slot_pending ? r->delay_slot_next_pc : pc_next(s->pc);
            if (!scalar && !single_step && r->profile.risc.issue_width > 1u)
                paired = issue_alu_pair(r, s, r->stage[RDV_F], r->stage[RDV_X1],
                                        r->stage[RDV_X2]);
            r->issued += paired ? 2u : 1u;
            if (r->delay_slot_pending && s->pc == r->delay_slot_pc)
                r->delay_slot_pending = false;
        }
        if (issued != RDV_OK && issued != RDV_STALL_INPUT && issued != RDV_STALL_OUTPUT &&
            issued != RDV_STALL_DEPENDENCY)
            return rdv_risc_fail(r, issued, s);
        if (issued != RDV_OK) {
            r->stalls++;
            trace(r, "STALL", s->pc, s->ir.raw);
        }
    } else if (hold_x1 || (has_d && !decode_ready && (scalar || (!no_slot && !r->host_hold)))) {
        issued = RDV_STALL_DEPENDENCY;
        r->stalls++;
    }

    if (redirect) {
        uint32_t delay_pc = r->delay_slot_pc;
        uint32_t target = r->stage[RDV_X1]->target;
        if (r->stage[RDV_D]->valid && r->stage[RDV_D]->pc != delay_pc)
            return rdv_risc_fail(r, RDV_ERR_CONFIG, r->stage[RDV_D]);
        if (r->stage[RDV_F]->valid && r->stage[RDV_F]->pc != delay_pc)
            r->stage[RDV_F]->valid = false;
        if ((r->stage[RDV_D]->valid && r->stage[RDV_D]->pc == delay_pc) ||
            (r->stage[RDV_F]->valid && r->stage[RDV_F]->pc == delay_pc)) {
            /* The delay slot is already present. Discard wrong-path fetch. */
            r->fetch_request_active = false;
            r->fetch_pc = target;
            r->branch_redirect_pending = false;
        } else {
            /* Keep fetching PC+4 even if its memory request is pending.
             * Redirect the next fetch ONLY AFTER the slot arrives. */
            r->branch_redirect_pending = true;
            r->branch_redirect_target = target;
            if (r->fetch_request_active && r->fetch_request_pc != delay_pc)
                r->fetch_request_active = false;
            if (!r->fetch_request_active)
                r->fetch_pc = delay_pc;
        }
        trace(r, "REDIRECT", r->stage[RDV_X1]->pc, r->stage[RDV_X1]->ir.raw);
    }
    /* RDV-EVID-089: §5.7 inserts NOPs after decode while HoldRISC drains
     * older work. A branch executing in X1 therefore receives a NOP delay
     * slot; its token must not be inherited by a later host StateData write.
     * RDV-EVID-091: keep a separate host DecodePC slot marker. A later host
     * injection can explicitly supply that NOP without overwriting the first
     * branch-target instruction. The exact hold clocks remain inferred;
     * ordinary unheld branch-slot legality is unchanged. */
    if (!scalar && r->host_hold && r->delay_slot_pending && r->stage[RDV_X1]->valid &&
        (r->stage[RDV_X1]->ir.desc->cls == RDV_IC_BRANCH ||
         (r->stage[RDV_X1]->ir.desc->cls == RDV_IC_JUMP && r->stage[RDV_X1]->ir.opcode != 0x6bu &&
          r->stage[RDV_X1]->ir.opcode != 0x6du))) {
        r->delay_slot_pending = false;
        r->host_delay_slot_valid = true;
        if (r->branch_redirect_pending) {
            r->fetch_request_active = false;
            r->fetch_pc = r->branch_redirect_target;
            r->branch_redirect_pending = false;
        }
    }
    if (!scalar && no_slot) {
        r->stage[RDV_D]->valid = false;
        r->stage[RDV_F]->valid = false;
        r->fetch_request_active = false;
        r->delay_slot_pending = false;
        r->branch_redirect_pending = false;
        has_d = false;
    }

    /* Older X2 goes to W even if X1 is occupied for a second launch. */
    advance_latch(r, RDV_W, RDV_X2);
    if (!hold_x1) {
        advance_latch(r, RDV_X2, RDV_X1);
        if (issued == RDV_OK && (scalar || !r->host_hold)) {
            if (has_d)
                advance_latch(r, RDV_X1, RDV_D);
            advance_latch(r, RDV_D, RDV_F);
            if (scalar || (!no_slot && !r->stopping)) {
                if (paired)
                    fetch_into(r, r->stage[RDV_D], native && r->profile.risc.issue_width == 1u);
                if (!paired || r->stage[RDV_D]->valid)
            fetch_into(r, r->stage[RDV_F], native && r->profile.risc.issue_width == 1u);
            }
        }
    }
    if (!scalar && no_slot)
        r->stopping = true;
    if (!scalar && r->stopping) {
        unsigned k;
        bool pending = false;
        for (k = 0; k < RDV_PIPELINE_DEPTH; k++)
            pending |= r->stage[k]->valid;
        if (!pending) {
            r->halted = true;
            trace(r, "HALT", r->fetch_pc, 0u);
            return RDV_HALT;
        }
    }
    return issued;
}

rdv_result rdv_risc_tick(rdv_risc *r) {
    return risc_tick(r, false, NULL, NULL, false);
}

rdv_result rdv_risc_tick_single(rdv_risc *r) {
    return risc_tick(r, true, NULL, NULL, false);
}

rdv_result rdv_risc_tick_native(rdv_risc *r, bool single_step, rdv_x1_execute execute, void *user) {
    return risc_tick(r, single_step, execute, user, false);
}

static inline bool scalar_fetch_address(uint32_t address) {
    return address < RDV_LOCAL_MAX || address >= 0xfffe0000u;
}

static inline bool scalar_latch(const rdv_latch *l) {
    return !l->valid || (l->fast_scalar && !l->paired_raw && !l->has_graphics && !l->graphics_submitted);
}

static inline bool scalar_clock_ready(const rdv_risc *r) {
    if (!scalar_latch(r->stage[RDV_D]))
        return false;
    const rdv_latch *x2 = r->stage[RDV_X2];
    if (x2->valid && !x2->mem_done && x2->address >= RDV_LOCAL_MAX &&
        (x2->ir.desc->cls == RDV_IC_LOAD || x2->ir.desc->cls == RDV_IC_STORE))
        return false;
    if (!scalar_fetch_address(r->fetch_pc) ||
        (r->fetch_request_active && !scalar_fetch_address(r->fetch_request_pc)) ||
        (r->branch_redirect_pending && !scalar_fetch_address(r->branch_redirect_target)))
        return false;
    const rdv_latch *x1 = r->stage[RDV_X1];
    const uint8_t op = x1->ir.opcode;
    if (op >= 0x60u && op <= 0x6fu && x1->valid && !x1->executed) {
        const uint32_t next_pc = r->custom_profile ? x1->next_pc : pc_next(x1->pc);
        /* A redirect can fetch this clock. A ROM-relative target can land in
         * the peripheral window even though the original PC was in ROM. */
        if (op >= 0x60u && op <= 0x65u)
            return scalar_fetch_address(pc_relative(next_pc,
                rdv_sign_extend16((uint16_t)(x1->ir.raw >> 8u))));
        if (op == 0x68u || op == 0x6au)
            return scalar_fetch_address(pc_relative(next_pc, sign_extend24(x1->ir.imm24)));
        if (op == 0x6cu || op == 0x6eu)
            return scalar_fetch_address((uint32_t)(sign_extend24(x1->ir.imm24) * 4));
        if (op == 0x6fu)
            return scalar_fetch_address(x1->a);
    }
    return true;
}

unsigned rdv_risc_run_steady_native(rdv_risc *r, unsigned budget, rdv_result *last_rc,
                                    rdv_x1_execute execute, void *user, uint64_t *board_clock) {
    if (!r || !r->memory || !execute || !board_clock || *board_clock != r->cycles ||
        r->profile.risc.issue_width != 1u || r->custom_issue_rules || r->host_hold ||
        r->host_delay_slot_valid || r->halted || r->stopping || r->faulted || r->log ||
        rdv_risc_graphics_busy(r) || (r->graphics.tick && !r->graphics_tick_only_when_busy))
        return 0u;
    const uint32_t alias = r->memory->mmio_alias_base;
    if (alias && (alias < RDV_LOCAL_MAX || alias >= 0xfffe0000u - 0xffcu))
        return 0u;
    /* Once validated, these latches can only be replaced by an instruction
     * that passed the D-stage check in this run. */
    for (unsigned stage = RDV_X1; stage <= RDV_W; ++stage)
        if (!scalar_latch(r->stage[stage]))
            return 0u;

    unsigned done = 0u;
    rdv_result status = RDV_OK;
    while (done < budget && scalar_clock_ready(r)) {
        ++*board_clock;
        ++done;
        status = risc_tick(r, false, execute, user, true);
        if (status != RDV_OK && status != RDV_STALL_DEPENDENCY && status != RDV_STALL_MEMORY)
            break;
    }
    if (done && last_rc)
        *last_rc = status;
    return done;
}
static void sync_rotated_stages(rdv_risc *r, rdv_latch *const slots[RDV_PIPELINE_DEPTH]) {
    memcpy(r->stage, slots, sizeof(r->stage));
}

static inline rdv_result steady_read_reg(rdv_risc *r, const rdv_latch *x1, const rdv_latch *x2,
                                         uint8_t reg, uint32_t *out) {
    unsigned physical;
    if (reg < 32u) {
        *out = pipe_constants[reg];
        return RDV_OK;
    }
    physical = reg >= 128u ? (unsigned)reg : phys_reg(r, reg);
    if (x1->valid && x1->paired_raw && x1->dest_odd_physical == physical) {
        if (r->cycles < x1->odd_result_ready_cycle) {
            r->timing_counters.multiply_dependency_cycles++;
            return RDV_STALL_DEPENDENCY;
        }
        *out = x1->result_odd;
        return RDV_OK;
    }
    if (x1->valid && x1->writes_result && x1->dest_physical == physical) {
        if (x1->ir.desc->cls == RDV_IC_LOAD)
            return RDV_STALL_DEPENDENCY;
        if (r->cycles < x1->result_ready_cycle) {
            r->timing_counters.multiply_dependency_cycles++;
            return RDV_STALL_DEPENDENCY;
        }
        *out = x1->result;
        return RDV_OK;
    }
    if (x2->valid && x2->paired_raw && x2->dest_odd_physical == physical) {
        if (r->cycles < x2->odd_result_ready_cycle)
            return RDV_STALL_DEPENDENCY;
        *out = x2->result_odd;
        return RDV_OK;
    }
    if (x2->valid && x2->writes_result && x2->dest_physical == physical) {
        if ((x2->ir.desc->cls == RDV_IC_LOAD && !x2->mem_done) ||
            r->cycles < x2->result_ready_cycle)
            return RDV_STALL_DEPENDENCY;
        *out = x2->result;
        return RDV_OK;
    }
    *out = r->gpr[physical];
    return RDV_OK;
}

/* Pointer-rotating steady-state 5-stage pipeline loop: 100% bit-identical to
 * rdv_risc_tick() with full rdv_fabric cache/SDRAM accuracy and zero per-clock
 * latch copying. Bails cleanly before any non-scalar, special-register, MMIO,
 * graphics, HALT, or fault instruction so rdv_risc_tick() handles it. */
unsigned rdv_risc_run_steady(rdv_risc *r, unsigned budget, rdv_result *last_rc) {
    rdv_latch *st_f, *st_d, *st_x1, *st_x2, *st_w;
    rdv_fabric *fabric;
    unsigned done = 0u;
    rdv_result status = RDV_OK;
    if (!r || !r->memory || !budget || r->faulted || r->halted || r->stopping || r->host_hold ||
        r->custom_profile || r->strict_hazards || r->log || r->graphics_fill.valid ||
        r->graphics_tri.valid ||
        r->graphics_draw.valid ||
        (r->stage[RDV_X2]->valid && r->stage[RDV_X2]->graphics_submitted) ||
        (r->graphics.tick && !r->graphics_tick_only_when_busy))
        return 0u;
    fabric = r->timing_callback == rdv_fabric_timing ? (rdv_fabric *)r->timing_user : NULL;
    st_f = r->stage[RDV_F];
    st_d = r->stage[RDV_D];
    st_x1 = r->stage[RDV_X1];
    st_x2 = r->stage[RDV_X2];
    st_w = r->stage[RDV_W];

    while (done < budget) {
        rdv_result issued = RDV_OK;
        bool redirect = false, paired = false;
        bool has_d;
        if ((st_w->valid && !st_w->fast_scalar) ||
            (st_x2->valid &&
             (!st_x2->fast_scalar ||
              ((st_x2->ir.desc->cls == RDV_IC_LOAD || st_x2->ir.desc->cls == RDV_IC_STORE) &&
               st_x2->address >= 0xffe00000u))) ||
            (st_x1->valid && !st_x1->fast_scalar) ||
            (st_d->valid &&
             (!st_d->fast_scalar ||
              (r->delay_slot_pending &&
               (st_d->pc != r->delay_slot_pc || st_d->ir.desc->cls == RDV_IC_BRANCH ||
                (st_d->ir.desc->cls == RDV_IC_JUMP && st_d->ir.opcode != 0x6bu))))))
            break;

        r->cycles++;
        done++;

        /* W stage: retire completed scalar instruction */
        if (st_w->valid) {
            if (st_w->writes_result && st_w->dest >= 64u)
                retire_gpr(r, st_w->dest_physical, st_w->result);
            if (st_w->paired_raw)
                retire_gpr(r, st_w->dest_odd_physical, st_w->result_odd);
            r->retired += st_w->paired_raw ? 2u : 1u;
            r->timing_counters.retired_once_checks += st_w->paired_raw ? 2u : 1u;
            st_w->valid = false;
            st_w->has_graphics = false;
        }

        /* X2 stage: scalar memory transaction (or instant done for ALU/branch/jump) */
        if (st_x2->valid && !st_x2->mem_done) {
            const rdv_class cls = st_x2->ir.desc->cls;
            if (cls == RDV_IC_LOAD || cls == RDV_IC_STORE) {
                if (!st_x2->memory_requested) {
                    rdv_result rc;
                    uint32_t extra = 0u;
                    if (cls == RDV_IC_LOAD && fabric &&
                        rdv_fabric_dcache_timing_fast(fabric, st_x2->address, st_x2->width,
                                                      r->cycles, &extra)) {
                        st_x2->memory_ready_cycle = r->cycles + extra;
                        rc = RDV_OK;
                    } else {
                        rc = rdv_timing_schedule_fast(
                            r, cls == RDV_IC_STORE ? RDV_ACCESS_WRITE : RDV_ACCESS_READ, st_x2->pc,
                            st_x2->address, st_x2->width, &st_x2->memory_ready_cycle);
                    }
                    if (rc != RDV_OK) {
                        rdv_latch *slots[5] = {st_f, st_d, st_x1, st_x2, st_w};
                        sync_rotated_stages(r, slots);
                        status = rdv_risc_fail(r, rc, r->stage[RDV_X2]);
                        goto out_synced;
                    }
                    st_x2->memory_requested = true;
                    r->timing_counters.data_requests++;
                }
                if (r->cycles < st_x2->memory_ready_cycle) {
                    r->timing_counters.data_wait_cycles++;
                    r->stalls++;
                    status = RDV_STALL_MEMORY;
                    /* Coalesce remaining pure X2 data-wait cycles cleanly. */
                    if (done < budget && r->cycles + 1u < st_x2->memory_ready_cycle) {
                        uint64_t skip = st_x2->memory_ready_cycle - r->cycles - 1u;
                        if (skip > (uint64_t)(budget - done))
                            skip = (uint64_t)(budget - done);
                        r->cycles += skip;
                        r->stalls += skip;
                        r->timing_counters.data_wait_cycles += skip;
                        done += (unsigned)skip;
                    }
                    continue;
                }
                if (cls == RDV_IC_LOAD) {
                    uint32_t value = 0u;
                    rdv_result rc;
                    if (fabric &&
                        rdv_fabric_dcache_read_fast(fabric, st_x2->address, st_x2->width, &value)) {
                        rc = RDV_OK;
                    } else {
                        rc = rdv_memory_read(r->memory, st_x2->address, st_x2->width, &value);
                    }
                    if (rc != RDV_OK) {
                        rdv_latch *slots[5] = {st_f, st_d, st_x1, st_x2, st_w};
                        sync_rotated_stages(r, slots);
                        status = rdv_risc_fail(r, rc, r->stage[RDV_X2]);
                        goto out_synced;
                    }
                    st_x2->result = value;
                } else {
                    rdv_result rc =
                        rdv_memory_write(r->memory, st_x2->address, st_x2->width, st_x2->b);
                    if (rc != RDV_OK) {
                        rdv_latch *slots[5] = {st_f, st_d, st_x1, st_x2, st_w};
                        sync_rotated_stages(r, slots);
                        status = rdv_risc_fail(r, rc, r->stage[RDV_X2]);
                        goto out_synced;
                    }
                }
            }
            st_x2->mem_done = true;
        }

        /* X1 stage: execute scalar ALU / Load-Store EA / Branch / Jump */
        if (st_x1->valid && !st_x1->executed) {
            const rdv_instruction *i = &st_x1->ir;
            const uint8_t op = i->opcode;
            const rdv_class cls = i->desc->cls;
            st_x1->executed = true;
            st_x1->branch_taken = false;
            if (cls == RDV_IC_ALU) {
                if (op == 0x76u)
                    st_x1->result = i->imm16;
                else if (op == 0x77u)
                    st_x1->result = (uint32_t)i->imm16 << 16u;
                else {
                    st_x1->result = rdv_alu_eval_fast(op, st_x1->a, st_x1->b);
                    if ((op >= 0x18u && op <= 0x1du) || (op >= 0x08u && op <= 0x0du))
                        st_x1->result_ready_cycle = r->cycles + 1u;
                }
            } else if (cls == RDV_IC_LOAD || cls == RDV_IC_STORE) {
                const unsigned scale = (op == 0x70u || op == 0x78u)   ? 1u
                                       : (op == 0x71u || op == 0x79u) ? 2u
                                                                      : 4u;
                const unsigned offset = (cls == RDV_IC_STORE) ? i->d : i->s2;
                st_x1->width = (uint8_t)scale;
                st_x1->address = (st_x1->a + (uint32_t)offset * scale) & ~(uint32_t)(scale - 1u);
            } else if (cls == RDV_IC_BRANCH) {
                const int32_t v = (int32_t)st_x1->a;
                const bool taken = op == 0x60u   ? v == 0
                                   : op == 0x61u ? v != 0
                                   : op == 0x62u ? v >= 0
                                   : op == 0x63u ? v < 0
                                   : op == 0x64u ? v > 0
                                                 : v <= 0;
                const int32_t off = rdv_sign_extend16((uint16_t)(i->raw >> 8u));
                st_x1->target = pc_relative(pc_next(st_x1->pc), (int64_t)off);
                st_x1->branch_taken = taken;
                redirect = taken;
                r->branches++;
                r->delay_slot_pending = true;
                r->delay_slot_pc = pc_next(st_x1->pc);
            } else { /* RDV_IC_JUMP (non-halt) */
                if (op == 0x6bu) {
                    st_x1->result = pc_next(pc_next(st_x1->pc));
                } else {
                    if (op == 0x68u || op == 0x6au) {
                        st_x1->target =
                            pc_relative(pc_next(st_x1->pc), (int64_t)sign_extend24(i->imm24));
                        if (op == 0x6au)
                            st_x1->result = pc_next(pc_next(st_x1->pc));
                    } else if (op == 0x6cu || op == 0x6eu) {
                        st_x1->target = (uint32_t)((int64_t)sign_extend24(i->imm24) * 4);
                        if (op == 0x6eu)
                            st_x1->result = pc_next(pc_next(st_x1->pc));
                    } else { /* 0x6f jmprl */
                        st_x1->target = st_x1->a;
                        st_x1->result = pc_next(pc_next(st_x1->pc));
                    }
                    st_x1->branch_taken = true;
                    redirect = true;
                    r->branches++;
                    r->delay_slot_pending = true;
                    r->delay_slot_pc = pc_next(st_x1->pc);
                }
            }
            if (st_x1->writes_result && st_x1->dest >= 64u) {
                r->register_written_valid[st_x1->dest_physical] = 1u;
                r->register_written_issued[st_x1->dest_physical] =
                    r->issued - (st_x1->paired_raw != 0u);
            }
            if (st_x1->paired_raw) {
                execute_paired_alu(st_x1);
                finish_paired_alu(r, st_x1);
            }
        }

        /* D stage: scalar issue with X1/X2 forwarding */
        has_d = st_d->valid;
        if (has_d) {
            const rdv_instruction *i = &st_d->ir;
            const rdv_class cls = i->desc->cls;
            const uint8_t op = i->opcode;
            uint32_t av = 0u, bv = 0u;
            if (cls == RDV_IC_ALU) {
                if (i->desc->format != RDV_FMT_IMM16) {
                    issued = steady_read_reg(r, st_x1, st_x2, i->s2, &av);
                    if (issued == RDV_OK) {
                        if (i->desc->format == RDV_FMT_D_S2_S1)
                            issued = steady_read_reg(r, st_x1, st_x2, i->s1, &bv);
                        else
                            bv = i->s1;
                    }
                }
                if (issued == RDV_OK) {
                    st_d->a = av;
                    st_d->b = bv;
                    st_d->dest = i->d;
                    st_d->writes_result = true;
                    st_d->dest_physical =
                        i->d >= 128u ? i->d : (uint8_t)phys_reg(r, i->d);
                }
            } else if (cls == RDV_IC_LOAD) {
                issued = steady_read_reg(r, st_x1, st_x2, i->s1, &av);
                if (issued == RDV_OK) {
                    st_d->a = av;
                    st_d->b = 0u;
                    st_d->dest = i->d;
                    st_d->writes_result = true;
                    st_d->dest_physical =
                        i->d >= 128u ? i->d : (uint8_t)phys_reg(r, i->d);
                }
            } else if (cls == RDV_IC_STORE) {
                issued = steady_read_reg(r, st_x1, st_x2, i->s1, &av);
                if (issued == RDV_OK)
                    issued = steady_read_reg(r, st_x1, st_x2, i->s2, &bv);
                if (issued == RDV_OK) {
                    st_d->a = av;
                    st_d->b = bv;
                    st_d->dest = i->d;
                    st_d->writes_result = false;
                    st_d->dest_physical = i->d;
                }
            } else if (cls == RDV_IC_BRANCH) {
                issued = steady_read_reg(r, st_x1, st_x2, i->s1, &av);
                if (issued == RDV_OK) {
                    st_d->a = av;
                    st_d->b = 0u;
                    st_d->dest = i->d;
                    st_d->writes_result = false;
                    st_d->dest_physical = i->d;
                }
            } else { /* RDV_IC_JUMP */
                if (op == 0x6fu)
                    issued = steady_read_reg(r, st_x1, st_x2, i->s1, &av);
                if (issued == RDV_OK) {
                    const uint8_t dest = (op == 0x6au || op == 0x6eu) ? 254u : i->d;
                    st_d->a = av;
                    st_d->b = 0u;
                    st_d->dest = dest;
                    st_d->writes_result = op == 0x6au || op == 0x6bu || op == 0x6eu || op == 0x6fu;
                    st_d->dest_physical =
                        dest >= 128u ? dest : (uint8_t)phys_reg(r, dest);
                }
            }
            if (issued == RDV_OK) {
                paired = issue_alu_pair(r, st_d, st_f, st_x1, st_x2);
                r->issued += paired ? 2u : 1u;
                if (r->delay_slot_pending && st_d->pc == r->delay_slot_pc)
                    r->delay_slot_pending = false;
            } else {
                r->stalls++;
            }
        }

        if (redirect) {
            const uint32_t delay_pc = pc_next(st_x1->pc);
            const uint32_t target = st_x1->target;
            if (st_d->valid && st_d->pc != delay_pc) {
                rdv_latch *slots[5] = {st_f, st_d, st_x1, st_x2, st_w};
                sync_rotated_stages(r, slots);
                status = rdv_risc_fail(r, RDV_ERR_CONFIG, r->stage[RDV_D]);
                goto out_synced;
            }
            if (st_f->valid && st_f->pc != delay_pc)
                st_f->valid = false;
            if ((st_d->valid && st_d->pc == delay_pc) || (st_f->valid && st_f->pc == delay_pc)) {
                r->fetch_request_active = false;
                r->fetch_pc = target;
                r->branch_redirect_pending = false;
            } else {
                r->branch_redirect_pending = true;
                r->branch_redirect_target = target;
                if (r->fetch_request_active && r->fetch_request_pc != delay_pc)
                    r->fetch_request_active = false;
                if (!r->fetch_request_active)
                    r->fetch_pc = delay_pc;
            }
        }

        /* Rotate stage pointers — ZERO latch bytes copied! */
        if (issued == RDV_OK) {
            rdv_latch *free_slot = st_w;
            st_w = st_x2;
            st_x2 = st_x1;
            st_x1 = st_d;
            st_d = st_f;
            st_f = free_slot;
            st_f->valid = false;
            st_f->has_graphics = false;
            st_f->fast_scalar = false;

            if (paired) {
                fetch_into(r, st_d, false);
                if (!st_d->valid) {
                    status = issued;
                    continue;
                }
            }
            /* F stage: fetch next instruction into st_f */
            if (!r->fetch_request_active) {
                uint32_t extra = 0u;
                rdv_result frc;
                r->fetch_request_pc = r->fetch_pc;
                if (fabric && rdv_fabric_icache_timing_fast(fabric, r->fetch_pc, r->cycles,
                                                            &extra)) {
                    r->fetch_ready_cycle = r->cycles + extra;
                    frc = RDV_OK;
                } else {
                    frc = rdv_timing_schedule_fast(r, RDV_ACCESS_INSTRUCTION, r->fetch_pc,
                                                   r->fetch_pc, 4u, &r->fetch_ready_cycle);
                }
                if (frc != RDV_OK) {
                    memset(st_f, 0, offsetof(rdv_latch, graphics_write_physical));
                    st_f->valid = true;
                    st_f->pc = r->fetch_request_pc;
                    st_f->fetch_error = frc;
                    (void)rdv_decode_fast(0u, &st_f->ir);
                    r->fetch_pc = pc_next(r->fetch_request_pc);
                    status = issued;
                    continue;
                }
                r->fetch_request_active = true;
                r->timing_counters.fetch_requests++;
            }
            if (r->cycles < r->fetch_ready_cycle) {
                r->timing_counters.fetch_wait_cycles++;
            } else {
                uint32_t raw = 0u;
                rdv_result frc;
                if (fabric && rdv_fabric_icache_fetch_fast(fabric, r->fetch_request_pc, &raw)) {
                    frc = RDV_OK;
                } else {
                    frc = rdv_memory_fetch(r->memory, r->fetch_request_pc, &raw);
                }
                (void)rdv_decode_fast(raw, &st_f->ir);
                const bool fast = frc == RDV_OK && classify_fast_scalar(&st_f->ir);
                if (fast) {
                    st_f->fetch_error = RDV_OK;
                    st_f->valid = true;
                    st_f->executed = false;
                    st_f->mem_done = false;
                    st_f->writes_result = false;
                    st_f->branch_taken = false;
                    st_f->memory_requested = false;
                    st_f->result_ready_cycle = 0u;
                    st_f->has_graphics = false;
                    st_f->fast_scalar = true;
                    st_f->writes_odd = false;
                    st_f->paired_raw = 0u;
                    st_f->writes_clip = false;
                    st_f->writes_seg = false;
                    st_f->writes_seed = false;
                    st_f->pixel_write = false;
                    st_f->prefetch_request = false;
                    st_f->extra_x1_launch_cycles = 0u;
                    st_f->odd_result_ready_cycle = 0u;
                    st_f->graphics_write_count = 0u;
                    st_f->writes_graphics_count = false;
                    st_f->graphics_submitted = false;
                    st_f->pc = r->fetch_request_pc;
                } else {
                    rdv_instruction decoded = st_f->ir;
                    memset(st_f, 0, offsetof(rdv_latch, graphics_write_physical));
                    st_f->valid = true;
                    st_f->pc = r->fetch_request_pc;
                    st_f->fetch_error = frc;
                    st_f->ir = decoded;
                    st_f->fast_scalar = false;
                }
                if (r->branch_redirect_pending && st_f->pc == r->delay_slot_pc) {
                    r->fetch_pc = r->branch_redirect_target;
                    r->branch_redirect_pending = false;
                } else {
                    r->fetch_pc = pc_next(r->fetch_request_pc);
                }
                r->fetch_request_active = false;
            }
        } else {
            rdv_latch *free_slot = st_w;
            st_w = st_x2;
            st_x2 = st_x1;
            st_x1 = free_slot;
            st_x1->valid = false;
            st_x1->has_graphics = false;
            st_x1->fast_scalar = false;
        }
        status = issued;
    }

    {
        rdv_latch *slots[5] = {st_f, st_d, st_x1, st_x2, st_w};
        sync_rotated_stages(r, slots);
    }
out_synced:
    if (last_rc)
        *last_rc = status;
    return done;
}

uint64_t rdv_risc_run(rdv_risc *r, uint64_t max_cycles) {
    uint64_t i = 0u;
    while (i < max_cycles) {
        if (max_cycles - i > 1u && !r->strict_hazards) {
            unsigned chunk = (max_cycles - i) > 65536u ? 65536u : (unsigned)(max_cycles - i);
            rdv_result last_rc = RDV_OK;
            unsigned ran = rdv_risc_run_steady(r, chunk, &last_rc);
            if (ran) {
                i += ran;
                if (last_rc != RDV_OK && last_rc != RDV_STALL_INPUT &&
                    last_rc != RDV_STALL_OUTPUT && last_rc != RDV_STALL_DEPENDENCY &&
                    last_rc != RDV_STALL_MEMORY)
                    break;
                continue;
            }
        }
        {
            rdv_result rc = rdv_risc_tick(r);
            i++;
            if (rc != RDV_OK && rc != RDV_STALL_INPUT && rc != RDV_STALL_OUTPUT &&
                rc != RDV_STALL_DEPENDENCY && rc != RDV_STALL_MEMORY)
                break;
        }
    }
    return i;
}
