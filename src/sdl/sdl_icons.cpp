/*
 * 86Box    A hypervisor and IBM PC system emulator that specializes in
 *          running old operating systems and software designed for IBM
 *          PC systems and compatibles from 1981 through fairly recent
 *          system designs based on the PCI bus.
 *
 *          This file is part of the 86Box distribution.
 *
 *          Icons of the SDL frontend's ImGui UI.
 *
 *          The icons are the Qt frontend's .ico files, embedded at build
 *          time. Every one holds bitmaps at a few sizes; the one closest
 *          to the wanted size is decoded and copied into a custom
 *          rectangle of the font atlas, once as it is and once grayed for
 *          the disabled look. The renderer backends upload the atlas
 *          themselves, so this works the same with SDL_Renderer and GL.
 *          The atlas may be repacked at any time, which moves the
 *          rectangles: their texture coordinates are looked up whenever
 *          an icon is drawn.
 *
 * Authors: David Hrdlička, <hrdlickadavid@outlook.com>
 *
 *          Copyright 2026 David Hrdlička.
 */
#include <algorithm>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <vector>

#include "imgui.h"

#include "sdl_icons.h"

/* An embedded .ico file. */
typedef struct {
    const unsigned char *data;
    size_t               size;
} sdl_icons_file_t;

static const sdl_icons_file_t sdl_icons_files[SDL_ICON_COUNT] = {
#define SDL_ICONS_FILE(name, data) { data, data##_size },
    SDL_ICONS_LIST(SDL_ICONS_FILE)
#undef SDL_ICONS_FILE
};

/* An icon decoded to RGBA, 4 bytes per pixel, top row first. */
typedef struct {
    int                  w;
    int                  h;
    std::vector<uint8_t> rgba;
} sdl_icons_image_t;

/* The atlas rectangles of the current context, per icon and look. */
static ImFontAtlasRectId sdl_icons_rects[SDL_ICON_COUNT][SDL_ICON_MODE_COUNT];
static ImFontAtlas      *sdl_icons_atlas = nullptr;
static int               sdl_icons_size  = 0;
static ImU32             sdl_icons_bg    = 0;

static uint16_t
sdl_icons_rd16(const uint8_t *p)
{
    return (uint16_t) (p[0] | (p[1] << 8));
}

static uint32_t
sdl_icons_rd32(const uint8_t *p)
{
    return (uint32_t) p[0] | ((uint32_t) p[1] << 8) | ((uint32_t) p[2] << 16) | ((uint32_t) p[3] << 24);
}

/* Decode one bitmap of an .ico file: an uncompressed DIB of 1, 4, 8, 24 or
 * 32 bits per pixel, with its AND mask. PNG entries are not handled. */
static bool
sdl_icons_decode_entry(const uint8_t *d, size_t len, const uint8_t *e, sdl_icons_image_t *out)
{
    const int      w      = e[0] ? e[0] : 256;
    const int      h      = e[1] ? e[1] : 256;
    const uint32_t size   = sdl_icons_rd32(e + 8);
    const uint32_t offset = sdl_icons_rd32(e + 12);

    if ((offset > len) || (size > len - offset) || (size < 40))
        return false;

    const uint8_t *bmp     = d + offset;
    const uint32_t hdr_len = sdl_icons_rd32(bmp);
    const int32_t  bmp_w   = (int32_t) sdl_icons_rd32(bmp + 4);
    const int32_t  bmp_h   = (int32_t) sdl_icons_rd32(bmp + 8);
    const int      bpp     = sdl_icons_rd16(bmp + 14);
    uint32_t       colors  = sdl_icons_rd32(bmp + 32);

    /* The height counts the mask too. */
    if ((hdr_len < 40) || (hdr_len > size) || (bmp_w != w) || (bmp_h != 2 * h) || (sdl_icons_rd32(bmp + 16) != 0))
        return false;
    if ((bpp != 1) && (bpp != 4) && (bpp != 8) && (bpp != 24) && (bpp != 32))
        return false;
    if (bpp <= 8) {
        if ((colors == 0) || (colors > (1u << bpp)))
            colors = 1u << bpp;
    } else
        colors = 0;

    /* Rows are padded to 4 bytes. */
    const size_t   palette_len = (size_t) colors * 4;
    const size_t   color_row   = (((size_t) w * bpp + 31) / 32) * 4;
    const size_t   mask_row    = (((size_t) w + 31) / 32) * 4;
    const size_t   color_len   = color_row * h;
    if (hdr_len + palette_len + color_len > size)
        return false;
    const uint8_t *palette   = bmp + hdr_len;
    const uint8_t *color     = palette + palette_len;
    const uint8_t *mask      = color + color_len;
    const bool     have_mask = (hdr_len + palette_len + color_len + mask_row * h) <= size;

    out->w = w;
    out->h = h;
    out->rgba.assign((size_t) w * h * 4, 0);

    /* Rows go bottom up, colors are BGR(A). */
    bool any_alpha = false;
    for (int y = 0; y < h; y++) {
        const uint8_t *src = color + (size_t) (h - 1 - y) * color_row;
        uint8_t       *dst = &out->rgba[(size_t) y * w * 4];

        for (int x = 0; x < w; x++) {
            const uint8_t *c;
            uint8_t        a = 255;

            if (bpp == 32) {
                c         = src + x * 4;
                a         = c[3];
                any_alpha = any_alpha || a;
            } else if (bpp == 24)
                c = src + x * 3;
            else {
                const int      per_byte = 8 / bpp;
                const int      shift    = (per_byte - 1 - (x % per_byte)) * bpp;
                const uint32_t index    = (src[x / per_byte] >> shift) & ((1u << bpp) - 1);

                c = palette + ((index < colors) ? index : 0) * 4;
            }
            dst[x * 4 + 0] = c[2];
            dst[x * 4 + 1] = c[1];
            dst[x * 4 + 2] = c[0];
            dst[x * 4 + 3] = a;
        }
    }

    /* Without alpha, or with a 32-bit bitmap that has none at all,
       transparency is the mask's. */
    if ((bpp != 32) || !any_alpha) {
        for (int y = 0; y < h; y++) {
            const uint8_t *m   = mask + (size_t) (h - 1 - y) * mask_row;
            uint8_t       *dst = &out->rgba[(size_t) y * w * 4];

            for (int x = 0; x < w; x++)
                dst[x * 4 + 3] = (have_mask && (m[x >> 3] & (0x80 >> (x & 7)))) ? 0 : 255;
        }
    }

    return true;
}

/* Decode the bitmap of an .ico file closest in size to want_px, or the next
 * closest if that one cannot be decoded. Of two as close, the larger, which
 * scales down better. */
static bool
sdl_icons_decode(const sdl_icons_file_t *file, int want_px, sdl_icons_image_t *out)
{
    const uint8_t *d   = file->data;
    const size_t   len = file->size;

    if ((len < 6) || (sdl_icons_rd16(d) != 0) || (sdl_icons_rd16(d + 2) != 1))
        return false;

    const int count = sdl_icons_rd16(d + 4);
    if (len < (size_t) (6 + count * 16))
        return false;

    std::vector<int> order;
    for (int i = 0; i < count; i++)
        order.push_back(i);
    std::stable_sort(order.begin(), order.end(), [d, want_px](int a, int b) {
        const int wa = d[6 + a * 16] ? d[6 + a * 16] : 256;
        const int wb = d[6 + b * 16] ? d[6 + b * 16] : 256;
        const int da = std::abs(wa - want_px);
        const int db = std::abs(wb - want_px);
        return (da != db) ? (da < db) : (wa > wb);
    });

    for (int i : order) {
        if (sdl_icons_decode_entry(d, len, d + 6 + i * 16, out))
            return true;
    }
    return false;
}

/* Gray an image the way Qt makes the disabled look of an icon
 * (QCommonStyle::generatedIconPixmap): the gray level indexes a ramp that
 * runs from black through the background color to white, shifted for
 * contrast with the background. */
static void
sdl_icons_make_disabled(sdl_icons_image_t *img, ImU32 bg)
{
    const int red   = (int) ((bg >> IM_COL32_R_SHIFT) & 0xff);
    const int green = (int) ((bg >> IM_COL32_G_SHIFT) & 0xff);
    const int blue  = (int) ((bg >> IM_COL32_B_SHIFT) & 0xff);
    uint8_t   reds[256];
    uint8_t   greens[256];
    uint8_t   blues[256];

    for (int i = 0; i < 128; i++) {
        reds[i]         = (uint8_t) ((red * (i << 1)) >> 8);
        greens[i]       = (uint8_t) ((green * (i << 1)) >> 8);
        blues[i]        = (uint8_t) ((blue * (i << 1)) >> 8);
        reds[i + 128]   = (uint8_t) std::min(red + (i << 1), 255);
        greens[i + 128] = (uint8_t) std::min(green + (i << 1), 255);
        blues[i + 128]  = (uint8_t) std::min(blue + (i << 1), 255);
    }

    int       intensity = (77 * red + 150 * green + 28 * blue) / 255;
    const int factor    = 191;
    if (((red - factor > green) && (red - factor > blue)) || ((green - factor > red) && (green - factor > blue))
        || ((blue - factor > red) && (blue - factor > green)))
        intensity = std::min(255, intensity + 91);
    else if (intensity <= 128)
        intensity -= 51;

    for (size_t i = 0; i < img->rgba.size(); i += 4) {
        uint8_t  *p    = &img->rgba[i];
        const int gray = (p[0] * 11 + p[1] * 16 + p[2] * 5) / 32;
        const int ci   = std::min(std::max(gray / 3 + (130 - intensity / 3), 0), 255);

        p[0] = reds[ci];
        p[1] = greens[ci];
        p[2] = blues[ci];
    }
}

/* Copy an image into a new atlas rectangle. */
static ImFontAtlasRectId
sdl_icons_pack(ImFontAtlas *atlas, const sdl_icons_image_t *img)
{
    ImFontAtlasRect   r;
    ImFontAtlasRectId id = atlas->AddCustomRect(img->w, img->h, &r);

    if (id == ImFontAtlasRectId_Invalid)
        return id;

    /* The rectangle is valid for the texture as it is now. */
    ImTextureData *tex = atlas->TexData;
    for (int y = 0; y < img->h; y++)
        std::memcpy(tex->GetPixelsAt(r.x, r.y + y), &img->rgba[(size_t) y * img->w * 4], (size_t) img->w * 4);

    return id;
}

static void
sdl_icons_remove_all(void)
{
    for (int i = 0; i < SDL_ICON_COUNT; i++) {
        for (int m = 0; m < SDL_ICON_MODE_COUNT; m++) {
            if ((sdl_icons_atlas != nullptr) && (sdl_icons_rects[i][m] != ImFontAtlasRectId_Invalid))
                sdl_icons_atlas->RemoveCustomRect(sdl_icons_rects[i][m]);
            sdl_icons_rects[i][m] = ImFontAtlasRectId_Invalid;
        }
    }
}

bool
sdl_icons_load(int size_px, ImU32 bg)
{
    ImFontAtlas *atlas = ImGui::GetIO().Fonts;

    if ((atlas == sdl_icons_atlas) && (size_px == sdl_icons_size) && (bg == sdl_icons_bg))
        return sdl_icons_size > 0;

    /* The pixels are copied as RGBA. */
    if (atlas->TexData->Format != ImTextureFormat_RGBA32)
        return false;

    /* Rectangles in another atlas are not this one's to remove. */
    if (atlas != sdl_icons_atlas)
        sdl_icons_atlas = nullptr;
    sdl_icons_remove_all();

    sdl_icons_atlas = atlas;
    sdl_icons_size  = size_px;
    sdl_icons_bg    = bg;

    atlas->TexPixelsUseColors = true;
    for (int i = 0; i < SDL_ICON_COUNT; i++) {
        sdl_icons_image_t img;

        if (!sdl_icons_decode(&sdl_icons_files[i], size_px, &img))
            continue;
        sdl_icons_rects[i][SDL_ICON_NORMAL] = sdl_icons_pack(atlas, &img);
        sdl_icons_make_disabled(&img, bg);
        sdl_icons_rects[i][SDL_ICON_DISABLED] = sdl_icons_pack(atlas, &img);
    }

    return true;
}

void
sdl_icons_unload(void)
{
    /* The atlas goes with its context; nothing to remove from it. */
    sdl_icons_atlas = nullptr;
    sdl_icons_size  = 0;
    sdl_icons_bg    = 0;
    sdl_icons_remove_all();
}

void
sdl_icons_draw(ImDrawList *draw, sdl_icon_t icon, sdl_icon_mode_t mode, const ImVec2 &p0, const ImVec2 &p1)
{
    ImFontAtlasRect r;

    if ((sdl_icons_atlas == nullptr) || (icon < 0) || (icon >= SDL_ICON_COUNT))
        return;
    if (!sdl_icons_atlas->GetCustomRect(sdl_icons_rects[icon][mode], &r))
        return;

    draw->AddImage(sdl_icons_atlas->TexRef, p0, p1, r.uv0, r.uv1);
}
