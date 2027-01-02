/*
 * 86Box    A hypervisor and IBM PC system emulator that specializes in
 *          running old operating systems and software designed for IBM
 *          PC systems and compatibles from 1981 through fairly recent
 *          system designs based on the PCI bus.
 *
 *          This file is part of the 86Box distribution.
 *
 *          The frame pointer ENTER leaves in BP or EBP and on the stack, by
 *          operand size and stack size. The handlers are the emulator's own
 *          code; the stack is a flat buffer.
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
#define fetch_ea_16_long(rmdat)
#define fetch_ea_32_long(rmdat)
#define ILLEGAL_ON(c) (void) (c)

/* As in 386_ops.h, but without the limit check; ENTER needs only these */
static void
PUSH_W(uint16_t val)
{
    const uint32_t sp = stack32 ? (ESP - 2) : ((SP - 2) & 0xffff);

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

    writememl(ss, sp, val);
    if (stack32)
        ESP = sp;
    else
        SP = sp;
}

static uint16_t POP_W(void) { return 0; }
static uint32_t POP_L(void) { return 0; }
static int      stack_frame_fault(UNUSED(uint32_t sp), UNUSED(uint32_t n)) { return 0; }

#include "../../src/cpu/x86_ops_stack.h"

static uint8_t test_ram[0x10000];

cpu_state_t cpu_state;
int         stack32;
uintptr_t   readlookup2[2097152];
uintptr_t   writelookup2[1048576];

uint16_t
readmemwl(uint32_t addr)
{
    uint16_t val;

    memcpy(&val, &test_ram[addr & 0xffff], 2);
    return val;
}

uint32_t
readmemll(uint32_t addr)
{
    uint32_t val;

    memcpy(&val, &test_ram[addr & 0xffff], 4);
    return val;
}

uint16_t readmemwl_nh(uint32_t addr) { return readmemwl(addr); }
uint32_t readmemll_nh(uint32_t addr) { return readmemll(addr); }
void     writememwl(uint32_t addr, uint16_t val) { memcpy(&test_ram[addr & 0xffff], &val, 2); }
void     writememll(uint32_t addr, uint32_t val) { memcpy(&test_ram[addr & 0xffff], &val, 4); }
void     writememwl_nh(uint32_t addr, uint16_t val) { writememwl(addr, val); }
void     writememll_nh(uint32_t addr, uint32_t val) { writememll(addr, val); }
void     x86ss(UNUSED(char *s), UNUSED(uint16_t error)) { cpu_state.abrt = ABRT_SS; }

/* ENTER 8,<level> from ESP = xxxx2800h and EBP = 55552780h */
static const struct {
    int      op32;
    int      stack32;
    int      level;
    uint32_t esp;
    uint32_t want_ebp;
    uint32_t want_esp;
} cases[] = {
    { 0, 0, 0, 0xabcd2800, 0x555527fe, 0xabcd27f6 },
    { 0, 0, 3, 0xabcd2800, 0x555527fe, 0xabcd27f0 },
    { 1, 0, 0, 0xabcd2800, 0xabcd27fc, 0xabcd27f4 },
    { 1, 0, 1, 0xabcd2800, 0xabcd27fc, 0xabcd27f0 },
    { 1, 0, 3, 0xabcd2800, 0xabcd27fc, 0xabcd27e8 },
    { 1, 0, 0, 0x00002800, 0x000027fc, 0x000027f4 },
    { 0, 1, 0, 0x00002800, 0x555527fe, 0x000027f6 },
    { 1, 1, 0, 0x00002800, 0x000027fc, 0x000027f4 },
    { 1, 1, 3, 0x00002800, 0x000027fc, 0x000027e8 },
};

int
main(void)
{
    int failures = 0;

    memset(readlookup2, 0xff, sizeof(readlookup2));
    memset(writelookup2, 0xff, sizeof(writelookup2));
    cpu_state.seg_ss.limit_high = 0xffffffff;

    for (size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); i++) {
        const uint32_t fetchdat = 8 | (cases[i].level << 16);
        uint32_t       pushed;
        uint32_t       want;

        stack32 = cases[i].stack32;
        ESP     = cases[i].esp;
        EBP     = 0x55552780;
        if (cases[i].op32)
            opENTER_l(fetchdat);
        else
            opENTER_w(fetchdat);

        /* The last push: the frame pointer, or the old EBP with level 0 */
        pushed = readmemll(ESP + 8);
        want   = cases[i].level ? cases[i].want_ebp : 0x55552780;
        if (!cases[i].op32) {
            pushed &= 0xffff;
            want &= 0xffff;
        }
        if ((EBP != cases[i].want_ebp) || (ESP != cases[i].want_esp) || (pushed != want)) {
            printf("ENTER%s 8,%d, %d-bit stack, ESP %08X: EBP %08X, not %08X; ESP %08X, not %08X; pushed %08X, not %08X\n",
                   cases[i].op32 ? "D" : "", cases[i].level, stack32 ? 32 : 16, cases[i].esp, EBP, cases[i].want_ebp,
                   ESP, cases[i].want_esp, pushed, want);
            failures++;
        }
    }

    printf("enter: %d failures\n", failures);
    return failures != 0;
}
