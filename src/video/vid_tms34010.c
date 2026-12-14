/*
 * 86Box    A hypervisor and IBM PC system emulator that specializes in
 *          running old operating systems and software designed for IBM
 *          PC systems and compatibles from 1981 through fairly recent
 *          system designs based on the PCI bus.
 *
 *          This file is part of the 86Box distribution.
 *
 *          Texas Instruments TMS34010 graphics system processor (GSP),
 *          ported from MAME. This file holds the state, memory and field
 *          access, pixel access, I/O registers, interrupts, the host
 *          interface, the run loop and the video timing generator.
 *
 *          The GSP runs on the emulation thread. It is caught up with the
 *          emulated CPU's TSC whenever the host touches the host interface,
 *          once per scan line from the board's line timer, and every
 *          100 us from a timer of its own, so the backlog stays short when
 *          the board stops VCLK.
 *
 *          Differences from the MAME core, each taken from the UG:
 *          - plane masking (PMASK) on pixel reads and writes;
 *          - window modes 1 and 2 for PIXBLT, FILL, LINE, PIXT and DRAV;
 *          - interlaced display timing;
 *          - display timing generated here, line by line, for the board;
 *          - PSIZE 20h, undefined on the TMS34010 (UG p. 6-45 /
 *            PDF 138), is modeled as the TMS34020's 32-bit pixel
 *            (TMS34020 UG p. 4-77 / PDF 170) for XY conversion, PIXT,
 *            DRAV, LINE, FILL and PIXBLT; other undefined values keep
 *            MAME's handling and are logged;
 *          - V and the window violation request for PIXT, DRAV and LINE
 *            in every window mode;
 *          - transparency judged on the pixel, not on the whole source
 *            register, for 16-bit pixels;
 *          - SRE = 0 stops the DPYADR steps;
 *          - HSTDATA byte accesses start the local cycle on the byte LBL
 *            selects;
 *          - HIP in INTPEND follows INTIN as a level;
 *          - fixes: fields of 18 to 31 bits that span three words, the
 *            carry out of ADDC, SUBB and NEGB, pixel processing options
 *            13 and 19 in PIXBLT and FILL, DIVS and MODS of the most
 *            negative value by -1, ADDS with PSIZE 0, and register
 *            arithmetic that overflowed a signed int in C.
 *
 *          Literature: TMS34010 User's Guide, SPVU001A, 1988 (cited as
 *          "UG p. <printed> / PDF <page>").
 *
 * Authors: Alex Pasadyn, Zsolt Vasvari,
 *          skiretic
 *
 *          Parts based on code by Aaron Giles.
 *
 *          Copyright Alex Pasadyn, Zsolt Vasvari.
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
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <wchar.h>
#define HAVE_STDARG_H
#include <86box/86box.h>
#include <86box/video.h>
#include <86box/plat_unused.h>
#include <86box/vid_tms34010.h>
#include <86box/timer.h>

#ifdef ENABLE_TMS34010_LOG
int tms34010_do_log = ENABLE_TMS34010_LOG;

static void
tms34010_log(const char *fmt, ...)
{
    va_list ap;

    if (tms34010_do_log) {
        va_start(ap, fmt);
        pclog_ex(fmt, ap);
        va_end(ap);
    }
}
#else
#    define tms34010_log(fmt, ...)
#endif

#define IOREG(r) (gsp->ioregs[r])
#define GSP_SP() (gsp->regs[15].reg)

#define STBIT_IE (1 << 21)

/* The internal I/O registers answer at C0000000h-C00001FFh; everything
   else is external memory (UG p. 6-3 / PDF 96). */
#define IO_BASE 0xc0000000u
#define IO_BITS 0x200u

/***************************************************************************
    MEMORY ACCESS
***************************************************************************/

uint16_t
tms34010_read_word(tms34010_t *gsp, uint32_t bitaddr)
{
    uint32_t off = bitaddr - gsp->vram_base;

    if (off < gsp->vram_bits)
        return *(uint16_t *) &gsp->vram[(off >> 3) & ~1];
    if ((bitaddr - IO_BASE) < IO_BITS)
        return tms34010_io_read(gsp, (bitaddr >> 4) & 0x1f);
    if (gsp->read16)
        return gsp->read16(gsp->priv, bitaddr >> 4);
    return 0xffff;
}

void
tms34010_write_word(tms34010_t *gsp, uint32_t bitaddr, uint16_t data)
{
    uint32_t off = bitaddr - gsp->vram_base;

    if (off < gsp->vram_bits)
        *(uint16_t *) &gsp->vram[(off >> 3) & ~1] = data;
    else if ((bitaddr - IO_BASE) < IO_BITS)
        tms34010_io_write(gsp, (bitaddr >> 4) & 0x1f, data, 0xffff);
    else if (gsp->write16)
        gsp->write16(gsp->priv, bitaddr >> 4, data, 0xffff);
}

static uint32_t
read_dword(tms34010_t *gsp, uint32_t a)
{
    uint32_t result = tms34010_read_word(gsp, a);

    return result | ((uint32_t) tms34010_read_word(gsp, a + 16) << 16);
}

static void
write_dword(tms34010_t *gsp, uint32_t a, uint32_t v)
{
    tms34010_write_word(gsp, a, v);
    tms34010_write_word(gsp, a + 16, v >> 16);
}

/***************************************************************************
    FIELDS

    A field of 1 to 32 bits may start at any bit address (UG p. 4-2..4-4 /
    PDF 51-53). It is read and written as whole 16-bit words: one word when it
    fits, two when it crosses one boundary, three for a field of more than
    17 bits that crosses two. The word sequence matches MAME's so writes to
    I/O registers see the same accesses.
***************************************************************************/

uint32_t
tms34010_rfield(tms34010_t *gsp, uint32_t offset, int size, int sext)
{
    uint32_t shift = offset & 0x0f;
    uint32_t ret;

    offset &= 0xfffffff0;

    if (size == 32) {
        if (shift)
            return (read_dword(gsp, offset) >> shift) | (read_dword(gsp, offset + 0x20) << (32 - shift));
        return read_dword(gsp, offset);
    }

    if (size == 16 && !shift)
        ret = tms34010_read_word(gsp, offset);
    else if (size <= 17) {
        if ((shift + size) > 16)
            ret = read_dword(gsp, offset) >> shift;
        else
            ret = tms34010_read_word(gsp, offset) >> shift;
    } else {
        ret = read_dword(gsp, offset) >> shift;
        if ((shift + size) > 32)
            ret |= (uint32_t) tms34010_read_word(gsp, offset + 0x20) << (32 - shift);
    }

    ret &= 0xffffffffu >> (32 - size);
    if (sext && (ret & (1u << (size - 1))))
        ret |= ~(0xffffffffu >> (32 - size));
    return ret;
}

void
tms34010_wfield(tms34010_t *gsp, uint32_t offset, uint32_t data, int size)
{
    uint32_t shift = offset & 0x0f;
    uint32_t mask;
    uint32_t old;

    offset &= 0xfffffff0;

    if (size == 32) {
        if (shift) {
            uint32_t hiword;

            old    = read_dword(gsp, offset) & (0xffffffffu >> (0x20 - shift));
            hiword = read_dword(gsp, offset + 0x20) & (0xffffffffu << shift);
            write_dword(gsp, offset, (data << shift) | old);
            write_dword(gsp, offset + 0x20, (data >> (0x20 - shift)) | hiword);
        } else
            write_dword(gsp, offset, data);
        return;
    }

    mask = 0xffffffffu >> (32 - size);
    data &= mask;

    if (size == 16 && !shift)
        tms34010_write_word(gsp, offset, data);
    else if (size <= 17) {
        if ((shift + size) > 16) {
            old = read_dword(gsp, offset) & ~(mask << shift);
            write_dword(gsp, offset, (data << shift) | old);
        } else {
            old = tms34010_read_word(gsp, offset) & ~(mask << shift);
            tms34010_write_word(gsp, offset, (data << shift) | old);
        }
    } else {
        old = read_dword(gsp, offset) & ~(mask << shift);
        write_dword(gsp, offset, (data << shift) | old);
        if ((shift + size) > 32) {
            /* The bits past the second word go to the third word. */
            old = tms34010_read_word(gsp, offset + 0x20) & ~(mask >> (32 - shift));
            tms34010_write_word(gsp, offset + 0x20, (data >> (32 - shift)) | old);
        }
    }
}

/***************************************************************************
    PIXEL ACCESS

    The plane mask protects the pixel bits that are 1 in PMASK: they read
    as 0 from memory, and a pixel write leaves them unchanged in memory.
    Pixel processing runs on the masked values, the result is masked again
    and transparency is judged on that masked result (UG 7.6 and 7.7,
    p. 7-12..7-16 / PDF 157-161; PMASK p. 6-43 / PDF 136). Registers that
    supply a source pixel are not masked. pmask32 is 0 while PMASK is 0,
    which leaves MAME's access sequence untouched.
***************************************************************************/

static uint32_t
read_pixel_n(tms34010_t *gsp, uint32_t offset, uint32_t m1, uint32_t m2)
{
    uint16_t word = tms34010_read_word(gsp, offset & 0xfffffff0) & ~gsp->pmask32;

    return (word >> (offset & m1)) & m2;
}

static uint32_t read_pixel_1(tms34010_t *gsp, uint32_t offset) { return read_pixel_n(gsp, offset, 0x0f, 0x01); }
static uint32_t read_pixel_2(tms34010_t *gsp, uint32_t offset) { return read_pixel_n(gsp, offset, 0x0e, 0x03); }
static uint32_t read_pixel_4(tms34010_t *gsp, uint32_t offset) { return read_pixel_n(gsp, offset, 0x0c, 0x0f); }
static uint32_t read_pixel_8(tms34010_t *gsp, uint32_t offset) { return read_pixel_n(gsp, offset, 0x08, 0xff); }

static uint32_t
read_pixel_16(tms34010_t *gsp, uint32_t offset)
{
    return tms34010_read_word(gsp, offset & 0xfffffff0) & ~gsp->pmask32 & 0xffff;
}

static uint32_t
read_pixel_32(tms34010_t *gsp, uint32_t offset)
{
    return read_dword(gsp, offset & 0xffffffe0) & ~gsp->pmask32;
}

static uint32_t
read_pixel_shiftreg(tms34010_t *gsp, uint32_t offset)
{
    if (gsp->to_shiftreg)
        gsp->to_shiftreg(gsp->priv, offset, gsp->shiftreg);
    else
        tms34010_log("TMS34010: shift register read with no board hook, PC = %08X\n", gsp->pc);
    return gsp->shiftreg[0];
}

/* One pixel of m2 bits at bit (offset & m1) of its word. rop selects pixel
   processing, trans selects transparency (UG p. 7-11 / PDF 156). */
static inline void
write_pixel_n(tms34010_t *gsp, uint32_t offset, uint32_t data, uint32_t m1, uint32_t m2, int rop, int trans)
{
    uint32_t a          = offset & 0xfffffff0;
    uint32_t shiftcount = offset & m1;
    uint32_t pm         = (gsp->pmask32 >> shiftcount) & m2;
    uint32_t pix;

    if (!rop && trans) {
        data &= m2 & ~pm;
        if (!data)
            return;
    }
    pix = tms34010_read_word(gsp, a);
    if (rop)
        data = gsp->raster_op(gsp, data & m2, (pix >> shiftcount) & m2 & ~pm) & m2;
    else
        data &= m2;
    data &= ~pm;
    if (rop && trans && !data)
        return;
    pix = (pix & ~((m2 & ~pm) << shiftcount)) | (data << shiftcount);
    tms34010_write_word(gsp, a, pix);
}

static void write_pixel_1(tms34010_t *gsp, uint32_t offset, uint32_t data) { write_pixel_n(gsp, offset, data, 0x0f, 0x01, 0, 0); }
static void write_pixel_2(tms34010_t *gsp, uint32_t offset, uint32_t data) { write_pixel_n(gsp, offset, data, 0x0e, 0x03, 0, 0); }
static void write_pixel_4(tms34010_t *gsp, uint32_t offset, uint32_t data) { write_pixel_n(gsp, offset, data, 0x0c, 0x0f, 0, 0); }
static void write_pixel_8(tms34010_t *gsp, uint32_t offset, uint32_t data) { write_pixel_n(gsp, offset, data, 0x08, 0xff, 0, 0); }
static void write_pixel_t_1(tms34010_t *gsp, uint32_t offset, uint32_t data) { write_pixel_n(gsp, offset, data, 0x0f, 0x01, 0, 1); }
static void write_pixel_t_2(tms34010_t *gsp, uint32_t offset, uint32_t data) { write_pixel_n(gsp, offset, data, 0x0e, 0x03, 0, 1); }
static void write_pixel_t_4(tms34010_t *gsp, uint32_t offset, uint32_t data) { write_pixel_n(gsp, offset, data, 0x0c, 0x0f, 0, 1); }
static void write_pixel_t_8(tms34010_t *gsp, uint32_t offset, uint32_t data) { write_pixel_n(gsp, offset, data, 0x08, 0xff, 0, 1); }
static void write_pixel_r_1(tms34010_t *gsp, uint32_t offset, uint32_t data) { write_pixel_n(gsp, offset, data, 0x0f, 0x01, 1, 0); }
static void write_pixel_r_2(tms34010_t *gsp, uint32_t offset, uint32_t data) { write_pixel_n(gsp, offset, data, 0x0e, 0x03, 1, 0); }
static void write_pixel_r_4(tms34010_t *gsp, uint32_t offset, uint32_t data) { write_pixel_n(gsp, offset, data, 0x0c, 0x0f, 1, 0); }
static void write_pixel_r_8(tms34010_t *gsp, uint32_t offset, uint32_t data) { write_pixel_n(gsp, offset, data, 0x08, 0xff, 1, 0); }
static void write_pixel_r_t_1(tms34010_t *gsp, uint32_t offset, uint32_t data) { write_pixel_n(gsp, offset, data, 0x0f, 0x01, 1, 1); }
static void write_pixel_r_t_2(tms34010_t *gsp, uint32_t offset, uint32_t data) { write_pixel_n(gsp, offset, data, 0x0e, 0x03, 1, 1); }
static void write_pixel_r_t_4(tms34010_t *gsp, uint32_t offset, uint32_t data) { write_pixel_n(gsp, offset, data, 0x0c, 0x0f, 1, 1); }
static void write_pixel_r_t_8(tms34010_t *gsp, uint32_t offset, uint32_t data) { write_pixel_n(gsp, offset, data, 0x08, 0xff, 1, 1); }

/* A 16-bit pixel fills its word, so with no plane mask the word is written
   without being read first. */
static inline void
write_pixel_word(tms34010_t *gsp, uint32_t a, uint32_t data, int rop, int trans)
{
    uint32_t pm = gsp->pmask32 & 0xffff;
    uint32_t old;

    /* Transparency looks at the 16-bit pixel, not at the whole source
       register (UG p. 7-11 / PDF 156). */
    if (!rop && !pm) {
        if (!trans || (data & 0xffff))
            tms34010_write_word(gsp, a, data);
        return;
    }
    if (!rop && trans && !(data & ~pm & 0xffff))
        return;
    old = tms34010_read_word(gsp, a);
    if (rop)
        data = gsp->raster_op(gsp, data, old & ~pm);
    data &= ~pm & 0xffff;
    if (rop && trans && !data)
        return;
    tms34010_write_word(gsp, a, data | (old & pm));
}

static void write_pixel_16(tms34010_t *gsp, uint32_t offset, uint32_t data) { write_pixel_word(gsp, offset & 0xfffffff0, data, 0, 0); }
static void write_pixel_t_16(tms34010_t *gsp, uint32_t offset, uint32_t data) { write_pixel_word(gsp, offset & 0xfffffff0, data, 0, 1); }
static void write_pixel_r_16(tms34010_t *gsp, uint32_t offset, uint32_t data) { write_pixel_word(gsp, offset & 0xfffffff0, data, 1, 0); }
static void write_pixel_r_t_16(tms34010_t *gsp, uint32_t offset, uint32_t data) { write_pixel_word(gsp, offset & 0xfffffff0, data, 1, 1); }

/* 32-bit pixels: PSIZE 20h is undefined on the TMS34010 (UG p. 6-45 /
   PDF 138) and is modeled on the TMS34020, where it is a 32-bit pixel
   (TMS34020 UG p. 4-77 / PDF 170). The pixel is two words, written with
   the plane mask, pixel processing and transparency of the 16-bit
   pixels; ADDS saturates at FFFFFFFFh. */
static uint32_t raster_op_17(tms34010_t *gsp, uint32_t newpix, uint32_t oldpix);

static inline void
write_pixel_dword(tms34010_t *gsp, uint32_t a, uint32_t data, int rop, int trans)
{
    uint32_t pm = gsp->pmask32;
    uint32_t old;

    if (!rop && !pm) {
        if (!trans || data)
            write_dword(gsp, a, data);
        return;
    }
    if (!rop && trans && !(data & ~pm))
        return;
    old = read_dword(gsp, a);
    if (gsp->raster_op == raster_op_17) {
        uint64_t sum = (uint64_t) data + (old & ~pm);

        data = (sum > 0xffffffffULL) ? 0xffffffff : (uint32_t) sum;
    } else if (rop)
        data = gsp->raster_op(gsp, data, old & ~pm);
    data &= ~pm;
    if (rop && trans && !data)
        return;
    write_dword(gsp, a, data | (old & pm));
}

static void write_pixel_32(tms34010_t *gsp, uint32_t offset, uint32_t data) { write_pixel_dword(gsp, offset & 0xffffffe0, data, 0, 0); }
static void write_pixel_t_32(tms34010_t *gsp, uint32_t offset, uint32_t data) { write_pixel_dword(gsp, offset & 0xffffffe0, data, 0, 1); }
static void write_pixel_r_32(tms34010_t *gsp, uint32_t offset, uint32_t data) { write_pixel_dword(gsp, offset & 0xffffffe0, data, 1, 0); }
static void write_pixel_r_t_32(tms34010_t *gsp, uint32_t offset, uint32_t data) { write_pixel_dword(gsp, offset & 0xffffffe0, data, 1, 1); }

static void
write_pixel_shiftreg(tms34010_t *gsp, uint32_t offset, UNUSED(uint32_t data))
{
    if (gsp->from_shiftreg)
        gsp->from_shiftreg(gsp->priv, offset, gsp->shiftreg);
    else
        tms34010_log("TMS34010: shift register write with no board hook, PC = %08X\n", gsp->pc);
}

/***************************************************************************
    RASTER OPS (pixel processing for PIXT, DRAV and LINE)

    PPOP codes 0-21, UG Tables 7-1 and 7-2, p. 7-15 / PDF 160.
***************************************************************************/

static uint32_t raster_op_1(UNUSED(tms34010_t *gsp), uint32_t newpix, uint32_t oldpix) { return newpix & oldpix; }
static uint32_t raster_op_2(UNUSED(tms34010_t *gsp), uint32_t newpix, uint32_t oldpix) { return newpix & ~oldpix; }
static uint32_t raster_op_3(UNUSED(tms34010_t *gsp), UNUSED(uint32_t newpix), UNUSED(uint32_t oldpix)) { return 0; }
static uint32_t raster_op_4(UNUSED(tms34010_t *gsp), uint32_t newpix, uint32_t oldpix) { return newpix | ~oldpix; }
static uint32_t raster_op_5(UNUSED(tms34010_t *gsp), uint32_t newpix, uint32_t oldpix) { return ~(newpix ^ oldpix); }
static uint32_t raster_op_6(UNUSED(tms34010_t *gsp), UNUSED(uint32_t newpix), uint32_t oldpix) { return ~oldpix; }
static uint32_t raster_op_7(UNUSED(tms34010_t *gsp), uint32_t newpix, uint32_t oldpix) { return ~(newpix | oldpix); }
static uint32_t raster_op_8(UNUSED(tms34010_t *gsp), uint32_t newpix, uint32_t oldpix) { return newpix | oldpix; }
static uint32_t raster_op_9(UNUSED(tms34010_t *gsp), UNUSED(uint32_t newpix), uint32_t oldpix) { return oldpix; }
static uint32_t raster_op_10(UNUSED(tms34010_t *gsp), uint32_t newpix, uint32_t oldpix) { return newpix ^ oldpix; }
static uint32_t raster_op_11(UNUSED(tms34010_t *gsp), uint32_t newpix, uint32_t oldpix) { return ~newpix & oldpix; }
static uint32_t raster_op_12(UNUSED(tms34010_t *gsp), UNUSED(uint32_t newpix), UNUSED(uint32_t oldpix)) { return 0xffff; }
static uint32_t raster_op_13(UNUSED(tms34010_t *gsp), uint32_t newpix, uint32_t oldpix) { return ~newpix | oldpix; }
static uint32_t raster_op_14(UNUSED(tms34010_t *gsp), uint32_t newpix, uint32_t oldpix) { return ~(newpix & oldpix); }
static uint32_t raster_op_15(UNUSED(tms34010_t *gsp), uint32_t newpix, UNUSED(uint32_t oldpix)) { return ~newpix; }
static uint32_t raster_op_16(UNUSED(tms34010_t *gsp), uint32_t newpix, uint32_t oldpix) { return newpix + oldpix; }

/* ADDS saturates at the largest pixel value. PSIZE 0 (its value after
   reset) and other undefined sizes (UG p. 6-45 / PDF 138) saturate at 32
   bits. */
static uint32_t
raster_op_17(tms34010_t *gsp, uint32_t newpix, uint32_t oldpix)
{
    uint32_t ps  = IOREG(TMS34010_PSIZE);
    uint32_t max = (ps && (ps < 32)) ? (0xffffffffu >> (32 - ps)) : 0xffffffffu;
    uint32_t res = newpix + oldpix;

    return (res > max) ? max : res;
}

static uint32_t raster_op_18(UNUSED(tms34010_t *gsp), uint32_t newpix, uint32_t oldpix) { return oldpix - newpix; }
static uint32_t raster_op_19(UNUSED(tms34010_t *gsp), uint32_t newpix, uint32_t oldpix) { return (oldpix > newpix) ? oldpix - newpix : 0; }
static uint32_t raster_op_20(UNUSED(tms34010_t *gsp), uint32_t newpix, uint32_t oldpix) { return (oldpix > newpix) ? oldpix : newpix; }
static uint32_t raster_op_21(UNUSED(tms34010_t *gsp), uint32_t newpix, uint32_t oldpix) { return (oldpix > newpix) ? newpix : oldpix; }

static uint32_t (*const raster_ops[32])(tms34010_t *gsp, uint32_t newpix, uint32_t oldpix) = {
    NULL,         raster_op_1,  raster_op_2,  raster_op_3,
    raster_op_4,  raster_op_5,  raster_op_6,  raster_op_7,
    raster_op_8,  raster_op_9,  raster_op_10, raster_op_11,
    raster_op_12, raster_op_13, raster_op_14, raster_op_15,
    raster_op_16, raster_op_17, raster_op_18, raster_op_19,
    raster_op_20, raster_op_21, NULL,         NULL,
    NULL,         NULL,         NULL,         NULL,
    NULL,         NULL,         NULL,         NULL
};

static void (*const pixel_write_ops[4][6])(tms34010_t *gsp, uint32_t offset, uint32_t data) = {
    { write_pixel_1,     write_pixel_2,     write_pixel_4,     write_pixel_8,     write_pixel_16,     write_pixel_32     },
    { write_pixel_r_1,   write_pixel_r_2,   write_pixel_r_4,   write_pixel_r_8,   write_pixel_r_16,   write_pixel_r_32   },
    { write_pixel_t_1,   write_pixel_t_2,   write_pixel_t_4,   write_pixel_t_8,   write_pixel_t_16,   write_pixel_t_32   },
    { write_pixel_r_t_1, write_pixel_r_t_2, write_pixel_r_t_4, write_pixel_r_t_8, write_pixel_r_t_16, write_pixel_r_t_32 }
};

static uint32_t (*const pixel_read_ops[6])(tms34010_t *gsp, uint32_t offset) = {
    read_pixel_1, read_pixel_2, read_pixel_4, read_pixel_8, read_pixel_16, read_pixel_32
};

void
tms34010_set_pixel_function(tms34010_t *gsp)
{
    uint32_t i1;
    uint32_t i2;

    /* SRT turns pixel accesses into VRAM shift register transfers (UG
       p. 6-21 / PDF 114). */
    if (IOREG(TMS34010_DPYCTL) & 0x0800) {
        gsp->pixel_write = write_pixel_shiftreg;
        gsp->pixel_read  = read_pixel_shiftreg;
        return;
    }

    switch (IOREG(TMS34010_PSIZE)) {
        default:
        case 0x01:
            i2 = 0;
            break;
        case 0x02:
            i2 = 1;
            break;
        case 0x04:
            i2 = 2;
            break;
        case 0x08:
            i2 = 3;
            break;
        case 0x10:
            i2 = 4;
            break;
        case 0x20:
            i2 = 5;
            break;
    }

    if (IOREG(TMS34010_CONTROL) & 0x20)
        i1 = gsp->raster_op ? 3 : 2;
    else
        i1 = gsp->raster_op ? 1 : 0;

    gsp->pixel_write = pixel_write_ops[i1][i2];
    gsp->pixel_read  = pixel_read_ops[i2];
}

static void
set_raster_op(tms34010_t *gsp)
{
    gsp->raster_op = raster_ops[(IOREG(TMS34010_CONTROL) >> 10) & 0x1f];
}

/***************************************************************************
    INTERRUPTS (UG section 8, p. 8-1..8-10 / PDF 178-187)
***************************************************************************/

static void
push(tms34010_t *gsp, uint32_t data)
{
    GSP_SP() -= 0x20;
    tms34010_wfield(gsp, GSP_SP(), data, 32);
}

static void
take_vector(tms34010_t *gsp, uint32_t vector)
{
    gsp->st = 0x00000010;
    gsp->pc = tms34010_rfield(gsp, vector, 32, 0);
    gsp->icount -= 16;
}

void
tms34010_check_interrupt(tms34010_t *gsp)
{
    uint32_t vector = 0;
    int      irq;

    if (!gsp->executing)
        return;

    /* NMI cannot be masked; NMIM=1 discards the interrupted context
       (UG p. 6-32..6-33 / PDF 125-126). */
    if (IOREG(TMS34010_HSTCTLH) & 0x0100) {
        IOREG(TMS34010_HSTCTLH) &= ~0x0100;
        if (!(IOREG(TMS34010_HSTCTLH) & 0x0200)) {
            push(gsp, gsp->pc);
            push(gsp, gsp->st);
        }
        take_vector(gsp, 0xfffffee0);
        return;
    }

    irq = IOREG(TMS34010_INTPEND) & IOREG(TMS34010_INTENB);
    if (!(gsp->st & STBIT_IE) || !irq)
        return;

    if (irq & TMS34010_HI)
        vector = 0xfffffec0;
    else if (irq & TMS34010_DI)
        vector = 0xfffffea0;
    else if (irq & TMS34010_WV)
        vector = 0xfffffe80;
    else if (irq & TMS34010_INT1)
        vector = 0xffffffc0;
    else if (irq & TMS34010_INT2)
        vector = 0xffffffa0;

    if (vector) {
        push(gsp, gsp->pc);
        push(gsp, gsp->st);
        take_vector(gsp, vector);
    }
}

void
tms34010_set_irq(tms34010_t *gsp, int line, int state)
{
    uint16_t bit = line ? TMS34010_INT2 : TMS34010_INT1;

    /* The GSP catches up to the moment the input changes first. */
    tms34010_sync(gsp);
    if (state)
        IOREG(TMS34010_INTPEND) |= bit;
    else
        IOREG(TMS34010_INTPEND) &= ~bit;
}

/***************************************************************************
    I/O REGISTERS (UG section 6)
***************************************************************************/

/* The fraction of the current line that has passed, as a VCLK count. While
   a catch-up runs, "now" is the GSP's own position in it, not the host TSC
   the catch-up runs to. */
static uint16_t
hcount_now(tms34010_t *gsp)
{
    uint32_t total  = IOREG(TMS34010_HTOTAL) + 1;
    uint64_t cpu_hz = (uint64_t) cpuclock;
    uint64_t now    = tsc;
    uint64_t elapsed;
    uint64_t h;

    if (gsp->in_sync && gsp->executing && gsp->clock) {
        uint64_t done = gsp->sync_states + (uint64_t) (gsp->exec_start - gsp->icount);
        uint64_t t    = gsp->sync_base_tsc + (done * cpu_hz) / gsp->clock;

        if (t < now)
            now = t;
    }
    if (!gsp->vclk || !cpu_hz || (now < gsp->line_tsc))
        return IOREG(TMS34010_HCOUNT);
    elapsed = ((now - gsp->line_tsc) * gsp->vclk) / cpu_hz;
    if (elapsed >= gsp->line_vclks)
        elapsed = gsp->line_vclks ? (gsp->line_vclks - 1) : 0;
    h = gsp->line_hstart + elapsed;
    return h % total;
}

uint16_t
tms34010_io_read(tms34010_t *gsp, int reg)
{
    switch (reg) {
        case TMS34010_HCOUNT:
            return hcount_now(gsp);

        case TMS34010_REFCNT:
            return (gsp->total_cycles / 16) & 0xfffc;

        default:
            break;
    }

    return IOREG(reg);
}

void
tms34010_io_write(tms34010_t *gsp, int reg, uint16_t data, uint16_t mask)
{
    uint16_t oldreg = IOREG(reg);
    uint16_t newreg;

    IOREG(reg) = data;

    switch (reg) {
        case TMS34010_CONTROL:
            set_raster_op(gsp);
            tms34010_set_pixel_function(gsp);
            break;

        case TMS34010_PSIZE:
            tms34010_set_pixel_function(gsp);

            switch (data) {
                default:
                    /* Only 1, 2, 4, 8 and 16 are defined (UG p. 6-45 /
                       PDF 138); 20h is modeled below. */
                    gsp->undefined_psize++;
                    tms34010_log("TMS34010: undefined PSIZE %04X written, PC = %08X\n", data, gsp->pc);
                    gsp->pixelshift = 0;
                    break;
                case 0x01:
                    gsp->pixelshift = 0;
                    break;
                case 0x02:
                    gsp->pixelshift = 1;
                    break;
                case 0x04:
                    gsp->pixelshift = 2;
                    break;
                case 0x08:
                    gsp->pixelshift = 3;
                    break;
                case 0x10:
                    gsp->pixelshift = 4;
                    break;
                case 0x20:
                    /* Undefined on the TMS34010 (UG p. 6-45 / PDF 138);
                       modeled on the TMS34020, where PSIZE 20h shifts X
                       by 5 for XY conversion (TMS34020 UG p. 4-77 /
                       PDF 170). */
                    gsp->pixelshift = 5;
                    break;
            }
            break;

        case TMS34010_PMASK:
            gsp->pmask32 = data | ((uint32_t) data << 16);
            break;

        case TMS34010_DPYCTL:
            tms34010_set_pixel_function(gsp);
            break;

        case TMS34010_HSTCTLH:
            /* The GSP may halt itself by writing HLT (UG p. 6-35 /
               PDF 128); it stops at the end of the current instruction. */
            if ((mask & 0xff00) && (data & 0x8000) && !gsp->external_host_access)
                gsp->icount = 0;
            break;

        case TMS34010_HSTCTLL:
            if (mask & 0x00ff) {
                /* UG p. 6-36 / PDF 129: the GSP changes MSGOUT, may set
                   INTOUT and may clear INTIN; the host changes MSGIN, may
                   set INTIN and may clear INTOUT. */
                if (!gsp->external_host_access) {
                    newreg = (oldreg & 0xff8f) | (data & 0x0070);
                    newreg |= data & 0x0080;
                    newreg &= data | ~0x0008;
                } else {
                    newreg = (oldreg & 0xfff8) | (data & 0x0007);
                    newreg &= data | ~0x0080;
                    newreg |= data & 0x0008;
                }
                IOREG(reg) = newreg;

                /* INTOUT drives HINT (UG p. 6-37 / PDF 130). */
                if (!(oldreg & 0x0080) && (newreg & 0x0080)) {
                    if (gsp->int_out)
                        gsp->int_out(gsp->priv, 1);
                } else if ((oldreg & 0x0080) && !(newreg & 0x0080)) {
                    if (gsp->int_out)
                        gsp->int_out(gsp->priv, 0);
                }

                /* HIP in INTPEND follows INTIN at all times (UG p. 6-37 /
                   PDF 130). */
                if (newreg & 0x0008)
                    IOREG(TMS34010_INTPEND) |= TMS34010_HI;
                else
                    IOREG(TMS34010_INTPEND) &= ~TMS34010_HI;
            }
            break;

        case TMS34010_CONVSP:
            gsp->convsp = 1 << (~data & 0x1f);
            break;

        case TMS34010_CONVDP:
            gsp->convdp = 1 << (~data & 0x1f);
            break;

        case TMS34010_INTENB:
            tms34010_check_interrupt(gsp);
            break;

        case TMS34010_INTPEND:
            /* X1P, X2P and HIP are read-only; WVP and DIP only take
               writes of 0 (UG p. 6-40 / PDF 133). */
            IOREG(TMS34010_INTPEND) = oldreg;
            if (!(data & TMS34010_WV))
                IOREG(TMS34010_INTPEND) &= ~TMS34010_WV;
            if (!(data & TMS34010_DI))
                IOREG(TMS34010_INTPEND) &= ~TMS34010_DI;
            break;

        default:
            break;
    }

    tms34010_log("TMS34010: I/O %02X = %04X\n", reg, IOREG(reg));
}

/***************************************************************************
    HOST INTERFACE (UG section 10; HSTCTL p. 6-32..6-37 / PDF 125-130)
***************************************************************************/

/* With LBL=0 a local cycle starts on an access to the upper byte of
   HSTDATA, with LBL=1 on the lower byte (UG p. 6-34 / PDF 127). A 16-bit
   access always starts one. */
static int
host_cycle(tms34010_t *gsp, uint16_t mask)
{
    if (IOREG(TMS34010_HSTCTLH) & 0x2000)
        return !!(mask & 0x00ff);
    return !!(mask & 0xff00);
}

void
tms34010_host_w(tms34010_t *gsp, int reg, uint16_t data, uint16_t mask)
{
    uint32_t addr;

    tms34010_sync(gsp);

    switch (reg) {
        case TMS34010_HOST_ADDRESS_H:
            IOREG(TMS34010_HSTADRH) = (IOREG(TMS34010_HSTADRH) & ~mask) | (data & mask);
            break;

        case TMS34010_HOST_ADDRESS_L:
            IOREG(TMS34010_HSTADRL) = (IOREG(TMS34010_HSTADRL) & ~mask) | (data & mask);
            break;

        case TMS34010_HOST_DATA:
            IOREG(TMS34010_HSTDATA) = (IOREG(TMS34010_HSTDATA) & ~mask) | (data & mask);
            if (!host_cycle(gsp, mask))
                break;

            /* The low four bits of the pointer are forced to 0 (UG p. 6-30
               / PDF 123); INCW steps it after the write (p. 6-35 /
               PDF 128). */
            addr = ((uint32_t) IOREG(TMS34010_HSTADRH) << 16) | IOREG(TMS34010_HSTADRL);
            tms34010_write_word(gsp, addr & 0xfffffff0, IOREG(TMS34010_HSTDATA));

            if (IOREG(TMS34010_HSTCTLH) & 0x0800) {
                addr += 0x10;
                IOREG(TMS34010_HSTADRH) = addr >> 16;
                IOREG(TMS34010_HSTADRL) = (uint16_t) addr;
            }
            break;

        case TMS34010_HOST_CONTROL:
            gsp->external_host_access = 1;
            if (mask & 0xff00)
                tms34010_io_write(gsp, TMS34010_HSTCTLH, data & 0xff00, 0xff00);
            if (mask & 0x00ff)
                tms34010_io_write(gsp, TMS34010_HSTCTLL, data & 0x00ff, 0x00ff);
            gsp->external_host_access = 0;
            break;

        default:
            tms34010_log("TMS34010: host write to invalid register %d\n", reg);
            break;
    }
}

uint16_t
tms34010_host_r(tms34010_t *gsp, int reg, uint16_t mask)
{
    uint32_t addr;
    uint16_t result = 0;

    tms34010_sync(gsp);

    switch (reg) {
        case TMS34010_HOST_ADDRESS_H:
            result = IOREG(TMS34010_HSTADRH);
            break;

        case TMS34010_HOST_ADDRESS_L:
            result = IOREG(TMS34010_HSTADRL);
            break;

        case TMS34010_HOST_DATA:
            addr   = ((uint32_t) IOREG(TMS34010_HSTADRH) << 16) | IOREG(TMS34010_HSTADRL);
            result = tms34010_read_word(gsp, addr & 0xfffffff0);

            /* The chip prefetches the next word after each read, stepping
               the pointer first when INCR is set (UG p. 6-34 / PDF 127);
               reading memory at the time of the access returns the same
               sequence. */
            if (host_cycle(gsp, mask) && (IOREG(TMS34010_HSTCTLH) & 0x1000)) {
                addr += 0x10;
                IOREG(TMS34010_HSTADRH) = addr >> 16;
                IOREG(TMS34010_HSTADRL) = (uint16_t) addr;
            }
            break;

        case TMS34010_HOST_CONTROL:
            result = (IOREG(TMS34010_HSTCTLH) & 0xff00) | (IOREG(TMS34010_HSTCTLL) & 0x00ff);
            break;

        default:
            tms34010_log("TMS34010: host read of invalid register %d\n", reg);
            break;
    }

    return result;
}

/***************************************************************************
    RUN LOOP
***************************************************************************/

void
tms34010_execute(tms34010_t *gsp, int states)
{
    int32_t start;

    gsp->icount += states;

    /* A halted GSP takes no interrupts, NMI included (UG p. 6-35 /
       PDF 128). */
    if (IOREG(TMS34010_HSTCTLH) & 0x8000) {
        gsp->icount = 0;
        return;
    }
    if (gsp->icount <= 0)
        return;

    /* With HCS high at reset the GSP starts halted and fetches the reset
       vector when the host first clears HLT (UG p. 6-35 / PDF 128). */
    if (gsp->reset_deferred) {
        gsp->reset_deferred = 0;
        gsp->pc             = tms34010_rfield(gsp, 0xffffffe0, 32, 0);
    }

    start           = gsp->icount;
    gsp->exec_start = start;
    gsp->executing  = 1;
    tms34010_check_interrupt(gsp);
    do {
        uint16_t op;

        gsp->ppc = gsp->pc;
        op       = tms34010_read_word(gsp, gsp->pc);
        gsp->pc += 0x10;
        tms34010_execute_op(gsp, op);
    } while (gsp->icount > 0);
    gsp->executing = 0;
    gsp->total_cycles += start - gsp->icount;
}

void
tms34010_sync(tms34010_t *gsp)
{
    uint64_t cpu_hz = (uint64_t) cpuclock;
    uint64_t now    = tsc;
    uint64_t delta;
    uint64_t part;
    uint64_t states;

    if (!cpu_hz || (now <= gsp->last_tsc) || gsp->in_sync) {
        if (!gsp->in_sync)
            gsp->last_tsc = now;
        return;
    }

    /* States = elapsed TSC * GSP clock / CPU clock, with the remainder kept
       for the next call; split so the product cannot overflow. */
    delta        = now - gsp->last_tsc;
    part         = (delta % cpu_hz) * gsp->clock + gsp->tsc_acc;
    states       = (delta / cpu_hz) * gsp->clock + part / cpu_hz;
    gsp->tsc_acc = part % cpu_hz;

    gsp->sync_base_tsc = gsp->last_tsc;
    gsp->sync_states   = 0;
    gsp->last_tsc      = now;
    gsp->in_sync       = 1;
    while (states > 0) {
        int chunk = (states > 1000000) ? 1000000 : (int) states;

        tms34010_execute(gsp, chunk);
        states -= chunk;
        gsp->sync_states += chunk;
    }
    gsp->in_sync = 0;
}

/* The GSP's own slice: catch up every 100 us of emulated time, so it keeps
   running, and the backlog a host access may meet stays short, while the
   board produces no scan lines (VCLK stopped). */
static void
tms34010_slice(void *priv)
{
    tms34010_t *gsp = (tms34010_t *) priv;

    tms34010_sync(gsp);
    timer_advance_u64(&gsp->slice_timer, (uint64_t) ((cpuclock / 10000.0) * 4294967296.0));
}

/***************************************************************************
    VIDEO TIMING (UG section 9, p. 9-1..9-25 / PDF 192-216)

    One call per scan line. HCOUNT counts 0..HTOTAL VCLKs per line and
    VCOUNT counts lines 0..VTOTAL (p. 9-6, 9-8 / PDF 197, 199). At the start
    of horizontal blanking (HCOUNT = HSBLNK):
    - DIP is set when VCOUNT = DPYINT and ENV = 1 (p. 9-13 / PDF 204,
      p. 6-22 / PDF 115);
    - DPYADR is loaded from DPYSTRT when VCOUNT = VSBLNK (p. 9-10 /
      PDF 201);
    - on displayed lines the screen-refresh cycle steps DPYADR: SRFADR goes
      down by DUDATE every LCSTRT + 1 lines, LNCNT counts the lines between
      (DPYADR p. 6-17 / PDF 110, DPYSTRT p. 6-24 / PDF 117); SRE = 0 stops
      it (p. 6-21 / PDF 114).
    Interlaced timing (NIL = 0, p. 9-11..9-13 / PDF 202-204): the even
    field comes first and ends half way through line VTOTAL, where the odd
    field begins. In the odd field VCOUNT moves past VESYNC half way
    through a line (Figure 9-10, p. 9-12 / PDF 203): the line VCOUNT =
    VESYNC runs from HTOTAL/2 to the end of the line and gets the blanking
    event when HSBLNK lies in that half. With HSBLNK = HTOTAL/2, as the UG
    assumes, DPYINT = VESYNC raises no DI in the odd field (p. 9-13 /
    PDF 204). Each field is VTOTAL + 1/2 lines. The DPYADR load that
    precedes an even field also steps SRFADR by half of DUDATE (p. 6-20 /
    PDF 113).
***************************************************************************/

static void
step_dpyadr(tms34010_t *gsp)
{
    uint16_t dpyadr = IOREG(TMS34010_DPYADR);

    if ((dpyadr & 3) == 0)
        dpyadr = ((dpyadr & 0xfffc) - (IOREG(TMS34010_DPYCTL) & 0x03fc)) | (IOREG(TMS34010_DPYSTRT) & 0x0003);
    else
        dpyadr = (dpyadr & 0xfffc) | ((dpyadr - 1) & 3);
    IOREG(TMS34010_DPYADR) = dpyadr;
}

static void
hblank_start(tms34010_t *gsp, uint16_t vcount, int interlaced)
{
    uint16_t dpyctl = IOREG(TMS34010_DPYCTL);

    if ((dpyctl & 0x8000) && (vcount == IOREG(TMS34010_DPYINT)))
        IOREG(TMS34010_INTPEND) |= TMS34010_DI;

    if (vcount == IOREG(TMS34010_VSBLNK)) {
        IOREG(TMS34010_DPYADR) = IOREG(TMS34010_DPYSTRT);
        /* This blanking interval ends the odd field; the even field
           follows. */
        if (interlaced && gsp->field) {
            uint16_t dpyadr = IOREG(TMS34010_DPYADR);
            uint16_t half   = ((dpyctl & 0x03fc) >> 1) & 0x03fc;

            IOREG(TMS34010_DPYADR) = ((dpyadr & 0xfffc) - half) | (dpyadr & 3);
        }
    } else if ((dpyctl & 0x1000) && (vcount >= IOREG(TMS34010_VEBLNK)) && (vcount < IOREG(TMS34010_VSBLNK)))
        step_dpyadr(gsp);
}

void
tms34010_video_line(tms34010_t *gsp, tms34010_line_t *line)
{
    uint16_t vcount     = IOREG(TMS34010_VCOUNT);
    uint16_t dpyctl     = IOREG(TMS34010_DPYCTL);
    uint32_t htotal     = (uint32_t) IOREG(TMS34010_HTOTAL) + 1;
    uint32_t half       = htotal / 2;
    int      interlaced = !(dpyctl & 0x4000);
    uint32_t vclks      = htotal;
    int      blank_event = 1;
    uint16_t dpyadr;

    tms34010_sync(gsp);

    if (interlaced) {
        if (!gsp->field && (vcount == IOREG(TMS34010_VTOTAL))) {
            vclks       = half;
            blank_event = IOREG(TMS34010_HSBLNK) < half;
        } else if (gsp->field && (vcount == IOREG(TMS34010_VESYNC))) {
            vclks       = htotal - half;
            blank_event = IOREG(TMS34010_HSBLNK) >= half;
        }
    }

    /* The refresh address of this line, before the blanking interval at
       its end steps it. With ORG = 0 SRSTRT holds the 1s complement of the
       start address (UG p. 6-24 / PDF 117). */
    dpyadr = IOREG(TMS34010_DPYADR);
    if (!(dpyctl & 0x0400))
        dpyadr ^= 0xfffc;
    line->vcount     = vcount;
    line->rowaddr    = dpyadr >> 4;
    line->coladdr    = ((dpyadr & 0x007c) << 4) | (IOREG(TMS34010_DPYTAP) & 0x3fff);
    line->yoffset    = (IOREG(TMS34010_DPYSTRT) - IOREG(TMS34010_DPYADR)) & 3;
    line->enabled    = !!(dpyctl & 0x8000);
    line->vblank     = !((vcount >= IOREG(TMS34010_VEBLNK)) && (vcount < IOREG(TMS34010_VSBLNK)));
    line->field      = gsp->field;
    line->interlaced = interlaced;
    line->heblnk     = IOREG(TMS34010_HEBLNK);
    line->hsblnk     = IOREG(TMS34010_HSBLNK);

    if (blank_event)
        hblank_start(gsp, vcount, interlaced);

    if (vcount >= IOREG(TMS34010_VTOTAL)) {
        vcount = 0;
        gsp->field = interlaced ? !gsp->field : 0;
    } else
        vcount++;
    IOREG(TMS34010_VCOUNT) = vcount;

    /* Length of the next line. */
    gsp->line_hstart = (gsp->line_hstart + vclks) % htotal;
    gsp->line_vclks  = htotal;
    if (interlaced) {
        if (!gsp->field && (vcount == IOREG(TMS34010_VTOTAL)))
            gsp->line_vclks = half;
        else if (gsp->field && (vcount == IOREG(TMS34010_VESYNC)))
            gsp->line_vclks = htotal - half;
    }
    gsp->line_tsc = tsc;
    line->vclks   = gsp->line_vclks;
}

/***************************************************************************
    SETUP
***************************************************************************/

void
tms34010_set_vram(tms34010_t *gsp, uint8_t *vram, uint32_t base_bitaddr, uint32_t size_bytes)
{
    gsp->vram      = vram;
    gsp->vram_base = base_bitaddr;
    gsp->vram_bits = vram ? (size_bytes << 3) : 0;
}

void
tms34010_set_vclk(tms34010_t *gsp, uint64_t vclk)
{
    gsp->vclk = vclk;
}

void
tms34010_reset(tms34010_t *gsp)
{
    gsp->ppc                  = 0;
    gsp->st                   = 0;
    gsp->pixel_write          = NULL;
    gsp->pixel_read           = NULL;
    gsp->raster_op            = NULL;
    gsp->pixel_op             = NULL;
    gsp->pixel_op_timing      = 0;
    gsp->convsp               = 0;
    gsp->convdp               = 0;
    gsp->gfxcycles            = 0;
    gsp->pixelshift           = 0;
    gsp->pmask32              = 0;
    gsp->external_host_access = 0;
    gsp->executing            = 0;
    gsp->icount               = 0;
    gsp->field                = 0;
    gsp->line_hstart          = 0;
    gsp->line_vclks           = 1;
    gsp->line_tsc             = tsc;
    gsp->last_tsc             = tsc;
    gsp->tsc_acc              = 0;
    memset(gsp->regs, 0, sizeof(gsp->regs));
    memset(gsp->ioregs, 0, sizeof(gsp->ioregs));
    memset(gsp->shiftreg, 0, sizeof(gsp->shiftreg));

    /* All I/O registers clear at reset except HLT, which follows HCS
       (UG p. 6-3 / PDF 96). */
    gsp->pc = tms34010_rfield(gsp, 0xffffffe0, 32, 0) & 0xfffffff0;
    gsp->st = 0x00000010;
    tms34010_set_pixel_function(gsp);

    gsp->reset_deferred = gsp->halt_on_reset;
    if (gsp->reset_deferred)
        tms34010_io_write(gsp, TMS34010_HSTCTLH, 0x8000, 0xffff);
}

void
tms34010_init(tms34010_t *gsp, uint64_t clock, int halt_on_reset)
{
    gsp->clock         = clock;
    gsp->halt_on_reset = !!halt_on_reset;
    tms34010_reset(gsp);

    timer_add(&gsp->slice_timer, tms34010_slice, gsp, 0);
    timer_set_delay_u64(&gsp->slice_timer, (uint64_t) ((cpuclock / 10000.0) * 4294967296.0));
}

void
tms34010_close(tms34010_t *gsp)
{
    timer_disable(&gsp->slice_timer);
}
