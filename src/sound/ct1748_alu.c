/* SPDX-License-Identifier: BSD-3-Clause */
/* Measured 16-bit-visible ALU subset of the CT1748 signal processor.
 * Ported from tools/ct1748_diagnostic_subset.py (ObservedSubset.flags and
 * ObservedSubset.alu). Not a complete ST18932 core: no timing, no memory,
 * no FIFO, no multiplier, no interrupts, not yet wired into the device. */
#include <stddef.h>
#include <stdint.h>

#include "ct1748_alu.h"

/* Python's "value >> shift" is a floor division by 2^shift over unbounded
 * integers, so it never overflows and accepts any shift count. This helper
 * reproduces it exactly while avoiding every C pitfall: no signed overflow,
 * no shift of a negative value, no shift count >= the operand width. */
static int64_t
alu_floor_shr(int64_t value, unsigned shift)
{
    uint64_t magnitude;
    uint64_t mask;

    if (value >= 0) {
        if (shift >= 64u)
            return 0;
        return (int64_t)((uint64_t)value >> shift);
    }
    if (shift == 0u)
        return value;
    if (shift >= 64u)
        return -1; /* -2^63 <= value < 0 lies in (-2^shift, 0) for shift >= 64 */
    magnitude = (uint64_t)(-(value + 1)) + 1u; /* |value|, safe even at INT64_MIN */
    mask = ((uint64_t)1 << shift) - 1u;
    if ((magnitude & mask) == 0u)
        return -(int64_t)(magnitude >> shift);
    return -(int64_t)(magnitude >> shift) - 1;
}

/* Reference sign16(): value - 65536 when bit 15 is set. */
static int32_t
alu_sign16(uint16_t value)
{
    return (((value & 0x8000u) != 0u) ? ((int32_t)value - 65536) : (int32_t)value);
}

/* Sampled real-mode flag update; retains MOVF, AOVF and OVFM state. */
static void
alu_flags(ct1748_alu_state_t *state, uint16_t result, uint16_t raw, int overflow, int carry)
{
    state->ccr = (uint16_t)(state->ccr & 0x5380u);
    state->ccr_known = (uint16_t)((state->ccr_known & 0x5380u) | 0xac00u);
    if ((result & 0x8000u) != 0u)
        state->ccr = (uint16_t)(state->ccr | 0x8000u);
    if (result == 0u)
        state->ccr = (uint16_t)(state->ccr | 0x0800u);
    if (carry != 0)
        state->ccr = (uint16_t)(state->ccr | 0x2000u);
    if (overflow != 0) {
        state->ccr = (uint16_t)(state->ccr | 0x0600u);
        state->ccr_known = (uint16_t)(state->ccr_known | 0x0200u);
    }
    if (((((uint32_t)raw >> 14) ^ ((uint32_t)raw >> 15)) & 1u) != 0u) {
        state->ccr = (uint16_t)(state->ccr | 0x0100u);
        state->ccr_known = (uint16_t)(state->ccr_known | 0x0100u);
    }
}

int
ct1748_alu_execute(ct1748_alu_state_t *state, unsigned code, uint16_t left, uint16_t right,
                   uint16_t *result, int *has_result)
{
    int64_t  raw = 0;
    int64_t  scaled = 0;
    int      scaled_valid = 0;
    int      carry = 0;
    int      overflow;
    int      arithmetic;
    uint16_t value;

    if (has_result != NULL)
        *has_result = 0;
    if ((state == NULL) || (result == NULL) || (has_result == NULL))
        return 0;

    switch (code) {
        case 0: /* observed no-op: no result, nothing at all changes */
            return 1;
        case 9: /* real-mode status load straight from the left bus */
            state->ccr = (uint16_t)(left & 0xff80u);
            state->ccr_known = 0xff80u;
            return 1;
        case 1:
        case 29: {
            int64_t  shifted;
            int64_t  right_full;
            uint64_t left_wide;
            uint64_t shifted_wide;

            if (state->bsc < 0)
                return 0; /* unknown shift control: not executed */
            shifted = alu_floor_shr((int64_t)alu_sign16(left) * 65536, (unsigned)state->bsc);
            right_full = (int64_t)alu_sign16(right) * 65536;
            left_wide = (uint64_t)right << 16;
            shifted_wide = (uint64_t)(uint32_t)shifted; /* 32-bit two's complement view */
            if (code == 1u) {
                scaled = right_full + shifted;
                carry = ((left_wide + shifted_wide) > 0xffffffffULL);
            } else {
                scaled = right_full - shifted;
                carry = (left_wide >= shifted_wide);
            }
            scaled_valid = 1;
            raw = alu_floor_shr(scaled, 16);
            break;
        }
        case 21:
            raw = alu_sign16(right);
            break;
        case 20:
            raw = alu_sign16(left);
            break;
        case 28:
            raw = -1;
            break;
        case 19:
            raw = 0;
            break;
        case 2:
            raw = (int64_t)alu_sign16(left) + (int64_t)alu_sign16(right);
            carry = (((uint32_t)left + (uint32_t)right) > 0xffffu);
            break;
        case 4:
            raw = (int64_t)alu_sign16(left) - (int64_t)alu_sign16(right);
            carry = (left >= right);
            break;
        case 6:
            raw = (int64_t)alu_sign16(right) - (int64_t)alu_sign16(left);
            carry = (right >= left);
            break;
        case 12:
            raw = (int64_t)(left ^ right);
            break;
        case 13:
            raw = (int64_t)(left | right);
            break;
        case 14:
            raw = (int64_t)(left & right);
            break;
        case 26:
            scaled = (int64_t)left * 256;
            scaled_valid = 1;
            raw = alu_floor_shr(scaled, 16);
            break;
        default:
            return 0; /* unimplemented ALU code: no state change */
    }

    arithmetic = ((code == 1u) || (code == 2u) || (code == 4u) || (code == 6u) || (code == 29u));
    overflow = arithmetic && ((raw < -32768) || (raw > 32767));
    value = (uint16_t)raw; /* Python: raw & 65535, defined for any int64 */
    if (overflow && (state->sat != 0))
        value = (raw > 32767) ? 0x7fffu : 0x8000u;

    alu_flags(state, value, (uint16_t)raw, overflow, carry);

    if (scaled_valid) {
        /* The measured Z flag sees the full-width intermediate value, not
           the 16-bit value that is visible on the result bus. */
        state->ccr = (uint16_t)((state->ccr & 0xf7ffu) | ((scaled == 0) ? 0x0800u : 0u));
    }
    if (code == 19u) {
        state->ccr = (uint16_t)(state->ccr & 0xaeffu); /* &= ~0x5100 */
        state->ccr_known = (uint16_t)(state->ccr_known | 0x5100u);
    }

    state->d = value;
    *result = value;
    *has_result = 1;
    return 1;
}
