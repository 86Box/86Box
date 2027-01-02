/*
 * 86Box    A hypervisor and IBM PC system emulator that specializes in
 *          running old operating systems and software designed for IBM
 *          PC systems and compatibles from 1981 through fairly recent
 *          system designs based on the PCI bus.
 *
 *          This file is part of the 86Box distribution.
 *
 *          INT n in V86 mode with and without CR4.VME: whether the program's
 *          own table, the gate or #GP serves it, and the flags it pushes and
 *          leaves. The handlers are the emulator's own code; memory is a flat
 *          buffer. The expected values are those of a Pentium MMX.
 */
#include "../../src/cpu/386_common.c"
#include <86box/automation.h>
#include "x86_ops.h"

#define CLOCK_CYCLES(c)
#define PREFETCH_RUN(a, b, c, d, e, f, g, h)
#include "../../src/cpu/x86_ops_int.h"

#define VECTOR   0x30
#define TSS_BASE 0x1000
#define MAP_AT   0x68 /* the redirection bit map; the map of ports is behind it */
#define SS_BASE  0x8000

static uint8_t test_ram[0x10000];

cpu_state_t  cpu_state;
int          stack32;
int          cpu_use_exec = 1;
int          is_p6;
int          is486 = 1;
int          cpu_block_end;
int          timing_int;
int          timing_int_rm;
int          trap;
int          codegen_in_recompile;
uint8_t      znptable8[256];
uintptr_t    readlookup2[2097152];
uintptr_t    writelookup2[1048576];

/* Only for the rest of 386_common.c, which the cases don't reach */
cyrix_t      cyrix;
gxm_t        gxm;
msr_t        msr;
__thread int is_cpu_thread = 1;
uint8_t      ccr1, ccr4;
uint32_t     cpu_fast_off_flags, rammask;
int          is386 = 1, is386ex, is586, is6117, is_am486, is_am486dxl, is_cx6x86, is_cxsmm, is_gxm, is_k5, is_k6, is_pentium;
int          codegen_flat_ss, codegen_wide_ss, cpu_16bitbus, cpu_cache_int_enabled, cpu_end_block_after_ins, cpu_iscyrix;
int          cpu_cycles_read, cpu_cycles_read_l, cpu_cycles_write, cpu_cycles_write_l, cpu_mca_bus, cpu_pc98_hooks;
int          cpu_prefetch_cycles, cpu_prefetch_width, cpu_rom_prefetch_cycles, mem_a20_state, mem_held_num, nmi_mask;

void     cpu_car_update(void) { }
int      cpu_pc98_vx_bus_active_impl(void) { return 0; }
void     cyrix_load_seg_descriptor(UNUSED(uint32_t addr), UNUSED(x86seg *seg)) { }
void     cyrix_load_seg_descriptor_2386(UNUSED(uint32_t addr), UNUSED(x86seg *seg)) { }
void     cyrix_write_seg_descriptor(UNUSED(uint32_t addr), UNUSED(x86seg *seg)) { }
void     cyrix_write_seg_descriptor_2386(UNUSED(uint32_t addr), UNUSED(x86seg *seg)) { }
void     do_seg_load(UNUSED(x86seg *s), UNUSED(uint16_t *segdat)) { }
void     startblit(void) { }
void     endblit(void) { }
void     flushmmucache(void) { }
void     flushmmucache_nopc(void) { }
void     flushmmucache_ring3(void) { }
int      ioapic_lint1_raise(void) { return 0; }
void     mem_held_promote(void) { }
void     pae_load_pdptes(void) { }
void     smram_backup_all(void) { }
void     smram_recalc_all(UNUSED(int ret)) { }
void     x86_smm_event(void) { }
void     timer_disable(UNUSED(pc_timer_t *timer)) { }
void     timer_on_auto(UNUSED(pc_timer_t *timer), UNUSED(double period)) { }
void     x86de(UNUSED(char *s), UNUSED(uint16_t error)) { }
uint8_t  readmembl_nh(UNUSED(uint32_t addr)) { return 0; }
uint32_t readmemll(UNUSED(uint32_t addr)) { return 0; }
void     writememll(UNUSED(uint32_t addr), UNUSED(uint32_t val)) { }

enum { OWN_TABLE, GATE, GP };
static int way;
static int table_reads_as_program; /* words of the table, read with the program's rights */
static int writes_as_system;       /* words of the frame, written with the system's */

void pmodeint(UNUSED(int num), UNUSED(int soft)) { way = GATE; }
void pmodeint_2386(UNUSED(int num), UNUSED(int soft)) { way = GATE; }
void loadcs(uint16_t seg) { CS = seg; }
void loadcs_2386(uint16_t seg) { CS = seg; }

void
x86gpf(UNUSED(char *s), UNUSED(uint16_t error))
{
    cpu_state.abrt = ABRT_GPF;
    way            = GP;
}

void
x86gpf_expected(char *s, uint16_t error)
{
    x86gpf(s, error);
}

void    cpu_set_edx(void) { }
void    softresetx86_from(UNUSED(int src)) { }
uint8_t readmembl(uint32_t addr) { return test_ram[addr]; }

uint16_t
readmemwl(uint32_t addr)
{
    uint16_t val;

    if (addr < 0x400)
        table_reads_as_program += !cpl_override;
    memcpy(&val, &test_ram[addr], 2);
    return val;
}

void
writememwl(uint32_t addr, uint16_t val)
{
    writes_as_system += cpl_override;
    memcpy(&test_ram[addr], &val, 2);
}

void writememwl_nh(uint32_t addr, uint16_t val) { writememwl(addr, val); }

static const struct {
    const char *name;
    int         vme;
    int         map_bit;
    uint16_t    flags;
    uint16_t    eflags;
    int         want_way;
    uint16_t    want_pushed;
    uint16_t    want_flags;
    uint16_t    want_eflags;
} cases[] = {
    { "no VME, IOPL 3",              0, 0, 0x3202, VM_FLAG,            GATE,      0,      0x3202, VM_FLAG            },
    { "no VME, IOPL 0",              0, 0, 0x0202, VM_FLAG,            GP,        0,      0x0202, VM_FLAG            },
    { "map 1, IOPL 3",               1, 1, 0x3202, VM_FLAG,            GATE,      0,      0x3202, VM_FLAG            },
    { "map 1, IOPL 0",               1, 1, 0x0202, VM_FLAG | VIF_FLAG, GP,        0,      0x0202, VM_FLAG | VIF_FLAG },
    { "map 0, IOPL 3, IF and NT",    1, 0, 0x7202, VM_FLAG,            OWN_TABLE, 0x7202, 0x7002, VM_FLAG            },
    { "map 0, IOPL 3, TF",           1, 0, 0x3102, VM_FLAG,            OWN_TABLE, 0x3102, 0x3002, VM_FLAG            },
    { "map 0, IOPL 0, IF 0, VIF 1",  1, 0, 0x0002, VM_FLAG | VIF_FLAG, OWN_TABLE, 0x3202, 0x0002, VM_FLAG            },
    { "map 0, IOPL 0, IF 1, VIF 0",  1, 0, 0x0202, VM_FLAG,            OWN_TABLE, 0x3002, 0x0202, VM_FLAG            },
    { "map 0, IOPL 0, VIP",          1, 0, 0x0202, VM_FLAG | VIP_FLAG, OWN_TABLE, 0x3002, 0x0202, VM_FLAG | VIP_FLAG },
    { "map 0, IOPL 0, all flags",    1, 0, 0x4ed7, VM_FLAG | VIF_FLAG, OWN_TABLE, 0x7ed7, 0x4ed7, VM_FLAG            },
};

int
main(void)
{
    int failures = 0;

    /* Every access by the functions above */
    memset(readlookup2, 0xff, sizeof(readlookup2));
    memset(writelookup2, 0xff, sizeof(writelookup2));

    for (size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); i++) {
        const int own = cases[i].want_way == OWN_TABLE;
        int       ok;

        memset(test_ram, 0, sizeof(test_ram));
        memset(&cpu_state, 0, sizeof(cpu_state));
        writememwl(VECTOR * 4, 0x2345);
        writememwl(VECTOR * 4 + 2, 0x3000);
        writememwl(TSS_BASE + 0x66, MAP_AT + 32);
        test_ram[TSS_BASE + MAP_AT + (VECTOR >> 3)] = cases[i].map_bit ? (1 << (VECTOR & 7)) : 0;
        tr.base            = TSS_BASE;
        tr.limit           = 0x2000;
        cr0                = 1;
        cr4                = cases[i].vme ? CR4_VME : 0;
        cpu_state.flags    = cases[i].flags;
        cpu_state.eflags   = cases[i].eflags;
        cpu_state.flags_op = FLAGS_UNKNOWN;
        cpu_state.seg_ss.base = SS_BASE;
        CS                 = 0x1000;
        cpu_state.pc       = 0x0102; /* behind the INT n */
        SP                 = 0x2800;
        way                = OWN_TABLE;

        table_reads_as_program = 0;
        writes_as_system       = 0;

        opINT_n(VECTOR, 0);

        ok = (way == cases[i].want_way) && (cpu_state.flags == cases[i].want_flags) && (cpu_state.eflags == cases[i].want_eflags) &&
             (SP == (own ? 0x27fa : 0x2800)) && (CS == (own ? 0x3000 : 0x1000)) && (cpu_state.pc == (own ? 0x2345 : 0x0102)) &&
             !table_reads_as_program && !writes_as_system && !cpl_override;
        if (own)
            ok = ok && (readmemwl(SS_BASE + 0x27fe) == cases[i].want_pushed) && (readmemwl(SS_BASE + 0x27fc) == 0x1000) && (readmemwl(SS_BASE + 0x27fa) == 0x0102);
        if (!ok) {
            fprintf(stderr, "failed: %s: way %i, pushed %04x, flags %04x, eflags %04x, SP %04x, CS:IP %04x:%04x\n", cases[i].name,
                    way, readmemwl(SS_BASE + 0x27fe), cpu_state.flags, cpu_state.eflags, SP, CS, cpu_state.pc);
            failures++;
        }
    }

    printf("INT n in V86 mode: %i failure(s)\n", failures);
    return failures != 0;
}
