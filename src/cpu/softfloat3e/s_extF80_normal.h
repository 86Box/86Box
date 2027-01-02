/*============================================================================

This C header file is derived from the SoftFloat IEEE Floating-Point
Arithmetic Package, Release 3e, by John R. Hauser: softfloat_addMagsExtF80
(s_addMagsExtF80.cc), softfloat_subMagsExtF80 (s_subMagsExtF80.cc) and
extF80_mul (extF80_mul.cc).

Copyright 2011, 2012, 2013, 2014, 2015 The Regents of the University of
California.  All rights reserved.

Redistribution and use in source and binary forms, with or without
modification, are permitted provided that the following conditions are met:

 1. Redistributions of source code must retain the above copyright notice,
    this list of conditions, and the following disclaimer.

 2. Redistributions in binary form must reproduce the above copyright notice,
    this list of conditions, and the following disclaimer in the documentation
    and/or other materials provided with the distribution.

 3. Neither the name of the University nor the names of its contributors may
    be used to endorse or promote products derived from this software without
    specific prior written permission.

THIS SOFTWARE IS PROVIDED BY THE REGENTS AND CONTRIBUTORS "AS IS", AND ANY
EXPRESS OR IMPLIED WARRANTIES, INCLUDING, BUT NOT LIMITED TO, THE IMPLIED
WARRANTIES OF MERCHANTABILITY AND FITNESS FOR A PARTICULAR PURPOSE, ARE
DISCLAIMED.  IN NO EVENT SHALL THE REGENTS OR CONTRIBUTORS BE LIABLE FOR ANY
DIRECT, INDIRECT, INCIDENTAL, SPECIAL, EXEMPLARY, OR CONSEQUENTIAL DAMAGES
(INCLUDING, BUT NOT LIMITED TO, PROCUREMENT OF SUBSTITUTE GOODS OR SERVICES;
LOSS OF USE, DATA, OR PROFITS; OR BUSINESS INTERRUPTION) HOWEVER CAUSED AND
ON ANY THEORY OF LIABILITY, WHETHER IN CONTRACT, STRICT LIABILITY, OR TORT
(INCLUDING NEGLIGENCE OR OTHERWISE) ARISING IN ANY WAY OUT OF THE USE OF THIS
SOFTWARE, EVEN IF ADVISED OF THE POSSIBILITY OF SUCH DAMAGE.

=============================================================================*/

/* Add, subtract and multiply of two normal 80-bit operands, up to the
   rounding: the steps of extF80_add, extF80_sub and extF80_mul for them */
#ifndef _S_EXTF80_NORMAL_H_
#define _S_EXTF80_NORMAL_H_

#include <stdbool.h>
#include <stdint.h>
#include "internals.h"
#include "primitives.h"
#include "s_roundPackToExtF80_fast.h"

/* A result before its rounding, as softfloat_roundPackToExtF80 takes it */
struct softfloat_extF80_unrounded {
    bool     sign;
    int32_t  exp;
    uint64_t sig;
    uint64_t sigExtra;
};

/*----------------------------------------------------------------------------
| Two normal operands (exponent 1 to 7FFEh, integer bit set), which take
| nothing of the add, subtract and multiply functions' handling of the other
| encodings.
*----------------------------------------------------------------------------*/
SOFTFLOAT_FORCE_INLINE bool
extF80_isNormalPair(extFloat80_t a, extFloat80_t b)
{
    return ((uint32_t) ((a.signExp & 0x7FFF) - 1) < 0x7FFE) && ((uint32_t) ((b.signExp & 0x7FFF) - 1) < 0x7FFE) &&
           (a.signif & b.signif & UINT64_C(0x8000000000000000));
}

/*----------------------------------------------------------------------------
| a + b, with b's sign flipped when negB, for two normal operands, up to the
| rounding. Forms both the sum and the difference and takes one, to avoid
| unpredictable branches. False for an exact cancellation or exponents 64 or
| more apart.
*----------------------------------------------------------------------------*/
SOFTFLOAT_FORCE_INLINE bool
softfloat_addSubNormalExtF80(extFloat80_t a, extFloat80_t b, bool negB, struct softfloat_extF80_unrounded *z)
{
    const bool     signA = signExtF80UI64(a.signExp);
    const bool     signB = signExtF80UI64(b.signExp) ^ negB;
    const int32_t  expA  = expExtF80UI64(a.signExp);
    const int32_t  expB  = expExtF80UI64(b.signExp);
    const uint64_t sigA  = a.signif;
    const uint64_t sigB  = b.signif;
    const bool     sub   = signA != signB;
    const bool     bBig  = (expB > expA) | ((expB == expA) & (sigB > sigA));
    const int32_t  expX  = bBig ? expB : expA;
    const int32_t  expY  = bBig ? expA : expB;
    const uint64_t sigX  = bBig ? sigB : sigA;
    const uint64_t sigY  = bBig ? sigA : sigB;
    const uint32_t dist  = (uint32_t) (expX - expY);
    uint64_t       yHi, yLo, sum, sumSig, sumExtra, dHi, dLo, dSig, dExtra;
    int32_t        sumExp, dExp;
    bool           carry, hiZero;
    uint8_t        shiftDist;

    if ((dist >= 64) | (sub & (sigX == sigY) & (expX == expY)))
        return false;

    yHi = sigY >> dist;
    yLo = (sigY << (63 - dist)) << 1;

    /* The sum: shifted right once on a carry, the bit out sticky */
    sum      = sigX + yHi;
    carry    = sum < sigX;
    sumSig   = carry ? ((sum >> 1) | UINT64_C(0x8000000000000000)) : sum;
    sumExtra = carry ? ((sum << 63) | (yLo != 0)) : yLo;
    sumExp   = expX + carry;

    /* The difference, X - Y in 128 bits, normalized */
    dLo       = 0 - yLo;
    dHi       = sigX - yHi - (yLo != 0);
    hiZero    = (dHi == 0);
    dSig      = hiZero ? dLo : dHi;
    dExtra    = hiZero ? 0 : dLo;
    shiftDist = softfloat_countLeadingZeros64(dSig);
    dExp      = expX - (hiZero ? 64 : 0) - shiftDist;
    dSig      = (dSig << shiftDist) | ((dExtra >> (63 - shiftDist)) >> 1);
    dExtra    = dExtra << shiftDist;

    z->sign     = bBig ? signB : signA;
    z->sig      = sub ? dSig : sumSig;
    z->sigExtra = sub ? dExtra : sumExtra;
    z->exp      = sub ? dExp : sumExp;
    return true;
}

/*----------------------------------------------------------------------------
| a * b for two normal operands, up to the rounding: the product and its
| one-bit normalization, without a branch on whether it needs the shift.
*----------------------------------------------------------------------------*/
SOFTFLOAT_FORCE_INLINE void
softfloat_mulNormalExtF80(extFloat80_t a, extFloat80_t b, struct softfloat_extF80_unrounded *z)
{
    const struct uint128 p     = softfloat_mul64To128(a.signif, b.signif);
    const uint64_t       shift = (p.v64 >> 63) ^ 1;

    z->sign     = signExtF80UI64(a.signExp) ^ signExtF80UI64(b.signExp);
    z->exp      = expExtF80UI64(a.signExp) + expExtF80UI64(b.signExp) - 0x3FFE - (int32_t) shift;
    z->sig      = (p.v64 << shift) | ((p.v0 >> 63) & shift);
    z->sigExtra = p.v0 << shift;
}

#endif
