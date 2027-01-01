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
 *
 *
 * Authors: Sarah Walker, <https://pcem-emulator.co.uk/>
 *          leilei,
 *          Miran Grca, <mgrca8@gmail.com>
 *
 *          Copyright 2008-2020 Sarah Walker.
 *          Copyright 2016-2018 leilei.
 *          Copyright 2016-2020 Miran Grca.
 */
#ifndef EMU_CPU_TABLE_H
#define EMU_CPU_TABLE_H

#include <stddef.h>
#include "cpu_table.h"

#define CCR1_USE_SMI  (1 << 1)
#define CCR1_SMAC     (1 << 2)
#define CCR1_SM3      (1 << 7)

#define CCR3_SMI_LOCK (1 << 0)
#define CCR3_NMI_EN   (1 << 1)
#define CCR3_MAPEN    (1 << 4) /* MediaGX: MAPEN is the one bit, 7:5 are LSS_x */

#define CCR4_SMI_NEST (1 << 6) /* MediaGX */

#if (defined __amd64__ || defined _M_X64)
#    define LOOKUP_INV -1LL
#else
#    define LOOKUP_INV -1
#endif

#define C_FLAG     0x0001
#define P_FLAG     0x0004
#define A_FLAG     0x0010
#define Z_FLAG     0x0040
#define N_FLAG     0x0080
#define T_FLAG     0x0100
#define I_FLAG     0x0200
#define D_FLAG     0x0400
#define V_FLAG     0x0800
#define NT_FLAG    0x4000
#define MD_FLAG    0x8000

#define RF_FLAG    0x0001 /* in EFLAGS */
#define VM_FLAG    0x0002 /* in EFLAGS */
#define AC_FLAG    0x0004 /* in EFLAGS */
#define VIF_FLAG   0x0008 /* in EFLAGS */
#define VIP_FLAG   0x0010 /* in EFLAGS */
#define VID_FLAG   0x0020 /* in EFLAGS */

#define EM_FLAG    0x00004 /* in CR0 */
#define WP_FLAG    0x10000 /* in CR0 */

#define CR4_VME    (1 << 0) /* Virtual 8086 Mode Extensions */
#define CR4_PVI    (1 << 1) /* Protected-mode Virtual Interrupts */
#define CR4_TSD    (1 << 2) /* Time Stamp Disable */
#define CR4_DE     (1 << 3) /* Debugging Extensions */
#define CR4_PSE    (1 << 4) /* Page Size Extension */
#define CR4_PAE    (1 << 5) /* Physical Address Extension */
#define CR4_MCE    (1 << 6) /* Machine Check Exception */
#define CR4_PGE    (1 << 7) /* Page Global Enabled */
#define CR4_PCE    (1 << 8) /* Performance-Monitoring Counter enable */
#define CR4_OSFXSR (1 << 9) /* Operating system support for FXSAVE and FXRSTOR instructions */

#define CPL        ((cpu_state.seg_cs.access >> 5) & 3)

#define IOPL       ((cpu_state.flags >> 12) & 3)

#define IOPLp      ((!(msw & 1)) || (CPL <= IOPL))

typedef union {
    uint32_t l;
    uint16_t w;
    struct {
        uint8_t l;
        uint8_t h;
    } b;
} x86reg;

typedef struct {
    uint32_t base;
    uint32_t limit;
    uint8_t  access;
    uint8_t  ar_high;
    uint16_t seg;
    uint32_t limit_low;
    uint32_t limit_high;
    int      checked;  /*Non-zero if selector is known to be valid*/
    uint32_t null_sel; /*Loaded with a null selector: every access is #GP(0).
                         The base is then 0xffffffff, which the recompiled
                         code compares first: a descriptor can hold it too*/
} x86seg;

typedef union {
    uint64_t q;
    int64_t  sq;
    uint32_t l[2];
    int32_t  sl[2];
    uint16_t w[4];
    int16_t  sw[4];
    uint8_t  b[8];
    int8_t   sb[8];
    float    f[2];
} MMX_REG;

typedef struct {
    /* IBM 386SLC/486SLC/486BL MSRs */
    uint64_t ibm_por;  /* 0x00001000 - 386SLC and later */
    uint64_t ibm_crcr; /* 0x00001001 - 386SLC and later */
    uint64_t ibm_por2; /* 0x00001002 - 486SLC and later */
    uint64_t ibm_pcr;  /* 0x00001004 - 486BL3 */

    /* IDT WinChip C6/2/VIA Cyrix III MSRs */
    uint32_t fcr;      /* 0x00000107 (IDT), 0x00001107 (VIA) */
    uint64_t fcr2;     /* 0x00000108 (IDT), 0x00001108 (VIA) */
    uint64_t fcr3;     /* 0x00000108 (IDT), 0x00001108 (VIA) */
    uint64_t mcr[8];   /* 0x00000110 - 0x00000117 (IDT) */
    uint32_t mcr_ctrl; /* 0x00000120 (IDT) */

    /* AMD K5/K6 MSRs */
    uint64_t amd_aar;    /* 0x00000082 - all K5 */
    uint64_t amd_hwcr;   /* 0x00000083 - all K5 and all K6 */
    uint64_t amd_watmcr; /* 0x00000085 - K5 Model 1 and later */
    uint64_t amd_wapmrr; /* 0x00000086 - K5 Model 1 and later */

    uint64_t amd_efer;  /* 0xc0000080 - all K5 and all K6 */
    uint64_t amd_star;  /* 0xc0000081 - K6-2 and later */
    uint64_t amd_whcr;  /* 0xc0000082 - all K5 and all K6 */
    uint64_t amd_uwccr; /* 0xc0000085 - K6-2C and later */
    uint64_t amd_epmr;  /* 0xc0000086 - K6-III+/2+ only */
    uint64_t amd_psor;  /* 0xc0000087 - K6-2C and later */
    uint64_t amd_pfir;  /* 0xc0000088 - K6-2C and later */
    uint64_t amd_l2aar; /* 0xc0000089 - K6-III and later */

    /* Pentium/Pentium MMX MSRs */
    uint64_t mcar;         /* 0x00000000 - also on K5 and (R/W) K6 */
    uint64_t mctr;         /* 0x00000001 - also on K5 and (R/W) K6 */
    uint32_t tr1;          /* 0x00000002 - also on WinChip C6/2 */
    uint32_t tr2;          /* 0x00000004 - reserved on PMMX */
    uint32_t tr3;          /* 0x00000005 */
    uint32_t tr4;          /* 0x00000006 */
    uint32_t tr5;          /* 0x00000007 */
    uint32_t tr6;          /* 0x00000008 */
    uint32_t tr7;          /* 0x00000009 */
    uint32_t tr9;          /* 0x0000000b */
    uint32_t tr10;         /* 0x0000000c */
    uint32_t tr11;         /* 0x0000000d */
    uint32_t tr12;         /* 0x0000000e - also on WinChip C6/2 and K6 */
    uint32_t cesr;         /* 0x00000011 - also on WinChip C6/2 and Cx6x86MX */
    uint64_t pmc[2];       /* 0x00000012, 0x00000013 - also on WinChip C6/2 and Cx6x86MX */
    uint32_t fp_last_xcpt; /* 0x8000001b - undocumented */
    uint32_t probe_ctl;    /* 0x8000001d - undocumented */
    uint32_t ecx8000001e;  /* 0x8000001e - undocumented */
    uint32_t ecx8000001f;  /* 0x8000001f - undocumented */

    /* Pentium Pro/II MSRs */
    uint64_t apic_base; /* 0x0000001b */
    uint32_t test_ctl;  /* 0x00000033 */
    uint64_t bios_updt; /* 0x00000079 */

    uint64_t bbl_cr_dx[4]; /* 0x00000088 - 0x0000008b */
    uint64_t perfctr[2];  /* 0x000000c1, 0x000000c2 */
    uint64_t mtrr_cap;     /* 0x000000fe */

    uint64_t bbl_cr_addr; /* 0x00000116 */
    uint64_t bbl_cr_decc; /* 0x00000118 */
    uint64_t bbl_cr_ctl;  /* 0x00000119 */
    uint64_t bbl_cr_trig; /* 0x0000011a */
    uint64_t bbl_cr_busy; /* 0x0000011b */
    uint64_t bbl_cr_ctl3; /* 0x0000011e */

    uint16_t sysenter_cs;  /* 0x00000174 - Pentium II and later */
    uint32_t sysenter_esp; /* 0x00000175 - Pentium II and later */
    uint32_t sysenter_eip; /* 0x00000176 - Pentium II and later */

    uint64_t mcg_ctl;           /* 0x0000017b */
    uint64_t mcg_status;        /* 0x0000017a - MCIP only */
    uint32_t ebl_cr_poweron;    /* 0x0000002a - the read/write bits */
    uint64_t evntsel[2];        /* 0x00000186, 0x00000187 */

    uint32_t debug_ctl;         /* 0x000001d9 */
    uint32_t rob_cr_bkuptmpdr6; /* 0x000001e0 */

    /* MTTR-related MSRs also present on the VIA Cyrix III */
    uint64_t mtrr_physbase[8]; /* 0x00000200 - 0x0000020f (ECX & 0) */
    uint64_t mtrr_physmask[8]; /* 0x00000200 - 0x0000020f (ECX & 1) */
    uint64_t mtrr_fix64k_8000; /* 0x00000250 */
    uint64_t mtrr_fix16k_8000; /* 0x00000258 */
    uint64_t mtrr_fix16k_a000; /* 0x00000259 */
    uint64_t mtrr_fix4k[8];    /* 0x00000268 - 0x0000026f */
    uint64_t mtrr_deftype;     /* 0x000002ff */

    uint64_t pat;        /* 0x00000277 - Pentium II Deschutes and later */
    uint64_t mca_ctl[5]; /* 0x00000400, 0x00000404, 0x00000408, 0x0000040c, 0x00000410 */
    uint64_t ecx570;     /* 0x00000570 */

    /* Other/Unclassified MSRs */
    uint64_t ecx20; /* 0x00000020, really 0x40000020, but we filter out the top 18 bits
                       like a real Deschutes does. */
} msr_t;

typedef struct {
    x86reg regs[8];

    uint8_t tag[8];

    x86seg  *ea_seg;
    union {
        uint32_t eaaddr;
        uint16_t eaa16[2];
    };

    int      flags_op;
    uint32_t flags_res;
    uint32_t flags_op1;
    uint32_t flags_op2;

    uint32_t pc;
    uint32_t oldpc;
    uint32_t op32;

    int TOP;

    union {
        struct {
            int8_t rm;
            int8_t mod;
            int8_t reg;
        } rm_mod_reg;
        int32_t rm_mod_reg_data;
    } rm_data;

    uint8_t ssegs;
    uint8_t ismmx;
    uint8_t abrt;
    uint8_t _smi_line;

    int _cycles;
#ifdef FPU_CYCLES
    int _fpu_cycles;
#endif
    int _in_smm;

    uint16_t npxs;
    uint16_t npxc;

    double ST[8];

    uint16_t MM_w4[8];

    MMX_REG MM[8];

#    if (defined(__APPLE__) && defined(__aarch64__)) || defined(__aarch64__) || defined(__loongarch_lp64)
    uint64_t old_fp_control;
    uint64_t new_fp_control;
#    else
    uint32_t old_fp_control;
    uint32_t new_fp_control;
#    endif
#    if defined __amd64__ || defined _M_X64
    uint32_t trunc_fp_control;
#    endif

    x86seg seg_cs;
    x86seg seg_ds;
    x86seg seg_es;
    x86seg seg_ss;
    x86seg seg_fs;
    x86seg seg_gs;

    union {
        uint32_t l;
        uint16_t w;
    } CR0;

    uint16_t flags;
    uint16_t eflags;

    uint32_t _smbase;

    uint32_t x87_op;

    uint16_t temp_CS;
    uint16_t fpu_CS;

    uint32_t temp_cs;
    uint32_t temp_pc;

    uint32_t fpu_cs;
    uint32_t fpu_pc;

    uint16_t fpu_op;
    uint16_t fpu_DS;
    uint32_t fpu_ds;
    uint32_t fpu_ea;

#ifdef USE_DYNAREC
    /* uint16_t dyn_CS;
    uint16_t dyn_op;
    uint32_t dyn_cs;
    uint32_t dyn_pc;

    uint16_t dyn_DS;
    uint32_t dyn_ds;
    uint32_t dyn_ea; */

    int sf_exc;

    /* The legacy FPU's compiled FDIV family: a memory operand, a
       permanent register of the recompiler, for the division helper
       (x87_dyn_fdiv, 386_dynarec.c) */
    double x87_operand;

    /* The second page's walk a hand-over's op makes where its fetch_ea
       would read the displacement (386_dynarec_ops.c), 0 for none: stored
       by the compiled code before the call, which reaches no global
       outside cpu_state. The page's first byte, with bit 0 set and bit 1
       for an x87 op whose data pointer was recorded (codegen_skip); the
       part is what the displacement's bytes on that page add to eaaddr */
    uint32_t handover_walk;
    uint32_t handover_walk_part;

#    if defined(__aarch64__) || defined(_M_ARM64) || defined(__amd64__) || defined(_M_X64) || defined(__loongarch_lp64)
    /* For the block link routines (codegen_link.h). link_short is 0 once C
       may have run since they last made every check, else the state they
       found, and link_floor then is how many cycles must be left for no
       timer to be due. link_epoch is moved by codegen_link_epoch_move(),
       and compared with link_short as one 64-bit word. */
    uint32_t link_short;
    uint32_t link_epoch;
    int32_t  link_floor;
#    endif
#endif

    /* The start of the block that runs: the cycles left there, and the TSC
       at which they run out (the TSC there plus them), which a linked block
       does not change. */
    int32_t  block_cycles;
    uint64_t tsc_end;
} cpu_state_t;

#define in_smm   cpu_state._in_smm
#define smi_line cpu_state._smi_line

#define smbase   cpu_state._smbase

/*The cpu_state.flags below must match in both cpu_cur_status and block->status for a block
  to be valid*/
#define CPU_STATUS_USE32   (1 << 0)
#define CPU_STATUS_STACK32 (1 << 1)
#define CPU_STATUS_PMODE   (1 << 2)
/* EFLAGS.VM, whatever CR0.PE is (a real-mode IRETD, RSM or LOADALL can
   set VM with PE clear, and the interpreter's ops that test VM alone then
   act on it); V86 mode is PMODE and V86 together */
#define CPU_STATUS_V86     (1 << 3)
#define CPU_STATUS_SMM     (1 << 4)
/* x87 precision control = 24-bit: the double-based FPU must round
   ADD/SUB/MUL/DIV/SQRT results to single, so such blocks are compiled
   with a round-to-single uop after each of those ops. */
#define CPU_STATUS_FPU_PC24 (1 << 5)
/* x87 rounding control != nearest: FADD's memory-operand form and the
   FDIV family compile differently for it (other FPU arith always rounds
   to nearest); such blocks must not be reused once RC is nearest. */
#define CPU_STATUS_FPU_RC_NZ (1 << 6)
#define CPU_STATUS_FLAGS 0xff

/*If the cpu_state.flags below are set in cpu_cur_status, they must be set in block->status.
  Otherwise they are ignored*/
#define CPU_STATUS_NOTFLATDS (1 << 8)
#define CPU_STATUS_NOTFLATSS (1 << 9)
#define CPU_STATUS_NOTFLATES (1 << 10)
/* DS (SS) not "wide": wide is a limit_high of 0xffffffff, which an
   expand-down segment with B set has (Win9x's Win32 DS and SS), and for DS
   a writable data segment that is not null as well. The compiled limit check of a wide
   segment needs only its low bound, and a wide DS needs no null or
   writable check (CHECK_SEG_LIMITS, codegen_check_seg_read/write). */
#define CPU_STATUS_NOTWIDEDS (1 << 11)
#define CPU_STATUS_NOTWIDESS (1 << 12)
/* Some segment register (CS, DS, ES, SS, FS or GS) has limits other than
   0..0xffff. Clear, a V86 block leaves out the limit checks of accesses
   that can't pass 0xffff (CHECK_SEG_LIMITS). Every write of other limits
   sets it (cpu_mark_64k_status); cpu_update_64k_status clears it, and an
   interrupt's stack switch undone after a faulting frame push puts back
   the value from before the switch. */
#define CPU_STATUS_NOT64K    (1 << 13)
/* DS (SS) not "wide0": wide, with base 0 and a limit_low of at most
   CPU_WIDE0_LOW_MAX. An offset below the low limit is then on one of the
   pages readlookup2_hi and writelookup2_hi never hold (mem.h), so an access
   through those tests it on its slow path only. */
#define CPU_STATUS_NOTWIDE0DS (1 << 14)
#define CPU_STATUS_NOTWIDE0SS (1 << 15)
#define CPU_STATUS_MASK      0xff00


#ifdef EXTREME_DEBUG
#   define COMPILE_TIME_ASSERT(expr) typedef char COMP_TIME_ASSERT[(expr) ? 1 : 0];
#else
#   define COMPILE_TIME_ASSERT(expr) /*nada*/
#endif


COMPILE_TIME_ASSERT(sizeof(cpu_state_t) <= 128)

#define cpu_state_offset(MEMBER) ((uint8_t) ((intptr_t) offsetof(cpu_state_t, MEMBER) - 128))

#define EAX                      cpu_state.regs[0].l
#define AX                       cpu_state.regs[0].w
#define AL                       cpu_state.regs[0].b.l
#define AH                       cpu_state.regs[0].b.h
#define ECX                      cpu_state.regs[1].l
#define CX                       cpu_state.regs[1].w
#define CL                       cpu_state.regs[1].b.l
#define CH                       cpu_state.regs[1].b.h
#define EDX                      cpu_state.regs[2].l
#define DX                       cpu_state.regs[2].w
#define DL                       cpu_state.regs[2].b.l
#define DH                       cpu_state.regs[2].b.h
#define EBX                      cpu_state.regs[3].l
#define BX                       cpu_state.regs[3].w
#define BL                       cpu_state.regs[3].b.l
#define BH                       cpu_state.regs[3].b.h
#define ESP                      cpu_state.regs[4].l
#define EBP                      cpu_state.regs[5].l
#define ESI                      cpu_state.regs[6].l
#define EDI                      cpu_state.regs[7].l
#define SP                       cpu_state.regs[4].w
#define BP                       cpu_state.regs[5].w
#define SI                       cpu_state.regs[6].w
#define DI                       cpu_state.regs[7].w

#define cycles                   cpu_state._cycles
#ifdef FPU_CYCLES
#    define fpu_cycles cpu_state._fpu_cycles
#endif

#define cpu_rm  cpu_state.rm_data.rm_mod_reg.rm
#define cpu_mod cpu_state.rm_data.rm_mod_reg.mod
#define cpu_reg cpu_state.rm_data.rm_mod_reg.reg

/* Global CPU bus / machine clock variables (shared across CPUs). */
extern int    cpu_pci_speed;
extern int    cpu_multi;
extern double cpu_dmulti;
extern double fpu_multi;
extern double cpu_busspeed;

/* 80C88 only: board-supplied stoppable-clock control. See cpu.c. */
extern int (*cpu_clock_stop_query)(void);

#define RETF_STACK_TEST_NONE        0
#define RETF_STACK_TEST_FRAME_FIRST 1 /* outer frame before the return CS is examined */
#define RETF_STACK_TEST_CS_FIRST    2 /* outer frame after the return CS checks */

#define RETF_EIP_TEST_NONE      0
#define RETF_EIP_TEST_PMODE     1 /* protected mode only */
#define RETF_EIP_TEST_ALL_MODES 2 /* the 16-bit form in real and V86 mode too */

#define FAR_LOAD_ORDER_NONE 0
#define FAR_LOAD_ORDER_PRM  1 /* the programmer's reference manuals' order */
#define FAR_LOAD_ORDER_IA   2 /* the Intel Architecture manuals' order */

/* The kinds of access cpl_override is set for, one bit each */
#define CPL_OVERRIDE_ON        1 /* descriptor tables, inner stacks */
#define CPL_OVERRIDE_TSS_WRITE 2 /* a task switch's writes into a TSS */
#define CPL_OVERRIDE_TSS_BUSY  4 /* a task switch's Busy-bit writes */

#define CALL_FAR_TEST_NONE      0
#define CALL_FAR_TEST_PMODE     1 /* protected mode only */
#define CALL_FAR_TEST_ALL_MODES 2 /* protected, real and virtual 8086 mode */

#define CPU_FEATURE_RDTSC   (1 << 0)
#define CPU_FEATURE_MSR     (1 << 1)
#define CPU_FEATURE_MMX     (1 << 2)
#define CPU_FEATURE_CR4     (1 << 3)
#define CPU_FEATURE_VME     (1 << 4)
#define CPU_FEATURE_CX8     (1 << 5)
#define CPU_FEATURE_3DNOW   (1 << 6)
#define CPU_FEATURE_SYSCALL (1 << 7)
#define CPU_FEATURE_3DNOWE  (1 << 8)
#define CPU_FEATURE_PSE36   (1 << 9)

/* cpu_halted, cpu_init, new_ne, x86_was_reset, cpu_flush_pending,
   cpu_force_interpreter, cpu_override_dynarec and cpu_dr_armed: the flags
   the loop tests between two blocks, kept together in cpu_events */
#include <86box/cpu_events.h>

extern int cpu_is_p5(void);
extern int cpu_init_keeps_state(void);
extern int cpu_soft_reset_keeps_fpu(void);

extern uint64_t     tsc;
extern unsigned int cpu_bus_timestamp_users;
extern uint64_t     cpu_bus_timestamp(void);
extern uint64_t     xt_cpu_multi;
extern int          isa_cycles;
extern int          cpu_inited;

extern double   bus_timing;
extern double   isa_timing;
extern double   pci_timing;
extern double   agp_timing;
extern uint16_t cs_msr;
extern uint32_t esp_msr;
extern uint32_t eip_msr;

/* For the AMD K6. */
extern uint64_t amd_efer;
extern uint64_t star;

extern void cpu_dr7_update(void);


#define ISA_CYCLES(x) (x * isa_cycles)

extern int cpu_cycles_read;
extern int cpu_cycles_read_l;
extern int cpu_cycles_write;
extern int cpu_cycles_write_l;
extern int cpu_prefetch_cycles;
extern int cpu_prefetch_width;
extern int cpu_mem_prefetch_cycles;
extern int cpu_rom_prefetch_cycles;
/* The machine has an MCA bus: set by cpu_set(), which every machine change
   reaches before an instruction runs. */
extern int cpu_mca_bus;
extern int io_waitstates;
extern int reg_op_waitstates;
extern int cpu_dram_line_fill;
extern void cpu_set_dram_burst(int clocks);
extern int cpu_isa_speed;
extern int cpu_pci_speed;
extern int cpu_agp_speed;

extern int pic_pending;

/* Functions. */
extern int cpu_has_feature(int feature);

extern char *cpu_current_pc(char *bufp);

extern void cpu_update_waitstates(void);
extern void cpu_set(void);
extern void cpu_tr_reset(void);
extern uint32_t cpu_tr_read(int reg);
extern void cpu_tr_write(int reg, uint32_t val);
extern void cpu_close(void);
extern void cpu_set_isa_speed(int speed);
extern void cpu_set_pci_speed(int speed);
extern void cpu_set_isa_pci_div(int div);
extern void cpu_set_agp_speed(int speed);

extern void cpu_CPUID(void);
extern void cpu_RDMSR(void);
extern void cpu_WRMSR(void);

// extern int  checkio(uint32_t port, int mask);
extern void codegen_block_end(void);
extern void codegen_reset(void);
extern void cpu_set_edx(void);
extern int  divl(uint32_t val);
extern void execx86(int32_t cycs);
extern void execvx0(int32_t cycs);
extern void execxtce(int32_t cycs);
extern void enter_smm(int in_hlt);
extern void enter_smm_check(int in_hlt);
extern void leave_smm(void);

/* The local APICs (cpu_lapic.c), as the processor core reaches them. */
extern void     cpu_lapic_reset_all(void);
extern void     cpu_lapic_ven_reset(void);
extern int      cpu_apic_model_capable(void);
extern int      cpu_apic_feature_enabled(void);
extern uint8_t  cpu_lapic_index_source(void);
extern uint32_t cpu_cpuid_apic_id_ebx(void);
extern uint64_t cpu_apic_base_msr_read_current(void);
extern void     cpu_apic_base_msr_write_current(uint64_t val);

extern void exec386_2386(int32_t cycs);
extern void cpu_bus_stall(int clocks);
/* Non-zero only on PC-98 machines; keeps the PC-98 bus hooks off the hot paths of everything else. */
extern int  cpu_pc98_hooks;
extern int  cpu_pc98_vx_bus_active_impl(void);
extern void cpu_pc98_memory_wait_impl(uint32_t addr, unsigned size);
extern void cpu_pc98_io_wait_impl(uint16_t port, unsigned size);
extern void cpu_pc98_interrupt_wait(void);
extern int  cpu_pc98_prefetch_cycles_impl(uint32_t addr);
extern void cpu_pc98_hooks_update(void);

static inline int
cpu_pc98_vx_bus_active(void)
{
    return cpu_pc98_hooks && cpu_pc98_vx_bus_active_impl();
}

static inline void
cpu_pc98_memory_wait(uint32_t addr, unsigned size)
{
    if (cpu_pc98_hooks)
        cpu_pc98_memory_wait_impl(addr, size);
}

static inline void
cpu_pc98_io_wait(uint16_t port, unsigned size)
{
    if (cpu_pc98_hooks)
        cpu_pc98_io_wait_impl(port, size);
}

static inline int
cpu_pc98_prefetch_cycles(uint32_t addr)
{
    return cpu_pc98_hooks ? cpu_pc98_prefetch_cycles_impl(addr) : 0;
}

static inline void
cpu_bus_retire(int clocks, uint64_t instruction_tsc)
{
    uint64_t advanced = tsc - instruction_tsc;
    if (clocks > 0 && (uint64_t) clocks > advanced)
        tsc += (uint64_t) clocks - advanced;
}
/* Intel Inboard 386/PC POST fix-ups - shared by both interpreter loops, and gated
   on the card actually being present (inboard386.c). */
extern int  inboard386_present;
extern void inboard_post_fixups(void);
extern void exec386(int32_t cycs);
extern void exec386_dynarec(int32_t cycs);
extern int  is_dynarec_active(void);
extern int  idivl(int32_t val);
extern void resetmcr(void);
extern void resetx86(void);
extern void refreshread(void);
extern void refreshread_vx0(void);
extern void resetreadlookup(void);
extern void softresetx86(void);
extern void softresetx86_from(int src);
extern void x86_reset_deferred(void);
extern void hardresetx86(void);
extern void x86_int(int num);
extern void x86_int_sw(int num);
extern int  x86_int_sw_rm(int num);

#ifdef ENABLE_808X_LOG
extern void dumpregs(int __force);
extern void x87_dumpregs(void);
extern void x87_reset(void);
#endif

extern int  cpu_alt_reset;

/* The clock of the IBM PC and XT, and of the turbo boards' slow mode, in Hz. */
#define CPU_CLOCK_XT 4772728

extern void   cpu_reset_clock(void);
extern double cpu_get_normal_clock(void);
extern void   cpu_set_input_clock(double clock);

extern int  cpu_turbo_button_available(void);
extern int  cpu_turbo_button_get(void);
extern void cpu_turbo_button_set(int turbo);
extern void cpu_turbo_button_process(void);

extern void cpu_ven_reset(void);

/* Cache-as-RAM (cache_as_ram.c). */
extern void cpu_car_update(void);
extern void cpu_car_invalidate(void);
extern void cpu_car_reset(void);
extern void cpu_car_enable(void);

extern void update_tsc(void);
extern void update_tsc_write(uint64_t new_tsc);

extern int sysenter(uint32_t fetchdat);
extern int sysexit(uint32_t fetchdat);
extern int syscall_op(uint32_t fetchdat);
extern int sysret(uint32_t fetchdat);

void cyrix_load_seg_descriptor(uint32_t addr, x86seg *seg);
void cyrix_write_seg_descriptor(uint32_t addr, x86seg *seg);

#define SMHR_VALID     (1 << 0)
#define SMHR_ADDR_MASK (0xfffffffc)

typedef union {
    uint32_t fd;
    uint8_t  b[4];
} fetch_dat_t;

typedef struct {
    struct {
        uint32_t base;
        uint64_t size;
    } arr[8];
    uint32_t smhr;
} cyrix_t;

#define x87_op cpu_state.x87_op
/* Or'd into x87_op by an x87 instruction left unexecuted (#NM, a pending
   exception reported at it, an undefined escape's #UD): its escape wrapper
   then leaves the FPU pointers as they were. Every escape stores x87_op
   afresh, and its readers take the low 11 bits. */
#define X87_OP_NOT_EXECUTED 0x80000000

/* The sources of a soft reset, for a board whose reset logic also resets
   the 387 on them (soft_reset_387, set by its chipset) */
#define SOFT_RESET_KBC      0x01 /* the 8042's reset pulse */
#define SOFT_RESET_SHUTDOWN 0x02 /* a shutdown (triple fault) */
#define SOFT_RESET_PORT92   0x04 /* port 92h's fast reset */

/* Called when HLT stops the CPU, for boards that act on the halt cycle. */
extern void (*hlt_hook)(void *priv);
extern void  *hlt_hook_priv;
extern void (*soft_reset_hook)(void *priv);
extern void  *soft_reset_hook_priv;

/* The MediaGX's processor core extensions: the GCR, VGACTL and VGAM
   configuration registers, the scratchpad RAM carved out of the L1 cache with
   its BLT buffer registers, and the internal SMIs (MediaGX MMX data book,
   3.3.2.2, 3.11, 4.1 and 5.2.3). */
#define GCR_GX_BASE        0x03
#define GCR_SP_SIZE        0x0c

#define GXM_SMI_NONE       0
#define GXM_SMI_IO         1 /* VGA I/O, trapped by the internal bus interface unit */
#define GXM_SMI_MEM        2 /* VGA memory write, trapped in instruction decode */

typedef struct gxm_t {
    uint8_t  gcr;
    uint8_t  vgactl;
    uint8_t  pcr;
    uint32_t vgam;

    uint32_t bb_base[2]; /* L1_BBx_BASE */
    uint32_t bb_ptr[2];  /* L1_BBx_POINTER */
    uint32_t pm_base;
    uint32_t pm_mask;

    uint8_t  nested;     /* Nested SMI Status */
    uint8_t  smi_int;    /* A pending internal SMI: GXM_SMI_* */
    uint8_t  smi_ext;    /* A pending SMI# */
    uint8_t  smi_write;
    uint8_t  smi_size;
    uint16_t smi_port;
    uint32_t smi_addr;
    uint32_t smi_data;

    uint8_t  scratchpad[4096];

    /* MSRs 70000001h-70000003h: the CPUID vendor string, four bytes each. */
    uint32_t vendor_msr[3];

    /* The integrated functions: the GCR moves them, CPU_READ/CPU_WRITE
       reach the power management address decode. */
    void   (*gcr_write)(void *priv);
    /* RESET also resets them: they are part of the processor. */
    void   (*reset)(void *priv);
    void    *priv;
    /* SMI#, as a level: an RSM with it still asserted is the next SMI
       (3.11.3). */
    int    (*smi_pin)(void);
    /* PSERIAL: the serial packet, as the CS5530 receives it (6.6). */
    void   (*serial_packet)(uint8_t packet);
} gxm_t;

#ifndef CALL_GATE_UNDO_T_DEFINED
#define CALL_GATE_UNDO_T_DEFINED
typedef struct call_gate_undo_t {
    x86seg   stack_seg;
    x86seg   code_seg;
    uint32_t esp;
    int      stack32;
    uint32_t use32;
    uint32_t status;
    int      saved_oldcpl;
    int      active;
} call_gate_undo_t;
#endif

/* --- Per-CPU context (SMP & standalone coprocessors) --- */
#include "cpu_context.h"

#ifdef __cplusplus
extern "C" {
#endif
extern x86_cpu_t  cpu_bsp;
extern x86_cpu_t *cpu_cur;
extern uintptr_t  cpu_cur_rbp;
extern x86_cpu_t *cpu_instances[CPU_MAX_CPUS];
extern int        cpu_count;
#ifdef __cplusplus
}
#endif

static __inline x86_cpu_t *
cpu_cur_inline(void)
{
    return cpu_cur;
}

/* Helper for standalone unit tests that do not link cpu.c. */
#define CPU_DEFINE_TEST_STUB()                                 \
    x86_cpu_t           cpu_bsp;                               \
    x86_cpu_t          *cpu_cur        = &cpu_bsp;             \
    cpu_events_t       *cpu_events_cur = &cpu_bsp._events;     \
    uintptr_t           cpu_cur_rbp    = (uintptr_t) &cpu_bsp + 128; \
    x86_cpu_t          *cpu_instances[CPU_MAX_CPUS] = { &cpu_bsp }; \
    int                 cpu_count      = 1;                    \
    cpu_irq_notify_fn_t cpu_irq_notify_all_fn = 0

#define CPU_DEFINE_TEST_STUB_INIT(...)                         \
    x86_cpu_t           cpu_bsp = { __VA_ARGS__ };             \
    x86_cpu_t          *cpu_cur        = &cpu_bsp;             \
    cpu_events_t       *cpu_events_cur = &cpu_bsp._events;     \
    uintptr_t           cpu_cur_rbp    = (uintptr_t) &cpu_bsp + 128; \
    x86_cpu_t          *cpu_instances[CPU_MAX_CPUS] = { &cpu_bsp }; \
    int                 cpu_count      = 1;                    \
    cpu_irq_notify_fn_t cpu_irq_notify_all_fn = 0

/* Core state macros */
#define cpu_state (cpu_cur->_state)
#define fpu_state (cpu_cur->_fpu)
#undef cpu_events
#define cpu_events (cpu_cur->_events)

/* Segment selector / base macros */
#define CS     cpu_state.seg_cs.seg
#define DS     cpu_state.seg_ds.seg
#define ES     cpu_state.seg_es.seg
#define SS     cpu_state.seg_ss.seg
#define FS     cpu_state.seg_fs.seg
#define GS     cpu_state.seg_gs.seg
#define cs     cpu_state.seg_cs.base
#define ds     cpu_state.seg_ds.base
#define es     cpu_state.seg_es.base
#define ss     cpu_state.seg_ss.base
#define fs_seg cpu_state.seg_fs.base
#define gs     cpu_state.seg_gs.base

#define cr0    cpu_state.CR0.l
#define msw    cpu_state.CR0.w

/* Non-colliding compatibility macros mapping legacy globals to cpu_cur->... */
#define cpu_cur_status             (cpu_cur->_cur_status)

#define CPU_WIDE0_LOW_MAX 0x10000

/* The NOTWIDEDS/NOTWIDESS and NOTWIDE0DS/NOTWIDE0SS bits of a segment just
   loaded, set wherever its NOTFLAT bit is: status with those bits updated */
__attribute__((always_inline)) static inline uint16_t
cpu_wide_status(const x86seg *s, uint16_t status)
{
    const int is_wide0 = (s->base == 0) && (s->limit_low <= CPU_WIDE0_LOW_MAX);

    if (s == &cpu_state.seg_ds) {
        status |= CPU_STATUS_NOTWIDEDS | CPU_STATUS_NOTWIDE0DS;
        /*A null selector (access 80h) is never wide. A descriptor with the
          base a null selector also has, 0xffffffff, is left on the checked
          paths*/
        if ((s->limit_high == 0xffffffff) && ((s->access & 0x0a) == 0x02) && (s->base != 0xffffffff))
            status &= is_wide0 ? ~(CPU_STATUS_NOTWIDEDS | CPU_STATUS_NOTWIDE0DS) : ~CPU_STATUS_NOTWIDEDS;
    } else if (s == &cpu_state.seg_ss) {
        status |= CPU_STATUS_NOTWIDESS | CPU_STATUS_NOTWIDE0SS;
        if (s->limit_high == 0xffffffff)
            status &= is_wide0 ? ~(CPU_STATUS_NOTWIDESS | CPU_STATUS_NOTWIDE0SS) : ~CPU_STATUS_NOTWIDESS;
    }
    return status;
}

static inline void
cpu_set_wide_status(const x86seg *s)
{
    cpu_cur_status = cpu_wide_status(s, cpu_cur_status);
}

/* A segment's limits were just written: other than 0..0xffff, NOT64K is
   set. Any descriptor may be passed; one that is not a segment register
   only sets the bit when it needn't */
__attribute__((always_inline)) static inline uint16_t
cpu_64k_status(const x86seg *s, uint16_t status)
{
    if (s->limit_low || (s->limit_high != 0xffff))
        status |= CPU_STATUS_NOT64K;
    return status;
}

static inline void
cpu_mark_64k_status(const x86seg *s)
{
    cpu_cur_status = cpu_64k_status(s, cpu_cur_status);
}

/* NOT64K from the six segment registers themselves */
static inline void
cpu_update_64k_status(void)
{
    if (cpu_state.seg_cs.limit_low || (cpu_state.seg_cs.limit_high != 0xffff) || cpu_state.seg_ds.limit_low || (cpu_state.seg_ds.limit_high != 0xffff) || cpu_state.seg_es.limit_low || (cpu_state.seg_es.limit_high != 0xffff) || cpu_state.seg_ss.limit_low || (cpu_state.seg_ss.limit_high != 0xffff) || cpu_state.seg_fs.limit_low || (cpu_state.seg_fs.limit_high != 0xffff) || cpu_state.seg_gs.limit_low || (cpu_state.seg_gs.limit_high != 0xffff))
        cpu_cur_status |= CPU_STATUS_NOT64K;
    else
        cpu_cur_status &= ~CPU_STATUS_NOT64K;
}

/* The V86 status bit from EFLAGS.VM, after a write of VM */
static inline void
cpu_set_v86_status(void)
{
    cpu_cur_status = (cpu_cur_status & ~CPU_STATUS_V86) | ((cpu_state.eflags & VM_FLAG) ? CPU_STATUS_V86 : 0);
}
#define cr2                        (cpu_cur->_cr2)
#define cr3                        (cpu_cur->_cr3)
#define cr4                        (cpu_cur->_cr4)
#define _tr                        (cpu_cur->_tr_regs)
#define gdt                        (cpu_cur->_gdt)
#define ldt                        (cpu_cur->_ldt)
#define idt                        (cpu_cur->_idt)
#define _oldds                     (cpu_cur->_oldds_seg)
#define cpu_use32                  (cpu_cur->_use32)
#define oldcs                      (cpu_cur->_oldcs)
#define oldcpl                     (cpu_cur->_oldcpl)
#define nmi_enable                 (cpu_cur->_nmi_enable)
#define cpl_override               (cpu_cur->_cpl_override)
#define cpl_override_wp_exempt     (cpu_cur->_cpl_override_wp_exempt)
#define abrt_error                 (cpu_cur->_abrt_error)
#define optype                     (cpu_cur->_optype)
#define inttype                    (cpu_cur->_inttype)
#define cpu_oddeven                (cpu_cur->_oddeven)
#define timetolive                 (cpu_cur->_timetolive)
#define cpu_tempc                  (cpu_cur->_tempc)
#define alt_access                 (cpu_cur->_alt_access)
#define in_lock                    (cpu_cur->_in_lock)
#define rf_flag_no_clear           (cpu_cur->_rf_flag_no_clear)
#define prefetch_prefixes          (cpu_cur->_prefetch_prefixes)
#define inrecomp                   (cpu_cur->_inrecomp)
#define cpu_block_end              (cpu_cur->_block_end)
#define cpu_end_block_after_ins    (cpu_cur->_end_block_after_ins)
#define cycles_main                (cpu_cur->_cycles_main)
#define codegen_flat_ss            (cpu_cur->_codegen_flat_ss)
#define codegen_flat_ds            (cpu_cur->_codegen_flat_ds)
#define codegen_wide_ss            (cpu_cur->_codegen_wide_ss)
#define codegen_wide_ds            (cpu_cur->_codegen_wide_ds)
#define codegen_flat_es            (cpu_cur->_codegen_flat_es)
#define cpu_debug_regs_486         (cpu_cur->_debug_regs_486)
#define cpu_dr_io_armed            (cpu_cur->_dr_io_armed)
#define cpu_cyrix_alignment        (cpu_cur->_cpu_cyrix_alignment)
#define cpu_cpurst_on_sr           (cpu_cur->_cpu_cpurst_on_sr)
#define cpu_isintel                (cpu_cur->_cpu_isintel)
#define cpu_iscyrix                (cpu_cur->_cpu_iscyrix)
#define cpu_16bitbus               (cpu_cur->_cpu_16bitbus)
#define cpu_64bitbus               (cpu_cur->_cpu_64bitbus)
#define is8086                     (cpu_cur->_is8086)
#define is80c88                    (cpu_cur->_is80c88)
#define is186                      (cpu_cur->_is186)
#define is286                      (cpu_cur->_is286)
#define is386                      (cpu_cur->_is386)
#define is486                      (cpu_cur->_is486)
#define is586                      (cpu_cur->_is586)
#define is6117                     (cpu_cur->_is6117)
#define is386ex                    (cpu_cur->_is386ex)
#define is_am486                   (cpu_cur->_is_am486)
#define is_am486dxl                (cpu_cur->_is_am486dxl)
#define is_pentium                 (cpu_cur->_is_pentium)
#define is_k5                      (cpu_cur->_is_k5)
#define is_k6                      (cpu_cur->_is_k6)
#define is_p6                      (cpu_cur->_is_p6)
#define is_cxsmm                   (cpu_cur->_is_cxsmm)
#define is_cx6x86                  (cpu_cur->_is_cx6x86)
#define is_gxm                     (cpu_cur->_is_gxm)
#define isibm486                   (cpu_cur->_isibm486)
#define is_mazovia                 (cpu_cur->_is_mazovia)
#define cpu_is_nec                 (cpu_cur->_is_nec)
#define israpidcad                 (cpu_cur->_israpidcad)
#define is_vpc                     (cpu_cur->_is_vpc)
#define hascache                   (cpu_cur->_hascache)
#define hasfpu                     (cpu_cur->_hasfpu)
#define cpu_features               (cpu_cur->_features)
#define cpu_CR4_mask               (cpu_cur->_CR4_mask)
#define cpu_CR4_ignore             (cpu_cur->_CR4_ignore)
#define cpu_f                      (cpu_cur->_cpu_f)
#define cpu_s                      (cpu_cur->_cpu_s)
#define cpu_effective              (cpu_cur->_cpu_effective)
#define CPUID                      (cpu_cur->_CPUID)
#define cpu_exec                   (cpu_cur->_exec)
#define cpu_use_exec               (cpu_cur->_cpu_use_exec)
#define cpu_old_paging             (cpu_cur->_cpu_old_paging)
#define cpu_cache_int_enabled      (cpu_cur->_cpu_cache_int_enabled)
#define cpu_cache_ext_enabled      (cpu_cur->_cpu_cache_ext_enabled)
#define retf_checks_eip_limit      (cpu_cur->_retf_checks_eip_limit)
#define retf_stack_test            (cpu_cur->_retf_stack_test)
#define call_far_stack_test        (cpu_cur->_call_far_stack_test)
#define call_far_checks_eip_limit  (cpu_cur->_call_far_checks_eip_limit)
#define int_frame_fault_restores   (cpu_cur->_int_frame_fault_restores)
#define call_gate_fault_restores   (cpu_cur->_call_gate_fault_restores)
#define far_load_order             (cpu_cur->_far_load_order)
#define task_busy_undo             (cpu_cur->_task_busy_undo)
#define cpu_in_sys                 (cpu_cur->_smm._in_sys)
#define unmask_a20_in_smm          (cpu_cur->_smm._unmask_a20_in_smm)
#define old_rammask                (cpu_cur->_smm._old_rammask)
#define smi_latched                (cpu_cur->_smm._smi_latched)
#define smm_in_hlt                 (cpu_cur->_smm._smm_in_hlt)
#define smi_block                  (cpu_cur->_smm._smi_block)
#define cpu_io_port                (cpu_cur->_smm._io_port)
#define cpu_io_val                 (cpu_cur->_smm._io_val)
#define cpu_io_size                (cpu_cur->_smm._io_size)
#define cpu_io_write               (cpu_cur->_smm._io_write)
#define cpu_io_cycle               (cpu_cur->_smm._io_cycle)
#define cpu_io_cycle_smi           (cpu_cur->_smm._io_cycle_smi)
#define soft_reset_mask            (cpu_cur->_ctrl._soft_reset_mask)
#define soft_reset_pci             (cpu_cur->_ctrl._soft_reset_pci)
#define soft_reset_387             (cpu_cur->_ctrl._soft_reset_387)
#define reset_on_hlt               (cpu_cur->_ctrl._reset_on_hlt)
#define hlt_reset_pending          (cpu_cur->_ctrl._hlt_reset_pending)
#define cpu_throttle_period        (cpu_cur->_ctrl.throttle_period)
#define cpu_throttle_break         (cpu_cur->_ctrl.throttle_break)
#define cpu_clock_gated            (cpu_cur->_ctrl.clock_gated)
#define cpu_fast_off_count         (cpu_cur->_ctrl.fast_off_count)
#define cpu_fast_off_val           (cpu_cur->_ctrl.fast_off_val)
#define cpu_fast_off_flags         (cpu_cur->_ctrl.fast_off_flags)
#define ccr0                       (cpu_cur->_cyrix_ctx._ccr0)
#define ccr1                       (cpu_cur->_cyrix_ctx._ccr1)
#define ccr2                       (cpu_cur->_cyrix_ctx._ccr2)
#define ccr3                       (cpu_cur->_cyrix_ctx._ccr3)
#define ccr4                       (cpu_cur->_cyrix_ctx._ccr4)
#define ccr5                       (cpu_cur->_cyrix_ctx._ccr5)
#define ccr6                       (cpu_cur->_cyrix_ctx._ccr6)
#define ccr7                       (cpu_cur->_cyrix_ctx._ccr7)
#define cxpmr                      (cpu_cur->_cyrix_ctx._cxpmr)
#define cyrix                      (cpu_cur->_cyrix_ctx.state)
#define gxm                        (cpu_cur->_cyrix_ctx._gxm)
#define fpu_ignne                  (cpu_cur->_fpu_ignne)
#define fpu_ferr                   (cpu_cur->_fpu_ferr)
#define fpu_ferr_timing            (cpu_cur->_fpu_ferr_timing)
#define fpu_irq                    (cpu_cur->_fpu_irq)
#define fpu_cycles                 (cpu_cur->_fpu_cycles)
#define x87_pc_off                 (cpu_cur->_x87.pc_off)
#define x87_op_off                 (cpu_cur->_x87.op_off)
#define x87_pc_seg                 (cpu_cur->_x87.pc_seg)
#define x87_op_seg                 (cpu_cur->_x87.op_seg)
#define x87_sf_written             (cpu_cur->_x87.sf_written)
#define MMP                        (cpu_cur->_x87.mmp)
#define MMEP                       (cpu_cur->_x87.mmep)
#define cpu_dhlt_events            (cpu_cur->_x808x.dhlt_events)
#define cpu_dhlt_last_event        (cpu_cur->_x808x.dhlt_last_event)
#define use_custom_nmi_vector      (cpu_cur->_x808x._use_custom_nmi_vector)
#define custom_nmi_vector          (cpu_cur->_x808x._custom_nmi_vector)
#define pfq_pos                    (cpu_cur->_x808x._pfq_pos)
#define cpu_last_addr              (cpu_cur->_x808x._last_addr)
#define cpu_rmdat                  (cpu_cur->_rmdat)
#define easeg                      (cpu_cur->_easeg)
#define oxpc                       (cpu_cur->_oxpc)
#define opcode2                    (cpu_cur->_opcode2)
#define rep_op                     (cpu_cur->_rep_op)
#define is_smint                   (cpu_cur->_is_smint)
#define do_translate               (cpu_cur->_do_translate)
#define do_translate2              (cpu_cur->_do_translate2)
#define oldds                      (cpu_cur->_oldds)
#define oldss                      (cpu_cur->_oldss)
#define olddslimit                 (cpu_cur->_olddslimit)
#define oldsslimit                 (cpu_cur->_oldsslimit)
#define olddslimitw                (cpu_cur->_olddslimitw)
#define oldsslimitw                (cpu_cur->_oldsslimitw)
#define temp_seg_data              (cpu_cur->_temp_seg_data)
#define backupregs                 (cpu_cur->_backupregs)
#define eal_r                      (cpu_cur->_eal_r)
#define eal_w                      (cpu_cur->_eal_w)
#define cpu_addr64                 (cpu_cur->_addr64)
#define cpu_addr64_2               (cpu_cur->_addr64_2)
#define cpu_addr64a                (cpu_cur->_addr64a)
#define cpu_addr64a_2              (cpu_cur->_addr64a_2)
#define mod1add                    (cpu_cur->_mod1add)
#define mod1seg                    (cpu_cur->_mod1seg)
#define cgate16                    (cpu_cur->_cgate16)
#define cgate32                    (cpu_cur->_cgate32)
#define cgate_task                 (cpu_cur->_cgate_task)
#define intgatesize                (cpu_cur->_intgatesize)
#define call_gate_undo             (cpu_cur->_call_gate_undo)
#define call_far_a_pending         (cpu_cur->_call_far_a_pending)
#define call_far_a_addr            (cpu_cur->_call_far_a_addr)
#define call_far_a_word            (cpu_cur->_call_far_a_word)
#define x86_int_external           (cpu_cur->_x86_int_external)
#define seg_load_cache             (cpu_cur->_seg_load_cache)
#define cs_load_cache              (cpu_cur->_cs_load_cache)
#define timing_rr                  (cpu_cur->_timing_rr)
#define timing_mr                  (cpu_cur->_timing_mr)
#define timing_mrl                 (cpu_cur->_timing_mrl)
#define timing_rm                  (cpu_cur->_timing_rm)
#define timing_rml                 (cpu_cur->_timing_rml)
#define timing_mm                  (cpu_cur->_timing_mm)
#define timing_mml                 (cpu_cur->_timing_mml)
#define timing_bt                  (cpu_cur->_timing_bt)
#define timing_bnt                 (cpu_cur->_timing_bnt)
#define timing_int                 (cpu_cur->_timing_int)
#define timing_int_rm              (cpu_cur->_timing_int_rm)
#define timing_int_v86             (cpu_cur->_timing_int_v86)
#define timing_int_pm              (cpu_cur->_timing_int_pm)
#define timing_int_pm_outer        (cpu_cur->_timing_int_pm_outer)
#define timing_iret_rm             (cpu_cur->_timing_iret_rm)
#define timing_iret_v86            (cpu_cur->_timing_iret_v86)
#define timing_iret_pm             (cpu_cur->_timing_iret_pm)
#define timing_iret_pm_outer       (cpu_cur->_timing_iret_pm_outer)
#define timing_call_rm             (cpu_cur->_timing_call_rm)
#define timing_call_pm             (cpu_cur->_timing_call_pm)
#define timing_call_pm_gate        (cpu_cur->_timing_call_pm_gate)
#define timing_call_pm_gate_inner  (cpu_cur->_timing_call_pm_gate_inner)
#define timing_retf_rm             (cpu_cur->_timing_retf_rm)
#define timing_retf_pm             (cpu_cur->_timing_retf_pm)
#define timing_retf_pm_outer       (cpu_cur->_timing_retf_pm_outer)
#define timing_jmp_rm              (cpu_cur->_timing_jmp_rm)
#define timing_jmp_pm              (cpu_cur->_timing_jmp_pm)
#define timing_jmp_pm_gate         (cpu_cur->_timing_jmp_pm_gate)
#define timing_misaligned          (cpu_cur->_timing_misaligned)
#define timing_misaligned_x87_state (cpu_cur->_timing_misaligned_x87_state)

/* Explicitly prefixed names for the 6 identifiers that collide with struct
   members in device/chipset/debugger/video code. */
#define cpu_tr      (cpu_cur->_seg_tr)
#define cpu_dr      (cpu_cur->_dr)
#define cpu_msr     (cpu_cur->_msr)
#define cpu_opcode  (cpu_cur->_opcode)
#define cpu_stack32 (cpu_cur->_stack32)
#define cpu_trap    (cpu_cur->_trap)

/* SMP context management APIs */
extern x86_cpu_t *cpu_get_current(void);
extern x86_cpu_t *cpu_get_instance(int index);
extern int        cpu_get_count(void);
extern void       cpu_switch(x86_cpu_t *target);
extern x86_cpu_t *cpu_ap_create(int ap_index, uint8_t lapic_id);
extern void       cpu_ap_reset(x86_cpu_t *ap, int hard);
extern void       cpu_reset_descriptor_tables(x86_cpu_t *cpu, int reset_all);
extern void       cpu_ap_destroy_all(void);
extern void       cpu_notify_irq(uint8_t lapic_index);
extern void       cpu_notify_irq_all(void);
extern void       cpu_lapic_register_context(x86_cpu_t *cpu, uint8_t lapic_index);
extern void       x86_init_mod1_tables(x86_cpu_t *cpu);
extern void       mmx_init_cpu(x86_cpu_t *cpu);

/* Standalone 808x / 80186 coprocessor API (e.g., DECtalk PC) */
extern x86_cpu_t *x86_808x_create(const x86_808x_config_t *cfg, const cpu_bus_t *bus);
extern void       x86_808x_destroy(x86_cpu_t *cpu);
extern void       x86_808x_reset(x86_cpu_t *cpu, int hard);
extern void       x86_808x_exec(x86_cpu_t *cpu, int32_t cycs);
extern void       x86_808x_exec_instruction(x86_cpu_t *cpu);
extern void       x86_808x_nmi(x86_cpu_t *cpu);
extern void       x86_808x_set_ip(x86_cpu_t *cpu, uint16_t new_ip);
extern uint16_t   x86_808x_get_ip(const x86_cpu_t *cpu);
extern void       x86_808x_interrupt(x86_cpu_t *cpu, uint16_t addr);
extern void       x86_808x_attach_i8018x_pcb(x86_cpu_t *cpu, struct i8018x_pcb_t *pcb);

/* Cache-as-RAM per-CPU cleanup */
extern void       cpu_car_close(x86_cpu_t *cpu);

extern void cpu_gxm_reset(void);
extern void cpu_gxm_smi_io(uint16_t port, int size, int write, uint32_t val);
extern void cpu_gxm_smi_mem(uint32_t addr, int size, uint32_t val);
extern void cpu_gxm_smi_pin_check(int was_enabled);
extern int  cyrix_smi_enabled(void);

extern void SF_FPU_reset(void);

extern void reset_808x(int hard);
extern uint16_t ip_808x(void);
extern void     flush_prefetch_808x(void);
extern int      queue_peek_808x(uint8_t *buf, int max);
extern int      fpu_8087_op_illegal(uint8_t op, uint8_t modrm);
extern void     set_ip_808x(uint16_t new_ip);
extern void interrupt_808x(uint16_t addr);

extern void reset_vx0(int hard);
extern void xtce_reset(int hard);

/* Lowest address of the 8-bit ISA memory window on the XTCE cores' bus model;
   0 for the default (the end of the base RAM, or A0000h). */
extern int xtce_isa_base;
extern int  vx0_i8080_state(uint16_t *pc, uint16_t *sp, uint8_t *r, uint8_t *flags);

/*
 * CPU-owned LAPIC API: LAPIC/IOAPIC code routes through these helpers instead
 * of touching CPU mirrors, timer host state, or APIC base MSR fields directly.
 */
extern uint8_t  cpu_lapic_id_read_index(uint8_t lapic_index);
extern void     cpu_lapic_id_load_index(uint8_t lapic_index, uint8_t id);
extern void     cpu_lapic_svr_load_index(uint8_t lapic_index, uint32_t val);
extern uint32_t cpu_lapic_tpr_read_index(uint8_t lapic_index);
extern void     cpu_lapic_tpr_load_index(uint8_t lapic_index, uint32_t val);
extern uint32_t cpu_lapic_ldr_read_index(uint8_t lapic_index);
extern void     cpu_lapic_ldr_load_index(uint8_t lapic_index, uint32_t val);
extern uint32_t cpu_lapic_dfr_read_index(uint8_t lapic_index);
extern void     cpu_lapic_dfr_load_index(uint8_t lapic_index, uint32_t val);
extern void     cpu_lapic_version_load_index(uint8_t lapic_index, uint32_t val);
extern void     cpu_lapic_arb_id_load_index(uint8_t lapic_index, uint32_t val);
extern uint32_t cpu_lapic_apr_value_index(uint8_t lapic_index);
extern uint32_t cpu_lapic_ppr_update_index(uint8_t lapic_index);
extern void     cpu_lapic_ppr_write_index(uint8_t lapic_index, uint32_t val);
extern void     cpu_lapic_ppr_load_index(uint8_t lapic_index, uint32_t val);
extern void     cpu_lapic_esr_or_index(uint8_t lapic_index, uint32_t error);
extern void     cpu_lapic_esr_load_index(uint8_t lapic_index, uint32_t val);
extern void     cpu_lapic_esr_read_clear_index(uint8_t lapic_index);
extern uint32_t cpu_lapic_icr_lo_read_index(uint8_t lapic_index);
extern void     cpu_lapic_icr_lo_load_index(uint8_t lapic_index, uint32_t val);
extern uint32_t cpu_lapic_icr_hi_read_index(uint8_t lapic_index);
extern void     cpu_lapic_icr_hi_load_index(uint8_t lapic_index, uint32_t val);
extern void     cpu_lapic_rrr_write_index(uint8_t lapic_index, uint32_t val);
extern void     cpu_lapic_rrr_load_index(uint8_t lapic_index, uint32_t val);
extern uint64_t cpu_apic_base_msr_read_index(uint8_t lapic_index);
extern void     cpu_apic_base_msr_load_index(uint8_t lapic_index, uint64_t val);
extern uint32_t cpu_lapic_mmio_base_read_index(uint8_t lapic_index);
extern int      cpu_lapic_mmio_mapping_enabled_index(uint8_t lapic_index);
extern int      cpu_lapic_bsp_index(uint8_t lapic_index);

typedef struct cpu_lapic_icr_delivery_t {
    uint8_t  vector;
    uint8_t  dest;
    uint32_t delivery;
    uint32_t shorthand;
    int      destmod;
    int      level;
    int      trigger;
} cpu_lapic_icr_delivery_t;

/* Delivery layer receives decoded ICR fields after CPU side latches status bits. */
extern int  cpu_lapic_icr_delivery_write_index(uint8_t lapic_index, uint32_t val,
                                               cpu_lapic_icr_delivery_t *delivery);
extern void cpu_lapic_icr_delivery_complete_index(uint8_t lapic_index);
extern void cpu_lapic_icr_remote_read_in_progress_index(uint8_t lapic_index);
extern void cpu_lapic_icr_remote_read_valid_index(uint8_t lapic_index);
extern void cpu_lapic_icr_remote_read_complete_index(uint8_t lapic_index, uint32_t val);
extern void cpu_lapic_icr_remote_read_clear_index(uint8_t lapic_index);
extern uint32_t cpu_lapic_lvt_timer_read_index(uint8_t lapic_index);
extern void     cpu_lapic_lvt_timer_load_index(uint8_t lapic_index, uint32_t val);
extern uint32_t cpu_lapic_lvt_lint0_read_index(uint8_t lapic_index);
extern void     cpu_lapic_lvt_lint0_load_index(uint8_t lapic_index, uint32_t val);
extern void     cpu_lapic_lvt_lint1_load_index(uint8_t lapic_index, uint32_t val);
extern void     cpu_lapic_lvt_error_load_index(uint8_t lapic_index, uint32_t val);
extern uint32_t *cpu_lapic_irr_words_index(uint8_t lapic_index);
extern void     cpu_lapic_irr_reset_index(uint8_t lapic_index);
extern void     cpu_lapic_extint_live_set(uint8_t lapic_index, int pending);
extern void     cpu_lapic_irr_load_index(uint8_t lapic_index,
                                         const uint32_t words[8]);
extern void     cpu_lapic_irr_save_index(uint8_t lapic_index,
                                         uint32_t words[8]);
extern uint32_t *cpu_lapic_isr_words_index(uint8_t lapic_index);
extern void     cpu_lapic_isr_reset_index(uint8_t lapic_index);
extern void     cpu_lapic_isr_load_index(uint8_t lapic_index,
                                         const uint32_t words[8]);
extern void     cpu_lapic_isr_save_index(uint8_t lapic_index,
                                         uint32_t words[8]);
extern uint32_t *cpu_lapic_tmr_words_index(uint8_t lapic_index);
extern void     cpu_lapic_tmr_reset_index(uint8_t lapic_index);
extern void     cpu_lapic_tmr_load_index(uint8_t lapic_index,
                                         const uint32_t words[8]);
extern void     cpu_lapic_tmr_save_index(uint8_t lapic_index,
                                         uint32_t words[8]);
extern int      cpu_lapic_eoi_index(uint8_t lapic_index, int *level);
extern int      cpu_lapic_slot_free_index(uint8_t lapic_index, uint8_t vector);
extern int      cpu_lapic_accept_interrupt_index(uint8_t lapic_index, uint8_t vector, int level);
extern int      cpu_lapic_promote_irr_index(uint8_t lapic_index, uint8_t vector);
extern int      cpu_lapic_highest_deliverable_irr_index(uint8_t lapic_index, int started);
extern int      cpu_lapic_extint_deliverable_index(uint8_t lapic_index, int started, int pending);

#define CPU_LAPIC_FIXED_REJECT 0
#define CPU_LAPIC_FIXED_ACCEPT 1
#define CPU_LAPIC_FIXED_ERROR 2
extern int      cpu_lapic_fixed_delivery_action_index(uint8_t lapic_index, int started,
                                                      uint8_t vector, uint32_t invalid_error,
                                                      uint8_t *error_vector);
extern int      cpu_lapic_error_delivery_action_index(uint8_t lapic_index, int started,
                                                      uint32_t error, uint8_t *vector);
extern int      cpu_lapic_base_enabled_index(uint8_t lapic_index);
extern int      cpu_lapic_software_enabled_index(uint8_t lapic_index);
extern int      cpu_lapic_enabled_index(uint8_t lapic_index, int started);

#define CPU_LAPIC_LINT0 0
#define CPU_LAPIC_LINT1 1
#define CPU_LAPIC_LINT_ACTION_NONE 0
#define CPU_LAPIC_LINT_ACTION_HANDLED 1
#define CPU_LAPIC_LINT_ACTION_FIXED 2
#define CPU_LAPIC_LINT_ACTION_SMI 3
#define CPU_LAPIC_LINT_ACTION_NMI 4
#define CPU_LAPIC_LINT_ACTION_INIT 5
#define CPU_LAPIC_LINT_ACTION_EXTINT 6
extern int      cpu_lapic_lint_delivery_index(uint8_t lapic_index, int started, uint8_t lint,
                                              uint8_t *vector, int *level);
#define CPU_LAPIC_LVT_SOURCE_THERMAL 0
#define CPU_LAPIC_LVT_SOURCE_PERF 1
extern int      cpu_lapic_lvt_source_delivery_index(uint8_t lapic_index, int started,
                                                    uint8_t source, uint8_t *vector);
extern void     cpu_lapic_lvt_delivery_complete_index(uint8_t lapic_index, uint32_t reg);
extern void     cpu_lapic_lint_remote_irr_set_index(uint8_t lapic_index, uint32_t reg, uint8_t vector);
extern int      cpu_lapic_timer_fire_index(uint8_t lapic_index, int started, uint8_t *vector);

extern void     cpu_lapic_reset_index(uint8_t lapic_index, uint8_t id, uint64_t base_msr);
extern uint32_t cpu_lapic_timer_initial_read_index(uint8_t lapic_index);
extern void     cpu_lapic_timer_initial_write_index(uint8_t lapic_index, uint32_t val);
extern uint32_t cpu_lapic_timer_reload_read_index(uint8_t lapic_index);
extern int      cpu_lapic_timer_enabled_read_index(uint8_t lapic_index);
extern uint32_t cpu_lapic_timer_divide_cfg_read_index(uint8_t lapic_index);
extern void     cpu_lapic_timer_divide_cfg_write_index(uint8_t lapic_index, uint32_t val);
extern void     cpu_lapic_timer_unschedule_index(uint8_t lapic_index);
extern uint64_t cpu_lapic_timer_schedule_delay_index(uint8_t lapic_index, uint32_t count);
extern void     cpu_lapic_timer_host_add_index(uint8_t lapic_index, void (*callback)(void *priv), void *priv);
extern void     cpu_lapic_timer_host_stop_index(uint8_t lapic_index);
extern void     cpu_lapic_timer_host_schedule_index(uint8_t lapic_index, uint32_t count, int in_callback);
extern void     cpu_lapic_timer_stop_index(uint8_t lapic_index);
extern void     cpu_lapic_timer_arm_index(uint8_t lapic_index, uint32_t count);
extern void     cpu_lapic_timer_rebase_current_index(uint8_t lapic_index, uint32_t current);
extern uint32_t cpu_lapic_timer_periodic_restart_index(uint8_t lapic_index);
extern void     cpu_lapic_timer_oneshot_complete_index(uint8_t lapic_index);
extern uint32_t cpu_lapic_timer_divisor_read_index(uint8_t lapic_index);
extern uint32_t cpu_lapic_timer_current_read_index(uint8_t lapic_index);
extern uint32_t cpu_lapic_timer_restore_index(uint8_t lapic_index, uint32_t initial, uint32_t current, int enabled);
extern int      cpu_lapic_mmio_reg_read_only(uint32_t reg);

/* Write-action codes keep LAPIC MMIO side effects outside generic register writes. */
#define CPU_LAPIC_MMIO_WRITE_UNHANDLED      0
#define CPU_LAPIC_MMIO_WRITE_CPU_OWNED      1
#define CPU_LAPIC_MMIO_WRITE_MIRROR         2
#define CPU_LAPIC_MMIO_WRITE_READ_ONLY      3
#define CPU_LAPIC_MMIO_WRITE_EOI            4
#define CPU_LAPIC_MMIO_WRITE_ICR_LO         5

extern int      cpu_lapic_mmio_read_index(uint8_t lapic_index, uint32_t reg, uint32_t *val);
extern int      cpu_lapic_mmio_write_index(uint8_t lapic_index, uint32_t reg, uint32_t val);
extern int      cpu_lapic_mmio_write_action_index(uint8_t lapic_index, uint32_t reg,
                                                  uint32_t val, uint32_t *mirror_val);
extern int      cpu_lapic_mmio_load_index(uint8_t lapic_index, uint32_t reg, uint32_t val);
extern void     cpu_lapic_mmio_sync_mirror_index(uint8_t lapic_index, uint32_t regs[]);
extern void     cpu_lapic_mmio_load_mirror_index(uint8_t lapic_index, const uint32_t regs[]);

extern void cpu_register_fast_off_handler(void *timer);
extern void cpu_fast_off_advance(void);
extern void cpu_fast_off_period_set(uint16_t vla, double period);
extern void cpu_fast_off_reset(void);

extern void smi_raise(void);
extern void nmi_raise(void);
extern void cpu_smi_raise_direct(void);
extern void cpu_nmi_raise_direct(void);
extern void cpu_nmi_raise_core(int apic);
/* An NMI the processor takes now: the board's NMI line is gated by the
   port 70h NMI enable (nmi_mask), whether it reaches the NMI pin or LINT1;
   one the local APIC makes (bit 1: an NMI IPI, an I/O APIC entry, an LVT
   timer, error or LINT0 entry) is not -- port 70h gates the line, not the
   APIC bus. */
#define NMI_TAKEABLE() (nmi && nmi_enable && (nmi_mask || (nmi & 2)))

extern void mmx_init(void);
extern void prefetch_flush(void);

extern void prefetch_run(int instr_cycles, int bytes, int modrm, int reads, int reads_l, int writes, int writes_l, int ea32);

extern int lock_legal[256];
extern int lock_legal_0f[256];
extern int lock_legal_ba[8];
extern int lock_legal_c7[8];
extern int lock_legal_80[8];
extern int lock_legal_f6[8];
extern int lock_legal_fe[8];

/* When an unmasked x87 exception asserts FERR# with CR0.NE clear */
enum {
    FPU_FERR_DEFERRED = 0, /* at the next waiting instruction */
    FPU_FERR_AT_FAULT,     /* at the end of the faulting instruction */
    FPU_FERR_486,          /* by the instruction and the exception, the 486's lists */
    FPU_FERR_P5            /* by the instruction and the exception, the Pentium's */
};

/* Where an 8087's or 80187's error output goes: a machine whose board wires
   it to a 8259 installs this, and NULL leaves it on the CPU's NMI input. */
extern void (*fpu_int_line)(int level);
extern void fpu_int_set(int level);

extern int is_lock_legal(uint32_t fetchdat);

extern void     prefetch_queue_set_pos(int pos);
extern void     prefetch_queue_set_ip(uint16_t ip);
extern void     prefetch_queue_set_prefetching(int p);
extern int      prefetch_queue_get_pos(void);
extern uint16_t prefetch_queue_get_ip(void);
extern int      prefetch_queue_get_prefetching(void);
extern int      prefetch_queue_get_size(void);

extern void    i808x_hook_prefetch_queue_cpu(x86_cpu_t *cpu,
                                             void     (*pf_set_pos)(x86_cpu_t *cpu, int pos),
                                             void     (*pf_set_ip)(x86_cpu_t *cpu, uint16_t ip),
                                             void     (*pf_set_prefetching)(x86_cpu_t *cpu, int p),
                                             int      (*pf_get_pos)(x86_cpu_t *cpu),
                                             uint16_t (*pf_get_ip)(x86_cpu_t *cpu),
                                             int      (*pf_get_prefetching)(x86_cpu_t *cpu),
                                             int      (*pf_get_size)(x86_cpu_t *cpu),
                                             void     (*c_wait)(x86_cpu_t *cpu, int c, int bus));

extern void    wait_cycs(int c, int bus);
extern void    wait_cycs_cpu(x86_cpu_t *cpu, int c, int bus);

#define prefetch_queue_set_suspended(s) prefetch_queue_set_prefetching(!s)
#define prefetch_queue_get_suspended !prefetch_queue_get_prefetching

/* DR7 as the CPU holds it. From the Pentium on bit 10 reads 1, and bits 11,
   12, 14 and 15 read 0. On the 386 (230985, Figure 12-1), the 486
   (273021, Table 9-8: 0 after RESET) and the Am486 (Hardware Reference
   Manual, Table 6-2: the same) bit 10 is not fixed. It is 1 on the Cyrix
   CPUs (Cx486SLC/e data sheet, Table 2-1: 400h after RESET) and on the
   Enhanced Am486 and Am5x86 (19225 and 19751, Table 11: 400h on entry to
   SMM). */
static __inline uint32_t
cpu_dr7_value(uint32_t val)
{
    if (is586)
        return (val | 0x00000400) & ~0x0000d800;
    return (cpu_iscyrix || is_am486) ? (val | 0x00000400) : val;
}

extern void    fpu_postamble(void);

/* Multi-instance 808x / 80186 API (for standalone coprocessors like DECtalk PC). */
extern x86_cpu_t *x86_808x_create(const x86_808x_config_t *cfg, const cpu_bus_t *bus);
extern void       x86_808x_destroy(x86_cpu_t *cpu);
extern void       x86_808x_reset(x86_cpu_t *cpu, int hard);
extern void       x86_808x_exec(x86_cpu_t *cpu, int32_t cycs);
extern void       x86_808x_exec_instruction(x86_cpu_t *cpu);
extern void       x86_808x_nmi(x86_cpu_t *cpu);
extern void       x86_808x_set_ip(x86_cpu_t *cpu, uint16_t ip);
extern uint16_t   x86_808x_get_ip(const x86_cpu_t *cpu);
extern void       x86_808x_interrupt(x86_cpu_t *cpu, uint16_t addr);
extern void       x86_808x_attach_i8018x_pcb(x86_cpu_t *cpu, struct i8018x_pcb_t *pcb);

#endif /*EMU_CPU_TABLE_H*/
