/*
 * 86Box    A hypervisor and IBM PC system emulator that specializes in
 *          running old operating systems and software designed for IBM
 *          PC systems and compatibles from 1981 through fairly recent
 *          system designs based on the PCI bus.
 *
 *          This file is part of the 86Box distribution.
 *
 *          ATi Mach64 graphics card emulation.
 *          The ATi Mach64 is a 1994 Windows 2D accelerator.
 *          Technical information is available at: https://bitsavers.org/components/ati/RRG-S00700-05_mach64_Register_Reference_Guide_1999410.pdf
 *
 * Authors: Sarah Walker, <https://pcem-emulator.co.uk/>
 *          Miran Grca, <mgrca8@gmail.com>
 *          Connor Hyde, <mario64crashed@gmail.com> <https://starfrost.net>
 *          Avastrap2, <https://github.com/Avastrap2>
 *
 *          Copyright 2008-2019 Sarah Walker.
 *          Copyright 2016-2019 Miran Grca.
 *          Copyright 2026 Connor Hyde.
 *          Copyright 2026 Avastrap2.
 */

#include "vid_ati_mach64.h"

video_timings_t timing_mach64_isa = { .type = VIDEO_ISA, .write_b = 3, .write_w = 3, .write_l = 6, .read_b = 5, .read_w = 5, .read_l = 10 };
/* In an 8-bit slot every access is an 8-bit ISA cycle, a word two of them:
   the figures of the 8-bit VGA and EGA here. */
video_timings_t timing_mach64_isa8 = { .type = VIDEO_ISA, .write_b = 8, .write_w = 16, .write_l = 32, .read_b = 8, .read_w = 16, .read_l = 32 };
video_timings_t timing_mach64_vlb = { .type = VIDEO_BUS, .write_b = 2, .write_w = 2, .write_l = 1, .read_b = 20, .read_w = 20, .read_l = 21 };
video_timings_t timing_mach64_pci = { .type = VIDEO_PCI, .write_b = 2, .write_w = 2, .write_l = 1, .read_b = 20, .read_w = 20, .read_l = 21 };
/* The Rage Pro, the same counts at the AGP's clock. */
static video_timings_t timing_mach64_agp = { .type = VIDEO_AGP, .write_b = 2, .write_w = 2, .write_l = 1, .read_b = 20, .read_w = 20, .read_l = 21 };


/* DP_*_PIX_WIDTH: 0 mono, 1 4 bpp, 2 8 bpp, 3 15 bpp, 4 16 bpp, 6 32 bpp (RRG 3-39). */
int mach64_width[8] = { WIDTH_1BIT, WIDTH_4BIT, 0, 1, 1, 2, 2, 0 };

#ifdef ENABLE_MACH64_LOG
int mach64_do_log = ENABLE_MACH64_LOG;

void
mach64_log(const char *fmt, ...)
{
    va_list ap;

    if (mach64_do_log) {
        va_start(ap, fmt);
        pclog_ex(fmt, ap);
        va_end(ap);
    }
}
#endif

// x86 I/O port output function
/* In accelerator mode (CRTC_EXT_DISP_EN) the DAC answers at the VGA
   addresses 3C6-3C9 only while DAC_VGA_ADR_EN (DAC_CNTL bit 13) is set;
   DAC_REGS reaches it always (RRG 3-32). */
static int
mach64_vga_dac_decoded(const mach64_t *mach64)
{
    return !(mach64->crtc_gen_cntl & (1 << 24)) || (mach64->dac_cntl & (1 << 13));
}

/* The VGA's CPU paging (VGA Register Guide 5-17, 5-26, 5-27): ATI32 bits
   4:1 page writes, and reads as well unless ATI3E bit 3 splits them, when
   bits 7:5 page reads. Bit 0 "must be set to logical zero" and pages
   nothing; the BIOS's VESA window call keeps whatever is there, so it
   cannot be read as a page bit. The pages are 64K, or 128K while ATI3D
   bit 2 opens A0000-BFFFF. */
static void
mach64_update_vga_banks(mach64_t *mach64)
{
    svga_t        *svga  = &mach64->svga;
    const uint8_t  ati32 = mach64->regs[0x32];
    const uint32_t size  = (mach64->regs[0x3d] & 0x04) ? 0x20000 : 0x10000;
    const uint32_t wpage = (ati32 >> 1) & 0x0f;
    const uint32_t rpage = (mach64->regs[0x3e] & 0x08) ? (ati32 >> 5) : wpage;

    svga->write_bank = wpage * size;
    svga->read_bank  = rpage * size;
}

static void mach64_update_rom(mach64_t *mach64);
static void mach64_update_irqs(mach64_t *mach64);

/* The CRTC write protects a GX adds to CRT11 bit 7 (VGA Register Guide
   5-14, 5-19, 5-23). Returns 0 to drop the write; otherwise *val keeps the
   old value in the bits that are protected. */
static int
mach64_crtc_write_filter(const mach64_t *mach64, int reg, uint8_t old, uint8_t *val)
{
    const uint8_t ati34  = mach64->regs[0x34];
    /* ATI34 bit 5 replaces CRT11 bit 7 as the CRT00-CRT07 protect; bit 7
       has CRT11 bit 7 ignored (5-19). */
    const int     prot07 = (ati34 & 0x20) ? 1 : ((mach64->svga.crtc[0x11] & 0x80) && !(ati34 & 0x80));
    uint8_t       keep   = 0;

    if ((reg < 7) && prot07)
        return 0;
    if ((reg == 7) && prot07)
        keep |= ~0x10; /* bit 4 stays writable */
    switch (reg) {
        case 0x06:
        case 0x10:
        case 0x12:
        case 0x15:
        case 0x16:
            if (ati34 & 0x08) /* bit 3: the vertical timing registers */
                return 0;
            break;
        case 0x07:
            if (ati34 & 0x08)
                keep |= ~0x10;
            break;
        case 0x08:
            if (ati34 & 0x40) /* bit 6: CRT08 bits 6:0, CRT14 bits 4:0 */
                keep |= 0x7f;
            break;
        case 0x09:
            if (ati34 & 0x04) /* bit 2: CRT09 bits 4:0 and 7 */
                keep |= 0x9f;
            if (ati34 & 0x08)
                keep |= 0x20;
            if (mach64->regs[0x2b] & 0x08) /* the double scan lock */
                keep |= 0x80;
            break;
        case 0x0a:
        case 0x0b:
            if (ati34 & 0x10) /* bit 4: the cursor registers */
                return 0;
            break;
        case 0x11:
            if (ati34 & 0x08)
                keep |= 0x0f;
            break;
        case 0x14:
            if (ati34 & 0x40)
                keep |= 0x1f;
            break;
        case 0x18:
            if (mach64->regs[0x39] & 0x80)
                return 0;
            break;
        default:
            break;
    }
    *val = (old & keep) | (*val & ~keep);
    return 1;
}

static int mach64_lt_vga_shadowed(const mach64_t *mach64, uint8_t index);
static double mach64_vga_clock(const mach64_t *mach64);

/* ATIX bits 7:6 carry the index offset, which must match the one GDC 51h
   set (VGA Register Guide 5-4); anything else addresses no register. */
static int
mach64_ati_index_ok(const mach64_t *mach64)
{
    return ((mach64->index >> 6) & 3) == ((mach64->ati_io[1] >> 6) & 3);
}

void
mach64_out(uint16_t addr, uint8_t val, void *priv)
{
    mach64_t *mach64 = priv;
    svga_t   *svga   = &mach64->svga;
    uint8_t   old;

    if (((addr & 0xFFF0) == 0x3D0 || (addr & 0xFFF0) == 0x3B0) && !(svga->miscout & 1))
        addr ^= 0x60;

    if (mach64->type == MACH64_GX) {
        const uint8_t ati38 = mach64->regs[0x38];

        /* ATI38 bit 2 write-protects the VGA registers but CRT0A-CRT0D, bit
           3 the register at 3C2h (VGA Register Guide 5-22). The attribute
           controller's flip-flop still turns. */
        if ((ati38 & 0x04) && ((((addr == 0x3c0) || (addr == 0x3c1)) && svga->attrff) || (addr == 0x3c2) ||
                               (addr == 0x3c5) || (addr == 0x3cf) ||
                               ((addr == 0x3d5) && ((svga->crtcreg < 0x0a) || (svga->crtcreg > 0x0d))))) {
            if ((addr == 0x3c0) || (addr == 0x3c1))
                svga->attrff = 0;
            return;
        }
        if ((ati38 & 0x08) && (addr == 0x3c2))
            return;
    }

    /* The Rage IIC keeps bit 4 of attribute register 10h as well. */
    if (mach64->rage2c && ((addr != 0x3c0) || (svga->attraddr != 0x10)))
        val &= svga_vga_bits(svga, addr);

    switch (addr) {
        case 0x1ce:
            mach64->index = val;
            break;
        case 0x1cf:
            if (!mach64_ati_index_ok(mach64))
                break;
            if (((mach64->index & 0x3f) == 0x28) || ((mach64->index & 0x3f) == 0x29))
                break; /* the vertical line counter, read only (5-12, 5-13) */
            mach64->regs[mach64->index & 0x3f] = val;
            switch (mach64->index & 0x3f) {
                case 0x32: /* ATI32: CPU paging */
                case 0x3d: /* ATI3D bit 2: 128K pages */
                case 0x3e: /* ATI3E bit 3: separate read and write pages */
                    mach64_update_vga_banks(mach64);
                    if ((mach64->index & 0x3f) == 0x3d)
                        mach64_updatemapping(mach64);
                    if ((mach64->index & 0x3f) == 0x3e)
                        svga_recalctimings(svga); /* ATI3E bit 1: interlace */
                    break;
                case 0x23: /* ATI23 bit 4: start address bit 17 */
                case 0x30: /* ATI30 bit 6: start address bit 16; bit 5: 256 colours */
                case 0x31: /* ATI31: scan function, vertical timings halved */
                case 0x33: /* ATI33 bit 7: double scan */
                case 0x38: /* ATI38 bit 6: video clock halved */
                    svga_recalctimings(svga);
                    break;
                case 0x36: /* ATI36 bit 0: display counter past 64K; bit 5: vertical interrupt */
                    svga_recalctimings(svga);
                    mach64_update_irqs(mach64);
                    break;
                case 0x39: /* ATI39 bit 1: clock select bit 2; bits 3:2: ROM size */
                    svga_recalctimings(svga);
                    mach64_update_rom(mach64);
                    break;
                case 0x05: /* ATI05 bit 7: the cursor blinks at half rate */
                case 0x35: /* ATI35 bit 5: the cursor does not blink */
                    svga->cursor_blink_half = !!(mach64->regs[0x05] & 0x80);
                    svga->cursor_noblink    = !!(mach64->regs[0x35] & 0x20);
                    break;
                /* ATI24 and ATI25 (ROM pages 0-3) are kept: the ROMs here are
                   the 32K the window shows, there is nothing to page in. */
                default:
                    break;
            }
            break;
        case 0x3c0:
        case 0x3c1:
            if ((addr == 0x3c1) && (svga->vga_rules & VGA_RULE_PALETTE_LOCK))
                return;
            /* ATI's Windows 95 driver blanks through CRTC_DISPLAY_DIS before
               a mode switch, then enables the display through ATTRX bit 5.
               Clearing the palette address source does not set the bit: the
               Windows XP Rage II driver saves and restores the attribute
               registers around its BIOS calls, leaving bit 5 clear, then
               writes CRTC_GEN_CNTL back as it reads it, so the accelerator
               mode it sets would stay blanked. */
            if (!svga->attrff && (val & 0x20)) {
                uint32_t old_cntl = mach64->crtc_gen_cntl;

                mach64->crtc_gen_cntl = old_cntl & ~0x40u;
                if (mach64->crtc_gen_cntl != old_cntl) {
                    svga_recalctimings(svga);
                    svga->fullchange = svga->monitor->mon_changeframecount;
                }
            }
            /* ATI38 bits 0 and 1 write-protect the palette registers ATTR00-0F
               and the overscan register ATTR11 (5-22). */
            if ((mach64->type == MACH64_GX) && svga->attrff &&
                (((svga->attraddr < 0x10) && (mach64->regs[0x38] & 0x01)) ||
                 ((svga->attraddr == 0x11) && (mach64->regs[0x38] & 0x02)))) {
                svga->attrff = 0;
                return;
            }
            break;
        case 0x3C6 ... 0x3C9:
            if (!mach64_vga_dac_decoded(mach64))
                return;
            if (mach64->type == MACH64_GX) {
                if (mach64->regs[0x2b] & 0x10)
                    return; /* ATI2B bit 4 locks the DAC's write select (5-14) */
                /* Through the VGA ports the 68860's RS3:2 come from ATI20 bits
                   6:5 (5-7): the ISA BIOS sets them 40h and 60h around its DAC
                   set-up (C000:5B00). DAC_REGS uses DAC_EXT_SEL instead. */
                ati68860_ramdac_out((addr & 3) | (((mach64->regs[0x20] >> 5) & 3) << 2), val, 0, svga->ramdac, svga);
            } else
                svga_out(addr, val, svga);
            return;
        case 0x3cf:
            /* GDC 50h and 51h are the ATI extended registers' I/O address
               A7:A0, and offset 01:00 over A11:A8 (VGA Register Guide
               5-1), write only; a GX takes them whole, they are not GR0
               and GR1. They are kept, not decoded: every BIOS writes the
               default (1CEh, offset 2), and whether a GX latches them
               depends on its revision (GX-2 has the address fixed). */
            if ((mach64->type == MACH64_GX) && ((svga->gdcaddr == 0x50) || (svga->gdcaddr == 0x51))) {
                mach64->ati_io[svga->gdcaddr & 1] = val;
                return;
            }
            if (svga->gdcaddr == 6) {
                uint8_t old_val = svga->gdcreg[6];
                svga->gdcreg[6] = val;
                if ((svga->gdcreg[6] & 0xc) != (old_val & 0xc))
                    mach64_updatemapping(mach64);
                /* Graphics/alphanumeric (bit 0) picks the renderer, as in
                   svga_out(). */
                if ((svga->gdcreg[6] ^ old_val) & 1)
                    svga_recalctimings(svga);
                return;
            }
            break;
        case 0x3D4:
            svga->crtcreg = val & 0x3f;
            return;
        case 0x3D5:
            if (svga->crtcreg > 0x20)
                return;
            if (mach64_lt_vga_shadowed(mach64, svga->crtcreg)) {
                mach64->lt_vga_shadow[svga->crtcreg] = val;
                return;
            }
            old = svga->crtc[svga->crtcreg];
            if (mach64->type == MACH64_GX) {
                if (!mach64_crtc_write_filter(mach64, svga->crtcreg, old, &val))
                    return;
            } else {
                if ((svga->crtcreg < 7) && (svga->crtc[0x11] & 0x80))
                    return;
                if ((svga->crtcreg == 7) && (svga->crtc[0x11] & 0x80))
                    val = (old & ~0x10) | (val & 0x10);
            }
            svga->crtc[svga->crtcreg] = val;
            /* On the Rage LT Pro and Rage XL the VGA's vertical display
               end (CR12) is the accelerator's too, CRTC_V_DISP 7:0
               (CRTC_V_TOTAL_DISP 23:16; XL/XC RRG 4-43, USE_SHADOWED_VEND:
               "3?5 index 12 or CRTC_V_TOTAL_DISP bits 26:16"): their BIOSes'
               mode set writes CR12 and reads it back there to tell a
               working VGA, and only then turns the accelerator display
               (CRTC_EXT_DISP_EN) off. On a mismatch the XL BIOS sets
               SCRATCH_REG1 bit 18 and leaves it on at the next mode set
               (113-72301-101 at 16A6h, tested at 15E8h) -- without it,
               mode 3 after a Windows driver's mode stayed in the driver's
               mode (a full-screen DOS box stayed blank). */
            if (MACH64_LT_REGS(mach64) && (svga->crtcreg == 0x12))
                mach64->crtc_v_total_disp = (mach64->crtc_v_total_disp & ~0x00ff0000) | ((uint32_t) val << 16);
            if (svga->crtcreg == 0x11)
                svga_vert_int_crtc_write(svga);

            if (old != val) {
                if (svga->crtcreg < 0xe || svga->crtcreg > 0x10) {
                    if ((svga->crtcreg == 0xc) || (svga->crtcreg == 0xd)) {
                        svga->fullchange = 3;
                        svga->memaddr_latch   = ((svga->crtc[0xc] << 8) | svga->crtc[0xd]) + ((svga->crtc[8] & 0x60) >> 5);
                    } else {
                        svga->fullchange = svga->monitor->mon_changeframecount;
                        svga_recalctimings(svga);
                    }
                }
            }
            break;

        default:
            break;
    }
    svga_out(addr, val, svga);
}

uint8_t
mach64_in(uint16_t addr, void *priv)
{
    mach64_t *mach64 = priv;
    svga_t   *svga   = &mach64->svga;

    if (((addr & 0xFFF0) == 0x3D0 || (addr & 0xFFF0) == 0x3B0) && !(svga->miscout & 1))
        addr ^= 0x60;

    switch (addr) {
        case 0x1ce:
            return mach64->index;
        case 0x1cf:
            if (!mach64_ati_index_ok(mach64))
                return 0xff;
            /* ATI28 and ATI29: the vertical line counter, bits 9:8 and
               7:0, read only (VGA Register Guide 5-12, 5-13). */
            if ((mach64->index & 0x3f) == 0x28)
                return (svga->vc >> 8) & 3;
            if ((mach64->index & 0x3f) == 0x29)
                return svga->vc & 0xff;
            return mach64->regs[mach64->index & 0x3f];
        case 0x3C6 ... 0x3C9:
            if (!mach64_vga_dac_decoded(mach64))
                return 0xff;
            if (mach64->type == MACH64_GX)
                return ati68860_ramdac_in((addr & 3) | (((mach64->regs[0x20] >> 5) & 3) << 2), 0, svga->ramdac, svga);
            return svga_in(addr, svga);
        case 0x3cc:
            /* ATI26 bit 7 forces GENMO bits 7:1 to read as 0 (5-11). */
            if ((mach64->type == MACH64_GX) && (mach64->regs[0x26] & 0x80))
                return svga->miscout & 0x01;
            break;
        case 0x3cf:
            if ((mach64->type == MACH64_GX) && ((svga->gdcaddr == 0x50) || (svga->gdcaddr == 0x51)))
                return 0xff; /* write only */
            break;
        case 0x3D4:
            return mach64->rage2c ? (svga->crtcreg & 0x1f) : svga->crtcreg;
        case 0x3D5:
            /* CRTC 22h is the latch of the plane GDC 4 selects; 24h and 26h read 0 (Rage IIC). */
            if (mach64->rage2c && (svga->crtcreg == 0x22))
                return svga->latch.b[svga->gdcreg[4] & 3];
            if (mach64->rage2c && ((svga->crtcreg == 0x24) || (svga->crtcreg == 0x26)))
                return 0x00;
            if (svga->crtcreg > 0x20)
                return 0xff;
            if (mach64_lt_vga_shadowed(mach64, svga->crtcreg))
                return mach64->lt_vga_shadow[svga->crtcreg];
            return svga->crtc[svga->crtcreg];

        default:
            break;
    }
    return svga_in(addr, svga);
}

/* CRTC_PIX_WIDTH 4 bpp (CRTC_GEN_CNTL bits 10:8): two pixels in each byte,
   the high nibble first, or the low one first when CRTC_BYTE_PIX_ORDER
   (bit 11) is set (RRG 3-20). The accelerator CRTC reads memory linearly;
   the VGA planar shifter takes no part. */
static void
mach64_render_4bpp(svga_t *svga)
{
    const mach64_t *mach64   = (mach64_t *) svga->priv;
    const int       lo_first = !!(mach64->crtc_gen_cntl & (1 << 11));
    uint32_t       *p;

    if (((svga->displine + svga->y_add) < 0) ||
        (svga->monitor->target_buffer == NULL) ||
        (svga->monitor->target_buffer->line[svga->displine + svga->y_add] == NULL))
        return;

    if (!svga->changedvram[svga->memaddr >> 12] && !svga->changedvram[(svga->memaddr >> 12) + 1] && !svga->fullchange)
        return;

    p = &svga->monitor->target_buffer->line[svga->displine + svga->y_add][svga->x_add];

    if (svga->firstline_draw == 2000)
        svga->firstline_draw = svga->displine;
    svga->lastline_draw = svga->displine;

    for (int x = 0; x < svga->hdisp; x += 2) {
        uint8_t dat = svga->vram[svga->memaddr & svga->vram_display_mask];

        p[x]     = svga->map8[(lo_first ? (dat & 0x0f) : (dat >> 4)) & svga->dac_mask];
        p[x + 1] = svga->map8[(lo_first ? (dat >> 4) : (dat & 0x0f)) & svga->dac_mask];
        svga->memaddr++;
    }
    svga->memaddr &= svga->vram_display_mask;
}

/* The accelerator CRTC's border (RRG 3-72 to 3-74): OVR_WID_LEFT (3:0)
   and OVR_WID_RIGHT (19:16) characters, OVR_WID_TOP (7:0) and
   OVR_WID_BOTTOM (23:16) lines, in OVR_CLR. Outside it the display is
   blank. On the GX the colour goes out through the external DAC: the
   palette entry OVR_CLR_8 (7:0) at 4 and 8 bpp, OVR_CLR_B/G/R (15:8,
   23:16, 31:24) above that. From the CT the DAC is internal and the
   monitor always gets the true colour OVR_CLR_B/G/R; OVR_CLR_8 only goes
   to the feature connector with 4/8 bpp data (VT/RAGE RRG 4-31, Rage LT
   Pro RRG 4-50, which also drops the index field, as does the Rage XL's,
   RRG 4-59). */
static void
mach64_update_overscan(mach64_t *mach64)
{
    svga_t *svga = &mach64->svga;

    if (((mach64->crtc_gen_cntl >> 24) & 3) != 3) {
        svga->border_override = 0;
        svga->overscan_color  = svga->pallook[svga->attrregs[0x11]];
        return;
    }

    if ((mach64->type == MACH64_GX) && (svga->bpp <= 8))
        svga->overscan_color = svga->pallook[mach64->ovr_clr & 0xff];
    else
        svga->overscan_color = makecol32((mach64->ovr_clr >> 24) & 0xff, (mach64->ovr_clr >> 16) & 0xff, (mach64->ovr_clr >> 8) & 0xff);
}

void
mach64_recalctimings(svga_t *svga)
{
    mach64_t *mach64 = (mach64_t *) svga->priv;

    svga->adv_flags &= ~(FLAG_NO_SHIFT3 | FLAG_NO_SCRBLANK);

    if (((mach64->crtc_gen_cntl >> 24) & 3) == 3) {
        /* The VGA controller's Screen Off has no effect on this mode, which
           has CRTC_DISPLAY_DIS instead. ATI's Windows 3.1 driver leaves it
           set. */
        svga->adv_flags |= FLAG_NO_SCRBLANK;

        /* CRTC_INTERLACE_EN (CRTC_GEN_CNTL bit 1): the vertical registers
           count the lines of the whole frame, and each field scans half of
           them -- ATI's 800x600 89 Hz interlaced mode programs V_DISP 257h
           and V_TOTAL 2BCh (Programmer's Guide C-3). */
        const int ilace = !!(mach64->crtc_gen_cntl & 2);

        /* CRTC_PIX_BY_2_EN (bit 5): the CRTC advances two pixels on each
           pixel clock, so a character of 8 pixels takes 4 clocks. */
        svga->char_width = (mach64->crtc_gen_cntl & 0x20) ? 4 : 8;
        svga->interlace  = ilace;
        svga->vtotal     = ((mach64->crtc_v_total_disp & 2047) + 1) >> ilace;
        svga->dispend    = (((mach64->crtc_v_total_disp >> 16) & 2047) + 1) >> ilace;
        /* CRTC_H_TOTAL is 8 bits on the GX, CX and CT (RRG 3-20) and 9 from
           the VT, where CRTC_H_SYNC_STRT gains CRTC_H_SYNC_STRT_HI in bit 12;
           CRTC_H_DISP stays 8 (VT/RAGE RRG 4-20, 4-21). */
        svga->htotal     = (mach64->crtc_h_total_disp & ((mach64->type >= MACH64_VT) ? 0x1ff : 0xff)) + 1;
        svga->hdisp_time = svga->hdisp = ((mach64->crtc_h_total_disp >> 16) & 255) + 1;
        /* CRTC_H_SYNC_STRT (7:0) is in characters; CRTC_H_SYNC_DLY (10:8)
           delays the sync by pixels within that character (RRG 3-22), finer
           than the character counter this blanking runs on. */
        svga->hblankstart              = (mach64->crtc_h_sync_strt_wid & 255) |
                                         ((mach64->type >= MACH64_VT) ? ((mach64->crtc_h_sync_strt_wid >> 4) & 0x100) : 0);
        svga->hblank_end_val           = (svga->hblankstart +
                                         ((mach64->crtc_h_sync_strt_wid >> 16) & 31) - 1) & 63;
        svga->vsyncstart               = ((mach64->crtc_v_sync_strt_wid & 2047) + 1) >> ilace;
        svga->rowoffset                = (mach64->crtc_off_pitch >> 22);
        {
            double freq = ics2595_getclock(svga->clock_gen);

            /* CLOCK_DIV (bits 5:4): divide by 1, 2 or 4 (RRG 3-4). A clock
               entry nothing has programmed is 0 Hz: keep the last timing. */
            if ((mach64->type == MACH64_GX) && (((mach64->clock_cntl >> 4) & 3) < 3))
                freq /= (double) (1 << ((mach64->clock_cntl >> 4) & 3));
            if (freq > 0.0)
                svga->clock = (cpuclock * (double) (1ULL << 32)) / freq;
        }
        /* CRTC_OFFSET is 19:0, in qwords (RRG 3-23). */
        svga->memaddr_latch            = (mach64->crtc_off_pitch & 0xfffff) * 2;
        svga->linedbl = svga->rowcount = 0;
        svga->split                    = 0xffffff;
        svga->vblankstart              = svga->dispend;
        svga->rowcount                 = mach64->crtc_gen_cntl & 1;
        svga->lut_map                  = (mach64->type >= MACH64_VT);
        svga->rowoffset <<= 1;

        if (mach64->type == MACH64_GX)
            ati68860_ramdac_set_render(svga->ramdac, svga);

        svga->packed_4bpp = !!(((mach64->crtc_gen_cntl >> 8) & 7) == BPP_4);

        switch ((mach64->crtc_gen_cntl >> 8) & 7) {
            case BPP_4:
                /* CRTC_PITCH counts 8 pixels, 4 bytes here: an odd pitch is
                   a line of a whole number of dwords but not of qwords, so
                   the start and the pitch are counted in bytes. (The core's
                   interlaced odd field then starts two lines down, not one:
                   interlace at 4 bpp is not modelled.) */
                svga->render = mach64_render_4bpp;
                svga->hdisp <<= 3;
                svga->bpp = 4;
                svga->adv_flags |= FLAG_NO_SHIFT3;
                svga->rowoffset     = (mach64->crtc_off_pitch >> 22) << 2;
                svga->memaddr_latch = (mach64->crtc_off_pitch & 0xfffff) * 8;
                break;
            case BPP_8:
                if (mach64->type != MACH64_GX)
                    svga->render = svga_render_8bpp_clone_highres;
                svga->hdisp <<= 3;
                svga->rowoffset >>= 1;
                svga->bpp = 8;
                break;
            case BPP_15:
                if (mach64->type != MACH64_GX)
                    svga->render = svga_render_15bpp_highres;
                svga->hdisp <<= 3;
                svga->bpp = 15;
                break;
            case BPP_16:
                if (mach64->type != MACH64_GX)
                    svga->render = svga_render_16bpp_highres;
                svga->hdisp <<= 3;
                svga->bpp = 16;
                break;
            case BPP_24:
                if (mach64->type != MACH64_GX)
                    svga->render = svga_render_24bpp_highres;
                svga->hdisp <<= 3;
                svga->rowoffset = (svga->rowoffset * 3) >> 1;
                svga->bpp = 24;
                break;
            case BPP_32:
                if (mach64->type != MACH64_GX)
                    svga->render = svga_render_32bpp_highres;
                svga->hdisp <<= 3;
                svga->rowoffset <<= 1;
                svga->bpp = 32;
                break;

            default:
                break;
        }

        svga->vram_display_mask = mach64->vram_mask;

        /* OVR_WID_LEFT/RIGHT are 4 bits (characters) and OVR_WID_TOP/BOTTOM
           8 bits (lines) up to the Rage Pro (RRG 3-74); the Rage LT Pro and
           the Rage XL widen them to 6 and 9 bits for LCD centring (Rage LT
           Pro RRG 4-50, Rage XL RRG 4-60). */
        {
            const uint32_t wid_h = MACH64_LT_REGS(mach64) ? 0x3f : 0x0f;
            const uint32_t wid_v = MACH64_LT_REGS(mach64) ? 0x1ff : 0xff;

            svga->border_override         = 1;
            svga->border_left             = (mach64->ovr_wid_left_right & wid_h) * 8;
            svga->border_top              = mach64->ovr_wid_top_bottom & wid_v;
            svga->monitor->mon_overscan_x = svga->border_left + ((mach64->ovr_wid_left_right >> 16) & wid_h) * 8;
            svga->monitor->mon_overscan_y = svga->border_top + ((mach64->ovr_wid_top_bottom >> 16) & wid_v);
        }
    } else {
        /* The VGA display address counter covers 256K of memory, 64K a plane,
           unless ATI36 bit 0 on the GX (VGA Register Guide 5-21) or, from the
           CT, VGA_XCRT_CNT_EN (CRTC_GEN_CNTL bit 30, RRG 3-18, VT/RAGE RRG
           4-28) extends it: the VESA 16-colour modes past 800x600 need it. */
        svga->vram_display_mask = (((mach64->type == MACH64_GX) && (mach64->regs[0x36] & 0x01)) ||
                                   ((mach64->type != MACH64_GX) && (mach64->crtc_gen_cntl & (1u << 30)))) ?
                                      mach64->vram_mask : 0x3ffff;
        svga->lut_map           = 0;
        svga->bpp               = 8;

        /* ATI extended modes: start address bits 16 (ATI30 bit 6) and 17
           (ATI23 bit 4), the 256-colour mode (ATI30 bit 5) and interlace
           (ATI3E bit 1) (VGA Register Guide 5-8, 5-15, 5-27). The CT and
           later have none of these registers (VT/RAGE RRG 9-14). */
        if (mach64->type != MACH64_GX)
            svga->interlace = 0;
        else if (mach64->regs[0x30] & 0x40)
            svga->memaddr_latch |= 0x10000;
        if (mach64->regs[0x23] & 0x10)
            svga->memaddr_latch |= 0x20000;
        if ((mach64->regs[0x30] & 0x20) && ((svga->gdcreg[6] & 1) || (svga->attrregs[0x10] & 1)) &&
            (svga->render != svga_render_blank) && !(svga->gdcreg[5] & 0x40)) {
            svga->map8   = svga->pallook;
            svga->render = svga->lowres ? svga_render_8bpp_lowres : svga_render_8bpp_highres;
        }
        if (mach64->type == MACH64_GX)
            svga->interlace = !!(mach64->regs[0x3e] & 0x02);
        if (svga->interlace)
            svga->dispend >>= 1;

        if (mach64->type != MACH64_GX) {
            const double freq = mach64_vga_clock(mach64);

            if (freq > 0.0)
                svga->clock = (cpuclock * (double) (1ULL << 32)) / freq;
        } else {
            /* The dot clock is one of the clock chip's 16 entries: GENMO bits
               3:2 are select bits 1:0, ATI39 bit 1 select bit 2 and ATI3E bit 4
               select bit 3 (VGA Register Guide 4-2, 5-23, 5-27); ATI38 bit 6
               halves it (5-22). The BIOS kit's PCLK table 2 (D-3) has the VGA
               clocks at entries 0 and 1. */
            const int idx  = ((svga->miscout >> 2) & 3) | ((mach64->regs[0x39] & 0x02) ? 4 : 0) |
                             ((mach64->regs[0x3e] & 0x10) ? 8 : 0);
            double    freq = ics2595_getclock_entry(svga->clock_gen, idx);

            if (mach64->regs[0x38] & 0x40)
                freq /= 2.0;
            if (freq > 0.0)
                svga->clock = (cpuclock * (double) (1ULL << 32)) / freq;

            /* ATI31 bits 5:3 = 001 or 101 double-scan in place of CRT09 bit 7,
               as does ATI33 bit 7 (5-16, 5-18). 010 and 110, three of four
               scanning, are not modelled. ATI31 bit 6 halves the vertical
               timings. */
            if ((((mach64->regs[0x31] >> 3) & 0x03) == 0x01) || (mach64->regs[0x33] & 0x80))
                svga->linedbl = 1;
            if (mach64->regs[0x31] & 0x40) {
                svga->vtotal >>= 1;
                svga->dispend >>= 1;
                svga->vsyncstart >>= 1;
                svga->vblankstart >>= 1;
            }
        }
    }

    mach64_update_overscan(mach64);

    /* CRTC_DISPLAY_DIS (CRTC_GEN_CNTL bit 6) holds the blanking signal
       active, whichever CRTC mode is running (RRG 3-20). */
    if (mach64->crtc_gen_cntl & 0x40)
        svga->render = svga_render_blank;
}

/* A GX card's EEPROM as ATI's INSTALL utility (mach64 driver CD, release
   435) leaves it when it first sets the card up, taken word for word from
   the nvr files it wrote for the VLB and the PCI card, which are the same:
   the ATI88800CX EEPROM data structure (BIOS Kit BIO-888GX0-02, appendix
   B) with a write count of 0, checksum 0BEh in word 1 (the bytes of all
   the words sum to 0), table revision 2 in word 3, word 9 = 0040h, and no
   aperture location, monitor, refresh rates or CRT tables chosen. Written
   when the card has no file, instead of an erased part, which INSTALL and
   M64DIAG report as invalid and which reads aperture location 4095 MB. */
static const uint16_t mach64_gx_eeprom_default[256] = {
    [1] = 0x00be,
    [3] = 0x0002,
    [9] = 0x0040,
};

/* Each mem_mapping call below rebuilds the memory map and flushes the
   processor's caches, even when the window is already where it is asked
   to be; register writes reach here often (on ISA, once per byte), so a
   window already in place is left alone. */
static void
mach64_mapping_set(mem_mapping_t *map, uint32_t base, uint32_t size)
{
    if (!map->enable || (map->base != base) || (map->size != size))
        mem_mapping_set_addr(map, base, size);
}

static void
mach64_mapping_off(mem_mapping_t *map)
{
    if (map->enable)
        mem_mapping_disable(map);
}

/* The registers at the top of an aperture: block 0 is the top 1K on every
   chip, and the VT family has block 1 in the 1K below it while
   BUS_EXT_REG_EN (BUS_CNTL bit 27) is set; cleared, that 1K is memory
   (VT RRG 2-1, 2-2, 4-9). The CT has block 0 only (2-1). */
static uint32_t
mach64_reg_window(const mach64_t *mach64)
{
    return ((mach64->type >= MACH64_VT) && (mach64->bus_cntl & (1u << 27))) ? 0x800 : 0x400;
}

/* Places a piece of the linear aperture, `off` bytes into it.
   CFG_MEM_AP_LOC gives the aperture's location in 4 MB steps, and "with
   8M apertures, bit 4 is ignored" (Register Reference Guide, CONFIG_CNTL):
   an 8 MB aperture sits on 8 MB, whatever that bit says. The card decodes
   32 address lines, so a piece at or past 4 GB -- the second of the 2 x 8 MB
   pair at the top -- is on no address and is not mapped. Taking the field
   as it stood put an 8 MB aperture at FFC00000h through 1003FC000h: the
   memory tables were indexed past 4 GB, and the register window at its
   end, added in 32 bits, wrapped round to 003FC000h over guest RAM. */
static void
mach64_map_aperture(mach64_t *mach64, mem_mapping_t *map, int ap_8m, uint32_t off, uint32_t size)
{
    uint32_t base  = mach64->linear_base & (ap_8m ? ~((8u << 20) - 1) : ~((4u << 20) - 1));
    uint64_t start = (uint64_t) base + off;

    if ((start + size) > 0x100000000ULL) {
        mach64_mapping_off(map);
        return;
    }
    mach64_mapping_set(map, (uint32_t) start, size);
}

/* The address bits of the PCI ROM BAR's second byte: bit 15, as a 32K ROM
   needs (PCI 2.1, 6.2.5.2), but none on the 3D Rage II+. It decodes bits
   31:16, bits 15:8 being "Reserved. Always 00h" (VT/RAGE RRG 7-3), so its 36K
   ROM gets a 64K window and stays below 4 GB wherever the BAR is put. */
static uint8_t
mach64_rom_bar_byte1(const mach64_t *mach64)
{
    return mach64->pci_regs[0x31] & ((mach64->type == MACH64_GTB) ? 0x00 : 0x80);
}

/* The video BIOS ROM: at the PCI ROM BAR while it is enabled on PCI, at
   C0000 otherwise, and on no address at all while BUS_ROM_DIS (BUS_CNTL
   bit 12, "ROM disabled", RRG 3-2) is set -- how a second card's BIOS gets
   out of the first one's way. BUS_ROM_PAGE (11:8) selects a page of a ROM
   larger than the window; the ROMs here fit their window, so it is stored
   and nothing more. */
static void
mach64_update_rom(mach64_t *mach64)
{
    if (mach64->on_board)
        return;
    if (mach64->bus_cntl & (1u << 12)) {
        mach64_mapping_off(&mach64->bios_rom.mapping);
        return;
    }
    if (mach64->pci) {
        if (mach64->pci_regs[PCI_REG_ROM_BAR_BYTE0] & 0x01) {
            uint32_t biosaddr = (mach64_rom_bar_byte1(mach64) << 8) | (mach64->pci_regs[0x32] << 16) | (mach64->pci_regs[0x33] << 24);

            mach64_log("Mach64 bios_rom enabled at %08x\n", biosaddr);
            mach64_mapping_set(&mach64->bios_rom.mapping, biosaddr, mach64->bios_rom.sz);
        } else {
            mach64_log("Mach64 bios_rom disabled\n");
            mach64_mapping_off(&mach64->bios_rom.mapping);
        }
    } else {
        /* ATI39 bits 3:2 shorten the decode from 32K to 28K or 24K at C0000
           (VGA Register Guide 5-23). */
        static const uint32_t sizes[4] = { 0x8000, 0x7000, 0x6000, 0x6000 };

        mach64_mapping_set(&mach64->bios_rom.mapping, 0xc0000,
                           (mach64->type == MACH64_GX) ? sizes[(mach64->regs[0x39] >> 2) & 3] : 0x8000);
    }
}

/* CFG_MEM_AP_LOC (CONFIG_CNTL 13:4) reads back where the aperture is, in
   4M units on every chip: the VT's is on a 16M boundary, so "for VT, bits
   5:0 = 00" (VT/RAGE RRG 4-16), and its BIOS reads the field as bits 13:4
   times 4M (113-34004-104, C000:4D49), as ATI's M64DIAG does. The I/O and
   MMIO reads agree. On
   the CT and later CFG_MEM_AP_SIZE (1:0) is fixed at 2, "2 x 8M
   apertures", the other values being reserved (RRG 3-9, CT column); "in
   PCI systems the aperture size is always set to 2x8 MB ... read-only"
   (VT/RAGE RRG 4-16). */
static void
mach64_sync_ap_loc(mach64_t *mach64)
{
    mach64->config_cntl = (mach64->config_cntl & ~0x3ff0) | (((mach64->linear_base >> 22) << 4) & 0x3ff0);
    if (mach64->type != MACH64_GX)
        mach64->config_cntl = (mach64->config_cntl & ~3) | 2;
}

/* A byte write to the VGA window. Reaching memory linearly (fb_only)
   with the raster operations off (fast), a byte goes straight to video memory
   as a word or dword already does: the sequencer's map mask does not apply.
   The Rage XL's BIOS leaves it at 3 in its accelerator modes, and Windows
   2000's ATI miniport (atimpab.sys) tests a few bytes of VGA memory one at a
   time there before each mode set through the BIOS, failing them otherwise
   (and the mode set with them, for ever). */
static void
mach64_vga_write(uint32_t addr, uint8_t val, void *priv)
{
    svga_t *svga = (svga_t *) priv;

    if (!svga->fb_only || !svga->fast) {
        svga_write(addr, val, priv);
        return;
    }
    cycles -= video_timing_get(&svga->timing)->write_b;
    addr = svga_decode_addr(svga, addr, 1);
    if (addr == 0xffffffff)
        return;
    addr &= svga->decode_mask;
    if (svga->translate_address)
        addr = svga->translate_address(addr, priv);
    if (addr >= svga->vram_max)
        return;
    addr &= svga->vram_mask;
    svga->changedvram[addr >> 12] = svga->monitor->mon_changeframecount;
    svga->vram[addr]              = val;
}

void
mach64_updatemapping(mach64_t *mach64)
{
    svga_t *svga = &mach64->svga;
    xga_t *xga   = (xga_t *) svga->xga;

    if (mach64->pci && !(mach64->pci_regs[PCI_REG_COMMAND] & PCI_COMMAND_MEM)) {
        mach64_log("Update mapping - PCI disabled\n");
        mach64_mapping_off(&svga->mapping);
        mach64_mapping_off(&mach64->linear_mapping);
        mach64_mapping_off(&mach64->linear_mapping_big_endian);
        mach64_mapping_off(&mach64->mmio_mapping);
        mach64_mapping_off(&mach64->mmio_linear_mapping);
        mach64_mapping_off(&mach64->aux_mapping);
        return;
    }

    /* The 128K and 64K windows at A0000 share one mapping over A0000-BFFFF:
       svga_decode_addr and mach64_decode_addr turn away whatever GDC 6 does
       not open, on every access. M64DIAG flips GDC 6 between the two around
       each access to the registers at B000:FC00, and a remap per flip ran
       the machine at a few percent. */
    switch (svga->gdcreg[6] & 0xc) {
        case 0x0: /*128k at A0000*/
            mach64_mapping_set(&svga->mapping, 0xa0000, 0x20000);
            /* ATI3D bit 2 pages all 128K at once (VGA Register Guide 5-26). */
            svga->banked_mask = ((mach64->type == MACH64_GX) && (mach64->regs[0x3d] & 0x04)) ? 0x1ffff : 0xffff;
            break;
        case 0x4: /*64k at A0000*/
            mach64_mapping_set(&svga->mapping, 0xa0000, 0x20000);
            svga->banked_mask = 0xffff;
            if (xga_active && (svga->xga != NULL))
                xga->on = 0;
            break;
        case 0x8: /*32k at B0000*/
            mach64_mapping_set(&svga->mapping, 0xb0000, 0x08000);
            svga->banked_mask = 0x7fff;
            break;
        case 0xC: /*32k at B8000*/
            mach64_mapping_set(&svga->mapping, 0xb8000, 0x08000);
            svga->banked_mask = 0x7fff;
            break;

        default:
            break;
    }

    /*
       The small apertures, with the registers in the 1K at B000:FC00, are
       enabled by CFG_MEM_VGA_AP_EN (CONFIG_CNTL bit 2), in any display mode:
       the BIOS clears video memory through them on a mode set before the
       CRTC is in accelerator mode (VLB BIOS 113-26900-103, 0BDFh).
     */
    if (mach64->config_cntl & 4) {
        if ((svga->mapping.read_b != mach64_read) || (svga->mapping.priv != mach64)) {
            mem_debug_add(mach64_read, mach64_write, mach64_debug_ptr);
            mem_mapping_set_handler(&svga->mapping, mach64_read, mach64->isa_8bit ? NULL : mach64_readw, mach64->isa_8bit ? NULL : mach64_readl,
                                    mach64_write, mach64->isa_8bit ? NULL : mach64_writew, mach64->isa_8bit ? NULL : mach64_writel);
            mem_mapping_set_p(&svga->mapping, mach64);
        }
        mach64_mapping_set(&mach64->mmio_mapping, 0xc0000 - mach64_reg_window(mach64), mach64_reg_window(mach64));
    } else {
        if ((svga->mapping.write_b != mach64_vga_write) || (svga->mapping.priv != svga)) {
            mem_mapping_set_handler(&svga->mapping, svga_read, mach64->isa_8bit ? NULL : svga_readw, mach64->isa_8bit ? NULL : svga_readl,
                                    mach64_vga_write, mach64->isa_8bit ? NULL : svga_writew, mach64->isa_8bit ? NULL : svga_writel);
            mem_mapping_set_p(&svga->mapping, svga);
        }
        mach64_mapping_off(&mach64->mmio_mapping);
    }

    /* No LA17-LA23 in an 8-bit slot: nothing above 1 MB reaches the card,
       whatever CONFIG_CNTL says. */
    if (mach64->linear_base && !mach64->isa_8bit) {
        if (mach64->type == MACH64_GX) {
            /* CFG_MEM_AP_SIZE: 0 = disabled, 1 = 4M, 2 = 8M, 3 reserved (RRG
               3-9). On PCI the BAR places the aperture and 8M it stays unless
               4M is asked for, as before. */
            int ap = mach64->config_cntl & 3;

            if (mach64->pci)
                ap = (ap == 1) ? 1 : 2;
            if ((ap != 1) && (ap != 2)) {
                mach64_mapping_off(&mach64->linear_mapping);
                mach64_mapping_off(&mach64->mmio_linear_mapping);
            } else {
                uint32_t size = (ap == 2) ? (8 << 20) : (4 << 20);

                /* Video memory is at the offset into the aperture, wherever
                   the aperture sits; the registers are its top 1K, "at
                   +0x3FFC00 for a 4M aperture or 0x7FFC00 for an 8M" (RRG
                   1-3). */
                svga->decode_mask = size - 1;
                mach64_log("Mach64 linear aperture=%08x size %i MB, VGAAP=%x.\n", mach64->linear_base, size >> 20, mach64->config_cntl & 4);
                mach64_map_aperture(mach64, &mach64->linear_mapping, ap == 2, 0, size - 0x400);
                mach64_map_aperture(mach64, &mach64->mmio_linear_mapping, ap == 2, size - 0x400, 0x400);
            }
        } else {
            /*2*8 MB aperture*/
            const uint32_t win = mach64_reg_window(mach64);

            mach64_map_aperture(mach64, &mach64->linear_mapping, 1, 0, (8 << 20) - win);
            mach64_map_aperture(mach64, &mach64->mmio_linear_mapping, 1, (8 << 20) - win, win);
            /* The big-endian aperture, the second 8M, is memory (VT RRG
               figure 2.1), but for the registers again at its top on the VT
               and the 3D Rage II+ (mach64_be_regs). */
            mach64_map_aperture(mach64, &mach64->linear_mapping_big_endian, 1, 8 << 20, 8 << 20);
        }
    } else {
        mach64_mapping_off(&mach64->linear_mapping);
        mach64_mapping_off(&mach64->mmio_linear_mapping);
        mach64_mapping_off(&mach64->linear_mapping_big_endian);
    }

    /* The 3D Rage II+'s third BAR: its registers again, 4K, block 1 at the
       start and block 0 at 400h, as the RAGE LT PRO's auxiliary register
       aperture (RRG-G03300 2-15). FFFFF000h is what a BAR sizing probe
       leaves there, not an address. */
    if (mach64->type == MACH64_GTB) {
        if (mach64->aux_base && (mach64->aux_base != 0xfffff000))
            mach64_mapping_set(&mach64->aux_mapping, mach64->aux_base, 0x1000);
        else
            mach64_mapping_off(&mach64->aux_mapping);
    }
}

/* CRTC_INT_CNTL (RRG 3-21): each interrupt's status bit sits one above its
   enable bit, and writing 1 to a status bit acknowledges it. The GX has the
   vertical blank (enable 1, status 2) and the vertical line (3, 4); the CT
   and later add the snapshot, I2C, capture, overlay and one-shot ones. The
   VT's are the vertical blank and line, video-in even and odd field
   (16, 18), overlay end of frame (20) and VMC exception (22), with 15:7
   reserved (VT RRG 4-26). */
static uint32_t
mach64_crtc_int_en(const mach64_t *mach64)
{
    if (mach64->type == MACH64_GX)
        return 0x0000000a;
    if ((mach64->type == MACH64_VT) || (mach64->type == MACH64_VT2) || (mach64->type == MACH64_GT))
        return 0x0055000a;
    /* The IIC/Pro bus master end of list, BUSMASTER_EOL_INT_EN (24). */
    if (mach64_has_busmaster(mach64))
        return 0x0155028a;
    return 0x0055028a;
}

/* The line of the frame the CRTC is on: in an interlaced mode each field
   scans every other one (CRTC_CRNT_VLINE, RRG 3-25). */
static uint32_t
mach64_crnt_vline(const mach64_t *mach64)
{
    const svga_t *svga = &mach64->svga;

    if (svga->interlace)
        return ((svga->vc << 1) | (svga->oddeven & 1)) & 0x7ff;
    return svga->vc & 0x7ff;
}

static uint32_t
mach64_crtc_int_cntl_read(const mach64_t *mach64)
{
    uint32_t ret = mach64->crtc_int_cntl & ~0x61;

    if (!mach64->svga.dispon)
        ret |= 0x01; /* CRTC_VBLANK */
    if (mach64_crnt_vline(mach64) & 1)
        ret |= 0x20; /* CRTC_VLINE_SYNC: odd scan line */
    if (mach64->svga.interlace && (mach64->svga.oddeven & 1))
        ret |= 0x40; /* CRTC_FRAME: odd frame */
    return ret;
}

static void
mach64_update_irqs(mach64_t *mach64)
{
    uint32_t       crtc_en = mach64->crtc_int_cntl & mach64_crtc_int_en(mach64);
    /* BUS_CNTL: FIFO error 20/21, host data error 22/23 (RRG 3-2). */
    const uint32_t bus_en  = mach64->bus_cntl & 0x00500000;
    int            pending;

    /* ATI36 bit 5 enables the vertical interrupt from the VGA side (VGA
       Register Guide 5-21). */
    if ((mach64->type == MACH64_GX) && (mach64->regs[0x36] & 0x20))
        crtc_en |= 0x02;
    pending = !!((mach64->crtc_int_cntl & (crtc_en << 1)) || (mach64->bus_cntl & (bus_en << 1)));
    /* The VGA's own, at the end of the picture (mach64_vert_int_update). Not modelled under
       the accelerator CRTC, where it was not measured. */
    if (((mach64->crtc_gen_cntl >> 24) & 3) != 3)
        pending |= svga_vert_int_active(&mach64->svga);

    if (mach64->pci) {
        if (mach64->int_disabled)
            return;
        if (pending)
            pci_set_irq(mach64->pci_slot, PCI_INTA, &mach64->irq_state);
        else
            pci_clear_irq(mach64->pci_slot, PCI_INTA, &mach64->irq_state);
        return;
    }

    /* ISA and VLB boards take their interrupt from a jumper: 2, 3, 5 or 10
       on ISA, 2, 3 or 5 on the VLB (mach64 User's Guide, Reference). */
    if (!mach64->isa_irq || (pending == mach64->isa_irq_raised))
        return;
    if (pending)
        picint(1 << mach64->isa_irq);
    else
        picintc(1 << mach64->isa_irq);
    mach64->isa_irq_raised = pending;
}

/* The vertical interrupt CRTC 11h bits 4 and 5 clear and enable, which the
   Rage IIC has on INTA. 3C2h bit 7 shows it also while it is disabled. */
static void
mach64_vert_int_update(svga_t *svga)
{
    mach64_update_irqs((mach64_t *) svga->priv);
}

/* The Rage Pro's bus master reached the end of its list:
   BUSMASTER_EOL_INT, CRTC_INT_CNTL bit 25. */
void
mach64_ragepro_bm_eol(mach64_t *mach64)
{
    mach64->crtc_int_cntl |= 1u << 25;
    mach64_update_irqs(mach64);
}

/* CRTC_VLINE_INT (CRTC_INT_CNTL bit 4) sets when the CRTC reaches the line
   in CRTC_VLINE (RRG 3-25). */
static void
mach64_line_callback(svga_t *svga)
{
    mach64_t *mach64 = (mach64_t *) svga->priv;

    if (mach64_crnt_vline(mach64) != (mach64->crtc_vline & 0x7ff))
        return;
    mach64->crtc_int_cntl |= 0x10;
    mach64_update_irqs(mach64);
}


#define PLL_REF_DIV    0x2
#define PLL_VCLK_CNTL  0x5
#define VCLK_POST_DIV  0x6
#define VCLK0_FB_DIV   0x7
#define PLL_XCLK_CNTL  0xb
#define PLL_TEST_CNTL  0xe
#define PLL_TEST_COUNT 0xf
#define EXT_VPLL_MSB   0x1c
#define EXT_V2PLL_MSB  0x27

/* The four pixel clocks the PLL registers give. On the VT family
   VCLK_SRC_SEL (PLL_VCLK_CNTL 1:0) picks the bus clock (CPUCLK), DCLK,
   XTALIN or the PLL through its post divider, and PLL_PRESET (bit 2) holds
   the PLL in reset (VT RRG B-2). DCLK is the feature connector's clock,
   which nothing drives here. A clock of 0 keeps the last timing. */
static double
mach64_pll_clock(const mach64_t *mach64, int c, int ext_vpll)
{
    /* From the VT-B (the GT-B and the VT3 here), PLL register 0Bh bits 7:4 are
       VCLK0-3_XDIV: each picks the post dividers 3, 6 and 12 over
       1, 2, 4 and 8, index 5 being unused. The VT RRG (B-3) has the
       VT-A's 0Bh, which has no such bits; every driver for the
       later chips programs them the same way (xf86-video-mach64
       aticlock.c, atidsp.c; XFree86 3.3.6 mach64init.c; Haiku). */
    static const uint8_t vtb_post_div[8] = { 1, 2, 4, 8, 3, 0, 6, 12 };
    int                  idx = (mach64->pll_regs[VCLK_POST_DIV] >> (c * 2)) & 3;
    double               m   = (double) mach64->pll_regs[PLL_REF_DIV];
    double               n   = (double) mach64->pll_regs[VCLK0_FB_DIV + c];
    double               r   = mach64->ragelt ? RAGELT_PLL_REF_HZ : 14318184.0;
    double               p;

    if (mach64->type >= MACH64_VT) {
        switch (mach64->pll_regs[PLL_VCLK_CNTL] & 3) {
            case 0:
                return (double) cpu_pci_speed;
            case 1:
                return 0.0;
            case 2:
                return r;
            default:
                if (mach64->pll_regs[PLL_VCLK_CNTL] & 4)
                    return 0.0;
                break;
        }
    }

    if (mach64->type >= MACH64_GTB)
        idx |= ((mach64->pll_regs[PLL_XCLK_CNTL] >> (4 + c)) & 1) << 2;
    p = (double) vtb_post_div[idx];
    /* The Rage XL's extended VPLL (XL/XC RRG 4-83..4-85): with
       EXT_VPLL_EN (EXT_VPLL_CNTL, PLL 19h, bit 2) every clock of the
       accelerator CRTC takes the 10-bit reference and 11-bit feedback
       dividers of 1Ah-1Ch, the feedback not doubled; EXT_VPLL_VGA_EN
       (bit 3) extends it to the VGA CRTC's clocks (ext_vpll says which
       the caller wants). The reference source (bits 1:0) is XTALIN here:
       the other two, PLLMCLK/2 and PLLSCLK/2, are not used by the BIOS. */
    if (ext_vpll && MACH64_LT_REGS(mach64) && (mach64->pll_regs[0x19] & 0x04)) {
        m = (double) (mach64->pll_regs[0x1a] | ((mach64->pll_regs[0x1c] & 0x03) << 8));
        n = (double) (mach64->pll_regs[0x1b] | ((mach64->pll_regs[0x1c] & 0x70) << 4)) / 2.0;
    }
    if ((p == 0.0) || (m == 0.0))
        return 0.0;

    mach64_log("PLLfreq %i = %g  %g m=%02x n=%02x p=%02x\n", c, (2.0 * r * n) / (m * p), p, mach64->pll_regs[PLL_REF_DIV], mach64->pll_regs[VCLK0_FB_DIV + c], mach64->pll_regs[VCLK_POST_DIV]);
    return (2.0 * r * n) / (m * p);
}

/* The clock of the VGA CRTC on the CT and later: GENMO (3C2h) bits 3:2
   select VCLK0-3 of the PLL. The Rage Pro, XL and LT Pro BIOSes program
   VCLK2 for their 132-column text modes (VBE 10Bh, 10Ch) and extended VGA
   modes, and select it there. VCLK0 and 1 are left at the VGA's own 25.175
   and 28.322 MHz. Returns 0 to keep the VGA's clock. */
static double
mach64_vga_clock(const mach64_t *mach64)
{
    const int idx = (mach64->svga.miscout >> 2) & 3;

    if (idx < 2)
        return 0.0;
    return mach64_pll_clock(mach64, idx, !MACH64_LT_REGS(mach64) || (mach64->pll_regs[0x19] & 0x08));
}

static void
mach64_pll_recalc(mach64_t *mach64)
{
    for (uint8_t c = 0; c < 4; c++)
        mach64->pll_freq[c] = mach64_pll_clock(mach64, c, 1);
}

/* PLL_TEST_CNTL is forced to 00h outside the PLL test mode, GEN_TEST_MODE
   (GEN_TEST_CNTL 19:16) = 1011b (VT RRG B-4, 4-14). */
static int
mach64_pll_test_mode(const mach64_t *mach64)
{
    return ((mach64->gen_test_cntl >> 16) & 0xf) == 0xb;
}

static void
pll_write(mach64_t *mach64, uint32_t addr, uint8_t val)
{
    switch (addr & 3) {
        case 0: /*Clock sel*/
            break;
        case 1: /*PLL_WR_EN (bit 9), PLL_ADDR (15:10)*/
            /* The Rage II/II+/II+DVD has 16 PLL registers: indexes 10h-1Fh wrap to 00h-0Fh. */
            mach64->pll_addr = (val >> 2) & ((mach64_rage2_family(mach64) && !mach64->rage2c) ? 0x0f : 0x3f);
            break;
        case 2: /*PLL_DATA: written only with PLL_WR_EN, "read-only" otherwise (RRG-G02700 4-38)*/
            if (!(mach64->clock_cntl & 0x200))
                break;
            mach64_log("pll_write %02x,%02x\n", mach64->pll_addr, val);
            /* PLL_TEST_COUNT is a read-only counter that any write resets
               (VT RRG B-4). What it counts is picked by TST_SRC_SEL, whose
               codes the book does not give, so it stays at 0. */
            if ((mach64->type >= MACH64_VT) && (mach64->pll_addr == PLL_TEST_COUNT))
                val = 0;
            if ((mach64->type >= MACH64_VT) && (mach64->pll_addr == PLL_TEST_CNTL) && !mach64_pll_test_mode(mach64))
                val = 0;
            /* EXT_VPLL_UPDATE and EXT_V2PLL_UPDATE (bit 3) read 1 while the
               atomic divider update is pending (LT Pro RRG, RRG-G03300). The
               extended dividers are not modelled, so the update is done at
               once; ATI's Windows 2000 driver for the Rage Pro waits for it. */
            if (mach64->ragepro && ((mach64->pll_addr == EXT_VPLL_MSB) || (mach64->pll_addr == EXT_V2PLL_MSB)))
                val &= ~0x08;
            mach64->pll_regs[mach64->pll_addr] = val;
            mach64_pll_recalc(mach64);
            break;

        default:
            break;
    }
}

/* The VT's PLL registers at reset (VT RRG B-2, B-3): VCLK_SRC_SEL 00, the
   bus clock, "When RESETb goes active, all clocks switch to using CPUCLK
   as their source" (B-1). */
static void
mach64_vt_pll_reset(mach64_t *mach64)
{
    static const uint8_t defaults[16] = {
        0x00, 0xd4, 0x36, 0x4f, 0x97, 0x04, 0x6a, 0xbe,
        0xd6, 0xee, 0x88, 0x00, 0x41, 0x00, 0x00, 0x00
    };

    memcpy(mach64->pll_regs, defaults, sizeof(defaults));
    mach64_pll_recalc(mach64);
}



/* CRTC_VBLANK_INT (CRTC_INT_CNTL bit 2) sets as the display ends. */
static void
mach64gx_vblank_start(svga_t *svga)
{
    mach64_t *mach64 = (mach64_t *) svga->priv;

    mach64->crtc_int_cntl |= 4;
    mach64_update_irqs(mach64);
    mach64_update_overscan(mach64);
}

#define OVERLAY_EN (1 << 30)
static void
mach64_vblank_start(svga_t *svga)
{
    mach64_t *mach64          = (mach64_t *) svga->priv;
    int       overlay_cmp_mix = (mach64->overlay_key_cntl >> 8) & 0xf;

    mach64->crtc_int_cntl |= 4;
    /* The Rage Pro's second vertical blank flag, CRTC_VBLANK_BIT2_INT (31),
       which ATI's DirectDraw driver for it waits on after a flip instead of
       CRTC_VBLANK_INT. */
    if (mach64->ragepro)
        mach64->crtc_int_cntl |= 0x80000000;
    mach64_update_irqs(mach64);
    mach64_update_overscan(mach64);

    svga->overlay.x = (mach64->overlay_y_x_start >> 16) & 0x7ff;
    svga->overlay.y = mach64->overlay_y_x_start & 0x7ff;

    /* "The start and end coordinates are inclusive" (VT/RAGE RRG 5-7). */
    svga->overlay.cur_xsize = ((mach64->overlay_y_x_end >> 16) & 0x7ff) - svga->overlay.x + 1;
    svga->overlay.cur_ysize = (mach64->overlay_y_x_end & 0x7ff) - svga->overlay.y + 1;

    if (mach64->type >= MACH64_GTB) {
        svga->overlay.addr  = mach64->scaler_buf_offset[0] & mach64->vram_mask & 0xffffffu;
        svga->overlay.pitch = mach64->scaler_buf_pitch & 0xfff;
    } else {
        svga->overlay.addr  = mach64->buf_offset[0] & mach64->vram_mask & 0x3ffff8u;
        svga->overlay.pitch = mach64->buf_pitch[0] & 0xfff;
    }

    /* OVERLAY_CMP_MIX 1 hides the overlay; the GT-B's mixer, bit 8 alone
       (mach64_overlay_draw), has no such function. */
    svga->overlay.ena = (mach64->overlay_scale_cntl & OVERLAY_EN) && ((mach64->type == MACH64_GTB) || (overlay_cmp_mix != 1));

    mach64->overlay_v_acc   = 0;
    mach64->scaler_update   = 1;
    mach64->overlay_uv_addr = svga->overlay.addr;
    mach64->overlay_cur_y   = 0;
    mach64->overlay_base    = svga->overlay.addr;
}

/* The VT's register block 1 (VT/RAGE RRG chapter 5): each register reads
   back only its fields. Widths from the book and from ATI's M64DIAG
   register tables (VT-A3 at image 641BCh, VT-A4 at 64330h): the A4, our
   VT2, adds the overlay lock bit (31) to OVERLAY_Y_X_START and _END. */
static uint32_t
mach64_vt_blk1_mask(const mach64_t *mach64, int reg)
{
    switch (reg) {
        case 0x00: /* OVERLAY_Y_X_START */
        case 0x01: /* OVERLAY_Y_X_END */
            return (mach64->type == MACH64_VT2) ? 0x87ff07ff : 0x07ff07ff;
        case 0x02: /* OVERLAY_VIDEO_KEY_CLR */
        case 0x03: /* OVERLAY_VIDEO_KEY_MSK */
        case 0x04: /* OVERLAY_GRAPHICS_KEY_CLR */
        case 0x05: /* OVERLAY_GRAPHICS_KEY_MSK */
            return 0x00ffffff;
        case 0x06: /* OVERLAY_KEY_CNTL */
            return 0x80000f77;
        case 0x08: /* OVERLAY_SCALE_INC */
            return 0xffffffff;
        case 0x09: /* OVERLAY_SCALE_CNTL: SCALE_BANDWIDTH (26) reads status */
            return 0xe000007f;
        case 0x0a: /* SCALER_HEIGHT_WIDTH */
            return 0x03ff03ff;
        case 0x0b: /* OVERLAY_TEST */
            return 0x000000f2;
        case 0x0c: /* SCALER_THRESHOLD: SCALER_SOURCE_LINE (9:0) is read-only */
            return 0x03ff0000;
        case 0x10: /* CAPTURE_Y_X */
        case 0x11: /* CAPTURE_HEIGHT_WIDTH */
            return 0x03ff03ff;
        case 0x12: /* VIDEO_FORMAT */
            return 0xf00f000f;
        case 0x13: /* VIDEO_CONFIG */
            return 0x0000ff5f;
        case 0x14: /* CAPTURE_CONFIG */
            return 0x000f00bf;
        case 0x15: /* TRIG_CNTL */
            return 0x80000000;
        case 0x16: /* VIDEO_SYNC_TEST */
            return 0x00010f03;
        case 0x18: /* VMC_CONFIG */
            return 0x033600ff;
        case 0x1a: /* VMC_CMD */
            return 0x0c0003ff;
        case 0x1b: /* VMC_ARG0 */
        case 0x1c: /* VMC_ARG1 */
        case 0x1d: /* VMC_SNOOP_ARG0 */
        case 0x1e: /* VMC_SNOOP_ARG1 */
            return 0xffffffff;
        case 0x20: /* BUF0_OFFSET */
        case 0x26: /* BUF1_OFFSET */
        case 0x2b: /* BUF0_CAP_ODD_OFFSET */
        case 0x2c: /* BUF1_CAP_ODD_OFFSET */
            return 0x003ffff8;
        case 0x23: /* BUF0_PITCH */
        case 0x29: /* BUF1_PITCH */
            return 0x00000ffe;
        case 0x50: /* HW_DEBUG (VT RRG 4-19) */
            return 0x0000ffff;
        default:
            return 0; /* VMC_STATUS and the unassigned offsets */
    }
}

/*
 * The 3D Rage II+ (GT-B)'s control registers that the core does not model
 * for it are kept as written. ARS2D sizes its SGRAM by toggling bit 29 of
 * EXT_MEM_CNTL and reading it back; POST stalls if the write is lost. The
 * names are those of the RAGE LT PRO's table 3-1 (RRG-G03300), but for its
 * "LT only" registers; the VT/RAGE RRG calls 7Ch GP_IO_CNTL.
 */
static int
mach64_gtb_latched(uint32_t reg)
{
    switch (reg & 0xfc) {
        case 0x28: /* TIMER_CONFIG */
        case 0x2c: /* MEM_BUF_CNTL */
        case 0x34: /* MEM_ADDR_CONFIG */
        case 0x38: /* CRT_TRAP */
        case 0x3c: /* I2C_CNTL_0 */
        case 0x54:
        case 0x58:
        case 0x5c:
        case 0x74:
        case 0x7c: /* HW_DEBUG */
        case 0x88: /* SCRATCH_REG2 */
        case 0x8c: /* SCRATCH_REG3 */
        case 0x94: /* CONFIG_STAT1 */
        case 0x98: /* CONFIG_STAT2 */
        case 0x9c:
        case 0xa4:
        case 0xa8:
        case 0xac: /* EXT_MEM_CNTL */
        case 0xbc: /* I2C_CNTL_1 */
        case 0xc8:
        case 0xcc:
        case 0xd4: /* CUSTOM_MACRO_CNTL */
        case 0xd8:
        case 0xe8: /* CRC_SIG */
        case 0xfc: /* ECh-F8h are the MPP's (mach64_mpp_readb()) */
            return 1;
        default:
            return 0;
    }
}

/*
 * GP_IO (VT/RAGE RRG 4-4). ATI's software for the GT-B bit-bangs I2C on
 * its pins, the clock on B or A and the data on 4 or C; a pin's direction
 * bit is its data bit's plus 16, and a pin not driven floats high. The card
 * has one DDC bus, so every pin drives it, wired-AND. The 3D Rage II and
 * II+ BIOSes' VBE 4F15h (BK3.8.0 gtsp1j, ARS2D) clock it on D and keep A
 * and B inputs, as the Rage Pro's BIOS (Turbo 3.091) and the VT3 do; they
 * wait for the clock to read high after letting it go.
 */
#define GTB_GP_IO_SDA_4     (1 << 4)
#define GTB_GP_IO_SCL_A     (1 << 10)
#define GTB_GP_IO_SCL_B     (1 << 11)
#define GTB_GP_IO_SDA_C     (1 << 12)
#define GTB_GP_IO_SCL_D     (1 << 13)
#define GTB_GP_IO_DIR_SDA_4 (1 << 20)
#define GTB_GP_IO_DIR_SCL_A (1 << 26)
#define GTB_GP_IO_DIR_SCL_B (1 << 27)
#define GTB_GP_IO_DIR_SDA_C (1 << 28)
#define GTB_GP_IO_DIR_SCL_D (1 << 29)

static int
mach64_gtb_gp_io_pin(uint32_t gp_io, uint32_t data, uint32_t dir)
{
    return !(gp_io & dir) || (gp_io & data);
}

/* The Rage XL's DDC is on MONID1/MONID2, GPIO_15 and GPIO_16 of
   LT_GIO (LCD index 7, XL/XC RRG 8-13; MONID(3:0) are GPIO(17:14), Controller
   Specifications table 3-11): data bits 13/14, directions 29/30. MONID1 is
   the data, MONID2 the clock. GP_IO's pins carry no DDC there. The Rage LT
   Pro card has them the other way round: its BIOS's VBE 4F15h starts with
   GPIO_16 falling while GPIO_15 is high, and clocks GPIO_15. */
#define RAGEXL_LCD_LT_GIO      7
#define RAGEXL_LT_GIO_15       (1u << 13)
#define RAGEXL_LT_GIO_16       (1u << 14)
#define RAGEXL_LT_GIO_SDA(m)   ((m)->ragelt ? RAGEXL_LT_GIO_16 : RAGEXL_LT_GIO_15)
#define RAGEXL_LT_GIO_SCL(m)   ((m)->ragelt ? RAGEXL_LT_GIO_15 : RAGEXL_LT_GIO_16)

static void
mach64_ragexl_lt_gio_drive(mach64_t *mach64)
{
    const uint32_t gio = mach64->lcd_regs[RAGEXL_LCD_LT_GIO];

    /* A pin's direction bit is its data bit's plus 16. */
    i2c_gpio_set(mach64->i2c, mach64_gtb_gp_io_pin(gio, RAGEXL_LT_GIO_SCL(mach64), RAGEXL_LT_GIO_SCL(mach64) << 16),
                 mach64_gtb_gp_io_pin(gio, RAGEXL_LT_GIO_SDA(mach64), RAGEXL_LT_GIO_SDA(mach64) << 16));
}

static void
mach64_gtb_gp_io_drive(mach64_t *mach64)
{
    const uint32_t gp_io = mach64->gp_io;

    if (MACH64_LT_REGS(mach64))
        return;
    if (mach64->ragepro) {
        i2c_gpio_set(mach64->i2c, mach64_gtb_gp_io_pin(gp_io, GTB_GP_IO_SCL_D, GTB_GP_IO_DIR_SCL_D),
                     mach64_gtb_gp_io_pin(gp_io, GTB_GP_IO_SDA_C, GTB_GP_IO_DIR_SDA_C));
        return;
    }
    i2c_gpio_set(mach64->i2c,
                 mach64_gtb_gp_io_pin(gp_io, GTB_GP_IO_SCL_A, GTB_GP_IO_DIR_SCL_A) &&
                     mach64_gtb_gp_io_pin(gp_io, GTB_GP_IO_SCL_B, GTB_GP_IO_DIR_SCL_B) &&
                     mach64_gtb_gp_io_pin(gp_io, GTB_GP_IO_SCL_D, GTB_GP_IO_DIR_SCL_D),
                 mach64_gtb_gp_io_pin(gp_io, GTB_GP_IO_SDA_4, GTB_GP_IO_DIR_SDA_4) &&
                     mach64_gtb_gp_io_pin(gp_io, GTB_GP_IO_SDA_C, GTB_GP_IO_DIR_SDA_C));
}

static uint8_t
mach64_gtb_gp_io_read(mach64_t *mach64, uint32_t addr)
{
    uint8_t ret = mach64->gp_io >> ((addr & 3) * 8);
    int     scl = i2c_gpio_get_scl(mach64->i2c);
    int     sda = i2c_gpio_get_sda(mach64->i2c);

    if (MACH64_LT_REGS(mach64))
        return ret;
    if (mach64->ragepro) {
        if ((addr & 3) == 1) /* GP_IO_C, GP_IO_D */
            ret = (ret & ~0x30) | (sda ? 0x10 : 0x00) | (scl ? 0x20 : 0x00);
        return ret;
    }
    switch (addr & 3) {
        case 0: /* GP_IO_4 */
            ret = (ret & ~0x10) | (sda ? 0x10 : 0x00);
            break;
        case 1: /* GP_IO_A and B, GP_IO_C, GP_IO_D */
            ret = (ret & ~0x3c) | (scl ? 0x2c : 0x00) | (sda ? 0x10 : 0x00);
            break;
        default:
            break;
    }
    return ret;
}

/*
 * the Rage LT Pro's shadow and second CRTC registers (LT Pro RRG
 * 4-33..4-37, LCD_GEN_CTRL 8-4). With CRTC_RW_SELECT the accelerator CRTC's
 * timing, VLINE, OFF_PITCH, overscan colour and overscan width registers
 * are the second CRTC's (the BIOS's VBE 4F04h saves and restores both
 * sets); with SHADOW_RW_EN the five timing registers (00h-13h) and the
 * VGA CRTC's timing registers are the panel's shadow copies. Both are kept
 * as written: the second CRTC and the panel are not displayed (CRT only),
 * and the CRT is timed from the normal registers, as with a CRT and no
 * panel. Returns NULL for a register that is the normal one.
 */
#define RAGELT_LCD_GEN_CTRL          1
#define RAGELT_LCD_POWER_MANAGEMENT  8
#define RAGELT_CRTC_RW_SELECT        (1u << 27)
#define RAGELT_SHADOW_RW_EN          (1u << 31)
#define RAGELT_PWR_MGT_ON            (1u << 0)
#define RAGELT_STANDBY_NOW           (1u << 28)
#define RAGELT_SUSPEND_NOW           (1u << 29)
#define RAGELT_PWR_MGT_STATUS        (3u << 30)

static uint32_t *
mach64_lt_crtc_reg(mach64_t *mach64, uint32_t reg)
{
    const uint32_t gen = mach64->lcd_regs[RAGELT_LCD_GEN_CTRL];

    if (gen & RAGELT_CRTC_RW_SELECT) {
        if ((reg < 0x18) || ((reg & 0xfc) == 0x40) || ((reg & 0xfc) == 0x44) || ((reg & 0xfc) == 0x48))
            return &mach64->lt_crtc2[reg >> 2];
    } else if ((gen & RAGELT_SHADOW_RW_EN) && (reg < 0x14))
        return &mach64->lt_shadow[reg >> 2];
    return NULL;
}

/* The VGA CRTC registers with shadow copies (RRG 4-33), reached through
   3?5h while SHADOW_RW_EN is set (the second CRTC has no VGA side). */
static int
mach64_lt_vga_shadowed(const mach64_t *mach64, uint8_t index)
{
    const uint32_t gen = mach64->lcd_regs[RAGELT_LCD_GEN_CTRL];

    if (!mach64->ragelt || !(gen & RAGELT_SHADOW_RW_EN) || (gen & RAGELT_CRTC_RW_SELECT))
        return 0;
    switch (index) {
        case 0x00 ... 0x07:
        case 0x09 ... 0x0b:
        case 0x10 ... 0x12:
        case 0x14 ... 0x16:
            return 1;
        default:
            return 0;
    }
}

/* POWER_MANAGEMENT (LCD index 8, RRG 8-16), on the Rage LT Pro and the
   Rage XL: with PWR_MGT_ON, STANDBY_NOW (28) and SUSPEND_NOW (29) put the
   chip in standby or suspend at once; PWR_MGT_STATUS (31:30, read only)
   says which (1 standby, 2 suspend), and the display is off in either. The
   VBE 4F10h code of both BIOSes sets the bits in LCD_DATA's top byte and
   waits on the status there. The timers, pins and the keyboard snoop are
   not emulated. */
static uint32_t
mach64_lt_pm_status(const mach64_t *mach64)
{
    const uint32_t pm = mach64->lcd_regs[RAGELT_LCD_POWER_MANAGEMENT];

    if (!(pm & RAGELT_PWR_MGT_ON))
        return 0;
    if (pm & RAGELT_SUSPEND_NOW)
        return 2u << 30;
    if (pm & RAGELT_STANDBY_NOW)
        return 1u << 30;
    return 0;
}

static void
mach64_update_dpms(mach64_t *mach64)
{
    svga_t *svga = &mach64->svga;

    svga->dpms = !!(mach64->crtc_gen_cntl & 0x0c) || (MACH64_LT_REGS(mach64) && mach64_lt_pm_status(mach64));
}

/* The GT-B's own registers in block 0: returns 0 for those of the core. */
static int
mach64_gtb_readb(mach64_t *mach64, uint32_t addr, uint8_t *val)
{
    const uint32_t reg = addr & 0x3ff;
    uint32_t       dword;

    if (reg >= 0x100) {
        if (!mach64_3d_read(mach64, addr, &dword))
            return 0;
        *val = dword >> ((addr & 3) * 8);
    } else if ((reg & 0xfc) == 0x78)
        *val = mach64_gtb_gp_io_read(mach64, addr);
    else if (mach64->ragepro && (((reg & 0xfc) == 0x3c) || ((reg & 0xfc) == 0xbc)))
        *val = mach64_ragepro_i2c_readb(mach64, reg);
    else if (mach64->ragelt && (reg < 0x50) && mach64_lt_crtc_reg(mach64, reg))
        *val = *mach64_lt_crtc_reg(mach64, reg) >> ((addr & 3) * 8);
    else if (MACH64_LT_REGS(mach64) && ((reg & 0xfc) == 0xa8))
        /* The Rage XL's LCD_DATA (2Ah), the register LCD_INDEX (29h, kept
           as written) selects (XL/XC RRG 8-1). No panel: MONDET_SENSE and
           GUI_ACTIVE read 0 in LCD_INDEX. */
    {
        uint32_t lcd = mach64->lcd_regs[mach64->gtb_regs[0xa4] & 0x3f];

        if ((mach64->gtb_regs[0xa4] & 0x3f) == RAGELT_LCD_POWER_MANAGEMENT)
            lcd = (lcd & ~RAGELT_PWR_MGT_STATUS) | mach64_lt_pm_status(mach64);

        if ((mach64->gtb_regs[0xa4] & 0x3f) == RAGEXL_LCD_LT_GIO) {
            /* The pins read back as the DDC lines are. */
            lcd &= ~(RAGEXL_LT_GIO_15 | RAGEXL_LT_GIO_16);
            if (i2c_gpio_get_sda(mach64->i2c))
                lcd |= RAGEXL_LT_GIO_SDA(mach64);
            if (i2c_gpio_get_scl(mach64->i2c))
                lcd |= RAGEXL_LT_GIO_SCL(mach64);
        }
        *val = lcd >> ((addr & 3) * 8);
    } else if (mach64_gtb_latched(reg))
        *val = mach64->gtb_regs[reg];
    else
        return 0;
    return 1;
}

static int
mach64_gtb_writeb(mach64_t *mach64, uint32_t addr, uint8_t val)
{
    const uint32_t reg = addr & 0xff;

    if ((reg & 0xfc) == 0x78) {
        WRITE8(addr, mach64->gp_io, val);
        mach64_gtb_gp_io_drive(mach64);
    } else if (mach64->ragelt && (reg < 0x50) && mach64_lt_crtc_reg(mach64, reg)) {
        uint32_t *crtc = mach64_lt_crtc_reg(mach64, reg);

        WRITE8(addr, *crtc, val);
    } else if (MACH64_LT_REGS(mach64) && ((reg & 0xfc) == 0xa8)) {
        WRITE8(addr, mach64->lcd_regs[mach64->gtb_regs[0xa4] & 0x3f], val);
        if ((mach64->gtb_regs[0xa4] & 0x3f) == RAGEXL_LCD_LT_GIO)
            mach64_ragexl_lt_gio_drive(mach64);
        if ((mach64->gtb_regs[0xa4] & 0x3f) == RAGELT_LCD_POWER_MANAGEMENT)
            mach64_update_dpms(mach64);
    } else if (mach64->ragepro && (((reg & 0xfc) == 0x3c) || ((reg & 0xfc) == 0xbc)))
        mach64_ragepro_i2c_writeb(mach64, reg, val);
    else if (mach64_gtb_latched(reg))
        mach64->gtb_regs[reg] = val;
    else
        return 0;
    return 1;
}

/*
 * GENVS (102h) and GENENA (46E8h), the VGA's sleep and enable registers
 * (VT/RAGE RRG 10-22, 10-24), which ARS2D sets before it uses the VGA's
 * ports: GENENA bit 4 lets GENVS be written, and GENENA bit 3 and GENVS
 * bit 0 enable the VGA. IOCONFIG bit 3 (PCI 40h, 7-4) turns the decoding
 * of GENENA off; here its writes are ignored. A read of GENENA has GENVS
 * bit 0 in bit 3.
 */
static uint8_t
mach64_gtb_genvs_in(UNUSED(uint16_t port), void *priv)
{
    const mach64_t *mach64 = (mach64_t *) priv;

    return mach64->genvs;
}

static void
mach64_gtb_genvs_out(UNUSED(uint16_t port), uint8_t val, void *priv)
{
    mach64_t *mach64 = (mach64_t *) priv;

    if (mach64->genena & 0x10)
        mach64->genvs = val & 0x01;
}

static uint8_t
mach64_gtb_genena_in(UNUSED(uint16_t port), void *priv)
{
    const mach64_t *mach64 = (mach64_t *) priv;

    return (mach64->genena & ~0x08) | (mach64->genvs ? 0x08 : 0x00);
}

static void
mach64_gtb_genena_out(UNUSED(uint16_t port), uint8_t val, void *priv)
{
    mach64_t *mach64 = (mach64_t *) priv;

    if (!(mach64->pci_regs[MACH64_PCI_IOCONFIG] & 0x08))
        mach64->genena = val;
}

static int
mach64_is_vt(const mach64_t *mach64)
{
    return (mach64->type == MACH64_VT) || (mach64->type == MACH64_VT2) || (mach64->type == MACH64_GT);
}

uint8_t
mach64_ext_readb(uint32_t addr, void *priv)
{
    mach64_t *mach64 = (mach64_t *) priv;
    uint8_t   ret    = 0xff;

    svga_t   *svga   = &mach64->svga;

    if ((addr >= 0x000a0000) && (addr < 0x000bf800))
        ret = svga->mapping.read_b(addr, svga->mapping.priv);
    else if ((addr < 0x000a0000) || ((addr >= 0x000bf800) && (addr <= 0x000bffff)) || (addr >= 0x00100000)) {
        if ((mach64->type == MACH64_GTB || (mach64->gt3d && ((addr & 0x3ff) >= 0x100))) && (addr & 0x400) && mach64_gtb_readb(mach64, addr, &ret))
            return ret;
        if (mach64_has_busmaster(mach64) && !(addr & 0x400)) {
            uint32_t dword;

            if (mach64_ragepro_blk1_read(mach64, addr & 0x3ff, &dword))
                return dword >> ((addr & 3) * 8);
        }
        if (!(addr & 0x400) && mach64_is_vt(mach64)) {
            ret = mach64->vt_blk1[(addr & 0x3ff) >> 2] >> ((addr & 3) * 8);
        } else if (!(addr & 0x400)) {
            mach64_log("mach64_ext_readb: addr=%04x\n", addr);
            switch (addr & 0x3ff) {
                case 0x00 ... 0x03:
                    READ8(addr, mach64->overlay_y_x_start);
                    break;
                case 0x04 ... 0x07:
                    READ8(addr, mach64->overlay_y_x_end);
                    break;
                case 0x08 ... 0x0b:
                    READ8(addr, mach64->overlay_video_key_clr);
                    break;
                case 0x0c ... 0x0f:
                    READ8(addr, mach64->overlay_video_key_msk);
                    break;
                case 0x10 ... 0x13:
                    READ8(addr, mach64->overlay_graphics_key_clr);
                    break;
                case 0x14 ... 0x17:
                    READ8(addr, mach64->overlay_graphics_key_msk);
                    break;
                case 0x18 ... 0x1b:
                    READ8(addr, mach64->overlay_key_cntl);
                    break;
                case 0x20 ... 0x23:
                    READ8(addr, mach64->overlay_scale_inc);
                    break;
                case 0x24 ... 0x27:
                    READ8(addr, mach64->overlay_scale_cntl);
                    break;
                case 0x28 ... 0x2b:
                    READ8(addr, mach64->scaler_height_width);
                    break;
                case 0x34 ... 0x37:
                    READ8(addr, mach64->scaler_buf_offset[0]);
                    break;
                case 0x38 ... 0x3b: // optimise
                    READ8(addr, mach64->scaler_buf_offset[1]);
                    break;
                case 0x3c ... 0x3f:
                    READ8(addr, mach64->scaler_buf_pitch);
                    break;
                case 0x58 ... 0x5b:
                    READ8(addr, mach64->overlay_exclusive_horz);
                    break;
                case 0x5c ... 0x5f:
                    READ8(addr, mach64->overlay_exclusive_vert);
                    break;
                case 0x4a:
                    ret = mach64->scaler_format;
                    break;
                case 0x4b:
                    ret = mach64->scaler_yuv_aper;
                    break;
                case 0x40 ... 0x49:
                case 0x4c ... 0x57:
                case 0x60 ... 0x8f:
                    /* The GT-B's capture registers (CAPTURE_START_END to
                       ONESHOT_BUF_OFFSET, VT/RAGE RRG 4-117): read back as
                       written. ATI's Rage Pro VxD (macxw4 4.11) reads
                       CAPTURE_CONFIG back for the buffer mode and field. */
                    if (mach64->type >= MACH64_GTB) {
                        READ8(addr, mach64->gtb_capture[((addr & 0x3ff) - 0x40) >> 2]);
                    } else
                        ret = 0xff;
                    break;
                default:
                    ret = 0xff;
                    break;
            }
        } else {
            switch (addr & 0x3ff) {
                case 0x00 ... 0x03:
                    READ8(addr, mach64->crtc_h_total_disp);
                    break;
                case 0x04 ... 0x07:
                    READ8(addr, mach64->crtc_h_sync_strt_wid);
                    break;
                case 0x08 ... 0x0b:
                    READ8(addr, mach64->crtc_v_total_disp);
                    break;
                case 0x0c ... 0x0f:
                    READ8(addr, mach64->crtc_v_sync_strt_wid);
                    break;
                case 0x10 ... 0x11:
                    READ8(addr, mach64->crtc_vline); /* CRTC_VLINE, 10:0 RW (RRG 3-25) */
                    break;
                case 0x12 ... 0x13: {
                    uint32_t vline = mach64_crnt_vline(mach64);

                    READ8(addr - 2, vline);
                    break;
                }
                case 0x14 ... 0x17:
                    READ8(addr, mach64->crtc_off_pitch);
                    break;
                case 0x18 ... 0x1b: {
                    uint32_t cntl = mach64_crtc_int_cntl_read(mach64);

                    READ8(addr, cntl);
                    break;
                }
                case 0x1c ... 0x1f:
                    READ8(addr, mach64->crtc_gen_cntl);
                    break;
                case 0x20 ... 0x23:
                    READ8(addr, mach64->dsp_config);
                    break;
                case 0x24 ... 0x27:
                    READ8(addr, mach64->dsp_on_off);
                    break;
                case 0x40 ... 0x43:
                    READ8(addr, mach64->ovr_clr);
                    break;
                case 0x44 ... 0x47:
                    READ8(addr, mach64->ovr_wid_left_right);
                    break;
                case 0x48 ... 0x4b:
                    READ8(addr, mach64->ovr_wid_top_bottom);
                    break;
                case 0x4c ... 0x4f:
                    READ8(addr, mach64->vga_dsp_config);
                    break;
                case 0x50 ... 0x53:
                    READ8(addr, mach64->vga_dsp_on_off);
                    break;
                case 0x60 ... 0x63:
                    READ8(addr, mach64->cur_clr0);
                    break;
                case 0x64 ... 0x67:
                    READ8(addr, mach64->cur_clr1);
                    break;
                case 0x68 ... 0x6b:
                    READ8(addr, mach64->cur_offset);
                    break;
                case 0x6c ... 0x6f:
                    READ8(addr, mach64->cur_horz_vert_posn);
                    break;
                case 0x70 ... 0x73:
                    READ8(addr, mach64->cur_horz_vert_off);
                    break;
                case 0x78 ... 0x7b:
                    if (mach64_is_vt(mach64)) {
                        READ8(addr, mach64->gp_io); /* GP_IO (VT/RAGE RRG 4-4) */
                        break;
                    }
                    if ((addr & 3) == 0)
                        goto gp_io_78;
                    if ((addr & 3) >= 2)
                        goto gp_io_7a;
                    ret = 0x30;
                    if (mach64->type == MACH64_VT3)
                    {
                        ret = (((i2c_gpio_get_scl(mach64->i2c_tv) << 3)) & (~(mach64->gp_io >> 24) & 0xFF)) | ((mach64->gp_io >> 8) & (mach64->gp_io >> 24) & 0xFF);
                        ret &= ~((1 << 4) | (1 << 5));
                        ret |= (i2c_gpio_get_scl(mach64->i2c) << 5) | (i2c_gpio_get_sda(mach64->i2c) << 4);
                        break;
                    }
                    break;
                gp_io_78:
                    if (mach64->type == MACH64_VT3)
                    {
                        ret = ((i2c_gpio_get_sda(mach64->i2c_tv) << 4) & (~(mach64->gp_io >> 16) & 0xFF)) | ((mach64->gp_io & 0xFF) & ((mach64->gp_io >> 16) & 0xFF));
                        break;
                    }
                gp_io_7a:
                    if (mach64->type == MACH64_VT3)
                        READ8(addr, mach64->gp_io);
                    //                pclog("GPIO READ 0x%X, 0x00\n", addr & 0x3ff);
                    break;
                case 0x7c ... 0x7f:
                    if (mach64_is_vt(mach64))
                        READ8(addr, mach64->gp_io_cntl);
                    break;
                case 0x80 ... 0x83:
                    READ8(addr, mach64->scratch_reg0);
                    break;
                case 0x84 ... 0x87:
                    READ8(addr, mach64->scratch_reg1);
                    break;
                case 0x90 ... 0x93:
                    /* PLL_DATA (23:16) reads the register PLL_ADDR selects
                       (RRG-G02700 B-1). */
                    if ((mach64->type != MACH64_GX) && ((addr & 3) == 2))
                        ret = mach64->pll_regs[mach64->pll_addr];
                    else
                        READ8(addr, mach64->clock_cntl);
                    break;
                case 0xb0 ... 0xb3:
                    READ8(addr, mach64->mem_cntl);
                    break;
                case 0xb4:
                    ret = (mach64->bank_w[0] >> 15);
                    break;
                case 0xb6:
                    ret = (mach64->bank_w[1] >> 15);
                    break;
                case 0xb8:
                    ret = (mach64->bank_r[0] >> 15);
                    break;
                case 0xba:
                    ret = (mach64->bank_r[1] >> 15); /* MEM_VGA_RP_SEL's RPS1 */
                    break;
                case 0xc0 ... 0xc3:
                    if (mach64->type == MACH64_GX)
                        ret = ati68860_ramdac_in((addr & 3) | ((mach64->dac_cntl & 3) << 2), 0, mach64->svga.ramdac, &mach64->svga);
                    else {
                        uint16_t port_list[4] = { 0x3c8, 0x3c9, 0x3c6, 0x3c7 };
                        ret = svga_in(port_list[addr & 3], svga);
                    }
                    break;
                case 0xc4 ... 0xc6: // optimise
                    READ8(addr, mach64->dac_cntl);
                    /* DAC_CMP_OUTPUT (7): 1 when all three comparators are below
                       0.28 V (VT RRG 4-40), the same comparators the VGA's
                       switch sense (3C2h bit 4) reads. */
                    if ((addr & 3) == 0)
                        ret = mach64_dac_cntl_low(mach64);
                    break;
                case 0xc7:
                    READ8(addr, mach64->dac_cntl);
                    /* DAC_CNTL's GIO pins carry the DDC lines on the CT, VT
                       and GT; from the GT-B (Rage II to LT Pro) and on the
                       VT3 they are on GP_IO or LT_GIO instead. */
                    if ((mach64->type >= MACH64_CT) && (mach64->type != MACH64_GTB) && (mach64->type != MACH64_VT3)) {
                        ret &= 0xf9;
                        if (i2c_gpio_get_scl(mach64->i2c))
                            ret |= 0x04;
                        if (i2c_gpio_get_sda(mach64->i2c))
                            ret |= 0x02;
                    }
                    break;
                case 0xa0 ... 0xa3:
                    READ8(addr, mach64->bus_cntl);
                    break;
                case 0xd0 ... 0xd3:
                    READ8(addr, mach64->gen_test_cntl);
                    break;
                case 0xe8 ... 0xeb:
                    /* CONFIG_STAT1: nothing set on this board (CFG_PCI_DAC_CFG 0). */
                    ret = 0x00;
                    break;
                case 0xec ... 0xfb:
                    if (mach64->type >= MACH64_VT)
                        ret = mach64_mpp_readb(mach64, addr);
                    break;
                case 0xdc ... 0xdf:
                    /* "All except CONFIG_CNTL have memory mapped register
                       aliases" on the GX (RRG 1-3): reached through I/O only. */
                    if (mach64->type == MACH64_GX)
                        break;
                    mach64_sync_ap_loc(mach64);
                    READ8(addr, mach64->config_cntl);
                    break;
                case 0xe0 ... 0xe3:
                    READ8(addr, mach64->config_chip_id);
                    break;
                case 0xe4 ... 0xe7:
                    READ8(addr, mach64->config_stat0);
                    break;
                case 0x100 ... 0x103:
                    mach64_wait_fifo_idle(mach64);
                    READ8(addr, mach64->dst_off_pitch);
                    break;
                /* DST_Y_X: Y in 14:0, X in 28:16 (RRG 3-55). */
                case 0x104 ... 0x105: /* DST_X */
                case 0x11c ... 0x11d: /* DST_X_WIDTH's X */
                    mach64_wait_fifo_idle(mach64);
                    READ8(addr + 2, mach64->dst_y_x);
                    break;
                case 0x108 ... 0x109: /* DST_Y */
                    mach64_wait_fifo_idle(mach64);
                    READ8(addr, mach64->dst_y_x);
                    break;
                case 0x10c ... 0x10f:
                    mach64_wait_fifo_idle(mach64);
                    READ8(addr, mach64->dst_y_x);
                    break;
                case 0x2e8 ... 0x2eb:
                    /* DST_X_Y and DST_WIDTH_HEIGHT (0_BA, 0_BB) are VT-B
                       registers: neither the GX nor the VT book has them.
                       The GT-B (Rage II+) is of the same generation. */
                    ret = 0;
                    if (mach64->type < MACH64_GTB)
                        break;
                    mach64_wait_fifo_idle(mach64);
                    READ8(addr ^ 2, mach64->dst_y_x);
                    break;
                case 0x2ec ... 0x2ef:
                    ret = 0;
                    if (mach64->type < MACH64_GTB)
                        break;
                    mach64_wait_fifo_idle(mach64);
                    READ8(addr ^ 2, mach64->dst_height_width);
                    break;
                case 0x110 ... 0x111: // optimise
                    addr += 2;
                    fallthrough;
                    // probably can be optimised but might be a little slower?
                case 0x114 ... 0x115:
                case 0x118 ... 0x119:
                case 0x11a ... 0x11b:
                case 0x11e ... 0x11f:
                    mach64_wait_fifo_idle(mach64);
                    READ8(addr, mach64->dst_height_width);
                    break;
                case 0x120 ... 0x123:
                    mach64_wait_fifo_idle(mach64);
                    READ8(addr, mach64->dst_bres_lnth);
                    break;
                case 0x124 ... 0x127:
                    mach64_wait_fifo_idle(mach64);
                    READ8(addr, mach64->dst_bres_err);
                    break;
                case 0x128 ... 0x12b:
                    mach64_wait_fifo_idle(mach64);
                    READ8(addr, mach64->dst_bres_inc);
                    break;
                case 0x12c ... 0x12f:
                    mach64_wait_fifo_idle(mach64);
                    READ8(addr, mach64->dst_bres_dec);
                    break;
                case 0x130 ... 0x133:
                    mach64_wait_fifo_idle(mach64);
                    READ8(addr, mach64->dst_cntl);
                    break;
                case 0x180 ... 0x183:
                    mach64_wait_fifo_idle(mach64);
                    READ8(addr, mach64->src_off_pitch);
                    break;
                case 0x184 ... 0x185: /* SRC_X: SRC_Y_X 28:16 (RRG 3-99) */
                    mach64_wait_fifo_idle(mach64);
                    READ8(addr + 2, mach64->src_y_x);
                    break;
                case 0x188 ... 0x189: /* SRC_Y: 14:0 */
                    mach64_wait_fifo_idle(mach64);
                    READ8(addr, mach64->src_y_x);
                    break;
                case 0x18c ... 0x18f:
                    mach64_wait_fifo_idle(mach64);
                    READ8(addr, mach64->src_y_x);
                    break;
                case 0x190 ... 0x191:
                    mach64_wait_fifo_idle(mach64);
                    READ8(addr + 2, mach64->src_height1_width1);
                    break;
                case 0x194 ... 0x195:
                    mach64_wait_fifo_idle(mach64);
                    READ8(addr, mach64->src_height1_width1);
                    break;
                case 0x198 ... 0x19b:
                    mach64_wait_fifo_idle(mach64);
                    READ8(addr, mach64->src_height1_width1);
                    break;
                case 0x19c ... 0x19d: /* SRC_X_START: SRC_Y_X_START 28:16 (RRG 3-100) */
                    mach64_wait_fifo_idle(mach64);
                    READ8(addr + 2, mach64->src_y_x_start);
                    break;
                case 0x1a0 ... 0x1a1: /* SRC_Y_START: SRC_Y_X_START 14:0 */
                    mach64_wait_fifo_idle(mach64);
                    READ8(addr, mach64->src_y_x_start);
                    break;
                case 0x1a4 ... 0x1a7:
                    mach64_wait_fifo_idle(mach64);
                    READ8(addr, mach64->src_y_x_start);
                    break;
                case 0x1a8 ... 0x1a9:
                    mach64_wait_fifo_idle(mach64);
                    READ8(addr + 2, mach64->src_height2_width2);
                    break;
                case 0x1ac ... 0x1ad:
                    mach64_wait_fifo_idle(mach64);
                    READ8(addr, mach64->src_height2_width2);
                    break;
                case 0x1b0 ... 0x1b3:
                    mach64_wait_fifo_idle(mach64);
                    READ8(addr, mach64->src_height2_width2);
                    break;
                case 0x1b4 ... 0x1b7:
                    mach64_wait_fifo_idle(mach64);
                    READ8(addr, mach64->src_cntl);
                    break;
                case 0x240 ... 0x243:
                    mach64_wait_fifo_idle(mach64);
                    READ8(addr, mach64->host_cntl);
                    break;
                case 0x280 ... 0x283:
                    mach64_wait_fifo_idle(mach64);
                    READ8(addr, mach64->pat_reg0);
                    break;
                case 0x284 ... 0x287:
                    mach64_wait_fifo_idle(mach64);
                    READ8(addr, mach64->pat_reg1);
                    break;
                case 0x288 ... 0x28b:
                    mach64_wait_fifo_idle(mach64);
                    READ8(addr, mach64->pat_cntl);
                    break;
                case 0x2a0 ... 0x2a1:
                case 0x2a8 ... 0x2a9: // optimise
                    mach64_wait_fifo_idle(mach64);
                    READ8(addr, mach64->sc_left_right);
                    break;
                case 0x2a4 ... 0x2a5:
                    addr += 2;
                    fallthrough;
                case 0x2aa ... 0x2ab:
                    mach64_wait_fifo_idle(mach64);
                    READ8(addr, mach64->sc_left_right);
                    break;
                case 0x2ac ... 0x2ad:
                case 0x2b4 ... 0x2b5:
                    mach64_wait_fifo_idle(mach64);
                    READ8(addr, mach64->sc_top_bottom);
                    break;
                case 0x2b0 ... 0x2b1:
                    addr += 2;
                    fallthrough;
                case 0x2b6 ... 0x2b7:
                    mach64_wait_fifo_idle(mach64);
                    READ8(addr, mach64->sc_top_bottom);
                    break;
                case 0x2c0 ... 0x2c3:
                    mach64_wait_fifo_idle(mach64);
                    READ8(addr, mach64->dp_bkgd_clr);
                    break;
                case 0x2c4 ... 0x2c7:
                    mach64_wait_fifo_idle(mach64);
                    READ8(addr, mach64->dp_frgd_clr);
                    break;
                case 0x2c8 ... 0x2cb:
                    mach64_wait_fifo_idle(mach64);
                    READ8(addr, mach64->write_mask);
                    break;
                case 0x2cc ... 0x2cf:
                    mach64_wait_fifo_idle(mach64);
                    READ8(addr, mach64->chain_mask);
                    break;
                case 0x2d0 ... 0x2d3:
                    mach64_wait_fifo_idle(mach64);
                    READ8(addr, mach64->dp_pix_width);
                    break;
                case 0x2d4 ... 0x2d7:
                    mach64_wait_fifo_idle(mach64);
                    READ8(addr, mach64->dp_mix);
                    break;
                case 0x2d8 ... 0x2db:
                    mach64_wait_fifo_idle(mach64);
                    READ8(addr, mach64->dp_src);
                    break;
                case 0x300 ... 0x303:
                    mach64_wait_fifo_idle(mach64);
                    READ8(addr, mach64->clr_cmp_clr);
                    break;
                case 0x304 ... 0x307:
                    mach64_wait_fifo_idle(mach64);
                    READ8(addr, mach64->clr_cmp_mask);
                    break;
                case 0x308 ... 0x30b:
                    mach64_wait_fifo_idle(mach64);
                    READ8(addr, mach64->clr_cmp_cntl);
                    break;
                case 0x310 ... 0x311:
                    /* FIFO_STAT: a '1' for each filled entry of the 16-deep
                       command FIFO (RRG 3-56). */
                    {
                        int      n    = (addr & 1) ? FIFO_ENTRIES : (int) mach64_status_fifo_used(mach64);
                        uint32_t bits = (n >= 16) ? 0xffff : ((1u << n) - 1);

                        ret = (addr & 1) ? (bits >> 8) : (bits & 0xff);
                    }
                    break;
                case 0x320 ... 0x323:
                    mach64_wait_fifo_idle(mach64);
                    READ8(addr, mach64->context_mask);
                    break;
                case 0x32c ... 0x32f:
                    /* CONTEXT_LOAD_CNTL is read/write (RRG 3-15, VT/RAGE
                       RRG 4-103). */
                    mach64_wait_fifo_idle(mach64);
                    READ8(addr, mach64->context_load_cntl);
                    break;
                case 0x330 ... 0x331:
                    mach64_wait_fifo_idle(mach64);
                    READ8(addr, mach64->dst_cntl);
                    break;
                case 0x332:
                    mach64_wait_fifo_idle(mach64);
                    READ8(addr - 2, mach64->src_cntl);
                    break;
                case 0x333:
                    /* GUI_TRAJ_CNTL 31:24: PAT_CNTL (26:24), HOST_BYTE_ALIGN
                       (28) and, from the CT, HOST_BIG_ENDIAN_EN (29) --
                       HOST_CNTL's two bits (VT/RAGE RRG 4-104). */
                    mach64_wait_fifo_idle(mach64);
                    ret = (mach64->pat_cntl & 7) | ((mach64->host_cntl & HOST_BYTE_ALIGN) ? 0x10 : 0);
                    if ((mach64->type >= MACH64_CT) && (mach64->host_cntl & 2))
                        ret |= 0x20;
                    break;
                case 0x338:
                    /* GUI_ACTIVE: the FIFO, or an operation still running --
                       one waiting on host data included (RRG 3-61). */
                    ret = (mach64_status_fifo_used(mach64) || mach64->accel.busy) ? 1 : 0;
                    break;
                case 0x339: {
                    /* DSTX/DSTY against the scissors, bits 8-11. */
                    int x  = ((int) (mach64->dst_y_x << 3)) >> 19;
                    int y  = ((int) (mach64->dst_y_x << 17)) >> 17;
                    const int sc_shift = ((mach64->type >= MACH64_GTB) && !mach64_rage2_family(mach64)) ? 18 : 19;
                    int sl = ((int) (mach64->sc_left_right << sc_shift)) >> sc_shift;
                    int sr = ((int) ((mach64->sc_left_right >> 16) << sc_shift)) >> sc_shift;
                    int st = ((int) (mach64->sc_top_bottom << 17)) >> 17;
                    int sb = ((int) (mach64->sc_top_bottom << 1)) >> 17;

                    mach64_wait_fifo_idle(mach64);
                    ret = ((x < sl) ? 1 : 0) | ((x > sr) ? 2 : 0) | ((y < st) ? 4 : 0) | ((y > sb) ? 8 : 0);
                    break;
                }
                case 0x33a:
                    /* The CT's FIFO count; nothing there on the GX (RRG 3-61). */
                    ret = (mach64->type >= MACH64_CT) ? (mach64_status_fifo_used(mach64) ? 31 : 32) : 0;
                    break;
                default:
                    ret = 0;
                    break;
            }
        }
        if ((addr & 0x3fc) != 0x018)
            mach64_log("mach64_ext_readb : addr %08X ret %02X\n", addr, ret);
    }
    return ret;
}
uint16_t
mach64_ext_readw(uint32_t addr, void *priv)
{
    mach64_t *mach64 = (mach64_t *) priv;
    uint16_t  ret    = 0xffff;
    uint32_t  dword;

    const svga_t   *svga   = &mach64->svga;

    if ((addr >= 0x000a0000) && (addr < 0x000bf800))
        ret = svga->mapping.read_w(addr, svga->mapping.priv);
    else if ((addr < 0x000a0000) || ((addr >= 0x000bf800) && (addr <= 0x000bffff)) || (addr >= 0x00100000)) {
        /* A 3D register in one read, not two halves. */
        if (mach64->gt3d && (addr & 0x400) && (addr & 0x300) && ((addr & 3) <= 2) && mach64_3d_read(mach64, addr, &dword))
            return dword >> ((addr & 3) * 8);
        if (mach64_has_busmaster(mach64) && !(addr & 0x400) && ((addr & 3) <= 2) && mach64_ragepro_blk1_read(mach64, addr & 0x3ff, &dword))
            return dword >> ((addr & 3) * 8);
        if (!(addr & 0x400)) {
            mach64_log("mach64_ext_readw: addr=%04x\n", addr);
            ret = mach64_ext_readb(addr, priv);
            ret |= mach64_ext_readb(addr + 1, priv) << 8;
        } else // optimise
            switch (addr & 0x3fe) {
            case 0xb4: case 0xb6:
                    ret = (mach64->bank_w[(addr & 2) >> 1] >> 15);
                    break;
            case 0xb8: case 0xba:
                    ret = (mach64->bank_r[(addr & 2) >> 1] >> 15);
                    break;
            default:
                    ret = mach64_ext_readb(addr, priv);
                    ret |= mach64_ext_readb(addr + 1, priv) << 8;
                    break;
            }
        if ((addr & 0x3fc) != 0x018)
            mach64_log("mach64_ext_readw : addr %08X ret %04X\n", addr, ret);
    }
    return ret;
}
uint32_t
mach64_ext_readl(uint32_t addr, void *priv)
{
    mach64_t *mach64 = (mach64_t *) priv;
    uint32_t  ret    = 0xffffffff;

    const svga_t   *svga   = &mach64->svga;

    if ((addr >= 0x000a0000) && (addr < 0x000bf800))
        ret = svga->mapping.read_l(addr, svga->mapping.priv);
    else if ((addr < 0x000a0000) || ((addr >= 0x000bf800) && (addr <= 0x000bffff)) || (addr >= 0x00100000)) {
        /* A 3D register in one read, not four bytes. */
        if (mach64->gt3d && (addr & 0x400) && (addr & 0x300) && !(addr & 3) && mach64_3d_read(mach64, addr, &ret))
            return ret;
        if (mach64_has_busmaster(mach64) && !(addr & 0x400) && !(addr & 3) && mach64_ragepro_blk1_read(mach64, addr & 0x3ff, &ret))
            return ret;
        if (!(addr & 0x400)) {
            mach64_log("mach64_ext_readl: addr=%04x\n", addr);
            ret = mach64_ext_readw(addr, priv);
            ret |= mach64_ext_readw(addr + 2, priv) << 16;
        } else
            switch (addr & 0x3fc) {
            case 0x18:
                    ret = mach64_crtc_int_cntl_read(mach64);
                    break;
            case 0xb4:
                    ret = (mach64->bank_w[0] >> 15) | ((mach64->bank_w[1] >> 15) << 16);
                    break;
            case 0xb8:
                    ret = (mach64->bank_r[0] >> 15) | ((mach64->bank_r[1] >> 15) << 16);
                    break;
            default:
                    ret = mach64_ext_readw(addr, priv);
                    ret |= mach64_ext_readw(addr + 2, priv) << 16;
                    break;
            }
        if ((addr & 0x3fc) != 0x018)
            mach64_log("mach64_ext_readl : addr %08X ret %08X\n", addr, ret);
    }
    return ret;
}

void
mach64_ext_writeb(uint32_t addr, uint8_t val, void *priv)
{
    mach64_t *mach64 = (mach64_t *) priv;
    svga_t   *svga   = &mach64->svga;


    if ((addr >= 0x000a0000) && (addr < 0x000bf800))
        svga->mapping.write_b(addr, val, svga->mapping.priv);
    else if ((addr < 0x000a0000) || ((addr >= 0x000bf800) && (addr <= 0x000bffff)) || (addr >= 0x00100000)) {
        mach64_log("mach64_ext_writeb : addr %08X val %02X\n", addr, val);

        if ((mach64->type == MACH64_GTB) && ((addr & 0x700) == 0x400) && mach64_gtb_writeb(mach64, addr, val))
            return;
        if (mach64_has_busmaster(mach64) && !(addr & 0x400) && mach64_ragepro_blk1_write(mach64, addr & 0x3ff, val, 1))
            return;
        if (!(addr & 0x400) && mach64_is_vt(mach64)) {
            const int      reg   = (addr & 0x3ff) >> 2;
            const int      shift = (addr & 3) * 8;
            const uint32_t m     = mach64_vt_blk1_mask(mach64, reg);

            val = (val & (m >> shift)) & 0xff;
            mach64->vt_blk1[reg] = (mach64->vt_blk1[reg] & ~(0xffu << shift)) | ((uint32_t) val << shift);
        }
        if (!(addr & 0x400)) {
            if ((mach64->type >= MACH64_GTB) && ((addr & 0x3ff) >= 0x40) && ((addr & 0x3ff) < 0x90))
                WRITE8(addr, mach64->gtb_capture[((addr & 0x3ff) - 0x40) >> 2], val);
            switch (addr & 0x3ff) {
                case 0x00 ... 0x03:
                    WRITE8(addr, mach64->overlay_y_x_start, val);
                    break;
                case 0x04 ... 0x07:
                    WRITE8(addr, mach64->overlay_y_x_end, val);
                    break;
                case 0x08 ... 0x0b:
                    WRITE8(addr, mach64->overlay_video_key_clr, val);
                    break;
                case 0x0c ... 0x0f:
                    WRITE8(addr, mach64->overlay_video_key_msk, val);
                    break;
                case 0x10 ... 0x13:
                    WRITE8(addr, mach64->overlay_graphics_key_clr, val);
                    break;
                case 0x14 ... 0x17:
                    WRITE8(addr, mach64->overlay_graphics_key_msk, val);
                    break;
                case 0x18 ... 0x1b:
                    WRITE8(addr, mach64->overlay_key_cntl, val);
                    break;
                case 0x20 ... 0x23:
                    WRITE8(addr, mach64->overlay_scale_inc, val);
                    break;
                case 0x24 ... 0x27:
                    WRITE8(addr, mach64->overlay_scale_cntl, val);
                    break;
                case 0x28 ... 0x2b:
                    WRITE8(addr, mach64->scaler_height_width, val);
                    break;
                case 0x34 ... 0x37:
                    WRITE8(addr, mach64->scaler_buf_offset[0], val);
                    break;
                case 0x38 ... 0x3b: // optimise
                    WRITE8(addr, mach64->scaler_buf_offset[1], val);
                    break;
                case 0x3c ... 0x3f:
                    WRITE8(addr, mach64->scaler_buf_pitch, val);
                    break;
                case 0x4a:
                    mach64->scaler_format = val & 0xf;
                    break;
                case 0x4b:
                    mach64->scaler_yuv_aper = val;
                    break;
                case 0x58 ... 0x5b:
                    WRITE8(addr, mach64->overlay_exclusive_horz, val);
                    break;
                case 0x5c ... 0x5f:
                    WRITE8(addr, mach64->overlay_exclusive_vert, val);
                    break;
                case 0x80 ... 0x83:
                    WRITE8(addr, mach64->buf_offset[0], val);
                    break;
                case 0x8c ... 0x8f:
                    WRITE8(addr, mach64->buf_pitch[0], val);
                    break;
                case 0x98 ... 0x9b:
                    WRITE8(addr, mach64->buf_offset[1], val);
                    break;
                case 0xa4 ... 0xa7:
                    WRITE8(addr, mach64->buf_pitch[1], val);
                    break;
                default:
                    break;
            }

            mach64_log("mach64_ext_writeb: addr=%04x val=%02x\n", addr, val);
        } else if (addr & 0x300) {
            mach64_queue(mach64, addr & 0x3ff, val, FIFO_WRITE_BYTE);
        } else {
            mach64_log("mach64_ext_writeb: addr=%04x val=%02x\n", addr & 0x3ff, val);
            switch (addr & 0x3ff) {
                case 0x00 ... 0x03:
                    WRITE8(addr, mach64->crtc_h_total_disp, val);
                    svga_recalctimings(&mach64->svga);
                    svga->fullchange = svga->monitor->mon_changeframecount;
                    break;
                case 0x04 ... 0x07:
                    WRITE8(addr, mach64->crtc_h_sync_strt_wid, val);
                    svga_recalctimings(&mach64->svga);
                    svga->fullchange = svga->monitor->mon_changeframecount;
                    break;
                case 0x08 ... 0x0b:
                    WRITE8(addr, mach64->crtc_v_total_disp, val);
                    svga_recalctimings(&mach64->svga);
                    svga->fullchange = svga->monitor->mon_changeframecount;
                    break;
                case 0x0c ... 0x0f:
                    WRITE8(addr, mach64->crtc_v_sync_strt_wid, val);
                    svga_recalctimings(&mach64->svga);
                    svga->fullchange = svga->monitor->mon_changeframecount;
                    break;
                case 0x10 ... 0x11:
                    WRITE8(addr, mach64->crtc_vline, val); /* CRTC_VLINE */
                    mach64->crtc_vline &= 0x7ff;
                    break;
                case 0x14 ... 0x17:
                    WRITE8(addr, mach64->crtc_off_pitch, val);
                    svga_recalctimings(&mach64->svga);
                    svga->fullchange = svga->monitor->mon_changeframecount;
                    break;
                case 0x18 ... 0x1b: {
                    const uint32_t en   = mach64_crtc_int_en(mach64);
                    const uint32_t lane = 0xffu << ((addr & 3) * 8);
                    const uint32_t v    = (uint32_t) val << ((addr & 3) * 8);

                    mach64->crtc_int_cntl = (mach64->crtc_int_cntl & ~(en & lane)) | (v & en);
                    mach64->crtc_int_cntl &= ~(v & (en << 1)); /* the acknowledges */
                    if (mach64->ragepro)
                        mach64->crtc_int_cntl &= ~(v & 0x80000000); /* CRTC_VBLANK_BIT2_INT */
                    mach64_update_irqs(mach64);
                    break;
                }
                case 0x1c ... 0x1f:
                    WRITE8(addr, mach64->crtc_gen_cntl, val);
                    /* The CPU reaches memory linearly, without the VGA's planes,
                       under the accelerator CRTC (CRTC_EXT_DISP_EN and CRTC_EN,
                       bits 24 and 25) and, from the CT, under VGA_ATI_LINEAR (bit
                       27, "linear addressing through VGA aperture"; the GX's
                       register ends at bit 25, RRG 3-17, VT/RAGE RRG 4-28). The
                       SVGA core's fast write path depends on it too. */
                    svga->fb_only = (((mach64->crtc_gen_cntl >> 24) & 3) == 3) ||
                                    ((mach64->type != MACH64_GX) && (mach64->crtc_gen_cntl & (1u << 27)));
                    svga->fast    = (svga->gdcreg[8] == 0xff && !(svga->gdcreg[3] & 0x18) && !svga->gdcreg[1]) &&
                                    ((svga->chain4 && (svga->packed_chain4 || svga->force_old_addr)) || svga->fb_only) &&
                                    !(svga->adv_flags & FLAG_ADDR_BY8);
                    mach64_update_dpms(mach64);
                    mach64_update_irqs(mach64);
                    svga_recalctimings(&mach64->svga);
                    svga->fullchange = svga->monitor->mon_changeframecount;
                    break;
                case 0x20 ... 0x23:
                    WRITE8(addr, mach64->dsp_config, val);
                    break;
                case 0x24 ... 0x27:
                    WRITE8(addr, mach64->dsp_on_off, val);
                    break;
                case 0x4c ... 0x4f:
                    WRITE8(addr, mach64->vga_dsp_config, val);
                    break;
                case 0x50 ... 0x53:
                    WRITE8(addr, mach64->vga_dsp_on_off, val);
                    break;
                case 0x40 ... 0x43:
                    WRITE8(addr, mach64->ovr_clr, val);
                    mach64_update_overscan(mach64);
                    break;
                case 0x44 ... 0x47:
                    WRITE8(addr, mach64->ovr_wid_left_right, val);
                    svga_recalctimings(svga);
                    break;
                case 0x48 ... 0x4b:
                    WRITE8(addr, mach64->ovr_wid_top_bottom, val);
                    svga_recalctimings(svga);
                    break;
                case 0x60 ... 0x63:
                    WRITE8(addr, mach64->cur_clr0, val);
                    break;
                case 0x64 ... 0x67:
                    WRITE8(addr, mach64->cur_clr1, val);
                    break;
                case 0x68 ... 0x6b:
                    WRITE8(addr, mach64->cur_offset, val);
                    if (mach64->type == MACH64_GX)
                        svga->dac_hwcursor.addr = (mach64->cur_offset & 0xfffff) << 3;
                    else
                        svga->hwcursor.addr = (mach64->cur_offset & 0xfffff) << 3;
                    break;
                case 0x6c ... 0x6f:
                    WRITE8(addr, mach64->cur_horz_vert_posn, val);
                    if (mach64->type == MACH64_GX) {
                        svga->dac_hwcursor.x = mach64->cur_horz_vert_posn & 0x7ff;
                        svga->dac_hwcursor.y = (mach64->cur_horz_vert_posn >> 16) & 0x7ff;
                    } else {
                        svga->hwcursor.x = mach64->cur_horz_vert_posn & 0x7ff;
                        svga->hwcursor.y = (mach64->cur_horz_vert_posn >> 16) & 0x7ff;
                    }
                    break;
                case 0x70 ... 0x73:
                    WRITE8(addr, mach64->cur_horz_vert_off, val);
                    if (mach64->type == MACH64_GX) {
                        svga->dac_hwcursor.xoff = mach64->cur_horz_vert_off & 0x3f;
                        svga->dac_hwcursor.yoff = (mach64->cur_horz_vert_off >> 16) & 0x3f;
                    } else {
                        svga->hwcursor.xoff = mach64->cur_horz_vert_off & 0x3f;
                        svga->hwcursor.yoff = (mach64->cur_horz_vert_off >> 16) & 0x3f;
                    }
                    break;
                case 0x7c ... 0x7f:
                    /* GP_IO_CNTL: GP_IO_EN (31), GP_IO_MODE (3:0) (VT/RAGE
                       RRG 4-3). */
                    if (mach64_is_vt(mach64)) {
                        WRITE8(addr, mach64->gp_io_cntl, val);
                        mach64->gp_io_cntl &= 0x8000000f;
                    }
                    break;
                case 0x78 ... 0x7b:
                    if (mach64_is_vt(mach64))
                        WRITE8(addr, mach64->gp_io, val); /* GP_IO (VT/RAGE RRG 4-4) */
                    if (mach64->type == MACH64_VT3) {
                        WRITE8(addr, mach64->gp_io, val);
                        {
                            i2c_gpio_set(mach64->i2c_tv, !!(mach64->gp_io & (1 << 11)) || !(mach64->gp_io & (1 << (11 + 16))), !!(mach64->gp_io & (1 << 4)) || !(mach64->gp_io & (1 << (4 + 16))));
                            i2c_gpio_set(mach64->i2c, !!(mach64->gp_io & (1 << 13)) || !(mach64->gp_io & (1 << (13 + 16))), !!(mach64->gp_io & (1 << 12)) || !(mach64->gp_io & (1 << (12 + 16))));
                        }
                    }
                    break;
                case 0x80 ... 0x83:
                    WRITE8(addr, mach64->scratch_reg0, val);
                    break;
                case 0x84 ... 0x87:
                    WRITE8(addr, mach64->scratch_reg1, val);
                    break;
                case 0x90 ... 0x93:
                    WRITE8(addr, mach64->clock_cntl, val);
                    /* CLOCK_SEL, CLOCK_DIV and CLOCK_STROBE are all byte 0
                       (RRG 3-4): the other lanes would select clock 0. */
                    if (mach64->type == MACH64_GX) {
                        if ((addr & 3) == 0)
                            ics2595_write(svga->clock_gen, val & 0x40, val & 0xf);
                    } else {
                        pll_write(mach64, addr, val);
                        ics2595_setclock(svga->clock_gen, mach64->pll_freq[mach64->clock_cntl & 3]);
                    }
                    svga_recalctimings(&mach64->svga);
                    break;
                case 0xb0 ... 0xb3:
                    WRITE8(addr, mach64->mem_cntl, val);
                    break;
                    // optimise
                case 0xb4:
                    mach64->bank_w[0] = (val & 0xff) << 15; /* 8-bit page: 32K pages over 8M (RRG 3-70) */
                    mach64_log("mach64 : write bank A0000-A7FFF set to %08X\n", mach64->bank_w[0]);
                    break;
                case 0xb6:
                    mach64->bank_w[1] = (val & 0xff) << 15;
                    mach64_log("mach64 : write bank A8000-AFFFF set to %08X\n", mach64->bank_w[1]);
                    break;
                case 0xb8:
                    mach64->bank_r[0] = (val & 0xff) << 15;
                    mach64_log("mach64 :  read bank A0000-A7FFF set to %08X\n", mach64->bank_r[0]);
                    break;
                case 0xba:
                    mach64->bank_r[1] = (val & 0xff) << 15;
                    mach64_log("mach64 :  read bank A8000-AFFFF set to %08X\n", mach64->bank_r[1]);
                    break;
                case 0xc0 ... 0xc3:
                    if (mach64->type == MACH64_GX)
                        ati68860_ramdac_out((addr & 3) | ((mach64->dac_cntl & 3) << 2), val, 0, svga->ramdac, svga);
                    else {
                        uint16_t port_list[4] = { 0x3c8, 0x3c9, 0x3c6, 0x3c7 };
                        svga_out(port_list[addr & 3], val, svga);
                    }
                    break;
                case 0xc4 ... 0xc7:
                    {
                        const uint32_t type = mach64->dac_cntl & (7u << 16);

                        WRITE8(addr, mach64->dac_cntl, val);
                        /* DAC_TYPE (18:16) can be overwritten only on the GX and
                           CX (VT RRG 4-41). On the VT the read/write fields are
                           31, 29:24, 15:13, 8, 3 and 2, DAC_CMP_OUTPUT (7) is
                           read-only and the rest reserved (4-40). */
                        if (mach64_is_vt(mach64))
                            mach64->dac_cntl &= 0xbf00e10c;
                        if (mach64->type != MACH64_GX)
                            mach64->dac_cntl = (mach64->dac_cntl & ~(7u << 16)) | type;
                    }
                    mach64_log("Ext RAMDAC TYPE write=%x, bit set=%03x.\n", addr & 0x3ff, mach64->dac_cntl & 0x100);
                    if ((addr & 3) >= 1) {
                        svga_set_ramdac_type(svga, !!(mach64->dac_cntl & 0x100));
                        if (mach64->type == MACH64_GX)
                            ati68860_set_ramdac_type(svga->ramdac, !!(mach64->dac_cntl & 0x100));
                    }
                    if ((mach64->type != MACH64_GTB) && (mach64->type != MACH64_VT3))
                        i2c_gpio_set(mach64->i2c, !(mach64->dac_cntl & 0x20000000) || (mach64->dac_cntl & 0x04000000), !(mach64->dac_cntl & 0x10000000) || (mach64->dac_cntl & 0x02000000));
                    break;
                case 0xa0 ... 0xa3:
                    /* BUS_CNTL (RRG 3-2): bits 21 and 23 read as the FIFO and
                       host data error interrupts, which nothing raises here,
                       and a write to them acknowledges. */
                    {
                        uint32_t old = mach64->bus_cntl;

                        WRITE8(addr, mach64->bus_cntl, val);
                        mach64->bus_cntl &= ~((1u << 21) | (1u << 23));
                        mach64_update_irqs(mach64);
                        if ((mach64->bus_cntl ^ old) & (1u << 12))
                            mach64_update_rom(mach64); /* BUS_ROM_DIS */
                        if ((mach64->type >= MACH64_VT) && ((mach64->bus_cntl ^ old) & (1u << 27)))
                            mach64_updatemapping(mach64); /* BUS_EXT_REG_EN */
                    }
                    break;
                case 0xe8 ... 0xeb:
                    break; /* CONFIG_STAT1 is read-only */
                case 0xec ... 0xfb:
                    if (mach64->type >= MACH64_VT)
                        mach64_mpp_writeb(mach64, addr, val);
                    break;
                case 0xd0 ... 0xd3:
                    /* GEN_GUI_EN (bit 8): "0 = Resets draw engine" (RRG 3-57). */
                    if (((addr & 3) == 1) && (mach64->gen_test_cntl & 0x100) && !(val & 0x01))
                        mach64_reset_engine(mach64);
                    WRITE8(addr, mach64->gen_test_cntl, val);
                    if ((mach64->type >= MACH64_VT) && !mach64_pll_test_mode(mach64))
                        mach64->pll_regs[PLL_TEST_CNTL] = 0;
                    /* GEN_EE_CHIP_SEL (bit 2) is the EEPROM's chip select and
                       GEN_EE_CLOCK (bit 1) its clock; the part sees either only
                       while GEN_EE_EN (bit 4) enables the interface, its pins
                       being shared with the display (Register Reference Guide,
                       GEN_TEST_CNTL). Bit 4 was taken for the chip select. */
                    {
                        int ee_en = !!(mach64->gen_test_cntl & 0x10);

                        ati_eeprom_write(&mach64->eeprom, ee_en && (mach64->gen_test_cntl & 0x04),
                                         ee_en && (mach64->gen_test_cntl & 0x02), mach64->gen_test_cntl & 0x01);
                    }
                    mach64->gen_test_cntl  = (mach64->gen_test_cntl & ~8) | (ati_eeprom_read(&mach64->eeprom) ? 8 : 0);
                    if (mach64->type == MACH64_GX)
                        svga->dac_hwcursor.ena = !!(mach64->gen_test_cntl & 0x80);
                    else
                        svga->hwcursor.ena = !!(mach64->gen_test_cntl & 0x80);
                    break;
                case 0xdc ... 0xdf:
                    if (mach64->type == MACH64_GX)
                        break; /* no memory mapped alias on the GX (RRG 1-3) */
                    {
                        uint32_t old = mach64->config_cntl;

                        WRITE8(addr, mach64->config_cntl, val);
                        if (mach64->config_cntl != old)
                            mach64_updatemapping(mach64);
                    }
                    break;
                case 0xe4 ... 0xe7:
                    if (mach64->type != MACH64_GX)
                        WRITE8(addr, mach64->config_stat0, val);
                    break;
                default:
                    break;
            }
        }
    }
}

void
mach64_ext_writew(uint32_t addr, uint16_t val, void *priv)
{
    mach64_t *mach64 = (mach64_t *) priv;
    svga_t   *svga   = &mach64->svga;

    if ((addr >= 0x000a0000) && (addr < 0x000bf800))
        svga->mapping.write_w(addr, val, svga->mapping.priv);
    else if ((addr < 0x000a0000) || ((addr >= 0x000bf800) && (addr <= 0x000bffff)) || (addr >= 0x00100000)) {
        mach64_log("mach64_ext_writew : addr %08X val %04X\n", addr, val);
        if (mach64_has_busmaster(mach64) && !(addr & 0x400) && ((addr & 3) <= 2) && mach64_ragepro_blk1_write(mach64, addr & 0x3ff, val, 2))
            return;
        if (!(addr & 0x400)) {
            mach64_log("mach64_ext_writew: addr=%04x val=%04x\n", addr, val);
            mach64_ext_writeb(addr, val, priv);
            mach64_ext_writeb(addr + 1, val >> 8, priv);
        } else if (addr & 0x300) {
            mach64_queue(mach64, addr & 0x3fe, val, FIFO_WRITE_WORD);
        } else {
            switch (addr & 0x3fe) {
                case 0xb4:
                case 0xb6:
                    mach64->bank_w[(addr & 2) >> 1] = (val & 0xff) << 15;
                    break;
                case 0xb8:
                case 0xba:
                    mach64->bank_r[(addr & 2) >> 1] = (val & 0xff) << 15;
                    break;
                default:
                    mach64_ext_writeb(addr, val, priv);
                    mach64_ext_writeb(addr + 1, val >> 8, priv);
                    break;
            }
        }
    }
}
void
mach64_ext_writel(uint32_t addr, uint32_t val, void *priv)
{
    mach64_t *mach64 = (mach64_t *) priv;
    svga_t   *svga   = &mach64->svga;

    if ((addr >= 0x000a0000) && (addr < 0x000bf800))
        svga->mapping.write_l(addr, val, svga->mapping.priv);
    else if ((addr < 0x000a0000) || ((addr >= 0x000bf800) && (addr <= 0x000bffff)) || (addr >= 0x00100000)) {
        if ((addr & 0x3c0) != 0x200)
            mach64_log("mach64_ext_writel : addr %08X val %08X\n", addr, val);
        if (mach64_has_busmaster(mach64) && !(addr & 0x400) && !(addr & 3) && mach64_ragepro_blk1_write(mach64, addr & 0x3ff, val, 4))
            return;
        if (!(addr & 0x400)) {
            mach64_log("mach64_ext_writel: addr=%04x val=%08x\n", addr, val);

            mach64_ext_writew(addr, val, priv);
            mach64_ext_writew(addr + 2, val >> 16, priv);
        } else if (addr & 0x300) {
            mach64_queue(mach64, addr & 0x3fc, val, FIFO_WRITE_DWORD);
        } else {
            switch (addr & 0x3fc) {
                case 0xb4:
                    mach64->bank_w[0] = (val & 0xff) << 15;
                    mach64->bank_w[1] = ((val >> 16) & 0xff) << 15;
                    break;
                case 0xb8:
                    mach64->bank_r[0] = (val & 0xff) << 15;
                    mach64->bank_r[1] = ((val >> 16) & 0xff) << 15;
                    break;
                default:
                    mach64_ext_writew(addr, val, priv);
                    mach64_ext_writew(addr + 2, val >> 16, priv);
                    break;
            }
        }
    }
}

uint8_t
mach64_ext_inb(uint16_t port, void *priv)
{
    mach64_t *mach64 = (mach64_t *) priv;
    svga_t   *svga   = &mach64->svga;
    uint8_t   ret    = 0x00; // default value based on invaid port

    // Code is written with the assumption that IO_BASE = 2cc. so we can rewrite it liek this
    /* io_base is the PCI 40h select, 0-2; the decode below is for 2ECh. */
    if (mach64->io_base == 1)
        port += MACH64_IO_BASE_2EC - MACH64_IO_BASE_1CC;
    else if (mach64->io_base == 2)
        port += MACH64_IO_BASE_2EC - MACH64_IO_BASE_1C8;

    uint8_t port_high = (port >> 8) & 0xFE; // we only care about the upper 5 bits
    uint8_t port_low = port & 0xFF;

    uint8_t lane = port & 3;

    // the value to or the final address for write into space
    uint8_t addr_or_value = 0;
    // we only care about (ec...ef)
    if ((port_low >= 0xEC) && (port_low <= 0xEF))
    {
        // exclude everything we don't want
        switch (port_high)
        {
            // some special cases
            case 0x56: // 56ec-56ef
            case 0x5a: // 5aec-5aef

                addr_or_value = 0xb4;

                if (port_high == 0x5a)
                    addr_or_value = 0xb8;

                if (port_low == 0xEC)
                    ret = mach64_ext_readb(0x400 | addr_or_value, priv);
                else if (port_low == 0xEE)
                    ret = mach64_ext_readb(0x400 | addr_or_value | 2, priv); /* WPS1 / RPS1 */
                break;
            case 0x5e: // 5eec-5eef
                if (mach64->type == MACH64_GX)
                    ret = ati68860_ramdac_in((lane) | ((mach64->dac_cntl & 3) << 2), 0, mach64->svga.ramdac, &mach64->svga);
                else {
                    uint16_t port_list[4] = { 0x3c8, 0x3c9, 0x3c6, 0x3c7 };
                    ret = svga_in(port_list[lane], svga);
                }
                break;
            case 0x6a: // 6eec-6eef
                mach64_sync_ap_loc(mach64);
                READ8(port, mach64->config_cntl);
                break;
            default:  // general case
                // there must be a more rational rule here
                if (port_high <= 0x1E)
                    addr_or_value = port_high - 2;
                else if ((port_high >= 0x22) && (port_high <= 0x2A))
                    addr_or_value = port_high + 0x1E; // 0x40 - 0x48
                else if ((port_high >= 0x2E) && (port_high <= 0x3E))
                    addr_or_value = port_high + 0x32;
                else if ((port_high >= 0x42) && (port_high <= 0x46))
                    addr_or_value = port_high + 0x3E;
                else if (port_high == 0x4A)
                    addr_or_value = 0x90;
                else if (port_high == 0x52)
                    addr_or_value = 0xb0;
                else if (port_high == 0x62)
                    addr_or_value = 0xc4;
                else if (port_high == 0x66)
                    addr_or_value = 0xd0;
                else if ((port_high >= 0x6e) && (port_high <= 0x72))
                    addr_or_value = port_high + 0x72;
                else if (port_high == 0x7e)
                    addr_or_value = 0x00; // must be 0
                /* BUS_CNTL is I/O select 13h (4EECh) and CONFIG_STAT1 1Dh
                   (76ECh); select 1Eh (7AECh) is no register (RRG 2-6) but
                   on the GT-B, where it is GP_IO as in the VT/RAGE RRG
                   (4-4). All three fell through to CRTC_H_TOTAL_DISP. */
                else if (port_high == 0x4E)
                    addr_or_value = 0xa0;
                else if (port_high == 0x76)
                    addr_or_value = 0xe8;
                else if (port_high == 0x7A) {
                    if (mach64->type != MACH64_GTB)
                        break;
                    addr_or_value = 0x78;
                }

                ret = mach64_ext_readb(0x400 | addr_or_value | (lane), priv);
                break;
        }
    }

    mach64_log("mach64_ext_inb : port %04X ret %02X\n", port, ret);
    return ret;
}
uint16_t
mach64_ext_inw(uint16_t port, void *priv)
{
    uint16_t ret;

    ret = mach64_ext_inb(port, priv);
    ret |= (mach64_ext_inb(port + 1, priv) << 8);

    mach64_log("mach64_ext_inw : port %04X ret %04X\n", port, ret);
    return ret;
}

uint32_t
mach64_ext_inl(uint16_t port, void *priv)
{
    uint32_t ret;

    ret = mach64_ext_inw(port, priv);
    ret |= (mach64_ext_inw(port + 2, priv) << 16);

    mach64_log("mach64_ext_inl : port %04X ret %08X\n", port, ret);
    return ret;
}

void
mach64_ext_outb(uint16_t port, uint8_t val, void *priv)
{
    mach64_t *mach64 = (mach64_t *) priv;
    svga_t *svga = &mach64->svga;

    // Code is written with the assumption that IO_BASE = 2cc. so we can rewrite it for other I/O bases like this
    /* io_base is the PCI 40h select, 0-2; the decode below is for 2ECh. */
    if (mach64->io_base == 1)
        port += MACH64_IO_BASE_2EC - MACH64_IO_BASE_1CC;
    else if (mach64->io_base == 2)
        port += MACH64_IO_BASE_2EC - MACH64_IO_BASE_1C8;

    uint8_t port_high = (port >> 8) & 0xFE; // we only care about the upper 5 bits
    uint8_t port_low = port & 0xFF;

    // the value to or the final address for write into

    uint8_t addr_or_value = 0;

    // we only care about (ec...ef)
    if ((port_low >= 0xEC) && (port_low <= 0xEF))
    {
        switch (port_high)
        {
             case 0x56: // 56ec-56ef
                mach64_log("BankWrite portlow=%02x, val=%02x.\n", port_low, val);
                if (port_low == 0xEC)
                    mach64_ext_writeb(0x400 | 0xb4, val, priv);
                else if (port_low == 0xEE)
                    mach64_ext_writeb(0x400 | 0xb6, val, priv);
                break;
            case 0x5a: // 5aec-5aef
                mach64_log("BankRead portlow=%02x, val=%02x.\n", port_low, val);
                if (port_low == 0xEC)
                    mach64_ext_writeb(0x400 | 0xb8, val, priv);
                else if (port_low == 0xEE)
                    mach64_ext_writeb(0x400 | 0xba, val, priv);
                break;
            case 0x5e: // 5eec-5eef
                if (mach64->type == MACH64_GX)
                    ati68860_ramdac_out((port & 3) | ((mach64->dac_cntl & 3) << 2), val, 0, svga->ramdac, svga);
                else {
                    uint16_t port_list[4] = { 0x3c8, 0x3c9, 0x3c6, 0x3c7 };
                    svga_out(port_list[port & 3], val, svga);
                }
                break;
            case 0x6a: { // 6eec-6eef
                /* Rebuilding the memory map flushes the processor's caches:
                   only when the apertures actually move. */
                uint32_t old = mach64->config_cntl;

                WRITE8(port, mach64->config_cntl, val);
                if (!mach64->pci)
                    mach64->linear_base = (mach64->config_cntl & 0x3ff0) << 18;

                if (mach64->config_cntl != old)
                    mach64_updatemapping(mach64);
                break;
            }
            default:

                 // there must be a more rational rule here
                if (port_high <= 0x1E)
                    addr_or_value = port_high - 2;
                else if ((port_high >= 0x22) && (port_high <= 0x2A))
                    addr_or_value = port_high + 0x1E; // 0x40 - 0x48
                else if ((port_high >= 0x2E) && (port_high <= 0x3E))
                    addr_or_value = port_high + 0x32;
                else if ((port_high >= 0x42) && (port_high <= 0x46))
                    addr_or_value = port_high + 0x3E;
                else if (port_high == 0x4A)
                    addr_or_value = 0x90;
                else if (port_high == 0x52)
                    addr_or_value = 0xb0;
                else if (port_high == 0x62)
                    addr_or_value = 0xc4;
                else if (port_high == 0x66)
                    addr_or_value = 0xd0;
                else if ((port_high >= 0x6e) && (port_high <= 0x72))
                    addr_or_value = port_high + 0x72;
                else if (port_high == 0x7e)
                    addr_or_value = 0x00; // must be 0
                /* BUS_CNTL (13h, 4EECh), CONFIG_STAT1 (1Dh, 76ECh), and 1Eh
                   (7AECh), which is no register (RRG 2-6) but the GT-B's
                   GP_IO (VT/RAGE RRG 4-4). */
                else if (port_high == 0x4E)
                    addr_or_value = 0xa0;
                else if (port_high == 0x76)
                    addr_or_value = 0xe8;
                else if (port_high == 0x7A) {
                    if (mach64->type != MACH64_GTB)
                        break;
                    addr_or_value = 0x78;
                }

                mach64_ext_writeb(0x400 | addr_or_value | (port & 3), val, priv);

                break;
        }
    }

    mach64_log("mach64_ext_outb : port %04X val %02X\n", port, val);
}
void
mach64_ext_outw(uint16_t port, uint16_t val, void *priv)
{
    mach64_log("mach64_ext_outw : port %04X val %04X\n", port, val);
    mach64_ext_outb(port, val, priv);
    mach64_ext_outb(port + 1, val >> 8, priv);
}
void
mach64_ext_outl(uint16_t port, uint32_t val, void *priv)
{
    mach64_log("mach64_ext_outl : port %04X val %08X\n", port, val);
    mach64_ext_outw(port, val, priv);
    mach64_ext_outw(port + 2, val >> 16, priv);
}

/* Block I/O: the 256 bytes of block 0 at the PCI BAR, which places them on
   any 256-byte boundary. */
static uint8_t
mach64_block_inb(uint16_t port, void *priv)
{
    mach64_t *mach64 = (mach64_t *) priv;
    uint8_t   ret;

    ret = mach64_ext_readb(0x400 | (port & 0xff), mach64);
    mach64_log("mach64_block_inb : port %04X ret %02X\n", port, ret);
    return ret;
}
static uint16_t
mach64_block_inw(uint16_t port, void *priv)
{
    mach64_t *mach64 = (mach64_t *) priv;
    uint16_t  ret;

    ret = mach64_ext_readw(0x400 | (port & 0xff), mach64);
    mach64_log("mach64_block_inw : port %04X ret %04X\n", port, ret);
    return ret;
}
static uint32_t
mach64_block_inl(uint16_t port, void *priv)
{
    mach64_t *mach64 = (mach64_t *) priv;
    uint32_t  ret;

    ret = mach64_ext_readl(0x400 | (port & 0xff), mach64);
    mach64_log("mach64_block_inl : port %04X ret %08X\n", port, ret);
    return ret;
}

static void
mach64_block_outb(uint16_t port, uint8_t val, void *priv)
{
    mach64_t *mach64 = (mach64_t *) priv;

    mach64_log("mach64_block_outb : port %04X val %02X\n ", port, val);
    mach64_ext_writeb(0x400 | (port & 0xff), val, mach64);
}
static void
mach64_block_outw(uint16_t port, uint16_t val, void *priv)
{
    mach64_t *mach64 = (mach64_t *) priv;

    mach64_log("mach64_block_outw : port %04X val %04X\n ", port, val);
    mach64_ext_writew(0x400 | (port & 0xff), val, mach64);
}
static void
mach64_block_outl(uint16_t port, uint32_t val, void *priv)
{
    mach64_t *mach64 = (mach64_t *) priv;

    mach64_log("mach64_block_outl : port %04X val %08X\n ", port, val);
    mach64_ext_writel(0x400 | (port & 0xff), val, mach64);
}

static uint32_t
mach64_decode_addr(mach64_t *mach64, uint32_t addr, int write)
{
    const svga_t * svga            = &mach64->svga;
    const int      memory_map_mode = (svga->gdcreg[6] >> 2) & 3;
    uint32_t       page;

    addr &= 0x1ffff;

    switch (memory_map_mode) {
        case 0:
            break;
        case 1:
            if (addr >= 0x10000)
                return 0xffffffff;
            break;
        case 2:
            addr -= 0x10000;
            if (addr >= 0x8000)
                return 0xffffffff;
            break;
        default:
        case 3:
            addr -= 0x18000;
            if (addr >= 0x8000)
                return 0xffffffff;
            break;
    }

    /* MEM_VGA_WP_SEL and MEM_VGA_RP_SEL point into video memory in 32K pages
       (RRG 3-70, VT/RAGE RRG 4-12), while the offset in the window is a CPU
       address that the SVGA core spreads over the four planes in the planar
       and odd/even modes. There a page is a quarter of the CPU address: the
       VT BIOS's VESA window call pages 64K of those modes as bank * 8 and
       bank * 8 + 4 (113-34004-104, C000:467C). With the CPU reaching memory
       linearly (fb_only: the accelerator CRTC or VGA_ATI_LINEAR) it pages
       them as bank * 2 and bank * 2 + 1, the choice it makes on
       VGA_ATI_LINEAR (C000:463B). */
    page = write ? mach64->bank_w[(addr >> 15) & 1] : mach64->bank_r[(addr >> 15) & 1];
    if (!svga->chain4 && !svga->fb_only)
        page >>= 2;

    return (addr & 0x7fff) + page;
}

/* MEM_BNDRY_EN (MEM_CNTL bit 18): the VGA apertures, the standard one and
   the two small ones, reach only the memory below MEM_BNDRY; the linear
   aperture is not affected (Programmer's Guide 2-18, 2-65). An address
   past the end of video memory is one svga drops. */
static uint32_t
mach64_vga_translate(uint32_t addr, void *priv)
{
    const svga_t   *svga   = (svga_t *) priv;
    const mach64_t *mach64 = (mach64_t *) svga->priv;

    if (mach64_mem_bndry_en(mach64) && (addr >= mach64_mem_bndry(mach64)))
        return 0xffffffff;
    return addr;
}

void
mach64_write(uint32_t addr, uint8_t val, void *priv)
{
    mach64_t *mach64 = (mach64_t *) priv;
    svga_t   *svga   = &mach64->svga;
    addr = mach64_decode_addr(mach64, addr, 1);
    /* Bytes take the fast path as words and dwords do (see
       mach64_vga_write()). */
    if (addr != 0xffffffff)
        svga_writeb_linear(addr, val, svga);
}
void
mach64_writew(uint32_t addr, uint16_t val, void *priv)
{
    mach64_t *mach64 = (mach64_t *) priv;
    svga_t   *svga   = &mach64->svga;
    addr = mach64_decode_addr(mach64, addr, 1);
    if (addr != 0xffffffff)
        svga_writew_linear(addr, val, svga);
}
void
mach64_writel(uint32_t addr, uint32_t val, void *priv)
{
    mach64_t *mach64 = (mach64_t *) priv;
    svga_t   *svga   = &mach64->svga;
    addr = mach64_decode_addr(mach64, addr, 1);
    if (addr != 0xffffffff)
        svga_writel_linear(addr, val, svga);
}

uint8_t
mach64_read(uint32_t addr, void *priv)
{
    mach64_t *mach64 = (mach64_t *) priv;
    svga_t   *svga   = &mach64->svga;
    uint8_t   ret    = 0xff;
    addr = mach64_decode_addr(mach64, addr, 0);
    if (addr != 0xffffffff)
        ret  = svga_read_linear(addr, svga);
    return ret;
}
/* For the memory viewer: the byte mach64_read() returns, without its side
   effects. */
uint8_t *
mach64_debug_ptr(uint32_t addr, int write, void *priv)
{
    mach64_t *mach64 = (mach64_t *) priv;

    addr = mach64_decode_addr(mach64, addr, 0);
    if (addr == 0xffffffff)
        return NULL;
    return svga_debug_ptr_common(addr, 1, write, &mach64->svga);
}
uint16_t
mach64_readw(uint32_t addr, void *priv)
{
    mach64_t *mach64 = (mach64_t *) priv;
    svga_t   *svga   = &mach64->svga;
    uint16_t  ret    = 0xffff;
    addr = mach64_decode_addr(mach64, addr, 0);
    if (addr != 0xffffffff)
        ret  = svga_readw_linear(addr, svga);
    return ret;
}
uint32_t
mach64_readl(uint32_t addr, void *priv)
{
    mach64_t *mach64 = (mach64_t *) priv;
    svga_t   *svga   = &mach64->svga;
    uint32_t  ret    = 0xffffffff;
    addr = mach64_decode_addr(mach64, addr, 0);
    if (addr != 0xffffffff)
        ret  = svga_readl_linear(addr, svga);
    return ret;
}

uint32_t
mach64_conv_16to32(svga_t* svga, uint16_t color, uint8_t bpp)
{
    uint32_t ret = 0x00000000;

    /* Each component goes through its own channel of the palette, as in
       svga_lookup_lut_ram(): red through the red LUT, blue through the
       blue (VBE 4F09h loads them apart). */
    if (svga->lut_map) {
        if (bpp == 15) {
            uint8_t b = getcolb(svga->pallook[(color & 0x1f) << 3]);
            uint8_t g = getcolg(svga->pallook[(color & 0x3e0) >> 2]);
            uint8_t r = getcolr(svga->pallook[(color & 0x7c00) >> 7]);
            ret = (video_15to32[color] & 0xFF000000) | makecol(r, g, b);
        } else {
            uint8_t b = getcolb(svga->pallook[(color & 0x1f) << 3]);
            uint8_t g = getcolg(svga->pallook[(color & 0x7e0) >> 3]);
            uint8_t r = getcolr(svga->pallook[(color & 0xf800) >> 8]);
            ret = (video_16to32[color] & 0xFF000000) | makecol(r, g, b);
        }
    } else
        ret = (bpp == 15) ? video_15to32[color] : video_16to32[color];

    return ret;
}

void
mach64_int_hwcursor_draw(svga_t *svga, int displine)
{
    const mach64_t          *mach64 = (mach64_t *) svga->priv;
    int                      comb;
    int                      offset;
    int                      x_pos;
    int                      y_pos;
    int                      shift = 0;
    int                      line;
    uint16_t                 dat;
    uint32_t                 col0 = makecol32((mach64->cur_clr0 >> 24) & 0xff, (mach64->cur_clr0 >> 16) & 0xff, (mach64->cur_clr0 >> 8) & 0xff);
    uint32_t                 col1 = makecol32((mach64->cur_clr1 >> 24) & 0xff, (mach64->cur_clr1 >> 16) & 0xff, (mach64->cur_clr1 >> 8) & 0xff);
    uint32_t                *p;

    offset = svga->hwcursor_latch.x - svga->hwcursor_latch.xoff;
    if (svga->packed_4bpp)
        shift = 1;
    line = (svga->hwcursor_latch.cur_xsize / (8 >> shift)) * 2;

    /* Line n of the cursor definition is on display line CUR_VERT_POSN + n
       (a cursor moved up by n lines starts n lines further on, Programmer's
       Guide 2-49), and in an interlaced mode the display lines are those of
       the frame, as the vertical registers count them. The cursor works as
       the mach32's does (2-49), whose vertical counter counts twice a line
       when interlaced (Programmer's Guide to the mach32 Registers 9-1). A
       field scans every other line, so it shows every other line of the
       cursor: the field without line CUR_VERT_POSN starts at the second. */
    if (svga->interlace && svga->hwcursor_oddeven)
        svga->hwcursor_latch.addr += line;

    for (int x = 0; x < svga->hwcursor_latch.cur_xsize; x += (8 >> shift)) {
        if (shift) {
            dat = svga->vram[(svga->hwcursor_latch.addr) & svga->vram_mask] & 0x0f;
            dat |= (svga->vram[(svga->hwcursor_latch.addr + 1) & svga->vram_mask] << 4);
            dat |= (svga->vram[(svga->hwcursor_latch.addr + 2) & svga->vram_mask] << 8);
            dat |= (svga->vram[(svga->hwcursor_latch.addr + 3) & svga->vram_mask] << 12);
        } else {
            dat = svga->vram[svga->hwcursor_latch.addr & svga->vram_mask];
            dat |= (svga->vram[(svga->hwcursor_latch.addr + 1) & svga->vram_mask] << 8);
        }
        for (int xx = 0; xx < (8 >> shift); xx++) {
            comb = (dat >> (xx << 1)) & 0x03;

            y_pos = displine;
            x_pos = offset + svga->x_add;
            p     = svga->monitor->target_buffer->line[y_pos];

            if (offset >= svga->hwcursor_latch.x) {
                switch (comb) {
                    case 0:
                        p[x_pos] = col0;
                        break;
                    case 1:
                        p[x_pos] = col1;
                        break;
                    case 3:
                        p[x_pos] ^= 0xffffff;
                        break;
                    default:
                        break;
                }
            }
            offset++;
        }
        svga->hwcursor_latch.addr += 2;
    }

    if (svga->interlace && !svga->hwcursor_oddeven)
        svga->hwcursor_latch.addr += line;
}


/* The block I/O base in use. With a fixed base (for software that
   hard-codes it), whatever address is assigned decodes and reads back as that
   base; the register itself keeps what was written, so a sizing probe (all
   ones) still reads back the size mask. */
static uint32_t
mach64_block_io(const mach64_t *mach64)
{
    if (mach64->fixed_io && ((mach64->block_decoded_io & 0xff00) != 0xff00))
        return mach64->fixed_io;
    return mach64->block_decoded_io;
}

/* Whether the block I/O base (PCI 14h) is there. The original 3D Rage has it
   only while block decoding (PCI 40h bit 2) is on, and powers up with sparse
   I/O: with it off, the BAR reads 0 and takes no writes. Its BIOSes (2.199,
   2.221) test that: they write F000h and, reading 0 back, set 40h to 08h and
   keep the sparse 2ECh. With a block base they look for a VT in all 255 other
   blocks on every INT 10h A0xx call; Windows 95 traps each of those unowned
   ports and queues an event for it, and with ATI's miniVDD making that call
   during its init the events run out and Windows stops with a protection
   error. */
static int
mach64_block_io_bar(const mach64_t *mach64)
{
    if (mach64->type < MACH64_CT)
        return 0;
    return (mach64->type != MACH64_GT) || mach64->use_block_decoded_io;
}

static void
mach64_io_unmap(mach64_t *mach64)
{
    uint16_t io_base = MACH64_IO_BASE_2EC;

    switch (mach64->io_base) {
        default:
        case 0:
            io_base = MACH64_IO_BASE_2EC;
            break;
        case 1:
            io_base = MACH64_IO_BASE_1CC;
            break;
        case 2:
            io_base = MACH64_IO_BASE_1C8;
            break;
        case 3:
            fatal("Attempting to use the reserved value for I/O Base\n");
            return;
    }

    io_removehandler(0x03a0, 0x0040, mach64_in, NULL, NULL, mach64_out, NULL, NULL, mach64);

    for (uint8_t c = 0; c < 32; c++) // *0x400
        io_removehandler((c << 10) + io_base, 0x0004, mach64_ext_inb, mach64->isa_8bit ? NULL : mach64_ext_inw, mach64->isa_8bit ? NULL : mach64_ext_inl,
                         mach64_ext_outb, mach64->isa_8bit ? NULL : mach64_ext_outw, mach64->isa_8bit ? NULL : mach64_ext_outl, mach64);

    if (mach64->type == MACH64_GX)
        io_removehandler(0x01ce, 0x0002, mach64_in, NULL, NULL, mach64_out, NULL, NULL, mach64);

    if (mach64_block_io(mach64) && mach64_block_io(mach64) < 0x10000)
        io_removehandler(mach64_block_io(mach64), 0x0100, mach64_block_inb, mach64_block_inw, mach64_block_inl, mach64_block_outb, mach64_block_outw, mach64_block_outl, mach64);
}

static void
mach64_io_map(mach64_t *mach64)
{
    uint16_t io_base = MACH64_IO_BASE_2EC;

    mach64_io_unmap(mach64);

    switch (mach64->io_base) {
        default:
        case 0:
            io_base = MACH64_IO_BASE_2EC;
            break;
        case 1:
            io_base = MACH64_IO_BASE_1CC;
            break;
        case 2:
            io_base = MACH64_IO_BASE_1C8;
            break;
        case 3:
            fatal("Attempting to use the reserved value for I/O Base\n");
            return;
    }

    if (!(mach64->svga.miscout & 0x01))
        io_sethandler(0x03a0, 0x0020, mach64_in, NULL, NULL, mach64_out, NULL, NULL, mach64);
    io_sethandler(0x03c0, 0x0020, mach64_in, NULL, NULL, mach64_out, NULL, NULL, mach64);

    if (!mach64->use_block_decoded_io) {

        for (uint8_t c = 0; c < 32; c++) // *0x400
            io_sethandler((c << 10) + io_base, 0x0004, mach64_ext_inb, mach64->isa_8bit ? NULL : mach64_ext_inw, mach64->isa_8bit ? NULL : mach64_ext_inl,
                          mach64_ext_outb, mach64->isa_8bit ? NULL : mach64_ext_outw, mach64->isa_8bit ? NULL : mach64_ext_outl, mach64);
    }

    /* The ATI extended VGA registers are the GX/CX's; "the mach64CT and
       mach64ET do not contain the set of VGA extended registers" (VT/RAGE
       RRG 9-14), the small apertures page their memory instead. */
    if (mach64->type == MACH64_GX)
        io_sethandler(0x01ce, 0x0002, mach64_in, NULL, NULL, mach64_out, NULL, NULL, mach64);

    if (mach64->use_block_decoded_io && mach64_block_io(mach64) && mach64_block_io(mach64) < 0x10000)
        io_sethandler(mach64_block_io(mach64), 0x0100, mach64_block_inb, mach64_block_inw, mach64_block_inl, mach64_block_outb, mach64_block_outw, mach64_block_outl, mach64);
}

static uint8_t
mach64_read_linear(uint32_t addr, void *priv)
{
    const svga_t *svga = (svga_t *) priv;

    cycles -= video_timing_get(&svga->timing)->read_b;

    addr &= svga->decode_mask;
    if (addr >= svga->vram_max)
        return 0xff;

    return svga->vram[addr & svga->vram_mask];
}

static uint16_t
mach64_readw_linear(uint32_t addr, void *priv)
{
    svga_t *svga = (svga_t *) priv;

    cycles -= video_timing_get(&svga->timing)->read_w;

    addr &= svga->decode_mask;
    if (addr >= svga->vram_max)
        return 0xffff;

    return *(uint16_t *) &svga->vram[addr & svga->vram_mask];
}

static uint32_t
mach64_readl_linear(uint32_t addr, void *priv)
{
    svga_t *svga = (svga_t *) priv;

    cycles -= video_timing_get(&svga->timing)->read_l;

    addr &= svga->decode_mask;
    if (addr >= svga->vram_max)
        return 0xffffffff;

    return *(uint32_t *) &svga->vram[addr & svga->vram_mask];
}

static void
mach64_write_linear(uint32_t addr, uint8_t val, void *priv)
{
    svga_t *svga = (svga_t *) priv;
    cycles -= video_timing_get(&svga->timing)->write_b;

    addr &= svga->decode_mask;
    if (addr >= svga->vram_max)
        return;
    addr &= svga->vram_mask;
    svga->changedvram[addr >> 12] = svga->monitor->mon_changeframecount;
    svga->vram[addr]              = val;
}

static void
mach64_writew_linear(uint32_t addr, uint16_t val, void *priv)
{
    svga_t *svga = (svga_t *) priv;

    cycles -= video_timing_get(&svga->timing)->write_w;

    addr &= svga->decode_mask;
    if (addr >= svga->vram_max)
        return;
    addr &= svga->vram_mask;
    svga->changedvram[addr >> 12]   = svga->monitor->mon_changeframecount;
    *(uint16_t *) &svga->vram[addr] = val;
}

static void
mach64_writel_linear(uint32_t addr, uint32_t val, void *priv)
{
    svga_t   *svga   = (svga_t *) priv;
    mach64_t *mach64 = (mach64_t *) svga->priv;

    cycles -= video_timing_get(&svga->timing)->write_l;

    if (((mach64->scaler_yuv_aper >> 4) & 0xc) && !!(addr & 0x800000) == !(mach64->scaler_yuv_aper & 0x20)) {
        uint32_t offset_from_base = addr & 0x7FFFFF;
        if (addr & 0x800000)
            bswap32s(&val);
        if (((mach64->scaler_yuv_aper >> 4) & 0xc) == 0x4) { // Y plane
            offset_from_base <<= 1;
            svga->vram[offset_from_base & svga->vram_mask] = (val & 0xFF);
            svga->vram[(offset_from_base + 1) & svga->vram_mask] = ((val >> 8) & 0xFF);
            svga->vram[(offset_from_base + 4) & svga->vram_mask] = ((val >> 16) & 0xFF);
            svga->vram[(offset_from_base + 5) & svga->vram_mask] = ((val >> 24) & 0xFF);
        }
        else if (((mach64->scaler_yuv_aper >> 4) & 0xc) == 0x8 || ((mach64->scaler_yuv_aper >> 4) & 0xc) == 0xc) {
            offset_from_base <<= 2;
            if (((mach64->scaler_yuv_aper >> 4) & 0xc) == 0x8) { // U plane
                svga->vram[(offset_from_base + 3) & svga->vram_mask] = (val & 0xFF);
                svga->vram[(offset_from_base + 7) & svga->vram_mask] = ((val >> 8) & 0xFF);
                svga->vram[(offset_from_base + 11) & svga->vram_mask] = ((val >> 16) & 0xFF);
                svga->vram[(offset_from_base + 15) & svga->vram_mask] = ((val >> 24) & 0xFF);
            } else { // V plane
                svga->vram[(offset_from_base + 2) & svga->vram_mask] = (val & 0xFF);
                svga->vram[(offset_from_base + 6) & svga->vram_mask] = ((val >> 8) & 0xFF);
                svga->vram[(offset_from_base + 10) & svga->vram_mask] = ((val >> 16) & 0xFF);
                svga->vram[(offset_from_base + 14) & svga->vram_mask] = ((val >> 24) & 0xFF);
            }
        }
        return;
    }

    addr &= svga->decode_mask;
    if (addr >= svga->vram_max)
        return;
    addr &= svga->vram_mask;
    svga->changedvram[addr >> 12]   = svga->monitor->mon_changeframecount;
    *(uint32_t *) &svga->vram[addr] = val;
}

/*
 * A read of the registers through memory takes the bus as long as one of
 * the frame buffer does. Without it a guest polling GUI_STAT spun about
 * fifty times for each read real hardware could have made, and the polling
 * took most of the emulation thread's time. The read is charged once, here,
 * as mach64_ext_readl reads in words and mach64_ext_readw in bytes.
 */
static uint8_t
mach64_reg_readb(uint32_t addr, void *priv)
{
    const mach64_t *mach64 = (mach64_t *) priv;

    cycles -= video_timing_get(&mach64->svga.timing)->read_b;
    return mach64_ext_readb(addr, priv);
}

static uint16_t
mach64_reg_readw(uint32_t addr, void *priv)
{
    const mach64_t *mach64 = (mach64_t *) priv;

    cycles -= video_timing_get(&mach64->svga.timing)->read_w;
    return mach64_ext_readw(addr, priv);
}

static uint32_t
mach64_reg_readl(uint32_t addr, void *priv)
{
    const mach64_t *mach64 = (mach64_t *) priv;

    cycles -= video_timing_get(&mach64->svga.timing)->read_l;
    return mach64_ext_readl(addr, priv);
}

/*
 * The 3D Rage II+ has its registers in the top 4K of the big-endian
 * aperture too, as they are, and ATI's Windows 95 driver uses them there:
 * with that window read as memory, it rejects the card ("The adapter type
 * is incorrect"). The VT has them at the top of the big-endian aperture as
 * well, the same window as at the top of the little-endian one: the
 * Windows 98 ATIM64 mini-VDD reads them there, and with that window read as
 * memory it polls a status bit forever while installing the card.
 */
static mach64_t *
mach64_be_regs(uint32_t addr, void *priv)
{
    mach64_t            *mach64 = (mach64_t *) ((svga_t *) priv)->priv;
    const mem_mapping_t *map    = &mach64->linear_mapping_big_endian;
    const uint32_t       win    = (mach64->type >= MACH64_GTB) ? 0x1000 : mach64_reg_window(mach64);

    if ((mach64->type >= MACH64_VT) && ((addr - map->base) >= (map->size - win)))
        return mach64;
    return NULL;
}

uint8_t
mach64_readb_be(uint32_t addr, void *priv)
{
    mach64_t *mach64 = mach64_be_regs(addr, priv);

    if (mach64)
        return mach64_reg_readb(addr, mach64);
    return mach64_read_linear(addr, priv);
}

uint16_t
mach64_readw_be(uint32_t addr, void *priv)
{
    mach64_t *mach64 = mach64_be_regs(addr, priv);

    if (mach64)
        return mach64_reg_readw(addr, mach64);
    return bswap16(mach64_readw_linear(addr, priv));
}

uint32_t
mach64_readl_be(uint32_t addr, void *priv)
{
    mach64_t *mach64 = mach64_be_regs(addr, priv);

    if (mach64)
        return mach64_reg_readl(addr, mach64);
    return bswap32(mach64_readl_linear(addr, priv));
}

void
mach64_writeb_be(uint32_t addr, uint8_t val, void *priv)
{
    mach64_t *mach64 = mach64_be_regs(addr, priv);

    if (mach64)
        mach64_ext_writeb(addr, val, mach64);
    else
        mach64_write_linear(addr, val, priv);
}

void
mach64_writew_be(uint32_t addr, uint16_t val, void *priv)
{
    mach64_t *mach64 = mach64_be_regs(addr, priv);

    if (mach64)
        mach64_ext_writew(addr, val, mach64);
    else
        mach64_writew_linear(addr, bswap16(val), priv);
}

void
mach64_writel_be(uint32_t addr, uint32_t val, void *priv)
{
    mach64_t *mach64 = mach64_be_regs(addr, priv);

    if (mach64)
        mach64_ext_writel(addr, val, mach64);
    else
        mach64_writel_linear(addr, bswap32(val), priv);
}

// PCI config space I/O read function
/* The Rage Pro's AGP capability, the only entry of its list:
   ID 02h, AGP revision 1.0, then the status register (what the chip can do)
   and the command register (what the chipset's setup enables). Status
   gives the 1x and 2x rates and sideband addressing, the "2X (133 MHz)
   fully pipelined operation and sideband support" of the BL440ZX TPS 1.7;
   the request queue depth (31:24, here 8) is not in our documents. The
   command register keeps the rate (1:0), AGP_ENABLE (8), SBA_ENABLE (9)
   and the request depth (31:24) it is given (AGP Interface Specification
   1.0, 6.1.4-6.1.5). The GD, the AGP 1x part (Controller Specifications
   2.3.1, table 2-1), offers the 1x rate only. */
#define RAGEPRO_AGP_CAP       0x50
#define RAGEPRO_AGP_STATUS_GB 0x07000203
#define RAGEPRO_AGP_STATUS_GD 0x07000201

/* The Rage LT Pro's and Rage XL's PCI power management capability (LT
   Pro RRG 6-8, 6-9; XL/XC RRG 6-9, 6-10): ID 01h, the end of the list, D1
   and D2 supported (D2 not on the XC), no PME. Neither RRG gives the
   version field (2:0): the LT Pro's is taken as 1 (PCI PM 1.0), the XL's
   as 2 (PCI PM 1.1), what PCI Rage XL boards report. The control/status
   register keeps the power state, 1:0, the only writable field. */
#define RAGELT_PM_CAP 0x5c
#define RAGELT_PMC    0x0601
#define RAGEXL_PMC    0x0602

static uint8_t
mach64_ragelt_pm_read(const mach64_t *mach64, int off)
{
    switch (off) {
        case 0:
            return 0x01; /* CAP_ID: power management */
        case 2 ... 3:
            return ((mach64->ragexl ? RAGEXL_PMC : RAGELT_PMC) >> ((off - 2) * 8)) & 0xff;
        case 4:
            return mach64->lt_pmcsr;
        default:
            return 0x00;
    }
}

/* The rate field takes 1x and 2x only, the rates the status offers (AGP 2.0
   6.1.10: unimplemented fields read 0). */
static const uint8_t ragepro_agp_cmd_mask[4] = { 0x03, 0x03, 0x00, 0xff };

/* The GD's takes the 1x rate only. */
static const uint8_t ragepro_gd_agp_cmd_mask[4] = { 0x01, 0x03, 0x00, 0xff };

static uint8_t
mach64_ragepro_agp_read(const mach64_t *mach64, int off)
{
    switch (off) {
        case 0:
            return 0x02; /* CAP_ID: AGP */
        case 1:
            /* NEXT_PTR: the end of the list; the LT Pro's goes on to its
               power management capability (RRG 6-7). */
            return mach64->ragelt ? RAGELT_PM_CAP : 0x00;
        case 2:
            return 0x10; /* AGP revision 1.0 */
        case 4 ... 7:
            return ((mach64->gd ? RAGEPRO_AGP_STATUS_GD : RAGEPRO_AGP_STATUS_GB) >> ((off - 4) * 8)) & 0xff;
        case 8 ... 11:
            return mach64->pci_regs[RAGEPRO_AGP_CAP + off];
        default:
            return 0x00;
    }
}

uint8_t
mach64_pci_read(UNUSED(int func), int addr, UNUSED(int len), void *priv)
{
    const mach64_t *mach64 = (mach64_t *) priv;

    switch (addr) {
        case PCI_REG_VENDOR_ID_L:
            return 0x02; /*ATi*/
        case PCI_REG_VENDOR_ID_H:
            return 0x10;
        case PCI_REG_DEVICE_ID_L:
            return mach64->pci_id & 0xff;
        case PCI_REG_DEVICE_ID_H:
            return mach64->pci_id >> 8;
        case PCI_REG_COMMAND:
            return mach64->pci_regs[PCI_REG_COMMAND]; /*Respond to IO and memory accesses*/
        case PCI_REG_STATUS_L:
            /* Both AGP boards are 66 MHz capable. Only the Pro has an AGP
               capability list; the IIC uses PCI transfers on the AGP bus.
               The Rage XL has a capability list and is fast back-to-back
               capable (XL/XC RRG 6-2). */
            if (mach64->ragexl)
                return 0x90;
            return mach64->agp ? (mach64->ragepro ? 0x30 : 0x20) : 0x00;
        case PCI_REG_STATUS_H:
            return 1 << 1; /*Medium DEVSEL timing*/
        case PCI_REG_REVISION:
            /* The ASIC ID, CONFIG_CHIP_ID 31:24 (VT/RAGE RRG 7-2, 4-17). */
            if (mach64->type == MACH64_GX)
                return 0;
            return mach64->config_chip_id >> 24;
        case PCI_REG_PROG_IF:
            return 0; /*Programming interface*/
        case PCI_REG_SUBCLASS:
            /* VGA-compatible display controller; CFG_CHIP_CLASS "00h -
               (80h when VGA disabled)" (VT/RAGE RRG 4-17). ATI's M64DIAG
               looks for 03h/00h, or 80h with the VGA off. */
            if ((mach64->type != MACH64_GX) && (mach64->config_cntl & (1 << 19)))
                return 0x80;
            return 0x00;
        case PCI_REG_CLASS:
            return 0x03;
        case PCI_REG_BAR0_BYTE0:
            return 0x00; /*Linear frame buffer address*/
        case PCI_REG_BAR0_BYTE1:
            return 0x00;
        case PCI_REG_BAR0_BYTE2:
            return mach64->linear_base >> 16;
        case PCI_REG_BAR0_BYTE3:
            return mach64->linear_base >> 24;
        case PCI_REG_BAR1_BYTE0:
            if (mach64_block_io_bar(mach64))
                return 0x01; /*Block decoded IO address*/
            return 0x00;
        case PCI_REG_BAR1_BYTE1:
            if (mach64_block_io_bar(mach64))
                return mach64_block_io(mach64) >> 8;
            return 0x00;
        case PCI_REG_BAR1_BYTE2:
            if (mach64_block_io_bar(mach64))
                return mach64_block_io(mach64) >> 16;
            return 0x00;
        case PCI_REG_BAR1_BYTE3:
            if (mach64_block_io_bar(mach64))
                return mach64_block_io(mach64) >> 24;
            return 0x00;
        case PCI_REG_BAR2_BYTE0 ... PCI_REG_BAR2_BYTE3:
            /* The GT-B's register aperture, 4K (mach64_updatemapping). */
            if (mach64->type >= MACH64_GTB)
                return mach64->aux_base >> ((addr & 3) * 8);
            return 0x00;
        case PCI_REG_ROM_BAR_BYTE0:
            return (mach64->on_board) ? 0 : (mach64->pci_regs[0x30] & 0x01); /*BIOS ROM address*/
        case PCI_REG_ROM_BAR_BYTE1:
            return (mach64->on_board) ? 0 : mach64_rom_bar_byte1(mach64);
        case PCI_REG_ROM_BAR_BYTE2:
            return (mach64->on_board) ? 0 : mach64->pci_regs[0x32];
        case PCI_REG_ROM_BAR_BYTE3:
            return (mach64->on_board) ? 0 : mach64->pci_regs[0x33];
        case 0x2c ... 0x2f:
        case 0x4c ... 0x4f:
            /* The Rage XL's subsystem IDs are CONFIG_STAT1 (block 0
               25h): SUBSYS_VEN_ID in 31:16, SUBSYS_DEV_ID in 15:0, read from
               the card's ROM after the PCI reset, or written by a system
               BIOS through the alias at 4Ch (XL/XC RRG 4-36; Controller
               Specifications 3.10.2). */
            if (MACH64_LT_REGS(mach64))
                return mach64->gtb_regs[0x94 + ((addr + 2) & 3)];
            return 0x00;
        case PCI_REG_INT_LINE:
            return mach64->int_line;
        case PCI_REG_INT_PIN:
            return mach64->int_disabled ? 0x00 : PCI_INTA;
        case MACH64_PCI_IOCONFIG:
            if (mach64->type >= MACH64_GTB)
                return mach64->pci_regs[MACH64_PCI_IOCONFIG];
            return mach64->use_block_decoded_io | mach64->io_base;
        case PCI_REG_CAPS_PTR:
            /* The XL/XC RRG (6-6, 6-8) gives the AGP parts' list, AGP at
               50h, then power management at 5Ch. The PCI XL has no AGP
               capability: its list starts at power management. */
            if (mach64->ragexl)
                return RAGELT_PM_CAP;
            return (mach64->agp && mach64->ragepro) ? RAGEPRO_AGP_CAP : 0x00;
        case RAGEPRO_AGP_CAP ... (RAGEPRO_AGP_CAP + 0x0b):
            if (mach64->agp && mach64->ragepro)
                return mach64_ragepro_agp_read(mach64, addr - RAGEPRO_AGP_CAP);
            return 0x00;
        case RAGELT_PM_CAP ... (RAGELT_PM_CAP + 7):
            if (MACH64_LT_REGS(mach64))
                return mach64_ragelt_pm_read(mach64, addr - RAGELT_PM_CAP);
            return 0x00;
        default:
            break;
    }
    return 0;
}

// PCI config space I/O write function
void
mach64_pci_write(UNUSED(int func), int addr, UNUSED(int len), uint8_t val, void *priv)
{
    mach64_t *mach64 = (mach64_t *) priv;

    // Addresses that DON'T need to
    bool dont_remap_io = (addr == PCI_REG_COMMAND // controls the mapping so we don't use the default behaviour
    || addr == PCI_REG_BAR0_BYTE2
    || addr == PCI_REG_BAR0_BYTE3
    || (addr >= PCI_REG_ROM_BAR_BYTE0 && addr <= PCI_REG_ROM_BAR_BYTE3));

    if (!dont_remap_io
    && (mach64->pci_regs[PCI_REG_COMMAND] & PCI_COMMAND_IO))
    {
        mach64_io_unmap(mach64);
    }

    switch (addr) {
        case PCI_REG_COMMAND:
            /* I/O and memory enables; the VT and VT2 have no bus master,
               "Always 0" (VT/RAGE RRG 7-1). */
            mach64->pci_regs[PCI_REG_COMMAND] = val & (((mach64->type == MACH64_VT) || (mach64->type == MACH64_VT2)) ? 0x23 : 0x27);
            if (val & PCI_COMMAND_IO)
                mach64_io_map(mach64);
            else
                mach64_io_unmap(mach64);
            mach64_updatemapping(mach64);
            break;
        case PCI_REG_BAR0_BYTE2:
            if (mach64->type >= MACH64_CT)
                val = 0;
            mach64->linear_base = (mach64->linear_base & 0xff000000) | ((val & 0x80) << 16);
            mach64_updatemapping(mach64);
            break;
        case PCI_REG_BAR0_BYTE3:
            mach64->linear_base = (mach64->linear_base & 0x800000) | (val << 24);
            mach64_updatemapping(mach64);
            break;
        case PCI_REG_BAR1_BYTE1:
            if (mach64_block_io_bar(mach64))
                mach64->block_decoded_io = (mach64->block_decoded_io & 0xffff00ff) | (val << 8);
            break;
        case PCI_REG_BAR1_BYTE2:
            if (mach64_block_io_bar(mach64))
                mach64->block_decoded_io = (mach64->block_decoded_io & 0xff00ffff) | (val << 16);
            break;
        case PCI_REG_BAR1_BYTE3:
            if (mach64_block_io_bar(mach64))
                mach64->block_decoded_io = (mach64->block_decoded_io & 0x00ffffff) | (val << 24);
            break;
        case PCI_REG_BAR2_BYTE0 ... PCI_REG_BAR2_BYTE3:
            if (mach64->type >= MACH64_GTB) {
                const int shift = (addr & 3) * 8;

                mach64->aux_base = ((mach64->aux_base & ~(0xffu << shift)) | (val << shift)) & 0xfffff000;
                /* Moved with the last byte: configuration writes come a byte
                   at a time, and the halves of a sizing probe are no address. */
                if (addr == PCI_REG_BAR2_BYTE3)
                    mach64_updatemapping(mach64);
            }
            break;
        case PCI_REG_ROM_BAR_BYTE0 ... PCI_REG_ROM_BAR_BYTE3:
            if (mach64->on_board)
                return;
            mach64->pci_regs[addr] = val;
            mach64_update_rom(mach64);
            return;
        case PCI_REG_INT_LINE:
            mach64->int_line = val;
            break;
        case 0x4c ... 0x4f:
            /* The Rage XL's and LT Pro's writable alias of the
               subsystem IDs. */
            if (MACH64_LT_REGS(mach64))
                mach64->gtb_regs[0x94 + ((addr + 2) & 3)] = val;
            break;
        case RAGELT_PM_CAP + 4:
            /* The LT Pro's and XL's power state (D0-D3). */
            if (MACH64_LT_REGS(mach64))
                mach64->lt_pmcsr = val & 0x03;
            break;
        case (RAGEPRO_AGP_CAP + 8) ... (RAGEPRO_AGP_CAP + 0x0b):
            /* The Rage Pro's AGP command register. */
            if (mach64->agp && mach64->ragepro) {
                const uint8_t *cmd_mask = mach64->gd ? ragepro_gd_agp_cmd_mask : ragepro_agp_cmd_mask;

                mach64->pci_regs[addr] = val & cmd_mask[addr - RAGEPRO_AGP_CAP - 8];
            }
            break;
        case MACH64_PCI_IOCONFIG:
            /* The GT-B has bit 3 too, the lock of GENENA. */
            if (mach64->type >= MACH64_GTB)
                mach64->pci_regs[MACH64_PCI_IOCONFIG] = val & 0x0f;
            mach64->io_base = val & 0x03;
            if (mach64->type >= MACH64_CT)
                mach64->use_block_decoded_io = val & 0x04;
            break;
        default:
            break;
    }

    if (!dont_remap_io
    && (mach64->pci_regs[PCI_REG_COMMAND] & PCI_COMMAND_IO))
    {
        mach64_io_map(mach64);
    }
}

static void
mach64_disable_handlers(mach64_t *dev)
{
    mach64_io_unmap(dev);

    mem_mapping_disable(&dev->linear_mapping);
    mem_mapping_disable(&dev->linear_mapping_big_endian);
    mem_mapping_disable(&dev->mmio_mapping);
    mem_mapping_disable(&dev->mmio_linear_mapping);
    mem_mapping_disable(&dev->svga.mapping);
    if (dev->pci && !dev->on_board)
        mem_mapping_disable(&dev->bios_rom.mapping);
    if (dev->type >= MACH64_GTB)
        mem_mapping_disable(&dev->aux_mapping);

    /* Save all the mappings and the timers because they are part of linked lists. */
    dev->reset_state->linear_mapping            = dev->linear_mapping;
    dev->reset_state->linear_mapping_big_endian = dev->linear_mapping_big_endian;
    dev->reset_state->mmio_mapping              = dev->mmio_mapping;
    dev->reset_state->mmio_linear_mapping       = dev->mmio_linear_mapping;
    dev->reset_state->svga.mapping              = dev->svga.mapping;
    dev->reset_state->bios_rom.mapping          = dev->bios_rom.mapping;
    dev->reset_state->aux_mapping               = dev->aux_mapping;

    dev->reset_state->svga.timer      = dev->svga.timer;
    dev->reset_state->svga.timer_8514 = dev->svga.timer_8514;
    dev->reset_state->svga.timer_xga  = dev->svga.timer_xga;
    svga_save_attached(&dev->reset_state->svga, &dev->svga);
}

static void
mach64_reset(void *priv)
{
    mach64_t *dev = (mach64_t *) priv;

    if (dev->reset_state != NULL) {
        mutex_t *fifo_mutex = dev->fifo_mutex;

        /* The FIFO thread runs entries under this; the struct is rewritten
           whole below, so not while one is running. */
        thread_wait_mutex(fifo_mutex);
        mach64_disable_handlers(dev);
        dev->blitter_busy                              = 0;
        dev->fifo_write_idx                            = 0;
        dev->fifo_read_idx                             = 0;
        dev->reset_state->eeprom   = dev->eeprom;
        dev->reset_state->pci_slot = dev->pci_slot;

        *dev = *dev->reset_state;
        mach64_idct_reset(dev);
        mach64_io_map(dev);
        memset(dev->svga.vram, 0, dev->svga.vram_max);
        memset(dev->svga.changedvram, 0, (dev->svga.vram_max >> 12) + 1);
        dev->svga.dpms = 1;
        svga_recalctimings(&dev->svga);
        dev->svga.dpms = 0;
        mach64_updatemapping(dev);
        thread_release_mutex(fifo_mutex);
    }
}

static void *
mach64_common_init(const device_t *info)
{
    svga_t   *svga;
    mach64_t *mach64 = calloc(1, sizeof(mach64_t));
    mach64->reset_state = calloc(1, sizeof(mach64_t));

    svga = &mach64->svga;

    mach64->type = info->local & 0xff;
    /* The ISA card in an 8-bit slot: the bus splits every word into two
       byte cycles, which is what a device with byte handlers alone gets from
       the I/O and memory cores. The card itself is unchanged. */
    if (info->flags & DEVICE_ISA16)
        mach64->isa_8bit = (device_get_config_int("bus_width") == 8);
    mach64->ati_io[0] = 0xce; /* 1CEh, offset 2 (VGA Register Guide 5-1) */
    mach64->ati_io[1] = 0x81;
    if (!info->config)
        mach64->vram_size = 4;
    else
        mach64->vram_size = (mach64->type == MACH64_CT || mach64->type == MACH64_VT || mach64->type == MACH64_VT3) ? 2 : (device_get_config_int("memory"));
    /* The 113-49801-101 BIOSes are for 8 MB boards: they do not size the
       memory at POST but write MEM_SIZE 0Bh (8 MB, from 50EEh) whatever is
       fitted, and their VBE functions take that, so the card has 8 MB with
       them whatever the memory option says. */
    if (info->config && !strncmp(device_get_config_bios("bios_ver"), "113_49801_101", 13))
        mach64->vram_size = 8;
    mach64->vram_mask = (mach64->vram_size << 20) - 1;
    mach64->io_base = 0; /* PCI 40h select: 0 = 2ECh */

    if (mach64->type > MACH64_GX)
        svga_init(info, svga, mach64, mach64->vram_size << 20,
                  mach64_recalctimings,
                  mach64_in, mach64_out,
                  mach64_int_hwcursor_draw,
                  mach64_overlay_draw);
    else
        svga_init(info, svga, mach64, mach64->vram_size << 20,
                  mach64_recalctimings,
                  mach64_in, mach64_out,
                  NULL,
                  mach64_overlay_draw);

    mem_mapping_add(&mach64->linear_mapping, 0, 0, mach64_read_linear, mach64_readw_linear, mach64_readl_linear, mach64_write_linear, mach64_writew_linear, mach64_writel_linear, NULL, MEM_MAPPING_EXTERNAL, svga);
    mem_mapping_add(&mach64->linear_mapping_big_endian, 0, 0, mach64_readb_be, mach64_readw_be, mach64_readl_be, mach64_writeb_be, mach64_writew_be, mach64_writel_be, NULL, MEM_MAPPING_EXTERNAL, svga);
    mem_mapping_add(&mach64->mmio_linear_mapping, 0, 0, mach64_reg_readb, mach64_reg_readw, mach64_reg_readl, mach64_ext_writeb, mach64_ext_writew, mach64_ext_writel, NULL, MEM_MAPPING_EXTERNAL, mach64);
    /* The registers in the VGA window, 1K at BFC00 and on the VT family 2K
       at BF800 while block 1 is on (mach64_reg_window); the video memory
       below them stays in the window. */
    mem_mapping_add(&mach64->mmio_mapping, 0xbfc00, 0x400, mach64_reg_readb, mach64_reg_readw, mach64_reg_readl, mach64_ext_writeb, mach64_ext_writew, mach64_ext_writel, NULL, MEM_MAPPING_EXTERNAL, mach64);
    if (mach64->isa_8bit) {
        /* An 8-bit slot wires SA0-SA19 and SD0-SD7 only. The card decodes
           the address lines it has, so its window and register block answer
           at every 1 MB alias; LA17-LA23 are missing, so the linear aperture
           cannot exist (below). The word and dword handlers go with SD8-15. */
        mem_mapping_set_handler(&mach64->mmio_mapping, mach64_reg_readb, NULL, NULL, mach64_ext_writeb, NULL, NULL);
        mem_mapping_set_base_ignore(&mach64->mmio_mapping, 0xfff00000);
        mem_mapping_set_base_ignore(&svga->mapping, 0xfff00000);
    }
    mem_mapping_disable(&mach64->mmio_mapping);

    mach64_io_map(mach64);
    /* The VGA window's handlers are the card's from the start, not the SVGA
       core's defaults until the BIOS first touches GDC 6. */
    mach64_updatemapping(mach64);

    /* The Rage Pro sits on the AGP, on-board too (BL440ZX:
       bus 1, behind the 82443ZX's AGP bridge). */
    if (info->flags & DEVICE_AGP)
        pci_add_card(PCI_ADD_AGP, mach64_pci_read, mach64_pci_write, mach64, &mach64->pci_slot);
    else if (info->flags & DEVICE_PCI)
        pci_add_card((info->local & MACH64_FLAG_ONBOARD) ? PCI_ADD_VIDEO : PCI_ADD_NORMAL, mach64_pci_read, mach64_pci_write, mach64, &mach64->pci_slot);

    mach64->pci_regs[PCI_REG_COMMAND]       = 3;
    mach64->pci_regs[PCI_REG_ROM_BAR_BYTE0] = 0x00;
    mach64->pci_regs[PCI_REG_ROM_BAR_BYTE2] = 0x0c;
    mach64->pci_regs[PCI_REG_ROM_BAR_BYTE3] = 0x00;

    svga->clock_gen         = device_add(&ics2595_device);
    svga->line_callback     = mach64_line_callback;
    svga->translate_address = mach64_vga_translate;

    if (mach64->type >= MACH64_VT)
        svga->conv_16to32 = mach64_conv_16to32;

    mach64->dst_cntl = 3;

    mach64->thread_run = 1;
    mach64->wake_fifo_thread = thread_create_event();
    mach64->fifo_mutex = thread_create_mutex();
    mach64->fifo_thread = thread_create(mach64_fifo_thread, mach64);
    mach64->on_board = !!(info->local & MACH64_FLAG_ONBOARD);

    mach64->i2c = i2c_gpio_init("ddc_ati_mach64");
    mach64->i2c_tv = i2c_gpio_init("tv_ati_mach64");
    mach64->ddc = ddc_init(i2c_gpio_get_bus(mach64->i2c));

#ifdef DMA_BM
    mach64->dma.lock = thread_create_mutex();
#endif

    return mach64;
}

static void *
mach64gx_init(const device_t *info)
{
    mach64_t *mach64 = mach64_common_init(info);
    svga_t   *svga   = &mach64->svga;

    svga->ramdac            = device_add(&ati68860_ramdac_device);
    svga->dac_hwcursor_draw = ati68860_hwcursor_draw;

    svga->dac_hwcursor.cur_ysize = 64;
    svga->dac_hwcursor.cur_xsize = 64;
    svga->vblank_start           = mach64gx_vblank_start;

    if (!(info->flags & DEVICE_PCI))
        mach64->isa_irq = device_get_config_int("irq");

    if (info->flags & DEVICE_ISA16)
        video_inform_card(&mach64->svga.timing, mach64->isa_8bit ? &timing_mach64_isa8 : &timing_mach64_isa, VIDEO_FLAG_TYPE_SPECIAL, video_monitor_pending);
    else if (info->flags & DEVICE_PCI)
        video_inform_card(&mach64->svga.timing, &timing_mach64_pci, VIDEO_FLAG_TYPE_SPECIAL, video_monitor_pending);
    else
        video_inform_card(&mach64->svga.timing, &timing_mach64_vlb, VIDEO_FLAG_TYPE_SPECIAL, video_monitor_pending);

    mach64->pci            = !!(info->flags & DEVICE_PCI);
    mach64->vlb            = !!(info->flags & DEVICE_VLB);
    mach64->pci_id         = 'X' | ('G' << 8);
    mach64->config_chip_id = 0x000000d7;
    mach64->dac_cntl       = 5 << 16;             /*ATI 68860 RAMDAC*/
    /* CFG_MEM_TYPE (CONFIG_STAT0 bits 5:3, RRG 3-10) is the board's memory:
       1 VRAM (256Kx4, x8, x16) on the Graphics Pro Turbo, 3 DRAM (256Kx16)
       on the Graphics Xpression (mach64 User's Guide). The BIOS takes each
       mode's memory requirement from the VRAM or the DRAM column of its
       table by it. */
    mach64->config_stat0   = (5 << 9) | (((info->local & MACH64_FLAG_DRAM) ? 3 : 1) << 3); /*ATI 68860*/
    /* The board's straps (RRG 3-11): VGA and the chip enabled, the ROM at
       C0000. VLB: local bus DAC writes enabled. ISA: no 4 GB aperture. */
    mach64->config_stat0  |= (1u << 23) | (1u << 25) | (1u << 27);
    if (info->flags & DEVICE_VLB)
        mach64->config_stat0 |= (1u << 29);
    else if (!(info->flags & DEVICE_PCI))
        mach64->config_stat0 |= (1u << 31);
    mach64->bus_cntl = 0x000000ff; /* BUS_WS and BUS_ROM_WS default Fh (RRG 3-2) */
    mach64->mem_cntl = 0x00000400; /* MEM_CYC_LNTH default 2, MEM_SIZE 512K (RRG 3-67) */
    if (info->flags & DEVICE_PCI) {
        mach64->config_stat0 |= 7; /*PCI*/
        ati_eeprom_load_default(&mach64->eeprom, "mach64_pci.nvr", 1,
                                mach64_gx_eeprom_default, sizeof(mach64_gx_eeprom_default) / sizeof(mach64_gx_eeprom_default[0]));
        rom_init(&mach64->bios_rom, BIOS_ROM_PATH, 0xc0000, 0x8000, 0x7fff, 0, MEM_MAPPING_EXTERNAL);
        mem_mapping_disable(&mach64->bios_rom.mapping);
    } else if (info->flags & DEVICE_VLB) {
        mach64->config_stat0 |= 6; /*VLB*/
        ati_eeprom_load_default(&mach64->eeprom, (info->local & MACH64_FLAG_DRAM) ? "mach64_xpression_vlb.nvr" : "mach64_vlb.nvr", 1,
                                mach64_gx_eeprom_default, sizeof(mach64_gx_eeprom_default) / sizeof(mach64_gx_eeprom_default[0]));
        if (info->local & MACH64_FLAG_DRAM)
            rom_init(&mach64->bios_rom, (char *) device_get_bios_file(info, device_get_config_bios("bios_ver"), 0),
                     0xc0000, 0x8000, 0x7fff, 0, MEM_MAPPING_EXTERNAL); /* Graphics Xpression */
        else
            rom_init(&mach64->bios_rom, BIOS_VLB_ROM_PATH, 0xc0000, 0x8000, 0x7fff, 0, MEM_MAPPING_EXTERNAL);
    } else if (info->flags & DEVICE_ISA16) {
        mach64->config_stat0 |= 0; /*ISA 16-bit*/
        ati_eeprom_load(&mach64->eeprom, "mach64.nvr", 1);
        rom_init(&mach64->bios_rom, BIOS_ISA_ROM_PATH, 0xc0000, 0x8000, 0x7fff, 0, MEM_MAPPING_EXTERNAL);
        if (mach64->isa_8bit) {
            mem_mapping_set_handler(&mach64->bios_rom.mapping, rom_read, NULL, NULL, NULL, NULL, NULL);
            mem_mapping_set_base_ignore(&mach64->bios_rom.mapping, 0xfff00000);
        }
    }

    *mach64->reset_state = *mach64;
    return mach64;
}
static void *
mach64ct_init(const device_t *info)
{
    mach64_t *mach64 = mach64_common_init(info);
    svga_t   *svga   = &mach64->svga;

    svga->dac_hwcursor_draw = NULL;

    svga->hwcursor.cur_ysize = 64;
    svga->hwcursor.cur_xsize = 64;

    video_inform_card(&mach64->svga.timing, &timing_mach64_pci, VIDEO_FLAG_TYPE_SPECIAL, video_monitor_pending);

    mach64->pci                  = 1;
    mach64->vlb                  = 0;
    mach64->pci_id               = 'T' | ('C' << 8);
    mach64->config_chip_id       = mach64->pci_id;
    mach64->dac_cntl             = 1 << 16; /*Internal 24-bit DAC*/
    mach64->config_stat0         = 1; /* CFG_MEM_TYPE 1 = DRAM; 4 is reserved on the CT (RRG 3-12) */
    mach64->use_block_decoded_io = 4;

    ati_eeprom_load(&mach64->eeprom, "mach64ct.nvr", 1);

    if (!(info->local & MACH64_FLAG_ONBOARD))
        rom_init(&mach64->bios_rom, BIOS_ROMCT_PATH, 0xc0000, 0x8000, 0x7fff, 0, MEM_MAPPING_EXTERNAL);

    mem_mapping_disable(&mach64->bios_rom.mapping);

    svga->vblank_start = mach64_vblank_start;
    svga->adv_flags |= FLAG_PANNING_ATI;

    *mach64->reset_state = *mach64;
    return mach64;
}
static void *
mach64vt_init(const device_t *info)
{
    mach64_t *mach64 = mach64_common_init(info);
    svga_t   *svga   = &mach64->svga;

    svga->dac_hwcursor_draw = NULL;

    svga->hwcursor.cur_ysize = 64;
    svga->hwcursor.cur_xsize = 64;

    video_inform_card(&mach64->svga.timing, &timing_mach64_pci, VIDEO_FLAG_TYPE_SPECIAL, video_monitor_pending);

    mach64->pci                  = 1;
    mach64->vlb                  = 0;
    mach64->pci_id               = 0x5654;
    mach64->config_chip_id       = 0x08005654;
    mach64->dac_cntl             = 1 << 16; /*Internal 24-bit DAC*/
    mach64->config_stat0         = 4 | (1 << 4); /* CFG_MEM_TYPE, and the CFG_VGA_EN strap: VGA on (VT/RAGE RRG 4-18) */
    mach64->use_block_decoded_io = 4;

    mach64_vt_pll_reset(mach64);

    ati_eeprom_load(&mach64->eeprom, "mach64vt1.nvr", 1);
    rom_init(&mach64->bios_rom, BIOS_ROMVT_PATH, 0xc0000, 0x8000, 0x7fff, 0, MEM_MAPPING_EXTERNAL);
    mem_mapping_disable(&mach64->bios_rom.mapping);

    svga->vblank_start = mach64_vblank_start;
    svga->adv_flags   |= FLAG_PANNING_ATI;

    *mach64->reset_state = *mach64;
    return mach64;
}
static void *
mach64vt2_init(const device_t *info)
{
    mach64_t *mach64 = mach64_common_init(info);
    svga_t   *svga   = &mach64->svga;

    svga->dac_hwcursor_draw = NULL;

    svga->hwcursor.cur_ysize = 64;
    svga->hwcursor.cur_xsize = 64;

    video_inform_card(&mach64->svga.timing, &timing_mach64_pci, VIDEO_FLAG_TYPE_SPECIAL, video_monitor_pending);

    mach64->pci                  = 1;
    mach64->vlb                  = 0;
    mach64->pci_id               = 0x5654;
    mach64->config_chip_id       = 0x40005654;
    mach64->dac_cntl             = 1 << 16; /*Internal 24-bit DAC*/
    mach64->config_stat0         = 4 | (1 << 4); /* CFG_MEM_TYPE, and the CFG_VGA_EN strap: VGA on (VT/RAGE RRG 4-18) */
    mach64->use_block_decoded_io = 4;

    mach64_vt_pll_reset(mach64);

    ati_eeprom_load(&mach64->eeprom, "mach64vt.nvr", 1);
    rom_init(&mach64->bios_rom, BIOS_ROMVT2_PATH, 0xc0000, 0x8000, 0x7fff, 0, MEM_MAPPING_EXTERNAL);
    mem_mapping_disable(&mach64->bios_rom.mapping);

    svga->vblank_start = mach64_vblank_start;
    svga->adv_flags   |= FLAG_PANNING_ATI;

    *mach64->reset_state = *mach64;
    return mach64;
}

/*
 * The 3D Rage family shares the draw engine and front-end scaler. The
 * original GT-A2 uses the VT-style video registers and EDO DRAM. GT-B
 * adds the separate scaler buffers and register aperture; Rage II retains
 * the GT PCI ID, while the II+ DVD identifies as GU and uses SGRAM.
 */
static void *
mach64gtb_init(const device_t *info)
{
    mach64_t *mach64 = mach64_common_init(info);
    svga_t   *svga   = &mach64->svga;
    const int original = mach64->type == MACH64_GT;
    const int rage2    = !!(info->local & MACH64_FLAG_RAGE2);

    svga->dac_hwcursor_draw = NULL;

    svga->hwcursor.cur_ysize = 64;
    svga->hwcursor.cur_xsize = 64;

    video_inform_card(&mach64->svga.timing, (info->flags & DEVICE_AGP) ? &timing_mach64_agp : &timing_mach64_pci, VIDEO_FLAG_TYPE_SPECIAL, video_monitor_pending);

    mach64->pci                           = 1;
    mach64->vlb                           = 0;
    mach64->pci_id                        = (original || rage2) ? 0x4754 : 0x4755;
    /* CFG_CHIP_REV (31:24), also the PCI revision: the 3D Rage is 48h,
       CFG_CHIP_VERSION (26:24) 0, and the GT-B 9Ah, version 2. HWiNFO names
       a 4754h part the 3D Rage only at revision 48h and the Rage II at any
       other; its BIOS checks only the chip type. */
    mach64->config_chip_id                = ((original ? 0x48u : 0x9au) << 24) | mach64->pci_id;
    if (info->local & MACH64_FLAG_RAGE2C) {
        /* The 3D Rage IIC (PCI PQFP), "GV". Midway TouchMaster II's
           kernel only attaches to this ID, and hard-codes the block I/O at D800h. */
        mach64->rage2c        = 1;
        mach64->agp           = !!(info->flags & DEVICE_AGP);
        mach64->pci_id        = mach64->agp ? 0x475a : 0x4756;
        /* The Dell OptiPlex E1, TriGem Como and Delhi-III BIOS ROMs carry a video
           BIOS for 4757h ("GW"). */
        if (info->local & MACH64_FLAG_ONBOARD)
            mach64->pci_id = 0x4757;
        /* ATI PRG Appendix B BIOS ASIC code 473Ah: IIC, not II+ (479Ah).
           The AGP IIC is PCI-66/FRAME only (AMD article 18872), so it has
           neither the Pro's AGP capability nor its texture/setup engine. */
        mach64->config_chip_id = 0x3a000000 | mach64->pci_id;
        mach64->fixed_io       = device_get_config_hex16("fixed_io") & 0xff00;
        mach64_ragepro_reset(mach64);
    }
    mach64->dac_cntl                      = 1 << 16;      /*Internal 24-bit DAC*/
    mach64->config_stat0                  = ((original || rage2) ? 4 : 5) | (1 << 4); /* EDO DRAM (4) or SGRAM (5), VGA enabled. */
    /* GT encodes 2/4 MiB as 2/3. From the GT-B, MEM_SIZE counts 512K steps
       to 4 MB (0-7), 1 MB steps to 8 MB (8-Bh) and 2 MB steps to 16 MB
       (C-Fh): 2/4/8/16 MB = 3/7/B/F, as the Rage Pro, XL and LT Pro BIOSes
       decode it for VBE 4F00h when POST does not size the memory. */
    if (original)
        mach64->mem_cntl = (mach64->vram_size == 2) ? 2 : 3;
    else if (mach64->vram_size <= 4)
        mach64->mem_cntl = mach64->vram_size * 2 - 1;
    else if (mach64->vram_size <= 8)
        mach64->mem_cntl = mach64->vram_size + 3;
    else
        mach64->mem_cntl = 11 + ((mach64->vram_size - 8) / 2);
    if (mach64->rage2c) {
        svga->vga_rules       = VGA_RULES_RAGE2C;
        svga->vert_int_update = mach64_vert_int_update;
        if (info->local & MACH64_FLAG_ONBOARD)
            mach64->config_stat0 = 4 | (1 << 4); /* SDRAM; there is no BIOS list to take it from. */
        else
            mach64->config_stat0 = device_get_bios_local(info, device_get_config_bios("bios_ver")) | (1 << 4);
    }
    if (info->local & MACH64_FLAG_RAGEPRO) {
        /* The 3D Rage Pro: the GT-B's 2D and 3D engines and
           front-end scaler with its own setup engine, second texture, bus
           master and AGP (vid_ati_mach64_ragepro.c). "GB" (4742h) is the
           BGA part on the AGP 2x, "GD" (4744h) the BGA one on the AGP 1x
           (Controller Specifications 2.3.1, table 2-1), and "GP" (4750h)
           the PQFP one on the PCI (PRG 3.3.1's table of IDs). Revision
           5Ch is what field reports of 4742h boards give; nothing we have
           checks it (diag compares CONFIG_CHIP_ID 15:0, the BIOSes the
           type only). The memory is SDRAM, CFG_MEM_TYPE 4, as on the
           Intel BL440ZX (TPS 1.7, "8 MB SDRAM") and the "MACH64GB...SDU"
           BIOSes, or SGRAM, 5, for the "SGU" ones (113-40212-103, and
           the PCI card's 113-41901-104). Midway's TouchMaster II used
           the AGP chip: diag passes only 4742h and its dl.r2c is built
           -DRAGEPROAGP. */
        mach64->ragepro        = 1;
        mach64->agp            = !!(info->flags & DEVICE_AGP);
        mach64->gd             = !!(info->local & MACH64_FLAG_GD);
        mach64->pci_id         = (info->local & MACH64_FLAG_PQFP) ? 0x4750 :
                                 (info->local & MACH64_FLAG_GD) ? 0x4744 : 0x4742;
        mach64->config_chip_id = 0x5c000000 | mach64->pci_id;
        if (info->local & MACH64_FLAG_INTJMP)
            mach64->int_disabled = !device_get_config_int("interrupt");
        if (info->local & MACH64_FLAG_ONBOARD)
            mach64->config_stat0 = 4 | (1 << 4);
        else
            mach64->config_stat0 = device_get_bios_local(info, device_get_config_bios("bios_ver")) | (1 << 4);
        if (info->local & MACH64_FLAG_RAGEXL) {
            /* The Rage XL, "GR" (4752h), the PCI-33 BGA part (XL/XC
               RRG table 4-4), ASIC ID 27h (TSMC B41, the OEM RRG's table
               4-5, the last of its revisions). SDRAM, as the "...SDU"
               BIOS expects. */
            mach64->ragexl         = 1;
            mach64->pci_id         = 0x4752;
            mach64->config_chip_id = 0x27000000 | mach64->pci_id;
            mach64->config_stat0   = 4 | (1 << 4);
        }
        if (info->local & MACH64_FLAG_RAGELT) {
            /* The Rage LT Pro, "LB" (4C42h), the AGP-133 BGA-312
               part (LT Pro RRG tables 4-4, 6-1), ASIC ID DCh: CFG_CHIP_REV
               3 (the A22 production part), foundry UMC (3), major version
               4 (RRG 4-27). CONFIG_STAT0: SDRAM, as the "...SDU" BIOS
               expects, the VGA, FULLAGP_STRAP (bit 23, the 312-ball
               package), panel ID 0. The subsystem IDs are the chip's
               power-up default, 6987h/1002h (PCI 2Ch, RRG 6-6): the card's
               ROM holds none at 4Ah. */
            mach64->ragelt         = 1;
            mach64->pci_id         = 0x4c42;
            mach64->config_chip_id = 0xdc000000 | mach64->pci_id;
            mach64->config_stat0   = 4 | (1 << 4) | (1 << 23);
            mach64->gtb_regs[0x94] = 0x87;
            mach64->gtb_regs[0x95] = 0x69;
            mach64->gtb_regs[0x96] = 0x02;
            mach64->gtb_regs[0x97] = 0x10;
        }
        mach64_ragepro_reset(mach64);
    }
    /* The original 3D Rage powers up with sparse I/O (mach64_block_io_bar). */
    mach64->use_block_decoded_io          = original ? 0 : 4;
    mach64->pci_regs[MACH64_PCI_IOCONFIG] = original ? 0 : 4;
    mach64->genena                        = 0x08;
    mach64->genvs                         = 0x01;

    mach64_vt_pll_reset(mach64);
    /* VGA starts at 25.175 MHz until the BIOS programs the PLL. */
    ics2595_setclock(svga->clock_gen, 25175000.0);

    if (info->local & MACH64_FLAG_ONBOARD)
        /* On-board: the video BIOS is part of the system BIOS. */
        ati_eeprom_load(&mach64->eeprom, (info->local & MACH64_FLAG_RAGEPRO) ? "mach64ragepro_onboard.nvr" :
                                         (info->local & MACH64_FLAG_RAGE2C) ? "mach64rage2c_onboard.nvr" :
                                         original ? "mach64rage_onboard.nvr" : rage2 ? "mach64rage2_onboard.nvr" : "mach64rage2p_onboard.nvr", 1);
    else if (info->local & MACH64_FLAG_RAGEXL) {
        /* The Rage XL card's BIOS in the 64K ROM BAR: the whole part is
           there, and the system BIOS copies the image's own length. */
        ati_eeprom_load(&mach64->eeprom, "mach64ragexl.nvr", 1);
        rom_init(&mach64->bios_rom, (char *) device_get_bios_file(info, device_get_config_bios("bios_ver"), 0),
                 0xc0000, 0x10000, 0xffff, 0, MEM_MAPPING_EXTERNAL);
        /* The add-in card's "ROM based straps": the chip reads ROM bytes
           4Ah-4Dh after the PCI reset, the subsystem vendor and ID (Controller
           Specifications 3.10.2, table 3-20), into CONFIG_STAT1. */
        if (mach64->bios_rom.rom) {
            mach64->gtb_regs[0x96] = mach64->bios_rom.rom[0x4a];
            mach64->gtb_regs[0x97] = mach64->bios_rom.rom[0x4b];
            mach64->gtb_regs[0x94] = mach64->bios_rom.rom[0x4c];
            mach64->gtb_regs[0x95] = mach64->bios_rom.rom[0x4d];
        }
    } else if (info->local & MACH64_FLAG_RAGELT) {
        /* Use the full 64K flash image: the shorter shadow dump has already
           removed its one-shot power-on initialization calls. */
        ati_eeprom_load(&mach64->eeprom, "mach64ragelt.nvr", 1);
        rom_init(&mach64->bios_rom, (char *) device_get_bios_file(info, device_get_config_bios("bios_ver"), 0),
                 0xc0000, 0x10000, 0xffff, 0, MEM_MAPPING_EXTERNAL);
    } else if (info->local & MACH64_FLAG_RAGEPRO) {
        /* The Rage Pro card's own BIOS, 32K. */
        ati_eeprom_load(&mach64->eeprom, (info->local & MACH64_FLAG_PQFP) ? "mach64ragepro_pci.nvr" : "mach64ragepro.nvr", 1);
        rom_init(&mach64->bios_rom, (char *) device_get_bios_file(info, device_get_config_bios("bios_ver"), 0),
                 0xc0000, 0x8000, 0x7fff, 0, MEM_MAPPING_EXTERNAL);
    } else if (info->local & MACH64_FLAG_RAGE2C) {
        /* The Rage IIC's own BIOS, 32K at the bottom of a 27C512. */
        ati_eeprom_load(&mach64->eeprom, mach64->agp ? "mach64rage2c_agp.nvr" : "mach64rage2c.nvr", 1);
        rom_init(&mach64->bios_rom, (char *) device_get_bios_file(info, device_get_config_bios("bios_ver"), 0),
                 0xc0000, 0x8000, 0x7fff, 0, MEM_MAPPING_EXTERNAL);
    } else {
        ati_eeprom_load(&mach64->eeprom, original ? "mach64rage.nvr" : rage2 ? "mach64rage2.nvr" : "mach64rage2p_ars2d.nvr", 1);
        /* ARS2D is 36K, 48h blocks of 512 bytes by its PCI data structure. */
        const char *bios = original ? BIOS_ROMGT_PATH : rage2 ? BIOS_ROMRAGE2_PATH : BIOS_ROMGTB_PATH;
        const uint32_t size = (original || rage2) ? 0x8000 : 0x9000;
        rom_init(&mach64->bios_rom, bios, 0xc0000, size, size == 0x8000 ? 0x7fff : 0xffff, 0, MEM_MAPPING_EXTERNAL);
    }
    mem_mapping_disable(&mach64->bios_rom.mapping);

    mem_mapping_add(&mach64->aux_mapping, 0, 0, mach64_reg_readb, mach64_reg_readw, mach64_reg_readl, mach64_ext_writeb, mach64_ext_writew, mach64_ext_writel, NULL, MEM_MAPPING_EXTERNAL, mach64);
    mem_mapping_disable(&mach64->aux_mapping);
    io_sethandler(0x0102, 0x0001, mach64_gtb_genvs_in, NULL, NULL, mach64_gtb_genvs_out, NULL, NULL, mach64);
    io_sethandler(0x46e8, 0x0001, mach64_gtb_genena_in, NULL, NULL, mach64_gtb_genena_out, NULL, NULL, mach64);
    mach64_gtb_gp_io_drive(mach64);

    mach64->render_threads = device_get_config_int("render_threads");
    mach64->gt3d           = mach64_3d_init(mach64);
    if (mach64->ragexl)
        mach64->idct = mach64_idct_init();

    svga->vblank_start = mach64_vblank_start;
    svga->adv_flags   |= FLAG_PANNING_ATI;

    *mach64->reset_state = *mach64;
    return mach64;
}

static void *
mach64vt3_onboard_init(const device_t *info)
{
    mach64_t *mach64 = mach64_common_init(info);
    svga_t   *svga   = &mach64->svga;

    svga->dac_hwcursor_draw = NULL;

    svga->hwcursor.cur_ysize = 64;
    svga->hwcursor.cur_xsize = 64;

    video_inform_card(&mach64->svga.timing, &timing_mach64_pci, VIDEO_FLAG_TYPE_SPECIAL, video_monitor_pending);

    mach64->pci                  = 1;
    mach64->vlb                  = 0;
    mach64->pci_id               = 0x5655;
    mach64->config_chip_id       = 0x9A005655;
    mach64->dac_cntl             = 1 << 16; /*Internal 24-bit DAC*/
    mach64->config_stat0         = 4 | (1 << 4); /* CFG_MEM_TYPE, and the CFG_VGA_EN strap: VGA on (VT/RAGE RRG 4-18) */
    mach64->use_block_decoded_io = 4;

    mem_mapping_disable(&mach64->bios_rom.mapping);

    svga->vblank_start = mach64_vblank_start;
    svga->adv_flags   |= FLAG_PANNING_ATI;

    *mach64->reset_state = *mach64;
    return mach64;
}

int
mach64gx_available(void)
{
    return rom_present(BIOS_ROM_PATH);
}
int
mach64gx_isa_available(void)
{
    return rom_present(BIOS_ISA_ROM_PATH);
}

int
mach64gx_vlb_available(void)
{
    return rom_present(BIOS_VLB_ROM_PATH);
}
int
mach64ct_available(void)
{
    return rom_present(BIOS_ROMCT_PATH);
}
int
mach64vt_available(void)
{
    return rom_present(BIOS_ROMVT_PATH);
}
static int
mach64gt_available(void)
{
    return rom_present(BIOS_ROMGT_PATH);
}

static int
mach64rage2_available(void)
{
    return rom_present(BIOS_ROMRAGE2_PATH);
}

static int
mach64gtb_available(void)
{
    return rom_present(BIOS_ROMGTB_PATH);
}

int
mach64vt2_available(void)
{
    return rom_present(BIOS_ROMVT2_PATH);
}

void
mach64_close(void *priv)
{
    mach64_t *mach64 = (mach64_t *) priv;

#ifdef DMA_BM
    mach64->dma.state = 0;
#endif
    mach64->thread_run = 0;
    thread_set_event(mach64->wake_fifo_thread);
    thread_wait(mach64->fifo_thread);
    thread_destroy_event(mach64->wake_fifo_thread);
    thread_close_mutex(mach64->fifo_mutex);
#ifdef DMA_BM
    thread_close_mutex(mach64->dma.lock);
#endif

    if (mach64->gt3d) {
        io_removehandler(0x0102, 0x0001, mach64_gtb_genvs_in, NULL, NULL, mach64_gtb_genvs_out, NULL, NULL, mach64);
        io_removehandler(0x46e8, 0x0001, mach64_gtb_genena_in, NULL, NULL, mach64_gtb_genena_out, NULL, NULL, mach64);
        mach64_3d_close(mach64->gt3d);
        mach64_idct_close(mach64->idct);
    }

    svga_close(&mach64->svga);

    ddc_close(mach64->ddc);
    i2c_gpio_close(mach64->i2c);
    i2c_gpio_close(mach64->i2c_tv);

    free(mach64->reset_state);
    free(mach64);
}

void
mach64_speed_changed(void *priv)
{
    mach64_t *mach64 = (mach64_t *) priv;

    svga_recalctimings(&mach64->svga);
}

void
mach64_force_redraw(void *priv)
{
    mach64_t *mach64 = (mach64_t *) priv;

    mach64->svga.fullchange = mach64->svga.monitor->mon_changeframecount;
}

// clang-format off
/* The Graphics Pro Turbo (ISA and VLB BIOSes): 2 or 4 MB VRAM, and the
   interrupt jumper: 2, 3 or 5 on the VLB, and 10 as well on ISA, where
   IRQ 2 is IRQ 9 on an AT (mach64 User's Guide). Left unfitted, as ATI
   reserved it for future use. */
static const device_config_t mach64gx_vram_config[] = {
    {
        .name           = "memory",
        .description    = "Memory size",
        .type           = CONFIG_SELECTION,
        .default_string = NULL,
        .default_int    = 4,
        .file_filter    = NULL,
        .spinner        = { 0 },
        .selection      = {
            { .description = "2 MB", .value = 2 },
            { .description = "4 MB", .value = 4 },
            { .description = ""                 }
        },
        .bios           = { { 0 } }
    },
    {
        .name           = "irq",
        .description    = "IRQ",
        .type           = CONFIG_SELECTION,
        .default_string = NULL,
        .default_int    = 0,
        .file_filter    = NULL,
        .spinner        = { 0 },
        .selection      = {
            { .description = "Disabled", .value = 0  },
            { .description = "IRQ 2",    .value = 9  },
            { .description = "IRQ 3",    .value = 3  },
            { .description = "IRQ 5",    .value = 5  },
            { .description = ""                      }
        },
        .bios           = { { 0 } }
    },
    { .name = "", .description = "", .type = CONFIG_END }
};

static const device_config_t mach64gx_vram_isa_config[] = {
    {
        .name           = "bus_width",
        .description    = "Bus width",
        .type           = CONFIG_SELECTION,
        .default_string = NULL,
        .default_int    = 16,
        .file_filter    = NULL,
        .spinner        = { 0 },
        .selection      = {
            { .description = "8-bit",  .value = 8  },
            { .description = "16-bit", .value = 16 },
            { .description = ""                    }
        },
        .bios           = { { 0 } }
    },
    {
        .name           = "memory",
        .description    = "Memory size",
        .type           = CONFIG_SELECTION,
        .default_string = NULL,
        .default_int    = 4,
        .file_filter    = NULL,
        .spinner        = { 0 },
        .selection      = {
            { .description = "2 MB", .value = 2 },
            { .description = "4 MB", .value = 4 },
            { .description = ""                 }
        },
        .bios           = { { 0 } }
    },
    {
        .name           = "irq",
        .description    = "IRQ",
        .type           = CONFIG_SELECTION,
        .default_string = NULL,
        .default_int    = 0,
        .file_filter    = NULL,
        .spinner        = { 0 },
        .selection      = {
            { .description = "Disabled", .value = 0  },
            { .description = "IRQ 2",    .value = 9  },
            { .description = "IRQ 3",    .value = 3  },
            { .description = "IRQ 5",    .value = 5  },
            { .description = "IRQ 10",   .value = 10 },
            { .description = ""                      }
        },
        .bios           = { { 0 } }
    },
    { .name = "", .description = "", .type = CONFIG_END }
};

/* The Graphics Xpression VLB: 1 or 2 MB DRAM, and its BIOS revisions. */
static const device_config_t mach64gx_xpression_config[] = {
    {
        .name           = "memory",
        .description    = "Memory size",
        .type           = CONFIG_SELECTION,
        .default_string = NULL,
        .default_int    = 2,
        .file_filter    = NULL,
        .spinner        = { 0 },
        .selection      = {
            { .description = "1 MB", .value = 1 },
            { .description = "2 MB", .value = 2 },
            { .description = ""                 }
        },
        .bios           = { { 0 } }
    },
    {
        .name           = "bios_ver",
        .description    = "BIOS Revision",
        .type           = CONFIG_BIOS,
        .default_string = "113_27804_101",
        .default_int    = 0,
        .file_filter    = NULL,
        .spinner        = { 0 },
        .selection      = { { 0 } },
        .bios           = {
            {
                .name          = "113-27804-101 (01/20/1995)",
                .internal_name = "113_27804_101",
                .bios_type     = BIOS_NORMAL,
                .files_no      = 1,
                .local         = 0,
                .size          = 32768,
                .files         = { BIOS_XPRESSION_VLB_27804_PATH, "" }
            },
            {
                .name          = "113-27802-101 (08/24/1994)",
                .internal_name = "113_27802_101",
                .bios_type     = BIOS_NORMAL,
                .files_no      = 1,
                .local         = 0,
                .size          = 32768,
                .files         = { BIOS_XPRESSION_VLB_27802_PATH, "" }
            },
            { .files_no = 0 }
        }
    },
    {
        .name           = "irq",
        .description    = "IRQ",
        .type           = CONFIG_SELECTION,
        .default_string = NULL,
        .default_int    = 0,
        .file_filter    = NULL,
        .spinner        = { 0 },
        .selection      = {
            { .description = "Disabled", .value = 0  },
            { .description = "IRQ 2",    .value = 9  },
            { .description = "IRQ 3",    .value = 3  },
            { .description = "IRQ 5",    .value = 5  },
            { .description = ""                      }
        },
        .bios           = { { 0 } }
    },
    { .name = "", .description = "", .type = CONFIG_END }
};

/* PCI: a BIOS for more than one board; DRAM, as before. */
static const device_config_t mach64gx_config[] = {
    {
        .name           = "memory",
        .description    = "Memory size",
        .type           = CONFIG_SELECTION,
        .default_string = NULL,
        .default_int    = 4,
        .file_filter    = NULL,
        .spinner        = { 0 },
        .selection      = {
            { .description = "1 MB", .value = 1 },
            { .description = "2 MB", .value = 2 },
            { .description = "4 MB", .value = 4 },
            { .description = ""                 }
        },
        .bios           = { { 0 } }
    },
    { .name = "", .description = "", .type = CONFIG_END }
};

static const device_config_t mach64vt2_config[] = {
    {
        .name           = "memory",
        .description    = "Memory size",
        .type           = CONFIG_SELECTION,
        .default_string = NULL,
        .default_int    = 4,
        .file_filter    = NULL,
        .spinner        = { 0 },
        .selection      = {
            { .description = "2 MB", .value = 2 },
            { .description = "4 MB", .value = 4 },
            { .description = ""                 }
        },
        .bios           = { { 0 } }
    },
    { .name = "", .description = "", .type = CONFIG_END }
};

static const device_config_t mach64gtb_config[] = {
    {
        .name           = "memory",
        .description    = "Memory size",
        .type           = CONFIG_SELECTION,
        .default_string = NULL,
        .default_int    = 4,
        .file_filter    = NULL,
        .spinner        = { 0 },
        .selection      = {
            { .description = "2 MB", .value = 2 },
            { .description = "4 MB", .value = 4 },
            { .description = "8 MB", .value = 8 },
            { .description = ""                 }
        },
        .bios           = { { 0 } }
    },
    {
        .name           = "render_threads",
        .description    = "Render threads",
        .type           = CONFIG_SELECTION,
        .default_string = NULL,
        .default_int    = 2,
        .file_filter    = NULL,
        .spinner        = { 0 },
        .selection      = {
            { .description = "1", .value = 1 },
            { .description = "2", .value = 2 },
            { .description = "4", .value = 4 },
            { .description = ""              }
        },
        .bios           = { { 0 } }
    },
    { .name = "", .description = "", .type = CONFIG_END }
};

/* The Rage IIC's, the GT-B's plus its BIOS and a fixed block I/O base. */
static const device_config_t mach64gtc_config[] = {
    {
        .name           = "bios_ver",
        .description    = "BIOS Revision",
        .type           = CONFIG_BIOS,
        .default_string = "113_61801_101",
        .default_int    = 0,
        .file_filter    = NULL,
        .spinner        = { 0 },
        .selection      = { { 0 } },
        .bios           = {
            {
                .name          = "113-61801-101 (2000/01/12, BK3.11a)",
                .internal_name = "113_61801_101",
                .bios_type     = BIOS_NORMAL,
                .files_no      = 1,
                .local         = 4,
                .size          = 65536,
                .files         = { BIOS_RAGE2C_61801_PATH, "" }
            },
            {
                .name          = "113-38816-100 (1998/08/21, BK3.10.1)",
                .internal_name = "113_38816_100",
                .bios_type     = BIOS_NORMAL,
                .files_no      = 1,
                .local         = 5,
                .size          = 65536,
                .files         = { BIOS_RAGE2C_38816_PATH, "" }
            },
            {
                .name          = "113-40605-102 (1998/10/27, BK3.10.1, EDO)",
                .internal_name = "113_40605_102",
                .bios_type     = BIOS_NORMAL,
                .files_no      = 1,
                .local         = 2,
                .size          = 65536,
                .files         = { BIOS_RAGE2C_40605_PATH, "" }
            },
            {
                .name          = "113-40606-102 (1998/10/29, BK3.10.1, EDO)",
                .internal_name = "113_40606_102",
                .bios_type     = BIOS_NORMAL,
                .files_no      = 1,
                .local         = 2,
                .size          = 32768,
                .files         = { BIOS_RAGE2C_40606_PATH, "" }
            },
            { .files_no = 0 }
        }
    },
    {
        .name           = "memory",
        .description    = "Memory size",
        .type           = CONFIG_SELECTION,
        .default_string = NULL,
        .default_int    = 8, /* Midway TouchMaster II 3.0x keeps images above 4 MB */
        .file_filter    = NULL,
        .spinner        = { 0 },
        .selection      = {
            { .description = "2 MB", .value = 2 },
            { .description = "4 MB", .value = 4 },
            { .description = "8 MB", .value = 8 },
            { .description = ""                 }
        },
        .bios           = { { 0 } }
    },
    {
        .name           = "render_threads",
        .description    = "Render threads",
        .type           = CONFIG_SELECTION,
        .default_string = NULL,
        .default_int    = 2,
        .file_filter    = NULL,
        .spinner        = { 0 },
        .selection      = {
            { .description = "1", .value = 1 },
            { .description = "2", .value = 2 },
            { .description = "4", .value = 4 },
            { .description = ""              }
        },
        .bios           = { { 0 } }
    },
    {
        .name           = "fixed_io",
        .description    = "I/O base",
        .type           = CONFIG_HEX16,
        .default_string = NULL,
        .default_int    = 0,
        .file_filter    = NULL,
        .spinner        = { 0 },
        .selection      = {
            { .description = "Assigned by the BIOS",          .value = 0x0000 },
            { .description = "D800h (Midway TouchMaster II)", .value = 0xd800 },
            { .description = ""                                               }
        },
        .bios           = { { 0 } }
    },
    { .name = "", .description = "", .type = CONFIG_END }
};

/* Rage IIC PQFP on the AGP connector, using PCI-66 transfers. */
static const device_config_t mach64gtc_agp_config[] = {
    {
        .name           = "bios_ver",
        .description    = "BIOS Revision",
        .type           = CONFIG_BIOS,
        .default_string = "113_52805_101",
        .default_int    = 0,
        .file_filter    = NULL,
        .spinner        = { 0 },
        .selection      = { { 0 } },
        .bios           = {
            {
                .name          = "113-52805-101 (1999/11/23, BK3.11, SDRAM)",
                .internal_name = "113_52805_101",
                .bios_type     = BIOS_NORMAL,
                .files_no      = 1,
                .local         = 4,
                .size          = 65536,
                .files         = { BIOS_RAGE2C_52805_PATH, "" }
            },
            {
                .name          = "113-48301-100 (1998/02/19, BK3.10.0, EDO)",
                .internal_name = "113_48301_100",
                .bios_type     = BIOS_NORMAL,
                .files_no      = 1,
                .local         = 2,
                .size          = 65536,
                .files         = { BIOS_RAGE2C_48301_PATH, "" }
            },
            {
                .name          = "113-48301-100 alternate (1998/02/19, BK3.10.0, EDO)",
                .internal_name = "113_48301_100_alt",
                .bios_type     = BIOS_NORMAL,
                .files_no      = 1,
                .local         = 2,
                .size          = 65536,
                .files         = { BIOS_RAGE2C_48301_ALT_PATH, "" }
            },
            {
                .name          = "113-48303-100 (1998/03/04, BK3.10.0, EDO)",
                .internal_name = "113_48303_100",
                .bios_type     = BIOS_NORMAL,
                .files_no      = 1,
                .local         = 2,
                .size          = 65536,
                .files         = { BIOS_RAGE2C_48303_PATH, "" }
            },
            {
                .name          = "113-49302-100 (1998/09/08, BK3.10.1, SDRAM)",
                .internal_name = "113_49302_100",
                .bios_type     = BIOS_NORMAL,
                .files_no      = 1,
                .local         = 4,
                .size          = 32768,
                .files         = { BIOS_RAGE2C_49302_PATH, "" }
            },
            {
                .name          = "113-EV200-H00 evaluation (1998/06/11, BK3.10.1, EDO)",
                .internal_name = "113_ev200_h00",
                .bios_type     = BIOS_NORMAL,
                .files_no      = 1,
                .local         = 2,
                .size          = 32768,
                .files         = { BIOS_RAGE2C_EV200_PATH, "" }
            },
            {
                .name          = "113-EV205-S00 evaluation (1998/07/29, BK3.10.1, SDRAM)",
                .internal_name = "113_ev205_s00",
                .bios_type     = BIOS_NORMAL,
                .files_no      = 1,
                .local         = 4,
                .size          = 65536,
                .files         = { BIOS_RAGE2C_EV205_PATH, "" }
            },
            {
                .name          = "EDO single cycle (1998/09/23, BK3.10.1/3.096)",
                .internal_name = "edo_3096",
                .bios_type     = BIOS_NORMAL,
                .files_no      = 1,
                .local         = 2,
                .size          = 32768,
                .files         = { BIOS_RAGE2C_EDO_3096_PATH, "" }
            },
            { .files_no = 0 }
        }
    },
    {
        .name           = "memory",
        .description    = "Memory size",
        .type           = CONFIG_SELECTION,
        .default_string = NULL,
        .default_int    = 8, /* Midway TouchMaster II 3.0x keeps images above 4 MB */
        .file_filter    = NULL,
        .spinner        = { 0 },
        .selection      = {
            { .description = "2 MB", .value = 2 },
            { .description = "4 MB", .value = 4 },
            { .description = "8 MB", .value = 8 },
            { .description = ""                 }
        },
        .bios           = { { 0 } }
    },
    {
        .name           = "render_threads",
        .description    = "Render threads",
        .type           = CONFIG_SELECTION,
        .default_string = NULL,
        .default_int    = 2,
        .file_filter    = NULL,
        .spinner        = { 0 },
        .selection      = {
            { .description = "1", .value = 1 },
            { .description = "2", .value = 2 },
            { .description = "4", .value = 4 },
            { .description = ""              }
        },
        .bios           = { { 0 } }
    },
    {
        .name           = "fixed_io",
        .description    = "I/O base",
        .type           = CONFIG_HEX16,
        .default_string = NULL,
        .default_int    = 0,
        .file_filter    = NULL,
        .spinner        = { 0 },
        .selection      = {
            { .description = "Assigned by the BIOS",          .value = 0x0000 },
            { .description = "D800h (Midway TouchMaster II)", .value = 0xd800 },
            { .description = ""                                               }
        },
        .bios           = { { 0 } }
    },
    { .name = "", .description = "", .type = CONFIG_END }
};

/* The 3D Rage Pro AGP card. */
static const device_config_t mach64ragepro_config[] = {
    {
        .name           = "bios_ver",
        .description    = "BIOS Revision",
        .type           = CONFIG_BIOS,
        .default_string = "turbo_3_091",
        .default_int    = 0,
        .file_filter    = NULL,
        .spinner        = { 0 },
        .selection      = { { 0 } },
        .bios           = {
            {
                .name          = "Rage Pro Turbo, SDRAM (2000/08/14, BK3.9.4/3.091)",
                .internal_name = "turbo_3_091",
                .bios_type     = BIOS_NORMAL,
                .files_no      = 1,
                .local         = 4,
                .size          = 32768,
                .files         = { BIOS_RAGEPRO_TURBO_PATH, "" }
            },
            {
                .name          = "113-49801-101, SDRAM (2000/05/04, BK3.9.2/3.086)",
                .internal_name = "113_49801_101_2000",
                .bios_type     = BIOS_NORMAL,
                .files_no      = 1,
                .local         = 4,
                .size          = 32768,
                .files         = { BIOS_RAGEPRO_49801_2000_PATH, "" }
            },
            {
                .name          = "113-49801-101, SDRAM (1998/05/25, BK3.9.2/3.086)",
                .internal_name = "113_49801_101_1998",
                .bios_type     = BIOS_NORMAL,
                .files_no      = 1,
                .local         = 4,
                .size          = 32768,
                .files         = { BIOS_RAGEPRO_49801_1998_PATH, "" }
            },
            {
                .name          = "113-40212-103, SGRAM (1998/09/29, BK3.9.2/3.088)",
                .internal_name = "113_40212_103",
                .bios_type     = BIOS_NORMAL,
                .files_no      = 1,
                .local         = 5,
                .size          = 32768,
                .files         = { BIOS_RAGEPRO_40212_PATH, "" }
            },
            { .files_no = 0 }
        }
    },
    {
        .name           = "memory",
        .description    = "Memory size",
        .type           = CONFIG_SELECTION,
        .default_string = NULL,
        .default_int    = 8,
        .file_filter    = NULL,
        .spinner        = { 0 },
        .selection      = {
            { .description = "2 MB", .value = 2 },
            { .description = "4 MB", .value = 4 },
            { .description = "8 MB", .value = 8 },
            { .description = ""                 }
        },
        .bios           = { { 0 } }
    },
    {
        .name           = "render_threads",
        .description    = "Render threads",
        .type           = CONFIG_SELECTION,
        .default_string = NULL,
        .default_int    = 2,
        .file_filter    = NULL,
        .spinner        = { 0 },
        .selection      = {
            { .description = "1", .value = 1 },
            { .description = "2", .value = 2 },
            { .description = "4", .value = 4 },
            { .description = ""              }
        },
        .bios           = { { 0 } }
    },
    { .name = "", .description = "", .type = CONFIG_END }
};

/* The 3D Rage Pro PCI card (PQFP, 4750h), SGRAM. */
static const device_config_t mach64ragepro_pci_config[] = {
    {
        .name           = "bios_ver",
        .description    = "BIOS Revision",
        .type           = CONFIG_BIOS,
        .default_string = "113_41901_104",
        .default_int    = 0,
        .file_filter    = NULL,
        .spinner        = { 0 },
        .selection      = { { 0 } },
        .bios           = {
            {
                .name          = "113-41901-104, SGRAM (1997/10/20, BK3.9.0/3.077)",
                .internal_name = "113_41901_104",
                .bios_type     = BIOS_NORMAL,
                .files_no      = 1,
                .local         = 5,
                .size          = 32768,
                .files         = { BIOS_RAGEPRO_PCI_41901_PATH, "" }
            },
            { .files_no = 0 }
        }
    },
    {
        .name           = "memory",
        .description    = "Memory size",
        .type           = CONFIG_SELECTION,
        .default_string = NULL,
        .default_int    = 4,
        .file_filter    = NULL,
        .spinner        = { 0 },
        .selection      = {
            { .description = "2 MB", .value = 2 },
            { .description = "4 MB", .value = 4 },
            { .description = "8 MB", .value = 8 },
            { .description = ""                 }
        },
        .bios           = { { 0 } }
    },
    {
        .name           = "render_threads",
        .description    = "Render threads",
        .type           = CONFIG_SELECTION,
        .default_string = NULL,
        .default_int    = 2,
        .file_filter    = NULL,
        .spinner        = { 0 },
        .selection      = {
            { .description = "1", .value = 1 },
            { .description = "2", .value = 2 },
            { .description = "4", .value = 4 },
            { .description = ""              }
        },
        .bios           = { { 0 } }
    },
    { .name = "", .description = "", .type = CONFIG_END }
};

/* The Rage XL PCI card (BGA, 4752h), SDRAM. The XL takes up to 8 MB
   (MEM_CNTL's MEM_SIZE, XL/XC RRG 4-20). */
static const device_config_t mach64ragexl_config[] = {
    {
        .name           = "bios_ver",
        .description    = "BIOS Revision",
        .type           = CONFIG_BIOS,
        .default_string = "113_72301_101",
        .default_int    = 0,
        .file_filter    = NULL,
        .spinner        = { 0 },
        .selection      = { { 0 } },
        .bios           = {
            {
                .name          = "113-72301-101, SDRAM (2001/01/04, BK4.3.04/4.330)",
                .internal_name = "113_72301_101",
                .bios_type     = BIOS_NORMAL,
                .files_no      = 1,
                .local         = 4,
                .size          = 32768,
                .files         = { BIOS_RAGEXL_72301_PATH, "" }
            },
            { .files_no = 0 }
        }
    },
    {
        .name           = "memory",
        .description    = "Memory size",
        .type           = CONFIG_SELECTION,
        .default_string = NULL,
        .default_int    = 8,
        .file_filter    = NULL,
        .spinner        = { 0 },
        .selection      = {
            { .description = "4 MB", .value = 4 },
            { .description = "8 MB", .value = 8 },
            { .description = ""                 }
        },
        .bios           = { { 0 } }
    },
    {
        .name           = "render_threads",
        .description    = "Render threads",
        .type           = CONFIG_SELECTION,
        .default_string = NULL,
        .default_int    = 2,
        .file_filter    = NULL,
        .spinner        = { 0 },
        .selection      = {
            { .description = "1", .value = 1 },
            { .description = "2", .value = 2 },
            { .description = "4", .value = 4 },
            { .description = ""              }
        },
        .bios           = { { 0 } }
    },
    { .name = "", .description = "", .type = CONFIG_END }
};

/* The Rage LT Pro AGP card (BGA-312, 4C42h), SDRAM. The LT Pro
   takes up to 16 MB (MEM_CNTL's MEM_SIZE, LT Pro RRG 4-18); the cards
   had 4 or 8 MB. */
static const device_config_t mach64ragelt_config[] = {
    {
        .name           = "bios_ver",
        .description    = "BIOS Revision",
        .type           = CONFIG_BIOS,
        .default_string = "113_55702_100",
        .default_int    = 0,
        .file_filter    = NULL,
        .spinner        = { 0 },
        .selection      = { { 0 } },
        .bios           = {
            {
                .name          = "113-55702-100, SDRAM (1999/04/13, BK4.1.3/4.154T)",
                .internal_name = "113_55702_100",
                .bios_type     = BIOS_NORMAL,
                .files_no      = 1,
                .local         = 4,
                .size          = 65536,
                .files         = { BIOS_RAGELT_55702_PATH, "" }
            },
            { .files_no = 0 }
        }
    },
    {
        .name           = "memory",
        .description    = "Memory size",
        .type           = CONFIG_SELECTION,
        .default_string = NULL,
        .default_int    = 8,
        .file_filter    = NULL,
        .spinner        = { 0 },
        .selection      = {
            { .description = "4 MB", .value = 4 },
            { .description = "8 MB", .value = 8 },
            { .description = ""                 }
        },
        .bios           = { { 0 } }
    },
    {
        .name           = "render_threads",
        .description    = "Render threads",
        .type           = CONFIG_SELECTION,
        .default_string = NULL,
        .default_int    = 2,
        .file_filter    = NULL,
        .spinner        = { 0 },
        .selection      = {
            { .description = "1", .value = 1 },
            { .description = "2", .value = 2 },
            { .description = "4", .value = 4 },
            { .description = ""              }
        },
        .bios           = { { 0 } }
    },
    { .name = "", .description = "", .type = CONFIG_END }
};

/* The on-board Rage Pro Turbo; 4mb of video memory by default,
   it can be upgraded to 8mb by settings. */
static const device_config_t mach64ragepro_onboard_config[] = {
    {
        .name           = "memory",
        .description    = "Memory size",
        .type           = CONFIG_SELECTION,
        .default_string = NULL,
        .default_int    = 4,
        .file_filter    = NULL,
        .spinner        = { 0 },
        .selection      = {
            { .description = "4 MB", .value = 4 },
            { .description = "8 MB", .value = 8 },
            { .description = ""                 }
        },
        .bios           = { { 0 } }
    },
    {
        .name           = "render_threads",
        .description    = "Render threads",
        .type           = CONFIG_SELECTION,
        .default_string = NULL,
        .default_int    = 2,
        .file_filter    = NULL,
        .spinner        = { 0 },
        .selection      = {
            { .description = "1", .value = 1 },
            { .description = "2", .value = 2 },
            { .description = "4", .value = 4 },
            { .description = ""              }
        },
        .bios           = { { 0 } }
    },
    { .name = "", .description = "", .type = CONFIG_END }
};

/* The Acer V70MA's Rage Pro Turbo: 2 MB, upgradable to 4 MB, and a "VGA
   Interrupt" jumper (JP1), disabled by default (V70MA System Board User's
   Guide, table 1). */
static const device_config_t mach64ragepro_v70ma_config[] = {
    {
        .name           = "memory",
        .description    = "Memory size",
        .type           = CONFIG_SELECTION,
        .default_string = NULL,
        .default_int    = 2,
        .file_filter    = NULL,
        .spinner        = { 0 },
        .selection      = {
            { .description = "2 MB", .value = 2 },
            { .description = "4 MB", .value = 4 },
            { .description = ""                 }
        },
        .bios           = { { 0 } }
    },
    {
        .name           = "interrupt",
        .description    = "VGA Interrupt",
        .type           = CONFIG_SELECTION,
        .default_string = NULL,
        .default_int    = 0,
        .file_filter    = NULL,
        .spinner        = { 0 },
        .selection      = {
            { .description = "Disabled", .value = 0 },
            { .description = "Enabled",  .value = 1 },
            { .description = ""                     }
        },
        .bios           = { { 0 } }
    },
    {
        .name           = "render_threads",
        .description    = "Render threads",
        .type           = CONFIG_SELECTION,
        .default_string = NULL,
        .default_int    = 2,
        .file_filter    = NULL,
        .spinner        = { 0 },
        .selection      = {
            { .description = "1", .value = 1 },
            { .description = "2", .value = 2 },
            { .description = "4", .value = 4 },
            { .description = ""              }
        },
        .bios           = { { 0 } }
    },
    { .name = "", .description = "", .type = CONFIG_END }
};

static const device_config_t mach64gtb_onboard_config[] = {
    {
        .name           = "memory",
        .description    = "Memory size",
        .type           = CONFIG_SELECTION,
        .default_string = NULL,
        .default_int    = 2,
        .file_filter    = NULL,
        .spinner        = { 0 },
        .selection      = {
            { .description = "2 MB", .value = 2 },
            { .description = "4 MB", .value = 4 },
            { .description = ""                 }
        },
        .bios           = { { 0 } }
    },
    {
        .name           = "render_threads",
        .description    = "Render threads",
        .type           = CONFIG_SELECTION,
        .default_string = NULL,
        .default_int    = 2,
        .file_filter    = NULL,
        .spinner        = { 0 },
        .selection      = {
            { .description = "1", .value = 1 },
            { .description = "2", .value = 2 },
            { .description = "4", .value = 4 },
            { .description = ""              }
        },
        .bios           = { { 0 } }
    },
    { .name = "", .description = "", .type = CONFIG_END }
};

static const device_config_t mach64gtc_agp_onboard_config[] = {
    {
        .name           = "memory",
        .description    = "Memory size",
        .type           = CONFIG_SELECTION,
        .default_string = NULL,
        .default_int    = 2,
        .file_filter    = NULL,
        .spinner        = { 0 },
        .selection      = {
            { .description = "2 MB", .value = 2 },
            { .description = "4 MB", .value = 4 },
            { .description = "8 MB", .value = 8 },
            { .description = ""                 }
        },
        .bios           = { { 0 } }
    },
    {
        .name           = "render_threads",
        .description    = "Render threads",
        .type           = CONFIG_SELECTION,
        .default_string = NULL,
        .default_int    = 2,
        .file_filter    = NULL,
        .spinner        = { 0 },
        .selection      = {
            { .description = "1", .value = 1 },
            { .description = "2", .value = 2 },
            { .description = "4", .value = 4 },
            { .description = ""              }
        },
        .bios           = { { 0 } }
    },
    {
        .name           = "fixed_io",
        .description    = "I/O base",
        .type           = CONFIG_HEX16,
        .default_string = NULL,
        .default_int    = 0,
        .file_filter    = NULL,
        .spinner        = { 0 },
        .selection      = {
            { .description = "Assigned by the BIOS",          .value = 0x0000 },
            { .description = "D800h (Midway TouchMaster II)", .value = 0xd800 },
            { .description = ""                                               }
        },
        .bios           = { { 0 } }
    },
    { .name = "", .description = "", .type = CONFIG_END }
};

// clang-format on

const device_t mach64gx_isa_device = {
    .name          = "ATI Mach64GX (Graphics Pro Turbo) ISA",
    .internal_name = "mach64gx_isa",
    .flags         = DEVICE_ISA16,
    .local         = MACH64_GX,
    .init          = mach64gx_init,
    .close         = mach64_close,
    .reset         = mach64_reset,
    .available     = mach64gx_isa_available,
    .speed_changed = mach64_speed_changed,
    .force_redraw  = mach64_force_redraw,
    .config        = mach64gx_vram_isa_config
};

const device_t mach64gx_vlb_device = {
    .name          = "ATI Mach64GX (Graphics Pro Turbo) VLB",
    .internal_name = "mach64gx_vlb",
    .flags         = DEVICE_VLB,
    .local         = MACH64_GX,
    .init          = mach64gx_init,
    .close         = mach64_close,
    .reset         = mach64_reset,
    .available     = mach64gx_vlb_available,
    .speed_changed = mach64_speed_changed,
    .force_redraw  = mach64_force_redraw,
    .config        = mach64gx_vram_config
};

const device_t mach64gx_vlb_onboard_device = {
    .name          = "ATI Mach64GX (On-Board) VLB",
    .internal_name = "mach64gx_vlb_onboard",
    .flags         = DEVICE_VLB,
    .local         = MACH64_GX | MACH64_FLAG_ONBOARD,
    .init          = mach64gx_init,
    .close         = mach64_close,
    .reset         = mach64_reset,
    .available     = NULL,
    .speed_changed = mach64_speed_changed,
    .force_redraw  = mach64_force_redraw,
    .config        = mach64gx_vram_config
};

const device_t mach64gx_xpression_vlb_device = {
    .name          = "ATI Mach64GX (Graphics Xpression) VLB",
    .internal_name = "mach64gx_xpression_vlb",
    .flags         = DEVICE_VLB,
    .local         = MACH64_GX | MACH64_FLAG_DRAM,
    .init          = mach64gx_init,
    .close         = mach64_close,
    .reset         = mach64_reset,
    .available     = NULL,
    .speed_changed = mach64_speed_changed,
    .force_redraw  = mach64_force_redraw,
    .config        = mach64gx_xpression_config
};

const device_t mach64gx_pci_device = {
    .name          = "ATI Mach64GX PCI",
    .internal_name = "mach64gx_pci",
    .flags         = DEVICE_PCI,
    .local         = MACH64_GX | MACH64_FLAG_DRAM,
    .init          = mach64gx_init,
    .close         = mach64_close,
    .reset         = mach64_reset,
    .available     = mach64gx_available,
    .speed_changed = mach64_speed_changed,
    .force_redraw  = mach64_force_redraw,
    .config        = mach64gx_config,
    .alias         = "ATI WinTurbo"
};

const device_t mach64gx_pci_onboard_device = {
    .name          = "ATI Mach64GX (On-Board) PCI",
    .internal_name = "mach64gx_pci_onboard",
    .flags         = DEVICE_PCI,
    .local         = MACH64_GX | MACH64_FLAG_DRAM | MACH64_FLAG_ONBOARD,
    .init          = mach64gx_init,
    .close         = mach64_close,
    .reset         = mach64_reset,
    .available     = NULL,
    .speed_changed = mach64_speed_changed,
    .force_redraw  = mach64_force_redraw,
    .config        = mach64gx_config,
};

const device_t mach64ct_device = {
    .name          = "ATI Mach64CT",
    .internal_name = "mach64ct",
    .flags         = DEVICE_PCI,
    .local         = MACH64_CT,
    .init          = mach64ct_init,
    .close         = mach64_close,
    .reset         = mach64_reset,
    .available     = mach64ct_available,
    .speed_changed = mach64_speed_changed,
    .force_redraw  = mach64_force_redraw,
    .config        = NULL
};

const device_t mach64ct_onboard_device = {
    .name          = "ATI Mach64CT (On-Board)",
    .internal_name = "mach64ct_onboard",
    .flags         = DEVICE_PCI,
    .local         = MACH64_CT | MACH64_FLAG_ONBOARD,
    .init          = mach64ct_init,
    .close         = mach64_close,
    .reset         = mach64_reset,
    .available     = NULL,
    .speed_changed = mach64_speed_changed,
    .force_redraw  = mach64_force_redraw,
    .config        = NULL
};

const device_t mach64vt_device = {
    .name          = "ATI Mach64VT",
    .internal_name = "mach64vt",
    .flags         = DEVICE_PCI,
    .local         = MACH64_VT,
    .init          = mach64vt_init,
    .close         = mach64_close,
    .reset         = mach64_reset,
    .available     = mach64vt_available,
    .speed_changed = mach64_speed_changed,
    .force_redraw  = mach64_force_redraw,
    .config        = NULL
};

const device_t mach64vt2_device = {
    .name          = "ATI Mach64VT2",
    .internal_name = "mach64vt2",
    .flags         = DEVICE_PCI,
    .local         = MACH64_VT2,
    .init          = mach64vt2_init,
    .close         = mach64_close,
    .reset         = mach64_reset,
    .available     = mach64vt2_available,
    .speed_changed = mach64_speed_changed,
    .force_redraw  = mach64_force_redraw,
    .config        = mach64vt2_config
};

const device_t mach64gt_device = {
    .name          = "ATI 3D Rage",
    .internal_name = "mach64_rage",
    .flags         = DEVICE_PCI,
    .local         = MACH64_GT,
    .init          = mach64gtb_init,
    .close         = mach64_close,
    .reset         = mach64_reset,
    .available     = mach64gt_available,
    .speed_changed = mach64_speed_changed,
    .force_redraw  = mach64_force_redraw,
    .config        = mach64gtb_onboard_config
};

const device_t mach64gt_onboard_device = {
    .name          = "ATI 3D Rage (On-Board)",
    .internal_name = "mach64_rage_onboard",
    .flags         = DEVICE_PCI,
    .local         = MACH64_GT | MACH64_FLAG_ONBOARD,
    .init          = mach64gtb_init,
    .close         = mach64_close,
    .reset         = mach64_reset,
    .speed_changed = mach64_speed_changed,
    .force_redraw  = mach64_force_redraw,
    .config        = mach64gtb_onboard_config
};

const device_t mach64rage2_device = {
    .name          = "ATI 3D Rage II",
    .internal_name = "mach64_rage2",
    .flags         = DEVICE_PCI,
    .local         = MACH64_GTB | MACH64_FLAG_RAGE2,
    .init          = mach64gtb_init,
    .close         = mach64_close,
    .reset         = mach64_reset,
    .available     = mach64rage2_available,
    .speed_changed = mach64_speed_changed,
    .force_redraw  = mach64_force_redraw,
    .config        = mach64gtb_config
};

const device_t mach64rage2_onboard_device = {
    .name          = "ATI 3D Rage II (On-Board)",
    .internal_name = "mach64_rage2_onboard",
    .flags         = DEVICE_PCI,
    .local         = MACH64_GTB | MACH64_FLAG_RAGE2 | MACH64_FLAG_ONBOARD,
    .init          = mach64gtb_init,
    .close         = mach64_close,
    .reset         = mach64_reset,
    .speed_changed = mach64_speed_changed,
    .force_redraw  = mach64_force_redraw,
    .config        = mach64gtb_onboard_config
};

const device_t mach64gtb_device = {
    .name          = "ATI 3D Rage II+ DVD",
    .internal_name = "mach64_rage2p",
    .flags         = DEVICE_PCI,
    .local         = MACH64_GTB,
    .init          = mach64gtb_init,
    .close         = mach64_close,
    .reset         = mach64_reset,
    .available     = mach64gtb_available,
    .speed_changed = mach64_speed_changed,
    .force_redraw  = mach64_force_redraw,
    .config        = mach64gtb_config,
    .alias         = "ATI 3D Charger"
};

/* The 3D Rage IIC (PCI). */
const device_t mach64gtc_device = {
    .name          = "ATI Rage IIc PCI",
    .internal_name = "mach64_rage2c",
    .flags         = DEVICE_PCI,
    .local         = MACH64_GTB | MACH64_FLAG_RAGE2C,
    .init          = mach64gtb_init,
    .close         = mach64_close,
    .reset         = mach64_reset,
    .available     = NULL,
    .speed_changed = mach64_speed_changed,
    .force_redraw  = mach64_force_redraw,
    .config        = mach64gtc_config
};

/* The 3D Rage IIC (AGP FRAME/PCI-66). */
const device_t mach64gtc_agp_device = {
    .name          = "ATI Rage IIc AGP",
    .internal_name = "mach64_rage2c_agp",
    .flags         = DEVICE_AGP,
    .local         = MACH64_GTB | MACH64_FLAG_RAGE2C,
    .init          = mach64gtb_init,
    .close         = mach64_close,
    .reset         = mach64_reset,
    .available     = NULL,
    .speed_changed = mach64_speed_changed,
    .force_redraw  = mach64_force_redraw,
    .config        = mach64gtc_agp_config
};

/* The 3D Rage Pro (AGP). */
const device_t mach64ragepro_device = {
    .name          = "ATI 3D Rage Pro AGP",
    .internal_name = "mach64_ragepro",
    .flags         = DEVICE_AGP,
    .local         = MACH64_GTB | MACH64_FLAG_RAGEPRO,
    .init          = mach64gtb_init,
    .close         = mach64_close,
    .reset         = mach64_reset,
    .available     = NULL,
    .speed_changed = mach64_speed_changed,
    .force_redraw  = mach64_force_redraw,
    .config        = mach64ragepro_config,
    .alias         = "ATI Rage Pro Turbo AGP"
};

/* The 3D Rage Pro (PCI). */
const device_t mach64ragepro_pci_device = {
    .name          = "ATI 3D Rage Pro PCI",
    .internal_name = "mach64_ragepro_pci",
    .flags         = DEVICE_PCI,
    .local         = MACH64_GTB | MACH64_FLAG_RAGEPRO | MACH64_FLAG_PQFP,
    .init          = mach64gtb_init,
    .close         = mach64_close,
    .reset         = mach64_reset,
    .available     = NULL,
    .speed_changed = mach64_speed_changed,
    .force_redraw  = mach64_force_redraw,
    .config        = mach64ragepro_pci_config
};

/* The Rage XL (PCI). */
const device_t mach64ragexl_pci_device = {
    .name          = "ATI Rage XL PCI",
    .internal_name = "mach64_ragexl_pci",
    .flags         = DEVICE_PCI,
    .local         = MACH64_GTB | MACH64_FLAG_RAGEPRO | MACH64_FLAG_RAGEXL,
    .init          = mach64gtb_init,
    .close         = mach64_close,
    .reset         = mach64_reset,
    .available     = NULL,
    .speed_changed = mach64_speed_changed,
    .force_redraw  = mach64_force_redraw,
    .config        = mach64ragexl_config
};

/* The Rage LT Pro (AGP). */
const device_t mach64ragelt_agp_device = {
    .name          = "ATI Rage LT Pro AGP",
    .internal_name = "mach64_ragelt_agp",
    .flags         = DEVICE_AGP,
    .local         = MACH64_GTB | MACH64_FLAG_RAGEPRO | MACH64_FLAG_RAGELT,
    .init          = mach64gtb_init,
    .close         = mach64_close,
    .reset         = mach64_reset,
    .available     = NULL,
    .speed_changed = mach64_speed_changed,
    .force_redraw  = mach64_force_redraw,
    .config        = mach64ragelt_config
};

const device_t mach64ragepro_onboard_device = {
    .name          = "ATI Rage Pro Turbo AGP (On-Board)",
    .internal_name = "mach64_ragepro_onboard",
    .flags         = DEVICE_AGP,
    .local         = MACH64_GTB | MACH64_FLAG_RAGEPRO | MACH64_FLAG_ONBOARD,
    .init          = mach64gtb_init,
    .close         = mach64_close,
    .reset         = mach64_reset,
    .available     = NULL,
    .speed_changed = mach64_speed_changed,
    .force_redraw  = mach64_force_redraw,
    .config        = mach64ragepro_onboard_config
};

const device_t mach64ragepro_v70ma_device = {
    .name          = "ATI Rage Pro Turbo AGP (On-Board) (Acer V70MA)",
    .internal_name = "mach64_ragepro_v70ma",
    .flags         = DEVICE_AGP,
    .local         = MACH64_GTB | MACH64_FLAG_RAGEPRO | MACH64_FLAG_ONBOARD | MACH64_FLAG_INTJMP,
    .init          = mach64gtb_init,
    .close         = mach64_close,
    .reset         = mach64_reset,
    .available     = NULL,
    .speed_changed = mach64_speed_changed,
    .force_redraw  = mach64_force_redraw,
    .config        = mach64ragepro_v70ma_config
};

/* The 3D Rage Pro (AGP 1x, on-board): the GD part (4744h), the OEM
   boards' BGA chip with the 1x-only AGP (Controller Specifications
   2.3.1, table 2-1), on a motherboard. */
const device_t mach64ragepro_gd_onboard_device = {
    .name          = "ATI 3D Rage Pro AGP 1x (On-Board)",
    .internal_name = "mach64_ragepro_gd_onboard",
    .flags         = DEVICE_AGP,
    .local         = MACH64_GTB | MACH64_FLAG_RAGEPRO | MACH64_FLAG_GD | MACH64_FLAG_ONBOARD,
    .init          = mach64gtb_init,
    .close         = mach64_close,
    .reset         = mach64_reset,
    .available     = NULL,
    .speed_changed = mach64_speed_changed,
    .force_redraw  = mach64_force_redraw,
    .config        = mach64ragepro_onboard_config
};

const device_t mach64gtb_onboard_device = {
    .name          = "ATI 3D Rage II+ DVD (On-Board)",
    .internal_name = "mach64_rage2p_onboard",
    .flags         = DEVICE_PCI,
    .local         = MACH64_GTB | MACH64_FLAG_ONBOARD,
    .init          = mach64gtb_init,
    .close         = mach64_close,
    .reset         = mach64_reset,
    .available     = NULL,
    .speed_changed = mach64_speed_changed,
    .force_redraw  = mach64_force_redraw,
    .config        = mach64gtb_onboard_config
};

const device_t mach64gtc_agp_onboard_device = {
    .name          = "ATI Rage IIc AGP (On-Board)",
    .internal_name = "mach64_rage2c_agp_onboard",
    .flags         = DEVICE_AGP,
    .local         = MACH64_GTB | MACH64_FLAG_RAGE2C | MACH64_FLAG_ONBOARD,
    .init          = mach64gtb_init,
    .close         = mach64_close,
    .reset         = mach64_reset,
    .available     = NULL,
    .speed_changed = mach64_speed_changed,
    .force_redraw  = mach64_force_redraw,
    .config        = mach64gtc_agp_onboard_config
};

const device_t mach64vt3_onboard_device = {
    .name          = "ATI Mach64VT3 (On-Board)",
    .internal_name = "mach64vt3_onboard",
    .flags         = DEVICE_PCI,
    .local         = MACH64_VT3 | MACH64_FLAG_ONBOARD,
    .init          = mach64vt3_onboard_init,
    .close         = mach64_close,
    .reset         = mach64_reset,
    .available     = NULL,
    .speed_changed = mach64_speed_changed,
    .force_redraw  = mach64_force_redraw,
    .config        = NULL
};
