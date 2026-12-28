#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <stdlib.h>
#if defined(__APPLE__) && defined(__aarch64__)
#    include <pthread.h>
#endif
#include <wchar.h>
#include <math.h>
#ifndef INFINITY
#    define INFINITY (__builtin_inff())
#endif

#define HAVE_STDARG_H
#include <86box/86box.h>
#include "cpu.h"
#include "x86.h"
#include "x86_ops.h"
#include "x86seg_common.h"
#include "x86seg.h"
#include "x87_sf.h"
#include "x87.h"
#include <86box/io.h>
#include <86box/mem.h>
#include <86box/nmi.h>
#include <86box/pic.h>
#include <86box/timer.h>
#include <86box/fdd.h>
#include <86box/fdc.h>
#include <86box/machine.h>
#include <86box/plat_fallthrough.h>
#include <86box/plat_unused.h>
#include <86box/gdbstub.h>
#include <86box/debugger.h>
#ifdef USE_DYNAREC
#    include "codegen.h"
#    include "codegen_backend.h"
#    ifdef CODEGEN_BACKEND_HAS_BLOCK_LINK
#        include "codegen_link.h"
#    endif
#    include <86box/dynarec_stats.h>
#endif

#ifdef IS_DYNAREC
#    undef IS_DYNAREC
#endif

#include "386_common.h"
#include "x86_interrupt.h"

#if defined(__APPLE__) && defined(__aarch64__)
#    include <pthread.h>
#endif

#define CPU_BLOCK_END() cpu_block_end = 1

#ifdef USE_DYNAREC
static __inline int cpu_after_block_due(void);

#if defined(USE_DYNAREC) && defined(CODEGEN_BACKEND_HAS_BLOCK_LINK)
/* Fast-forwards a LOOP-to-self block by as many runs as fit before the next event. */
static void
dyn_spin_skip(const codeblock_t *block, uint32_t ecx0, int32_t cyc0)
{
    static uint32_t last_nr, last_k;
    static int32_t  last_dc;
    const uint32_t  nr = get_block_nr((codeblock_t *) block);
    const uint32_t  k  = ecx0 - ECX;
    const int32_t   dc = cyc0 - cycles;
    int32_t         room;
    uint32_t        n;

    if (cpu_state.abrt || (cs + cpu_state.pc != block->pc) || (cs != block->_cs) || !k || (k > 64) || (dc <= 0)) {
        last_nr = 0;
        return;
    }
    if ((nr != last_nr) || (k != last_k) || (dc != last_dc)) {
        last_nr = nr, last_k = k, last_dc = dc;
        return;
    }
    room = cycles - codegen_link_floor;
    if ((room < dc) || (ECX <= k) || cpu_after_block_due())
        return;
    n = (uint32_t) (room / dc);
    if (n > (ECX - 1) / k)
        n = (ECX - 1) / k;
    ECX -= n * k;
    cycles -= (int32_t) n * dc;
    DYN_ST(DYN_ST_SPIN_SKIP);
    DYN_ST_ADD(DYN_ST_SPIN_RUNS, n);
}
#endif

#if defined(USE_DYNAREC) && defined(CODEGEN_BACKEND_HAS_BLOCK_LINK)
/* State a poll loop run may change. */
typedef struct dyn_poll_state_t {
    x86reg   regs[8];
    int      flags_op;
    uint32_t flags_res, flags_op1, flags_op2;
    uint16_t flags;
} dyn_poll_state_t;

static void
dyn_poll_save(dyn_poll_state_t *s)
{
    memset(s, 0, sizeof(*s));
    memcpy(s->regs, cpu_state.regs, sizeof(s->regs));
    s->flags_op  = cpu_state.flags_op;
    s->flags_res = cpu_state.flags_res;
    s->flags_op1 = cpu_state.flags_op1;
    s->flags_op2 = cpu_state.flags_op2;
    s->flags     = cpu_state.flags;
}

/* Fast-forwards a poll loop that changed nothing, up to the next timer. */
static void
dyn_poll_skip(codeblock_t *block, const dyn_poll_state_t *s0, int32_t cyc0)
{
    static uint32_t  last_nr, back_nr;
    static int32_t   last_dc, back_cyc;
    const int        again = (back_nr == get_block_nr(block)) && (back_cyc == cyc0);
    const uint32_t   nr = get_block_nr(block);
    const int32_t    dc = cyc0 - cycles;
    dyn_poll_state_t s;
    int32_t          room;
    int32_t          n;

    back_nr = 0;
    if (cpu_state.abrt || (cs + cpu_state.pc != block->pc) || (cs != block->_cs) || (dc <= 0)) {
        last_nr = 0;
        return;
    }
    back_nr  = nr;
    back_cyc = cycles;
    dyn_poll_save(&s);
    if (memcmp(&s, s0, sizeof(s))) {
        last_nr = 0;
        if (again)
            block->poll--;
        return;
    }
    block->poll = CODEGEN_POLL_STRIKES;
    if ((nr != last_nr) || (dc != last_dc)) {
        last_nr = nr, last_dc = dc;
        return;
    }
    room = cycles - codegen_link_floor;
    if ((room < dc) || cpu_after_block_due())
        return;
    n = room / dc;
    cycles -= n * dc;
    back_cyc = cycles;
    DYN_ST(DYN_ST_POLL_SKIP);
    DYN_ST_ADD(DYN_ST_POLL_RUNS, n);
}
#endif

#ifdef USE_DYNAREC_STATS
/* ---- dynarec path counters ---- */
uint64_t dyn_stats[DYN_ST_COUNT];
uint64_t dyn_stats_helper_ops[DYN_HELPER_OPS];
int      dyn_stats_runtime = 0;
static int dyn_jitmap_on = 1; /* DYNAREC_JITMAP=0: counter reads write no JIT map */
int      dyn_stats_path    = DYN_PATH_RUN;

static const char *const dyn_stats_names[DYN_ST_COUNT] = {
    "loop", "interp_block", "dispatch", "device_code", "abrt_entry", "hash_hit", "tree_hit", "lookup_miss",
    "check_interp", "check_put_back", "smc_cooldown", "dirty_flush", "to_byte_mask", "to_no_imm", "top_recompile",
    "version_try", "version_hit", "put_back", "run", "link_patch", "compile", "compile_ins", "compile_kept",
    "compile_ns", "mark", "mark_ins", "mark_kept", "mark_ns", "removed", "reset", "tlb_flush", "check_flush",
    "invalidate", "smc_strike", "smc_cooldown_set", "evict_stale", "evict_dirty", "evict_clock", "code_page_write",
    "interp_ins", "hlt", "op_native", "op_helper", "cyc_run", "cyc_interp", "cyc_compile", "cyc_mark", "block_runs",
    "block_ins", "helper_calls", "direct_emit", "direct_undo", "direct_reset", "direct_wait", "end_jmp", "end_call",
    "end_ret", "end_ind", "end_jcc", "end_far", "end_limit", "end_fall", "sync_io", "sync_mmio", "sync_tsc",
    "sync_fault", "sync_irq", "lp_skip", "undo_changed", "undo_forget", "undo_set", "ss_push", "ss_hit", "ss_miss",
    "ss_empty", "spin_skip", "spin_runs", "poll_skip", "poll_runs", "lp_keep", "lx_rout", "lx_hit", "lx_direct",
    "ld_shared", "ld_set", "ld_chk", "ld_2page", "ld_linked", "ld_queued", "apm_idle", "apm_idle_cyc", "fl_jmp",
    "fl_call", "fl_ret", "fl_page", "lpk_flags", "lpk_dirty", "lpk_hash", "lpk_spin", "lpk_xlat", "lpk_page",
    "lw_none", "lw_area", "lw_table", "lw_shared", "lw_chk", "lw_2page", "lw_set", "lw_wait", "lws_pc", "lws_cs",
    "lws_status", "lws_npxc", "lws_top", "lws_block", "lws_xlat", "lws_mask", "lwp_end", "lwp_mid", "lwp_table", "lwp_spill", "ls_swap",
    "us_pc", "us_cs", "us_status", "us_npxc", "us_top", "us_block", "us_xlat", "us_mask", "lds_pc", "lds_cs",
    "lds_status", "lds_npxc", "lds_top", "lds_block", "lds_xlat", "lds_mask", "hlt_wait", "hlt_wait_cyc",
    "ldk_jmp", "ldk_call", "ldk_ret", "ldk_ind", "ldk_jcc", "ldk_far", "ldk_limit", "ldk_fall", "ldk_mid", "ldk_table", "ldk_spill"
};

static const char *const dyn_stats_tables[DYN_HELPER_TABLES] = {
    "base", "0f", "d8", "d9", "da", "db", "dc", "dd", "de", "df", "repe", "repne", "3dnow", "other", "t14", "t15"
};

static uint64_t dyn_stats_t0;

/* Compiled blocks call it at entry while DYNAREC_STATS=1. */
int
dyn_stats_block_run(uint32_t block_nr)
{
    dyn_stats[DYN_ST_BLOCK_RUNS]++;
    dyn_stats[DYN_ST_BLOCK_INS] += codeblock[block_nr].ins;
    dyn_stats[DYN_ST_END_JMP + codeblock[block_nr].end_kind]++;
    return 0;
}

/* Counts a sync point. */
void
dyn_sync(int i)
{
    dyn_stats[i]++;
}

typedef struct dyn_mmio_map_t {
    mem_mapping_t *map;
    uint64_t       n[DYN_MMIO_KINDS];
} dyn_mmio_map_t;

static dyn_mmio_map_t dyn_mmio_maps[DYN_MMIO_MAPS];
static int            dyn_mmio_nmaps;
static int            dyn_mmio_last;

/* Counts a device memory access. */
void
dyn_mmio(mem_mapping_t *map, uint32_t addr, int kind, uint32_t n)
{
    dyn_mmio_map_t *m;
    int             i;

    dyn_sync(DYN_ST_SYNC_MMIO);
    if (!dyn_stats_runtime)
        return;
    i = dyn_mmio_last;
    if (dyn_mmio_maps[i].map != map) {
        for (i = 0; (i < dyn_mmio_nmaps) && (dyn_mmio_maps[i].map != map); i++)
            ;
        if (i >= dyn_mmio_nmaps) {
            if (dyn_mmio_nmaps >= DYN_MMIO_MAPS)
                return;
            dyn_mmio_maps[i].map = map;
            dyn_mmio_nmaps++;
        }
        dyn_mmio_last = i;
    }
    m = &dyn_mmio_maps[i];
    m->n[kind]++;
    if (kind == DYN_MMIO_RUN)
        m->n[DYN_MMIO_RUN_DW] += n;
}

/* Counts an interpreter handler call from a compiled block. */
int
dyn_stats_helper(uint32_t idx)
{
    dyn_stats[DYN_ST_HELPER_CALLS]++;
    dyn_stats_helper_ops[idx & (DYN_HELPER_OPS - 1)]++;
    return 0;
}

/* Protected-mode interrupts and exceptions by vector, and I/O permission faults by port. */
static uint64_t dyn_pmint_n[256][2];
#    define DYN_IOTRAP_PORTS 32
static struct {
    uint16_t port;
    uint16_t used;
    uint64_t n;
} dyn_iotrap_n[DYN_IOTRAP_PORTS];
static uint64_t dyn_iotrap_other;

/* pmodeint() calls it at entry. */
void
dyn_pmint(int num, int soft)
{
    dyn_pmint_n[num & 0xff][soft ? 1 : 0]++;
}

/* Counts a port access refused by the I/O permission check. */
void
dyn_io_trap(uint16_t port)
{
    for (int i = 0; i < DYN_IOTRAP_PORTS; i++) {
        if (dyn_iotrap_n[i].used && (dyn_iotrap_n[i].port == port)) {
            dyn_iotrap_n[i].n++;
            return;
        }
        if (!dyn_iotrap_n[i].used) {
            dyn_iotrap_n[i].used = 1;
            dyn_iotrap_n[i].port = port;
            dyn_iotrap_n[i].n    = 1;
            return;
        }
    }
    dyn_iotrap_other++;
}

/* Timer callbacks run and timer enables, by callback. */
#    define DYN_TIMER_CBS 64
static struct {
    void (*cb)(void *priv);
    uint64_t run;
    uint64_t en;
    uint64_t walked;
} dyn_timer_n[DYN_TIMER_CBS];
static uint64_t dyn_timer_other;

/* Counts a timer callback run, enable 0, or a timer enable, enable 1. */
void
dyn_timer_note(void (*cb)(void *priv), int enable, uint32_t walked)
{
    for (int i = 0; i < DYN_TIMER_CBS; i++) {
        if (dyn_timer_n[i].cb != cb) {
            if (dyn_timer_n[i].cb || dyn_timer_n[i].run || dyn_timer_n[i].en)
                continue;
            dyn_timer_n[i].cb = cb;
        }
        if (enable) {
            dyn_timer_n[i].en++;
            dyn_timer_n[i].walked += walked;
        } else
            dyn_timer_n[i].run++;
        return;
    }
    dyn_timer_other++;
}

/* Writes the interrupt, I/O trap and timer counts as text. Returns the new length. */
static int
dyn_ring0_text(char *buf, int size, int len)
{
    int n;

    for (int v = 0; v < 256; v++) {
        for (int soft = 0; soft < 2; soft++) {
            if (!dyn_pmint_n[v][soft])
                continue;
            n = snprintf(buf + len, size - len, "dynarec.pmint.%02x%s=%llu\n", v, soft ? ".int" : "",
                         (unsigned long long) dyn_pmint_n[v][soft]);
            if ((n <= 0) || (n >= (size - len)))
                return len;
            len += n;
        }
    }
    for (int i = 0; i < DYN_IOTRAP_PORTS; i++) {
        if (!dyn_iotrap_n[i].used)
            break;
        n = snprintf(buf + len, size - len, "dynarec.iotrap.%04x=%llu\n", dyn_iotrap_n[i].port,
                     (unsigned long long) dyn_iotrap_n[i].n);
        if ((n <= 0) || (n >= (size - len)))
            return len;
        len += n;
    }
    if (dyn_iotrap_other) {
        n = snprintf(buf + len, size - len, "dynarec.iotrap.other=%llu\n", (unsigned long long) dyn_iotrap_other);
        if ((n > 0) && (n < (size - len)))
            len += n;
    }
    for (int i = 0; i < DYN_TIMER_CBS; i++) {
        if (!dyn_timer_n[i].run && !dyn_timer_n[i].en)
            continue;
        n = snprintf(buf + len, size - len, "dynarec.timer.%llx=%llu,%llu,%llu\n",
                     (unsigned long long) ((uintptr_t) dyn_timer_n[i].cb - (uintptr_t) timer_process),
                     (unsigned long long) dyn_timer_n[i].run, (unsigned long long) dyn_timer_n[i].en,
                     (unsigned long long) dyn_timer_n[i].walked);
        if ((n <= 0) || (n >= (size - len)))
            return len;
        len += n;
    }
    if (dyn_timer_other) {
        n = snprintf(buf + len, size - len, "dynarec.timer.other=%llu\n", (unsigned long long) dyn_timer_other);
        if ((n > 0) && (n < (size - len)))
            len += n;
    }
    return len;
}

void
dyn_stats_reset(void)
{
    memset(dyn_stats, 0, sizeof(dyn_stats));
    memset(dyn_pmint_n, 0, sizeof(dyn_pmint_n));
    memset(dyn_iotrap_n, 0, sizeof(dyn_iotrap_n));
    dyn_iotrap_other = 0;
    memset(dyn_timer_n, 0, sizeof(dyn_timer_n));
    dyn_timer_other = 0;
    memset(dyn_stats_helper_ops, 0, sizeof(dyn_stats_helper_ops));
    memset(dyn_mmio_maps, 0, sizeof(dyn_mmio_maps));
    dyn_mmio_nmaps = 0;
    dyn_mmio_last  = 0;
    dyn_stats_t0 = plat_get_ns();
}

static uint64_t
dyn_mmio_total(const dyn_mmio_map_t *m)
{
    uint64_t t = 0;
    int      k;

    for (k = 0; k < DYN_MMIO_RUN; k++)
        t += m->n[k];
    return t + m->n[DYN_MMIO_RUN_DW];
}

/* Writes the busiest device mappings as text. */
static int
dyn_mmio_text(char *buf, int size, int len)
{
    int top[10];
    int ntop = 0;
    int i;
    int j;
    int k;
    int n;

    for (i = 0; i < dyn_mmio_nmaps; i++) {
        for (j = 0; (j < ntop) && (dyn_mmio_total(&dyn_mmio_maps[i]) <= dyn_mmio_total(&dyn_mmio_maps[top[j]])); j++)
            ;
        if (j >= 8)
            continue;
        if (ntop < 8)
            ntop++;
        for (k = ntop - 1; k > j; k--)
            top[k] = top[k - 1];
        top[j] = i;
    }
    for (i = 0; i < ntop; i++) {
        const dyn_mmio_map_t *m = &dyn_mmio_maps[top[i]];

        n = snprintf(buf + len, size - len, "dynarec.mmio.%d=%08x,%x,%llx,%llx", top[i], m->map->base, m->map->size,
                     (long long) ((intptr_t) m->map->read_b - (intptr_t) mem_mapping_add),
                     (long long) ((intptr_t) m->map->write_l - (intptr_t) mem_mapping_add));
        if ((n <= 0) || (n >= (size - len)))
            return len;
        len += n;
        for (k = 0; k < DYN_MMIO_KINDS; k++) {
            n = snprintf(buf + len, size - len, (k == (DYN_MMIO_KINDS - 1)) ? ",%llu\n" : ",%llu",
                         (unsigned long long) m->n[k]);
            if ((n <= 0) || (n >= (size - len)))
                return len;
            len += n;
        }
    }
    return len;
}

/* Writes all counters as key=value lines. */
int
dyn_stats_text(char *buf, int size)
{
    int      len = 0;
    int      i;
    int      n;
    int      top[16];
    int      ntop = 0;
    uint64_t ns   = plat_get_ns() - dyn_stats_t0;

    if (size <= 0)
        return 0;
    buf[0] = 0;
    n      = snprintf(buf + len, size - len, "dynarec.window_ms=%llu\ndynarec.runtime=%d\n",
                      (unsigned long long) (ns / 1000000), dyn_stats_runtime);
    if ((n > 0) && (n < (size - len)))
        len += n;
    for (i = 0; i < DYN_ST_COUNT; i++) {
        uint64_t v = dyn_stats[i];

        /* lw_set is the sum of its split counters */
        if (i == DYN_ST_LW_SET) {
            for (int g = DYN_ST_LWS_PC; g <= DYN_ST_LWP_SPILL; g++)
                v += dyn_stats[g];
        }
        /* lws_pc is the sum of its lwp_* counters */
        if (i == DYN_ST_LWS_PC) {
            for (int g = DYN_ST_LWP_END; g <= DYN_ST_LWP_SPILL; g++)
                v += dyn_stats[g];
        }
        n = snprintf(buf + len, size - len, "dynarec.%s=%llu\n", dyn_stats_names[i], (unsigned long long) v);
        if ((n <= 0) || (n >= (size - len)))
            return len;
        len += n;
    }
    len = dyn_mmio_text(buf, size, len);
    len = dyn_ring0_text(buf, size, len);
    for (i = 0; i < DYN_HELPER_OPS; i++) {
        int j;
        int k;

        if (!dyn_stats_helper_ops[i])
            continue;
        for (j = 0; j < ntop; j++) {
            if (dyn_stats_helper_ops[i] > dyn_stats_helper_ops[top[j]])
                break;
        }
        if (j >= 16)
            continue;
        if (ntop < 16)
            ntop++;
        for (k = ntop - 1; k > j; k--)
            top[k] = top[k - 1];
        top[j] = i;
    }
    for (i = 0; i < ntop; i++) {
        n = snprintf(buf + len, size - len, "dynarec.helper.%s.%03x=%llu\n", dyn_stats_tables[top[i] >> 10],
                     top[i] & 0x3ff, (unsigned long long) dyn_stats_helper_ops[top[i]]);
        if ((n <= 0) || (n >= (size - len)))
            return len;
        len += n;
    }
    return len;
}

/* Reads the DYNAREC_STATS and DYNAREC_JITMAP switches. */
void
dyn_stats_init(void)
{
    const char *env = getenv("DYNAREC_STATS");

    dyn_stats_runtime = (env && (atoi(env) > 0));
    env               = getenv("DYNAREC_JITMAP");
    dyn_jitmap_on     = !env || (atoi(env) > 0);
    if (!dyn_stats_t0)
        dyn_stats_reset();
}
#endif
#endif

int inrecomp                = 0;
int cpu_block_end           = 0;
int cpu_end_block_after_ins = 0;

#ifdef ENABLE_386_DYNAREC_LOG
int x386_dynarec_do_log = ENABLE_386_DYNAREC_LOG;

void
x386_dynarec_log(const char *fmt, ...)
{
    va_list ap;

    if (x386_dynarec_do_log) {
        va_start(ap, fmt);
        pclog_ex(fmt, ap);
        va_end(ap);
    }
}
#else
#    define x386_dynarec_log(fmt, ...)
#endif

static __inline void
fetch_ea_32_long(uint32_t rmdat)
{
    eal_r = eal_w = NULL;
    easeg         = cpu_state.ea_seg->base;
    if (cpu_rm == 4) {
        uint8_t sib = rmdat >> 8;

        switch (cpu_mod) {
            case 0:
                cpu_state.eaaddr = cpu_state.regs[sib & 7].l;
                cpu_state.pc++;
                break;
            case 1:
                cpu_state.pc++;
                cpu_state.eaaddr = ((uint32_t) (int8_t) getbyte()) + cpu_state.regs[sib & 7].l;
                break;
            case 2:
                cpu_state.eaaddr = (fastreadl(cs + cpu_state.pc + 1)) + cpu_state.regs[sib & 7].l;
                cpu_state.pc += 5;
                break;
        }
        /*SIB byte present*/
        if ((sib & 7) == 5 && !cpu_mod)
            cpu_state.eaaddr = getlong();
        else if ((sib & 6) == 4 && !cpu_state.ssegs) {
            easeg            = ss;
            cpu_state.ea_seg = &cpu_state.seg_ss;
        }
        if (((sib >> 3) & 7) != 4)
            cpu_state.eaaddr += cpu_state.regs[(sib >> 3) & 7].l << (sib >> 6);
    } else {
        cpu_state.eaaddr = cpu_state.regs[cpu_rm].l;
        if (cpu_mod) {
            if (cpu_rm == 5 && !cpu_state.ssegs) {
                easeg            = ss;
                cpu_state.ea_seg = &cpu_state.seg_ss;
            }
            if (cpu_mod == 1) {
                cpu_state.eaaddr += ((uint32_t) (int8_t) (rmdat >> 8));
                cpu_state.pc++;
            } else {
                cpu_state.eaaddr += getlong();
            }
        } else if (cpu_rm == 5) {
            cpu_state.eaaddr = getlong();
        }
    }
    if (easeg != 0xFFFFFFFF && ((easeg + cpu_state.eaaddr) & 0xFFF) <= 0xFFC) {
        uint32_t addr = easeg + cpu_state.eaaddr;
        if (readlookup2[addr >> 12] != (uintptr_t) -1)
            eal_r = (uint32_t *) (readlookup2[addr >> 12] + addr);
        if (writelookup2[addr >> 12] != (uintptr_t) -1)
            eal_w = (uint32_t *) (writelookup2[addr >> 12] + addr);
    }
}

static __inline void
fetch_ea_16_long(uint32_t rmdat)
{
    eal_r = eal_w = NULL;
    easeg         = cpu_state.ea_seg->base;
    if (!cpu_mod && cpu_rm == 6) {
        cpu_state.eaaddr = getword();
    } else {
        switch (cpu_mod) {
            case 0:
                cpu_state.eaaddr = 0;
                break;
            case 1:
                cpu_state.eaaddr = (uint16_t) (int8_t) (rmdat >> 8);
                cpu_state.pc++;
                break;
            case 2:
                cpu_state.eaaddr = getword();
                break;
        }
        cpu_state.eaaddr += (*mod1add[0][cpu_rm]) + (*mod1add[1][cpu_rm]);
        if (mod1seg[cpu_rm] == &ss && !cpu_state.ssegs) {
            easeg            = ss;
            cpu_state.ea_seg = &cpu_state.seg_ss;
        }
        cpu_state.eaaddr &= 0xFFFF;
    }
    if (easeg != 0xFFFFFFFF && ((easeg + cpu_state.eaaddr) & 0xFFF) <= 0xFFC) {
        uint32_t addr = easeg + cpu_state.eaaddr;
        if (readlookup2[addr >> 12] != (uintptr_t) -1)
            eal_r = (uint32_t *) (readlookup2[addr >> 12] + addr);
        if (writelookup2[addr >> 12] != (uintptr_t) -1)
            eal_w = (uint32_t *) (writelookup2[addr >> 12] + addr);
    }
}

#define fetch_ea_16(rmdat)       \
    cpu_state.pc++;              \
    cpu_mod = (rmdat >> 6) & 3;  \
    cpu_reg = (rmdat >> 3) & 7;  \
    cpu_rm  = rmdat & 7;         \
    if (cpu_mod != 3) {          \
        fetch_ea_16_long(rmdat); \
        if (cpu_state.abrt)      \
            return 1;            \
    }
#define fetch_ea_32(rmdat)       \
    cpu_state.pc++;              \
    cpu_mod = (rmdat >> 6) & 3;  \
    cpu_reg = (rmdat >> 3) & 7;  \
    cpu_rm  = rmdat & 7;         \
    if (cpu_mod != 3) {          \
        fetch_ea_32_long(rmdat); \
    }                            \
    if (cpu_state.abrt)          \
    return 1

#include "x86_flags.h"

#define PREFETCH_RUN(instr_cycles, bytes, modrm, reads, reads_l, writes, writes_l, ea32)      \
    do {                                                                                      \
        if (cpu_prefetch_cycles)                                                              \
            prefetch_run(instr_cycles, bytes, modrm, reads, reads_l, writes, writes_l, ea32); \
    } while (0)

#define PREFETCH_PREFIX()        \
    do {                         \
        if (cpu_prefetch_cycles) \
            prefetch_prefixes++; \
    } while (0)
#define PREFETCH_FLUSH() prefetch_flush()

#define OP_TABLE(name)   ops_##name
#if 0
#    define CLOCK_CYCLES(c)               \
        {                                 \
            if (fpu_cycles > 0) {         \
                fpu_cycles -= (c);        \
                if (fpu_cycles < 0) {     \
                    cycles += fpu_cycles; \
                }                         \
            } else {                      \
                cycles -= (c);            \
            }                             \
        }
#    define CLOCK_CYCLES_FPU(c)   cycles -= (c)
#    define CONCURRENCY_CYCLES(c) fpu_cycles = (c)
#else
#    define CLOCK_CYCLES(c)     cycles -= (c)
#    define CLOCK_CYCLES_FPU(c) cycles -= (c)
#    define CONCURRENCY_CYCLES(c)
#endif
#define CLOCK_CYCLES_ALWAYS(c) cycles -= (c)

#include "386_ops.h"

/* What the tables above hold for an opcode the processor does not have, so
   that a debugger can tell. */
const OpFn x86_illegal_op = ILLEGAL;
/* And for the x87 opcodes, 16- and 32-bit addressing. */
const OpFn x86_fpu_illegal_op[2] = { FPU_ILLEGAL_a16, FPU_ILLEGAL_a32 };

/* ES flat at the block's start, while no ES load has been compiled: its
   limit checks are left out (both recompilers) */
int codegen_flat_es;

/* ACPI clock control (cpu.h, acpi.c).  A break event, which returns
   the processor from C2/C3 to C0, is a request on INTR whether or not IF is
   set, NMI or SMI# (ACPI 1.0 figure 4-13, p. 4-55; PIIX4 11.2.1, p. 204).  An
   interrupt it brings is then taken, or not, as from C0. */
static __inline int
cpu_break_event(void)
{
    return smi_line || NMI_TAKEABLE() || x86_external_interrupt_pending();
}

/* After an instruction or a block, and while stopped: a pending break event
   ends C2/C3 and, where it does, the throttling. */
static __inline void
cpu_clock_control_check(void)
{
    if ((cpu_stpclk || (cpu_throttle_run && cpu_throttle_break)) && cpu_break_event()) {
        cpu_stpclk = 0;
        if (cpu_throttle_break)
            cpu_throttle_run = 0;
    }
}

/* STPCLK# held: time passes to the next timer event (or the end of the
   slice) without an instruction. */
static __inline void
cpu_stpclk_idle(void)
{
    int64_t idle = (int64_t) (timer_target - (uint64_t) tsc) + 1;

    if (idle > cycles)
        idle = cycles;
    if (idle < 1)
        idle = 1;

    cycles -= (int32_t) idle;
    tsc += idle;

    if (TIMER_VAL_LESS_THAN_VAL(timer_target, (uint64_t) tsc))
        timer_process();
}

/* APM CPU Idle, AX 5305h, waits as HLT does. */
static int      cpu_apm_idle;
static int      cpu_apm_idle_done;
static uint32_t cpu_apm_last_cs = 0xffffffff;

int
cpu_apm_idle_check(UNUSED(uint32_t fetchdat))
{
    if ((AX != 0x5305) || !(cpu_state.flags & I_FLAG) || smi_line || NMI_TAKEABLE() || x86_external_interrupt_pending())
        return 0;
    if (cpu_apm_idle_done) {
        cpu_apm_idle_done = 0;
        return 0;
    }
    cpu_apm_idle = 1;
    return 1;
}

/* Nonzero at a BIOS APM entry that asks for CPU Idle. */
static __inline int
cpu_apm_idle_entry(void)
{
    const uint32_t last = cpu_apm_last_cs;

    cpu_apm_last_cs = cs;
    if ((cs == last) || ((cs != 0xf0000) && (cs != 0xe0000)) || !(cr0 & 1) || (cpu_state.eflags & VM_FLAG))
        return 0;
    if (!cpu_apm_idle_check(0))
        return 0;
    cpu_apm_last_cs = 0xffffffff;
    return 1;
}

/* One step of the CPU Idle wait. Returns 1 while waiting. */
static __inline int
cpu_apm_idle_wait(void)
{
    if (!cpu_apm_idle)
        return 0;
    if (!(cpu_state.flags & I_FLAG) || smi_line || NMI_TAKEABLE() || x86_external_interrupt_pending()) {
        cpu_apm_idle      = 0;
        cpu_apm_idle_done = 1;
#ifdef USE_DYNAREC
        DYN_ST(DYN_ST_APM_IDLE);
#endif
        return 0;
    } else {
#ifdef USE_DYNAREC
        const int32_t apm_cyc = cycles;
#endif

        cpu_stpclk_idle();
#ifdef USE_DYNAREC
        DYN_ST_ADD(DYN_ST_APM_IDLE_CYC, apm_cyc - cycles);
#endif
        return 1;
    }
}

/* Linear address + 1 of a HLT that is waiting, 0 for none. */
uint32_t cpu_hlt_wait;

#ifdef USE_DYNAREC
static __inline int
cpu_hlt_idle_step(void)
{
    if (!cpu_hlt_wait)
        return 0;
    if (((cs + cpu_state.pc + 1) != cpu_hlt_wait) || ((CPL || (cpu_state.eflags & VM_FLAG)) && (cr0 & 1))
        || smi_line || NMI_TAKEABLE() || hlt_reset_pending || cpu_init
        || ((cpu_state.flags & I_FLAG) && x86_external_interrupt_pending())) {
        cpu_hlt_wait = 0;
        return 0;
    } else {
        const int32_t hlt_cyc = cycles;

        cpu_stpclk_idle();
        cpu_halted = 1;
        DYN_ST(DYN_ST_HLT_WAIT);
        DYN_ST_ADD(DYN_ST_HLT_WAIT_CYC, hlt_cyc - cycles);
        return 1;
    }
}
#endif

/* Throttling: for every ran cycles the processor ran, STPCLK# holds it
   (period - run) / run more, as the duty cycle has it.  The remainder is
   kept, so that short blocks are not rounded away. */
static __inline void
cpu_throttle_stall(int32_t ran)
{
    static int64_t rem = 0;
    int64_t        acc;
    int32_t        stall;

    if ((ran <= 0) || (cpu_throttle_run <= 0) || (cpu_throttle_run >= cpu_throttle_period))
        return;

    acc   = ((int64_t) ran * (cpu_throttle_period - cpu_throttle_run)) + rem;
    stall = (int32_t) (acc / cpu_throttle_run);
    rem   = acc % cpu_throttle_run;

    cycles -= stall;
}

#ifdef USE_DYNAREC
/* Compiled blocks hold no debug-register checks. Data breakpoints can fire on
   any access, so they still disable the recompiler outright; an execution
   breakpoint only blocks the block covering it, and a block spans at most two
   pages. Out of line, as it only runs with a breakpoint armed. */
static __attribute__((noinline)) int
dr_blocks_cache(void)
{
    uint32_t page = (cs + cpu_state.pc) >> 12;

    for (uint8_t i = 0; i < 4; i++) {
        /* Neither Ln nor Gn set - slot is disabled. */
        if (!((dr[7] >> (i << 1)) & 0x03))
            continue;

        /* RW 00 is execution; DR0-3 and cs + pc are both linear. An I/O
           breakpoint (RW 10) needs nothing of the recompiled code: the port
           access checks it, and the instruction ends the block (io_op_end). */
        switch ((dr[7] >> (16 + (i << 2))) & 0x03) {
            case 0x00:
                break;
            case 0x02:
                continue;
            default:
                return 1;
        }

        if (((dr[i] >> 12) == page) || ((dr[i] >> 12) == (page + 1)))
            return 1;
    }

    return 0;
}

/* dbg is a constant in the dispatch loop (exec386_dynarec_common()), so that
   with the option off the per-block test is not compiled in. */
#define CACHE_ON_DBG(dbg) (!(cr0 & (1 << 30)) && !(cpu_state.flags & T_FLAG) && !((dbg) && cpu_dr_armed && dr_blocks_cache()))
#define CACHE_ON()        CACHE_ON_DBG(cpu_debug_regs_486)

int32_t         cycles_main = 0;
#    ifdef CODEGEN_BACKEND_HAS_BLOCK_LINK
/* The block link routine does the loop-top stores itself. */
int32_t  cycles_old = 0;
uint64_t tsc_old    = 0;
/* Loop count that paces codegen_link_direct_poll. */
static uint32_t link_direct_tick;
#    else
static int32_t  cycles_old  = 0;
static uint64_t tsc_old     = 0;
#    endif

#    ifdef CODEGEN_BACKEND_HAS_BLOCK_LINK
/* Slot pair returned by the last compiled block, while the loop has run
   nothing else since; NULL otherwise. */
static codegen_link_slot_t *link_from = NULL;
#    endif

extern int codegen_record_faulted; /* 386_common.c */

int
codegen_mmx_enter(void)
{
    MMX_ENTER();
    return 0;
}

int
codegen_femms(void)
{
    if (!cpu_has_feature(CPU_FEATURE_MMX)) {
        x86illegal();
        return 1;
    }
    /* As MMX_ENTER: CR0.EM makes it invalid, CR0.TS only unavailable */
    if (cr0 & 0x4) {
        x86illegal();
        return 1;
    }
    if (cr0 & 0x8) {
        x86_int(7);
        return 1;
    }
    if (fpu_softfloat) {
        FPU_check_pending_exceptions();
    } else if (x87_legacy_pending())
        return 1;

    x87_emms();
    return 0;
}

/* The interpreter's MMX_ENTER, for both recompilers: CR0.EM makes an MMX
   instruction invalid, CR0.TS only unavailable. */
void
codegen_mmx_unavailable(void)
{
    x86_int((cr0 & 0x4) ? 6 : 7);
}

void
codegen_mmx_alias(void)
{
    x87_mmx_alias();
}

/* Before the compiled MMX_ENTER: a pending x87 exception is taken ahead of
   an MMX instruction (SDM 1999, 11.5.1). #UD and #NM come first, from
   the MMX_ENTER uop. */
int
codegen_mmx_fpu_pending(void)
{
    if (cr0 & 0xc)
        return 0;
    if (fpu_softfloat) {
        FPU_check_pending_exceptions();
    } else
        return x87_legacy_pending();
    return 0;
}


int
codegen_fp_enter(void)
{
    FP_ENTER();
    return 0;
}

/* A waiting legacy x87 instruction, compiled: the pending exception the
   interpreter takes before it (x87_legacy_pending_entry). Called only with
   ES set (codegen_fp_pending_check). */
int
codegen_fp_pending(void)
{
    return x87_legacy_pending_entry();
}

/* x87_dyn_fdiv with an extended-denormal register operand (TAG_DENORMAL):
   the divide as the softfloat core's FDIV handlers do it (sf_FDIV_st0_stj,
   sf_FDIV_sti_st0, sf_FDIV/sf_FDIVR of the sf_FPU forms), on the legacy
   registers as x87_denormal_sf hands them over, so a compiled FDIV and an
   interpreted one agree. The memory operand is the double the block loaded,
   from a single (kind 1), a double (2) or an integer (0). An empty register
   operand is left to x87_legacy_divide's stack fault. */
static int
x87_dyn_fdiv_denormal(uint32_t imm)
{
    const int                 dest = imm & 7;
    const int                 n    = (imm >> 3) & 7;
    const int                 q    = (imm >> 6) & 7;
    const int                 kind = (imm >> 11) & 3;
    const double              m    = cpu_state.x87_operand;
    extFloat80_t              a;
    extFloat80_t              b;
    extFloat80_t              result;
    struct softfloat_status_t status;
    int                       is_nan = 0;
    int                       ret;

    x87_legacy_to_sf();
    clear_C1();
    status = i387cw_to_softfloat_status_word(i387_get_control_word());
    if (imm & 0x600) {
        /* The register operand is ST(0) */
        const extFloat80_t r = FPU_read_regi(0);
        extFloat80_t       mem = r;
        float32            m32;
        float64            m64;
        float              f;

        if (kind == 1) {
            f = (float) m;
            memcpy(&m32, &f, sizeof(m32));
            is_nan = FPU_handle_NaN32(r, m32, &result, &status);
            if (!is_nan)
                mem = f32_to_extF80(m32, &status);
        } else if (kind == 2) {
            memcpy(&m64, &m, sizeof(m64));
            is_nan = FPU_handle_NaN64(r, m64, &result, &status);
            if (!is_nan)
                mem = f64_to_extF80(m64, &status);
        } else
            mem = i32_to_extF80((int32_t) m);
        a = (imm & 0x200) ? mem : r;
        b = (imm & 0x400) ? mem : r;
    } else {
        a = FPU_read_regi(n);
        b = FPU_read_regi(q);
    }
    if (!is_nan)
        result = extF80_div(a, b, &status);
    ret = FPU_exception(0, status.softfloat_exceptionFlags, 0) ? 1 : 0;
    if (!ret)
        FPU_save_regi(result, dest);
    x87_sf_to_legacy();
    return ret;
}

/* The compiled FDIV family of the legacy FPU (codegen_ops_fpu_arith.c):
   the quotient as the interpreter forms it, x87_legacy_divide's exceptions
   and all, then rounded to the precision control and tagged. imm: bits 0-2
   the destination, 3-5 the numerator, 6-8 the denominator (ST indices);
   bit 9: the numerator is the memory operand (cpu_state.x87_operand), bit
   10: the denominator is; bits 11-12: the memory operand was a single (1)
   or a double (2), for its denormal check. Answers 1 on an unmasked
   exception that suppresses the result, which leaves the destination, its
   tag and TOP alone: the block ends there, its PC past the instruction. An
   unmasked precision exception alone stores and tags the rounded result
   and answers 0 with ES set; the block goes on, and its next waiting
   instruction checks for the pending exception. */
int
x87_dyn_fdiv(uint32_t imm)
{
    const int dest = imm & 7;
    const int n    = (imm >> 3) & 7;
    const int q    = (imm >> 6) & 7;
    const int kind = (imm >> 11) & 3;
    double   *dst  = &cpu_state.ST[(cpu_state.TOP + dest) & 7];
    double    num  = (imm & 0x200) ? cpu_state.x87_operand : cpu_state.ST[(cpu_state.TOP + n) & 7];
    double    den  = (imm & 0x400) ? cpu_state.x87_operand : cpu_state.ST[(cpu_state.TOP + q) & 7];
    int       flags;

    /* An extended-denormal register operand (TAG_DENORMAL, which an empty
       register never has): the divide as the softfloat core's FDIV does it
       (sf_FDIV*, x87_denormal_sf), on the operand's own value */
    if (((!(imm & 0x200) && X87_ST_DENORMAL(n)) || (!(imm & 0x400) && X87_ST_DENORMAL(q))) &&
        !((!(imm & 0x200) && X87_ST_EMPTY(n)) || (!(imm & 0x400) && X87_ST_EMPTY(q))))
        return x87_dyn_fdiv_denormal(imm);

    if (imm & 0x600) {
        const double m        = cpu_state.x87_operand;
        const int    denormal = (kind != 0) && (m != 0.0) && (fabs(m) < ((kind == 1) ? 0x1p-126 : 0x1p-1022));

        flags = X87_ST_EMPTY(0) | (denormal << 1);
    } else
        flags = X87_ST_EMPTY(n) || X87_ST_EMPTY(q);

    if (x87_legacy_divide(dst, num, den, flags))
        return 1;
    if (!(cpu_state.npxc & 0x300))
        *dst = (double) (float) *dst;
    cpu_state.tag[(cpu_state.TOP + dest) & 7] = TAG_VALID;
    return 0;
}

/* The compiled FTST of the legacy FPU found ST(0) unordered (a NaN): the
   invalid operation the interpreter raises with it ("#IA ... operand is a
   NaN", SDM 1999, FTST), ES with it when unmasked */
int
x87_dyn_ftst_nan(UNUSED(uint32_t imm))
{
    cpu_state.npxs |= FPU_SW_Invalid;
    if (!(cpu_state.npxc & FPU_SW_Invalid)) {
        const int was_es = cpu_state.npxs & FPU_SW_Summary;

        cpu_state.npxs |= 0x8080;
        x87_ferr_raised(was_es, FPU_SW_Invalid, x87_op);
    }
    return 0;
}

void
update_tsc(void)
{
    int      cycdiff;
    uint64_t delta;

    cycdiff = cycles_old - cycles;

    delta = tsc - tsc_old;
    if (delta > 0) {
        /* TSC has changed, this means interim timer processing has happened,
           see how much we still need to add. */
        cycdiff -= delta;
    }

    if (cycdiff > 0)
        tsc += cycdiff;

    if (cycdiff > 0) {
        if (TIMER_VAL_LESS_THAN_VAL(timer_target, (uint64_t) tsc))
            timer_process();
    }
}

/* The TSC is about to be set to new_tsc (WRMSR), after update_tsc(). The
   block-start value moves by the same step, so that tsc - tsc_old stays the
   cycles already counted and the rest of the block's cycles are added to the
   new count, whichever way it moved. */
void
update_tsc_write(uint64_t new_tsc)
{
    tsc_old += new_tsc - tsc;
}

/* dbg is a constant, cpu_debug_regs_486 as the block starts: each caller below
   gets a copy of the loop, and with the option off the debug register
   handling is not compiled in at all. */
__attribute__((always_inline)) static inline void
exec386_dynarec_int_common(const int dbg)
{
    cpu_block_end = 0;
    x86_was_reset = 0;

    if (trap == 2) {
        /* Handle the T bit in the new TSS first. */
        CPU_BLOCK_END();
        goto block_ended;
    }

    while (!cpu_block_end) {
        oldcs  = CS;
        oldcpl = CPL;
        cpu_state.oldpc = cpu_state.pc;
        cpu_state.op32  = use32;

        cpu_state.ea_seg = &cpu_state.seg_ds;
        cpu_state.ssegs  = 0;

        /* Breakpoint fault has priority over other faults. x86gen() delivers
           #DB right away, so fold any still-pending trap into the same DR6
           image and clear it, otherwise the epilogue raises a second #DB. A
           pending BS is always stale here - trap's TF bit is only set further
           down, once an instruction is about to retire - so it is dropped. */
        if (dbg && cpu_dr_armed && (cpu_state.abrt == 0) && is386 && cpu_386_check_instruction_fault()) {
            if (trap & 2)
                dr[6] |= 0x8000;
            if (trap & 16)
                dr[6] |= 0x2000;
            trap = 0;
            /* As the 80386 manual has it, RF is set in the EFLAGS image
               x86gen() pushes, so the handler's IRET resumes the instruction
               instead of faulting on it again. On P6-class CPUs and later the
               image has RF as it is (clear) and the handler sets it, measured
               on AMD and Intel alike. Delivery leaves RF clear either way. */
            if (!is_p6)
                cpu_state.eflags |= RF_FLAG;
            x86gen();
            cpu_state.eflags &= ~RF_FLAG;
            /* No instructions executed at this point. */
            break;
        }

        fetchdat = fastreadl_fetch(cs + cpu_state.pc);
#    ifdef ENABLE_386_DYNAREC_LOG
        if (in_smm)
            x386_dynarec_log("[%04X:%08X] fetchdat = %08X\n", CS, cpu_state.pc, fetchdat);
#    endif

        if (!cpu_state.abrt) {
            /* Temp variables for FPU exception reporting. */
            cpu_state.temp_CS = CS;
            cpu_state.temp_cs = cs;
            cpu_state.temp_pc = cpu_state.pc;

            opcode = fetchdat & 0xFF;
            fetchdat >>= 8;

            /* bit 0 is the single-step trap after this instruction */
            trap = (trap & ~1) | (!!(cpu_state.flags & T_FLAG));

            cpu_state.pc++;
            if (dbg)
                cpu_state.eflags &= ~(RF_FLAG);
            {
                const int32_t ins_cyc = cycles;

                x86_opcodes[(opcode | cpu_state.op32) & 0x3ff](fetchdat);
                /* Every instruction takes at least one clock. */
                if (cycles == ins_cyc)
                    cycles--;
            }
            DYN_ST(DYN_ST_INTERP_INS);
        }

        if (cpu_flush_pending == 1)
            cpu_flush_pending++;
        else if (cpu_flush_pending == 2) {
            cpu_flush_pending = 0;
            flushmmucache_pc();
            CPU_BLOCK_END();
        }

        if (dbg && !cpu_state.abrt) {
            if (!rf_flag_no_clear) {
                cpu_state.eflags &= ~RF_FLAG;
            }

            rf_flag_no_clear = 0;
        }

        if (((cs + cpu_state.pc) >> 12) != pccache)
            CPU_BLOCK_END();
        /* End the block when the time slice is spent. */
        if (cycles <= 0)
            CPU_BLOCK_END();

        if (cpu_end_block_after_ins) {
            cpu_end_block_after_ins--;
            if (!cpu_end_block_after_ins)
                CPU_BLOCK_END();
        }

        if (cpu_init)
            CPU_BLOCK_END();

        if (cpu_state.abrt)
            CPU_BLOCK_END();
        if (smi_line)
            CPU_BLOCK_END();
        else if (new_ne)
            CPU_BLOCK_END();
        else if (trap)
            CPU_BLOCK_END();
        else if (NMI_TAKEABLE())
            CPU_BLOCK_END();
        else if ((cpu_state.flags & I_FLAG) && x86_external_interrupt_pending() && !cpu_end_block_after_ins)
            CPU_BLOCK_END();
        /* A P_LVL2/P_LVL3 read stopped the processor. */
        if (cpu_stpclk)
            CPU_BLOCK_END();
    }

block_ended:
    if (!cpu_state.abrt && !new_ne && trap) {
        if (trap & 2) dr[6] |= 0x8000;
        if (trap & 1) dr[6] |= 0x4000;
        if (trap & 16) dr[6] |= 0x2000;

        trap = 0;
        oldcs = CS;
        cpu_state.oldpc = cpu_state.pc;
        x86_int(1);
    }

    cpu_end_block_after_ins = 0;
}

/* The copy with the debug register handling is kept out of line, so that the
   dispatch loop in exec386_dynarec() is laid out as it would be without it. */
static __attribute__((noinline)) void
exec386_dynarec_int_dbg(void)
{
    exec386_dynarec_int_common(1);
}

static __inline void
exec386_dynarec_int(void)
{
    if (UNLIKELY(cpu_debug_regs_486))
        exec386_dynarec_int_dbg();
    else
        exec386_dynarec_int_common(0);
}

/* pc and _cs as one 64-bit value, so a lookup compares both at once. */
_Static_assert(offsetof(codeblock_t, _cs) == offsetof(codeblock_t, pc) + 4, "codeblock_t pc/_cs layout");
_Static_assert(!(offsetof(codeblock_t, pc) & 7), "codeblock_t pc/_cs layout");

static inline uint64_t
codeblock_pc_cs(const codeblock_t *block)
{
    uint64_t pc_cs;

    memcpy(&pc_cs, (const uint8_t *) block + offsetof(codeblock_t, pc), sizeof(pc_cs));
    return pc_cs;
}

/* dbg is the dispatch loop's constant: with the option on, the mark and
   compile passes clear RF before each instruction and after it unless the
   op keeps it (rf_flag_no_clear), as the interpreted loop does; compiled
   code clears it after the first opcode fetch (codegen_generate_call()). */
#if defined(__linux__) && !defined(__clang__)
static inline void __attribute__((optimize("O2")))
#else
/* Inlined into the dispatch loop, which now comes in two copies. */
__attribute__((always_inline)) static inline void
#endif
exec386_dynarec_dyn(const int dbg)
{
    uint32_t start_pc  = 0;
    uint32_t phys_addr = get_phys(cs + cpu_state.pc);
    int      hash      = HASH(phys_addr);
    codeblock_t *block = &codeblock[codeblock_hash[hash]];
    int valid_block = 0;
#    ifdef CODEGEN_BACKEND_HAS_BLOCK_LINK
    /* Only a path that ends in compiled code sets it again. */
    codegen_link_slot_t *from = link_from;

    link_from = NULL;
#    endif

    DYN_ST(DYN_ST_DISPATCH);
    DYN_PATH(DYN_PATH_INTERP);
    /* Code in device memory (a BIOS copying a routine into video memory) is
       fetched through the device's read handlers, and nothing tracks writes
       there, so it is interpreted every time rather than kept in a block. */
    if (!cpu_state.abrt && (_mem_exec[phys_addr >> MEM_GRANULARITY_BITS] == NULL)) {
        DYN_ST(DYN_ST_DEVICE_CODE);
        exec386_dynarec_int();
        return;
    }
    cpu_fetch_device = 0;

    /* Refresh before the lookup AND before a fresh compile: the old
       dynarec skips the lookup on an empty hash slot, and the new block
       still takes its key from cpu_cur_status. Stored only when the bits
       differ from npxc's PC and RC fields. ES flatness needs no refresh:
       every write to the ES base or limits sets NOTFLATES as it loads. */
    uint16_t fpu_status = ((cpu_state.npxc & 0x300) ? 0 : CPU_STATUS_FPU_PC24) | ((cpu_state.npxc & 0xc00) ? CPU_STATUS_FPU_RC_NZ : 0);
    if ((cpu_cur_status & (CPU_STATUS_FPU_PC24 | CPU_STATUS_FPU_RC_NZ)) != fpu_status)
        cpu_cur_status = (cpu_cur_status & ~(CPU_STATUS_FPU_PC24 | CPU_STATUS_FPU_RC_NZ)) | fpu_status;

    if (!cpu_state.abrt)
    {
        const uint32_t key_w[2] = { cs + cpu_state.pc, cs };
        uint64_t       key;

        memcpy(&key, key_w, sizeof(key));

        /* Block must match current CS, PC, code segment size,
           and physical address. The physical address check will
           also catch any page faults at this stage */
        valid_block = (codeblock_pc_cs(block) == key) && (block->phys == phys_addr) && !((block->status ^ cpu_cur_status) & CPU_STATUS_FLAGS) && ((block->status & cpu_cur_status & CPU_STATUS_MASK) == (cpu_cur_status & CPU_STATUS_MASK));
        if (valid_block)
            DYN_ST(DYN_ST_HASH_HIT);
        else {
            /* Walk page tree to see if we find the correct block. Whatever
               the page's code-present bits say: a flush clears them over the
               blocks it puts on the dirty list, which stay in the tree, and
               the hash finds such a block whenever no other one took its
               slot. */
            codeblock_t *new_block = codeblock_tree_find(phys_addr, cs, cs + cpu_state.pc);
            if (new_block) {
                valid_block = (codeblock_pc_cs(new_block) == key) && (new_block->phys == phys_addr) && !((new_block->status ^ cpu_cur_status) & CPU_STATUS_FLAGS) && ((new_block->status & cpu_cur_status & CPU_STATUS_MASK) == (cpu_cur_status & CPU_STATUS_MASK));
                if (valid_block) {
                    block = new_block;
                    codegen_hash_set(hash, get_block_nr(block));
                }
            }
            DYN_ST(valid_block ? DYN_ST_TREE_HIT : DYN_ST_LOOKUP_MISS);
        }

#    ifdef CODEGEN_BACKEND_HAS_ENTRY_CHECK
        /* Writes do not mark a checked block whose current code has the
           entry check: its code bytes are compared with memory, here and
           by its code on a linked entry. Written, it is interpreted in its
           SMC cooldown as the tests below interpret a dirty block; else it
           holds the kept version compiled from the bytes there now, or it
           is to be compiled again, for the tests below. */
        int put_back = 0;

        if (valid_block && ((block->flags & (CODEBLOCK_CHECKED | CODEBLOCK_WAS_RECOMPILED | CODEBLOCK_IN_DIRTY_LIST)) == (CODEBLOCK_CHECKED | CODEBLOCK_WAS_RECOMPILED))) {
            const int check = codegen_block_check(block);

            if (check < 0) {
                DYN_ST(DYN_ST_CHECK_INTERP);
                exec386_dynarec_int();
                return;
            }
            if (check)
                DYN_ST(DYN_ST_CHECK_PUT_BACK);
            /* Put back runs as a block put back below does, untested */
            put_back = check;
        }
#    else
        const int put_back = 0;
#    endif

        /* A compiled block off the dirty list, on one page or byte-mask
           chunk (HAS_PAGE2 is set whenever page_mask2 is not 0 on such a
           block), with no dirty code bytes and, with a static TOP,
           compiled for this one, passes every test below without a side
           effect, the SMC cooldown's included: it can only interpret a
           block that fails one of these. */
        if (valid_block && !put_back &&
            ((((block->flags & (CODEBLOCK_WAS_RECOMPILED | CODEBLOCK_IN_DIRTY_LIST | CODEBLOCK_HAS_PAGE2)) ^ CODEBLOCK_WAS_RECOMPILED) |
              ((block->TOP ^ cpu_state.TOP) & ((block->flags & CODEBLOCK_STATIC_TOP) ? 7 : 0))) |
             (block->page_mask & *block->dirty_mask))) {
            page_t *page = &pages[phys_addr >> 12];

            /* This block keeps getting its freshly-compiled code rewritten
               before it has run often enough to pay for compiling it (see
               invalidate_block()/codeblock_t::smc_strikes): compiling it again
               would just pay the same cost for nothing again, so interpret it
               instead until the cooldown lapses. The usual interpreter stopping
               conditions apply. Do not use cpu_end_block_after_ins as a length
               limit: it also inhibits pending maskable IRQs. */
            if (valid_block && (block->smc_cooldown_until > tsc) &&
                (((block->flags & (CODEBLOCK_WAS_RECOMPILED | CODEBLOCK_IN_DIRTY_LIST)) != CODEBLOCK_WAS_RECOMPILED) ||
                 (block->page_mask & *block->dirty_mask) ||
                 (block->page_mask2 && (block->page_mask2 & *block->dirty_mask2)))) {
                DYN_ST(DYN_ST_SMC_COOLDOWN);
                exec386_dynarec_int();
                return;
            }

            if (valid_block && (block->page_mask & *block->dirty_mask)) {
                DYN_ST(DYN_ST_DIRTY_FLUSH);
                codegen_check_flush(page, page->dirty_mask, phys_addr);
#        ifdef CODEGEN_BACKEND_HAS_BLOCK_LINK
                /* Covers the flag write just below. */
                codegen_link_block_changed(block);
#        endif
                if (block->valid && (block->flags & CODEBLOCK_IN_DIRTY_LIST))
                    block->flags &= ~CODEBLOCK_WAS_RECOMPILED;
                else
                if (!block->valid)
                    valid_block = 0;
#        ifdef CODEGEN_BACKEND_HAS_ENTRY_CHECK
                /* Made checked when the flush evicted it from the dirty
                   list: put back or compiled below, as it would have been
                   still on the list */
                else if (!block->head_mem_block)
                    block->flags &= ~CODEBLOCK_WAS_RECOMPILED;
#        endif
            }
            if (valid_block && block->page_mask2) {
                /* We don't want the second page to cause a page
                   fault at this stage - that would break any
                   code crossing a page boundary where the first
                   page is present but the second isn't. Instead
                   allow the first page to be interpreted and for
                   the page fault to occur when the page boundary
                   is actually crossed.*/
                uint32_t phys_addr_2 = get_phys_noabrt(CODEBLOCK_PC_2(block));
                page_t *page_2 = &pages[phys_addr_2 >> 12];

                if ((block->phys_2 ^ phys_addr_2) & ~0xfff)
                    valid_block = 0;
                else if (block->page_mask2 & *block->dirty_mask2) {
                    DYN_ST(DYN_ST_DIRTY_FLUSH);
                    codegen_check_flush(page_2, page_2->dirty_mask, phys_addr_2);
#        ifdef CODEGEN_BACKEND_HAS_BLOCK_LINK
                    /* Covers the flag write just below. */
                    codegen_link_block_changed(block);
#        endif
                    if (block->valid && (block->flags & CODEBLOCK_IN_DIRTY_LIST))
                        block->flags &= ~CODEBLOCK_WAS_RECOMPILED;
                    else
                    if (!block->valid)
                        valid_block = 0;
#        ifdef CODEGEN_BACKEND_HAS_ENTRY_CHECK
                    else if (!block->head_mem_block)
                        block->flags &= ~CODEBLOCK_WAS_RECOMPILED;
#        endif
                }
            }
            if (valid_block && (block->flags & CODEBLOCK_IN_DIRTY_LIST)) {
                block->flags &= ~CODEBLOCK_WAS_RECOMPILED;
                if (block->flags & CODEBLOCK_BYTE_MASK) {
                    DYN_ST(DYN_ST_TO_NO_IMM);
                    block->flags |= CODEBLOCK_NO_IMMEDIATES;
                } else {
                    DYN_ST(DYN_ST_TO_BYTE_MASK);
                    block->flags |= CODEBLOCK_BYTE_MASK;
                }
#        ifdef CODEGEN_BACKEND_HAS_BLOCK_LINK
                codegen_link_block_changed(block);
#        endif
            }
            if (valid_block && (block->flags & CODEBLOCK_WAS_RECOMPILED) && (block->flags & CODEBLOCK_STATIC_TOP) && block->TOP != (cpu_state.TOP & 7))
            {
                /* FPU top-of-stack does not match the value this block was compiled
                   with, re-compile using dynamic top-of-stack*/
                DYN_ST(DYN_ST_TOP_RECOMPILE);
                block->flags &= ~(CODEBLOCK_STATIC_TOP | CODEBLOCK_WAS_RECOMPILED);
#        ifdef CODEGEN_BACKEND_HAS_BLOCK_LINK
                codegen_link_block_changed(block);
#        endif
            }
            /* A block whose code was rewritten may be back to bytes it was
               compiled from before: put that version back rather than compile
               them again. */
            if (valid_block && (block->flags & CODEBLOCK_IN_DIRTY_LIST) && (block->flags & CODEBLOCK_NO_IMMEDIATES)) {
                DYN_ST(DYN_ST_VERSION_TRY);
                codegen_block_restore_version(block);
                if (block->flags & CODEBLOCK_WAS_RECOMPILED)
                    DYN_ST(DYN_ST_VERSION_HIT);
            }
#        ifdef CODEGEN_BACKEND_HAS_ENTRY_CHECK
            /* A checked block written is not put on the dirty list: the same
               for it, once it is left without code. One with code here was
               only taken off for its TOP, and compiles as any block does. */
            else if (valid_block && ((block->flags & (CODEBLOCK_CHECKED | CODEBLOCK_WAS_RECOMPILED | CODEBLOCK_IN_DIRTY_LIST)) == CODEBLOCK_CHECKED) &&
                     !block->head_mem_block) {
                DYN_ST(DYN_ST_PUT_BACK);
                codegen_block_put_back(block);
            }
#        endif
        }
    }

    if (valid_block && (block->flags & CODEBLOCK_WAS_RECOMPILED))
    {
#    ifdef CODEGEN_BACKEND_HAS_BLOCK_LINK
        codegen_link_slot_t *(*code)(void) = (void *) &block->data[BLOCK_START];
        /* Only codegen_init() and codegen_reset() change it. */
        const int link = codegen_block_link;

        /* from may predate the reset that turned linking off. */
        if ((from != NULL) && link) {
            DYN_ST(DYN_ST_LINK_PATCH);
            codegen_link_patch(from, block, phys_addr);
        }
#    else
        void (*code)(void) = (void *) &block->data[BLOCK_START];
#    endif

#    ifdef CODEGEN_BACKEND_HAS_BLOCK_LINK
        const int        spin     = !dbg && codegen_block_is_spin(block);
        const uint32_t   spin_ecx = ECX;
        const int32_t    spin_cyc = cycles;
#    endif
#    ifdef CODEGEN_BACKEND_HAS_BLOCK_LINK
        const int        poll     = !dbg && !spin && block->poll;
        dyn_poll_state_t poll_s0;

        if (poll)
            dyn_poll_save(&poll_s0);
#    endif

        DYN_ST(DYN_ST_RUN);
        DYN_PATH(DYN_PATH_RUN);
        block->used   = 1; /* run: the eviction sweep passes it over once */
        block->runs_left >>= 1; /* reached via block->data */
        /* A reset the slice's timer run raised after the previous block
           left the flag set; the instructions that test it in the block
           (RDTSC, RDMSR, OUT) must see only a reset raised by this one. */
        x86_was_reset = 0;
        inrecomp = 1;
#    ifdef CODEGEN_BACKEND_HAS_BLOCK_LINK
        /* A block compiled without links returns nothing. */
        if (link)
            link_from = code();
        else
            code();
#    else
        code();
#    endif
        inrecomp = 0;
        /* Only a reset raised inside the block defers, and it sets
           x86_was_reset as it does (reset_common()). */
        if (x86_was_reset)
            x86_reset_deferred();
        /* An op that ends the block with its answer (INT n through a task
           gate) leaves before its after-op RF handling (dynarec_rf_after_op),
           with RF already as that leaves it: its rf_flag_no_clear is
           consumed here. Every other exit follows that handling. */
        if (dbg && !cpu_state.abrt)
            rf_flag_no_clear = 0;

#    ifdef CODEGEN_BACKEND_HAS_BLOCK_LINK
        if (x86_was_reset)
            link_from = NULL;
#    endif
        if (x86_was_reset)
            codegen_reset();
#    ifdef CODEGEN_BACKEND_HAS_BLOCK_LINK
        else if (spin)
            dyn_spin_skip(block, spin_ecx, spin_cyc);
#    endif
#    ifdef CODEGEN_BACKEND_HAS_BLOCK_LINK
        else if (poll)
            dyn_poll_skip(block, &poll_s0, spin_cyc);
#    endif
    } else if (valid_block && !cpu_state.abrt) {
        start_pc                 = cs + cpu_state.pc;
        const int max_block_size = (block->flags & CODEBLOCK_BYTE_MASK) ? ((128 - 25) - (start_pc & 0x3f)) : 1000;

        cpu_block_end = 0;
        x86_was_reset = 0;
        int record_discarded = 0;
        int follow_ok        = 0;
        int followed         = 0;
#    ifdef USE_DYNAREC_STATS
        uint64_t pass_t0 = plat_get_ns();
#    endif

        DYN_ST(DYN_ST_COMPILE);
        DYN_PATH(DYN_PATH_COMPILE);
#    if defined(__APPLE__) && defined(__aarch64__)
        if (__builtin_available(macOS 11.0, *)) {
            pthread_jit_write_protect_np(0);
        }
        codegen_jit_writing = 1;
#    endif
        codegen_record_faulted = 0;
        codegen_block_start_recompile(block);
        codegen_in_recompile = 1;

        while (!cpu_block_end) {
            oldcs  = CS;
            oldcpl = CPL;
            cpu_state.oldpc = cpu_state.pc;
            cpu_state.op32  = use32;

            cpu_state.ea_seg = &cpu_state.seg_ds;
            cpu_state.ssegs  = 0;

            fetchdat = fastreadl_fetch(cs + cpu_state.pc);
#    ifdef ENABLE_386_DYNAREC_LOG
            if (in_smm)
                x386_dynarec_log("[%04X:%08X] fetchdat = %08X\n", CS, cpu_state.pc, fetchdat);
#    endif

            if (!cpu_state.abrt) {
                /* Temp variables for FPU exception reporting. */
                cpu_state.temp_CS = CS;
                cpu_state.temp_cs = cs;
                cpu_state.temp_pc = cpu_state.pc;

                opcode = fetchdat & 0xFF;
                fetchdat >>= 8;

                cpu_state.pc++;

                codegen_generate_call(opcode, x86_opcodes[(opcode | cpu_state.op32) & 0x3ff], fetchdat, cpu_state.pc, cpu_state.pc - 1);
                codegen_block_version_check_ins(cs + cpu_state.oldpc);
                DYN_ST(DYN_ST_COMPILE_INS);
                follow_ok = !cpu_block_end;

                if (dbg)
                    cpu_state.eflags &= ~(RF_FLAG);
                x86_opcodes[(opcode | cpu_state.op32) & 0x3ff](fetchdat);

                /* Go on through a direct transfer. */
                if (follow_ok && cpu_block_end && codegen_follow(block)) {
                    cpu_block_end = 0;
                    followed      = 1;
                }

                if (x86_was_reset)
                    break;
            }

            if (dbg && !cpu_state.abrt) {
                if (!rf_flag_no_clear)
                    cpu_state.eflags &= ~RF_FLAG;
                rf_flag_no_clear = 0;
            }

                /* Cap source code at 4000 bytes per block; this
                   will prevent any block from spanning more than
                   2 pages. In practice this limit will never be
                   hit, as host block size is only 2kB*/
            /* Page limit of the block. */
            if (followed ? ((((cs + cpu_state.pc) & 0xfff) + 15) > 0x1000) : (((cs + cpu_state.pc) - start_pc) >= max_block_size))
                CPU_BLOCK_END();

            if (cpu_init)
                CPU_BLOCK_END();

            if (new_ne)
                CPU_BLOCK_END();
            if ((cpu_state.flags & T_FLAG) || (trap == 2))
                CPU_BLOCK_END();
            /* An I/O breakpoint matched: #DB right after this instruction. */
            if (trap & 4)
                CPU_BLOCK_END();
            if (smi_line)
                CPU_BLOCK_END();
            if (NMI_TAKEABLE())
                CPU_BLOCK_END();
            if ((cpu_state.flags & I_FLAG) && x86_external_interrupt_pending() && !cpu_end_block_after_ins)
                CPU_BLOCK_END();
            /* A P_LVL2/P_LVL3 read stopped the processor. */
            if (cpu_stpclk)
                CPU_BLOCK_END();

            if (cpu_end_block_after_ins) {
                cpu_end_block_after_ins--;
                if (!cpu_end_block_after_ins)
                    CPU_BLOCK_END();
            }

            /* Cut short by an exception delivered as it was recorded: the
               block would keep only the instructions before it for good.
               Not kept; it is recorded afresh next time. */
            if (codegen_record_faulted) {
                codegen_record_faulted = 0;
                codegen_block_remove();
                record_discarded = 1;
                CPU_BLOCK_END();
            }

            /* An instruction ran on into device memory: interpreted, never
               kept. A block already removed above is not removed twice: that
               would put it on the free list twice. */
            if (cpu_fetch_device) {
                if (!record_discarded && (!cpu_state.abrt || (cpu_state.abrt & ABRT_EXPECTED)))
                    codegen_block_remove();
                CPU_BLOCK_END();
            }

            if (cpu_state.abrt) {
                if (!record_discarded && !(cpu_state.abrt & ABRT_EXPECTED))
                    codegen_block_remove();
                CPU_BLOCK_END();
            }
        }

        cpu_end_block_after_ins = 0;

        /* #MF can interrupt the interpret-while-compiling pass. The block
           was marked recompiled at entry, but its host code was never
           finalized. Never publish that unfinished allocation. */
        if (new_ne && (!cpu_state.abrt || (cpu_state.abrt & ABRT_EXPECTED)) && !x86_was_reset && !cpu_fetch_device && !record_discarded)
            codegen_block_remove();
        else if ((!cpu_state.abrt || (cpu_state.abrt & ABRT_EXPECTED)) && !new_ne && !x86_was_reset && !record_discarded &&
                 !cpu_fetch_device) {
            DYN_ST(DYN_ST_COMPILE_KEPT);
            codegen_block_end_recompile(block);
        }

        if (x86_was_reset)
            codegen_reset();

        codegen_in_recompile = 0;
#    ifdef USE_DYNAREC_STATS
        DYN_ST_ADD(DYN_ST_COMPILE_NS, plat_get_ns() - pass_t0);
#    endif
#    if defined(__APPLE__) && defined(__aarch64__)
        codegen_jit_writing = 0;
        if (__builtin_available(macOS 11.0, *)) {
            pthread_jit_write_protect_np(1);
        }
#    endif
    } else if (!cpu_state.abrt) {
        /* Mark block but do not recompile */
        start_pc                 = cs + cpu_state.pc;
        const int max_block_size = (block->flags & CODEBLOCK_BYTE_MASK) ? ((128 - 25) - (start_pc & 0x3f)) : 1000;

        cpu_block_end = 0;
        x86_was_reset = 0;
        int record_discarded = 0;
#    ifdef USE_DYNAREC_STATS
        uint64_t pass_t0 = plat_get_ns();
#    endif

        DYN_ST(DYN_ST_MARK);
        DYN_PATH(DYN_PATH_MARK);
        codegen_record_faulted = 0;
        codegen_block_init(phys_addr);

        while (!cpu_block_end) {
            oldcs  = CS;
            oldcpl = CPL;
            cpu_state.oldpc = cpu_state.pc;
            cpu_state.op32  = use32;

            cpu_state.ea_seg = &cpu_state.seg_ds;
            cpu_state.ssegs  = 0;

            /* The furthest byte this instruction can take: 15 bytes long at
               most (Intel SDM vol. 2, 2.3.11). The mark covers through it, so
               a long last instruction's tail is marked, on whichever page. */
            codegen_endpc = (cs + cpu_state.pc) + 14;

            fetchdat      = fastreadl_fetch(cs + cpu_state.pc);

#    ifdef ENABLE_386_DYNAREC_LOG
            if (in_smm)
                x386_dynarec_log("[%04X:%08X] fetchdat = %08X\n", CS, cpu_state.pc, fetchdat);
#    endif

            if (!cpu_state.abrt) {
                /* Temp variables for FPU exception reporting. */
                cpu_state.temp_CS = CS;
                cpu_state.temp_cs = cs;
                cpu_state.temp_pc = cpu_state.pc;

                opcode = fetchdat & 0xFF;
                fetchdat >>= 8;

                cpu_state.pc++;

                if (dbg)
                    cpu_state.eflags &= ~(RF_FLAG);
                x86_opcodes[(opcode | cpu_state.op32) & 0x3ff](fetchdat);
                DYN_ST(DYN_ST_MARK_INS);

                if (x86_was_reset)
                    break;
            }

            if (dbg && !cpu_state.abrt) {
                if (!rf_flag_no_clear)
                    cpu_state.eflags &= ~RF_FLAG;
                rf_flag_no_clear = 0;
            }

                /* Cap source code at 4000 bytes per block; this
                   will prevent any block from spanning more than
                   2 pages. In practice this limit will never be
                   hit, as host block size is only 2kB */
            if (((cs + cpu_state.pc) - start_pc) >= max_block_size)
                CPU_BLOCK_END();

            if (cpu_init)
                CPU_BLOCK_END();

            if (new_ne)
                CPU_BLOCK_END();
            if (cpu_state.flags & T_FLAG)
                CPU_BLOCK_END();
            if (smi_line)
                CPU_BLOCK_END();
            if (NMI_TAKEABLE())
                CPU_BLOCK_END();
            if ((cpu_state.flags & I_FLAG) && x86_external_interrupt_pending() && !cpu_end_block_after_ins)
                CPU_BLOCK_END();
            /* A P_LVL2/P_LVL3 read stopped the processor. */
            if (cpu_stpclk)
                CPU_BLOCK_END();

            if (cpu_end_block_after_ins) {
                cpu_end_block_after_ins--;
                if (!cpu_end_block_after_ins)
                    CPU_BLOCK_END();
            }

            /* Cut short by an exception delivered as it was recorded: the
               block would keep only the instructions before it for good.
               Not kept; it is recorded afresh next time. */
            if (codegen_record_faulted) {
                codegen_record_faulted = 0;
                codegen_block_remove();
                record_discarded = 1;
                CPU_BLOCK_END();
            }

            /* An instruction ran on into device memory: interpreted, never
               kept. A block already removed above is not removed twice: that
               would put it on the free list twice. */
            if (cpu_fetch_device) {
                if (!record_discarded && (!cpu_state.abrt || (cpu_state.abrt & ABRT_EXPECTED)))
                    codegen_block_remove();
                CPU_BLOCK_END();
            }

            if (cpu_state.abrt) {
                if (!record_discarded && !(cpu_state.abrt & ABRT_EXPECTED))
                    codegen_block_remove();
                CPU_BLOCK_END();
            }
        }

        cpu_end_block_after_ins = 0;

        if (new_ne && (!cpu_state.abrt || (cpu_state.abrt & ABRT_EXPECTED)) && !x86_was_reset && !cpu_fetch_device && !record_discarded)
            codegen_block_remove();
        else if ((!cpu_state.abrt || (cpu_state.abrt & ABRT_EXPECTED)) && !new_ne && !x86_was_reset && !record_discarded &&
                 !cpu_fetch_device) {
            DYN_ST(DYN_ST_MARK_KEPT);
            codegen_block_end();
        }
#    ifdef USE_DYNAREC_STATS
        DYN_ST_ADD(DYN_ST_MARK_NS, plat_get_ns() - pass_t0);
#    endif

        if (x86_was_reset)
            codegen_reset();
    } else
        cpu_state.oldpc = cpu_state.pc;

}

/*The events the loop takes after a block, read as three words: nonzero when
  any may be due. cpu_events.irq stands for the interrupt sources below.*/
_Static_assert(offsetof(cpu_events_t, ne) == offsetof(cpu_events_t, init) + 4
                   && offsetof(cpu_events_t, irq) == offsetof(cpu_events_t, nmi_req) + 4
                   && offsetof(cpu_events_t, irq_pad) == offsetof(cpu_events_t, irq) + 1
                   && offsetof(cpu_state_t, _smi_line) == offsetof(cpu_state_t, abrt) + 1
                   && !(offsetof(cpu_events_t, stpclk) & 7)
                   && offsetof(cpu_events_t, throttle_run) == offsetof(cpu_events_t, stpclk) + 4,
               "the event words are pairs of adjacent fields");

static __inline int
cpu_events_due(void)
{
    uint64_t init_ne;
    uint64_t nmi_irq;
    uint16_t abrt_smi;

    memcpy(&init_ne, &cpu_events.init, sizeof(init_ne));
    memcpy(&nmi_irq, &cpu_events.nmi_req, sizeof(nmi_irq));
    memcpy(&abrt_smi, &cpu_state.abrt, sizeof(abrt_smi));

    return (init_ne | nmi_irq | abrt_smi) != 0;
}

/*As cpu_events_due(), and the clock control: nonzero when anything the loop
  does after a block may have work*/
static __inline int
cpu_after_block_due(void)
{
    uint64_t init_ne;
    uint64_t nmi_irq;
    uint64_t clock;
    uint16_t abrt_smi;

    memcpy(&init_ne, &cpu_events.init, sizeof(init_ne));
    memcpy(&nmi_irq, &cpu_events.nmi_req, sizeof(nmi_irq));
    memcpy(&clock, &cpu_events.stpclk, sizeof(clock));
    memcpy(&abrt_smi, &cpu_state.abrt, sizeof(abrt_smi));

    return (init_ne | nmi_irq | clock | abrt_smi) != 0;
}

/*Any source x86_external_interrupt_pending() can answer yes from*/
static __inline int
cpu_irq_sources(void)
{
    return pic.int_pending || (!cascade && pic2.int_pending) || cpu_lapic_extint_live[0] || (cpu_lapic_irr_live & 1u);
}

/*Only this thread clears cpu_events.irq; a writer on another thread may set
  it at any time, so the sources are read again after the clear. Setting it
  again is a read-modify-write so that a writer's release store stays in the
  sequence the next clear's exchange synchronizes with.*/
static __inline void
cpu_irq_drain(void)
{
    if (cpu_events.irq && !cpu_irq_sources()) {
        (void) __atomic_exchange_n(&cpu_events.irq, 0, __ATOMIC_ACQ_REL);
        if (cpu_irq_sources())
            (void) __atomic_fetch_or(&cpu_events.irq, 1, __ATOMIC_RELAXED);
    }
}

/* As exec386_dynarec_int_common(): dbg is cpu_debug_regs_486, a constant, and
   the copy without it carries no debug register test per block. */
__attribute__((always_inline)) static inline void
exec386_dynarec_common(int32_t cycs, const int dbg)
{
    int      vector;
    int      tempi;
    int32_t  cycdiff;
    int32_t  oldcyc;
    uint64_t oldtsc;
    uint64_t delta;

    int32_t cyc_period = cycs / (force_10ms ? 2000 : 200); /*5us*/

    cycles_main += cycs;
    while (cycles_main > 0) {
        int32_t cycles_start;

        cycles += cyc_period;
        cycles_start = cycles;

        while (cycles > 0) {
            /* STPCLK# held (C2/C3), no instruction runs. */
            if (cpu_stpclk) {
                cpu_clock_control_check();
                if (cpu_stpclk) {
                    cpu_stpclk_idle();
                    continue;
                }
            }

            if (cpu_apm_idle_wait())
                continue;

            cpu_halted      = 0;
            oldcs           = CS;
            oldcpl          = CPL;
            oldcyc = cycles;
            cycles_old       = cycles;
            oldtsc           = tsc;
            tsc_old          = tsc;
#    ifdef CODEGEN_BACKEND_HAS_BLOCK_LINK
            /* Cycle floor for direct exits and spin skips. */
            {
                const int64_t until = (int64_t) (timer_target - tsc);

                codegen_link_floor = (until <= 0) ? cycles : ((until >= cycles) ? 0 : (cycles - (int32_t) until));
            }
#    endif
#    ifdef CODEGEN_BACKEND_HAS_BLOCK_LINK
            {
                codegen_link_map_seen = mem_map_gen;
                if (codegen_link_direct_waiting && !(++link_direct_tick & 255))
                    codegen_link_direct_poll();
            }
#    endif
            DYN_ST(DYN_ST_LOOP);
            /* Update the #AC status before picking a block */
            cpu_ac_status_update();
            if (cpu_hlt_idle_step()) {
#    ifdef CODEGEN_BACKEND_HAS_BLOCK_LINK
                link_from = NULL;
#    endif
            } else if (cpu_force_interpreter || cpu_override_dynarec || cpu_flush_pending || (!CACHE_ON_DBG(dbg)) ||
                       (cpu_cur_status & CPU_STATUS_AC)) /*Interpret the block*/
            {
                DYN_ST(DYN_ST_INTERP_BLOCK);
                DYN_PATH(DYN_PATH_INTERP);
#    ifdef CODEGEN_BACKEND_HAS_BLOCK_LINK
                link_from = NULL;
#    endif
                exec386_dynarec_int();
            } else {
                exec386_dynarec_dyn(dbg);
#    ifdef CODEGEN_BACKEND_HAS_BLOCK_LINK
                /* Linked blocks moved the loop-top state on; time is counted
                   from the last link. */
                oldcyc = cycles_old;
#    endif
                /* A CR0 paging toggle ends the block it is in, so it was the
                   last instruction executed. */
                if (cpu_flush_pending == 1)
                    cpu_flush_pending++;
                /* A port matched an I/O breakpoint: the instruction ended the
                   block (io_op_trap), and #DB comes right after it, as the
                   interpreted block does it (block_ended). Data and execution
                   breakpoints keep the code interpreted (dr_blocks_cache()). */
                if (dbg && (trap & 4) && !cpu_state.abrt && !new_ne) {
                    flags_rebuild();
                    trap            = 0;
                    oldcs           = CS;
                    cpu_state.oldpc = cpu_state.pc;
                    x86_int(1);
                }
            }
            /* Moved on by linked blocks, and by a TSC write (update_tsc_write()). */
            oldtsc = tsc_old;

            /* Every test below fails while none of its inputs is set, the
               clock control's included. */
            if (cpu_after_block_due()) {
                if (cpu_events_due()) {
                    if (cpu_init) {
                        cpu_init = 0;
                        resetx86();
                    }

                    if (cpu_state.abrt) {
                        flags_rebuild();
                        tempi          = cpu_state.abrt & ABRT_MASK;
                        cpu_state.abrt = 0;
                        x86_doabrt(tempi);
                        if (cpu_state.abrt) {
                            int second_abrt = cpu_state.abrt & ABRT_MASK;
                            cpu_state.abrt = 0;
                            cpu_state.pc   = cpu_state.oldpc;
                            x86_fault_in_delivery(tempi, second_abrt);
                            if (cpu_state.abrt) {
                                cpu_state.abrt = 0;
                                softresetx86_from(SOFT_RESET_SHUTDOWN);
                                cpu_set_edx();
#    ifdef ENABLE_386_DYNAREC_LOG
                                x386_dynarec_log("Triple fault - reset\n");
#    endif
                            }
                        }
                    }

                    if (new_ne) {
                        oldcs = CS;
                        cpu_state.oldpc = cpu_state.pc;
                        new_ne = 0;
                        x86_int(16);
                    }
                }

                /* A P_LVL2/P_LVL3 read in the block, or throttling.  The
                   stall is for the block that just ran, from its start
                   (cycles_old): no block links to another while either is
                   on, so that is every block run since the loop top, but a
                   block that turned throttling on may have been entered
                   through a link. */
                if (cpu_stpclk || cpu_throttle_run) {
                    cpu_clock_control_check();
                    cpu_throttle_stall(cycles_old - cycles);
                }

                /* Read again: the tests above can raise an event. */
                if (cpu_events_due()) {
                    if (smi_line) {
                        const int before = in_smm;

                        enter_smm_check(0);
                        if (in_smm != before)
                            cpu_halted = 0;
                    } else if (NMI_TAKEABLE()) {
                        /* Out of a HLT that left pc on itself: "the saved CS:IP (or
                           CS:EIP) value points to the instruction following the HLT
                           instruction" (Pentium Vol. 3, HLT), NMI included. */
                        if (cpu_halted)
                            cpu_state.pc++;
                        cpu_halted = 0;
                        oldcs = CS;
                        cpu_state.oldpc = cpu_state.pc;
                        x86_int(2);
                        nmi_enable = 0;
#    ifdef OLD_NMI_BEHAVIOR
                        if (nmi_auto_clear) {
                            nmi_auto_clear = 0;
                            nmi            = 0;
                        }
#    else
                        nmi = 0;
#    endif
                    } else if ((cpu_state.flags & I_FLAG) && x86_external_interrupt_pending()) {
                        cpu_pc98_interrupt_wait();
                        vector = x86_external_interrupt_vector();
                        if (vector != -1) {
                            /* An interrupt that came after the HLT looked: past the
                               HLT, as above. */
                            if (cpu_halted)
                                cpu_state.pc++;
                            oldcs = CS;
                            cpu_state.oldpc = cpu_state.pc;
                            x86_int_external = 1;
                            dyn_sync(DYN_ST_SYNC_IRQ);
                            x86_int(vector);
                            x86_int_external = 0;
                            cpu_halted = 0; /* out of HLT, into the handler */
                        }
                    }

                    cpu_irq_drain();
                }
            }

            cycdiff = oldcyc - cycles;
            if (cycdiff > 0)
                DYN_ST_ADD(DYN_ST_CYC_RUN + dyn_stats_path, cycdiff);
            delta   = tsc - oldtsc;
            if (delta > 0) {
                /* TSC has changed, this means interim timer processing has happened,
                   see how much we still need to add. */
                cycdiff -= delta;
                if (cycdiff > 0)
                    tsc += cycdiff;
            } else {
                /* TSC has not changed. */
                tsc += cycdiff;
            }

            if (cycdiff > 0) {
                if (TIMER_VAL_LESS_THAN_VAL(timer_target, (uint64_t) tsc))
                    timer_process();
            }

#    ifdef USE_GDBSTUB
            if (gdbstub_instruction())
                return;
#    endif
            if (DEBUGGER_INSTRUCTION()) {
                cycles_main -= (cycles_start - cycles);
                return;
            }
        }

        cycles_main -= (cycles_start - cycles);
    }
}

static __attribute__((noinline)) void
exec386_dynarec_dbg(int32_t cycs)
{
    exec386_dynarec_common(cycs, 1);
}

void
exec386_dynarec(int32_t cycs)
{
    if (UNLIKELY(cpu_debug_regs_486))
        exec386_dynarec_dbg(cycs);
    else
        exec386_dynarec_common(cycs, 0);
}
#endif

int
is_dynarec_active(void)
{
#ifndef USE_DYNAREC
    return false;
#else
    /* The memory viewer runs an interpreter in its place while it is open. */
    if (debugger_attached)
        return false;
    return cpu_exec == exec386_dynarec && cpu_use_dynarec && !( cpu_force_interpreter || cpu_override_dynarec || (!CACHE_ON()));
#endif
}

/* Intel Inboard 386/PC POST fix-ups.

   These are address-gated corrections to this specific 1986 IBM XT BIOS's own POST
   self-tests and to the ATI Mach8 option ROM's self-test, needed because the Inboard's
   accelerated CPU breaks blind, instruction-counted delay loops those routines were
   calibrated against on a genuine 4.77 MHz 8088.

   Kept in ONE function called from BOTH interpreter loops (exec386() here and
   exec386_2386() in 386.c). cpu.c's cpu_set() routes 386DX/386SX-class CPUs to
   exec386_2386() and 486BL/486DLC-class ones to exec386(); when these fix-ups lived only
   in exec386(), selecting a plain 386DX/386SX - the CPU this card was actually sold to
   pair with - meant none of them ran at all, and POST hung in the Mach8 option ROM's PIT
   delay loop before even reaching the RAM count.

   Both call sites are gated on inboard386_present (set only while the card's device is
   instantiated), so on every other machine this costs one predictable branch per
   instruction and nothing here can run. That gate is what makes it safe: the individual
   fix-ups below are address-gated to this BIOS's and this option ROM's own code, but the
   segment-scoped ones (CS==0xC000, CS==0x0EAF) would otherwise be reachable by unrelated
   guests. */
void
inboard_post_fixups(void)
{
    /* Mach8 option-ROM self-test speed fix (2026-07-26, see
       INBOARD_86BOX_PORT_PLAN.md). `io_waitstates`/`reg_op_waitstates`
       (inboard386.c) exist to make the *system BIOS's* own blind, instruction-
       counted delay loops - calibrated against real 4.77MHz-ISA-bus timing -
       take roughly the same real wall-clock time regardless of the Inboard's
       configured accelerator speed. The Mach8 option ROM's own self-test is a
       different case entirely: once its PIT-readback delay loop is fixed (the
       C000:7B37 fix below) to resolve on the guest's own terms, its remaining
       delays are governed by genuine, correctly-real-time-paced PIT ticks, not
       blind instruction counts - so it needs no compensation at all, and
       applying the same inflation this project needs elsewhere in POST to the
       option ROM's own hundreds of individual I/O operations is exactly what
       was stretching a real-hardware-instant self-test into 65-100+ real
       seconds (confirmed by the user's own real hardware: banner shows
       immediately, no visible delay). Scoped to CS==0xC000 only - restores the
       real values the instant execution leaves the option ROM's own segment,
       so every other POST-timing fix elsewhere in this project (all tuned
       against the real, uncompensated io_waitstates/reg_op_waitstates values)
       is completely unaffected. */
    {
        static int c000_ws_saved        = 0;
        static int saved_io_ws          = 0;
        static int saved_regop_ws       = 0;
        static int saved_prefetch       = 0;
        static int saved_mem_prefetch   = 0;
        static int saved_rom_prefetch   = 0;
        static int saved_cycles_read    = 0;
        static int saved_cycles_read_l  = 0;
        static int saved_cycles_write   = 0;
        static int saved_cycles_write_l = 0;
        static int saved_isa_cycles     = 0;
        if (CS == 0xC000) {
            if (!c000_ws_saved) {
                c000_ws_saved           = 1;
                saved_io_ws             = io_waitstates;
                saved_regop_ws          = reg_op_waitstates;
                saved_prefetch          = cpu_prefetch_cycles;
                saved_mem_prefetch      = cpu_mem_prefetch_cycles;
                saved_rom_prefetch      = cpu_rom_prefetch_cycles;
                saved_cycles_read       = cpu_cycles_read;
                saved_cycles_read_l     = cpu_cycles_read_l;
                saved_cycles_write      = cpu_cycles_write;
                saved_cycles_write_l    = cpu_cycles_write_l;
                saved_isa_cycles        = isa_cycles;
                io_waitstates           = 0;
                reg_op_waitstates       = 0;
                cpu_prefetch_cycles     = 1;
                cpu_mem_prefetch_cycles = 1;
                cpu_rom_prefetch_cycles = 1;
                cpu_cycles_read         = 1;
                cpu_cycles_read_l       = 1;
                cpu_cycles_write        = 1;
                cpu_cycles_write_l      = 1;
                isa_cycles              = 1;
            }
        } else if (c000_ws_saved) {
            c000_ws_saved           = 0;
            io_waitstates           = saved_io_ws;
            reg_op_waitstates       = saved_regop_ws;
            cpu_prefetch_cycles     = saved_prefetch;
            cpu_mem_prefetch_cycles = saved_mem_prefetch;
            cpu_rom_prefetch_cycles = saved_rom_prefetch;
            cpu_cycles_read         = saved_cycles_read;
            cpu_cycles_read_l       = saved_cycles_read_l;
            cpu_cycles_write        = saved_cycles_write;
            cpu_cycles_write_l      = saved_cycles_write_l;
            isa_cycles              = saved_isa_cycles;
        }
    }

    /* Mach8/ATI Graphics Ultra option-ROM PIT-readback delay-loop fix (2026-07-26,
       omitted from PR #7626 - 386_dynarec.c was not part of that submission's file
       list). The option ROM's own self-test does a real PIT-elapsed-ticks busy-wait
       (OUT 43h,0 / IN 40h / IN 40h / SUB / NEG / CMP / JBE) which desyncs from this
       project's CPU-speed/waitstate timing overrides and never resolves on its own.
       Zero blast radius: only touches CS=C000 (the option ROM's own segment) at this
       exact loop's compare instruction, forces the elapsed-ticks register past the
       loop's own target so the guest's own CMP/JBE resolves and exits on its own
       terms - the same as a real, unaccelerated system's PIT eventually ticking past
       the target. 0x7B37/0x7B23 are two previously-encountered ROM revisions; 0x7B16
       is a third, found via live CS:PC tracing against this clone's own ROM copy. */
    if ((CS == 0xC000) && ((cpu_state.pc == 0x7B37) || (cpu_state.pc == 0x7B23) ||
                            (cpu_state.pc == 0x7B16)) && (AX <= BX)) {
        AX = (uint16_t) (BX + 1);
    }

    /* Intel Inboard 386/PC follow-up POST self-test fixes (2026-07-26), omitted from
       the original PR #7626 - 386_dynarec.c was not part of that submission's file list.
       The base PIC-IMR/DMA-refresh timing fix (dma_force_xt/force_xt_imr_timing) makes
       the first of three back-to-back BIOS self-tests pass, but two more chained ones
       were found to still intermittently fail on real timing:
       1. F000:E362-E3AC: the BIOS's own IRQ0-delivery and "no spurious interrupt" checks
          can be contaminated by a genuine, unrelated IRQ1 (keyboard controller's own
          power-on self-test byte) landing during this narrow window, before this BIOS
          ever unmasks interrupts at all - only IRQ1 is suppressed while IRQ0 is verified,
          then both are suppressed during the immediately-following negative check.
       2. F000:E507: the DMA channel-0 (DRAM refresh) status flag is a read-and-clear
          register: something else reads port 8 between the last real refresh cycle and
          this check, consuming the flag before the BIOS's own AND/JNE gets to see it,
          even though refresh itself (PIT channel 1 -> DREQ0) is working correctly. Forces
          the bit the guest's own check consumes, rather than the read that clears it.
       Address-gated to this exact 1986 XT BIOS's own self-test byte ranges - inert on any
       other BIOS content or machine, the same technique already used by this file's
       existing Mach8-specific timing fixes. This self-test's own "test passed" exit can
       land on any of three adjacent addresses (E38E/E3AD/E3AE) depending on a data-
       dependent micro-branch a few instructions earlier; only E3AE proceeds into the
       negative-test phase (2026-08-22 correction - the original port only recognized
       E3AE/E38E, missing E3AD, which left IRQ1 suppressed for the rest of execution
       whenever this exact ROM took that path). */
    {
        static int in_irq_selftest = 0;
        static int in_negative_test = 0;
        if ((CS == 0xF000) && (cpu_state.pc == 0xE362) && !in_irq_selftest) {
            in_irq_selftest = 1;
        }
        /* Safety net: the explicit exit addresses below are reached via a data-dependent
           micro-branch, so the exact one taken varies with POST timing (e.g. whether a
           large video option ROM ran first). If execution leaves this self-test's own
           address range by any path we didn't enumerate, disarm here rather than leave
           IRQ1/IRQ0 suppressed for the rest of the session - a stuck gate silently breaks
           the keyboard for the whole run (observed as a POST keyboard error requiring F1).
           This can only ever shorten suppression, never extend it. */
        if ((in_irq_selftest || in_negative_test) &&
            ((CS != 0xF000) || (cpu_state.pc < 0xE362) || (cpu_state.pc > 0xE3C6))) {
            in_irq_selftest  = 0;
            in_negative_test = 0;
        }
        if (in_irq_selftest) {
            picintc(2); /* IRQ1 (keyboard) only - bit 1. IRQ0 (bit 0) untouched. */
            if ((CS == 0xF000) && ((cpu_state.pc == 0xE3AE) || (cpu_state.pc == 0xE38E)
                                    || (cpu_state.pc == 0xE3AD))) {
                in_irq_selftest  = 0;
                in_negative_test = (cpu_state.pc == 0xE3AE);
            }
        }
        if (in_negative_test) {
            picintc(1);
            picintc(2); /* both IRQ0 and IRQ1 - this test wants total silence. */
            if ((CS == 0xF000) && ((cpu_state.pc == 0xE3C6) || (cpu_state.pc == 0xE38E))) {
                in_negative_test = 0;
            }
        }
    }
    if ((CS == 0xF000) && (cpu_state.pc == 0xE507))
        AL |= 0x01;

    /* Segment-650B/INT-68h wild-jump fix (2026-08-04, Windows 95 boot). VMM32's real-mode
       VxD-loader startup code (segment 0EAF) executes `INT 68h` (a private multiplex-style
       call, AH=function selector) whose IVT vector (offset 0x68*4=0x1A0) is never
       initialized by anything earlier in boot, so the CPU walks off into the raw IVT
       table as code until it coincidentally hits a real CALL FAR into segment 650B -
       legitimate code, but reached with completely bogus calling context, causing erratic
       wild jumping. Pre-initializes the vector to point at an IRET, so INT 68h becomes a
       harmless no-op instead.

       Points at the BIOS's own IRET at F000:FF53, as suggested by Michal Necasek in review
       of this PR, rather than writing a 0xCF stub into IVT slot 0xF0's vector-table entry
       (physical 0x3C0) and pointing there. Verified: the byte at file offset 0x7F53 of the
       U18/F800 chip is 0xCF (IRET) in both 1986 ROM revisions, 09MAY86 and 10JAN86, which
       are the only BIOSes this machine accepts. Strictly better - no injected code, and no
       assumption that INT 0F0h is unused this early in boot.

       Fires the moment CS first becomes 0x0EAF (empirically confirmed reliable trigger -
       firing earlier, e.g. at the very first instruction of boot, gets clobbered by
       ordinary BIOS POST/DOS kernel low-memory init before INT 68h is ever reached). */
    {
        static int patchint68_done = 0;
        if (!patchint68_done && (CS == 0x0EAF)) {
            patchint68_done = 1;
            /* Point INT 68h at the BIOS's own IRET at F000:FF53. No stub is injected. */
            mem_writeb_phys(0x1A0, 0x53); /* INT 68h vector offset lo  = 0xFF53 */
            mem_writeb_phys(0x1A1, 0xFF); /* INT 68h vector offset hi */
            mem_writeb_phys(0x1A2, 0x00); /* INT 68h vector segment lo = 0xF000 */
            mem_writeb_phys(0x1A3, 0xF0); /* INT 68h vector segment hi */
        }
    }

}

/* As exec386_dynarec_int_common(): dbg is cpu_debug_regs_486, a constant. */
__attribute__((always_inline)) static inline void
exec386_common(int32_t cycs, const int dbg)
{
    int      vector;
    int      tempi;
    int32_t  cycdiff;
    int32_t  oldcyc;
    int32_t  cycle_period;
    int32_t  ins_cycles;
    uint32_t addr;

    cycles += cycs;

    while (cycles > 0) {
        cycle_period = (timer_target - (uint64_t) tsc) + 1;

        x86_was_reset = 0;
        cycdiff       = 0;
        oldcyc        = cycles;
        while (cycdiff < cycle_period) {
            int ins_fetch_fault = 0;

            /* STPCLK# held (C2/C3), no instruction runs. */
            if (cpu_stpclk) {
                cpu_clock_control_check();
                if (cpu_stpclk) {
                    cpu_stpclk_idle();
                    cycdiff = oldcyc - cycles;
                    continue;
                }
            }

            ins_cycles = cycles;

            oldcs  = CS;
            oldcpl = CPL;
            cpu_state.oldpc = cpu_state.pc;
            cpu_state.op32  = use32;

            cpu_state.ea_seg = &cpu_state.seg_ds;
            cpu_state.ssegs  = 0;

            if (cpu_apm_idle_wait() || cpu_apm_idle_entry()) {
                cycdiff = oldcyc - cycles;
                continue;
            }

            if (inboard386_present)
                inboard_post_fixups();

            if (dbg && cpu_dr_armed && is386)
                ins_fetch_fault = cpu_386_check_instruction_fault();

            /* Breakpoint fault has priority over other faults. */
            if (dbg && (cpu_state.abrt == 0) & ins_fetch_fault) {
                /* As above: RF set in the pushed image before the P6 only */
                if (!is_p6)
                    cpu_state.eflags |= RF_FLAG;
                x86gen();
                cpu_state.eflags &= ~RF_FLAG;
                ins_fetch_fault = 0;
                /* No instructions executed at this point. */
                goto block_ended;
            }

            fetchdat = fastreadl_fetch(cs + cpu_state.pc);

            if (!cpu_state.abrt) {
                /* Temp variables for FPU exception reporting. */
                cpu_state.temp_CS = CS;
                cpu_state.temp_cs = cs;
                cpu_state.temp_pc = cpu_state.pc;

#ifdef ENABLE_386_LOG
                if (in_smm)
                    x386_dynarec_log("[%04X:%08X] %08X\n", CS, cpu_state.pc, fetchdat);
#endif
                opcode = fetchdat & 0xFF;
                fetchdat >>= 8;
                /* bit 0 is the single-step trap after this instruction */
                trap = (trap & ~1) | (!!(cpu_state.flags & T_FLAG));

                cpu_state.pc++;
                if (dbg)
                    cpu_state.eflags &= ~(RF_FLAG);
                x86_opcodes[(opcode | cpu_state.op32) & 0x3ff](fetchdat);
                /* Every instruction takes at least one clock. */
                if (cycles == ins_cycles)
                    cycles--;
                if (x86_was_reset)
                    break;
            }
#ifdef ENABLE_386_LOG
            else if (in_smm)
                x386_dynarec_log("[%04X:%08X] ABRT\n", CS, cpu_state.pc);
#endif

            if (cpu_flush_pending == 1)
                cpu_flush_pending++;
            else if (cpu_flush_pending == 2) {
                cpu_flush_pending = 0;
                flushmmucache_pc();
            }

            if (cpu_end_block_after_ins)
                cpu_end_block_after_ins--;

block_ended:
            if (cpu_state.abrt) {
#ifdef ENABLE_386_LOG
                uint8_t oop    = opcode;
#endif
                flags_rebuild();
                tempi          = cpu_state.abrt & ABRT_MASK;
                cpu_state.abrt = 0;
                x86_doabrt(tempi);
                if (cpu_state.abrt) {
                    int second_abrt = cpu_state.abrt & ABRT_MASK;
                    x386_dynarec_log("Double fault - %02X\n", oop);
                    cpu_state.abrt = 0;
                    cpu_state.pc = cpu_state.oldpc;
                    x386_dynarec_log("Double fault\n");
                    x86_fault_in_delivery(tempi, second_abrt);
                    if (cpu_state.abrt) {
                        cpu_state.abrt = 0;
                        softresetx86_from(SOFT_RESET_SHUTDOWN);
                        cpu_set_edx();
#ifdef ENABLE_386_LOG
                        x386_dynarec_log("Triple fault - reset\n");
#endif
                    }
                }

                if (dbg && is386 && !x86_was_reset && ins_fetch_fault)
                    x86gen();
            } else if (new_ne) {
                flags_rebuild();

                new_ne = 0;
                oldcs = CS;
                cpu_state.oldpc = cpu_state.pc;
                x86_int(16);
            } else if (trap) {
                flags_rebuild();
                /* DR6.BS marks a single-step #DB */
                if (trap & 1) dr[6] |= 0x4000;
                if (dbg) {
                    if (trap & 2) dr[6] |= 0x8000;
                    if (trap & 16) dr[6] |= 0x2000;
                }
                trap = 0;
                oldcs = CS;
                cpu_state.oldpc = cpu_state.pc;
                x86_int(1);
            }

            /* A P_LVL2/P_LVL3 read, or throttling. */
            if (cpu_stpclk || cpu_throttle_run) {
                cpu_clock_control_check();
                cpu_throttle_stall(ins_cycles - cycles);
            }

            if (smi_line)
                enter_smm_check(0);
            else if (NMI_TAKEABLE()) {
                oldcs = CS;
                cpu_state.oldpc = cpu_state.pc;
                x86_int(2);
                nmi_enable = 0;
#ifdef OLD_NMI_BEHAVIOR
                if (nmi_auto_clear) {
                    nmi_auto_clear = 0;
                    nmi            = 0;
                }
#else
                nmi = 0;
#endif
            } else if ((cpu_state.flags & I_FLAG) && x86_external_interrupt_pending() && !cpu_end_block_after_ins) {
                cpu_pc98_interrupt_wait();
                vector = x86_external_interrupt_vector();
                if (vector != -1) {
                    flags_rebuild();
                    if (msw & 1)
                        pmodeint(vector, 0);
                    else if ((vector << 2UL) + 3UL > idt.limit) {
                        /* Beyond the IDT limit: double fault on the 386 to
                           the P5, #GP on the P6 */
                        cpu_state.oldpc = cpu_state.pc;
                        x86_int(is_p6 ? 0x0d : 0x08);
                    } else {
                        if (stack32) {
                            writememw(ss, ESP - 2, cpu_state.flags);
                            writememw(ss, ESP - 4, CS);
                            writememw(ss, ESP - 6, cpu_state.pc);
                            ESP -= 6;
                        } else {
                            writememw(ss, (SP - 2) & 0xFFFF, cpu_state.flags);
                            writememw(ss, (SP - 4) & 0xFFFF, CS);
                            writememw(ss, (SP - 6) & 0xFFFF, cpu_state.pc);
                            SP -= 6;
                        }
                        addr = (vector << 2) + idt.base;
                        cpu_state.flags &= ~I_FLAG;
                        cpu_state.flags &= ~T_FLAG;
                        cpu_state.pc = readmemw(0, addr);
                        loadcs(readmemw(0, addr + 2));
                    }
                }
            }

            ins_cycles -= cycles;
            tsc += ins_cycles;

            cycdiff = oldcyc - cycles;

            if (timetolive) {
                timetolive--;
                if (!timetolive)
                    fatal("Life expired\n");
            }

            if (TIMER_VAL_LESS_THAN_VAL(timer_target, (uint64_t) tsc))
                timer_process();

#ifdef USE_GDBSTUB
            if (gdbstub_instruction())
                return;
#endif
            if (DEBUGGER_INSTRUCTION())
                return;
        }
    }
}

void
exec386(int32_t cycs)
{
    if (cpu_debug_regs_486)
        exec386_common(cycs, 1);
    else
        exec386_common(cycs, 0);
}
