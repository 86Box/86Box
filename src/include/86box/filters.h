#ifndef EMU_FILTERS_H
#define EMU_FILTERS_H

#include <math.h>

/* An IIR filter fed with zeros decays into the denormals and, rounding at
   their granularity, can stay there for good instead of reaching zero.
   Every operation on a denormal is slow on x86. Values this small are far
   below one output step. */
#define FILTER_FLOOR 1e-20

static inline double
filter_flush(const double v)
{
    return (fabs(v) < FILTER_FLOOR) ? 0.0 : v;
}

#define NCoef 2

/* fc=150Hz */
static inline float
adgold_highpass_iir(int i, float NewSample)
{
    float ACoef[NCoef + 1] = {
        0.98657437157334349000,
        -1.97314874314668700000,
        0.98657437157334349000
    };

    float BCoef[NCoef + 1] = {
        1.00000000000000000000,
        -1.97223372919758360000,
        0.97261396931534050000
    };

    static float y[4][NCoef + 1]; /* output samples */
    static float x[4][NCoef + 1]; /* input samples */
    int          n;

    /* shift the old samples */
    for (n = NCoef; n > 0; n--) {
        x[i][n] = x[i][n - 1];
        y[i][n] = y[i][n - 1];
    }

    /* Calculate the new output */
    x[i][0] = NewSample;
    y[i][0] = ACoef[0] * x[i][0];
    for (n = 1; n <= NCoef; n++)
        y[i][0] += ACoef[n] * x[i][n] - BCoef[n] * y[i][n];
    y[i][0] = filter_flush(y[i][0]);

    return y[i][0];
}

/* fc=150Hz */
static inline float
adgold_lowpass_iir(int i, float NewSample)
{
    float ACoef[NCoef + 1] = {
        0.00009159473951071446,
        0.00018318947902142891,
        0.00009159473951071446
    };

    float BCoef[NCoef + 1] = {
        1.00000000000000000000,
        -1.97223372919526560000,
        0.97261396931306277000
    };

    static float y[4][NCoef + 1]; /* output samples */
    static float x[4][NCoef + 1]; /* input samples */
    int          n;

    /* shift the old samples */
    for (n = NCoef; n > 0; n--) {
        x[i][n] = x[i][n - 1];
        y[i][n] = y[i][n - 1];
    }

    /* Calculate the new output */
    x[i][0] = NewSample;
    y[i][0] = ACoef[0] * x[i][0];
    for (n = 1; n <= NCoef; n++)
        y[i][0] += ACoef[n] * x[i][n] - BCoef[n] * y[i][n];
    y[i][0] = filter_flush(y[i][0]);

    return y[i][0];
}

/* fc=56Hz */
static inline float
adgold_pseudo_stereo_iir(int i, float NewSample)
{
    float ACoef[NCoef + 1] = {
        0.00001409030866231767,
        0.00002818061732463533,
        0.00001409030866231767
    };

    float BCoef[NCoef + 1] = {
        1.00000000000000000000,
        -1.98733021473466760000,
        0.98738361004063568000
    };

    static float y[2][NCoef + 1]; /* output samples */
    static float x[2][NCoef + 1]; /* input samples */
    int          n;

    /* shift the old samples */
    for (n = NCoef; n > 0; n--) {
        x[i][n] = x[i][n - 1];
        y[i][n] = y[i][n - 1];
    }

    /* Calculate the new output */
    x[i][0] = NewSample;
    y[i][0] = ACoef[0] * x[i][0];
    for (n = 1; n <= NCoef; n++)
        y[i][0] += ACoef[n] * x[i][n] - BCoef[n] * y[i][n];
    y[i][0] = filter_flush(y[i][0]);

    return y[i][0];
}

/* fc=3.2kHz - probably incorrect */
static inline float
dss_iir(float NewSample)
{
    float ACoef[NCoef + 1] = {
        0.03356837051492005100,
        0.06713674102984010200,
        0.03356837051492005100
    };

    float BCoef[NCoef + 1] = {
        1.00000000000000000000,
        -1.41898265221812010000,
        0.55326988968868285000
    };

    static float y[NCoef + 1]; /* output samples */
    static float x[NCoef + 1]; /* input samples */
    int          n;

    /* shift the old samples */
    for (n = NCoef; n > 0; n--) {
        x[n] = x[n - 1];
        y[n] = y[n - 1];
    }

    /* Calculate the new output */
    x[0] = NewSample;
    y[0] = ACoef[0] * x[0];
    for (n = 1; n <= NCoef; n++)
        y[0] += ACoef[n] * x[n] - BCoef[n] * y[n];
    y[0] = filter_flush(y[0]);

    return y[0];
}

#undef NCoef
#define NCoef 1
/*Basic high pass to remove DC bias. fc=10Hz*/
static inline float
dac_iir(int i, float NewSample)
{
    float ACoef[NCoef + 1] = {
        0.99901119820285345000,
        -0.99901119820285345000
    };

    float BCoef[NCoef + 1] = {
        1.00000000000000000000,
        -0.99869185905052738000
    };

    static float y[2][NCoef + 1]; /* output samples */
    static float x[2][NCoef + 1]; /* input samples */
    int          n;

    /* shift the old samples */
    for (n = NCoef; n > 0; n--) {
        x[i][n] = x[i][n - 1];
        y[i][n] = y[i][n - 1];
    }

    /* Calculate the new output */
    x[i][0] = NewSample;
    y[i][0] = ACoef[0] * x[i][0];
    for (n = 1; n <= NCoef; n++)
        y[i][0] += ACoef[n] * x[i][n] - BCoef[n] * y[i][n];
    y[i][0] = filter_flush(y[i][0]);

    return y[i][0];
}


/* The bass/treble and SB filters are 2nd order Butterworth filters, designed for
   the rate their user runs at, which is set per user with filters_set_rate(). */
#define FILTER_USERS 6

enum {
    FILTER_LOW = 0,
    FILTER_LOW_CUT,
    FILTER_HIGH,
    FILTER_HIGH_CUT,
    FILTER_SB,
    FILTER_KINDS
};

typedef struct filter_coefs_t {
    double rate;
    double a[3];
    double b[3];
} filter_coefs_t;

static double         filter_user_rate[FILTER_USERS] = { 48000.0, 48000.0, 48000.0, 48000.0, 48000.0, 48000.0 };
static filter_coefs_t filter_coefs[FILTER_KINDS][FILTER_USERS];

static inline void
filters_set_rate(const int c, const double rate)
{
    if ((c >= 0) && (c < FILTER_USERS) && (rate > 0.0))
        filter_user_rate[c] = rate;
}

static inline const filter_coefs_t *
filter_get_coefs(const int kind, const int c)
{
    static const double fcs[FILTER_KINDS]  = { 350.0, 350.0, 3500.0, 3500.0, 3200.0 };
    static const int    highs[FILTER_KINDS] = { 0, 1, 1, 0, 0 };
    filter_coefs_t *    f                  = &filter_coefs[kind][c];
    const double        fs                 = filter_user_rate[c];

    if (f->rate != fs) {
        double fc = fcs[kind];
        double w;
        double alpha;
        double cosw;
        double a0;

        if (fc > (0.45 * fs))
            fc = 0.45 * fs;

        w     = 2.0 * 3.14159265358979323846 * fc / fs;
        alpha = sin(w) / (2.0 * 0.70710678118654752440);
        cosw    = cos(w);
        a0    = 1.0 + alpha;

        if (highs[kind]) {
            f->a[0] = ((1.0 + cosw) / 2.0) / a0;
            f->a[1] = -(1.0 + cosw) / a0;
        } else {
            f->a[0] = ((1.0 - cosw) / 2.0) / a0;
            f->a[1] = (1.0 - cosw) / a0;
        }
        f->a[2] = f->a[0];
        f->b[0] = 1.0;
        f->b[1] = (-2.0 * cosw) / a0;
        f->b[2] = (1.0 - alpha) / a0;
        f->rate = fs;
    }

    return f;
}

typedef struct tone_shelf_t {
    double rate;
    double fc;
    double db;
    double a[2];
    double b;
    double z;
} tone_shelf_t;

/* Squared gain at frequency f of the analog 1st order shelf (s + g) / (s + 1 / g)
   (treble: mirrored), with g2 the shelf's gain and fc its corner, where the
   gain is half the shelf's dB. */
static inline double
tone_shelf_gain2(const int treble, const double fc, const double g2, const double f)
{
    const double w2 = (f / fc) * (f / fc);

    return treble ? (((w2 * g2) + 1.0) / ((w2 / g2) + 1.0)) : ((w2 + g2) / (w2 + (1.0 / g2)));
}

/* The shelf gain in dB with which tone_shelf_iir()'s shelf with corner fc has
   the gain db at frequency f: for controls whose data sheet gives the gain of
   a setting at one frequency (40 Hz, 15 kHz), short of the end of the shelf. */
static inline double
tone_shelf_db_at(const int treble, const double fc, const double f, const double db)
{
    const double w2 = treble ? ((fc / f) * (fc / f)) : ((f / fc) * (f / fc));
    const double n2 = pow(10.0, db / 10.0);
    const double b  = w2 * (1.0 - n2);

    return 20.0 * log10((sqrt((b * b) + (4.0 * n2)) - b) / 2.0);
}

/* Bass or treble control: a 1st order shelf without ripple, whose cut mirrors
   the boost. The digital filter has the analog shelf's gain at 0 Hz, at the
   corner (or a quarter of the rate, if that is lower) and at half the rate, so
   it follows the analog curve at low sample rates too, where a treble shelf is
   cut off before it levels out. */
static inline double
tone_shelf_iir(const int treble, const int c, const int i, const double fc, const double db,
               const double NewSample)
{
    static tone_shelf_t shelves[2][FILTER_USERS][2];
    tone_shelf_t       *f = &shelves[treble][c][i];
    double              out;

    if ((f->rate != filter_user_rate[c]) || (f->fc != fc) || (f->db != db)) {
        const double rate = filter_user_rate[c];

        if (db == 0.0) {
            f->a[0] = 1.0;
            f->a[1] = 0.0;
            f->b    = 0.0;
        } else {
            const double fm = fmin(fc, 0.25 * rate);
            const double g2 = pow(10.0, db / 20.0);
            const double m0 = tone_shelf_gain2(treble, fc, g2, 0.0);
            const double mm = tone_shelf_gain2(treble, fc, g2, fm);
            const double m1 = tone_shelf_gain2(treble, fc, g2, 0.5 * rate);
            /* (g1 * s + g0 * p) / (s + p) through the bilinear transform has
               the gains g0 at 0 Hz and g1 at half the rate; p sets the third. */
            const double p = tan(3.14159265358979323846 * fm / rate) * sqrt((m1 - mm) / (mm - m0));

            f->a[0] = (sqrt(m1) + (sqrt(m0) * p)) / (1.0 + p);
            f->a[1] = ((sqrt(m0) * p) - sqrt(m1)) / (1.0 + p);
            f->b    = (p - 1.0) / (1.0 + p);
        }
        f->rate = rate;
        f->fc   = fc;
        f->db   = db;
    }

    out  = (f->a[0] * NewSample) + f->z;
    f->z = filter_flush((f->a[1] * NewSample) - (f->b * out));

    return out;
}

#undef NCoef
#define NCoef 2

/* fc=350Hz */
static inline double
low_iir(int c, int i, double NewSample)
{
    const filter_coefs_t *coefs = filter_get_coefs(FILTER_LOW, c);
    const double *       ACoef  = coefs->a;
    const double *       BCoef  = coefs->b;

    static double y[6][2][NCoef + 1]; /* output samples */
    static double x[6][2][NCoef + 1]; /* input samples */
    int           n;

    /* shift the old samples */
    for (n = NCoef; n > 0; n--) {
        x[c][i][n] = x[c][i][n - 1];
        y[c][i][n] = y[c][i][n - 1];
    }

    /* Calculate the new output */
    x[c][i][0] = NewSample;
    y[c][i][0] = ACoef[0] * x[c][i][0];
    for (n = 1; n <= NCoef; n++)
        y[c][i][0] += ACoef[n] * x[c][i][n] - BCoef[n] * y[c][i][n];
    y[c][i][0] = filter_flush(y[c][i][0]);

    return y[c][i][0];
}

/* fc=350Hz */
static inline double
low_cut_iir(int c, int i, double NewSample)
{
    const filter_coefs_t *coefs = filter_get_coefs(FILTER_LOW_CUT, c);
    const double *       ACoef  = coefs->a;
    const double *       BCoef  = coefs->b;

    static double y[6][2][NCoef + 1]; /* output samples */
    static double x[6][2][NCoef + 1]; /* input samples */
    int           n;

    /* shift the old samples */
    for (n = NCoef; n > 0; n--) {
        x[c][i][n] = x[c][i][n - 1];
        y[c][i][n] = y[c][i][n - 1];
    }

    /* Calculate the new output */
    x[c][i][0] = NewSample;
    y[c][i][0] = ACoef[0] * x[c][i][0];
    for (n = 1; n <= NCoef; n++)
        y[c][i][0] += ACoef[n] * x[c][i][n] - BCoef[n] * y[c][i][n];
    y[c][i][0] = filter_flush(y[c][i][0]);

    return y[c][i][0];
}

/* fc=3.5kHz */
static inline double
high_iir(int c, int i, double NewSample)
{
    const filter_coefs_t *coefs = filter_get_coefs(FILTER_HIGH, c);
    const double *       ACoef  = coefs->a;
    const double *       BCoef  = coefs->b;
    static double y[6][2][NCoef + 1]; /* output samples */
    static double x[6][2][NCoef + 1]; /* input samples */
    int           n;

    /* shift the old samples */
    for (n = NCoef; n > 0; n--) {
        x[c][i][n] = x[c][i][n - 1];
        y[c][i][n] = y[c][i][n - 1];
    }

    /* Calculate the new output */
    x[c][i][0] = NewSample;
    y[c][i][0] = ACoef[0] * x[c][i][0];
    for (n = 1; n <= NCoef; n++)
        y[c][i][0] += ACoef[n] * x[c][i][n] - BCoef[n] * y[c][i][n];
    y[c][i][0] = filter_flush(y[c][i][0]);

    return y[c][i][0];
}

/* fc=3.5kHz */
static inline double
high_cut_iir(int c, int i, double NewSample)
{
    const filter_coefs_t *coefs = filter_get_coefs(FILTER_HIGH_CUT, c);
    const double *       ACoef  = coefs->a;
    const double *       BCoef  = coefs->b;
    static double y[6][2][NCoef + 1]; /* output samples */
    static double x[6][2][NCoef + 1]; /* input samples */
    int           n;

    /* shift the old samples */
    for (n = NCoef; n > 0; n--) {
        x[c][i][n] = x[c][i][n - 1];
        y[c][i][n] = y[c][i][n - 1];
    }

    /* Calculate the new output */
    x[c][i][0] = NewSample;
    y[c][i][0] = ACoef[0] * x[c][i][0];
    for (n = 1; n <= NCoef; n++)
        y[c][i][0] += ACoef[n] * x[c][i][n] - BCoef[n] * y[c][i][n];
    y[c][i][0] = filter_flush(y[c][i][0]);

    return y[c][i][0];
}

/* fc=5.283kHz, gain=-9.477dB, width=0.4845 */
static inline double
deemph_iir(int i, double NewSample)
{
    double ACoef[NCoef + 1] = {
        0.46035077886318842566,
        -0.28440821191249848754,
        0.03388877229118691936
    };

    double BCoef[NCoef + 1] = {
        1.00000000000000000000,
        -1.05429146278569141337,
        0.26412280202756849290
    };
    static double y[6][NCoef + 1]; /* output samples */
    static double x[6][NCoef + 1]; /* input samples */
    int           n;

    /* shift the old samples */
    for (n = NCoef; n > 0; n--) {
        x[i][n] = x[i][n - 1];
        y[i][n] = y[i][n - 1];
    }

    /* Calculate the new output */
    x[i][0] = NewSample;
    y[i][0] = ACoef[0] * x[i][0];
    for (n = 1; n <= NCoef; n++)
        y[i][0] += ACoef[n] * x[i][n] - BCoef[n] * y[i][n];
    y[i][0] = filter_flush(y[i][0]);

    return y[i][0];
}

#undef NCoef
#define NCoef 2

/* fc=3.2kHz */
static inline double
sb_iir(int c, int i, double NewSample)
{
    const filter_coefs_t *coefs = filter_get_coefs(FILTER_SB, c);
    const double *       ACoef  = coefs->a;
    const double *       BCoef  = coefs->b;

    static double y[6][2][NCoef + 1]; /* output samples */
    static double x[6][2][NCoef + 1]; /* input samples */
    int           n;

    /* shift the old samples */
    for (n = NCoef; n > 0; n--) {
        x[c][i][n] = x[c][i][n - 1];
        y[c][i][n] = y[c][i][n - 1];
    }

    /* Calculate the new output */
    x[c][i][0] = NewSample;
    y[c][i][0] = ACoef[0] * x[c][i][0];
    for (n = 1; n <= NCoef; n++)
        y[c][i][0] += ACoef[n] * x[c][i][n] - BCoef[n] * y[c][i][n];
    y[c][i][0] = filter_flush(y[c][i][0]);

    return y[c][i][0];
}

/* The DAC interpolation filter of the Crystal CS4231 and later codecs, for
   the Sound Blaster Pro interface of the CS4232 and later, which plays
   through the codec's DAC. The filter scales with the sample rate (flat to
   0.40 Fs, -3.5 dB at 0.46 Fs, -10.5 dB at 0.50 Fs), so one biquad running
   at the sample rate has fixed coefficients; fitted to the datasheet curve,
   within 0.6 dB up to 0.50 Fs. Its state is z[2] per channel. */
static inline double
crystal_dac_iir(double *z, double NewSample)
{
    static const double ACoef[NCoef + 1] = {
        0.67423744,
        1.57015380,
        0.91413751
    };
    static const double BCoef[NCoef + 1] = {
        1.0,
        1.54969015,
        0.60883861
    };
    const double out = (ACoef[0] * NewSample) + z[0];

    z[0] = filter_flush((ACoef[1] * NewSample) - (BCoef[1] * out) + z[1]);
    z[1] = filter_flush((ACoef[2] * NewSample) - (BCoef[2] * out));

    return out;
}

#undef NCoef
#define NCoef      1
#define SB16_NCoef 51

/* Counts the zero inputs in a row: once the whole history of a FIR filter
   (SB16_NCoef + 1 samples) is zero, so is its output. */
static inline int
fir_all_zero(int *zeros, const double NewSample)
{
    if (NewSample != 0.0)
        *zeros = 0;
    else if (*zeros <= SB16_NCoef)
        (*zeros)++;

    return *zeros > SB16_NCoef;
}

extern double low_fir_ad1848_coef[SB16_NCoef];

static inline double
low_fir_ad1848(int i, double NewSample)
{
    static double x[2][SB16_NCoef + 1]; // input samples
    static int    zeros[2] = { SB16_NCoef + 1, SB16_NCoef + 1 };
    static int    pos    = 0;
    double        out    = 0.0;
    int           n;

    /* Calculate the new output */
    x[i][pos] = NewSample;

    if (!fir_all_zero(&zeros[i], NewSample)) {
        for (n = 0; n < ((SB16_NCoef + 1) - pos) && n < SB16_NCoef; n++)
            out += low_fir_ad1848_coef[n] * x[i][n + pos];
        for (; n < SB16_NCoef; n++)
            out += low_fir_ad1848_coef[n] * x[i][(n + pos) - (SB16_NCoef + 1)];
    }

    if (i == 1) {
        pos++;
        if (pos > SB16_NCoef)
            pos = 0;
    }

    return out;
}

#endif /*EMU_FILTERS_H*/
