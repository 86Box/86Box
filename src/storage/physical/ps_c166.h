/* SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef PS_C166_H
#define PS_C166_H
#include <stdint.h>

/* Byte addresses. Bus data is little endian, bytes is 1 or 2. Peripheral
 * SFRs are memory mapped by the board. No pointers live in the snapshot. */
typedef struct ps_c166_bus {
    void *user;
    uint16_t (*read)(void *user,uint32_t addr,unsigned bytes,int fetch);
    void (*write)(void *user,uint32_t addr,unsigned bytes,uint16_t value);
    /* Optional direct instruction fetch from read-only [0,flash_limit)
     * and [mirror,mirror+flash_limit). Both mappings are byte arrays. */
    const uint8_t *flash;
    uint32_t flash_limit,mirror;
} ps_c166_bus;
enum { PS_C166_BAD_OPCODE=1, PS_C166_ALIGNMENT, PS_C166_RESET };
typedef struct ps_c166 {
    uint64_t cycles, instructions;
    uint16_t ip, csp, psw, syscon, dpp[4], cp, sp, stkov, stkun;
    uint16_t mdl, mdh, mdc, ext, opcode;
    uint8_t fault, halted, range, prefix, initialized, watchdog_off;
    uint16_t ram[1024];
} ps_c166;

void ps_c166_reset(ps_c166 *cpu);
/* Returns CPU clocks charged to this instruction, or zero when stopped.
 * A fault retains the offending PC and first instruction word (opcode).
 * IDLE waits for a board interrupt. The board advances time while halted. */
unsigned ps_c166_step(ps_c166 *cpu,const ps_c166_bus *bus);
/* Supply a vector number, not a byte address. Priority 1..15 must exceed
 * the current PSW level. Returns entry clocks or zero when masked. */
unsigned ps_c166_interrupt(ps_c166 *cpu,const ps_c166_bus *bus,unsigned vector,unsigned priority);
static inline uint32_t ps_c166_pc(const ps_c166 *cpu)
{
    return ((uint32_t)cpu->csp<<16)|cpu->ip;
}
static inline uint16_t ps_c166_reg(const ps_c166 *cpu,unsigned n)
{
    return cpu->ram[(((cpu->cp-0xf600u)>>1)+(n&15))&1023];
}
#endif
