/*
 * 86Box    A hypervisor and IBM PC system emulator that specializes in
 *          running old operating systems and software designed for IBM
 *          PC systems and compatibles from 1981 through fairly recent
 *          system designs based on the PCI bus.
 *
 *          This file is part of the 86Box distribution.
 *
 *          The auto HALT restart slot of the SMM save state, and INIT while
 *          in SMM. HLT, the SMI, RSM, the reset and port 92h are the
 *          emulator's own code; memory is a flat buffer.
 */
#include "../../src/cpu/386_common.c"
#include "../../src/port_92.c"
#include "x86_ops.h"

#define CLOCK_CYCLES(c)
#define CLOCK_CYCLES_ALWAYS(c)
#define PREFETCH_RUN(a, b, c, d, e, f, g, h)
#define PREFETCH_PREFIX()
#define ILLEGAL_ON(c) (void) (c)
#define fetch_ea_16(rmdat)
#define fetch_ea_32(rmdat)
#include "../../src/cpu/x86_ops_misc.h"

/* ------------------------------------------------------------------ */
/* What the code under test reaches outside                            */
/* ------------------------------------------------------------------ */

#define SMBASE 0x30000
#define EIP_AT 0x1234 /* behind the HLT, or behind the interrupted instruction */

static uint8_t test_ram[0x40000];

cpu_state_t       cpu_state;
fpu_state_t       fpu_state;
cyrix_t           cyrix;
gxm_t             gxm;
msr_t             msr;
pic_t             pic;
pic_t             pic2;
static CPU        test_cpu;
CPU              *cpu_s = &test_cpu;
cpu_family_t     *cpu_f;
const machine_t   machines[2] = { { .init = machine_at_pl5600d_init } };
const OpFn       *x86_opcodes;
const OpFn       *x86_2386_opcodes;
uintptr_t         readlookup2[2097152];
uintptr_t         writelookup2[1048576];
__thread int      is_cpu_thread = 1;
uint8_t           ccr0, ccr1, ccr2, ccr3, ccr4, ccr5, ccr6, ccr7;
uint8_t           cpu_lapic_extint_live[256];
uint8_t           ioapic_irq_path_active;
double            SYSCLK;
uint32_t          cpu_fast_off_flags, cpu_lapic_irr_live, rammask;
int               is186, is286 = 1, is386 = 1, is386ex, is486 = 1, is586, is6117, isibm486;
int               is_am486, is_am486dxl, is_cx6x86, is_cxsmm, is_gxm, is_k5, is_k6, is_nec, is_p6, is_pentium;
int               codegen_flat_ss, codegen_in_recompile, codegen_wide_ss;
int               cascade, cgate32, cpu_16bitbus, cpu_alt_reset, cpu_block_end, cpu_cache_ext_enabled, cpu_cache_int_enabled, cpu_cpurst_on_sr;
int               cpu_cycles_read, cpu_cycles_read_l, cpu_cycles_write, cpu_cycles_write_l, cpu_end_block_after_ins;
int               cpu_iscyrix, cpu_legacy_808x, cpu_mca_bus, cpu_old_paging, cpu_pc98_hooks, cpu_prefetch_cycles;
int               cpu_prefetch_width, cpu_rom_prefetch_cycles, cpu_use_exec = 1, fpu_ferr, fpu_ignne, fpu_softfloat, fpu_type;
int               hascache = 1, i8018x_pcb_cascade, inrecomp, machine, mem_a20_alt, mem_a20_chipset, mem_a20_key;
int               mem_a20_state, mem_held_num, nmi_mask, shadowbios, shadowbios_write, timing_int, timing_int_rm;

int      machine_at_pl5600d_init(UNUSED(const machine_t *model)) { return 0; }
int      cpu_is_p5(void) { return is_pentium; }
int      cpu_init_keeps_state(void) { return is_pentium || is_p6; }
int      cpu_soft_reset_keeps_fpu(void) { return 1; }
void     cpu_set_edx(void) { }
void     cpu_car_invalidate(void) { }
void     cpu_car_update(void) { }
void     cpu_gxm_reset(void) { }
int      cpu_lapic_highest_deliverable_irr_index(UNUSED(uint8_t lapic_index), UNUSED(int started)) { return -1; }
int      cpu_pc98_vx_bus_active_impl(void) { return 0; }
void     cpu_tr_reset(void) { }
void     cpu_update_waitstates(void) { }
void     cpu_ven_reset(void) { }
void     codegen_reset(void) { }
void     codegen_set_rounding_mode(UNUSED(int mode)) { }
void     automation_reset(UNUSED(int hard)) { }
void     cyrix_load_seg_descriptor(UNUSED(uint32_t addr), UNUSED(x86seg *seg)) { }
void     cyrix_load_seg_descriptor_2386(UNUSED(uint32_t addr), UNUSED(x86seg *seg)) { }
void     cyrix_write_seg_descriptor(UNUSED(uint32_t addr), UNUSED(x86seg *seg)) { }
void     cyrix_write_seg_descriptor_2386(UNUSED(uint32_t addr), UNUSED(x86seg *seg)) { }
void     device_reset_all(UNUSED(uint32_t match_flags)) { }
void     dma_reset(void) { }
void     dma_set_at(UNUSED(uint8_t is_at)) { }
void     do_seg_load(UNUSED(x86seg *s), UNUSED(uint16_t *segdat)) { }
void     startblit(void) { }
void     endblit(void) { }
void     flushmmucache(void) { }
void     flushmmucache_nopc(void) { }
void     flushmmucache_ring3(void) { }
int      ioapic_external_interrupt_pending(void) { return 0; }
int      ioapic_lint1_raise(void) { return 0; }
int      ioapic_pic_fallback_allowed(void) { return 0; }
void     ioapic_processor_reset(void) { }
void     lapic_index_board_reset(UNUSED(uint8_t index)) { }
void     loadcs(UNUSED(uint16_t seg)) { }
void     loadcs_2386(UNUSED(uint16_t seg)) { }
void     mem_a20_recalc(void) { }
void     mem_a20_reset_line_arm(UNUSED(int open)) { }
void     mem_a20_reset_vector_bypass_once(void) { }
void     mem_held_promote(void) { }
void     pae_load_pdptes(void) { }
void     pci_reset(void) { }
static int delivery_faults;
void     pmodeint(UNUSED(int num), UNUSED(int soft)) { cpu_state.abrt = delivery_faults; }
void     pmodeint_2386(UNUSED(int num), UNUSED(int soft)) { }
void     ppi_reset(void) { }
void     reset_808x(UNUSED(int hard)) { }
void     reset_vx0(UNUSED(int hard)) { }
void     xtce_reset(UNUSED(int hard)) { }
void     resetreadlookup(void) { }
void     SF_FPU_reset(void) { }
void     smram_backup_all(void) { }
void     smram_recalc_all(UNUSED(int ret)) { }
void     timer_add(UNUSED(pc_timer_t *timer), UNUSED(void (*callback)(void *priv)), UNUSED(void *priv), UNUSED(int start_timer)) { }
void     timer_enable(UNUSED(pc_timer_t *timer)) { }
void     timer_disable(UNUSED(pc_timer_t *timer)) { }
void     timer_on_auto(UNUSED(pc_timer_t *timer), UNUSED(double period)) { }
void     x86de(UNUSED(char *s), UNUSED(uint16_t error)) { }
void     x86gpf(UNUSED(char *s), UNUSED(uint16_t error)) { }
void     x86seg_reset(void) { }
uint16_t x87_initial_control_word(void) { return 0x037f; }

void
io_sethandler(UNUSED(uint16_t base), UNUSED(uint16_t size),
              UNUSED(uint8_t (*inb)(uint16_t port, void *priv)),
              UNUSED(uint16_t (*inw)(uint16_t port, void *priv)),
              UNUSED(uint32_t (*inl)(uint16_t port, void *priv)),
              UNUSED(void (*outb)(uint16_t port, uint8_t val, void *priv)),
              UNUSED(void (*outw)(uint16_t port, uint16_t val, void *priv)),
              UNUSED(void (*outl)(uint16_t port, uint32_t val, void *priv)),
              UNUSED(void *priv))
{
}

void
io_removehandler(UNUSED(uint16_t base), UNUSED(uint16_t size),
                 UNUSED(uint8_t (*inb)(uint16_t port, void *priv)),
                 UNUSED(uint16_t (*inw)(uint16_t port, void *priv)),
                 UNUSED(uint32_t (*inl)(uint16_t port, void *priv)),
                 UNUSED(void (*outb)(uint16_t port, uint8_t val, void *priv)),
                 UNUSED(void (*outw)(uint16_t port, uint16_t val, void *priv)),
                 UNUSED(void (*outl)(uint16_t port, uint32_t val, void *priv)),
                 UNUSED(void *priv))
{
}

uint32_t
readmemll(uint32_t addr)
{
    uint32_t val;

    memcpy(&val, &test_ram[addr], 4);
    return val;
}

void
writememll(uint32_t addr, uint32_t val)
{
    memcpy(&test_ram[addr], &val, 4);
}

uint8_t  readmembl_nh(uint32_t addr) { return test_ram[addr]; }
uint16_t readmemwl(uint32_t addr) { return readmemll(addr); }
void     writememwl(UNUSED(uint32_t addr), UNUSED(uint16_t val)) { }
void     writememwl_nh(UNUSED(uint32_t addr), UNUSED(uint16_t val)) { }

/* ------------------------------------------------------------------ */
/* Cases                                                               */
/* ------------------------------------------------------------------ */

typedef struct {
    const char *name;
    int        *is;
    int         holds_init;
    int         io_restart; /* steps EIP back for the I/O restart slot */
} type_t;

static const type_t types[] = {
    { "Am5x86",      &is_am486,   0, 1 },
    { "Pentium",     &is_pentium, 1, 1 },
    { "K5",          &is_k5,      0, 0 },
    { "K6",          &is_k6,      0, 1 },
    { "Pentium Pro", &is_p6,      0, 1 },
};

static int failures;

static void
check(const type_t *t, const char *what, uint32_t got, uint32_t want)
{
    if (got != want) {
        printf("%s, %s: %08X, not %08X\n", t->name, what, got, want);
        failures++;
    }
}

/* An SMI that finds the processor in HLT, or behind another instruction. */
static void
smi(int in_hlt)
{
    cpu_state.pc = EIP_AT;
    smi_line     = 1;
    if (in_hlt)
        opHLT(0);
    else
        enter_smm_check(0);
}

static void
halt_restart(const type_t *t)
{
    const uint32_t slots = SMBASE + 0xff00;

    smi(1);
    check(t, "slots after HLT", readmemll(slots), 0x00010000);
    opRSM(0);
    check(t, "EIP, HLT restarted", cpu_state.pc, EIP_AT - 1);

    smi(1);
    test_ram[slots + 2] = 0;
    opRSM(0);
    check(t, "EIP, HALT restart cleared", cpu_state.pc, EIP_AT);

    smi(1);
    test_ram[slots] = 0;
    opRSM(0);
    check(t, "EIP, I/O restart cleared", cpu_state.pc, EIP_AT - 1);

    /* Another SMI, taken as RSM finishes: in the HLT again, or behind it. */
    for (int cleared = 0; cleared < 2; cleared++) {
        smi(1);
        smi_line = 1;
        enter_smm_check(0);
        if (cleared)
            test_ram[slots + 2] = 0;
        opRSM(0);
        check(t, "in SMM, SMI after HLT", in_smm, 1);
        check(t, "slots, SMI after HLT", readmemll(slots), cleared ? 0 : 0x00010000);
        check(t, "saved EIP, SMI after HLT", readmemll(SMBASE + 0xfff0), EIP_AT);
        opRSM(0);
        check(t, "EIP, SMI after HLT", cpu_state.pc, cleared ? EIP_AT : (EIP_AT - 1));
    }

    smi(0);
    check(t, "slots without HLT", readmemll(slots), 0);
    opRSM(0);
    check(t, "EIP without HLT", cpu_state.pc, EIP_AT);

    smi(0);
    test_ram[slots] = 0xff;
    opRSM(0);
    check(t, "EIP, I/O restart set", cpu_state.pc, EIP_AT - t->io_restart);
}

static void
init_in_smm(const type_t *t)
{
    smi(0);
    softresetx86();
    check(t, "in SMM after INIT", in_smm, t->holds_init);
    if (!t->holds_init)
        return;
    check(t, "EIP after INIT", cpu_state.pc, 0x8000);
    opRSM(0);
    check(t, "in SMM after RSM", in_smm, 0);
    check(t, "EIP after RSM", cpu_state.pc, 0xfff0);

    /* Only once */
    smi(0);
    opRSM(0);
    check(t, "EIP after the next RSM", cpu_state.pc, EIP_AT);

    /* A second SMI goes first, and finds the interrupted program. */
    smi(0);
    softresetx86();
    smi_line = 1;
    enter_smm_check(0);
    opRSM(0);
    check(t, "in SMM, second SMI", in_smm, 1);
    check(t, "saved EIP, second SMI", readmemll(SMBASE + 0xfff0), EIP_AT);
    opRSM(0);
    check(t, "EIP after both", cpu_state.pc, 0xfff0);

    /* Also one that comes as the handler ends. */
    smi(0);
    softresetx86();
    smi_line = 1;
    opRSM(0);
    check(t, "EIP, SMI at RSM", cpu_state.pc, EIP_AT);
    enter_smm_check(0);
    check(t, "in SMM, SMI at RSM", in_smm, 1);
    opRSM(0);
    check(t, "EIP after that SMI", cpu_state.pc, 0xfff0);

    /* INT3 leaves it waiting, a fault or a hardware interrupt lets it in,
       one that waits already too. */
    smi(0);
    x86_int_sw(3);
    softresetx86();
    check(t, "in SMM, INIT after INT3", in_smm, 1);
    opRSM(0);
    check(t, "EIP, INIT after INT3", cpu_state.pc, 0xfff0);
    smi(0);
    x86_int(6);
    check(t, "in SMM after #UD", in_smm, 1);
    softresetx86();
    check(t, "in SMM, INIT after #UD", in_smm, 0);
    check(t, "EIP, INIT after #UD", cpu_state.pc, 0xfff0);
    smi(0);
    softresetx86();
    x86_int(6);
    check(t, "in SMM, #UD after INIT", in_smm, 0);
    check(t, "EIP, #UD after INIT", cpu_state.pc, 0xfff0);

    smi(0);
    x86_int_external = 1;
    x86_int(0x20);
    x86_int_external = 0;
    softresetx86();
    check(t, "in SMM, INIT after an interrupt", in_smm, 0);

    /* Nothing is left of a fault met while the first one is delivered. */
    for (int in_block = 0; in_block < 2; in_block++) {
        smi(0);
        softresetx86();
        msw |= 1;
        delivery_faults = ABRT_GPF;
        inrecomp        = in_block;
        x86_int(6);
        inrecomp = delivery_faults = 0;
        x86_reset_deferred();
        check(t, "in SMM, fault in the delivery", in_smm, 0);
        check(t, "EIP, fault in the delivery", cpu_state.pc, 0xfff0);
        check(t, "abrt, fault in the delivery", cpu_state.abrt, 0);
        cpu_state.abrt = 0;
        msw &= ~1;
    }

    /* Not beyond RSM, also with a second SMI behind it, nor beyond INIT. */
    for (int second = 0; second < 2; second++) {
        smi(0);
        x86_int(6);
        if (second) {
            smi_line = 1;
            enter_smm_check(0);
        }
        opRSM(0);
        if (!second)
            smi(0);
        softresetx86();
        check(t, "in SMM, #UD in the SMM before", in_smm, 1);
        opRSM(0);
        check(t, "EIP, #UD in the SMM before", cpu_state.pc, 0xfff0);
    }

    /* No RSM can end a shutdown. */
    smi(0);
    softresetx86_from(SOFT_RESET_SHUTDOWN);
    check(t, "in SMM after a shutdown", in_smm, 0);
    check(t, "EIP after a shutdown", cpu_state.pc, 0xfff0);

    /* RESET takes a waiting INIT with it. */
    smi(0);
    softresetx86();
    resetx86();
    smi(0);
    opRSM(0);
    check(t, "EIP, INIT before RESET", cpu_state.pc, EIP_AT);
}

/* Port 92h's reset in SMM and in a block. Only some boards put SMBASE back
   with it. */
static void
board_reset(const type_t *t)
{
    for (int i = 0; i < 4; i++) {
        machine = i >> 1;
        smbase  = 0x20000;
        smi(0);
        inrecomp = i & 1;
        port_92_pulse(NULL);
        inrecomp = 0;
        x86_reset_deferred();
        if (t->holds_init) {
            check(t, "SMBASE until RSM", smbase, 0x20000);
            opRSM(0);
        }
        check(t, "in SMM after port 92h", in_smm, 0);
        check(t, "EIP after port 92h", cpu_state.pc, 0xfff0);
        check(t, "SMBASE after port 92h", smbase, machine ? 0x20000 : 0x30000);
        check(t, "port 92h, bit 0", cpu_alt_reset, 1);
    }
    machine = 0;

    /* The next reset, from elsewhere, does not, and clears bit 0. */
    smbase = 0x20000;
    smi(0);
    softresetx86();
    if (t->holds_init)
        opRSM(0);
    check(t, "SMBASE after another INIT", smbase, 0x20000);
    check(t, "port 92h, bit 0, after another INIT", cpu_alt_reset, 0);

    /* Two that wait are one reset, with what belongs to either. */
    if (t->holds_init) {
        smi(0);
        port_92_pulse(NULL);
        softresetx86();
        opRSM(0);
        check(t, "EIP after two INITs", cpu_state.pc, 0xfff0);
        check(t, "SMBASE after two INITs", smbase, 0x30000);
    }
}

int
main(void)
{
    memset(readlookup2, 0xff, sizeof(readlookup2));
    memset(writelookup2, 0xff, sizeof(writelookup2));

    for (size_t i = 0; i < sizeof(types) / sizeof(types[0]); i++) {
        smbase       = SMBASE;
        *types[i].is = 1;
        halt_restart(&types[i]);
        init_in_smm(&types[i]);
        board_reset(&types[i]);
        *types[i].is = 0;
    }

    printf("smm: %d failures\n", failures);
    return failures != 0;
}
