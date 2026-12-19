/*
 * Early Pentium x87 FDIV. The five faulty columns of the radix-4 SRT
 * divider, following Coe and Tang as described in A. Edelman, SIAM Review
 * 39 (1997), section 4, table 4.1 (doi:10.1137/S0036144595293959).
 */
#include <stdbool.h>
#include <stdint.h>
#include "softfloat3e/softfloat.h"
#include "softfloat3e/internals.h"
#include "x87_fdiv.h"

/* Each candidate column ends at D+ = (column + 17) / 16. In units
   of 1/8 the +2 region starts at 4/3 D+ and ends one row short of
   8/3 D+ on faulty parts. The omitted entry and unused rows read zero. */
static int
p5_digit(int p, int limit)
{
    if (p < -2 * limit || p >= 2 * limit - 1)
        return 0;
    if (p < -limit - 1)
        return -2;
    if (p < -(limit + 3) / 4 - 1)
        return -1;
    if (p < (limit + 3) / 4)
        return 0;
    return p < limit ? 1 : 2;
}

/* Return the 34 signed radix-4 digits as an unsigned quotient scaled
   by 2^66. Only replace SoftFloat's result if we hit a missing cell. */
static bool
p5_srt(uint64_t a, uint64_t b, struct uint128 *quotient, bool *sticky)
{
    const int      limit = ((int) (b >> 59) + 1) * 2 / 3;
    struct uint128 sum   = { a, 0 };
    struct uint128 carry = { 0, 0 };
    struct uint128 q     = { 0, 0 };
    bool           hit   = false;

    for (int i = 0; i < 34; i++) {
        /* Two 67-bit 4.63 words. Truncate each to 4.3 BEFORE adding.
           Propagating the carry from bit 59 would hide the defect. */
        const unsigned row = ((sum.v64 << 4) + (sum.v0 >> 60) +
                              (carry.v64 << 4) + (carry.v0 >> 60)) & 127;
        const int      p   = (int) (row ^ 64) - 64;
        const int      digit = p5_digit(p, limit);

        hit |= p == 2 * limit - 1;
        /* Shift in a signed digit, borrowing across the word boundary
           only when subtraction takes the low word below zero. */
        q.v64 = (q.v64 << 2) | (q.v0 >> 62);
        q.v0 <<= 2;
        q.v64 -= (digit < 0 && !q.v0);
        q.v0 += digit;

        /* Carry-save p' = 4(p - digit * b). For subtraction, use
           one's complement and inject the missing 1 into carry. */
        const bool twice = digit == 2 || digit == -2;
        uint64_t   lo    = digit ? b << twice : 0;
        uint64_t   hi    = twice;
        if (digit > 0) {
            lo = ~lo;
            hi = ~hi;
        }
        const uint64_t s = sum.v0 ^ carry.v0 ^ lo;
        const uint64_t c = (sum.v0 & carry.v0) | ((sum.v0 ^ carry.v0) & lo);

        sum.v64   = (((sum.v64 ^ carry.v64 ^ hi) << 2) | (s >> 62)) & 7;
        sum.v0    = s << 2;
        carry.v64 = c >> 61;
        carry.v0  = (c << 3) | (digit > 0 ? 4 : 0);
    }
    if (!hit)
        return false;

    /* Convert from signed digits to a truncated binary quotient. */
    const uint64_t rem_lo = sum.v0 + carry.v0;
    const unsigned rem_hi = (sum.v64 + carry.v64 + (rem_lo < sum.v0)) & 7;
    if (rem_hi & 4) {
        q.v64 -= q.v0 == 0;
        q.v0--;
    }
    *sticky   = rem_hi || rem_lo;
    *quotient = q;
    return true;
}

extFloat80_t
x87_p5_div(extFloat80_t a, extFloat80_t b, struct softfloat_status_t *status)
{
    int32_t exp_a = a.signExp & 0x7fff;
    int32_t exp_b = b.signExp & 0x7fff;

    if (!a.signif || !b.signif || exp_a == 0x7fff || exp_b == 0x7fff ||
        extF80_isUnsupported(a) || extF80_isUnsupported(b))
        return extF80_div(a, b, status);

    uint64_t sig_b = b.signif;
    if (!exp_b) {
        const struct exp32_sig64 norm = softfloat_normSubnormalExtF80Sig(sig_b);
        sig_b = norm.sig;
        exp_b = norm.exp + 1;
    }
    if (!x87_p5_divisor(sig_b >> 53))
        return extF80_div(a, b, status);

    uint64_t sig_a = a.signif;
    if (!exp_a) {
        const struct exp32_sig64 norm = softfloat_normSubnormalExtF80Sig(sig_a);
        sig_a = norm.sig;
        exp_a = norm.exp + 1;
    }

    struct uint128 q;
    bool           sticky;
    if (!p5_srt(sig_a, sig_b, &q, &sticky))
        return extF80_div(a, b, status);

    if (!(a.signExp & 0x7fff) || !(b.signExp & 0x7fff))
        softfloat_raiseFlags(status, softfloat_flag_denormal);

    /* Normalize the faulty result itself, retaining the guard and
       sticky bits for the existing precision, rounding and flags. */
    const bool     below_one = q.v64 < 4;
    const unsigned shift     = below_one ? 2 : 3;
    const uint64_t sig       = (q.v64 << (64 - shift)) | (q.v0 >> shift);
    const uint64_t extra     = (q.v0 << (64 - shift)) | sticky;
    return softfloat_roundPackToExtF80((a.signExp ^ b.signExp) >> 15,
                                       exp_a - exp_b + 0x3fff - below_one,
                                       sig, extra, softfloat_extF80_roundingPrecision(status), status);
}
