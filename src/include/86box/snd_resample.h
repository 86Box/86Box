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
#ifndef SOUND_SND_RESAMPLE_H
#define SOUND_SND_RESAMPLE_H

/* The filter spans this many input samples. */
#define SOUND_RESAMPLE_TAPS 64

/* Builds the filter's table once; every user calls it when it starts. */
extern void sound_resample_init(void);

/* The value between two input samples. hist holds the last
   SOUND_RESAMPLE_TAPS input samples, the oldest first; the output point
   lies phase (0 to 1) of the way from sample SOUND_RESAMPLE_TAPS / 2 - 1 to
   sample SOUND_RESAMPLE_TAPS / 2, so it is SOUND_RESAMPLE_TAPS / 2 input
   samples behind the newest one. The filter passes 93 % of the input's
   band (20.5 kHz of a 44.1 kHz stream), which suits a conversion to the
   same or a higher rate. */
extern float sound_resample_at(const float *hist, double phase);

/* The same with a filter of the caller's: taps input samples long (an even
   number), with its cut-off at fc cycles per input sample, for a conversion
   to a lower rate (fc: half the output rate over the input rate). The filter
   is level to 2.5 / taps below fc and has 80 dB less from 2.5 / taps above
   it. fir has room for (SOUND_RESAMPLE_STEPS + 1) * taps coefficients. */
#define SOUND_RESAMPLE_STEPS 32

extern void  sound_resample_design(float *fir, int taps, double fc);
extern float sound_resample_with(const float *fir, int taps, const float *hist, double phase);

#endif /*SOUND_SND_RESAMPLE_H*/
