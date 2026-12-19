/*
 * 86Box    A hypervisor and IBM PC system emulator that specializes in
 *          running old operating systems and software designed for IBM
 *          PC systems and compatibles from 1981 through fairly recent
 *          system designs based on the PCI bus.
 *
 *          This file is part of the 86Box distribution.
 *
 *          S3 Scenic/MX2 MPEG-1 audio/video decoder (data book DB020-0.2,
 *          June 1995) on an S3 card's Scenic Highway, with an S3 Sonic/AD
 *          audio DAC (DB021-A) on its serial port.
 *
 *          The data book documents the Scenic Highway (module 0), the
 *          memory interface (2), the serial port (3) and the digitizer
 *          port (5). The decoder, timer and DMA registers come from S3's
 *          drivers (CP3.DLL, S3VDE.DLL, S3ADE.DLL, RFMK2V.DLL, 1996):
 *
 *          The host reaches registers and the 1 MB private DRAM through
 *          the S3 chip's LPB Direct Read/Write registers (MMFF14/MMFF18);
 *          bursts through the LPB output FIFO (MMFF40-5C) go to DRAM at
 *          the address in R0028, which they advance, each doubleword most
 *          significant byte first (so the video bitstream lies in DRAM in
 *          stream order).
 *
 *          Video: the host demultiplexes and parses the stream itself.
 *          It loads the quantizer matrices (R015C, index << 8 | value,
 *          64 intra then 64 non-intra), the picture size in macroblocks
 *          (R0168, rows << 8 | columns) and the bitstream ring (R0204 to
 *          R0208 + 2) in DRAM, then has one picture decoded at a time:
 *          into one of two register sets (R0154 bit 0 says which is
 *          free) it writes the two reference frames (R0100-0114 or
 *          R0124-0138, Y and the two chroma planes each), the
 *          destination frame (R0118-0120 or R013C-0144) and the address
 *          of the picture's start code in the ring (R016C or R0170), and
 *          R0164 = 1 starts it. R0148 is the decoder's status (bit 22:
 *          idle). Frames are planar 4:2:0, the luma width rounded up to
 *          a macroblock. The picture is decoded by pl_mpeg's picture
 *          decoder, its references and result living in the MX2's DRAM.
 *
 *          The frame on display is at R0038/R0040/R0048 (luma, and the
 *          chroma planes as in the decode registers), R0058 the luma
 *          width in words (twice), R002C the luma size in words; R0034
 *          bits 4/6 start the output, bit 7 stops it, bit 8 reads as
 *          running. The MX2 sends it over the Scenic Highway as 4:2:2,
 *          Cb-Y0-Cr-Y1, or Y0-Cb-Y1-Cr with R0050 bit 5.
 *
 *          The timer (R0404 count, R040C compare, R0408 arm, R0410 bit
 *          15 run and 14:0 the MCLK divider, 444 for 90 kHz) keeps the
 *          system time. R0414 holds the interrupt status (10:0, read to
 *          clear) and mask (26:16, set masks): 0 the timer, 3 a half of
 *          the audio staging buffer taken, 4 the audio output reaching
 *          the place in R021C (bit 20 enables it).
 *
 *          Audio: the host decodes the MPEG audio itself as far as the
 *          dequantized subband samples (S3ADE.DLL, FMPDRVS3.EXE), 16-bit
 *          (1.0 = 32768), a time slot at a time: 32 subbands left, 32
 *          right, in its own byte order. It stages them in a double
 *          buffer just below the decoder's ring (R0220 start, R0228 last
 *          word, both the same size), with two 6-dword big-endian
 *          descriptors in DRAM (R0704 holds the descriptor address on
 *          init; R0708/R070C command slots 0 and 1: bits 12:11 dst/src
 *          half, 10:8 init/full/partial, bit 3 start, bit 4 data, and
 *          R0710 reports busy/active/starved in bits 3/4/5). The chip
 *          takes the descriptor's length (or a full half) into its ring
 *          when there is room, raising interrupt 3 for the host to
 *          refill it, and runs the samples through the MPEG polyphase
 *          synthesis filter (pl_mpeg's) to the Sonic/AD, at 32, 44.1 or
 *          48 kHz (R0300 3:2) or its PLL's rate (R0308). R021C points
 *          into the ring at the samples of a frame with a time stamp:
 *          interrupt 4 when they play. It runs while R022C bit 0 is set
 *          and R0300 bit 0 (disable) is clear; bit 7 (freeze) holds the
 *          output, 9:8 mute it.
 *
 *          The interrupt goes to INTA (R0020 bit 11) or one of the ISA
 *          lines IRQA-E (R0020 15:13), which the board wires to an IRQ.
 *
 *          Video input: the VPX 3220A uses the S3 accelerator's LPB serial
 *          port. The Philips SAA7110 normally uses the MX2's own I2C port
 *          (R0060) and 16-bit Digitized Video Port (DB020 fig. 6-16).
 *          Diamond's SAA7110 profile uses the accelerator's LPB serial
 *          port (MMFF20) and Video 8 In capture mode. Either way the
 *          SAA7110 answers at I2C address 9Eh/9Fh, the only one the
 *          Diamond RFMK2V driver supports.
 *          With the DVP enabled (R0500 bit 0), the MX2 passes each field
 *          over the Scenic Highway, Cb-Y0-Cr-Y1 or, with bit 5 set,
 *          Y0-Cb-Y1-Cr. Decoded MPEG pictures stop meanwhile. The VPX can
 *          also feed the LPB directly in Video 8 In or Video 16 mode.
 */
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <wchar.h>
#include <math.h>
#define HAVE_STDARG_H
#include <86box/86box.h>
#include <86box/i2c.h>
#include <86box/timer.h>
#include <86box/pic.h>
#include <86box/sound.h>
#include <86box/video.h>
#include <86box/plat_unused.h>
#include <86box/vid_video_input.h>
#include <86box/vid_philips_tuner.h>
#include <86box/vid_vpx3225d.h>
#include <86box/vid_s3_scenic_mx2.h>

#define PLM_NO_STDIO
#define PL_MPEG_IMPLEMENTATION
#ifdef __GNUC__
#    pragma GCC diagnostic push
#    pragma GCC diagnostic ignored "-Wunused-function"
#    pragma GCC diagnostic ignored "-Wunused-parameter"
#    pragma GCC diagnostic ignored "-Wsign-compare"
#endif
#include "pl_mpeg/pl_mpeg.h"
#ifdef __GNUC__
#    pragma GCC diagnostic pop
#endif

#ifdef ENABLE_S3_MX2_LOG
int s3_mx2_do_log = ENABLE_S3_MX2_LOG;

static void
s3_mx2_log(const char *fmt, ...)
{
    va_list ap;

    if (s3_mx2_do_log) {
        va_start(ap, fmt);
        pclog_ex(fmt, ap);
        va_end(ap);
    }
}
#else
#    define s3_mx2_log(fmt, ...)
#endif

#define MX2_MEM_SIZE  (1 << 20)
#define MX2_MEM_MASK  (MX2_MEM_SIZE - 1)
#define MX2_MCLK      39960000.0 /* 444 x 90 kHz */
#define MX2_PCM_SIZE  8192       /* stereo frames */
#define MX2_PCM_AHEAD 2304       /* decoded ahead */
#define MX2_FQ_SIZE     16
#define MX2_ACHUNK_SIZE 16
#define MX2_SLOTS       9        /* time slots synthesized at a time */
#define MX2_ABUF_SIZE   0x30000

#define INT_TIMER     (1 << 0)
#define INT_AUDIO_HALF (1 << 3)
#define INT_AUDIO_POS (1 << 4)

#define DVP_ENABLE    (1 << 0)
#define DVP_YFIRST    (1 << 5)
#define DVP_LC_VALID  (1 << 8)
#define DVP_RW_MASK   0x000001bf
#define DVP_NO_DIGITIZER 0x00050000 /* MODE0: no digitizer; MODE2: LCLK from MCLK */
#define DVP_DIGITIZER    0x00040000 /* MODE0 low: DVP active, 16-bit data */
#define VPX_I2C_ADDR  0x43        /* 86h/87h */
#define TUNER_I2C_ADDR 0x61       /* C2h/C3h, as Diamond DMMTV.DLL addresses it */
#define MX2_I2C_PORT_MASK 0x13
#define MX2_I2C_ENABLE    0x10

/* Philips SAA7110/SAA7110A product specification, sections 15-16. */
#define SAA7110_I2C_ADDR 0x4f /* SA strapped high: 9eh/9fh */
#define SAA7110_HUE      0x07
#define SAA7110_CHROMA   0x0c
#define SAA7110_MODE     0x0d
#define SAA7110_IO       0x0e
#define SAA7110_FIELD    0x0f
#define SAA7110_SAT      0x12
#define SAA7110_CONTRAST 0x13
#define SAA7110_BRIGHT   0x19

#define SAA7110_SECS     0x01
#define SAA7110_SSTB     0x02
#define SAA7110_COLO     0x80
#define SAA7110_OEYC     0x08
#define SAA7110_OEHV     0x10
#define SAA7110_HPLL     0x80
#define SAA7110_FSEL     0x40
#define SAA7110_AUFD     0x80

#define R(dev, a)     ((dev)->regs[((a) >> 2) & 0x1ff])

struct scenic_mx2_t {
    scenic_mx2_host_t host;
    int               isa_irq;
    int               isa_state;
    int               pci_state;

    uint8_t *mem;
    uint32_t regs[0x200];

    /* interrupts */
    uint16_t pending;
    uint16_t mask;
    uint16_t read_cleared; /* what the last R0414 read cleared */
    int      last_was_isr_read;

    /* timer */
    uint32_t   tmr_base;
    uint64_t   tmr_base_tsc;
    uint32_t   tmr_compare;
    int        tmr_armed;
    pc_timer_t tmr_timer;

    /* compressed data bursts */
    uint32_t dma_addr;

    /* video decoder */
    int          vde_chan;
    uint8_t      quant_raw[128];
    int          quant_natural; /* the matrices come in raster order */
    plm_video_t *vid;
    plm_buffer_t *vid_buf;
    uint8_t     *vid_scratch;
    size_t       vid_scratch_size;
    int          vid_mbw;
    int          vid_mbh;

    /* video output */
    int        out_on;
    uint32_t   out_gen;
    uint32_t   out_sent_gen;
    int        out_ticks;
    pc_timer_t out_timer;

    /* audio decoder */
    uint32_t      a_r1;   /* the input ring */
    uint32_t      a_r2;   /* the ring R021C points into */
    uint32_t      a_size; /* both rings' size */
    uint32_t      a_desc_addr[2]; /* descriptor addresses in MX2 DRAM */
    struct {
        uint32_t cmd;
        uint32_t r1;
        uint32_t len;
        int      src_half;
        int      dst_half;
        int      ready;
    } a_slot[2];
    int           a_active;  /* last active slot (R0710 bit 4) */
    int           a_next;    /* next slot to transfer */
    int           a_running; /* audio DMA running */
    int           a_starved; /* starved flag (R0710 bit 5) */
    int           a_pos_armed;
    plm_audio_t  *ade;     /* the synthesis filter's state */
    uint8_t      *a_buf;   /* moved, not yet synthesized */
    uint32_t      a_rd;
    uint32_t      a_len;
    struct {
        uint32_t r2_off;
        uint32_t len;
    } a_chunks[MX2_ACHUNK_SIZE]; /* R2 ring offsets for bytes in a_buf[] */
    int           a_chunk_head;
    int           a_chunk_cnt;
    int16_t       pcm[MX2_PCM_SIZE * 2];
    int           pcm_rd;
    int           pcm_cnt;
    double        pcm_phase;
    struct {
        uint64_t from, to; /* where in the stream */
        int      left;     /* samples still to play */
        int      started;
    } fq[MX2_FQ_SIZE];     /* the frames in pcm[] */
    int fq_head;
    int fq_cnt;
    void         *snd_src;

    /* the video digitizer */
    int                   digitizer;
    vpx3225d_t            vpx;
    philips_tuner_t      *tuner;
    void                 *saa7110_i2c;
    uint8_t               saa7110_regs[0x35];
    unsigned              saa7110_subaddr;
    bool                  saa7110_address_pending;
    bool                  saa7110_signal;
    video_input_field_t   input;
    pc_timer_t            dvp_timer;
    uint8_t              *dvp_pixels;
    vpx3225d_field_line_t dvp_lines[VPX3225D_MAX_FIELD_LINES];
    unsigned              dvp_count;
    unsigned              dvp_bytes; /* the longest line */
};

static void mx2_soft_reset(scenic_mx2_t *dev);

/* --- interrupts --- */

static void
mx2_update_irq(scenic_mx2_t *dev)
{
    const int level = (dev->pending & ~dev->mask & 0x7ff) != 0;
    const int r20   = R(dev, 0x20);
    const int pci   = level && (r20 & (1 << 11));
    const int isa   = level && ((r20 >> 13) & 7) && (dev->isa_irq > 0);

    if (pci != dev->pci_state) {
        dev->pci_state = pci;
        if (dev->host.set_pci_irq)
            dev->host.set_pci_irq(dev->host.priv, pci);
    }
    if (isa != dev->isa_state) {
        dev->isa_state = isa;
        if (isa)
            picint(1 << dev->isa_irq);
        else
            picintc(1 << dev->isa_irq);
    }
}

static void
mx2_raise(scenic_mx2_t *dev, uint16_t bits)
{
    dev->pending |= bits;
    mx2_update_irq(dev);
}

/* --- timer --- */

static double
mx2_tmr_rate(const scenic_mx2_t *dev)
{
    const uint32_t div = R(dev, 0x410) & 0x7fff;

    return MX2_MCLK / (double) (div ? div : 1);
}

static int
mx2_tmr_running(const scenic_mx2_t *dev)
{
    return !!(R(dev, 0x410) & 0x8000);
}

static uint32_t
mx2_tmr_count(const scenic_mx2_t *dev)
{
    if (!mx2_tmr_running(dev))
        return dev->tmr_base;

    const double secs = (double) (tsc - dev->tmr_base_tsc) / cpuclock;

    return dev->tmr_base + (uint32_t) (uint64_t) (secs * mx2_tmr_rate(dev));
}

static void
mx2_tmr_rebase(scenic_mx2_t *dev, uint32_t count)
{
    dev->tmr_base     = count;
    dev->tmr_base_tsc = tsc;
}

static void
mx2_tmr_schedule(scenic_mx2_t *dev)
{
    timer_disable(&dev->tmr_timer);
    if (!dev->tmr_armed || !mx2_tmr_running(dev))
        return;

    const uint32_t delta = dev->tmr_compare - mx2_tmr_count(dev);
    double         us    = ((double) delta / mx2_tmr_rate(dev)) * 1000000.0;

    if (delta >= 0x80000000) /* already past: the count must wrap */
        us = 500000.0;
    if (us > 500000.0)
        us = 500000.0; /* look again */
    if (us < 1.0)
        us = 1.0;
    timer_on_auto(&dev->tmr_timer, us);
}

static void
mx2_tmr_callback(void *priv)
{
    scenic_mx2_t  *dev   = (scenic_mx2_t *) priv;
    const uint32_t since = mx2_tmr_count(dev) - dev->tmr_compare;

    if (!dev->tmr_armed || !mx2_tmr_running(dev))
        return;
    if (since < 0x01000000) {
        dev->tmr_armed = 0;
        mx2_raise(dev, INT_TIMER);
    } else
        mx2_tmr_schedule(dev);
}

/* --- private memory --- */

static uint32_t
mx2_mem_read(const scenic_mx2_t *dev, uint32_t addr)
{
    uint32_t ret = 0;

    for (int i = 0; i < 4; i++)
        ret |= (uint32_t) dev->mem[(addr + i) & MX2_MEM_MASK] << (i * 8);
    return ret;
}

static uint32_t
mx2_mem_read_be(const scenic_mx2_t *dev, uint32_t addr)
{
    uint32_t ret = 0;

    for (int i = 0; i < 4; i++)
        ret = (ret << 8) | dev->mem[(addr + i) & MX2_MEM_MASK];
    return ret;
}

static void
mx2_mem_write(scenic_mx2_t *dev, uint32_t addr, uint32_t val)
{
    for (int i = 0; i < 4; i++)
        dev->mem[(addr + i) & MX2_MEM_MASK] = val >> (i * 8);
}

static void
mx2_mem_copy_out(const scenic_mx2_t *dev, uint8_t *dst, uint32_t addr, size_t len)
{
    addr &= MX2_MEM_MASK;
    while (len) {
        size_t n = MX2_MEM_SIZE - addr;
        if (n > len)
            n = len;
        memcpy(dst, dev->mem + addr, n);
        dst += n;
        len -= n;
        addr = 0;
    }
}

static void
mx2_mem_copy_in(scenic_mx2_t *dev, uint32_t addr, const uint8_t *src, size_t len)
{
    addr &= MX2_MEM_MASK;
    while (len) {
        size_t n = MX2_MEM_SIZE - addr;
        if (n > len)
            n = len;
        memcpy(dev->mem + addr, src, n);
        src += n;
        len -= n;
        addr = 0;
    }
}

/* --- video decoder --- */

static void
mx2_vde_free(scenic_mx2_t *dev)
{
    if (dev->vid) {
        plm_video_destroy(dev->vid); /* frees frames_data */
        dev->vid = NULL;
    }
    dev->vid_mbw = dev->vid_mbh = 0;
}

/* The decoder for a picture size, without a sequence header: the host
   gives the size and the matrices. */
static int
mx2_vde_setup(scenic_mx2_t *dev, int mbw, int mbh)
{
    if (dev->vid && (dev->vid_mbw == mbw) && (dev->vid_mbh == mbh))
        return 1;

    mx2_vde_free(dev);
    if ((mbw <= 0) || (mbh <= 0) || (mbw > 64) || (mbh > 64))
        return 0;

    plm_video_t *v = plm_video_create_with_buffer(dev->vid_buf, 0);
    if (!v)
        return 0;

    v->width        = mbw << 4;
    v->height       = mbh << 4;
    v->framerate    = 30.0;
    v->mb_width     = mbw;
    v->mb_height    = mbh;
    v->mb_size      = mbw * mbh;
    v->luma_width   = mbw << 4;
    v->luma_height  = mbh << 4;
    v->chroma_width  = mbw << 3;
    v->chroma_height = mbh << 3;

    const size_t luma   = (size_t) v->luma_width * v->luma_height;
    const size_t chroma = (size_t) v->chroma_width * v->chroma_height;
    const size_t frame  = luma + 2 * chroma;

    v->frames_data = (uint8_t *) PLM_MALLOC(frame * 3);
    memset(v->frames_data, 0x80, frame * 3);
    plm_video_init_frame(v, &v->frame_current, v->frames_data);
    plm_video_init_frame(v, &v->frame_forward, v->frames_data + frame);
    plm_video_init_frame(v, &v->frame_backward, v->frames_data + frame * 2);
    v->has_sequence_header = TRUE;

    dev->vid     = v;
    dev->vid_mbw = mbw;
    dev->vid_mbh = mbh;
    return 1;
}

/* The matrices as the decoder wants them, in raster order. The host
   sends them as they were in the sequence header (zigzag), which shows
   when they are the defaults; raster order would show the same way. */
static void
mx2_vde_load_matrices(scenic_mx2_t *dev)
{
    plm_video_t *v      = dev->vid;
    int          zz_def = 1;
    int          rs_def = 1;
    int          zero   = 1;

    for (int i = 0; i < 64; i++) {
        if (dev->quant_raw[i] != PLM_VIDEO_INTRA_QUANT_MATRIX[PLM_VIDEO_ZIG_ZAG[i]])
            zz_def = 0;
        if (dev->quant_raw[i] != PLM_VIDEO_INTRA_QUANT_MATRIX[i])
            rs_def = 0;
        if (dev->quant_raw[i] || dev->quant_raw[64 + i])
            zero = 0;
    }
    if (rs_def && !zz_def)
        dev->quant_natural = 1;
    else if (zz_def)
        dev->quant_natural = 0;

    if (zero) { /* never loaded */
        memcpy(v->intra_quant_matrix, PLM_VIDEO_INTRA_QUANT_MATRIX, 64);
        memcpy(v->non_intra_quant_matrix, PLM_VIDEO_NON_INTRA_QUANT_MATRIX, 64);
        return;
    }
    for (int i = 0; i < 64; i++) {
        const int idx = dev->quant_natural ? i : PLM_VIDEO_ZIG_ZAG[i];
        v->intra_quant_matrix[idx]     = dev->quant_raw[i] ? dev->quant_raw[i] : 1;
        v->non_intra_quant_matrix[idx] = dev->quant_raw[64 + i] ? dev->quant_raw[64 + i] : 1;
    }
}

static void
mx2_vde_frame_in(const scenic_mx2_t *dev, plm_frame_t *f, uint32_t y, uint32_t cb, uint32_t cr)
{
    mx2_mem_copy_out(dev, f->y.data, y, (size_t) f->y.width * f->y.height);
    mx2_mem_copy_out(dev, f->cb.data, cb, (size_t) f->cb.width * f->cb.height);
    mx2_mem_copy_out(dev, f->cr.data, cr, (size_t) f->cr.width * f->cr.height);
}

static void
mx2_vde_frame_out(scenic_mx2_t *dev, const plm_frame_t *f, uint32_t y, uint32_t cb, uint32_t cr)
{
    mx2_mem_copy_in(dev, y, f->y.data, (size_t) f->y.width * f->y.height);
    mx2_mem_copy_in(dev, cb, f->cb.data, (size_t) f->cb.width * f->cb.height);
    mx2_mem_copy_in(dev, cr, f->cr.data, (size_t) f->cr.width * f->cr.height);
}

/* Is there a start code that ends a picture at p? */
static int
mx2_vde_picture_end(const uint8_t *p)
{
    return (p[0] == 0) && (p[1] == 0) && (p[2] == 1) &&
           ((p[3] == 0x00) || (p[3] == 0xb3) || (p[3] == 0xb7) || (p[3] == 0xb8));
}

static void
mx2_vde_decode(scenic_mx2_t *dev, int chan)
{
    const uint32_t ring_lo   = R(dev, 0x204) & MX2_MEM_MASK;
    const uint32_t ring_hi   = (R(dev, 0x208) & MX2_MEM_MASK) + 2;
    const uint32_t ring_size = (ring_hi > ring_lo) ? (ring_hi - ring_lo) : MX2_MEM_SIZE;
    uint32_t       addr      = R(dev, chan ? 0x170 : 0x16c) & MX2_MEM_MASK;
    int            mbw       = R(dev, 0x168) & 0xff;
    int            mbh       = (R(dev, 0x168) >> 8) & 0xff;

    if (!mbw || !mbh) {
        const uint32_t w16 = (R(dev, 0x58) & 0xffff) * 2;
        if (!w16)
            return;
        mbw = w16 >> 4;
        mbh = ((R(dev, 0x2c) & 0xfffff) * 2 / w16) >> 4;
    }
    if (!mx2_vde_setup(dev, mbw, mbh))
        return;
    mx2_vde_load_matrices(dev);

    if ((addr < ring_lo) || (addr >= ring_lo + ring_size))
        addr = ring_lo;

    /* The host points at the picture, or at the sequence and GOP headers
       in front of it: find its start code. */
    uint32_t code = 0xffffffff;
    uint32_t skip = 0;
    for (; skip < 4096; skip++) {
        code = (code << 8) | dev->mem[addr];
        addr = (addr + 1 >= ring_lo + ring_size) ? ring_lo : (addr + 1);
        if (code == 0x00000100)
            break;
    }
    if (code != 0x00000100) {
        s3_mx2_log("MX2: no picture at %05X\n", R(dev, chan ? 0x170 : 0x16c));
        return;
    }

    /* the picture, up to the next picture, GOP or sequence start code */
    size_t len = 4;
    const size_t start = 0;
    dev->vid_scratch[0] = 0x00;
    dev->vid_scratch[1] = 0x00;
    dev->vid_scratch[2] = 0x01;
    dev->vid_scratch[3] = 0x00;
    while (len < ring_size) {
        if (len + 8 > dev->vid_scratch_size) {
            dev->vid_scratch_size *= 2;
            dev->vid_scratch = realloc(dev->vid_scratch, dev->vid_scratch_size);
        }
        dev->vid_scratch[len++] = dev->mem[addr];
        addr = (addr + 1 >= ring_lo + ring_size) ? ring_lo : (addr + 1);
        if ((len >= 8) && mx2_vde_picture_end(dev->vid_scratch + len - 4)) {
            len -= 4;
            break;
        }
    }
    /* end it with a sequence end code */
    dev->vid_scratch[len++] = 0x00;
    dev->vid_scratch[len++] = 0x00;
    dev->vid_scratch[len++] = 0x01;
    dev->vid_scratch[len++] = 0xb7;

    const uint8_t *pic  = dev->vid_scratch + start;
    const int      type = (pic[5] >> 3) & 7;

    plm_video_t   *v    = dev->vid;
    const uint32_t base = chan ? 0x124 : 0x100;
    const uint32_t dst  = chan ? 0x13c : 0x118;

    /* the references, as the decoder expects them before a picture:
       a P picture predicts from frame_backward (which becomes
       frame_forward), a B picture from both */
    if (type == PLM_VIDEO_PICTURE_TYPE_PREDICTIVE)
        mx2_vde_frame_in(dev, &v->frame_backward, R(dev, base), R(dev, base + 8), R(dev, base + 0x10));
    else if (type == PLM_VIDEO_PICTURE_TYPE_B) {
        mx2_vde_frame_in(dev, &v->frame_forward, R(dev, base), R(dev, base + 8), R(dev, base + 0x10));
        mx2_vde_frame_in(dev, &v->frame_backward, R(dev, base + 4), R(dev, base + 0xc), R(dev, base + 0x14));
    } else if (type != PLM_VIDEO_PICTURE_TYPE_INTRA) {
        s3_mx2_log("MX2: picture type %i\n", type);
        return;
    }

    plm_buffer_t *b = dev->vid_buf;
    b->bytes        = dev->vid_scratch + start;
    b->length       = len - start;
    b->total_size   = b->length;
    b->bit_index    = 0;
    b->has_ended    = FALSE;
    v->buffer       = b;

    if (plm_buffer_find_start_code(b, PLM_START_PICTURE) == -1) {
        s3_mx2_log("MX2: no start code\n");
        return;
    }
    v->start_code = PLM_START_PICTURE;
    plm_video_decode_picture(v);

    const plm_frame_t *out = (type == PLM_VIDEO_PICTURE_TYPE_B) ? &v->frame_current : &v->frame_backward;
    mx2_vde_frame_out(dev, out, R(dev, dst) & MX2_MEM_MASK, R(dev, dst + 4) & MX2_MEM_MASK,
                      R(dev, dst + 8) & MX2_MEM_MASK);

    s3_mx2_log("MX2: picture %c at %05X -> %05X\n", " IPB"[type], R(dev, chan ? 0x170 : 0x16c), R(dev, dst));

    if ((R(dev, dst) & MX2_MEM_MASK) == (R(dev, 0x38) & MX2_MEM_MASK))
        dev->out_gen++;
}

/* --- video output --- */

static void
mx2_out_line(void *src, int line, uint8_t *buf)
{
    const scenic_mx2_t *dev   = (const scenic_mx2_t *) src;
    const uint32_t      width = (R(dev, 0x58) & 0xffff) * 2;
    const uint32_t      y     = R(dev, 0x38) + line * width;
    const uint32_t      cb    = R(dev, 0x40) + (line >> 1) * (width >> 1);
    const uint32_t      cr    = R(dev, 0x48) + (line >> 1) * (width >> 1);
    const int           yfirst = !!(R(dev, 0x50) & 0x20);

    for (uint32_t x = 0; x < width; x += 2) {
        const uint8_t y0 = dev->mem[(y + x) & MX2_MEM_MASK];
        const uint8_t y1 = dev->mem[(y + x + 1) & MX2_MEM_MASK];
        const uint8_t u  = dev->mem[(cb + (x >> 1)) & MX2_MEM_MASK];
        const uint8_t v  = dev->mem[(cr + (x >> 1)) & MX2_MEM_MASK];

        if (yfirst) {
            *buf++ = y0;
            *buf++ = u;
            *buf++ = y1;
            *buf++ = v;
        } else {
            *buf++ = u;
            *buf++ = y0;
            *buf++ = v;
            *buf++ = y1;
        }
    }
}

static void
mx2_out_timer(void *priv)
{
    scenic_mx2_t *dev = (scenic_mx2_t *) priv;

    timer_on_auto(&dev->out_timer, 1000000.0 / 60.0);

    if (!dev->out_on || !dev->host.frame)
        return;
    if (dev->digitizer && (R(dev, 0x500) & DVP_ENABLE))
        return; /* the highway carries the digitizer's fields */

    /* new pictures at once; the same one now and then, for an LPB set up
       after it was sent */
    if ((dev->out_gen == dev->out_sent_gen) && (++dev->out_ticks < 6))
        return;
    dev->out_ticks = 0;

    const int width = (R(dev, 0x58) & 0xffff) * 2;
    if ((width <= 0) || (width > SCENIC_MX2_MAX_WIDTH))
        return;
    int height = (int) (((R(dev, 0x2c) & 0xfffff) * 2) / width);
    if ((height <= 0) || (height > 1024))
        return;

    dev->out_sent_gen = dev->out_gen;
    dev->host.frame(dev->host.priv, width, height, mx2_out_line, dev);
}

/* --- the video digitizer --- */

static void
mx2_saa7110_reset(scenic_mx2_t *dev)
{
    memset(dev->saa7110_regs, 0, sizeof(dev->saa7110_regs));
    dev->saa7110_regs[SAA7110_MODE] = 0x7d;
    dev->saa7110_address_pending   = true;
    dev->saa7110_signal            = false;
}

static uint8_t
mx2_saa7110_start(UNUSED(void *bus), UNUSED(uint8_t addr), uint8_t read, void *priv)
{
    scenic_mx2_t *dev = priv;

    dev->saa7110_address_pending = !read;
    return 1;
}

static uint8_t
mx2_saa7110_write(UNUSED(void *bus), UNUSED(uint8_t addr), uint8_t data, void *priv)
{
    scenic_mx2_t *dev = priv;

    if (dev->saa7110_address_pending) {
        dev->saa7110_subaddr          = data;
        dev->saa7110_address_pending = false;
    } else if (dev->saa7110_subaddr < sizeof(dev->saa7110_regs)) {
        const unsigned reg = dev->saa7110_subaddr++;
        if (reg < 0x1a || reg >= 0x20)
            dev->saa7110_regs[reg] = data;
    }
    return 1;
}

static bool
mx2_saa7110_locked(const scenic_mx2_t *dev)
{
    return dev->saa7110_signal && !(dev->saa7110_regs[SAA7110_IO] & SAA7110_HPLL);
}

static bool
mx2_saa7110_is_ntsc(const scenic_mx2_t *dev)
{
    const video_input_standard_t standard = dev->input.frame.standard;
    return standard == VIDEO_INPUT_NTSC_M || standard == VIDEO_INPUT_NTSC_M_JP ||
           standard == VIDEO_INPUT_NTSC_KR;
}

static uint8_t
mx2_saa7110_read(UNUSED(void *bus), UNUSED(uint8_t addr), void *priv)
{
    const scenic_mx2_t *dev = priv;
    const uint8_t       mode = dev->saa7110_regs[SAA7110_MODE];

    /* Reads return the byte selected by SSTB, irrespective of subaddress. */
    if (!(mode & SAA7110_SSTB))
        return 0x01; /* SAA7110A V1 */

    uint8_t status = mode & 0x80; /* STTC: TV/VCR time constant */
    if (!mx2_saa7110_locked(dev))
        return status | 0x40; /* HLCK: unlocked */
    if (!video_input_standard_is_50hz(dev->input.frame.standard))
        status |= 0x20; /* FIDT: 60 Hz */
    if (!mx2_saa7110_is_ntsc(dev))
        status |= 0x02; /* ALTD: alternating chroma */
    return status | 0x01; /* CODE: color detected */
}

static uint8_t
mx2_saa7110_clip(int sample)
{
    return (sample < 0) ? 0 : (sample > 255) ? 255 : sample;
}

static void
mx2_saa7110_line(void *src, int line, uint8_t *buf)
{
    const scenic_mx2_t *dev = src;
    const unsigned      width = dev->dvp_bytes / 2;
    const bool          yfirst = !(R(dev, 0x500) & DVP_ENABLE) || (R(dev, 0x500) & DVP_YFIRST);
    const bool          secam = dev->input.frame.standard >= VIDEO_INPUT_SECAM_B;
    const bool          secam_mode = !!(dev->saa7110_regs[SAA7110_MODE] & SAA7110_SECS);
    const bool          color = secam == secam_mode || (dev->saa7110_regs[SAA7110_CHROMA] & SAA7110_COLO);
    const int           contrast = (int8_t) dev->saa7110_regs[SAA7110_CONTRAST];
    const int           brightness = dev->saa7110_regs[SAA7110_BRIGHT] - 0x8b;
    const double        saturation = color ? (int8_t) dev->saa7110_regs[SAA7110_SAT] / 64.0 : 0.0;
    const double        hue = mx2_saa7110_is_ntsc(dev)
                                  ? (int8_t) dev->saa7110_regs[SAA7110_HUE] * (M_PI / 128.0)
                                  : 0.0;
    const double        chroma_cos = saturation * cos(hue);
    const double        chroma_sin = saturation * sin(hue);
    const bool          picture = video_input_field_yuyv_line(&dev->input, line, buf, width);

    for (unsigned x = 0; x < width * 2; x += 4) {
        uint8_t y0 = 16, y1 = 16, cb = 128, cr = 128;
        if (picture) {
            const int u = buf[x + 1] - 128;
            const int v = buf[x + 3] - 128;
            /* The host already supplies CCIR levels. Normalize to the
               reference gain and offset in the Philips startup table. */
            y0 = mx2_saa7110_clip((buf[x] - 16) * contrast / 0x46 + 16 + brightness);
            y1 = mx2_saa7110_clip((buf[x + 2] - 16) * contrast / 0x46 + 16 + brightness);
            cb = mx2_saa7110_clip((int) lround(u * chroma_cos - v * chroma_sin) + 128);
            cr = mx2_saa7110_clip((int) lround(u * chroma_sin + v * chroma_cos) + 128);
        }
        buf[x + !yfirst]     = y0;
        buf[x + yfirst]      = cb;
        buf[x + 2 + !yfirst] = y1;
        buf[x + 2 + yfirst]  = cr;
    }
}

static void
mx2_saa7110_field(scenic_mx2_t *dev, bool signal, bool is_50hz)
{
    const uint8_t field = dev->saa7110_regs[SAA7110_FIELD];
    const uint8_t io    = dev->saa7110_regs[SAA7110_IO];
    const bool    output_50hz = (field & SAA7110_AUFD) ? is_50hz : !(field & SAA7110_FSEL);
    const bool    dvp_enabled = (R(dev, 0x500) & DVP_ENABLE) != 0;

    dev->saa7110_signal = signal;
    if (!mx2_saa7110_locked(dev) || !(io & SAA7110_OEHV) || is_50hz != output_50hz)
        return;

    if (dvp_enabled)
        R(dev, 0x500) |= DVP_LC_VALID;
    if (!(io & SAA7110_OEYC))
        return;

    const int width = is_50hz ? 768 : 640;
    dev->dvp_bytes = width * 2;
    if (dvp_enabled) {
        if (dev->host.frame)
            dev->host.frame(dev->host.priv, width, dev->input.frame.height / 2, mx2_saa7110_line, dev);
    } else if (dev->host.saa7110_on_lpb && dev->host.video_in)
        dev->host.video_in(dev->host.priv, dev->input.frame.height / 2, dev->dvp_bytes, mx2_saa7110_line, dev);
}

/* A line of the field, width * 2 bytes as the VPX sends it (Cb-Y0-Cr-Y1),
   black past its end and on lines without picture. */
static const uint8_t *
mx2_dvp_line(const scenic_mx2_t *dev, int line, unsigned *bytes)
{
    const vpx3225d_field_line_t *l = &dev->dvp_lines[line];

    *bytes = (l->data && !l->blanked) ? l->bytes : 0;
    return l->data;
}

static void
mx2_dvp_highway_line(void *src, int line, uint8_t *buf)
{
    const scenic_mx2_t *dev    = (const scenic_mx2_t *) src;
    const int           yfirst = !!(R(dev, 0x500) & DVP_YFIRST);
    unsigned            bytes;
    const uint8_t      *p      = mx2_dvp_line(dev, line, &bytes);

    for (unsigned x = 0; x + 1 < dev->dvp_bytes; x += 2) {
        uint8_t c = 0x80;
        uint8_t y = 0x10;
        if (x + 1 < bytes) {
            c = p[x];
            y = p[x + 1];
        }
        buf[x + yfirst]       = c;
        buf[x + (yfirst ^ 1)] = y;
    }
}

/* the 8-bit stream on the LPB: Y0-Cb-Y1-Cr */
static void
mx2_dvp_lpb_line(void *src, int line, uint8_t *buf)
{
    const scenic_mx2_t *dev = (const scenic_mx2_t *) src;
    unsigned            bytes;
    const uint8_t      *p   = mx2_dvp_line(dev, line, &bytes);

    for (unsigned x = 0; x + 1 < dev->dvp_bytes; x += 2) {
        buf[x]     = (x + 1 < bytes) ? p[x + 1] : 0x10;
        buf[x + 1] = (x + 1 < bytes) ? p[x] : 0x80;
    }
}

static void
mx2_dvp_timer(void *priv)
{
    scenic_mx2_t *dev = (scenic_mx2_t *) priv;
    const bool    pal = video_input_is_50hz();

    timer_on_auto(&dev->dvp_timer, video_input_field_period(pal));

    /* The Diamond TV kit's tuner feeds VIN3: its RFMK2V.INI selects
       Composite 2, which STLTHK2V.DLL sets up with AFEND bits 1:0 = 00. */
    const bool source = philips_tuner_select(dev->tuner, vpx3225d_luma_input(&dev->vpx) == 0);
    const bool signal = video_input_field_next(&dev->input) && source;
    if (dev->digitizer == SCENIC_MX2_DIGITIZER_SAA7110) {
        mx2_saa7110_field(dev, signal, pal);
        return;
    }
    vpx3225d_field(&dev->vpx, signal, video_input_standard, dev->input.odd);
    R(dev, 0x500) |= DVP_LC_VALID;

    if (!signal || !dev->vpx.signal || !vpx3225d_output(&dev->vpx))
        return;

    const video_input_frame_t *f = &dev->input.frame;
    dev->dvp_count = vpx3225d_build_field(&dev->vpx, dev->input.odd, f->data, f->width, f->height,
                                          f->stride, pal, dev->dvp_pixels, dev->dvp_lines,
                                          VPX3225D_MAX_FIELD_LINES);
    dev->dvp_bytes = 0;
    for (unsigned i = 0; i < dev->dvp_count; i++) {
        if (dev->dvp_lines[i].data && (dev->dvp_lines[i].bytes > dev->dvp_bytes))
            dev->dvp_bytes = dev->dvp_lines[i].bytes;
    }
    dev->dvp_bytes &= ~3u;
    if (dev->dvp_bytes > (SCENIC_MX2_MAX_WIDTH * 2))
        dev->dvp_bytes = SCENIC_MX2_MAX_WIDTH * 2;
    if (!dev->dvp_count || !dev->dvp_bytes)
        return;

    if (R(dev, 0x500) & DVP_ENABLE) {
        if (dev->host.frame)
            dev->host.frame(dev->host.priv, dev->dvp_bytes / 2, dev->dvp_count, mx2_dvp_highway_line, dev);
    } else if (dev->host.video_in)
        dev->host.video_in(dev->host.priv, dev->dvp_count, dev->dvp_bytes, mx2_dvp_lpb_line, dev);
}

static void
mx2_dvp_source_changed(void *priv, bool active, bool is_50hz)
{
    scenic_mx2_t *dev = (scenic_mx2_t *) priv;

    video_input_field_reset(&dev->input);
    dev->vpx.signal = false;
    dev->saa7110_signal = false;
    if (dev->digitizer == SCENIC_MX2_DIGITIZER_SAA7110)
        R(dev, 0x500) &= ~DVP_LC_VALID;
    if (active)
        timer_on_auto(&dev->dvp_timer, video_input_field_period(is_50hz));
    else
        timer_disable(&dev->dvp_timer);
}

/* --- audio decoder --- */

static void
mx2_audio_reset_stream(scenic_mx2_t *dev)
{
    memset(dev->ade->V, 0, sizeof(dev->ade->V));
    dev->ade->v_pos = 0;
    dev->a_rd       = 0;
    dev->a_len      = 0;

    memset(dev->a_slot, 0, sizeof(dev->a_slot));
    dev->a_active     = 0;
    dev->a_next       = 0;
    dev->a_running    = 0;
    dev->a_starved    = 0;
    dev->a_chunk_head = 0;
    dev->a_chunk_cnt  = 0;
    dev->pcm_rd       = 0;
    dev->pcm_cnt      = 0;
    dev->pcm_phase    = 0.0;
    dev->fq_head      = 0;
    dev->fq_cnt       = 0;
}

/* R0220/R0228 give the decoder's ring; the host stages the stream in
   as large a double buffer just below it. */
static void
mx2_audio_rings(scenic_mx2_t *dev)
{
    const uint32_t start = R(dev, 0x220) & MX2_MEM_MASK;
    const uint32_t last  = R(dev, 0x228) & MX2_MEM_MASK;
    uint32_t       size  = 0;

    if ((last > start) && (R(dev, 0x228) & 0x100000))
        size = last - start + 2;
    if (size > start)
        size = 0;

    if ((size != dev->a_size) || (start != dev->a_r2)) {
        dev->a_r2   = start;
        dev->a_size = size;
        dev->a_r1   = start - size;
        mx2_audio_reset_stream(dev);
        s3_mx2_log("MX2: audio rings %05X/%05X, %X bytes\n", dev->a_r1, dev->a_r2, size);
    }
}

static void
mx2_audio_chunk_push(scenic_mx2_t *dev, uint32_t r2_off, uint32_t len)
{
    if (!len || (dev->a_chunk_cnt >= MX2_ACHUNK_SIZE))
        return;

    const int idx = (dev->a_chunk_head + dev->a_chunk_cnt) % MX2_ACHUNK_SIZE;
    dev->a_chunks[idx].r2_off = r2_off;
    dev->a_chunks[idx].len    = len;
    dev->a_chunk_cnt++;
}

/* Move the next ready descriptor's staging half (or partial length) into the
   decoder's ring when there is room, and raise interrupt 3 for the host. */
static void
mx2_audio_move(scenic_mx2_t *dev, int allow_zero)
{
    const uint32_t size = dev->a_size;
    const uint32_t half = size >> 1;

    if (!half || !dev->a_running || !dev->a_slot[dev->a_next].ready || (dev->pending & INT_AUDIO_HALF))
        return;

    const int      s     = dev->a_next;
    const uint32_t len   = dev->a_slot[s].len;
    const uint32_t in_r2 = dev->a_len - dev->a_rd;

    if (len == 0) {
        if (!allow_zero)
            return;
        if (!(dev->a_slot[s].cmd & 0x08) && (in_r2 >= 128))
            return;
        if (in_r2 < 128) {
            dev->a_rd         = 0;
            dev->a_len        = 0;
            dev->a_chunk_head = 0;
            dev->a_chunk_cnt  = 0;
        }
        dev->a_slot[s].ready = 0;
        dev->a_active        = s;
        dev->a_next          = s ^ 1;
        mx2_raise(dev, INT_AUDIO_HALF);
        return;
    }

    if (in_r2 + len > size)
        return; /* no room in the ring */

    if (dev->a_rd) {
        memmove(dev->a_buf, dev->a_buf + dev->a_rd, dev->a_len - dev->a_rd);
        dev->a_len -= dev->a_rd;
        dev->a_rd = 0;
    }
    if (dev->a_len + len > MX2_ABUF_SIZE)
        return;

    const uint32_t src = (dev->a_slot[s].r1 + (dev->a_slot[s].src_half ? half : 0)) & MX2_MEM_MASK;
    mx2_mem_copy_out(dev, dev->a_buf + dev->a_len, src, len);
    dev->a_len += len;
    mx2_audio_chunk_push(dev, dev->a_slot[s].dst_half ? half : 0, len);

    dev->a_slot[s].ready = 0;
    dev->a_active        = s;
    dev->a_next          = s ^ 1;
    dev->a_starved       = 0;
    mx2_raise(dev, INT_AUDIO_HALF);
}

/* The rate the Sonic/AD runs at: R0300 3:2, or its PLL (from a
   14.31818 MHz crystal) as R0308 programs it, at 256 DAC clocks a sample. */
static int
mx2_audio_rate(const scenic_mx2_t *dev)
{
    static const int rates[3] = { 32000, 44100, 48000 };
    const int        sf       = (R(dev, 0x300) >> 2) & 3;

    if (sf < 3)
        return rates[sf];

    const uint32_t r308 = R(dev, 0x308);
    const int      m    = r308 & 0x7f;
    const int      n1   = (r308 >> 8) & 0x1f;
    const int      n2   = (r308 >> 13) & 7;
    const double   fs   = (14318180.0 * (m + 2)) / ((n1 + 2) * (8 << n2)) / 256.0;

    return ((fs >= 4000.0) && (fs <= 96000.0)) ? (int) fs : 44100;
}

/* One time slot: 32 subband samples a channel, left then right, 16-bit
   (1.0 = 32768) as the host wrote them, through the polyphase synthesis
   filter (pl_mpeg's) to 32 stereo samples. */
static void
mx2_audio_synth_slot(scenic_mx2_t *dev, const uint8_t *in, int16_t *out, int muted)
{
    plm_audio_t *a = dev->ade;

    /* the host's words, in its byte order: memory holds the burst
       doublewords most significant byte first */
    for (int ch = 0; ch < 2; ch++)
        for (int sb = 0; sb < 32; sb++) {
            const int      i  = (ch * 32 + sb) * 2;
            const uint8_t *dw = in + (i & ~3);
            const int      k  = i & 3;
            a->sample[ch][sb][0] = (int16_t) (dw[3 - k] | (dw[2 - k] << 8));
        }

    a->v_pos = (a->v_pos - 64) & 1023;
    for (int ch = 0; ch < 2; ch++) {
        plm_audio_idct36(a->sample[ch], 0, a->V[ch], a->v_pos);
        memset(a->U, 0, sizeof(a->U));

        int d_index = 512 - (a->v_pos >> 1);
        int v_index = (a->v_pos % 128) >> 1;
        while (v_index < 1024) {
            for (int i = 0; i < 32; ++i)
                a->U[i] += a->D[d_index++] * a->V[ch][v_index++];
            v_index += 128 - 32;
            d_index += 64 - 32;
        }
        d_index -= (512 - 32);
        v_index = (128 - 32 + 1024) - v_index;
        while (v_index < 1024) {
            for (int i = 0; i < 32; ++i)
                a->U[i] += a->D[d_index++] * a->V[ch][v_index++];
            v_index += 128 - 32;
            d_index += 64 - 32;
        }

        for (int j = 0; j < 32; j++) {
            float f = a->U[j] / 1090519040.0f;
            if (f > 1.0f)
                f = 1.0f;
            else if (f < -1.0f)
                f = -1.0f;
            out[j * 2 + ch] = muted ? 0 : (int16_t) (f * 32767.0f);
        }
    }
}

/* The position interrupt: is the frame starting to play the one at
   R021C's place in the ring? */
static void
mx2_audio_check_pos(scenic_mx2_t *dev, uint64_t from, uint64_t to)
{
    const uint32_t size = dev->a_size;
    const uint32_t tgt  = R(dev, 0x21c);

    if (!dev->a_pos_armed || !(tgt & 0x100000) || !size)
        return;

    const uint32_t t = (tgt & MX2_MEM_MASK) - dev->a_r2;
    if (t >= size)
        return;

    const uint32_t o0  = (uint32_t) (from % size);
    const uint32_t o1  = (uint32_t) (to % size);
    int            hit = (to - from) >= size;

    if (!hit) {
        if (o0 <= o1)
            hit = (t >= o0) && (t < o1);
        else
            hit = (t >= o0) || (t < o1);
    }
    if (hit) {
        dev->a_pos_armed = 0;
        mx2_raise(dev, INT_AUDIO_POS);
    }
}

/* Up to MX2_SLOTS time slots of the ring through the filter. */
static int
mx2_audio_decode_frame(scenic_mx2_t *dev)
{
    int slots = (int) ((dev->a_len - dev->a_rd) / 128);

    if (slots > MX2_SLOTS)
        slots = MX2_SLOTS;
    if (!slots) {
        mx2_audio_move(dev, 0);
        return 0;
    }
    if (dev->a_chunk_cnt) {
        const int cslots = (int) (dev->a_chunks[dev->a_chunk_head].len / 128);
        if ((cslots > 0) && (slots > cslots))
            slots = cslots;
    }
    if ((dev->pcm_cnt + slots * 32 > MX2_PCM_SIZE) || (dev->fq_cnt >= MX2_FQ_SIZE))
        return 0;

    const uint64_t from  = dev->a_chunk_cnt ? dev->a_chunks[dev->a_chunk_head].r2_off : 0;
    const uint64_t to    = from + (uint64_t) slots * 128;
    const int      muted = !!(R(dev, 0x300) & 0x300);

    for (int i = 0; i < slots; i++) {
        int16_t out[64];

        mx2_audio_synth_slot(dev, dev->a_buf + dev->a_rd, out, muted);
        dev->a_rd += 128;
        for (int j = 0; j < 32; j++) {
            const int p = (dev->pcm_rd + dev->pcm_cnt) % MX2_PCM_SIZE;
            dev->pcm[p * 2]     = out[j * 2];
            dev->pcm[p * 2 + 1] = out[j * 2 + 1];
            dev->pcm_cnt++;
        }
    }

    uint32_t rem = (uint32_t) slots * 128;
    while (rem && dev->a_chunk_cnt) {
        uint32_t *clen = &dev->a_chunks[dev->a_chunk_head].len;
        uint32_t  d    = (rem < *clen) ? rem : *clen;
        dev->a_chunks[dev->a_chunk_head].r2_off = (dev->a_chunks[dev->a_chunk_head].r2_off + d) % dev->a_size;
        *clen -= d;
        rem -= d;
        if (!*clen) {
            dev->a_chunk_head = (dev->a_chunk_head + 1) % MX2_ACHUNK_SIZE;
            dev->a_chunk_cnt--;
        }
    }

    mx2_audio_move(dev, 0); /* room in the ring now? */

    const int q = (dev->fq_head + dev->fq_cnt) % MX2_FQ_SIZE;
    dev->fq[q].from    = from;
    dev->fq[q].to      = to;
    dev->fq[q].left    = slots * 32;
    dev->fq[q].started = 0;
    dev->fq_cnt++;
    return 1;
}

/* the decoder runs once started; the serial port plays while not frozen */
static int
mx2_audio_decoding(const scenic_mx2_t *dev)
{
    return dev->a_size && dev->a_running && (R(dev, 0x22c) & 1) && !(R(dev, 0x300) & 1);
}

/* The Sonic/AD takes samples at the stream's rate; mixed at 48 kHz. */
static void
mx2_get_buffer(int32_t *buffer, uint16_t len, void *priv)
{
    scenic_mx2_t *dev = (scenic_mx2_t *) priv;

    mx2_audio_move(dev, 1);
    if (!mx2_audio_decoding(dev))
        return;

    /* a few frames decoded ahead, frozen or not */
    while (dev->pcm_cnt < MX2_PCM_AHEAD) {
        if (!mx2_audio_decode_frame(dev))
            break;
    }
    if (R(dev, 0x300) & 0x80)
        return;

    const int    out  = dev->snd_src ? sound_source_get_rate(dev->snd_src) : SOUND_FREQ;
    const double step = mx2_audio_rate(dev) / (double) (out > 0 ? out : SOUND_FREQ);

    for (int i = 0; i < len; i++) {
        while (dev->pcm_cnt < 2) {
            if (!mx2_audio_decode_frame(dev))
                break;
        }
        if (dev->pcm_cnt < 2) {
            if (dev->a_running && !dev->a_slot[dev->a_next].ready)
                dev->a_starved = 1;
            break; /* starved */
        }

        if (dev->fq_cnt && !dev->fq[dev->fq_head].started) {
            dev->fq[dev->fq_head].started = 1;
            mx2_audio_check_pos(dev, dev->fq[dev->fq_head].from, dev->fq[dev->fq_head].to);
        }

        const int16_t *s0 = &dev->pcm[dev->pcm_rd * 2];
        const int16_t *s1 = &dev->pcm[((dev->pcm_rd + 1) % MX2_PCM_SIZE) * 2];
        const double   f  = dev->pcm_phase;

        buffer[i * 2]     += (int32_t) (s0[0] + (s1[0] - s0[0]) * f);
        buffer[i * 2 + 1] += (int32_t) (s0[1] + (s1[1] - s0[1]) * f);

        dev->pcm_phase += step;
        while ((dev->pcm_phase >= 1.0) && (dev->pcm_cnt > 1)) {
            dev->pcm_phase -= 1.0;
            dev->pcm_rd = (dev->pcm_rd + 1) % MX2_PCM_SIZE;
            dev->pcm_cnt--;
            if (dev->fq_cnt && !--dev->fq[dev->fq_head].left) {
                dev->fq_head = (dev->fq_head + 1) % MX2_FQ_SIZE;
                dev->fq_cnt--;
            }
        }
    }
}

/* --- registers --- */

static uint32_t
mx2_reg_read(scenic_mx2_t *dev, uint32_t reg)
{
    uint32_t ret;

    reg &= 0x7fc;
    dev->last_was_isr_read = 0;

    switch (reg) {
        case 0x000: /* device ID, revision */
            return 0x000000c3;
        case 0x034:
            return dev->out_on ? 0x100 : 0;
        case 0x060: {
            const uint32_t v = R(dev, reg) & MX2_I2C_PORT_MASK;
            if (dev->saa7110_i2c) {
                if (!(v & MX2_I2C_ENABLE))
                    return v;
                return v | (i2c_gpio_get_scl(dev->saa7110_i2c) << 2) |
                           (i2c_gpio_get_sda(dev->saa7110_i2c) << 3);
            }
            return v | ((v & 1) << 2) | ((v & 2) << 2);
        }
        case 0x148: /* the decoder is idle */
            return 0x00400000;
        case 0x154:
            return dev->vde_chan;
        case 0x404:
            return mx2_tmr_count(dev);
        case 0x414:
            ret = dev->pending & ~dev->mask & 0x7ff;
            dev->read_cleared      = ret;
            dev->last_was_isr_read = 1;
            dev->pending &= ~ret;
            mx2_update_irq(dev);
            return ret | ((uint32_t) dev->mask << 16);
        case 0x704: /* the audio decoder's state: ready */
            return 0x00000010;
        case 0x710: /* active slot (bit 4) and starved (bit 5) */
            return (dev->a_active ? 0x10u : 0u) | (dev->a_starved ? 0x20u : 0u);
        default:
            return R(dev, reg);
    }
}

static void
mx2_reg_write(scenic_mx2_t *dev, uint32_t reg, uint32_t val, uint32_t bmask)
{
    const int isr_read = dev->last_was_isr_read;

    reg &= 0x7fc;
    dev->last_was_isr_read = 0;

    val = (R(dev, reg) & ~bmask) | (val & bmask);

    switch (reg) {
        case 0x000:
            return;
        case 0x020:
            R(dev, reg) = val;
            mx2_update_irq(dev);
            return;
        case 0x028: /* where bursts go */
            R(dev, reg)   = val;
            dev->dma_addr = val & MX2_MEM_MASK;
            return;
        case 0x034:
            if (val & 0x10000) {
                mx2_soft_reset(dev);
                return;
            }
            if (val & 0x80)
                dev->out_on = 0;
            if (val & 0x50) {
                dev->out_on = 1;
                dev->out_gen++;
            }
            return;
        case 0x02c:
        case 0x038:
        case 0x040:
        case 0x048:
        case 0x050:
        case 0x058:
            R(dev, reg) = val;
            dev->out_gen++;
            return;
        case 0x060:
            R(dev, reg) = val & MX2_I2C_PORT_MASK;
            if (dev->saa7110_i2c) {
                if (!(val & MX2_I2C_ENABLE))
                    val |= 3; /* disabling the port releases both lines */
                i2c_gpio_set(dev->saa7110_i2c, val & 1, (val >> 1) & 1);
            }
            return;
        case 0x15c: /* the quantizer matrices */
            dev->quant_raw[(val >> 8) & 0x7f] = val & 0xff;
            R(dev, reg)                        = val;
            return;
        case 0x164:
            R(dev, reg) = val;
            if (val & 1) {
                mx2_vde_decode(dev, dev->vde_chan);
                dev->vde_chan ^= 1;
            }
            return;
        case 0x220:
        case 0x228:
            R(dev, reg) = val;
            mx2_audio_rings(dev);
            return;
        case 0x21c:
            R(dev, reg)      = val;
            dev->a_pos_armed = !!(val & 0x100000);
            return;
        case 0x404:
            R(dev, reg) = val;
            mx2_tmr_rebase(dev, val);
            mx2_tmr_schedule(dev);
            return;
        case 0x408:
            R(dev, reg)    = val;
            dev->tmr_armed = 1;
            dev->pending &= ~INT_TIMER;
            mx2_update_irq(dev);
            mx2_tmr_schedule(dev);
            return;
        case 0x40c:
            R(dev, reg)      = val;
            dev->tmr_compare = val;
            dev->tmr_armed   = 1;
            mx2_tmr_schedule(dev);
            return;
        case 0x410:
            mx2_tmr_rebase(dev, mx2_tmr_count(dev));
            R(dev, reg) = val;
            mx2_tmr_schedule(dev);
            return;
        case 0x414:
            dev->mask = (val >> 16) & 0x7ff;
            dev->pending &= ~(val & 0x7ff);
            /* masking right after reading: nothing taken */
            if (isr_read)
                dev->pending |= dev->read_cleared;
            mx2_update_irq(dev);
            return;
        case 0x500: /* the DVP: the MODE straps read back */
            R(dev, reg) = (val & DVP_RW_MASK) | (R(dev, reg) & 0x00070000);
            return;
        case 0x710: /* the audio decoder starts over */
            R(dev, reg) = val;
            mx2_audio_reset_stream(dev);
            return;
        case 0x708: /* commands for the two descriptors */
        case 0x70c: {
            const int slot = (reg == 0x70c) ? 1 : 0;

            R(dev, reg) = val;
            if (!(val & 0x18)) {
                dev->a_slot[slot].ready = 0;
                if (!R(dev, 0x708) && !R(dev, 0x70c)) {
                    dev->a_running = 0;
                    dev->a_starved = 0;
                }
                return;
            }

            const uint32_t mode = (val >> 8) & 7;
            if (mode == 1) { /* INIT (0x0108) */
                const uint32_t da    = R(dev, 0x704) & MX2_MEM_MASK;
                const uint32_t desc0 = mx2_mem_read_be(dev, da + 0x14) & MX2_MEM_MASK;
                const uint32_t r1    = mx2_mem_read_be(dev, da + 0x08) & MX2_MEM_MASK;

                mx2_audio_reset_stream(dev);
                if (desc0 && ((desc0 == da) || (((desc0 + 0x18) & MX2_MEM_MASK) == da))) {
                    dev->a_desc_addr[0] = desc0;
                    dev->a_desc_addr[1] = (desc0 + 0x18) & MX2_MEM_MASK;
                } else {
                    dev->a_desc_addr[slot]     = da;
                    dev->a_desc_addr[slot ^ 1] = (da + (slot ? -0x18 : 0x18)) & MX2_MEM_MASK;
                }
                if (r1)
                    dev->a_r1 = r1;
                return;
            }

            const uint32_t da     = dev->a_desc_addr[slot];
            const uint32_t dwords = mx2_mem_read_be(dev, da);
            const uint32_t r1     = mx2_mem_read_be(dev, da + 0x08) & MX2_MEM_MASK;
            const uint32_t half   = dev->a_size >> 1;
            uint32_t       bytes  = (mode == 3) ? (dwords << 2) : half;

            if (half && (bytes > half))
                bytes = half;

            dev->a_slot[slot].ready    = 1;
            dev->a_slot[slot].cmd      = val;
            dev->a_slot[slot].src_half = (val >> 11) & 1;
            dev->a_slot[slot].dst_half = (val >> 12) & 1;
            dev->a_slot[slot].len      = bytes;
            dev->a_slot[slot].r1       = r1 ? r1 : dev->a_r1;

            if ((val & 0x08) || !dev->a_running) {
                dev->a_running = 1;
                dev->a_next    = slot;
                dev->a_starved = 0;
            }
            mx2_audio_move(dev, 0);
            return;
        }
        default:
            R(dev, reg) = val;
            return;
    }
}

uint32_t
scenic_mx2_direct_read(scenic_mx2_t *dev, uint32_t addr)
{
    if (((addr >> 21) & 7) != 1)
        return 0xffffffff;
    if (addr & 0x100000) {
        const uint32_t r = mx2_reg_read(dev, addr & 0x7ff);
        if (((addr & 0x7fc) != 0x404) && ((addr & 0x7fc) != 0x414))
            s3_mx2_log("MX2: R%03X -> %08X\n", addr & 0x7fc, r);
        return r;
    }
    return mx2_mem_read(dev, addr & 0xffffc);
}

void
scenic_mx2_direct_write(scenic_mx2_t *dev, uint32_t addr, uint32_t val)
{
    if ((addr >> 21) & 7)
        return;
    if (addr & 0x100000) {
        uint32_t bmask = 0;
        for (int i = 0; i < 4; i++)
            if (!(addr & (0x10000 << i)))
                bmask |= 0xffu << (i * 8);
        if ((addr & 0x7fc) != 0x15c)
            s3_mx2_log("MX2: R%03X <- %08X (%08X)\n", addr & 0x7fc, val, bmask);
        mx2_reg_write(dev, addr & 0x7ff, val, bmask);
    } else
        mx2_mem_write(dev, addr & 0xffffc, val);
}

/* Compressed data goes over the highway most significant byte first,
   into memory in that order: the stream's bytes come out in order. */
void
scenic_mx2_burst_write(scenic_mx2_t *dev, uint32_t val)
{
    mx2_mem_write(dev, dev->dma_addr,
                  (val >> 24) | ((val >> 8) & 0xff00) | ((val << 8) & 0xff0000) | (val << 24));
    dev->dma_addr = (dev->dma_addr + 4) & MX2_MEM_MASK;
    R(dev, 0x28)  = dev->dma_addr;
}

/* --- reset --- */

static void
mx2_soft_reset(scenic_mx2_t *dev)
{
    memset(dev->regs, 0, sizeof(dev->regs));
    if (dev->saa7110_i2c)
        i2c_gpio_set(dev->saa7110_i2c, 1, 1);
    R(dev, 0x020) = 0x000107c8;
    R(dev, 0x230) = 0x00000055;
    R(dev, 0x238) = 0x00001200;
    R(dev, 0x300) = 0x00000105; /* disabled, hard mute, 44.1 kHz */
    R(dev, 0x500) = dev->digitizer ? DVP_DIGITIZER : DVP_NO_DIGITIZER;

    dev->pending      = 0;
    dev->mask         = 0;
    dev->read_cleared = 0;
    dev->tmr_armed    = 0;
    dev->tmr_compare  = 0;
    mx2_tmr_rebase(dev, 0);
    timer_disable(&dev->tmr_timer);
    dev->dma_addr     = 0;
    dev->vde_chan     = 0;
    memset(dev->quant_raw, 0, sizeof(dev->quant_raw));
    dev->out_on       = 0;
    dev->a_pos_armed  = 0;
    dev->a_r1 = dev->a_r2 = dev->a_size = 0;
    dev->a_desc_addr[0] = dev->a_desc_addr[1] = 0;
    mx2_audio_reset_stream(dev);
    mx2_update_irq(dev);
}

void
scenic_mx2_reset(scenic_mx2_t *dev)
{
    mx2_soft_reset(dev);
    mx2_vde_free(dev);
    memset(dev->mem, 0, MX2_MEM_SIZE);
    if (dev->digitizer == SCENIC_MX2_DIGITIZER_VPX)
        vpx3225d_reset_model(&dev->vpx, VPX_MODEL_3220A);
    else if (dev->digitizer == SCENIC_MX2_DIGITIZER_SAA7110)
        mx2_saa7110_reset(dev);
    if (dev->tuner)
        philips_tuner_reset(dev->tuner);
}

void
scenic_mx2_set_isa_irq(scenic_mx2_t *dev, int isa_irq)
{
    if (!dev || dev->isa_irq == isa_irq)
        return;
    if (dev->isa_state && dev->isa_irq > 0) {
        picintc(1 << dev->isa_irq);
        dev->isa_state = 0;
    }
    dev->isa_irq = isa_irq;
    mx2_update_irq(dev);
}

scenic_mx2_t *
scenic_mx2_init(const scenic_mx2_host_t *host, int isa_irq, int digitizer)
{
    scenic_mx2_t *dev = calloc(1, sizeof(scenic_mx2_t));

    dev->host      = *host;
    dev->isa_irq   = isa_irq;
    if (digitizer == SCENIC_MX2_DIGITIZER_SAA7110 && (!host->saa7110_on_lpb || host->i2c_bus))
        dev->digitizer = SCENIC_MX2_DIGITIZER_SAA7110;
    else if ((digitizer == SCENIC_MX2_DIGITIZER_VPX || digitizer == SCENIC_MX2_DIGITIZER_VPX_TUNER) &&
             host->i2c_bus)
        dev->digitizer = SCENIC_MX2_DIGITIZER_VPX;
    dev->mem     = calloc(1, MX2_MEM_SIZE);

    dev->ade              = plm_audio_create_with_buffer(plm_buffer_create_with_capacity(16), TRUE);
    dev->a_buf            = malloc(MX2_ABUF_SIZE);
    dev->vid_buf          = plm_buffer_create_with_memory(NULL, 0, FALSE);
    dev->vid_scratch_size = 65536;
    dev->vid_scratch      = malloc(dev->vid_scratch_size);

    timer_add(&dev->tmr_timer, mx2_tmr_callback, dev, 0);
    timer_add(&dev->out_timer, mx2_out_timer, dev, 0);
    timer_on_auto(&dev->out_timer, 1000000.0 / 60.0);

    mx2_soft_reset(dev);

    if (dev->digitizer == SCENIC_MX2_DIGITIZER_VPX) {
        vpx3225d_reset_model(&dev->vpx, VPX_MODEL_3220A);
        vpx3225d_i2c_attach(host->i2c_bus, VPX_I2C_ADDR, &dev->vpx);
        dev->dvp_pixels = malloc(VPX3225D_MAX_WIDTH * 2 * VPX3225D_MAX_FIELD_LINES);
    } else if (dev->digitizer == SCENIC_MX2_DIGITIZER_SAA7110) {
        mx2_saa7110_reset(dev);
        void *bus = host->i2c_bus;
        if (!host->saa7110_on_lpb) {
            dev->saa7110_i2c = i2c_gpio_init("Scenic/MX2");
            bus = i2c_gpio_get_bus(dev->saa7110_i2c);
        }
        i2c_sethandler(bus, SAA7110_I2C_ADDR, 1,
                       mx2_saa7110_start, mx2_saa7110_read, mx2_saa7110_write, NULL, dev);
    }

    if (dev->digitizer) {
        timer_add(&dev->dvp_timer, mx2_dvp_timer, dev, 0);
        dev->input.consumer = video_input_consumer_attach(mx2_dvp_source_changed, dev);
    }
    /* The Diamond TV kit's Philips-type tuner shares the VPX's bus. */
    if (dev->digitizer == SCENIC_MX2_DIGITIZER_VPX && digitizer == SCENIC_MX2_DIGITIZER_VPX_TUNER)
        dev->tuner = philips_tuner_init(host->i2c_bus, TUNER_I2C_ADDR, PHILIPS_TUNER_AUTO, dev->input.consumer, false);

    dev->snd_src = sound_source_add_stream(I_NORMAL, mx2_get_buffer, dev);
    if (dev->snd_src)
        sound_source_set_label(dev->snd_src, "S3 Scenic/MX2");

    return dev;
}

void
scenic_mx2_close(scenic_mx2_t *dev)
{
    if (!dev)
        return;

    if (dev->snd_src)
        sound_source_remove(dev->snd_src);
    timer_disable(&dev->tmr_timer);
    timer_disable(&dev->out_timer);
    if (dev->tuner)
        philips_tuner_close(dev->tuner);
    if (dev->digitizer) {
        timer_disable(&dev->dvp_timer);
        video_input_consumer_detach(dev->input.consumer);
    }
    if (dev->digitizer == SCENIC_MX2_DIGITIZER_VPX) {
        vpx3225d_i2c_detach(dev->host.i2c_bus, VPX_I2C_ADDR, &dev->vpx);
        free(dev->dvp_pixels);
    }
    if (dev->saa7110_i2c)
        i2c_gpio_close(dev->saa7110_i2c);
    else if (dev->digitizer == SCENIC_MX2_DIGITIZER_SAA7110)
        i2c_removehandler(dev->host.i2c_bus, SAA7110_I2C_ADDR, 1,
                          mx2_saa7110_start, mx2_saa7110_read, mx2_saa7110_write, NULL, dev);
    if (dev->isa_state)
        picintc(1 << dev->isa_irq);

    mx2_vde_free(dev);
    plm_audio_destroy(dev->ade);
    free(dev->a_buf);
    dev->vid_buf->bytes = NULL;
    plm_buffer_destroy(dev->vid_buf);
    free(dev->vid_scratch);
    free(dev->mem);
    free(dev);
}
