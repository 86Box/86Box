/*
 * 86Box    A hypervisor and IBM PC system emulator that specializes in
 *          running old operating systems and software designed for IBM
 *          PC systems and compatibles from 1981 through fairly recent
 *          system designs based on the PCI bus.
 *
 *          This file is part of the 86Box distribution.
 *
 *          Tests of the table log2 behind the Voodoo LOD, and of the
 *          recompiler against the interpreter.
 *
 *          The renderer is included as C, for its private functions, with
 *          the few platform and texture functions it calls as stubs.
 *          voodoo_fast_log2() is checked against libm's log2() over many
 *          octaves, and so is the 8.8 LOD that voodoo_lod_from_gradients()
 *          makes from it. Random triangles drawn by the recompiler and by
 *          the interpreter have to give the same pixels.
 *
 * Authors: Andreas Zdziarstek, <andreas.zdziarstek@gmail.com>
 *
 *          Copyright 2026 Andreas Zdziarstek.
 */
#include <math.h>
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#ifdef _WIN32
#    include <windows.h>
#else
#    include <sys/mman.h>
#endif

#include "../../src/video/vid_voodoo_render.c"

#define CHECK(cond)                                                    \
    do {                                                               \
        if (!(cond)) {                                                 \
            fprintf(stderr, "%s:%d: %s\n", __FILE__, __LINE__, #cond); \
            failures++;                                                \
        }                                                              \
    } while (0)

/* The bound the comment on voodoo_fast_log2() claims. */
#define FAST_LOG2_MAX_ERROR 3e-6

#define RANDOM_SAMPLES      1000000
#define MIN_EXPONENT        -64
#define MAX_EXPONENT        64

/* The triangles, and the buffers they are drawn into. */
#define RANDOM_MODES       2500
#define TRIANGLES_PER_MODE 2
#define WIDTH              256
#define HEIGHT             32
#define ROW_BYTES          1024
#define AUX_OFFSET         (HEIGHT * ROW_BYTES)
#define FB_SIZE            (2 * HEIGHT * ROW_BYTES)

static int failures;

/* Stubs for what the renderer calls outside this test. */
rgba8_t rgb565[0x10000];
int     tris;

void *
plat_mmap(size_t size, uint8_t executable, UNUSED(uint8_t *large))
{
#ifdef _WIN32
    return VirtualAlloc(NULL, size, MEM_COMMIT | MEM_RESERVE, executable ? PAGE_EXECUTE_READWRITE : PAGE_READWRITE);
#else
    int flags = MAP_ANON | MAP_PRIVATE;

#    ifdef MAP_JIT
    if (executable)
        flags |= MAP_JIT;
#    endif
    return mmap(NULL, size, PROT_READ | PROT_WRITE | (executable ? PROT_EXEC : 0), flags, -1, 0);
#endif
}

void
plat_munmap(UNUSED(void *ptr), UNUSED(size_t size))
{
}

uint64_t
plat_timer_read(void)
{
    return 0;
}

void
thread_set_event(UNUSED(event_t *arg))
{
}

void
thread_reset_event(UNUSED(event_t *arg))
{
}

int
thread_wait_event(UNUSED(event_t *arg), UNUSED(int timeout))
{
    return 0;
}

void
voodoo_use_texture(UNUSED(voodoo_t *voodoo), UNUSED(voodoo_params_t *params), UNUSED(int tmu))
{
}

void
fatal(const char *fmt, ...)
{
    va_list ap;

    va_start(ap, fmt);
    vfprintf(stderr, fmt, ap);
    va_end(ap);
    abort();
}

/* xorshift64, so the samples are the same on every host. */
static uint64_t
next_random(uint64_t *state)
{
    uint64_t x = *state;

    x ^= x << 13;
    x ^= x >> 7;
    x ^= x << 17;
    *state = x;
    return x;
}

/* A value in [2^MIN_EXPONENT, 2^(MAX_EXPONENT + 1)) with a random mantissa. */
static double
random_sample(uint64_t *state)
{
    uint64_t r        = next_random(state);
    double   mantissa = 1.0 + (double) (r >> 11) / 9007199254740992.0; /* 53 random bits in [0, 1) */
    int      exponent = MIN_EXPONENT + (int) (next_random(state) % (MAX_EXPONENT - MIN_EXPONENT + 1));

    return ldexp(mantissa, exponent);
}

static double max_error_seen;

static void
check_sample(double val)
{
    double error = fabs(voodoo_fast_log2(val) - log2(val));

    if (error > max_error_seen)
        max_error_seen = error;
    if (error > FAST_LOG2_MAX_ERROR) {
        fprintf(stderr, "voodoo_fast_log2(%.17g) = %.17g, log2() = %.17g, error %.3g\n", val, voodoo_fast_log2(val), log2(val), error);
        failures++;
    }
}

static void
test_table(void)
{
    CHECK(voodoo_log2_table[0] == 0.0);
    CHECK(voodoo_log2_table[256] == 1.0);
    for (int i = 0; i < 256; i++)
        CHECK(voodoo_log2_table[i] < voodoo_log2_table[i + 1]);
}

/* Powers of two hit a table entry with no interpolation, so they are exact. */
static void
test_powers_of_two(void)
{
    for (int exponent = MIN_EXPONENT; exponent <= MAX_EXPONENT; exponent++)
        CHECK(voodoo_fast_log2(ldexp(1.0, exponent)) == (double) exponent);
}

/* Each table entry, and the largest double just below it and the next power of two. */
static void
test_table_edges(void)
{
    for (int exponent = MIN_EXPONENT; exponent <= MAX_EXPONENT; exponent++) {
        for (int i = 0; i <= 256; i++) {
            double val = ldexp(1.0 + i / 256.0, exponent);

            check_sample(val);
            check_sample(nextafter(val, 0.0));
        }
    }
}

static void
test_random_samples(void)
{
    uint64_t state = 0x86b0c5eed1234567ULL;

    for (int i = 0; i < RANDOM_SAMPLES; i++)
        check_sample(random_sample(&state));
}

/* The LOD from the table may differ from the LOD from libm only where log2 lies
   right on a step, and then by one step. */
static void
test_lod_steps(void)
{
    uint64_t state  = 0x1234567886b0c5eeULL;
    int      differ = 0;

    for (int i = 0; i < RANDOM_SAMPLES; i++) {
        double val       = random_sample(&state);
        int    lod_table = (int) (voodoo_fast_log2(val) / 2.0 * 256.0);
        int    lod_libm  = (int) (log2(val) / 2.0 * 256.0);

        CHECK(abs(lod_table - lod_libm) <= 1);
        differ += lod_table != lod_libm;
    }
    /* Off by one should be rare: the error is far below a step. */
    CHECK(differ < RANDOM_SAMPLES / 1000);
}

#ifndef NO_CODEGEN
static uint64_t draw_state = 0x9e3779b97f4a7c15ULL;

/* The compiler chooses the order of operands, so there is only one of these calls in a calculation. */
static uint32_t
rnd32(void)
{
    return (uint32_t) (next_random(&draw_state) >> 32);
}

/* 0 to n - 1. */
static int
pick(int n)
{
    return (int) (rnd32() % (uint32_t) n);
}

/* 0 to 1. */
static double
unit(void)
{
    return rnd32() / 4294967296.0;
}

/* What a value changes by from pixel to pixel: up to max, mostly much less, sometimes nothing. */
static int64_t
slope(double max)
{
    const double range = ldexp(max, -pick(12));
    const double value = range * (unit() * 2.0 - 1.0);

    return pick(10) ? (int64_t) value : 0;
}

/* Everything the recompiler makes a block of code for.

   Some modes are left out because the two still differ there. Who repairs one can let it back in:
   - The recompiler does not subtract the dither before it blends.
   - The recompiler halves the colour difference before it multiplies it with the fog, which loses the lowest bit.
     Left are the constant fog, and fog without the colour of the pixel, with an even fog colour.
   - Where the fog from the table passes 255, the recompiler reads behind the end of its table alookup.
   - The x86-64 recompiler does not take the linear frame buffer colour as black.
   - The x86-64 recompiler still uses the texture for the chroma key and as a colour factor when the texture units
     return their configuration (bit 18 of trexInit1).
   - The ARM64 recompiler does not count the pixels of a depth or alpha test that never passes.
   Others have no defined result: a reserved destination blend factor, a reserved texture combine factor,
   and a texture with texturing off. */
static void
random_modes(voodoo_params_t *params)
{
    params->fbzMode      = rnd32();
    params->fbzColorPath = rnd32();
    params->alphaMode    = rnd32();
    params->fogMode      = pick(64);
    if (pick(4))
        params->fbzMode |= FBZ_RGB_WMASK;
    if (pick(3))
        params->fbzColorPath |= FBZCP_TEXTURE_ENABLED;
    if (pick(2)) { /* no test that drops pixels, so that enough triangles are visible */
        params->fbzMode &= ~(FBZ_CHROMAKEY | FBZ_STIPPLE | FBZ_ALPHA_MASK | FBZ_DEPTH_ENABLE);
        params->alphaMode &= ~1;
    }
    if (pick(2)) /* an alpha reference that clamped alphas often equal */
        params->alphaMode = (params->alphaMode & 0xffffff) | (pick(2) ? 0xff000000 : 0);

    /* Where the two differ, in the order from above. */
    params->fbzMode &= ~FBZ_DITHER_SUB;
    if ((params->fogMode & FOG_ENABLE) && !(params->fogMode & FOG_CONSTANT))
        params->fogMode |= FOG_MULT;
    if (_rgb_sel == CC_LOCALSELECT_LFB)
        params->fbzColorPath ^= CC_LOCALSELECT_LFB ^ CC_LOCALSELECT_COLOR1;
    if (depth_op == DEPTHOP_NEVER)
        params->fbzMode |= DEPTHOP_LESSTHAN << 5;
    if (alpha_func == AFUNC_NEVER)
        params->alphaMode |= AFUNC_LESSTHAN << 1;

    /* Without a defined result. */
    if (dest_afunc > AFUNC_AOMDST_ALPHA && dest_afunc != AFUNC_ACOLORBEFOREFOG)
        params->alphaMode &= ~(8 << 12);
    if (!(params->fbzColorPath & FBZCP_TEXTURE_ENABLED)) /* no texture in _rgb_sel, a_sel, cc_localselect_override, cc_mselect, cca_mselect */
        params->fbzColorPath &= ~((1 << 0) | (1 << 2) | (1 << 7) | (4 << 10) | (4 << 19));

    for (int tmu = 0; tmu < 2; tmu++) {
        params->textureMode[tmu] = rnd32();
        for (int shift = 14; shift <= 23; shift += 9) { /* tc_mselect and tca_mselect */
            if (((params->textureMode[tmu] >> shift) & 7) > TC_MSELECT_LOD_FRAC)
                params->textureMode[tmu] &= ~(4 << shift);
        }
        params->tLOD[tmu]         = rnd32() & LOD_MASK;
        params->detail_max[tmu]   = pick(256);
        params->detail_bias[tmu]  = pick(64);
        params->detail_scale[tmu] = pick(8);
    }
    if (!pick(4)) /* only the first texture unit */
        params->textureMode[0] = (params->textureMode[0] & ~TEXTUREMODE_LOCAL_MASK) | TEXTUREMODE_LOCAL;
    else if (!pick(4)) /* only the second one */
        params->textureMode[0] &= ~TEXTUREMODE_MASK;
}

/* A texture, 256 texels wide or high, with all mip levels or with every other one. */
static void
random_texture(voodoo_params_t *params, int tmu)
{
    const double mantissa = 1.0 + unit();
    const double w        = ldexp(mantissa, 22 + pick(12));
    const double start    = ldexp(w, pick(12));
    const double step     = ldexp(w, pick(8));
    const int    split    = !pick(4);
    const int    odd      = pick(2);
    const int    lod_min  = pick(2) ? 0 : pick(33);
    const int    lod_max  = pick(2) ? 32 : lod_min + pick(33 - lod_min);
    int          size[2]  = { 256, 256 };

    size[pick(2)] >>= pick(4);

    /* W keeps its sign: where it passes zero, the interpreter's LOD overflows. */
    params->tmu[tmu].startW = pick(8) ? (int64_t) w : -(int64_t) w;
    params->tmu[tmu].dWdX   = slope(w / 600.0);
    params->tmu[tmu].dWdY   = slope(w / 600.0);
    params->tmu[tmu].startS = (int64_t) (start * (unit() - 0.5));
    params->tmu[tmu].dSdX   = slope(step);
    params->tmu[tmu].dSdY   = slope(step);
    params->tmu[tmu].startT = (int64_t) (start * (unit() - 0.5));
    params->tmu[tmu].dTdX   = slope(step);
    params->tmu[tmu].dTdY   = slope(step);

    params->tLOD[tmu] = (params->tLOD[tmu] & LOD_MASK) | lod_min | (lod_max << 6) | (pick(64) << 12);
    for (int lod = 0; lod <= LOD_MAX; lod++) {
        const int level = MIN(split ? (lod & ~1) + odd : lod, LOD_MAX);

        params->tex_lod[tmu][lod]    = level;
        params->tex_w_mask[tmu][lod] = MAX(size[0] >> level, 1) - 1;
        params->tex_h_mask[tmu][lod] = MAX(size[1] >> level, 1) - 1;
    }
}

static void
random_triangle(voodoo_params_t *params)
{
    uint32_t *const start[5] = { &params->startR, &params->startG, &params->startB, &params->startA, &params->startZ };
    int32_t *const  dx[5]    = { &params->dRdX, &params->dGdX, &params->dBdX, &params->dAdX, &params->dZdX };
    int32_t *const  dy[5]    = { &params->dRdY, &params->dGdY, &params->dBdY, &params->dAdY, &params->dZdY };
    const int       fog_mask = (params->fogMode & FOG_CONSTANT) ? 0xff : 0xfe;

    /* The corners from top to bottom, in 1/16 of a pixel. The sign tells whether B is left of the edge from A to C. */
    params->vertexAx = pick(WIDTH * 16);
    params->vertexBx = pick(WIDTH * 16);
    params->vertexCx = pick(WIDTH * 16);
    params->vertexAy = pick(HEIGHT * 8);
    params->vertexBy = params->vertexAy + pick(HEIGHT * 4);
    params->vertexCy = params->vertexBy + pick(HEIGHT * 4);
    params->sign     = (params->vertexBx - params->vertexAx) * (params->vertexCy - params->vertexAy)
        < (params->vertexCx - params->vertexAx) * (params->vertexBy - params->vertexAy);

    params->clipLeft  = pick(WIDTH / 4);
    params->clipRight = WIDTH - pick(WIDTH / 4);
    params->clipHighY = HEIGHT;

    /* Colours and depth also leave their range, to be clamped. */
    for (int i = 0; i < 5; i++) {
        const double range = (i == 4) ? 65536.0 * 4096.0 : 256.0 * 4096.0;

        *start[i] = (uint32_t) (int32_t) (range * (unit() * 1.4 - 0.2));
        *dx[i]    = (int32_t) slope(range / 50.0);
        *dy[i]    = (int32_t) slope(range / 50.0);
    }
    params->startW = rnd32();
    params->startW >>= pick(18);
    if (!pick(4)) /* also below 0 and from 256 on, where the fog from W clamps or wraps */
        params->startW = (int64_t) ((unit() * 1.5 - 0.25) * 512.0 * 4294967296.0);
    if (!pick(8)) /* the two values that always clamp */
        params->startW = (pick(2) ? -1 : 256) * 4294967296LL + rnd32();
    params->dWdX   = slope(params->startW / 40.0);
    params->dWdY   = slope(params->startW / 40.0);

    params->color0      = rnd32();
    params->color1      = rnd32();
    params->zaColor     = rnd32();
    if (!pick(4)) /* the lowest depth, if it comes from the register */
        params->zaColor &= 0xffff0000;
    params->stipple     = rnd32();
    params->fogColor.r  = pick(256) & fog_mask;
    params->fogColor.g  = pick(256) & fog_mask;
    params->fogColor.b  = pick(256) & fog_mask;
    for (int i = 0; i < 64; i++) { /* with the part of dfog up to 254, see above */
        params->fogTable[i].fog  = pick(192);
        params->fogTable[i].dfog = pick(256);
    }
    params->chromaKey   = pick(2) ? 0 : params->color1 & 0xffffff;
    params->chromaKey_r = (params->chromaKey >> 16) & 0xff;
    params->chromaKey_g = (params->chromaKey >> 8) & 0xff;
    params->chromaKey_b = params->chromaKey & 0xff;

    random_texture(params, 0);
    random_texture(params, 1);
}

static void
test_recompiler(void)
{
    static voodoo_t voodoos[3]; /* one texture unit, two, two cards in SLI */
    static uint32_t texels[3 * 256 * 256];
    static uint8_t  background[FB_SIZE], fb_mem[FB_SIZE], expected[FB_SIZE];

    static voodoo_set_t set         = { .nr_cards = 2 };
    int                 visible     = 0;
    int                 differ      = 0;
    int                 interpreted = 0;

    for (size_t i = 0; i < sizeof(texels) / sizeof(texels[0]); i++)
        texels[i] = rnd32();
    for (int i = 0; i < FB_SIZE; i++)
        background[i] = (uint8_t) rnd32();
    for (int c = 0; c < 0x10000; c++) {
        rgb565[c].r = ((c >> 8) & 0xf8) | (c >> 13);
        rgb565[c].g = ((c >> 3) & 0xfc) | ((c >> 9) & 0x03);
        rgb565[c].b = ((c << 3) & 0xf8) | ((c >> 2) & 0x07);
        rgb565[c].a = 0xff;
    }
    for (int i = 0; i < 3; i++) {
        voodoos[i].fb_mem                   = fb_mem;
        voodoos[i].fb_mask                  = FB_SIZE - 1;
        voodoos[i].v_disp                   = HEIGHT;
        voodoos[i].dual_tmus                = i > 0;
        voodoos[i].bilinear_enabled         = 1;
        voodoos[i].dithersub_enabled        = 1;
        voodoos[i].texture_cache[0][0].data = texels;
        voodoos[i].texture_cache[1][0].data = texels + 256 * 128;
        voodoo_codegen_init(&voodoos[i]);
    }
    voodoos[2].set      = &set;
    voodoos[2].fbiInit1 = FBIINIT1_SLI_ENABLE;

    for (int i = 0; i < RANDOM_MODES; i++) {
        voodoo_t       *voodoo = &voodoos[pick(3)];
        voodoo_params_t params = { .row_width = ROW_BYTES, .aux_row_width = ROW_BYTES, .aux_offset = AUX_OFFSET };

        random_modes(&params);
        if (voodoo != &voodoos[2]) {
            params.col_tiled = pick(2);
            params.aux_tiled = pick(2);
        }

        /* Drawn in the same direction, the second triangle uses the code of the first one, but not its values. */
        for (int j = 0; j < TRIANGLES_PER_MODE; j++) {
            uint32_t expected_count = 0;

            random_triangle(&params);
            for (int recompiled = 0; recompiled < 2; recompiled++) {
                memcpy(fb_mem, background, FB_SIZE);
                if (params.fbzMode & FBZ_ALPHA_ENABLE) { /* alpha instead of depth, 0 to 255 */
                    for (int k = AUX_OFFSET + 1; k < FB_SIZE; k += 2)
                        fb_mem[k] = 0;
                }
                voodoo->use_recompiler = recompiled;
                voodoo->fbiPixelsIn    = 0;
                voodoo->fbiPixelsOut   = 0;
                voodoo_triangle(voodoo, &params, 0);
                if (!recompiled) {
                    memcpy(expected, fb_mem, FB_SIZE);
                    expected_count = voodoo->fbiPixelsIn;
                }
            }
            interpreted += voodoo->fbiPixelsOut != 0; /* only the interpreter counts these */
            visible += memcmp(expected, background, AUX_OFFSET) != 0;
            if ((voodoo->fbiPixelsIn != expected_count) || memcmp(expected, fb_mem, FB_SIZE)) {
                if (differ++ < 5)
                    fprintf(stderr, "mode %d differs: fbzMode %08x fbzColorPath %08x alphaMode %08x fogMode %02x textureMode %08x %08x\n", i,
                            params.fbzMode, params.fbzColorPath, params.alphaMode, params.fogMode, params.textureMode[0], params.textureMode[1]);
            }
        }
    }
    printf("recompiler: %d of %d triangles visible, %d differ\n", visible, RANDOM_MODES * TRIANGLES_PER_MODE, differ);
    CHECK(differ == 0);
    CHECK(interpreted == 0);
    CHECK(visible > RANDOM_MODES * TRIANGLES_PER_MODE / 2);
}
#endif

int
main(void)
{
    voodoo_lod_table_init();

    test_table();
    test_powers_of_two();
    test_table_edges();
    test_random_samples();
    test_lod_steps();
#ifndef NO_CODEGEN
    test_recompiler();
#endif

    printf("max |voodoo_fast_log2() - log2()| = %.3g (bound %.3g)\n", max_error_seen, FAST_LOG2_MAX_ERROR);
    if (failures) {
        fprintf(stderr, "%d failure(s)\n", failures);
        return 1;
    }
    return 0;
}
