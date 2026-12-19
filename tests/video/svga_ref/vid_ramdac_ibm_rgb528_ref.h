/*
 * Reference copy for the RGB528 renderer test: do not edit, and do not keep it
 * in step with the source. Verbatim but for the names of the functions.
 *
 * Source: src/video/ramdac/vid_ramdac_ibm_rgb528.c
 * Commit: fdfe81500c54dd83a02e90cc77b77fcd254b5b26
 *
 * The state of the RAMDAC is private to its source file, so the test includes
 * that file first and then this one.
 */
typedef union ibm_rgb528_pixel16_t {
    uint16_t pixel;
    struct {
        uint16_t b_ : 5;
        uint16_t g_ : 6;
        uint16_t r_ : 5;
    };
    struct {
        uint16_t b : 5;
        uint16_t g : 5;
        uint16_t r : 5;
        uint16_t c : 1;
    };
} ibm_rgb528_pixel16_t;

static void
ref_ibm_rgb528_render_4bpp(svga_t *svga)
{
    uint32_t                  *p;
    ibm_rgb528_pixel32_t       dat_out;
    uint8_t                    dat;
    uint32_t                   dat32     = 0x00000000;
    uint64_t                   dat64     = 0x0000000000000000ULL;
    uint64_t                   dat642    = 0x0000000000000000ULL;
    const ibm_rgb528_ramdac_t *ramdac    = (ibm_rgb528_ramdac_t *) svga->ramdac;
    uint8_t                    partition = (ramdac->indexed_data[0x07] & 0x0f) << 4;
    uint8_t                    swap_word = ramdac->indexed_data[0x72] & 0x10;
    uint8_t                    swap_nib  = ramdac->indexed_data[0x72] & 0x21;
    uint8_t                    vram_size = ramdac->indexed_data[0x70] & 0x03;

    if (((svga->displine + svga->y_add) < 0) ||
        (svga->monitor->target_buffer == NULL) ||
        (svga->monitor->target_buffer->line[svga->displine + svga->y_add] == NULL))
        return;

    if (svga->changedvram[svga->memaddr >> 12] || svga->changedvram[(svga->memaddr >> 12) + 1] || svga->changedvram[(svga->memaddr >> 12) + 2] || svga->fullchange) {
        p = &svga->monitor->target_buffer->line[svga->displine + svga->y_add][svga->x_add];

        if (svga->firstline_draw == 2000)
            svga->firstline_draw = svga->displine;
        svga->lastline_draw = svga->displine;

        for (int x = 0; x <= (svga->hdisp + svga->scrollcache); x++) {
            if (vram_size == 3) {
                if (!(x & 31)) {
                    dat64  = *(uint64_t *) (&svga->vram[svga->memaddr]);
                    dat642 = *(uint64_t *) (&svga->vram[svga->memaddr + 8]);
                    if (swap_word) {
                        dat64  = (dat64 << 32ULL) | (dat64 >> 32ULL);
                        dat642 = (dat642 << 32ULL) | (dat642 >> 32ULL);
                    }
                }
                if (swap_nib)
                    dat = (((x & 16) ? dat642 : dat64) >> ((x & 15) << 2)) & 0xf;
                else
                    dat = (((x & 16) ? dat642 : dat64) >> (((x & 15) << 2) ^ 4)) & 0xf;
            } else if (vram_size == 1) {
                if (!(x & 15)) {
                    dat64 = *(uint64_t *) (&svga->vram[svga->memaddr]);
                    if (swap_word)
                        dat64 = (dat64 << 32ULL) | (dat64 >> 32ULL);
                }
                if (swap_nib)
                    dat = (dat64 >> ((x & 15) << 2)) & 0xf;
                else
                    dat = (dat64 >> (((x & 15) << 2) ^ 4)) & 0xf;
            } else {
                if (!(x & 7))
                    dat32 = *(uint32_t *) (&svga->vram[svga->memaddr]);
                if (swap_nib)
                    dat = (dat32 >> ((x & 7) << 2)) & 0xf;
                else
                    dat = (dat32 >> (((x & 7) << 2) ^ 4)) & 0xf;
            }
            /* 4 BPP always goes through the palette. */
            dat_out.a = 0x00;
            dat_out.r = ramdac->palettes[0][partition | dat];
            dat_out.g = ramdac->palettes[1][partition | dat];
            dat_out.b = ramdac->palettes[2][partition | dat];
            if (svga->lowres) {
                p[x << 1] = p[(x << 1) + 1] = dat_out.pixel & 0xffffff;
            } else
                p[x] = dat_out.pixel & 0xffffff;

            if ((vram_size == 3) && ((x & 31) == 31))
                svga->memaddr = (svga->memaddr + 16) & svga->vram_display_mask;
            if ((vram_size == 1) && ((x & 15) == 15))
                svga->memaddr = (svga->memaddr + 8) & svga->vram_display_mask;
            else if ((!vram_size) && ((x & 7) == 7))
                svga->memaddr = (svga->memaddr + 4) & svga->vram_display_mask;
        }
    }
}

static void
ref_ibm_rgb528_render_8bpp(svga_t *svga)
{
    uint32_t                  *p;
    ibm_rgb528_pixel32_t       dat_out;
    uint8_t                    dat;
    uint32_t                   dat32     = 0x00000000;
    uint64_t                   dat64     = 0x0000000000000000ULL;
    uint64_t                   dat642    = 0x0000000000000000ULL;
    const ibm_rgb528_ramdac_t *ramdac    = (ibm_rgb528_ramdac_t *) svga->ramdac;
    uint8_t                    b8_dcol   = ramdac->indexed_data[0x0b] & 0x01;
    uint8_t                    swap_word = ramdac->indexed_data[0x72] & 0x10;
    uint8_t                    vram_size = ramdac->indexed_data[0x70] & 0x03;

    if (((svga->displine + svga->y_add) < 0) ||
        (svga->monitor->target_buffer == NULL) ||
        (svga->monitor->target_buffer->line[svga->displine + svga->y_add] == NULL))
        return;

    if (svga->changedvram[svga->memaddr >> 12] || svga->changedvram[(svga->memaddr >> 12) + 1] || svga->changedvram[(svga->memaddr >> 12) + 2] || svga->fullchange) {
        p = &svga->monitor->target_buffer->line[svga->displine + svga->y_add][svga->x_add];

        if (svga->firstline_draw == 2000)
            svga->firstline_draw = svga->displine;
        svga->lastline_draw = svga->displine;

        for (int x = 0; x <= (svga->hdisp + svga->scrollcache); x++) {
            if (vram_size == 3) {
                if (!(x & 15)) {
                    dat64  = *(uint64_t *) (&svga->vram[svga->memaddr]);
                    dat642 = *(uint64_t *) (&svga->vram[svga->memaddr + 8]);
                    if (swap_word) {
                        dat64  = (dat64 << 32ULL) | (dat64 >> 32ULL);
                        dat642 = (dat642 << 32ULL) | (dat642 >> 32ULL);
                    }
                }
                dat = (((x & 8) ? dat642 : dat64) >> ((x & 7) << 3)) & 0xff;
            } else if (vram_size == 1) {
                if (!(x & 7)) {
                    dat64 = *(uint64_t *) (&svga->vram[svga->memaddr]);
                    if (swap_word)
                        dat64 = (dat64 << 32ULL) | (dat64 >> 32ULL);
                }
                dat = (dat64 >> ((x & 7) << 3)) & 0xff;
            } else {
                if (!(x & 3))
                    dat32 = *(uint32_t *) (&svga->vram[svga->memaddr]);
                dat = (dat32 >> ((x & 3) << 3)) & 0xff;
            }
            if (b8_dcol == 0x00) {
                dat_out.a = 0x00;
                dat_out.r = ramdac->palettes[0][dat];
                dat_out.g = ramdac->palettes[1][dat];
                dat_out.b = ramdac->palettes[2][dat];
            } else {
                /* Palette bypass: the same value goes to all three DACs. */
                dat_out.a = 0x00;
                dat_out.r = dat_out.g = dat_out.b = dat;
            }
            if (svga->lowres) {
                p[x << 1] = p[(x << 1) + 1] = dat_out.pixel & 0xffffff;
            } else
                p[x] = dat_out.pixel & 0xffffff;

            if ((vram_size == 3) && ((x & 15) == 15))
                svga->memaddr = (svga->memaddr + 16) & svga->vram_display_mask;
            else if ((vram_size == 1) && ((x & 7) == 7))
                svga->memaddr = (svga->memaddr + 8) & svga->vram_display_mask;
            else if ((!vram_size) && ((x & 3) == 3))
                svga->memaddr = (svga->memaddr + 4) & svga->vram_display_mask;
        }
    }
}

static void
ref_ibm_rgb528_render_15_16bpp(svga_t *svga)
{
    uint32_t                  *p;
    ibm_rgb528_pixel16_t      *dat_ex;
    ibm_rgb528_pixel32_t       dat_out;
    uint16_t                   dat;
    uint32_t                   dat32     = 0x00000000;
    uint64_t                   dat64     = 0x0000000000000000ULL;
    uint64_t                   dat642    = 0x0000000000000000ULL;
    const ibm_rgb528_ramdac_t *ramdac    = (ibm_rgb528_ramdac_t *) svga->ramdac;
    uint8_t                    b16_dcol  = (ramdac->indexed_data[0x0c] & 0xc0) >> 6;
    uint8_t                    by16_pol  = ramdac->indexed_data[0x0c] & 0x20;
    uint8_t                    b555_565  = ramdac->indexed_data[0x0c] & 0x02;
    uint8_t                    bspr_cnt  = ramdac->indexed_data[0x0c] & 0x01;
    uint8_t                    partition = (ramdac->indexed_data[0x07] & 0x0e) << 4;
    uint8_t                    b6bit_lin = ramdac->indexed_data[0x07] & 0x80;
    uint8_t                    swaprb    = ramdac->indexed_data[0x72] & 0x80;
    uint8_t                    swap_word = ramdac->indexed_data[0x72] & 0x10;
    uint8_t                    vram_size = ramdac->indexed_data[0x70] & 0x01;
    uint8_t                    temp;

    if (((svga->displine + svga->y_add) < 0) ||
        (svga->monitor->target_buffer == NULL) ||
        (svga->monitor->target_buffer->line[svga->displine + svga->y_add] == NULL))
        return;

    if (b555_565 && (b16_dcol != 0x01))
        partition &= 0xc0;

    if (svga->changedvram[svga->memaddr >> 12] || svga->changedvram[(svga->memaddr >> 12) + 1] || svga->changedvram[(svga->memaddr >> 12) + 2] || svga->fullchange) {
        p = &svga->monitor->target_buffer->line[svga->displine + svga->y_add][svga->x_add];

        if (svga->firstline_draw == 2000)
            svga->firstline_draw = svga->displine;
        svga->lastline_draw = svga->displine;

        for (int x = 0; x <= (svga->hdisp + svga->scrollcache); x++) {
            if (vram_size == 2) {
                if (!(x & 7)) {
                    dat64  = *(uint64_t *) (&svga->vram[svga->memaddr]);
                    dat642 = *(uint64_t *) (&svga->vram[svga->memaddr + 8]);
                    if (swap_word) {
                        dat64  = (dat64 << 32ULL) | (dat64 >> 32ULL);
                        dat642 = (dat64 << 32ULL) | (dat642 >> 32ULL);
                    }
                }
                dat = (((x & 4) ? dat642 : dat64) >> ((x & 3) << 4)) & 0xffff;
            } else if (vram_size == 1) {
                if (!(x & 3)) {
                    dat64 = *(uint64_t *) (&svga->vram[svga->memaddr]);
                    if (swap_word)
                        dat64 = (dat64 << 32ULL) | (dat64 >> 32ULL);
                }
                dat = (dat64 >> ((x & 3) << 4)) & 0xffff;
            } else {
                if (!(x & 1))
                    dat32 = *(uint32_t *) (&svga->vram[svga->memaddr]);
                dat = (dat32 >> ((x & 1) << 4)) & 0xffff;
            }
            dat_ex = (ibm_rgb528_pixel16_t *) &dat;
            if (b555_565 && (b16_dcol != 0x01)) {
                if (swaprb) {
                    temp       = dat_ex->r_;
                    dat_ex->r_ = dat_ex->b_;
                    dat_ex->b_ = temp;
                }
                if (b16_dcol == 0x00) {
                    dat_out.a = 0x00;
                    if (bspr_cnt) {
                        dat_out.r = ramdac->palettes[0][partition | dat_ex->r_];
                        dat_out.g = ramdac->palettes[1][partition | dat_ex->g_];
                        dat_out.b = ramdac->palettes[2][partition | dat_ex->b_];
                    } else {
                        dat_out.r = ramdac->palettes[0][dat_ex->r_ << 3];
                        dat_out.g = ramdac->palettes[1][dat_ex->g_ << 2];
                        dat_out.b = ramdac->palettes[2][dat_ex->b_ << 3];
                    }
                    if ((svga->ramdac_type != RAMDAC_8BIT) && !b6bit_lin) {
                        dat_out.r |= ((dat_out.r & 0xc0) >> 6);
                        dat_out.g |= ((dat_out.g & 0xc0) >> 6);
                        dat_out.b |= ((dat_out.b & 0xc0) >> 6);
                    }
                } else
                    dat_out.pixel = video_16to32[dat_ex->pixel];
            } else {
                if (swaprb) {
                    temp      = dat_ex->r;
                    dat_ex->r = dat_ex->b;
                    dat_ex->b = temp;
                }
                if (by16_pol)
                    dat ^= 0x8000;
                if ((b16_dcol == 0x00) || ((b16_dcol == 0x01) && !(dat & 0x8000))) {
                    dat_out.a = 0x00;
                    if (bspr_cnt) {
                        dat_out.r = ramdac->palettes[0][partition | dat_ex->r];
                        dat_out.g = ramdac->palettes[1][partition | dat_ex->g];
                        dat_out.b = ramdac->palettes[2][partition | dat_ex->b];
                    } else {
                        dat_out.r = ramdac->palettes[0][dat_ex->r << 3];
                        dat_out.g = ramdac->palettes[1][dat_ex->g << 3];
                        dat_out.b = ramdac->palettes[2][dat_ex->b << 3];
                    }
                    if ((svga->ramdac_type != RAMDAC_8BIT) && !b6bit_lin) {
                        dat_out.r |= ((dat_out.r & 0xc0) >> 6);
                        dat_out.g |= ((dat_out.g & 0xc0) >> 6);
                        dat_out.b |= ((dat_out.b & 0xc0) >> 6);
                    }
                } else
                    dat_out.pixel = video_15to32[dat_ex->pixel & 0x7fff];
            }
            if (svga->lowres) {
                p[x << 1] = p[(x << 1) + 1] = dat_out.pixel & 0xffffff;
            } else
                p[x] = dat_out.pixel & 0xffffff;

            if ((vram_size == 3) && ((x & 7) == 7))
                svga->memaddr = (svga->memaddr + 16) & svga->vram_display_mask;
            else if ((vram_size == 1) && ((x & 3) == 3))
                svga->memaddr = (svga->memaddr + 8) & svga->vram_display_mask;
            else if (!vram_size && ((x & 1) == 1))
                svga->memaddr = (svga->memaddr + 4) & svga->vram_display_mask;
        }
    }
}

static void
ref_ibm_rgb528_render_24bpp(svga_t *svga)
{
    uint32_t                  *p;
    ibm_rgb528_pixel32_t      *dat_ex;
    uint32_t                   dat;
    uint64_t                   dat64[6];
    uint8_t                   *dat8      = (uint8_t *) dat64;
    const ibm_rgb528_ramdac_t *ramdac    = (ibm_rgb528_ramdac_t *) svga->ramdac;
    uint8_t                    b24_dcol  = ramdac->indexed_data[0x0d] & 0x01;
    uint8_t                    swaprb    = ramdac->indexed_data[0x72] & 0x80;
    uint8_t                    swap_word = ramdac->indexed_data[0x72] & 0x10;
    uint8_t                    vram_size = ramdac->indexed_data[0x70] & 0x01;
    uint8_t                    b6bit_lin = ramdac->indexed_data[0x07] & 0x80;
    uint8_t                    temp;

    if (((svga->displine + svga->y_add) < 0) ||
        (svga->monitor->target_buffer == NULL) ||
        (svga->monitor->target_buffer->line[svga->displine + svga->y_add] == NULL))
        return;

    if (svga->changedvram[svga->memaddr >> 12] || svga->changedvram[(svga->memaddr >> 12) + 1] || svga->changedvram[(svga->memaddr >> 12) + 2] || svga->fullchange) {
        p = &svga->monitor->target_buffer->line[svga->displine + svga->y_add][svga->x_add];

        if (svga->firstline_draw == 2000)
            svga->firstline_draw = svga->displine;
        svga->lastline_draw = svga->displine;

        for (int x = 0; x <= (svga->hdisp + svga->scrollcache); x++) {
            /* A copy: the next pixel starts in the fourth byte of this one. */
            dat    = 0x00000000;
            dat_ex = (ibm_rgb528_pixel32_t *) &dat;
            if (vram_size == 3) {
                if ((x & 15) == 0) {
                    dat64[0] = *(uint64_t *) (&svga->vram[svga->memaddr & svga->vram_display_mask]);
                    dat64[1] = *(uint64_t *) (&svga->vram[(svga->memaddr + 8) & svga->vram_display_mask]);
                    dat64[2] = *(uint64_t *) (&svga->vram[(svga->memaddr + 16) & svga->vram_display_mask]);
                    dat64[3] = *(uint64_t *) (&svga->vram[(svga->memaddr + 24) & svga->vram_display_mask]);
                    dat64[4] = *(uint64_t *) (&svga->vram[(svga->memaddr + 32) & svga->vram_display_mask]);
                    dat64[5] = *(uint64_t *) (&svga->vram[(svga->memaddr + 40) & svga->vram_display_mask]);
                    if (swap_word) {
                        dat64[0] = (dat64[0] << 32ULL) | (dat64[0] >> 32ULL);
                        dat64[1] = (dat64[1] << 32ULL) | (dat64[1] >> 32ULL);
                        dat64[2] = (dat64[2] << 32ULL) | (dat64[2] >> 32ULL);
                        dat64[3] = (dat64[3] << 32ULL) | (dat64[3] >> 32ULL);
                        dat64[4] = (dat64[4] << 32ULL) | (dat64[4] >> 32ULL);
                        dat64[5] = (dat64[5] << 32ULL) | (dat64[5] >> 32ULL);
                    }
                }
                memcpy(&dat, &dat8[(x & 15) * 3], 3);
            } else if (vram_size == 1) {
                if ((x & 7) == 0) {
                    dat64[0] = *(uint64_t *) (&svga->vram[svga->memaddr & svga->vram_display_mask]);
                    dat64[1] = *(uint64_t *) (&svga->vram[(svga->memaddr + 8) & svga->vram_display_mask]);
                    dat64[2] = *(uint64_t *) (&svga->vram[(svga->memaddr + 16) & svga->vram_display_mask]);
                    if (swap_word) {
                        dat64[0] = (dat64[0] << 32ULL) | (dat64[0] >> 32ULL);
                        dat64[1] = (dat64[1] << 32ULL) | (dat64[1] >> 32ULL);
                        dat64[2] = (dat64[2] << 32ULL) | (dat64[2] >> 32ULL);
                    }
                }
                memcpy(&dat, &dat8[(x & 7) * 3], 3);
            }
            if (swaprb) {
                temp      = dat_ex->r;
                dat_ex->r = dat_ex->b;
                dat_ex->b = temp;
            }
            if (b24_dcol == 0x00) {
                dat_ex->a = 0x00;
                dat_ex->r = ramdac->palettes[0][dat_ex->r];
                dat_ex->g = ramdac->palettes[1][dat_ex->g];
                dat_ex->b = ramdac->palettes[2][dat_ex->b];
                if ((svga->ramdac_type != RAMDAC_8BIT) && !b6bit_lin) {
                    dat_ex->r |= ((dat_ex->r & 0xc0) >> 6);
                    dat_ex->g |= ((dat_ex->g & 0xc0) >> 6);
                    dat_ex->b |= ((dat_ex->b & 0xc0) >> 6);
                }
            }
            if (svga->lowres) {
                p[x << 1] = p[(x << 1) + 1] = dat_ex->pixel & 0xffffff;
            } else
                p[x] = dat_ex->pixel & 0xffffff;

            if ((vram_size == 3) && ((x & 15) == 15))
                svga->memaddr = (svga->memaddr + 48) & svga->vram_display_mask;
            else if ((vram_size == 1) && ((x & 7) == 7))
                svga->memaddr = (svga->memaddr + 24) & svga->vram_display_mask;
        }
    }
}

static void
ref_ibm_rgb528_render_32bpp(svga_t *svga)
{
    uint32_t                  *p;
    ibm_rgb528_pixel32_t      *dat_ex;
    uint32_t                   dat       = 0x00000000;
    uint64_t                   dat64     = 0x0000000000000000ULL;
    uint64_t                   dat642    = 0x0000000000000000ULL;
    const ibm_rgb528_ramdac_t *ramdac    = (ibm_rgb528_ramdac_t *) svga->ramdac;
    uint8_t                    b32_dcol  = ramdac->indexed_data[0x0e] & 0x03;
    uint8_t                    by32_pol  = ramdac->indexed_data[0x0e] & 0x04;
    uint8_t                    swaprb    = ramdac->indexed_data[0x72] & 0x80;
    uint8_t                    swap_word = ramdac->indexed_data[0x72] & 0x10;
    uint8_t                    vram_size = ramdac->indexed_data[0x70] & 0x01;
    uint8_t                    b6bit_lin = ramdac->indexed_data[0x07] & 0x80;
    uint8_t                    temp;

    if (((svga->displine + svga->y_add) < 0) ||
        (svga->monitor->target_buffer == NULL) ||
        (svga->monitor->target_buffer->line[svga->displine + svga->y_add] == NULL))
        return;

    if (svga->changedvram[svga->memaddr >> 12] || svga->changedvram[(svga->memaddr >> 12) + 1] || svga->changedvram[(svga->memaddr >> 12) + 2] || svga->fullchange) {
        p = &svga->monitor->target_buffer->line[svga->displine + svga->y_add][svga->x_add];

        if (svga->firstline_draw == 2000)
            svga->firstline_draw = svga->displine;
        svga->lastline_draw = svga->displine;

        for (int x = 0; x <= (svga->hdisp + svga->scrollcache); x++) {
            if (vram_size == 3) {
                if (!(x & 3)) {
                    dat64  = *(uint64_t *) (&svga->vram[svga->memaddr]);
                    dat642 = *(uint64_t *) (&svga->vram[svga->memaddr + 8]);
                    if (swap_word) {
                        dat64  = (dat64 << 32ULL) | (dat64 >> 32ULL);
                        dat642 = (dat642 << 32ULL) | (dat642 >> 32ULL);
                    }
                }
                dat = (((x & 2) ? dat642 : dat64) >> ((x & 1ULL) << 5ULL)) & 0xffffffff;
            } else if (vram_size == 1) {
                if (!(x & 1)) {
                    dat64 = *(uint64_t *) (&svga->vram[svga->memaddr]);
                    if (swap_word)
                        dat64 = (dat64 << 32ULL) | (dat64 >> 32ULL);
                }
                dat = (dat64 >> ((x & 1ULL) << 5ULL)) & 0xffffffff;
            } else
                dat = *(uint32_t *) (&svga->vram[svga->memaddr]);
            dat_ex = (ibm_rgb528_pixel32_t *) &dat;
            if (swaprb) {
                temp      = dat_ex->r;
                dat_ex->r = dat_ex->b;
                dat_ex->b = temp;
            }
            if ((b32_dcol < 0x03) && by32_pol)
                dat ^= 0x01000000;
            if ((b32_dcol == 0x00) || ((b32_dcol == 0x01) && !(dat & 0x01000000))) {
                dat_ex->a = 0x00;
                dat_ex->r = ramdac->palettes[0][dat_ex->r];
                dat_ex->g = ramdac->palettes[1][dat_ex->g];
                dat_ex->b = ramdac->palettes[2][dat_ex->b];
                if ((svga->ramdac_type != RAMDAC_8BIT) && !b6bit_lin) {
                    dat_ex->r |= ((dat_ex->r & 0xc0) >> 6);
                    dat_ex->g |= ((dat_ex->g & 0xc0) >> 6);
                    dat_ex->b |= ((dat_ex->b & 0xc0) >> 6);
                }
            }
            if (svga->lowres) {
                p[x << 1] = p[(x << 1) + 1] = dat_ex->pixel & 0xffffff;
            } else
                p[x] = dat_ex->pixel & 0xffffff;

            if ((vram_size == 3) && ((x & 3) == 3))
                svga->memaddr = (svga->memaddr + 16) & svga->vram_display_mask;
            else if ((vram_size == 1) && ((x & 1) == 1))
                svga->memaddr = (svga->memaddr + 8) & svga->vram_display_mask;
            else if (!vram_size)
                svga->memaddr = (svga->memaddr + 4) & svga->vram_display_mask;
        }
    }
}
