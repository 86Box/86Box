/* SPDX-License-Identifier: GPL-2.0-or-later
 * RDV-EVID-120: private reciprocal/perspective pipeline contract.
 */
#ifndef RDV_SOFTWARE_PERSPECTIVE_H
#define RDV_SOFTWARE_PERSPECTIVE_H

#include "rdv2x/software_graphics.h"
#include <limits.h>

/* The product shift from the Q lookup is between 7 and 38. Bias negative
 * products before the arithmetic shift to retain truncation toward zero. */
static inline uint32_t rdv_software_perspective_product_policy(uint32_t weighted, uint32_t reciprocal,
                                                              unsigned shift, bool wrap) {
    const int64_t product = (int64_t)(int32_t)weighted * reciprocal;
#if (-1 >> 1) == -1
    const int64_t bias = (int64_t)((UINT64_C(1) << shift) - 1u);
    int64_t result = (product + ((product >> 63u) & bias)) >> shift;
#else
    int64_t result = product / (INT64_C(1) << shift);
#endif
    if (!wrap && (uint64_t)(result - INT32_MIN) > UINT32_MAX)
        result = result < 0 ? INT32_MIN : INT32_MAX;
    return (uint32_t)result;
}

static inline uint32_t rdv_software_perspective_product(uint32_t weighted, uint32_t reciprocal,
                                                       unsigned shift) {
    return rdv_software_perspective_product_policy(weighted, reciprocal, shift, false);
}

/* Read a Q31 reciprocal and return the product shift for 0.24 Q.
 * Refine only the inferred table. Its bucket estimate can move highly
 * repeated textures by a whole texel before wrapping is applied. */
static inline uint32_t rdv_software_perspective_reciprocal(
    uint32_t q, const uint32_t *table, bool refine_candidate, unsigned *shift) {
    if (q == 0u) {
        *shift = 0u;
        return 0u;
    }
#if defined(__GNUC__) || defined(__clang__)
    const unsigned normalization = (unsigned)__builtin_clz(q);
#else
    unsigned normalization = 0u;
    for (uint32_t bits = q; (bits & 0x80000000u) == 0u; bits <<= 1u)
        ++normalization;
#endif
    const uint32_t normalized = q << normalization;
    uint32_t reciprocal = table[normalized >> 19u];
    *shift = 38u - normalization;
    if (refine_candidate && reciprocal >= 0x40000000u && reciprocal < 0x80000000u) {
        /* One fixed-point Newton step, r' = r * (2 - x*r).
         * x*r has 62 fractional bits. Rescale before the second multiply. */
        const uint64_t factor = ((UINT64_C(1) << 63u) -
                                 (uint64_t)normalized * reciprocal) >> 31u;
        reciprocal = (uint32_t)(((uint64_t)reciprocal * factor + (UINT64_C(1) << 30u)) >> 31u);
    }
    return reciprocal;
}

/* Research-compatible perspective correction. q is unsigned 0I.24F; uq and
 * vq are signed 16.16 Q-weighted numerators. Results are signed 16.16 U/V.
 * False means the selected profile cannot safely process these inputs. */
bool rdv_software_perspective_correct(const rdv_software_graphics *, uint32_t q, uint32_t uq, uint32_t vq,
                                      uint32_t *u, uint32_t *v);

#endif
