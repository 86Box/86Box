// SPDX-License-Identifier: GPL-2.0-or-later
// Masked underflow when a tiny result is stored. The 8087 flags it even when
// the denormal is exact, later parts only when accuracy is lost.
#include <cstdint>
#include <cstdio>
#include "softfloat3e/softfloat.h"

// The linked SoftFloat object library also contains model-aware compares.
extern "C" { int fpu_type; }

static unsigned failures;

static void
check(bool pass, const char *what)
{
    if (!pass) {
        std::fprintf(stderr, "failed: %s\n", what);
        failures++;
    }
}

static softfloat_status_t
status(bool when_exact)
{
    softfloat_status_t result = {};
    result.extF80_roundingPrecision       = 80;
    result.softfloat_exceptionMasks       = 0x3f;
    result.softfloat_underflow_when_exact = when_exact;
    return result;
}

static extFloat80_t
value(int exponent, uint64_t significand)
{
    extFloat80_t result = {};
    result.signExp = (uint16_t) (0x3fff + exponent);
    result.signif  = significand;
    return result;
}

int
main()
{
    // 15 * 2^-147 is what DR0M87.DGS of the EC 1834 diagnostics stores.
    const extFloat80_t exact32   = value(-144, UINT64_C(0xf000000000000000));
    const extFloat80_t inexact32 = value(-144, UINT64_C(0xf000000000000001));
    const extFloat80_t normal32  = value(-126, UINT64_C(0x8000000000000000));
    const extFloat80_t exact64   = value(-1070, UINT64_C(0xf000000000000000));

    for (int is_8087 = 0; is_8087 < 2; is_8087++) {
        const int          underflow = is_8087 ? softfloat_flag_underflow : 0;
        softfloat_status_t s         = status(is_8087);
        check(extF80_to_f32(exact32, &s) == 60, "exact single value");
        check(s.softfloat_exceptionFlags == underflow, "exact single flags");

        s = status(is_8087);
        check(extF80_to_f32(inexact32, &s) == 60, "inexact single value");
        check(s.softfloat_exceptionFlags == (softfloat_flag_underflow | softfloat_flag_inexact), "inexact single flags");

        s = status(is_8087);
        check(extF80_to_f32(normal32, &s) == 0x00800000, "smallest normal value");
        check(s.softfloat_exceptionFlags == 0, "smallest normal flags");

        s = status(is_8087);
        check(extF80_to_f64(exact64, &s) == 30, "exact double value");
        check(s.softfloat_exceptionFlags == underflow, "exact double flags");
    }

    std::printf("x87 underflow: %u failure(s)\n", failures);
    return failures != 0;
}
