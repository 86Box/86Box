/* SPDX-License-Identifier: GPL-2.0-or-later
 * Built-in 720-pixel video sources based on the Beige colour bars and raw input.
 * Copyright 2026 Xeon3D.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <86box/plat.h>
#include <86box/vid_video_input.h>

#define NATIVE_WIDTH ((int) VIDEO_INPUT_RAW_WIDTH)
#define RAW_FILE_MAX (64L << 20)

typedef struct pattern_frame_t {
    size_t   refs;
    uint64_t sequence;
    uint8_t  pixels[];
} pattern_frame_t;

typedef struct native_source_t {
    int              height;
    video_input_standard_t standard;
    bool             is_50hz;
    bool             started;
    uint64_t         start_us;
    uint64_t         last_us;
    uint8_t         *raw;
    size_t           raw_frames;
    pattern_frame_t *pattern;
    bool             plain; /* a plain field of one colour in place of the bars */
    uint8_t          plain_yuv[3];
} native_source_t;

/* BT.601 studio range from R'G'B' 0-255. */
static void
rgb_to_yuv(int r, int g, int b, uint8_t *y, uint8_t *u, uint8_t *v)
{
    *y = (uint8_t) (16 + ((67316 * r + 132154 * g + 25665 * b + 131072) >> 18));
    *u = (uint8_t) (128 + ((-38856 * r - 76283 * g + 115139 * b + 131072) >> 18));
    *v = (uint8_t) (128 + ((115139 * r - 96414 * g - 18725 * b + 131072) >> 18));
}

static void
fill_uyvy(uint8_t *line, int x0, int x1, uint8_t y, uint8_t u, uint8_t v)
{
    for (int x = x0 & ~1; x < x1; x += 2) {
        line[x * 2]     = u;
        line[x * 2 + 1] = y;
        line[x * 2 + 2] = v;
        line[x * 2 + 3] = y;
    }
}

static void
draw_bars(native_source_t *source, uint8_t *pixels, uint64_t sequence)
{
    /* 75% bars: white, yellow, cyan, green, magenta, red, blue */
    static const uint8_t bars[7][3] = {
        { 191, 191, 191 }, { 191, 191, 0 }, { 0, 191, 191 }, { 0, 191, 0 },
        { 191, 0, 191 },   { 191, 0, 0 },   { 0, 0, 191 }
    };
    const int stride = NATIVE_WIDTH * 2;
    const int bar_h  = (source->height * 2) / 3;
    const int box    = source->height / 6;
    const int span   = NATIVE_WIDTH - box;
    int       pos    = (int) ((sequence * 8) % (uint32_t) (span * 2));
    uint8_t   y, u, v;

    if (pos > span)
        pos = span * 2 - pos;
    pos &= ~1;

    for (int l = 0; l < source->height; l++) {
        uint8_t *line = pixels + l * stride;

        if (l < bar_h && source->plain)
            fill_uyvy(line, 0, NATIVE_WIDTH, source->plain_yuv[0], source->plain_yuv[1], source->plain_yuv[2]);
        else if (l < bar_h) {
            for (int b = 0; b < 7; b++) {
                rgb_to_yuv(bars[b][0], bars[b][1], bars[b][2], &y, &u, &v);
                fill_uyvy(line, (NATIVE_WIDTH * b) / 7, (NATIVE_WIDTH * (b + 1)) / 7, y, u, v);
            }
        } else {
            /* a grey ramp, black to white, with the box on it */
            for (int x = 0; x < NATIVE_WIDTH; x += 2) {
                const uint8_t g = (uint8_t) (16 + (x * 219) / NATIVE_WIDTH);

                fill_uyvy(line, x, x + 2, g, 128, 128);
            }
            if ((l >= (bar_h + (source->height - bar_h - box) / 2)) && (l < (bar_h + (source->height - bar_h + box) / 2))) {
                fill_uyvy(line, pos, pos + box, 235, 128, 128);
                fill_uyvy(line, pos + 4, pos + box - 4, 41, 240, 110); /* blue inside */
            }
        }
    }
}


static FILE *
open_raw(const video_input_config_t *cfg, size_t *frames, char *err, size_t err_size)
{
    const int    height = video_input_standard_is_50hz(cfg->standard) ? VIDEO_INPUT_PAL_HEIGHT : VIDEO_INPUT_NTSC_HEIGHT;
    const size_t size   = NATIVE_WIDTH * height * 2u;
    FILE        *fp     = (cfg->file_path && *cfg->file_path) ? plat_fopen(cfg->file_path, "rb") : NULL;

    if (!fp) {
        snprintf(err, err_size, "Select a readable raw YUYV file.");
        return NULL;
    }

    const long len = fseek(fp, 0, SEEK_END) == 0 ? ftell(fp) : -1;
    if (len <= 0 || len > RAW_FILE_MAX || (size_t) len % size || fseek(fp, 0, SEEK_SET) != 0) {
        snprintf(err, err_size, "Use whole 720 x %d YUYV frames in a file up to 64 MiB.", height);
        fclose(fp);
        return NULL;
    }

    *frames = (size_t) len / size;
    return fp;
}

static bool
native_validate(const video_input_config_t *cfg, char *err, size_t err_size)
{
    if (cfg->mode == VIDEO_INPUT_PATTERN)
        return true;

    size_t frames;
    FILE *fp = open_raw(cfg, &frames, err, err_size);
    if (!fp)
        return false;

    fclose(fp);
    return true;
}

static void *
native_open(const video_input_config_t *cfg, char *err, size_t err_size)
{
    native_source_t *source = calloc(1, sizeof(*source));
    if (!source)
        return NULL;

    source->standard = cfg->standard;
    source->is_50hz  = video_input_standard_is_50hz(cfg->standard);
    source->height   = source->is_50hz ? VIDEO_INPUT_PAL_HEIGHT : VIDEO_INPUT_NTSC_HEIGHT;

    /* A TV station's test pattern can have its own colour: "#RRGGBB". */
    unsigned rgb;
    char     end;
    if (cfg->mode == VIDEO_INPUT_PATTERN && cfg->image_path && cfg->image_path[0] == '#' &&
        sscanf(cfg->image_path + 1, "%6x%c", &rgb, &end) == 1 && strlen(cfg->image_path) == 7) {
        source->plain = true;
        rgb_to_yuv((rgb >> 16) & 0xff, (rgb >> 8) & 0xff, rgb & 0xff,
                   &source->plain_yuv[0], &source->plain_yuv[1], &source->plain_yuv[2]);
    }

    if (cfg->mode == VIDEO_INPUT_RAW) {
        FILE *fp = open_raw(cfg, &source->raw_frames, err, err_size);
        if (!fp) {
            free(source);
            return NULL;
        }

        const size_t size = NATIVE_WIDTH * source->height * 2u * source->raw_frames;
        source->raw       = malloc(size);
        const bool ok     = source->raw && fread(source->raw, 1, size, fp) == size;
        fclose(fp);
        if (!ok) {
            snprintf(err, err_size, "Could not read the raw YUYV file.");
            free(source->raw);
            free(source);
            return NULL;
        }

        /* Swap each word once to publish UYVY to all consumers. */
        for (size_t i = 0; i < size; i += 2) {
            const uint8_t y = source->raw[i];
            source->raw[i] = source->raw[i + 1];
            source->raw[i + 1] = y;
        }
    }
    return source;
}

static void
native_release(void *ctx, void *ref)
{
    if (ref && ref != ctx) {
        pattern_frame_t *pattern = ref;
        if (--pattern->refs == 0)
            free(pattern);
    }
}

static void
native_close(void *ctx)
{
    native_source_t *source = ctx;
    native_release(ctx, source->pattern);
    free(source->raw);
    free(source);
}

static bool
native_has_signal(void *ctx)
{
    return ctx != NULL;
}

static bool
native_frame(native_source_t *source, uint64_t sequence, video_input_frame_t *out, void **ref)
{
    const size_t size = NATIVE_WIDTH * source->height * 2u;
    const uint8_t *pixels;

    if (source->raw) {
        pixels = source->raw + (sequence % source->raw_frames) * size;
        *ref   = source;
    } else {
        pattern_frame_t *pattern = source->pattern;
        if (!pattern || pattern->sequence != sequence) {
            pattern = malloc(sizeof(*pattern) + size);
            if (!pattern)
                return false;
            pattern->refs     = 1;
            pattern->sequence = sequence;
            draw_bars(source, pattern->pixels, sequence);
            native_release(source, source->pattern);
            source->pattern = pattern;
        }
        pattern->refs++;
        pixels = pattern->pixels;
        *ref   = pattern;
    }

    *out = (video_input_frame_t) {
        .data       = pixels,
        .width      = NATIVE_WIDTH,
        .height     = source->height,
        .stride     = NATIVE_WIDTH * 2,
        .standard   = source->standard,
        .has_signal = true,
        .sequence   = sequence,
    };
    return true;
}

static bool
native_peek(void *ctx, video_input_frame_t *out, void **ref)
{
    native_source_t *source = ctx;
    const uint64_t elapsed = source->last_us - source->start_us;
    return native_frame(source, source->is_50hz ? elapsed / 40000u : elapsed * 3u / 100100u, out, ref);
}

static bool
native_acquire(void *ctx, uint64_t now, video_input_frame_t *out, void **ref)
{
    native_source_t *source = ctx;
    if (!source->started || now < source->last_us) {
        source->start_us = now;
        source->started  = true;
    }
    source->last_us = now;
    return native_peek(ctx, out, ref);
}

const video_input_host_ops_t *
video_input_native_ops(int mode)
{
    static const video_input_host_ops_t ops = {
        .open          = native_open,
        .close         = native_close,
        .has_signal    = native_has_signal,
        .acquire_frame = native_acquire,
        .release_frame = native_release,
        .validate      = native_validate,
        .peek_frame    = native_peek,
    };

    return (mode == VIDEO_INPUT_PATTERN || mode == VIDEO_INPUT_RAW) ? &ops : NULL;
}
