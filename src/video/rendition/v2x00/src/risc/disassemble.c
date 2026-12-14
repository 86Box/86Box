/* SPDX-License-Identifier: GPL-2.0-or-later
 * RDV-EVID-001: disassembly is descriptive only; unknowns visible.
 */
#include "rdv2x/isa.h"
#include <stdio.h>
size_t rdv_disassemble(uint32_t word, char *dst, size_t len) {
    rdv_instruction i;
    int n;
    if (!dst || !len)
        return 0;
    (void)rdv_decode(word, &i);
    if (i.desc->cls == RDV_IC_UNDEFINED)
        n = snprintf(dst, len, ".word 0x%08X ; UNDEFINED", (unsigned)word);
    else if (!i.desc->implemented)
        n = snprintf(dst, len, "%s ; DECODED-ONLY (not executed)", i.desc->name);
    else if (i.desc->cls == RDV_IC_STEP || i.desc->cls == RDV_IC_DRAW ||
             i.desc->cls == RDV_IC_FILL || i.desc->cls == RDV_IC_TRIANGLE)
        n = snprintf(dst, len, "%s r%u, r%u, r%u ; ENGINE-REQUIRED", i.desc->name, i.d, i.s2, i.s1);
    /* RDV-EVID-092: immediate SPR register indexes are literal low bytes. */
    else if (i.opcode == 0x4eu)
        n = snprintf(dst, len, "sprii %u, #0x%04X", i.s1, i.imm16);
    else if (i.opcode == 0x4fu)
        n = snprintf(dst, len, "spri %u, r%u", i.s1, i.s2);
    else if (i.opcode == 0x5fu)
        n = snprintf(dst, len, "spr (r%u), r%u", i.s1, i.s2);
    else if (i.desc->format == RDV_FMT_IMM16)
        n = snprintf(dst, len, "%s r%u, #0x%04X", i.desc->name, i.d, i.imm16);
    else if (i.desc->format == RDV_FMT_BRANCH16)
        n = snprintf(dst, len, "%s r%u, %+d", i.desc->name, i.s1,
                     rdv_sign_extend16((uint16_t)(word >> 8)));
    else if (i.desc->format == RDV_FMT_JUMP24)
        n = snprintf(dst, len, "%s 0x%06X", i.desc->name, (unsigned)i.imm24);
    else if (i.desc->format == RDV_FMT_LOAD)
        n = snprintf(dst, len, "%s r%u, %u(r%u)", i.desc->name, i.d, i.s2, i.s1);
    else if (i.desc->format == RDV_FMT_STORE)
        n = snprintf(dst, len, "%s %u(r%u), r%u", i.desc->name, i.d, i.s1, i.s2);
    else
        n = snprintf(dst, len, "%s r%u, r%u, r%u", i.desc->name, i.d, i.s2, i.s1);
    return n < 0 ? 0 : (size_t)n;
}
