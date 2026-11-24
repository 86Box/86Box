/* SPDX-License-Identifier: GPL-2.0-or-later
 * 17-GPR Multi-Register Allocator for AArch64 (ARM64) Backend.
 *   Pinned:    X19 = vrd_cpu *, X20 = vram, W21 = vram_mask, X22 = smc_bitmap
 *   Scratch:   X0..X4 (args/ret), X16, X17
 *   AllocPool: 17 host GPRs (6 callee-saved: W23..W28; 11 caller-saved: W5..W15)
 */
#ifndef VRD_A64_REGALLOC_H
#define VRD_A64_REGALLOC_H

#include "a64_emit.h"
#include "vrd_ir.h"

#define A64_POOL_SIZE      17u
#define A64_CALLEE_SAVED_N 6u
#define A64_TEMP_SPILL_OFF 0u /* [SP + 0 .. 95] */

static const int a64_pool_regs[A64_POOL_SIZE] = {
    A64_X23, A64_X24, A64_X25, A64_X26, A64_X27, A64_X28, /* callee-saved (0..5) */
    A64_X5,  A64_X6,  A64_X7,  A64_X8,  A64_X9,  A64_X10, /* caller-saved (6..16) */
    A64_X11, A64_X12, A64_X13, A64_X14, A64_X15
};

typedef struct a64_slot {
    uint16_t vreg;
    uint32_t last_use;
    bool     dirty;
    bool     pinned;
} a64_slot;

typedef struct a64_ra {
    a64_slot slots[A64_POOL_SIZE];
    uint32_t tick;
    bool     evicted_any;
} a64_ra;

static inline void a64_ra_init(a64_ra *ra) {
    ra->tick = 1u;
    ra->evicted_any = false;
    for (unsigned i = 0u; i < A64_POOL_SIZE; ++i) {
        ra->slots[i].vreg     = VRD_REG_NONE;
        ra->slots[i].last_use = 0u;
        ra->slots[i].dirty    = false;
        ra->slots[i].pinned   = false;
    }
}

static inline void a64_ra_load_vreg(a64_buf *b, int hreg, uint16_t vreg) {
    if (vreg >= 128u && vreg < 256u) {
        a64_ldr_w(b, hreg, A64_X19, (uint32_t)vreg * 4u);
    } else if (vreg >= VRD_REG_TEMP_BASE && vreg < VRD_IR_REG_LIMIT) {
        a64_ldr_w(b, hreg, A64_SP, A64_TEMP_SPILL_OFF + (uint32_t)(vreg - VRD_REG_TEMP_BASE) * 4u);
    }
}

static inline void a64_ra_store_vreg(a64_buf *b, int hreg, uint16_t vreg) {
    if (vreg >= 128u && vreg < 256u) {
        a64_str_w(b, hreg, A64_X19, (uint32_t)vreg * 4u);
    } else if (vreg >= VRD_REG_TEMP_BASE && vreg < VRD_IR_REG_LIMIT) {
        a64_str_w(b, hreg, A64_SP, A64_TEMP_SPILL_OFF + (uint32_t)(vreg - VRD_REG_TEMP_BASE) * 4u);
    }
}

static inline int a64_ra_find(const a64_ra *ra, uint16_t vreg) {
    for (unsigned i = 0u; i < A64_POOL_SIZE; ++i) {
        if (ra->slots[i].vreg == vreg)
            return (int)i;
    }
    return -1;
}

static inline int a64_ra_pick_victim(a64_ra *ra, uint16_t avoid1, uint16_t avoid2) {
    int best = -1;
    uint32_t oldest = 0xffffffffu;
    for (unsigned i = 0u; i < A64_POOL_SIZE; ++i) {
        if (ra->slots[i].vreg == VRD_REG_NONE)
            return (int)i;
    }
    for (unsigned i = 0u; i < A64_POOL_SIZE; ++i) {
        if (ra->slots[i].pinned)
            continue;
        if (ra->slots[i].vreg == avoid1 || ra->slots[i].vreg == avoid2)
            continue;
        if (ra->slots[i].last_use < oldest) {
            oldest = ra->slots[i].last_use;
            best   = (int)i;
        }
    }
    if (best < 0) {
        for (unsigned i = 0u; i < A64_POOL_SIZE; ++i)
            if (!ra->slots[i].pinned)
                return (int)i;
        best = (int)(A64_POOL_SIZE - 1u);
    }
    return best;
}

static inline int a64_ra_read(a64_ra *ra, a64_buf *b, uint16_t vreg, uint16_t avoid_vreg) {
    int s = a64_ra_find(ra, vreg);
    if (s >= 0) {
        ra->slots[s].last_use = ++ra->tick;
        return a64_pool_regs[s];
    }
    s = a64_ra_pick_victim(ra, avoid_vreg, VRD_REG_NONE);
    if (ra->slots[s].vreg != VRD_REG_NONE) {
        ra->evicted_any = true;
        if (ra->slots[s].dirty)
            a64_ra_store_vreg(b, a64_pool_regs[s], ra->slots[s].vreg);
    }
    a64_ra_load_vreg(b, a64_pool_regs[s], vreg);
    ra->slots[s].vreg     = vreg;
    ra->slots[s].dirty    = false;
    ra->slots[s].last_use = ++ra->tick;
    return a64_pool_regs[s];
}

static inline int a64_ra_write(a64_ra *ra, a64_buf *b, uint16_t vreg,
                               uint16_t avoid1, uint16_t avoid2) {
    int s = a64_ra_find(ra, vreg);
    if (s >= 0) {
        ra->slots[s].dirty    = true;
        ra->slots[s].last_use = ++ra->tick;
        return a64_pool_regs[s];
    }
    s = a64_ra_pick_victim(ra, avoid1, avoid2);
    if (ra->slots[s].vreg != VRD_REG_NONE) {
        ra->evicted_any = true;
        if (ra->slots[s].dirty)
            a64_ra_store_vreg(b, a64_pool_regs[s], ra->slots[s].vreg);
    }
    ra->slots[s].vreg     = vreg;
    ra->slots[s].dirty    = true;
    ra->slots[s].last_use = ++ra->tick;
    return a64_pool_regs[s];
}

static inline void a64_ra_flush_gprs(a64_ra *ra, a64_buf *b, bool keep_valid) {
    for (unsigned i = 0u; i < A64_POOL_SIZE; ++i) {
        uint16_t v = ra->slots[i].vreg;
        if (v >= 128u && v < 256u && ra->slots[i].dirty) {
            a64_ra_store_vreg(b, a64_pool_regs[i], v);
            if (!keep_valid)
                ra->slots[i].dirty = false;
        }
        if (!keep_valid) {
            ra->slots[i].vreg   = VRD_REG_NONE;
            ra->slots[i].dirty  = false;
            ra->slots[i].pinned = false;
        }
    }
}

static inline void a64_ra_prepare_call(a64_ra *ra, a64_buf *b, bool flush_all_gprs) {
    for (unsigned i = 0u; i < A64_POOL_SIZE; ++i) {
        uint16_t v = ra->slots[i].vreg;
        if (v == VRD_REG_NONE)
            continue;
        bool is_caller_saved = (i >= A64_CALLEE_SAVED_N);
        if (is_caller_saved) {
            if (ra->slots[i].dirty)
                a64_ra_store_vreg(b, a64_pool_regs[i], v);
            ra->slots[i].vreg   = VRD_REG_NONE;
            ra->slots[i].dirty  = false;
            ra->slots[i].pinned = false;
        } else if (flush_all_gprs && v >= 128u && v < 256u && ra->slots[i].dirty) {
            a64_ra_store_vreg(b, a64_pool_regs[i], v);
            ra->slots[i].dirty = false;
        }
    }
}

/* Preserve the register allocation on both sides of an optional memory helper. */
static inline void a64_ra_save_memory_call(const a64_ra *ra, a64_buf *b, bool flush_all_gprs) {
    for (unsigned i = 0u; i < A64_POOL_SIZE; ++i) {
        const uint16_t v = ra->slots[i].vreg;
        if (ra->slots[i].dirty && (i >= A64_CALLEE_SAVED_N ||
                                  (flush_all_gprs && v >= 128u && v < 256u)))
            a64_ra_store_vreg(b, a64_pool_regs[i], v);
    }
}

static inline void a64_ra_restore_memory_call(const a64_ra *ra, a64_buf *b) {
    for (unsigned i = A64_CALLEE_SAVED_N; i < A64_POOL_SIZE; ++i) {
        const uint16_t v = ra->slots[i].vreg;
        if (v != VRD_REG_NONE)
            a64_ra_load_vreg(b, a64_pool_regs[i], v);
    }
}

static inline void a64_ra_preload_loop(a64_ra *ra, a64_buf *b, const vrd_ir_block *ir) {
    unsigned i = 0u;
    for (uint16_t r = 128u; r < 256u; ++r) {
        if (!(ir->gpr_reads[r] || ir->gpr_writes[r]))
            continue;
        a64_ra_load_vreg(b, a64_pool_regs[i], r);
        ra->slots[i].vreg     = r;
        ra->slots[i].pinned   = true;
        ra->slots[i].last_use = ++ra->tick;
        ++i;
    }
}

#endif
