// SPDX-License-Identifier: GPL-2.0-or-later
// IRETD from ring 0 into V86 mode or ring 3 with VIF and VIP both set: with
// CR4.VME, or CR4.PVI in ring 3, #GP(0) at the first instruction there. The
// values for the Pentium MMX are those of a real one; the others are Intel's
// manual, by which the two flags count only below IOPL 3.
#include "x86seg_2386.c"

#define SEL_CODE0 0x08
#define SEL_DATA0 0x10
#define SEL_CODE3 0x1b
#define SEL_DATA3 0x23
#define GDT_BASE  0x1000
#define ESP0      0x8000
#define NEW_EIP   0x1234

static uint8_t mem[0x40000];
static int     stepped; // TF set as the IRETD begins

uint8_t
readmembl_2386(uint32_t addr)
{
    return mem[addr];
}

uint16_t
readmemwl_2386(uint32_t addr)
{
    return mem[addr] | (mem[addr + 1] << 8);
}

uint32_t
readmemll_2386(uint32_t addr)
{
    return readmemwl_2386(addr) | ((uint32_t) readmemwl_2386(addr + 2) << 16);
}

void
writemembl_2386(uint32_t addr, uint8_t val)
{
    mem[addr] = val;
}

void
writememwl_2386(uint32_t addr, uint16_t val)
{
    mem[addr]     = val & 0xff;
    mem[addr + 1] = val >> 8;
}

void
writememll_2386(uint32_t addr, uint32_t val)
{
    writememwl_2386(addr, val & 0xffff);
    writememwl_2386(addr + 2, val >> 16);
}

// What x86seg.c reaches outside itself; the IRETD uses little of it.
cpu_state_t      cpu_state;
struct cpu_t    *cpu_s;
cpu_events_t     cpu_events;
call_gate_undo_t call_gate_undo;
x86seg           gdt, ldt, idt, tr;
uint32_t         abrt_error, call_far_a_addr, cr3, cr4, dr[8], use32;
uint16_t         call_far_a_word, cpu_cur_status, oldcs;
uint8_t          high_page;
uint64_t         cpu_CR4_mask;
int              stack32, trap, optype, intgatesize, oldcpl, cpl_override, mem_held_num;
int              cgate16, cgate32, cgate_task, cpu_block_end, cpu_16bitbus, cpu_use_exec, rf_flag_no_clear;
int              is386 = 1, is486, is586, is_p6, is_pentium, isibm486, israpidcad, CPUID, cpu_debug_regs_486;
int              call_far_a_pending, call_far_checks_eip_limit, call_far_stack_test, call_gate_fault_restores, far_load_order;
int              int_frame_fault_restores, retf_checks_eip_limit, retf_stack_test, task_busy_undo, x86_int_sw_iopl_exempt;
int              codegen_flat_ds, codegen_flat_es, codegen_flat_ss, codegen_wide_ds, codegen_wide_ss;
int              timing_call_pm, timing_call_pm_gate, timing_call_pm_gate_inner, timing_int_pm, timing_int_pm_outer;
int              timing_iret_pm, timing_iret_pm_outer, timing_iret_rm, timing_iret_v86;
int              timing_jmp_pm, timing_jmp_pm_gate, timing_jmp_rm, timing_retf_pm, timing_retf_pm_outer;
int              timing_pf, timing_gpf, timing_task_switch;

#define STUB(proto) \
    proto           \
    {               \
    }
STUB(void flushmmucache(void))
STUB(void flushmmucache_nopc(void))
STUB(void flushmmucache_ring3(void))
STUB(void mem_held_promote(void))
STUB(void pae_load_pdptes(void))
STUB(void cpu_386_flags_extract(void))
STUB(void cpu_386_flags_rebuild(void))
STUB(void cpu_set_edx(void))
STUB(void cpu_dr7_update(void))
STUB(void softresetx86_from(UNUSED(int src)))
STUB(void call_gate_undo_save(void))
STUB(void call_gate_undo_restore(void))
STUB(void writemembl_no_mmut_2386(UNUSED(uint32_t addr), UNUSED(uint32_t a64), UNUSED(uint8_t val)))

uint8_t
readmembl_no_mmut_2386(UNUSED(uint32_t addr), UNUSED(uint32_t a64))
{
    return 0xff;
}

uint64_t
mmutranslate_noabrt_2386(uint32_t addr, UNUSED(int rw))
{
    return addr;
}

#define FAULT(name)                       \
    void                                  \
    name(UNUSED(char *s), uint16_t error) \
    {                                     \
        cpu_state.abrt = 1;               \
        abrt_error     = error;           \
    }
FAULT(x86gpf)
FAULT(x86gpf_expected)
FAULT(x86np)
FAULT(x86ss)
FAULT(x86ts)

void
do_seg_load(x86seg *s, uint16_t *segdat)
{
    s->base       = segdat[1] | ((segdat[2] & 0xff) << 16);
    s->limit      = desc_limit(segdat);
    s->limit_low  = 0;
    s->limit_high = s->limit;
    s->access     = segdat[2] >> 8;
    s->ar_high    = segdat[3] & 0xff;
}

static void
descriptor(uint16_t sel, uint32_t lo, uint32_t hi)
{
    writememll_2386(GDT_BASE + (sel & ~7), lo);
    writememll_2386(GDT_BASE + (sel & ~7) + 4, hi);
}

static int
check(const char *name, uint32_t new_eflags, uint32_t new_cr4, int ring0, int fault)
{
    const int      v86       = !!(new_eflags & (VM_FLAG << 16));
    const uint16_t cs_sel    = v86 ? 0x1000 : ring0 ? SEL_CODE0 : SEL_CODE3;
    const uint32_t frame[9]  = { NEW_EIP, cs_sel, new_eflags, 0x2800, v86 ? 0x1000 : SEL_DATA3, 0x1000, 0x1000, 0x1000, 0x1000 };
    int            ok;

    memset(mem, 0, sizeof(mem));
    memset(&cpu_state, 0, sizeof(cpu_state));
    descriptor(SEL_CODE0, 0x0000ffff, 0x00cf9a00);
    descriptor(SEL_DATA0, 0x0000ffff, 0x00cf9200);
    descriptor(SEL_CODE3, 0x0000ffff, 0x00cffa00);
    descriptor(SEL_DATA3, 0x0000ffff, 0x00cff200);
    gdt.base  = GDT_BASE;
    gdt.limit = 0xff;
    cr0       = 1;
    cr4       = new_cr4;
    CS        = SEL_CODE0;
    SS        = SEL_DATA0;
    do_seg_load(&cpu_state.seg_cs, (uint16_t *) &mem[GDT_BASE + SEL_CODE0]);
    do_seg_load(&cpu_state.seg_ss, (uint16_t *) &mem[GDT_BASE + SEL_DATA0]);
    oldcpl          = 0;
    cpu_state.flags = stepped ? T_FLAG : 0;
    stack32         = 1;
    ESP             = ESP0;
    cpu_state.oldpc = 0x5555;
    cpu_state.pc    = 0x5556;
    abrt_error      = 0xffff;
    // Flags of an earlier instruction, which must not be mixed into the pushed ones
    cpu_state.flags_op = FLAGS_ZN8;
    for (int i = 0; i < 9; i++)
        writememll_2386(ESP0 + i * 4, frame[i]);

    pmodeiret_2386(1);

    // The fault belongs to the instruction returned to, and the flags it
    // pushes are the ones loaded
    ok = (!!cpu_state.abrt == fault) && (CS == cs_sel) && (cpu_state.pc == NEW_EIP) && (cpu_state.eflags == (new_eflags >> 16)) &&
         (cpu_state.flags == (new_eflags & 0xffff)) && (cpu_state.oldpc == (fault ? NEW_EIP : 0x5555)) &&
         (!fault || (!abrt_error && (cpu_state.flags_op == FLAGS_UNKNOWN)));
    if (!ok)
        fprintf(stderr, "failed: %s: fault %d, at %04x:%04x, eflags %04x%04x\n", name, !!cpu_state.abrt, CS, cpu_state.oldpc,
                cpu_state.eflags, cpu_state.flags);
    return !ok;
}

int
main(void)
{
    const uint32_t vm       = VM_FLAG << 16;
    const uint32_t vif      = VIF_FLAG << 16;
    const uint32_t vip      = VIP_FLAG << 16;
    struct cpu_t   mmx      = { .cpu_type = CPU_PENTIUMMMX };
    struct cpu_t   pentium  = { .cpu_type = CPU_PENTIUM };
    struct cpu_t   pentium2 = { .cpu_type = CPU_PENTIUM2 };
    struct cpu_t   k6       = { .cpu_type = CPU_K6 };
    struct cpu_t   late486  = { .cpu_type = CPU_i486DX_SLENH };
    int            failures = 0;

    is486        = 1;
    CPUID        = 1;
    cpu_CR4_mask = CR4_VME | CR4_PVI;

    cpu_s      = &mmx;
    is586      = 1;
    is_pentium = 1;
    failures += check("MMX, V86, IOPL 0", vm | vif | vip | 0x0002, CR4_VME, 0, 1);
    failures += check("MMX, V86, IOPL 0, IF", vm | vif | vip | 0x0202, CR4_VME, 0, 1);
    failures += check("MMX, V86, IOPL 3", vm | vif | vip | 0x3002, CR4_VME, 0, 1);
    failures += check("MMX, V86, no VME", vm | vif | vip | 0x0002, CR4_PVI, 0, 0);
    failures += check("MMX, V86, VIF alone", vm | vif | 0x0002, CR4_VME, 0, 0);
    failures += check("MMX, V86, VIP alone", vm | vip | 0x0002, CR4_VME, 0, 0);
    failures += check("MMX, ring 3, PVI", vif | vip | 0x0002, CR4_PVI, 0, 1);
    failures += check("MMX, ring 3, no PVI", vif | vip | 0x0002, CR4_VME, 0, 0);
    failures += check("MMX, ring 3, PVI, IOPL 3", vif | vip | 0x3002, CR4_PVI, 0, 0);
    failures += check("MMX, back to ring 0, PVI", vif | vip | 0x0002, CR4_PVI, 1, 0);
    failures += check("MMX, V86, TF loaded", vm | vif | vip | 0x0102, CR4_VME, 0, 1);
    // The #DB of the step over the IRETD comes first
    stepped = 1;
    failures += check("MMX, V86, IRETD stepped", vm | vif | vip | 0x0002, CR4_VME, 0, 0);
    failures += check("MMX, ring 3, IRETD stepped", vif | vip | 0x0002, CR4_PVI, 0, 0);
    stepped = 0;

    cpu_s = &pentium;
    failures += check("Pentium, V86, IOPL 0", vm | vif | vip | 0x0002, CR4_VME, 0, 1);
    failures += check("Pentium, V86, IOPL 3", vm | vif | vip | 0x3002, CR4_VME, 0, 0);

    cpu_s      = &pentium2;
    is_pentium = 0;
    is_p6      = 1;
    failures += check("Pentium II, V86, IOPL 0", vm | vif | vip | 0x0002, CR4_VME, 0, 1);
    failures += check("Pentium II, V86, IOPL 3", vm | vif | vip | 0x3002, CR4_VME, 0, 0);
    failures += check("Pentium II, ring 3, PVI", vif | vip | 0x0002, CR4_PVI, 0, 1);

    // Not known to do it
    cpu_s = &k6;
    is_p6 = 0;
    failures += check("K6, V86, IOPL 0", vm | vif | vip | 0x0002, CR4_VME, 0, 0);
    cpu_s      = &late486;
    is586      = 0;
    is_pentium = 1;
    failures += check("late 486, V86, IOPL 0", vm | vif | vip | 0x0002, CR4_VME, 0, 0);

    printf("IRETD with VIF and VIP: %d failure(s)\n", failures);
    return failures != 0;
}
