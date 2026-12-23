/*============================================================================

This C source file is part of the SoftFloat IEEE Floating-Point Arithmetic
Package, Release 3e, by John R. Hauser.

Copyright 2011, 2012, 2013, 2014 The Regents of the University of California.
All rights reserved.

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

#include <stdint.h>
#include "internals.h"
#include "primitives.h"
#include "s_roundPackToExtF80_fast.h"
#include "specialize.h"
#include "softfloat.h"

extern extFloat80_t softfloat_addMagsExtF80(uint16_t, uint64_t, uint16_t, uint64_t, bool, struct softfloat_status_t *);
extern extFloat80_t softfloat_subMagsExtF80(uint16_t, uint64_t, uint16_t, uint64_t, bool, struct softfloat_status_t *);

/*----------------------------------------------------------------------------
| Two normal operands (exponent 1 to 7FFEh, integer bit set), which take
| nothing of softfloat_addMagsExtF80's and softfloat_subMagsExtF80's handling
| of the other encodings.
*----------------------------------------------------------------------------*/
static inline bool extF80_isNormalPair(extFloat80_t a, extFloat80_t b)
{
    return ((uint32_t) ((a.signExp & 0x7FFF) - 1) < 0x7FFE) && ((uint32_t) ((b.signExp & 0x7FFF) - 1) < 0x7FFE) &&
           (a.signif & b.signif & UINT64_C(0x8000000000000000));
}

/*----------------------------------------------------------------------------
| a + b, with b's sign flipped when negB, for two normal operands with
| exponents less than 64 apart. Forms both the sum and the difference and
| takes one, to avoid unpredictable branches.
*----------------------------------------------------------------------------*/
static inline extFloat80_t
 addSubNormal(extFloat80_t a, extFloat80_t b, bool negB, struct softfloat_status_t *status)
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
    const bool     signX = bBig ? signB : signA;
    const uint32_t dist  = (uint32_t) (expX - expY);
    uint64_t       yHi, yLo, sum, sumSig, sumExtra, dHi, dLo, dSig, dExtra, sig, extra;
    int32_t        sumExp, dExp, exp;
    bool           carry, hiZero;
    uint8_t        shiftDist;

    if (dist >= 64)
        return sub ? softfloat_subMagsExtF80(a.signExp, a.signif, b.signExp ^ (negB << 15), b.signif, signA, status)
                   : softfloat_addMagsExtF80(a.signExp, a.signif, b.signExp ^ (negB << 15), b.signif, signA, status);
    if (sub & (sigX == sigY) & (expX == expY))
        return packToExtF80((softfloat_getRoundingMode(status) == softfloat_round_min), 0, 0);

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

    sig   = sub ? dSig : sumSig;
    extra = sub ? dExtra : sumExtra;
    exp   = sub ? dExp : sumExp;
    return softfloat_roundPackToExtF80_fast(signX, exp, sig, extra, softfloat_extF80_roundingPrecision(status), status);
}

extFloat80_t extF80_add(extFloat80_t a, extFloat80_t b, struct softfloat_status_t *status)
{
    uint16_t uiA64;
    uint64_t uiA0;
    bool signA;
    uint16_t uiB64;
    uint64_t uiB0;
    bool signB;

    if (extF80_isNormalPair(a, b))
        return addSubNormal(a, b, false, status);

    // handle unsupported extended double-precision floating encodings
    if (extF80_isUnsupported(a) || extF80_isUnsupported(b)) {
        softfloat_raiseFlags(status, softfloat_flag_invalid);
        a.signExp = defaultNaNExtF80UI64;
        a.signif = defaultNaNExtF80UI0;
        return a;
    }

    uiA64 = a.signExp;
    uiA0  = a.signif;
    signA = signExtF80UI64(uiA64);

    uiB64 = b.signExp;
    uiB0  = b.signif;
    signB = signExtF80UI64(uiB64);

    if (signA == signB) {
        return softfloat_addMagsExtF80(uiA64, uiA0, uiB64, uiB0, signA, status);
    } else {
        return softfloat_subMagsExtF80(uiA64, uiA0, uiB64, uiB0, signA, status);
    }
}

extFloat80_t extF80_sub(extFloat80_t a, extFloat80_t b, struct softfloat_status_t *status)
{
    uint16_t uiA64;
    uint64_t uiA0;
    bool signA;
    uint16_t uiB64;
    uint64_t uiB0;
    bool signB;

    if (extF80_isNormalPair(a, b))
        return addSubNormal(a, b, true, status);

    // handle unsupported extended double-precision floating encodings
    if (extF80_isUnsupported(a) || extF80_isUnsupported(b)) {
        softfloat_raiseFlags(status, softfloat_flag_invalid);
        a.signExp = defaultNaNExtF80UI64;
        a.signif = defaultNaNExtF80UI0;
        return a;
    }

    uiA64 = a.signExp;
    uiA0  = a.signif;
    signA = signExtF80UI64(uiA64);

    uiB64 = b.signExp;
    uiB0  = b.signif;
    signB = signExtF80UI64(uiB64);

    if (signA == signB) {
        return softfloat_subMagsExtF80(uiA64, uiA0, uiB64, uiB0, signA, status);
    } else {
        return softfloat_addMagsExtF80(uiA64, uiA0, uiB64, uiB0, signA, status);
    }
}
