/*
 * 86Box    A hypervisor and IBM PC system emulator that specializes in
 *          running old operating systems and software designed for IBM
 *          PC systems and compatibles from 1981 through fairly recent
 *          system designs based on the PCI bus.
 *
 *          This file is part of the 86Box distribution.
 *
 *          Matrox MGA-G200 Backend Scaler (BES) hardware video overlay.
 */
#include <stdint.h>
#include <string.h>
#include <86box/86box.h>
#include <86box/video.h>
#include "vid_mga.h"

static inline int
bes_clamp_u8(int v)
{
    if (v < 0)
        return 0;
    if (v > 255)
        return 255;
    return v;
}

static void
mga_bes_update_overlay(mystique_t *mystique)
{
    svga_t          *svga = &mystique->svga;
    const mga_bes_t *bes  = &mystique->bes;
    const int        en   = !!(bes->ctl & BESCTL_BESEN);
    const int        left = (int) ((bes->hcoord >> 16) & 0x7ffu);
    const int        right = (int) (bes->hcoord & 0x7ffu);
    const int        top   = (int) ((bes->vcoord >> 16) & 0x7ffu);
    const int        bot   = (int) (bes->vcoord & 0x7ffu);

    if (en && right >= left && bot >= top) {
        svga->overlay.ena       = 1;
        svga->overlay.x         = left;
        svga->overlay.y         = top;
        svga->overlay.cur_xsize = right - left + 1;
        svga->overlay.cur_ysize = bot - top + 1;
    } else {
        svga->overlay.ena = 0;
    }
    svga->fullchange = svga->monitor->mon_changeframecount;
}

void
mga_bes_reset(mystique_t *mystique)
{
    memset(&mystique->bes, 0, sizeof(mystique->bes));
    mystique->bes.lumactl = 0x00000080; /* 1.0x contrast, 0 brightness */
    mga_bes_update_overlay(mystique);
}

static uint32_t *
mga_bes_reg_ptr(mystique_t *mystique, uint32_t addr)
{
    mga_bes_t *bes = &mystique->bes;

    switch (addr & 0x3ffc) {
        case REG_BESA1ORG:    return &bes->a1org;
        case REG_BESA2ORG:    return &bes->a2org;
        case REG_BESB1ORG:    return &bes->b1org;
        case REG_BESB2ORG:    return &bes->b2org;
        case REG_BESA1CORG:   return &bes->a1corg;
        case REG_BESA2CORG:   return &bes->a2corg;
        case REG_BESB1CORG:   return &bes->b1corg;
        case REG_BESB2CORG:   return &bes->b2corg;
        case REG_BESCTL:      return &bes->ctl;
        case REG_BESPITCH:    return &bes->pitch;
        case REG_BESHCOORD:   return &bes->hcoord;
        case REG_BESVCOORD:   return &bes->vcoord;
        case REG_BESHISCAL:   return &bes->hiscal;
        case REG_BESVISCAL:   return &bes->viscal;
        case REG_BESHSRCST:   return &bes->hsrcst;
        case REG_BESHSRCEND:  return &bes->hsrcend;
        case REG_BESLUMACTL:  return &bes->lumactl;
        case REG_BESV1WGHT:   return &bes->v1wght;
        case REG_BESV2WGHT:   return &bes->v2wght;
        case REG_BESHSRCLST:  return &bes->hsrclst;
        case REG_BESV1SRCLST: return &bes->v1srclst;
        case REG_BESV2SRCLST: return &bes->v2srclst;
        case REG_BESA1C3ORG:  return &bes->a1c3org;
        case REG_BESA2C3ORG:  return &bes->a2c3org;
        case REG_BESB1C3ORG:  return &bes->b1c3org;
        case REG_BESB2C3ORG:  return &bes->b2c3org;
        case REG_BESGLOBCTL:  return &bes->globctl;
        default:              return NULL;
    }
}

uint8_t
mga_bes_read_b(mystique_t *mystique, uint32_t addr)
{
    uint32_t val = 0;

    switch (addr & 0x3ffc) {
        case REG_BESSTATUS:
            val = (mystique->bes.ctl & BESCTL_BESFSEL_MASK) >> BESCTL_BESFSEL_SHIFT;
            break;
        case REG_BESGLOBCTL:
            val = (mystique->bes.globctl & ~BESGLOBCTL_BESVCNT_MASK) |
                  (((uint32_t) mystique->svga.vc & 0xfffu) << BESGLOBCTL_BESVCNT_SHIFT);
            break;
        case REG_BESCTL:
            val = mystique->bes.ctl;
            break;
        default: {
            uint32_t *reg = mga_bes_reg_ptr(mystique, addr);
            if (reg != NULL)
                val = *reg;
            break;
        }
    }

    return (uint8_t) ((val >> ((addr & 3) * 8)) & 0xffu);
}

void
mga_bes_write_b(mystique_t *mystique, uint32_t addr, uint8_t val)
{
    uint32_t *reg = mga_bes_reg_ptr(mystique, addr);

    if (reg == NULL)
        return;

    const uint32_t shift = (addr & 3) * 8;
    *reg                 = (*reg & ~(0xffu << shift)) | ((uint32_t) val << shift);

    switch (addr & 0x3ffc) {
        case REG_BESCTL:
        case REG_BESHCOORD:
        case REG_BESVCOORD:
        case REG_BESGLOBCTL:
            mga_bes_update_overlay(mystique);
            break;
        default:
            break;
    }
}

void
mga_bes_write_l(mystique_t *mystique, uint32_t addr, uint32_t val)
{
    uint32_t *reg = mga_bes_reg_ptr(mystique, addr);

    if (reg == NULL)
        return;

    *reg = val;

    switch (addr & 0x3ffc) {
        case REG_BESCTL:
        case REG_BESHCOORD:
        case REG_BESVCOORD:
        case REG_BESGLOBCTL:
            mga_bes_update_overlay(mystique);
            break;
        default:
            break;
    }
}

static inline void
bes_fetch_yuv(const mystique_t *mystique, uint32_t y_org, uint32_t c_org, uint32_t c3_org,
              int pitch, int sx, int sy, int is_420, int is_uyvy, int swap_uv,
              int *out_y, int *out_u, int *out_v)
{
    const uint8_t *vram = mystique->svga.vram;
    const uint32_t mask = mystique->vram_mask;

    if (is_420) {
        const uint32_t y_addr = (y_org + (uint32_t) (sy * pitch + sx)) & mask;
        *out_y                = vram[y_addr];

        if (c3_org != 0) {
            /* 3-plane 4:2:0 (YV12 / I420) */
            const uint32_t cpitch = (uint32_t) (pitch >> 1);
            const uint32_t coff   = (uint32_t) ((sy >> 1) * (int) cpitch + (sx >> 1));
            const uint8_t  c1     = vram[(c_org + coff) & mask];
            const uint8_t  c2     = vram[(c3_org + coff) & mask];
            *out_u                = swap_uv ? c2 : c1;
            *out_v                = swap_uv ? c1 : c2;
        } else {
            /* 2-plane 4:2:0 (G200 native planar Y + interleaved UV) */
            const uint32_t coff = (uint32_t) ((sy >> 1) * pitch + (sx & ~1));
            const uint8_t  c1   = vram[(c_org + coff) & mask];
            const uint8_t  c2   = vram[(c_org + coff + 1) & mask];
            *out_u              = swap_uv ? c2 : c1;
            *out_v              = swap_uv ? c1 : c2;
        }
    } else {
        /* Packed 4:2:2 (YUY2 or UYVY) */
        const uint32_t addr = (y_org + (uint32_t) ((sy * pitch) + (sx & ~1)) * 2) & mask;
        uint32_t       word;
        memcpy(&word, &vram[addr], sizeof(word));
        if (is_uyvy) {
            *out_u = (int) (word & 0xffu);
            *out_y = (sx & 1) ? (int) ((word >> 24) & 0xffu) : (int) ((word >> 8) & 0xffu);
            *out_v = (int) ((word >> 16) & 0xffu);
        } else {
            *out_y = (sx & 1) ? (int) ((word >> 16) & 0xffu) : (int) (word & 0xffu);
            *out_u = (int) ((word >> 8) & 0xffu);
            *out_v = (int) ((word >> 24) & 0xffu);
        }
        if (swap_uv) {
            int tmp = *out_u;
            *out_u  = *out_v;
            *out_v  = tmp;
        }
    }
}

void
mga_bes_overlay_draw(svga_t *svga, int displine)
{
    const mystique_t *mystique = (const mystique_t *) svga->priv;
    const mga_bes_t  *bes      = &mystique->bes;

    if (!(bes->ctl & BESCTL_BESEN))
        return;

    const int left  = (int) ((bes->hcoord >> 16) & 0x7ffu);
    const int right = (int) (bes->hcoord & 0x7ffu);
    const int top   = (int) ((bes->vcoord >> 16) & 0x7ffu);
    const int bot   = (int) (bes->vcoord & 0x7ffu);
    const int vy    = (displine - svga->y_add) - top;

    if (vy < 0 || (displine - svga->y_add) > bot || right < left)
        return;

    const int pitch = (int) (bes->pitch & 0xfffu);
    if (pitch <= 0)
        return;

    const int fsel = (int) ((bes->ctl & BESCTL_BESFSEL_MASK) >> BESCTL_BESFSEL_SHIFT);
    uint32_t  y_org, c_org, c3_org;
    int       v_srclst;
    int32_t   v_wght;

    switch (fsel) {
        case 1:
            y_org    = bes->a2org & 0x00fffff8u;
            c_org    = bes->a2corg & 0x00fffff8u;
            c3_org   = bes->a2c3org & 0x00fffff8u;
            v_srclst = (int) (bes->v2srclst & 0x3ffu);
            v_wght   = (int32_t) (bes->v2wght & 0xfffcu);
            if (bes->v2wght & (1u << 16))
                v_wght = -v_wght;
            break;
        case 2:
            y_org    = bes->b1org & 0x00fffff8u;
            c_org    = bes->b1corg & 0x00fffff8u;
            c3_org   = bes->b1c3org & 0x00fffff8u;
            v_srclst = (int) (bes->v1srclst & 0x3ffu);
            v_wght   = (int32_t) (bes->v1wght & 0xfffcu);
            if (bes->v1wght & (1u << 16))
                v_wght = -v_wght;
            break;
        case 3:
            y_org    = bes->b2org & 0x00fffff8u;
            c_org    = bes->b2corg & 0x00fffff8u;
            c3_org   = bes->b2c3org & 0x00fffff8u;
            v_srclst = (int) (bes->v2srclst & 0x3ffu);
            v_wght   = (int32_t) (bes->v2wght & 0xfffcu);
            if (bes->v2wght & (1u << 16))
                v_wght = -v_wght;
            break;
        case 0:
        default:
            y_org    = bes->a1org & 0x00fffff8u;
            c_org    = bes->a1corg & 0x00fffff8u;
            c3_org   = bes->a1c3org & 0x00fffff8u;
            v_srclst = (int) (bes->v1srclst & 0x3ffu);
            v_wght   = (int32_t) (bes->v1wght & 0xfffcu);
            if (bes->v1wght & (1u << 16))
                v_wght = -v_wght;
            break;
    }

    const int      is_420    = !!(bes->ctl & BESCTL_BES420PL);
    const int      is_uyvy   = !!(bes->globctl & BESGLOBCTL_BESCORDER);
    const int      swap_uv   = !!(bes->ctl & BESCTL_BESCUPS);
    const int      h_mirror  = !!(bes->ctl & BESCTL_BESHMIR);
    const int      bw_only   = !!(bes->ctl & BESCTL_BESBWEN);
    const int      blank     = !!(bes->ctl & BESCTL_BESBLANK);
    const int      h_filter  = !!(bes->ctl & BESCTL_BESHFEN);
    const int      v_filter  = !!(bes->ctl & BESCTL_BESVFEN);
    const int      h_srclst  = (int) ((bes->hsrclst >> 16) & 0x3ffu);
    const uint32_t h_step    = bes->hiscal & 0x001ffffcu; /* 5.16 fixed-point */
    const uint32_t v_step    = bes->viscal & 0x001ffffcu; /* 5.16 fixed-point */
    const int      key_en    = !!(mystique->xkeyopmode & 1);
    const uint8_t  km_r      = mystique->xcolmsk0[0];
    const uint8_t  km_g      = mystique->xcolmsk0[1];
    const uint8_t  km_b      = mystique->xcolmsk0[2];
    const uint8_t  kk_r      = mystique->xcolkey0[0] & km_r;
    const uint8_t  kk_g      = mystique->xcolkey0[1] & km_g;
    const uint8_t  kk_b      = mystique->xcolkey0[2] & km_b;
    const int      contrast  = (bes->lumactl & 0xffu) ? (int) (bes->lumactl & 0xffu) : 0x80;
    const int      bright    = (int) (int8_t) ((bes->lumactl >> 16) & 0xffu);

    int32_t sy_fp = v_wght + (int32_t) ((uint32_t) vy * v_step);
    if (sy_fp < 0)
        sy_fp = 0;
    int       sy0 = sy_fp >> 16;
    const int vf  = (sy_fp >> 8) & 0xff;
    if (v_srclst > 0 && sy0 > v_srclst)
        sy0 = v_srclst;
    const int sy1 = (v_srclst > 0 && sy0 < v_srclst) ? (sy0 + 1) : sy0;

    uint32_t  sx_fp = bes->hsrcst & 0x03fffffcu; /* 10.16 fixed-point */
    uint32_t *line  = svga->monitor->target_buffer->line[displine];

    for (int x = left; x <= right; x++) {
        const int dst_x = (x + svga->x_add) & 2047;

        if (key_en) {
            const uint32_t bg = line[dst_x];
            const uint8_t  br = (uint8_t) ((bg >> 16) & 0xffu);
            const uint8_t  bg_g = (uint8_t) ((bg >> 8) & 0xffu);
            const uint8_t  bb = (uint8_t) (bg & 0xffu);
            if (((br & km_r) != kk_r) || ((bg_g & km_g) != kk_g) || ((bb & km_b) != kk_b)) {
                sx_fp += h_step;
                continue;
            }
        }

        if (blank) {
            line[dst_x] = 0;
            sx_fp += h_step;
            continue;
        }

        int       sx0 = (int) (sx_fp >> 16);
        const int hf  = (int) ((sx_fp >> 8) & 0xffu);
        if (h_srclst > 0) {
            if (h_mirror)
                sx0 = h_srclst - sx0;
            if (sx0 < 0)
                sx0 = 0;
            else if (sx0 > h_srclst)
                sx0 = h_srclst;
        }
        const int sx1 = (h_srclst > 0 && sx0 < h_srclst) ? (sx0 + 1) : sx0;

        int y00 = 16, u00 = 128, v00 = 128;
        bes_fetch_yuv(mystique, y_org, c_org, c3_org, pitch, sx0, sy0, is_420, is_uyvy, swap_uv, &y00, &u00, &v00);

        int y_val = y00, u_val = u00, v_val = v00;

        if (h_filter && hf != 0 && sx1 != sx0) {
            int y10 = y00, u10 = u00, v10 = v00;
            bes_fetch_yuv(mystique, y_org, c_org, c3_org, pitch, sx1, sy0, is_420, is_uyvy, swap_uv, &y10, &u10, &v10);
            y_val = (y00 * (256 - hf) + y10 * hf) >> 8;
            u_val = (u00 * (256 - hf) + u10 * hf) >> 8;
            v_val = (v00 * (256 - hf) + v10 * hf) >> 8;
        }

        if (v_filter && vf != 0 && sy1 != sy0) {
            int y01 = y00, u01 = u00, v01 = v00;
            bes_fetch_yuv(mystique, y_org, c_org, c3_org, pitch, sx0, sy1, is_420, is_uyvy, swap_uv, &y01, &u01, &v01);
            if (h_filter && hf != 0 && sx1 != sx0) {
                int y11 = y01, u11 = u01, v11 = v01;
                bes_fetch_yuv(mystique, y_org, c_org, c3_org, pitch, sx1, sy1, is_420, is_uyvy, swap_uv, &y11, &u11, &v11);
                y01 = (y01 * (256 - hf) + y11 * hf) >> 8;
                u01 = (u01 * (256 - hf) + u11 * hf) >> 8;
                v01 = (v01 * (256 - hf) + v11 * hf) >> 8;
            }
            y_val = (y_val * (256 - vf) + y01 * vf) >> 8;
            u_val = (u_val * (256 - vf) + u01 * vf) >> 8;
            v_val = (v_val * (256 - vf) + v01 * vf) >> 8;
        }

        if (bw_only) {
            u_val = 128;
            v_val = 128;
        }

        y_val = bes_clamp_u8((((y_val - 16) * contrast) >> 7) + bright + 16);

        const int c = (298 * (y_val - 16)) >> 8;
        const int d = u_val - 128;
        const int e = v_val - 128;
        const int r = bes_clamp_u8(c + ((409 * e) >> 8));
        const int g = bes_clamp_u8(c - ((100 * d + 208 * e) >> 8));
        const int b = bes_clamp_u8(c + ((516 * d) >> 8));

        line[dst_x] = makecol32(r, g, b);
        sx_fp += h_step;
    }
}
