/* SPDX-License-Identifier: GPL-2.0-or-later
 * RDV-EVID-021: bit-level CPU semantics from SPEC §2.3 pp8-9,
 * §3.3-3.5 p26. V2100 remains E1 family inference.
 * Reciprocal seed table is NOT guessed: absent table produces a hard fault.
 * Floating NaN conversion and violations of documented operand limits are
 * NOT claimed as silicon-accurate (see docs/STAGE1B1.md).
 */
#include "rdv2x/seed_rom.h"
#include "special_internal.h"
#include <limits.h>
#include <stdint.h>

/* Convert finite IEEE754 binary32 * 2^scale, rounded towards negative
 * infinity. A positive overflow saturates at INT_MAX, negative at INT_MIN.
 * No host FPU, rounding mode or undefined signed integer overflow involved. */
static rdv_result f2i_bits(uint32_t bits, uint32_t scale, bool strict, uint32_t *out) {
    unsigned sign = bits >> 31;
    unsigned exp = (bits >> 23) & 0xffu;
    uint32_t frac = bits & 0x7fffffu;
    int e, shift;
    uint64_t whole;
    bool rem;
    if (scale > 30u) {
        if (strict)
            return RDV_ERR_CONFIG; /* Outside defined ISA domain. */
        scale &= 31u;
    }
    if (exp == 255u) {
        if (frac && strict)
            return RDV_ERR_CONFIG; /* NaN undefined by the specification. */
        *out = sign ? (uint32_t)INT32_MIN : (uint32_t)INT32_MAX;
        return RDV_OK;
    }
    if (exp == 0u && !frac) {
        *out = 0;
        return RDV_OK;
    }
    if (exp == 0u) { /* Subnormal x 2^30 still has |value| < 1. */
        *out = sign ? UINT32_MAX : 0u;
        return RDV_OK;
    }
    e = (int)exp - 127 + (int)scale;
    if (e >= 31) {
        *out = sign ? (uint32_t)INT32_MIN : (uint32_t)INT32_MAX;
        return RDV_OK;
    }
    if (e < 0) {
        *out = sign ? UINT32_MAX : 0u;
        return RDV_OK;
    }
    whole = (uint64_t)(frac | 0x800000u);
    shift = e - 23;
    rem = false;
    if (shift >= 0)
        whole <<= (unsigned)shift;
    else {
        unsigned rs = (unsigned)(-shift);
        rem = (whole & ((UINT64_C(1) << rs) - 1u)) != 0u;
        whole >>= rs;
    }
    if (!sign) {
        *out = (whole > (uint64_t)INT32_MAX) ? (uint32_t)INT32_MAX : (uint32_t)whole;
    } else {
        whole += (unsigned)rem;
        *out = whole >= UINT64_C(2147483648) ? (uint32_t)INT32_MIN : (uint32_t)(-(int64_t)whole);
    }
    return RDV_OK;
}
static int64_t fixed_ceil(uint32_t word) {
    int64_t n = (int64_t)(int32_t)word;
    return n >= 0 ? (n + 65535) / 65536 : n / 65536;
}
rdv_result rdv_x1_sort(rdv_risc *r, rdv_latch *s) {
    struct item {
        int32_t value;
        uint8_t index;
        unsigned stable;
    } v[3];
    unsigned i, j;
    struct item tmp;
    /* Compare signed values; S1 wins ties, then S2, then S3. */
    v[0] = (struct item){(int32_t)s->b, s->sort_index[0], 0};
    v[1] = (struct item){(int32_t)s->a, s->sort_index[1], 1};
    v[2] = (struct item){(int32_t)s->c, s->sort_index[2], 2};
    for (i = 1; i < 3; i++) {
        tmp = v[i];
        j = i;
        while (j && v[j - 1].value > tmp.value) {
            v[j] = v[j - 1];
            --j;
        }
        v[j] = tmp;
    }
    s->writes_seg = true;
    /* Register indexes 128..255, upper 3 bits stored in Seg0..2. */
    s->seg_value = (((uint32_t)(v[0].index >> 4) & 7u) << 0) |
                   (((uint32_t)(v[1].index >> 4) & 7u) << 4) |
                   (((uint32_t)(v[2].index >> 4) & 7u) << 8);
    s->writes_clip = true;
    s->clip_count = 4u;
    const bool short_span = r->profile.risc.sort_comparison == RVUX_SORT_RAW_COORDINATES ?
        (int64_t)v[2].value - 1 < v[0].value :
        fixed_ceil((uint32_t)v[2].value) - 1 < fixed_ceil((uint32_t)v[0].value);
    s->clip_bits = short_span ? 15u : 0u;
    return RDV_OK;
}

rdv_result rdv_x1_f2i(rdv_risc *r, rdv_latch *s) {
    const rvux_integer_policy policy = r->profile.risc.float_to_int;
    const bool strict = policy == RVUX_INTEGER_INHERIT ? r->strict_hazards :
                                                        policy == RVUX_INTEGER_STRICT;
    return f2i_bits(s->a, s->b, strict, &s->result);
}

rdv_result rdv_x1_seed(rdv_risc *r, rdv_latch *s) {
    uint32_t index, raw, scale;
    const rdv_result rc = rdv_seed_rom_lookup(r, s->a, &raw, &index, &scale);
    if (rc != RDV_OK)
        return rc;
    const int64_t operand = r->profile.risc.seed_shift == RVUX_SEED_SHIFT_UNSIGNED ?
                                (int64_t)s->b : (int64_t)(int32_t)s->b;
    const int64_t shift = (int64_t)scale - operand;
    s->seed_value = raw;
    s->seed_index = index;
    s->scale_value = scale;
    s->writes_seed = true;
    if (shift >= 0)
        s->result = shift < 32 ? (raw >> (unsigned)shift) : 0u;
    else
        s->result = -shift < 32 ? (raw << (unsigned)-shift) : 0u;
    return RDV_OK;
}
rdv_result rdv_special_alu_execute(rdv_risc *r, rdv_latch *s) {
    uint8_t op = s->ir.opcode;
    switch (op) {
    case 0x0e:
    case 0x1e: /* clip / clip immediate */
        s->writes_clip = true;
        s->clip_count = 1u;
        s->clip_bits = (uint8_t)((int32_t)s->a > (int32_t)s->b);
        return RDV_OK;
    case 0x2e:
    case 0x3e: /* vector compare: EVEN first */
        s->writes_clip = true;
        s->clip_count = 2u;
        s->clip_bits = (uint8_t)(((int32_t)s->a > (int32_t)s->b ? 1u : 0u) |
                                 ((int32_t)s->a_odd > (int32_t)s->b_odd ? 2u : 0u));
        return RDV_OK;
    case 0x0f:
    case 0x1f:
        return rdv_x1_f2i(r, s);
    case 0x52: /* abs S1. INT_MIN wraps in 32-bit ALU. */
        s->result = ((int32_t)s->a) < 0 ? 0u - s->a : s->a;
        return RDV_OK;
    case 0x42:
    case 0x53:
        return rdv_x1_seed(r, s);
    case 0xc0: /* getxy */
        s->result = s->a & 0xffff0000u;
        s->result_odd = s->a << 16;
        return RDV_OK;
    case 0xc1: /* getyx */
        s->result = s->a << 16;
        s->result_odd = s->a & 0xffff0000u;
        return RDV_OK;
    case 0xc2: /* getra */
        s->result = s->a & 0x00ff0000u;
        s->result_odd = (s->a >> 8) & 0x00ff0000u;
        return RDV_OK;
    case 0xc3: /* getgb */
        s->result = (s->a << 8) & 0x00ff0000u;
        s->result_odd = (s->a << 16) & 0x00ff0000u;
        return RDV_OK;
    case 0xc4:
        return rdv_x1_sort(r, s);
    default:
        return RDV_ERR_UNIMPLEMENTED;
    }
}
