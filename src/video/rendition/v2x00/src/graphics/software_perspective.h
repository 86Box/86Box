/* SPDX-License-Identifier: GPL-2.0-or-later
 * RDV-EVID-120: private reciprocal/perspective pipeline contract.
 */
#ifndef RDV_SOFTWARE_PERSPECTIVE_H
#define RDV_SOFTWARE_PERSPECTIVE_H

#include "rdv2x/software_graphics.h"
#include <limits.h>

/* The product shift from the Q lookup is between 7 and 38. Bias negative
 * products before the arithmetic shift to retain truncation toward zero. */
static inline int64_t rdv_software_perspective_wide_product(uint32_t weighted, uint32_t reciprocal,
                                                           unsigned shift) {
    const int64_t product = (int64_t)(int32_t)weighted * reciprocal;
#if (-1 >> 1) == -1
    const int64_t bias = (int64_t)((UINT64_C(1) << shift) - 1u);
    return (product + ((product >> 63u) & bias)) >> shift;
#else
    return product / (INT64_C(1) << shift);
#endif
}

static inline int64_t rdv_software_perspective_saturate(int64_t value) {
    if ((uint64_t)(value - INT32_MIN) > UINT32_MAX)
        return value < 0 ? INT32_MIN : INT32_MAX;
    return value;
}

static inline uint32_t rdv_software_perspective_product(uint32_t weighted, uint32_t reciprocal,
                                                       unsigned shift) {
    const int64_t value = rdv_software_perspective_wide_product(weighted, reciprocal, shift);
    return (uint32_t)rdv_software_perspective_saturate(value);
}

static inline bool rdv_software_perspective_refines_seed(const rvux_pixel_config *config,
                                                         rdv_seed_origin origin) {
    return origin == RDV_SEED_PATENT_CANDIDATE ||
           (origin == RDV_SEED_HARDWARE_DUMP &&
            config->perspective_reciprocal == RVUX_PERSPECTIVE_REFINED_SEED);
}

/* The seed's bucket estimate can shift a repeated texture by a whole texel
 * before address wrapping. Apply the profile's refinement only in the pixel
 * pipeline. The RISC SEED instruction still reads the original ROM word. */
static inline uint32_t rdv_software_perspective_reciprocal(
    uint32_t q, const uint32_t *table, bool refine_seed, unsigned *shift) {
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
    if (refine_seed && reciprocal >= 0x40000000u && reciprocal < 0x80000000u) {
        /* One fixed-point Newton step, r' = r * (2 - x*r).
         * x*r has 62 fractional bits. Rescale before the second multiply. */
        const uint64_t factor = ((UINT64_C(1) << 63u) -
                                 (uint64_t)normalized * reciprocal) >> 31u;
        reciprocal = (uint32_t)(((uint64_t)reciprocal * factor + (UINT64_C(1) << 30u)) >> 31u);
    }
    return reciprocal;
}

/* Q is unsigned 0I.24F. U/V have 16 fractional bits and can retain the
 * full signed projection until the texture unit applies its address modes. */
bool rdv_software_perspective_project(const rdv_software_graphics *, uint32_t q, uint32_t uq, uint32_t vq,
                                      int64_t *u, int64_t *v);
/* Narrow results for the existing 32-bit span kernels. */
bool rdv_software_perspective_correct(const rdv_software_graphics *, uint32_t q, uint32_t uq, uint32_t vq,
                                      uint32_t *u, uint32_t *v);

#endif
