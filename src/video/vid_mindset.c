/*
 * 86Box    A hypervisor and IBM PC system emulator that specializes in
 *          running old operating systems and software designed for IBM
 *          PC systems and compatibles from 1981 through fairly recent
 *          system designs based on the PCI bus.
 *
 *          This file is part of the 86Box distribution.
 *
 *          Mindset Personal Computer display: 32 KB of display RAM, a
 *          16-entry palette written through an index port, and the three
 *          pixel formats the GCP can put on screen. There is no CRTC: the
 *          display control word picks the format and the bank, the display
 *          registers set the border colour and the screen position, and a
 *          separate "interrupt position" register names the display
 *          address the frame interrupt fires at.
 *
 *          The GCP also executes a 14-word blit packet handed to it through
 *          port 8300h; the packet lives in system RAM and names its own
 *          source and destination segments, which is how the BIOS draws
 *          the text it composes in software.
 *
 * Authors: Olivier Galibert, <galibert@pobox.com>
 *          WNT50, <wnt2195@gmail.com>
 *
 *          Copyright 2019 Olivier Galibert.
 *          Copyright 2026 WNT50.
 */
#include <stdio.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <stdarg.h>
#include <stdbool.h>
#define HAVE_STDARG_H
#include <86box/86box.h>
#include <86box/device.h>
#include <86box/io.h>
#include <86box/mem.h>
#include <86box/timer.h>
#include <86box/video.h>
#include <86box/plat_unused.h>

#define MIND_VRAM_BASE   0x000b8000
#define MIND_VRAM_SIZE   0x00008000
/* The active picture is 640 by 400, the largest mode the GCP offers (Table
   4-1 of the Software Developer's Guide). The board puts that picture inside
   a border on each axis (16 steps of 5 px, 80 px total -> 720x480 window)
   and SET SCREEN POSITION slides it from the border's upper-left origin in
   5 px steps; the 4-bit X/Y values 0-15 map to 0-75 px, leaving the last
   step (5 px) on the right and bottom unreachable. enable_overscan
   decides whether the border is shown. */
#define MIND_XSIZE         640
#define MIND_YSIZE         400
#define MIND_OVERSCAN_STEP 5
#define MIND_OVERSCAN_X    (16 * MIND_OVERSCAN_STEP)
#define MIND_OVERSCAN_Y    (16 * MIND_OVERSCAN_STEP)
#define MIND_WINDOW_XSIZE  (MIND_XSIZE + MIND_OVERSCAN_X)
#define MIND_WINDOW_YSIZE  (MIND_YSIZE + MIND_OVERSCAN_Y)

/* NTSC-M composite path. Like the CGA composite model, each scan line
   is filtered on its own: the 14.318181 MHz pixel clock is four times the
   3.579545 MHz colour subcarrier, so the phase advances 90 degrees per pixel
   from the same starting phase on every line, without a line-to-line 180
   degree flip or a vertical comb. The line filters below are 17-tap
   Blackman-windowed sinc low-passes at that sample rate, scaled to sum
   to 4096; their cutoffs are the NTSC-M initial values (luma 4.2 MHz,
   I 1.3 MHz, Q 0.4 MHz) and are not verified against the board's
   actual encoder and receiver. */
#define MIND_TV_PHASE0       0 /* subcarrier phase at the window's left edge */
#define MIND_TV_FILTER_HALF  8
#define MIND_TV_FILTER_TAPS  (2 * MIND_TV_FILTER_HALF + 1)
#define MIND_TV_FILTER_SHIFT 12
#define MIND_TV_FILTER_SCALE (1 << MIND_TV_FILTER_SHIFT)
#define MIND_TV_LINE_PAD     (2 * MIND_TV_FILTER_HALF)
#define MIND_TV_LINE_S_LEN   (MIND_WINDOW_XSIZE + (2 * MIND_TV_LINE_PAD))
#define MIND_TV_LINE_IQ_LEN  (MIND_WINDOW_XSIZE + (2 * MIND_TV_FILTER_HALF))
/* Chroma amplitude relative to the ideal YIQ matrix, Q8 (0.40 here).
   Real composite output through the LM1886/LM1889 path and a TV loses
   chroma amplitude; the value is calibrated approximately from a Vyper
   composite capture and is unverified on other palettes. */
#define MIND_TV_CHROMA_GAIN  102

/* The TV/RGB display encoding is fixed by the emulator's configuration rather
   than by the guest's setup screen or BIOS SET DISPLAY DEVICE call, like CGA's
   Display type option. Black-and-white TV remains driven by U17 P2.4. */
#define MIND_DISPLAY_COMPOSITE 0
#define MIND_DISPLAY_RGB       1

/* The Software Developer's Guide (Display Interrupt Control and VBLANK
   Operations) puts the frame at 16.7 ms with a VBLANK of about 4 ms, so
   the visible picture's 200 lines fill the other 12.7 ms: one line is 63.3 us.
   The display interrupt names one of those lines, 0-199. The default line 199
   ends at early VBLANK, and late VBLANK (INT1) starts about 1 ms later, the
   bottom border, holding through the remaining 3 ms of blanking. */
#define MIND_FRAME_US        (1000000.0 / 60.0)
#define MIND_VBLANK_US       4000.0
#define MIND_VISIBLE_LINES   200
#define MIND_SCAN_LINE_US    ((MIND_FRAME_US - MIND_VBLANK_US) / MIND_VISIBLE_LINES)
#define MIND_VBLANK_START_US (MIND_VISIBLE_LINES * MIND_SCAN_LINE_US + 1000.0)
#define MIND_VBLANK_HOLD_US  3000.0

/* The GCP's command block, as the BIOS lays it out in system RAM. */
#define MIND_GCP_STATUS  0xbfd74
#define MIND_GCP_MODE    0xbfd76
#define MIND_GCP_PACKET  0xbfd78
#define MIND_GCP_SEGMENT 0xbfd7a

typedef struct {
    uint8_t     vram[MIND_VRAM_SIZE];

    uint32_t    intaddr;
    uint16_t    dispctrl;
    uint8_t     scanline;   /* display interrupt scan line, 0-199 (register 2) */
    uint8_t     *indices;   /* palette-index frame, MIND_WINDOW_XSIZE wide */
    uint8_t     borderidx;
    uint16_t    screenpos;
    uint32_t    palette[16];
    uint16_t    palraw[16]; /* palette words as the CPU wrote them */
    int         tv_y[16];   /* TV palette Y/I/Q, 8 fractional bits */
    int         tv_i[16];
    int         tv_q[16];
    int         tv_s[16][4]; /* composite sample per palette index and phase */
    int         overscan;   /* last enable_overscan state used for geometry */
    int         tv_mode;    /* the display device: 1 = television, 0 = RGB monitor */
    int         bw_mode;    /* 0 = colour, 1 = black-and-white television (U17 P2.4) */
    int         field;      /* current field (0 even, 1 odd) for interlaced modes */

    int         tv_line_s[MIND_TV_LINE_S_LEN];
    int         tv_line_i[MIND_TV_LINE_IQ_LEN];
    int         tv_line_q[MIND_TV_LINE_IQ_LEN];
    int         tv_line_c[MIND_TV_LINE_IQ_LEN];

    mem_mapping_t vram_map;
    monitor_t     *monitor;
    pc_timer_t    timer;
    pc_timer_t    scan_timer;
    pc_timer_t    vblank_timer;
    pc_timer_t    vblank_end_timer;
    void        (*irq)(void *priv, int line, int level);
    void         *irq_priv;
    int           gcp_irq; /* the GCP interrupt output, on INT3 with the MCU */
} mindset_vid_t;

static mindset_vid_t *mindset_vid;

static video_timings_t timing_mindset = { .type = VIDEO_BUS };

#ifdef ENABLE_MINDSET_VIDEO_LOG
int mind_vid_do_log = ENABLE_MINDSET_VIDEO_LOG;

static void
mind_vid_log(const char *fmt, ...)
{
    va_list ap;

    if (mind_vid_do_log) {
        va_start(ap, fmt);
        pclog_ex(fmt, ap);
        va_end(ap);
    }
}
#else
#    define mind_vid_log(fmt, ...)
#endif

static uint8_t
mind_vram_read(uint32_t addr, void *priv)
{
    return ((uint8_t *) priv)[addr & (MIND_VRAM_SIZE - 1)];
}

static uint16_t
mind_vram_readw(uint32_t addr, void *priv)
{
    uint8_t *vram = (uint8_t *) priv;
    uint32_t off  = addr & (MIND_VRAM_SIZE - 2);

    return (uint16_t) (vram[off] | (vram[off + 1] << 8));
}

static uint32_t
mind_vram_readl(uint32_t addr, void *priv)
{
    uint8_t *vram = (uint8_t *) priv;
    uint32_t off  = addr & (MIND_VRAM_SIZE - 4);

    return (uint32_t) (vram[off] | (vram[off + 1] << 8) |
                       (vram[off + 2] << 16) | ((uint32_t) vram[off + 3] << 24));
}

static void
mind_vram_write(uint32_t addr, uint8_t val, void *priv)
{
    ((uint8_t *) priv)[addr & (MIND_VRAM_SIZE - 1)] = val;
}

static void
mind_vram_writew(uint32_t addr, uint16_t val, void *priv)
{
    uint8_t *vram = (uint8_t *) priv;
    uint32_t off  = addr & (MIND_VRAM_SIZE - 2);

    vram[off]     = (uint8_t) (val & 0xff);
    vram[off + 1] = (uint8_t) (val >> 8);
}

static void
mind_vram_writel(uint32_t addr, uint32_t val, void *priv)
{
    uint8_t *vram = (uint8_t *) priv;
    uint32_t off  = addr & (MIND_VRAM_SIZE - 4);

    vram[off]     = (uint8_t) (val & 0xff);
    vram[off + 1] = (uint8_t) ((val >> 8) & 0xff);
    vram[off + 2] = (uint8_t) ((val >> 16) & 0xff);
    vram[off + 3] = (uint8_t) (val >> 24);
}

static uint16_t
sw16(uint16_t v)
{
    return (uint16_t) ((v << 8) | (v >> 8));
}

/* The GCP reaches system memory itself; its words are stored big-endian. */
static uint16_t
mind_gcp_read16(uint32_t addr)
{
    addr &= 0xfffff;

    return (uint16_t) ((mem_readb_phys(addr) << 8) | mem_readb_phys(addr + 1));
}

static uint16_t
mind_gcp_read16_le(uint32_t addr)
{
    addr &= 0xfffff;

    return (uint16_t) (mem_readb_phys(addr) | (mem_readb_phys(addr + 1) << 8));
}

static void
mind_gcp_write16(uint32_t addr, uint16_t val)
{
    addr &= 0xfffff;

    mem_writeb_phys(addr, (uint8_t) (val >> 8));
    mem_writeb_phys(addr + 1, (uint8_t) val);
}

static void
mind_gcp_write16_le(uint32_t addr, uint16_t val)
{
    addr &= 0xfffff;

    mem_writeb_phys(addr, (uint8_t) val);
    mem_writeb_phys(addr + 1, (uint8_t) (val >> 8));
}

static uint16_t
mind_msk(int n)
{
    return (uint16_t) ((1u << n) - 1u);
}

/* The eight raster operations the packet's mode word selects. */
static uint16_t
mind_blend_0(uint16_t src, UNUSED(uint16_t dst))
{
    return src;
}

static uint16_t
mind_blend_1(uint16_t src, uint16_t dst)
{
    return (uint16_t) (src & dst);
}

static uint16_t
mind_blend_2(uint16_t src, uint16_t dst)
{
    return (uint16_t) (src | dst);
}

static uint16_t
mind_blend_3(uint16_t src, uint16_t dst)
{
    return (uint16_t) (src ^ dst);
}

static uint16_t
mind_blend_4(uint16_t src, UNUSED(uint16_t dst))
{
    return (uint16_t) ~src;
}

static uint16_t
mind_blend_5(uint16_t src, uint16_t dst)
{
    return (uint16_t) ((~src) & dst);
}

static uint16_t
mind_blend_6(uint16_t src, uint16_t dst)
{
    return (uint16_t) ((~src) | dst);
}

static uint16_t
mind_blend_7(uint16_t src, uint16_t dst)
{
    return (uint16_t) ((~src) ^ dst);
}

static uint16_t (*const mind_blend[8])(uint16_t, uint16_t) = {
    mind_blend_0, mind_blend_1, mind_blend_2, mind_blend_3,
    mind_blend_4, mind_blend_5, mind_blend_6, mind_blend_7
};

/* The BIOS stores the collision pattern and its compare mask in the
   packet's last word: BL is the pixel pattern and BH the compare mask, which
   the byte-swapped word read back as mask-high, pattern-low. A bit set in the
   mask means the bit must match; an all-clear mask matches every pixel. The
   destination pixel is tested before the transfer writes it. */
static int
mind_gcp_collides(uint16_t mode, uint16_t kmask, uint16_t dst, uint16_t changed)
{
    int      pw     = 1 << ((mode >> 11) & 3); /* pixel width in bits */
    uint16_t pbits  = (uint16_t) ((1u << pw) - 1u);
    uint16_t pattern = (uint16_t) (kmask & pbits);
    uint16_t mask    = (uint16_t) (((kmask >> 8) & 0xff) & pbits);
    int      invert  = (mode & 0x0400) ? 1 : 0;

    for (int shift = 0; shift < 16; shift += pw) {
        uint16_t bits = (uint16_t) (pbits << shift);
        uint16_t pix;
        int      hit;

        if ((changed & bits) == 0)
            continue;

        pix = (uint16_t) ((dst >> shift) & pbits);
        hit = (((pix ^ pattern) & mask) == 0);
        if (invert)
            hit = !hit;
        if (hit)
            return 1;
    }

    return 0;
}

/* One 14-word packet: a word copy for the plain cases, otherwise a masked,
   shifted, blended transfer. The mode word is -f-w wnpi ktxm mm--
   with f=fast, w=pixel width, n=invert collision, p=pattern fill,
   i=increment source, k=collision detect, t=transparent, x=right-to-left
   and m the blending mode. Right-to-left is not modelled. A collision is
   reported when the old destination pixel, at a position the transfer
   writes, matches the pattern selected by kmask; fast mode suspends
   collision testing as the hardware does. */
static int
mind_gcp_blit(uint16_t packet_seg, uint16_t packet_adr)
{
    uint32_t base        = (uint32_t) packet_seg << 4;
    uint16_t mode        = mind_gcp_read16(base + ((packet_adr + 0) & 0xffff));
    uint16_t src_adr     = mind_gcp_read16(base + ((packet_adr + 2) & 0xffff));
    uint16_t src_sft     = mind_gcp_read16(base + ((packet_adr + 4) & 0xffff));
    uint16_t dst_adr     = mind_gcp_read16(base + ((packet_adr + 6) & 0xffff));
    uint16_t dst_sft     = mind_gcp_read16(base + ((packet_adr + 8) & 0xffff));
    uint16_t width       = mind_gcp_read16(base + ((packet_adr + 10) & 0xffff));
    uint16_t height      = mind_gcp_read16(base + ((packet_adr + 12) & 0xffff));
    uint16_t sy          = mind_gcp_read16(base + ((packet_adr + 14) & 0xffff));
    uint16_t dy          = mind_gcp_read16(base + ((packet_adr + 16) & 0xffff));
    uint16_t rmask       = mind_gcp_read16(base + ((packet_adr + 18) & 0xffff));
    uint16_t src_seg     = mind_gcp_read16(base + ((packet_adr + 20) & 0xffff));
    uint16_t dst_seg     = mind_gcp_read16(base + ((packet_adr + 22) & 0xffff));
    uint16_t wmask       = mind_gcp_read16(base + ((packet_adr + 24) & 0xffff));
    uint16_t kmask       = mind_gcp_read16(base + ((packet_adr + 26) & 0xffff));
    uint32_t src_base    = (uint32_t) src_seg << 4;
    uint32_t dst_base    = (uint32_t) dst_seg << 4;
    int      collide_en  = ((mode & 0x0080) && !(mode & 0x4000));
    int      collision   = 0;

    if (mode & 0x0200) {
        /* Pattern fill: one word repeated across the destination run. */
        uint16_t src = mind_gcp_read16_le(src_base + src_adr);
        uint16_t cnt = (uint16_t) (width >> 1);

        for (uint16_t w = 0; w < cnt; w++) {
            if (collide_en &&
                mind_gcp_collides(mode, kmask, mind_gcp_read16_le(dst_base + dst_adr), 0xffff))
                collision = 1;
            mind_gcp_write16_le(dst_base + dst_adr, src);
            dst_adr += 2;
        }
    } else if (mode & 0x4000) {
        /* Fast mode: plain word copy, two bytes at a time;
           collision detection is suspended in this mode. */
        uint32_t nw = (uint32_t) ((width + 15) >> 4);

        for (uint32_t y = 0; y < height; y++) {
            uint16_t src_cadr = src_adr;
            uint16_t dst_cadr = dst_adr;

            for (uint32_t w = 0; w < nw; w++) {
                mind_gcp_write16_le(dst_base + dst_cadr,
                                    mind_gcp_read16_le(src_base + src_cadr));
                src_cadr += 2;
                dst_cadr += 2;
            }

            src_adr = (uint16_t) (src_adr + sy);
            dst_adr = (uint16_t) (dst_adr + dy);
        }
    } else {
        uint16_t (*blend)(uint16_t, uint16_t) = mind_blend[(mode >> 2) & 7];

        uint32_t rotated = ((uint32_t) wmask << 16) | wmask;
        uint16_t awmask  = (uint16_t) (rotated >> (15 - dst_sft));
        uint16_t swmask;
        uint16_t mwmask;
        uint16_t ewmask;

        if (dst_sft >= width) {
            swmask = (uint16_t) (mind_msk(dst_sft + 1) & ~mind_msk(dst_sft - width + 1));
            mwmask = 0xffff;
            ewmask = swmask;
        } else {
            swmask = mind_msk(dst_sft + 1);
            mwmask = 0xffff;
            ewmask = (uint16_t) ~mind_msk((dst_sft - width + 1) & 15);
        }

        swmask &= awmask;
        mwmask &= awmask;
        ewmask &= awmask;

        /* Bit c of the run starts dst_sft bits below the top of the first destination
           word and src_sft bits below the top of the first source word, so destination
           word k reads the source at bit (dst_sft - src_sft) + 16k: one word, or two
           when that does not fall on a word boundary. The index is negative for the
           first word when dst_sft < src_sft; that names the word before src_adr,
           whose bits the first-word mask keeps off the destination. */
        int inc  = (mode & 0x0100) ? 1 : 0;
        int from = (int) dst_sft - (int) src_sft;
        uint16_t nw = (uint16_t) (((width + (15 - dst_sft)) + 15) >> 4);

        for (uint32_t y = 0; y < height; y++) {
            uint16_t dst_cadr = dst_adr;
            uint16_t cmask    = swmask;
            uint16_t nw1      = nw;

            do {
                int      bit;
                int      word;
                uint32_t pair;
                uint16_t src;
                uint16_t dst;
                uint16_t res;

                if (inc) {
                    bit  = from + 16 * (int) (nw - nw1);
                    word = (bit - (bit & 15)) / 16;
                    pair = ((uint32_t) mind_gcp_read16(src_base + (uint16_t) (src_adr + 2 * word)) << 16) |
                           mind_gcp_read16(src_base + (uint16_t) (src_adr + 2 * word + 2));
                    src = (uint16_t) ((pair << (bit & 15)) >> 16);
                } else {
                    /* A source that does not increment is one word repeated:
                       its first bit starts the run and the pattern turns
                       with the shift, whatever the source shift says. */
                    uint16_t pat = mind_gcp_read16(src_base + src_adr);

                    src = (uint16_t) ((((uint32_t) pat << 16) | pat) >> (15 - dst_sft));
                }
                src &= rmask;
                dst  = mind_gcp_read16(dst_base + dst_cadr);
                res  = blend(src, dst);

                if (mode & 0x0040) {
                    uint16_t tmask;

                    switch ((mode >> 11) & 3) {
                        case 1:
                            tmask = (uint16_t) ((src >> 1) | src);
                            tmask = (uint16_t) ((tmask & 0x5555) * 3);
                            break;
                        case 2:
                            tmask = (uint16_t) ((src >> 2) | src);
                            tmask = (uint16_t) ((tmask >> 1) | tmask);
                            tmask = (uint16_t) ((tmask & 0x1111) * 0xf);
                            break;
                        case 3:
                            tmask = (uint16_t) ((src >> 4) | src);
                            tmask = (uint16_t) ((tmask >> 2) | tmask);
                            tmask = (uint16_t) ((tmask >> 1) | tmask);
                            tmask = (uint16_t) ((tmask & 0x0101) * 0xff);
                            break;
                        default:
                            tmask = src;
                            break;
                    }

                    cmask &= tmask;
                }

                res = (uint16_t) ((dst & ~cmask) | (res & cmask));

                if (collide_en && mind_gcp_collides(mode, kmask, dst, cmask))
                    collision = 1;

                mind_gcp_write16(dst_base + dst_cadr, res);

                dst_cadr += 2;
                nw1--;
                cmask = (nw1 == 1) ? ewmask : mwmask;
            } while (nw1);

            if (inc)
                src_adr = (uint16_t) (src_adr + sy);

            dst_adr = (uint16_t) (dst_adr + dy);
        }
    }

    return collision;
}

static void
mind_gcp_set_irq(mindset_vid_t *vid, int level)
{
    level = !!level;
    if (vid->gcp_irq == level)
        return;

    vid->gcp_irq = level;
    if (vid->irq != NULL)
        vid->irq(vid->irq_priv, 3, level);
}

/* A kick reads the command block the BIOS leaves in RAM, runs the transfer
   and posts the completion bits the firmware polls for. The done-interrupt
   enable is bit 1 of the byte-swapped global mode word (the BIOS toggles
   bit 9 of the little-endian word at BFD76), while collision detection is
   bit 7 of the packet's mode word (bit 15 of the little-endian word). */
static void
mind_gcp_kick(UNUSED(uint16_t port), UNUSED(uint16_t val), void *priv)
{
    mindset_vid_t *vid         = (mindset_vid_t *) priv;
    uint16_t       packet_seg  = mind_gcp_read16(MIND_GCP_SEGMENT);
    uint16_t       packet_adr  = mind_gcp_read16(MIND_GCP_PACKET);
    uint16_t       global_mode = mind_gcp_read16(MIND_GCP_MODE);
    uint16_t       status;
    int            collision = 0;
    int            done_irq  = (global_mode & 0x0002) ? 1 : 0;

    switch (global_mode & ~0x0002u) {
        case 0x0005:
        case 0x0101:
            collision = mind_gcp_blit(packet_seg, packet_adr);
            break;

        default:
            break;
    }

    status = (uint16_t) ((mem_readw_phys(MIND_GCP_STATUS) & ~0x0400u) | 0x0300u);
    if (collision)
        status |= 0x0400;
    mem_writew_phys(MIND_GCP_STATUS, status);

    if (collision || done_irq)
        mind_gcp_set_irq(vid, 1);
}

/* 8340h acknowledges and clears the GCP interrupt; the BIOS writes zero here
   in its INT 0Fh handler before dispatching the collision/done routine. */
static void
mind_gcp_irq_ack_write(UNUSED(uint16_t port), uint8_t val, void *priv)
{
    if (val == 0)
        mind_gcp_set_irq((mindset_vid_t *) priv, 0);
}

/* Reading a display register picks one of eight views, selected by the low
   three bits of the control word for writes and by bits 4-6 for reads. */
static uint16_t
mind_dispreg_read(mindset_vid_t *vid)
{
    uint16_t ret = 0;

    switch ((vid->dispctrl >> 4) & 7) {
        case 1: /* the display word at the interrupt position, shifted */
            {
                uint32_t byte = vid->intaddr & (MIND_VRAM_SIZE - 2);
                uint16_t v    = (uint16_t) (vid->vram[byte] | (vid->vram[byte + 1] << 8));

                if (vid->intaddr & 1)
                    v >>= 8;

                ret = sw16((uint16_t) (v << 4));
            }
            break;

        case 5: /* the palette upload path wants this set */
            ret = 0x0080;
            break;

        default:
            break;
    }

    return ret;
}

/* One palette word, decoded for the selected display device. Both encodings
   hang off the same 16-bit register: the television takes its 3-bit red,
   green and blue contributions from bits 0-8 (bit 9 keys onto external
   video), while the RGB monitor reads a 4-bit intensity/red/green/blue
   nibble that the BIOS builds into bits 8-11 of the word it posts
   (Software Developer's Guide, figure 4-1).

   There is no output switching anywhere: the board drives the TV/RF,
   composite and RGB connectors at once, and the display processor decodes
   the two field layouts in parallel. The configuration's display device
   only tells the BIOS which format to re-upload the palette in, so the
   attached device is the one that shows the intended colours; attach a TV
   and an RGB monitor together and one of them decodes a palette word that
   was encoded for the other. A single window stands in for the attached
   device, which is why the decode follows the setting. */
static const int mind_tv_cos[4] = { 1, 0, -1, 0 };
static const int mind_tv_sin[4] = { 0, 1, 0, -1 };

static void
mind_palette_update_entry(mindset_vid_t *vid, int idx)
{
    uint16_t d = sw16(vid->palraw[idx]);
    uint8_t  r, g, b;

    if (vid->tv_mode) {
        r = (uint8_t) ((0x49 * (d & 7)) >> 1);
        g = (uint8_t) ((0x49 * ((d & 0x38) >> 3)) >> 1);
        b = (uint8_t) ((0x49 * ((d & 0x1c0) >> 6)) >> 1);

        /* Encode the 3-bit levels into Y/I/Q held with 8 fractional bits
           (the composite line filter works in this fixed-point form). The
           1024-scaled matrices are rounded so white has zero I and Q. */
        vid->tv_y[idx] = (306 * r + 601 * g + 117 * b + 2) / 4;
        vid->tv_i[idx] = (610 * r - 281 * g - 329 * b) / 4;
        vid->tv_q[idx] = (216 * r - 536 * g + 320 * b) / 4;

        int vi = (vid->tv_i[idx] * MIND_TV_CHROMA_GAIN + 128) >> 8;
        int vq = (vid->tv_q[idx] * MIND_TV_CHROMA_GAIN + 128) >> 8;

        for (int p = 0; p < 4; p++)
            vid->tv_s[idx][p] = vid->tv_y[idx] +
                                (vi * mind_tv_cos[p]) +
                                (vq * mind_tv_sin[p]);
    } else {
        /* An on gun is full, an off gun lights up halfway under intensity. */
        static const uint8_t level[2][2] = { { 0x00, 0xaa }, { 0x55, 0xff } };
        unsigned nib = (vid->palraw[idx] >> 8) & 0x0f;

        r = level[(nib >> 3) & 1][(nib >> 2) & 1];
        g = level[(nib >> 3) & 1][(nib >> 1) & 1];
        b = level[(nib >> 3) & 1][nib & 1];
    }

    vid->palette[idx] = ((uint32_t) r << 16) |
                        ((uint32_t) g << 8) | b;
}

/* U17 P2.4 drives the board's black-and-white flip-flop. */
void
mindset_video_set_bw(int bw)
{
    if (mindset_vid == NULL)
        return;

    mindset_vid->bw_mode = !!bw;
}

static void
mind_dispreg_write(mindset_vid_t *vid, uint16_t val)
{
    switch (vid->dispctrl & 7) {
        case 0: /* screen position within the border: bits 8-11 move in X,
                   bits 12-15 move in Y */
            vid->screenpos = val;
            break;

        case 1:
            vid->borderidx = (val >> 8) & 0xf;
            break;

        case 2: /* interrupt position: remember the display address it maps to
                   and the scan line the display interrupt fires on */
            {
                int  intx = (159 - ((val >> 8) & 255)) * ((vid->dispctrl & 0x100) ? 2 : 4);
                int  inty = 199 - (val & 255);
                int  bank = (vid->dispctrl & 0x4000) ? 1 : 0;
                int  ibm  = (vid->dispctrl & 0x2000) ? 1 : 0;
                int  ppb  = (vid->dispctrl & 0x0600) >> 9;
                int  big  = (vid->dispctrl & 0x0100) ? 1 : 0;

                vid->scanline = (uint8_t) ((inty < 0) ? 0 : ((inty > 199) ? 199 : inty));

                if (ibm)
                    vid->intaddr = (uint32_t) ((inty & 1) * 0x2000 + (inty >> 1) * 80 +
                                               (intx >> (3 - big)));
                else {
                    int stepy = (ppb == 2) ? 40 : ((ppb == 1) ? 80 : 160);

                    vid->intaddr = (uint32_t) (inty * stepy + (intx >> (ppb - big + 2)));
                }

                if (bank)
                    vid->intaddr += 16000;
            }
            break;

        case 4: /* palette entry: written to the border index */
            vid->palraw[vid->borderidx] = val;
            mind_palette_update_entry(vid, vid->borderidx);
            vid->borderidx = (vid->borderidx + 1) & 0xf;
            break;

        default:
            break;
    }
}

static uint8_t
mind_dispreg_read8(uint16_t port, void *priv)
{
    uint16_t v = mind_dispreg_read((mindset_vid_t *) priv);

    return (port & 1) ? (uint8_t) (v >> 8) : (uint8_t) (v & 0xff);
}

static uint16_t
mind_dispreg_read16(UNUSED(uint16_t port), void *priv)
{
    return mind_dispreg_read((mindset_vid_t *) priv);
}

static void
mind_dispreg_write8(uint16_t port, uint8_t val, void *priv)
{
    mindset_vid_t *vid = (mindset_vid_t *) priv;
    uint16_t       cur = mind_dispreg_read(vid);

    if (port & 1)
        mind_dispreg_write(vid, (uint16_t) ((cur & 0x00ff) | (val << 8)));
    else
        mind_dispreg_write(vid, (uint16_t) ((cur & 0xff00) | val));
}

static void
mind_dispreg_write16(UNUSED(uint16_t port), uint16_t val, void *priv)
{
    mind_dispreg_write((mindset_vid_t *) priv, val);
}

static uint16_t
mind_dispctrl_read16(UNUSED(uint16_t port), void *priv)
{
    return ((mindset_vid_t *) priv)->dispctrl;
}

static uint8_t
mind_dispctrl_read8(uint16_t port, void *priv)
{
    uint16_t v   = ((mindset_vid_t *) priv)->dispctrl;
    uint8_t  ret = (port & 1) ? (uint8_t) (v >> 8) : (uint8_t) (v & 0xff);

    return ret;
}

static void
mind_dispctrl_write16(UNUSED(uint16_t port), uint16_t val, void *priv)
{
    ((mindset_vid_t *) priv)->dispctrl = val;
}

static void
mind_dispctrl_write8(uint16_t port, uint8_t val, void *priv)
{
    mindset_vid_t *vid = (mindset_vid_t *) priv;

    if (port & 1)
        vid->dispctrl = (uint16_t) ((vid->dispctrl & 0x00ff) | (val << 8));
    else
        vid->dispctrl = (uint16_t) ((vid->dispctrl & 0xff00) | val);
}

/* Two separate interrupt lines leave the display: the scan-line compare pulls
   INT2 for a moment on its programmed line, while late VBLANK raises INT1 at
   the start of the vertical flyback and holds it through the rest of the
   blanking period. */
static void
mind_vblank_start(void *priv)
{
    mindset_vid_t *vid = (mindset_vid_t *) priv;

    if (vid->irq != NULL) {
        vid->irq(vid->irq_priv, 1, 1);
        timer_set_delay_u64(&vid->vblank_end_timer, (uint64_t) (TIMER_USEC * MIND_VBLANK_HOLD_US));
    }
}

static void
mind_vblank_end(void *priv)
{
    mindset_vid_t *vid = (mindset_vid_t *) priv;

    if (vid->irq != NULL)
        vid->irq(vid->irq_priv, 1, 0);
}

static void
mind_scan_lower(void *priv)
{
    mindset_vid_t *vid = (mindset_vid_t *) priv;

    if (vid->irq != NULL)
        vid->irq(vid->irq_priv, 2, 0);
}

static void
mind_scan_raise(void *priv)
{
    mindset_vid_t *vid = (mindset_vid_t *) priv;

    if (vid->irq != NULL) {
        vid->irq(vid->irq_priv, 2, 1);
        timer_set_delay_u64(&vid->scan_timer, 10 * TIMER_USEC);
        vid->scan_timer.callback = mind_scan_lower;
    }
}

void
mindset_video_set_irq(void (*cb)(void *priv, int line, int level), void *priv)
{
    if (mindset_vid == NULL)
        return;

    mindset_vid->irq      = cb;
    mindset_vid->irq_priv = priv;
}

static int
mind_overscan_shift(int nibble)
{
    if (nibble < 0)
        nibble = 0;
    if (nibble > 15)
        nibble = 15;
    return nibble * MIND_OVERSCAN_STEP;
}

static void
mind_screenpos_offsets(uint16_t screenpos, int *ox, int *oy)
{
    *ox = mind_overscan_shift((int) ((screenpos >> 8) & 15));
    *oy = mind_overscan_shift((int) ((screenpos >> 12) & 15));
}

/* 17-tap Blackman-windowed sinc low-pass filters, coefficients scaled to
   sum to 4096: luma 4.2 MHz, I 1.3 MHz and Q 0.4 MHz at 14.318181 MHz. */
static const int mind_tv_luma_fir[MIND_TV_FILTER_TAPS] = {
    0, 1, -14, 9, 98, -165, -261, 1179, 2402,
    1179, -261, -165, 98, 9, -14, 1, 0
};
static const int mind_tv_i_fir[MIND_TV_FILTER_TAPS] = {
    0, -2, -5, 14, 94, 269, 516, 743, 838,
    743, 516, 269, 94, 14, -5, -2, 0
};
static const int mind_tv_q_fir[MIND_TV_FILTER_TAPS] = {
    0, 7, 35, 95, 197, 334, 477, 588, 630,
    588, 477, 334, 197, 95, 35, 7, 0
};

/* Build one extended composite line from the palette-index frame. The pad
   is a multiple of four pixels, so the phase at the start of the extended
   line equals the phase at window column zero; the border colour fills the
   context outside the window on both sides. */
static void
mind_tv_build_s(const mindset_vid_t *vid, const uint8_t *row, int border,
                int *s)
{
    int phase_base = MIND_TV_PHASE0 & 3;
    int x;

    for (x = 0; x < MIND_TV_LINE_S_LEN; x++) {
        int xo  = x - MIND_TV_LINE_PAD;
        int p   = (phase_base + x) & 3;
        int idx = ((xo < 0) || (xo >= MIND_WINDOW_XSIZE)) ? border : row[xo];

        s[x] = vid->tv_s[idx][p];
    }
}

/* Turn one row of palette indices into composite video samples, demodulate
   I and Q, remove the reconstructed chroma from the luma path and convert
   back to RGB. Like the CGA composite model, the phase starts at the same
   value on every line: there is no line-to-line 180 degree flip and no
   vertical comb, so a row never depends on its neighbours. */
static void
mind_tv_filter_line(mindset_vid_t *vid, int y, uint32_t *dest)
{
    const uint8_t *row        = vid->indices + (y * MIND_WINDOW_XSIZE);
    int            pad        = MIND_TV_LINE_PAD;
    int            border     = vid->borderidx;
    int            phase_base = MIND_TV_PHASE0 & 3;
    int           *ibuf       = vid->tv_line_i;
    int           *qbuf       = vid->tv_line_q;
    int           *cbuf       = vid->tv_line_c;
    int           *s          = vid->tv_line_s;
    int            x;
    int            k;

    mind_tv_build_s(vid, row, border, s);

    for (x = 0; x < MIND_TV_LINE_IQ_LEN; x++) {
        int xe    = MIND_TV_FILTER_HALF + x;
        int sum_i = 0;
        int sum_q = 0;
        int i_q8;
        int q_q8;
        int p;

        for (k = 0; k < MIND_TV_FILTER_TAPS; k++) {
            int idx = xe - MIND_TV_FILTER_HALF + k;

            p = (phase_base + idx) & 3;
            if (mind_tv_cos[p] != 0)
                sum_i += s[idx] * mind_tv_cos[p] * mind_tv_i_fir[k];
            if (mind_tv_sin[p] != 0)
                sum_q += s[idx] * mind_tv_sin[p] * mind_tv_q_fir[k];
        }

        /* FIR gain is 1 at baseband; the product with the carrier leaves
           half the demodulated amplitude, hence the factor of two. */
        i_q8    = ((sum_i * 2) + (MIND_TV_FILTER_SCALE / 2)) >> MIND_TV_FILTER_SHIFT;
        q_q8    = ((sum_q * 2) + (MIND_TV_FILTER_SCALE / 2)) >> MIND_TV_FILTER_SHIFT;
        p       = (phase_base + xe) & 3;
        ibuf[x] = i_q8;
        qbuf[x] = q_q8;
        cbuf[x] = (i_q8 * mind_tv_cos[p]) + (q_q8 * mind_tv_sin[p]);
    }

    for (x = 0; x < MIND_WINDOW_XSIZE; x++) {
        int sum_y = 0;
        int y_q8;
        int i_q8 = ibuf[x + MIND_TV_FILTER_HALF];
        int q_q8 = qbuf[x + MIND_TV_FILTER_HALF];
        int r_q8;
        int g_q8;
        int b_q8;
        int r;
        int g;
        int b;

        for (k = 0; k < MIND_TV_FILTER_TAPS; k++) {
            int xo = x - MIND_TV_FILTER_HALF + k;

            sum_y += (s[xo + pad] - cbuf[xo + MIND_TV_FILTER_HALF]) *
                     mind_tv_luma_fir[k];
        }
        y_q8 = (sum_y + (MIND_TV_FILTER_SCALE / 2)) >> MIND_TV_FILTER_SHIFT;

        /* NTSC YIQ inverse matrix, scaled by 256. */
        r_q8 = y_q8 + ((245 * i_q8 + 159 * q_q8 + 128) >> 8);
        g_q8 = y_q8 + ((-70 * i_q8 - 166 * q_q8 + 128) >> 8);
        b_q8 = y_q8 + ((-283 * i_q8 + 436 * q_q8 + 128) >> 8);

        r = (r_q8 + 128) >> 8;
        g = (g_q8 + 128) >> 8;
        b = (b_q8 + 128) >> 8;

        if (r < 0)
            r = 0;
        else if (r > 255)
            r = 255;
        if (g < 0)
            g = 0;
        else if (g > 255)
            g = 255;
        if (b < 0)
            b = 0;
        else if (b > 255)
            b = 255;

        dest[x] = ((uint32_t) r << 16) | ((uint32_t) g << 8) | (uint32_t) b;
    }
}

/* A black-and-white television receives only the luminance component: keep
   the same luma bandwidth limit and border context, but skip the colour
   subcarrier, demodulation and inverse matrix. */
static void
mind_tv_filter_line_bw(mindset_vid_t *vid, int y, uint32_t *dest)
{
    const uint8_t *row      = vid->indices + (y * MIND_WINDOW_XSIZE);
    int            border   = vid->borderidx;
    int           *scanline = vid->tv_line_s;
    int            x;
    int            k;

    for (x = 0; x < MIND_TV_LINE_S_LEN; x++) {
        int xo  = x - MIND_TV_LINE_PAD;
        int idx = ((xo < 0) || (xo >= MIND_WINDOW_XSIZE)) ? border : row[xo];

        scanline[x] = vid->tv_y[idx];
    }

    for (x = 0; x < MIND_WINDOW_XSIZE; x++) {
        int sum_y = 0;
        int y_q8;
        int y_8;

        for (k = 0; k < MIND_TV_FILTER_TAPS; k++) {
            int xo = x - MIND_TV_FILTER_HALF + k;

            sum_y += scanline[xo + MIND_TV_LINE_PAD] * mind_tv_luma_fir[k];
        }
        y_q8 = (sum_y + (MIND_TV_FILTER_SCALE / 2)) >> MIND_TV_FILTER_SHIFT;

        y_8 = (y_q8 + 128) >> 8;
        if (y_8 < 0)
            y_8 = 0;
        else if (y_8 > 255)
            y_8 = 255;

        dest[x] = ((uint32_t) y_8 << 16) | ((uint32_t) y_8 << 8) | (uint32_t) y_8;
    }
}

/* Interlaced output: 400-line native graphics are interlaced by definition;
   the interlaced sync feature (control word bit7, SET DISPLAY SYNC FEATURES)
   also interlaced 200-line graphics, text and IBM-compatible modes. */
static bool
mind_is_interlaced(const mindset_vid_t *vid)
{
    const uint16_t d = vid->dispctrl;

    if (d & 0x2000)
        return (d & 0x0080) != 0;
    if ((d & 0x5700) == 0x5500)
        return (d & 0x0080) != 0;
    return (d & 0x0080) != 0 || (d & 0x0800) != 0;
}

static void
mind_render(mindset_vid_t *vid)
{
    int         ox, oy;
    uint8_t    *frame  = vid->indices;
    bitmap_t   *bitmap = vid->monitor->target_buffer;
    const bool  interlaced   = mind_is_interlaced(vid);
    const int   field_parity = vid->field & 1;

    mind_screenpos_offsets(vid->screenpos, &ox, &oy);

    if (!interlaced) {
        memset(frame, vid->borderidx, MIND_WINDOW_XSIZE * MIND_WINDOW_YSIZE);
    } else {
        /* Each field owns the active scan lines whose row parity matches
           it; keep the other field's picture and only refresh the border. */
        for (int y = 0; y < MIND_WINDOW_YSIZE; y++) {
            uint8_t *row = frame + (y * MIND_WINDOW_XSIZE);

            if (y < oy || y >= (oy + MIND_YSIZE) ||
                (((y - oy) & 1) == field_parity)) {
                memset(row, vid->borderidx, MIND_WINDOW_XSIZE);
            } else {
                memset(row, vid->borderidx, ox);
                memset(row + ox + MIND_XSIZE, vid->borderidx,
                       MIND_WINDOW_XSIZE - (ox + MIND_XSIZE));
            }
        }
    }

    /* Text mode: 40x25 cells of character|attribute in the first plane and a
       de-interleaved font at 2000h, one 256-character strip per glyph row.
       The CPU composes the screen in that plane, so the renderer scans it
       directly; each glyph row is doubled into the two fields like the
       bitmap modes. A cell covers 16 pixels, not 8: the plane holds forty
       cells per row (eighty bytes) and the picture is 640 wide, so the glyph
       is doubled across, which is what puts the whole 40-column line on
       screen. All three control bits are needed: 1000h alone stays set for
       the plain 2bpp bitmap (9300h), and 4000h alone rides along with the
       1bpp bitmap the BIOS composes 80-column text in (0xD200h, 640 wide by
       200 lines, doubled into the two fields), which the bitmap path below
       draws. The character generator itself is selected by 0100h, the
       double-width bit, together with the 0400h pixel order the BIOS's
       40-column entry (C500h) carries. The native double-buffered bitmaps
       show their second frame buffer with 5000h set too (D300h for the
       four-colour 320-pixel mode), so 0100h alone would send every other
       frame of a page-flipping program to this path. */
    if ((vid->dispctrl & 0x5700) == 0x5500) {
        const uint8_t *font = vid->vram + 0x2000;

        for (int row = 0; row < 25; row++) {
            for (int col = 0; col < 40; col++) {
                uint8_t cell = vid->vram[((row * 40) + col) * 2];

                for (int line = 0; line < 8; line++) {
                    uint8_t  bits  = font[(line * 0x100) + cell];
                    int      out   = 2 * ((row * 8) + line) + (interlaced ? field_parity : 0);
                    uint8_t *p0    = &frame[(oy + out) * MIND_WINDOW_XSIZE + ox + (col * 16)];
                    uint8_t *p1    = interlaced
                                         ? NULL
                                         : &frame[(oy + 2 * ((row * 8) + line) + 1) * MIND_WINDOW_XSIZE + ox + (col * 16)];

                    for (int b = 0; b < 8; b++) {
                        uint8_t index = (bits >> (7 - b)) & 1;

                        p0[(2 * b)]     = index;
                        p0[(2 * b) + 1] = index;
                        if (p1 != NULL) {
                            p1[(2 * b)]     = index;
                            p1[(2 * b) + 1] = index;
                        }
                    }
                }
            }
        }

        goto output;
    }

    if (!(vid->dispctrl & 0x2000)) {
        /* Native formats: display RAM is read as a stream of 16-bit words with
           their halves swapped, most significant pixel first. The control word
           picks the pixel depth, whether a source pixel covers two on screen, and
           whether one word covers two scan lines or the frame is stored line by line. */
        const uint8_t *src      = vid->vram + ((vid->dispctrl & 0x4000) ? 16000 : 0);
        int            large    = (vid->dispctrl & 0x0100) ? 1 : 0;
        int            inter    = (vid->dispctrl & 0x0800) ? 1 : 0;
        int            order    = (vid->dispctrl & 0x0600) >> 9;
        int            bpp;
        int            width;
        int            lines;
        int            doubled;
        int            per_word;

        if (large) {
            bpp     = (order == 2) ? 1 : ((order == 1) ? 2 : 4);
            width   = 320;
            doubled = 1;
        } else {
            bpp     = (order == 0) ? 2 : 1;
            width   = 640;
            doubled = 0;
        }

        per_word = 16 / bpp;
        lines    = inter ? 400 : 200;

        {
            const int row_bytes = (width / per_word) * 2;

            for (int row = 0; row < lines; row++) {
                int outrow;

                /* In a 400-line interlaced picture each field scans every other
                   source line. In a 200-line picture with interlaced sync each
                   source row fills its pair's current field only. */
                if (inter && interlaced && ((row & 1) != field_parity)) {
                    src += row_bytes;
                    continue;
                }

                if (inter)
                    outrow = row;
                else
                    outrow = (2 * row) + (interlaced ? field_parity : 0);

                const uint8_t *word = src;
                uint8_t       *p0   = &frame[(oy + outrow) * MIND_WINDOW_XSIZE + ox];
                uint8_t       *p1   = (!inter && !interlaced)
                                          ? &frame[(oy + (2 * row) + 1) * MIND_WINDOW_XSIZE + ox]
                                          : NULL;

                for (int x = 0; x < width; x += per_word) {
                    uint16_t sv = sw16((uint16_t) (word[0] | (word[1] << 8)));

                    word += 2;

                    for (int i = 0; i < per_word; i++) {
                        int index;
                        int at;

                        if (bpp == 4)
                            index = (sv >> (12 - (4 * i))) & 15;
                        else if (bpp == 2) {
                            static const int pal_half[4] = { 0, 1, 4, 5 };
                            static const int pal_line[4] = { 0, 4, 8, 12 };

                            index = large ? pal_half[(sv >> (14 - (2 * i))) & 3]
                                          : pal_line[(sv >> (14 - (2 * i))) & 3];
                        } else {
                            static const int pal_one[2] = { 0, 4 };

                            index = ((order == 2) && large) ? ((sv >> (15 - i)) & 1)
                                                            : pal_one[(sv >> (15 - i)) & 1];
                        }

                        /* A doubled source pixel covers two on screen, so the run
                           the word writes is twice its pixel count: the address
                           has to scale the whole position, not just the pixel
                           inside the word, or consecutive words overwrite half
                           of each other and the picture comes out half width. */
                        at = (x + i) * (doubled ? 2 : 1);
                        p0[at] = (uint8_t) index;

                        if (doubled)
                            p0[at + 1] = (uint8_t) index;

                        if (p1 != NULL) {
                            p1[at] = (uint8_t) index;

                            if (doubled)
                                p1[at + 1] = (uint8_t) index;
                        }
                    }
                }

                src = word;
            }
        }

        goto output;
    }

    /* IBM-compatible formats: the display word is fetched as a 16-bit value
       whose halves are swapped, and each source row is drawn twice into the
       two fields so that 200 source lines fill 400. */
    const uint8_t *base         = vid->vram + ((vid->dispctrl & 0x4000) ? 16000 : 0);
    const int      out_field_lo = interlaced ? field_parity : 0;
    const int      out_field_hi = interlaced ? field_parity : 1;

    if (vid->dispctrl & 0x0100) {
        static const int palind[4] = { 0, 1, 4, 5 };

        for (int out_field = out_field_lo; out_field <= out_field_hi; out_field++) {
            for (uint32_t yy = 0; yy < 2; yy++) {
                const uint8_t *src = base + (yy * 8192);

                for (uint32_t y = yy; y < 200; y += 2) {
                    uint8_t *dest = &frame[(oy + 2 * y + out_field) * MIND_WINDOW_XSIZE + ox];

                    for (uint32_t x = 0; x < 320; x += 8) {
                        uint16_t sv = sw16((uint16_t) (src[0] | (src[1] << 8)));

                        src += 2;

                        for (uint32_t xx = 0; xx < 8; xx++) {
                            uint8_t index = (uint8_t) palind[(sv >> (14 - 2 * xx)) & 3];

                            *dest++ = index;
                            *dest++ = index;
                        }
                    }
                }
            }
        }

        goto output;
    }

    {
        static const int palind[2] = { 0, 4 };

        for (int out_field = out_field_lo; out_field <= out_field_hi; out_field++) {
            for (uint32_t yy = 0; yy < 2; yy++) {
                const uint8_t *src = base + (yy * 8192);

                for (uint32_t y = yy; y < 200; y += 2) {
                    uint8_t *dest = &frame[(oy + 2 * y + out_field) * MIND_WINDOW_XSIZE + ox];

                    for (uint32_t x = 0; x < 640; x += 16) {
                        uint16_t sv = sw16((uint16_t) (src[0] | (src[1] << 8)));

                        src += 2;

                        for (uint32_t xx = 0; xx < 16; xx++) {
                            *dest++ = (uint8_t) palind[(sv >> (15 - xx)) & 1];
                        }
                    }
                }
            }
        }
    }

output:
    if (vid->tv_mode) {
        for (int y = 0; y < MIND_WINDOW_YSIZE; y++) {
            if (vid->bw_mode)
                mind_tv_filter_line_bw(vid, y, bitmap->line[y]);
            else
                mind_tv_filter_line(vid, y, bitmap->line[y]);
        }
    } else {
        for (int y = 0; y < MIND_WINDOW_YSIZE; y++) {
            uint32_t      *dest = bitmap->line[y];
            const uint8_t *row  = frame + (y * MIND_WINDOW_XSIZE);

            for (int x = 0; x < MIND_WINDOW_XSIZE; x++)
                dest[x] = vid->palette[row[x]];
        }
    }
}

static void
mind_poll(void *priv)
{
    mindset_vid_t *vid   = (mindset_vid_t *) priv;
    int            x_add = enable_overscan ? MIND_OVERSCAN_X : 0;
    int            y_add = enable_overscan ? MIND_OVERSCAN_Y : 0;
    int            ox, oy;

    timer_advance_u64(&vid->timer, (uint64_t) (TIMER_USEC * MIND_FRAME_US));

    if (video_force_resize_get_monitor(vid->monitor) ||
        (vid->monitor->mon_xsize != MIND_XSIZE) ||
        (vid->monitor->mon_ysize != MIND_YSIZE) ||
        (vid->overscan != (enable_overscan ? 1 : 0))) {
        vid->monitor->mon_xsize = MIND_XSIZE;
        vid->monitor->mon_ysize = MIND_YSIZE;
        vid->overscan           = enable_overscan ? 1 : 0;
        set_screen_size_monitor(MIND_XSIZE + x_add,
                                MIND_YSIZE + y_add,
                                vid->monitor);

        if (video_force_resize_get_monitor(vid->monitor))
            video_force_resize_set_monitor(0, vid->monitor);
    }

    video_wait_for_buffer_monitor(vid->monitor);

    mind_render(vid);
    vid->monitor->mon_interlace = mind_is_interlaced(vid);

    mind_screenpos_offsets(vid->screenpos, &ox, &oy);

    if (enable_overscan)
        video_blit_memtoscreen_monitor(0, 0, MIND_WINDOW_XSIZE,
                                       MIND_WINDOW_YSIZE, vid->monitor);
    else
        video_blit_memtoscreen_monitor(ox, oy, MIND_XSIZE,
                                       MIND_YSIZE, vid->monitor);

    /* Nothing is signalled until the BIOS has programmed the display: until
       then the board has not enabled the raster, and a stray request would
       arrive before the guest has any handler installed. */
    if ((vid->irq != NULL) && (vid->dispctrl != 0x0000)) {
        /* late VBLANK: starts after the last visible line and its bottom
           border, and holds through the remaining blanking period. */
        timer_set_delay_u64(&vid->vblank_timer, (uint64_t) (TIMER_USEC * MIND_VBLANK_START_US));
        vid->vblank_timer.callback = mind_vblank_start;

        /* the scan-line compare: a short pulse on the line the display interrupt register names. */
        timer_set_delay_u64(&vid->scan_timer, (uint64_t) (TIMER_USEC * ((double) vid->scanline * MIND_SCAN_LINE_US)));
        vid->scan_timer.callback = mind_scan_raise;
    }

    vid->monitor->mon_res_x = vid->monitor->mon_xsize;
    vid->monitor->mon_res_y = vid->monitor->mon_ysize;
    vid->monitor->mon_bpp   = 8;

    vid->field ^= 1;
    frames++;
}

static void *
mind_vid_init(UNUSED(const device_t *info))
{
    int            display_type = device_get_config_int("display_type");
    mindset_vid_t *vid          = (mindset_vid_t *) calloc(1, sizeof(mindset_vid_t));

    if (vid == NULL)
        return NULL;

    vid->monitor = video_monitor_pending;

    if (vid->monitor == NULL) {
        free(vid);
        return NULL;
    }

    vid->indices = (uint8_t *) calloc(MIND_WINDOW_XSIZE * MIND_WINDOW_YSIZE, 1);

    if (vid->indices == NULL) {
        free(vid);
        return NULL;
    }

    mindset_vid   = vid;
    vid->scanline = 199; /* the display interrupt starts on the last line */
    vid->tv_mode  = (display_type != MIND_DISPLAY_RGB);
    vid->bw_mode  = 0;

    /* Until the guest uploads a palette the display shows the mono ramp the
       board powers up with; the BIOS only sends colours once it believes the
       display processor passed its self-test. All non-zero entries are TV
       white (3-bit R/G/B all set), which the RGB decoding also sees as a
       white nibble. */
    for (int i = 0; i < 16; i++)
        vid->palraw[i] = (i == 0) ? 0 : sw16(0x01ff);
    for (int i = 0; i < 16; i++)
        mind_palette_update_entry(vid, i);

    video_inform_card(NULL, &timing_mindset, VIDEO_FLAG_TYPE_SPECIAL, vid->monitor);

    vid->monitor->mon_overscan_x = MIND_OVERSCAN_X;
    vid->monitor->mon_overscan_y = MIND_OVERSCAN_Y;

    /* The display RAM window: the CPU and the blitter both come through here,
       so the device that owns the memory owns the mapping too. */
    mem_mapping_add(&vid->vram_map, MIND_VRAM_BASE, MIND_VRAM_SIZE,
                    mind_vram_read, mind_vram_readw, mind_vram_readl,
                    mind_vram_write, mind_vram_writew, mind_vram_writel,
                    NULL, MEM_MAPPING_EXTERNAL, vid->vram);

    io_sethandler(0x8300, 0x0002,
                  NULL, NULL, NULL,
                  NULL, mind_gcp_kick, NULL, vid);
    io_sethandler(0x8320, 0x0002,
                  mind_dispreg_read8, mind_dispreg_read16, NULL,
                  mind_dispreg_write8, mind_dispreg_write16, NULL, vid);
    io_sethandler(0x8322, 0x0002,
                  mind_dispctrl_read8, mind_dispctrl_read16, NULL,
                  mind_dispctrl_write8, mind_dispctrl_write16, NULL, vid);
    io_sethandler(0x8340, 0x0001,
                  NULL, NULL, NULL,
                  mind_gcp_irq_ack_write, NULL, NULL, vid);

    timer_add(&vid->vblank_timer, mind_vblank_start, vid, 0);
    timer_add(&vid->vblank_end_timer, mind_vblank_end, vid, 0);
    timer_add(&vid->scan_timer, mind_scan_raise, vid, 0);
    timer_add(&vid->timer, mind_poll, vid, 1);
    timer_set_delay_u64(&vid->timer, (uint64_t) (TIMER_USEC * MIND_FRAME_US));

    mind_vid_log("[MIND] display: 32 KB vram at %05X, GCP ports 8300/8320/8322\n",
          MIND_VRAM_BASE);

    return vid;
}

static void
mind_vid_close(void *priv)
{
    mindset_vid_t *vid = (mindset_vid_t *) priv;

    free(vid->indices);
    free(vid);
    mindset_vid = NULL;
}

static void
mind_vid_speed_changed(UNUSED(void *priv))
{
    /* The display runs from its own crystal; the CPU speed is irrelevant. */
}

static const device_config_t mind_vid_config[] = {
  // clang-format off
    {
        .name           = "display_type",
        .description    = "Display type",
        .type           = CONFIG_SELECTION,
        .default_string = NULL,
        .default_int    = MIND_DISPLAY_COMPOSITE,
        .file_filter    = NULL,
        .spinner        = { 0 },
        .selection      = {
            { .description = "Composite (TV)", .value = MIND_DISPLAY_COMPOSITE },
            { .description = "RGB (Monitor)",  .value = MIND_DISPLAY_RGB       },
            { .description = ""                                                }
        },
        .bios           = { { 0 } }
    },
    { .name = "", .description = "", .type = CONFIG_END }
  // clang-format on
};

const device_t mindset_video_device = {
    .name          = "Mindset Personal Computer Display",
    .internal_name = "mindset_video",
    .flags         = 0,
    .local         = 0,
    .init          = mind_vid_init,
    .close         = mind_vid_close,
    .reset         = NULL,
    .available     = NULL,
    .speed_changed = mind_vid_speed_changed,
    .force_redraw  = NULL,
    .config        = mind_vid_config
};
