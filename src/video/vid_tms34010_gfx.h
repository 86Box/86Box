/*
 * 86Box    A hypervisor and IBM PC system emulator that specializes in
 *          running old operating systems and software designed for IBM
 *          PC systems and compatibles from 1981 through fairly recent
 *          system designs based on the PCI bus.
 *
 *          This file is part of the 86Box distribution.
 *
 *          TMS34010 graphics instructions (LINE, PIXBLT, FILL), ported
 *          from MAME. The file includes itself once per pixel size and
 *          pixel processing variant to build the PIXBLT and FILL loops,
 *          and is included once, by vid_tms34010_ops.c.
 *
 *          Literature: TMS34010 User's Guide, SPVU001A, 1988 (cited as
 *          "UG p. <printed> / PDF <page>").
 *
 * Authors: Alex Pasadyn, Zsolt Vasvari, Aaron Giles,
 *          skiretic
 *
 *          Copyright Alex Pasadyn, Zsolt Vasvari, Aaron Giles.
 *          Copyright 2026 skiretic.
 *
 *          This file is derived from MAME (src/devices/cpu/tms34010),
 *          which carries the following license:
 *
 *          Redistribution and use in source and binary forms, with or
 *          without modification, are permitted provided that the
 *          following conditions are met:
 *
 *          1. Redistributions of source code must retain the above
 *             copyright notice, this list of conditions and the following
 *             disclaimer.
 *
 *          2. Redistributions in binary form must reproduce the above
 *             copyright notice, this list of conditions and the following
 *             disclaimer in the documentation and/or other materials
 *             provided with the distribution.
 *
 *          3. Neither the name of the copyright holder nor the names of its
 *             contributors may be used to endorse or promote products
 *             derived from this software without specific prior written
 *             permission.
 *
 *          THIS SOFTWARE IS PROVIDED BY THE COPYRIGHT HOLDERS AND
 *          CONTRIBUTORS "AS IS" AND ANY EXPRESS OR IMPLIED WARRANTIES,
 *          INCLUDING, BUT NOT LIMITED TO, THE IMPLIED WARRANTIES OF
 *          MERCHANTABILITY AND FITNESS FOR A PARTICULAR PURPOSE ARE
 *          DISCLAIMED. IN NO EVENT SHALL THE COPYRIGHT HOLDER OR
 *          CONTRIBUTORS BE LIABLE FOR ANY DIRECT, INDIRECT, INCIDENTAL,
 *          SPECIAL, EXEMPLARY, OR CONSEQUENTIAL DAMAGES (INCLUDING, BUT NOT
 *          LIMITED TO, PROCUREMENT OF SUBSTITUTE GOODS OR SERVICES; LOSS OF
 *          USE, DATA, OR PROFITS; OR BUSINESS INTERRUPTION) HOWEVER CAUSED
 *          AND ON ANY THEORY OF LIABILITY, WHETHER IN CONTRACT, STRICT
 *          LIABILITY, OR TORT (INCLUDING NEGLIGENCE OR OTHERWISE) ARISING IN
 *          ANY WAY OUT OF THE USE OF THIS SOFTWARE, EVEN IF ADVISED OF THE
 *          POSSIBILITY OF SUCH DAMAGE.
 */
#ifndef RECURSIVE_INCLUDE

/* Window check for a LINE pixel, UG 7.10.1-7.10.3, p. 7-26..7-27 /
   PDF 171-172. Mode 1 never writes and stops the LINE on the first pixel
   inside the window; mode 2 stops it on the first pixel outside; mode 3
   only drops the pixels outside. V follows the last pixel checked. A LINE
   stopped this way is not resumed (UG p. 12-102 / PDF 375); the UG does
   not give the B-file contents after the stop, so they are left as they
   are at the stopping pixel. Returns -1 to stop, otherwise whether to
   draw. */
static int
line_window(tms34010_t *gsp)
{
    int inside = (DADDR_X() >= WSTART_X()) && (DADDR_X() <= WEND_X()) && (DADDR_Y() >= WSTART_Y()) && (DADDR_Y() <= WEND_Y());

    CLR_V();
    if (!inside)
        SET_V_LOG(1);

    switch (WINDOW_CHECKING()) {
        case 1:
            return inside ? -1 : 0;
        case 2:
            return inside ? 1 : -1;
        default:
            return inside;
    }
}

/* LINE, UG p. 12-99..12-106 / PDF 372-379. Each pass draws one pixel and
   backs the PC up to the LINE opcode, with the P flag marking the
   instruction as started, so interrupts can be taken between pixels. */
static void
line(tms34010_t *gsp, uint16_t op)
{
    if (!P_FLAG()) {
        gsp->st |= STBIT_P;
        TEMP() = (op & 0x80) ? 1 : 0; /* boundary value depends on the algorithm */
    }

    if (COUNT() > 0) {
        int16_t x1;
        int16_t y1;
        int     draw = 1;

        COUNT()--;
        if (WINDOW_CHECKING() != 0) {
            draw = line_window(gsp);
            if (draw < 0) {
                gsp->st &= ~STBIT_P;
                IOREG(REG_INTPEND) |= TMS34010_WV;
                check_interrupt();
                COUNT_UNKNOWN_CYCLES(2);
                return;
            }
        }
        if (draw)
            WPIXEL(DXYTOL(DADDR_XY()), COLOR1());

        if (SADDR() >= TEMP()) {
            SADDR() += DYDX_Y() * 2 - DYDX_X() * 2;
            x1 = INC1_X();
            y1 = INC1_Y();
        } else {
            SADDR() += DYDX_Y() * 2;
            x1 = INC2_X();
            y1 = INC2_Y();
        }
        DADDR_X() += x1;
        DADDR_Y() += y1;

        COUNT_UNKNOWN_CYCLES(2);
        gsp->pc -= 0x10; /* not done yet, check for interrupts and restart instruction */
        return;
    }
    gsp->st &= ~STBIT_P;
}

/*
cases:
* window modes (0,1,2,3)
* boolean/arithmetic ops (16+6)
* transparency (on/off)
* plane masking
* directions (left->right/right->left, top->bottom/bottom->top)
*/

/* Preclips an XY destination array to the window (UG 7.10, p. 7-25..7-27 /
   PDF 170-172). Mode 1 sets V before clipping and the caller requests the
   interrupt when anything is left. Mode 2 writes nothing unless the whole
   array lies inside the window: otherwise V is set, the window violation
   interrupt is requested and *dx is zeroed so the caller stops. */
static int
apply_window(tms34010_t *gsp, int srcbpp, uint32_t *srcaddr, tms34010_xy_t *dst, int *dx, int *dy)
{
    /* apply the window */
    if (WINDOW_CHECKING() == 0)
        return 0;
    else {
        int sx = dst->x;
        int sy = dst->y;
        int ex = sx + *dx - 1;
        int ey = sy + *dy - 1;
        int diff;
        int cycles  = 3;
        int clipped = 0;

        CLR_V();
        if (WINDOW_CHECKING() == 1)
            SET_V_LOG(1);

        /* clip X */
        diff = WSTART_X() - sx;
        if (diff > 0) {
            if (srcaddr)
                *srcaddr += diff * srcbpp;
            sx += diff;
            SET_V_LOG(1);
            clipped = 1;
        }
        diff = ex - WEND_X();
        if (diff > 0) {
            ex -= diff;
            SET_V_LOG(1);
            clipped = 1;
        }

        /* clip Y */
        diff = WSTART_Y() - sy;
        if (diff > 0) {
            if (srcaddr)
                *srcaddr += diff * gsp->convsp;

            sy += diff;
            SET_V_LOG(1);
            clipped = 1;
        }
        diff = ey - WEND_Y();
        if (diff > 0) {
            ey -= diff;
            SET_V_LOG(1);
            clipped = 1;
        }

        if ((WINDOW_CHECKING() == 2) && clipped) {
            *dx = 0;
            IOREG(REG_INTPEND) |= TMS34010_WV;
            check_interrupt();
            return cycles;
        }

        /* compute cycles */
        if (*dx != ex - sx + 1 || *dy != ey - sy + 1) {
            if (dst->x != sx || dst->y != sy)
                cycles += 11;
            else
                cycles += 3;
        } else if (dst->x != sx || dst->y != sy)
            cycles += 7;

        /* update the values */
        dst->x = sx;
        dst->y = sy;
        *dx    = ex - sx + 1;
        *dy    = ey - sy + 1;
        return cycles;
    }
}

/*******************************************************************

    About the timing of gfx operations:

    The 34010 manual lists a fairly intricate and accurate way of
    computing cycle timings for graphics ops. However, there are
    enough typos and misleading statements to make the reliability
    of the timing info questionable.

    So, to address this, here is a simplified approximate version
    of the timing.

        timing = setup + (srcwords * 2 + dstwords * gfxop) * rows

    Each read access takes 2 cycles. Each gfx operation has
    its own timing as specified in the 34010 manual. So, it's 2
    cycles per read plus gfxop cycles per operation.

*******************************************************************/

static int
compute_fill_cycles(int left_partials, int right_partials, int full_words, int op_timing)
{
    int dstwords;

    if (left_partials)
        full_words += 1;
    if (right_partials)
        full_words += 1;
    dstwords = full_words;

    return (dstwords * op_timing);
}

static int
compute_pixblt_cycles(int left_partials, int right_partials, int full_words, int op_timing)
{
    int srcwords;
    int dstwords;

    if (left_partials)
        full_words += 1;
    if (right_partials)
        full_words += 1;
    srcwords = full_words;
    dstwords = full_words;

    return (dstwords * op_timing + srcwords * 2) + 2;
}

static int
compute_pixblt_b_cycles(int left_partials, int right_partials, int full_words, int rows, int op_timing, int bpp)
{
    int srcwords;
    int dstwords;

    if (left_partials)
        full_words += 1;
    if (right_partials)
        full_words += 1;
    srcwords = full_words * bpp / 16;
    dstwords = full_words;

    return (dstwords * op_timing + srcwords * 2) * rows + 2;
}

/* Word access for the PIXBLT and FILL loops. Pixel reads see the bits
   PMASK protects as 0, and writes leave those bits as they are in memory
   (UG 7.6, p. 7-12..7-14 / PDF 157-159). */
static uint16_t
memory_raw_r(tms34010_t *gsp, uint32_t offset)
{
    return tms34010_read_word(gsp, offset);
}

static uint16_t
memory_r(tms34010_t *gsp, uint32_t offset)
{
    return tms34010_read_word(gsp, offset) & ~gsp->pmask32;
}

static void
memory_w(tms34010_t *gsp, uint32_t offset, uint16_t data)
{
    if (gsp->pmask32) {
        uint16_t pm = gsp->pmask32;

        data = (data & ~pm) | (tms34010_read_word(gsp, offset) & pm);
    }
    tms34010_write_word(gsp, offset, data);
}

/* Shift register handling */
static void
shiftreg_w(tms34010_t *gsp, uint32_t offset, UNUSED(uint16_t data))
{
    if (gsp->from_shiftreg)
        gsp->from_shiftreg(gsp->priv, offset, gsp->shiftreg);
    else
        tms34010_log("TMS34010: shift register write with no board hook, PC = %08X\n", gsp->pc);
}

static uint16_t
shiftreg_r(tms34010_t *gsp, uint32_t offset)
{
    if (gsp->to_shiftreg)
        gsp->to_shiftreg(gsp->priv, offset, gsp->shiftreg);
    else
        tms34010_log("TMS34010: shift register read with no board hook, PC = %08X\n", gsp->pc);
    return gsp->shiftreg[0];
}

static uint16_t
dummy_shiftreg_r(tms34010_t *gsp, UNUSED(uint32_t offset))
{
    return gsp->shiftreg[0];
}

/* Pixel processing for PIXBLT and FILL, UG Tables 7-1 and 7-2, p. 7-15 /
   PDF 160. srcpix and mask sit at the destination pixel's position in
   dstpix. */
static uint32_t pixel_op00(UNUSED(uint32_t dstpix), UNUSED(uint32_t mask), uint32_t srcpix) { return srcpix; }
static uint32_t pixel_op01(uint32_t dstpix, UNUSED(uint32_t mask), uint32_t srcpix) { return srcpix & dstpix; }
static uint32_t pixel_op02(uint32_t dstpix, UNUSED(uint32_t mask), uint32_t srcpix) { return srcpix & ~dstpix; }
static uint32_t pixel_op03(UNUSED(uint32_t dstpix), UNUSED(uint32_t mask), UNUSED(uint32_t srcpix)) { return 0; }
static uint32_t pixel_op04(uint32_t dstpix, uint32_t mask, uint32_t srcpix) { return (srcpix | ~dstpix) & mask; }
static uint32_t pixel_op05(uint32_t dstpix, uint32_t mask, uint32_t srcpix) { return ~(srcpix ^ dstpix) & mask; }
static uint32_t pixel_op06(uint32_t dstpix, uint32_t mask, UNUSED(uint32_t srcpix)) { return ~dstpix & mask; }
static uint32_t pixel_op07(uint32_t dstpix, uint32_t mask, uint32_t srcpix) { return ~(srcpix | dstpix) & mask; }
static uint32_t pixel_op08(uint32_t dstpix, uint32_t mask, uint32_t srcpix) { return (srcpix | dstpix) & mask; }
static uint32_t pixel_op09(uint32_t dstpix, uint32_t mask, UNUSED(uint32_t srcpix)) { return dstpix & mask; }
static uint32_t pixel_op10(uint32_t dstpix, uint32_t mask, uint32_t srcpix) { return (srcpix ^ dstpix) & mask; }
static uint32_t pixel_op11(uint32_t dstpix, uint32_t mask, uint32_t srcpix) { return (~srcpix & dstpix) & mask; }
static uint32_t pixel_op12(UNUSED(uint32_t dstpix), uint32_t mask, UNUSED(uint32_t srcpix)) { return mask; }
/* 01101 is NOT source OR destination. */
static uint32_t pixel_op13(uint32_t dstpix, uint32_t mask, uint32_t srcpix) { return (~srcpix | dstpix) & mask; }
static uint32_t pixel_op14(uint32_t dstpix, uint32_t mask, uint32_t srcpix) { return ~(srcpix & dstpix) & mask; }
static uint32_t pixel_op15(UNUSED(uint32_t dstpix), uint32_t mask, uint32_t srcpix) { return srcpix ^ mask; }
static uint32_t pixel_op16(uint32_t dstpix, uint32_t mask, uint32_t srcpix) { return (srcpix + dstpix) & mask; }
static uint32_t pixel_op17(uint32_t dstpix, uint32_t mask, uint32_t srcpix) { uint32_t tmp = srcpix + (dstpix & mask); return (tmp > mask) ? mask : tmp; }
static uint32_t pixel_op18(uint32_t dstpix, uint32_t mask, uint32_t srcpix) { return (dstpix - srcpix) & mask; }
/* 10011 subtracts the source from the destination, stopping at 0 (UG
   p. 6-14 / PDF 107). */
static uint32_t pixel_op19(uint32_t dstpix, uint32_t mask, uint32_t srcpix) { dstpix &= mask; return (dstpix > srcpix) ? dstpix - srcpix : 0; }
static uint32_t pixel_op20(uint32_t dstpix, uint32_t mask, uint32_t srcpix) { dstpix &= mask; return (srcpix > dstpix) ? srcpix : dstpix; }
static uint32_t pixel_op21(uint32_t dstpix, uint32_t mask, uint32_t srcpix) { dstpix &= mask; return (srcpix < dstpix) ? srcpix : dstpix; }

static uint32_t (*const pixel_op_table[32])(uint32_t dstpix, uint32_t mask, uint32_t srcpix) = {
    pixel_op00, pixel_op01, pixel_op02, pixel_op03, pixel_op04, pixel_op05, pixel_op06, pixel_op07,
    pixel_op08, pixel_op09, pixel_op10, pixel_op11, pixel_op12, pixel_op13, pixel_op14, pixel_op15,
    pixel_op16, pixel_op17, pixel_op18, pixel_op19, pixel_op20, pixel_op21, pixel_op00, pixel_op00,
    pixel_op00, pixel_op00, pixel_op00, pixel_op00, pixel_op00, pixel_op00, pixel_op00, pixel_op00
};

static const uint8_t pixel_op_timing_table[33] = {
    2, 4, 4, 4, 4, 4, 4, 4, 4, 4, 4, 4, 4, 4, 4, 4, 4, 5, 5, 6, 5, 5, 2, 2, 2, 2, 2, 2, 2, 2, 2, 2, 2
};

#define RECURSIVE_INCLUDE

/* The result of pixel processing loses the bits PMASK protects before the
   transparency test (UG p. 7-16 / PDF 161). pmask32 is 0 without a plane
   mask. */

/* non-transparent replace ops */
#define PIXEL_OP(src, mask, pixel) pixel &= ~gsp->pmask32
#define PIXEL_OP_TIMING            2
#define PIXEL_OP_REQUIRES_SOURCE   0
#define TRANSPARENCY               0

#define BITS_PER_PIXEL     1
#define FUNCTION_NAME(base) base##_1_op0
#include "vid_tms34010_gfx.h"
#undef FUNCTION_NAME
#undef BITS_PER_PIXEL

#define BITS_PER_PIXEL     2
#define FUNCTION_NAME(base) base##_2_op0
#include "vid_tms34010_gfx.h"
#undef FUNCTION_NAME
#undef BITS_PER_PIXEL

#define BITS_PER_PIXEL     4
#define FUNCTION_NAME(base) base##_4_op0
#include "vid_tms34010_gfx.h"
#undef FUNCTION_NAME
#undef BITS_PER_PIXEL

#define BITS_PER_PIXEL     8
#define FUNCTION_NAME(base) base##_8_op0
#include "vid_tms34010_gfx.h"
#undef FUNCTION_NAME
#undef BITS_PER_PIXEL

#define BITS_PER_PIXEL     16
#define FUNCTION_NAME(base) base##_16_op0
#include "vid_tms34010_gfx.h"
#undef FUNCTION_NAME
#undef BITS_PER_PIXEL

#undef TRANSPARENCY
#undef PIXEL_OP_REQUIRES_SOURCE
#undef PIXEL_OP_TIMING
#undef PIXEL_OP

/* non-transparent pixel processing ops */
#define PIXEL_OP(src, mask, pixel) pixel = gsp->pixel_op(src, mask, pixel) & ~gsp->pmask32
#define PIXEL_OP_TIMING            gsp->pixel_op_timing
#define PIXEL_OP_REQUIRES_SOURCE   1
#define TRANSPARENCY               0

#define BITS_PER_PIXEL     1
#define FUNCTION_NAME(base) base##_1_opx
#include "vid_tms34010_gfx.h"
#undef FUNCTION_NAME
#undef BITS_PER_PIXEL

#define BITS_PER_PIXEL     2
#define FUNCTION_NAME(base) base##_2_opx
#include "vid_tms34010_gfx.h"
#undef FUNCTION_NAME
#undef BITS_PER_PIXEL

#define BITS_PER_PIXEL     4
#define FUNCTION_NAME(base) base##_4_opx
#include "vid_tms34010_gfx.h"
#undef FUNCTION_NAME
#undef BITS_PER_PIXEL

#define BITS_PER_PIXEL     8
#define FUNCTION_NAME(base) base##_8_opx
#include "vid_tms34010_gfx.h"
#undef FUNCTION_NAME
#undef BITS_PER_PIXEL

#define BITS_PER_PIXEL     16
#define FUNCTION_NAME(base) base##_16_opx
#include "vid_tms34010_gfx.h"
#undef FUNCTION_NAME
#undef BITS_PER_PIXEL

#undef TRANSPARENCY
#undef PIXEL_OP_REQUIRES_SOURCE
#undef PIXEL_OP_TIMING
#undef PIXEL_OP

/* transparent replace ops */
#define PIXEL_OP(src, mask, pixel) pixel &= ~gsp->pmask32
#define PIXEL_OP_REQUIRES_SOURCE   0
#define PIXEL_OP_TIMING            4
#define TRANSPARENCY               1

#define BITS_PER_PIXEL     1
#define FUNCTION_NAME(base) base##_1_op0_trans
#include "vid_tms34010_gfx.h"
#undef FUNCTION_NAME
#undef BITS_PER_PIXEL

#define BITS_PER_PIXEL     2
#define FUNCTION_NAME(base) base##_2_op0_trans
#include "vid_tms34010_gfx.h"
#undef FUNCTION_NAME
#undef BITS_PER_PIXEL

#define BITS_PER_PIXEL     4
#define FUNCTION_NAME(base) base##_4_op0_trans
#include "vid_tms34010_gfx.h"
#undef FUNCTION_NAME
#undef BITS_PER_PIXEL

#define BITS_PER_PIXEL     8
#define FUNCTION_NAME(base) base##_8_op0_trans
#include "vid_tms34010_gfx.h"
#undef FUNCTION_NAME
#undef BITS_PER_PIXEL

#define BITS_PER_PIXEL     16
#define FUNCTION_NAME(base) base##_16_op0_trans
#include "vid_tms34010_gfx.h"
#undef FUNCTION_NAME
#undef BITS_PER_PIXEL

#undef TRANSPARENCY
#undef PIXEL_OP_REQUIRES_SOURCE
#undef PIXEL_OP_TIMING
#undef PIXEL_OP

/* transparent pixel processing ops */
#define PIXEL_OP(src, mask, pixel) pixel = gsp->pixel_op(src, mask, pixel) & ~gsp->pmask32
#define PIXEL_OP_REQUIRES_SOURCE   1
#define PIXEL_OP_TIMING            (2 + gsp->pixel_op_timing)
#define TRANSPARENCY               1

#define BITS_PER_PIXEL     1
#define FUNCTION_NAME(base) base##_1_opx_trans
#include "vid_tms34010_gfx.h"
#undef FUNCTION_NAME
#undef BITS_PER_PIXEL

#define BITS_PER_PIXEL     2
#define FUNCTION_NAME(base) base##_2_opx_trans
#include "vid_tms34010_gfx.h"
#undef FUNCTION_NAME
#undef BITS_PER_PIXEL

#define BITS_PER_PIXEL     4
#define FUNCTION_NAME(base) base##_4_opx_trans
#include "vid_tms34010_gfx.h"
#undef FUNCTION_NAME
#undef BITS_PER_PIXEL

#define BITS_PER_PIXEL     8
#define FUNCTION_NAME(base) base##_8_opx_trans
#include "vid_tms34010_gfx.h"
#undef FUNCTION_NAME
#undef BITS_PER_PIXEL

#define BITS_PER_PIXEL     16
#define FUNCTION_NAME(base) base##_16_opx_trans
#include "vid_tms34010_gfx.h"
#undef FUNCTION_NAME
#undef BITS_PER_PIXEL

#undef TRANSPARENCY
#undef PIXEL_OP_REQUIRES_SOURCE
#undef PIXEL_OP_TIMING
#undef PIXEL_OP

/* Loop variants by [pixel size][pixel processing on][transparency]. */
#define GFX_VARIANTS(base)                                                    \
    {                                                                         \
        { { base##_1_op0, base##_1_op0_trans }, { base##_1_opx, base##_1_opx_trans } },     \
        { { base##_2_op0, base##_2_op0_trans }, { base##_2_opx, base##_2_opx_trans } },     \
        { { base##_4_op0, base##_4_op0_trans }, { base##_4_opx, base##_4_opx_trans } },     \
        { { base##_8_op0, base##_8_op0_trans }, { base##_8_opx, base##_8_opx_trans } },     \
        { { base##_16_op0, base##_16_op0_trans }, { base##_16_opx, base##_16_opx_trans } } \
    }

static void (*const pixblt_op_table[5][2][2])(tms34010_t *gsp, int src_is_linear, int dst_is_linear)   = GFX_VARIANTS(pixblt);
static void (*const pixblt_r_op_table[5][2][2])(tms34010_t *gsp, int src_is_linear, int dst_is_linear) = GFX_VARIANTS(pixblt_r);
static void (*const pixblt_b_op_table[5][2][2])(tms34010_t *gsp, int dst_is_linear)                    = GFX_VARIANTS(pixblt_b);
static void (*const fill_op_table[5][2][2])(tms34010_t *gsp, int dst_is_linear)                        = GFX_VARIANTS(fill);

/* PSIZE to loop variant; MAME's mapping, which the UG does not define for
   values other than 1, 2, 4, 8 and 16 (UG p. 6-45 / PDF 138). */
static const uint8_t pixelsize_lookup[32] = {
    0, 0, 1, 1, 2, 2, 2, 2, 3, 3, 3, 3, 3, 3, 3, 3, 4, 4, 4, 4, 4, 4, 4, 4, 4, 4, 4, 4, 4, 4, 4, 4
};

/* Picks the pixel processing for a PIXBLT or FILL from CONTROL. Loop
   variant 5 is the modeled 32-bit pixel of PSIZE 20h, below. */
static int
gfx_setup(tms34010_t *gsp, int *psize, int *trans)
{
    int rop = (IOREG(REG_CONTROL) >> 10) & 0x1f;

    *psize                = (IOREG(REG_PSIZE) == 0x20) ? 5 : pixelsize_lookup[IOREG(REG_PSIZE) & 0x1f];
    *trans                = (IOREG(REG_CONTROL) & 0x20) >> 5;
    gsp->pixel_op         = pixel_op_table[rop];
    gsp->pixel_op_timing  = pixel_op_timing_table[rop];
    return rop != 0;
}

/* PIXBLT and FILL use B10-B14 as temporaries and change them (UG p. 5-17 /
   PDF 84, Table 12-7 p. 12-28 / PDF 301). The values they leave are not
   documented; COUNT run down to 0 is modeled. While P is set the
   instruction is still in progress. */
static void
gfx_done(tms34010_t *gsp)
{
    if (!P_FLAG())
        COUNT() = 0;
}

/* 32-bit pixels. The TMS34010 leaves PSIZE 20h undefined (UG p. 6-45 /
   PDF 138); it is modeled on the TMS34020, where PSIZE 20h is a 32-bit
   pixel for XY conversion and for FILL and PIXBLT (TMS34020 UG p. 4-77 /
   PDF 170). A pixel is two words, low word first. The cycle counts are
   modeled as for two 16-bit pixels. */
typedef struct gfx32_t {
    void     (*word_write)(tms34010_t *gsp, uint32_t offset, uint16_t data);
    uint16_t (*word_read)(tms34010_t *gsp, uint32_t offset);
    int        opx;
    int        trans;
    int        timing;
} gfx32_t;

static void
gfx32_init(tms34010_t *gsp, gfx32_t *g, int opx, int trans, int fill)
{
    if (IOREG(REG_DPYCTL) & 0x0800) {
        g->word_write = shiftreg_w;
        g->word_read  = fill ? dummy_shiftreg_r : shiftreg_r;
    } else {
        g->word_write = memory_w;
        g->word_read  = memory_r;
    }
    g->opx   = opx;
    g->trans = trans;
    if (opx)
        g->timing = trans ? (2 + gsp->pixel_op_timing) : gsp->pixel_op_timing;
    else
        g->timing = trans ? 4 : 2;
}

static uint32_t
gfx32_read(tms34010_t *gsp, const gfx32_t *g, uint32_t a)
{
    return g->word_read(gsp, a) | ((uint32_t) g->word_read(gsp, a + 0x10) << 16);
}

/* One pixel through pixel processing, PMASK and transparency, as the
   smaller sizes do it. */
static void
gfx32_pixel(tms34010_t *gsp, const gfx32_t *g, uint32_t a, uint32_t pixel)
{
    uint32_t dst = 0;

    if (g->opx || g->trans)
        dst = gfx32_read(gsp, g, a);
    if (g->opx) {
        if (gsp->pixel_op == pixel_op17) {
            uint64_t sum = (uint64_t) pixel + dst;

            pixel = (sum > 0xffffffffULL) ? 0xffffffff : (uint32_t) sum;
        } else
            pixel = gsp->pixel_op(dst, 0xffffffff, pixel);
    }
    pixel &= ~gsp->pmask32;
    if (g->trans && !pixel)
        return;
    g->word_write(gsp, a, pixel & 0xffff);
    g->word_write(gsp, a + 0x10, pixel >> 16);
}

static void
gfx32_eat(tms34010_t *gsp, int src_update, int src_is_linear, int dst_is_linear)
{
    if (gsp->gfxcycles > gsp->icount) {
        gsp->gfxcycles -= gsp->icount;
        gsp->icount = 0;
        gsp->pc -= 0x10;
    } else {
        gsp->icount -= gsp->gfxcycles;
        gsp->st &= ~STBIT_P;
        if (src_update) {
            if (src_is_linear)
                SADDR() += DYDX_Y() * SPTCH();
            else
                SADDR_Y() += DYDX_Y();
        }
        if (dst_is_linear)
            DADDR() += DYDX_Y() * DPTCH();
        else
            DADDR_Y() += DYDX_Y();
    }
}

/* Clips an XY destination and handles window mode 1. Returns 0 when
   nothing is to be drawn. */
static int
gfx32_dest(tms34010_t *gsp, int srcbpp, uint32_t *saddr, int dst_is_linear, uint32_t *daddr, int *dx, int *dy, int cycles)
{
    tms34010_xy_t dstxy = { 0, 0 };

    if (!dst_is_linear) {
        dstxy = DADDR_XY();
        gsp->gfxcycles += cycles + apply_window(gsp, srcbpp, saddr, &dstxy, dx, dy);
        *daddr = DXYTOL(dstxy);
    } else
        *daddr = DADDR();
    *daddr &= ~0x1f;

    if ((*dx <= 0) || (*dy <= 0))
        return 0;

    if ((WINDOW_CHECKING() == 1) && !dst_is_linear) {
        CLR_V();
        DADDR_XY() = dstxy;
        DYDX_X()   = *dx;
        DYDX_Y()   = *dy;
        IOREG(REG_INTPEND) |= TMS34010_WV;
        check_interrupt();
        return 0;
    }
    return 1;
}

static void
fill_32(tms34010_t *gsp, int dst_is_linear, int opx, int trans)
{
    if (!P_FLAG()) {
        gfx32_t  g;
        uint32_t daddr;
        int      dx = (int16_t) DYDX_X();
        int      dy = (int16_t) DYDX_Y();

        gfx32_init(gsp, &g, opx, trans, 1);
        gsp->gfxcycles = 4;
        if (!gfx32_dest(gsp, 0, NULL, dst_is_linear, &daddr, &dx, &dy, 2))
            return;

        gsp->gfxcycles += 2;
        gsp->st |= STBIT_P;
        for (int y = 0; y < dy; y++) {
            gsp->gfxcycles += compute_fill_cycles(0, 0, dx * 2, g.timing);
            for (int x = 0; x < dx; x++)
                gfx32_pixel(gsp, &g, daddr + (x << 5), COLOR1());
            daddr += DPTCH();
        }
    }
    gfx32_eat(gsp, 0, 0, dst_is_linear);
}

static void
pixblt_b_32(tms34010_t *gsp, int dst_is_linear, int opx, int trans)
{
    if (!P_FLAG()) {
        gfx32_t  g;
        uint32_t saddr = SADDR();
        uint32_t daddr;
        int      dx = (int16_t) DYDX_X();
        int      dy = (int16_t) DYDX_Y();

        gfx32_init(gsp, &g, opx, trans, 0);
        gsp->gfxcycles = 4;
        if (!gfx32_dest(gsp, 1, &saddr, dst_is_linear, &daddr, &dx, &dy, 2))
            return;

        gsp->st |= STBIT_P;
        for (int y = 0; y < dy; y++) {
            gsp->gfxcycles += compute_fill_cycles(0, 0, dx * 2, g.timing) + ((dx + 15) >> 4) * 2;
            for (int x = 0; x < dx; x++) {
                uint32_t s   = saddr + x;
                uint16_t src = (IOREG(REG_DPYCTL) & 0x0800) ? shiftreg_r(gsp, s & ~0x0f) : memory_raw_r(gsp, s & ~0x0f);

                gfx32_pixel(gsp, &g, daddr + (x << 5), ((src >> (s & 0x0f)) & 1) ? COLOR1() : COLOR0());
            }
            saddr += SPTCH();
            daddr += DPTCH();
        }
        gsp->gfxcycles += 2;
    }
    gfx32_eat(gsp, 1, 1, dst_is_linear);
}

/* PBH copies each row from its right end, PBV the rows from the bottom
   (UG p. 6-12..6-13 / PDF 105-106). */
static void
pixblt_32(tms34010_t *gsp, int src_is_linear, int dst_is_linear, int opx, int trans)
{
    if (!P_FLAG()) {
        gfx32_t  g;
        uint32_t saddr = src_is_linear ? SADDR() : SXYTOL(SADDR_XY());
        uint32_t daddr;
        int      dx = (int16_t) DYDX_X();
        int      dy = (int16_t) DYDX_Y();
        int      xreverse;
        int      yreverse;

        gfx32_init(gsp, &g, opx, trans, 0);
        gsp->gfxcycles = 7 + (src_is_linear ? 0 : 2);
        if (!gfx32_dest(gsp, 32, &saddr, dst_is_linear, &daddr, &dx, &dy, 2 + !src_is_linear))
            return;
        saddr &= ~0x1f;

        /* As for the smaller sizes, a linear-to-linear transfer starts
           from SADDR and DADDR as given: with PBH they address the right
           end of the row, and PBV only reverses the pitch. */
        xreverse = !!PBH();
        yreverse = (IOREG(REG_CONTROL) >> 9) & 1;
        if (src_is_linear && dst_is_linear) {
            if (xreverse) {
                saddr -= dx << 5;
                daddr -= dx << 5;
            }
        } else if (yreverse) {
            saddr += (dy - 1) * gsp->convsp;
            daddr += (dy - 1) * gsp->convdp;
        }

        gsp->st |= STBIT_P;
        for (int y = 0; y < dy; y++) {
            gsp->gfxcycles += compute_pixblt_cycles(0, 0, dx * 2, g.timing);
            for (int i = 0; i < dx; i++) {
                int      x   = xreverse ? (dx - 1 - i) : i;
                uint32_t src = gfx32_read(gsp, &g, saddr + (x << 5));

                gfx32_pixel(gsp, &g, daddr + (x << 5), src);
            }
            if (!yreverse) {
                saddr += SPTCH();
                daddr += DPTCH();
            } else {
                saddr -= SPTCH();
                daddr -= DPTCH();
            }
        }
    }
    gfx32_eat(gsp, 1, src_is_linear, dst_is_linear);
}

static void
pixblt_b_l(tms34010_t *gsp, UNUSED(uint16_t op))
{
    int psize;
    int trans;
    int rop = gfx_setup(gsp, &psize, &trans);

    if (psize == 5)
        pixblt_b_32(gsp, 1, rop, trans);
    else
        pixblt_b_op_table[psize][rop][trans](gsp, 1);
    gfx_done(gsp);
}

static void
pixblt_b_xy(tms34010_t *gsp, UNUSED(uint16_t op))
{
    int psize;
    int trans;
    int rop = gfx_setup(gsp, &psize, &trans);

    if (psize == 5)
        pixblt_b_32(gsp, 0, rop, trans);
    else
        pixblt_b_op_table[psize][rop][trans](gsp, 0);
    gfx_done(gsp);
}

/* PBH picks the right-to-left loops (UG p. 6-12 / PDF 105). */
static void
pixblt_any(tms34010_t *gsp, int src_is_linear, int dst_is_linear)
{
    int psize;
    int trans;
    int rop = gfx_setup(gsp, &psize, &trans);

    if (psize == 5)
        pixblt_32(gsp, src_is_linear, dst_is_linear, rop, trans);
    else if (!PBH())
        pixblt_op_table[psize][rop][trans](gsp, src_is_linear, dst_is_linear);
    else
        pixblt_r_op_table[psize][rop][trans](gsp, src_is_linear, dst_is_linear);
    gfx_done(gsp);
}

static void pixblt_l_l(tms34010_t *gsp, UNUSED(uint16_t op)) { pixblt_any(gsp, 1, 1); }
static void pixblt_l_xy(tms34010_t *gsp, UNUSED(uint16_t op)) { pixblt_any(gsp, 1, 0); }
static void pixblt_xy_l(tms34010_t *gsp, UNUSED(uint16_t op)) { pixblt_any(gsp, 0, 1); }
static void pixblt_xy_xy(tms34010_t *gsp, UNUSED(uint16_t op)) { pixblt_any(gsp, 0, 0); }

static void
fill_l(tms34010_t *gsp, UNUSED(uint16_t op))
{
    int psize;
    int trans;
    int rop = gfx_setup(gsp, &psize, &trans);

    if (psize == 5)
        fill_32(gsp, 1, rop, trans);
    else
        fill_op_table[psize][rop][trans](gsp, 1);
    gfx_done(gsp);
}

static void
fill_xy(tms34010_t *gsp, UNUSED(uint16_t op))
{
    int psize;
    int trans;
    int rop = gfx_setup(gsp, &psize, &trans);

    if (psize == 5)
        fill_32(gsp, 0, rop, trans);
    else
        fill_op_table[psize][rop][trans](gsp, 0);
    gfx_done(gsp);
}

#else

#undef PIXELS_PER_WORD
#undef PIXEL_MASK

#define PIXELS_PER_WORD (16 / BITS_PER_PIXEL)
#define PIXEL_MASK ((1 << BITS_PER_PIXEL) - 1)

static void FUNCTION_NAME(pixblt)(tms34010_t *gsp, int src_is_linear, int dst_is_linear)
{
    /* if this is the first time through, perform the operation */
    if (!P_FLAG())
    {
        int dx, dy, x, y, /*words,*/ yreverse;
        void     (*word_write)(tms34010_t *gsp, uint32_t offset, uint16_t data);
        uint16_t (*word_read)(tms34010_t *gsp, uint32_t offset);
        uint32_t readwrites = 0;
        uint32_t saddr, daddr;
        tms34010_xy_t dstxy = { 0, 0 };

        /* determine read/write functions */
        if (IOREG(REG_DPYCTL) & 0x0800)
        {
            word_write = shiftreg_w;
            word_read = shiftreg_r;
        }
        else
        {
            word_write = memory_w;
            word_read = memory_r;
        }

        /* compute the starting addresses */
        saddr = src_is_linear ? SADDR() : SXYTOL(SADDR_XY());

        /* compute the bounds of the operation */
        dx = (int16_t)DYDX_X();
        dy = (int16_t)DYDX_Y();

        /* apply the window for non-linear destinations */
        gsp->gfxcycles = 7 + (src_is_linear ? 0 : 2);
        if (!dst_is_linear)
        {
            dstxy = DADDR_XY();
            gsp->gfxcycles += 2 + (!src_is_linear) + apply_window(gsp, BITS_PER_PIXEL, &saddr, &dstxy, &dx, &dy);
            daddr = DXYTOL(dstxy);
        }
        else
            daddr = DADDR();
        daddr &= ~(BITS_PER_PIXEL - 1);

        /* bail if we're clipped */
        if (dx <= 0 || dy <= 0)
            return;

        /* window mode 1: just return and interrupt if we are within the window */
        if (WINDOW_CHECKING() == 1 && !dst_is_linear)
        {
            CLR_V();
            DADDR_XY() = dstxy;
            DYDX_X() = dx;
            DYDX_Y() = dy;
            IOREG(REG_INTPEND) |= TMS34010_WV;
            check_interrupt();
            return;
        }

        /* handle flipping the addresses */
        yreverse = (IOREG(REG_CONTROL) >> 9) & 1;
        if (!src_is_linear || !dst_is_linear)
        {
            if (yreverse)
            {
                saddr += (dy - 1) * gsp->convsp;
                daddr += (dy - 1) * gsp->convdp;
            }
        }

        gsp->st |= STBIT_P;

        /* loop over rows */
        for (y = 0; y < dy; y++)
        {
            uint32_t srcwordaddr = saddr >> 4;
            uint32_t dstwordaddr = daddr >> 4;
            uint8_t srcbit = saddr & 15;
            uint8_t dstbit = daddr & 15;
            uint32_t srcword, dstword = 0;

            /* fetch the initial source word */
            srcword = word_read(gsp, srcwordaddr++ << 4);
            readwrites++;

            /* fetch the initial dest word */
            if (PIXEL_OP_REQUIRES_SOURCE || TRANSPARENCY || (daddr & 0x0f) != 0)
            {
                dstword = word_read(gsp, dstwordaddr << 4);
                readwrites++;
            }

            /* loop over pixels */
            for (x = 0; x < dx; x++)
            {
                uint32_t dstmask;
                uint32_t pixel;

                /* fetch more words if necessary */
                if (srcbit + BITS_PER_PIXEL > 16)
                {
                    srcword |= word_read(gsp, srcwordaddr++ << 4) << 16;
                    readwrites++;
                }

                /* extract pixel from source */
                pixel = (srcword >> srcbit) & PIXEL_MASK;
                srcbit += BITS_PER_PIXEL;
                if (srcbit > 16)
                {
                    srcbit -= 16;
                    srcword >>= 16;
                }

                /* fetch additional destination word if necessary */
                if (PIXEL_OP_REQUIRES_SOURCE || TRANSPARENCY)
                    if (dstbit + BITS_PER_PIXEL > 16)
                    {
                        dstword |= word_read(gsp, (dstwordaddr + 1) << 4) << 16;
                        readwrites++;
                    }

                /* apply pixel operations */
                pixel <<= dstbit;
                dstmask = PIXEL_MASK << dstbit;
                PIXEL_OP(dstword, dstmask, pixel);
                if (!TRANSPARENCY || pixel != 0)
                    dstword = (dstword & ~dstmask) | pixel;

                /* flush destination words */
                dstbit += BITS_PER_PIXEL;
                if (dstbit > 16)
                {
                    word_write(gsp, dstwordaddr++ << 4, dstword);
                    readwrites++;
                    dstbit -= 16;
                    dstword >>= 16;
                }
            }

            /* flush any remaining words */
            if (dstbit > 0)
            {
                /* if we're right-partial, read and mask the remaining bits */
                if (dstbit != 16)
                {
                    uint16_t origdst = word_read(gsp, dstwordaddr << 4);
                    uint16_t mask = 0xffff << dstbit;
                    dstword = (dstword & ~mask) | (origdst & mask);
                    readwrites++;
                }

                word_write(gsp, dstwordaddr++ << 4, dstword);
                readwrites++;
            }




            /* update for next row */
            if (!yreverse)
            {
                saddr += SPTCH();
                daddr += DPTCH();
            }
            else
            {
                saddr -= SPTCH();
                daddr -= DPTCH();
            }
        }

        gsp->gfxcycles += readwrites * 2 + dx * dy * (PIXEL_OP_TIMING - 2);
    }

    /* eat cycles */
    if (gsp->gfxcycles > gsp->icount)
    {
        gsp->gfxcycles -= gsp->icount;
        gsp->icount = 0;
        gsp->pc -= 0x10;
    }
    else
    {
        gsp->icount -= gsp->gfxcycles;
        gsp->st &= ~STBIT_P;
        if (src_is_linear && dst_is_linear)
            SADDR() += DYDX_Y() * SPTCH();
        else if (src_is_linear)
            SADDR() += DYDX_Y() * SPTCH();
        else
            SADDR_Y() += DYDX_Y();
        if (dst_is_linear)
            DADDR() += DYDX_Y() * DPTCH();
        else
            DADDR_Y() += DYDX_Y();
    }
}

static void FUNCTION_NAME(pixblt_r)(tms34010_t *gsp, int src_is_linear, int dst_is_linear)
{
    /* if this is the first time through, perform the operation */
    if (!P_FLAG())
    {
        int dx, dy, x, y, words, yreverse;
        void     (*word_write)(tms34010_t *gsp, uint32_t offset, uint16_t data);
        uint16_t (*word_read)(tms34010_t *gsp, uint32_t offset);
        uint32_t saddr, daddr;
        tms34010_xy_t dstxy = { 0, 0 };

        /* determine read/write functions */
        if (IOREG(REG_DPYCTL) & 0x0800)
        {
            word_write = shiftreg_w;
            word_read = shiftreg_r;
        }
        else
        {
            word_write = memory_w;
            word_read = memory_r;
        }

        /* compute the starting addresses */
        saddr = src_is_linear ? SADDR() : SXYTOL(SADDR_XY());
        saddr &= ~(BITS_PER_PIXEL - 1);

        /* compute the bounds of the operation */
        dx = (int16_t)DYDX_X();
        dy = (int16_t)DYDX_Y();

        /* apply the window for non-linear destinations */
        gsp->gfxcycles = 7 + (src_is_linear ? 0 : 2);
        if (!dst_is_linear)
        {
            dstxy = DADDR_XY();
            gsp->gfxcycles += 2 + (!src_is_linear) + apply_window(gsp, BITS_PER_PIXEL, &saddr, &dstxy, &dx, &dy);
            daddr = DXYTOL(dstxy);
        }
        else
            daddr = DADDR();
        daddr &= ~(BITS_PER_PIXEL - 1);

        /* bail if we're clipped */
        if (dx <= 0 || dy <= 0)
            return;

        /* window mode 1: just return and interrupt if we are within the window */
        if (WINDOW_CHECKING() == 1 && !dst_is_linear)
        {
            CLR_V();
            DADDR_XY() = dstxy;
            DYDX_X() = dx;
            DYDX_Y() = dy;
            IOREG(REG_INTPEND) |= TMS34010_WV;
            check_interrupt();
            return;
        }

        /* handle flipping the addresses */
        yreverse = (IOREG(REG_CONTROL) >> 9) & 1;
        if (!src_is_linear || !dst_is_linear)
        {
            saddr += dx * BITS_PER_PIXEL;
            daddr += dx * BITS_PER_PIXEL;
            if (yreverse)
            {
                saddr += (dy - 1) * gsp->convsp;
                daddr += (dy - 1) * gsp->convdp;
            }
        }

        gsp->st |= STBIT_P;

        /* loop over rows */
        for (y = 0; y < dy; y++)
        {
            int left_partials, right_partials, full_words, bitshift, bitshift_alt;
            uint16_t srcword, srcmask, dstword, dstmask, pixel;
            uint32_t swordaddr, dwordaddr;

            /* determine the bit shift to get from source to dest */
            bitshift = ((daddr & 15) - (saddr & 15)) & 15;
            bitshift_alt = (16 - bitshift) & 15;

            /* how many left and right partial pixels do we have? */
            left_partials = (PIXELS_PER_WORD - (((daddr - dx * BITS_PER_PIXEL) & 15) / BITS_PER_PIXEL)) & (PIXELS_PER_WORD - 1);
            right_partials = (daddr & 15) / BITS_PER_PIXEL;
            full_words = dx - left_partials - right_partials;
            if (full_words < 0)
                right_partials = dx, left_partials = full_words = 0;
            else
                full_words /= PIXELS_PER_WORD;

            /* compute cycles */
            gsp->gfxcycles += compute_pixblt_cycles(left_partials, right_partials, full_words, PIXEL_OP_TIMING);

            /* use word addresses each row */
            swordaddr = (saddr + 15) >> 4;
            dwordaddr = (daddr + 15) >> 4;

            /* fetch the initial source word */
            srcword = word_read(gsp, --swordaddr << 4);
            srcmask = PIXEL_MASK << ((saddr - BITS_PER_PIXEL) & 15);

            /* handle the right partial word */
            if (right_partials != 0)
            {
                /* fetch the destination word */
                dstword = word_read(gsp, --dwordaddr << 4);
                dstmask = PIXEL_MASK << ((daddr - BITS_PER_PIXEL) & 15);

                /* loop over partials */
                for (x = 0; x < right_partials; x++)
                {
                    /* fetch source pixel if necessary */
                    if (srcmask == 0)
                    {
                        srcword = word_read(gsp, --swordaddr << 4);
                        srcmask = PIXEL_MASK << (16 - BITS_PER_PIXEL);
                    }

                    /* process the pixel */
                    pixel = srcword & srcmask;
                    if (dstmask > srcmask)
                        pixel <<= bitshift;
                    else
                        pixel >>= bitshift_alt;
                    PIXEL_OP(dstword, dstmask, pixel);
                    if (!TRANSPARENCY || pixel != 0)
                        dstword = (dstword & ~dstmask) | pixel;

#if (BITS_PER_PIXEL<16)
                    /* update the source */
                    srcmask >>= BITS_PER_PIXEL;

                    /* update the destination */
                    dstmask >>= BITS_PER_PIXEL;
#else
                    srcmask = 0;
                    dstmask = 0;
#endif
                }

                /* write the result */
                word_write(gsp, dwordaddr << 4, dstword);
            }

            /* loop over full words */
            for (words = 0; words < full_words; words++)
            {
                /* fetch the destination word (if necessary) */
                dwordaddr--;
                if (PIXEL_OP_REQUIRES_SOURCE || TRANSPARENCY)
                    dstword = word_read(gsp, dwordaddr << 4);
                else
                    dstword = 0;
                dstmask = PIXEL_MASK << (16 - BITS_PER_PIXEL);

                /* loop over partials */
                for (x = 0; x < PIXELS_PER_WORD; x++)
                {
                    /* fetch source pixel if necessary */
                    if (srcmask == 0)
                    {
                        srcword = word_read(gsp, --swordaddr << 4);
                        srcmask = PIXEL_MASK << (16 - BITS_PER_PIXEL);
                    }

                    /* process the pixel */
                    pixel = srcword & srcmask;
                    if (dstmask > srcmask)
                        pixel <<= bitshift;
                    else
                        pixel >>= bitshift_alt;
                    PIXEL_OP(dstword, dstmask, pixel);
                    if (!TRANSPARENCY || pixel != 0)
                        dstword = (dstword & ~dstmask) | pixel;

#if (BITS_PER_PIXEL<16)
                    /* update the source */
                    srcmask >>= BITS_PER_PIXEL;

                    /* update the destination */
                    dstmask >>= BITS_PER_PIXEL;
#else
                    srcmask = 0;
                    dstmask = 0;
#endif
                }

                /* write the result */
                word_write(gsp, dwordaddr << 4, dstword);
            }

            /* handle the left partial word */
            if (left_partials != 0)
            {
                /* fetch the destination word */
                dstword = word_read(gsp, --dwordaddr << 4);
                dstmask = PIXEL_MASK << (16 - BITS_PER_PIXEL);

                /* loop over partials */
                for (x = 0; x < left_partials; x++)
                {
                    /* fetch the source pixel if necessary */
                    if (srcmask == 0)
                    {
                        srcword = word_read(gsp, --swordaddr << 4);
                        srcmask = PIXEL_MASK << (16 - BITS_PER_PIXEL);
                    }

                    /* process the pixel */
                    pixel = srcword & srcmask;
                    if (dstmask > srcmask)
                        pixel <<= bitshift;
                    else
                        pixel >>= bitshift_alt;
                    PIXEL_OP(dstword, dstmask, pixel);
                    if (!TRANSPARENCY || pixel != 0)
                        dstword = (dstword & ~dstmask) | pixel;

#if (BITS_PER_PIXEL<16)
                    /* update the source */
                    srcmask >>= BITS_PER_PIXEL;

                    /* update the destination */
                    dstmask >>= BITS_PER_PIXEL;
#else
                    srcmask = 0;
                    dstmask = 0;
#endif
                }

                /* write the result */
                word_write(gsp, dwordaddr << 4, dstword);
            }

            /* update for next row */
            if (!yreverse)
            {
                saddr += SPTCH();
                daddr += DPTCH();
            }
            else
            {
                saddr -= SPTCH();
                daddr -= DPTCH();
            }
        }
    }

    /* eat cycles */
    if (gsp->gfxcycles > gsp->icount)
    {
        gsp->gfxcycles -= gsp->icount;
        gsp->icount = 0;
        gsp->pc -= 0x10;
    }
    else
    {
        gsp->icount -= gsp->gfxcycles;
        gsp->st &= ~STBIT_P;
        if (src_is_linear && dst_is_linear)
            SADDR() += DYDX_Y() * SPTCH();
        else if (src_is_linear)
            SADDR() += DYDX_Y() * SPTCH();
        else
            SADDR_Y() += DYDX_Y();
        if (dst_is_linear)
            DADDR() += DYDX_Y() * DPTCH();
        else
            DADDR_Y() += DYDX_Y();
    }
}

static void FUNCTION_NAME(pixblt_b)(tms34010_t *gsp, int dst_is_linear)
{
    /* if this is the first time through, perform the operation */
    if (!P_FLAG())
    {
        int dx, dy, x, y, words, left_partials, right_partials, full_words;
        void     (*word_write)(tms34010_t *gsp, uint32_t offset, uint16_t data);
        uint16_t (*word_read)(tms34010_t *gsp, uint32_t offset);
        uint16_t (*src_read)(tms34010_t *gsp, uint32_t offset);
        uint32_t saddr, daddr;
        tms34010_xy_t dstxy = { 0, 0 };

        /* determine read/write functions */
        if (IOREG(REG_DPYCTL) & 0x0800)
        {
            word_write = shiftreg_w;
            word_read = shiftreg_r;
            src_read = shiftreg_r;
        }
        else
        {
            word_write = memory_w;
            word_read = memory_r;
            src_read = memory_raw_r;
        }

        /* compute the starting addresses */
        saddr = SADDR();

        /* compute the bounds of the operation */
        dx = (int16_t)DYDX_X();
        dy = (int16_t)DYDX_Y();

        /* apply the window for non-linear destinations */
        gsp->gfxcycles = 4;
        if (!dst_is_linear)
        {
            dstxy = DADDR_XY();
            gsp->gfxcycles += 2 + apply_window(gsp, 1, &saddr, &dstxy, &dx, &dy);
            daddr = DXYTOL(dstxy);
        }
        else
            daddr = DADDR();
        daddr &= ~(BITS_PER_PIXEL - 1);

        /* bail if we're clipped */
        if (dx <= 0 || dy <= 0)
            return;

        /* window mode 1: just return and interrupt if we are within the window */
        if (WINDOW_CHECKING() == 1 && !dst_is_linear)
        {
            CLR_V();
            DADDR_XY() = dstxy;
            DYDX_X() = dx;
            DYDX_Y() = dy;
            IOREG(REG_INTPEND) |= TMS34010_WV;
            check_interrupt();
            return;
        }

        /* how many left and right partial pixels do we have? */
        left_partials = (PIXELS_PER_WORD - ((daddr & 15) / BITS_PER_PIXEL)) & (PIXELS_PER_WORD - 1);
        right_partials = ((daddr + dx * BITS_PER_PIXEL) & 15) / BITS_PER_PIXEL;
        full_words = dx - left_partials - right_partials;
        if (full_words < 0)
            left_partials = dx, right_partials = full_words = 0;
        else
            full_words /= PIXELS_PER_WORD;

        /* compute cycles */
        gsp->gfxcycles += compute_pixblt_b_cycles(left_partials, right_partials, full_words, dy, PIXEL_OP_TIMING, BITS_PER_PIXEL);
        gsp->st |= STBIT_P;

        /* loop over rows */
        for (y = 0; y < dy; y++)
        {
            uint16_t srcword, srcmask, dstword, dstmask, pixel;
            uint32_t swordaddr, dwordaddr;

            /* use word addresses each row */
            swordaddr = saddr >> 4;
            dwordaddr = daddr >> 4;

            /* fetch the initial source word */
            srcword = src_read(gsp, swordaddr++ << 4);
            srcmask = 1 << (saddr & 15);

            /* handle the left partial word */
            if (left_partials != 0)
            {
                /* fetch the destination word */
                dstword = word_read(gsp, dwordaddr << 4);
                dstmask = PIXEL_MASK << (daddr & 15);

                /* loop over partials */
                for (x = 0; x < left_partials; x++)
                {
                    /* process the pixel */
                    pixel = (srcword & srcmask) ? COLOR1() : COLOR0();
                    pixel &= dstmask;
                    PIXEL_OP(dstword, dstmask, pixel);
                    if (!TRANSPARENCY || pixel != 0)
                        dstword = (dstword & ~dstmask) | pixel;

                    /* update the source */
                    srcmask <<= 1;
                    if (srcmask == 0)
                    {
                        srcword = src_read(gsp, swordaddr++ << 4);
                        srcmask = 0x0001;
                    }

                    /* update the destination */
                    dstmask = dstmask << BITS_PER_PIXEL;
                }

                /* write the result */
                word_write(gsp, dwordaddr++ << 4, dstword);
            }

            /* loop over full words */
            for (words = 0; words < full_words; words++)
            {
                /* fetch the destination word (if necessary) */
                if (PIXEL_OP_REQUIRES_SOURCE || TRANSPARENCY)
                    dstword = word_read(gsp, dwordaddr << 4);
                else
                    dstword = 0;
                dstmask = PIXEL_MASK;

                /* loop over partials */
                for (x = 0; x < PIXELS_PER_WORD; x++)
                {
                    /* process the pixel */
                    pixel = (srcword & srcmask) ? COLOR1() : COLOR0();
                    pixel &= dstmask;
                    PIXEL_OP(dstword, dstmask, pixel);
                    if (!TRANSPARENCY || pixel != 0)
                        dstword = (dstword & ~dstmask) | pixel;

                    /* update the source */
                    srcmask <<= 1;
                    if (srcmask == 0)
                    {
                        srcword = src_read(gsp, swordaddr++ << 4);
                        srcmask = 0x0001;
                    }

                    /* update the destination */
                    dstmask = dstmask << BITS_PER_PIXEL;
                }

                /* write the result */
                word_write(gsp, dwordaddr++ << 4, dstword);
            }

            /* handle the right partial word */
            if (right_partials != 0)
            {
                /* fetch the destination word */
                dstword = word_read(gsp, dwordaddr << 4);
                dstmask = PIXEL_MASK;

                /* loop over partials */
                for (x = 0; x < right_partials; x++)
                {
                    /* process the pixel */
                    pixel = (srcword & srcmask) ? COLOR1() : COLOR0();
                    pixel &= dstmask;
                    PIXEL_OP(dstword, dstmask, pixel);
                    if (!TRANSPARENCY || pixel != 0)
                        dstword = (dstword & ~dstmask) | pixel;

                    /* update the source */
                    srcmask <<= 1;
                    if (srcmask == 0)
                    {
                        srcword = src_read(gsp, swordaddr++ << 4);
                        srcmask = 0x0001;
                    }

                    /* update the destination */
                    dstmask = dstmask << BITS_PER_PIXEL;
                }

                /* write the result */
                word_write(gsp, dwordaddr++ << 4, dstword);
            }

            /* update for next row */
            saddr += SPTCH();
            daddr += DPTCH();
        }
    }

    /* eat cycles */
    if (gsp->gfxcycles > gsp->icount)
    {
        gsp->gfxcycles -= gsp->icount;
        gsp->icount = 0;
        gsp->pc -= 0x10;
    }
    else
    {
        gsp->icount -= gsp->gfxcycles;
        gsp->st &= ~STBIT_P;
        SADDR() += DYDX_Y() * SPTCH();
        if (dst_is_linear)
            DADDR() += DYDX_Y() * DPTCH();
        else
            DADDR_Y() += DYDX_Y();
    }
}

static void FUNCTION_NAME(fill)(tms34010_t *gsp, int dst_is_linear)
{
    /* if this is the first time through, perform the operation */
    if (!P_FLAG())
    {
        int dx, dy, x, y, words, left_partials, right_partials, full_words;
        void     (*word_write)(tms34010_t *gsp, uint32_t offset, uint16_t data);
        uint16_t (*word_read)(tms34010_t *gsp, uint32_t offset);
        uint32_t daddr;
        tms34010_xy_t dstxy = { 0, 0 };

        /* determine read/write functions */
        if (IOREG(REG_DPYCTL) & 0x0800)
        {
            word_write = shiftreg_w;
            word_read = dummy_shiftreg_r;
        }
        else
        {
            word_write = memory_w;
            word_read = memory_r;
        }

        /* compute the bounds of the operation */
        dx = (int16_t)DYDX_X();
        dy = (int16_t)DYDX_Y();

        /* apply the window for non-linear destinations */
        gsp->gfxcycles = 4;
        if (!dst_is_linear)
        {
            dstxy = DADDR_XY();
            gsp->gfxcycles += 2 + apply_window(gsp, 0, NULL, &dstxy, &dx, &dy);
            daddr = DXYTOL(dstxy);
        }
        else
            daddr = DADDR();
        daddr &= ~(BITS_PER_PIXEL - 1);

        /* bail if we're clipped */
        if (dx <= 0 || dy <= 0)
            return;

        /* window mode 1: just return and interrupt if we are within the window */
        if (WINDOW_CHECKING() == 1 && !dst_is_linear)
        {
            CLR_V();
            DADDR_XY() = dstxy;
            DYDX_X() = dx;
            DYDX_Y() = dy;
            IOREG(REG_INTPEND) |= TMS34010_WV;
            check_interrupt();
            return;
        }

        /* how many left and right partial pixels do we have? */
        left_partials = (PIXELS_PER_WORD - ((daddr & 15) / BITS_PER_PIXEL)) & (PIXELS_PER_WORD - 1);
        right_partials = ((daddr + dx * BITS_PER_PIXEL) & 15) / BITS_PER_PIXEL;
        full_words = dx - left_partials - right_partials;
        if (full_words < 0)
            left_partials = dx, right_partials = full_words = 0;
        else
            full_words /= PIXELS_PER_WORD;

        /* compute cycles */
        gsp->gfxcycles += 2;
        gsp->st |= STBIT_P;

        /* loop over rows */
        for (y = 0; y < dy; y++)
        {
            uint16_t dstword, dstmask, pixel;
            uint32_t dwordaddr;

            /* use word addresses each row */
            dwordaddr = daddr >> 4;

            /* compute cycles */
            gsp->gfxcycles += compute_fill_cycles(left_partials, right_partials, full_words, PIXEL_OP_TIMING);

            /* handle the left partial word */
            if (left_partials != 0)
            {
                /* fetch the destination word */
                dstword = word_read(gsp, dwordaddr << 4);
                dstmask = PIXEL_MASK << (daddr & 15);

                /* loop over partials */
                for (x = 0; x < left_partials; x++)
                {
                    /* process the pixel */
                    pixel = COLOR1() & dstmask;
                    PIXEL_OP(dstword, dstmask, pixel);
                    if (!TRANSPARENCY || pixel != 0)
                        dstword = (dstword & ~dstmask) | pixel;

                    /* update the destination */
                    dstmask = dstmask << BITS_PER_PIXEL;
                }

                /* write the result */
                word_write(gsp, dwordaddr++ << 4, dstword);
            }

            /* loop over full words */
            for (words = 0; words < full_words; words++)
            {
                /* fetch the destination word (if necessary) */
                if (PIXEL_OP_REQUIRES_SOURCE || TRANSPARENCY)
                    dstword = word_read(gsp, dwordaddr << 4);
                else
                    dstword = 0;
                dstmask = PIXEL_MASK;

                /* loop over partials */
                for (x = 0; x < PIXELS_PER_WORD; x++)
                {
                    /* process the pixel */
                    pixel = COLOR1() & dstmask;
                    PIXEL_OP(dstword, dstmask, pixel);
                    if (!TRANSPARENCY || pixel != 0)
                        dstword = (dstword & ~dstmask) | pixel;

                    /* update the destination */
                    dstmask = dstmask << BITS_PER_PIXEL;
                }

                /* write the result */
                word_write(gsp, dwordaddr++ << 4, dstword);
            }

            /* handle the right partial word */
            if (right_partials != 0)
            {
                /* fetch the destination word */
                dstword = word_read(gsp, dwordaddr << 4);
                dstmask = PIXEL_MASK;

                /* loop over partials */
                for (x = 0; x < right_partials; x++)
                {
                    /* process the pixel */
                    pixel = COLOR1() & dstmask;
                    PIXEL_OP(dstword, dstmask, pixel);
                    if (!TRANSPARENCY || pixel != 0)
                        dstword = (dstword & ~dstmask) | pixel;

                    /* update the destination */
                    dstmask = dstmask << BITS_PER_PIXEL;
                }

                /* write the result */
                word_write(gsp, dwordaddr++ << 4, dstword);
            }

            /* update for next row */
            daddr += DPTCH();
        }
    }

    /* eat cycles */
    if (gsp->gfxcycles > gsp->icount)
    {
        gsp->gfxcycles -= gsp->icount;
        gsp->icount = 0;
        gsp->pc -= 0x10;
    }
    else
    {
        gsp->icount -= gsp->gfxcycles;
        gsp->st &= ~STBIT_P;
        if (dst_is_linear)
            DADDR() += DYDX_Y() * DPTCH();
        else
            DADDR_Y() += DYDX_Y();
    }
}

#endif
