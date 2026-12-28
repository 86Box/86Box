/*
 * 86Box dual-scan, line-at-a-time STN panel.
 * See doc/hardware/dstn.md for derivations, evidence and assumptions.
 */
#include <math.h>
#include <stddef.h>
#include <stdlib.h>
#include <string.h>

#include "vid_dstn.h"

#if defined(__x86_64__) && (defined(__GNUC__) || defined(__clang__)) && !defined(DSTN_PORTABLE)
#    include <immintrin.h>
#    define DSTN_AVX2 1
#endif

#ifdef DSTN_THREADS
#    include <86box/thread.h>
static void dstn_worker(void *arg);
#endif

enum {
    DRIVE = 8192,  /* Normalized squared voltage, off to on. */
    RATE  = 32768  /* Q15 exponential gains. */
};

/* IBM 380D 2635-2AU reference profile, also used to approximate other sizes.
   IBM gives 30:1 and a generation-level 300 ms. The split is estimated. */
const dstn_profile_t dstn_380d_profile = { 120, 0.45, 0.025, 180, 120, 30 };

struct dstn_t {
    unsigned width, rows, columns, hz;
    unsigned field, fraction;
#ifdef DSTN_AVX2
    int      avx2;
    uint8_t  packed[64][8][4][32];
    uint16_t drive[1024];  /* First row with this pair of drive patterns. */
    uint8_t  equal[1024];  /* Identical optical state eight rows above. */
#endif
#ifdef DSTN_THREADS
    thread_t        *worker;
    event_t         *start, *done;
    uint32_t *const *lines;
    unsigned         scans;
#endif
    dstn_profile_t profile;
    int      brightness, contrast;
    int      rise, fall, coupling, off;
    int      select[4];
    uint16_t loss[513];
    uint8_t  srgb[3 * DRIVE / 4];
    uint8_t  frc[64][8][8][64];

    dstn_clock_t *bus;
    uint8_t      *last;  /* Physical column polarity per half. */
    uint16_t     *edges; /* Column transition counts, then energy losses. */
    int          *bias;  /* Selected-row feedthrough and DC offset for storage. */
    uint8_t      *bits;  /* One byte per RGB electrode, then drive symbols. */
    int16_t      *state; /* Filtered excitation. DRIVE represents nominal black. */
};

void
dstn_destroy(dstn_t *p)
{
    if (!p)
        return;
#ifdef DSTN_THREADS
    if (p->worker) {
        p->lines = NULL;
        thread_set_event(p->start);
        thread_wait(p->worker);
    }
    if (p->start)
        thread_destroy_event(p->start);
    if (p->done)
        thread_destroy_event(p->done);
#endif
    free(p->state);
    free(p->bits);
    free(p->bias);
    free(p->edges);
    free(p->last);
    free(p->bus);
    free(p);
}

void
dstn_reset(dstn_t *p)
{
    p->field = p->fraction = 0;
#ifdef DSTN_AVX2
    memset(p->equal, 1, sizeof(p->equal));
#endif
    memset(p->last, 0, 2 * p->columns);
    for (unsigned i = 0; i < 2 * p->rows * p->columns; i++)
        p->state[i] = DRIVE;
}

/*
 * NeoMagic-style frame rate control. US 5,805,126, Figs. 4-10, 14 and 16.
 * This is a documented controller design, not an NM2093 ROM dump.
 */
static unsigned
dstn_phase(unsigned x, unsigned y, unsigned g)
{
    static const uint8_t seed[4][4] = {
        {  0, 12,  7, 11 }, {  4, 8,  3, 15 },
        {  9,  5, 14,  2 }, { 13, 1, 10,  6 }
    };
    static const char pattern[] = "AAACACBB" "ACBBABBA" "AAABABCB" "ABACABAB" "D";
    static const uint8_t multiplier[33] = {
        0, 3,  2,  5, 6, 2,  9, 6, 11, 9, 15, 2, 5, 2, 5, 5,
        2, 3,  3, 14, 2, 6, 15, 3,  1, 7,  2, 15, 5, 1, 6, 15, 1
    };
    static const uint8_t dx[2][4]  = { { 0, 0, 3, 0 }, { 0, 1, 3, 2 } };
    static const uint8_t dy[2][4]  = { { 0, 3, 0, 0 }, { 0, 1, 3, 2 } };
    static const uint8_t add[3][4] = { { 0, 48, 32, 16 }, { 0, 3, 2, 1 }, { 0, 3, 1, 2 } };
    unsigned m = pattern[g] - 'A';
    unsigned q = (y >> 2) * 2 + (x >> 2);

    if (m == 3)
        return ((x >> 2) ^ (y >> 1)) & 1;
    unsigned base = seed[(y + dy[m == 2][q]) & 3][(x + dx[m == 2][q]) & 3];
    return (base * (m ? 4 : 1) + add[m][q]) * multiplier[g];
}

static void
dstn_frc_init(dstn_t *p)
{
    /* Six-bit input omits 1/64. High shades complement the low shades.
       A pulse occurs on the rising edge of the accumulator's bit 5. */
    for (unsigned y = 0; y < 8; y++) {
        for (unsigned x = 0; x < 8; x++) {
            for (unsigned code = 0; code < 64; code++) {
                unsigned duty  = code ? code + 1 : 0;
                unsigned g     = duty > 32 ? 64 - duty : duty;
                unsigned phase = dstn_phase(x, y, g);

                for (unsigned f = 0; f < 64; f++) {
                    unsigned prev = ((f + phase) * g) & 63;
                    int      on   = prev < 32 && prev + g >= 32;
                    uint8_t bit = on ^ (duty > 32);
                    p->frc[f][y][x][code] = bit;
#ifdef DSTN_AVX2
                    unsigned index = (x >> 2) * 16 + (code & 15);
                    unsigned shift = (x & 1) + 2 * (x & 2);
                    p->packed[f][y][code >> 4][index] |= bit << shift;
                    p->packed[(f + 63) & 63][y][code >> 4][index] |= bit << (shift + 2);
#endif
                }
            }
        }
    }
}

/* Model the steep STN transmission curve in linear light. Convert
   10-90% optical response times to time constants in excitation space. */
static double
dstn_transmission(double x)
{
    return 1.0 / (1.0 + exp(-6.0 * (x - 0.68)));
}

static double
dstn_inverse(double t)
{
    return 0.68 + log(t / (1.0 - t)) / 6.0;
}

static int
dstn_gain(double intervals, double ms, unsigned hz)
{
    int gain = (int) lround(RATE * (1.0 - exp(-1000.0 * intervals / (ms * hz))));
    return gain < RATE ? gain : RATE - 1;
}

/* Scale the row and column rails together. For N rows and S = sqrt(N),
   Eoff/(Eon-Eoff) = (S-1)/2. Keep the nominal energy reference fixed:
   scaling the rails by k maps normalized excitation x to
   k^2*x + (k^2-1)*(S-1)/2. Fold this into the field coefficients. */
static void
dstn_set_drive(dstn_t *p, int contrast)
{
    const dstn_profile_t *profile = &p->profile;
    double s     = sqrt(p->rows);
    double k     = 1.0 + (contrast - 50) * 0.0003; /* Estimated ±1.5% trim. */
    double scale = k * k;
    double rc    = profile->column_rc_us * 1e-6 * p->rows * p->hz;

    p->off       = DRIVE + (int) lround(DRIVE * (scale - 1.0) * (s - 1.0) / 2.0);
    p->select[0] = 0;
    p->select[1] = (int) lround(DRIVE * scale);
    p->select[2] = (int) lround(DRIVE * scale * rc);
    p->select[3] = p->select[1] - p->select[2];
    p->coupling  = (int) lround(DRIVE * scale * profile->row_coupling);
    for (unsigned n = 0; n <= p->rows; n++)
        p->loss[n] = (uint16_t) lround(DRIVE * scale * rc * n / (2.0 * s));

    /* Approximate the field-dependent switching torque by the distance
       of each endpoint from the nominal mid-energy threshold. Higher
       drive accelerates turn-on and reduces the restoring torque. */
    double on    = 1.0 + (scale - 1.0) * (s + 1.0);
    double off   = 1.0 - (scale - 1.0) * (s - 1.0);
    double low   = dstn_transmission(0);
    double span  = dstn_transmission(1) - low;
    double x10   = dstn_inverse(low + 0.1 * span);
    double x90   = dstn_inverse(low + 0.9 * span);
    p->rise = dstn_gain(on * log((1.0 - x10) / (1.0 - x90)), profile->rise_ms, p->hz);
    p->fall = dstn_gain(off * log(x90 / x10), profile->fall_ms, p->hz);
}

/* Backlight changes are immediate. Rail changes take effect on the
   next field, preserving the existing liquid crystal state. */
void
dstn_set_controls(dstn_t *p, int brightness, int contrast)
{
    contrast   = contrast < 0 ? 0 : (contrast > 100 ? 100 : contrast);
    brightness = brightness < 0 ? 0 : (brightness > 100 ? 100 : brightness);
    if (contrast != p->contrast) {
        dstn_set_drive(p, contrast);
        p->contrast = contrast;
    }
    if (brightness == p->brightness)
        return;
    p->brightness = brightness;

    double low   = dstn_transmission(0);
    double span  = dstn_transmission(1) - low;
    double level = brightness - 50;
    double white = 0.73 + level * (level < 0 ? 0.53 : 0.27) / 50.0;
    double black = white / p->profile.contrast;

    for (unsigned i = 0; i < sizeof(p->srgb); i++) {
        double x = (double) (i * 4) / DRIVE - 1.0;
        double t = (dstn_transmission(x) - low) / span;
        double y = fmin(1.0, fmax(0.0, black + (white - black) * t));
        double v = y <= 0.0031308 ? 12.92 * y : 1.055 * pow(y, 1.0 / 2.4) - 0.055;
        p->srgb[i] = (uint8_t) lround(255.0 * v);
    }
}

dstn_t *
dstn_create(unsigned width, unsigned height, const dstn_profile_t *profile)
{
    if (!width || width > 2048 || width % 8 || !height || height > 1024 || height % 2 || !profile)
        return NULL;
    if (!profile->scan_hz || profile->scan_hz > 240 ||
        !(profile->rise_ms >= 1 && profile->rise_ms <= 1000) ||
        !(profile->fall_ms >= 1 && profile->fall_ms <= 1000) ||
        !(profile->contrast >= 1 && profile->contrast <= 1000) ||
        !(profile->row_coupling >= 0 && profile->row_coupling <= 0.1))
        return NULL;

    const unsigned rows = height / 2;
    const unsigned cols = width * 3;
    const double   rc   = profile->column_rc_us * 1e-6 * rows * profile->scan_hz;
    /* The isolated-edge RC approximation requires settling within a line. */
    if (!(rc >= 0 && rc <= 0.05))
        return NULL;

    dstn_t *p = calloc(1, sizeof(*p));
    if (!p)
        return NULL;
    p->width   = width;
    p->rows    = rows;
    p->columns = cols;
    p->hz      = profile->scan_hz;
    p->bus     = malloc(cols / 8 * sizeof(*p->bus));
    p->last    = malloc(2 * cols);
    p->edges   = malloc(4 * cols * sizeof(*p->edges));
    p->bias    = malloc(2 * height * sizeof(*p->bias));
    p->bits    = malloc(height * cols);
    p->state   = malloc(height * cols * sizeof(*p->state));
    if (!p->bus || !p->last || !p->edges || !p->bias || !p->bits || !p->state) {
        dstn_destroy(p);
        return NULL;
    }

#ifdef DSTN_AVX2
    p->avx2 = !(cols & 31) && __builtin_cpu_supports("avx2");
#endif
    p->profile = *profile;
    dstn_frc_init(p);
    dstn_set_controls(p, 50, 50);
    dstn_reset(p);
#ifdef DSTN_THREADS
    /* Both halves have independent electrodes and disjoint row storage. */
    if (width * height >= 640 * 480) {
        p->start = thread_create_event();
        p->done  = thread_create_event();
        if (p->start && p->done)
            p->worker = thread_create(dstn_worker, p);
    }
#endif
    return p;
}

/* The trace path models the shift register explicitly. In normal
   operation emit the same serial bit order straight to the line latch. */
static void
dstn_encode(const dstn_t *p, uint32_t *const *lines, unsigned y, unsigned field, uint8_t *bits, int reuse)
{
    const uint32_t *pixels = lines[y];
    /* Every eighth row repeats the same FRC phase. Reuse its digital bits
       for matching source lines, always recomputing electrode transitions. */
    if (reuse && y % p->rows >= 8 && !memcmp(pixels, lines[y - 8], p->width * sizeof(*pixels))) {
        const uint8_t *above = p->bits + (y - 8) * p->columns;
        for (unsigned c = 0; c < p->columns; c++)
            bits[c] = above[c] & 1;
        return;
    }
    const uint8_t (*tile)[64] = p->frc[field & 63][y & 7];
    for (unsigned x = 0; x < p->width; x++) {
        uint32_t rgb = pixels[x];
        const uint8_t *row = tile[x & 7];
        bits[3 * x]     = row[(rgb >> 18) & 63];
        bits[3 * x + 1] = row[(rgb >> 10) & 63];
        bits[3 * x + 2] = row[(rgb >> 2) & 63];
    }
}

static void
dstn_shift(dstn_t *p, unsigned y, int wf, uint8_t *upper, uint8_t *lower, dstn_latch_t trace, void *priv)
{
    for (unsigned c = 0; c < p->columns; c += 8) {
        unsigned ud = 0;
        unsigned ld = 0;
        for (unsigned b = 0; b < 8; b++) {
            ud = (ud << 1) | upper[c + b];
            ld = (ld << 1) | lower[c + b];
        }
        p->bus[c / 8].ud = (uint8_t) ud;
        p->bus[c / 8].ld = (uint8_t) ld;
    }
    trace(priv, y, y == 0, wf, p->bus, p->columns / 8);
    for (unsigned c = 0; c < p->columns; c++) {
        upper[c] = (p->bus[c / 8].ud >> (7 - (c & 7))) & 1;
        lower[c] = (p->bus[c / 8].ld >> (7 - (c & 7))) & 1;
    }
}

/* Accumulate actual electrode transitions. Store the selected bit and
   the transition flag in one byte until all column energies are known. */
static void
dstn_latch(dstn_t *p, unsigned y, unsigned bank, uint8_t wf)
{
    uint8_t  *restrict bits  = p->bits + y * p->columns;
    uint8_t  *restrict last  = p->last + bank * p->columns;
    uint16_t *restrict edges = p->edges + bank * p->columns;
    int16_t            step  = 0;

    for (unsigned c = 0; c < p->columns; c++) {
        uint8_t previous = last[c] ^ wf;
        uint8_t bit      = bits[c];
        uint8_t changed  = bit ^ previous;
        last[c]  = bit ^ wf;
        edges[c] += changed;
        bits[c]  = bit | (changed << 1);
        step    += previous - bit;
    }
    p->bias[y] = p->off + p->coupling * step / (int) p->columns;
}

#ifdef DSTN_AVX2
#    define DSTN_SIMD __attribute__((target("avx2")))

/* Four 16-entry tables per row. Each 128-bit lane has the decisions
   for four horizontal phases packed into each byte. The shifts 0, 1,
   4 and 5 leave the two selected field bits in positions 0 and 2. */
DSTN_SIMD static inline void
dstn_encode_avx2(const dstn_t *p, const uint32_t *pixels, unsigned y, unsigned field, uint8_t *bits)
{
    const __m256i *tile = (const __m256i *) p->packed[field & 63][y & 7];
    __m256i t0 = _mm256_loadu_si256(tile);
    __m256i t1 = _mm256_loadu_si256(tile + 1);
    __m256i t2 = _mm256_loadu_si256(tile + 2);
    __m256i t3 = _mm256_loadu_si256(tile + 3);
    __m256i shifts = _mm256_setr_epi32(0, 1, 4, 5, 0, 1, 4, 5);
    __m256i rgb = _mm256_setr_epi8(2, 1, 0, 6, 5, 4, 10, 9, 8, 14, 13, 12, -1, -1, -1, -1,
                                   -1, -1, -1, -1, 2, 1, 0, 6, 5, 4, 10, 9, 8, 14, 13, 12);
    for (unsigned x = 0; x < p->width; x += 8, bits += 24) {
        __m256i px = _mm256_loadu_si256((const __m256i *) (pixels + x));
        __m256i code = _mm256_and_si256(_mm256_srli_epi16(px, 2), _mm256_set1_epi8(15));
        __m256i bit6 = _mm256_add_epi8(px, px);
        __m256i a = _mm256_blendv_epi8(_mm256_shuffle_epi8(t0, code), _mm256_shuffle_epi8(t1, code), bit6);
        __m256i b = _mm256_blendv_epi8(_mm256_shuffle_epi8(t2, code), _mm256_shuffle_epi8(t3, code), bit6);
        __m256i pair = _mm256_srlv_epi32(_mm256_blendv_epi8(a, b, px), shifts);
        pair = _mm256_shuffle_epi8(_mm256_and_si256(pair, _mm256_set1_epi8(5)), rgb);
        __m128i lo = _mm256_castsi256_si128(pair);
        __m128i hi = _mm256_extracti128_si256(pair, 1);
        /* Overlap four bytes without touching the next row. */
        _mm_storeu_si128((__m128i *) bits, lo);
        _mm_storeu_si128((__m128i *) (bits + 8), _mm_or_si128(_mm_srli_si128(lo, 8), hi));
    }
}


/* Each byte holds two consecutive fields, with the on bits at 0 and 2.
   Their transition flags go at 1 and 3. Both fields sample the same
   framebuffer, but have independent column losses and row feedthrough. */
DSTN_SIMD static inline int
dstn_sum(__m256i step)
{
    __m128i sum = _mm_add_epi64(_mm256_castsi256_si128(step), _mm256_extracti128_si256(step, 1));
    return _mm_cvtsi128_si32(_mm_add_epi64(sum, _mm_srli_si128(sum, 8)));
}

DSTN_SIMD static void
dstn_drive(dstn_t *p, uint32_t *const *lines, unsigned bank, unsigned field, int paired)
{
    const unsigned cols  = p->columns;
    const unsigned first = bank * p->rows;
    const unsigned end   = first + p->rows;
    const unsigned next  = (field + 1) & 127;
    const unsigned wf    = (field ^ (field >> 6)) & 1;
    const unsigned flip  = wf ^ ((next ^ (next >> 6)) & 1);
    uint8_t       *last  = p->last + bank * cols;
    uint16_t      *edges = p->edges + bank * 2 * cols;
    uint8_t       *tail  = p->bits + (end - 1) * cols;

    memset(edges, 0, 2 * cols * sizeof(*edges));
    /* Seed field two from the final row of field one. Only the boundary
       between fields can invert polarity within this pair. */
    dstn_encode_avx2(p, lines[end - 1], end - 1, field, tail);
    for (unsigned c = 0; c < cols; c++)
        last[c] = (last[c] ^ wf) | (((tail[c] & 1) ^ flip) << 2);

    /* Identical adjacent pairs of input rows, eight lines apart, give
       the same digital decisions AND transitions. Count their occurrences
       so each physical edge is still included in the column energy. */
    unsigned weight[512] = { 0 };
    int above = 0;
    for (unsigned y = first; y < end; y++) {
        int match = y >= first + 8 && !memcmp(lines[y], lines[y - 8], p->width * sizeof(uint32_t));
        p->drive[y] = match && above ? p->drive[y - 8] : y;
        weight[p->drive[y] - first]++;
        above = match;
    }

    const uint8_t *previous = last;
    for (unsigned y = first; y < end; y++) {
        uint8_t *bits = p->bits + p->drive[y] * cols;
        if (p->drive[y] != y) {
            previous = bits;
            continue;
        }
        if (y != end - 1)
            dstn_encode_avx2(p, lines[y], y, field, bits);
        __m256i count = _mm256_set1_epi16(weight[y - first]);
        __m256i step0 = _mm256_setzero_si256();
        __m256i step1 = _mm256_setzero_si256();
        __m256i one   = _mm256_set1_epi8(1);
        __m256i four  = _mm256_set1_epi8(4);
        __m256i zero  = _mm256_setzero_si256();
        for (unsigned c = 0; c < cols; c += 32) {
            __m256i bit = _mm256_loadu_si256((const __m256i *) (bits + c));
            __m256i prev = _mm256_and_si256(_mm256_loadu_si256((const __m256i *) (previous + c)), _mm256_set1_epi8(5));
            __m256i diff = _mm256_xor_si256(bit, prev);
            _mm256_storeu_si256((__m256i *) (bits + c), _mm256_or_si256(bit, _mm256_add_epi8(diff, diff)));

            /* Undo the lane split of unpacklo/hi to keep natural RGB order. */
            diff = _mm256_permute4x64_epi64(diff, 0xd8);
            __m256i lo = _mm256_unpacklo_epi8(diff, zero);
            __m256i hi = _mm256_unpackhi_epi8(diff, zero);
            /* A pattern can occur at most 64 times. Multiply each
               decision separately to avoid carries between fields. */
            __m256i *dst = (__m256i *) (edges + c);
            __m256i *alt = (__m256i *) (edges + cols + c);
            _mm256_storeu_si256(dst, _mm256_add_epi16(_mm256_loadu_si256(dst), _mm256_mullo_epi16(_mm256_and_si256(lo, one), count)));
            _mm256_storeu_si256(dst + 1, _mm256_add_epi16(_mm256_loadu_si256(dst + 1), _mm256_mullo_epi16(_mm256_and_si256(hi, one), count)));
            _mm256_storeu_si256(alt, _mm256_add_epi16(_mm256_loadu_si256(alt), _mm256_mullo_epi16(_mm256_srli_epi16(lo, 2), count)));
            _mm256_storeu_si256(alt + 1, _mm256_add_epi16(_mm256_loadu_si256(alt + 1), _mm256_mullo_epi16(_mm256_srli_epi16(hi, 2), count)));
            step0 = _mm256_add_epi64(step0, _mm256_sub_epi64(_mm256_sad_epu8(_mm256_and_si256(prev, one), zero),
                                                              _mm256_sad_epu8(_mm256_and_si256(bit, one), zero)));
            step1 = _mm256_add_epi64(step1, _mm256_sub_epi64(_mm256_sad_epu8(_mm256_and_si256(prev, four), zero),
                                                              _mm256_sad_epu8(_mm256_and_si256(bit, four), zero)));
        }
        previous = bits;
        p->bias[2 * y]     = p->off + p->coupling * dstn_sum(step0) / (int) cols;
        p->bias[2 * y + 1] = p->off + p->coupling * dstn_sum(step1) / (int) (4 * cols);
    }
    for (unsigned c = 0; c < cols; c++)
        last[c] = paired ? (((previous[c] >> 2) & 1) ^ flip ^ wf) : ((previous[c] & 1) ^ wf);
    for (unsigned c = 0; c < (paired ? 2 : 1) * cols; c++)
        edges[c] = p->loss[edges[c]];
}
#endif

/* Integrate (R-C)^2 across N slots analytically. At N <= 512,
   RC/T <= 0.05, coupling <= 0.1 and ±1.5% rail trim the biased
   target stays between 0.03 and 2.47 times DRIVE, inside the LUT. */
static void
dstn_response(dstn_t *p, unsigned first, unsigned end)
{
    const int *select = p->select;
    for (unsigned y = first; y < end; y++) {
        const uint16_t *loss  = p->edges + (y >= p->rows ? p->columns : 0);
        const uint8_t  *bits  = p->bits + y * p->columns;
        int16_t        *state = p->state + y * p->columns;

        for (unsigned c = 0; c < p->columns; c++) {
            int delta = p->bias[y] + select[bits[c]] - loss[c] - state[c];
            int rate  = delta > 0 ? p->rise : p->fall;
            state[c] += (delta * rate + RATE / 2) >> 15;
        }
    }
}

#ifdef DSTN_AVX2
DSTN_SIMD static inline __m256i
dstn_integrate(__m256i old, __m256i target, __m256i rise, __m256i fall)
{
    __m256i rate = _mm256_blendv_epi8(fall, rise, _mm256_cmpgt_epi16(target, old));
    return _mm256_add_epi16(old, _mm256_mulhrs_epi16(_mm256_sub_epi16(target, old), rate));
}

/* One state load and store per pair. Keep the two rounded Q15 updates
   separate: the second field can reverse the direction of the first. */
DSTN_SIMD static void
dstn_response_avx2(dstn_t *p, unsigned bank, int paired)
{
    unsigned cols = p->columns;
    unsigned first = bank * p->rows;
    const uint16_t *edges = p->edges + bank * 2 * cols;
    __m256i rise = _mm256_set1_epi16(p->rise);
    __m256i fall = _mm256_set1_epi16(p->fall);
    const int *select = p->select;
    uint8_t lut[4][16];
    for (unsigned k = 0; k < 16; k++) {
        lut[0][k] = (uint8_t) select[k & 3];
        lut[1][k] = (uint8_t) (select[k & 3] >> 8);
        lut[2][k] = (uint8_t) select[k >> 2];
        lut[3][k] = (uint8_t) (select[k >> 2] >> 8);
    }
    __m256i lo0 = _mm256_broadcastsi128_si256(_mm_loadu_si128((const __m128i *) lut[0]));
    __m256i hi0 = _mm256_broadcastsi128_si256(_mm_loadu_si128((const __m128i *) lut[1]));
    __m256i lo1 = _mm256_broadcastsi128_si256(_mm_loadu_si128((const __m128i *) lut[2]));
    __m256i hi1 = _mm256_broadcastsi128_si256(_mm_loadu_si128((const __m128i *) lut[3]));

    for (unsigned y = first; y < first + p->rows; y++) {
        int16_t *state = p->state + y * cols;
        unsigned drive = p->drive[y];
        if (drive != y && p->equal[y]) {
            memcpy(state, state - 8 * cols, cols * sizeof(*state));
            continue;
        }
        const uint8_t *bits = p->bits + drive * cols;
        __m256i bias0 = _mm256_set1_epi16(p->bias[2 * drive]);
        __m256i bias1 = _mm256_set1_epi16(p->bias[2 * drive + 1]);
        for (unsigned c = 0; c < cols; c += 32) {
            __m256i index = _mm256_permute4x64_epi64(_mm256_loadu_si256((const __m256i *) (bits + c)), 0xd8);
            __m256i lo = _mm256_shuffle_epi8(lo0, index);
            __m256i hi = _mm256_shuffle_epi8(hi0, index);
            __m256i *dst = (__m256i *) (state + c);
            const __m256i *loss = (const __m256i *) (edges + c);
            __m256i a = _mm256_add_epi16(bias0, _mm256_unpacklo_epi8(lo, hi));
            __m256i b = _mm256_add_epi16(bias0, _mm256_unpackhi_epi8(lo, hi));
            __m256i x = dstn_integrate(_mm256_loadu_si256(dst), _mm256_sub_epi16(a, _mm256_loadu_si256(loss)), rise, fall);
            __m256i z = dstn_integrate(_mm256_loadu_si256(dst + 1), _mm256_sub_epi16(b, _mm256_loadu_si256(loss + 1)), rise, fall);
            if (paired) {
                lo = _mm256_shuffle_epi8(lo1, index);
                hi = _mm256_shuffle_epi8(hi1, index);
                loss = (const __m256i *) (edges + cols + c);
                a = _mm256_add_epi16(bias1, _mm256_unpacklo_epi8(lo, hi));
                b = _mm256_add_epi16(bias1, _mm256_unpackhi_epi8(lo, hi));
                x = dstn_integrate(x, _mm256_sub_epi16(a, _mm256_loadu_si256(loss)), rise, fall);
                z = dstn_integrate(z, _mm256_sub_epi16(b, _mm256_loadu_si256(loss + 1)), rise, fall);
            }
            _mm256_storeu_si256(dst, x);
            _mm256_storeu_si256(dst + 1, z);
        }
        /* Never infer equality from matching input alone. Wait for old
           trails to converge exactly before sharing the response again. */
        p->equal[y] = drive != y && !memcmp(state, state - 8 * cols, cols * sizeof(*state));
    }
}
#endif

static void
dstn_scalar(dstn_t *p, uint32_t *const *lines, unsigned scans, unsigned begin, unsigned end,
           dstn_latch_t trace, void *priv)
{
    unsigned first = begin * p->rows;
    unsigned limit = end * p->rows;

    for (unsigned i = 0; i < scans; i++) {
        unsigned field = (p->field + i) & 127;
        /* Reverse every field and invert the next complete FRC sequence
           so every static shade sees equal positive and negative drive. */
        int wf = (field ^ (field >> 6)) & 1;
        memset(p->edges + begin * p->columns, 0, (end - begin) * p->columns * sizeof(*p->edges));
        for (unsigned row = 0; row < p->rows; row++) {
            for (unsigned bank = begin; bank < end; bank++) {
                unsigned y = bank * p->rows + row;
                dstn_encode(p, lines, y, field, p->bits + y * p->columns, !trace);
            }
            if (trace)
                dstn_shift(p, row, wf, p->bits + row * p->columns,
                           p->bits + (row + p->rows) * p->columns, trace, priv);
            for (unsigned bank = begin; bank < end; bank++) {
                unsigned y = bank * p->rows + row;
                dstn_latch(p, y, bank, wf);
            }
        }
        for (unsigned c = begin * p->columns; c < end * p->columns; c++)
            p->edges[c] = p->loss[p->edges[c]];
        dstn_response(p, first, limit);
    }
}

static void
dstn_banks(dstn_t *p, uint32_t *const *lines, unsigned scans, unsigned begin, unsigned end,
           dstn_latch_t trace, void *priv)
{
    unsigned first = begin * p->rows;
    unsigned limit = end * p->rows;

#ifdef DSTN_AVX2
    if (!trace && p->avx2) {
        for (unsigned i = 0; i < scans; i += 2) {
            for (unsigned bank = begin; bank < end; bank++) {
                dstn_drive(p, lines, bank, (p->field + i) & 127, i + 1 < scans);
                dstn_response_avx2(p, bank, i + 1 < scans);
            }
        }
    } else
#endif
    {
#ifdef DSTN_AVX2
        memset(p->equal + first, 0, limit - first);
#endif
        dstn_scalar(p, lines, scans, begin, end, trace, priv);
    }

    /* Finish all scans before replacing these rows with visible light. */
    const int16_t *s = p->state + first * p->columns;
    for (unsigned y = first; y < limit; y++) {
#ifdef DSTN_AVX2
        if (y % p->rows >= 8 && p->equal[y]) {
            memcpy(lines[y], lines[y - 8], p->width * sizeof(uint32_t));
            s += p->columns;
            continue;
        }
#endif
        for (unsigned x = 0; x < p->width; x++, s += 3)
            lines[y][x] = 0xff000000u | ((uint32_t) p->srgb[s[0] >> 2] << 16) |
                          ((uint32_t) p->srgb[s[1] >> 2] << 8) | p->srgb[s[2] >> 2];
    }
}

#ifdef DSTN_THREADS
static void
dstn_worker(void *arg)
{
    dstn_t *p = arg;
    for (;;) {
        thread_wait_event(p->start, -1);
        thread_reset_event(p->start);
        if (!p->lines)
            return;
        dstn_banks(p, p->lines, p->scans, 1, 2, NULL, NULL);
        thread_set_event(p->done);
    }
}
#endif

void
dstn_render(dstn_t *p, uint32_t *const *lines, unsigned elapsed_us, dstn_latch_t trace, void *priv)
{
    uint64_t ticks = p->fraction + (uint64_t) elapsed_us * p->hz;
    unsigned scans = (unsigned) (ticks / 1000000);
    p->fraction    = ticks % 1000000;

    /* For very long discontinuities retain the last two polarity cycles
       and the correct final phase. Tracing always emits every field. */
    if (!trace && scans > 256) {
        p->field = (p->field + scans - 256) & 127;
        scans    = 256;
    }
#ifdef DSTN_THREADS
    if (!trace && p->worker) {
        p->scans = scans;
        p->lines = lines;
        thread_set_event(p->start);
        dstn_banks(p, lines, scans, 0, 1, NULL, NULL);
        thread_wait_event(p->done, -1);
        thread_reset_event(p->done);
    } else
#endif
        dstn_banks(p, lines, scans, 0, 2, trace, priv);
    p->field = (p->field + scans) & 127;
}
