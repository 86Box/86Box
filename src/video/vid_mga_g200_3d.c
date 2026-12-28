/*
 * 86Box    A hypervisor and IBM PC system emulator that specializes in
 *          running old operating systems and software designed for IBM
 *          PC systems and compatibles from 1981 through fairly recent
 *          system designs based on the PCI bus.
 *
 *          This file is part of the 86Box distribution.
 *
 *          Matrox MGA-G200 3D rasterizer (texture mapping, MIP-mapping,
 *          AGP textures, alpha blending, specular lighting, and fog).
 *
 * Authors: Sarah Walker, <https://pcem-emulator.co.uk/>
 *          86Box contributors.
 */
#include <math.h>
#include <stdbool.h>
#include <stdint.h>
#include <string.h>
#include <86box/86box.h>
#include <86box/video.h>
#include "vid_mga.h"

static inline int
clamp_u8(int v)
{
    if (v < 0)
        return 0;
    if (v > 255)
        return 255;
    return v;
}

static inline int32_t
sign_extend_24(uint32_t v)
{
    return (v & 0x800000) ? (int32_t) (v | 0xff000000u) : (int32_t) (v & 0x00ffffffu);
}

/* Fast byte/word/dword read from a texture surface (VRAM or PCI/AGP SysMem
   with a 4 KB page pointer cache via agpgart_bus_ptr). */
static inline uint8_t
tex_read_b(mystique_t *mystique, uint32_t base_addr, int is_sysmem, uint32_t byte_off)
{
    if (!is_sysmem)
        return mystique->svga.vram[(base_addr + byte_off) & mystique->vram_mask];

    const uint32_t phys = base_addr + byte_off;
    const uint32_t page = phys & ~0xfffu;

    if (mystique->dwgreg.tex_cache_page != page) {
        mystique->dwgreg.tex_cache_page = page;
        mystique->dwgreg.tex_cache_ptr  = agpgart_bus_ptr(page, 0x1000);
    }
    if (mystique->dwgreg.tex_cache_ptr != NULL)
        return mystique->dwgreg.tex_cache_ptr[phys & 0xfffu];

    uint8_t val = 0;
    dma_bm_read(phys, &val, 1, 1);
    return val;
}

static inline uint16_t
tex_read_w(mystique_t *mystique, uint32_t base_addr, int is_sysmem, uint32_t byte_off)
{
    if (!is_sysmem) {
        uint16_t val;
        memcpy(&val, &mystique->svga.vram[(base_addr + byte_off) & mystique->vram_mask], sizeof(val));
        return val;
    }

    const uint32_t phys = base_addr + byte_off;
    const uint32_t page = phys & ~0xfffu;

    if ((phys & 0xfffu) <= 0xffeu) {
        if (mystique->dwgreg.tex_cache_page != page) {
            mystique->dwgreg.tex_cache_page = page;
            mystique->dwgreg.tex_cache_ptr  = agpgart_bus_ptr(page, 0x1000);
        }
        if (mystique->dwgreg.tex_cache_ptr != NULL) {
            uint16_t val;
            memcpy(&val, &mystique->dwgreg.tex_cache_ptr[phys & 0xfffu], sizeof(val));
            return val;
        }
    }

    uint16_t val = 0;
    dma_bm_read(phys, (uint8_t *) &val, 2, 2);
    return val;
}

static inline uint32_t
tex_read_l(mystique_t *mystique, uint32_t base_addr, int is_sysmem, uint32_t byte_off)
{
    if (!is_sysmem) {
        uint32_t val;
        memcpy(&val, &mystique->svga.vram[(base_addr + byte_off) & mystique->vram_mask], sizeof(val));
        return val;
    }

    const uint32_t phys = base_addr + byte_off;
    const uint32_t page = phys & ~0xfffu;

    if ((phys & 0xfffu) <= 0xffcu) {
        if (mystique->dwgreg.tex_cache_page != page) {
            mystique->dwgreg.tex_cache_page = page;
            mystique->dwgreg.tex_cache_ptr  = agpgart_bus_ptr(page, 0x1000);
        }
        if (mystique->dwgreg.tex_cache_ptr != NULL) {
            uint32_t val;
            memcpy(&val, &mystique->dwgreg.tex_cache_ptr[phys & 0xfffu], sizeof(val));
            return val;
        }
    }

    uint32_t val = 0;
    dma_bm_read(phys, (uint8_t *) &val, 4, 4);
    return val;
}

static inline void
yuv422_to_rgb(int y, int u, int v, int *r, int *g, int *b)
{
    const int c = (298 * (y - 16)) >> 8;
    const int d = u - 128;
    const int e = v - 128;

    *r = clamp_u8(c + ((409 * e) >> 8));
    *g = clamp_u8(c - ((100 * d + 208 * e) >> 8));
    *b = clamp_u8(c + ((516 * d) >> 8));
}

static uint32_t
g200_texel_fetch(mystique_t *mystique, int mip_level, int s, int t, int tex_pitch,
                 int w_mask, int h_mask, int *tex_r, int *tex_g, int *tex_b, int *tex_a, int *atransp)
{
    const uint32_t texctl     = mystique->dwgreg.texctl;
    const uint32_t texctl2    = mystique->dwgreg.texctl2;
    const uint32_t palsel     = texctl & TEXCTL_PALSEL_MASK;
    const int      is_sysmem  = !!(mystique->dwgreg.texorg & MGA_ORG_SYSMEM);
    const uint32_t raw_org    = (mip_level == 0) ? mystique->dwgreg.texorg : mystique->dwgreg.texorg_mip[mip_level - 1];
    const uint32_t base_addr  = raw_org & MGA_TEXORG_ADDR_MASK;
    int            out_of_bnd = 0;
    uint32_t       src        = 0;

    if (texctl & TEXCTL_CLAMPU) {
        if (s < 0) {
            s          = 0;
            out_of_bnd = 1;
        } else if (s > w_mask) {
            s          = w_mask;
            out_of_bnd = 1;
        }
    } else
        s &= w_mask;

    if (texctl & TEXCTL_CLAMPV) {
        if (t < 0) {
            t          = 0;
            out_of_bnd = 1;
        } else if (t > h_mask) {
            t          = h_mask;
            out_of_bnd = 1;
        }
    } else
        t &= h_mask;

    if (out_of_bnd && (texctl2 & TEXCTL2_BORDEREN)) {
        const uint32_t bc = mystique->dwgreg.texbordercol;
        *tex_a            = (bc >> 24) & 0xff;
        *tex_r            = (bc >> 16) & 0xff;
        *tex_g            = (bc >> 8) & 0xff;
        *tex_b            = bc & 0xff;
        if (atransp)
            *atransp = 0;
        return bc;
    }

    *tex_a = 255;
    if (atransp)
        *atransp = 0;

    switch (texctl & TEXCTL_TEXFORMAT_MASK) {
        case TEXCTL_TEXFORMAT_TW4:
            src = tex_read_b(mystique, base_addr, is_sysmem, ((uint32_t) (t * tex_pitch + s)) >> 1);
            if (s & 1)
                src >>= 4;
            else
                src &= 0xf;
            *tex_r = mystique->lut[src | palsel].r;
            *tex_g = mystique->lut[src | palsel].g;
            *tex_b = mystique->lut[src | palsel].b;
            break;

        case TEXCTL_TEXFORMAT_TW8:
            src    = tex_read_b(mystique, base_addr, is_sysmem, (uint32_t) (t * tex_pitch + s));
            *tex_r = mystique->lut[src].r;
            *tex_g = mystique->lut[src].g;
            *tex_b = mystique->lut[src].b;
            break;

        case TEXCTL_TEXFORMAT_TW15:
            src    = tex_read_w(mystique, base_addr, is_sysmem, (uint32_t) (t * tex_pitch + s) * 2);
            *tex_r = ((src >> 10) & 0x1f) << 3;
            *tex_g = ((src >> 5) & 0x1f) << 3;
            *tex_b = (src & 0x1f) << 3;
            *tex_a = (src & 0x8000) ? 255 : 0;
            if (atransp)
                *atransp = (((src >> 15) & mystique->dwgreg.ta_mask) == mystique->dwgreg.ta_key);
            break;

        case TEXCTL_TEXFORMAT_TW16:
            src    = tex_read_w(mystique, base_addr, is_sysmem, (uint32_t) (t * tex_pitch + s) * 2);
            *tex_r = ((src >> 11) & 0x1f) << 3;
            *tex_g = ((src >> 5) & 0x3f) << 2;
            *tex_b = (src & 0x1f) << 3;
            break;

        case TEXCTL_TEXFORMAT_TW12:
            src    = tex_read_w(mystique, base_addr, is_sysmem, (uint32_t) (t * tex_pitch + s) * 2);
            *tex_r = ((src >> 8) & 0xf) * 17;
            *tex_g = ((src >> 4) & 0xf) * 17;
            *tex_b = (src & 0xf) * 17;
            *tex_a = ((src >> 12) & 0xf) * 17;
            if (atransp) {
                if (texctl & TEXCTL_AZEROEXTEND) {
                    *atransp = (((src >> 12) & 0xf) & mystique->dwgreg.ta_mask) == mystique->dwgreg.ta_key;
                } else {
                    uint8_t ta_mask = mystique->dwgreg.ta_mask ? 0xf : 0x0;
                    uint8_t ta_key  = mystique->dwgreg.ta_key ? 0xf : 0x0;
                    *atransp        = (((src >> 12) & 0xf) & ta_mask) == ta_key;
                }
            }
            break;

        case TEXCTL_TEXFORMAT_TW32:
            src    = tex_read_l(mystique, base_addr, is_sysmem, (uint32_t) (t * tex_pitch + s) * 4);
            *tex_a = (src >> 24) & 0xff;
            *tex_r = (src >> 16) & 0xff;
            *tex_g = (src >> 8) & 0xff;
            *tex_b = src & 0xff;
            break;

        case TEXCTL_TEXFORMAT_TW8A:
            src    = tex_read_b(mystique, base_addr, is_sysmem, (uint32_t) (t * tex_pitch + s));
            *tex_a = src;
            *tex_r = (mystique->dwgreg.fcol >> 16) & 0xff;
            *tex_g = (mystique->dwgreg.fcol >> 8) & 0xff;
            *tex_b = mystique->dwgreg.fcol & 0xff;
            break;

        case TEXCTL_TEXFORMAT_TW8AL:
            src    = tex_read_b(mystique, base_addr, is_sysmem, (uint32_t) (t * tex_pitch + s));
            *tex_a = ((src >> 4) & 0xf) * 17;
            *tex_r = *tex_g = *tex_b = (src & 0xf) * 17;
            break;

        case TEXCTL_TEXFORMAT_TW422:
        case TEXCTL_TEXFORMAT_TW422UYVY: {
            const uint32_t pair_off = (uint32_t) ((t * tex_pitch) + (s & ~1)) * 2;
            const uint32_t yuv      = tex_read_l(mystique, base_addr, is_sysmem, pair_off);
            int            y, u, v;
            if ((texctl & TEXCTL_TEXFORMAT_MASK) == TEXCTL_TEXFORMAT_TW422UYVY) {
                u = yuv & 0xff;
                y = (s & 1) ? ((yuv >> 24) & 0xff) : ((yuv >> 8) & 0xff);
                v = (yuv >> 16) & 0xff;
            } else {
                /* G200 TW422 (YUY2/VYUY packed 4:2:2) */
                y = (s & 1) ? ((yuv >> 16) & 0xff) : (yuv & 0xff);
                u = (yuv >> 8) & 0xff;
                v = (yuv >> 24) & 0xff;
            }
            yuv422_to_rgb(y, u, v, tex_r, tex_g, tex_b);
            src = (s & 1) ? (yuv >> 16) : (yuv & 0xffff);
            break;
        }

        default:
            mystique_unsupported("G200 unknown texture format %i\n", texctl & TEXCTL_TEXFORMAT_MASK);
            if (atransp)
                *atransp = 1;
            break;
    }

    return src;
}

static void
g200_sample_level(mystique_t *mystique, int mip_level, double u, double v, int base_pitch,
                  int base_w_mask, int base_h_mask, int filter_mode, int filter_alpha,
                  int *out_r, int *out_g, int *out_b, int *out_a, int *atransp, int *ctransp)
{
    const int    w_mask    = (base_w_mask >> mip_level) ? (base_w_mask >> mip_level) : 0;
    const int    h_mask    = (base_h_mask >> mip_level) ? (base_h_mask >> mip_level) : 0;
    const int    tex_pitch = (base_pitch >> mip_level) ? (base_pitch >> mip_level) : 1;
    const double su        = u / (double) (1 << mip_level);
    const double tv        = v / (double) (1 << mip_level);
    const int    s0        = (int) floor(su);
    const int    t0        = (int) floor(tv);
    double       sf        = su - (double) s0;
    double       tf        = tv - (double) t0;

    uint32_t raw00 = g200_texel_fetch(mystique, mip_level, s0, t0, tex_pitch, w_mask, h_mask,
                                      out_r, out_g, out_b, out_a, atransp);

    if (ctransp) {
        const uint32_t tformat = mystique->dwgreg.texctl & TEXCTL_TEXFORMAT_MASK;
        if (tformat == TEXCTL_TEXFORMAT_TW32) {
            const uint32_t key  = (mystique->dwgreg.textrans & 0xffffu) | ((mystique->dwgreg.textranshigh & 0xffffu) << 16);
            const uint32_t mask = (mystique->dwgreg.textrans >> 16) | (mystique->dwgreg.textranshigh & 0xffff0000u);
            *ctransp            = ((raw00 & mask) == key);
        } else {
            const uint16_t tckey  = mystique->dwgreg.textrans & TEXTRANS_TCKEY_MASK;
            const uint16_t tkmask = (mystique->dwgreg.textrans & TEXTRANS_TKMASK_MASK) >> TEXTRANS_TKMASK_SHIFT;
            *ctransp              = (((uint16_t) raw00 & tkmask) == tckey);
        }
    }

    if (filter_mode == TEXFILTER_MIN_NRST || filter_mode == TEXFILTER_MIN_MM1S)
        return;

    if (filter_mode == TEXFILTER_MIN_CNST) {
        sf = 0.25;
        tf = 0.25;
    }

    /* True 4-tap bilinear filtering */
    int r10 = 0, g10 = 0, b10 = 0, a10 = 255;
    int r01 = 0, g01 = 0, b01 = 0, a01 = 255;
    int r11 = 0, g11 = 0, b11 = 0, a11 = 255;

    g200_texel_fetch(mystique, mip_level, s0 + 1, t0, tex_pitch, w_mask, h_mask, &r10, &g10, &b10, &a10, NULL);
    g200_texel_fetch(mystique, mip_level, s0, t0 + 1, tex_pitch, w_mask, h_mask, &r01, &g01, &b01, &a01, NULL);
    g200_texel_fetch(mystique, mip_level, s0 + 1, t0 + 1, tex_pitch, w_mask, h_mask, &r11, &g11, &b11, &a11, NULL);

    const double w00 = (1.0 - sf) * (1.0 - tf);
    const double w10 = sf * (1.0 - tf);
    const double w01 = (1.0 - sf) * tf;
    const double w11 = sf * tf;

    *out_r = clamp_u8((int) (*out_r * w00 + r10 * w10 + r01 * w01 + r11 * w11 + 0.5));
    *out_g = clamp_u8((int) (*out_g * w00 + g10 * w10 + g01 * w01 + g11 * w11 + 0.5));
    *out_b = clamp_u8((int) (*out_b * w00 + b10 * w10 + b01 * w01 + b11 * w11 + 0.5));
    if (filter_alpha)
        *out_a = clamp_u8((int) (*out_a * w00 + a10 * w10 + a01 * w01 + a11 * w11 + 0.5));
}

static int
g200_texture_read(mystique_t *mystique, int *tex_r, int *tex_g, int *tex_b, int *atransp, int *tex_a)
{
    const uint32_t texctl     = mystique->dwgreg.texctl;
    const uint32_t texfilter  = mystique->dwgreg.texfilter;
    const int      base_wmask = (int) ((mystique->dwgreg.texwidth & TEXWIDTH_TWMASK_MASK) >> TEXWIDTH_TWMASK_SHIFT);
    const int      base_hmask = (int) ((mystique->dwgreg.texheight & TEXHEIGHT_THMASK_MASK) >> TEXHEIGHT_THMASK_SHIFT);
    const int      s_shift    = 20 - (int) (mystique->dwgreg.texwidth & TEXWIDTH_TW_MASK);
    const int      t_shift    = 20 - (int) (mystique->dwgreg.texheight & TEXHEIGHT_TH_MASK);
    int            base_pitch = 1 << (3 + ((texctl & TEXCTL_TPITCH_MASK) >> TEXCTL_TPITCH_SHIFT));
    double         u, v;
    double         lod_step   = 0.0;

    if (texctl & TEXCTL_TPITCHLIN) {
        base_pitch = (int) ((texctl & TEXCTL_TPITCHEXT_MASK) >> 9);
        if (base_pitch == 0)
            base_pitch = 2048;
    }

    const double s_scale = (s_shift >= 0) ? (1.0 / (double) (1 << s_shift)) : (double) (1 << (-s_shift));
    const double t_scale = (t_shift >= 0) ? (1.0 / (double) (1 << t_shift)) : (double) (1 << (-t_shift));

    if (texctl & TEXCTL_NPCEN) {
        u = (double) (int32_t) mystique->dwgreg.tmr[6] * s_scale;
        v = (double) (int32_t) mystique->dwgreg.tmr[7] * t_scale;
        const double dudx = fabs((double) (int32_t) mystique->dwgreg.tmr[0] * s_scale);
        const double dvdx = fabs((double) (int32_t) mystique->dwgreg.tmr[2] * t_scale);
        const double dudy = fabs((double) (int32_t) mystique->dwgreg.tmr[1] * s_scale);
        const double dvdy = fabs((double) (int32_t) mystique->dwgreg.tmr[3] * t_scale);
        const double sx   = dudx * dudx + dvdx * dvdx;
        const double sy   = dudy * dudy + dvdy * dvdy;
        lod_step          = (texfilter & TEXFILTER_AVGSTRIDE) ? (0.5 * (sx + sy)) : ((sx > sy) ? sx : sy);
    } else {
        const double q = (double) (int32_t) mystique->dwgreg.tmr[8] * (1.0 / 65536.0);
        const double inv_q = (q != 0.0) ? (1.0 / q) : 0.0;
        const double s_val = (double) (int32_t) mystique->dwgreg.tmr[6] * s_scale;
        const double t_val = (double) (int32_t) mystique->dwgreg.tmr[7] * t_scale;
        u = s_val * inv_q;
        v = t_val * inv_q;

        if (texfilter != 0 && q != 0.0) {
            const double dsdx = (double) (int32_t) mystique->dwgreg.tmr[0] * s_scale;
            const double dtdx = (double) (int32_t) mystique->dwgreg.tmr[2] * t_scale;
            const double dqdx = (double) (int32_t) mystique->dwgreg.tmr[4] * (1.0 / 65536.0);
            const double dsdy = (double) (int32_t) mystique->dwgreg.tmr[1] * s_scale;
            const double dtdy = (double) (int32_t) mystique->dwgreg.tmr[3] * t_scale;
            const double dqdy = (double) (int32_t) mystique->dwgreg.tmr[5] * (1.0 / 65536.0);
            const double dudx = (dsdx - u * dqdx) * inv_q;
            const double dvdx = (dtdx - v * dqdx) * inv_q;
            const double dudy = (dsdy - u * dqdy) * inv_q;
            const double dvdy = (dtdy - v * dqdy) * inv_q;
            const double sx   = dudx * dudx + dvdx * dvdx;
            const double sy   = dudy * dudy + dvdy * dvdy;
            lod_step          = (texfilter & TEXFILTER_AVGSTRIDE) ? (0.5 * (sx + sy)) : ((sx > sy) ? sx : sy);
        }
    }

    const double fthres      = (double) ((texfilter & TEXFILTER_FTHRES_MASK) >> TEXFILTER_FTHRES_SHIFT) / 16.0;
    const int    minfilter   = (int) (texfilter & TEXFILTER_MIN_MASK);
    const int    magfilter   = (int) ((texfilter & TEXFILTER_MAG_MASK) >> TEXFILTER_MAG_SHIFT);
    const int    filteralpha = !!(texfilter & TEXFILTER_FILTERALPHA);
    const int    max_map     = (int) ((texfilter & TEXFILTER_MAPNB_MASK) >> TEXFILTER_MAPNB_SHIFT);
    const int    minify      = (lod_step > fthres);
    const int    active_flt  = minify ? minfilter : magfilter;
    int          ctransp     = 0;

    if (minify && max_map > 0 && active_flt >= TEXFILTER_MIN_MM1S) {
        double lod = (lod_step > 0.0) ? (0.5 * log2(lod_step)) : 0.0;
        if (lod < 0.0)
            lod = 0.0;
        const int clamped_max = (max_map > 4) ? 4 : max_map;
        if (lod > (double) clamped_max)
            lod = (double) clamped_max;

        const int    lvl0 = (int) floor(lod);
        const int    lvl1 = (lvl0 < clamped_max) ? (lvl0 + 1) : clamped_max;
        const double frac = lod - (double) lvl0;
        const int    sub_flt = (active_flt == TEXFILTER_MIN_MM1S || active_flt == TEXFILTER_MIN_MM2S)
                                   ? TEXFILTER_MIN_NRST
                                   : TEXFILTER_MIN_BILIN;

        g200_sample_level(mystique, lvl0, u, v, base_pitch, base_wmask, base_hmask, sub_flt, filteralpha,
                          tex_r, tex_g, tex_b, tex_a, atransp, &ctransp);

        if ((active_flt == TEXFILTER_MIN_MM2S || active_flt == TEXFILTER_MIN_MM8S) && lvl1 != lvl0 && frac > 0.0) {
            int r1 = 0, g1 = 0, b1 = 0, a1 = 255;
            g200_sample_level(mystique, lvl1, u, v, base_pitch, base_wmask, base_hmask, sub_flt, filteralpha,
                              &r1, &g1, &b1, &a1, NULL, NULL);
            *tex_r = clamp_u8((int) (*tex_r * (1.0 - frac) + r1 * frac + 0.5));
            *tex_g = clamp_u8((int) (*tex_g * (1.0 - frac) + g1 * frac + 0.5));
            *tex_b = clamp_u8((int) (*tex_b * (1.0 - frac) + b1 * frac + 0.5));
            if (filteralpha)
                *tex_a = clamp_u8((int) (*tex_a * (1.0 - frac) + a1 * frac + 0.5));
        }
    } else {
        g200_sample_level(mystique, 0, u, v, base_pitch, base_wmask, base_hmask, active_flt, filteralpha,
                          tex_r, tex_g, tex_b, tex_a, atransp, &ctransp);
    }

    return ctransp;
}

static inline int
g200_alpha_test(int alpha, uint32_t alphactrl)
{
    if (!(alphactrl & ALPHACTRL_ATEN))
        return 1;

    const int ref  = (int) ((alphactrl & ALPHACTRL_ATREF_MASK) >> ALPHACTRL_ATREF_SHIFT);
    const int mode = (int) ((alphactrl & ALPHACTRL_ATMODE_MASK) >> ALPHACTRL_ATMODE_SHIFT);

    switch (mode) {
        case 2:
            return alpha == ref;
        case 3:
            return alpha != ref;
        case 4:
            return alpha < ref;
        case 5:
            return alpha <= ref;
        case 6:
            return alpha > ref;
        case 7:
            return alpha >= ref;
        default:
            return 1;
    }
}

static inline void
g200_blend_pixel(mystique_t *mystique, uint32_t dst_pix, int x_l, int src_r, int src_g, int src_b, int src_a)
{
    const uint32_t alphactrl = mystique->dwgreg.alphactrl;
    const uint32_t pwidth    = mystique->maccess_running & MACCESS_PWIDTH_MASK;
    const int      src_fn    = (int) (alphactrl & ALPHACTRL_SRC_MASK);
    const int      dst_fn    = (int) ((alphactrl & ALPHACTRL_DST_MASK) >> ALPHACTRL_DST_SHIFT);
    const int      need_blend = !(src_fn == ALPHACTRL_SRC_ONE && dst_fn == ALPHACTRL_DST_ZERO);

    if (alphactrl & ALPHACTRL_ASTIPPLE) {
        const double threshold = mga_bayer_mat[mystique->dwgreg.selline & 3][x_l & 3];
        if (((double) src_a / 255.0) < threshold)
            return;
    }

    int out_r = src_r;
    int out_g = src_g;
    int out_b = src_b;
    int out_a = src_a;

    if (need_blend && !(alphactrl & ALPHACTRL_ASTIPPLE)) {
        int dst_r = 0, dst_g = 0, dst_b = 0, dst_a = 255;

        switch (pwidth) {
            case MACCESS_PWIDTH_16: {
                const uint16_t dp = mga_surf_read_w(mystique, mystique->dwgreg.dstorg, dst_pix * 2);
                if (mystique->maccess_running & MACCESS_DIT555) {
                    dst_r = ((dp >> 10) & 0x1f) << 3;
                    dst_g = ((dp >> 5) & 0x1f) << 3;
                    dst_b = (dp & 0x1f) << 3;
                    dst_a = (dp & 0x8000) ? 255 : 0;
                } else {
                    dst_r = ((dp >> 11) & 0x1f) << 3;
                    dst_g = ((dp >> 5) & 0x3f) << 2;
                    dst_b = (dp & 0x1f) << 3;
                }
                break;
            }
            case MACCESS_PWIDTH_24: {
                const uint32_t dp = mga_surf_read_24(mystique, mystique->dwgreg.dstorg, dst_pix * 3);
                dst_r             = (dp >> 16) & 0xff;
                dst_g             = (dp >> 8) & 0xff;
                dst_b             = dp & 0xff;
                break;
            }
            case MACCESS_PWIDTH_32: {
                const uint32_t dp = mga_surf_read_l(mystique, mystique->dwgreg.dstorg, dst_pix * 4);
                dst_a             = (dp >> 24) & 0xff;
                dst_r             = (dp >> 16) & 0xff;
                dst_g             = (dp >> 8) & 0xff;
                dst_b             = dp & 0xff;
                break;
            }
            default:
                break;
        }

        int sr_f = 255, sg_f = 255, sb_f = 255;
        int dr_f = 0, dg_f = 0, db_f = 0;

        switch (src_fn) {
            case ALPHACTRL_SRC_ZERO:
                sr_f = sg_f = sb_f = 0;
                break;
            case ALPHACTRL_SRC_ONE:
                sr_f = sg_f = sb_f = 255;
                break;
            case ALPHACTRL_SRC_DST_COLOR:
                sr_f = dst_r;
                sg_f = dst_g;
                sb_f = dst_b;
                break;
            case ALPHACTRL_SRC_INV_DST_COLOR:
                sr_f = 255 - dst_r;
                sg_f = 255 - dst_g;
                sb_f = 255 - dst_b;
                break;
            case ALPHACTRL_SRC_SRC_ALPHA:
                sr_f = sg_f = sb_f = src_a;
                break;
            case ALPHACTRL_SRC_INV_SRC_ALPHA:
                sr_f = sg_f = sb_f = 255 - src_a;
                break;
            case ALPHACTRL_SRC_DST_ALPHA:
                sr_f = sg_f = sb_f = dst_a;
                break;
            case ALPHACTRL_SRC_INV_DST_ALPHA:
                sr_f = sg_f = sb_f = 255 - dst_a;
                break;
            case ALPHACTRL_SRC_ALPHA_SAT: {
                const int sat = (src_a < (255 - dst_a)) ? src_a : (255 - dst_a);
                sr_f = sg_f = sb_f = sat;
                break;
            }
            default:
                break;
        }

        switch (dst_fn) {
            case ALPHACTRL_DST_ZERO:
                dr_f = dg_f = db_f = 0;
                break;
            case ALPHACTRL_DST_ONE:
                dr_f = dg_f = db_f = 255;
                break;
            case ALPHACTRL_DST_SRC_COLOR:
                dr_f = src_r;
                dg_f = src_g;
                db_f = src_b;
                break;
            case ALPHACTRL_DST_INV_SRC_COLOR:
                dr_f = 255 - src_r;
                dg_f = 255 - src_g;
                db_f = 255 - src_b;
                break;
            case ALPHACTRL_DST_SRC_ALPHA:
                dr_f = dg_f = db_f = src_a;
                break;
            case ALPHACTRL_DST_INV_SRC_ALPHA:
                dr_f = dg_f = db_f = 255 - src_a;
                break;
            case ALPHACTRL_DST_DST_ALPHA:
                dr_f = dg_f = db_f = dst_a;
                break;
            case ALPHACTRL_DST_INV_DST_ALPHA:
                dr_f = dg_f = db_f = 255 - dst_a;
                break;
            default:
                break;
        }

        out_r = clamp_u8((src_r * sr_f + dst_r * dr_f + 127) / 255);
        out_g = clamp_u8((src_g * sg_f + dst_g * dg_f + 127) / 255);
        out_b = clamp_u8((src_b * sb_f + dst_b * db_f + 127) / 255);
    }

    switch (pwidth) {
        case MACCESS_PWIDTH_8: {
            const uint8_t old_dst = mga_surf_read_b(mystique, mystique->dwgreg.dstorg, dst_pix);
            const uint8_t col8    = ((out_b >> 6) & 3) | (((out_g >> 5) & 7) << 2) | (((out_r >> 5) & 7) << 5);
            mga_surf_write_b(mystique, mystique->dwgreg.dstorg, dst_pix, MGA_PLNWT(col8, old_dst));
            break;
        }
        case MACCESS_PWIDTH_16: {
            const uint16_t old_dst = mga_surf_read_w(mystique, mystique->dwgreg.dstorg, dst_pix * 2);
            uint16_t       col16   = mga_dither(mystique, out_r, out_g, out_b, x_l & 1, mystique->dwgreg.selline & 1);
            if ((mystique->maccess_running & MACCESS_DIT555) && (alphactrl & ALPHACTRL_ALPHACHANNEL) && out_a >= 128)
                col16 |= 0x8000;
            mga_surf_write_w(mystique, mystique->dwgreg.dstorg, dst_pix * 2, MGA_PLNWT(col16, old_dst));
            break;
        }
        case MACCESS_PWIDTH_24: {
            const uint32_t old_dst = mga_surf_read_24(mystique, mystique->dwgreg.dstorg, dst_pix * 3);
            const uint32_t col24   = (uint32_t) out_b | ((uint32_t) out_g << 8) | ((uint32_t) out_r << 16);
            mga_surf_write_24(mystique, mystique->dwgreg.dstorg, dst_pix * 3, MGA_PLNWT(col24, old_dst));
            break;
        }
        case MACCESS_PWIDTH_32: {
            const uint32_t old_dst = mga_surf_read_l(mystique, mystique->dwgreg.dstorg, dst_pix * 4);
            const uint32_t a_out   = (alphactrl & ALPHACTRL_ALPHACHANNEL) ? ((uint32_t) out_a << 24) : (mystique->dwgreg.fcol & 0xff000000u);
            const uint32_t col32   = (uint32_t) out_b | ((uint32_t) out_g << 8) | ((uint32_t) out_r << 16) | a_out;
            mga_surf_write_l(mystique, mystique->dwgreg.dstorg, dst_pix * 4, MGA_PLNWT(col32, old_dst));
            break;
        }
        default:
            break;
    }
}

void
mga_g200_blit_trap_i(mystique_t *mystique)
{
    const int      z_write    = ((mystique->dwgreg.dwgctrl_running & DWGCTRL_ATYPE_MASK) == DWGCTRL_ATYPE_ZI);
    const int      z32        = !!(mystique->maccess_running & MACCESS_ZWIDTH);
    const int      trans_sel  = (mystique->dwgreg.dwgctrl_running & DWGCTRL_TRANS_MASK) >> DWGCTRL_TRANS_SHIFT;
    const uint32_t pitch_step = mystique->dwgreg.pitch & mga_pitch_mask(mystique);
    const int      fog_en     = !!(mystique->maccess_running & MACCESS_FOGEN);
    const int      spec_en    = !!(mystique->dwgreg.texctl2 & TEXCTL2_SPECEN);

    for (int y = 0; y < mystique->dwgreg.length; y++) {
        uint8_t const *const trans   = &mga_trans_masks[trans_sel][(mystique->dwgreg.selline & 3) * 4];
        int16_t              x_l     = mystique->dwgreg.fxleft & 0xffff;
        int16_t              x_r     = mystique->dwgreg.fxright & 0xffff;
        int16_t              old_x_l = x_l;

        uint64_t z_back_32 = mystique->dwgreg.extended_dr[0];
        uint32_t z_back    = mystique->dwgreg.dr[0];
        uint32_t r_back    = mystique->dwgreg.dr[4];
        uint32_t g_back    = mystique->dwgreg.dr[8];
        uint32_t b_back    = mystique->dwgreg.dr[12];
        uint32_t a_back    = mystique->dwgreg.alphastart;
        uint32_t fog_back  = mystique->dwgreg.fogstart;
        uint32_t sr_back   = mystique->dwgreg.spec_r[0];
        uint32_t sg_back   = mystique->dwgreg.spec_g[0];
        uint32_t sb_back   = mystique->dwgreg.spec_b[0];

        while (x_l != x_r) {
            if (mga_clip_test(mystique, x_l, mystique->dwgreg.ydst_lin) && trans[x_l & 3]) {
                const uint32_t pix = (uint32_t) (mystique->dwgreg.ydst_lin + x_l);
                bool           z_pass;
                uint32_t       z_val32 = 0;
                uint16_t       z_val16 = 0;

                if (z32) {
                    z_val32 = (mystique->dwgreg.extended_dr[0] & (UINT64_C(1) << 47)) ? 0 : (uint32_t) (mystique->dwgreg.extended_dr[0] >> 15);
                    uint32_t old_z = mga_surf_read_l(mystique, mystique->dwgreg.zorg, pix * 4);
                    z_pass         = mga_z_check_32(z_val32, old_z, mystique->dwgreg.dwgctrl_running & DWGCTRL_ZMODE_MASK);
                } else {
                    z_val16 = ((int32_t) mystique->dwgreg.dr[0] < 0) ? 0 : (uint16_t) (mystique->dwgreg.dr[0] >> 15);
                    uint16_t old_z = mga_surf_read_w(mystique, mystique->dwgreg.zorg, pix * 2);
                    z_pass         = mga_z_check(z_val16, old_z, mystique->dwgreg.dwgctrl_running & DWGCTRL_ZMODE_MASK);
                }

                if (z_pass) {
                    int r = (!(mystique->dwgreg.dr[4] & (1 << 23))) ? ((mystique->dwgreg.dr[4] >> 15) & 0xff) : 0;
                    int g = (!(mystique->dwgreg.dr[8] & (1 << 23))) ? ((mystique->dwgreg.dr[8] >> 15) & 0xff) : 0;
                    int b = (!(mystique->dwgreg.dr[12] & (1 << 23))) ? ((mystique->dwgreg.dr[12] >> 15) & 0xff) : 0;
                    int a = (!(mystique->dwgreg.alphastart & (1 << 23))) ? ((mystique->dwgreg.alphastart >> 15) & 0xff) : 0;

                    if (spec_en) {
                        int sr = (!(mystique->dwgreg.spec_r[0] & (1 << 23))) ? ((mystique->dwgreg.spec_r[0] >> 15) & 0xff) : 0;
                        int sg = (!(mystique->dwgreg.spec_g[0] & (1 << 23))) ? ((mystique->dwgreg.spec_g[0] >> 15) & 0xff) : 0;
                        int sb = (!(mystique->dwgreg.spec_b[0] & (1 << 23))) ? ((mystique->dwgreg.spec_b[0] >> 15) & 0xff) : 0;
                        r      = clamp_u8(r + sr);
                        g      = clamp_u8(g + sg);
                        b      = clamp_u8(b + sb);
                    }

                    if (fog_en) {
                        int i_fog = (!(mystique->dwgreg.fogstart & (1 << 23))) ? ((mystique->dwgreg.fogstart >> 15) & 0xff) : 0;
                        if (mystique->dwgreg.texctl2 & TEXCTL2_TABLEFOG)
                            i_fog = mystique->lut[i_fog].r;
                        const int fr = (mystique->dwgreg.fogcol >> 16) & 0xff;
                        const int fg = (mystique->dwgreg.fogcol >> 8) & 0xff;
                        const int fb = mystique->dwgreg.fogcol & 0xff;
                        r            = (r * i_fog + fr * (255 - i_fog)) / 255;
                        g            = (g * i_fog + fg * (255 - i_fog)) / 255;
                        b            = (b * i_fog + fb * (255 - i_fog)) / 255;
                    }

                    if (g200_alpha_test(a, mystique->dwgreg.alphactrl)) {
                        g200_blend_pixel(mystique, pix, x_l, r, g, b, a);
                        if (z_write) {
                            if (z32)
                                mga_surf_write_l(mystique, mystique->dwgreg.zorg, pix * 4, z_val32);
                            else
                                mga_surf_write_w(mystique, mystique->dwgreg.zorg, pix * 2, z_val16);
                        }
                    }
                }
            }

            if (z32) {
                mystique->dwgreg.extended_dr[0] += mystique->dwgreg.extended_dr[2];
                mystique->dwgreg.dr[0] = (uint32_t) ((mystique->dwgreg.extended_dr[0] >> 16) & 0xffffffffu);
            } else {
                mystique->dwgreg.dr[0] += mystique->dwgreg.dr[2];
                mystique->dwgreg.extended_dr[0] = (mystique->dwgreg.extended_dr[0] & ~0xffffull) | ((uint64_t) mystique->dwgreg.dr[0] << 16);
            }
            mystique->dwgreg.dr[4] += mystique->dwgreg.dr[6];
            mystique->dwgreg.dr[8] += mystique->dwgreg.dr[10];
            mystique->dwgreg.dr[12] += mystique->dwgreg.dr[14];
            mystique->dwgreg.alphastart = (mystique->dwgreg.alphastart + mystique->dwgreg.alphaxinc) & 0xffffff;
            mystique->dwgreg.fogstart   = (mystique->dwgreg.fogstart + mystique->dwgreg.fogxinc) & 0xffffff;
            mystique->dwgreg.spec_r[0]  = (mystique->dwgreg.spec_r[0] + mystique->dwgreg.spec_r[1]) & 0xffffff;
            mystique->dwgreg.spec_g[0]  = (mystique->dwgreg.spec_g[0] + mystique->dwgreg.spec_g[1]) & 0xffffff;
            mystique->dwgreg.spec_b[0]  = (mystique->dwgreg.spec_b[0] + mystique->dwgreg.spec_b[1]) & 0xffffff;

            if (x_l > x_r)
                x_l--;
            else
                x_l++;
        }

        if (z32) {
            mystique->dwgreg.extended_dr[0] = z_back_32 + mystique->dwgreg.extended_dr[3];
            mystique->dwgreg.dr[0]          = (uint32_t) ((mystique->dwgreg.extended_dr[0] >> 16) & 0xffffffffu);
        } else {
            mystique->dwgreg.dr[0]          = z_back + mystique->dwgreg.dr[3];
            mystique->dwgreg.extended_dr[0] = (mystique->dwgreg.extended_dr[0] & ~0xffffull) | ((uint64_t) mystique->dwgreg.dr[0] << 16);
        }
        mystique->dwgreg.dr[4]      = r_back + mystique->dwgreg.dr[7];
        mystique->dwgreg.dr[8]      = g_back + mystique->dwgreg.dr[11];
        mystique->dwgreg.dr[12]     = b_back + mystique->dwgreg.dr[15];
        mystique->dwgreg.alphastart = (a_back + mystique->dwgreg.alphayinc) & 0xffffff;
        mystique->dwgreg.fogstart   = (fog_back + mystique->dwgreg.fogyinc) & 0xffffff;
        mystique->dwgreg.spec_r[0]  = (sr_back + mystique->dwgreg.spec_r[2]) & 0xffffff;
        mystique->dwgreg.spec_g[0]  = (sg_back + mystique->dwgreg.spec_g[2]) & 0xffffff;
        mystique->dwgreg.spec_b[0]  = (sb_back + mystique->dwgreg.spec_b[2]) & 0xffffff;

        while ((int32_t) mystique->dwgreg.ar[1] < 0 && mystique->dwgreg.ar[0]) {
            mystique->dwgreg.ar[1] += mystique->dwgreg.ar[0];
            mystique->dwgreg.fxleft += (mystique->dwgreg.sgn.sdxl ? -1 : 1);
        }
        mystique->dwgreg.ar[1] += mystique->dwgreg.ar[2];

        while ((int32_t) mystique->dwgreg.ar[4] < 0 && mystique->dwgreg.ar[6]) {
            mystique->dwgreg.ar[4] += mystique->dwgreg.ar[6];
            mystique->dwgreg.fxright += (mystique->dwgreg.sgn.sdxr ? -1 : 1);
        }
        mystique->dwgreg.ar[4] += mystique->dwgreg.ar[5];

        const int dx = (int16_t) ((mystique->dwgreg.fxleft - old_x_l) & 0xffff);
        if (dx != 0) {
            if (z32) {
                mystique->dwgreg.extended_dr[0] += (int64_t) dx * (int64_t) mystique->dwgreg.extended_dr[2];
                mystique->dwgreg.dr[0] = (uint32_t) ((mystique->dwgreg.extended_dr[0] >> 16) & 0xffffffffu);
            } else {
                mystique->dwgreg.dr[0] += dx * mystique->dwgreg.dr[2];
                mystique->dwgreg.extended_dr[0] = (mystique->dwgreg.extended_dr[0] & ~0xffffull) | ((uint64_t) mystique->dwgreg.dr[0] << 16);
            }
            mystique->dwgreg.dr[4] += dx * mystique->dwgreg.dr[6];
            mystique->dwgreg.dr[8] += dx * mystique->dwgreg.dr[10];
            mystique->dwgreg.dr[12] += dx * mystique->dwgreg.dr[14];
            mystique->dwgreg.alphastart = (mystique->dwgreg.alphastart + dx * sign_extend_24(mystique->dwgreg.alphaxinc)) & 0xffffff;
            mystique->dwgreg.fogstart   = (mystique->dwgreg.fogstart + dx * sign_extend_24(mystique->dwgreg.fogxinc)) & 0xffffff;
            mystique->dwgreg.spec_r[0]  = (mystique->dwgreg.spec_r[0] + dx * sign_extend_24(mystique->dwgreg.spec_r[1])) & 0xffffff;
            mystique->dwgreg.spec_g[0]  = (mystique->dwgreg.spec_g[0] + dx * sign_extend_24(mystique->dwgreg.spec_g[1])) & 0xffffff;
            mystique->dwgreg.spec_b[0]  = (mystique->dwgreg.spec_b[0] + dx * sign_extend_24(mystique->dwgreg.spec_b[1])) & 0xffffff;
        }

        mystique->dwgreg.ydst++;
        mystique->dwgreg.ydst &= 0x7fffff;
        mystique->dwgreg.ydst_lin += pitch_step;
        mystique->dwgreg.selline = (mystique->dwgreg.selline + 1) & 7;
    }

    mystique->blitter_complete_refcount++;
}

void
mga_g200_blit_texture_trap(mystique_t *mystique)
{
    const uint32_t atype      = mystique->dwgreg.dwgctrl_running & DWGCTRL_ATYPE_MASK;
    const int      z_write    = (atype == DWGCTRL_ATYPE_ZI);
    const int      z32        = !!(mystique->maccess_running & MACCESS_ZWIDTH);
    const int      trans_sel  = (mystique->dwgreg.dwgctrl_running & DWGCTRL_TRANS_MASK) >> DWGCTRL_TRANS_SHIFT;
    const uint32_t pitch_step = mystique->dwgreg.pitch & mga_pitch_mask(mystique);
    const uint32_t texctl     = mystique->dwgreg.texctl;
    const uint32_t texctl2    = mystique->dwgreg.texctl2;
    const uint32_t alphactrl  = mystique->dwgreg.alphactrl;
    const int      fog_en     = !!(mystique->maccess_running & MACCESS_FOGEN);
    const int      spec_en    = !!(texctl2 & TEXCTL2_SPECEN);

    if (atype != DWGCTRL_ATYPE_I && atype != DWGCTRL_ATYPE_ZI) {
        mystique_unsupported("G200 TEXTURE_TRAP unknown atype %03x\n", atype);
        mystique->blitter_complete_refcount++;
        return;
    }

    /* Invalidate texture page cache at primitive start */
    mystique->dwgreg.tex_cache_page = 0xffffffffu;
    mystique->dwgreg.tex_cache_ptr  = NULL;

    for (int y = 0; y < mystique->dwgreg.length; y++) {
        uint8_t const *const trans   = &mga_trans_masks[trans_sel][(mystique->dwgreg.selline & 3) * 4];
        int16_t              x_l     = mystique->dwgreg.fxleft & 0xffff;
        int16_t              x_r     = mystique->dwgreg.fxright & 0xffff;
        int16_t              old_x_l = x_l;

        uint64_t z_back_32 = mystique->dwgreg.extended_dr[0];
        uint32_t z_back    = mystique->dwgreg.dr[0];
        uint32_t r_back    = mystique->dwgreg.dr[4];
        uint32_t g_back    = mystique->dwgreg.dr[8];
        uint32_t b_back    = mystique->dwgreg.dr[12];
        uint32_t s_back    = mystique->dwgreg.tmr[6];
        uint32_t t_back    = mystique->dwgreg.tmr[7];
        uint32_t q_back    = mystique->dwgreg.tmr[8];
        uint32_t a_back    = mystique->dwgreg.alphastart;
        uint32_t fog_back  = mystique->dwgreg.fogstart;
        uint32_t sr_back   = mystique->dwgreg.spec_r[0];
        uint32_t sg_back   = mystique->dwgreg.spec_g[0];
        uint32_t sb_back   = mystique->dwgreg.spec_b[0];

        while (x_l != x_r) {
            if (mga_clip_test(mystique, x_l, mystique->dwgreg.ydst_lin) && trans[x_l & 3]) {
                const uint32_t pix = (uint32_t) (mystique->dwgreg.ydst_lin + x_l);
                bool           z_pass;
                uint32_t       z_val32 = 0;
                uint16_t       z_val16 = 0;

                if (z32) {
                    z_val32 = (mystique->dwgreg.extended_dr[0] & (UINT64_C(1) << 47)) ? 0 : (uint32_t) (mystique->dwgreg.extended_dr[0] >> 15);
                    uint32_t old_z = mga_surf_read_l(mystique, mystique->dwgreg.zorg, pix * 4);
                    z_pass         = mga_z_check_32(z_val32, old_z, mystique->dwgreg.dwgctrl_running & DWGCTRL_ZMODE_MASK);
                } else {
                    z_val16 = ((int32_t) mystique->dwgreg.dr[0] < 0) ? 0 : (uint16_t) (mystique->dwgreg.dr[0] >> 15);
                    uint16_t old_z = mga_surf_read_w(mystique, mystique->dwgreg.zorg, pix * 2);
                    z_pass         = mga_z_check(z_val16, old_z, mystique->dwgreg.dwgctrl_running & DWGCTRL_ZMODE_MASK);
                }

                if (z_pass) {
                    int tex_r = 0, tex_g = 0, tex_b = 0, tex_a = 255;
                    int atransp = 0;
                    int ctransp = g200_texture_read(mystique, &tex_r, &tex_g, &tex_b, &atransp, &tex_a);

                    if (texctl2 & TEXCTL2_CKSTRANSDIS)
                        ctransp = 0;

                    int i_r = (!(mystique->dwgreg.dr[4] & (1 << 23))) ? ((mystique->dwgreg.dr[4] >> 15) & 0xff) : 0;
                    int i_g = (!(mystique->dwgreg.dr[8] & (1 << 23))) ? ((mystique->dwgreg.dr[8] >> 15) & 0xff) : 0;
                    int i_b = (!(mystique->dwgreg.dr[12] & (1 << 23))) ? ((mystique->dwgreg.dr[12] >> 15) & 0xff) : 0;
                    int i_a = (!(mystique->dwgreg.alphastart & (1 << 23))) ? ((mystique->dwgreg.alphastart >> 15) & 0xff) : 0;

                    int skip = 0;
                    if (texctl & TEXCTL_TMODULATE) {
                        if (ctransp || ((texctl & TEXCTL_STRANS) && atransp))
                            skip = 1;
                        else {
                            tex_r = (tex_r * i_r) >> 8;
                            tex_g = (tex_g * i_g) >> 8;
                            tex_b = (tex_b * i_b) >> 8;
                        }
                    } else if (texctl2 & TEXCTL2_DECALDIS) {
                        if ((texctl & TEXCTL_STRANS) && (ctransp || atransp))
                            skip = 1;
                    } else if (texctl2 & TEXCTL2_DECALBLEND) {
                        int da = (texctl2 & TEXCTL2_IDECAL) ? (255 - tex_a) : tex_a;
                        tex_r  = (tex_r * da + i_r * (255 - da)) / 255;
                        tex_g  = (tex_g * da + i_g * (255 - da)) / 255;
                        tex_b  = (tex_b * da + i_b * (255 - da)) / 255;
                    } else {
                        const int transp_flag = (texctl & TEXCTL_DECALCKEY) ? ctransp : atransp;
                        if (!(texctl & TEXCTL_DECALCKEY) && ctransp)
                            skip = 1;
                        else if (texctl & TEXCTL_STRANS) {
                            if (texctl & TEXCTL_ITRANS) {
                                if (!transp_flag)
                                    skip = 1;
                                else {
                                    tex_r = i_r;
                                    tex_g = i_g;
                                    tex_b = i_b;
                                }
                            } else if (transp_flag)
                                skip = 1;
                        } else if (transp_flag) {
                            tex_r = i_r;
                            tex_g = i_g;
                            tex_b = i_b;
                        }
                    }

                    if (!skip) {
                        int final_a = 255;
                        switch ((alphactrl & ALPHACTRL_ALPHASEL_MASK) >> ALPHACTRL_ALPHASEL_SHIFT) {
                            case 0:
                                final_a = tex_a;
                                break;
                            case 1:
                                final_a = i_a;
                                break;
                            case 2:
                                final_a = (i_a * tex_a) >> 8;
                                break;
                            case 3:
                                final_a = (ctransp || atransp) ? 0 : i_a;
                                break;
                            default:
                                break;
                        }

                        if (spec_en) {
                            int sr = (!(mystique->dwgreg.spec_r[0] & (1 << 23))) ? ((mystique->dwgreg.spec_r[0] >> 15) & 0xff) : 0;
                            int sg = (!(mystique->dwgreg.spec_g[0] & (1 << 23))) ? ((mystique->dwgreg.spec_g[0] >> 15) & 0xff) : 0;
                            int sb = (!(mystique->dwgreg.spec_b[0] & (1 << 23))) ? ((mystique->dwgreg.spec_b[0] >> 15) & 0xff) : 0;
                            tex_r  = clamp_u8(tex_r + sr);
                            tex_g  = clamp_u8(tex_g + sg);
                            tex_b  = clamp_u8(tex_b + sb);
                        }

                        if (fog_en) {
                            int i_fog = (!(mystique->dwgreg.fogstart & (1 << 23))) ? ((mystique->dwgreg.fogstart >> 15) & 0xff) : 0;
                            if (texctl2 & TEXCTL2_TABLEFOG)
                                i_fog = mystique->lut[i_fog].r;
                            const int fr = (mystique->dwgreg.fogcol >> 16) & 0xff;
                            const int fg = (mystique->dwgreg.fogcol >> 8) & 0xff;
                            const int fb = mystique->dwgreg.fogcol & 0xff;
                            tex_r        = (tex_r * i_fog + fr * (255 - i_fog)) / 255;
                            tex_g        = (tex_g * i_fog + fg * (255 - i_fog)) / 255;
                            tex_b        = (tex_b * i_fog + fb * (255 - i_fog)) / 255;
                        }

                        if (g200_alpha_test(final_a, alphactrl)) {
                            g200_blend_pixel(mystique, pix, x_l, tex_r, tex_g, tex_b, final_a);
                            if (z_write) {
                                if (z32)
                                    mga_surf_write_l(mystique, mystique->dwgreg.zorg, pix * 4, z_val32);
                                else
                                    mga_surf_write_w(mystique, mystique->dwgreg.zorg, pix * 2, z_val16);
                            }
                        }
                    }
                }
            }

            if (x_l > x_r)
                x_l--;
            else
                x_l++;

            if (z32) {
                mystique->dwgreg.extended_dr[0] += mystique->dwgreg.extended_dr[2];
                mystique->dwgreg.dr[0] = (uint32_t) ((mystique->dwgreg.extended_dr[0] >> 16) & 0xffffffffu);
            } else {
                mystique->dwgreg.dr[0] += mystique->dwgreg.dr[2];
                mystique->dwgreg.extended_dr[0] = (mystique->dwgreg.extended_dr[0] & ~0xffffull) | ((uint64_t) mystique->dwgreg.dr[0] << 16);
            }
            mystique->dwgreg.dr[4] += mystique->dwgreg.dr[6];
            mystique->dwgreg.dr[8] += mystique->dwgreg.dr[10];
            mystique->dwgreg.dr[12] += mystique->dwgreg.dr[14];
            mystique->dwgreg.tmr[6] += mystique->dwgreg.tmr[0];
            mystique->dwgreg.tmr[7] += mystique->dwgreg.tmr[2];
            mystique->dwgreg.tmr[8] += mystique->dwgreg.tmr[4];
            mystique->dwgreg.fogstart   = (mystique->dwgreg.fogstart + mystique->dwgreg.fogxinc) & 0xffffff;
            mystique->dwgreg.alphastart = (mystique->dwgreg.alphastart + mystique->dwgreg.alphaxinc) & 0xffffff;
            mystique->dwgreg.spec_r[0]  = (mystique->dwgreg.spec_r[0] + mystique->dwgreg.spec_r[1]) & 0xffffff;
            mystique->dwgreg.spec_g[0]  = (mystique->dwgreg.spec_g[0] + mystique->dwgreg.spec_g[1]) & 0xffffff;
            mystique->dwgreg.spec_b[0]  = (mystique->dwgreg.spec_b[0] + mystique->dwgreg.spec_b[1]) & 0xffffff;
        }

        if (z32) {
            mystique->dwgreg.extended_dr[0] = z_back_32 + mystique->dwgreg.extended_dr[3];
            mystique->dwgreg.dr[0]          = (uint32_t) ((mystique->dwgreg.extended_dr[0] >> 16) & 0xffffffffu);
        } else {
            mystique->dwgreg.dr[0]          = z_back + mystique->dwgreg.dr[3];
            mystique->dwgreg.extended_dr[0] = (mystique->dwgreg.extended_dr[0] & ~0xffffull) | ((uint64_t) mystique->dwgreg.dr[0] << 16);
        }
        mystique->dwgreg.dr[4]      = r_back + mystique->dwgreg.dr[7];
        mystique->dwgreg.dr[8]      = g_back + mystique->dwgreg.dr[11];
        mystique->dwgreg.dr[12]     = b_back + mystique->dwgreg.dr[15];
        mystique->dwgreg.tmr[6]     = s_back + mystique->dwgreg.tmr[1];
        mystique->dwgreg.tmr[7]     = t_back + mystique->dwgreg.tmr[3];
        mystique->dwgreg.tmr[8]     = q_back + mystique->dwgreg.tmr[5];
        mystique->dwgreg.fogstart   = (fog_back + mystique->dwgreg.fogyinc) & 0xffffff;
        mystique->dwgreg.alphastart = (a_back + mystique->dwgreg.alphayinc) & 0xffffff;
        mystique->dwgreg.spec_r[0]  = (sr_back + mystique->dwgreg.spec_r[2]) & 0xffffff;
        mystique->dwgreg.spec_g[0]  = (sg_back + mystique->dwgreg.spec_g[2]) & 0xffffff;
        mystique->dwgreg.spec_b[0]  = (sb_back + mystique->dwgreg.spec_b[2]) & 0xffffff;

        while ((int32_t) mystique->dwgreg.ar[1] < 0 && mystique->dwgreg.ar[0]) {
            mystique->dwgreg.ar[1] += mystique->dwgreg.ar[0];
            mystique->dwgreg.fxleft += (mystique->dwgreg.sgn.sdxl ? -1 : 1);
        }
        mystique->dwgreg.ar[1] += mystique->dwgreg.ar[2];

        while ((int32_t) mystique->dwgreg.ar[4] < 0 && mystique->dwgreg.ar[6]) {
            mystique->dwgreg.ar[4] += mystique->dwgreg.ar[6];
            mystique->dwgreg.fxright += (mystique->dwgreg.sgn.sdxr ? -1 : 1);
        }
        mystique->dwgreg.ar[4] += mystique->dwgreg.ar[5];

        const int dx = (int16_t) ((mystique->dwgreg.fxleft - old_x_l) & 0xffff);
        if (dx != 0) {
            if (z32) {
                mystique->dwgreg.extended_dr[0] += (int64_t) dx * (int64_t) mystique->dwgreg.extended_dr[2];
                mystique->dwgreg.dr[0] = (uint32_t) ((mystique->dwgreg.extended_dr[0] >> 16) & 0xffffffffu);
            } else {
                mystique->dwgreg.dr[0] += dx * mystique->dwgreg.dr[2];
                mystique->dwgreg.extended_dr[0] = (mystique->dwgreg.extended_dr[0] & ~0xffffull) | ((uint64_t) mystique->dwgreg.dr[0] << 16);
            }
            mystique->dwgreg.dr[4] += dx * mystique->dwgreg.dr[6];
            mystique->dwgreg.dr[8] += dx * mystique->dwgreg.dr[10];
            mystique->dwgreg.dr[12] += dx * mystique->dwgreg.dr[14];
            mystique->dwgreg.tmr[6] += dx * mystique->dwgreg.tmr[0];
            mystique->dwgreg.tmr[7] += dx * mystique->dwgreg.tmr[2];
            mystique->dwgreg.tmr[8] += dx * mystique->dwgreg.tmr[4];
            mystique->dwgreg.fogstart   = (mystique->dwgreg.fogstart + dx * sign_extend_24(mystique->dwgreg.fogxinc)) & 0xffffff;
            mystique->dwgreg.alphastart = (mystique->dwgreg.alphastart + dx * sign_extend_24(mystique->dwgreg.alphaxinc)) & 0xffffff;
            mystique->dwgreg.spec_r[0]  = (mystique->dwgreg.spec_r[0] + dx * sign_extend_24(mystique->dwgreg.spec_r[1])) & 0xffffff;
            mystique->dwgreg.spec_g[0]  = (mystique->dwgreg.spec_g[0] + dx * sign_extend_24(mystique->dwgreg.spec_g[1])) & 0xffffff;
            mystique->dwgreg.spec_b[0]  = (mystique->dwgreg.spec_b[0] + dx * sign_extend_24(mystique->dwgreg.spec_b[1])) & 0xffffff;
        }

        mystique->dwgreg.ydst++;
        mystique->dwgreg.ydst &= 0x7fffff;
        mystique->dwgreg.ydst_lin += pitch_step;
        mystique->dwgreg.selline = (mystique->dwgreg.selline + 1) & 7;
    }

    mystique->blitter_complete_refcount++;
}
