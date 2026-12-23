/*============================================================================

This C header file is derived from the SoftFloat IEEE Floating-Point
Arithmetic Package, Release 3e, by John R. Hauser: softfloat_roundPackToExtF80
(s_roundPackToExtF80.cc).

Copyright 2011, 2012, 2013, 2014, 2015, 2017 The Regents of the University of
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

/* softfloat_roundPackToExtF80 for a result whose exponent is in range
   (1 to 7FFDh), inline in the arithmetic that calls it. It is that
   function's own path for such a result, step for step; a result that may
   underflow or overflow goes to the function. */
#ifndef _S_ROUNDPACKTOEXTF80_FAST_H_
#define _S_ROUNDPACKTOEXTF80_FAST_H_

#include <stdint.h>
#include "internals.h"
#include "softfloat.h"

static inline extFloat80_t
softfloat_roundPackToExtF80_fast(bool sign, int32_t exp, uint64_t sig, uint64_t sigExtra,
                                 uint8_t roundingPrecision, struct softfloat_status_t *status)
{
    extFloat80_t z;
    uint8_t      roundingMode;
    bool         roundNearEven;
    uint64_t     sigExact;

    if ((uint32_t) (exp - 1) >= 0x7FFD)
        return softfloat_roundPackToExtF80(sign, exp, sig, sigExtra, roundingPrecision, status);

    roundingMode  = softfloat_getRoundingMode(status);
    roundNearEven = (roundingMode == softfloat_round_near_even);
    if ((roundingPrecision == 64) || (roundingPrecision == 32)) {
        uint64_t roundIncrement, roundMask, roundBits;
        if (roundingPrecision == 64) {
            roundIncrement = UINT64_C(0x0000000000000400);
            roundMask      = UINT64_C(0x00000000000007FF);
        } else {
            roundIncrement = UINT64_C(0x0000008000000000);
            roundMask      = UINT64_C(0x000000FFFFFFFFFF);
        }
        sig |= (sigExtra != 0);
        if (!roundNearEven && (roundingMode != softfloat_round_near_maxMag))
            roundIncrement = (roundingMode == (sign ? softfloat_round_min : softfloat_round_max)) ? roundMask : 0;
        /* Branchless where the decision follows the data (the inexact
           flag, the tie, C1), which a predictor gets wrong half the time
           on real data; a branch only for the rare carry out */
        roundBits = sig & roundMask;
        sigExact  = sig;
        sig       = (uint64_t) (sig + roundIncrement);
        if (sig < roundIncrement) {
            ++exp;
            sig = UINT64_C(0x8000000000000000);
            sigExact >>= 1;
        }
        roundIncrement = roundMask + 1;
        roundMask |= (uint64_t) (-(int64_t) (roundNearEven & ((roundBits << 1) == roundIncrement))) & roundIncrement;
        sig &= ~roundMask;
        status->softfloat_exceptionFlags |= ((roundBits != 0) * softfloat_flag_inexact) |
                                            (((roundBits != 0) & (sig > sigExact)) * RAISE_SW_C1);
    } else {
        uint64_t doIncrement = sigExtra >> 63;
        uint64_t sigInc;
        if (!roundNearEven && (roundingMode != softfloat_round_near_maxMag))
            doIncrement = (roundingMode == (sign ? softfloat_round_min : softfloat_round_max)) & (sigExtra != 0);
        status->softfloat_exceptionFlags |= (sigExtra != 0) * softfloat_flag_inexact;
        sigInc = sig + doIncrement;
        if (sigInc < sig) {
            /* An all-ones significand rounded up: the next exponent */
            ++exp;
            sig = UINT64_C(0x8000000000000000);
            status->softfloat_exceptionFlags |= RAISE_SW_C1;
        } else {
            /* A tie rounds to even: the bit the increment set comes off */
            sigInc &= ~(uint64_t) (doIncrement & roundNearEven & ((sigExtra << 1) == 0));
            status->softfloat_exceptionFlags |= (sigInc > sig) * RAISE_SW_C1;
            /* A zero significand without an increment: a zero */
            exp &= -(int32_t) !((sigInc == 0) & !doIncrement);
            sig = sigInc;
        }
    }
    z.signExp = packToExtF80UI64(sign, exp);
    z.signif  = sig;
    return z;
}

#endif
