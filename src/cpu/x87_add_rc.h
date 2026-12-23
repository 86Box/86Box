/*
 * 86Box    A hypervisor and IBM PC system emulator that specializes in
 *          running old operating systems and software designed for IBM
 *          PC systems and compatibles from 1981 through fairly recent
 *          system designs based on the PCI bus.
 *
 *          This file is part of the 86Box distribution.
 *
 *          Double addition in an x87 rounding mode, without changing the
 *          host's floating-point environment.
 *
 *          fesetround() around each addition costs two FPCR (or MXCSR)
 *          writes plus a library call per instruction, which made it the
 *          largest single cost of a guest running with a directed rounding
 *          mode (Quake's rasterizer uses chop and round up). Instead the
 *          sum is taken in round to nearest, its exact error recovered
 *          with TwoSum, and the result stepped one ulp where the requested
 *          mode rounds the other way. The result is bit for bit the IEEE
 *          754 sum in that mode, as the host's own directed addition gives.
 */
#ifndef EMU_X87_ADD_RC_H
#define EMU_X87_ADD_RC_H

#include <float.h>
#include <math.h>
#include <stdint.h>
#include <string.h>

/* x87 RC field values: control word bits 10-11 */
#define X87_RC_NEAREST 0
#define X87_RC_DOWN    1
#define X87_RC_UP      2
#define X87_RC_CHOP    3

/* The next double toward +inf or -inf from a finite x. Stepping DBL_MAX
   outward gives infinity and the smallest denormal inward gives zero, as
   the directed roundings do. */
static inline double
x87_next_up(double x)
{
    uint64_t u;

    if (x == 0.0)
        return DBL_TRUE_MIN;
    memcpy(&u, &x, sizeof(u));
    u = (u >> 63) ? (u - 1) : (u + 1);
    memcpy(&x, &u, sizeof(u));
    return x;
}

static inline double
x87_next_down(double x)
{
    uint64_t u;

    if (x == 0.0)
        return -DBL_TRUE_MIN;
    memcpy(&u, &x, sizeof(u));
    u = (u >> 63) ? (u + 1) : (u - 1);
    memcpy(&x, &u, sizeof(u));
    return x;
}

/* a + b rounded as the x87 RC field rc says. The host must be in round to
   nearest, its default, which the emulator never leaves outside a
   conversion. */
static inline double
x87_add_rc(double a, double b, int rc)
{
    double s = a + b;
    double bv;
    double err;

    if (rc == X87_RC_NEAREST)
        return s;

    if (!isfinite(s)) {
        if (isnan(s) || isinf(a) || isinf(b))
            return s;
        /* Overflow of finite operands: the directed modes stop at the
           largest finite value on the side they round away from. */
        if ((rc == X87_RC_CHOP) || ((rc == X87_RC_DOWN) && (s > 0)) || ((rc == X87_RC_UP) && (s < 0)))
            return copysign(DBL_MAX, s);
        return s;
    }

    /* Fast2Sum (Dekker) with the larger magnitude first: s + err == a + b
       exactly, and no intermediate overflows, which TwoSum's s - a can
       when both operands are near DBL_MAX. */
    if (fabs(a) >= fabs(b))
        bv = s - a, err = b - bv;
    else
        bv = s - b, err = a - bv;

    if (err == 0.0) {
        /* An exact zero sum of operands of opposite sign is +0 in every
           mode but round down, where it is -0. Two zeros of the same sign
           keep it, as round to nearest already gave. */
        if ((s == 0.0) && (rc == X87_RC_DOWN) && !(signbit(a) == 0 && signbit(b) == 0))
            return -0.0;
        return s;
    }

    switch (rc) {
        case X87_RC_DOWN:
            if (err < 0.0)
                s = x87_next_down(s);
            break;
        case X87_RC_UP:
            if (err > 0.0)
                s = x87_next_up(s);
            break;
        default: /* chop: toward zero. s is not zero, as the sum is inexact. */
            if ((s > 0.0) && (err < 0.0))
                s = x87_next_down(s);
            else if ((s < 0.0) && (err > 0.0))
                s = x87_next_up(s);
            break;
    }
    return s;
}

#endif /* EMU_X87_ADD_RC_H */
