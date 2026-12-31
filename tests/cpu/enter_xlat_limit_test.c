/*
 * 86Box    A hypervisor and IBM PC system emulator that specializes in
 *          running old operating systems and software designed for IBM
 *          PC systems and compatibles from 1981 through fairly recent
 *          system designs based on the PCI bus.
 *
 *          This file is part of the 86Box distribution.
 *
 *          The segment limit in ENTER, for the old frame pointers it copies
 *          and for the room of the variables, and in XLAT. The handlers are
 *          the emulator's own code; the segment is a flat buffer.
 */
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <wchar.h>

#include <86box/86box.h>
#include "cpu.h"
#include <86box/mem.h>
#include <86box/plat_unused.h>
#include "x86.h"
#include "x86_ops.h"
#include "x86seg_common.h"
#include "x86seg.h"

/* The handlers take their operands from fetchdat, and count no clocks */
#define IS_DYNAREC
#include "386_common.h"
#include "x86_flags.h"

#define CLOCK_CYCLES(c)
#define PREFETCH_RUN(a, b, c, d, e, f, g, h)
#define PREFETCH_PREFIX()
#define fetch_ea_16(rmdat)
#define fetch_ea_32(rmdat)
#define fetch_ea_16_long(rmdat)
#define fetch_ea_32_long(rmdat)
#define ILLEGAL_ON(c) (void) (c)

/* As in 386_ops.h, with the limit check; ENTER needs only these */
static void
PUSH_W(uint16_t val)
{
    const uint32_t sp = stack32 ? (ESP - 2) : ((SP - 2) & 0xffff);

    if ((sp < cpu_state.seg_ss.limit_low) || (((uint64_t) sp + 1) > cpu_state.seg_ss.limit_high)) {
        x86ss(NULL, 0);
        return;
    }
    writememw(ss, sp, val);
    if (stack32)
        ESP = sp;
    else
        SP = sp;
}

static void
PUSH_L(uint32_t val)
{
    const uint32_t sp = stack32 ? (ESP - 4) : ((SP - 4) & 0xffff);

    if ((sp < cpu_state.seg_ss.limit_low) || (((uint64_t) sp + 3) > cpu_state.seg_ss.limit_high)) {
        x86ss(NULL, 0);
        return;
    }
    writememl(ss, sp, val);
    if (stack32)
        ESP = sp;
    else
        SP = sp;
}

static uint16_t POP_W(void) { return 0; }
static uint32_t POP_L(void) { return 0; }
static int      stack_frame_fault(UNUSED(uint32_t sp), UNUSED(uint32_t n)) { return 0; }

/* CMOVcc's */
static const int cond_O, cond_NO, cond_B, cond_NB, cond_E, cond_NE, cond_BE, cond_NBE;
static const int cond_S, cond_NS, cond_P, cond_NP, cond_L, cond_NL, cond_LE, cond_NLE;

#include "../../src/cpu/x86_ops_mov.h"
#include "../../src/cpu/x86_ops_stack.h"

static uint8_t test_ram[0x20000];

cpu_state_t cpu_state;
int         stack32;
uintptr_t   readlookup2[2097152];
uintptr_t   writelookup2[1048576];

uint8_t readmembl(uint32_t addr) { return test_ram[addr & 0x1ffff]; }

uint16_t
readmemwl(uint32_t addr)
{
    uint16_t val;

    memcpy(&val, &test_ram[addr & 0x1ffff], 2);
    return val;
}

uint32_t
readmemll(uint32_t addr)
{
    uint32_t val;

    memcpy(&val, &test_ram[addr & 0x1ffff], 4);
    return val;
}

uint8_t  readmembl_nh(uint32_t addr) { return readmembl(addr); }
uint16_t readmemwl_nh(uint32_t addr) { return readmemwl(addr); }
uint32_t readmemll_nh(uint32_t addr) { return readmemll(addr); }
void     writememwl(uint32_t addr, uint16_t val) { memcpy(&test_ram[addr & 0x1ffff], &val, 2); }
void     writememll(uint32_t addr, uint32_t val) { memcpy(&test_ram[addr & 0x1ffff], &val, 4); }
void     writememwl_nh(uint32_t addr, uint16_t val) { writememwl(addr, val); }
void     writememll_nh(uint32_t addr, uint32_t val) { writememll(addr, val); }
void     x86ss(UNUSED(char *s), UNUSED(uint16_t error)) { cpu_state.abrt = ABRT_SS; }
void     x86gpf(UNUSED(char *s), UNUSED(uint16_t error)) { cpu_state.abrt = ABRT_GPF; }
void     x86np(UNUSED(char *s), UNUSED(uint16_t error)) { cpu_state.abrt = ABRT_NP; }

static int failures;

/* fault: 0 for none, or where the #SS is due: 1 the first push, 2 a copy, 3 the variables */
static const struct {
    int      op32;
    int      stack32;
    uint32_t low;
    uint32_t high;
    uint32_t esp;
    uint32_t ebp;
    int      size;
    int      level;
    int      fault;
} enters[] = {
    /* The dword at EBP - 4 is the last of the segment, or runs past it */
    { 1, 1, 0,      0x2fff,     0x2800, 0x3000, 0x10,  3, 0 },
    { 1, 1, 0,      0x2fff,     0x2800, 0x3001, 0x10,  3, 2 },
    { 1, 1, 0,      0x2fff,     0x2800, 0x3104, 0x10,  3, 2 },
    { 1, 1, 0,      0x2fff,     0x2800, 0x3104, 0x10,  1, 0 },
    { 1, 1, 0,      0x2fff,     0x2800, 4,      0x10,  3, 2 },
    { 1, 1, 0,      0x2fff,     0x3004, 0x2f00, 0x10,  3, 1 },
    { 0, 1, 0,      0x2fff,     0x2800, 0x3000, 0x10,  2, 0 },
    { 0, 1, 0,      0x2fff,     0x2800, 0x3001, 0x10,  2, 2 },
    { 0, 0, 0,      0xffff,     0x2800, 0,      0x10,  2, 0 },
    { 0, 0, 0,      0xffff,     0x2800, 1,      0x10,  2, 2 },
    { 1, 0, 0,      0xffff,     0x2800, 1,      0x10,  2, 2 },
    /* An expand-down segment: no room below 2000h */
    { 1, 1, 0x2000, 0xffffffff, 0x2084, 0x2800, 0x80,  0, 0 },
    { 1, 1, 0x2000, 0xffffffff, 0x2083, 0x2800, 0x80,  0, 3 },
    { 1, 1, 0x2000, 0xffffffff, 0x2003, 0x2800, 0x80,  0, 1 },
    { 0, 0, 0x2000, 0xffff,     0x2082, 0x2800, 0x80,  0, 0 },
    { 0, 0, 0x2000, 0xffff,     0x2081, 0x2800, 0x80,  0, 3 },
    { 0, 0, 0x2000, 0xffff,     0x2085, 0x2800, 0x80,  1, 0 },
    /* The variables would pass 0 */
    { 1, 1, 0,      0x2fff,     0x0084, 0x2800, 0x80,  0, 0 },
    { 1, 1, 0,      0x2fff,     0x0083, 0x2800, 0x80,  0, 3 },
    { 0, 0, 0,      0x2fff,     0x0081, 0x2800, 0x80,  0, 3 },
    /* The same after a copy, which has moved EBP */
    { 1, 1, 0,      0x2fff,     0x008c, 0x2800, 0x80,  2, 0 },
    { 1, 1, 0,      0x2fff,     0x008b, 0x2800, 0x80,  2, 3 },
    { 0, 1, 0,      0x2fff,     0x0085, 0x2800, 0x80,  2, 3 },
    { 0, 0, 0,      0x2fff,     0x0085, 0x2800, 0x80,  2, 3 },
    { 0, 0, 0,      0xffff,     0x0040, 0x2800, 0x80,  0, 0 },
    { 1, 1, 0,      0xffffffff, 0x0040, 0x2800, 0x80,  0, 0 },
};

static void
enter(void)
{
    for (size_t i = 0; i < sizeof(enters) / sizeof(enters[0]); i++) {
        const uint32_t esp      = enters[i].esp;
        const uint32_t ebp      = enters[i].ebp;
        const uint32_t fetchdat = enters[i].size | (enters[i].level << 16);
        const uint32_t mask     = enters[i].op32 ? 0xffffffff : 0xffff;
        const uint32_t at       = esp - (enters[i].op32 ? 4 : 2);
        const uint32_t first    = (enters[i].fault == 1) ? 0 : (ebp & mask);
        int            ok;

        memset(test_ram, 0, sizeof(test_ram));
        stack32                     = enters[i].stack32;
        cpu_state.seg_ss.limit_low  = enters[i].low;
        cpu_state.seg_ss.limit_high = enters[i].high;
        cpu_state.abrt              = 0;
        ESP                         = esp;
        EBP                         = ebp;
        if (enters[i].op32)
            opENTER_l(fetchdat);
        else
            opENTER_w(fetchdat);

        ok = (cpu_state.abrt == (enters[i].fault ? ABRT_SS : 0)) && ((readmemll(at) & mask) == first);
        if (enters[i].fault)
            ok = ok && (ESP == esp) && (EBP == ebp);
        else
            ok = ok && (EBP == at);
        if (!ok) {
            printf("ENTER%s %X,%d, %d-bit stack, limits %X to %X, ESP %X EBP %X: abort %d, ESP %X EBP %X\n",
                   enters[i].op32 ? "D" : "", enters[i].size, enters[i].level, stack32 ? 32 : 16, enters[i].low,
                   enters[i].high, esp, ebp, cpu_state.abrt, ESP, EBP);
            failures++;
        }
    }
}

static const struct {
    int      a32;
    int      in_ss;
    uint32_t ebx;
    uint8_t  al;
    uint32_t high;
    int      abort;
} xlats[] = {
    { 1, 0, 0x02fff, 0x00, 0x2fff, 0        },
    { 1, 0, 0x02fff, 0x01, 0x2fff, ABRT_GPF },
    { 1, 0, 0x03000, 0x00, 0x2fff, ABRT_GPF },
    { 1, 1, 0x03000, 0x00, 0x2fff, ABRT_SS  },
    { 1, 0, 0x10000, 0x00, 0xffff, ABRT_GPF },
    { 0, 0, 0x02fff, 0x00, 0x2fff, 0        },
    { 0, 0, 0x02fff, 0x01, 0x2fff, ABRT_GPF },
    { 0, 1, 0x02fff, 0x01, 0x2fff, ABRT_SS  },
    { 0, 0, 0x0ffff, 0x01, 0x2fff, 0        },
};

static void
xlat(void)
{
    memset(test_ram, 0xa5, sizeof(test_ram));
    for (size_t i = 0; i < sizeof(xlats) / sizeof(xlats[0]); i++) {
        const uint8_t want = xlats[i].abort ? xlats[i].al : 0xa5;

        cpu_state.ea_seg             = xlats[i].in_ss ? &cpu_state.seg_ss : &cpu_state.seg_ds;
        cpu_state.ea_seg->limit_low  = 0;
        cpu_state.ea_seg->limit_high = xlats[i].high;
        cpu_state.abrt               = 0;
        EBX                          = xlats[i].ebx;
        EAX                          = xlats[i].al;
        if (xlats[i].a32)
            opXLAT_a32(0);
        else
            opXLAT_a16(0);
        if ((cpu_state.abrt != xlats[i].abort) || (AL != want)) {
            printf("XLAT, %d-bit address, limit %X, EBX %X AL %02X: abort %d, not %d; AL %02X, not %02X\n",
                   xlats[i].a32 ? 32 : 16, xlats[i].high, xlats[i].ebx, xlats[i].al, cpu_state.abrt, xlats[i].abort,
                   AL, want);
            failures++;
        }
    }
}

int
main(void)
{
    memset(readlookup2, 0xff, sizeof(readlookup2));
    memset(writelookup2, 0xff, sizeof(writelookup2));

    enter();
    xlat();

    printf("enter_xlat_limit: %d failures\n", failures);
    return failures != 0;
}
