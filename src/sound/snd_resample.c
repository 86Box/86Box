/*
 * 86Box    A hypervisor and IBM PC system emulator that specializes in
 *          running old operating systems and software designed for IBM
 *          PC systems and compatibles from 1981 through fairly recent
 *          system designs based on the PCI bus.
 *
 *          This file is part of the 86Box distribution.
 *
 *          Sample rate conversion with a windowed sinc, for cards that
 *          bring a stream to another rate themselves.
 *
 * Authors: Andreas Zdziarstek (https://github.com/gmcn42)
 *
 *          Copyright 2026 Andreas Zdziarstek.
 */
#include <math.h>
#include <stdint.h>

#include <86box/snd_resample.h>

#ifndef M_PI
#    define M_PI 3.14159265358979323846
#endif

/* A Kaiser-windowed sinc with its cut-off at 20.5 kHz of a 44.1 kHz stream,
   at RESAMPLE_PHASES positions between two input samples; the coefficients
   are interpolated between neighbouring positions. */
#define RESAMPLE_PHASES 256
static float resample_fir[RESAMPLE_PHASES + 1][SOUND_RESAMPLE_TAPS];

static double
bessel_i0(double x)
{
    double s = 1.0;
    double t = 1.0;

    for (int k = 1; k < 50; k++) {
        t *= (x / (2.0 * k)) * (x / (2.0 * k));
        s += t;
        if (t < 1e-12 * s)
            break;
    }
    return s;
}

void
sound_resample_init(void)
{
    const double fc   = 20500.0 / 44100.0; /* cut-off, cycles per input sample */
    const double beta = 8.0;

    if (resample_fir[0][SOUND_RESAMPLE_TAPS / 2 - 1] != 0.0f)
        return;
    for (int p = 0; p <= RESAMPLE_PHASES; p++) {
        /* phase p: the output point lies p / RESAMPLE_PHASES of the way from
           input sample SOUND_RESAMPLE_TAPS / 2 - 1 to the next one */
        double c[SOUND_RESAMPLE_TAPS];
        double sum = 0.0;

        for (int t = 0; t < SOUND_RESAMPLE_TAPS; t++) {
            double d = (double) t - (SOUND_RESAMPLE_TAPS / 2 - 1) - (double) p / RESAMPLE_PHASES;
            double w = d / (SOUND_RESAMPLE_TAPS / 2);
            double s = (d == 0.0) ? 1.0 : sin(2.0 * M_PI * fc * d) / (2.0 * M_PI * fc * d);

            c[t] = (fabs(w) < 1.0) ? s * bessel_i0(beta * sqrt(1.0 - w * w)) / bessel_i0(beta) : 0.0;
            sum += c[t];
        }
        for (int t = 0; t < SOUND_RESAMPLE_TAPS; t++)
            resample_fir[p][t] = (float) (c[t] / sum);
    }
}

void
sound_resample_design(float *fir, const int taps, const double fc)
{
    const double beta = 8.0;

    for (int p = 0; p <= SOUND_RESAMPLE_STEPS; p++) {
        float *row = &fir[p * taps];
        double sum = 0.0;

        for (int t = 0; t < taps; t++) {
            const double d = (double) t - (double) (taps / 2 - 1) - ((double) p / SOUND_RESAMPLE_STEPS);
            const double w = d / (double) (taps / 2);
            const double s = (d == 0.0) ? 1.0 : sin(2.0 * M_PI * fc * d) / (2.0 * M_PI * fc * d);

            row[t] = (fabs(w) < 1.0) ? (float) (s * bessel_i0(beta * sqrt(1.0 - w * w))) : 0.0f;
            sum += (double) row[t];
        }
        for (int t = 0; t < taps; t++)
            row[t] = (float) ((double) row[t] / sum);
    }
}

float
sound_resample_with(const float *fir, const int taps, const float *hist, const double phase)
{
    const double pf = phase * SOUND_RESAMPLE_STEPS;
    const int    p  = (pf < SOUND_RESAMPLE_STEPS - 1) ? (int) pf : SOUND_RESAMPLE_STEPS - 1;
    const float  m  = (float) (pf - p);
    const float *c0 = &fir[p * taps];
    const float *c1 = c0 + taps;
    float        v0 = 0.0f;
    float        v1 = 0.0f;

    for (int t = 0; t < taps; t++) {
        v0 += hist[t] * c0[t];
        v1 += hist[t] * c1[t];
    }

    return v0 + (v1 - v0) * m;
}

float
sound_resample_at(const float *hist, double phase)
{
    /* in double: a phase just below 1 rounds to 1.0 as a float */
    const double pf = phase * RESAMPLE_PHASES;
    const int    p  = (pf < RESAMPLE_PHASES - 1) ? (int) pf : RESAMPLE_PHASES - 1;
    const float  m  = (float) (pf - p);
    const float *c0 = resample_fir[p];
    const float *c1 = resample_fir[p + 1];
    float        v0 = 0.0f;
    float        v1 = 0.0f;

    for (int t = 0; t < SOUND_RESAMPLE_TAPS; t++) {
        v0 += hist[t] * c0[t];
        v1 += hist[t] * c1[t];
    }

    return v0 + (v1 - v0) * m;
}
