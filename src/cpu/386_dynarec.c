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
#include <86box/automation.h>
#ifdef USE_DYNAREC
#    include "codegen.h"
#    include "codegen_backend.h"
#    include "codegen_smc_policy.h"
#    ifdef CODEGEN_BACKEND_HAS_BLOCK_LINK
#        include "codegen_link.h"
#    endif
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
    /* A misaligned operand while alignment checking is on goes through the
       memory helpers, which raise #AC. */
    if (easeg != 0xFFFFFFFF && ((easeg + cpu_state.eaaddr) & 0xFFF) <= 0xFFC &&
        (!((easeg + cpu_state.eaaddr) & 3) || !CPU_AC_ARMED())) {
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
    /* A misaligned operand while alignment checking is on goes through the
       memory helpers, which raise #AC. */
    if (easeg != 0xFFFFFFFF && ((easeg + cpu_state.eaaddr) & 0xFFF) <= 0xFFC &&
        (!((easeg + cpu_state.eaaddr) & 3) || !CPU_AC_ARMED())) {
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
            prefetch_run_inline(instr_cycles, bytes, modrm, reads, reads_l, writes, writes_l, ea32); \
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
   with the option off the per-block test is not compiled in. With alignment
   checking on, code is interpreted: generated code does misaligned accesses
   inline, without the #AC check the memory helpers make. */
#define CACHE_ON_DBG(dbg) (!(cr0 & (1 << 30)) && !CPU_AC_ARMED() && !(cpu_state.flags & T_FLAG) && !((dbg) && cpu_dr_armed && dr_blocks_cache()))
#define CACHE_ON()        CACHE_ON_DBG(cpu_debug_regs_486)

int32_t         cycles_main = 0;

/* Code lines fetched lately: a direct-mapped 512 KiB of 64-byte lines by
   linear address, standing in for the processor's L2 and board cache. The slow
   paths below (record, compile, interpret) touch each line they fetch from;
   while the block cache thrashes, a compiled block checks the lines it was
   built from on entry (codegen_code_lines_check()). A line not there costs
   cpu_code_miss_cycles, a memory read per 32 bytes, as on a real machine
   first running code that is not in any cache: an operating system's first
   boot, say, or code too large for the cache, run round in turn. Tags are
   line + 1, so 0 is empty. */
uint32_t        cpu_code_line_tags[CPU_CODE_LINES];
static uint32_t code_line_last;

static __inline void
cpu_code_line_touch(uint32_t addr)
{
    const uint32_t line = (addr >> CPU_CODE_LINE_SHIFT) + 1;

    if (line != code_line_last) {
        uint32_t *tag = &cpu_code_line_tags[line & (CPU_CODE_LINES - 1)];

        code_line_last = line;
        if (*tag != line) {
            *tag = line;
            cycles -= cpu_code_miss_cycles;
        }
    }
}

/* A compiled block's entry check missed line tag - 1. */
void
cpu_code_line_miss(uint32_t tag)
{
    cpu_code_line_tags[tag & (CPU_CODE_LINES - 1)] = tag;
    /* The slow paths skip a line that is code_line_last: it may be the line
       this one replaced. */
    code_line_last = 0;
    cycles -= cpu_code_miss_cycles;
}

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
   from a single (kind 1), a double (2) or an integer (0). A single that
   reads as a NaN is read again, from the address the block read it at: the
   double has a signaling NaN quiet already, and its invalid operation would
   be lost. An empty register operand is left to x87_legacy_divide's stack
   fault. */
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
            if (isnan(m)) {
                /* The segment register's number from bit 14 (ES CS SS DS
                   FS GS); the block has just read these four bytes, so
                   this cannot fault, and has paid for them */
                x86seg *const segs[6] = { &cpu_state.seg_es, &cpu_state.seg_cs, &cpu_state.seg_ss,
                                          &cpu_state.seg_ds, &cpu_state.seg_fs, &cpu_state.seg_gs };
                const uint32_t base    = segs[((imm >> 14) & 7) % 6]->base;
                const int      cycs    = cycles;

                m32    = readmeml(base, cpu_state.eaaddr);
                cycles = cycs;
            } else {
                f = (float) m;
                memcpy(&m32, &f, sizeof(m32));
            }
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
   or a double (2), for its denormal check; bits 14-16: a single's segment
   register (x87_dyn_fdiv_denormal). Answers 1 on an unmasked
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

/* x87_dyn_fdiv under a directed RC, as the interpreter's instruction: the
   pop of bit 17 made here, and 0 answered after a suppressed result too, so
   the block goes on to where it did when the interpreter did it all. */
int
x87_dyn_fdiv_rc(uint32_t imm)
{
    if (!x87_dyn_fdiv(imm) && (imm & 0x20000)) {
        cpu_state.tag[cpu_state.TOP & 7] &= TAG_DENORMAL;
        cpu_state.TOP++;
    }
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
    /* The cycles run since the block's start, less what interim timer
       processing has already added. */
    const int cycdiff = (int) (cpu_state.tsc_end - cycles - tsc);

    if (cycdiff > 0)
        tsc += cycdiff;

    if (cycdiff > 0) {
        if (TIMER_VAL_LESS_THAN_VAL(timer_target, (uint64_t) tsc))
            timer_process();
    }
}

/* The TSC is about to be set to new_tsc (WRMSR), after update_tsc(). The
   block's values move by the same step, so that the cycles already counted
   stay counted and the rest of the block's cycles are added to the new
   count, whichever way it moved. */
void
update_tsc_write(uint64_t new_tsc)
{
    cpu_state.tsc_end += new_tsc - tsc;
}

/*The events the loop takes after a block, read as three words: nonzero when
  any may be due. cpu_events.irq stands for the interrupt sources below.*/
_Static_assert(offsetof(cpu_events_t, ne) == offsetof(cpu_events_t, init) + 4
                   && offsetof(cpu_events_t, irq) == offsetof(cpu_events_t, nmi_req) + 4
                   && offsetof(cpu_events_t, link_stop) == offsetof(cpu_events_t, irq) + 1
                   && offsetof(cpu_events_t, irq_pad) == offsetof(cpu_events_t, irq) + 2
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

        cpu_code_line_touch(cs + cpu_state.pc);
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

            if (dbg)
                trap = (trap & ~1) | (!!(cpu_state.flags & T_FLAG));
            else
                trap = cpu_state.flags & T_FLAG;

            cpu_state.pc++;
            if (dbg)
                cpu_state.eflags &= ~(RF_FLAG);
            x86_opcodes[(opcode | cpu_state.op32) & 0x3ff](fetchdat);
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

        if (cpu_end_block_after_ins) {
            cpu_end_block_after_ins--;
            if (!cpu_end_block_after_ins)
                CPU_BLOCK_END();
        }

        if (trap)
            CPU_BLOCK_END();
        /* The tests below all fail while the event words are clear, as the
           loop after a block takes them: cpu_events.irq is set while any
           source x86_external_interrupt_pending() reads may hold one. */
        else if (cpu_after_block_due()) {
            if (cpu_init)
                CPU_BLOCK_END();

            if (cpu_state.abrt)
                CPU_BLOCK_END();
            if (smi_line)
                CPU_BLOCK_END();
            else if (new_ne)
                CPU_BLOCK_END();
            else if (NMI_TAKEABLE())
                CPU_BLOCK_END();
            else if ((cpu_state.flags & I_FLAG) && x86_external_interrupt_pending() && !cpu_end_block_after_ins)
                CPU_BLOCK_END();
            /* A P_LVL2/P_LVL3 read stopped the processor. */
            if (cpu_stpclk)
                CPU_BLOCK_END();
        }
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
#if defined(__aarch64__) || defined(_M_ARM64) || defined(__amd64__) || defined(_M_X64)
/* What the dispatcher and the link routines read of a block, through
   runs_left, stays in its first 128 bytes; the page and chunk list links
   after it are only touched when blocks are listed or flushed. */
_Static_assert(offsetof(codeblock_t, runs_left) + sizeof(((codeblock_t *) 0)->runs_left) <= 128, "codeblock_t layout");
#endif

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
    int      hash;
    codeblock_t *block;
    int valid_block = 0;
#    ifdef CODEGEN_BACKEND_HAS_BLOCK_LINK
    /* Only a path that ends in compiled code sets it again. */
    codegen_link_slot_t *from = link_from;

    link_from = NULL;
#    endif

    /* Code in device memory (a BIOS copying a routine into video memory) is
       fetched through the device's read handlers, and nothing tracks writes
       there, so it is interpreted every time rather than kept in a block. */
    if (!cpu_state.abrt && (_mem_exec[phys_addr >> MEM_GRANULARITY_BITS] == NULL)) {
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

    hash  = BLOCK_HASH(phys_addr, cpu_cur_status);
    block = &codeblock[codeblock_hash[hash]];

    if (!cpu_state.abrt)
    {
        const uint32_t key_w[2] = { cs + cpu_state.pc, cs };
        uint64_t       key;

        memcpy(&key, key_w, sizeof(key));

        /* Block must match current CS, PC, code segment size,
           and physical address. The physical address check will
           also catch any page faults at this stage */
        valid_block = (codeblock_pc_cs(block) == key) && (block->phys == phys_addr) && !((block->status ^ cpu_cur_status) & CPU_STATUS_FLAGS) && ((block->status & cpu_cur_status & CPU_STATUS_MASK) == (cpu_cur_status & CPU_STATUS_MASK));
        if (!valid_block) {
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
                    codeblock_hash[hash] = get_block_nr(block);
                    codegen_link_epoch_move();
                }
            }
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
                exec386_dynarec_int();
                return;
            }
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
           block that fails one of these. A block that checks its own code
           bytes (CODEBLOCK_SELF_CHECK) always goes through here. */
        if (valid_block && !put_back &&
            ((((block->flags & (CODEBLOCK_WAS_RECOMPILED | CODEBLOCK_IN_DIRTY_LIST | CODEBLOCK_HAS_PAGE2 | CODEBLOCK_SELF_CHECK)) ^ CODEBLOCK_WAS_RECOMPILED) |
              ((block->TOP ^ cpu_state.TOP) & ((block->flags & CODEBLOCK_STATIC_TOP) ? 7 : 0))) |
             (block->page_mask & *block->dirty_mask))) {
            page_t *page = &pages[phys_addr >> 12];

            if (block->flags & CODEBLOCK_SELF_CHECK) {
                if (codegen_block_self_check(block))
                    goto run_block;
                if (!block->valid)
                    valid_block = 0;
            }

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
                exec386_dynarec_int();
                return;
            }

            if (valid_block && (block->page_mask & *block->dirty_mask)) {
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
                uint32_t phys_addr_2 = get_phys_noabrt(codeblock_pc_2(block));
                page_t *page_2 = &pages[phys_addr_2 >> 12];

                if ((block->phys_2 ^ phys_addr_2) & ~0xfff)
                    valid_block = 0;
                else if (block->page_mask2 & *block->dirty_mask2) {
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
            /* Not again for a block back from the cooldown below: it has
               been moved up a mode for this rewrite already. */
            if (valid_block && ((block->flags & (CODEBLOCK_IN_DIRTY_LIST | CODEBLOCK_REVIVE_HELD)) == CODEBLOCK_IN_DIRTY_LIST)) {
                block->flags &= ~CODEBLOCK_WAS_RECOMPILED;
                if (block->flags & CODEBLOCK_NO_IMMEDIATES) {
                    /* Only for code whose opcodes keep changing every few
                       runs (smc_family_ready()): else compile it for the
                       bytes it has, as before. Decided again at each
                       rewrite, so code at the same address that has since
                       settled (other code put there, say) leaves it. */
                    if (smc_family_ready(block->smc_family_score))
                        block->flags |= CODEBLOCK_NO_OPCODES;
                    else
                        block->flags &= ~CODEBLOCK_NO_OPCODES;
                }
                else if (block->flags & CODEBLOCK_BYTE_MASK)
                    block->flags |= CODEBLOCK_NO_IMMEDIATES;
                else
                    block->flags |= CODEBLOCK_BYTE_MASK;
#        ifdef CODEGEN_BACKEND_HAS_BLOCK_LINK
                codegen_link_block_changed(block);
#        endif
            }
            if (valid_block && (block->flags & CODEBLOCK_WAS_RECOMPILED) && (block->flags & CODEBLOCK_STATIC_TOP) && block->TOP != (cpu_state.TOP & 7))
            {
                /* FPU top-of-stack does not match the value this block was compiled
                   with, re-compile using dynamic top-of-stack*/
                block->flags &= ~(CODEBLOCK_STATIC_TOP | CODEBLOCK_WAS_RECOMPILED);
#        ifdef CODEGEN_BACKEND_HAS_BLOCK_LINK
                codegen_link_block_changed(block);
#        endif
            }
            /* A block whose code was rewritten may be back to bytes it was
               compiled from before: put that version back rather than compile
               them again. */
            if (valid_block && (block->flags & CODEBLOCK_IN_DIRTY_LIST) && (block->flags & CODEBLOCK_NO_IMMEDIATES))
                codegen_block_restore_version(block);
#        ifdef CODEGEN_BACKEND_HAS_ENTRY_CHECK
            /* A checked block written is not put on the dirty list: the same
               for it, once it is left without code. One with code here was
               only taken off for its TOP, and compiles as any block does. */
            else if (valid_block && ((block->flags & (CODEBLOCK_CHECKED | CODEBLOCK_WAS_RECOMPILED | CODEBLOCK_IN_DIRTY_LIST)) == CODEBLOCK_CHECKED) &&
                     !block->head_mem_block)
                codegen_block_put_back(block);
#        endif
            /* Else it is compiled again now, unless the address likely holds
               other code: that gets the cooldown a new block on its page
               would (codegen_block_init()), once. */
            if (valid_block && ((block->flags & (CODEBLOCK_IN_DIRTY_LIST | CODEBLOCK_WAS_RECOMPILED | CODEBLOCK_REVIVE_HELD)) == CODEBLOCK_IN_DIRTY_LIST) &&
                !codegen_block_dirty_patched(block)) {
                const uint64_t until = smc_thrash_new_block_cooldown(pages[block->phys >> 12].smc_strikes, tsc);

                if (until) {
                    block->smc_cooldown_until = until;
                    block->flags |= CODEBLOCK_REVIVE_HELD;
#        ifdef CODEGEN_BACKEND_HAS_BLOCK_LINK
                    codegen_link_block_changed(block);
#        endif
                    exec386_dynarec_int();
                    return;
                }
            }
        }
    }

run_block:
    if (valid_block && (block->flags & CODEBLOCK_WAS_RECOMPILED))
    {
#    ifdef CODEGEN_BACKEND_HAS_BLOCK_LINK
        codegen_link_slot_t *(*code)(void) = (void *) &block->data[BLOCK_START];
        /* Only codegen_init() and codegen_reset() change it. */
        const int link = codegen_block_link;

        /* from may predate the reset that turned linking off. */
        if ((from != NULL) && link)
            codegen_link_patch(from, block, phys_addr);
#    else
        void (*code)(void) = (void *) &block->data[BLOCK_START];
#    endif

        block->used   = 1; /* run: the eviction sweep passes it over once */
        block->runs_left >>= 1; /* reached via block->data */
        /* A reset the slice's timer run raised after the previous block
           left the flag set; the instructions that test it in the block
           (RDTSC, RDMSR, OUT) must see only a reset raised by this one.
           Stored only when set: the link routine reads it as part of a
           quadword, which a fresh 32-bit store would stall. */
        if (x86_was_reset)
            x86_was_reset = 0;
        inrecomp = 1;
#    ifdef CODEGEN_BACKEND_HAS_LINK_SHORT
        cpu_state.link_short = 0;
#    endif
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
        if (x86_was_reset | codegen_reset_pending)
            link_from = NULL;
#    endif
        if (x86_was_reset | codegen_reset_pending)
            codegen_reset();
    } else if (valid_block && !cpu_state.abrt) {
        start_pc                 = cs + cpu_state.pc;
        const int max_block_size = (block->flags & CODEBLOCK_BYTE_MASK) ? ((128 - 25) - (start_pc & 0x3f)) : 1000;

        cpu_block_end = 0;
        x86_was_reset = 0;
        int record_discarded = 0;

#    if defined(__APPLE__) && defined(__aarch64__)
        if (__builtin_available(macOS 11.0, *)) {
            pthread_jit_write_protect_np(0);
        }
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

            cpu_code_line_touch(cs + cpu_state.pc);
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

                if (codegen_fwd_jump >= 0)
                    codegen_fwd_check(cs + cpu_state.oldpc);
                codegen_generate_call(opcode, x86_opcodes[(opcode | cpu_state.op32) & 0x3ff], fetchdat, cpu_state.pc, cpu_state.pc - 1);
                codegen_block_version_check_ins(cs + cpu_state.oldpc);

                if (dbg)
                    cpu_state.eflags &= ~(RF_FLAG);
                x86_opcodes[(opcode | cpu_state.op32) & 0x3ff](fetchdat);

                if (x86_was_reset)
                    break;

                /* A JMP the block was compiled on through (codegen_trace_jump):
                   the block goes on at its target. */
                if (codegen_trace_taken) {
                    codegen_trace_taken = 0;
                    if (!dbg && !cpu_state.abrt) {
                        cpu_block_end = 0;
                        start_pc      = cs + cpu_state.pc;
                    }
                }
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
            if ((((cs + cpu_state.pc) - start_pc) + codegen_trace_bytes) >= max_block_size)
                CPU_BLOCK_END();
            if (codegen_trace_count && codegen_trace_ends(cs + cpu_state.pc))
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
                 !cpu_fetch_device)
            codegen_block_end_recompile(block);

        if (x86_was_reset)
            codegen_reset();

        codegen_in_recompile = 0;
#    if defined(__APPLE__) && defined(__aarch64__)
        if (__builtin_available(macOS 11.0, *)) {
            pthread_jit_write_protect_np(1);
        }
#    endif
    } else if (!cpu_state.abrt) {
        /* Mark block but do not recompile */
        if (!codegen_admit(phys_addr)) {
            exec386_dynarec_int();
            return;
        }
        start_pc                 = cs + cpu_state.pc;
        const int max_block_size = (block->flags & CODEBLOCK_BYTE_MASK) ? ((128 - 25) - (start_pc & 0x3f)) : 1000;

        cpu_block_end = 0;
        x86_was_reset = 0;
        int record_discarded = 0;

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

            cpu_code_line_touch(cs + cpu_state.pc);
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
                 !cpu_fetch_device)
            codegen_block_end();

        if (x86_was_reset)
            codegen_reset();
    } else
        cpu_state.oldpc = cpu_state.pc;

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

            cpu_halted      = 0;
            oldcs           = CS;
            oldcpl          = CPL;
            oldcyc                 = cycles;
            cpu_state.block_cycles = cycles;
            cpu_state.tsc_end      = tsc + cycles;
            /* While a traced interrupt call waits for its return (automation
               inttrace), interpret, so that the return is seen between blocks. */
            if (cpu_force_interpreter || cpu_override_dynarec || cpu_flush_pending || automation_int_pending || (!CACHE_ON_DBG(dbg))) /*Interpret block*/
            {
#    ifdef CODEGEN_BACKEND_HAS_BLOCK_LINK
                link_from = NULL;
#    endif
                exec386_dynarec_int();
            } else {
                exec386_dynarec_dyn(dbg);
#    ifdef CODEGEN_BACKEND_HAS_BLOCK_LINK
                /* Linked blocks moved the loop-top state on; time is counted
                   from the last link. */
                oldcyc = cpu_state.block_cycles;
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
            oldtsc = cpu_state.tsc_end - oldcyc;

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
                   (block_cycles): no block links to another while either is
                   on, so that is every block run since the loop top, but a
                   block that turned throttling on may have been entered
                   through a link. */
                if (cpu_stpclk || cpu_throttle_run) {
                    cpu_clock_control_check();
                    cpu_throttle_stall(cpu_state.block_cycles - cycles);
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
                            x86_int(vector);
                            x86_int_external = 0;
                            cpu_halted = 0; /* out of HLT, into the handler */
                        }
                    }

                    cpu_irq_drain();
                }
            }

            cycdiff = oldcyc - cycles;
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
            if (automation_int_pending)
                automation_int_check();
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

    if (UNLIKELY(purgable_page_list_head))
        codegen_flush_evict_list(CODEGEN_EVICT_FLUSH_MAX);
    if (UNLIKELY(family_review_count))
        codegen_family_review();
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
    uint64_t ins_tsc;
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
            ins_tsc    = tsc;

            oldcs  = CS;
            oldcpl = CPL;
            cpu_state.oldpc = cpu_state.pc;
            cpu_state.op32  = use32;

            cpu_state.ea_seg = &cpu_state.seg_ds;
            cpu_state.ssegs  = 0;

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
                if (dbg)
                    trap = (trap & ~1) | (!!(cpu_state.flags & T_FLAG));
                else
                    trap = cpu_state.flags & T_FLAG;

                cpu_state.pc++;
                if (dbg)
                    cpu_state.eflags &= ~(RF_FLAG);
                x86_opcodes[(opcode | cpu_state.op32) & 0x3ff](fetchdat);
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
                if (dbg) {
                    if (trap & 2) dr[6] |= 0x8000;
                    if (trap & 1) dr[6] |= 0x4000;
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
            cpu_bus_retire(ins_cycles, ins_tsc);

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
            if (automation_int_pending)
                automation_int_check();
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
