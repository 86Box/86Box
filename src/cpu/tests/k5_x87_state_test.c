/*
 * 86Box    A hypervisor and IBM PC system emulator that specializes in
 *          running old operating systems and software designed for IBM
 *          PC systems and compatibles from 1981 through fairly recent
 *          system designs based on the PCI bus.
 *
 *          This file is part of the 86Box distribution.
 *
 *          The misaligned-access charge inside FNSAVE, FRSTOR, FNSTENV and
 *          FLDENV, per processor.
 *
 *          The memory these four move is charged timing_misaligned per
 *          misaligned access on every processor but the AMD-K5, whose
 *          figures for them are the PR133's measured pairs and already hold
 *          what its own transfers cost: the K5 charges 0 there
 *          (timing_misaligned_x87_state). Each op runs as the recompiler's
 *          hand-over runs it, both FPU cores, in 16-bit real mode on the
 *          94- or 14-byte image at a 16-byte aligned address, the layout of
 *          the k5fp disk's section 7, and the 14-byte one again at an odd
 *          address, where every access is misaligned. Memory is a flat
 *          buffer behind stubs that
 *          charge as mem.c does: a word at an odd address, a dword off a
 *          4-byte boundary, a qword off an 8-byte one. With the K5's values
 *          the ops must charge nothing; with another class's values exactly
 *          timing_misaligned per misaligned access, as before; and the charge
 *          must be timing_misaligned again after every op, a fault part way
 *          through the move included.
 *
 * Authors: skiretic.
 *
 *          Copyright 2026 skiretic.
 */
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <wchar.h>
#include <math.h>
#ifndef INFINITY
#    define INFINITY (__builtin_inff())
#endif
#include <86box/86box.h>
#include "cpu.h"
#include <86box/timer.h>
#include "x86.h"
#include "x86_ops.h"
#include "x86seg_common.h"
#include "x86seg.h"
#include "x87_sf.h"
#include "x87.h"
#include "x86_flags.h"
#include <86box/mem.h>
#include <86box/pic.h>
#include <86box/plat_unused.h>
#include <86box/plat_fallthrough.h>

#define CPU_BLOCK_END() cpu_block_end = 1
#ifndef IS_DYNAREC
#    define IS_DYNAREC
#endif
#include "386_common.h"

/* The hand-over's fetch_ea: the compiled code has stored the address. */
#define fetch_ea_16(rmdat)                        \
    do {                                          \
        cpu_state.pc++;                           \
        easeg = cpu_state.ea_seg->base;           \
    } while (0)
#define fetch_ea_32(rmdat) fetch_ea_16(rmdat)
#define PREFETCH_RUN(instr_cycles, bytes, modrm, reads, read_ls, writes, write_ls, ea32)
#define PREFETCH_PREFIX()
#define PREFETCH_FLUSH()
#define CLOCK_CYCLES(c)
#define CLOCK_CYCLES_FPU(c)
#define CONCURRENCY_CYCLES(c)
#define CLOCK_CYCLES_ALWAYS(c) cycles -= (c)
#define OP_TABLE(name)         k5_x87_state_test_##name

/* The conditions FCMOVcc reads, as x86_ops_jump.h has them. */
#define cond_B   (CF_SET())
#define cond_NB  (!CF_SET())
#define cond_E   (ZF_SET())
#define cond_NE  (!ZF_SET())
#define cond_BE  (CF_SET() || ZF_SET())
#define cond_NBE (!CF_SET() && !ZF_SET())
#include "x87_ops.h"

/* ------------------------------------------------------------------ */
/* What the ops reach outside the headers                              */
/* ------------------------------------------------------------------ */

#define RAM_BASE 0x1000u
#define RAM_SIZE 0x1000u
#define SAVE_AT  0x1080u /* 16-byte aligned, as k5fp's fsave_buf */
#define FAULT_NONE 0xffffffffu

static uint8_t   test_ram[RAM_SIZE];
static uint32_t  fault_at = FAULT_NONE;
static int       nr_misaligned;

int        timing_misaligned;
int        timing_misaligned_x87_state;
int        cpu_block_end;
int        fpu_type = FPU_INTERNAL;
int        fpu_softfloat;
int        cpu_has_fdiv_bug;
int        fpu_irq;
uint32_t   easeg;
cpu_state_t cpu_state;
fpu_state_t fpu_state;
uintptr_t   readlookup2[2097152];
uintptr_t   writelookup2[1048576];

static void
charge(uint32_t addr, uint32_t mask)
{
    if (addr & mask) {
        cycles -= timing_misaligned;
        nr_misaligned++;
    }
}

static uint8_t *
at(uint32_t addr, int n)
{
    if ((addr < RAM_BASE) || ((addr + n) > (RAM_BASE + RAM_SIZE))) {
        fprintf(stderr, "k5-x87-state: access at %08x outside the buffer\n", addr);
        exit(1);
    }
    return &test_ram[addr - RAM_BASE];
}

static int
faults(uint32_t addr, int n)
{
    if ((fault_at >= addr) && (fault_at < (addr + n))) {
        cpu_state.abrt = 0x0e; /* as a page fault: flagged, then returned */
        return 1;
    }
    return 0;
}

uint16_t
readmemwl(uint32_t addr)
{
    uint16_t v;

    charge(addr, 1);
    if (faults(addr, 2))
        return 0xffff;
    memcpy(&v, at(addr, 2), 2);
    return v;
}

uint32_t
readmemll(uint32_t addr)
{
    uint32_t v;

    charge(addr, 3);
    if (faults(addr, 4))
        return 0xffffffff;
    memcpy(&v, at(addr, 4), 4);
    return v;
}

uint64_t
readmemql(uint32_t addr)
{
    uint64_t v;

    charge(addr, 7);
    if (faults(addr, 8))
        return 0xffffffffffffffffULL;
    memcpy(&v, at(addr, 8), 8);
    return v;
}

void
writememwl(uint32_t addr, uint16_t val)
{
    charge(addr, 1);
    if (!faults(addr, 2))
        memcpy(at(addr, 2), &val, 2);
}

void
writememll(uint32_t addr, uint32_t val)
{
    charge(addr, 3);
    if (!faults(addr, 4))
        memcpy(at(addr, 4), &val, 4);
}

void
writememql(uint32_t addr, uint64_t val)
{
    charge(addr, 7);
    if (!faults(addr, 8))
        memcpy(at(addr, 8), &val, 8);
}

/* easeg is never the null selector's base here. */
uint16_t readmemwl_nh(uint32_t addr) { return readmemwl(addr); }
uint32_t readmemll_nh(uint32_t addr) { return readmemll(addr); }
uint64_t readmemql_nh(uint32_t addr) { return readmemql(addr); }
void     writememwl_nh(uint32_t addr, uint16_t val) { writememwl(addr, val); }
void     writememll_nh(uint32_t addr, uint32_t val) { writememll(addr, val); }
void     writememql_nh(uint32_t addr, uint64_t val) { writememql(addr, val); }

/* The rest of what the opcode tables in x87_ops.h reach. None of it runs on
   the paths below except the tag word and control word helpers, whose values
   do not move the charge. */
cpu_events_t cpu_events;
uint32_t    *eal_r;
uint32_t    *eal_w;
double       exp_pow_table[0x800];
int          fpu_ignne;
int          is286 = 1;
int          is486 = 1;
int          isibm486;
uint8_t      x87_sf_written;
uint8_t      znptable8[256];
/* What GCC also emits at -O0: the instruction-fetch helpers in 386_common.h. */
uint32_t     pccache;
uint8_t     *pccache2;
int          opcode_length[256];
int          mem_a20_reset_line;
int          mem_a20_reset_line_fetch;

void     codegen_set_rounding_mode(UNUSED(int mode)) { }
uint16_t FPU_exception_raise(UNUSED(uint32_t fetchdat), UNUSED(uint16_t exceptions), UNUSED(int store)) { return 0; }
int      FPU_handle_NaN32(UNUSED(extFloat80_t a), UNUSED(float32 b), UNUSED(extFloat80_t *r), UNUSED(struct softfloat_status_t *status)) { return 0; }
int      FPU_handle_NaN64(UNUSED(extFloat80_t a), UNUSED(float64 b), UNUSED(extFloat80_t *r), UNUSED(struct softfloat_status_t *status)) { return 0; }
void     fpu_int_set(UNUSED(int level)) { }
void     FPU_stack_overflow(UNUSED(uint32_t fetchdat)) { }
void     FPU_stack_underflow(UNUSED(uint32_t fetchdat), UNUSED(int stnr), UNUSED(int pop_stack)) { }
int      FPU_status_word_flags_fpu_compare(UNUSED(int float_relation)) { return 0; }
int      FPU_tagof(UNUSED(const extFloat80_t reg)) { return 0; }
void     FPU_write_eflags_fpu_compare(UNUSED(int float_relation)) { }
struct softfloat_status_t
i387cw_to_softfloat_status_word(UNUSED(uint16_t control_word))
{
    struct softfloat_status_t s;

    memset(&s, 0, sizeof(s));
    return s;
}
uint8_t *getpccache(UNUSED(uint32_t a)) { return test_ram; }
uint8_t  readmembl_nh(UNUSED(uint32_t addr)) { return 0xff; }
uint64_t mmutranslatereal(uint32_t addr, UNUSED(int rw)) { return addr; }
void     picint_common(UNUSED(uint16_t num), UNUSED(int level), UNUSED(int set), UNUSED(uint8_t *irq_state)) { }
uint32_t readmemll_eam(uint32_t addr) { return readmemll(addr); }
uint16_t readmemwl_eam(uint32_t addr) { return readmemwl(addr); }
void     writemembl(UNUSED(uint32_t addr), UNUSED(uint8_t val)) { }
void     writemembl_nh(UNUSED(uint32_t addr), UNUSED(uint8_t val)) { }
void     writememll_eam(uint32_t addr, uint32_t val) { writememll(addr, val); }
void     writememwl_eam(uint32_t addr, uint16_t val) { writememwl(addr, val); }
void     x86_int(UNUSED(int num)) { cpu_state.abrt = 1; }
void     x86gpf(UNUSED(char *s), UNUSED(uint16_t error)) { cpu_state.abrt = 1; }
void     x86illegal(void) { cpu_state.abrt = 1; }
void     x86np(UNUSED(char *s), UNUSED(uint16_t error)) { cpu_state.abrt = 1; }
void     x86ss(UNUSED(char *s), UNUSED(uint16_t error)) { cpu_state.abrt = 1; }
void     x87_ferr_wait(void) { }
void     x87_ferr_clear(void) { }
void     x87_ferr_raised(UNUSED(int was_es), UNUSED(uint16_t unmasked), UNUSED(uint16_t op)) { }
void     x87_ferr_store_done(void) { }
void     x87_ferr_store_hold(UNUSED(int was_es), UNUSED(uint16_t unmasked)) { }
int      x87_ferr_store_held(void) { return x87_ferr_store_unmasked != 0; }
uint16_t x87_ferr_store_unmasked;
int      x87_ferr_store_was_es;
uint16_t x87_gettag(void) { return 0xffff; }
uint16_t x87_initial_control_word(void) { return 0x037f; }
int      x87_legacy_divide(UNUSED(double *dest), UNUSED(double numerator), UNUSED(double denominator), UNUSED(int empty)) { return 0; }
void     x87_legacy_status_es(UNUSED(int was_es), UNUSED(uint16_t op)) { }
void     x87_settag(UNUSED(uint16_t new_tag)) { }
void     x87_sf_status_es(UNUSED(int was_es), UNUSED(uint16_t op)) { }

/* ------------------------------------------------------------------ */
/* Cases                                                               */
/* ------------------------------------------------------------------ */

typedef struct {
    const char *name;
    OpFn        save;
    OpFn        restore;
    uint32_t    at;         /* where the image lies */
    int         misaligned; /* accesses off their boundary, one pair */
} pair_t;

static const pair_t pairs[] = {
    { "FNSAVE + FRSTOR",      opFSAVE_a16,     opFSTOR_a16,     SAVE_AT,     22 },
    { "FNSTENV + FLDENV",     opFSTENV_a16,    opFLDENV_a16,    SAVE_AT,      0 },
    { "FNSTENV + FLDENV",     opFSTENV_a16,    opFLDENV_a16,    SAVE_AT + 1, 14 },
    { "sf FNSAVE + FRSTOR",   sf_FNSAVE_a16,   sf_FRSTOR_a16,   SAVE_AT,     12 },
    { "sf FNSTENV + FLDENV",  sf_FNSTENV_a16,  sf_FLDENV_a16,   SAVE_AT,      0 },
    { "sf FNSTENV + FLDENV",  sf_FNSTENV_a16,  sf_FLDENV_a16,   SAVE_AT + 1, 14 },
};

static int failures;

static void
reset_cpu(int tm, int tm_state)
{
    memset(&cpu_state, 0, sizeof(cpu_state));
    cpu_state.ea_seg               = &cpu_state.seg_ds;
    cpu_state.seg_ds.base          = 0;
    cpu_state.seg_ds.limit         = 0xffff;
    cpu_state.seg_ds.limit_low     = 0;
    cpu_state.seg_ds.limit_high    = 0xffff;
    cpu_state.seg_ds.access        = 0x93;
    cpu_state.eaaddr               = SAVE_AT;
    cpu_state.npxc                 = 0x037f;
    cpu_state.TOP                  = 0;
    cr0                            = 0x10; /* real mode, ET */
    timing_misaligned              = tm;
    timing_misaligned_x87_state    = tm_state;
}

/* One op with the hand-over's stored address; returns what it charged. */
static int
run(OpFn op, uint32_t addr, int tm, int tm_state, int *restored)
{
    const int before = cycles;

    cpu_state.ea_seg = &cpu_state.seg_ds;
    cpu_state.eaaddr = addr;
    cpu_state.abrt   = 0;
    (void) op(0x37); /* ModR/M mod 0: the address is the stored one */
    *restored = (timing_misaligned == tm) && (timing_misaligned_x87_state == tm_state);
    return before - cycles;
}

static void
check_pair(const pair_t *p, const char *class_name, int tm, int tm_state, int want)
{
    int r1;
    int r2;
    int got;

    reset_cpu(tm, tm_state);
    nr_misaligned = 0;
    got           = run(p->save, p->at, tm, tm_state, &r1);
    got += run(p->restore, p->at, tm, tm_state, &r2);

    printf("%-20s at %04x %-6s timing_misaligned %i, inside %i: %3i misaligned, charged %3i, want %3i%s\n",
           p->name, p->at, class_name, tm, tm_state, nr_misaligned, got, want,
           (r1 && r2) ? "" : ", charge NOT put back");
    if ((got != want) || (nr_misaligned != p->misaligned) || !r1 || !r2) {
        printf("  FAIL\n");
        failures++;
    }
}

/* A fault on the save area part way through the move: the op returns early,
   and the charge must still be the processor's own afterwards. */
static void
check_fault(OpFn op, const char *name, uint32_t offset)
{
    int restored;

    reset_cpu(1, 0);
    fault_at = SAVE_AT + offset;
    (void) run(op, SAVE_AT, 1, 0, &restored);
    fault_at = FAULT_NONE;
    printf("%-22s fault at +%02x: abrt %02x, timing_misaligned %i after%s\n",
           name, offset, cpu_state.abrt, timing_misaligned, restored ? "" : " -- NOT put back");
    if (!restored || !cpu_state.abrt) {
        printf("  FAIL\n");
        failures++;
    }
}

int
main(void)
{
    /* Every access takes the slow function, where the charge is made. */
    for (uint32_t i = 0; i <= ((RAM_BASE + RAM_SIZE) >> 12); i++)
        readlookup2[i] = writelookup2[i] = (uintptr_t) LOOKUP_INV;

    for (size_t i = 0; i < (sizeof(pairs) / sizeof(pairs[0])); i++) {
        const pair_t *p = &pairs[i];

        fpu_softfloat = (p->save == sf_FNSAVE_a16) || (p->save == sf_FNSTENV_a16);
        /* The K5: nothing charged inside the move. */
        check_pair(p, "K5", 1, 0, 0);
        /* Every other class: its own charge per misaligned access, as
           before. 1 (the K5's general figure), 2 (Cyrix), 3 (Pentium). */
        check_pair(p, "other", 1, 1, p->misaligned);
        check_pair(p, "other", 2, 2, 2 * p->misaligned);
        check_pair(p, "other", 3, 3, 3 * p->misaligned);
    }

    /* Register 0's image, then register 4's: the first and a middle access
       of each move. */
    check_fault(opFSAVE_a16, "FNSAVE", 14);
    check_fault(opFSAVE_a16, "FNSAVE", 54);
    check_fault(opFSTOR_a16, "FRSTOR", 54);
    check_fault(opFSTENV_a16, "FNSTENV", 6);
    check_fault(opFLDENV_a16, "FLDENV", 6);
    check_fault(sf_FNSAVE_a16, "sf FNSAVE", 54);
    check_fault(sf_FRSTOR_a16, "sf FRSTOR", 54);
    check_fault(sf_FNSTENV_a16, "sf FNSTENV", 6);
    check_fault(sf_FLDENV_a16, "sf FLDENV", 6);

    if (failures) {
        printf("FAIL: %i case(s)\n", failures);
        return 1;
    }
    printf("PASS\n");
    return 0;
}
