// SPDX-License-Identifier: GPL-2.0-or-later
// ESP behind POP SS when the size of the stack changes. The Pentium Developer's
// Manual, Volume 3 (1995), notes to POP: from a 32-bit to a 16-bit stack, and
// back, a Pentium raises only SP. The Pentium OverDrive for 486 boards does the
// same. For other types no source was found: the test holds what 86Box does.
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <wchar.h>

#include <86box/86box.h>
#include "cpu.h"
#include <86box/plat_unused.h>

typedef int (*OpFn)(uint32_t fetchdat);

cpu_state_t cpu_state;
struct cpu_t *cpu_s;
int         is486 = 1;
int         stack32;

static OpFn     x86_opcodes[1024];
static uint32_t use32;
static uint16_t new_ss;
static int      new_stack32;
static uint32_t next_esp;

int
cpu_is_p5(void)
{
    return (cpu_s->cpu_type == CPU_PENTIUM) || (cpu_s->cpu_type == CPU_PENTIUMMMX);
}

static uint16_t
POP_W(void)
{
    if (stack32)
        ESP += 2;
    else
        SP += 2;
    return new_ss;
}

static uint32_t
POP_L(void)
{
    if (stack32)
        ESP += 4;
    else
        SP += 4;
    return new_ss;
}

static void
op_loadseg(uint16_t seg, x86seg *s)
{
    s->seg = seg;
    if (s == &cpu_state.seg_ss)
        stack32 = new_stack32;
}

// POP SS runs the instruction behind it, which has to see the new ESP.
static int
next_instruction(uint32_t fetchdat)
{
    next_esp = ESP + fetchdat;
    return 0;
}

// The rest of what x86_ops_stack.h asks for, not used here.
#define CLOCK_CYCLES(c) ((void) (c))
#define PREFETCH_RUN(cycles, bytes, modrm, reads, reads_l, writes, writes_l, ea32) \
    ((void) (cycles), (void) (reads), (void) (reads_l), (void) (writes), (void) (writes_l))
#define ILLEGAL_ON(c)
#define SEG_CHECK_WRITE(seg)
#define x86ss(s, error) ((void) (error))
#define PUSH_W(val)              ((void) (val))
#define PUSH_L(val)              ((void) (val))
#define stack_frame_fault(sp, n) ((void) (sp), 0)
#define fetch_ea_16_long(rmdat)
#define fetch_ea_32_long(rmdat)
#define fastreadl(addr)          ((void) (addr), 0)
#define getbytef()               0
#define getwordf()               0
#define getlong()                0
#define readmemw(seg, addr)      ((void) (addr), 0)
#define readmeml(seg, addr)      ((void) (addr), 0)
#define writememw(seg, addr, val)
#define writememl(seg, addr, val)
#define seteaw(val)              ((void) (val))
#define seteal(val)              ((void) (val))
#include "x86_ops_stack.h"

static const struct {
    int         old32;
    int         new32;
    int         size;
    uint32_t    esp;
    uint32_t    pentium;
    uint32_t    others;
    const char *what;
} cases[] = {
    { 1, 0, 4, 0x7ffffffc, 0x7fff0000, 0x80000000, "32 to 16 bits, the manual's example" },
    { 1, 0, 4, 0x0001fffc, 0x00010000, 0x00020000, "32 to 16 bits, SP goes round"        },
    { 1, 0, 2, 0x0001fffe, 0x00010000, 0x00020000, "32 to 16 bits, 66h, SP goes round"   },
    { 1, 0, 4, 0x00010800, 0x00010804, 0x00010804, "32 to 16 bits"                       },
    { 1, 0, 2, 0x00010800, 0x00010802, 0x00010802, "32 to 16 bits, 66h"                  },
    { 1, 1, 4, 0x0001fffc, 0x00020000, 0x00020000, "32 bits, SP goes round"              },
    { 0, 1, 4, 0xabcdfffc, 0xabcd0000, 0xabcd0000, "16 to 32 bits, SP goes round"        },
    { 0, 1, 2, 0xabcdfffe, 0xabcd0000, 0xabcd0000, "16 to 32 bits, 66h, SP goes round"   },
    { 0, 0, 4, 0xabcdfffc, 0xabcd0000, 0xabcd0000, "16 bits, SP goes round"              }
};

int
main(void)
{
    static const struct {
        uint64_t    type;
        int         pentium;
        const char *name;
    } types[] = {
        { CPU_386DX,      0, "386DX"             },
        { CPU_i486DX,     0, "486DX"             },
        { CPU_P24T,       1, "Pentium OverDrive" },
        { CPU_PENTIUM,    1, "Pentium"           },
        { CPU_PENTIUMMMX, 1, "Pentium MMX"       },
        { CPU_Cx6x86,     0, "6x86"              },
        { CPU_K5,         0, "K5"                },
        { CPU_K6,         0, "K6"                },
        { CPU_PENTIUM2,   0, "Pentium II"        }
    };
    static struct cpu_t cpu;
    int                 failures = 0;

    cpu_s = &cpu;
    for (int i = 0; i < 1024; i++)
        x86_opcodes[i] = next_instruction;

    for (unsigned t = 0; t < sizeof(types) / sizeof(types[0]); t++) {
        cpu.cpu_type = types[t].type;
        for (unsigned i = 0; i < sizeof(cases) / sizeof(cases[0]); i++) {
            const uint32_t expected = types[t].pentium ? cases[i].pentium : cases[i].others;

            stack32     = cases[i].old32;
            new_stack32 = cases[i].new32;
            new_ss      = 0x93;
            next_esp    = ~expected;
            ESP         = cases[i].esp;
            if (cases[i].size == 4)
                opPOP_SS_l(0);
            else
                opPOP_SS_w(0);
            if ((next_esp != expected) || (cpu_state.seg_ss.seg != 0x93)) {
                fprintf(stderr, "failed: %s, %s: ESP %08X, expected %08X\n",
                        types[t].name, cases[i].what, next_esp, expected);
                failures++;
            }
        }
    }
    return failures ? 1 : 0;
}
