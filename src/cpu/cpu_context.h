/*
 * 86Box    A hypervisor and IBM PC system emulator that specializes in
 *          running old operating systems and software designed for IBM
 *          PC systems and compatibles from 1981 through fairly recent
 *          system designs based on the PCI bus.
 *
 *          This file is part of the 86Box distribution.
 *
 *          Per-CPU context structure for SMP and standalone coprocessors
 *          (such as the DECtalk PC 80186).
 */
#ifndef EMU_CPU_CONTEXT_H
#define EMU_CPU_CONTEXT_H

#include <stddef.h>
#include <stdint.h>
#include <stdbool.h>
#include <stdlib.h>
#include <string.h>

#include "i8080.h"
#include "x87_sf_state.h"

#define CPU_MAX_CPUS 16

struct x86_cpu_t;
typedef struct cpu_mmu_t cpu_mmu_t;
struct cpu_car_t;
struct i8018x_pcb_t;
struct seg_load_cache_t;
struct cs_load_cache_t;
struct page_t;

/* Per-CPU bus/platform callbacks for standalone coprocessor instances (e.g.,
   DECtalk PC 80186). Any NULL callback falls back to the host system bus. */
typedef struct cpu_bus_t {
    void     *priv;
    uint8_t  (*read_mem_b)(uint32_t addr, void *priv);
    uint16_t (*read_mem_w)(uint32_t addr, void *priv);
    void     (*write_mem_b)(uint32_t addr, uint8_t val, void *priv);
    void     (*write_mem_w)(uint32_t addr, uint16_t val, void *priv);
    uint8_t  (*inb)(uint16_t port, void *priv);
    uint16_t (*inw)(uint16_t port, void *priv);
    void     (*outb)(uint16_t port, uint8_t val, void *priv);
    void     (*outw)(uint16_t port, uint16_t val, void *priv);
    int      (*int_pending)(void *priv);
    int      (*int_ack)(void *priv);
    int      (*nmi_pending)(void *priv);
    void     (*nmi_clear)(void *priv);
    void     (*clock_end)(int elapsed_cycles, void *priv);
    void     (*hlt)(void *priv);
    int      (*clock_stop_query)(void *priv);
    void     (*fpu_int_line)(int level, void *priv);
} cpu_bus_t;

typedef struct x86_808x_config_t {
    int     is8086;
    int     is186;
    int     is80c88;
    int     is_nec;
    int     is_mazovia;
    int     hasfpu;
    uint8_t io_cycles;      /* 0 -> default (4) */
    uint8_t refresh_cycles; /* 0 -> default (4) */
} x86_808x_config_t;

typedef struct cpu_tr_cache_t {
    uint32_t tag[256][4];     /* Tag (bits 31-11) and valid bit (bit 10). */
    uint32_t data[256][4][4];
    uint32_t fill_buf[4];
    uint32_t read_buf[4];
} cpu_tr_cache_t;

/* 386/486/P5 instruction prefetch timing state. */
typedef struct cpu_pf_state_t {
    int      prefetch_bytes;
    int64_t  clk;
    int      last;
    int64_t  bus_idle;
    int64_t  prev_done;
    int64_t  arrive[2];
    uint32_t block;
    uint32_t next;
    int      valid;
    int      data;
} cpu_pf_state_t;

/* SMM and I/O trap state. */
typedef struct cpu_smm_state_t {
    int      _in_sys;
    int      _unmask_a20_in_smm;
    uint32_t _old_rammask;
    int      _smi_latched;
    int      _smm_in_hlt;
    int      _smi_block;
    int      _smm_rsm_restart;
    uint16_t _io_port;
    uint32_t _io_val;
    uint8_t  _io_size;
    uint8_t  _io_write;
    uint8_t  _io_cycle;
    uint8_t  _io_cycle_smi;
} cpu_smm_state_t;

/* Extended x87 / MMX state. */
typedef struct cpu_x87_ext_t {
    uint32_t  pc_off;
    uint32_t  op_off;
    uint16_t  pc_seg;
    uint16_t  op_seg;
    uint8_t   sf_written;
    uint16_t  ferr_store_unmasked;
    int       ferr_store_was_es;
    MMX_REG  *mmp[8];
    uint16_t *mmep[8];
    uint16_t  mme[8];
} cpu_x87_ext_t;

/* Per-CPU reset, throttle, fast-off, and A20-reset-line state. */
typedef struct cpu_ctrl_state_t {
    int      reset_init;
    int      reset_deferred;
    int      reset_deferred_src;
    int      _soft_reset_mask;
    int      _soft_reset_pci;
    int      _soft_reset_387;
    int      _reset_on_hlt;
    int      _hlt_reset_pending;
    int      throttle_period;
    int      throttle_break;
    int      clock_gated;
    uint16_t fast_off_count;
    uint16_t fast_off_val;
    uint32_t fast_off_flags;
    int      _mem_a20_reset_line;
    int      _mem_a20_reset_line_fetch;
    int      _mem_a20_reset_vector_bypass;
} cpu_ctrl_state_t;

/* Cyrix / MediaGX per-CPU register state. */
typedef struct cpu_cyrix_ctx_t {
    uint8_t _ccr0;
    uint8_t _ccr1;
    uint8_t _ccr2;
    uint8_t _ccr3;
    uint8_t _ccr4;
    uint8_t _ccr5;
    uint8_t _ccr6;
    uint8_t _ccr7;
    uint8_t _cxpmr;
    uint8_t reg_30;
    uint8_t arr[24];
    uint8_t rcr[8];
    int     addr;
    cyrix_t state;
    gxm_t   _gxm;
} cpu_cyrix_ctx_t;

/* 808x / 80186 / V20-V30 EU sub-state. */
typedef struct cpu_808x_state_t {
    uint8_t   pfq[6];
    int       _pfq_pos;
    uint16_t  pfq_ip;
    int       pfq_size;
    int       biu_cycles;
    int       prefetching;
    int       refresh;
    int       cycdiff;
    int       oldc;
    int       cpu_alu_op;
    int       completed;
    int       in_rep;
    int       repeating;
    int       rep_c_flag;
    int       noint;
    int       tempc_fpu;
    int       clear_lock;
    int       is_new_biu;
    uint32_t  cpu_src;
    uint32_t  cpu_dest;
    uint32_t  cpu_data;
    uint32_t *ovr_seg;
    uint32_t *opseg[4];
    x86seg   *_opseg[4];
    uint16_t  _last_addr;
    uint8_t   _use_custom_nmi_vector;
    uint32_t  _custom_nmi_vector;
    uint32_t  dhlt_events;
    uint8_t   dhlt_last_event;
    uint8_t   io_cycles;
    uint8_t   refresh_cycles;
    bool      md_write_disable;
    i8080     emulated_i8080;

    /* Per-CPU BIU / prefetch-queue hooks. */
    void     (*pf_set_pos)(struct x86_cpu_t *cpu, int pos);
    void     (*pf_set_ip)(struct x86_cpu_t *cpu, uint16_t ip);
    void     (*pf_set_prefetching)(struct x86_cpu_t *cpu, int p);
    int      (*pf_get_pos)(struct x86_cpu_t *cpu);
    uint16_t (*pf_get_ip)(struct x86_cpu_t *cpu);
    int      (*pf_get_prefetching)(struct x86_cpu_t *cpu);
    int      (*pf_get_size)(struct x86_cpu_t *cpu);
    void     (*wait_cycs)(struct x86_cpu_t *cpu, int c, int bus);
} cpu_808x_state_t;

/* NEC V20/V30 / new-BIU per-CPU sub-state. */
typedef struct cpu_vx0_state_t {
    int      nx;
    int      started;
    int      group_delay;
    int      modrm_loaded;
    int      in_0f;
    int      in_hlt;
    int      retem;
    int      halted;
    bool     md_write_disable;
    i8080    emulated_i8080;

    uint8_t  biu_preload_byte;
    int      bus_request_type;
    int      pic_data;
    int      biu_queue_preload;
    uint16_t pfq_ip;
    uint16_t pfq_in;
    int      pfq_size;
    uint8_t  pfq[6];
    int      biu_cycles;
    int      biu_wait;
    int      biu_wait_length;
    uint16_t mem_data;
    uint32_t mem_seg;
    uint16_t mem_addr;
    int      biu_state;
    int      biu_next_state;
    int      biu_state_length;
    int      biu_state_total_len;
    int      dma_state;
    int      dma_state_length;
    int      wait_states;
    int      fetch_suspended;
    int      dma_wait_states;
    int      bus_access_done;
} cpu_vx0_state_t;

/* Full per-CPU execution context.
   Layout contract (verified by static assertions below):
     - _state is at offset 0 (RBP = (uintptr_t) cpu_cur + 128).
     - _fpu immediately follows _state (well within ARM64's 32 KB reach).
     - _events is 8-byte aligned.
     - Everything up to _hot_end_marker sits below offset 4096 so ARM64
       imm12 loads/stores and x86-64 disp32 accesses reach every hot field
       in a single instruction. */
typedef struct x86_cpu_t {
    /* --- Offset 0: core architectural state (MUST stay first) --- */
    cpu_state_t _state;

    /* --- SoftFloat FPU state (MUST stay close to offset 0 for ARM64 MMX) --- */
    fpu_state_t _fpu;

    /* --- Block-loop event flags (8-byte aligned for paired-word loads) --- */
#ifdef _MSC_VER
    __declspec(align(64)) cpu_events_t _events;
#else
    cpu_events_t _events __attribute__((aligned(64)));
#endif

    /* --- Hot dynarec / MMU / mode / status block (< 4096 bytes) --- */
    uint16_t _cur_status;
    uint16_t _oldcs;
    uint32_t _oldss;
    uint32_t _use32;

    int _stack32;
    int _oldcpl;
    int _nmi_enable;
    int _trap;
    int _cpl_override;
    int _cpl_override_wp_exempt;
    int _optype;
    int _inttype;
    int _oddeven;
    int _timetolive;
    int _tempc;
    int _alt_access;
    int _in_lock;
    int _rf_flag_no_clear;
    int _prefetch_prefixes;

    int      _inrecomp;
    int      _block_end;
    int      _end_block_after_ins;
    int      _dynarec_executing;
    void    *_link_from;
    uint64_t _tsc_old;
    int64_t  _tsc_offset;
    int32_t  _cycles_old;
    int32_t  _cycles_main;
    int64_t  _throttle_rem;

    /* Hot per-CPU table pointers (loaded via [RBP+disp] / [REG_CPUSTATE+imm]). */
    uintptr_t               *_readlookup2;
    uintptr_t               *_writelookup2;
    uintptr_t               *_readlookup2_hi;
    uintptr_t               *_writelookup2_hi;
    struct page_t          **_page_lookup;
    uint8_t                 *_readlookup_flags;
    struct seg_load_cache_t *_seg_load_cache;
    struct cs_load_cache_t  *_cs_load_cache;

    /* Hot per-CPU MMU / fetch scalars. */
    uint32_t  _pccache;
    uint8_t  *_pccache2;
    int       _fetch_device;
    uint32_t  _get_phys_virt;
    uint32_t  _get_phys_phys;
    uint32_t  _mem_logical_addr;
    uintptr_t _mmut_hit_r;
    uintptr_t _mmut_hit_r2;
    uintptr_t _mmut_hit_w;
    uint32_t  _mmut_hit_r_page;
    uint32_t  _mmut_hit_r2_page;
    uint32_t  _mmut_hit_w_page;
    uint64_t  _pae_pdpte[4];
    uint8_t   _high_page;
    int       _read_type;
    int       _mem_held_num;
    uint32_t  _addr64;
    uint32_t  _addr64_2;
    uint32_t  _addr64a[8];
    uint32_t  _addr64a_2[8];
    uint32_t *_eal_r;
    uint32_t *_eal_w;

    /* Dynarec-referenced segment / call / timing / x87 scalars. */
    int _codegen_flat_ss;
    int _codegen_flat_ds;
    int _codegen_wide_ss;
    int _codegen_wide_ds;
    int _codegen_flat_es;

    int _debug_regs_486;
    int _dr_io_armed;
    int _cpu_cyrix_alignment;

    int _timing_rr;
    int _timing_mr;
    int _timing_mrl;
    int _timing_rm;
    int _timing_rml;
    int _timing_mm;
    int _timing_mml;
    int _timing_bt;
    int _timing_bnt;
    int _timing_int;
    int _timing_int_rm;
    int _timing_int_v86;
    int _timing_int_pm;
    int _timing_int_pm_outer;
    int _timing_iret_rm;
    int _timing_iret_v86;
    int _timing_iret_pm;
    int _timing_iret_pm_outer;
    int _timing_call_rm;
    int _timing_call_pm;
    int _timing_call_pm_gate;
    int _timing_call_pm_gate_inner;
    int _timing_retf_rm;
    int _timing_retf_pm;
    int _timing_retf_pm_outer;
    int _timing_jmp_rm;
    int _timing_jmp_pm;
    int _timing_jmp_pm_gate;
    int _timing_misaligned;
    int _timing_misaligned_x87_state;

    int      _fpu_ferr;
    int      _fpu_ignne;
    int      _fpu_ferr_timing;
    int      _fpu_irq;
    int      _fpu_cycles;
    uint32_t _sf_jit_guard;
    uint32_t _sf_jit_store_sw;

    int              _cgate16;
    int              _cgate32;
    int              _cgate_task;
    int              _intgatesize;
    call_gate_undo_t _call_gate_undo;
    int              _call_far_a_pending;
    uint32_t         _call_far_a_addr;
    uint16_t         _call_far_a_word;

    uint32_t _cr2;
    uint32_t _cr3;
    uint32_t _cr4;
    uint32_t _dr[8];
    uint32_t _tr_regs[8];

    x86seg _gdt;
    x86seg _ldt;
    x86seg _idt;
    x86seg _seg_tr;
    x86seg _oldds_seg;

    uint8_t _hot_end_marker;

    /* --- Cold / extended per-CPU state --- */
    msr_t _msr;

    /* Decode / exception / transient state. */
    uint8_t   _opcode;
    uint8_t   _opcode2;
    uint8_t   _rep_op;
    uint8_t   _is_smint;
    uint8_t   _do_translate;
    uint8_t   _do_translate2;
    uint32_t  _rmdat;
    uint32_t  _rmdat32;
    uint32_t  _easeg;
    uint32_t  _oxpc;
    uint32_t  _abrt_error;
    uint32_t  _backupregs[16];
    uint16_t  _temp_seg_data[4];
    uint32_t  _oldds;
    uint32_t  _olddslimit;
    uint32_t  _oldsslimit;
    uint32_t  _olddslimitw;
    uint32_t  _oldsslimitw;
    int       _x86_int_external;
    int       _x86_int_sw_iopl_exempt;
    int       _codegen_record_faulted;
    uint16_t *_mod1add[2][8];
    uint32_t *_mod1seg[8];

    /* Task-switch transient state. */
    int      _task_ext;
    int      _task_error_follows;
    int      _task_eip_pending;
    uint64_t _tss_busy_a64;

    cpu_smm_state_t  _smm;
    cpu_x87_ext_t    _x87;
    cpu_pf_state_t   _pf;
    cpu_ctrl_state_t _ctrl;
    cpu_cyrix_ctx_t  _cyrix_ctx;
    cpu_tr_cache_t  *_tr_cache;

    /* CPU identity, SMP state & model config flags. */
    int           _id;
    uint8_t       _lapic_index;
    uint8_t       _is_main_cpu;
    uint8_t       _wait_for_sipi;
    uint8_t       _started;
    cpu_family_t *_cpu_f;
    CPU          *_cpu_s;
    int           _cpu_effective;
    int           _CPUID;
    uint32_t      _features;
    uint64_t      _CR4_mask;
    uint64_t      _CR4_ignore;

    int _is8086;
    int _is80c88;
    int _is186;
    int _is286;
    int _is386;
    int _is486;
    int _is586;
    int _is6117;
    int _is386ex;
    int _is_am486;
    int _is_am486dxl;
    int _is_pentium;
    int _is_k5;
    int _is_k6;
    int _is_p6;
    int _is_cxsmm;
    int _is_cx6x86;
    int _is_gxm;
    int _isibm486;
    int _is_mazovia;
    int _is_nec;
    int _israpidcad;
    int _is_vpc;
    int _cpu_isintel;
    int _cpu_iscyrix;
    int _cpu_16bitbus;
    int _cpu_64bitbus;
    int _cpu_cpurst_on_sr;
    int _hascache;
    int _hasfpu;
    int _cpu_old_paging;
    int _cpu_cache_int_enabled;
    int _cpu_cache_ext_enabled;
    int _cpu_use_exec;
    int _retf_checks_eip_limit;
    int _retf_stack_test;
    int _call_far_stack_test;
    int _call_far_checks_eip_limit;
    int _int_frame_fault_restores;
    int _call_gate_fault_restores;
    int _far_load_order;
    int _task_busy_undo;

    void (*_exec)(int32_t cycs);

    cpu_808x_state_t _x808x;
    cpu_vx0_state_t  _vx0;

    cpu_bus_t            _bus;
    struct cpu_mmu_t    *_mmu;
    struct cpu_car_t    *_car;
    struct i8018x_pcb_t *_i8018x_pcb;
} x86_cpu_t;

#ifndef __cplusplus
_Static_assert(offsetof(x86_cpu_t, _state) == 0,
               "x86_cpu_t._state must be at offset 0 for RBP/REG_CPUSTATE");
_Static_assert((offsetof(x86_cpu_t, _events) & 7) == 0,
               "x86_cpu_t._events must be 8-byte aligned");
_Static_assert(offsetof(x86_cpu_t, _fpu) + sizeof(fpu_state_t) < 4096,
               "x86_cpu_t._fpu must lie within 4096 bytes of offset 0");
_Static_assert(offsetof(x86_cpu_t, _hot_end_marker) < 4096,
               "x86_cpu_t hot block must lie within 4096 bytes for ARM64 imm12");
_Static_assert(_Alignof(x86_cpu_t) >= 64,
               "x86_cpu_t must be at least 64-byte aligned");
#endif

/* Zero-initialized dynamic allocation honoring x86_cpu_t's declared alignment.
   Uses over-allocation + stored raw pointer so it works identically across
   Linux, macOS, Windows (UCRT/MSVC), C11, and C++17 without feature-macro
   or header-order issues. */
static inline x86_cpu_t *
x86_cpu_alloc(void)
{
#ifdef __cplusplus
    const size_t align = alignof(x86_cpu_t);
#elif defined(_MSC_VER) && (!defined(__STDC_VERSION__) || __STDC_VERSION__ < 201112L)
    const size_t align = __alignof(x86_cpu_t);
#else
    const size_t align = _Alignof(x86_cpu_t);
#endif
    void     *raw;
    uintptr_t addr;

    raw = calloc(1, sizeof(x86_cpu_t) + align + sizeof(void *));
    if (raw == NULL)
        return NULL;

    addr = ((uintptr_t) raw + sizeof(void *) + (align - 1u)) & ~(uintptr_t) (align - 1u);
    memcpy((unsigned char *) addr - sizeof(void *), &raw, sizeof(raw));
    return (x86_cpu_t *) addr;
}

static inline void
x86_cpu_free(x86_cpu_t *cpu)
{
    void *raw;

    if (cpu == NULL)
        return;

    memcpy(&raw, (const unsigned char *) cpu - sizeof(void *), sizeof(raw));
    free(raw);
}

#endif /* EMU_CPU_CONTEXT_H */
