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
| The add and subtract of two normal operands (exponent 1 to 7FFEh, integer
| bit set), which take nothing of softfloat_addMagsExtF80's and
| softfloat_subMagsExtF80's handling of the other encodings: their own
| steps for such operands, inline, with softfloat_normRoundPackToExtF80's.
*----------------------------------------------------------------------------*/
static inline bool extF80_isNormalPair(extFloat80_t a, extFloat80_t b)
{
    return ((uint32_t) ((a.signExp & 0x7FFF) - 1) < 0x7FFE) && ((uint32_t) ((b.signExp & 0x7FFF) - 1) < 0x7FFE) &&
           (a.signif & b.signif & UINT64_C(0x8000000000000000));
}

static inline extFloat80_t
 addMagsNormal(int32_t expA, uint64_t sigA, int32_t expB, uint64_t sigB, bool signZ, struct softfloat_status_t *status)
{
    int32_t expDiff = expA - expB;
    int32_t expZ;
    uint64_t sigZ, sigZExtra;
    struct uint64_extra sig64Extra;

    if (! expDiff) {
        sigZ = sigA + sigB;
        sigZExtra = 0;
        expZ = expA;
        goto shiftRight1;
    }
    if (expDiff < 0) {
        expZ = expB;
        sig64Extra = softfloat_shiftRightJam64Extra(sigA, 0, -expDiff);
        sigA = sig64Extra.v;
        sigZExtra = sig64Extra.extra;
    } else {
        expZ = expA;
        sig64Extra = softfloat_shiftRightJam64Extra(sigB, 0, expDiff);
        sigB = sig64Extra.v;
        sigZExtra = sig64Extra.extra;
    }
    sigZ = sigA + sigB;
    if (sigZ & UINT64_C(0x8000000000000000)) goto roundAndPack;
 shiftRight1:
    sig64Extra = softfloat_shortShiftRightJam64Extra(sigZ, sigZExtra, 1);
    sigZ = sig64Extra.v | UINT64_C(0x8000000000000000);
    sigZExtra = sig64Extra.extra;
    ++expZ;
 roundAndPack:
    return softfloat_roundPackToExtF80_fast(signZ, expZ, sigZ, sigZExtra, softfloat_extF80_roundingPrecision(status), status);
}

static inline extFloat80_t
 subMagsNormal(int32_t expA, uint64_t sigA, int32_t expB, uint64_t sigB, bool signZ, struct softfloat_status_t *status)
{
    int32_t expDiff = expA - expB;
    int32_t expZ;
    uint64_t sigExtra;
    struct uint128 sig128;
    uint64_t sig;
    int8_t shiftDist;

    if (0 < expDiff) goto expABigger;
    if (expDiff < 0) goto expBBigger;
    expZ = expA;
    sigExtra = 0;
    if (sigB < sigA) goto aBigger;
    if (sigA < sigB) goto bBigger;
    return packToExtF80((softfloat_getRoundingMode(status) == softfloat_round_min), 0, 0);
 expBBigger:
    sig128 = softfloat_shiftRightJam128(sigA, 0, -expDiff);
    sigA = sig128.v64;
    sigExtra = sig128.v0;
    expZ = expB;
 bBigger:
    signZ = ! signZ;
    sig128 = softfloat_sub128(sigB, 0, sigA, sigExtra);
    goto normRoundPack;
 expABigger:
    sig128 = softfloat_shiftRightJam128(sigB, 0, expDiff);
    sigB = sig128.v64;
    sigExtra = sig128.v0;
    expZ = expA;
 aBigger:
    sig128 = softfloat_sub128(sigA, 0, sigB, sigExtra);
 normRoundPack:
    /* softfloat_normRoundPackToExtF80 */
    sig = sig128.v64;
    sigExtra = sig128.v0;
    if (! sig) {
        expZ -= 64;
        sig = sigExtra;
        sigExtra = 0;
    }
    shiftDist = softfloat_countLeadingZeros64(sig);
    expZ -= shiftDist;
    if (shiftDist) {
        sig128 = softfloat_shortShiftLeft128(sig, sigExtra, shiftDist);
        sig = sig128.v64;
        sigExtra = sig128.v0;
    }
    return softfloat_roundPackToExtF80_fast(signZ, expZ, sig, sigExtra, softfloat_extF80_roundingPrecision(status), status);
}

extFloat80_t extF80_add(extFloat80_t a, extFloat80_t b, struct softfloat_status_t *status)
{
    uint16_t uiA64;
    uint64_t uiA0;
    bool signA;
    uint16_t uiB64;
    uint64_t uiB0;
    bool signB;

    if (extF80_isNormalPair(a, b)) {
        const bool signA = signExtF80UI64(a.signExp);
        if (signA == signExtF80UI64(b.signExp))
            return addMagsNormal(expExtF80UI64(a.signExp), a.signif, expExtF80UI64(b.signExp), b.signif, signA, status);
        return subMagsNormal(expExtF80UI64(a.signExp), a.signif, expExtF80UI64(b.signExp), b.signif, signA, status);
    }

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

    if (extF80_isNormalPair(a, b)) {
        const bool signA = signExtF80UI64(a.signExp);
        if (signA == signExtF80UI64(b.signExp))
            return subMagsNormal(expExtF80UI64(a.signExp), a.signif, expExtF80UI64(b.signExp), b.signif, signA, status);
        return addMagsNormal(expExtF80UI64(a.signExp), a.signif, expExtF80UI64(b.signExp), b.signif, signA, status);
    }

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
