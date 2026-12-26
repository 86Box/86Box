/*
 * 86Box    A hypervisor and IBM PC system emulator that specializes in
 *          running old operating systems and software designed for IBM
 *          PC systems and compatibles from 1981 through fairly recent
 *          system designs based on the PCI bus.
 *
 *          This file is part of the 86Box distribution.
 *
 *          CPU type handler.
 *
 * Authors: Sarah Walker, <https://pcem-emulator.co.uk/>
 *          leilei,
 *          Miran Grca, <mgrca8@gmail.com>
 *          Fred N. van Kempen, <decwiz@yahoo.com>
 *
 *          Copyright 2008-2020 Sarah Walker.
 *          Copyright 2016-2018 leilei.
 *          Copyright 2016-2020 Miran Grca.
 *          Copyright 2018-2021 Fred N. van Kempen.
 */
#include <inttypes.h>
#include <math.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <stdint.h>
#include <string.h>
#include <wchar.h>

#define HAVE_STDARG_H
#include <86box/86box.h>
#include "cpu.h"
#include "x86.h"
#include "x87_sf.h"
#include <86box/device.h>
#include <86box/ini.h>
#include <86box/config.h>
#include <86box/machine.h>
#include <86box/io.h>
#include "x86_ops.h"
#include "x86seg_common.h"
#include <86box/mem.h>
#include <86box/nmi.h>
#include <86box/pic.h>
#include <86box/pci.h>
#include <86box/chipset.h>
#include <86box/smram.h>
#include <86box/timer.h>
#include <86box/gdbstub.h>
#include <86box/plat_fallthrough.h>
#include <86box/plat_unused.h>

#ifdef USE_DYNAREC
#    include "codegen.h"
#    include "x86seg.h"
#endif /* USE_DYNAREC */
#include "x87_timings.h"

enum {
    CPUID_FPU       = (1 << 0),  /* On-chip Floating Point Unit */
    CPUID_VME       = (1 << 1),  /* Virtual 8086 mode extensions */
    CPUID_DE        = (1 << 2),  /* Debugging extensions */
    CPUID_PSE       = (1 << 3),  /* Page Size Extension */
    CPUID_TSC       = (1 << 4),  /* Time Stamp Counter */
    CPUID_MSR       = (1 << 5),  /* Model-specific registers */
    CPUID_PAE       = (1 << 6),  /* Physical Address Extension */
    CPUID_MCE       = (1 << 7),  /* Machine Check Exception */
    CPUID_CMPXCHG8B = (1 << 8),  /* CMPXCHG8B instruction */
    CPUID_APIC      = (1 << 9),  /* On-chip APIC */
    CPUID_AMDPGE    = (1 << 9),  /* Global Page Enable (AMD K5 Model 0 only) */
    CPUID_AMDSEP    = (1 << 10), /* SYSCALL and SYSRET instructions (AMD K6 only) */
    CPUID_SEP       = (1 << 11), /* SYSENTER and SYSEXIT instructions (SYSCALL and SYSRET if EAX=80000001h) */
    CPUID_MTRR      = (1 << 12), /* Memory type range registers */
    CPUID_PGE       = (1 << 13), /* Page Global Enable */
    CPUID_MCA       = (1 << 14), /* Machine Check Architecture */
    CPUID_CMOV      = (1 << 15), /* Conditional move instructions */
    CPUID_PAT       = (1 << 16), /* Page Attribute Table */
    CPUID_PSE36     = (1 << 17), /* 36-bit Page Size Extension */
    CPUID_MMX       = (1 << 23), /* MMX technology */
    CPUID_FXSR      = (1 << 24)  /* FXSAVE and FXRSTOR instructions */
};

/* Additional flags returned by CPUID function 0x80000001 */
#define CPUID_3DNOWE (1UL << 30UL) /* Extended 3DNow! instructions */
#define CPUID_3DNOW  (1UL << 31UL) /* 3DNow! instructions */

/* APIC CPUID visibility is gated by both the CPU model and board policy, and
   by IA32_APIC_BASE[11]: with the local APIC globally disabled the processor
   is one without an on-chip APIC, and the CPUID flag reads 0 (Intel SDM vol.
   3A, 10.4.3). Windows XP's PIC HALs clear that bit on a P6, and its
   processr.sys takes the CPUID flag with the bit clear as a failure. */
static uint32_t
cpu_cpuid_apic_probe_flags(uint32_t edx)
{
    if (cpu_apic_feature_enabled() && cpu_lapic_base_enabled_index(cpu_lapic_index_source()))
        edx |= CPUID_APIC;

    return edx;
}

/* Report the Debugging Extensions CPUID flag only with debug register
   operation on 486 and later CPUs enabled. */
#define CPUID_DE (cpu_debug_regs_486 ? (1 << 2) : 0)

/* Primary (BSP) CPU context and active CPU pointer. */
x86_cpu_t     cpu_bsp = {
    ._nmi_enable             = 1,
    ._cpl_override_wp_exempt = CPL_OVERRIDE_ON | CPL_OVERRIDE_TSS_WRITE | CPL_OVERRIDE_TSS_BUSY,
    ._mmut_hit_r             = (uintptr_t) LOOKUP_INV,
    ._mmut_hit_r2            = (uintptr_t) LOOKUP_INV,
    ._mmut_hit_w             = (uintptr_t) LOOKUP_INV,
    ._pccache                = 0xffffffff,
    ._fpu_irq                = 13,
    ._smm = {
        ._old_rammask = 0xffffffff,
        ._io_size     = 1,
    },
    ._ctrl = {
        .throttle_period = 8,
    },
    ._is_main_cpu = 1,
    ._started     = 1,
    ._is486       = 1,
};
x86_cpu_t    *cpu_cur                        = &cpu_bsp;
cpu_events_t *cpu_events_cur                 = &cpu_bsp._events;
uintptr_t     cpu_cur_rbp                    = (uintptr_t) &cpu_bsp + 128;
x86_cpu_t    *cpu_instances[CPU_MAX_CPUS]    = { &cpu_bsp };
int           cpu_count                      = 1;

x86_cpu_t *
cpu_get_current(void)
{
    return cpu_cur;
}

x86_cpu_t *
cpu_get_instance(int index)
{
    if (index < 0 || index >= cpu_count)
        return NULL;
    return cpu_instances[index];
}

int
cpu_get_count(void)
{
    return cpu_count;
}

void
cpu_switch(x86_cpu_t *target)
{
    if ((target == NULL) || (target == cpu_cur))
        return;

    int32_t dbg = cpu_events_cur->debugger;
    int32_t fi  = cpu_events_cur->force_interpreter;

    cpu_cur        = target;
    cpu_events_cur = &target->_events;
    cpu_cur_rbp    = (uintptr_t) target + 128;

    target->_events.debugger          = dbg;
    target->_events.force_interpreter = fi;
}

void
cpu_notify_irq(uint8_t lapic_index)
{
    if (lapic_index < (uint8_t) cpu_count && cpu_instances[lapic_index] != NULL)
        __atomic_store_n(&cpu_instances[lapic_index]->_events.irq, 1, __ATOMIC_RELEASE);
    else
        __atomic_store_n(&cpu_bsp._events.irq, 1, __ATOMIC_RELEASE);
}

void
cpu_notify_irq_all(void)
{
    for (int i = 0; i < cpu_count; i++) {
        if (cpu_instances[i] != NULL)
            __atomic_store_n(&cpu_instances[i]->_events.irq, 1, __ATOMIC_RELEASE);
    }
}

cpu_irq_notify_fn_t cpu_irq_notify_all_fn = cpu_notify_irq_all;

x86_cpu_t *
cpu_ap_create(int ap_index, uint8_t lapic_id)
{
    x86_cpu_t  *saved;
    x86_cpu_t  *ap;
    cpu_mmu_t  *mmu;

    if (ap_index <= 0 || ap_index >= CPU_MAX_CPUS)
        return NULL;
    if (cpu_instances[ap_index] != NULL)
        return cpu_instances[ap_index];

    ap = (x86_cpu_t *) calloc(1, sizeof(x86_cpu_t));
    if (ap == NULL)
        return NULL;

    mmu = cpu_mmu_alloc();
    if (mmu == NULL) {
        free(ap);
        return NULL;
    }

    /* Copy architectural model / capability / timing config from BSP. */
    ap->_cpu_f                    = cpu_bsp._cpu_f;
    ap->_cpu_s                    = cpu_bsp._cpu_s;
    ap->_cpu_effective            = cpu_bsp._cpu_effective;
    ap->_CPUID                    = cpu_bsp._CPUID;
    ap->_features                 = cpu_bsp._features;
    ap->_CR4_mask                 = cpu_bsp._CR4_mask;
    ap->_CR4_ignore               = cpu_bsp._CR4_ignore;
    ap->_is8086                   = cpu_bsp._is8086;
    ap->_is80c88                  = cpu_bsp._is80c88;
    ap->_is186                    = cpu_bsp._is186;
    ap->_is286                    = cpu_bsp._is286;
    ap->_is386                    = cpu_bsp._is386;
    ap->_is486                    = cpu_bsp._is486;
    ap->_is586                    = cpu_bsp._is586;
    ap->_is6117                   = cpu_bsp._is6117;
    ap->_is386ex                  = cpu_bsp._is386ex;
    ap->_is_am486                 = cpu_bsp._is_am486;
    ap->_is_am486dxl              = cpu_bsp._is_am486dxl;
    ap->_is_pentium               = cpu_bsp._is_pentium;
    ap->_is_k5                    = cpu_bsp._is_k5;
    ap->_is_k6                    = cpu_bsp._is_k6;
    ap->_is_p6                    = cpu_bsp._is_p6;
    ap->_is_cxsmm                 = cpu_bsp._is_cxsmm;
    ap->_is_cx6x86                = cpu_bsp._is_cx6x86;
    ap->_is_gxm                   = cpu_bsp._is_gxm;
    ap->_isibm486                 = cpu_bsp._isibm486;
    ap->_is_mazovia               = cpu_bsp._is_mazovia;
    ap->_is_nec                   = cpu_bsp._is_nec;
    ap->_israpidcad               = cpu_bsp._israpidcad;
    ap->_is_vpc                   = cpu_bsp._is_vpc;
    ap->_cpu_isintel              = cpu_bsp._cpu_isintel;
    ap->_cpu_iscyrix              = cpu_bsp._cpu_iscyrix;
    ap->_cpu_16bitbus             = cpu_bsp._cpu_16bitbus;
    ap->_cpu_64bitbus             = cpu_bsp._cpu_64bitbus;
    ap->_cpu_cyrix_alignment      = cpu_bsp._cpu_cyrix_alignment;
    ap->_cpu_cpurst_on_sr         = cpu_bsp._cpu_cpurst_on_sr;
    ap->_hascache                 = cpu_bsp._hascache;
    ap->_hasfpu                   = cpu_bsp._hasfpu;
    ap->_cpu_old_paging           = cpu_bsp._cpu_old_paging;
    ap->_cpu_cache_int_enabled    = cpu_bsp._cpu_cache_int_enabled;
    ap->_cpu_cache_ext_enabled    = cpu_bsp._cpu_cache_ext_enabled;
    ap->_cpu_use_exec             = cpu_bsp._cpu_use_exec;
    ap->_debug_regs_486           = cpu_bsp._debug_regs_486;
    ap->_cpl_override_wp_exempt   = cpu_bsp._cpl_override_wp_exempt;
    ap->_retf_checks_eip_limit    = cpu_bsp._retf_checks_eip_limit;
    ap->_retf_stack_test          = cpu_bsp._retf_stack_test;
    ap->_call_far_stack_test      = cpu_bsp._call_far_stack_test;
    ap->_call_far_checks_eip_limit = cpu_bsp._call_far_checks_eip_limit;
    ap->_int_frame_fault_restores = cpu_bsp._int_frame_fault_restores;
    ap->_call_gate_fault_restores = cpu_bsp._call_gate_fault_restores;
    ap->_far_load_order           = cpu_bsp._far_load_order;
    ap->_task_busy_undo           = cpu_bsp._task_busy_undo;
    ap->_exec                     = cpu_bsp._exec;
    ap->_fpu_ferr_timing          = cpu_bsp._fpu_ferr_timing;
    ap->_fpu_irq                  = cpu_bsp._fpu_irq;
    ap->_ctrl.throttle_period     = cpu_bsp._ctrl.throttle_period;
    ap->_ctrl.throttle_break      = cpu_bsp._ctrl.throttle_break;
    ap->_smm._old_rammask          = 0xffffffff;
    ap->_smm._io_size              = 1;
    ap->_nmi_enable               = 1;
    ap->_mmut_hit_r               = (uintptr_t) LOOKUP_INV;
    ap->_mmut_hit_r2              = (uintptr_t) LOOKUP_INV;
    ap->_mmut_hit_w               = (uintptr_t) LOOKUP_INV;
    ap->_pccache                  = 0xffffffff;

    /* Copy timing scalars. */
    ap->_timing_rr                = cpu_bsp._timing_rr;
    ap->_timing_mr                = cpu_bsp._timing_mr;
    ap->_timing_mrl               = cpu_bsp._timing_mrl;
    ap->_timing_rm                = cpu_bsp._timing_rm;
    ap->_timing_rml               = cpu_bsp._timing_rml;
    ap->_timing_mm                = cpu_bsp._timing_mm;
    ap->_timing_mml               = cpu_bsp._timing_mml;
    ap->_timing_bt                = cpu_bsp._timing_bt;
    ap->_timing_bnt               = cpu_bsp._timing_bnt;
    ap->_timing_int               = cpu_bsp._timing_int;
    ap->_timing_int_rm            = cpu_bsp._timing_int_rm;
    ap->_timing_int_v86           = cpu_bsp._timing_int_v86;
    ap->_timing_int_pm            = cpu_bsp._timing_int_pm;
    ap->_timing_int_pm_outer      = cpu_bsp._timing_int_pm_outer;
    ap->_timing_iret_rm           = cpu_bsp._timing_iret_rm;
    ap->_timing_iret_v86          = cpu_bsp._timing_iret_v86;
    ap->_timing_iret_pm           = cpu_bsp._timing_iret_pm;
    ap->_timing_iret_pm_outer     = cpu_bsp._timing_iret_pm_outer;
    ap->_timing_call_rm           = cpu_bsp._timing_call_rm;
    ap->_timing_call_pm           = cpu_bsp._timing_call_pm;
    ap->_timing_call_pm_gate      = cpu_bsp._timing_call_pm_gate;
    ap->_timing_call_pm_gate_inner = cpu_bsp._timing_call_pm_gate_inner;
    ap->_timing_retf_rm           = cpu_bsp._timing_retf_rm;
    ap->_timing_retf_pm           = cpu_bsp._timing_retf_pm;
    ap->_timing_retf_pm_outer     = cpu_bsp._timing_retf_pm_outer;
    ap->_timing_jmp_rm            = cpu_bsp._timing_jmp_rm;
    ap->_timing_jmp_pm            = cpu_bsp._timing_jmp_pm;
    ap->_timing_jmp_pm_gate       = cpu_bsp._timing_jmp_pm_gate;
    ap->_timing_misaligned        = cpu_bsp._timing_misaligned;
    ap->_timing_misaligned_x87_state = cpu_bsp._timing_misaligned_x87_state;

    ap->_id            = ap_index;
    ap->_lapic_index   = (uint8_t) ap_index;
    ap->_is_main_cpu   = 1;
    ap->_wait_for_sipi = 1;
    ap->_started       = 0;

    cpu_mmu_bind(ap, mmu);
    x86_init_mod1_tables(ap);
    mmx_init_cpu(ap);

    cpu_instances[ap_index] = ap;
    if (ap_index >= cpu_count)
        cpu_count = ap_index + 1;
    cpu_lapic_register_context(ap, (uint8_t) ap_index);
    (void) lapic_id;

    saved = cpu_cur;
    cpu_ap_reset(ap, 1);
    cpu_switch(saved);

    return ap;
}

void
cpu_ap_reset(x86_cpu_t *ap, int hard)
{
    x86_cpu_t *saved;

    if (ap == NULL)
        return;

    saved = cpu_cur;
    cpu_switch(ap);

    memset(&ap->_state, 0, sizeof(ap->_state));
    ap->_state.seg_cs.seg        = 0xf000;
    ap->_state.seg_cs.base       = 0xffff0000;
    ap->_state.seg_cs.limit      = 0xffff;
    ap->_state.seg_cs.limit_low  = 0;
    ap->_state.seg_cs.limit_high = 0xffff;
    ap->_state.seg_cs.access     = 0x93;
    ap->_state.seg_ds.limit      = 0xffff;
    ap->_state.seg_ds.limit_high = 0xffff;
    ap->_state.seg_ds.access     = 0x93;
    ap->_state.seg_es.limit      = 0xffff;
    ap->_state.seg_es.limit_high = 0xffff;
    ap->_state.seg_es.access     = 0x93;
    ap->_state.seg_ss.limit      = 0xffff;
    ap->_state.seg_ss.limit_high = 0xffff;
    ap->_state.seg_ss.access     = 0x93;
    ap->_state.seg_fs.limit      = 0xffff;
    ap->_state.seg_fs.limit_high = 0xffff;
    ap->_state.seg_fs.access     = 0x93;
    ap->_state.seg_gs.limit      = 0xffff;
    ap->_state.seg_gs.limit_high = 0xffff;
    ap->_state.seg_gs.access     = 0x93;
    ap->_state.ea_seg            = &ap->_state.seg_ds;
    ap->_state.pc                = 0xfff0;
    ap->_state.flags             = 0x0002;
    ap->_state.CR0.l             = 0x60000010;
    ap->_cur_status              = 0;
    ap->_use32                   = 0;
    ap->_stack32                 = 0;
    ap->_nmi_enable              = 1;
    ap->_cr2                     = 0;
    ap->_cr3                     = 0;
    ap->_cr4                     = 0;
    memset(ap->_dr, 0, sizeof(ap->_dr));
    ap->_dr[6] = 0xffff0ff0;
    ap->_dr[7] = 0x00000400;
    ap->_gdt.limit = 0xffff;
    ap->_idt.limit = 0xffff;
    ap->_ldt.limit = 0xffff;
    ap->_seg_tr.limit = 0xffff;
    if (hard) {
        memset(&ap->_fpu, 0, sizeof(ap->_fpu));
        memset(&ap->_msr, 0, sizeof(ap->_msr));
        cpu_tr_reset();
    }
    ap->_wait_for_sipi = 1;
    ap->_started       = 0;
    resetreadlookup_cpu(ap);

    cpu_switch(saved);
}

void
cpu_ap_destroy_all(void)
{
    cpu_switch(&cpu_bsp);

    for (int i = 1; i < CPU_MAX_CPUS; i++) {
        x86_cpu_t *ap = cpu_instances[i];
        if (ap == NULL)
            continue;
        cpu_car_close(ap);
        if (ap->_tr_cache != NULL) {
            free(ap->_tr_cache);
            ap->_tr_cache = NULL;
        }
        if (ap->_mmu != NULL) {
            cpu_mmu_free(ap->_mmu);
            ap->_mmu = NULL;
        }
        free(ap);
        cpu_instances[i] = NULL;
    }
    cpu_count = 1;
}

#ifdef USE_DYNAREC
const OpFn *x86_dynarec_opcodes;
const OpFn *x86_dynarec_opcodes_0f;
const OpFn *x86_dynarec_opcodes_d8_a16;
const OpFn *x86_dynarec_opcodes_d8_a32;
const OpFn *x86_dynarec_opcodes_d9_a16;
const OpFn *x86_dynarec_opcodes_d9_a32;
const OpFn *x86_dynarec_opcodes_da_a16;
const OpFn *x86_dynarec_opcodes_da_a32;
const OpFn *x86_dynarec_opcodes_db_a16;
const OpFn *x86_dynarec_opcodes_db_a32;
const OpFn *x86_dynarec_opcodes_dc_a16;
const OpFn *x86_dynarec_opcodes_dc_a32;
const OpFn *x86_dynarec_opcodes_dd_a16;
const OpFn *x86_dynarec_opcodes_dd_a32;
const OpFn *x86_dynarec_opcodes_de_a16;
const OpFn *x86_dynarec_opcodes_de_a32;
const OpFn *x86_dynarec_opcodes_df_a16;
const OpFn *x86_dynarec_opcodes_df_a32;
const OpFn *x86_dynarec_opcodes_REPE;
const OpFn *x86_dynarec_opcodes_REPNE;
const OpFn *x86_dynarec_opcodes_3DNOW;
#endif /* USE_DYNAREC */

const OpFn *x86_opcodes;
const OpFn *x86_opcodes_0f;
const OpFn *x86_opcodes_d8_a16;
const OpFn *x86_opcodes_d8_a32;
const OpFn *x86_opcodes_d9_a16;
const OpFn *x86_opcodes_d9_a32;
const OpFn *x86_opcodes_da_a16;
const OpFn *x86_opcodes_da_a32;
const OpFn *x86_opcodes_db_a16;
const OpFn *x86_opcodes_db_a32;
const OpFn *x86_opcodes_dc_a16;
const OpFn *x86_opcodes_dc_a32;
const OpFn *x86_opcodes_dd_a16;
const OpFn *x86_opcodes_dd_a32;
const OpFn *x86_opcodes_de_a16;
const OpFn *x86_opcodes_de_a32;
const OpFn *x86_opcodes_df_a16;
const OpFn *x86_opcodes_df_a32;
const OpFn *x86_opcodes_REPE_286;
const OpFn *x86_opcodes_REPNE_286;
const OpFn *x86_opcodes_REPE;
const OpFn *x86_opcodes_REPNE;
const OpFn *x86_opcodes_3DNOW;

const OpFn *x86_2386_opcodes;
const OpFn *x86_2386_opcodes_0f;
const OpFn *x86_2386_opcodes_d8_a16;
const OpFn *x86_2386_opcodes_d8_a32;
const OpFn *x86_2386_opcodes_d9_a16;
const OpFn *x86_2386_opcodes_d9_a32;
const OpFn *x86_2386_opcodes_da_a16;
const OpFn *x86_2386_opcodes_da_a32;
const OpFn *x86_2386_opcodes_db_a16;
const OpFn *x86_2386_opcodes_db_a32;
const OpFn *x86_2386_opcodes_dc_a16;
const OpFn *x86_2386_opcodes_dc_a32;
const OpFn *x86_2386_opcodes_dd_a16;
const OpFn *x86_2386_opcodes_dd_a32;
const OpFn *x86_2386_opcodes_de_a16;
const OpFn *x86_2386_opcodes_de_a32;
const OpFn *x86_2386_opcodes_df_a16;
const OpFn *x86_2386_opcodes_df_a32;
const OpFn *x86_2386_opcodes_REPE_286;
const OpFn *x86_2386_opcodes_REPNE_286;
const OpFn *x86_2386_opcodes_REPE;
const OpFn *x86_2386_opcodes_REPNE;

int isa_cycles;
int cpu_inited;

int cpu_cycles_read;
int cpu_cycles_read_l;
int cpu_cycles_write;
int cpu_cycles_write_l;
int cpu_prefetch_cycles;
int cpu_prefetch_width;
int cpu_mem_prefetch_cycles;
int cpu_rom_prefetch_cycles;
int cpu_mca_bus;
int cpu_waitstates;
int io_waitstates; /* Extra cycles added to IN/OUT instruction timing (x86_ops_io.h) -
                       cpu_waitstates only ever throttles memory bus cycles; this covers
                       I/O port cycles, which real ISA-bus hardware paces at a fixed bus
                       clock independent of an accelerator CPU's own speed. Set by
                       devices like inboard386.c that need to compensate for a fast CPU
                       core executing I/O-bound timing loops (BIOS self-tests etc.)
                       written assuming genuine 8088-class per-instruction throughput. */
int reg_op_waitstates; /* Extra cycles added to pure register/branch instruction timing
                           (currently just LOOP, x86_ops_jump.h) - covers the case where a
                           period BIOS/driver delay or self-test loop is built entirely from
                           register-only instructions (no memory or I/O access at all), so
                           neither cpu_waitstates nor io_waitstates apply. A 386+-class core
                           executes these natively far faster per cycle than an 8088 even at
                           a matched clock, so a pure LOOP-based delay calibrated for genuine
                           8088 timing finishes far too quickly on an accelerated CPU unless
                           this is compensated too. Set by inboard386.c the same way as
                           io_waitstates. */
int cpu_dram_line_fill; /* CPU cycles a 32-byte cache-line fill from DRAM takes beyond its
                           leadoff, set by chipsets that implement a DRAM burst timing
                           register; charged by the REP LODS loops per line read. */
int cpu_isa_speed;
int cpu_pci_speed;
int cpu_isa_pci_div;
int cpu_agp_speed;
int cpu_alt_reset;

int cpu_dyn_accurate_fpu_env;
int cpu_dyn_block_link = 1;
int cpu_override;
int cpu_multi;
int cpu_override_interpreter;
int cpu_legacy_808x;

/* Board-supplied control of a stoppable CPU clock. Consulted only for the
 * 80C88, the only supported part with a static clock that can be halted and
 * resumed without losing state. */
int (*cpu_clock_stop_query)(void) = NULL;

/* An 8087's or 80187's error output, when the board routes it to a 8259 */
void (*fpu_int_line)(int level) = NULL;

void
fpu_int_set(int level)
{
    if (fpu_int_line != NULL)
        fpu_int_line(level);
    else
        nmi = level;
}

uint64_t tsc = 0;

double cpu_dmulti;
double cpu_busspeed;

/* Table for FXTRACT. */
double exp_pow_table[0x800];

static void    cpu_write(uint16_t addr, uint8_t val, void *priv);
static uint8_t cpu_read(uint16_t addr, void *priv);

#ifdef ENABLE_CPU_LOG
int cpu_do_log = ENABLE_CPU_LOG;

void
cpu_log(const char *fmt, ...)
{
    va_list ap;

    if (cpu_do_log) {
        va_start(ap, fmt);
        pclog_ex(fmt, ap);
        va_end(ap);
    }
}
#else
#    define cpu_log(fmt, ...)
#endif

int
cpu_has_feature(int feature)
{
    return cpu_features & feature;
}

/* Speed of an XT-class CPU while it is slowed down. */
#define CPU_XT_SLOW_SPEED 4772728

static CPU        cpu_slowed;             /* the CPU's table entry at a reduced clock */
static int        cpu_turbo         = 1;  /* turbo state set by the guest */
static int        cpu_clock_divider = 1;  /* clock divider set by the guest */
static int        cpu_turbo_pressed = 1;  /* state of the turbo button in effect */
static ATOMIC_INT cpu_turbo_button  = 1;  /* state of the turbo button, set by the UI thread */

/* The clock the board runs a CPU table entry at: its rated clock, unless the
   machine runs it off it (machine_pc98_cpu_board_speed()). */
static uint32_t
cpu_board_speed(const cpu_family_t *family, const CPU *c)
{
    const uint32_t board = machine_pc98_cpu_board_speed(machine, family->internal_name, c->rspeed, c->multi);

    return board ? board : c->rspeed;
}

/* Point cpu_s at the current CPU, or at a copy of it with a different clock
   if the board runs it off its rated clock, or the guest or the turbo button
   slows it down. */
static void
cpu_select_clock(void)
{
    const CPU *base  = &cpu_f->cpus[cpu_effective];
    uint32_t   speed = cpu_board_speed(cpu_f, base) / cpu_clock_divider;

    if ((base->cpu_type < CPU_286) && (!cpu_turbo || !cpu_turbo_pressed) && (speed > CPU_XT_SLOW_SPEED))
        speed = CPU_XT_SLOW_SPEED;

    if (speed == base->rspeed)
        cpu_s = (CPU *) base;
    else {
        cpu_slowed        = *base;
        cpu_slowed.rspeed = speed;
        cpu_s             = &cpu_slowed;
    }
}

/* Apply a change of the turbo state or the clock divider. Unlike cpu_set(),
   this leaves the state of the CPU alone. */
static void
cpu_update_clock(void)
{
    if ((cpu_f == NULL) || (cpu_s == NULL))
        return;

    const uint32_t old_speed = cpu_s->rspeed;

    cpu_select_clock();

    if (cpu_s->rspeed == old_speed)
        return;

    if (cpu_s->multi)
        cpu_busspeed = cpu_s->rspeed / cpu_s->multi;
    else
        cpu_busspeed = cpu_s->rspeed;

    cpu_update_waitstates();

    cpu_set_pci_speed(0);
    cpu_set_agp_speed(0);
    /* Last, as this updates everything that is timed from the CPU clock. */
    cpu_set_isa_speed(0);
}

/* Back to full speed, for a hard reset: the machine is set up for the speed
   of its CPU. cpu_turbo_button_process() then applies the button again. */
void
cpu_reset_clock(void)
{
    cpu_turbo_pressed = 1;
    cpu_turbo         = 1;
    cpu_clock_divider = 1;
}

/* The guest's turbo control: 0 runs an XT-class CPU at 4.77 MHz. */
void
cpu_set_turbo(int turbo)
{
    turbo = !!turbo;

    if (cpu_turbo != turbo) {
        cpu_turbo = turbo;
        cpu_update_clock();
    }
}

/* Run the CPU at a fraction of its clock. */
void
cpu_set_clock_divider(int divider)
{
    if (divider < 1)
        divider = 1;

    if (cpu_clock_divider != divider) {
        cpu_clock_divider = divider;
        cpu_update_clock();
    }
}

/* Whether the turbo button has something to slow down: a PC or XT class
   machine with a CPU faster than 4.77 MHz. The 80186 and 80188 are left out,
   as their integrated peripherals run from the CPU clock. */
int
cpu_turbo_button_available(void)
{
    if ((cpu_f == NULL) || (cpu_f->package & CPU_PKG_186) || machine_has_bus(machine, MACHINE_BUS_CBUS) ||
        (machines[machine].init == machine_xt_ibm5550_init))
        return 0;

    return (cpu_f->cpus[cpu].cpu_type < CPU_286) && (cpu_f->cpus[cpu].rspeed > CPU_XT_SLOW_SPEED);
}

int
cpu_turbo_button_get(void)
{
    return cpu_turbo_button;
}

/* Any thread; cpu_turbo_button_process() applies it. */
void
cpu_turbo_button_set(int turbo)
{
    cpu_turbo_button = !!turbo;
}

/* Follow the turbo button; called on the CPU thread between blocks. */
void
cpu_turbo_button_process(void)
{
    const int pressed = cpu_turbo_button || !cpu_turbo_button_available();

    if (cpu_turbo_pressed != pressed) {
        cpu_turbo_pressed = pressed;
        cpu_update_clock();
    }
}

void
cpu_dynamic_switch(int new_cpu)
{
    int c;

    if (cpu_effective == new_cpu)
        return;

    c   = cpu;
    cpu = new_cpu;
    cpu_set();
    pc_speed_changed();
    cpu = c;
}

/* Whether a soft reset (the INIT pin) leaves the FPU, the MSRs and the
   caches as they were: the P54C and P55C (Pentium Vol. 3, 16.2), and the
   P6 family, "during an INIT, the internal caches, MSRs, MTRRs, and FPU
   state are left unchanged" (SDM 1999 vol. 3, 8.1). */
int
cpu_init_keeps_state(void)
{
    return cpu_is_p5() || (cpu_isintel && is_p6);
}

/* Whether a soft reset (the keyboard controller's reset pulse, port 92h, a
   shutdown) leaves the FPU as it was, as the books give it:
   - a 287 or 387 beside the CPU: on the IBM PC AT the reset pulse and a
     shutdown reach only the CPU's RESET pin, the coprocessor is reset by
     the system reset and an OUT to port F1h (IBM PC AT Technical
     Reference, Mar 1986, pp. 1-53
     and 2-4, and the planar schematic, sheets 1, 3 and 22);
   - the Intel486 family: with no self-test (BIST) at RESET "the floating
     point registers are unchanged" (Intel486 DX data sheet, Oct 1992,
     section 6.5 and Table 6.2; Intel486 family data book, Jan 1995,
     Table 9-10), an Intel487 SX included;
   - the Am486DX family: the same words and table (Am486DX/DX2 Hardware
     Reference Manual, 1993, pp. 6-16 and 6-17, Table 6-2); the Enhanced
     Am486 and the Am5x86 keep the floating-point registers on SRESET too
     (Enhanced Am486 data sheet, Mar 1996, section 6);
   - the K5, K6 and K6-2: INIT preserves the floating-point state (AMD-K5
     TRM 18524C, INIT; AMD-K6 data sheet 20695E, Table 28 note 3; AMD-K6-2
     data sheet 21850, Table 32 note 3);
   - the P54C, P55C and the P6 family: INIT (cpu_init_keeps_state);
   - the Pentium OverDrive (P24T): a board built for it ties its INIT to
     the SRESET pin (Intel OverDrive Processors 290436-006, Table B-4), and
     INIT leaves the floating point registers; a RESET without self-test
     does not alter them either (Pentium OverDrive data sheet 290544-001,
     8.2 and Table 8-2);
   - the Cyrix 6x86, 6x86L, 6x86MX and MII: the socket's INIT pin is their
     WM_RST, and "WM_RST does not change the state of the configuration
     registers, the on-chip cache, the write buffers and the FPU registers"
     (6x86 data book, pp. 3-6 and 3-9; 6x86MX data book, pp. 3-6 and 3-9;
     MII data book, Feb 1999, pp. 3-6 and 3-9); for the 6x86L, Application
     Note 102, May 1997, pin AA33 and 3.3: "the floating point registers
     remain unchanged";
   - the VIA Cyrix III (Samuel): INIT# "resets integer registers and does
     not affect internal cache or floating point registers" (VIA Cyrix III
     Processor Datasheet, Nov 2000, v1.2, pin descriptions).
   The others keep the reset the soft FPU has always given them: the CPUs
   for which no book at hand gives the FPU state after a soft reset (Cyrix
   486 and 5x86, the IDT WinChip, IBM's 486s, the ST STPC, the RapidCAD,
   the K6-2+ and K6-III). */
int
cpu_soft_reset_keeps_fpu(void)
{
    if (cpu_init_keeps_state() || (fpu_type == FPU_487SX))
        return 1;
    if (fpu_type != FPU_INTERNAL)
        return 1;
    if (cpu_s == NULL)
        return 0;

    switch (cpu_s->cpu_type) {
        case CPU_i486DX:
        case CPU_i486DX_SLENH:
        case CPU_Am486DX:
        case CPU_Am486DXL:
        case CPU_ENH_Am486DX:
        case CPU_P24T:
        case CPU_K5:
        case CPU_5K86:
        case CPU_K6:
        case CPU_K6_2:
        case CPU_K6_2C:
        case CPU_Cx6x86:
        case CPU_Cx6x86L:
        case CPU_Cx6x86MX:
        case CPU_CYRIX3S:
            return 1;
        default:
            return 0;
    }
}

/* The reset signature in EDX, for a soft reset's caller. A 386 or later
   gets it from reset_common() once the reset is done, which for a deferred
   or held one is later than its caller; the books of the 8086 and the 286
   give no DX after RESET (80286 and 80287 PRM, 1987, Table 5-3), and theirs
   is still written here. */
void
cpu_set_edx(void)
{
    if (!is386)
        EDX = cpu_s->edx_reset;
}

cpu_family_t *
cpu_get_family(const char *internal_name)
{
    int c = 0;

    while (cpu_families[c].package) {
        if (!strcmp(internal_name, cpu_families[c].internal_name))
            return (cpu_family_t *) &cpu_families[c];
        c++;
    }

    return NULL;
}

static int
cpu_is_486_upgrade(const cpu_family_t *cpu_family, const CPU *cpu_entry)
{
    const char *family   = cpu_family->internal_name;
    const int   intel_sx = !strcmp(family, "i486sx") && cpu_entry->cpu_type == CPU_i486SX;
    const int   intel_dx = (!strcmp(family, "i486dx") || !strcmp(family, "i486dx2")) && cpu_entry->cpu_type == CPU_i486DX;
    /* Intel DX4 uses the SL-enhanced core in the catalogue. Admit
       that requested family, but not the other enhanced families. */
    const int      intel_dx4        = !strcmp(family, "idx4") && cpu_entry->cpu_type == CPU_i486DX_SLENH;
    const int      amd_sx           = !strcmp(family, "am486sx") && cpu_entry->cpu_type == CPU_Am486SX;
    const int      amd_dx           = (!strcmp(family, "am486dx") || !strcmp(family, "am486dx2") || !strcmp(family, "am486dx4")) && cpu_entry->cpu_type == CPU_Am486DX;
    const double   expected_multi   = (intel_dx4 || !strcmp(family, "am486dx4")) ? 3.0
                                    : (!strcmp(family, "i486dx2") || !strcmp(family, "am486dx2")) ? 2.0
                                                                                                  : 1.0;
    const uint32_t expected_package = !strcmp(family, "am486dx4") ? CPU_PKG_SOCKET3 : CPU_PKG_SOCKET1;

    return (intel_sx || intel_dx || intel_dx4 || amd_sx || amd_dx) && (cpu_family->package & expected_package) && cpu_entry->multi == expected_multi && cpu_entry->rspeed >= 16000000 && cpu_entry->rspeed <= 100000000;
}

uint8_t
cpu_is_eligible(const cpu_family_t *cpu_family, int cpu, int machine)
{
    const machine_t *machine_s = &machines[machine];
    const CPU       *cpu_entry     = &cpu_family->cpus[cpu];
    uint32_t         packages;
    uint32_t         bus_speed;
    uint8_t          i;
    double           multi;

    /* Native PC-98 choices stay bounded even under full override. */
    const int allow_override = !(machine_s->bus_flags & MACHINE_PC98);

    /* The VX has only 8 and 10 MHz clocks. The usual bus tolerance would
       also admit the 9.54 MHz V30. */
    if (machine_s->init == machine_pc9801vx_init && ((cpu_entry->rspeed != 8000000 && cpu_entry->rspeed != 10000000) || cpu_entry->multi != 1.0))
        return 0;

    /* The EC 1834 runs its K1810WM86 at 4.9152 MHz. The bus tolerance can't
       tell that from the Mazovia 1016's 4.77 MHz. */
    if ((cpu_family->package & CPU_PKG_8086_MAZOVIA) &&
        ((machine_s->init == machine_xt_ec1834_init) != (cpu_entry->rspeed == 4915200)))
        return 0;

    if (machine_s->init == machine_pc9801da_init) {
        const device_t *cfg_device = machine_get_device(machine);
        const int       upgraded   = cfg_device && config_get_int(cfg_device->name, "skip_timer_checks", 0);

        /* Keep the DA's 486 upgrade path gated by the same option as before;
           386SX and SX-package upgrades are excluded by the machine table. */
        if (upgraded && cpu_is_486_upgrade(cpu_family, cpu_entry))
            return 1;
    }

    if (machine_s->init == machine_pc9801bx4_init) {
        /* NEC's BX4/U2 has DX2-66; Intel DX4-100 is its documented ODP, and
         * the 83 MHz Pentium OverDrive (P24T) matches its 33 MHz bus.
         * Do not expose other Socket 3 CPUs merely because their package fits. */
        const int dx2          = (!strcmp(cpu_family->internal_name, "i486dx2") || !strcmp(cpu_family->internal_name, "i486dx2_slenh")) && cpu_entry->rspeed == 66666666 && cpu_entry->multi == 2.0;
        const int dx4          = !strcmp(cpu_family->internal_name, "idx4") && cpu_entry->rspeed == 100000000 && cpu_entry->multi == 3.0;
        const int pentium_p24t = !strcmp(cpu_family->internal_name, "pentium_p24t") && (cpu_entry->rspeed == 62500000 || cpu_entry->rspeed == 83333333) && cpu_entry->multi == 2.5;
        if (!(dx2 || dx4 || pentium_p24t))
            return 0;
    }

    if (machine_s->init == machine_pc9821xe10_init) {
        /* The measured PC-9821Xe10's CPU is an Am486DX4 (reset signature
         * 0432h, no CPUID), which the firmware's 063Dh strap turns into a
         * DX4 at 100 MHz. */
        const int idx4 = !strcmp(cpu_family->internal_name, "idx4") && cpu_entry->rspeed == 100000000 && cpu_entry->multi == 3.0;
        const int am486dx4 = !strcmp(cpu_family->internal_name, "am486dx4") && cpu_entry->rspeed == 100000000 && cpu_entry->multi == 3.0;
        const int pentium_p24t = !strcmp(cpu_family->internal_name, "pentium_p24t") && cpu_entry->rspeed == 83333333 && cpu_entry->multi == 2.5;
        if (!(idx4 || am486dx4 || pentium_p24t))
            return 0;
    }

    if (machine_s->init == machine_pc9821an_init) {
        /* The PC-9821An runs a 60 MHz bus and a 1.5x multiplier strap, with no
         * board setting for either: a faster P54C dropped in still runs at
         * 90 MHz.  Its 296-hole socket takes no 320-pin OverDrive.  These drop
         * in: the stock P90, the IDT WinChip C6 and WinChip 2, which read the
         * 1.5x strap as 4x (240 MHz; Asset Core's AC98D-240An sold the
         * WinChip 2 for the An), and the AMD K5 PR90 (SSA/5) and PR120
         * (5k86), which run at 90 MHz on it; an An owner reports booting a K5.
         * Owners also fitted these on interposers, offered as 86Box offers
         * slotkets: a P54C 120 or 150, or a K5 PR150 (105 MHz, 1.75x), on a
         * multiplier interposer (MTC-40001), and a Cyrix 6x86 PR150+
         * (120 MHz) on an A20 interposer (MTSA-M1T, PK-686P125).  Upgrades
         * needing CPU speeds 86Box has no 60 MHz entry for are not offered. */
        const int p54c = !strcmp(cpu_family->internal_name, "pentium_p54c") &&
                         (((cpu_entry->rspeed == 90000000) && (cpu_entry->multi == 1.5)) ||
                          ((cpu_entry->rspeed == 120000000) && (cpu_entry->multi == 2.0)) ||
                          ((cpu_entry->rspeed == 150000000) && (cpu_entry->multi == 2.5)));
        const int wc   = (!strcmp(cpu_family->internal_name, "winchip") || !strcmp(cpu_family->internal_name, "winchip2")) &&
                         cpu_entry->rspeed == 240000000 && cpu_entry->multi == 4.0;
        const int k5   = (!strcmp(cpu_family->internal_name, "k5_ssa5") || !strcmp(cpu_family->internal_name, "k5_5k86")) &&
                         (((cpu_entry->rspeed == 90000000) && (cpu_entry->multi == 1.5)) ||
                          ((cpu_entry->rspeed == 105000000) && (cpu_entry->multi == 1.75)));
        const int cx   = !strcmp(cpu_family->internal_name, "cx6x86") && cpu_entry->rspeed == 120000000 && cpu_entry->multi == 2.0;
        /* 66 MHz parts on interposers, run at 60 MHz times their multiplier
         * (cpu_select_clock()); the interposer supplies their voltage. */
        if (machine_pc98_cpu_board_speed(machine, cpu_family->internal_name, cpu_entry->rspeed, cpu_entry->multi))
            return 1;
        if (!(p54c || wc || k5 || cx))
            return 0;
    }

    /* Full override. */
    if (allow_override && cpu_override > 1)
        return 1;

    /* Add implicit CPU package compatibility. */
    packages = machine_s->cpu.package;
    if (packages & CPU_PKG_SOCKET3)
        packages |= CPU_PKG_SOCKET1;
    else if (packages & CPU_PKG_SLOT1)
        packages |= CPU_PKG_SOCKET370 | CPU_PKG_SOCKET8;

    /* Package type. */
    if (!(cpu_family->package & packages))
        return 0;

    /* Partial override. */
    if (allow_override && cpu_override)
        return 1;

    /* Cyrix 6x86MX on the NuPRO 592. */
    if (((cpu_entry->cyrix_id & 0xff00) == 0x0400) && (machine_s->init == machine_at_nupro592_init))
        return 0;

    /* Hardwired multipliers on Cobalt machines. */
    if ((machine_s->init == machine_at_cobalt3k_init) && (cpu_entry->multi != machine_s->cpu.min_multi) && (cpu_entry->multi != machine_s->cpu.max_multi))
        return 0;

    /* Tandy VIS only shipped with 12 MHz 286. */
    if ((machine_s->init == machine_at_tandy_vis_init) && (cpu_entry->rspeed != 12500000))
        return 0;

    /* Check CPU blocklist. */
    if (machine_s->cpu.block) {
        i = 0;

        while (machine_s->cpu.block[i]) {
            if (machine_s->cpu.block[i++] == cpu_entry->cpu_type)
                return 0;
        }
    }

    bus_speed = cpu_entry->rspeed / cpu_entry->multi;

    /* Require a documented bus limit for overclocked Pentium OverDrive profiles. */
    if ((cpu_entry->cpu_type == CPU_P24T) && (cpu_entry->rspeed > 83333333) &&
        (bus_speed > machine_s->cpu.max_bus))
        return 0;

    /* Minimum bus speed with ~0.84 MHz (for 8086) tolerance. */
    if (machine_s->cpu.min_bus && (bus_speed < (machine_s->cpu.min_bus - 840907)))
        return 0;

    /* Maximum bus speed with ~0.84 MHz (for 8086) tolerance. */
    if (machine_s->cpu.max_bus && (bus_speed > (machine_s->cpu.max_bus + 840907)))
        return 0;

    /* Minimum voltage with 0.1V tolerance. */
    if (machine_s->cpu.min_voltage && (cpu_entry->voltage < (machine_s->cpu.min_voltage - 100)))
        return 0;

    /* Maximum voltage with 0.1V tolerance. */
    if (machine_s->cpu.max_voltage && (cpu_entry->voltage > (machine_s->cpu.max_voltage + 100)))
        return 0;

    /* Account for CPUs which use a different internal multiplier than specified by jumpers. */
    multi = cpu_entry->multi;

    /* Don't care about multiplier compatibility on fixed multiplier CPUs. */
    if (cpu_entry->cpu_flags & CPU_FIXED_MULTIPLIER)
        return 1;
    else if (cpu_family->package & CPU_PKG_SOCKET5_7) {
        if ((multi == 1.5) && (cpu_entry->cpu_type == CPU_5K86) && (machine_s->cpu.min_multi > 1.5)) /* K5 5k86 */
            multi = 2.0;
        else if (multi == 1.75) /* K5 5k86 */
            multi = 2.5;
        else if (multi == 2.0) {
            if (cpu_entry->cpu_type == CPU_5K86) /* K5 5k86 */
                multi = 3.0;
            /* K6-2+ / K6-3+ */
            else if ((cpu_entry->cpu_type == CPU_K6_2P) || (cpu_entry->cpu_type == CPU_K6_3P))
                multi = 2.5;
            else if (((cpu_entry->cpu_type == CPU_WINCHIP) || (cpu_entry->cpu_type == CPU_WINCHIP2)) && (machine_s->cpu.min_multi > 2.0)) /* WinChip (2) */
                multi = 2.5;
        } else if (multi == (7.0 / 3.0)) /* WinChip 2A - 2.33x */
            multi = 5.0;
        else if (multi == (8.0 / 3.0)) /* WinChip 2A - 2.66x */
            multi = 5.5;
        else if ((multi == 3.0) && (cpu_entry->cpu_type == CPU_Cx6x86 || cpu_entry->cpu_type == CPU_Cx6x86L)) /* 6x86(L) */
            multi = 1.5;
        else if (multi == (10.0 / 3.0)) /* WinChip 2A - 3.33x */
            multi = 2.0;
        else if (multi == 3.5) /* standard set by the Pentium MMX */
            multi = 1.5;
        else if (multi == 4.0) {
            /* WinChip (2) */
            if ((cpu_entry->cpu_type == CPU_WINCHIP) || (cpu_entry->cpu_type == CPU_WINCHIP2)) {
                if (machine_s->cpu.min_multi >= 1.5)
                    multi = 1.5;
                else if (machine_s->cpu.min_multi >= 3.5)
                    multi = 3.5;
                else if (machine_s->cpu.min_multi >= 4.5)
                    multi = 4.5;
            } else if ((cpu_entry->cpu_type == CPU_Cx6x86) || (cpu_entry->cpu_type == CPU_Cx6x86L)) /* 6x86(L) */
                multi = 3.0;
        } else if ((multi == 5.0) && ((cpu_entry->cpu_type == CPU_WINCHIP) || (cpu_entry->cpu_type == CPU_WINCHIP2)) && (machine_s->cpu.min_multi > 5.0)) /* WinChip (2) */
            multi = 5.5;
        else if (multi == 6.0) /* K6-2(+) / K6-3(+) */
            multi = 2.0;
    }

    /* Minimum multiplier, */
    if (multi < machine_s->cpu.min_multi)
        return 0;

    /* Maximum multiplier. */
    if (machine_s->cpu.max_multi && (multi > machine_s->cpu.max_multi))
        return 0;

    return 1;
}

uint8_t
cpu_family_is_eligible(const cpu_family_t *cpu_family, int machine)
{
    int c = 0;

    while (cpu_family->cpus[c].cpu_type) {
        if (cpu_is_eligible(cpu_family, c, machine))
            return 1;
        c++;
    }

    return 0;
}

static uint32_t
cpu_machine_base_package(int machine)
{
    switch (machines[machine].type) {
        case MACHINE_TYPE_8088:
            return CPU_PKG_8088 | CPU_PKG_80C88 | CPU_PKG_8088_EUROPC | CPU_PKG_8088_VTECH;
        case MACHINE_TYPE_8086:
            return CPU_PKG_8086 | CPU_PKG_8086_MAZOVIA | CPU_PKG_8086_VTECH;
        case MACHINE_TYPE_186:
            return CPU_PKG_186 | CPU_PKG_188;
        case MACHINE_TYPE_286:
            return CPU_PKG_286;
        case MACHINE_TYPE_386SX:
            return CPU_PKG_386SX;
        case MACHINE_TYPE_386EX:
            return CPU_PKG_386EX;
        case MACHINE_TYPE_M6117:
            return CPU_PKG_M6117;
        case MACHINE_TYPE_486SLC:
            return CPU_PKG_486SLC_IBM | CPU_PKG_486SLC;
        case MACHINE_TYPE_386DX:
        case MACHINE_TYPE_386DX_486:
            return CPU_PKG_386DX | CPU_PKG_386DX_DESKPRO386;
        case MACHINE_TYPE_SLOT1:
        case MACHINE_TYPE_SLOT1_2:
        case MACHINE_TYPE_SLOT1_370:
            return CPU_PKG_SLOT1;
        default:
            return machines[machine].cpu.package;
    }
}

/* True when the family belongs to the machine's base series, which is derived
   from its machine type. A machine may also accept later families (e.g. a V30
   on a 286 PC-9801VX), but default selection starts from the base series. */
uint8_t
cpu_family_is_base(const cpu_family_t *cpu_family, int machine)
{
    const uint32_t packages = machines[machine].cpu.package;
    const uint32_t base     = cpu_machine_base_package(machine);

    return (cpu_family->package & packages) && (cpu_family->package & base);
}

void
SF_FPU_reset(void)
{
    if (fpu_type != FPU_NONE) {
        fpu_state.tag = 0x5555;
        fpu_state.cwd = 0x0040;
        fpu_state.swd = 0;
        fpu_state.tos = 0;
        fpu_state.foo = 0;
        fpu_state.fip = 0;
        fpu_state.fcs = 0;
        fpu_state.fds = 0;
        fpu_state.fdp = 0;
        memset(fpu_state.st_space, 0, sizeof(floatx80) * 8);
    }
}

void
cpu_set(void)
{
    cpu_mmu_init_bsp();
    x86_init_mod1_tables(cpu_cur);

    if (cpu_f == NULL)
        return;

    fpu_irq = machine_has_bus(machine, MACHINE_BUS_CBUS) ? 8 : 13;

    cpu_pc98_hooks_update();

    if (machines[machine].init != machine_ibmxt_inboard386_init) {
        io_waitstates     = 0;
        reg_op_waitstates = 0;
    }

    cpu_inited = 1;
    cpu_lapic_reset_all();
    /* Register callbacks after CPU-owned reset so LAPIC sees a coherent owner. */
    lapic_set_index_source(cpu_lapic_index_source);

    /* A previous machine's routing must not outlive it. */
    fpu_int_line = NULL;

    cpu_effective = cpu;
    cpu_select_clock();

    soft_reset_pci    = 0;
    soft_reset_387    = 0;
    cpu_init          = 0;

    cpu_alt_reset     = 0;
    unmask_a20_in_smm = 0;

    CPUID       = cpu_s->cpuid_model;
    is80c88     = (cpu_s->cpu_type == CPU_80C88);
    is8086      = (cpu_s->cpu_type > CPU_8088) && !is80c88 && (cpu_s->cpu_type != CPU_V20) && (cpu_s->cpu_type != CPU_188);
    is_mazovia  = (cpu_s->cpu_type == CPU_8086_MAZOVIA);
    cpu_is_nec      = (cpu_s->cpu_type == CPU_V20) || (cpu_s->cpu_type == CPU_V30);
    is186       = (cpu_s->cpu_type == CPU_186) || (cpu_s->cpu_type == CPU_188) || (cpu_s->cpu_type == CPU_V20) || (cpu_s->cpu_type == CPU_V30);
    is286       = (cpu_s->cpu_type >= CPU_286);
    is386       = (cpu_s->cpu_type >= CPU_386SX);
    israpidcad  = (cpu_s->cpu_type == CPU_RAPIDCAD);
    isibm486    = (cpu_s->cpu_type == CPU_IBM386SLC) || (cpu_s->cpu_type == CPU_IBM486SLC) || (cpu_s->cpu_type == CPU_IBM486BL);
    is486       = (cpu_s->cpu_type >= CPU_RAPIDCAD);
    is_am486    = (cpu_s->cpu_type == CPU_ENH_Am486DX);
    is_am486dxl = (cpu_s->cpu_type == CPU_Am486DXL);

    is6117  = !strcmp(cpu_f->manufacturer, "ALi");
    is386ex = (cpu_f->package == CPU_PKG_386EX);

    /* Far RET tests the return EIP against the new CS limit (#GP(0)) only on
       the processors whose own manuals state that test. The 1997 Intel
       Architecture manual vol. 2 p. 3-409, the Pentium Pro manual vol. 2
       p. 11-337 and the 1999 one p. 3-610 also test the 16-bit form's IP
       against the CS limit in real and virtual 8086 mode, before CS is
       popped. */
    switch (cpu_s->cpu_type) {
        case CPU_286:
        case CPU_386DX:
        case CPU_i486SX:
        case CPU_Am486SX:
        case CPU_i486DX:
        case CPU_Am486DX:
        case CPU_Am486DXL:
        case CPU_i486SX_SLENH:
        case CPU_i486DX_SLENH:
        case CPU_ENH_Am486DX:
        case CPU_P24T:
        case CPU_PENTIUM:
        case CPU_Cx6x86:
        case CPU_Cx6x86MX:
        case CPU_Cx6x86L:
        case CPU_CxGX1:
            retf_checks_eip_limit = RETF_EIP_TEST_PMODE;
            break;
        case CPU_PENTIUMMMX:
        case CPU_PENTIUMPRO:
        case CPU_PENTIUM2:
        case CPU_PENTIUM2D:
            retf_checks_eip_limit = RETF_EIP_TEST_ALL_MODES;
            break;
        case CPU_386SX:
            retf_checks_eip_limit = is6117 ? RETF_EIP_TEST_NONE : RETF_EIP_TEST_PMODE;
            break;
        case CPU_486SLC:
        case CPU_486DLC:
            /* Not the clock-doubled Cx486SRx2 / DRx2 (DIR0 06h / 07h). */
            retf_checks_eip_limit = (cpu_s->cyrix_id <= 0x0001) ? RETF_EIP_TEST_PMODE : RETF_EIP_TEST_NONE;
            break;
        default:
            retf_checks_eip_limit = RETF_EIP_TEST_NONE;
            break;
    }

    /* Protected mode far RET tests the stack items it pops against the SS
       limits (#SS(0)) only on the processors whose own manuals give the
       place of that test among the other checks. */
    switch (cpu_s->cpu_type) {
        case CPU_386SX:
        case CPU_386DX:
            /* Not the Am386 or the M6117. */
            retf_stack_test = !strcmp(cpu_f->manufacturer, "Intel") ? RETF_STACK_TEST_FRAME_FIRST : RETF_STACK_TEST_NONE;
            break;
        case CPU_286:
        case CPU_i486SX:
        case CPU_Am486SX:
        case CPU_i486DX:
        case CPU_Am486DX:
        case CPU_Am486DXL:
        case CPU_i486SX_SLENH:
        case CPU_i486DX_SLENH:
        case CPU_ENH_Am486DX:
        case CPU_P24T:
        case CPU_PENTIUM:
            retf_stack_test = RETF_STACK_TEST_FRAME_FIRST;
            break;
        case CPU_PENTIUMMMX:
        case CPU_PENTIUMPRO:
        case CPU_PENTIUM2:
        case CPU_PENTIUM2D:
            retf_stack_test = RETF_STACK_TEST_CS_FIRST;
            break;
        default:
            retf_stack_test = RETF_STACK_TEST_NONE;
            break;
    }

    /* Far CALL to a code segment tests the room for the whole return
       address (#SS(0)) before anything is written, only on the processors
       whose own manuals list that test: 80286 PRM p. B-24, 386DX PRM
       p. 17-42, i486 PRM p. 26-46, Am486 Software User's Manual p. 2-21 and
       Pentium manual (1995) p. 25-52 in protected mode; the 1997 Intel
       Architecture manual vol. 2 p. 3-42 and the 1999 one p. 3-57 in real
       and virtual 8086 mode as well. */
    switch (cpu_s->cpu_type) {
        case CPU_386SX:
        case CPU_386DX:
            /* Not the Am386 or the M6117. */
            call_far_stack_test = !strcmp(cpu_f->manufacturer, "Intel") ? CALL_FAR_TEST_PMODE : CALL_FAR_TEST_NONE;
            break;
        case CPU_286:
        case CPU_i486SX:
        case CPU_Am486SX:
        case CPU_i486DX:
        case CPU_Am486DX:
        case CPU_Am486DXL:
        case CPU_i486SX_SLENH:
        case CPU_i486DX_SLENH:
        case CPU_ENH_Am486DX:
        case CPU_P24T:
        case CPU_PENTIUM:
            call_far_stack_test = CALL_FAR_TEST_PMODE;
            break;
        case CPU_PENTIUMMMX:
        case CPU_PENTIUMPRO:
        case CPU_PENTIUM2:
        case CPU_PENTIUM2D:
            call_far_stack_test = CALL_FAR_TEST_ALL_MODES;
            break;
        default:
            call_far_stack_test = CALL_FAR_TEST_NONE;
            break;
    }

    /* Far CALL to a code segment tests the target offset against the limit
       of the new code segment (#GP(0)) before CS is loaded, only on the
       processors whose own manuals state that fault: the pages above, and
       note r of the instruction summary in the Am386 data book (1992), the
       Cx486SLC and Cx486DLC data sheets, the 6x86 data book p. 6-28, the
       6x86MX and M II data books and the MediaGX MMX data book. */
    switch (cpu_s->cpu_type) {
        case CPU_286:
        case CPU_386DX:
        case CPU_i486SX:
        case CPU_Am486SX:
        case CPU_i486DX:
        case CPU_Am486DX:
        case CPU_Am486DXL:
        case CPU_i486SX_SLENH:
        case CPU_i486DX_SLENH:
        case CPU_ENH_Am486DX:
        case CPU_P24T:
        case CPU_PENTIUM:
        case CPU_Cx6x86:
        case CPU_Cx6x86MX:
        case CPU_Cx6x86L:
        case CPU_CxGX1:
            call_far_checks_eip_limit = CALL_FAR_TEST_PMODE;
            break;
        case CPU_386SX:
            call_far_checks_eip_limit = is6117 ? CALL_FAR_TEST_NONE : CALL_FAR_TEST_PMODE;
            break;
        case CPU_486SLC:
        case CPU_486DLC:
            /* Not the clock-doubled Cx486SRx2 / DRx2 (DIR0 06h / 07h). */
            call_far_checks_eip_limit = (cpu_s->cyrix_id <= 0x0001) ? CALL_FAR_TEST_PMODE : CALL_FAR_TEST_NONE;
            break;
        case CPU_PENTIUMMMX:
        case CPU_PENTIUMPRO:
        case CPU_PENTIUM2:
        case CPU_PENTIUM2D:
            call_far_checks_eip_limit = CALL_FAR_TEST_ALL_MODES;
            break;
        default:
            call_far_checks_eip_limit = CALL_FAR_TEST_NONE;
            break;
    }

    /* A faulting push of an inner-level interrupt frame puts the stack of
       the interrupted program back, and a virtual 8086 mode program keeps
       DS, ES, FS and GS, only on the processors whose own manuals state
       that a fault leaves the state from before the faulting instruction:
       386DX PRM p. 9-2, 386SX PRM chapter 9 (the 386EX manual refers to
       it), i486 PRM p. 9-2, Pentium manual (1995) vol. 3 p. 14-2 (the
       P24T manual refers to it), the 1997 Intel Architecture manual vol. 3
       section 5.3 and the 1999 one p. 5-4, Am386 data book (1992) p. 33,
       Am486 Software User's Manual p. A-4, AMD-K5 Technical Reference
       Manual p. 5-12, Cx486SLC and Cx486DLC data sheets p. 2-39, and the
       instruction restart text of the 6x86, 6x86MX, M II and MediaGX MMX
       data books. */
    switch (cpu_s->cpu_type) {
        case CPU_386DX:
        case CPU_i486SX:
        case CPU_Am486SX:
        case CPU_i486DX:
        case CPU_Am486DX:
        case CPU_Am486DXL:
        case CPU_i486SX_SLENH:
        case CPU_i486DX_SLENH:
        case CPU_ENH_Am486DX:
        case CPU_P24T:
        case CPU_PENTIUM:
        case CPU_PENTIUMMMX:
        case CPU_Cx6x86:
        case CPU_Cx6x86MX:
        case CPU_Cx6x86L:
        case CPU_CxGX1:
        case CPU_K5:
        case CPU_5K86:
        case CPU_PENTIUMPRO:
        case CPU_PENTIUM2:
        case CPU_PENTIUM2D:
            int_frame_fault_restores = 1;
            break;
        case CPU_386SX:
            /* Not the M6117. */
            int_frame_fault_restores = !is6117;
            break;
        case CPU_486SLC:
        case CPU_486DLC:
            /* Not the clock-doubled Cx486SRx2 / DRx2 (DIR0 06h / 07h). */
            int_frame_fault_restores = (cpu_s->cyrix_id <= 0x0001);
            break;
        default:
            int_frame_fault_restores = 0;
            break;
    }

    /* A fault in a CALL through a call gate to a more privileged level, after
       the new CS, stack and CPL are loaded (the parameter copy or a push),
       puts back the caller's CS, stack and CPL, only on the Intel processors
       whose own manuals give both the order and that a fault leaves the
       state from before the instruction: the 80286 PRM (pp. 9-9, 9-10, B-24,
       7-20), the 386DX PRM (pp. 9-2, 17-43), the i486 PRM (pp. 9-2, 26-47),
       the Pentium manual (1995) vol. 3 (pp. 14-2, 25-53), the Pentium Pro
       manual vol. 3 p. 5-4 and the 1999 Intel Architecture manual vol. 2
       (pp. 3-59, 3-60). Every other processor puts back the selectors
       alone. */
    switch (cpu_s->cpu_type) {
        case CPU_286:
        case CPU_386SX:
        case CPU_386DX:
        case CPU_i486SX:
        case CPU_i486DX:
        case CPU_i486SX_SLENH:
        case CPU_i486DX_SLENH:
        case CPU_P24T:
        case CPU_PENTIUM:
        case CPU_PENTIUMMMX:
        case CPU_PENTIUMPRO:
        case CPU_PENTIUM2:
        case CPU_PENTIUM2D:
            /* Not the Am386, the M6117 or another maker's 286. */
            call_gate_fault_restores = !strcmp(cpu_f->manufacturer, "Intel");
            break;
        default:
            call_gate_fault_restores = 0;
            break;
    }

    /* Where a far transfer loads the new CS and SS descriptors (and so sets
       their Accessed bits) among its other steps, only on the processors
       whose own manuals give the order. The 80286 PRM (pp. B-24, B-49, B-52,
       B-95), the 386DX PRM (pp. 17-42, 17-74, 17-80, 17-148), the i486 PRM
       (pp. 26-46, 26-167, 26-175, 26-248), the Am486 Software User's Manual
       (CALL, INT, IRET, RET) and the Pentium manual (1995, pp. 25-52,
       25-174, 25-187, 25-272): CS, then SS, both before the pushes of a
       call gate or an interrupt to an inner level and on RET and IRET to an
       outer level; a call gate to the same level pushes the return address
       first. The 1997 Intel Architecture manual vol. 2 (pp. 3-43, 3-223,
       3-409) and the 1999 one (pp. 3-57, 3-59, 3-60, 3-311, 3-611): SS,
       then CS, both before the pushes to an inner level; CS, then SS on RET
       to an outer level; a far CALL to a code segment pushes the return
       address first. */
    switch (cpu_s->cpu_type) {
        case CPU_386SX:
        case CPU_386DX:
            /* Not the Am386 or the M6117. */
            far_load_order = !strcmp(cpu_f->manufacturer, "Intel") ? FAR_LOAD_ORDER_PRM : FAR_LOAD_ORDER_NONE;
            break;
        case CPU_286:
        case CPU_i486SX:
        case CPU_Am486SX:
        case CPU_i486DX:
        case CPU_Am486DX:
        case CPU_Am486DXL:
        case CPU_i486SX_SLENH:
        case CPU_i486DX_SLENH:
        case CPU_ENH_Am486DX:
        case CPU_P24T:
        case CPU_PENTIUM:
            far_load_order = FAR_LOAD_ORDER_PRM;
            break;
        case CPU_PENTIUMMMX:
        case CPU_PENTIUMPRO:
        case CPU_PENTIUM2:
        case CPU_PENTIUM2D:
            far_load_order = FAR_LOAD_ORDER_IA;
            break;
        default:
            far_load_order = FAR_LOAD_ORDER_NONE;
            break;
    }
#ifdef USE_DYNAREC
    /* Their entries hold loads made under the previous CPU class and bus */
    seg_load_cache_flush();
    cs_load_cache_flush();
#endif

    /* Whether a task switch that faults after marking the new TSS busy
       (clearing the old task's Busy bit for a JMP, writing the new TSS's
       link field for a CALL or an interrupt) marks the new TSS available
       again. The Pentium Pro manual (1996, vol. 3, 6.3, p. 6-11), the 1997
       Intel Architecture manual (vol. 3, 6.3, pp. 6-11 and 6-12) and the
       1999 one (vol. 3, 6.3, pp. 6-11 and 6-12) set the new task's Busy flag
       only after the point from which the switch completes, and an error
       before it leaves the processor as it was before the instruction. */
    switch (cpu_s->cpu_type) {
        case CPU_PENTIUMMMX:
        case CPU_PENTIUMPRO:
        case CPU_PENTIUM2:
        case CPU_PENTIUM2D:
            task_busy_undo = 1;
            break;
        default:
            task_busy_undo = 0;
            break;
    }

    /* Which kinds of cpl_override write skip the CR0.WP test. The i486 PRM
       (6.8.3, p. 6-24), the Pentium manual (1995, vol. 3, 12.8.3, p. 12-26)
       and the Am486 Software User's Manual (A.2.3.8.3, p. A-42) check the
       descriptor tables, the TSS and the inner stack as accesses at
       privilege level 0, which WP=1 keeps out of read-only pages; the P24T
       and Am5x86 sheets defer to those books. The Pentium Pro manual (1996,
       vol. 3, 4.11.5, p. 4-28) and the 1999 Intel Architecture manual (vol.
       3, 4.11.5, p. 4-32) list the descriptor tables and the inner stack
       but not the TSS; the Cx486SLC and Cx486DLC data sheets, the 6x86,
       6x86MX and M II data books (p. 2-14) and the MediaGX MMX data book
       (1998, p. 49) have WP=1 fault a write to a read-only page from any
       privilege level, with nothing on a task switch. On those a task
       switch's writes, its Busy bits included, keep the exemption. Every
       other processor keeps every kind exempt. */
    switch (cpu_s->cpu_type) {
        case CPU_i486SX:
        case CPU_Am486SX:
        case CPU_i486DX:
        case CPU_Am486DX:
        case CPU_Am486DXL:
        case CPU_i486SX_SLENH:
        case CPU_i486DX_SLENH:
        case CPU_ENH_Am486DX:
        case CPU_P24T:
        case CPU_PENTIUM:
            cpl_override_wp_exempt = 0;
            break;
        case CPU_486SLC:
        case CPU_486DLC:
            /* Not the clock-doubled Cx486SRx2 / DRx2 (DIR0 06h / 07h). */
            cpl_override_wp_exempt = CPL_OVERRIDE_TSS_WRITE | CPL_OVERRIDE_TSS_BUSY;
            if (cpu_s->cyrix_id > 0x0001)
                cpl_override_wp_exempt |= CPL_OVERRIDE_ON;
            break;
        case CPU_PENTIUMMMX:
        case CPU_Cx6x86:
        case CPU_Cx6x86MX:
        case CPU_Cx6x86L:
        case CPU_CxGX1:
        case CPU_PENTIUMPRO:
        case CPU_PENTIUM2:
        case CPU_PENTIUM2D:
            cpl_override_wp_exempt = CPL_OVERRIDE_TSS_WRITE | CPL_OVERRIDE_TSS_BUSY;
            break;
        default:
            cpl_override_wp_exempt = CPL_OVERRIDE_ON | CPL_OVERRIDE_TSS_WRITE | CPL_OVERRIDE_TSS_BUSY;
            break;
    }

    cpu_isintel = !strcmp(cpu_f->manufacturer, "Intel");
    cpu_iscyrix = !strcmp(cpu_f->manufacturer, "Cyrix") || !strcmp(cpu_f->manufacturer, "ST");

    /* SL-Enhanced Intel 486s have the same SMM save state table layout as Pentiums,
       and the WinChip datasheet claims those are Pentium-compatible as well. AMD Am486DXL/DXL2 also has compatible SMM, or would if not for it's different SMBase*/
    is_pentium = (cpu_isintel && (cpu_s->cpu_type >= CPU_i486SX_SLENH) && (cpu_s->cpu_type < CPU_PENTIUMPRO)) || !strcmp(cpu_f->manufacturer, "IDT") || (cpu_s->cpu_type == CPU_Am486DXL);
    is_k5      = !strcmp(cpu_f->manufacturer, "AMD") && (cpu_s->cpu_type > CPU_ENH_Am486DX) && (cpu_s->cpu_type < CPU_K6);
    is_k6      = (cpu_s->cpu_type >= CPU_K6) && !strcmp(cpu_f->manufacturer, "AMD");
    /* The Samuel 2 datasheet claims it's Celeron-compatible. */
    is_p6     = (cpu_isintel && (cpu_s->cpu_type >= CPU_PENTIUMPRO)) || !strcmp(cpu_f->manufacturer, "VIA");
    is_cxsmm  = (!strcmp(cpu_f->manufacturer, "Cyrix") || !strcmp(cpu_f->manufacturer, "ST")) && (cpu_s->cpu_type >= CPU_Cx486S);
    is_cx6x86 = (cpu_s->cpu_type >= CPU_Cx6x86) && (cpu_s->cpu_type <= CPU_Cx6x86L);
    is_gxm    = (cpu_s->cpu_type == CPU_CxGX1);

    /* When an unmasked x87 exception asserts FERR# with CR0.NE clear. A
       coprocessor's ERROR# and the P6 family's FERR#: at the end of the
       faulting instruction (SDM 1999 vol. 3, 18.12.6.7). The Cyrix FPUs as
       well: "during execution of the FPU instruction that caused the error"
       (6x86, 6x86MX and MII data books), and the MediaGX, on the 5x86's
       core, drives IRQ13 as ES sets (GXm data book, 4.2.1). Centaur's too
       (VIA Cyrix III datasheet, FERR#), whose core follows the WinChip's.
       The 486 and the Pentium by the instruction and the exception, each by
       its own books' lists, which differ (Intel486 databook 1995 and the
       Embedded Intel486 manual, FERR#; Pentium vol. 1, 5.1.21), the Am486
       and Am5x86 as the 486, the Pentium OverDrive as the Pentium. AMD's K5
       and K6 at the next waiting instruction: "FERR is not asserted at the
       time the exception occurs" (K5 technical reference; K6, K6-2 data
       sheets). */
    if ((fpu_type != FPU_INTERNAL) && (fpu_type != FPU_487SX))
        fpu_ferr_timing = FPU_FERR_AT_FAULT;
    else if (is_k5 || is_k6)
        fpu_ferr_timing = FPU_FERR_DEFERRED;
    else if (is_p6 || cpu_iscyrix || !strcmp(cpu_f->manufacturer, "IDT"))
        fpu_ferr_timing = FPU_FERR_AT_FAULT;
    else if (cpu_isintel && ((cpu_s->cpu_type == CPU_PENTIUM) || (cpu_s->cpu_type == CPU_PENTIUMMMX) || (cpu_s->cpu_type == CPU_P24T)))
        fpu_ferr_timing = FPU_FERR_P5;
    else
        fpu_ferr_timing = FPU_FERR_486;

    cpu_isintel = cpu_isintel || !strcmp(cpu_f->manufacturer, "AMD");

    hasfpu   = (fpu_type != FPU_NONE);
    hascache = (cpu_s->cpu_type >= CPU_486SLC) || (cpu_s->cpu_type == CPU_IBM386SLC) || (cpu_s->cpu_type == CPU_IBM486SLC) || (cpu_s->cpu_type == CPU_IBM486BL);

    cpu_16bitbus = (cpu_s->cpu_type == CPU_286) || (cpu_s->cpu_type == CPU_386SX) || (cpu_s->cpu_type == CPU_486SLC) || (cpu_s->cpu_type == CPU_IBM386SLC) || (cpu_s->cpu_type == CPU_IBM486SLC);
    cpu_64bitbus = (cpu_s->cpu_type >= CPU_WINCHIP);

    is586    = cpu_64bitbus || (cpu_s->cpu_type == CPU_P24T);

    if (cpu_s->multi)
        cpu_busspeed = cpu_s->rspeed / cpu_s->multi;
    else
        cpu_busspeed = cpu_s->rspeed;
    cpu_multi  = (int) ceil(cpu_s->multi);
    cpu_dmulti = cpu_s->multi;
    ccr0 = ccr1 = ccr2 = ccr3 = ccr4 = ccr5 = ccr6 = ccr7 = 0;
    ccr4 = 0x85;

    cpu_update_waitstates();

    isa_cycles = cpu_s->atclk_div;

    if (cpu_s->rspeed <= 8000000)
        cpu_rom_prefetch_cycles = cpu_mem_prefetch_cycles;
    else if (is586)
        cpu_rom_prefetch_cycles = (int) (6.0 * ((double) cpu_s->rspeed / (double) cpu_isa_speed));
    else
        cpu_rom_prefetch_cycles = (int) (8.0 * ((double) cpu_s->rspeed / (double) cpu_isa_speed));

    /* MCA PS/2 boards copy the BIOS ROM to RAM after POST and disable the
       ROM (PS/2 Model 70 Technical Reference, May 1988, p. 39 of the PDF),
       so prefetch_run() does not stretch their ROM fetches. */
    cpu_mca_bus = !!machine_has_bus(machine, MACHINE_BUS_MCA | MACHINE_BUS_MCA32);

    io_delay_multi = 0;
    if ((machines[machine].init == machine_xt_ibm5550_init) ||
        (machines[machine].init == machine_xt_ibm5535_init))
        io_delay = 8;
    else if (machines[machine].init == machine_xt_ibm5550m_init)
        io_delay = 2;
    else if (is286) {
        io_delay = cpu_rom_prefetch_cycles;
        io_delay_multi = 1;
    } else
        io_delay = (int) round(((double) cpu_s->rspeed) / 3000000.0);

    cpu_set_isa_pci_div(0);
    cpu_set_pci_speed(0);
    cpu_set_agp_speed(0);

    io_handler(cpu_iscyrix, 0x0022, 0x0002, cpu_read, NULL, NULL, cpu_write, NULL, NULL, NULL);

    io_handler(hasfpu, 0x00f0, 0x000f, cpu_read, NULL, NULL, cpu_write, NULL, NULL, NULL);
    io_handler(hasfpu, 0xf007, 0x0001, cpu_read, NULL, NULL, cpu_write, NULL, NULL, NULL);

#ifdef USE_DYNAREC
    x86_setopcodes(ops_386, ops_386_0f, dynarec_ops_386, dynarec_ops_386_0f);
#else
    x86_setopcodes(ops_386, ops_386_0f);
#endif /* USE_DYNAREC */
    x86_setopcodes_2386(ops_2386_386, ops_2386_386_0f);
    x86_opcodes_REPE           = ops_REPE;
    x86_opcodes_REPNE          = ops_REPNE;
    x86_2386_opcodes_REPE      = ops_2386_REPE;
    x86_2386_opcodes_REPNE     = ops_2386_REPNE;
    x86_opcodes_3DNOW          = ops_3DNOW;
#ifdef USE_DYNAREC
    x86_dynarec_opcodes_REPE   = dynarec_ops_REPE;
    x86_dynarec_opcodes_REPNE  = dynarec_ops_REPNE;
    x86_dynarec_opcodes_3DNOW  = dynarec_ops_3DNOW;
#endif /* USE_DYNAREC */

    if (hasfpu) {
#ifdef USE_DYNAREC
        if (fpu_softfloat) {
            x86_dynarec_opcodes_d8_a16 = dynarec_ops_sf_fpu_d8_a16;
            x86_dynarec_opcodes_d8_a32 = dynarec_ops_sf_fpu_d8_a32;
            x86_dynarec_opcodes_d9_a16 = dynarec_ops_sf_fpu_d9_a16;
            x86_dynarec_opcodes_d9_a32 = dynarec_ops_sf_fpu_d9_a32;
            x86_dynarec_opcodes_da_a16 = dynarec_ops_sf_fpu_da_a16;
            x86_dynarec_opcodes_da_a32 = dynarec_ops_sf_fpu_da_a32;
            x86_dynarec_opcodes_db_a16 = dynarec_ops_sf_fpu_db_a16;
            x86_dynarec_opcodes_db_a32 = dynarec_ops_sf_fpu_db_a32;
            x86_dynarec_opcodes_dc_a16 = dynarec_ops_sf_fpu_dc_a16;
            x86_dynarec_opcodes_dc_a32 = dynarec_ops_sf_fpu_dc_a32;
            x86_dynarec_opcodes_dd_a16 = dynarec_ops_sf_fpu_dd_a16;
            x86_dynarec_opcodes_dd_a32 = dynarec_ops_sf_fpu_dd_a32;
            x86_dynarec_opcodes_de_a16 = dynarec_ops_sf_fpu_de_a16;
            x86_dynarec_opcodes_de_a32 = dynarec_ops_sf_fpu_de_a32;
            x86_dynarec_opcodes_df_a16 = dynarec_ops_sf_fpu_df_a16;
            x86_dynarec_opcodes_df_a32 = dynarec_ops_sf_fpu_df_a32;
        } else {
            x86_dynarec_opcodes_d8_a16 = dynarec_ops_fpu_d8_a16;
            x86_dynarec_opcodes_d8_a32 = dynarec_ops_fpu_d8_a32;
            x86_dynarec_opcodes_d9_a16 = dynarec_ops_fpu_d9_a16;
            x86_dynarec_opcodes_d9_a32 = dynarec_ops_fpu_d9_a32;
            x86_dynarec_opcodes_da_a16 = dynarec_ops_fpu_da_a16;
            x86_dynarec_opcodes_da_a32 = dynarec_ops_fpu_da_a32;
            x86_dynarec_opcodes_db_a16 = dynarec_ops_fpu_db_a16;
            x86_dynarec_opcodes_db_a32 = dynarec_ops_fpu_db_a32;
            x86_dynarec_opcodes_dc_a16 = dynarec_ops_fpu_dc_a16;
            x86_dynarec_opcodes_dc_a32 = dynarec_ops_fpu_dc_a32;
            x86_dynarec_opcodes_dd_a16 = dynarec_ops_fpu_dd_a16;
            x86_dynarec_opcodes_dd_a32 = dynarec_ops_fpu_dd_a32;
            x86_dynarec_opcodes_de_a16 = dynarec_ops_fpu_de_a16;
            x86_dynarec_opcodes_de_a32 = dynarec_ops_fpu_de_a32;
            x86_dynarec_opcodes_df_a16 = dynarec_ops_fpu_df_a16;
            x86_dynarec_opcodes_df_a32 = dynarec_ops_fpu_df_a32;
        }
#endif /* USE_DYNAREC */
        if (fpu_softfloat) {
            x86_opcodes_d8_a16 = ops_sf_fpu_d8_a16;
            x86_opcodes_d8_a32 = ops_sf_fpu_d8_a32;
            x86_opcodes_d9_a16 = ops_sf_fpu_d9_a16;
            x86_opcodes_d9_a32 = ops_sf_fpu_d9_a32;
            x86_opcodes_da_a16 = ops_sf_fpu_da_a16;
            x86_opcodes_da_a32 = ops_sf_fpu_da_a32;
            x86_opcodes_db_a16 = ops_sf_fpu_db_a16;
            x86_opcodes_db_a32 = ops_sf_fpu_db_a32;
            x86_opcodes_dc_a16 = ops_sf_fpu_dc_a16;
            x86_opcodes_dc_a32 = ops_sf_fpu_dc_a32;
            x86_opcodes_dd_a16 = ops_sf_fpu_dd_a16;
            x86_opcodes_dd_a32 = ops_sf_fpu_dd_a32;
            x86_opcodes_de_a16 = ops_sf_fpu_de_a16;
            x86_opcodes_de_a32 = ops_sf_fpu_de_a32;
            x86_opcodes_df_a16 = ops_sf_fpu_df_a16;
            x86_opcodes_df_a32 = ops_sf_fpu_df_a32;

            x86_2386_opcodes_d8_a16 = ops_2386_sf_fpu_d8_a16;
            x86_2386_opcodes_d8_a32 = ops_2386_sf_fpu_d8_a32;
            x86_2386_opcodes_d9_a16 = ops_2386_sf_fpu_d9_a16;
            x86_2386_opcodes_d9_a32 = ops_2386_sf_fpu_d9_a32;
            x86_2386_opcodes_da_a16 = ops_2386_sf_fpu_da_a16;
            x86_2386_opcodes_da_a32 = ops_2386_sf_fpu_da_a32;
            x86_2386_opcodes_db_a16 = ops_2386_sf_fpu_db_a16;
            x86_2386_opcodes_db_a32 = ops_2386_sf_fpu_db_a32;
            x86_2386_opcodes_dc_a16 = ops_2386_sf_fpu_dc_a16;
            x86_2386_opcodes_dc_a32 = ops_2386_sf_fpu_dc_a32;
            x86_2386_opcodes_dd_a16 = ops_2386_sf_fpu_dd_a16;
            x86_2386_opcodes_dd_a32 = ops_2386_sf_fpu_dd_a32;
            x86_2386_opcodes_de_a16 = ops_2386_sf_fpu_de_a16;
            x86_2386_opcodes_de_a32 = ops_2386_sf_fpu_de_a32;
            x86_2386_opcodes_df_a16 = ops_2386_sf_fpu_df_a16;
            x86_2386_opcodes_df_a32 = ops_2386_sf_fpu_df_a32;
        } else {
            x86_opcodes_d8_a16 = ops_fpu_d8_a16;
            x86_opcodes_d8_a32 = ops_fpu_d8_a32;
            x86_opcodes_d9_a16 = ops_fpu_d9_a16;
            x86_opcodes_d9_a32 = ops_fpu_d9_a32;
            x86_opcodes_da_a16 = ops_fpu_da_a16;
            x86_opcodes_da_a32 = ops_fpu_da_a32;
            x86_opcodes_db_a16 = ops_fpu_db_a16;
            x86_opcodes_db_a32 = ops_fpu_db_a32;
            x86_opcodes_dc_a16 = ops_fpu_dc_a16;
            x86_opcodes_dc_a32 = ops_fpu_dc_a32;
            x86_opcodes_dd_a16 = ops_fpu_dd_a16;
            x86_opcodes_dd_a32 = ops_fpu_dd_a32;
            x86_opcodes_de_a16 = ops_fpu_de_a16;
            x86_opcodes_de_a32 = ops_fpu_de_a32;
            x86_opcodes_df_a16 = ops_fpu_df_a16;
            x86_opcodes_df_a32 = ops_fpu_df_a32;

            x86_2386_opcodes_d8_a16 = ops_2386_fpu_d8_a16;
            x86_2386_opcodes_d8_a32 = ops_2386_fpu_d8_a32;
            x86_2386_opcodes_d9_a16 = ops_2386_fpu_d9_a16;
            x86_2386_opcodes_d9_a32 = ops_2386_fpu_d9_a32;
            x86_2386_opcodes_da_a16 = ops_2386_fpu_da_a16;
            x86_2386_opcodes_da_a32 = ops_2386_fpu_da_a32;
            x86_2386_opcodes_db_a16 = ops_2386_fpu_db_a16;
            x86_2386_opcodes_db_a32 = ops_2386_fpu_db_a32;
            x86_2386_opcodes_dc_a16 = ops_2386_fpu_dc_a16;
            x86_2386_opcodes_dc_a32 = ops_2386_fpu_dc_a32;
            x86_2386_opcodes_dd_a16 = ops_2386_fpu_dd_a16;
            x86_2386_opcodes_dd_a32 = ops_2386_fpu_dd_a32;
            x86_2386_opcodes_de_a16 = ops_2386_fpu_de_a16;
            x86_2386_opcodes_de_a32 = ops_2386_fpu_de_a32;
            x86_2386_opcodes_df_a16 = ops_2386_fpu_df_a16;
            x86_2386_opcodes_df_a32 = ops_2386_fpu_df_a32;
        }
    } else {
#ifdef USE_DYNAREC
        x86_dynarec_opcodes_d8_a16 = dynarec_ops_nofpu_a16;
        x86_dynarec_opcodes_d8_a32 = dynarec_ops_nofpu_a32;
        x86_dynarec_opcodes_d9_a16 = dynarec_ops_nofpu_a16;
        x86_dynarec_opcodes_d9_a32 = dynarec_ops_nofpu_a32;
        x86_dynarec_opcodes_da_a16 = dynarec_ops_nofpu_a16;
        x86_dynarec_opcodes_da_a32 = dynarec_ops_nofpu_a32;
        x86_dynarec_opcodes_db_a16 = dynarec_ops_nofpu_a16;
        x86_dynarec_opcodes_db_a32 = dynarec_ops_nofpu_a32;
        x86_dynarec_opcodes_dc_a16 = dynarec_ops_nofpu_a16;
        x86_dynarec_opcodes_dc_a32 = dynarec_ops_nofpu_a32;
        x86_dynarec_opcodes_dd_a16 = dynarec_ops_nofpu_a16;
        x86_dynarec_opcodes_dd_a32 = dynarec_ops_nofpu_a32;
        x86_dynarec_opcodes_de_a16 = dynarec_ops_nofpu_a16;
        x86_dynarec_opcodes_de_a32 = dynarec_ops_nofpu_a32;
        x86_dynarec_opcodes_df_a16 = dynarec_ops_nofpu_a16;
        x86_dynarec_opcodes_df_a32 = dynarec_ops_nofpu_a32;
#endif /* USE_DYNAREC */
        x86_opcodes_d8_a16 = ops_nofpu_a16;
        x86_opcodes_d8_a32 = ops_nofpu_a32;
        x86_opcodes_d9_a16 = ops_nofpu_a16;
        x86_opcodes_d9_a32 = ops_nofpu_a32;
        x86_opcodes_da_a16 = ops_nofpu_a16;
        x86_opcodes_da_a32 = ops_nofpu_a32;
        x86_opcodes_db_a16 = ops_nofpu_a16;
        x86_opcodes_db_a32 = ops_nofpu_a32;
        x86_opcodes_dc_a16 = ops_nofpu_a16;
        x86_opcodes_dc_a32 = ops_nofpu_a32;
        x86_opcodes_dd_a16 = ops_nofpu_a16;
        x86_opcodes_dd_a32 = ops_nofpu_a32;
        x86_opcodes_de_a16 = ops_nofpu_a16;
        x86_opcodes_de_a32 = ops_nofpu_a32;
        x86_opcodes_df_a16 = ops_nofpu_a16;
        x86_opcodes_df_a32 = ops_nofpu_a32;

        x86_2386_opcodes_d8_a16 = ops_2386_nofpu_a16;
        x86_2386_opcodes_d8_a32 = ops_2386_nofpu_a32;
        x86_2386_opcodes_d9_a16 = ops_2386_nofpu_a16;
        x86_2386_opcodes_d9_a32 = ops_2386_nofpu_a32;
        x86_2386_opcodes_da_a16 = ops_2386_nofpu_a16;
        x86_2386_opcodes_da_a32 = ops_2386_nofpu_a32;
        x86_2386_opcodes_db_a16 = ops_2386_nofpu_a16;
        x86_2386_opcodes_db_a32 = ops_2386_nofpu_a32;
        x86_2386_opcodes_dc_a16 = ops_2386_nofpu_a16;
        x86_2386_opcodes_dc_a32 = ops_2386_nofpu_a32;
        x86_2386_opcodes_dd_a16 = ops_2386_nofpu_a16;
        x86_2386_opcodes_dd_a32 = ops_2386_nofpu_a32;
        x86_2386_opcodes_de_a16 = ops_2386_nofpu_a16;
        x86_2386_opcodes_de_a32 = ops_2386_nofpu_a32;
        x86_2386_opcodes_df_a16 = ops_2386_nofpu_a16;
        x86_2386_opcodes_df_a32 = ops_2386_nofpu_a32;
    }

#ifdef USE_DYNAREC
    codegen_timing_set(&codegen_timing_486);
#endif /* USE_DYNAREC */

    memset(&cpu_msr, 0, sizeof(cpu_msr));

    timing_misaligned   = 0;
    cpu_cyrix_alignment = 0;
    cpu_cpurst_on_sr    = 0;
    cpu_CR4_mask        = 0;
    cpu_CR4_ignore      = 0;
    cpu_features        = 0;

    switch (cpu_s->cpu_type) {
        case CPU_8088:
        case CPU_80C88:
        case CPU_8086:
        case CPU_8086_MAZOVIA:
            break;

        case CPU_V20:
        case CPU_V30:
        case CPU_186:
        case CPU_188:
#ifdef USE_DYNAREC
            x86_setopcodes(ops_186, ops_186_0f, dynarec_ops_186, dynarec_ops_186_0f);
#else
            x86_setopcodes(ops_186, ops_186_0f);
#endif /* USE_DYNAREC */
            x86_setopcodes_2386(ops_2386_186, ops_2386_186_0f);
            break;

        case CPU_286:
#ifdef USE_DYNAREC
            x86_setopcodes(ops_286, ops_286_0f, dynarec_ops_286, dynarec_ops_286_0f);
#else
            x86_setopcodes(ops_286, ops_286_0f);
#endif /* USE_DYNAREC */
            x86_setopcodes_2386(ops_2386_286, ops_2386_286_0f);

            x86_opcodes_REPE           = ops_REPE_286;
            x86_opcodes_REPNE          = ops_REPNE_286;
            x86_2386_opcodes_REPE      = ops_2386_REPE_286;
            x86_2386_opcodes_REPNE     = ops_2386_REPNE_286;

            if (fpu_type == FPU_287) {
#ifdef USE_DYNAREC
                if (fpu_softfloat) {
                    x86_dynarec_opcodes_d9_a16 = dynarec_ops_sf_fpu_287_d9_a16;
                    x86_dynarec_opcodes_d9_a32 = dynarec_ops_sf_fpu_287_d9_a32;
                    x86_dynarec_opcodes_da_a16 = dynarec_ops_sf_fpu_287_da_a16;
                    x86_dynarec_opcodes_da_a32 = dynarec_ops_sf_fpu_287_da_a32;
                    x86_dynarec_opcodes_db_a16 = dynarec_ops_sf_fpu_287_db_a16;
                    x86_dynarec_opcodes_db_a32 = dynarec_ops_sf_fpu_287_db_a32;
                    x86_dynarec_opcodes_dc_a16 = dynarec_ops_sf_fpu_287_dc_a16;
                    x86_dynarec_opcodes_dc_a32 = dynarec_ops_sf_fpu_287_dc_a32;
                    x86_dynarec_opcodes_dd_a16 = dynarec_ops_sf_fpu_287_dd_a16;
                    x86_dynarec_opcodes_dd_a32 = dynarec_ops_sf_fpu_287_dd_a32;
                    x86_dynarec_opcodes_de_a16 = dynarec_ops_sf_fpu_287_de_a16;
                    x86_dynarec_opcodes_de_a32 = dynarec_ops_sf_fpu_287_de_a32;
                    x86_dynarec_opcodes_df_a16 = dynarec_ops_sf_fpu_287_df_a16;
                    x86_dynarec_opcodes_df_a32 = dynarec_ops_sf_fpu_287_df_a32;
                } else {
                    x86_dynarec_opcodes_d9_a16 = dynarec_ops_fpu_287_d9_a16;
                    x86_dynarec_opcodes_d9_a32 = dynarec_ops_fpu_287_d9_a32;
                    x86_dynarec_opcodes_da_a16 = dynarec_ops_fpu_287_da_a16;
                    x86_dynarec_opcodes_da_a32 = dynarec_ops_fpu_287_da_a32;
                    x86_dynarec_opcodes_db_a16 = dynarec_ops_fpu_287_db_a16;
                    x86_dynarec_opcodes_db_a32 = dynarec_ops_fpu_287_db_a32;
                    x86_dynarec_opcodes_dc_a16 = dynarec_ops_fpu_287_dc_a16;
                    x86_dynarec_opcodes_dc_a32 = dynarec_ops_fpu_287_dc_a32;
                    x86_dynarec_opcodes_dd_a16 = dynarec_ops_fpu_287_dd_a16;
                    x86_dynarec_opcodes_dd_a32 = dynarec_ops_fpu_287_dd_a32;
                    x86_dynarec_opcodes_de_a16 = dynarec_ops_fpu_287_de_a16;
                    x86_dynarec_opcodes_de_a32 = dynarec_ops_fpu_287_de_a32;
                    x86_dynarec_opcodes_df_a16 = dynarec_ops_fpu_287_df_a16;
                    x86_dynarec_opcodes_df_a32 = dynarec_ops_fpu_287_df_a32;
                }
#endif /* USE_DYNAREC */
                if (fpu_softfloat) {
                    x86_opcodes_d9_a16 = ops_sf_fpu_287_d9_a16;
                    x86_opcodes_d9_a32 = ops_sf_fpu_287_d9_a32;
                    x86_opcodes_da_a16 = ops_sf_fpu_287_da_a16;
                    x86_opcodes_da_a32 = ops_sf_fpu_287_da_a32;
                    x86_opcodes_db_a16 = ops_sf_fpu_287_db_a16;
                    x86_opcodes_db_a32 = ops_sf_fpu_287_db_a32;
                    x86_opcodes_dc_a16 = ops_sf_fpu_287_dc_a16;
                    x86_opcodes_dc_a32 = ops_sf_fpu_287_dc_a32;
                    x86_opcodes_dd_a16 = ops_sf_fpu_287_dd_a16;
                    x86_opcodes_dd_a32 = ops_sf_fpu_287_dd_a32;
                    x86_opcodes_de_a16 = ops_sf_fpu_287_de_a16;
                    x86_opcodes_de_a32 = ops_sf_fpu_287_de_a32;
                    x86_opcodes_df_a16 = ops_sf_fpu_287_df_a16;
                    x86_opcodes_df_a32 = ops_sf_fpu_287_df_a32;

                    x86_2386_opcodes_d9_a16 = ops_2386_sf_fpu_287_d9_a16;
                    x86_2386_opcodes_d9_a32 = ops_2386_sf_fpu_287_d9_a32;
                    x86_2386_opcodes_da_a16 = ops_2386_sf_fpu_287_da_a16;
                    x86_2386_opcodes_da_a32 = ops_2386_sf_fpu_287_da_a32;
                    x86_2386_opcodes_db_a16 = ops_2386_sf_fpu_287_db_a16;
                    x86_2386_opcodes_db_a32 = ops_2386_sf_fpu_287_db_a32;
                    x86_2386_opcodes_dc_a16 = ops_2386_sf_fpu_287_dc_a16;
                    x86_2386_opcodes_dc_a32 = ops_2386_sf_fpu_287_dc_a32;
                    x86_2386_opcodes_dd_a16 = ops_2386_sf_fpu_287_dd_a16;
                    x86_2386_opcodes_dd_a32 = ops_2386_sf_fpu_287_dd_a32;
                    x86_2386_opcodes_de_a16 = ops_2386_sf_fpu_287_de_a16;
                    x86_2386_opcodes_de_a32 = ops_2386_sf_fpu_287_de_a32;
                    x86_2386_opcodes_df_a16 = ops_2386_sf_fpu_287_df_a16;
                    x86_2386_opcodes_df_a32 = ops_2386_sf_fpu_287_df_a32;
                } else {
                    x86_opcodes_d9_a16 = ops_fpu_287_d9_a16;
                    x86_opcodes_d9_a32 = ops_fpu_287_d9_a32;
                    x86_opcodes_da_a16 = ops_fpu_287_da_a16;
                    x86_opcodes_da_a32 = ops_fpu_287_da_a32;
                    x86_opcodes_db_a16 = ops_fpu_287_db_a16;
                    x86_opcodes_db_a32 = ops_fpu_287_db_a32;
                    x86_opcodes_dc_a16 = ops_fpu_287_dc_a16;
                    x86_opcodes_dc_a32 = ops_fpu_287_dc_a32;
                    x86_opcodes_dd_a16 = ops_fpu_287_dd_a16;
                    x86_opcodes_dd_a32 = ops_fpu_287_dd_a32;
                    x86_opcodes_de_a16 = ops_fpu_287_de_a16;
                    x86_opcodes_de_a32 = ops_fpu_287_de_a32;
                    x86_opcodes_df_a16 = ops_fpu_287_df_a16;
                    x86_opcodes_df_a32 = ops_fpu_287_df_a32;

                    x86_2386_opcodes_d9_a16 = ops_2386_fpu_287_d9_a16;
                    x86_2386_opcodes_d9_a32 = ops_2386_fpu_287_d9_a32;
                    x86_2386_opcodes_da_a16 = ops_2386_fpu_287_da_a16;
                    x86_2386_opcodes_da_a32 = ops_2386_fpu_287_da_a32;
                    x86_2386_opcodes_db_a16 = ops_2386_fpu_287_db_a16;
                    x86_2386_opcodes_db_a32 = ops_2386_fpu_287_db_a32;
                    x86_2386_opcodes_dc_a16 = ops_2386_fpu_287_dc_a16;
                    x86_2386_opcodes_dc_a32 = ops_2386_fpu_287_dc_a32;
                    x86_2386_opcodes_dd_a16 = ops_2386_fpu_287_dd_a16;
                    x86_2386_opcodes_dd_a32 = ops_2386_fpu_287_dd_a32;
                    x86_2386_opcodes_de_a16 = ops_2386_fpu_287_de_a16;
                    x86_2386_opcodes_de_a32 = ops_2386_fpu_287_de_a32;
                    x86_2386_opcodes_df_a16 = ops_2386_fpu_287_df_a16;
                    x86_2386_opcodes_df_a32 = ops_2386_fpu_287_df_a32;
                }
            }

            timing_rr  = 2;  /* register dest - register src */
            timing_rm  = 7;  /* register dest - memory src */
            timing_mr  = 7;  /* memory dest   - register src */
            timing_mm  = 7;  /* memory dest   - memory src */
            timing_rml = 9;  /* register dest - memory src long */
            timing_mrl = 11; /* memory dest   - register src long */
            timing_mml = 11; /* memory dest   - memory src */
            timing_bt  = 4;  /* branch taken */
            timing_bnt = 3;  /* branch not taken */

            timing_int                = 0;
            timing_int_rm             = 23;
            timing_int_v86            = 0;
            timing_int_pm             = 40;
            timing_int_pm_outer       = 78;
            timing_iret_rm            = 17;
            timing_iret_v86           = 0;
            timing_iret_pm            = 31;
            timing_iret_pm_outer      = 55;
            timing_call_rm            = 13;
            timing_call_pm            = 26;
            timing_call_pm_gate       = 52;
            timing_call_pm_gate_inner = 82;
            timing_retf_rm            = 15;
            timing_retf_pm            = 25;
            timing_retf_pm_outer      = 55;
            timing_jmp_rm             = 11;
            timing_jmp_pm             = 23;
            timing_jmp_pm_gate        = 38;
            break;

        case CPU_IBM486SLC:
        case CPU_IBM386SLC:
        case CPU_IBM486BL:
#ifdef USE_DYNAREC
            x86_setopcodes(ops_386, ops_ibm486_0f, dynarec_ops_386, dynarec_ops_ibm486_0f);
#else
            x86_setopcodes(ops_386, ops_ibm486_0f);
#endif  /* USE_DYNAREC */
            x86_setopcodes_2386(ops_2386_386, ops_2386_ibm486_0f);
            cpu_features = CPU_FEATURE_MSR;
            fallthrough;
        case CPU_386SX:
        case CPU_386DX:
            /* In case we get Deskpro 386 emulation */
            if (fpu_type == FPU_287) {
#ifdef USE_DYNAREC
                if (fpu_softfloat) {
                    x86_dynarec_opcodes_d9_a16 = dynarec_ops_sf_fpu_287_d9_a16;
                    x86_dynarec_opcodes_d9_a32 = dynarec_ops_sf_fpu_287_d9_a32;
                    x86_dynarec_opcodes_da_a16 = dynarec_ops_sf_fpu_287_da_a16;
                    x86_dynarec_opcodes_da_a32 = dynarec_ops_sf_fpu_287_da_a32;
                    x86_dynarec_opcodes_db_a16 = dynarec_ops_sf_fpu_287_db_a16;
                    x86_dynarec_opcodes_db_a32 = dynarec_ops_sf_fpu_287_db_a32;
                    x86_dynarec_opcodes_dc_a16 = dynarec_ops_sf_fpu_287_dc_a16;
                    x86_dynarec_opcodes_dc_a32 = dynarec_ops_sf_fpu_287_dc_a32;
                    x86_dynarec_opcodes_dd_a16 = dynarec_ops_sf_fpu_287_dd_a16;
                    x86_dynarec_opcodes_dd_a32 = dynarec_ops_sf_fpu_287_dd_a32;
                    x86_dynarec_opcodes_de_a16 = dynarec_ops_sf_fpu_287_de_a16;
                    x86_dynarec_opcodes_de_a32 = dynarec_ops_sf_fpu_287_de_a32;
                    x86_dynarec_opcodes_df_a16 = dynarec_ops_sf_fpu_287_df_a16;
                    x86_dynarec_opcodes_df_a32 = dynarec_ops_sf_fpu_287_df_a32;
                } else {
                    x86_dynarec_opcodes_d9_a16 = dynarec_ops_fpu_287_d9_a16;
                    x86_dynarec_opcodes_d9_a32 = dynarec_ops_fpu_287_d9_a32;
                    x86_dynarec_opcodes_da_a16 = dynarec_ops_fpu_287_da_a16;
                    x86_dynarec_opcodes_da_a32 = dynarec_ops_fpu_287_da_a32;
                    x86_dynarec_opcodes_db_a16 = dynarec_ops_fpu_287_db_a16;
                    x86_dynarec_opcodes_db_a32 = dynarec_ops_fpu_287_db_a32;
                    x86_dynarec_opcodes_dc_a16 = dynarec_ops_fpu_287_dc_a16;
                    x86_dynarec_opcodes_dc_a32 = dynarec_ops_fpu_287_dc_a32;
                    x86_dynarec_opcodes_dd_a16 = dynarec_ops_fpu_287_dd_a16;
                    x86_dynarec_opcodes_dd_a32 = dynarec_ops_fpu_287_dd_a32;
                    x86_dynarec_opcodes_de_a16 = dynarec_ops_fpu_287_de_a16;
                    x86_dynarec_opcodes_de_a32 = dynarec_ops_fpu_287_de_a32;
                    x86_dynarec_opcodes_df_a16 = dynarec_ops_fpu_287_df_a16;
                    x86_dynarec_opcodes_df_a32 = dynarec_ops_fpu_287_df_a32;
                }
#endif /* USE_DYNAREC */
                if (fpu_softfloat) {
                    x86_opcodes_d9_a16 = ops_sf_fpu_287_d9_a16;
                    x86_opcodes_d9_a32 = ops_sf_fpu_287_d9_a32;
                    x86_opcodes_da_a16 = ops_sf_fpu_287_da_a16;
                    x86_opcodes_da_a32 = ops_sf_fpu_287_da_a32;
                    x86_opcodes_db_a16 = ops_sf_fpu_287_db_a16;
                    x86_opcodes_db_a32 = ops_sf_fpu_287_db_a32;
                    x86_opcodes_dc_a16 = ops_sf_fpu_287_dc_a16;
                    x86_opcodes_dc_a32 = ops_sf_fpu_287_dc_a32;
                    x86_opcodes_dd_a16 = ops_sf_fpu_287_dd_a16;
                    x86_opcodes_dd_a32 = ops_sf_fpu_287_dd_a32;
                    x86_opcodes_de_a16 = ops_sf_fpu_287_de_a16;
                    x86_opcodes_de_a32 = ops_sf_fpu_287_de_a32;
                    x86_opcodes_df_a16 = ops_sf_fpu_287_df_a16;
                    x86_opcodes_df_a32 = ops_sf_fpu_287_df_a32;

                    x86_2386_opcodes_d9_a16 = ops_2386_sf_fpu_287_d9_a16;
                    x86_2386_opcodes_d9_a32 = ops_2386_sf_fpu_287_d9_a32;
                    x86_2386_opcodes_da_a16 = ops_2386_sf_fpu_287_da_a16;
                    x86_2386_opcodes_da_a32 = ops_2386_sf_fpu_287_da_a32;
                    x86_2386_opcodes_db_a16 = ops_2386_sf_fpu_287_db_a16;
                    x86_2386_opcodes_db_a32 = ops_2386_sf_fpu_287_db_a32;
                    x86_2386_opcodes_dc_a16 = ops_2386_sf_fpu_287_dc_a16;
                    x86_2386_opcodes_dc_a32 = ops_2386_sf_fpu_287_dc_a32;
                    x86_2386_opcodes_dd_a16 = ops_2386_sf_fpu_287_dd_a16;
                    x86_2386_opcodes_dd_a32 = ops_2386_sf_fpu_287_dd_a32;
                    x86_2386_opcodes_de_a16 = ops_2386_sf_fpu_287_de_a16;
                    x86_2386_opcodes_de_a32 = ops_2386_sf_fpu_287_de_a32;
                    x86_2386_opcodes_df_a16 = ops_2386_sf_fpu_287_df_a16;
                    x86_2386_opcodes_df_a32 = ops_2386_sf_fpu_287_df_a32;
                } else {
                    x86_opcodes_d9_a16 = ops_fpu_287_d9_a16;
                    x86_opcodes_d9_a32 = ops_fpu_287_d9_a32;
                    x86_opcodes_da_a16 = ops_fpu_287_da_a16;
                    x86_opcodes_da_a32 = ops_fpu_287_da_a32;
                    x86_opcodes_db_a16 = ops_fpu_287_db_a16;
                    x86_opcodes_db_a32 = ops_fpu_287_db_a32;
                    x86_opcodes_dc_a16 = ops_fpu_287_dc_a16;
                    x86_opcodes_dc_a32 = ops_fpu_287_dc_a32;
                    x86_opcodes_dd_a16 = ops_fpu_287_dd_a16;
                    x86_opcodes_dd_a32 = ops_fpu_287_dd_a32;
                    x86_opcodes_de_a16 = ops_fpu_287_de_a16;
                    x86_opcodes_de_a32 = ops_fpu_287_de_a32;
                    x86_opcodes_df_a16 = ops_fpu_287_df_a16;
                    x86_opcodes_df_a32 = ops_fpu_287_df_a32;

                    x86_2386_opcodes_d9_a16 = ops_2386_fpu_287_d9_a16;
                    x86_2386_opcodes_d9_a32 = ops_2386_fpu_287_d9_a32;
                    x86_2386_opcodes_da_a16 = ops_2386_fpu_287_da_a16;
                    x86_2386_opcodes_da_a32 = ops_2386_fpu_287_da_a32;
                    x86_2386_opcodes_db_a16 = ops_2386_fpu_287_db_a16;
                    x86_2386_opcodes_db_a32 = ops_2386_fpu_287_db_a32;
                    x86_2386_opcodes_dc_a16 = ops_2386_fpu_287_dc_a16;
                    x86_2386_opcodes_dc_a32 = ops_2386_fpu_287_dc_a32;
                    x86_2386_opcodes_dd_a16 = ops_2386_fpu_287_dd_a16;
                    x86_2386_opcodes_dd_a32 = ops_2386_fpu_287_dd_a32;
                    x86_2386_opcodes_de_a16 = ops_2386_fpu_287_de_a16;
                    x86_2386_opcodes_de_a32 = ops_2386_fpu_287_de_a32;
                    x86_2386_opcodes_df_a16 = ops_2386_fpu_287_df_a16;
                    x86_2386_opcodes_df_a32 = ops_2386_fpu_287_df_a32;
                }
            }

            timing_rr = 2; /* register dest - register src */
            timing_rm = 6; /* register dest - memory src */
            timing_mr = 7; /* memory dest   - register src */
            timing_mm = 6; /* memory dest   - memory src */
            if (cpu_s->cpu_type >= CPU_386DX) {
                timing_rml = 6; /* register dest - memory src long */
                timing_mrl = 7; /* memory dest   - register src long */
                timing_mml = 6; /* memory dest   - memory src */
            } else {
                timing_rml = 8;  /* register dest - memory src long */
                timing_mrl = 11; /* memory dest   - register src long */
                timing_mml = 10; /* memory dest   - memory src */
            }
            timing_bt  = 4; /* branch taken */
            timing_bnt = 3; /* branch not taken */

            timing_int                = 0;
            timing_int_rm             = 37;
            timing_int_v86            = 59;
            timing_int_pm             = 99;
            timing_int_pm_outer       = 119;
            timing_iret_rm            = 22;
            timing_iret_v86           = 60;
            timing_iret_pm            = 38;
            timing_iret_pm_outer      = 82;
            timing_call_rm            = 17;
            timing_call_pm            = 34;
            timing_call_pm_gate       = 52;
            timing_call_pm_gate_inner = 86;
            timing_retf_rm            = 18;
            timing_retf_pm            = 32;
            timing_retf_pm_outer      = 68;
            timing_jmp_rm             = 12;
            timing_jmp_pm             = 27;
            timing_jmp_pm_gate        = 45;

            if (cpu_s->cpu_type == CPU_386DX)
                cpu_cache_ext_enabled = 1;
            break;

        case CPU_486SLC:
#ifdef USE_DYNAREC
            x86_setopcodes(ops_386, ops_486_0f, dynarec_ops_386, dynarec_ops_486_0f);
#else
            x86_setopcodes(ops_386, ops_486_0f);
#endif /* USE_DYNAREC */
            x86_setopcodes_2386(ops_2386_386, ops_2386_486_0f);

            timing_rr  = 1; /* register dest - register src */
            timing_rm  = 3; /* register dest - memory src */
            timing_mr  = 5; /* memory dest   - register src */
            timing_mm  = 3;
            timing_rml = 5; /* register dest - memory src long */
            timing_mrl = 7; /* memory dest   - register src long */
            timing_mml = 7;
            timing_bt  = 5; /* branch taken */
            timing_bnt = 1; /* branch not taken */

            timing_int                = 4; /* unknown */
            timing_int_rm             = 14;
            timing_int_v86            = 82;
            timing_int_pm             = 49;
            timing_int_pm_outer       = 77;
            timing_iret_rm            = 14;
            timing_iret_v86           = 66;
            timing_iret_pm            = 31;
            timing_iret_pm_outer      = 66;
            timing_call_rm            = 12;
            timing_call_pm            = 30;
            timing_call_pm_gate       = 41;
            timing_call_pm_gate_inner = 83;
            timing_retf_rm            = 13;
            timing_retf_pm            = 26;
            timing_retf_pm_outer      = 61;
            timing_jmp_rm             = 9;
            timing_jmp_pm             = 26;
            timing_jmp_pm_gate        = 37;
            timing_misaligned         = 3;
            break;

        case CPU_486DLC:
#ifdef USE_DYNAREC
            x86_setopcodes(ops_386, ops_486_0f, dynarec_ops_386, dynarec_ops_486_0f);
#else
            x86_setopcodes(ops_386, ops_486_0f);
#endif /* USE_DYNAREC */
            x86_setopcodes_2386(ops_2386_386, ops_2386_486_0f);

            timing_rr  = 1; /* register dest - register src */
            timing_rm  = 3; /* register dest - memory src */
            timing_mr  = 3; /* memory dest   - register src */
            timing_mm  = 3;
            timing_rml = 3; /* register dest - memory src long */
            timing_mrl = 3; /* memory dest   - register src long */
            timing_mml = 3;
            timing_bt  = 5; /* branch taken */
            timing_bnt = 1; /* branch not taken */

            timing_int                = 4; /* unknown */
            timing_int_rm             = 14;
            timing_int_v86            = 82;
            timing_int_pm             = 49;
            timing_int_pm_outer       = 77;
            timing_iret_rm            = 14;
            timing_iret_v86           = 66;
            timing_iret_pm            = 31;
            timing_iret_pm_outer      = 66;
            timing_call_rm            = 12;
            timing_call_pm            = 30;
            timing_call_pm_gate       = 41;
            timing_call_pm_gate_inner = 83;
            timing_retf_rm            = 13;
            timing_retf_pm            = 26;
            timing_retf_pm_outer      = 61;
            timing_jmp_rm             = 9;
            timing_jmp_pm             = 26;
            timing_jmp_pm_gate        = 37;

            timing_misaligned = 3;

            cpu_cache_ext_enabled = 1;
            break;

        case CPU_i486SX_SLENH:
        case CPU_i486DX_SLENH:
            cpu_features = CPU_FEATURE_CR4 | CPU_FEATURE_VME;
            cpu_CR4_mask = CR4_VME | CR4_PVI | CR4_VME;
            /* The Intel486 data books give CR4 only VME and PVI and no #GP for
               its other bits, so a write to them is dropped: Windows XP sets
               DE on any processor with VME. */
            cpu_CR4_ignore = ~cpu_CR4_mask & 0xffffffff;
            fallthrough;
        case CPU_RAPIDCAD:
        case CPU_i486SX:
        case CPU_i486DX:
        case CPU_Am486SX:
        case CPU_Am486DX:
        case CPU_Am486DXL:
        case CPU_ENH_Am486DX:
            /*AMD timing identical to Intel*/
#ifdef USE_DYNAREC
            x86_setopcodes(ops_386, ops_486_0f, dynarec_ops_386, dynarec_ops_486_0f);
#else
            x86_setopcodes(ops_386, ops_486_0f);
#endif /* USE_DYNAREC */
            x86_setopcodes_2386(ops_2386_386, ops_2386_486_0f);

            timing_rr  = 1; /* register dest - register src */
            timing_rm  = 2; /* register dest - memory src */
            timing_mr  = 3; /* memory dest   - register src */
            timing_mm  = 3;
            timing_rml = 2; /* register dest - memory src long */
            timing_mrl = 3; /* memory dest   - register src long */
            timing_mml = 3;
            timing_bt  = 2; /* branch taken */
            timing_bnt = 1; /* branch not taken */

            timing_int                = 4;
            timing_int_rm             = 26;
            timing_int_v86            = 82;
            timing_int_pm             = 44;
            timing_int_pm_outer       = 71;
            timing_iret_rm            = 15;
            timing_iret_v86           = 36; /* unknown */
            timing_iret_pm            = 20;
            timing_iret_pm_outer      = 36;
            timing_call_rm            = 18;
            timing_call_pm            = 20;
            timing_call_pm_gate       = 35;
            timing_call_pm_gate_inner = 69;
            timing_retf_rm            = 13;
            timing_retf_pm            = 17;
            timing_retf_pm_outer      = 35;
            timing_jmp_rm             = 17;
            timing_jmp_pm             = 19;
            timing_jmp_pm_gate        = 32;

            timing_misaligned = 3;
            break;

        case CPU_Cx486S:
        case CPU_Cx486DX:
        case CPU_STPC:
#ifdef USE_DYNAREC
            if (cpu_s->cpu_type == CPU_STPC)
                x86_setopcodes(ops_386, ops_stpc_0f, dynarec_ops_386, dynarec_ops_stpc_0f);
            else
                x86_setopcodes(ops_386, ops_c486_0f, dynarec_ops_386, dynarec_ops_c486_0f);
#else
            if (cpu_s->cpu_type == CPU_STPC)
                x86_setopcodes(ops_386, ops_stpc_0f);
            else
                x86_setopcodes(ops_386, ops_c486_0f);
#endif /* USE_DYNAREC */

            timing_rr  = 1; /* register dest - register src */
            timing_rm  = 3; /* register dest - memory src */
            timing_mr  = 3; /* memory dest   - register src */
            timing_mm  = 3;
            timing_rml = 3; /* register dest - memory src long */
            timing_mrl = 3; /* memory dest   - register src long */
            timing_mml = 3;
            timing_bt  = 3; /* branch taken */
            timing_bnt = 1; /* branch not taken */

            timing_int                = 4;
            timing_int_rm             = 14;
            timing_int_v86            = 82;
            timing_int_pm             = 49;
            timing_int_pm_outer       = 77;
            timing_iret_rm            = 14;
            timing_iret_v86           = 66; /* unknown */
            timing_iret_pm            = 31;
            timing_iret_pm_outer      = 66;
            timing_call_rm            = 12;
            timing_call_pm            = 30;
            timing_call_pm_gate       = 41;
            timing_call_pm_gate_inner = 83;
            timing_retf_rm            = 13;
            timing_retf_pm            = 26;
            timing_retf_pm_outer      = 61;
            timing_jmp_rm             = 9;
            timing_jmp_pm             = 26;
            timing_jmp_pm_gate        = 37;

            timing_misaligned = 3;

            if (cpu_s->cpu_type == CPU_STPC)
                cpu_features = CPU_FEATURE_RDTSC;
            break;

        case CPU_Cx5x86:
            ops_init_cx5x86();
#ifdef USE_DYNAREC
            dynarec_ops_init_cx5x86();
            x86_setopcodes(ops_cx5x86, ops_cx5x86_0f, dynarec_ops_cx5x86, dynarec_ops_cx5x86_0f);
#else
            x86_setopcodes(ops_cx5x86, ops_cx5x86_0f);
#endif /* USE_DYNAREC */

            timing_rr  = 1; /* register dest - register src */
            timing_rm  = 1; /* register dest - memory src */
            timing_mr  = 2; /* memory dest   - register src */
            timing_mm  = 2;
            timing_rml = 1; /* register dest - memory src long */
            timing_mrl = 2; /* memory dest   - register src long */
            timing_mml = 2;
            timing_bt  = 4; /* branch taken */
            timing_bnt = 1; /* branch not taken */

            timing_int                = 0;
            timing_int_rm             = 9;
            timing_int_v86            = 82; /* unknown */
            timing_int_pm             = 21;
            timing_int_pm_outer       = 32;
            timing_iret_rm            = 7;
            timing_iret_v86           = 26; /* unknown */
            timing_iret_pm            = 10;
            timing_iret_pm_outer      = 26;
            timing_call_rm            = 4;
            timing_call_pm            = 15;
            timing_call_pm_gate       = 26;
            timing_call_pm_gate_inner = 35;
            timing_retf_rm            = 4;
            timing_retf_pm            = 7;
            timing_retf_pm_outer      = 23;
            timing_jmp_rm             = 5;
            timing_jmp_pm             = 7;
            timing_jmp_pm_gate        = 17;

            timing_misaligned = 2;

            cpu_cyrix_alignment = 1;
            break;

        case CPU_WINCHIP:
        case CPU_WINCHIP2:
#ifdef USE_DYNAREC
            if (cpu_s->cpu_type == CPU_WINCHIP2)
                x86_setopcodes(ops_386, ops_winchip2_0f, dynarec_ops_386, dynarec_ops_winchip2_0f);
            else
                x86_setopcodes(ops_386, ops_winchip_0f, dynarec_ops_386, dynarec_ops_winchip_0f);
#else
            if (cpu_s->cpu_type == CPU_WINCHIP2)
                x86_setopcodes(ops_386, ops_winchip2_0f);
            else
                x86_setopcodes(ops_386, ops_winchip_0f);
#endif /* USE_DYNAREC */

            timing_rr  = 1; /* register dest - register src */
            timing_rm  = 2; /* register dest - memory src */
            timing_mr  = 2; /* memory dest   - register src */
            timing_mm  = 3;
            timing_rml = 2; /* register dest - memory src long */
            timing_mrl = 2; /* memory dest   - register src long */
            timing_mml = 3;
            timing_bt  = 2; /* branch taken */
            timing_bnt = 1; /* branch not taken */

            /*unknown*/
            timing_int_rm             = 26;
            timing_int_v86            = 82;
            timing_int_pm             = 44;
            timing_int_pm_outer       = 71;
            timing_iret_rm            = 7;
            timing_iret_v86           = 26;
            timing_iret_pm            = 10;
            timing_iret_pm_outer      = 26;
            timing_call_rm            = 4;
            timing_call_pm            = 15;
            timing_call_pm_gate       = 26;
            timing_call_pm_gate_inner = 35;
            timing_retf_rm            = 4;
            timing_retf_pm            = 7;
            timing_retf_pm_outer      = 23;
            timing_jmp_rm             = 5;
            timing_jmp_pm             = 7;
            timing_jmp_pm_gate        = 17;

            timing_misaligned = 2;

            cpu_cyrix_alignment = 1;

            cpu_features = CPU_FEATURE_RDTSC | CPU_FEATURE_MMX | CPU_FEATURE_MSR | CPU_FEATURE_CR4;
            if (cpu_s->cpu_type == CPU_WINCHIP2)
                cpu_features |= CPU_FEATURE_3DNOW;
            cpu_msr.fcr = (1 << 8) | (1 << 9) | (1 << 12) | (1 << 16) | (1 << 19) | (1 << 21);
            if (cpu_s->cpu_type == CPU_WINCHIP2)
                cpu_msr.fcr |= (1 << 18) | (1 << 20);
            cpu_CR4_mask = CR4_TSD | CR4_DE | CR4_MCE | CR4_PCE;
            /* VME, PVI and PSE are always 0, and setting them is no #GP */
            cpu_CR4_ignore = CR4_VME | CR4_PVI | CR4_PSE;

#ifdef USE_DYNAREC
            if (cpu_s->cpu_type == CPU_WINCHIP2)
                codegen_timing_set(&codegen_timing_winchip2);
            else
                codegen_timing_set(&codegen_timing_winchip);
#endif /* USE_DYNAREC */
            break;

        case CPU_P24T:
        case CPU_PENTIUM:
        case CPU_PENTIUMMMX:
#ifdef USE_DYNAREC
            if (cpu_s->cpu_type == CPU_PENTIUMMMX)
                x86_setopcodes(ops_386, ops_pentiummmx_0f, dynarec_ops_386, dynarec_ops_pentiummmx_0f);
            else
                x86_setopcodes(ops_386, ops_pentium_0f, dynarec_ops_386, dynarec_ops_pentium_0f);
#else
            if (cpu_s->cpu_type == CPU_PENTIUMMMX)
                x86_setopcodes(ops_386, ops_pentiummmx_0f);
            else
                x86_setopcodes(ops_386, ops_pentium_0f);
#endif /* USE_DYNAREC */

            timing_rr  = 1; /* register dest - register src */
            timing_rm  = 2; /* register dest - memory src */
            timing_mr  = 3; /* memory dest   - register src */
            timing_mm  = 3;
            timing_rml = 2; /* register dest - memory src long */
            timing_mrl = 3; /* memory dest   - register src long */
            timing_mml = 3;
            timing_bt  = 0; /* branch taken */
            if (cpu_s->cpu_type == CPU_PENTIUMMMX)
                timing_bnt = 1; /* branch not taken */
            else
                timing_bnt = 2; /* branch not taken */

            timing_int                = 6;
            timing_int_rm             = 11;
            timing_int_v86            = 54;
            timing_int_pm             = 25;
            timing_int_pm_outer       = 42;
            timing_iret_rm            = 7;
            timing_iret_v86           = 27; /* unknown */
            timing_iret_pm            = 10;
            timing_iret_pm_outer      = 27;
            timing_call_rm            = 4;
            timing_call_pm            = 4;
            timing_call_pm_gate       = 22;
            timing_call_pm_gate_inner = 44;
            timing_retf_rm            = 4;
            timing_retf_pm            = 4;
            timing_retf_pm_outer      = 23;
            timing_jmp_rm             = 3;
            timing_jmp_pm             = 3;
            timing_jmp_pm_gate        = 18;

            timing_misaligned = 3;

            cpu_features = CPU_FEATURE_RDTSC | CPU_FEATURE_MSR | CPU_FEATURE_CR4 | CPU_FEATURE_VME;
            if (cpu_s->cpu_type == CPU_PENTIUMMMX)
                cpu_features |= CPU_FEATURE_MMX;
            cpu_CR4_mask = CR4_VME | CR4_PVI | CR4_TSD | CR4_DE | CR4_PSE | CR4_MCE;
            /* The Pentium OverDrive has no machine check: CR4.MCE is forced
               to 0, and setting it is no #GP (290436-006) */
            if (cpu_s->cpu_type == CPU_P24T) {
                cpu_CR4_mask &= ~CR4_MCE;
                cpu_CR4_ignore = CR4_MCE;
            }
            /* RDPMC and CR4.PCE came with the Pentium MMX (SDM 1999, RDPMC) */
            if (cpu_s->cpu_type == CPU_PENTIUMMMX)
                cpu_CR4_mask |= CR4_PCE;
#ifdef USE_DYNAREC
            codegen_timing_set(&codegen_timing_pentium);
#endif /* USE_DYNAREC */
            break;

        case CPU_Cx6x86:
        case CPU_Cx6x86L:
        case CPU_CxGX1:
        case CPU_Cx6x86MX:
            if (cpu_s->cpu_type == CPU_Cx6x86MX) {
#    ifdef USE_DYNAREC
                if (fpu_softfloat) {
                    x86_dynarec_opcodes_da_a16 = dynarec_ops_sf_fpu_686_da_a16;
                    x86_dynarec_opcodes_da_a32 = dynarec_ops_sf_fpu_686_da_a32;
                    x86_dynarec_opcodes_db_a16 = dynarec_ops_sf_fpu_686_db_a16;
                    x86_dynarec_opcodes_db_a32 = dynarec_ops_sf_fpu_686_db_a32;
                    x86_dynarec_opcodes_df_a16 = dynarec_ops_sf_fpu_686_df_a16;
                    x86_dynarec_opcodes_df_a32 = dynarec_ops_sf_fpu_686_df_a32;
                } else {
                    x86_dynarec_opcodes_da_a16 = dynarec_ops_fpu_686_da_a16;
                    x86_dynarec_opcodes_da_a32 = dynarec_ops_fpu_686_da_a32;
                    x86_dynarec_opcodes_db_a16 = dynarec_ops_fpu_686_db_a16;
                    x86_dynarec_opcodes_db_a32 = dynarec_ops_fpu_686_db_a32;
                    x86_dynarec_opcodes_df_a16 = dynarec_ops_fpu_686_df_a16;
                    x86_dynarec_opcodes_df_a32 = dynarec_ops_fpu_686_df_a32;
                }
#    endif /* USE_DYNAREC */
                if (fpu_softfloat) {
                    x86_opcodes_d9_a16 = ops_sf_fpu_cyrix_d9_a16;
                    x86_opcodes_d9_a32 = ops_sf_fpu_cyrix_d9_a32;
                    x86_opcodes_da_a16 = ops_sf_fpu_686_da_a16;
                    x86_opcodes_da_a32 = ops_sf_fpu_686_da_a32;
                    x86_opcodes_db_a16 = ops_sf_fpu_cyrix_686_db_a16;
                    x86_opcodes_db_a32 = ops_sf_fpu_cyrix_686_db_a32;
                    x86_opcodes_dd_a16 = ops_sf_fpu_cyrix_dd_a16;
                    x86_opcodes_dd_a32 = ops_sf_fpu_cyrix_dd_a32;
                    x86_opcodes_df_a16 = ops_sf_fpu_cyrix_686_df_a16;
                    x86_opcodes_df_a32 = ops_sf_fpu_cyrix_686_df_a32;
                } else {
                    x86_opcodes_d9_a16 = ops_fpu_cyrix_d9_a16;
                    x86_opcodes_d9_a32 = ops_fpu_cyrix_d9_a32;
                    x86_opcodes_da_a16 = ops_fpu_686_da_a16;
                    x86_opcodes_da_a32 = ops_fpu_686_da_a32;
                    x86_opcodes_db_a16 = ops_fpu_cyrix_686_db_a16;
                    x86_opcodes_db_a32 = ops_fpu_cyrix_686_db_a32;
                    x86_opcodes_dd_a16 = ops_fpu_cyrix_dd_a16;
                    x86_opcodes_dd_a32 = ops_fpu_cyrix_dd_a32;
                    x86_opcodes_df_a16 = ops_fpu_cyrix_686_df_a16;
                    x86_opcodes_df_a32 = ops_fpu_cyrix_686_df_a32;
                }
            } else if (cpu_s->cpu_type == CPU_CxGX1) {
                /* The MediaGX has the Cyrix FTSTP and FNSTSG forms, but no
                   FCMOVcc or FCOMI (CPUID 8000_0001h, EDX[16] = 0). */
                if (fpu_softfloat) {
                    x86_opcodes_d9_a16 = ops_sf_fpu_cyrix_d9_a16;
                    x86_opcodes_d9_a32 = ops_sf_fpu_cyrix_d9_a32;
                    x86_opcodes_dd_a16 = ops_sf_fpu_cyrix_dd_a16;
                    x86_opcodes_dd_a32 = ops_sf_fpu_cyrix_dd_a32;
                } else {
                    x86_opcodes_d9_a16 = ops_fpu_cyrix_d9_a16;
                    x86_opcodes_d9_a32 = ops_fpu_cyrix_d9_a32;
                    x86_opcodes_dd_a16 = ops_fpu_cyrix_dd_a16;
                    x86_opcodes_dd_a32 = ops_fpu_cyrix_dd_a32;
                }
            }

#    ifdef USE_DYNAREC
            if (cpu_s->cpu_type == CPU_Cx6x86MX)
                x86_setopcodes(ops_386, ops_c6x86mx_0f, dynarec_ops_386, dynarec_ops_c6x86mx_0f);
            else if (cpu_s->cpu_type == CPU_CxGX1)
                x86_setopcodes(ops_386, ops_gxm_0f, dynarec_ops_386, dynarec_ops_gxm_0f);
            else if (cpu_s->cpu_type == CPU_Cx6x86L)
                x86_setopcodes(ops_386, ops_c6x86l_0f, dynarec_ops_386, dynarec_ops_c6x86l_0f);
            else
                x86_setopcodes(ops_386, ops_c6x86_0f, dynarec_ops_386, dynarec_ops_c6x86_0f);
#    else
            if (cpu_s->cpu_type == CPU_Cx6x86MX)
                x86_setopcodes(ops_386, ops_c6x86mx_0f);
            else if (cpu_s->cpu_type == CPU_CxGX1)
                x86_setopcodes(ops_386, ops_gxm_0f);
            else if (cpu_s->cpu_type == CPU_Cx6x86L)
                x86_setopcodes(ops_386, ops_c6x86l_0f);
            else
                x86_setopcodes(ops_386, ops_c6x86_0f);
#    endif /* USE_DYNAREC */

            timing_rr  = 1; /* register dest - register src */
            timing_rm  = 1; /* register dest - memory src */
            timing_mr  = 2; /* memory dest   - register src */
            timing_mm  = 2;
            timing_rml = 1; /* register dest - memory src long */
            timing_mrl = 2; /* memory dest   - register src long */
            timing_mml = 2;
            if (cpu_s->cpu_type == CPU_CxGX1) {
                timing_bt  = 4; /* branch taken */
                timing_bnt = 1; /* branch not taken */
            } else {
                timing_bt  = 0; /* branch taken */
                timing_bnt = 2; /* branch not taken */
            }

            /* Make the CxGX1 share the timings with most other Cyrix C6x86's due to the real
               ones still being unknown. */
            timing_int_rm             = 9;
            timing_int_v86            = 46;
            timing_int_pm             = 21;
            timing_int_pm_outer       = 32;
            timing_iret_rm            = 7;
            timing_iret_v86           = 26;
            timing_iret_pm            = 10;
            timing_iret_pm_outer      = 26;
            timing_call_rm            = 3;
            timing_call_pm            = 4;
            timing_call_pm_gate       = 15;
            timing_call_pm_gate_inner = 26;
            timing_retf_rm            = 4;
            timing_retf_pm            = 4;
            timing_retf_pm_outer      = 23;
            timing_jmp_rm             = 1;
            timing_jmp_pm             = 4;
            timing_jmp_pm_gate        = 14;

            timing_misaligned = 2;

            cpu_cyrix_alignment = 1;

            cpu_features = CPU_FEATURE_RDTSC;
            if (cpu_s->cpu_type == CPU_Cx6x86MX)
                cpu_features |= CPU_FEATURE_MSR | CPU_FEATURE_MMX | CPU_FEATURE_CR4;
            if (cpu_s->cpu_type == CPU_Cx6x86MX)
                cpu_CR4_mask = CR4_TSD | CR4_DE | CR4_PCE | CR4_PGE;
            /* The MediaGX MMX's CR4 has TSC (bit 2) alone (Table 3-7). */
            if (cpu_s->cpu_type == CPU_CxGX1) {
                cpu_features |= CPU_FEATURE_MSR | CPU_FEATURE_MMX | CPU_FEATURE_CR4;
                cpu_CR4_mask = CR4_TSD;
            }
            /* The 6x86L has MOV CR4, with DE its only bit (AN106) */
            if (cpu_s->cpu_type == CPU_Cx6x86L) {
                cpu_features |= CPU_FEATURE_CR4;
                cpu_CR4_mask = CR4_DE;
            }

#    ifdef USE_DYNAREC
            codegen_timing_set(&codegen_timing_686);
#    endif /* USE_DYNAREC */

            if ((cpu_s->cpu_type == CPU_Cx6x86L) || (cpu_s->cpu_type == CPU_Cx6x86MX))
                ccr4 = 0x80;
            else if (cpu_s->cpu_type == CPU_Cx6x86)
                CPUID = 0; /* Disabled on powerup by default */
            break;

        case CPU_K5:
        case CPU_5K86:
            /* No MMX on any K5 (AMD Processor Recognition, table 30): the
               Pentium's table */
#ifdef USE_DYNAREC
            x86_setopcodes(ops_386, ops_pentium_0f, dynarec_ops_386, dynarec_ops_pentium_0f);
#else
            x86_setopcodes(ops_386, ops_pentium_0f);
#endif /* USE_DYNAREC */

            timing_rr  = 1; /* register dest - register src */
            timing_rm  = 2; /* register dest - memory src */
            timing_mr  = 3; /* memory dest   - register src */
            timing_mm  = 3;
            timing_rml = 2; /* register dest - memory src long */
            timing_mrl = 3; /* memory dest   - register src long */
            timing_mml = 3;
            /* SDG p.42: "correctly predicted branches have no cost", and TRM
               2.2.3 has the branch unit execute them "with zero delay", so a
               taken branch adds nothing over the not-taken cost. The 1 is SDG
               table 2-1's brn 1/1, which every Jcc form carries. The
               three-clock misprediction penalty both documents state is not
               here: the prediction it is conditional on is a fetch structure
               this layer does not model. */
            timing_bt  = 0; /* branch taken */
            timing_bnt = 1; /* branch not taken */

            timing_int                = 6;
            timing_int_rm             = 11;
            timing_int_v86            = 54;
            timing_int_pm             = 25;
            timing_int_pm_outer       = 42;
            timing_iret_rm            = 7;
            timing_iret_v86           = 27; /* unknown */
            timing_iret_pm            = 10;
            timing_iret_pm_outer      = 27;
            timing_call_rm            = 4;
            timing_call_pm            = 4;
            timing_call_pm_gate       = 22;
            timing_call_pm_gate_inner = 44;
            timing_retf_rm            = 4;
            timing_retf_pm            = 4;
            timing_retf_pm_outer      = 23;
            timing_jmp_rm             = 3;
            timing_jmp_pm             = 3;
            timing_jmp_pm_gate        = 18;

            /* K5 Technical Reference 18524C p.1-2: "Single-cycle
               misalignment penalty". A PR133 measures it so: one clock
               per misaligned access, the same for one crossing a cache
               line */
            timing_misaligned = 1;

            cpu_features = CPU_FEATURE_RDTSC | CPU_FEATURE_MSR | CPU_FEATURE_CR4 | CPU_FEATURE_VME;
            /* The K5 Technical Reference, table 3-1 */
            cpu_CR4_mask = CR4_VME | CR4_PVI | CR4_TSD | CR4_DE | CR4_PSE | CR4_MCE | CR4_PGE;

#ifdef USE_DYNAREC
            /* The two generations are not one part. The InstLatx64 dumps split
               36 latency and 41 throughput figures cleanly along the CPUID
               model line, FMUL by a factor of two, and chapter 2's tables are
               the model 0 side of that split. Model 3 has no measured timings
               anywhere and is assumed to follow models 1 and 2. */
            k5_model_1_2 = (cpu_s->cpu_type == CPU_5K86);
            codegen_timing_set(&codegen_timing_k5);
#endif /* USE_DYNAREC */
            break;

        case CPU_K6:
        case CPU_K6_2:
        case CPU_K6_2C:
        case CPU_K6_3:
        case CPU_K6_2P:
        case CPU_K6_3P:
#ifdef USE_DYNAREC
            if (cpu_s->cpu_type >= CPU_K6_2)
                x86_setopcodes(ops_386, ops_k62_0f, dynarec_ops_386, dynarec_ops_k62_0f);
            else
                x86_setopcodes(ops_386, ops_k6_0f, dynarec_ops_386, dynarec_ops_k6_0f);
#else
            if (cpu_s->cpu_type >= CPU_K6_2)
                x86_setopcodes(ops_386, ops_k62_0f);
            else
                x86_setopcodes(ops_386, ops_k6_0f);
#endif /* USE_DYNAREC */

            if ((cpu_s->cpu_type == CPU_K6_2P) || (cpu_s->cpu_type == CPU_K6_3P)) {
                x86_opcodes_3DNOW = ops_3DNOWE;
#ifdef USE_DYNAREC
                x86_dynarec_opcodes_3DNOW = dynarec_ops_3DNOWE;
#endif /* USE_DYNAREC */
            }

            timing_rr  = 1; /* register dest - register src */
            timing_rm  = 2; /* register dest - memory src */
            timing_mr  = 3; /* memory dest   - register src */
            timing_mm  = 3;
            timing_rml = 2; /* register dest - memory src long */
            timing_mrl = 3; /* memory dest   - register src long */
            timing_mml = 3;
            timing_bt  = 0; /* branch taken */
            timing_bnt = 1; /* branch not taken */

            timing_int                = 6;
            timing_int_rm             = 11;
            timing_int_v86            = 54;
            timing_int_pm             = 25;
            timing_int_pm_outer       = 42;
            timing_iret_rm            = 7;
            timing_iret_v86           = 27; /* unknown */
            timing_iret_pm            = 10;
            timing_iret_pm_outer      = 27;
            timing_call_rm            = 4;
            timing_call_pm            = 4;
            timing_call_pm_gate       = 22;
            timing_call_pm_gate_inner = 44;
            timing_retf_rm            = 4;
            timing_retf_pm            = 4;
            timing_retf_pm_outer      = 23;
            timing_jmp_rm             = 3;
            timing_jmp_pm             = 3;
            timing_jmp_pm_gate        = 18;

            timing_misaligned = 3;

            cpu_features = CPU_FEATURE_RDTSC | CPU_FEATURE_MSR | CPU_FEATURE_CR4 | CPU_FEATURE_VME | CPU_FEATURE_MMX;
            if (cpu_s->cpu_type >= CPU_K6_2)
                cpu_features |= CPU_FEATURE_3DNOW;
            if ((cpu_s->cpu_type == CPU_K6_2P) || (cpu_s->cpu_type == CPU_K6_3P))
                cpu_features |= CPU_FEATURE_3DNOWE;
            cpu_CR4_mask = CR4_VME | CR4_PVI | CR4_TSD | CR4_DE | CR4_PSE | CR4_MCE;
            if (cpu_s->cpu_type == CPU_K6)
                cpu_CR4_mask |= CR4_PCE;
            else if (cpu_s->cpu_type >= CPU_K6_2C)
                cpu_CR4_mask |= CR4_PGE;

#ifdef USE_DYNAREC
            codegen_timing_set(&codegen_timing_k6);
#endif /* USE_DYNAREC */
            break;

        case CPU_PENTIUMPRO:
        case CPU_PENTIUM2:
        case CPU_PENTIUM2D:
#ifdef USE_DYNAREC
            /* TODO: Perhaps merge the three opcode tables with some instructions UD#'ing depending on
                     CPU type. */
            if (cpu_s->cpu_type == CPU_PENTIUM2D)
                x86_setopcodes(ops_386, ops_pentium2d_0f, dynarec_ops_386, dynarec_ops_pentium2d_0f);
            else if (cpu_s->cpu_type == CPU_PENTIUM2)
                x86_setopcodes(ops_386, ops_pentium2_0f, dynarec_ops_386, dynarec_ops_pentium2_0f);
            else
                x86_setopcodes(ops_386, ops_pentiumpro_0f, dynarec_ops_386, dynarec_ops_pentiumpro_0f);
            if (fpu_softfloat) {
                x86_dynarec_opcodes_da_a16 = dynarec_ops_sf_fpu_686_da_a16;
                x86_dynarec_opcodes_da_a32 = dynarec_ops_sf_fpu_686_da_a32;
                x86_dynarec_opcodes_db_a16 = dynarec_ops_sf_fpu_686_db_a16;
                x86_dynarec_opcodes_db_a32 = dynarec_ops_sf_fpu_686_db_a32;
                x86_dynarec_opcodes_df_a16 = dynarec_ops_sf_fpu_686_df_a16;
                x86_dynarec_opcodes_df_a32 = dynarec_ops_sf_fpu_686_df_a32;
            } else {
                x86_dynarec_opcodes_da_a16 = dynarec_ops_fpu_686_da_a16;
                x86_dynarec_opcodes_da_a32 = dynarec_ops_fpu_686_da_a32;
                x86_dynarec_opcodes_db_a16 = dynarec_ops_fpu_686_db_a16;
                x86_dynarec_opcodes_db_a32 = dynarec_ops_fpu_686_db_a32;
                x86_dynarec_opcodes_df_a16 = dynarec_ops_fpu_686_df_a16;
                x86_dynarec_opcodes_df_a32 = dynarec_ops_fpu_686_df_a32;
            }
#else
            if (cpu_s->cpu_type == CPU_PENTIUM2D)
                x86_setopcodes(ops_386, ops_pentium2d_0f);
            else
                x86_setopcodes(ops_386, ops_pentium2_0f);
#endif /* USE_DYNAREC */
            if (fpu_softfloat) {
                x86_opcodes_da_a16 = ops_sf_fpu_686_da_a16;
                x86_opcodes_da_a32 = ops_sf_fpu_686_da_a32;
                x86_opcodes_db_a16 = ops_sf_fpu_686_db_a16;
                x86_opcodes_db_a32 = ops_sf_fpu_686_db_a32;
                x86_opcodes_df_a16 = ops_sf_fpu_686_df_a16;
                x86_opcodes_df_a32 = ops_sf_fpu_686_df_a32;
            } else {
                x86_opcodes_da_a16 = ops_fpu_686_da_a16;
                x86_opcodes_da_a32 = ops_fpu_686_da_a32;
                x86_opcodes_db_a16 = ops_fpu_686_db_a16;
                x86_opcodes_db_a32 = ops_fpu_686_db_a32;
                x86_opcodes_df_a16 = ops_fpu_686_df_a16;
                x86_opcodes_df_a32 = ops_fpu_686_df_a32;
            }

            timing_rr  = 1; /* register dest - register src */
            timing_rm  = 2; /* register dest - memory src */
            timing_mr  = 3; /* memory dest   - register src */
            timing_mm  = 3;
            timing_rml = 2; /* register dest - memory src long */
            timing_mrl = 3; /* memory dest   - register src long */
            timing_mml = 3;
            timing_bt  = 0; /* branch taken */
            timing_bnt = 1; /* branch not taken */

            timing_int                = 6;
            timing_int_rm             = 11;
            timing_int_v86            = 54;
            timing_int_pm             = 25;
            timing_int_pm_outer       = 42;
            timing_iret_rm            = 7;
            timing_iret_v86           = 27; /* unknown */
            timing_iret_pm            = 10;
            timing_iret_pm_outer      = 27;
            timing_call_rm            = 4;
            timing_call_pm            = 4;
            timing_call_pm_gate       = 22;
            timing_call_pm_gate_inner = 44;
            timing_retf_rm            = 4;
            timing_retf_pm            = 4;
            timing_retf_pm_outer      = 23;
            timing_jmp_rm             = 3;
            timing_jmp_pm             = 3;
            timing_jmp_pm_gate        = 18;

            timing_misaligned = 3;

            cpu_features = CPU_FEATURE_RDTSC | CPU_FEATURE_MSR | CPU_FEATURE_CR4 | CPU_FEATURE_VME;
            if (cpu_s->cpu_type >= CPU_PENTIUM2)
                cpu_features |= CPU_FEATURE_MMX;
            cpu_CR4_mask = CR4_VME | CR4_PVI | CR4_TSD | CR4_DE | CR4_PSE | CR4_MCE | CR4_PAE | CR4_PCE | CR4_PGE;
            if (cpu_s->cpu_type == CPU_PENTIUM2D) {
                cpu_CR4_mask |= CR4_OSFXSR;
                cpu_features |= CPU_FEATURE_PSE36;
            }

#ifdef USE_DYNAREC
            codegen_timing_set(&codegen_timing_p6);
#endif /* USE_DYNAREC */
            break;

        case CPU_CYRIX3S:
#ifdef USE_DYNAREC
            x86_setopcodes(ops_386, ops_winchip2_0f, dynarec_ops_386, dynarec_ops_winchip2_0f);
#else
            x86_setopcodes(ops_386, ops_winchip2_0f);
#endif /* USE_DYNAREC */
            timing_rr  = 1; /* register dest - register src */
            timing_rm  = 2; /* register dest - memory src */
            timing_mr  = 2; /* memory dest   - register src */
            timing_mm  = 3;
            timing_rml = 2; /* register dest - memory src long */
            timing_mrl = 2; /* memory dest   - register src long */
            timing_mml = 3;
            timing_bt  = 2; /* branch taken */
            timing_bnt = 1; /* branch not taken */

            timing_int_rm             = 26; /* unknown */
            timing_int_v86            = 82;
            timing_int_pm             = 44;
            timing_int_pm_outer       = 71;
            timing_iret_rm            = 7;
            timing_iret_v86           = 26;
            timing_iret_pm            = 10;
            timing_iret_pm_outer      = 26;
            timing_call_rm            = 4;
            timing_call_pm            = 15;
            timing_call_pm_gate       = 26;
            timing_call_pm_gate_inner = 35;
            timing_retf_rm            = 4;
            timing_retf_pm            = 7;
            timing_retf_pm_outer      = 23;
            timing_jmp_rm             = 5;
            timing_jmp_pm             = 7;
            timing_jmp_pm_gate        = 17;

            timing_misaligned = 2;

            cpu_features = CPU_FEATURE_RDTSC | CPU_FEATURE_MMX | CPU_FEATURE_MSR | CPU_FEATURE_CR4 | CPU_FEATURE_3DNOW;
            cpu_msr.fcr      = (1 << 7) | (1 << 8) | (1 << 9) | (1 << 12) | (1 << 16) | (1 << 18) | (1 << 19) | (1 << 20) | (1 << 21);
            cpu_CR4_mask = CR4_TSD | CR4_DE | CR4_MCE | CR4_PCE | CR4_PGE;
            /* VME, PVI and PSE are always 0, and setting them is no #GP */
            cpu_CR4_ignore = CR4_VME | CR4_PVI | CR4_PSE;

            cpu_cyrix_alignment = 1;

#ifdef USE_DYNAREC
            codegen_timing_set(&codegen_timing_winchip);
#endif /* USE_DYNAREC */
            break;

        default:
            fatal("cpu_set : unknown CPU type %" PRIu64 "\n", cpu_s->cpu_type);
    }

    /* The charge inside the x87 whole-state helpers, see x87_state_xfer_begin() */
    timing_misaligned_x87_state = timing_misaligned;
    if ((cpu_s->cpu_type == CPU_K5) || (cpu_s->cpu_type == CPU_5K86))
        timing_misaligned_x87_state = 0;

    switch (fpu_type) {
        case FPU_NONE:
            break;

        case FPU_8087:
            x87_timings = x87_timings_8087;
            break;

        case FPU_287:
            x87_timings = x87_timings_287;
            break;

        case FPU_287XL:
        case FPU_387:
            x87_timings = x87_timings_387;
            break;

        case FPU_487SX:
        default:
            x87_timings     = x87_timings_486;
            x87_concurrency = x87_concurrency_486;
    }

    cpu_use_exec = 0;

    if (is386) {
#if defined(USE_DYNAREC) && !defined(USE_GDBSTUB)
        if (cpu_use_dynarec) {
            cpu_exec = exec386_dynarec;
            cpu_use_exec = 1;
        } else
#endif /* defined(USE_DYNAREC) && !defined(USE_GDBSTUB) */
            /* Use exec386 for CPU_IBM486SLC because it can reach 100 MHz. */
            if ((cpu_s->cpu_type == CPU_IBM486SLC) || (cpu_s->cpu_type == CPU_IBM486BL) ||
                cpu_iscyrix || (cpu_s->cpu_type > CPU_486DLC) || cpu_override_interpreter) {
                cpu_exec = exec386;
                cpu_use_exec = 1;
            } else
                cpu_exec = exec386_2386;
    } else if (cpu_s->cpu_type >= CPU_286)
        cpu_exec = exec386_2386;
    else if (cpu_is_nec && cpu_legacy_808x)
        cpu_exec = execvx0;
    else if (!is186 || cpu_is_nec)
        cpu_exec = cpu_legacy_808x ? execx86 : execxtce;
    else
        cpu_exec = execx86;
    mmx_init();
    gdbstub_cpu_init();
}

/* The P54C or P55C, the Pentiums with an INIT pin and an on-chip APIC. */
int
cpu_is_p5(void)
{
    return (cpu_s != NULL) && ((cpu_s->cpu_type == CPU_PENTIUM) || (cpu_s->cpu_type == CPU_PENTIUMMMX));
}

void
cpu_close(void)
{
    cpu_inited = 0;
    cpu_ap_destroy_all();
    cpu_car_close(&cpu_bsp);
    if (cpu_bsp._tr_cache != NULL) {
        free(cpu_bsp._tr_cache);
        cpu_bsp._tr_cache = NULL;
    }
    cpu_lapic_reset_all();
    /* Drop callbacks on teardown so LAPIC does not retain stale CPU hooks. */
    lapic_set_index_source(NULL);
}

void
cpu_set_isa_speed(int speed)
{
    if (speed) {
        cpu_isa_speed = speed;
    } else if (cpu_busspeed >= 8000000)
        cpu_isa_speed = 8000000;
    else
        cpu_isa_speed = cpu_busspeed;

    if (cpu_s->rspeed <= 8000000)
        cpu_rom_prefetch_cycles = cpu_mem_prefetch_cycles;
    else if (is586)
        cpu_rom_prefetch_cycles = (int) (6.0 * ((double) cpu_s->rspeed / (double) cpu_isa_speed));
    else
        cpu_rom_prefetch_cycles = (int) (8.0 * ((double) cpu_s->rspeed / (double) cpu_isa_speed));

    io_delay_multi = 0;
    if ((machines[machine].init == machine_xt_ibm5550_init) ||
        (machines[machine].init == machine_xt_ibm5535_init))
        io_delay = 8;
    else if (machines[machine].init == machine_xt_ibm5550m_init)
        io_delay = 2;
    else if (is286) {
        io_delay = cpu_rom_prefetch_cycles;
        io_delay_multi = 1;
    } else
        io_delay = (int) round(((double) cpu_s->rspeed) / 3000000.0);

    pc_speed_changed();

    cpu_log("cpu_set_isa_speed(%d) = %d\n", speed, cpu_isa_speed);
}

void
cpu_set_pci_speed(int speed)
{
    if (speed)
        cpu_pci_speed = speed;
    else if (cpu_busspeed < 40000000)
        cpu_pci_speed = cpu_busspeed;
    else if (cpu_busspeed < 84000000)
        cpu_pci_speed = cpu_busspeed / 2;
    else if (cpu_busspeed < 120000000)
        cpu_pci_speed = cpu_busspeed / 3;
    else
        cpu_pci_speed = cpu_busspeed / 4;

    if (cpu_isa_pci_div)
        cpu_set_isa_pci_div(cpu_isa_pci_div);
    else if (speed)
        pc_speed_changed();

    if (cpu_pci_speed == 0)
            pci_burst_time    = 2;
    else {
        if (cpu_s == NULL)
            pci_burst_time    = 66666667 / cpu_pci_speed;
        else
            pci_burst_time    = cpu_s->rspeed / cpu_pci_speed;
    }

    pci_nonburst_time = 4 * pci_burst_time;

    cpu_log("cpu_set_pci_speed(%d) = %d\n", speed, cpu_pci_speed);
}

void
cpu_set_isa_pci_div(int div)
{
    cpu_isa_pci_div = div;

    cpu_log("cpu_set_isa_pci_div(%d)\n", cpu_isa_pci_div);

    if (cpu_isa_pci_div)
        cpu_set_isa_speed(cpu_pci_speed / cpu_isa_pci_div);
    else
        cpu_set_isa_speed(0);
}

void
cpu_set_agp_speed(int speed)
{
    if (speed) {
        cpu_agp_speed = speed;
        pc_speed_changed();
    } else if (cpu_busspeed < 84000000)
        cpu_agp_speed = cpu_busspeed;
    else if (cpu_busspeed < 120000000)
        cpu_agp_speed = cpu_busspeed / 1.5;
    else
        cpu_agp_speed = cpu_busspeed / 2;

    if (cpu_agp_speed == 0)
        agp_burst_time    = 1;
    else {
        if (cpu_s == NULL)
            agp_burst_time    = 66666667 / cpu_agp_speed;
        else
            agp_burst_time    = cpu_s->rspeed / cpu_agp_speed;
    }

    agp_nonburst_time = 4 * agp_burst_time;

    cpu_log("cpu_set_agp_speed(%d) = %d\n", speed, cpu_agp_speed);
}

char *
cpu_current_pc(char *bufp)
{
    static char buff[10];

    if (bufp == NULL)
        bufp = buff;

    sprintf(bufp, "%04X:%04X", CS, cpu_state.pc);

    return bufp;
}

/* Part (0-2) of a 48-byte processor name string, NUL padded, as CPUID
   8000_0002h-8000_0004h return it in EAX, EBX, ECX and EDX. */
static void
cpu_cpuid_name(const char *name, int part)
{
    char     str[48] = { 0 };
    uint32_t regs[4];

    strncpy(str, name, sizeof(str));
    memcpy(regs, &str[part << 4], sizeof(regs));
    EAX = regs[0];
    EBX = regs[1];
    ECX = regs[2];
    EDX = regs[3];
}

void
cpu_CPUID(void)
{
    switch (cpu_s->cpu_type) {
        case CPU_i486SX_SLENH:
            if (!EAX) {
                EAX = 0x00000001;
                EBX = 0x756e6547; /* GenuineIntel */
                EDX = 0x49656e69;
                ECX = 0x6c65746e;
            } else if (EAX == 1) {
                EAX = CPUID;
                EBX = ECX = 0;
                EDX       = CPUID_VME;
                if (fpu_type == FPU_487SX)
                    EDX |= CPUID_FPU;
            } else
                EAX = EBX = ECX = EDX = 0;
            break;

        case CPU_i486DX_SLENH:
            if (!EAX) {
                EAX = 0x00000001;
                EBX = 0x756e6547; /* GenuineIntel */
                EDX = 0x49656e69;
                ECX = 0x6c65746e;
            } else if (EAX == 1) {
                if ((CPUID == 0x0436) && (cr0 & (1 << 29)))
                    EAX = 0x0470;
                else
                    EAX = CPUID;
                EBX = ECX = 0;
                EDX       = CPUID_FPU | CPUID_VME;
            } else
                EAX = EBX = ECX = EDX = 0;
            break;

        case CPU_ENH_Am486DX:
            if (!EAX) {
                EAX = 0x00000001;
                EBX = 0x68747541;/* AuthenticAMD */
                ECX = 0x444D4163;
                EDX = 0x69746E65;
            } else if (EAX == 1) {
                EAX = CPUID;
                EBX = ECX = 0;
                EDX       = CPUID_FPU;
            } else
                EAX = EBX = ECX = EDX = 0;
            break;

        case CPU_WINCHIP:
            if (!EAX) {
                EAX = 0x00000001;
                if (cpu_msr.fcr2 & (1 << 14)) {
                    EBX = cpu_msr.fcr3 >> 32;
                    ECX = cpu_msr.fcr3 & 0xffffffff;
                    EDX = cpu_msr.fcr2 >> 32;
                } else {
                    EBX = 0x746e6543; /* CentaurHauls */
                    ECX = 0x736c7561;
                    EDX = 0x48727561;
                }
            } else if (EAX == 1) {
                EAX = ((cpu_msr.fcr2 & 0x0ff0) ? ((cpu_msr.fcr2 & 0x0ff0) | (CPUID & 0xf00f)) : CPUID);
                EBX = ECX = 0;
                EDX       = CPUID_FPU | CPUID_DE | CPUID_TSC | CPUID_MSR;
                if (cpu_has_feature(CPU_FEATURE_CX8))
                    EDX |= CPUID_CMPXCHG8B;
                if (cpu_msr.fcr & (1 << 9))
                    EDX |= CPUID_MMX;
                /* MCE reports the FCR enable: set unless DMCE (bit 4) */
                if (!(cpu_msr.fcr & (1 << 4)))
                    EDX |= CPUID_MCE;
            } else if (EAX == 0xc0000000) {
                /* EAX is left as C0000000h: the machine-specific features
                   are there */
                EBX = ECX = EDX = 0;
            } else
                EAX = EBX = ECX = EDX = 0;
            break;

        case CPU_WINCHIP2:
            /* C0000000h to C0000005h alias 80000000h to 80000005h */
            if ((EAX >= 0xc0000000) && (EAX <= 0xc0000005))
                EAX = (EAX & 0x0000000f) | 0x80000000;
            switch (EAX) {
                case 0:
                    EAX = 0x00000001;
                    if (cpu_msr.fcr2 & (1 << 14)) {
                        EBX = cpu_msr.fcr3 >> 32;
                        ECX = cpu_msr.fcr3 & 0xffffffff;
                        EDX = cpu_msr.fcr2 >> 32;
                    } else {
                        EBX = 0x746e6543; /* CentaurHauls */
                        ECX = 0x736c7561;
                        EDX = 0x48727561;
                    }
                    break;
                case 1:
                    EAX = ((cpu_msr.fcr2 & 0x0ff0) ? ((cpu_msr.fcr2 & 0x0ff0) | (CPUID & 0xf00f)) : CPUID);
                    EBX = ECX = 0;
                    EDX       = CPUID_FPU | CPUID_DE | CPUID_TSC | CPUID_MSR;
                    if (cpu_has_feature(CPU_FEATURE_CX8))
                        EDX |= CPUID_CMPXCHG8B;
                    if (cpu_msr.fcr & (1 << 9))
                        EDX |= CPUID_MMX;
                    if (!(cpu_msr.fcr & (1 << 4)))
                        EDX |= CPUID_MCE;
                    break;
                case 0x80000000:
                    EAX = 0x80000005;
                    break;
                case 0x80000001:
                    EAX = CPUID;
                    EDX = CPUID_FPU | CPUID_DE | CPUID_TSC | CPUID_MSR;
                    if (cpu_has_feature(CPU_FEATURE_CX8))
                        EDX |= CPUID_CMPXCHG8B;
                    if (cpu_msr.fcr & (1 << 9))
                        EDX |= CPUID_MMX;
                    if (cpu_has_feature(CPU_FEATURE_3DNOW))
                        EDX |= CPUID_3DNOW;
                    if (!(cpu_msr.fcr & (1 << 4)))
                        EDX |= CPUID_MCE;
                    break;

                case 0x80000002: /* Processor name string */
                    EAX = 0x20544449; /* IDT WinChip 2 */
                    EBX = 0x436e6957;
                    ECX = 0x20706968;
                    /* "-3D" only while 3DNow! is enabled (FCR bit 20) */
                    EDX = (cpu_msr.fcr & (1 << 20)) ? 0x44332d32 : 0x00000032;
                    break;

                case 0x80000005:      /*Cache information*/
                    EBX = 0x08800880; /*TLBs*/
                    ECX = 0x20040120; /*L1 data cache*/
                    EDX = 0x20020120; /*L1 instruction cache*/
                    break;

                default:
                    EAX = EBX = ECX = EDX = 0;
                    break;
            }
            break;

        case CPU_P24T:
        case CPU_PENTIUM:
            if (!EAX) {
                EAX = 0x00000001;
                EBX = 0x756e6547; /* GenuineIntel */
                EDX = 0x49656e69;
                ECX = 0x6c65746e;
            } else if (EAX == 1) {
                EAX = CPUID;
                EBX = ECX = 0;
                EDX       = CPUID_FPU | CPUID_VME | CPUID_DE | CPUID_PSE | CPUID_TSC | CPUID_MSR | CPUID_CMPXCHG8B;
                if (cpu_s->cpu_type != CPU_P24T)
                    EDX |= CPUID_MCE;
                if (cpu_s->cpu_type == CPU_PENTIUM)
                    EDX = cpu_cpuid_apic_probe_flags(EDX);
            } else
                EAX = EBX = ECX = EDX = 0;
            break;

        case CPU_K5:
            if (!EAX) {
                EAX = 0x00000001;
                EBX = 0x68747541; /* AuthenticAMD */
                EDX = 0x69746E65;
                ECX = 0x444D4163;
            } else if (EAX == 1) {
                EAX = CPUID;
                EBX = ECX = 0;
                EDX       = CPUID_FPU | CPUID_VME | CPUID_DE | CPUID_PSE | CPUID_TSC | CPUID_MSR | CPUID_MCE | CPUID_CMPXCHG8B | CPUID_AMDPGE; /* 3BFh */
            } else
                EAX = EBX = ECX = EDX = 0;
            break;

        case CPU_5K86:
            switch (EAX) {
                case 0:
                    EAX = 0x00000001;
                    EBX = 0x68747541; /* AuthenticAMD */
                    EDX = 0x69746E65;
                    ECX = 0x444D4163;
                    break;
                case 1:
                    EAX = CPUID;
                    EBX = ECX = 0;
                    EDX       = CPUID_FPU | CPUID_VME | CPUID_DE | CPUID_PSE | CPUID_TSC | CPUID_MSR | CPUID_MCE | CPUID_CMPXCHG8B | CPUID_PGE; /* 21BFh */
                    break;
                case 0x80000000:
                    EAX = 0x80000005;
                    EBX = ECX = EDX = 0;
                    break;
                case 0x80000001:
                    EAX = CPUID;
                    EBX = ECX = 0;
                    EDX       = CPUID_FPU | CPUID_VME | CPUID_DE | CPUID_PSE | CPUID_TSC | CPUID_MSR | CPUID_MCE | CPUID_CMPXCHG8B | CPUID_PGE; /* 21BFh */
                    break;
                case 0x80000002:      /* Processor name string */
                    EAX = 0x2D444D41; /* AMD-K5(tm) Proce */
                    EBX = 0x7428354B;
                    ECX = 0x5020296D;
                    EDX = 0x65636F72;
                    break;
                case 0x80000003:      /* Processor name string */
                    EAX = 0x726F7373; /* ssor */
                    EBX = ECX = EDX = 0;
                    break;
                case 0x80000005:      /* Cache information */
                    EAX = 0;
                    EBX = 0x04800000; /* TLBs */
                    ECX = 0x08040120; /* L1 data cache */
                    EDX = 0x10040120; /* L1 instruction cache */
                    break;
                default:
                    EAX = EBX = ECX = EDX = 0;
                    break;
            }
            break;

        case CPU_K6:
            switch (EAX) {
                case 0:
                    EAX = 0x00000001;
                    EBX = 0x68747541; /* AuthenticAMD */
                    EDX = 0x69746E65;
                    ECX = 0x444D4163;
                    break;
                case 1:
                    EAX = CPUID;
                    EBX = ECX = 0;
                    EDX       = CPUID_FPU | CPUID_VME | CPUID_DE | CPUID_PSE | CPUID_TSC | CPUID_MSR | CPUID_MCE | CPUID_CMPXCHG8B | CPUID_MMX;
                    break;
                case 0x80000000:
                    EAX = 0x80000005;
                    EBX = ECX = EDX = 0;
                    break;
                case 0x80000001:
                    EAX = CPUID + 0x100;
                    EBX = ECX = 0;
                    EDX       = CPUID_FPU | CPUID_VME | CPUID_DE | CPUID_PSE | CPUID_TSC | CPUID_MSR | CPUID_MCE | CPUID_CMPXCHG8B | CPUID_AMDSEP | CPUID_MMX;
                    break;
                case 0x80000002:      /* Processor name string */
                    EAX = 0x2D444D41; /* AMD-K6tm w/ mult */
                    EBX = 0x6D74364B;
                    ECX = 0x202F7720;
                    EDX = 0x746C756D;
                    break;
                case 0x80000003:      /* Processor name string */
                    EAX = 0x64656D69; /* imedia extension */
                    EBX = 0x65206169;
                    ECX = 0x6E657478;
                    EDX = 0x6E6F6973;
                    break;
                case 0x80000004:      /* Processor name string */
                    EAX = 0x73;       /* s */
                    EBX = ECX = EDX = 0;
                    break;
                case 0x80000005:      /* Cache information */
                    EAX = 0;
                    EBX = 0x02800140; /* TLBs */
                    ECX = 0x20020220; /* L1 data cache */
                    EDX = 0x20020220; /* L1 instruction cache */
                    break;
                case 0x8FFFFFFF:      /* Easter egg */
                    EAX = 0x4778654E; /* NexGenerationAMD */
                    EBX = 0x72656E65;
                    ECX = 0x6F697461;
                    EDX = 0x444D416E;
                    break;
                default:
                    EAX = EBX = ECX = EDX = 0;
                    break;
            }
            break;

        case CPU_K6_2:
        case CPU_K6_2C:
            switch (EAX) {
                case 0:
                    EAX = 0x00000001;
                    EBX = 0x68747541; /* AuthenticAMD */
                    ECX = 0x444d4163;
                    EDX = 0x69746e65;
                    break;
                case 1:
                    EAX = CPUID;
                    EBX = ECX = 0;
                    EDX       = CPUID_FPU | CPUID_VME | CPUID_DE | CPUID_PSE | CPUID_TSC | CPUID_MSR | CPUID_MCE | CPUID_CMPXCHG8B | CPUID_MMX;
                    if (cpu_s->cpu_type == CPU_K6_2C)
                        EDX |= CPUID_PGE;
                    break;
                case 0x80000000:
                    EAX = 0x80000005;
                    EBX = ECX = EDX = 0;
                    break;
                case 0x80000001:
                    EAX = CPUID + 0x100;
                    EBX = ECX = 0;
                    EDX       = CPUID_FPU | CPUID_VME | CPUID_DE | CPUID_PSE | CPUID_TSC | CPUID_MSR | CPUID_MCE | CPUID_CMPXCHG8B | CPUID_SEP | CPUID_MMX | CPUID_3DNOW;
                    if (cpu_s->cpu_type == CPU_K6_2C)
                        EDX |= CPUID_PGE;
                    break;
                case 0x80000002:      /* Processor name string */
                    EAX = 0x2d444d41; /* AMD-K6(tm) 3D pr */
                    EBX = 0x7428364b;
                    ECX = 0x3320296d;
                    EDX = 0x72702044;
                    break;
                case 0x80000003:      /* Processor name string */
                    EAX = 0x7365636f; /* ocessor */
                    EBX = 0x00726f73;
                    ECX = 0x00000000;
                    EDX = 0x00000000;
                    break;
                case 0x80000005: /* Cache information */
                    EAX = 0;
                    EBX = 0x02800140; /* TLBs */
                    ECX = 0x20020220; /* L1 data cache */
                    EDX = 0x20020220; /* L1 instruction cache */
                    break;
                default:
                    EAX = EBX = ECX = EDX = 0;
                    break;
            }
            break;

        case CPU_K6_3:
            switch (EAX) {
                case 0:
                    EAX = 0x00000001;
                    EBX = 0x68747541; /* AuthenticAMD */
                    ECX = 0x444d4163;
                    EDX = 0x69746e65;
                    break;
                case 1:
                    EAX = CPUID;
                    EBX = ECX = 0;
                    EDX       = CPUID_FPU | CPUID_VME | CPUID_DE | CPUID_PSE | CPUID_TSC | CPUID_MSR | CPUID_MCE | CPUID_CMPXCHG8B | CPUID_PGE | CPUID_MMX;
                    break;
                case 0x80000000:
                    EAX = 0x80000006;
                    EBX = ECX = EDX = 0;
                    break;
                case 0x80000001:
                    EAX = CPUID + 0x100;
                    EBX = ECX = 0;
                    EDX       = CPUID_FPU | CPUID_VME | CPUID_DE | CPUID_PSE | CPUID_TSC | CPUID_MSR | CPUID_MCE | CPUID_CMPXCHG8B | CPUID_SEP | CPUID_PGE | CPUID_MMX | CPUID_3DNOW;
                    break;
                case 0x80000002:      /* Processor name string */
                    EAX = 0x2d444d41; /* AMD-K6(tm) 3D+ P */
                    EBX = 0x7428364b;
                    ECX = 0x3320296d;
                    EDX = 0x50202b44;
                    break;
                case 0x80000003:      /* Processor name string */
                    EAX = 0x65636f72; /* rocessor */
                    EBX = 0x726f7373;
                    ECX = 0x00000000;
                    EDX = 0x00000000;
                    break;
                case 0x80000005: /* Cache information */
                    EAX = 0;
                    EBX = 0x02800140; /* TLBs */
                    ECX = 0x20020220; /* L1 data cache */
                    EDX = 0x20020220; /* L1 instruction cache */
                    break;
                case 0x80000006: /* L2 Cache information */
                    EAX = EBX = EDX = 0;
                    ECX             = 0x01004220;
                    break;
                default:
                    EAX = EBX = ECX = EDX = 0;
                    break;
            }
            break;

        case CPU_K6_2P:
        case CPU_K6_3P:
            switch (EAX) {
                case 0:
                    EAX = 0x00000001;
                    EBX = 0x68747541; /* AuthenticAMD */
                    ECX = 0x444d4163;
                    EDX = 0x69746e65;
                    break;
                case 1:
                    EAX = CPUID;
                    EBX = ECX = 0;
                    EDX       = CPUID_FPU | CPUID_VME | CPUID_DE | CPUID_PSE | CPUID_TSC | CPUID_MSR | CPUID_MCE | CPUID_CMPXCHG8B | CPUID_PGE | CPUID_MMX;
                    break;
                case 0x80000000:
                    EAX = 0x80000007;
                    EBX = ECX = EDX = 0;
                    break;
                case 0x80000001:
                    EAX = CPUID + 0x100;
                    EBX = ECX = 0;
                    EDX       = CPUID_FPU | CPUID_VME | CPUID_DE | CPUID_PSE | CPUID_TSC | CPUID_MSR | CPUID_MCE | CPUID_CMPXCHG8B | CPUID_SEP | CPUID_MMX | CPUID_PGE | CPUID_3DNOW | CPUID_3DNOWE;
                    break;
                case 0x80000002:      /* Processor name string */
                    EAX = 0x2d444d41; /* AMD-K6(tm)-III P */
                    EBX = 0x7428364b;
                    ECX = 0x492d296d;
                    EDX = 0x50204949;
                    break;
                case 0x80000003:      /* Processor name string */
                    EAX = 0x65636f72; /* rocessor */
                    EBX = 0x726f7373;
                    ECX = 0x00000000;
                    EDX = 0x00000000;
                    break;
                case 0x80000005: /* Cache information */
                    EAX = 0;
                    EBX = 0x02800140; /* TLBs */
                    ECX = 0x20020220; /* L1 data cache */
                    EDX = 0x20020220; /* L1 instruction cache */
                    break;
                case 0x80000006: /* L2 Cache information */
                    EAX = EBX = EDX = 0;
                    if (cpu_s->cpu_type == CPU_K6_3P)
                        ECX = 0x01004220;
                    else
                        ECX = 0x00804220;
                    break;
                case 0x80000007: /* PowerNow information */
                    EAX = EBX = ECX = 0;
                    EDX             = 7;
                    break;
                default:
                    EAX = EBX = ECX = EDX = 0;
                    break;
            }
            break;

        case CPU_PENTIUMMMX:
            if (!EAX) {
                EAX = 0x00000001;
                EBX = 0x756e6547; /* GenuineIntel */
                EDX = 0x49656e69;
                ECX = 0x6c65746e;
            } else if (EAX == 1) {
                EAX = CPUID;
                EBX = ECX = 0;
                EDX       = CPUID_FPU | CPUID_VME | CPUID_DE | CPUID_PSE | CPUID_TSC | CPUID_MSR | CPUID_MCE | CPUID_CMPXCHG8B | CPUID_MMX;
                EDX       = cpu_cpuid_apic_probe_flags(EDX);
            } else
                EAX = EBX = ECX = EDX = 0;
            break;

        case CPU_Cx6x86:
            if (!EAX) {
                EAX = 0x00000001;
                EBX = 0x69727943; /* CyrixInstead */
                EDX = 0x736e4978;
                ECX = 0x64616574;
            } else if (EAX == 1) {
                EAX = CPUID;
                EBX = ECX = 0;
                EDX       = CPUID_FPU;
            } else
                EAX = EBX = ECX = EDX = 0;
            break;

        case CPU_Cx6x86L:
            if (!EAX) {
                EAX = 0x00000001;
                EBX = 0x69727943; /* CyrixInstead */
                EDX = 0x736e4978;
                ECX = 0x64616574;
            } else if (EAX == 1) {
                EAX = CPUID;
                EBX = ECX = 0;
                /* The 6x86L adds debug extensions and MOV CR4 (AN106) */
                EDX       = CPUID_FPU | CPUID_DE | CPUID_CMPXCHG8B;
            } else
                EAX = EBX = ECX = EDX = 0;
            break;

        case CPU_CxGX1:
            /* MediaGX MMX data book, 9.2: two standard levels and five
               extended ones. */
            switch (EAX) {
                case 0x00000000:
                    EAX = 0x00000002;
                    EBX = 0x69727943; /* CyrixInstead */
                    EDX = 0x736e4978;
                    ECX = 0x64616574;
                    break;
                case 0x00000001:
                    EAX = CPUID;
                    EBX = ECX = 0;
                    EDX       = CPUID_FPU | CPUID_TSC | CPUID_MSR | CPUID_CMPXCHG8B | CPUID_CMOV | CPUID_MMX;
                    break;
                case 0x00000002:
                    /* A 32-entry 4-way TLB of 4 KB pages, and a 16 KB 4-way
                       L1 cache of 16-byte lines; one execution is enough. */
                    EAX = 0x00007001;
                    EBX = ECX = 0;
                    EDX       = 0x00000080;
                    break;
                case 0x80000000:
                    EAX = 0x80000005;
                    EBX = ECX = EDX = 0;
                    break;
                case 0x80000001:
                    EAX = CPUID;
                    EBX = ECX = 0;
                    /* Bit 24: the 6x86MX multimedia extensions. */
                    EDX = CPUID_FPU | CPUID_TSC | CPUID_MSR | CPUID_CMPXCHG8B | CPUID_CMOV | CPUID_MMX | (1 << 24);
                    break;
                case 0x80000002 ... 0x80000004:
                    cpu_cpuid_name("Cyrix MediaGXtm MMXtm Enhanced", EAX - 0x80000002);
                    break;
                case 0x80000005:
                    EAX = EDX = 0;
                    EBX       = 0x00007001;
                    ECX       = 0x00000080;
                    break;
                default:
                    EAX = EBX = ECX = EDX = 0;
                    break;
            }
            break;

        case CPU_Cx6x86MX:
            if (!EAX) {
                EAX = 0x00000001;
                EBX = 0x69727943; /* CyrixInstead */
                EDX = 0x736e4978;
                ECX = 0x64616574;
            } else if (EAX == 1) {
                EAX = CPUID;
                EBX = ECX = 0;
                EDX       = CPUID_FPU | CPUID_DE | CPUID_TSC | CPUID_MSR | CPUID_CMPXCHG8B | CPUID_CMOV | CPUID_MMX | CPUID_PGE;
            } else
                EAX = EBX = ECX = EDX = 0;
            break;

        case CPU_PENTIUMPRO:
            if (!EAX) {
                EAX = 0x00000002;
                EBX = 0x756e6547; /* GenuineIntel */
                EDX = 0x49656e69;
                ECX = 0x6c65746e;
            } else if (EAX == 1) {
                EAX = CPUID;
                EBX = cpu_cpuid_apic_id_ebx();
                ECX = 0;
                EDX       = CPUID_FPU | CPUID_VME | CPUID_DE | CPUID_PSE | CPUID_TSC | CPUID_MSR | CPUID_PAE | CPUID_MCE | CPUID_CMPXCHG8B | CPUID_MTRR | CPUID_PGE | CPUID_MCA | CPUID_SEP | CPUID_CMOV;
                EDX       = cpu_cpuid_apic_probe_flags(EDX);
                /*
                   Return anything non-zero in bits 32-63 of the BIOS signature MSR
                   to indicate there has been an update.
                 */
                cpu_msr.bbl_cr_dx[3] = 0xffffffff00000000ULL;
            } else if (EAX == 2) {
                EAX = 0x03020101; /* Instruction TLB: 4 KB pages, 4-way set associative, 32 entries
                                     Instruction TLB: 4 MB pages, fully associative, 2 entries
                                     Data TLB: 4 KB pages, 4-way set associative, 64 entries */
                EBX = ECX = 0;
                EDX       = 0x06040a42; /* 2nd-level cache: 256 KB, 4-way set associative, 32-byte line size
                                           1st-level data cache: 8 KB, 2-way set associative, 32-byte line size
                                           Data TLB: 4 MB pages, 4-way set associative, 8 entries
                                           1st-level instruction cache: 8 KB, 4-way set associative, 32-byte line size */
            } else
                EAX = EBX = ECX = EDX = 0;
            break;

        case CPU_PENTIUM2:
            if (!EAX) {
                EAX = 0x00000002;
                EBX = 0x756e6547; /* GenuineIntel */
                EDX = 0x49656e69;
                ECX = 0x6c65746e;
            } else if (EAX == 1) {
                EAX = CPUID;
                EBX = cpu_cpuid_apic_id_ebx();
                ECX = 0;
                EDX       = CPUID_FPU | CPUID_VME | CPUID_DE | CPUID_PSE | CPUID_TSC | CPUID_MSR | CPUID_PAE | CPUID_MCE | CPUID_CMPXCHG8B | CPUID_MMX | CPUID_MTRR | CPUID_PGE | CPUID_MCA | CPUID_SEP | CPUID_CMOV;
                EDX       = cpu_cpuid_apic_probe_flags(EDX);
                /*
                   Return anything non-zero in bits 32-63 of the BIOS signature MSR
                   to indicate there has been an update.
                 */
                cpu_msr.bbl_cr_dx[3] = 0xffffffff00000000ULL;
            } else if (EAX == 2) {
                EAX = 0x03020101; /* Instruction TLB: 4 KB pages, 4-way set associative, 32 entries
                                     Instruction TLB: 4 MB pages, fully associative, 2 entries
                                     Data TLB: 4 KB pages, 4-way set associative, 64 entries */
                EBX = ECX = 0;
                EDX       = 0x0c040843; /* 2nd-level cache: 512 KB, 4-way set associative, 32-byte line size
                                           1st-level data cache: 16 KB, 4-way set associative, 32-byte line size
                                           Data TLB: 4 MB pages, 4-way set associative, 8 entries
                                           1st-level instruction cache: 16 KB, 4-way set associative, 32-byte line size */
            } else
                EAX = EBX = ECX = EDX = 0;
            break;

        case CPU_PENTIUM2D:
            if (!EAX) {
                EAX = 0x00000002;
                EBX = 0x756e6547; /* GenuineIntel */
                EDX = 0x49656e69;
                ECX = 0x6c65746e;
            } else if (EAX == 1) {
                EAX = CPUID;
                EBX = cpu_cpuid_apic_id_ebx();
                ECX = 0;
                EDX       = CPUID_FPU | CPUID_VME | CPUID_DE | CPUID_PSE | CPUID_TSC | CPUID_MSR | CPUID_PAE | CPUID_MCE | CPUID_CMPXCHG8B | CPUID_MMX | CPUID_MTRR | CPUID_PGE | CPUID_MCA | CPUID_SEP | CPUID_FXSR | CPUID_CMOV | CPUID_PAT | CPUID_PSE36;
                EDX       = cpu_cpuid_apic_probe_flags(EDX);
                /*
                   Return anything non-zero in bits 32-63 of the BIOS signature MSR
                   to indicate there has been an update.
                 */
                cpu_msr.bbl_cr_dx[3] = 0xffffffff00000000ULL;
            } else if (EAX == 2) {
                EAX = 0x03020101; /* Instruction TLB: 4 KB pages, 4-way set associative, 32 entries
                                     Instruction TLB: 4 MB pages, fully associative, 2 entries
                                     Data TLB: 4 KB pages, 4-way set associative, 64 entries */
                EBX = ECX = 0;
                if (cpu_f->package == CPU_PKG_SLOT2) /* Pentium II Xeon Drake */
                    EDX = 0x0c040844; /* 2nd-level cache: 1 MB, 4-way set associative, 32-byte line size
                                         1st-level data cache: 16 KB, 4-way set associative, 32-byte line size
                                         Data TLB: 4 MB pages, 4-way set associative, 8 entries
                                         1st-level instruction cache: 16 KB, 4-way set associative, 32-byte line size */
                else if (!strncmp(cpu_f->internal_name, "celeron", 7)) { /* Celeron */
                    if (CPUID >= 0x660) /* Mendocino */
                        EDX = 0x0c040841; /* 2nd-level cache: 128 KB, 4-way set associative, 32-byte line size */
                    else /* Covington */
                        EDX = 0x0c040840; /* No 2nd-level cache */
                } else /* Pentium II Deschutes and OverDrive */
                    EDX = 0x0c040843; /* 2nd-level cache: 512 KB, 4-way set associative, 32-byte line size */
            } else
                EAX = EBX = ECX = EDX = 0;
            break;

        case CPU_CYRIX3S:
            switch (EAX) {
                case 0:
                    EAX = 0x00000001;
                    if (cpu_msr.fcr2 & (1 << 14)) {
                        EBX = cpu_msr.fcr3 >> 32;
                        ECX = cpu_msr.fcr3 & 0xffffffff;
                        EDX = cpu_msr.fcr2 >> 32;
                    } else {
                        EBX = 0x746e6543; /* CentaurHauls */
                        ECX = 0x736c7561;
                        EDX = 0x48727561;
                    }
                    break;
                case 1:
                    EAX = ((cpu_msr.fcr2 & 0x0ff0) ? ((cpu_msr.fcr2 & 0x0ff0) | (CPUID & 0xf00f)) : CPUID);
                    EBX = ECX = 0;
                    EDX       = CPUID_FPU | CPUID_DE | CPUID_TSC | CPUID_MSR | CPUID_MCE | CPUID_MMX | CPUID_MTRR;
                    if (cpu_has_feature(CPU_FEATURE_CX8))
                        EDX |= CPUID_CMPXCHG8B;
                    if (cpu_msr.fcr & (1 << 7))
                        EDX |= CPUID_PGE;
                    break;
                case 0x80000000:
                    EAX = 0x80000005;
                    break;
                case 0x80000001:
                    EAX = CPUID;
                    EDX = CPUID_FPU | CPUID_DE | CPUID_TSC | CPUID_MSR | CPUID_MCE | CPUID_MMX | CPUID_MTRR | CPUID_3DNOW;
                    if (cpu_has_feature(CPU_FEATURE_CX8))
                        EDX |= CPUID_CMPXCHG8B;
                    if (cpu_msr.fcr & (1 << 7))
                        EDX |= CPUID_PGE;
                    break;
                case 0x80000002:      /* Processor name string */
                    EAX = 0x20414956; /* VIA Samuel */
                    EBX = 0x756d6153;
                    ECX = 0x00006c65;
                    EDX = 0x00000000;
                    break;
                case 0x80000005:      /* Cache information */
                    EBX = 0x08800880; /* TLBs */
                    ECX = 0x40040120; /* L1 data cache */
                    EDX = 0x40040120; /* L1 instruction cache: 64 KB, 4-way (Table 3-5) */
                    break;
                default:
                    EAX = EBX = ECX = EDX = 0;
                    break;
            }
            break;
    }
}

/* The BF[2:0] pins for the multiplier (21329, Table 13) */
static uint64_t
amd_k6_bf(void)
{
    if (cpu_dmulti == 3.0)
        return 5;
    if (cpu_dmulti == 6.0)
        return 6;
    if (cpu_dmulti == 3.5)
        return 7;
    if (cpu_dmulti == 4.5)
        return 0;
    if (cpu_dmulti == 5.0)
        return 1;
    if (cpu_dmulti == 4.0)
        return 2;
    if (cpu_dmulti == 5.5)
        return 3;
    return 4; /* 2.5x */
}

void
cpu_ven_reset(void)
{
    memset(&cpu_msr, 0, sizeof(cpu_msr));
    /* Vendor reset resyncs CPU-owned LAPIC mirrors before model-specific MSRs. */
    cpu_lapic_ven_reset();

    switch (cpu_s->cpu_type) {
        case CPU_WINCHIP:
        case CPU_WINCHIP2:
            cpu_msr.fcr      = (1 << 8) | (1 << 9) | (1 << 12) | (1 << 16) | (1 << 19) | (1 << 21);
            cpu_msr.mcr_ctrl = 0xf8000000;
            if (cpu_s->cpu_type == CPU_WINCHIP2) {
                cpu_msr.fcr      |= (1 << 18) | (1 << 20);
                cpu_msr.mcr_ctrl |= (1 << 17);
            }
            break;

        case CPU_K6_2P:
        case CPU_K6_3P:
        case CPU_K6_3:
        case CPU_K6_2C:
            /* PSOR: NOL2 (no L2 on the K6-2 CXT), the stepping in bits 7-4,
               bit 3 clear and the BF pins in bits 2-0 (21329, Table 13) */
            cpu_msr.amd_psor = ((cpu_s->cpu_type >= CPU_K6_3) ? 0x000ULL : 0x100ULL) | ((CPUID & 0xf) << 4) | amd_k6_bf();
            fallthrough;
        case CPU_K6_2:
        case CPU_K5:
        case CPU_5K86:
        case CPU_K6:
            cpu_msr.amd_efer = (cpu_s->cpu_type >= CPU_K6_2C) ? 2ULL : 0ULL;
            break;

        case CPU_Cx6x86MX:
            ccr0 = 0x00;
            ccr1 = 0x00;
            ccr2 = 0x00;
            ccr3 = 0x00;
            ccr4 = 0x80;
            ccr5 = 0x00;
            ccr6 = 0x00;
            memset(cpu_cur->_cyrix_ctx.arr, 0x00, 24);
            memset(cpu_cur->_cyrix_ctx.rcr, 0x00, 3);
            cyrix.arr[3].base = 0x00;
            cyrix.arr[3].size = 0; /* Disabled */
            cyrix.smhr &= ~SMHR_VALID;
            CPUID = cpu_s->cpuid_model;
            cpu_cur->_cyrix_ctx.reg_30 = 0xff;
            break;

        case CPU_PENTIUMPRO:
        case CPU_PENTIUM2:
        case CPU_PENTIUM2D:
            cpu_msr.mtrr_cap = 0x00000508ULL;
            cpu_msr.ebl_cr_poweron = 0x04000000; /* Low Power Mode Enable */

            /* 4 GB cacheable space on Deschutes 651h and later (including the 1632h
               Overdrive) according to the Pentium II Processor Specification Update.
               Covington 651h (no L2 cache) reports the same 512 MB value as Klamath. */
            if (CPUID >= (!strncmp(cpu_f->internal_name, "celeron", 7) ? 0x660 : 0x651))
                cpu_msr.bbl_cr_ctl3 |= 0x00300000;
            break;

        case CPU_CYRIX3S:
            cpu_msr.fcr = (1 << 7) | (1 << 8) | (1 << 9) | (1 << 12) | (1 << 16) | (1 << 18) | (1 << 19) |
                      (1 << 20) | (1 << 21);
            break;
    }
}

/* A read of the TSC through an MSR counts the compiled block's cycles so
   far, as RDTSC does: they reach the counter only through update_tsc().
   A due timer run there can reset the CPU; the registers then hold the
   reset state and the read returns nothing (nonzero). */
static int
tsc_msr_sync(void)
{
#ifdef USE_DYNAREC
    if (cpu_use_dynarec) {
        update_tsc();
        return x86_was_reset;
    }
#endif
    return 0;
}

void
cpu_RDMSR(void)
{
    const uint32_t old_eax = EAX;
    const uint32_t old_edx = EDX;
    /* P6: the top 18 bits of the number are ignored (see below); every
       lookup on that path uses this, never the raw ECX */
    uint32_t p6_msr = ECX & 0x00003fff;

    if ((CPL || (cpu_state.eflags & VM_FLAG)) && (cr0 & 1))
        x86gpf(NULL, 0);
    else  switch (cpu_s->cpu_type) {
        case CPU_IBM386SLC:
        case CPU_IBM486SLC:
        case CPU_IBM486BL:
            EAX = EDX = 0;
            switch (ECX) {
                /* Processor Operation Register */
                case 0x1000:
                    EAX = cpu_msr.ibm_por & ((cpu_s->cpu_type > CPU_IBM386SLC) ? 0xffeff : 0xfeff);
                    break;

                /* Cache Region Control Register */
                case 0x1001:
                    EAX = cpu_msr.ibm_crcr & 0xffffffff;
                    EDX = (cpu_msr.ibm_crcr >> 32) & 0x0000ffff;
                    break;

                /* Processor Operation Register */
                case 0x1002:
                    if ((cpu_s->cpu_type > CPU_IBM386SLC) && cpu_s->multi)
                        EAX = cpu_msr.ibm_por2 & 0x3f000000;
                    break;

                /* Processor Control Register */
                case 0x1004:
                    if (cpu_s->cpu_type > CPU_IBM486SLC)
                        EAX = cpu_msr.ibm_pcr & 0x00d6001a;
                    break;
            }
            break;

        case CPU_WINCHIP:
        case CPU_WINCHIP2:
            EAX = EDX = 0;
            switch (ECX) {
                /* Pentium Processor Parity Reversal Register */
                case 0x02:
                    EAX = cpu_msr.tr1;
                    break;
                /* Pentium Processor New Feature Control */
                case 0x0e:
                    EAX = cpu_msr.tr12;
                    break;
                /* Time Stamp Counter */
                case 0x10:
                    if (tsc_msr_sync())
                        break;
                    {
                        uint64_t cpu_tsc = tsc + cpu_cur->_tsc_offset;
                        EAX = cpu_tsc & 0xffffffff;
                        EDX = cpu_tsc >> 32;
                    }
                    break;
                /* Performance Monitor - Control and Event Select */
                case 0x11:
                    EAX = cpu_msr.cesr;
                    break;
                /* Performance Monitor - Event Counter 0 */
                case 0x12:
                    EAX = cpu_msr.pmc[0] & 0xffffffff;
                    EDX = cpu_msr.pmc[0] >> 32;
                    break;
                /* Performance Monitor - Event Counter 1 */
                case 0x13:
                    EAX = cpu_msr.pmc[1] & 0xffffffff;
                    EDX = cpu_msr.pmc[1] >> 32;
                    break;
                /* Feature Control Register */
                case 0x107:
                    EAX = cpu_msr.fcr;
                    break;
                /* Feature Control Register 2 */
                case 0x108:
                    EAX = cpu_msr.fcr2 & 0xffffffff;
                    EDX = cpu_msr.fcr2 >> 32;
                    break;
                /* Feature Control Register 4 */
                case 0x10a:
                    EAX = cpu_multi & 3;
                    break;
                /* Memory Configuration Register Control */
                case 0x120:
                    EAX = cpu_msr.mcr_ctrl;
                    break;
                /* Unknown */
                case 0x131:
                case 0x142 ... 0x145:
                case 0x147:
                case 0x150:
                case 0x151:
                    break;
            }
            break;

        case CPU_CYRIX3S:
            EAX = EDX = 0;
            switch (ECX) {
                /* Machine Check Exception Address */
                case 0x00:
                /* Machine Check Exception Type */
                case 0x01:
                    break;
                /* Time Stamp Counter */
                case 0x10:
                    if (tsc_msr_sync())
                        break;
                    {
                        uint64_t cpu_tsc = tsc + cpu_cur->_tsc_offset;
                        EAX = cpu_tsc & 0xffffffff;
                        EDX = cpu_tsc >> 32;
                    }
                    break;
                /* EBL_CR_POWERON - Processor Hard Power-On Configuration */
                case 0x2a:
                    EAX = 0xc4000000;
                    EDX = 0;
                    if (cpu_dmulti == 3)
                        EAX |= ((0 << 25) | (0 << 24) | (0 << 23) | (1 << 22));
                    else if (cpu_dmulti == 3.5)
                        EAX |= ((0 << 25) | (1 << 24) | (0 << 23) | (1 << 22));
                    else if (cpu_dmulti == 4)
                        EAX |= ((0 << 25) | (0 << 24) | (1 << 23) | (0 << 22));
                    else if (cpu_dmulti == 4.5)
                        EAX |= ((0 << 25) | (1 << 24) | (1 << 23) | (0 << 22));
                    else if (cpu_dmulti == 5)
                        EAX |= 0;
                    else if (cpu_dmulti == 5.5)
                        EAX |= ((0 << 25) | (1 << 24) | (0 << 23) | (0 << 22));
                    else if (cpu_dmulti == 6)
                        EAX |= ((1 << 25) | (0 << 24) | (1 << 23) | (1 << 22));
                    else if (cpu_dmulti == 6.5)
                        EAX |= ((1 << 25) | (1 << 24) | (1 << 23) | (1 << 22));
                    else if (cpu_dmulti == 7)
                        EAX |= ((1 << 25) | (0 << 24) | (0 << 23) | (1 << 22));
                    else
                        EAX |= ((0 << 25) | (0 << 24) | (0 << 23) | (1 << 22));
                    if (cpu_busspeed >= 84000000)
                        EAX |= (1 << 19);
                    break;
                /* PERFCTR0 - Performance Counter Register 0 - aliased to TSC */
                case 0xc1:
                    if (tsc_msr_sync())
                        break;
                    EAX = tsc & 0xffffffff;
                    EDX = (tsc >> 32) & 0xff;
                    break;
                /* PERFCTR1 - Performance Counter Register 1 */
                case 0xc2:
                    EAX = cpu_msr.perfctr[1] & 0xffffffff;
                    EDX = cpu_msr.perfctr[1] >> 32;
                    break;
                /* BBL_CR_CTL3 - L2 Cache Control Register 3 */
                case 0x11e:
                    EAX = 0x800000; /* L2 cache disabled */
                    break;
                /* EVNTSEL0 - Performance Counter Event Select 0 - hardcoded */
                case 0x186:
                    EAX = 0x470079;
                    break;
                /* EVNTSEL1 - Performance Counter Event Select 1 */
                case 0x187:
                    EAX = cpu_msr.evntsel[1] & 0xffffffff;
                    EDX = cpu_msr.evntsel[1] >> 32;
                    break;
                /* Feature Control Register */
                case 0x1107:
                    EAX = cpu_msr.fcr;
                    break;
                /* Feature Control Register 2 */
                case 0x1108:
                    EAX = cpu_msr.fcr2 & 0xffffffff;
                    EDX = cpu_msr.fcr2 >> 32;
                    break;
                /* ECX & 0: MTRRphysBase0 ... MTRRphysBase7
                   ECX & 1: MTRRphysMask0 ... MTRRphysMask7 */
                case 0x200 ... 0x20f:
                    if (ECX & 1) {
                        EAX = cpu_msr.mtrr_physmask[(ECX - 0x200) >> 1] & 0xffffffff;
                        EDX = cpu_msr.mtrr_physmask[(ECX - 0x200) >> 1] >> 32;
                    } else {
                        EAX = cpu_msr.mtrr_physbase[(ECX - 0x200) >> 1] & 0xffffffff;
                        EDX = cpu_msr.mtrr_physbase[(ECX - 0x200) >> 1] >> 32;
                    }
                    break;
                /* MTRRfix64K_00000 */
                case 0x250:
                    EAX = cpu_msr.mtrr_fix64k_8000 & 0xffffffff;
                    EDX = cpu_msr.mtrr_fix64k_8000 >> 32;
                    break;
                /* MTRRfix16K_80000 */
                case 0x258:
                    EAX = cpu_msr.mtrr_fix16k_8000 & 0xffffffff;
                    EDX = cpu_msr.mtrr_fix16k_8000 >> 32;
                    break;
                /* MTRRfix16K_A0000 */
                case 0x259:
                    EAX = cpu_msr.mtrr_fix16k_a000 & 0xffffffff;
                    EDX = cpu_msr.mtrr_fix16k_a000 >> 32;
                    break;
                /* MTRRfix4K_C0000 ... MTRRfix4K_F8000 */
                case 0x268 ... 0x26f:
                    EAX = cpu_msr.mtrr_fix4k[ECX - 0x268] & 0xffffffff;
                    EDX = cpu_msr.mtrr_fix4k[ECX - 0x268] >> 32;
                    break;
                /* MTRRdefType */
                case 0x2ff:
                    EAX = cpu_msr.mtrr_deftype & 0xffffffff;
                    EDX = cpu_msr.mtrr_deftype >> 32;
                    break;
            }
            break;

        case CPU_K5:
        case CPU_5K86:
        case CPU_K6:
        case CPU_K6_2:
        case CPU_K6_2C:
        case CPU_K6_3:
        case CPU_K6_2P:
        case CPU_K6_3P:
            EAX = 0;
            /* EDX is left unchanged when reading this MSR! */
            if (ECX != 0x82)
                EDX = 0;
            switch (ECX) {
                /* Machine Check Address Register */
                case 0x00000000:
                    EAX = cpu_msr.mcar & 0xffffffff;
                    EDX = cpu_msr.mcar >> 32;
                    break;
                /* Machine Check Type Register */
                case 0x00000001:
                    EAX = cpu_msr.mctr & 0xffffffff;
                    EDX = cpu_msr.mctr >> 32;
                    break;
                /* Test Register 12 (not on the K5) */
                case 0x0000000e:
                    if (cpu_s->cpu_type <= CPU_5K86)
                        goto amd_k_invalid_rdmsr;
                    EAX = cpu_msr.tr12;
                    break;
                /* Time Stamp Counter */
                case 0x00000010:
                    if (tsc_msr_sync())
                        break;
                    EAX = tsc & 0xffffffff;
                    EDX = tsc >> 32;
                    break;
                /* Array Access Register */
                case 0x00000082:
                    if (cpu_s->cpu_type > CPU_5K86)
                        goto amd_k_invalid_rdmsr;
                    EAX = cpu_msr.amd_aar & 0xffffffff;
                    /* EDX is left unchanged! */
                    break;
                /* Hardware Configuration Register (the K5 only) */
                case 0x00000083:
                    if (cpu_s->cpu_type > CPU_5K86)
                        goto amd_k_invalid_rdmsr;
                    EAX = cpu_msr.amd_hwcr & 0xffffffff;
                    EDX = cpu_msr.amd_hwcr >> 32;
                    break;
                /* Write Allocate Top-of-Memory and Control Register */
                case 0x00000085:
                    /* Models 1 to 3 from stepping 4 */
                    if ((cpu_s->cpu_type != CPU_5K86) || ((CPUID & 0xf) < 4))
                        goto amd_k_invalid_rdmsr;
                    EAX = cpu_msr.amd_watmcr & 0xffffffff;
                    EDX = cpu_msr.amd_watmcr >> 32;
                    break;
                /* Write Allocate Programmable Memory Range Register */
                case 0x00000086:
                    /* Models 1 to 3 from stepping 4 */
                    if ((cpu_s->cpu_type != CPU_5K86) || ((CPUID & 0xf) < 4))
                        goto amd_k_invalid_rdmsr;
                    EAX = cpu_msr.amd_wapmrr & 0xffffffff;
                    EDX = cpu_msr.amd_wapmrr >> 32;
                    break;
                /* Extended Feature Enable Register (not on the K5) */
                case 0xc0000080:
                    if (cpu_s->cpu_type <= CPU_5K86)
                        goto amd_k_invalid_rdmsr;
                    EAX = cpu_msr.amd_efer & 0xffffffff;
                    EDX = cpu_msr.amd_efer >> 32;
                    break;
                /* SYSCALL Target Address Register */
                case 0xc0000081:
                    if (cpu_s->cpu_type < CPU_K6_2)
                        goto amd_k_invalid_rdmsr;

                    EAX = cpu_msr.amd_star & 0xffffffff;
                    EDX = cpu_msr.amd_star >> 32;
                    break;
                /* Write-Handling Control Register (not on the K5) */
                case 0xc0000082:
                    if (cpu_s->cpu_type <= CPU_5K86)
                        goto amd_k_invalid_rdmsr;
                    EAX = cpu_msr.amd_whcr & 0xffffffff;
                    EDX = cpu_msr.amd_whcr >> 32;
                    break;
                /* UC/WC Cacheability Control Register */
                case 0xc0000085:
                    if (cpu_s->cpu_type < CPU_K6_2C)
                        goto amd_k_invalid_rdmsr;

                    EAX = cpu_msr.amd_uwccr & 0xffffffff;
                    EDX = cpu_msr.amd_uwccr >> 32;
                    break;
                /* Enhanced Power Management Register */
                case 0xc0000086:
                    if (cpu_s->cpu_type < CPU_K6_2P)
                        goto amd_k_invalid_rdmsr;

                    EAX = cpu_msr.amd_epmr & 0xffffffff;
                    EDX = cpu_msr.amd_epmr >> 32;
                    break;
                /* Processor State Observability Register */
                case 0xc0000087:
                    if (cpu_s->cpu_type < CPU_K6_2C)
                        goto amd_k_invalid_rdmsr;

                    EAX = cpu_msr.amd_psor & 0xffffffff;
                    EDX = cpu_msr.amd_psor >> 32;
                    break;
                /* Page Flush/Invalidate Register */
                case 0xc0000088:
                    if (cpu_s->cpu_type < CPU_K6_2C)
                        goto amd_k_invalid_rdmsr;

                    EAX = cpu_msr.amd_pfir & 0xffffffff;
                    EDX = cpu_msr.amd_pfir >> 32;
                    break;
                /* Level-2 Cache Array Access Register */
                case 0xc0000089:
                    if (cpu_s->cpu_type < CPU_K6_3)
                        goto amd_k_invalid_rdmsr;

                    EAX = cpu_msr.amd_l2aar & 0xffffffff;
                    EDX = cpu_msr.amd_l2aar >> 32;
                    break;
                default:
amd_k_invalid_rdmsr:
                    x86gpf(NULL, 0);
                    break;
            }
            break;

        case CPU_P24T:
        case CPU_PENTIUM:
        case CPU_PENTIUMMMX:
            EAX = EDX = 0;
            /* Filter out the upper 27 bits when ECX value is over 0x80000000, as per:
               Ralf Brown, Pentium Model-Specific Registers and What They Reveal.
               https://www.cs.cmu.edu/~ralf/papers/highmsr.html
               But leave the bit 31 intact to be able to handle both low and high
               MSRs in a single switch block. */
            switch (ECX & (ECX > 0x7fffffff ? 0x8000001f : 0x7fffffff)) {
                /* Machine Check Exception Address */
                case 0x00000000:
                case 0x80000000:
                    EAX = cpu_msr.mcar & 0xffffffff;
                    EDX = cpu_msr.mcar >> 32;
                    break;
                /* Machine Check Exception Type */
                case 0x00000001:
                case 0x80000001:
                    EAX = cpu_msr.mctr & 0xffffffff;
                    EDX = cpu_msr.mctr >> 32;
                    cpu_msr.mctr &= ~0x1; /* clear the machine check pending bit */
                    break;
                /* TR1 - Parity Reversal Test Register */
                case 0x00000002:
                case 0x80000002:
                    EAX = cpu_msr.tr1;
                    break;
                /* TR2 - Instruction Cache End Bit */
                case 0x00000004:
                case 0x80000004:
                    if (cpu_s->cpu_type == CPU_PENTIUMMMX)
                        goto pentium_invalid_rdmsr;
                    EAX = cpu_msr.tr2;
                    break;
                /* TR3 - Cache Test Data */
                case 0x00000005:
                case 0x80000005:
                    EAX = cpu_msr.tr3;
                    break;
                /* TR4 - Cache Test Tag */
                case 0x00000006:
                case 0x80000006:
                    EAX = cpu_msr.tr4;
                    break;
                /* TR5 - Cache Test Control */
                case 0x00000007:
                case 0x80000007:
                    EAX = cpu_msr.tr5;
                    break;
                /* TR6 - TLB Test Command */
                case 0x00000008:
                case 0x80000008:
                    EAX = cpu_msr.tr6;
                    break;
                /* TR7 - TLB Test Data */
                case 0x00000009:
                case 0x80000009:
                    EAX = cpu_msr.tr7;
                    break;
                /* TR9 - Branch Target Buffer Tag */
                case 0x0000000b:
                case 0x8000000b:
                    EAX = cpu_msr.tr9;
                    break;
                /* TR10 - Branch Target Buffer Target */
                case 0x0000000c:
                case 0x8000000c:
                    EAX = cpu_msr.tr10;
                    break;
                /* TR11 - Branch Target Buffer Control */
                case 0x0000000d:
                case 0x8000000d:
                    EAX = cpu_msr.tr11;
                    break;
                /* TR12 - New Feature Control */
                case 0x0000000e:
                case 0x8000000e:
                    EAX = cpu_msr.tr12;
                    break;
                /* Time Stamp Counter */
                case 0x00000010:
                case 0x80000010:
                    if (tsc_msr_sync())
                        break;
                    EAX = tsc & 0xffffffff;
                    EDX = tsc >> 32;
                    break;
                /* Performance Monitor - Control and Event Select */
                case 0x00000011:
                case 0x80000011:
                    EAX = cpu_msr.cesr;
                    break;
                /* Performance Monitor - Event Counter 0 */
                case 0x00000012:
                case 0x80000012:
                    EAX = cpu_msr.pmc[0] & 0xffffffff;
                    EDX = cpu_msr.pmc[0] >> 32;
                    break;
                /* Performance Monitor - Event Counter 1 */
                case 0x00000013:
                case 0x80000013:
                    EAX = cpu_msr.pmc[1] & 0xffffffff;
                    EDX = cpu_msr.pmc[1] >> 32;
                    break;
                /* Unknown */
                case 0x00000014:
                case 0x80000014:
                    if ((CPUID & 0xfff) <= 0x520)
                        goto pentium_invalid_rdmsr;
                    break;
                /* Unknown, possibly paging-related; initial value is 0004h,
                   becomes 0008h once paging is enabled */
                case 0x80000018:
                        EAX = ((cr0 & (1 << 31)) ? 0x00000008 : 0x00000004);
                    break;
                /* Floating point - last prefetched opcode
                   bits 10-8: low three bits of first byte of FP instruction
                   bits 7-0: second byte of floating-point instruction */
                case 0x80000019:
                    EAX = 0;
                    break;
                /* Floating point - last executed non-control opcode */
                case 0x8000001a:
                    EAX = 0;
                    break;
                /* Floating point - last non-control exception opcode - part
                   of FSTENV/FSAVE'd environment */
                case 0x8000001b:
                    EAX = cpu_msr.fp_last_xcpt;
                    break;
                /* Unknown */
                case 0x8000001c:
                    EAX = 0x00000004;
                    break;
                /* Probe Mode Control */
                case 0x8000001d:
                    EAX = cpu_msr.probe_ctl;
                    break;
                /* Unknown, possibly scratchpad register */
                case 0x8000001e:
                    EAX = cpu_msr.ecx8000001e;
                    break;
                /* Unknown, possibly scratchpad register */
                case 0x8000001f:
                    EAX = cpu_msr.ecx8000001f;
                    break;
                /* Reserved/Unimplemented */
                case 0x80000003:
                case 0x8000000a:
                case 0x8000000f:
                case 0x80000015 ... 0x80000017:
                    EAX = (ECX & 0x1f) * 2;
                    break;
                default:
pentium_invalid_rdmsr:
                    cpu_log("RDMSR: Invalid MSR: %08X\n", ECX);
                    x86gpf(NULL, 0);
                    break;
            }
            cpu_log("RDMSR: ECX = %08X, val = %08X%08X\n", ECX, EDX, EAX);
            break;

        case CPU_CxGX1:
            /* The MediaGX MMX has the Time Stamp Counter (3.3.3). The AEWIN
               AW-H602's Award BIOS reads 70000001h at POST with no #GP
               handler, looking for "Geod": National's GX1 keeps its CPUID
               vendor string in 70000001h-70000003h, and the BIOS then writes
               "CyrixInstead" there. Other MSRs do not fault. */
            if (ECX == 0x10) {
                EAX = tsc & 0xffffffff;
                EDX = tsc >> 32;
            } else if ((ECX >= 0x70000001) && (ECX <= 0x70000003)) {
                EAX = gxm.vendor_msr[ECX - 0x70000001];
                EDX = 0x00000000;
            } else
                EAX = EDX = 0x00000000;
            break;

        case CPU_Cx6x86:
        case CPU_Cx6x86L:
        case CPU_Cx6x86MX:
            switch (ECX) {
                /* Test Data */
                case 0x03:
                    EAX = cpu_msr.tr3;
                    break;
                /* Test Address */
                case 0x04:
                    EAX = cpu_msr.tr4;
                    break;
                /* Test Command/Status */
                case 0x05:
                    EAX = cpu_msr.tr5;
                    break;
                /* Time Stamp Counter */
                case 0x10:
                    if (tsc_msr_sync())
                        break;
                    {
                        uint64_t cpu_tsc = tsc + cpu_cur->_tsc_offset;
                        EAX = cpu_tsc & 0xffffffff;
                        EDX = cpu_tsc >> 32;
                    }
                    break;
                /* Performance Monitor - Control and Event Select */
                case 0x11:
                    EAX = cpu_msr.cesr;
                    break;
                /* Performance Monitor - Event Counter 0 */
                case 0x12:
                    EAX = cpu_msr.pmc[0] & 0xffffffff;
                    EDX = cpu_msr.pmc[0] >> 32;
                    break;
                /* Performance Monitor - Event Counter 1 */
                case 0x13:
                    EAX = cpu_msr.pmc[1] & 0xffffffff;
                    EDX = cpu_msr.pmc[1] >> 32;
                    break;
            }
            cpu_log("RDMSR: ECX = %08X, val = %08X%08X\n", ECX, EDX, EAX);
            break;

        case CPU_PENTIUMPRO:
        case CPU_PENTIUM2:
        case CPU_PENTIUM2D:
            EAX = EDX = 0;
            /* Per RichardG's probing of a real Deschutes using my RDMSR tool,
               we have discovered that the top 18 bits are filtered out. */
            switch (p6_msr) {
                /* Machine Check Exception Address */
                case 0x00:
                /* Machine Check Exception Type */
                case 0x01:
                    break;
                /* Time Stamp Counter */
                case 0x10:
                    if (tsc_msr_sync())
                        break;
                    {
                        uint64_t cpu_tsc = tsc + cpu_cur->_tsc_offset;
                        EAX = cpu_tsc & 0xffffffff;
                        EDX = cpu_tsc >> 32;
                    }
                    break;
                /* IA32_PLATFORM_ID - Platform ID */
                case 0x17:
                    if (cpu_s->cpu_type < CPU_PENTIUM2D)
                        goto i686_invalid_rdmsr;

                    if (cpu_f->package == CPU_PKG_SLOT2)
                        EDX |= (1 << 19);
                    else if (cpu_f->package == CPU_PKG_SOCKET370)
                        EDX |= (1 << 20);
                    break;
                /* Unknown */
                case 0x18:
                    break;
                /* IA32_APIC_BASE - APIC Base Address */
                case 0x1B:
                    if (cpu_apic_feature_enabled()) {
                        /* Active APIC model reads IA32_APIC_BASE from per-LAPIC CPU state. */
                        uint64_t apic_base_msr = cpu_apic_base_msr_read_current();

                        EAX = apic_base_msr & 0xffffffff;
                        EDX = apic_base_msr >> 32;
                    } else {
                        EAX = cpu_msr.apic_base & 0xffffffff;
                        EDX = cpu_msr.apic_base >> 32;
                    }
                    cpu_log("APIC_BASE read : %08X%08X\n", EDX, EAX);
                    break;
                /* Unknown (undocumented?) MSR used by the Hyper-V BIOS */
                case 0x20:
                    EAX = cpu_msr.ecx20 & 0xffffffff;
                    EDX = cpu_msr.ecx20 >> 32;
                    break;
                /* Unknown */
                case 0x21:
                    if (cpu_s->cpu_type == CPU_PENTIUMPRO)
                        goto i686_invalid_rdmsr;
                    break;
                /* EBL_CR_POWERON - Processor Hard Power-On Configuration */
                case 0x2a:
                    /* Bits 1-4, 6, 7 and 26 read back what was written */
                    EAX = (0xc4000000 & ~0x040000de) | cpu_msr.ebl_cr_poweron;
                    EDX = 0;
                    if (cpu_dmulti == 2.5)
                        EAX |= ((0 << 25) | (1 << 24) | (1 << 23) | (1 << 22));
                    else if (cpu_dmulti == 3)
                        EAX |= ((0 << 25) | (0 << 24) | (0 << 23) | (1 << 22));
                    else if (cpu_dmulti == 3.5)
                        EAX |= ((0 << 25) | (1 << 24) | (0 << 23) | (1 << 22));
                    else if (cpu_dmulti == 4)
                        EAX |= ((0 << 25) | (0 << 24) | (1 << 23) | (0 << 22));
                    else if (cpu_dmulti == 4.5)
                        EAX |= ((0 << 25) | (1 << 24) | (1 << 23) | (0 << 22));
                    else if (cpu_dmulti == 5)
                        EAX |= 0;
                    else if (cpu_dmulti == 5.5)
                        EAX |= ((0 << 25) | (1 << 24) | (0 << 23) | (0 << 22));
                    else if (cpu_dmulti == 6)
                        EAX |= ((1 << 25) | (0 << 24) | (1 << 23) | (1 << 22));
                    else if (cpu_dmulti == 6.5)
                        EAX |= ((1 << 25) | (1 << 24) | (1 << 23) | (1 << 22));
                    else if (cpu_dmulti == 7)
                        EAX |= ((1 << 25) | (0 << 24) | (0 << 23) | (1 << 22));
                    else if (cpu_dmulti == 7.5)
                        EAX |= ((1 << 25) | (1 << 24) | (0 << 23) | (1 << 22));
                    else if (cpu_dmulti == 8)
                        EAX |= ((1 << 25) | (0 << 24) | (1 << 23) | (0 << 22));
                    else
                        EAX |= ((0 << 25) | (1 << 24) | (1 << 23) | (1 << 22));
                    if (cpu_s->cpu_type != CPU_PENTIUMPRO) {
                        if (cpu_busspeed >= 84000000)
                            EAX |= (1 << 19);
                    }
                    break;
                /* Unknown */
                case 0x32:
                    if (cpu_s->cpu_type == CPU_PENTIUMPRO)
                        goto i686_invalid_rdmsr;
                    break;
                /* TEST_CTL - Test Control Register */
                case 0x33:
                    EAX = cpu_msr.test_ctl;
                    break;
                /* Unknown */
                case 0x34:
                case 0x3a:
                case 0x3b:
                case 0x50 ... 0x54:
                    break;
                /* BIOS_UPDT_TRIG - BIOS Update Trigger */
                case 0x79:
                    EAX = cpu_msr.bios_updt & 0xffffffff;
                    EDX = cpu_msr.bios_updt >> 32;
                    break;
                /* BBL_CR_D0 ... BBL_CR_D3 - Chunk 0..3 Data Register
                   8Bh: BIOS_SIGN - BIOS Update Signature */
                case 0x88 ... 0x8b:
                    EAX = cpu_msr.bbl_cr_dx[p6_msr - 0x88] & 0xffffffff;
                    EDX = cpu_msr.bbl_cr_dx[p6_msr - 0x88] >> 32;
                    break;
                /* Unknown */
                case 0xae:
                    break;
                /* PERFCTR0 - Performance Counter Register 0 */
                case 0xc1:
                /* PERFCTR1 - Performance Counter Register 1 */
                case 0xc2:
                    EAX = cpu_msr.perfctr[p6_msr - 0xC1] & 0xffffffff;
                    EDX = cpu_msr.perfctr[p6_msr - 0xC1] >> 32;
                    break;
                /* MTRRcap */
                case 0xfe:
                    EAX = cpu_msr.mtrr_cap & 0xffffffff;
                    EDX = cpu_msr.mtrr_cap >> 32;
                    break;
                /* BBL_CR_ADDR - L2 Cache Address Register */
                case 0x116:
                    EAX = cpu_msr.bbl_cr_addr & 0xffffffff;
                    EDX = cpu_msr.bbl_cr_addr >> 32;
                    break;
                /* BBL_CR_DECC - L2 Cache Date ECC Register */
                case 0x118:
                    EAX = cpu_msr.bbl_cr_decc & 0xffffffff;
                    EDX = cpu_msr.bbl_cr_decc >> 32;
                    break;
                /* BBL_CR_CTL - L2 Cache Control Register */
                case 0x119:
                    EAX = cpu_msr.bbl_cr_ctl & 0xffffffff;
                    EDX = cpu_msr.bbl_cr_ctl >> 32;
                    break;
                /* BBL_CR_TRIG - L2 Cache Trigger Register */
                case 0x11a:
                    EAX = cpu_msr.bbl_cr_trig & 0xffffffff;
                    EDX = cpu_msr.bbl_cr_trig >> 32;
                    break;
                /* BBL_CR_BUSY - L2 Cache Busy Register */
                case 0x11b:
                    EAX = cpu_msr.bbl_cr_busy & 0xffffffff;
                    EDX = cpu_msr.bbl_cr_busy >> 32;
                    break;
                /* BBL_CR_CTL3 - L2 Cache Control Register 3 */
                case 0x11e:
                    EAX = cpu_msr.bbl_cr_ctl3 & 0xffffffff;
                    EDX = cpu_msr.bbl_cr_ctl3 >> 32;
                    break;
                /* Unknown */
                case 0x131:
                case 0x14e ... 0x151:
                case 0x154:
                case 0x15b:
                case 0x15f:
                    break;
                /* SYSENTER_CS - SYSENTER target CS */
                case 0x174:
                    EAX &= 0xffff0000;
                    EAX |= cpu_msr.sysenter_cs;
                    EDX = 0x00000000;
                    break;
                /* SYSENTER_ESP - SYSENTER target ESP */
                case 0x175:
                    EAX = cpu_msr.sysenter_esp;
                    EDX = 0x00000000;
                    break;
                /* SYSENTER_EIP - SYSENTER target EIP */
                case 0x176:
                    EAX = cpu_msr.sysenter_eip;
                    EDX = 0x00000000;
                    break;
                /* MCG_CAP - Machine Check Global Capability */
                case 0x179:
                    EAX = 0x00000105;
                    EDX = 0x00000000;
                    break;
                /* MCG_STATUS - Machine Check Global Status */
                case 0x17a:
                    EAX = cpu_msr.mcg_status;
                    break;
                /* MCG_CTL - Machine Check Global Control */
                case 0x17b:
                    EAX = cpu_msr.mcg_ctl & 0xffffffff;
                    EDX = cpu_msr.mcg_ctl >> 32;
                    break;
                /* EVNTSEL0 - Performance Counter Event Select 0 */
                case 0x186:
                /* EVNTSEL1 - Performance Counter Event Select 1 */
                case 0x187:
                    EAX = cpu_msr.evntsel[p6_msr - 0x186] & 0xffffffff;
                    EDX = cpu_msr.evntsel[p6_msr - 0x186] >> 32;
                    break;
                /* Unknown */
                case 0x1d3:
                    break;
                /* DEBUGCTLMSR - Debugging Control Register */
                case 0x1d9:
                    EAX = cpu_msr.debug_ctl;
                    break;
                /* LASTBRANCHFROMIP - address from which a branch was last taken */
                case 0x1db:
                /* LASTBRANCHTOIP - destination address of the last taken branch instruction */
                case 0x1dc:
                /* LASTINTFROMIP - address at which an interrupt last occurred */
                case 0x1dd:
                /* LASTINTTOIP - address to which the last interrupt caused a branch */
                case 0x1de:
                    break;
                /* ROB_CR_BKUPTMPDR6 */
                case 0x1e0:
                    EAX = cpu_msr.rob_cr_bkuptmpdr6;
                    break;
                /* ECX & 0: MTRRphysBase0 ... MTRRphysBase7
                   ECX & 1: MTRRphysMask0 ... MTRRphysMask7 */
                case 0x200 ... 0x20f:
                    if (p6_msr & 1) {
                        EAX = cpu_msr.mtrr_physmask[(p6_msr - 0x200) >> 1] & 0xffffffff;
                        EDX = cpu_msr.mtrr_physmask[(p6_msr - 0x200) >> 1] >> 32;
                    } else {
                        EAX = cpu_msr.mtrr_physbase[(p6_msr - 0x200) >> 1] & 0xffffffff;
                        EDX = cpu_msr.mtrr_physbase[(p6_msr - 0x200) >> 1] >> 32;
                    }
                    break;
                /* MTRRfix64K_00000 */
                case 0x250:
                    EAX = cpu_msr.mtrr_fix64k_8000 & 0xffffffff;
                    EDX = cpu_msr.mtrr_fix64k_8000 >> 32;
                    break;
                /* MTRRfix16K_80000 */
                case 0x258:
                    EAX = cpu_msr.mtrr_fix16k_8000 & 0xffffffff;
                    EDX = cpu_msr.mtrr_fix16k_8000 >> 32;
                    break;
                /* MTRRfix16K_A0000 */
                case 0x259:
                    EAX = cpu_msr.mtrr_fix16k_a000 & 0xffffffff;
                    EDX = cpu_msr.mtrr_fix16k_a000 >> 32;
                    break;
                /* MTRRfix4K_C0000 ... MTRRfix4K_F8000 */
                case 0x268 ... 0x26f:
                    EAX = cpu_msr.mtrr_fix4k[p6_msr - 0x268] & 0xffffffff;
                    EDX = cpu_msr.mtrr_fix4k[p6_msr - 0x268] >> 32;
                    break;
                /* Page Attribute Table */
                case 0x277:
                    if (cpu_s->cpu_type < CPU_PENTIUM2D)
                        goto i686_invalid_rdmsr;
                    EAX = cpu_msr.pat & 0xffffffff;
                    EDX = cpu_msr.pat >> 32;
                    break;
                /* Unknown */
                case 0x280:
                    if (cpu_s->cpu_type == CPU_PENTIUMPRO)
                        goto i686_invalid_rdmsr;
                    break;
                /* MTRRdefType */
                case 0x2ff:
                    EAX = cpu_msr.mtrr_deftype & 0xffffffff;
                    EDX = cpu_msr.mtrr_deftype >> 32;
                    break;
                /* MC0_CTL - Machine Check 0 Control */
                case 0x400:
                /* MC1_CTL - Machine Check 1 Control */
                case 0x404:
                /* MC2_CTL - Machine Check 2 Control */
                case 0x408:
                /* MC4_CTL - Machine Check 4 Control */
                case 0x40c:
                /* MC3_CTL - Machine Check 3 Control */
                case 0x410:
                    EAX = cpu_msr.mca_ctl[(p6_msr - 0x400) >> 2] & 0xffffffff;
                    EDX = cpu_msr.mca_ctl[(p6_msr - 0x400) >> 2] >> 32;
                    break;
                /* MC0_STATUS - Machine Check 0 Status */
                case 0x401:
                /* MC0_ADDR - Machine Check 0 Address */
                case 0x402:
                /* MC1_STATUS - Machine Check 1 Status */
                case 0x405:
                /* MC1_ADDR - Machine Check 1 Address */
                case 0x406:
                /* MC2_STATUS - Machine Check 2 Status */
                case 0x409:
                /* MC2_ADDR - Machine Check 2 Address */
                case 0x40a:
                /* MC4_STATUS - Machine Check 4 Status */
                case 0x40d:
                /* MC3_STATUS - Machine Check 3 Status */
                case 0x411:
                /* MC3_ADDR - Machine Check 3 Address */
                case 0x412:
                    break;
                /* Unknown */
                case 0x570:
                    EAX = cpu_msr.ecx570 & 0xffffffff;
                    EDX = cpu_msr.ecx570 >> 32;
                    break;
                /* Unknown, possibly debug registers? */
                case 0x1000 ... 0x1007:
                /* Unknown, possibly control registers? */
                case 0x2000:
                case 0x2002 ... 0x2004:
                    break;
                default:
i686_invalid_rdmsr:
                    cpu_log("RDMSR: Invalid MSR: %08X\n", ECX);
                    x86gpf(NULL, 0);
                    break;
            }
            break;
    }

    /* A rejected MSR is a fault: its destination registers have not been
       written, including on model paths that initialize them to zero. */
    if (cpu_state.abrt) {
        EAX = old_eax;
        EDX = old_edx;
    }
    cpu_log("RDMSR %08X %08X%08X\n", ECX, EDX, EAX);
}

/* P6 MTRR memory types: UC, WC, WT, WP and WB; the rest are #GP */
static int
mtrr_type_valid(uint8_t type)
{
    return (type <= 1) || ((type >= 4) && (type <= 6));
}

/* A fixed-range MTRR holds eight type bytes */
static int
mtrr_fixed_valid(uint32_t lo, uint32_t hi)
{
    for (int i = 0; i < 4; i++) {
        if (!mtrr_type_valid((lo >> (i << 3)) & 0xff) || !mtrr_type_valid((hi >> (i << 3)) & 0xff))
            return 0;
    }
    return 1;
}

void
cpu_WRMSR(void)
{
    uint64_t temp;
    /* P6: the top 18 bits of the number are ignored (see below); every
       lookup on that path uses this, never the raw ECX */
    uint32_t p6_msr = ECX & 0x00003fff;

    cpu_log("WRMSR %08X %08X%08X\n", ECX, EDX, EAX);

    if ((CPL || (cpu_state.eflags & VM_FLAG)) && (cr0 & 1))
        x86gpf(NULL, 0);
    else  switch (cpu_s->cpu_type) {
        case CPU_IBM386SLC:
        case CPU_IBM486SLC:
        case CPU_IBM486BL:
            switch (ECX) {
                /* Processor Operation Register */
                case 0x1000:
                    cpu_msr.ibm_por           = EAX & ((cpu_s->cpu_type > CPU_IBM386SLC) ? 0xffeff : 0xfeff);
                    cpu_cache_int_enabled = (EAX & (1 << 7));
                    break;
                /* Cache Region Control Register */
                case 0x1001:
                    cpu_msr.ibm_crcr = EAX | ((uint64_t) (EDX & 0x0000ffff) << 32);
                    break;
                /* Processor Operation Register */
                case 0x1002:
                    if ((cpu_s->cpu_type > CPU_IBM386SLC) && cpu_s->multi)
                        cpu_msr.ibm_por2 = EAX & 0x3f000000;
                    break;
                /* Processor Control Register */
                case 0x1004:
                    if (cpu_s->cpu_type > CPU_IBM486SLC)
                        cpu_msr.ibm_pcr = EAX & 0x00d6001a;
                    break;
            }
            break;

        case CPU_WINCHIP:
        case CPU_WINCHIP2:
            switch (ECX) {
                /* Pentium Processor Parity Reversal Register */
                case 0x02:
                    cpu_msr.tr1 = EAX & 2;
                    break;
                /* Pentium Processor New Feature Control */
                case 0x0e:
                    cpu_msr.tr12 = EAX & 0x248;
                    break;
                /* Time Stamp Counter */
                case 0x10:
                    {
                        uint64_t val = EAX | ((uint64_t) EDX << 32);
                        if (cpu_cur == &cpu_bsp) {
                            cpu_cur->_tsc_offset = 0;
                            timer_set_new_tsc(val);
                        } else {
                            cpu_cur->_tsc_offset = (int64_t) (val - tsc);
                        }
                    }
                    break;
                /* Performance Monitor - Control and Event Select */
                case 0x11:
                    cpu_msr.cesr = EAX & 0xff00ff;
                    break;
                /* Performance Monitor - Event Counter 0 */
                case 0x12:
                    cpu_msr.pmc[0] = EAX | ((uint64_t) EDX << 32);
                    break;
                /* Performance Monitor - Event Counter 1 */
                case 0x13:
                    cpu_msr.pmc[1] = EAX | ((uint64_t) EDX << 32);
                    break;
                /* Feature Control Register */
                case 0x107:
                    cpu_msr.fcr = EAX;
                    if (EAX & (1 << 9))
                        cpu_features |= CPU_FEATURE_MMX;
                    else
                        cpu_features &= ~CPU_FEATURE_MMX;
                    if (EAX & (1 << 1))
                        cpu_features |= CPU_FEATURE_CX8;
                    else
                        cpu_features &= ~CPU_FEATURE_CX8;
                    if ((EAX & (1 << 20)) && cpu_s->cpu_type >= CPU_WINCHIP2)
                        cpu_features |= CPU_FEATURE_3DNOW;
                    else
                        cpu_features &= ~CPU_FEATURE_3DNOW;
                    if (EAX & (1 << 29))
                        CPUID = 0;
                    else
                        CPUID = cpu_s->cpuid_model;
                    break;
                /* Feature Control Register 2 */
                case 0x108:
                    cpu_msr.fcr2 = EAX | ((uint64_t) EDX << 32);
                    break;
                /* Feature Control Register 3 */
                case 0x109:
                    cpu_msr.fcr3 = EAX | ((uint64_t) EDX << 32);
                    break;
                /* Memory Configuration Register 0..7 */
                case 0x110 ... 0x117:
                    temp = ECX - 0x110;
                    if (cpu_s->cpu_type == CPU_WINCHIP2) {
                        if (EAX & 0x1f)
                            cpu_msr.mcr_ctrl |= (1 << (temp + 9));
                        else
                            cpu_msr.mcr_ctrl &= ~(1 << (temp + 9));
                    }
                    cpu_msr.mcr[temp] = EAX | ((uint64_t) EDX << 32);
                    break;
                /* Memory Configuration Register Control */
                case 0x120:
                    cpu_msr.mcr_ctrl = EAX & ((cpu_s->cpu_type == CPU_WINCHIP2) ? 0x1df : 0x1f);
                    break;
                /* Unknown */
                case 0x131:
                case 0x142 ... 0x145:
                case 0x147:
                case 0x150:
                case 0x151:
                    break;
            }
            break;

        case CPU_CYRIX3S:
            switch (ECX) {
                /* Machine Check Exception Address */
                case 0x00:
                /* Machine Check Exception Type */
                case 0x01:
                    break;
                /* Time Stamp Counter */
                case 0x10:
                    /* A write clears the upper 32 bits (datasheet 5.9) */
                    if (cpu_cur == &cpu_bsp) {
                        cpu_cur->_tsc_offset = 0;
                        timer_set_new_tsc(EAX);
                    } else {
                        cpu_cur->_tsc_offset = (int64_t) ((uint64_t) EAX - tsc);
                    }
                    break;
                /* PERFCTR0 - Performance Counter Register 0 - aliased to TSC */
                case 0xc1:
                    break;
                /* PERFCTR1 - Performance Counter Register 1: 32 bits, EDX is 0 */
                case 0xc2:
                    cpu_msr.perfctr[1] = EAX;
                    break;
                /* BBL_CR_CTL3 - L2 Cache Control Register 3 */
                case 0x11e:
                /* EVNTSEL0 - Performance Counter Event Select 0 - hardcoded */
                case 0x186:
                    break;
                /* EVNTSEL1 - Performance Counter Event Select 1 */
                case 0x187:
                    cpu_msr.evntsel[1] = EAX | ((uint64_t) EDX << 32);
                    break;
                /* Feature Control Register */
                case 0x1107:
                    cpu_msr.fcr = EAX;
                    if (EAX & (1 << 1))
                        cpu_features |= CPU_FEATURE_CX8;
                    else
                        cpu_features &= ~CPU_FEATURE_CX8;
                    /* EPGE: with it clear, setting CR4.PGE is ignored */
                    if (EAX & (1 << 7)) {
                        cpu_CR4_mask |= CR4_PGE;
                        cpu_CR4_ignore &= ~CR4_PGE;
                    } else {
                        cpu_CR4_mask &= ~CR4_PGE;
                        cpu_CR4_ignore |= CR4_PGE;
                        if (cr4 & CR4_PGE) {
                            cr4 &= ~CR4_PGE;
                            flushmmucache();
                        }
                    }
                    break;
                /* Feature Control Register 2 */
                case 0x1108:
                    cpu_msr.fcr2 = EAX | ((uint64_t) EDX << 32);
                    break;
                /* Feature Control Register 3 */
                case 0x1109:
                    cpu_msr.fcr3 = EAX | ((uint64_t) EDX << 32);
                    break;
                /* ECX & 0: MTRRphysBase0 ... MTRRphysBase7
                   ECX & 1: MTRRphysMask0 ... MTRRphysMask7 */
                case 0x200 ... 0x20f:
                    if (ECX & 1)
                        cpu_msr.mtrr_physmask[(ECX - 0x200) >> 1] = EAX | ((uint64_t) EDX << 32);
                    else
                        cpu_msr.mtrr_physbase[(ECX - 0x200) >> 1] = EAX | ((uint64_t) EDX << 32);
                    cpu_car_update();
                    break;
                /* MTRRfix64K_00000 */
                case 0x250:
                    cpu_msr.mtrr_fix64k_8000 = EAX | ((uint64_t) EDX << 32);
                    break;
                /* MTRRfix16K_80000 */
                case 0x258:
                    cpu_msr.mtrr_fix16k_8000 = EAX | ((uint64_t) EDX << 32);
                    break;
                /* MTRRfix16K_A0000 */
                case 0x259:
                    cpu_msr.mtrr_fix16k_a000 = EAX | ((uint64_t) EDX << 32);
                    break;
                /* MTRRfix4K_C0000 ... MTRRfix4K_F8000 */
                case 0x268 ... 0x26f:
                    cpu_msr.mtrr_fix4k[ECX - 0x268] = EAX | ((uint64_t) EDX << 32);
                    break;
                /* MTRRdefType */
                case 0x2ff:
                    cpu_msr.mtrr_deftype = EAX | ((uint64_t) EDX << 32);
                    cpu_car_update();
                    break;
            }
            break;

        case CPU_K5:
        case CPU_5K86:
        case CPU_K6:
        case CPU_K6_2:
        case CPU_K6_2C:
        case CPU_K6_3:
        case CPU_K6_2P:
        case CPU_K6_3P:
            switch (ECX) {
                /* Machine Check Address Register */
                case 0x00000000:
                    if (cpu_s->cpu_type > CPU_5K86)
                        cpu_msr.mcar = EAX | ((uint64_t) EDX << 32);
                    break;
                /* Machine Check Type Register */
                case 0x00000001:
                    if (cpu_s->cpu_type > CPU_5K86)
                        cpu_msr.mctr = EAX | ((uint64_t) EDX << 32);
                    break;
                /* Test Register 12 (not on the K5) */
                case 0x0000000e:
                    if (cpu_s->cpu_type <= CPU_5K86)
                        goto amd_k_invalid_wrmsr;
                    cpu_msr.tr12 = EAX & 0x8;
                    break;
                /* Time Stamp Counter */
                case 0x00000010:
                    timer_set_new_tsc(EAX | ((uint64_t) EDX << 32));
                    break;
                /* Array Access Register */
                case 0x00000082:
                    if (cpu_s->cpu_type > CPU_5K86)
                        goto amd_k_invalid_wrmsr;
                    cpu_msr.amd_aar = EAX | ((uint64_t) EDX << 32);
                    break;
                /* Hardware Configuration Register (the K5 only) */
                case 0x00000083:
                    if (cpu_s->cpu_type > CPU_5K86)
                        goto amd_k_invalid_wrmsr;
                    cpu_msr.amd_hwcr = EAX | ((uint64_t) EDX << 32);
                    break;
                /* Write Allocate Top-of-Memory and Control Register */
                case 0x00000085:
                    /* Models 1 to 3 from stepping 4 */
                    if ((cpu_s->cpu_type != CPU_5K86) || ((CPUID & 0xf) < 4))
                        goto amd_k_invalid_wrmsr;
                    cpu_msr.amd_watmcr = EAX | ((uint64_t) EDX << 32);
                    break;
                /* Write Allocate Programmable Memory Range Register */
                case 0x00000086:
                    /* Models 1 to 3 from stepping 4 */
                    if ((cpu_s->cpu_type != CPU_5K86) || ((CPUID & 0xf) < 4))
                        goto amd_k_invalid_wrmsr;
                    cpu_msr.amd_wapmrr = EAX | ((uint64_t) EDX << 32);
                    break;
                /* Extended Feature Enable Register */
                case 0xc0000080:
                    if (cpu_s->cpu_type <= CPU_5K86)
                        goto amd_k_invalid_wrmsr;
                    temp = EAX | ((uint64_t) EDX << 32);
                    if (cpu_s->cpu_type <= CPU_K6_2) {
                        /* K6 and K6-2 8/[7:0]: only SCE, the rest read-only 0 */
                        cpu_msr.amd_efer = temp & 0x1ULL;
                    } else if (temp & ~((cpu_s->cpu_type == CPU_K6_2C) ? 0xfULL : 0x1fULL))
                        x86gpf(NULL, 0);
                    else
                        cpu_msr.amd_efer = temp;
                    break;
                /* SYSCALL Target Address Register */
                case 0xc0000081:
                    if (cpu_s->cpu_type < CPU_K6_2)
                        goto amd_k_invalid_wrmsr;

                    cpu_msr.amd_star = EAX | ((uint64_t) EDX << 32);
                    break;
                /* Write-Handling Control Register (not on the K5) */
                case 0xc0000082:
                    if (cpu_s->cpu_type <= CPU_5K86)
                        goto amd_k_invalid_wrmsr;
                    cpu_msr.amd_whcr = EAX | ((uint64_t) EDX << 32);
                    break;
                /* UC/WC Cacheability Control Register */
                case 0xc0000085:
                    if (cpu_s->cpu_type < CPU_K6_2C)
                        goto amd_k_invalid_wrmsr;

                    cpu_msr.amd_uwccr = EAX | ((uint64_t) EDX << 32);
                    break;
                /* Enhanced Power Management Register */
                case 0xc0000086:
                    if (cpu_s->cpu_type < CPU_K6_2P)
                        goto amd_k_invalid_wrmsr;

                    cpu_msr.amd_epmr = EAX | ((uint64_t) EDX << 32);
                    break;
                /* Processor State Observability Register */
                case 0xc0000087:
                    if (cpu_s->cpu_type < CPU_K6_2C)
                        goto amd_k_invalid_wrmsr;
                    /* NOL2, STEP and BF are read-only; bit 3 is 0 */
                    break;
                /* Page Flush/Invalidate Register */
                case 0xc0000088:
                    if (cpu_s->cpu_type < CPU_K6_2C)
                        goto amd_k_invalid_wrmsr;

                    cpu_msr.amd_pfir = EAX | ((uint64_t) EDX << 32);
                    break;
                /* Level-2 Cache Array Access Register */
                case 0xc0000089:
                    if (cpu_s->cpu_type < CPU_K6_3)
                        goto amd_k_invalid_wrmsr;

                    cpu_msr.amd_l2aar = EAX | ((uint64_t) EDX << 32);
                    break;
                default:
amd_k_invalid_wrmsr:
                    x86gpf(NULL, 0);
                    break;
            }
            break;

        case CPU_P24T:
        case CPU_PENTIUM:
        case CPU_PENTIUMMMX:
            cpu_log("WRMSR: ECX = %08X, val = %08X%08X\n", ECX, EDX, EAX);
            /* Filter out the upper 27 bits when ECX value is over 0x80000000, as per:
               Ralf Brown, Pentium Model-Specific Registers and What They Reveal.
               https://www.cs.cmu.edu/~ralf/papers/highmsr.html
               But leave the bit 31 intact to be able to handle both low and high
               MSRs in a single switch block. */
            switch (ECX & (ECX > 0x7fffffff ? 0x8000001f : 0x7fffffff)) {
                /* Machine Check Exception Address */
                case 0x00000000:
                case 0x80000000:
                /* Machine Check Exception Type */
                case 0x00000001:
                case 0x80000001:
                    break;
                /* TR1 - Parity Reversal Test Register */
                case 0x00000002:
                case 0x80000002:
                    cpu_msr.tr1 = EAX & 0x3fff;
                    break;
                /* TR2 - Instruction Cache End Bit */
                case 0x00000004:
                case 0x80000004:
                    if (cpu_s->cpu_type == CPU_PENTIUMMMX)
                        goto pentium_invalid_wrmsr;
                    cpu_msr.tr2 = EAX & 0xf;
                    break;
                /* TR3 - Cache Test Data */
                case 0x00000005:
                case 0x80000005:
                    cpu_msr.tr3 = EAX;
                    break;
                /* TR4 - Cache Test Tag */
                case 0x00000006:
                case 0x80000006:
                    cpu_msr.tr4 = EAX & ((cpu_s->cpu_type == CPU_PENTIUMMMX) ? 0xffffff1f : 0xffffff07);
                    break;
                /* TR5 - Cache Test Control */
                case 0x00000007:
                case 0x80000007:
                    cpu_msr.tr5 = EAX & ((cpu_s->cpu_type == CPU_PENTIUMMMX) ? 0x87fff : 0x7fff);
                    break;
                /* TR6 - TLB Test Command */
                case 0x00000008:
                case 0x80000008:
                    cpu_msr.tr6 = EAX & 0xffffff07;
                    break;
                /* TR7 - TLB Test Data */
                case 0x00000009:
                case 0x80000009:
                    cpu_msr.tr7 = EAX & ((cpu_s->cpu_type == CPU_PENTIUMMMX) ? 0xfffffc7f : 0xffffff9c);
                    break;
                /* TR9 - Branch Target Buffer Tag */
                case 0x0000000b:
                case 0x8000000b:
                    cpu_msr.tr9 = EAX & ((cpu_s->cpu_type == CPU_PENTIUMMMX) ? 0xffffffff : 0xffffffc3);
                    break;
                /* TR10 - Branch Target Buffer Target */
                case 0x0000000c:
                case 0x8000000c:
                    cpu_msr.tr10 = EAX;
                    break;
                /* TR11 - Branch Target Buffer Control */
                case 0x0000000d:
                case 0x8000000d:
                    cpu_msr.tr11 = EAX & ((cpu_s->cpu_type >= CPU_PENTIUMMMX) ? 0x3001fcf : 0xfcf);
                    break;
                /* TR12 - New Feature Control */
                case 0x0000000e:
                case 0x8000000e:
                    if (cpu_s->cpu_type == CPU_PENTIUMMMX)
                        temp = EAX & 0x38034f;
                    else if ((CPUID & 0xfff) >= 0x52b)
                        temp = EAX & 0x20435f;
                    else if ((CPUID & 0xfff) >= 0x520)
                        temp = EAX & 0x20035f;
                    else
                        temp = EAX & 0x20030f;
                    cpu_msr.tr12 = temp;
                    break;
                /* Time Stamp Counter */
                case 0x00000010:
                case 0x80000010:
                    timer_set_new_tsc(EAX | ((uint64_t) EDX << 32));
                    break;
                /* Performance Monitor - Control and Event Select */
                case 0x00000011:
                case 0x80000011:
                    cpu_msr.cesr = EAX & 0x3ff03ff;
                    break;
                /* Performance Monitor - Event Counter 0 */
                case 0x00000012:
                case 0x80000012:
                    cpu_msr.pmc[0] = EAX | ((uint64_t) EDX << 32);
                    break;
                /* Performance Monitor - Event Counter 1 */
                case 0x00000013:
                case 0x80000013:
                    cpu_msr.pmc[1] = EAX | ((uint64_t) EDX << 32);
                    break;
                /* Unknown */
                case 0x00000014:
                case 0x80000014:
                    if ((CPUID & 0xfff) <= 0x520)
                        goto pentium_invalid_wrmsr;
                    break;
                /* Unknown, possibly paging-related; initial value is 0004h,
                   becomes 0008h once paging is enabled */
                case 0x80000018:
                /* Floating point - last prefetched opcode
                   bits 10-8: low three bits of first byte of FP instruction
                   bits 7-0: second byte of floating-point instruction */
                case 0x80000019:
                /* Floating point - last executed non-control opcode */
                case 0x8000001a:
                    break;
                /* Floating point - last non-control exception opcode - part
                   of FSTENV/FSAVE'd environment */
                case 0x8000001b:
                    EAX = cpu_msr.fp_last_xcpt & 0x7ff;
                    break;
                /* Unknown */
                case 0x8000001c:
                    break;
                /* Probe Mode Control */
                case 0x8000001d:
                    EAX = cpu_msr.probe_ctl & 0x7;
                    break;
                /* Unknown, possibly scratchpad register */
                case 0x8000001e:
                    cpu_msr.ecx8000001e = EAX;
                    break;
                /* Unknown, possibly scratchpad register */
                case 0x8000001f:
                    cpu_msr.ecx8000001f = EAX;
                    break;
                /* Reserved/Unimplemented */
                case 0x80000003:
                case 0x8000000a:
                case 0x8000000f:
                case 0x80000015 ... 0x80000017:
                    break;
                default:
pentium_invalid_wrmsr:
                    cpu_log("WRMSR: Invalid MSR: %08X\n", ECX);
                    x86gpf(NULL, 0);
                    break;
            }
            break;

        case CPU_CxGX1:
            cpu_log("WRMSR: ECX = %08X, val = %08X%08X\n", ECX, EDX, EAX);
            if (ECX == 0x10)
                timer_set_new_tsc(EAX | ((uint64_t) EDX << 32));
            else if ((ECX >= 0x70000001) && (ECX <= 0x70000003))
                gxm.vendor_msr[ECX - 0x70000001] = EAX;
            break;

        case CPU_Cx6x86:
        case CPU_Cx6x86L:
        case CPU_Cx6x86MX:
            cpu_log("WRMSR: ECX = %08X, val = %08X%08X\n", ECX, EDX, EAX);
            switch (ECX) {
                /* Test Data */
                case 0x03:
                    cpu_msr.tr3 = EAX;
                    break;
                /* Test Address */
                case 0x04:
                    cpu_msr.tr4 = EAX;
                    break;
                /* Test Command/Status */
                case 0x05:
                    cpu_msr.tr5 = EAX & 0x008f0f3b;
                    break;
                /* Time Stamp Counter */
                case 0x10:
                    {
                        uint64_t val = EAX | ((uint64_t) EDX << 32);
                        if (cpu_cur == &cpu_bsp) {
                            cpu_cur->_tsc_offset = 0;
                            timer_set_new_tsc(val);
                        } else {
                            cpu_cur->_tsc_offset = (int64_t) (val - tsc);
                        }
                    }
                    break;
                /* Performance Monitor - Control and Event Select */
                case 0x11:
                    cpu_msr.cesr = EAX & 0x7ff07ff;
                    break;
                /* Performance Monitor - Event Counter 0 */
                case 0x12:
                    cpu_msr.pmc[0] = EAX | ((uint64_t) EDX << 32);
                    break;
                /* Performance Monitor - Event Counter 1 */
                case 0x13:
                    cpu_msr.pmc[1] = EAX | ((uint64_t) EDX << 32);
                    break;
            }
            break;

        case CPU_PENTIUMPRO:
        case CPU_PENTIUM2:
        case CPU_PENTIUM2D:
            /* Per RichardG's probing of a real Deschutes using my RDMSR tool,
               we have discovered that the top 18 bits are filtered out. */
            switch (p6_msr) {
                /* Machine Check Exception Address */
                case 0x00:
                /* Machine Check Exception Type */
                case 0x01:
                    if (EAX || EDX)
                        x86gpf(NULL, 0);
                    break;
                /* Time Stamp Counter */
                case 0x10: /* Only the low 32 bits are written; the high 32 clear (Pentium Pro vol. 3) */
                    if (cpu_cur == &cpu_bsp) {
                        cpu_cur->_tsc_offset = 0;
                        timer_set_new_tsc(EAX);
                    } else {
                        cpu_cur->_tsc_offset = (int64_t) ((uint64_t) EAX - tsc);
                    }
                    break;
                /* Unknown */
                case 0x18:
                    break;
                /* IA32_APIC_BASE - APIC Base Address */
                case 0x1b:
                    cpu_log("APIC_BASE write: %08X%08X\n", EDX, EAX);
                    /* Active APIC model writes IA32_APIC_BASE through the CPU mirror. */
                    if (cpu_apic_feature_enabled())
                        cpu_apic_base_msr_write_current(EAX | ((uint64_t) EDX << 32));
#if 0
                    else
                        cpu_msr.apic_base = EAX | ((uint64_t) EDX << 32);
#endif
                    break;
                /* Unknown (undocumented?) MSR used by the Hyper-V BIOS */
                case 0x20:
                    cpu_msr.ecx20 = EAX | ((uint64_t) EDX << 32);
                    break;
                /* Unknown */
                case 0x21:
                    if (cpu_s->cpu_type == CPU_PENTIUMPRO)
                        goto i686_invalid_wrmsr;
                    break;
                /* EBL_CR_POWERON - Processor Hard Power-On Configuration */
                case 0x2a:
                    cpu_msr.ebl_cr_poweron = EAX & 0x040000de;
                    break;
                /* Unknown */
                case 0x32:
                    if (cpu_s->cpu_type == CPU_PENTIUMPRO)
                        goto i686_invalid_wrmsr;
                    break;
                /* TEST_CTL - Test Control Register */
                case 0x33:
                    cpu_msr.test_ctl = EAX;
                    break;
                /* Unknown */
                case 0x34:
                case 0x3a:
                case 0x3b:
                case 0x50 ... 0x54:
                    break;
                /* BIOS_UPDT_TRIG - BIOS Update Trigger */
                case 0x79:
                    cpu_msr.bios_updt = EAX | ((uint64_t) EDX << 32);
                    break;
                /* BBL_CR_D0 ... BBL_CR_D3 - Chunk 0..3 Data Register
                   8Bh: BIOS_SIGN - BIOS Update Signature */
                case 0x88 ... 0x8b:
                    cpu_msr.bbl_cr_dx[p6_msr - 0x88] = EAX | ((uint64_t) EDX << 32);
                    break;
                /* Unknown */
                case 0xae:
                    break;
                /* PERFCTR0 - Performance Counter Register 0 */
                case 0xc1:
                /* PERFCTR1 - Performance Counter Register 1 */
                case 0xc2:
                    /* The low 32 bits are written; bits 39:32 copy bit 31 */
                    cpu_msr.perfctr[p6_msr - 0xC1] = EAX | ((EAX & 0x80000000) ? 0xff00000000ULL : 0ULL);
                    break;
                /* MTRRcap: read-only, a write is #GP */
                case 0xfe:
                    goto i686_invalid_wrmsr;
                /* BBL_CR_ADDR - L2 Cache Address Register */
                case 0x116:
                    cpu_msr.bbl_cr_addr = EAX | ((uint64_t) EDX << 32);
                    break;
                /* BBL_CR_DECC - L2 Cache Date ECC Register */
                case 0x118:
                    cpu_msr.bbl_cr_decc = EAX | ((uint64_t) EDX << 32);
                    break;
                /* BBL_CR_CTL - L2 Cache Control Register */
                case 0x119:
                    cpu_msr.bbl_cr_ctl = EAX | ((uint64_t) EDX << 32);
                    break;
                /* BBL_CR_TRIG - L2 Cache Trigger Register */
                case 0x11a:
                    cpu_msr.bbl_cr_trig = EAX | ((uint64_t) EDX << 32);
                    break;
                /* BBL_CR_BUSY - L2 Cache Busy Register */
                case 0x11b:
                    cpu_msr.bbl_cr_busy = EAX | ((uint64_t) EDX << 32);
                    break;
                /* BBL_CR_CTL3 - L2 Cache Control Register 3 */
                case 0x11e:
                    cpu_msr.bbl_cr_ctl3 = (cpu_msr.bbl_cr_ctl3 & 0x02f00000) | (EAX & ~0x02f00000) | ((uint64_t) EDX << 32);
                    break;
                /* Unknown */
                case 0x131:
                case 0x14e ... 0x151:
                case 0x154:
                case 0x15b:
                case 0x15f:
                    break;
                /* SYSENTER_CS - SYSENTER target CS */
                case 0x174:
                    cpu_msr.sysenter_cs = EAX & 0xFFFF;
                    break;
                /* SYSENTER_ESP - SYSENTER target ESP */
                case 0x175:
                    cpu_msr.sysenter_esp = EAX;
                    break;
                /* SYSENTER_EIP - SYSENTER target EIP */
                case 0x176:
                    cpu_msr.sysenter_eip = EAX;
                    break;
                /* MCG_CAP - Machine Check Global Capability */
                case 0x179:
                    break;
                /* MCG_STATUS - Machine Check Global Status */
                case 0x17a:
                    /* Software may set or clear MCIP (bit 2) */
                    if ((EAX & ~4) || EDX)
                        x86gpf(NULL, 0);
                    else
                        cpu_msr.mcg_status = EAX;
                    break;
                /* MCG_CTL - Machine Check Global Control */
                case 0x17b:
                    cpu_msr.mcg_ctl = EAX | ((uint64_t) EDX << 32);
                    break;
                /* EVNTSEL0 - Performance Counter Event Select 0 */
                case 0x186:
                /* EVNTSEL1 - Performance Counter Event Select 1 */
                case 0x187:
                    cpu_msr.evntsel[p6_msr - 0x186] = EAX | ((uint64_t) EDX << 32);
                    break;
                case 0x1d3:
                    break;
                /* DEBUGCTLMSR - Debugging Control Register */
                case 0x1d9:
                    cpu_msr.debug_ctl = EAX;
                    break;
                /* ROB_CR_BKUPTMPDR6 */
                case 0x1e0:
                    cpu_msr.rob_cr_bkuptmpdr6 = EAX;
                    break;
                /* ECX & 0: MTRRphysBase0 ... MTRRphysBase7
                   ECX & 1: MTRRphysMask0 ... MTRRphysMask7 */
                case 0x200 ... 0x20f:
                    /* Reserved bits and memory types are #GP: base bits
                       8-11 and 36-63, mask bits 0-10 and 36-63 */
                    if (p6_msr & 1) {
                        if ((EAX & 0x000007ff) || (EDX & ~0x0000000f))
                            goto i686_invalid_wrmsr;
                        cpu_msr.mtrr_physmask[(p6_msr - 0x200) >> 1] = EAX | ((uint64_t) EDX << 32);
                    } else {
                        if ((EAX & 0x00000f00) || (EDX & ~0x0000000f) || !mtrr_type_valid(EAX & 0xff))
                            goto i686_invalid_wrmsr;
                        cpu_msr.mtrr_physbase[(p6_msr - 0x200) >> 1] = EAX | ((uint64_t) EDX << 32);
                    }
                    cpu_car_update();
                    break;
                /* MTRRfix64K_00000 */
                case 0x250:
                    if (!mtrr_fixed_valid(EAX, EDX))
                        goto i686_invalid_wrmsr;
                    cpu_msr.mtrr_fix64k_8000 = EAX | ((uint64_t) EDX << 32);
                    break;
                /* MTRRfix16K_80000 */
                case 0x258:
                    if (!mtrr_fixed_valid(EAX, EDX))
                        goto i686_invalid_wrmsr;
                    cpu_msr.mtrr_fix16k_8000 = EAX | ((uint64_t) EDX << 32);
                    break;
                /* MTRRfix16K_A0000 */
                case 0x259:
                    if (!mtrr_fixed_valid(EAX, EDX))
                        goto i686_invalid_wrmsr;
                    cpu_msr.mtrr_fix16k_a000 = EAX | ((uint64_t) EDX << 32);
                    break;
                /* MTRRfix4K_C0000 ... MTRRfix4K_F8000 */
                case 0x268 ... 0x26f:
                    if (!mtrr_fixed_valid(EAX, EDX))
                        goto i686_invalid_wrmsr;
                    cpu_msr.mtrr_fix4k[p6_msr - 0x268] = EAX | ((uint64_t) EDX << 32);
                    break;
                /* Page Attribute Table */
                case 0x277:
                    if (cpu_s->cpu_type < CPU_PENTIUM2D)
                        goto i686_invalid_wrmsr;
                    cpu_msr.pat = EAX | ((uint64_t) EDX << 32);
                    break;
                /* Unknown */
                case 0x280:
                    if (cpu_s->cpu_type == CPU_PENTIUMPRO)
                        goto i686_invalid_wrmsr;
                    break;
                /* MTRRdefType: bits 8, 9 and 12-63 reserved */
                case 0x2ff:
                    if ((EAX & ~0x00000cff) || EDX || !mtrr_type_valid(EAX & 0xff))
                        goto i686_invalid_wrmsr;
                    cpu_msr.mtrr_deftype = EAX | ((uint64_t) EDX << 32);
                    cpu_car_update();
                    break;
                /* MC0_CTL - Machine Check 0 Control */
                case 0x400:
                /* MC1_CTL - Machine Check 1 Control */
                case 0x404:
                /* MC2_CTL - Machine Check 2 Control */
                case 0x408:
                /* MC4_CTL - Machine Check 4 Control */
                case 0x40c:
                /* MC3_CTL - Machine Check 3 Control */
                case 0x410:
                    cpu_msr.mca_ctl[(p6_msr - 0x400) >> 2] = EAX | ((uint64_t) EDX << 32);
                    break;
                /* MC0_STATUS - Machine Check 0 Status */
                case 0x401:
                /* MC0_ADDR - Machine Check 0 Address */
                case 0x402:
                /* MC1_STATUS - Machine Check 1 Status */
                case 0x405:
                /* MC1_ADDR - Machine Check 1 Address */
                case 0x406:
                /* MC2_STATUS - Machine Check 2 Status */
                case 0x409:
                /* MC2_ADDR - Machine Check 2 Address */
                case 0x40a:
                /* MC4_STATUS - Machine Check 4 Status */
                case 0x40d:
                /* MC3_STATUS - Machine Check 3 Status */
                case 0x411:
                /* MC3_ADDR - Machine Check 3 Address */
                case 0x412:
                    if (EAX || EDX)
                        x86gpf(NULL, 0);
                    break;
                /* Unknown */
                case 0x570:
                    cpu_msr.ecx570 = EAX | ((uint64_t) EDX << 32);
                    break;
                /* Unknown, possibly debug registers? */
                case 0x1000 ... 0x1007:
                /* Unknown, possibly control registers? */
                case 0x2000:
                case 0x2002 ... 0x2004:
                    break;
                default:
i686_invalid_wrmsr:
                    cpu_log("WRMSR: Invalid MSR: %08X\n", ECX);
                    x86gpf(NULL, 0);
                    break;
            }
            break;
    }
}

/* The MediaGX's configuration registers (MediaGX MMX data book, Table 3-9,
   with the corrections of its addendum). With MAPEN clear only C1h-CFh, FEh
   and FFh can be reached; the other indexes go off-chip and read as the bus
   floats. */
static void
gxm_smar_update(void)
{
    uint8_t code = cpu_cur->_cyrix_ctx.arr[0xcf - 0xc4] & 0x0f;

    cyrix.arr[3].base = (cpu_cur->_cyrix_ctx.arr[0xcd - 0xc4] << 24) | (cpu_cur->_cyrix_ctx.arr[0xce - 0xc4] << 16) | ((cpu_cur->_cyrix_ctx.arr[0xcf - 0xc4] & 0xf0) << 8);
    /* 1111b is 4 KB, as 0001b is. */
    if (code == 0x0f)
        code = 0x01;
    cyrix.arr[3].size = code ? (2048 << code) : 0;

    /* A write to SMAR also sets the header address, at the top of the region
       (3.11.4). */
    cyrix.smhr = (uint32_t) (cyrix.arr[3].base + cyrix.arr[3].size) | SMHR_VALID;
}

/* SMAR, GCR and VGACTL are 00h out of RESET (Table 3-9): no SMM region, and
   the integrated functions unmapped. The scratchpad and the BLT buffer
   registers have no defined value. */
void
cpu_gxm_reset(void)
{
    cpu_cur->_cyrix_ctx.arr[0xcd - 0xc4] = cpu_cur->_cyrix_ctx.arr[0xce - 0xc4] = cpu_cur->_cyrix_ctx.arr[0xcf - 0xc4] = 0x00;
    cyrix.arr[3].base = 0x00000000;
    cyrix.arr[3].size = 0;
    cyrix.smhr        = 0x00000000;
    gxm.gcr           = 0x00;
    gxm.vgactl        = 0x00;
    gxm.pcr           = 0x07;
    gxm.nested        = 0;
    gxm.smi_int       = GXM_SMI_NONE;
    gxm.smi_ext       = 0;
    gxm.vendor_msr[0] = 0x69727943; /* "Cyri" */
    gxm.vendor_msr[1] = 0x736e4978; /* "xIns" */
    gxm.vendor_msr[2] = 0x64616574; /* "tead" */
    if (gxm.reset)
        gxm.reset(gxm.priv);
    if (gxm.gcr_write)
        gxm.gcr_write(gxm.priv);
}

static void
gxm_cfg_write(uint8_t index, uint8_t val)
{
    const int mapen   = !!(ccr3 & CCR3_MAPEN);
    const int smi_ok  = !(ccr3 & CCR3_SMI_LOCK) || in_smm;
    const int smi_was = cyrix_smi_enabled();
    uint8_t   old;


    switch (index) {
        case 0x20: /* PCR */
            if (mapen)
                gxm.pcr = val & 0x80;
            break;

        case 0xb0 ... 0xb3: /* SMHR */
            if (mapen) {
                const int shift = (index - 0xb0) << 3;

                cyrix.smhr = (cyrix.smhr & ~(0xff << shift)) | (val << shift);
                cyrix.smhr |= SMHR_VALID;
            }
            break;

        case 0xb8: /* GCR */
            if (mapen) {
                gxm.gcr = val & 0x0f;
                if (gxm.gcr_write)
                    gxm.gcr_write(gxm.priv);
            }
            break;
        case 0xb9: /* VGACTL */
            if (mapen)
                gxm.vgactl = val & 0x07;
            break;
        case 0xba ... 0xbd: /* VGAM */
            if (mapen) {
                const int shift = (index - 0xba) << 3;

                gxm.vgam = (gxm.vgam & ~(0xff << shift)) | (val << shift);
            }
            break;

        case 0xc1: /* CCR1 */
            old = ccr1;
            if (!smi_ok)
                val = (val & ~(CCR1_USE_SMI | CCR1_SMAC)) | (ccr1 & (CCR1_USE_SMI | CCR1_SMAC));
            ccr1 = val & (CCR1_USE_SMI | CCR1_SMAC);
            if ((old ^ ccr1) & CCR1_SMAC) {
                if (ccr1 & CCR1_SMAC)
                    smram_backup_all();
                smram_recalc_all(!(ccr1 & CCR1_SMAC));
            }
            break;
        case 0xc2: /* CCR2 */
            ccr2 = val & 0xdc;
            break;
        case 0xc3: /* CCR3 */
            /* SMI_LOCK, once set, is cleared by RESET alone. */
            if (!smi_ok)
                val = (val & ~CCR3_NMI_EN) | (ccr3 & CCR3_NMI_EN);
            ccr3 = (val & 0xfb) | (ccr3 & CCR3_SMI_LOCK);
            break;

        case 0xcd ... 0xcf: /* SMAR */
            if (smi_ok) {
                cpu_cur->_cyrix_ctx.arr[index - 0xc4] = val;
                gxm_smar_update();
            }
            break;

        case 0xe8: /* CCR4 */
            if (mapen) {
                ccr4 = val;
                CPUID = (val & 0x80) ? cpu_s->cpuid_model : 0;
                /* An SMI# held off in SMM is taken, nested, once the
                   handler sets SMI_NEST. */
                if (in_smm && (ccr4 & CCR4_SMI_NEST) && smi_latched)
                    smi_line = 1;
            }
            break;
        case 0xeb: /* CCR7 */
            old  = ccr7;
            ccr7 = val & 0x05;
            /* NMI: an NMI on each 0 to 1 (addendum, item 11). */
            if ((ccr7 & ~old) & 0x04)
                nmi_raise();
            break;

        default:
            break;
    }

    cpu_gxm_smi_pin_check(smi_was);
}

static uint8_t
gxm_cfg_read(uint8_t index)
{
    const int mapen = !!(ccr3 & CCR3_MAPEN);
    uint8_t   ret   = 0xff;

    switch (index) {
        case 0x20:
            if (mapen)
                ret = gxm.pcr;
            break;

        case 0xb0 ... 0xb3:
            if (mapen)
                ret = (cyrix.smhr & SMHR_ADDR_MASK) >> ((index - 0xb0) << 3);
            break;

        case 0xb8:
            if (mapen)
                ret = gxm.gcr;
            break;
        case 0xb9:
            if (mapen)
                ret = gxm.vgactl;
            break;
        case 0xba ... 0xbd:
            if (mapen)
                ret = gxm.vgam >> ((index - 0xba) << 3);
            break;

        case 0xc1:
            ret = ccr1;
            break;
        case 0xc2:
            ret = ccr2;
            break;
        case 0xc3:
            ret = ccr3;
            break;

        case 0xcd ... 0xcf:
            ret = cpu_cur->_cyrix_ctx.arr[index - 0xc4];
            break;

        case 0xe8:
            if (mapen)
                ret = ccr4;
            break;
        case 0xeb:
            ret = ccr7;
            break;

        case 0xfe:
            ret = cpu_s->cyrix_id & 0xff;
            break;
        case 0xff:
            ret = cpu_s->cyrix_id >> 8;
            break;

        default:
            break;
    }

    return ret;
}

static void
cpu_write(uint16_t addr, uint8_t val, UNUSED(void *priv))
{
    if (addr == 0xf0) {
        /* Writes to F0 clear FPU error and deassert the interrupt. */
        if (is286) {
            picintc(1 << fpu_irq);
            /* The board's IGNNE# latch: set only while FERR# is up, which
               clears it as it goes down (x87_ferr_clear) */
            if (fpu_ferr)
                fpu_ignne = 1;
        } else
            nmi = 0;
    } else if ((addr < 0xf1) && !(addr & 1))
        cpu_cur->_cyrix_ctx.addr = val;
    else if ((addr < 0xf1) && is_gxm)
        gxm_cfg_write(cpu_cur->_cyrix_ctx.addr, val);
    else if (addr < 0xf1)  switch (cpu_cur->_cyrix_ctx.addr) {
        default:
            /* An index this model doesn't have: ignored, as below C0h (a guest
               can reach this, so no fatal()) */
            if ((cpu_cur->_cyrix_ctx.addr >= 0xc0) && (cpu_cur->_cyrix_ctx.addr != 0xff) && (cpu_cur->_cyrix_ctx.addr != 0xf2))
                cpu_log("Writing unimplemented Cyrix register %02X\n", cpu_cur->_cyrix_ctx.addr);
            break;

        case 0x30: /* ???? */
            cpu_cur->_cyrix_ctx.reg_30 = val;
            break;

        case 0xc0: /* CCR0 */
            ccr0 = val;
            break;
        case 0xc1: { /* CCR1 */
            uint8_t old = ccr1;
            if ((ccr3 & CCR3_SMI_LOCK) && !in_smm)
                val = (val & ~(CCR1_USE_SMI | CCR1_SMAC | CCR1_SM3)) | (ccr1 & (CCR1_USE_SMI | CCR1_SMAC | CCR1_SM3));
            ccr1 = val;
            if ((old ^ ccr1) & (CCR1_SMAC)) {
                if (ccr1 & CCR1_SMAC)
                    smram_backup_all();
                smram_recalc_all(!(ccr1 & CCR1_SMAC));
            }
            break;
        } case 0xc2: /* CCR2 */
            ccr2 = val;
            break;
        case 0xc3: /* CCR3 */
            if ((ccr3 & CCR3_SMI_LOCK) && !in_smm)
                val = (val & ~(CCR3_NMI_EN)) | (ccr3 & CCR3_NMI_EN) | CCR3_SMI_LOCK;
            ccr3 = val;
            break;

        case 0xc4 ... 0xcc:
            if (ccr5 & 0x20)
                cpu_cur->_cyrix_ctx.arr[cpu_cur->_cyrix_ctx.addr - 0xc4] = val;
            break;
        case 0xcd:
            if ((ccr5 & 0x20) || (!(ccr3 & CCR3_SMI_LOCK) || in_smm)) {
                cpu_cur->_cyrix_ctx.arr[cpu_cur->_cyrix_ctx.addr - 0xc4] = val;
                cyrix.arr[3].base = (cyrix.arr[3].base & ~0xff000000) | (val << 24);
                cyrix.smhr &= ~SMHR_VALID;
            }
            break;
        case 0xce:
            if ((ccr5 & 0x20) || (!(ccr3 & CCR3_SMI_LOCK) || in_smm)) {
                cpu_cur->_cyrix_ctx.arr[cpu_cur->_cyrix_ctx.addr - 0xc4] = val;
                cyrix.arr[3].base = (cyrix.arr[3].base & ~0x00ff0000) | (val << 16);
                cyrix.smhr &= ~SMHR_VALID;
            }
            break;
        case 0xcf:
            if ((ccr5 & 0x20) || (!(ccr3 & CCR3_SMI_LOCK) || in_smm)) {
                cpu_cur->_cyrix_ctx.arr[cpu_cur->_cyrix_ctx.addr - 0xc4] = val;
                cyrix.arr[3].base = (cyrix.arr[3].base & ~0x0000f000) | ((val & 0xf0) << 8);
                if ((val & 0xf) == 0xf)
                    cyrix.arr[3].size = 1ULL << 32; /* 4 GB */
                else if (val & 0xf)
                    cyrix.arr[3].size = 2048 << (val & 0xf);
                else
                    cyrix.arr[3].size = 0; /* Disabled */
                cyrix.smhr &= ~SMHR_VALID;
            }
            break;
        case 0xd0 ... 0xdb:
            if (((ccr3 & 0xf0) == 0x10) && (ccr5 & 0x20))
                cpu_cur->_cyrix_ctx.arr[cpu_cur->_cyrix_ctx.addr - 0xc4] = val;
            break;

        case 0xdc ... 0xe3:
            if ((ccr3 & 0xf0) == 0x10)
                cpu_cur->_cyrix_ctx.rcr[cpu_cur->_cyrix_ctx.addr - 0xdc] = val;
            break;

        case 0xe8: /* CCR4 */
            if ((ccr3 & 0xf0) == 0x10) {
                ccr4 = val;
                if (cpu_s->cpu_type >= CPU_Cx6x86) {
                    if (val & 0x80)
                        CPUID = cpu_s->cpuid_model;
                    else
                        CPUID = 0;
                }
            }
            break;
        case 0xe9: /* CCR5 */
            if ((ccr3 & 0xf0) == 0x10)
                ccr5 = val;
            break;
        case 0xea: /* CCR6 */
            if ((ccr3 & 0xf0) == 0x10)
                ccr6 = val;
            break;
        case 0xeb: /* CCR7 */
            ccr7 = val & 5;
            break;
        case 0xf0: /* PMR (Cx5x86) */
            if (cpu_s->cpu_type == CPU_Cx5x86)
                cxpmr = val;
            break;
    }
}

static uint8_t
cpu_read(uint16_t addr, UNUSED(void *priv))
{
    uint8_t ret = 0xff;

    if (addr == 0xf007)
        ret = 0x7f;
    else if ((addr < 0xf0) && (addr & 1) && is_gxm)
        ret = gxm_cfg_read(cpu_cur->_cyrix_ctx.addr);
    else if ((addr < 0xf0) && (addr & 1))  switch (cpu_cur->_cyrix_ctx.addr) {
        default:
            /* An index this model doesn't have: FFh, as below C0h (a guest can
               reach this, so no fatal()) */
            if (cpu_cur->_cyrix_ctx.addr >= 0xc0)
                cpu_log("Reading unimplemented Cyrix register %02X\n", cpu_cur->_cyrix_ctx.addr);
            break;

        case 0x30: /* ???? */
            ret = cpu_cur->_cyrix_ctx.reg_30;
            break;

        case 0xc0:
            ret = ccr0;
            break;
        case 0xc1:
            ret = ccr1;
            break;
        case 0xc2:
            ret = ccr2;
            break;
        case 0xc3:
            ret = ccr3;
            break;

        case 0xc4 ... 0xcc:
            if (ccr5 & 0x20)
                ret = cpu_cur->_cyrix_ctx.arr[cpu_cur->_cyrix_ctx.addr - 0xc4];
            break;
        case 0xcd ... 0xcf:
            if ((ccr5 & 0x20) || (!(ccr3 & CCR3_SMI_LOCK) || in_smm))
                ret = cpu_cur->_cyrix_ctx.arr[cpu_cur->_cyrix_ctx.addr - 0xc4];
            break;
        case 0xd0 ... 0xdb:
            if (((ccr3 & 0xf0) == 0x10) && (ccr5 & 0x20))
                ret = cpu_cur->_cyrix_ctx.arr[cpu_cur->_cyrix_ctx.addr - 0xc4];
            break;

        case 0xdc ... 0xe3:
            if ((ccr3 & 0xf0) == 0x10)
                ret = cpu_cur->_cyrix_ctx.rcr[cpu_cur->_cyrix_ctx.addr - 0xdc];
            break;

        case 0xe8:
            if ((ccr3 & 0xf0) == 0x10)
                ret = ccr4;
            break;
        case 0xe9:
            if ((ccr3 & 0xf0) == 0x10)
                ret = ccr5;
            break;
        case 0xea:
            if ((ccr3 & 0xf0) == 0x10)
                ret = ccr6;
            break;
        case 0xeb:
            ret = ccr7;
            break;
        case 0xf0: /* PMR (Cx5x86) */
            ret = cxpmr;
            break;
        case 0xfe:
            ret = cpu_s->cyrix_id & 0xff;
            break;
        case 0xff:
            ret = cpu_s->cyrix_id >> 8;
            break;
    }

    return ret;
}

void
#ifdef USE_DYNAREC
x86_setopcodes(const OpFn *opcodes, const OpFn *opcodes_0f,
               const OpFn *dynarec_opcodes, const OpFn *dynarec_opcodes_0f)
{
    x86_opcodes            = opcodes;
    x86_opcodes_0f         = opcodes_0f;
    x86_dynarec_opcodes    = dynarec_opcodes;
    x86_dynarec_opcodes_0f = dynarec_opcodes_0f;
}
#else
x86_setopcodes(const OpFn *opcodes, const OpFn *opcodes_0f)
{
    x86_opcodes    = opcodes;
    x86_opcodes_0f = opcodes_0f;
}
#endif /* USE_DYNAREC */

void
x86_setopcodes_2386(const OpFn *opcodes, const OpFn *opcodes_0f)
{
    x86_2386_opcodes    = opcodes;
    x86_2386_opcodes_0f = opcodes_0f;
}

void
cpu_update_waitstates(void)
{
    if (cpu_f != NULL) {
        cpu_select_clock();

        if (is486)
            cpu_prefetch_width = 16;
        else
            cpu_prefetch_width = cpu_16bitbus ? 2 : 4;

        if (cpu_cache_int_enabled) {
            /* Disable prefetch emulation */
            cpu_prefetch_cycles = 0;
        } else if (cpu_cache_ext_enabled) {
            /* Use cache timings */
            cpu_prefetch_cycles = cpu_s->cache_read_cycles;
            cpu_cycles_read     = cpu_s->cache_read_cycles;
            cpu_cycles_read_l   = (cpu_16bitbus ? 2 : 1) * cpu_s->cache_read_cycles;
            cpu_cycles_write    = cpu_s->cache_write_cycles;
            cpu_cycles_write_l  = (cpu_16bitbus ? 2 : 1) * cpu_s->cache_write_cycles;
        } else if (cpu_waitstates && (cpu_s->cpu_type >= CPU_286 && cpu_s->cpu_type <= CPU_386DX)) {
            /* Waitstates override */
            cpu_prefetch_cycles = cpu_waitstates + 1;
            cpu_cycles_read     = cpu_waitstates + 1;
            cpu_cycles_read_l   = (cpu_16bitbus ? 2 : 1) * (cpu_waitstates + 1);
            cpu_cycles_write    = cpu_waitstates + 1;
            cpu_cycles_write_l  = (cpu_16bitbus ? 2 : 1) * (cpu_waitstates + 1);
        } else {
            /* Use memory timings */
            cpu_prefetch_cycles = cpu_s->mem_read_cycles;
            cpu_cycles_read     = cpu_s->mem_read_cycles;
            cpu_cycles_read_l   = (cpu_16bitbus ? 2 : 1) * cpu_s->mem_read_cycles;
            cpu_cycles_write    = cpu_s->mem_write_cycles;
            cpu_cycles_write_l  = (cpu_16bitbus ? 2 : 1) * cpu_s->mem_write_cycles;
        }

        if (is486)
            cpu_prefetch_cycles = (cpu_prefetch_cycles * 11) / 16;

        cpu_mem_prefetch_cycles = cpu_prefetch_cycles;

        if (cpu_s->rspeed <= 8000000)
            cpu_rom_prefetch_cycles = cpu_mem_prefetch_cycles;
    }
}

/* Sets the cost of the DRAM burst part of a cache line fill (the three transfers
   after the leadoff), given the chipset's clocks per transfer, 0 for none. */
void
cpu_set_dram_burst(int clocks)
{
    cpu_dram_line_fill = (int) ((3.0 * clocks * cpu_dmulti) + 0.5);
}

static cpu_tr_cache_t *
cpu_tr_cache_ensure(void)
{
    if (cpu_cur->_tr_cache == NULL)
        cpu_cur->_tr_cache = (cpu_tr_cache_t *) calloc(1, sizeof(cpu_tr_cache_t));
    return cpu_cur->_tr_cache;
}

void
cpu_tr_reset(void)
{
    memset(_tr, 0x00, sizeof(_tr));
    if (cpu_cur->_tr_cache != NULL)
        memset(cpu_cur->_tr_cache, 0x00, sizeof(*cpu_cur->_tr_cache));
}

/* TR5 bits 1-0 = CTL, bits 3-2 = ENT, bits 10-4 = SET (bits 11-4 on the
   16 kB cache of the IntelDX4). */
static uint32_t
cpu_tr_cache_set_mask(void)
{
    /* 256 lines on the MediaGX (TR5[11:4], Table 3-16), as on the IDT's. */
    return (is_gxm || !strcmp(cpu_f->internal_name, "idx4")) ? 0xff0 : 0x7f0;
}

uint32_t
cpu_tr_read(int reg)
{
    if (reg == 3) {
        cpu_tr_cache_t *tc = cpu_cur->_tr_cache;
        _tr[3] = (tc != NULL) ? tc->read_buf[(_tr[5] >> 2) & 3] : 0;
    }

    return _tr[reg];
}

void
cpu_tr_write(int reg, uint32_t val)
{
    cpu_tr_cache_t *tc;
    uint32_t        set_mask;
    uint32_t        addr;
    int             set;
    int             ent;
    uint8_t         valid = 0x00;

    _tr[reg] = val;

    switch (reg) {
        default:
            break;


        case 3:
            /* Writes go to the cache fill buffer, ENT selects the doubleword. */
            tc = cpu_tr_cache_ensure();
            if (tc != NULL)
                tc->fill_buf[(_tr[5] >> 2) & 3] = val;
            break;

        case 5:
            if (_tr[5] & (1 << 19))
                break;

            tc = cpu_tr_cache_ensure();
            if (tc == NULL)
                break;

            set_mask = cpu_tr_cache_set_mask();
            set      = (_tr[5] & set_mask) >> 4;
            ent      = (_tr[5] >> 2) & 3;

            switch (_tr[5] & 3) {
                default:
                    /* 00 = TR3 data access, ENT selects the doubleword. */
                    break;

                case 1:
                    /* Cache write: fill buffer and TR4 tag/valid into the entry. */
                    /* The MediaGX keeps the four dirty bits too (TR4[6:3]),
                       written as they are given. */
                    tc->tag[set][ent] = _tr[4] & (is_gxm ? 0xfffff478 : 0xfffffc00);
                    memcpy(tc->data[set][ent], tc->fill_buf, sizeof(tc->fill_buf));

                    /* A valid line is returned on reads of its address, which
                       BIOSes use as cache-as-RAM (the J-Bond PCI400C-A Phoenix
                       BIOS runs its CPU clock measurement that way). The on-chip
                       cache is not otherwise emulated, so put the line in memory.
                       Invalid lines (as written by cache tests) are never seen. */
                    if (_tr[4] & (1 << 10)) {
                        addr = (_tr[4] & ~(set_mask | 0x7ff)) | (set << 4);
                        for (int i = 0; i < 4; i++)
                            mem_writel_phys(addr + (i << 2), tc->fill_buf[i]);
                    }
                    break;

                case 2:
                     /* Cache read: the entry into the read buffer, and its tag, its0
                       valid bit, and the valid bits of the whole set into TR4.
                       The LRU bits (9-7) are not modelled and read as 0. */
                    if (is_gxm)
                        /* Tag, valid and dirty bits of the entry; the LRU
                           bits (9-7) read as 0, as above. */
                        _tr[4] = tc->tag[set][ent];
                    else {
                        for (int i = 0; i < 4; i++)
                            valid |= ((tc->tag[set][i] >> 10) & 1) << i;
                        _tr[4] = tc->tag[set][ent] | (valid << 3);
                    }
                    memcpy(tc->read_buf, tc->data[set][ent], sizeof(tc->read_buf));
                    break;

                case 3:
                    /* Cache flush: invalidate every entry. */
                    for (int i = 0; i < 256; i++)
                        for (int j = 0; j < 4; j++)
                            tc->tag[i][j] &= ~(1 << 10);
                    break;
            }
            break;
    }
}
