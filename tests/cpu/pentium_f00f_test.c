/*
 * 86Box    Pentium erratum 81, mocked guest state only.
 * SPDX-License-Identifier: GPL-2.0-or-later
 */
#include <stdint.h>
#include <stdio.h>

#define CPL_OVERRIDE_ON 1
#define CHECK(condition) do { if (!(condition)) { fprintf(stderr, "line %d: %s\n", __LINE__, #condition); return 1; } } while (0)

static struct { uint32_t pc, oldpc, abrt; } cpu_state;
static struct { uint32_t base, limit; } idt;
static uint32_t cr0, abrt_error, cr2, fault_page;
static int cpu_block_end, cpu_has_f00f_bug, cpl_override, trap, probes, invalid, present;
int cpu_f00f_locked;

static void
x86illegal(void)
{
    invalid++;
}

static void
mmutranslatereal(uint32_t addr, int write)
{
    if (write != 1 || cpl_override != CPL_OVERRIDE_ON)
        invalid++;
    probes++;
    if ((addr >> 12) == fault_page) {
        cpu_state.abrt = 14;
        cr2 = addr;
        abrt_error = 6u | present; /* MMU sets U/S from interrupted CPL */
    }
}

#include "../../src/cpu/pentium_f00f.h"

static void
start(void)
{
    invalid = probes = cpu_state.abrt = cpu_f00f_locked = cpu_block_end = 0;
    cr2 = abrt_error = 0;
    cpu_state.oldpc = 0x100;
    cpu_state.pc = 0x101;
    trap = 1;
    cr0 = 0x80010001u;
    idt.limit = 2047;
    idt.base = 0x8000;
    cpl_override = 0;
    fault_page = 8;
}

int
main(void)
{
    /* Work with decoded fields, never an executable guest instruction. */
    for (int enabled = 0; enabled < 2; enabled++) {
        cpu_has_f00f_bug = enabled;
        for (int op = 0; op < 256; op++)
            for (int mode = 0; mode < 4; mode++)
                for (int group = 0; group < 8; group++) {
                    const uint8_t fields = (mode << 6) | (group << 3);
                    CHECK(!pentium_f00f_applies(0, op, fields));
                    CHECK(pentium_f00f_applies(1, op, fields) ==
                          (enabled && op == 0xc7 && mode == 3 && group == 1));
                }
    }

    /* Both workarounds leave the machine runnable and report a supervisor fault. */
    for (present = 0; present < 2; present++) {
        start();
        CHECK(pentium_f00f(0) == 1 && cpu_block_end && !cpu_f00f_locked);
        CHECK(cpu_state.abrt == 14 && cpu_state.pc == cpu_state.oldpc);
        CHECK(cr2 == idt.base + 6 * 8 && abrt_error == 2u + present);
        CHECK(probes == 1 && !invalid && !cpl_override);
    }

    start();
    idt.base = 0x8000 - 6 * 8 - 4;
    CHECK(pentium_f00f(0) && !cpu_f00f_locked && probes == 2 && !invalid);
    CHECK((cr2 >> 12) == 8 && cpu_state.abrt == 14);

    start();
    idt.limit = 0;
    CHECK(pentium_f00f(0) && invalid == 1 && !cpu_f00f_locked && !probes);

    for (int paging = 0; paging < 2; paging++) {
        start();
        if (!paging) cr0 = 0;
        fault_page = 9;
        CHECK(pentium_f00f(0) && cpu_f00f_locked && cpu_block_end && !trap);
        CHECK(probes == paging && !invalid && !cpu_state.abrt && !cpl_override);
        CHECK(cpu_state.pc == cpu_state.oldpc);
    }
    return 0;
}
