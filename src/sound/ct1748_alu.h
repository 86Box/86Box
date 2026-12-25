/* SPDX-License-Identifier: BSD-3-Clause */
#ifndef SOUND_CT1748_ALU_H
#define SOUND_CT1748_ALU_H

#include <stdint.h>

/* Measured 16-bit-visible arithmetic, flag and saturation subset of the
 * CT1748 signal processor, ported from the untimed reference evaluator
 * tools/ct1748_diagnostic_subset.py (class ObservedSubset, methods flags()
 * and alu()). This is a partial-execution core that is not wired into the
 * device yet: it is not a complete ST18932 core and models no accumulator
 * precision beyond 16 bits, no pipeline timing, no X/Y RAM, no FIFO, no
 * multiplier and no interrupts. Unknown code fields simply stop execution.
 *
 * Covered ALU codes: 0, 1, 2, 4, 6, 9, 12, 13, 14, 19, 20, 21, 26, 28, 29.
 *
 * ccr        sampled condition code register. Only bits whose corresponding
 *            ccr_known bit is set may be trusted. As in the reference:
 *            N=8000h, C=2000h, Z=0800h, overflow=0600h, 0100h is the
 *            bit14^bit15 observation. The reference preserves bits selected
 *            by 5380h across flag updates.
* ccr_known  mask of the ccr bits this core can vouch for; unknown bits
 *            may retain arbitrary prior values and must not be trusted.
 * d          last produced 16-bit result. Only updated when a result is
 *            produced (every code except 0 and 9).
 * bsc        shift control. -1 means unknown/uninitialised: codes 1 and 29
 *            then return 0 without touching the state. Any bsc >= 0 is
 *            executed with floor-shift semantics, matching Python's ">>"
 *            for every shift count and avoiding C shift undefined
 *            behaviour; the current diagnostic evaluator masks BSC to 0..31.
 * sat        saturation enable: on signed overflow the result clamps to
 *            7FFFh (positive) or 8000h (negative), as the reference does.
 *
 * ct1748_alu_execute() returns 1 when the code was executed and 0 when the
 * code or the shift control is unknown/unsupported. On 0 the state is left
 * completely unchanged. *has_result is set to 0 on every rejection (and to
 * 1 only when a result is produced); *result is only valid when
 * *has_result == 1. All three pointers must be non-NULL; a NULL pointer
 * makes the call return 0 with *has_result cleared when that pointer is
 * available.
 */
typedef struct {
    uint16_t ccr;
    uint16_t ccr_known;
    uint16_t d;
    int      bsc;
    int      sat;
} ct1748_alu_state_t;

int ct1748_alu_execute(ct1748_alu_state_t *state, unsigned code, uint16_t left, uint16_t right,
                       uint16_t *result, int *has_result);

#endif
