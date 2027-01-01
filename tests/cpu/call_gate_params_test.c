// SPDX-License-Identifier: GPL-2.0-or-later
// A far CALL through a call gate to an inner ring copies the parameters from
// the caller's SS:ESP: all 32 bits of ESP with a 32-bit stack segment, SP
// alone with a 16-bit one, whichever size the gate has.
#include "x86seg_2386.c"

#define SEL_CODE3 0x1b
#define SEL_CODE0 0x20
#define SEL_DATA0 0x28
#define SEL_DATA3 0x33
#define SEL_GATE  0x3b
#define GDT_BASE  0x1000
#define TSS_BASE  0x2000
#define ESP0      0x8000
#define PARAM(i)  (0x1111a001u * ((i) + 1))

static uint8_t mem[0x40000];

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

// What x86seg.c reaches outside itself; the CALL uses little of it.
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
int timing_pf          = 0;
int timing_gpf         = 0;
int timing_task_switch = 0;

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
check(int gate32, int ss32, uint32_t esp)
{
    const int      size      = gate32 ? 4 : 2;
    const uint32_t mask      = gate32 ? 0xffffffff : 0xffff;
    const uint32_t caller_sp = ss32 ? esp : (esp & 0xffff);
    int            failures  = 0;

    memset(mem, 0, sizeof(mem));
    memset(&cpu_state, 0, sizeof(cpu_state));
    descriptor(SEL_CODE3, 0x0000ffff, 0x00cffa00);
    descriptor(SEL_CODE0, 0x0000ffff, gate32 ? 0x00cf9a00 : 0x00009a00);
    descriptor(SEL_DATA0, 0x0000ffff, 0x00cf9200);
    descriptor(SEL_DATA3, 0x0000ffff, ss32 ? 0x00cff200 : 0x0000f200);
    descriptor(SEL_GATE, (SEL_CODE0 << 16) | 0x4000, (gate32 ? 0xec00 : 0xe400) | 3);
    gdt.base  = GDT_BASE;
    gdt.limit = 0xff;
    tr.base   = TSS_BASE;
    tr.limit  = 0x67;
    tr.access = 0x8b;
    writememll_2386(TSS_BASE + 4, ESP0);
    writememwl_2386(TSS_BASE + 8, SEL_DATA0);

    cr0 = 1;
    CS  = SEL_CODE3;
    SS  = SEL_DATA3;
    do_seg_load(&cpu_state.seg_cs, (uint16_t *) &mem[GDT_BASE + (SEL_CODE3 & ~7)]);
    do_seg_load(&cpu_state.seg_ss, (uint16_t *) &mem[GDT_BASE + (SEL_DATA3 & ~7)]);
    oldcpl  = 3;
    stack32 = ss32;
    ESP     = esp;
    for (int i = 0; i < 3; i++) {
        if (gate32)
            writememll_2386(caller_sp + i * size, PARAM(i));
        else
            writememwl_2386(caller_sp + i * size, PARAM(i) & 0xffff);
    }

    loadcscall_2386(SEL_GATE, 0, 1);

    failures += cpu_state.abrt || (CS != SEL_CODE0) || (cpu_state.pc != 0x4000) || (ESP != ESP0 - 5 * size);
    for (int i = 0; i < 3; i++)
        failures += (readmemll_2386(ESP + i * size) & mask) != (PARAM(i) & mask);
    failures += (readmemll_2386(ESP + 3 * size) & mask) != (esp & mask);
    failures += (readmemwl_2386(ESP + 4 * size)) != SEL_DATA3;
    if (failures)
        fprintf(stderr, "failed: %d-bit gate, %d-bit stack segment, ESP %08x\n", gate32 ? 32 : 16, ss32 ? 32 : 16, esp);
    return !!failures;
}

int
main(void)
{
    static const uint32_t esps[] = { 0x9000, 0x29000, 0x1fffe };
    int                   failures = 0;

    for (int gate32 = 0; gate32 < 2; gate32++)
        for (int ss32 = 0; ss32 < 2; ss32++)
            for (int i = 0; i < 2 + ss32; i++)
                failures += check(gate32, ss32, esps[i]);

    printf("call gate parameters: %d failure(s)\n", failures);
    return failures != 0;
}
