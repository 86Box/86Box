/* Early Pentium FDIV. Compare the flawed quotient, including x87 status,
   with an independent ordinary divide of the effective dividend. See
   Coe et al., "Computational aspects of the Pentium affair", pp. 20-25. */
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <wchar.h>
#include <math.h>
#include <86box/86box.h>
#include "cpu.h"
#include <86box/mem.h>
#include <86box/pic.h>
#include "x86.h"
#include "x86_flags.h"
#include "x86_ops.h"
#include "x86seg_common.h"
#include "x87_sf.h"
#include "x87.h"

int fpu_type = FPU_INTERNAL;
int cpu_has_fdiv_bug;

static extFloat80_t
extended(double x)
{
    union { double d; uint64_t u; } bits = { .d = x };
    struct softfloat_status_t status = { 0 };
    return f64_to_extF80(bits.u, &status);
}

static int
check(extFloat80_t a, extFloat80_t b, extFloat80_t adjusted)
{
    static const int precision[] = { 32, 64, 80 };

    for (cpu_has_fdiv_bug = 0; cpu_has_fdiv_bug <= 1; cpu_has_fdiv_bug++) {
        for (int pc = 0; pc < 3; pc++) {
            for (int rc = 0; rc < 4; rc++) {
                struct softfloat_status_t s = { 0 };
                s.softfloat_exceptionMasks = 0x3f;
                s.extF80_roundingPrecision = precision[pc];
                s.softfloat_roundingMode = rc;
                struct softfloat_status_t ref = s;
                extFloat80_t actual = x87_sf_div(a, b, &s);
                extFloat80_t expected = extF80_div(cpu_has_fdiv_bug ? adjusted : a, b, &ref);
                if (actual.signExp != expected.signExp || actual.signif != expected.signif ||
                    s.softfloat_exceptionFlags != ref.softfloat_exceptionFlags) {
                    fprintf(stderr, "FDIV %04x:%016llx / %04x:%016llx bug=%d PC=%d RC=%d\n",
                            a.signExp, (unsigned long long) a.signif, b.signExp,
                            (unsigned long long) b.signif, cpu_has_fdiv_bug, precision[pc], rc);
                    return 1;
                }
            }
        }
    }
    return 0;
}

int
main(void)
{
    /* Exhaust the leading significand prefixes used by the fast filter. */
    for (unsigned i = 0; i < 1024; i++) {
        const int expected = i == 127 || i == 319 || i == 511 || i == 703 || i == 895;
        if (x87_p5_divisor(i) != expected) {
            fprintf(stderr, "FDIV prefix %03x\n", i);
            return 1;
        }
    }

    /* A wrap at cycle k loses 16 / 4^k of the dividend's binade.
       Column 1 takes a second cycle to recover and loses 3/4 as much. */
    static const struct {
        double a, b, loss;
    } cases[] = {
        { 4195835, 3145727, 256 },         /* Coe */
        { 1, 824633702441.0, 0x1p-28 },    /* Nicely */
        { 1, 3221224323.0, 0x1p-24 },      /* Kaiser */
        { 1, 12884897291.0, 0x1p-24 },
        { 1, 206158356633.0, 0x1p-24 },
        { 1, 1443107810341.0, 0x1p-46 },
        { 1, 6597069619549.0, 0x1p-28 },
        { 1, 9895574626641.0, 3 * 0x1p-44 },
        { 1, 13194134824767.0, 0x1p-24 },
        { 1, 26388269649885.0, 0x1p-24 },
        { 1, 52776539295213.0, 0x1p-24 },
        { 383, 3145725, 0x1p-34 },
        { 861, 4718589, 3 * 0x1p-15 },
        /* Cycle 10, all five missing cells. */
        { 5505021, 2359295, 48 },
        { 6422525, 2752511, 64 },
        { 7340029, 3145727, 64 },
        { 8257533, 3538943, 64 },
        { 10485757, 7864319, 128 },
        /* Nearby inputs, identical operands, specials. */
        { 4195834, 3145727, 0 },
        { 4195836, 3145727, 0 },
        { 4195835, 3145726, 0 },
        { 3145727, 3145727, 0 },
        { 0, 3145727, 0 },
        { 1, 0, 0 },
        { 0, 0, 0 }
    };
    for (unsigned i = 0; i < sizeof(cases) / sizeof(cases[0]); i++) {
        const double a = cases[i].a, b = cases[i].b, adjusted = a - cases[i].loss;
        if (check(extended(a), extended(b), extended(adjusted)) ||
            check(extended(-a * 8), extended(b / 4), extended(-adjusted * 8)) ||
            check(extended(a), extended(-b), extended(adjusted)))
            return 1;
    }

    /* Both operands subnormal in extended precision. The divisor's
       vulnerable prefix is visible only after normalization. */
    extFloat80_t a = extended(4195835), b = extended(3145727), adjusted = extended(4195579);
    a.signExp = b.signExp = adjusted.signExp = 0;
    a.signif >>= 1;
    adjusted.signif >>= 1;
    b.signif >>= 2;
    return check(a, b, adjusted);
}
