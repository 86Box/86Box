/*
 * 86Box    A hypervisor and IBM PC system emulator that specializes in
 *          running old operating systems and software designed for IBM
 *          PC systems and compatibles from 1981 through fairly recent
 *          system designs based on the PCI bus.
 *
 *          This file is part of the 86Box distribution.
 *
 *          ATI Rage 128 Pro -- video capture engine: CAP_INT_CNTL,
 *          CAP_INT_STATUS, the CAP0 and CAP1 register sets and
 *          VID_BUFFER_CONTROL.
 *
 *          The chip has two capture units that take digitized video from
 *          a decoder on the board through the video port and store it in
 *          the frame buffer, where the overlay can show it or the host
 *          can read it (Video Capture: Video capture). A board with a TV
 *          decoder, such as the All-In-Wonder 128 with its Bt829, wires
 *          the decoder to one byte lane of the port and its pixel clock
 *          to a clock pad; the decoder model then hands the engine one
 *          field at a time through the interface in
 *          vid_ati_rage128_cap.h, and the engine writes each field to
 *          the buffer the unit's registers select.
 *
 *          Each byte lane has a field timer that runs while a decoder is
 *          attached. At each field boundary it writes the field that has
 *          just ended to its buffer, raises that buffer's interrupt, asks
 *          the decoder for the field now starting and picks that field's
 *          buffer. A unit takes part only while CAPx_EN is set, its clock
 *          select in FCP_CNTL names the decoder's clock pad and
 *          VIDEOMUX_CNTL routes the lane to the capture port. On a board
 *          with no decoder there is no timer, and the registers are
 *          storage that reads back what the guide allows.
 *
 *          The model covers the buffer types and modes, the capture
 *          windows, one-shot capture of a field, VBI capture, mirroring,
 *          the YVYU422 and VYUY422 packings with signed chroma,
 *          CAPx_BUF_STATUS, the position counters in CAPx_DEBUG and the
 *          interrupts. A unit set to downscale or decimate, or to take a
 *          one-shot frame, or set to a 16-bit port, captures nothing:
 *          those paths are not modeled. ANC
 *          capture is not modeled either; its registers are storage.
 *          Further fields are stored and read back but change nothing:
 *          in CAPx_CONFIG, CAPx_SOFT_PULL_DOWN_EN,
 *          CAPx_VIP_EXTEND_FLAG_EN, FAKE_FIELD_EN and
 *          CAPx_FIELD_START_LINE_DIFF; CAPx_XSHARPNESS, whose filter is
 *          not modeled at any level; CAPx_VIDEO_SYNC_TEST; and
 *          VID_BUFFER_CONTROL.
 *
 *          Relevant literature:
 *
 *          [1] ATI Technologies, "RAGE 128 PRO Register Reference Guide",
 *              RRG-G04500-C Rev 1.01, January 2000. Cited below as
 *              "RRG: <register>, p. <printed page> / PDF <viewer page>".
 *              It has GEN_INT_STATUS, FCP_CNTL, VIDEOMUX_CNTL and
 *              VID_BUFFER_CONTROL but no capture register pages.
 *
 *          [2] ATI Technologies, "RAGE 128 Register Reference Supplement,
 *              Multimedia Registers", 1999: the field-level description
 *              of every capture register. Cited as "Multimedia Registers:
 *              <register>".
 *
 *          [3] ATI Technologies, "RAGE 128 Programmer's Guide Supplement,
 *              Video Capture", 1999, section 8.1: the programming model,
 *              buffer management, continuous and host-triggered capture
 *              and the interrupts. Cited as "Video Capture: <section
 *              title>".
 *
 * Authors: skiretic.
 *
 *          Copyright 2026 skiretic.
 */
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <86box/86box.h>
#include <86box/device.h>
#include <86box/mem.h>
#include <86box/thread.h>
#include <86box/timer.h>
#include <86box/video.h>
#include <86box/vid_svga.h>
#include <86box/vid_ati_rage128.h>
#include <86box/vid_ati_rage128_regs.h>
#include <86box/vid_ati_rage128_cap.h>

/* Register slots of one unit, the offset from the unit's first register
   divided by 4. Slot 21 (0x0974 and 0x09e4) has no register. */
enum {
    SLOT_BUF0 = 0,
    SLOT_BUF1,
    SLOT_BUF0_EVEN,
    SLOT_BUF1_EVEN,
    SLOT_PITCH,
    SLOT_V_WINDOW,
    SLOT_H_WINDOW,
    SLOT_VBI_ODD,
    SLOT_VBI_EVEN,
    SLOT_VBI_V_WINDOW,
    SLOT_VBI_H_WINDOW,
    SLOT_PORT_MODE,
    SLOT_TRIG,
    SLOT_DEBUG,
    SLOT_CONFIG,
    SLOT_ANC_ODD,
    SLOT_ANC_EVEN,
    SLOT_ANC_H_WINDOW,
    SLOT_SYNC_TEST,
    SLOT_ONESHOT,
    SLOT_BUF_STATUS,
    SLOT_NONE,
    SLOT_XRATIO,
    SLOT_XSHARPNESS,
    SLOT_COUNT
};

/* The bits a write keeps in each slot: the documented fields, with the
   bits the supplement calls hardwired to zero (bits 1:0 of every buffer
   offset, the pitch and the window widths) and the read-only fields
   left out (Multimedia Registers: CAP0_BUF0_OFFSET to CAP0_XSHARPNESS).
   TRIG_CNTL keeps CAPx_EN and CAPx_VSYNC_CLR; its TRIGGER_W bit is a
   command and is handled on its own. CONFIG keeps every field but
   START_BUF_R; DEBUG and CAPx_BUF_STATUS have read-only fields only. */
static const uint32_t vcap_wmask[SLOT_COUNT] = {
    [SLOT_BUF0]         = 0x03fffffc,
    [SLOT_BUF1]         = 0x03fffffc,
    [SLOT_BUF0_EVEN]    = 0x03fffffc,
    [SLOT_BUF1_EVEN]    = 0x03fffffc,
    [SLOT_PITCH]        = 0x00000ffc,
    [SLOT_V_WINDOW]     = 0x0fff0fff,
    [SLOT_H_WINDOW]     = 0x0ffc0fff,
    [SLOT_VBI_ODD]      = 0x03fffffc,
    [SLOT_VBI_EVEN]     = 0x03fffffc,
    [SLOT_VBI_V_WINDOW] = 0x0fff0fff,
    [SLOT_VBI_H_WINDOW] = 0x0ffc0fff,
    [SLOT_PORT_MODE]    = 0x00000006,
    [SLOT_TRIG]         = 0x00010010,
    [SLOT_DEBUG]        = 0x00000000,
    [SLOT_CONFIG]       = 0x2dfffffb,
    [SLOT_ANC_ODD]      = 0x03fffffc,
    [SLOT_ANC_EVEN]     = 0x03fffffc,
    [SLOT_ANC_H_WINDOW] = 0x00000ffc,
    [SLOT_SYNC_TEST]    = 0x0000002f,
    [SLOT_ONESHOT]      = 0x03fffffc,
    [SLOT_BUF_STATUS]   = 0x00000000,
    [SLOT_NONE]         = 0x00000000,
    [SLOT_XRATIO]       = 0xffffffff,
    [SLOT_XSHARPNESS]   = 0x0000001f
};

/* CAP_INT_CNTL and CAP_INT_STATUS: nine sources per unit, unit 0 in bits
   8:0 and unit 1 in bits 24:16 (Multimedia Registers: CAP_INT_CNTL,
   CAP_INT_STATUS). Within a unit, bits 3:0 are BUF0, BUF0_EVEN, BUF1 and
   BUF1_EVEN, which are also the buffer pointer numbers 0 to 3 of the
   buffer table, bits 5:4 the VBI buffers 0 and 1 and bit 6 the
   one-shot buffer. */
#define VCAP_INT_MASK     0x01ff01ffu
#define VCAP_INT_UNIT     0x000001ffu
#define VCAP_INT_VBI0     4
#define VCAP_INT_ONESHOT  6
#define VID_BUFFER_WMASK  0x00111f1fu /* both water marks, FULL_BUFFER_EN, VID_BUFFER_RESET */
#define VCAP_ANC_EN       (1u << 12) /* CONFIG: CAPx_ANC_DECODE_EN */
#define VCAP_VBI_EN       (1u << 13) /* CONFIG: CAPx_VBI_EN */

/* CAPx_TRIGGER_R, CAP0_TRIG_CNTL [1:0] (Multimedia Registers: CAP0_TRIG_CNTL). */
#define TRIG_COMPLETE    0
#define TRIG_PENDING     1
#define TRIG_IN_PROGRESS 2

/* The target of a field in progress: buffer pointer 0 to 3, or the
   one-shot buffer. */
#define TARGET_ONESHOT 4

/* FCP_CNTL clock source codes besides the two pads a decoder can drive:
   the inverted pads (RRG: FCP_CNTL, p. 3-105 / PDF 123). */
#define FCP_PCLKB 2
#define FCP_HREFB 5

/* VIDEOMUX_CNTL: VIDEO_EN_LOW connects the pdata port, the low byte, to
   video capture, and VIDEO_EN_HIGH extends capture onto part of the
   memory bus (RRG: VIDEOMUX_CNTL, p. 3-208 / PDF 226). The model takes
   VIDEO_EN_HIGH as the switch for the high byte (modeled); the guide
   may mean the upper half of a 16-bit port only. */
#define VIDEOMUX_VIDEO_EN_LOW  (1u << 0)
#define VIDEOMUX_VIDEO_EN_HIGH (1u << 1)

/* The widest line the engine converts, in bytes: more than the largest
   window start plus width the registers can hold. */
#define VCAP_LINE_MAX 8192

/* Log-once flags for the paths a unit does not model. */
#define LOG_SCALE   (1u << 0)
#define LOG_MIRROR  (1u << 1)
#define LOG_FRAME1  (1u << 2)
#define LOG_PORT16  (1u << 3)
#define LOG_ANC     (1u << 4)
#define LOG_TABLE   (1u << 5)

typedef struct vcap_unit_t {
    uint32_t reg[SLOT_COUNT]; /* stored register values */
    int      trig;            /* CAPx_TRIGGER_R */
    uint32_t vsync_cnt;       /* CAPx_VSYNC_CNT */
    uint32_t v_status;        /* CAPx_V_STATUS: fields seen, 12 bits */
    int      started;         /* continuous capture found its start field */
    int      pos;             /* next position in the buffer sequence */
    int      busy;            /* a field is in progress into target */
    int      target;          /* buffer pointer 0-3 or TARGET_ONESHOT */
    int      lane;            /* byte lane of the field in progress */
    int      cur_buf;         /* CAPx_CUR_VID_BUF */
    int      pre_buf;         /* CAPx_PRE_VID_BUF */
    int      cur_field;       /* CAPx_CUR_FIELD, 1 = odd */
    int      pre_field;       /* CAPx_PRE_FIELD, 1 = odd */
    int      buf_set;         /* START_BUF_R: 1 = the BUF1 pair */
    int      was_cur_buf;     /* cur_buf and buf_set before the field in */
    int      was_buf_set;     /* progress took them */
    int      vbi_busy;        /* the VBI part of a field is in progress */
    int      vbi_lane;        /* byte lane of that field */
    int      vbi_cur;         /* CAPx_CUR_VBI_BUF: 0 odd, 1 even */
    int      vbi_pre;         /* CAPx_PRE_VBI_BUF */
    uint32_t logged;
} vcap_unit_t;

typedef struct vcap_lane_t {
    struct rage128_t     *dev;
    int                   idx;
    rage128_vcap_source_t source;
    void                 *priv;
    int                   clk_pad;
    pc_timer_t            timer;
    rage128_vcap_field_t  field;    /* the field now on the lane */
    int                   has_field;
    uint64_t              field_tsc; /* tsc at that field's vertical sync */
} vcap_lane_t;

/* The timer that ends a unit's VBI capture inside the field. */
typedef struct vcap_vbi_timer_t {
    struct rage128_t *dev;
    int               unit;
    pc_timer_t        timer;
} vcap_vbi_timer_t;

typedef struct rage128_vcap_t {
    mutex_t         *mtx;
    uint32_t         vid_buffer_control;
    uint32_t         int_cntl;
    uint32_t         int_status;
    vcap_unit_t      unit[2];
    vcap_lane_t      lane[2];
    vcap_vbi_timer_t vbi[2];
} rage128_vcap_t;

/* A field to store, taken from the registers when the field ends. */
typedef struct vcap_job_t {
    int                  unit;
    int                  target;
    uint32_t             base;
    uint32_t             pitch;
    uint32_t             v_start, v_end;
    uint32_t             h_start, h_width;
    uint32_t             config;
    int                  mirror;  /* store the window right to left */
    rage128_vcap_field_t field;
} vcap_job_t;

/* Store len bytes into local memory at offset a the way a guest CPU
   store through the linear aperture does it, so every observer of VRAM
   sees the capture engine as one more outside writer: the GPU-offload
   flush-point telemetry, the GPU backend, the svga core's dirty pages
   and the GPU mirror's host-newer marks. An offset past the installed
   memory wraps through vram_mask, as on every local engine path. */
static void
vcap_vram_store(rage128_t *dev, uint32_t a, const uint8_t *src, uint32_t len)
{
    svga_t *svga = &dev->svga;

    while (len) {
        uint32_t run;

        a   &= dev->vram_mask;
        run = dev->vram_mask + 1u - a;
        if (run > len)
            run = len;
        if (dev->synctel)
            rage128_synctel_cpu_write(dev, a, run);
        if (dev->gpu)
            rage128_gpu_cpu_access(dev, a, run, 1);
        memcpy(&svga->vram[a], src, run);
        for (uint32_t o = 0; o < run; o += 0x1000u)
            svga->changedvram[(a + o) >> 12] = svga->monitor->mon_changeframecount;
        svga->changedvram[(a + run - 1u) >> 12] = svga->monitor->mon_changeframecount;
        r128_vram_hnew(dev, a, run);
        a += run;
        src += run;
        len -= run;
    }
}

/* The buffer pointers a unit cycles through, from the buffer table of
   the supplement: field single 0; field double 0, 2; frame single 0, 1;
   frame double 0, 1, 2, 3; alternating single 0, 1; alternating double
   0, 1, 2, 3; alternating triple 0, 1, 2. Pointer 0 is BUF0, 1 BUF0_EVEN,
   2 BUF1 and 3 BUF1_EVEN (Video Capture: Video capture buffer
   management). The table lists no other combination, and what the chip
   does with one is not documented, so the model captures nothing for it
   and returns 0. */
static int
vcap_sequence(uint32_t config, const uint8_t **seq)
{
    static const uint8_t one[]  = { 0 };
    static const uint8_t two[]  = { 0, 2 };
    static const uint8_t pair[] = { 0, 1 };
    static const uint8_t four[] = { 0, 1, 2, 3 };
    static const uint8_t tri[]  = { 0, 1, 2 };
    uint32_t             type   = (config >> RAGE128_CAP_BUF_TYPE_SHIFT) & 3u;
    uint32_t             mode   = (config >> RAGE128_CAP_BUF_MODE_SHIFT) & 3u;

    switch (type << 2 | mode) {
        case 0 << 2 | 0: /* field, single */
            *seq = one;
            return 1;
        case 0 << 2 | 1: /* field, double */
            *seq = two;
            return 2;
        case 2 << 2 | 0: /* frame, single */
        case 1 << 2 | 0: /* alternating, single */
            *seq = pair;
            return 2;
        case 2 << 2 | 1: /* frame, double */
        case 1 << 2 | 1: /* alternating, double */
            *seq = four;
            return 4;
        case 1 << 2 | 2: /* alternating, triple */
            *seq = tri;
            return 3;
        default:
            return 0;
    }
}

/* The byte lane a unit listens to, or -1 when it takes no field from a
   decoder. In 8-bit mode PORT_BYTE_USED picks the lane (Multimedia
   Registers: CAP0_PORT_MODE_CNTL); the 16-bit mode is not modeled. The
   unit is clocked by the pad its FCP_CNTL source select names,
   FCP0_SRC_SEL for unit 0 in [2:0] and FCP1_SRC_SEL for unit 1 in
   [10:8]; the reset value 4 is
   ground (RRG: FCP_CNTL, p. 3-105 / PDF 123). The capture clock comes
   from the decoder, and software selects the pad the decoder drives
   (Video Capture: Video capture clock control). So a unit takes a lane's
   fields only when its source is that pad, in either polarity, and
   VIDEOMUX_CNTL connects the lane; with any other source, ground
   included, it captures nothing. */
static int
vcap_unit_lane(const rage128_t *dev, const rage128_vcap_t *vc, int u)
{
    const vcap_unit_t *un = &vc->unit[u];
    uint32_t           pm = un->reg[SLOT_PORT_MODE];
    uint32_t           sel;
    int                lane, pad;

    if (pm & RAGE128_CAP_PORT_WIDTH_16)
        return -1;
    lane = (pm & RAGE128_CAP_PORT_BYTE_UPPER) ? RAGE128_VCAP_LANE_HIGH : RAGE128_VCAP_LANE_LOW;
    if (!vc->lane[lane].source)
        return -1;
    if (!(dev->videomux_cntl & (lane ? VIDEOMUX_VIDEO_EN_HIGH : VIDEOMUX_VIDEO_EN_LOW)))
        return -1;
    sel = (dev->pll_regs[RAGE128_PLL_FCP_CNTL] >> (u ? 8 : 0)) & 7u;
    pad = vc->lane[lane].clk_pad;
    if (pad == RAGE128_VCAP_CLK_PCLK && (sel == RAGE128_VCAP_CLK_PCLK || sel == FCP_PCLKB))
        return lane;
    if (pad == RAGE128_VCAP_CLK_HREF && (sel == RAGE128_VCAP_CLK_HREF || sel == FCP_HREFB))
        return lane;
    return -1;
}

/* The scaler leaves a field as it came only at its 1:1 settings: with
   the decimator selected, CAPx_HORZ_DOWN and CAPx_VERT_DOWN normal; with the
   downscaler, XRATIO and YRATIO at 0x1000, one input pixel per output
   pixel in 4.12 (Multimedia Registers: CAP0_CONFIG, CAP0_DWNSC_XRATIO;
   Video Capture: Video capture down scaler). */
static int
vcap_unscaled(const vcap_unit_t *un)
{
    uint32_t cfg = un->reg[SLOT_CONFIG];
    uint32_t r   = un->reg[SLOT_XRATIO];
    int      h   = (cfg & RAGE128_CAP_HDWNS_DEC) ? !((cfg >> RAGE128_CAP_HORZ_DOWN_SHIFT) & 3u)
                                                 : (r & 0xffffu) == 0x1000u;
    int      v   = (cfg & RAGE128_CAP_VDWNS_DEC) ? !((cfg >> RAGE128_CAP_VERT_DOWN_SHIFT) & 3u)
                                                 : (r >> 16) == 0x1000u;

    return h && v;
}

static void
vcap_log_once(vcap_unit_t *un, int u, uint32_t flag, const char *what)
{
    if (!(un->logged & flag)) {
        un->logged |= flag;
        rage128_log("RAGE128 CAP%d: %s is not modeled; no capture\n", u, what);
    }
}

/* Mirror the interrupt state into GEN_INT_STATUS: CAPx_INT_ACTIVE is set
   while the unit has a CAP_INT_STATUS bit set whose CAP_INT_CNTL enable
   is set (RRG: GEN_INT_STATUS, p. 3-194 / PDF 212). Called with the
   mutex held; the caller re-evaluates INTA after releasing it. */
static void
vcap_int_refresh(rage128_t *dev, const rage128_vcap_t *vc)
{
    uint32_t act  = vc->int_status & vc->int_cntl;
    uint32_t bits = ((act & VCAP_INT_UNIT) ? RAGE128_GIS_CAP0_ACTIVE : 0)
        | ((act & (VCAP_INT_UNIT << 16)) ? RAGE128_GIS_CAP1_ACTIVE : 0);

    atomic_fetch_and(&dev->gen_int_status, ~(RAGE128_GIS_CAP_ACTIVE & ~bits));
    atomic_fetch_or(&dev->gen_int_status, bits);
}

/* Whether a unit can store field f at all: it decodes the stream
   format CAPx_STREAM_FORMAT names (Video Capture: Video stream format),
   and set to another format it finds no picture in the decoder's bytes;
   the scaler and the decimator are not modeled, and a unit set to use
   them captures nothing. */
static int
vcap_takes(vcap_unit_t *un, int u, uint32_t cfg, const rage128_vcap_field_t *f)
{
    if ((int) ((cfg >> RAGE128_CAP_STREAM_FORMAT_SHIFT) & 3u) != f->format)
        return 0;
    if (!vcap_unscaled(un)) {
        vcap_log_once(un, u, LOG_SCALE, "downscaling or decimation");
        return 0;
    }
    return 1;
}

/* Whether a target refuses the field because it would mirror a window
   that starts inside a pixel pair. Mirroring is modeled for a window
   that starts on a pair, CAPx_H_START a multiple of 4 (see
   vcap_store_rows); for one that starts inside a pair, which chroma the
   mirrored pixels take is not documented, so a target whose mirror bit
   is set, CAPx_ONESHOT_MIRROR_EN for the one-shot buffer and
   CAPx_MIRROR_EN for the continuous buffers, captures nothing there. */
static int
vcap_mirror_refuses(vcap_unit_t *un, int u, uint32_t cfg, uint32_t bit)
{
    if ((cfg & bit) && (un->reg[SLOT_H_WINDOW] & 3u)) {
        vcap_log_once(un, u, LOG_MIRROR, "mirroring of a window that starts inside a pixel pair");
        return 1;
    }
    return 0;
}

/* Whether a pending field one-shot takes a field of this parity: in
   one-shot input mode only a field of the START_FIELD parity, in
   continuous mode either (see vcap_start). */
static int
vcap_oneshot_takes(uint32_t cfg, int odd)
{
    return (cfg & RAGE128_CAP_INPUT_CONTINUOUS)
        || !odd == !!(cfg & RAGE128_CAP_START_FIELD_EVEN);
}

/* Start capturing the field now on a unit's lane, if the unit takes it.
   The field goes to one buffer:
   - A host trigger waiting (CAPx_TRIGGER_R pending) sends it to the
     one-shot buffer, and CAPx_TRIGGER_R reads "capture in progress"
     until it ends. A trigger captures one field when ONESHOT_MODE is
     field (Video Capture: Host triggered video capture). In one-shot
     input mode that is the next field of the START_FIELD parity, and a
     field of the other parity leaves the trigger pending (modeled; the
     guides do not say which field). ATI's Win98 capture driver depends
     on it: it re-arms the one-shot from each CAP0_ONESHOT_INT, counts
     one frame time (NTSC or PAL) per completed one-shot as its capture
     clock, and keeps only the field type its client asked for (RE:
     ATIPPCAP.VXD @0x102f37). A one-shot of every field would run that
     clock at twice real time; one of every second field would be all
     of one parity, possibly the rejected one. In continuous mode a
     trigger takes the next field of either parity.
   - Otherwise, in continuous mode, it goes to the next pointer of the
     buffer sequence (Video Capture: Video capture buffer management).
     The buffer is chosen by the position in that cycle, not by the
     field's parity (modeled): the table gives cycles, and the
     alternating triple cycle 0, 1, 2 cannot follow parity. The cycle
     starts at the first field of the START_FIELD parity after CAPx_EN
     is set, at BUF0 or, with START_BUF_W set, at the first BUF1 pointer
     of the cycle (modeled; Multimedia Registers: CAP0_CONFIG names the
     fields only). So with START_FIELD even a frame buffer holds the
     even field in BUF0, and a field the decoder does not send shifts
     the parity of the buffers after it. The field buffer type keeps
     fields of the START_FIELD parity and discards the others (modeled;
     the supplement says only that one type of field is captured).
   In continuous mode a one-shot field is one the continuous buffers do
   not get: it is intercepted (Video Capture: Host triggered video
   capture). The model advances the sequence past it, so the field after
   it lands where it would have without the trigger (modeled). A
   one-shot frame is not modeled: the trigger stays pending. A target
   that would mirror a window starting inside a pixel pair takes no
   field: the trigger stays pending, or the continuous buffers take
   nothing and their sequence does not advance (see
   vcap_mirror_refuses). */
static void
vcap_start(rage128_t *dev, rage128_vcap_t *vc, int u, int lane, const rage128_vcap_field_t *f)
{
    vcap_unit_t   *un  = &vc->unit[u];
    uint32_t       cfg = un->reg[SLOT_CONFIG];
    const uint8_t *seq;
    int            n, target = -1;
    int            even       = !f->odd;
    int            start_even = !!(cfg & RAGE128_CAP_START_FIELD_EVEN);

    if (!(un->reg[SLOT_TRIG] & RAGE128_CAP_EN) || vcap_unit_lane(dev, vc, u) != lane)
        return;
    /* CAPx_VSYNC_CNT counts the fields the enabled unit sees, 8 bits
       wide; CAPx_VSYNC_CLR set holds it at zero (Multimedia Registers:
       CAP0_TRIG_CNTL lists both fields without a description; modeled). */
    if (!(un->reg[SLOT_TRIG] & RAGE128_CAP_VSYNC_CLR))
        un->vsync_cnt = (un->vsync_cnt + 1u) & 0xffu;
    /* CAPx_V_STATUS counts the same fields, 12 bits wide, and
       CAPx_VSYNC_CLR does not clear it (modeled; the supplement describes
       neither field). */
    un->v_status = (un->v_status + 1u) & 0xfffu;
    if ((int) ((cfg >> RAGE128_CAP_STREAM_FORMAT_SHIFT) & 3u) != f->format)
        return;
    /* CAPx_EN enables VBI capture as well as video capture (Video
       Capture: Continuous video capture), so a unit with CAPx_VBI_EN set
       takes the VBI part of every field it sees, in either input mode;
       ATI's Win98 capture driver runs it beside one-shot video capture.
       One buffer holds the VBI data of one field (Video Capture: VBI
       data capture): the odd field goes to CAPx_VBI_ODD_OFFSET with
       interrupt VBI0, the even field to CAPx_VBI_EVEN_OFFSET with VBI1,
       the pairing ATI's driver reads them back with (RE: ATI2VXAA.VXD
       @0x11c765). The scaler and mirroring work on pixels, and nothing
       documents them acting on the raw VBI samples, so VBI capture
       runs whatever they are set to (modeled). */
    if (cfg & VCAP_VBI_EN) {
        un->vbi_busy = 1;
        un->vbi_lane = lane;
        un->vbi_cur  = !f->odd;
    }
    if (!vcap_takes(un, u, cfg, f))
        return;
    if (cfg & VCAP_ANC_EN)
        vcap_log_once(un, u, LOG_ANC, "ANC capture");

    if (un->trig == TRIG_PENDING) {
        if (cfg & RAGE128_CAP_ONESHOT_FRAME)
            vcap_log_once(un, u, LOG_FRAME1, "one-shot frame capture");
        else if (vcap_oneshot_takes(cfg, f->odd)
                 && !vcap_mirror_refuses(un, u, cfg, RAGE128_CAP_ONESHOT_MIRROR_EN)) {
            target   = TARGET_ONESHOT;
            un->trig = TRIG_IN_PROGRESS;
        }
    }
    if ((cfg & RAGE128_CAP_INPUT_CONTINUOUS)
        && !vcap_mirror_refuses(un, u, cfg, RAGE128_CAP_MIRROR_EN)) {
        n = vcap_sequence(cfg, &seq);
        if (!n)
            vcap_log_once(un, u, LOG_TABLE, "a buffer type and mode outside the buffer table");
        if (n && !un->started && even == start_even) {
            un->started = 1;
            un->pos     = 0;
            if (cfg & RAGE128_CAP_START_BUF_W)
                for (int i = 0; i < n; i++)
                    if (seq[i] >= 2) {
                        un->pos = i;
                        break;
                    }
        }
        if (n && un->started
            && !(((cfg >> RAGE128_CAP_BUF_TYPE_SHIFT) & 3u) == 0 && even != start_even)) {
            int ptr = seq[un->pos % n];

            un->pos = (un->pos + 1) % n;
            if (target < 0)
                target = ptr;
        }
    }
    if (target < 0)
        return;
    un->busy      = 1;
    un->target    = target;
    un->lane      = lane;
    un->cur_field = f->odd;
    if (target != TARGET_ONESHOT) {
        un->was_cur_buf = un->cur_buf;
        un->was_buf_set = un->buf_set;
        un->cur_buf     = target;
        un->buf_set     = target >= 2;
    }
}

/* The lines of a field: 262.5 at 525 lines per frame and 312.5 at 625,
   which the field period tells apart: 16.7 ms against 20 ms. */
static double
vcap_field_lines(double period_us)
{
    return (period_us > 18000.0) ? 312.5 : 262.5;
}

/* Whether the field now on a lane has reached line V_START of a unit's
   capture window. The unit counts lines from the field's vertical sync,
   where the lane's field timer runs (Multimedia Registers:
   CAP0_V_WINDOW). */
static int
vcap_window_open(const vcap_lane_t *ln, uint32_t v_start)
{
    double lines = vcap_field_lines(ln->field.period_us);
    double us    = (double) (tsc - ln->field_tsc) * 4294967296.0 / (double) TIMER_USEC;

    return us * lines >= (double) v_start * ln->field.period_us;
}

/* A host trigger written while the field now on the unit's lane is
   still before the unit's capture window captures that field: the
   trigger asks for the next field to be captured (Multimedia Registers:
   CAP0_TRIG_CNTL), and the unit has not begun to store this one; that
   the chip latches "next field" at the window start rather than at the
   vertical sync is not documented (modeled). This is how a driver that
   re-arms the one-shot from its CAP0_ONESHOT_INT handler loses no
   field it can take: the interrupt comes when the unit finishes a
   field (Video Capture: Interrupt and data transfer), and the handler
   runs in the vertical blanking before the next field's window opens
   (modeled). In one-shot input mode the field must also have the
   START_FIELD parity (see vcap_start), so such a driver gets one field
   per frame. Only a unit enabled before the write does this; a write
   that sets CAPx_EN and TRIGGER_W together waits for the next field
   (modeled). In continuous mode the trigger intercepts the field the
   continuous buffers were about to get (Video Capture: Host triggered
   video capture), and the sequence stays advanced past it, as when the
   trigger comes before the field (modeled). Called with the mutex
   held. */
static void
vcap_trigger_now(rage128_t *dev, rage128_vcap_t *vc, int u)
{
    vcap_unit_t *un   = &vc->unit[u];
    uint32_t     cfg  = un->reg[SLOT_CONFIG];
    int          lane = vcap_unit_lane(dev, vc, u);
    vcap_lane_t *ln;

    if (lane < 0 || un->trig != TRIG_PENDING || (cfg & RAGE128_CAP_ONESHOT_FRAME))
        return;
    ln = &vc->lane[lane];
    if (!ln->has_field || vcap_window_open(ln, un->reg[SLOT_V_WINDOW] & 0xfffu)
        || !vcap_takes(un, u, cfg, &ln->field))
        return;
    if (!vcap_oneshot_takes(cfg, ln->field.odd)
        || vcap_mirror_refuses(un, u, cfg, RAGE128_CAP_ONESHOT_MIRROR_EN))
        return;
    if (un->busy) {
        un->cur_buf = un->was_cur_buf;
        un->buf_set = un->was_buf_set;
    }
    un->trig      = TRIG_IN_PROGRESS;
    un->busy      = 1;
    un->target    = TARGET_ONESHOT;
    un->lane      = lane;
    un->cur_field = ln->field.odd;
}

/* Take what storing a unit's finished field needs from its registers:
   the field goes where the registers point when it ends. The one-shot
   buffer is mirrored with CAPx_ONESHOT_MIRROR_EN and the continuous
   buffers with CAPx_MIRROR_EN (Video Capture: Hardware mirroring;
   Multimedia Registers: CAP0_CONFIG). */
static void
vcap_job(const rage128_vcap_t *vc, int u, const rage128_vcap_field_t *f, vcap_job_t *j)
{
    static const int ptr_slot[4] = { SLOT_BUF0, SLOT_BUF0_EVEN, SLOT_BUF1, SLOT_BUF1_EVEN };
    const vcap_unit_t *un = &vc->unit[u];

    j->unit    = u;
    j->target  = un->target;
    j->base    = un->reg[un->target == TARGET_ONESHOT ? SLOT_ONESHOT : ptr_slot[un->target]];
    j->pitch   = un->reg[SLOT_PITCH];
    j->v_start = un->reg[SLOT_V_WINDOW] & 0xfffu;
    j->v_end   = un->reg[SLOT_V_WINDOW] >> 16;
    j->h_start = un->reg[SLOT_H_WINDOW] & 0xfffu;
    j->h_width = un->reg[SLOT_H_WINDOW] >> 16;
    j->config  = un->reg[SLOT_CONFIG];
    j->mirror  = !!(j->config
                   & (un->target == TARGET_ONESHOT ? RAGE128_CAP_ONESHOT_MIRROR_EN
                                                   : RAGE128_CAP_MIRROR_EN));
    j->field   = *f;
}

/* Store a finished field. The window takes the lines V_START to V_END,
   both included, of the unit's line count, and H_WIDTH bytes of each
   line from byte H_START; both are in bytes of the stream, not pixels
   (Multimedia Registers: CAP0_V_WINDOW, CAP0_H_WINDOW). The end is
   inclusive as in the supplement's examples, which program V_END as the
   height plus V_START minus one (Video Capture: Synchronization between
   video capture and video overlay), and as in the GATOS driver
   (GATOS xf86-video-ati r128_video.c R128PutVideo). Window line k goes to
   the buffer base plus k times CAPx_BUF_PITCH.

   Both 8-bit streams carry Cb Y Cr Y. VIDEO_IN_FORMAT names the packing
   in memory with the overlay's names (Multimedia Registers:
   CAP0_CONFIG): VYUY422 is the YUY2 order Y0 Cb Y1 Cr, the overlay's
   source format 0xB, and YVYU422 keeps the stream's order, format 0xC.
   The supplement does not state the conversion; GATOS captures with
   VYUY422 and shows the buffer as overlay format 0xB (GATOS
   xf86-video-ati r128_video.c R128PutVideo, R128DisplayVideo422), so the
   model reorders (modeled). CAPx_VIDEO_SIGNED_UV converts each chroma byte
   from offset binary to two's complement, which flips its top bit.

   The window also takes the decoder's VBI rows that fall inside it, with
   the same conversion, counted from the first byte of the row (modeled;
   the guides say nothing on it). A row whose length is not a whole
   number of groups, such as a 1690-byte VBI line, keeps its last bytes
   as sent (modeled). ATI's Win98 WDM capture driver puts
   the Bt829 in VBI line output mode and programs the video window over
   lines 0 to 19 with a 1600-byte pitch, the width of a raw VBI line, so
   it takes the video window to store VBI lines.

   A mirrored window holds the picture right to left (Video Capture:
   Hardware mirroring): pixel x of a window W bytes wide, W / 2 pixels,
   goes to pixel W / 2 - 1 - x of the buffer line. CAPx_H_WIDTH is a
   whole number of 4-byte groups, two pixels that share one chroma pair
   (Multimedia Registers: CAP0_H_WINDOW, bits 1:0 hardwired to zero), so
   the groups change places end for end and the two luma bytes of each
   group swap, while the chroma pair stays with its two pixels (modeled:
   the guides do not say how the shared chroma pair is placed). A line
   that ends inside the window fills the mirrored places of its whole
   groups, at the right end of the buffer line, and leaves the rest of
   the window unwritten; a part group at its end is not stored, since
   its pair is not complete (modeled). A window whose CAPx_H_START moves
   inside a pixel pair during the field stores nothing (modeled; see
   vcap_mirror_refuses). */
static void
vcap_store_rows(rage128_t *dev, const vcap_job_t *j, long first_line, int lines, int line_bytes,
                int stride, const uint8_t *data)
{
    int     yuy2 = !!(j->config & RAGE128_CAP_VIDEO_IN_VYUY422);
    uint8_t sgn  = (j->config & RAGE128_CAP_SIGNED_UV) ? 0x80 : 0x00;
    uint8_t line[VCAP_LINE_MAX];
    uint8_t mir[0x1000];         /* the widest window, CAPx_H_WIDTH 0xffc */
    int     luma = yuy2 ? 0 : 1; /* first luma byte of a group in memory */
    int     nb   = line_bytes;

    if (!data || lines <= 0 || nb <= 0)
        return;
    if (nb > VCAP_LINE_MAX)
        nb = VCAP_LINE_MAX;
    for (int r = 0; r < lines; r++) {
        long           ln  = first_line + r;
        const uint8_t *src = data + (size_t) r * (size_t) stride;
        uint32_t       w;

        if (ln < (long) j->v_start || ln > (long) j->v_end)
            continue;
        if (j->h_start >= (uint32_t) nb)
            continue;
        for (int i = 0; i + 3 < nb; i += 4) {
            uint8_t cb = src[i] ^ sgn, y0 = src[i + 1], cr = src[i + 2] ^ sgn, y1 = src[i + 3];

            if (yuy2) {
                line[i]     = y0;
                line[i + 1] = cb;
                line[i + 2] = y1;
                line[i + 3] = cr;
            } else {
                line[i]     = cb;
                line[i + 1] = y0;
                line[i + 2] = cr;
                line[i + 3] = y1;
            }
        }
        for (int i = nb & ~3; i < nb; i++)
            line[i] = src[i];
        w = j->h_width;
        if (w > (uint32_t) nb - j->h_start)
            w = (uint32_t) nb - j->h_start;
        if (j->mirror) {
            uint32_t full = j->h_width, ng = w / 4u;

            if (j->h_start & 3u)
                continue;
            for (uint32_t g = 0; g < ng; g++) {
                const uint8_t *s = line + j->h_start + 4u * g;
                uint8_t       *d = mir + full - 4u - 4u * g;

                d[luma]           = s[luma + 2]; /* the pair's two pixels swap */
                d[luma + 2]       = s[luma];
                d[luma ^ 1]       = s[luma ^ 1]; /* its chroma stays */
                d[(luma ^ 1) + 2] = s[(luma ^ 1) + 2];
            }
            if (ng)
                vcap_vram_store(dev, j->base + (uint32_t) (ln - j->v_start) * j->pitch
                                         + full - 4u * ng,
                                mir + full - 4u * ng, 4u * ng);
        } else if (w)
            vcap_vram_store(dev, j->base + (uint32_t) (ln - j->v_start) * j->pitch,
                            line + j->h_start, w);
    }
}

static void
vcap_store(rage128_t *dev, const vcap_job_t *j)
{
    const rage128_vcap_field_t *f = &j->field;

    if (j->v_end < j->v_start)
        return;
    vcap_store_rows(dev, j, f->vbi_first_line, f->vbi_lines, f->vbi_line_bytes, f->vbi_stride,
                    f->vbi_data);
    vcap_store_rows(dev, j, f->first_line, f->lines, f->line_bytes, f->stride, f->data);
}

/* End a unit's VBI capture: store the VBI window of the field now on
   its lane and raise VBI0 or VBI1. The window takes the lines
   CAPx_VBI_V_START to CAPx_VBI_V_END of the unit's line count, both
   included as for the video window (modeled), and
   CAPx_VBI_H_WIDTH bytes of each from byte CAPx_VBI_H_START (Video
   Capture: VBI data capture; Multimedia Registers: CAP0_VBI_V_WINDOW,
   CAP0_VBI_H_WINDOW), of any line the decoder sends there, raw: the
   packing fields name the video format. No VBI pitch is documented; the
   lines are packed, H_WIDTH bytes apart (modeled). A window that gets
   no line from the decoder still ends and sets its status, since the
   unit counts lines whatever the port carries (modeled). Clearing
   CAPx_EN or CAPx_VBI_EN before the end drops the VBI capture
   (modeled); after a CAPx_VBI_EN clear, CAP0_VBI_BUF_STATUS reads busy
   until that end. Called without the mutex held. */
static void
vcap_vbi_end(rage128_t *dev, int u)
{
    rage128_vcap_t *vc = dev->vcap;
    vcap_unit_t    *un = &vc->unit[u];
    vcap_job_t      j;
    int             have = 0;

    thread_wait_mutex(vc->mtx);
    if (un->vbi_busy) {
        const vcap_lane_t *ln  = &vc->lane[un->vbi_lane];
        uint32_t           cfg = un->reg[SLOT_CONFIG];

        if (!(un->reg[SLOT_TRIG] & RAGE128_CAP_EN) || !(cfg & VCAP_VBI_EN) || !ln->has_field)
            un->vbi_busy = 0;
        else {
            memset(&j, 0, sizeof(j));
            j.unit    = u;
            j.base    = un->reg[un->vbi_cur ? SLOT_VBI_EVEN : SLOT_VBI_ODD];
            j.v_start = un->reg[SLOT_VBI_V_WINDOW] & 0xfffu;
            j.v_end   = un->reg[SLOT_VBI_V_WINDOW] >> 16;
            j.h_start = un->reg[SLOT_VBI_H_WINDOW] & 0xfffu;
            j.h_width = un->reg[SLOT_VBI_H_WINDOW] >> 16;
            j.pitch   = j.h_width;
            j.config  = cfg & ~(RAGE128_CAP_VIDEO_IN_VYUY422 | RAGE128_CAP_SIGNED_UV);
            j.field   = ln->field;
            have      = 1;
        }
    }
    thread_release_mutex(vc->mtx);
    if (!have)
        return;
    vcap_store(dev, &j);

    thread_wait_mutex(vc->mtx);
    if (un->vbi_busy) {
        un->vbi_busy = 0;
        un->vbi_pre  = un->vbi_cur;
        vc->int_status |= 1u << (VCAP_INT_VBI0 + un->vbi_cur + 16 * u);
        vcap_int_refresh(dev, vc);
    }
    thread_release_mutex(vc->mtx);
    rage128_gen_int_update(dev);
}

static void
vcap_vbi_timer(void *priv)
{
    vcap_vbi_timer_t *t = (vcap_vbi_timer_t *) priv;

    vcap_vbi_end(t->dev, t->unit);
}

/* One field boundary on a lane: finish, then start. */
void
rage128_vcap_field_tick(rage128_t *dev, int lane)
{
    rage128_vcap_t      *vc = dev->vcap;
    vcap_lane_t         *ln = &vc->lane[lane];
    vcap_job_t           jobs[2];
    rage128_vcap_field_t f;
    int                  nj = 0, want = 0, have;
    int                  nsub = 0, sub_unit[2];
    uint32_t             sub_sel[2];

    if (!ln->source)
        return;

    /* A VBI window that reaches the end of the field ends with it; so
       does one whose timer has not run, as in a host that calls this
       without running timers. */
    for (int u = 0; u < 2; u++) {
        int pend;

        thread_wait_mutex(vc->mtx);
        pend = vc->unit[u].vbi_busy && vc->unit[u].vbi_lane == lane;
        thread_release_mutex(vc->mtx);
        if (pend) {
            timer_disable(&vc->vbi[u].timer);
            vcap_vbi_end(dev, u);
        }
    }

    /* The field that has just ended goes to memory. */
    thread_wait_mutex(vc->mtx);
    for (int u = 0; u < 2; u++) {
        vcap_unit_t *un = &vc->unit[u];

        if (un->busy && un->lane == lane && ln->has_field)
            vcap_job(vc, u, &ln->field, &jobs[nj++]);
    }
    thread_release_mutex(vc->mtx);
    for (int i = 0; i < nj; i++)
        vcap_store(dev, &jobs[i]);

    /* Then its buffer reads as done, and its interrupt status is set
       whether or not the interrupt is enabled; CAP_INT_CNTL only
       decides whether it interrupts (Multimedia Registers:
       CAP_INT_STATUS; Video Capture: Interrupt and data transfer). A
       field in progress that a register write stopped before this tick
       is not stored; one stopped by the CCE thread while the bytes are
       being stored keeps them but sets no status. */
    thread_wait_mutex(vc->mtx);
    for (int i = 0; i < nj; i++) {
        vcap_unit_t *un = &vc->unit[jobs[i].unit];

        if (!un->busy || un->target != jobs[i].target)
            continue;
        un->busy = 0;
        if (jobs[i].target == TARGET_ONESHOT) {
            un->trig = TRIG_COMPLETE;
            vc->int_status |= 1u << (VCAP_INT_ONESHOT + 16 * jobs[i].unit);
        } else {
            un->pre_buf = jobs[i].target;
            vc->int_status |= 1u << (jobs[i].target + 16 * jobs[i].unit);
            /* The unit flips the overlay per field, or per frame with
               the frame buffer type (Video Capture: Synchronization
               between video capture and video overlay; see
               rage128_ov0_capture_field). A frame is the pointer pair 0
               and 1 or 2 and 3 of the buffer table; it goes to the
               scaler when its second field ends, named by its first
               pointer and the first field's parity (modeled). The
               one-shot buffer is no part of the sequence and flips
               nothing (modeled). */
            if (((jobs[i].config >> RAGE128_CAP_BUF_TYPE_SHIFT) & 3u) == 2) {
                if (jobs[i].target & 1) {
                    sub_unit[nsub] = jobs[i].unit;
                    sub_sel[nsub++] = (uint32_t) (jobs[i].target - 1)
                        | (un->pre_field ? RAGE128_OV0_SOFT_BUF_ODD : 0);
                }
            } else {
                sub_unit[nsub] = jobs[i].unit;
                sub_sel[nsub++] = (uint32_t) jobs[i].target
                    | (jobs[i].field.odd ? RAGE128_OV0_SOFT_BUF_ODD : 0);
            }
        }
        un->pre_field = jobs[i].field.odd;
    }
    vcap_int_refresh(dev, vc);
    for (int u = 0; u < 2; u++)
        if ((vc->unit[u].reg[SLOT_TRIG] & RAGE128_CAP_EN) && vcap_unit_lane(dev, vc, u) == lane)
            want = 1;
    thread_release_mutex(vc->mtx);
    rage128_gen_int_update(dev);
    for (int i = 0; i < nsub; i++)
        rage128_ov0_capture_field(dev, sub_unit[i], sub_sel[i]);

    /* The decoder sends the next field. */
    memset(&f, 0, sizeof(f));
    have = ln->source(ln->priv, want, &f);
    if (f.period_us <= 0.0)
        f.period_us = 1001000.0 / 60.0; /* a source must set it; guard only */

    thread_wait_mutex(vc->mtx);
    ln->field     = f;
    ln->has_field = have;
    ln->field_tsc = tsc;
    if (have)
        for (int u = 0; u < 2; u++) {
            vcap_unit_t *un = &vc->unit[u];
            double       end;

            vcap_start(dev, vc, u, lane, &f);
            /* The VBI interrupt comes "at the end of VBI capture in
               each field" (Video Capture: VBI data capture), long
               before the field's buffer interrupt; the capture ends
               when the line after CAPx_VBI_V_END starts (modeled). */
            if (!un->vbi_busy || un->vbi_lane != lane)
                continue;
            end = (double) ((un->reg[SLOT_VBI_V_WINDOW] >> 16) + 1u);
            if (end < vcap_field_lines(f.period_us))
                timer_set_delay_u64(&vc->vbi[u].timer,
                                    (uint64_t) (end * f.period_us / vcap_field_lines(f.period_us)
                                                * (double) TIMER_USEC));
        }
    thread_release_mutex(vc->mtx);

    timer_set_delay_u64(&ln->timer, (uint64_t) (f.period_us * (double) TIMER_USEC));
}

static void
vcap_lane_timer(void *priv)
{
    vcap_lane_t *ln = (vcap_lane_t *) priv;

    rage128_vcap_field_tick(ln->dev, ln->idx);
}

void
rage128_vcap_attach(rage128_t *dev, int lane, int clk_pad, rage128_vcap_source_t source,
                    void *priv)
{
    vcap_lane_t *ln = &dev->vcap->lane[lane & 1];

    thread_wait_mutex(dev->vcap->mtx);
    ln->dev       = dev;
    ln->idx       = lane & 1;
    ln->source    = source;
    ln->priv      = priv;
    ln->clk_pad   = clk_pad;
    ln->has_field = 0;
    thread_release_mutex(dev->vcap->mtx);
    timer_add(&ln->timer, vcap_lane_timer, ln, 0);
    timer_set_delay_u64(&ln->timer, TIMER_USEC);
}

void
rage128_vcap_detach(rage128_t *dev, int lane)
{
    rage128_vcap_t *vc = dev->vcap;
    vcap_lane_t    *ln = &vc->lane[lane & 1];

    if (!ln->source)
        return;
    timer_disable(&ln->timer);
    thread_wait_mutex(vc->mtx);
    for (int u = 0; u < 2; u++) {
        if (vc->unit[u].busy && vc->unit[u].lane == (lane & 1))
            vc->unit[u].busy = 0;
        if (vc->unit[u].vbi_busy && vc->unit[u].vbi_lane == (lane & 1))
            vc->unit[u].vbi_busy = 0;
    }
    ln->source    = NULL;
    ln->priv      = NULL;
    ln->has_field = 0;
    thread_release_mutex(vc->mtx);
}

/* CAPx_DEBUG. The supplement names its read-only fields and nothing
   more: CAPx_H_STATUS in bits 11:0, CAPx_V_STATUS in 27:16 and
   CAPAx_V_SYNC in bit 28, all 0 at reset (Multimedia Registers:
   CAP0_DEBUG). ATI's DirectDraw video port code gives their meaning. It
   returns CAPx_H_STATUS as the port's current line, and it reports a
   video signal when two reads of it 1 ms apart differ (RE:
   ati2dvaa.dll @0x2cea8, @0x2c846; RE: ATIVPEAA.DLL @0xb00b3f1e,
   @0xb00b31db). To wait for a line it polls CAPx_H_STATUS and takes a
   change of CAPx_V_STATUS as the start of a new field (RE: ATIVPEAA.DLL
   @0xb00b3a23). So CAPx_H_STATUS counts the lines of the field, the
   horizontal syncs since its vertical sync, and CAPx_V_STATUS counts the
   vertical syncs.

   The model takes the line from the lane's field timer, at 262.5 or
   312.5 lines per field, the line count the capture window uses (see
   vcap_window_open). A field timer that runs late holds the count at the
   field's last line. Both counters run only while the unit is enabled
   and takes the lane's fields, the fields CAPx_VSYNC_CNT counts. Stopped,
   the line count reads its reset value 0 and the field count holds
   (modeled). CAPAx_V_SYNC reads 0: the decoder's stream carries vertical
   sync as a code, not a level, and what the bit shows then is not
   documented. Called with the mutex held. */
static uint32_t
vcap_debug(const rage128_t *dev, const rage128_vcap_t *vc, int u)
{
    const vcap_unit_t *un   = &vc->unit[u];
    int                lane = vcap_unit_lane(dev, vc, u);
    uint32_t           line = 0;

    if ((un->reg[SLOT_TRIG] & RAGE128_CAP_EN) && lane >= 0 && vc->lane[lane].has_field) {
        const vcap_lane_t *ln    = &vc->lane[lane];
        double             lines = vcap_field_lines(ln->field.period_us);
        double             us    = (double) (tsc - ln->field_tsc) * 4294967296.0
            / (double) TIMER_USEC;
        double             pos   = us * lines / ln->field.period_us;

        line = (pos >= lines) ? (uint32_t) lines : (uint32_t) pos;
    }
    return line | (un->v_status << 16);
}

/* The unit and slot of a capture register offset, or 0 when the offset
   is not one. */
static int
vcap_decode(uint32_t off, int *u, int *slot)
{
    uint32_t base;

    if (off >= RAGE128_CAP0_BUF0_OFFSET && off <= RAGE128_CAP0_XSHARPNESS)
        base = RAGE128_CAP0_BUF0_OFFSET, *u = 0;
    else if (off >= RAGE128_CAP0_BUF0_OFFSET + RAGE128_CAP_UNIT_STRIDE
             && off <= RAGE128_CAP1_XSHARPNESS)
        base = RAGE128_CAP0_BUF0_OFFSET + RAGE128_CAP_UNIT_STRIDE, *u = 1;
    else
        return 0;
    *slot = (int) ((off - base) >> 2);
    return *slot != SLOT_NONE;
}

/* Register reads. TRIG_CNTL reads CAPx_TRIGGER_R in [1:0] and
   CAPx_VSYNC_CNT in [15:8] with the stored bits. CONFIG reads
   START_BUF_R in bit 2: the buffer pair of the last field started, 0 for
   BUF0 and BUF0_EVEN, 1 for BUF1 and BUF1_EVEN (the guide gives the two
   values only; modeled). START_BUF_W, bit 3, is write-only; what it
   reads is not documented, and it reads back the value written
   (modeled). CAPx_BUF_STATUS reads the previous and current buffer
   pointers, the previous and current field and, in bit 30, whether a
   field is being captured (Multimedia Registers: CAP0_BUF_STATUS). The
   supplement gives no polarity for the field bits; they read 1 for an
   odd field, as CAPx_TEST_VID_FIELD does (modeled). The VBI bits read
   the buffer of the last VBI capture finished and the one started, 0 for
   the odd field's and 1 for the even field's (modeled), and busy while
   one is in progress. The ANC buffer bits read 0 and done. DEBUG reads
   the position counters (see vcap_debug). VID_BUFFER_CONTROL reads its
   buffers empty, because the engine stores a field without holding
   data in them (RRG: VID_BUFFER_CONTROL, p. 3-222 / PDF 240). */
int
rage128_vcap_reg_read(rage128_t *dev, uint32_t off, uint32_t *val)
{
    rage128_vcap_t *vc = dev->vcap;
    int             u, slot;

    if (off == RAGE128_VID_BUFFER_CONTROL || off == RAGE128_CAP_INT_CNTL
        || off == RAGE128_CAP_INT_STATUS) {
        thread_wait_mutex(vc->mtx);
        *val = off == RAGE128_VID_BUFFER_CONTROL ? vc->vid_buffer_control
            : off == RAGE128_CAP_INT_CNTL        ? vc->int_cntl
                                                 : vc->int_status;
        thread_release_mutex(vc->mtx);
        return 1;
    }
    if (!vcap_decode(off, &u, &slot))
        return 0;

    thread_wait_mutex(vc->mtx);
    {
        const vcap_unit_t *un = &vc->unit[u];

        switch (slot) {
            case SLOT_TRIG:
                *val = (uint32_t) un->trig | un->reg[SLOT_TRIG] | (un->vsync_cnt << 8);
                break;
            case SLOT_CONFIG:
                *val = (un->reg[SLOT_CONFIG] & ~RAGE128_CAP_START_BUF_R)
                    | (un->buf_set ? RAGE128_CAP_START_BUF_R : 0);
                break;
            case SLOT_DEBUG:
                *val = vcap_debug(dev, vc, u);
                break;
            case SLOT_BUF_STATUS:
                *val = (uint32_t) un->pre_buf | ((uint32_t) un->cur_buf << 2)
                    | ((uint32_t) un->pre_field << 4) | ((uint32_t) un->cur_field << 6)
                    | ((uint32_t) un->vbi_pre << 8) | ((uint32_t) un->vbi_cur << 9)
                    | ((uint32_t) un->vbi_busy << 10) | ((uint32_t) un->busy << 30);
                break;
            default:
                *val = un->reg[slot];
                break;
        }
    }
    thread_release_mutex(vc->mtx);
    return 1;
}

/* Register writes, merged by byte mask into the documented fields.

   TRIG_CNTL: clearing CAPx_EN stops the unit at once; a field in
   progress and its VBI capture are dropped, a waiting trigger is
   canceled and continuous capture looks for its start field again when
   the unit is next enabled (modeled). TRIGGER_W written as 1 requests a
   one-shot capture of the next field when no capture is pending or in
   progress ("1 = capture next field/frame"); written as 0 it has no
   effect (Multimedia Registers: CAP0_TRIG_CNTL); with the unit already
   enabled, a field whose capture window has not opened yet is that next
   field (see vcap_trigger_now); in one-shot input mode the next field of
   the START_FIELD parity (see vcap_start). The supplement's sample code
   programs CAPx_ONESHOT_BUF_OFFSET even for continuous capture,
   "otherwise enabling TRIG_CNTL will write to this buffer pointer as
   well" (Video Capture: Continuous video capture), and GATOS enables
   continuous capture with TRIGGER_W and CAPx_EN in one write (GATOS
   xf86-video-ati r128_video.c R128PutVideo): such a write also takes one
   field into the one-shot buffer. CAPx_VSYNC_CLR set clears
   CAPx_VSYNC_CNT.

   CAP_INT_STATUS: each _AK bit written as 1 clears its status bit
   (Multimedia Registers: CAP_INT_STATUS). INTA is re-evaluated after
   the mutex is released, the way every source the CCE thread can reach
   does it (vid_ati_rage128_i2c.c). */
int
rage128_vcap_reg_write(rage128_t *dev, uint32_t off, uint32_t val, uint32_t mask)
{
    rage128_vcap_t *vc = dev->vcap;
    int             u, slot;

    switch (off) {
        case RAGE128_VID_BUFFER_CONTROL:
            thread_wait_mutex(vc->mtx);
            vc->vid_buffer_control = ((vc->vid_buffer_control & ~mask) | (val & mask))
                & VID_BUFFER_WMASK;
            thread_release_mutex(vc->mtx);
            return 1;
        case RAGE128_CAP_INT_CNTL:
            thread_wait_mutex(vc->mtx);
            vc->int_cntl = ((vc->int_cntl & ~mask) | (val & mask)) & VCAP_INT_MASK;
            vcap_int_refresh(dev, vc);
            thread_release_mutex(vc->mtx);
            rage128_gen_int_update(dev);
            return 1;
        case RAGE128_CAP_INT_STATUS:
            thread_wait_mutex(vc->mtx);
            vc->int_status &= ~(val & mask & VCAP_INT_MASK);
            vcap_int_refresh(dev, vc);
            thread_release_mutex(vc->mtx);
            rage128_gen_int_update(dev);
            return 1;
        default:
            break;
    }
    if (!vcap_decode(off, &u, &slot))
        return 0;

    thread_wait_mutex(vc->mtx);
    {
        vcap_unit_t *un  = &vc->unit[u];
        uint32_t     old = un->reg[slot];

        un->reg[slot] = ((old & ~mask) | (val & mask)) & vcap_wmask[slot];
        if (slot == SLOT_TRIG) {
            if ((old & RAGE128_CAP_EN) && !(un->reg[slot] & RAGE128_CAP_EN)) {
                un->busy     = 0;
                un->vbi_busy = 0;
                un->trig     = TRIG_COMPLETE;
                un->started  = 0;
            } else if (!(old & RAGE128_CAP_EN) && (un->reg[slot] & RAGE128_CAP_EN))
                un->started = 0;
            if ((mask & val & RAGE128_CAP_TRIGGER) && un->trig == TRIG_COMPLETE) {
                un->trig = TRIG_PENDING;
                if ((old & RAGE128_CAP_EN) && (un->reg[slot] & RAGE128_CAP_EN))
                    vcap_trigger_now(dev, vc, u);
            }
            if (un->reg[slot] & RAGE128_CAP_VSYNC_CLR)
                un->vsync_cnt = 0;
        }
    }
    thread_release_mutex(vc->mtx);
    return 1;
}

/* Every register returns to its reset value: 0, except CAPx_CONFIG with
   FAKE_FIELD_EN, HDWNS_DEC and VDWNS_DEC set, CAPx_DWNSC_XRATIO at 1.0 in
   both directions (Multimedia Registers: CAP0_CONFIG,
   CAP0_DWNSC_XRATIO) and VID_BUFFER_CONTROL with both water marks 1
   (RRG: VID_BUFFER_CONTROL, p. 3-222 / PDF 240). Fields in progress
   and VBI captures are dropped. The decoders wired to the port belong
   to the board and stay attached. */
void
rage128_vcap_reset(rage128_t *dev)
{
    rage128_vcap_t *vc = dev->vcap;

    thread_wait_mutex(vc->mtx);
    vc->vid_buffer_control = RAGE128_VID_BUFFER_CONTROL_DEFAULT;
    vc->int_cntl           = 0;
    vc->int_status         = 0;
    for (int u = 0; u < 2; u++) {
        vcap_unit_t *un = &vc->unit[u];
        uint32_t     logged = un->logged;

        memset(un, 0, sizeof(*un));
        un->reg[SLOT_CONFIG] = RAGE128_CAP_CONFIG_DEFAULT;
        un->reg[SLOT_XRATIO] = RAGE128_CAP_XRATIO_DEFAULT;
        un->logged           = logged;
    }
    vcap_int_refresh(dev, vc);
    thread_release_mutex(vc->mtx);
    rage128_gen_int_update(dev);
}

void
rage128_vcap_init(rage128_t *dev)
{
    dev->vcap      = calloc(1, sizeof(rage128_vcap_t));
    dev->vcap->mtx = thread_create_mutex();
    for (int u = 0; u < 2; u++) {
        dev->vcap->vbi[u].dev  = dev;
        dev->vcap->vbi[u].unit = u;
        timer_add(&dev->vcap->vbi[u].timer, vcap_vbi_timer, &dev->vcap->vbi[u], 0);
    }
}

void
rage128_vcap_close(rage128_t *dev)
{
    if (!dev->vcap)
        return;
    rage128_vcap_detach(dev, RAGE128_VCAP_LANE_LOW);
    rage128_vcap_detach(dev, RAGE128_VCAP_LANE_HIGH);
    for (int u = 0; u < 2; u++)
        timer_disable(&dev->vcap->vbi[u].timer);
    thread_close_mutex(dev->vcap->mtx);
    free(dev->vcap);
    dev->vcap = NULL;
}
