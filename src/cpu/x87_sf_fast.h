/*
 * 86Box    A hypervisor and IBM PC system emulator that specializes in
 *          running old operating systems and software designed for IBM
 *          PC systems and compatibles from 1981 through fairly recent
 *          system designs based on the PCI bus.
 *
 *          This file is part of the 86Box distribution.
 *
 *          The softfloat FPU's FADD, FSUB, FSUBR and FMUL of two normal
 *          operands, and its compares, for the recompiler's calls.
 */
#ifndef EMU_X87_SF_FAST_H
#define EMU_X87_SF_FAST_H

#include "softfloat3e/s_extF80_normal.h"

#define SF_FAST_ADD 0
#define SF_FAST_SUB 1 /* a - b */
#define SF_FAST_MUL 2

/* An m32real operand that is a normal number: f32_to_extF80's result for
   it, which raises nothing; false for the rest */
SOFTFLOAT_FORCE_INLINE bool
sf_fast_load_f32(float32 a, extFloat80_t *z)
{
    const uint32_t exp = (a >> 23) & 0xFF;

    if ((uint32_t) (exp - 1) >= 0xFE)
        return false;
    z->signExp = packToExtF80UI64(signF32UI(a), exp + 0x3F80);
    z->signif  = (uint64_t) (fracF32UI(a) | 0x00800000) << 40;
    return true;
}

/* An m64real operand that is a normal number, as f64_to_extF80 makes it */
SOFTFLOAT_FORCE_INLINE bool
sf_fast_load_f64(float64 a, extFloat80_t *z)
{
    const uint32_t exp = (a >> 52) & 0x7FF;

    if ((uint32_t) (exp - 1) >= 0x7FE)
        return false;
    z->signExp = packToExtF80UI64(signF64UI(a), exp + 0x3C00);
    z->signif  = (fracF64UI(a) | UINT64_C(0x0010000000000000)) << 11;
    return true;
}

/* An m16int or m32int operand other than 0, as i32_to_extF80 makes it: a
   normal number, exactly */
SOFTFLOAT_FORCE_INLINE bool
sf_fast_load_i32(int32_t a, extFloat80_t *z)
{
    const bool sign = (a < 0);
    uint32_t   absA = sign ? -(uint32_t) a : (uint32_t) a;
    uint8_t    shiftDist;

    if (!a)
        return false;
    shiftDist  = softfloat_countLeadingZeros32(absA);
    z->signExp = packToExtF80UI64(sign, 0x401E - shiftDist);
    z->signif  = (uint64_t) (absA << shiftDist) << 32;
    return true;
}
SOFTFLOAT_FORCE_INLINE bool
sf_fast_load_i16(uint16_t a, extFloat80_t *z)
{
    return sf_fast_load_i32((int16_t) a, z);
}

/* An operand of a compare: a zero too */
SOFTFLOAT_FORCE_INLINE bool
sf_fast_load_f32_or_zero(float32 a, extFloat80_t *z)
{
    if (a & 0x7FFFFFFF)
        return sf_fast_load_f32(a, z);
    z->signExp = packToExtF80UI64(signF32UI(a), 0);
    z->signif  = 0;
    return true;
}
SOFTFLOAT_FORCE_INLINE bool
sf_fast_load_f64_or_zero(float64 a, extFloat80_t *z)
{
    if (a & UINT64_C(0x7FFFFFFFFFFFFFFF))
        return sf_fast_load_f64(a, z);
    z->signExp = packToExtF80UI64(signF64UI(a), 0);
    z->signif  = 0;
    return true;
}
SOFTFLOAT_FORCE_INLINE bool
sf_fast_load_i32_or_zero(int32_t a, extFloat80_t *z)
{
    if (a)
        return sf_fast_load_i32(a, z);
    z->signExp = 0;
    z->signif  = 0;
    return true;
}

/* The condition codes of a compared with b, each a normal number or a zero;
   -1 for other operands. Without branches on the values, which are hard to
   predict */
SOFTFLOAT_FORCE_INLINE int
sf_fast_compare(extFloat80_t a, extFloat80_t b)
{
    const uint32_t expA  = a.signExp & 0x7FFF;
    const uint32_t expB  = b.signExp & 0x7FFF;
    const int      signA = (a.signExp >> 15) & 1;
    const int      same  = !((a.signExp ^ b.signExp) & 0x8000);
    int            equal;
    int            less;

    if ((((uint32_t) (expA - 1) >= 0x7FFE) || !(a.signif >> 63)) && (expA | a.signif))
        return -1;
    if ((((uint32_t) (expB - 1) >= 0x7FFE) || !(b.signif >> 63)) && (expB | b.signif))
        return -1;
    /* The magnitudes, then the signs: two zeros are equal whatever theirs */
    equal = (expA == expB) & (a.signif == b.signif);
    less  = (expA < expB) | ((expA == expB) & (a.signif < b.signif));
    equal &= same | (expA == 0);
    less = (signA ^ (less & same)) & (equal == 0);
    return (less << 8) | (equal << 14); /* C0, C3 */
}

/* a + b, a - b or a * b under the control word cwd: the result in *result,
   the flags (inexact, C1) as the answer. -1 with nothing changed when it is
   not the common case: other operands, a result out of range, an exact
   cancellation, exponents 64 or more apart, or an unmasked inexact */
SOFTFLOAT_FORCE_INLINE int
sf_fast_arith(int op, extFloat80_t a, extFloat80_t b, uint16_t cwd, extFloat80_t *result)
{
    struct softfloat_extF80_unrounded z;
    /* i387cw_to_sf_status: RC, and PC 00b 24 bits, 10b 53, else 64 */
    const uint8_t roundingMode      = (cwd >> 10) & 3;
    const uint8_t roundingPrecision = !(cwd & 0x300) ? 32 : ((cwd & 0x300) == 0x200) ? 64 : 80;
    int           flags             = 0;

    if (!extF80_isNormalPair(a, b))
        return -1;
    if (op == SF_FAST_MUL)
        softfloat_mulNormalExtF80(a, b, &z);
    else if (!softfloat_addSubNormalExtF80(a, b, op == SF_FAST_SUB, &z))
        return -1;
    if ((uint32_t) (z.exp - 1) >= 0x7FFD)
        return -1;
    *result = softfloat_roundExtF80InRange(z.sign, z.exp, z.sig, z.sigExtra, roundingMode, roundingPrecision, &flags);
    /* PM, the precision mask, clear: FPU_exception's full path */
    if (flags & ~cwd & softfloat_flag_inexact)
        return -1;
    return flags;
}

#endif
