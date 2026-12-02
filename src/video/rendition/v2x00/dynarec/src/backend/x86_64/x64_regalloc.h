/* SPDX-License-Identifier: GPL-2.0-or-later
 * Multi-GPR Register Allocator for x86-64 Backend.
 *   Pinned:    RBP = vrd_cpu *, RBX = uint8_t *vram or ALU loop budget
 *   Scratch:   RAX, RCX, RDX
 *   AllocPool: 10 host GPRs, ordered by the current ABI's preservation rules.
 * Supports priority preloading from IR frequency profile, lazy load,
 * dirty tracking, LRU eviction, caller-saved flush around C calls,
 * and pinned zero-spill allocation for inner self-loops!
 */
#ifndef VRD_X64_REGALLOC_H
#define VRD_X64_REGALLOC_H

#include "vrd_ir.h"
#include "x64_emit.h"
#include <stddef.h>

#define X64_POOL_SIZE      10u
#define X64_TEMP_SPILL_OFF 48 /* [RSP + 48 + (t - 256)*4] */

#ifdef _WIN32
#define X64_CALLEE_SAVED_N 6u
static const int x64_pool_regs[X64_POOL_SIZE] = {
    X64_RSI, X64_RDI, X64_R12, X64_R13, X64_R14, X64_R15,
    X64_R8,  X64_R9,  X64_R10, X64_R11
};
#else
/* SysV passes the first two arguments in RDI/RSI, clobbering any cached
 * values in those registers even before control reaches the helper. */
#define X64_CALLEE_SAVED_N 4u
static const int x64_pool_regs[X64_POOL_SIZE] = {
    X64_R12, X64_R13, X64_R14, X64_R15,
    X64_RSI, X64_RDI, X64_R8,  X64_R9, X64_R10, X64_R11
};
#endif

typedef struct x64_slot {
    uint16_t vreg;      /* 128..255 physical GPR, 256..279 IR temp, VRD_REG_NONE if free */
    uint32_t last_use;
    bool     dirty;
    bool     pinned;    /* true for loop-pinned GPRs in zero-spill self-loops */
} x64_slot;

typedef struct x64_ra {
    x64_slot slots[X64_POOL_SIZE];
    uint32_t tick;
    bool     evicted_any;
} x64_ra;

static inline void x64_ra_init(x64_ra *ra) {
    ra->tick = 1u;
    ra->evicted_any = false;
    for (unsigned i = 0u; i < X64_POOL_SIZE; ++i) {
        ra->slots[i].vreg     = VRD_REG_NONE;
        ra->slots[i].last_use = 0u;
        ra->slots[i].dirty    = false;
        ra->slots[i].pinned   = false;
    }
}

static inline void x64_ra_load_vreg(x64_buf *b, int hreg, uint16_t vreg) {
    if (vreg >= 128u && vreg < 256u) {
        x64_load32(b, hreg, X64_RBP, (int32_t)(vreg * 4u));
    } else if (vreg >= VRD_REG_TEMP_BASE && vreg < VRD_IR_REG_LIMIT) {
        x64_load32(b, hreg, X64_RSP, X64_TEMP_SPILL_OFF + (int32_t)((vreg - VRD_REG_TEMP_BASE) * 4u));
    }
}

static inline void x64_ra_store_vreg(x64_buf *b, int hreg, uint16_t vreg) {
    if (vreg >= 128u && vreg < 256u) {
        x64_store32(b, X64_RBP, (int32_t)(vreg * 4u), hreg);
    } else if (vreg >= VRD_REG_TEMP_BASE && vreg < VRD_IR_REG_LIMIT) {
        x64_store32(b, X64_RSP, X64_TEMP_SPILL_OFF + (int32_t)((vreg - VRD_REG_TEMP_BASE) * 4u), hreg);
    }
}

static inline int x64_ra_find(const x64_ra *ra, uint16_t vreg) {
    for (unsigned i = 0u; i < X64_POOL_SIZE; ++i) {
        if (ra->slots[i].vreg == vreg)
            return (int)i;
    }
    return -1;
}

static inline uint32_t x64_temp_bit(uint16_t vreg) {
    return vreg >= VRD_REG_TEMP_BASE && vreg < VRD_IR_REG_LIMIT ?
           UINT32_C(1) << (vreg - VRD_REG_TEMP_BASE) : 0u;
}

static inline void x64_ra_discard_temp(x64_ra *ra, uint16_t vreg, uint32_t live) {
    const uint32_t bit = x64_temp_bit(vreg);
    if (bit && !(live & bit)) {
        const int slot = x64_ra_find(ra, vreg);
        if (slot >= 0)
            ra->slots[slot] = (x64_slot){.vreg = VRD_REG_NONE};
    }
}

static inline int x64_ra_pick_victim(x64_ra *ra, uint16_t avoid1, uint16_t avoid2) {
    int best = -1;
    uint32_t oldest = 0xffffffffu;
    for (unsigned i = 0u; i < X64_POOL_SIZE; ++i) {
        if (ra->slots[i].vreg == VRD_REG_NONE)
            return (int)i;
    }
    for (unsigned i = 0u; i < X64_POOL_SIZE; ++i) {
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
        for (unsigned i = 0u; i < X64_POOL_SIZE; ++i) {
            if (!ra->slots[i].pinned)
                return (int)i;
        }
        best = (int)(X64_POOL_SIZE - 1u);
    }
    return best;
}

/* Ensure vreg is in a host register for reading; never evicts avoid_vreg. */
static inline int x64_ra_read(x64_ra *ra, x64_buf *b, uint16_t vreg, uint16_t avoid_vreg) {
    int s = x64_ra_find(ra, vreg);
    if (s >= 0) {
        ra->slots[s].last_use = ++ra->tick;
        return x64_pool_regs[s];
    }
    s = x64_ra_pick_victim(ra, avoid_vreg, VRD_REG_NONE);
    if (ra->slots[s].vreg != VRD_REG_NONE) {
        ra->evicted_any = true;
        if (ra->slots[s].dirty)
            x64_ra_store_vreg(b, x64_pool_regs[s], ra->slots[s].vreg);
    }
    x64_ra_load_vreg(b, x64_pool_regs[s], vreg);
    ra->slots[s].vreg     = vreg;
    ra->slots[s].dirty    = false;
    ra->slots[s].last_use = ++ra->tick;
    return x64_pool_regs[s];
}

/* Allocate host register for writing vreg (no memory load needed if newly allocated). */
static inline int x64_ra_write(x64_ra *ra, x64_buf *b, uint16_t vreg,
                               uint16_t avoid1, uint16_t avoid2) {
    int s = x64_ra_find(ra, vreg);
    if (s >= 0) {
        ra->slots[s].dirty    = true;
        ra->slots[s].last_use = ++ra->tick;
        return x64_pool_regs[s];
    }
    s = x64_ra_pick_victim(ra, avoid1, avoid2);
    if (ra->slots[s].vreg != VRD_REG_NONE) {
        ra->evicted_any = true;
        if (ra->slots[s].dirty)
            x64_ra_store_vreg(b, x64_pool_regs[s], ra->slots[s].vreg);
    }
    ra->slots[s].vreg     = vreg;
    ra->slots[s].dirty    = true;
    ra->slots[s].last_use = ++ra->tick;
    return x64_pool_regs[s];
}

/* Flush all dirty guest GPRs (128..255) to cpu->gpr[], preserving cache state if keep_valid. */
static inline void x64_ra_flush_gprs(x64_ra *ra, x64_buf *b, bool keep_valid) {
    for (unsigned i = 0u; i < X64_POOL_SIZE; ++i) {
        uint16_t v = ra->slots[i].vreg;
        if (v >= 128u && v < 256u && ra->slots[i].dirty) {
            x64_ra_store_vreg(b, x64_pool_regs[i], v);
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

/* Spill and invalidate all caller-saved slots before setting up helper arguments. */
static inline void x64_ra_prepare_call(x64_ra *ra, x64_buf *b, bool flush_all_gprs) {
    for (unsigned i = 0u; i < X64_POOL_SIZE; ++i) {
        uint16_t v = ra->slots[i].vreg;
        if (v == VRD_REG_NONE)
            continue;
        bool is_caller_saved = (i >= X64_CALLEE_SAVED_N);
        if (is_caller_saved) {
            if (ra->slots[i].dirty)
                x64_ra_store_vreg(b, x64_pool_regs[i], v);
            ra->slots[i].vreg   = VRD_REG_NONE;
            ra->slots[i].dirty  = false;
            ra->slots[i].pinned = false;
        } else if (flush_all_gprs && v >= 128u && v < 256u && ra->slots[i].dirty) {
            x64_ra_store_vreg(b, x64_pool_regs[i], v);
            ra->slots[i].dirty = false;
        }
    }
}

/* A conditional helper call rejoins the inline path with the same live cache. */
static inline void x64_ra_restore_call(const x64_ra *ra, x64_buf *b) {
    for (unsigned i = X64_CALLEE_SAVED_N; i < X64_POOL_SIZE; ++i) {
        const uint16_t v = ra->slots[i].vreg;
        if (v != VRD_REG_NONE)
            x64_ra_load_vreg(b, x64_pool_regs[i], v);
    }
}

/* The block has already been checked to fit every guest register and temp. */
static inline void x64_ra_preload_loop(x64_ra *ra, x64_buf *b, const vrd_ir_block *ir,
                                       int budget_reg) {
    for (unsigned i = 0u; i < X64_POOL_SIZE; ++i) {
        if (x64_pool_regs[i] == budget_reg) {
            ra->slots[i].vreg = VRD_IR_REG_LIMIT;
            ra->slots[i].pinned = true;
        }
    }
    unsigned slot = 0u;
    for (uint16_t r = 128u; r < 256u; ++r) {
        if (!ir->gpr_reads[r] && !ir->gpr_writes[r])
            continue;
        if (x64_pool_regs[slot] == budget_reg)
            ++slot;
        x64_ra_load_vreg(b, x64_pool_regs[slot], r);
        ra->slots[slot].vreg     = r;
        /* A call early in the body can see values from a previous iteration. */
        ra->slots[slot].dirty    = ir->gpr_writes[r] != 0u;
        ra->slots[slot].pinned   = true;
        ra->slots[slot].last_use = ++ra->tick;
        ++slot;
    }
}

#endif
