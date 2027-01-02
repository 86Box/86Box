// SPDX-License-Identifier: GPL-2.0-or-later
// FYL2X with a result beyond the exponent range. From the 387 on, and on the
// 80187, it follows the rounding and the masks like any arithmetic result
// (Pentium Developer's Manual Vol. 3, 1995, 7.1.12; 80C187 data sheet,
// 270640-004, page 12); the 287's manual lists only the precision exception
// for FYL2X, and FYL2XP1 rounds toward zero whatever the guest asks.
#include <cstdint>
#include <cstdio>
#include "cpu_table.h"
#include "softfloat3e/fpu_trans.h"

// The linked SoftFloat object library also contains model-aware compares.
extern "C" { int fpu_type; }

static unsigned checks, failures;

static void
check(floatx80 result, int flags, uint16_t exp, uint64_t sig, int wanted, const char *what, unsigned vector, unsigned rc)
{
    checks++;
    if ((result.signExp != exp) || (result.signif != sig) || (flags != wanted)) {
        std::fprintf(stderr, "%s, vector %u, RC %u: %04X_%016llX flags %03X, expected %04X_%016llX flags %03X\n",
                     what, vector, rc, result.signExp, (unsigned long long) result.signif, flags,
                     exp, (unsigned long long) sig, wanted);
        failures++;
    }
}

static softfloat_status_t
status(unsigned rc, int masks, int precision)
{
    softfloat_status_t result = {};
    result.extF80_roundingPrecision = precision;
    result.softfloat_roundingMode   = rc;
    result.softfloat_exceptionMasks = masks;
    return result;
}

static const struct {
    uint16_t x_exp;
    uint64_t x_sig;
    uint16_t y_exp;
    uint64_t y_sig;
    int      exp;  // of the exact result, without a limit
    uint64_t sig;  // cut to 64 bits
    int      rest; // what was cut off: 0 nothing, 1 less than half, 2 more
} vectors[] = {
    // Too large
    { 0x4001, UINT64_C(0x8000000000000000), 0x7ffe, UINT64_C(0x8000000000000000), 0x7fff, UINT64_C(0x8000000000000000), 0 },
    { 0x407f, UINT64_C(0x8000000000000000), 0x7ffe, UINT64_C(0xc000000000000000), 0x8005, UINT64_C(0xc000000000000000), 0 },
    { 0x4000, UINT64_C(0xc000000000000000), 0x7ffe, UINT64_C(0xffffffffffffffff), 0x7fff, UINT64_C(0xcae00d1cfdeb43cf), 1 },
    { 0x407f, UINT64_C(0xa609983904ffd47e), 0x7ffd, UINT64_C(0x8f20000000000000), 0x8004, UINT64_C(0x8f8b72c192383b85), 2 },
    { 0x7ffe, UINT64_C(0xdeca08b21155d800), 0x7ffd, UINT64_C(0x86fc5a93325da191), 0x800b, UINT64_C(0x86fbee55e6e72b75), 2 },
    { 0x3ffc, UINT64_C(0xc000000000000000), 0x7ffe, UINT64_C(0xffffffffffffffff), 0x8000, UINT64_C(0x9a8ff971810a5e17), 1 },
    { 0x3ffd, UINT64_C(0x8000000000000000), 0x7ffe, UINT64_C(0xc000000000000000), 0x7fff, UINT64_C(0xc000000000000000), 0 },
    // The largest that fits
    { 0x4000, UINT64_C(0x8000000000000000), 0x7ffe, UINT64_C(0xffffffffffffffff), 0x7ffe, UINT64_C(0xffffffffffffffff), 0 },
    // Too small
    { 0x3fff, UINT64_C(0xc000000000000000), 0x0001, UINT64_C(0x8000000000000000), 0x0000, UINT64_C(0x95c01a39fbd6879f), 2 },
    { 0x3fff, UINT64_C(0x8000000000000001), 0x0010, UINT64_C(0x8000000000000000), -0x2f, UINT64_C(0xb8aa3b295c17f0bb), 1 },
    { 0x3ffe, UINT64_C(0xc000000000000000), 0x0001, UINT64_C(0x8000000000000000),   -1, UINT64_C(0xd47fcb8c0852f0c0), 2 },
    // A denormal y
    { 0x3fff, UINT64_C(0xc000000000000000), 0x0000, UINT64_C(0x4000000000000000),   -1, UINT64_C(0x95c01a39fbd6879f), 2 },
    { 0x407f, UINT64_C(0x8000000000000000), 0x0000, UINT64_C(0x0c00000000000000), 0x0004, UINT64_C(0xc000000000000000), 0 }
};

int
main()
{
    const int overflow = softfloat_flag_overflow | softfloat_flag_inexact;

    for (unsigned v = 0; v < sizeof(vectors) / sizeof(vectors[0]); v++) {
        const auto &t = vectors[v];

        for (unsigned n = 0; n < 32; n++) {
            const unsigned rc        = n & 3;
            const int      sign      = (n & 4) ? 0x8000 : 0;
            const int      precision = (n & 8) ? 64 : 80; // has no part in it
            const bool     away      = rc == (sign ? softfloat_round_min : softfloat_round_max);
            const bool     up        = t.rest && (away || ((rc == softfloat_round_near_even) && (t.rest == 2)));
            const bool     negative  = t.x_exp < 0x3fff; // the logarithm
            const floatx80 x         = packFloatx80(0, t.x_exp, t.x_sig);
            const floatx80 y         = packFloatx80((sign != 0) != negative, t.y_exp, t.y_sig);
            const uint64_t sig       = t.sig + up;
            const int      c1        = up ? RAISE_SW_C1 : 0;
            const bool     large     = t.exp > 0x7ffe;
            const bool     small     = t.exp < 1;
            const int      inexact   = softfloat_flag_inexact | (t.y_exp ? 0 : softfloat_flag_denormal);
            const int      underflow = softfloat_flag_underflow | inexact;

            fpu_type = (n & 16) ? FPU_80187 : FPU_287XL;

            // Neither masked: the exponent is moved by 6000h
            softfloat_status_t s = status(rc, 0x27, precision);
            floatx80           r = fyl2x(x, y, s);
            check(r, s.softfloat_exceptionFlags, sign | (t.exp + (large ? -0x6000 : (small ? 0x6000 : 0))), sig,
                  (large ? overflow : (small ? underflow : inexact)) | c1, "not masked", v, rc);

            s = status(rc, 0x3f, precision);
            r = fyl2x(x, y, s);
            if (large) {
                const bool infinite = away || (rc == softfloat_round_near_even);

                check(r, s.softfloat_exceptionFlags, sign | (infinite ? 0x7fff : 0x7ffe),
                      infinite ? UINT64_C(0x8000000000000000) : UINT64_MAX,
                      overflow | (infinite ? RAISE_SW_C1 : 0), "masked", v, rc);

                fpu_type = (n & 16) ? FPU_8087 : FPU_287;
                s        = status(rc, 0x3f, precision);
                r        = fyl2x(x, y, s);
                check(r, s.softfloat_exceptionFlags, sign | 0x7fff, UINT64_C(0x8000000000000000), overflow, "8087 or 287", v, rc);
            } else if (small) {
                const int      shift  = 1 - t.exp;
                const uint64_t half   = UINT64_C(1) << (shift - 1);
                const uint64_t cut    = t.sig & ((half << 1) - 1);
                const bool     raised = away || ((rc == softfloat_round_near_even) && (cut >= half));

                check(r, s.softfloat_exceptionFlags, sign, (t.sig >> shift) + raised,
                      underflow | (raised ? RAISE_SW_C1 : 0), "masked", v, rc);
            } else
                check(r, s.softfloat_exceptionFlags, sign | t.exp, sig, inexact | c1, "masked", v, rc);
        }
    }

    fpu_type = FPU_287XL;
    // log2(49) * 2^16382 is infinity, though the instruction rounds toward zero
    softfloat_status_t s = status(softfloat_round_to_zero, 0x3f, 80);
    floatx80           r = fyl2xp1(packFloatx80(0, 0x4004, UINT64_C(0xc000000000000000)),
                                   packFloatx80(0, 0x7ffd, UINT64_C(0x8000000000000000)), s);
    check(r, s.softfloat_exceptionFlags & ~RAISE_SW_C1, 0x7fff, UINT64_C(0x8000000000000000), overflow, "FYL2XP1", 0, softfloat_round_to_zero);

    std::printf("x87 FYL2X: %u checks, %u failure(s)\n", checks, failures);
    return failures != 0;
}
