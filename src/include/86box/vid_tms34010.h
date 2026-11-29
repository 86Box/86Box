/*
 * 86Box    A hypervisor and IBM PC system emulator that specializes in
 *          running old operating systems and software designed for IBM
 *          PC systems and compatibles from 1981 through fairly recent
 *          system designs based on the PCI bus.
 *
 *          This file is part of the 86Box distribution.
 *
 *          Texas Instruments TMS34010 graphics system processor (GSP),
 *          ported from MAME.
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
 *          The core is derived from MAME (src/devices/cpu/tms34010),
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
#ifndef VIDEO_TMS34010_H
#define VIDEO_TMS34010_H

#include <stdint.h>
#include <86box/timer.h>

/* I/O register indexes; register n sits at GSP address C0000000h + n * 10h
   (UG p. 6-2 / PDF 95). */
enum {
    TMS34010_HESYNC = 0,
    TMS34010_HEBLNK,
    TMS34010_HSBLNK,
    TMS34010_HTOTAL,
    TMS34010_VESYNC,
    TMS34010_VEBLNK,
    TMS34010_VSBLNK,
    TMS34010_VTOTAL,
    TMS34010_DPYCTL,
    TMS34010_DPYSTRT,
    TMS34010_DPYINT,
    TMS34010_CONTROL,
    TMS34010_HSTDATA,
    TMS34010_HSTADRL,
    TMS34010_HSTADRH,
    TMS34010_HSTCTLL,
    TMS34010_HSTCTLH,
    TMS34010_INTENB,
    TMS34010_INTPEND,
    TMS34010_CONVSP,
    TMS34010_CONVDP,
    TMS34010_PSIZE,
    TMS34010_PMASK,
    TMS34010_DPYTAP = 27,
    TMS34010_HCOUNT,
    TMS34010_VCOUNT,
    TMS34010_DPYADR,
    TMS34010_REFCNT
};

/* INTENB / INTPEND bits (UG p. 6-38 / PDF 131). */
#define TMS34010_INT1 0x0002
#define TMS34010_INT2 0x0004
#define TMS34010_HI   0x0200
#define TMS34010_DI   0x0400
#define TMS34010_WV   0x0800

/* Host interface register select, the HFS1-HFS0 encoding of UG p. 2-5 /
   PDF 30. Which host addresses reach them is the board's decode. */
#define TMS34010_HOST_ADDRESS_L 0
#define TMS34010_HOST_ADDRESS_H 1
#define TMS34010_HOST_DATA      2
#define TMS34010_HOST_CONTROL   3

typedef struct tms34010_t tms34010_t;

/* XY operand: X in the low half of a register, Y in the high half (UG
   p. 4-11 / PDF 60). The union below assumes a little-endian host, like
   the rest of 86Box. */
typedef struct tms34010_xy_t {
    int16_t x;
    int16_t y;
} tms34010_xy_t;

/* What the board needs to draw one scan line, returned by
   tms34010_video_line(). */
typedef struct tms34010_line_t {
    uint16_t vcount;   /* VCOUNT of the line just finished */
    /* Screen-refresh address of this line (DPYADR p. 6-17..6-18 / PDF
       110-111, DPYTAP p. 6-25 / PDF 118). rowaddr holds logical address
       bits 12-23 (DPYADR bits 4-15). coladdr is the LAD value of the column
       phase: bit n is logical address bit n + 4 (DPYADR bits 2-6 in bits
       6-10, ORed with DPYTAP). The bit address the line starts at is
       (rowaddr << 12) | ((coladdr << 4) & 0x7ff0). */
    uint16_t rowaddr;
    uint16_t coladdr;
    uint8_t  yoffset;  /* lines since the last screen-refresh cycle */
    uint8_t  enabled;  /* DPYCTL ENV */
    uint8_t  vblank;   /* the line lies in vertical blanking */
    uint8_t  field;    /* interlaced: 0 = even field, 1 = odd field */
    uint8_t  interlaced;
    uint16_t heblnk;   /* first displayed VCLK of the line */
    uint16_t hsblnk;   /* first blanked VCLK of the line */
    uint32_t vclks;    /* length of the line now starting (the next call's
                          line), in VCLK periods */
} tms34010_line_t;

typedef struct tms34010_t {
    uint32_t pc;
    uint32_t ppc;
    uint32_t st;

    /* A0-A14 = regs[0..14], SP = regs[15], B0-B14 = regs[30..16]. */
    union {
        int32_t       reg;
        tms34010_xy_t xy;
    } regs[31];

    uint16_t ioregs[32];

    int32_t  icount;
    int32_t  gfxcycles;
    uint32_t convsp;
    uint32_t convdp;
    uint8_t  pixelshift;
    uint8_t  reset_deferred;
    uint8_t  halt_on_reset;
    uint8_t  external_host_access;
    uint8_t  executing;
    uint64_t total_cycles;

    /* Derived from CONTROL, PSIZE, DPYCTL and PMASK; rebuilt only by I/O
       register writes. */
    void     (*pixel_write)(tms34010_t *gsp, uint32_t offset, uint32_t data);
    uint32_t (*pixel_read)(tms34010_t *gsp, uint32_t offset);
    uint32_t (*raster_op)(tms34010_t *gsp, uint32_t newpix, uint32_t oldpix);
    uint32_t (*pixel_op)(uint32_t dstpix, uint32_t mask, uint32_t srcpix);
    uint32_t pixel_op_timing;
    uint32_t pmask32;        /* PMASK in both halves, 0 when masking is off */
    uint32_t undefined_psize; /* writes of a PSIZE value the UG leaves undefined */

    uint16_t shiftreg[4096];

    /* Board memory. Addresses are 16-bit word addresses (GSP bit address
       >> 4). The board may also hand over a host pointer to a window of
       its memory; accesses inside it skip the callbacks. */
    void    *priv;
    uint16_t (*read16)(void *priv, uint32_t word_addr);
    void     (*write16)(void *priv, uint32_t word_addr, uint16_t data, uint16_t mask);
    uint8_t  *vram;
    uint32_t vram_base; /* GSP bit address of vram[0] */
    uint32_t vram_bits; /* window size in bits */

    /* Optional board hooks. */
    void (*int_out)(void *priv, int state);
    void (*to_shiftreg)(void *priv, uint32_t bitaddr, uint16_t *shiftreg);
    void (*from_shiftreg)(void *priv, uint32_t bitaddr, uint16_t *shiftreg);

    /* Clocking: GSP machine states per second (INCLK / 8, UG p. A-41 /
       PDF 612) against the emulated CPU's TSC. */
    uint64_t clock;
    uint64_t last_tsc;
    uint64_t tsc_acc;
    uint64_t sync_base_tsc; /* TSC the running catch-up started from */
    uint64_t sync_states;   /* states it has run so far */
    int32_t  exec_start;
    uint8_t  in_sync;
    pc_timer_t slice_timer; /* sync-only slice, every 100 us */

    /* Video timing state (UG section 9). */
    uint64_t vclk;      /* VCLK in Hz, set by the board for the mode */
    uint64_t line_tsc;  /* TSC at the start of the current line */
    uint16_t line_hstart;
    uint32_t line_vclks;
    uint8_t  field;
} tms34010_t;

/* The core allocates nothing: the board owns the tms34010_t, fills in priv,
   read16, write16 (and the optional hooks) before tms34010_init(), calls
   tms34010_close() to stop the core's slice timer, and frees it. */
extern void     tms34010_init(tms34010_t *gsp, uint64_t clock, int halt_on_reset);
extern void     tms34010_close(tms34010_t *gsp);
extern void     tms34010_reset(tms34010_t *gsp);
extern void     tms34010_set_vram(tms34010_t *gsp, uint8_t *vram, uint32_t base_bitaddr, uint32_t size_bytes);
extern void     tms34010_set_vclk(tms34010_t *gsp, uint64_t vclk);

/* Runs the GSP for the given number of machine states; an instruction that
   overruns the budget leaves a debt taken from the next call. */
extern void     tms34010_execute(tms34010_t *gsp, int states);
/* Catches the GSP up with the emulated CPU's TSC. */
extern void     tms34010_sync(tms34010_t *gsp);

extern void     tms34010_host_w(tms34010_t *gsp, int reg, uint16_t data, uint16_t mask);
extern uint16_t tms34010_host_r(tms34010_t *gsp, int reg, uint16_t mask);
extern void     tms34010_set_irq(tms34010_t *gsp, int line, int state);

/* Ends the current scan line: the board calls this once per line from its
   line timer. The core's own 100 us slice timer keeps the GSP running when
   no lines are produced. */
extern void     tms34010_video_line(tms34010_t *gsp, tms34010_line_t *line);

/* Used by the instruction file and by tests. */
extern uint16_t tms34010_read_word(tms34010_t *gsp, uint32_t bitaddr);
extern void     tms34010_write_word(tms34010_t *gsp, uint32_t bitaddr, uint16_t data);
extern uint16_t tms34010_io_read(tms34010_t *gsp, int reg);
extern void     tms34010_io_write(tms34010_t *gsp, int reg, uint16_t data, uint16_t mask);
extern uint32_t tms34010_rfield(tms34010_t *gsp, uint32_t offset, int size, int sext);
extern void     tms34010_wfield(tms34010_t *gsp, uint32_t offset, uint32_t data, int size);
extern void     tms34010_check_interrupt(tms34010_t *gsp);
extern void     tms34010_execute_op(tms34010_t *gsp, uint16_t op);
extern void     tms34010_set_pixel_function(tms34010_t *gsp);

#endif /*VIDEO_TMS34010_H*/
