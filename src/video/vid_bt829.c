/*
 * 86Box    A hypervisor and IBM PC system emulator that specializes in
 *          running old operating systems and software designed for IBM
 *          PC systems and compatibles from 1981 through fairly recent
 *          system designs based on the PCI bus.
 *
 *          This file is part of the 86Box distribution.
 *
 *          Brooktree Bt829A VideoStream II video decoder, from the
 *          Bt829A/827A data sheet (Rockwell L829A_B, Advance Information,
 *          11/97).
 *
 *          The chip is an I2C slave with 33 byte registers. A write cycle
 *          loads the address register from its first byte and writes each
 *          further byte to the register it points at, incrementing it; a
 *          read cycle returns registers from the address register on,
 *          incrementing it the same way (Bt829A datasheet, p. 59).
 *
 *          The analog front end is the host picture of the video input
 *          framework, already decoded to UYVY. A field period runs the
 *          parts of the chip a driver can observe: the status register
 *          (video present, H-lock, field, 525/625 detection), temporal
 *          decimation, cropping and scaling to the HDELAY, HACTIVE,
 *          HSCALE, VDELAY, VACTIVE and VSCALE window, brightness,
 *          contrast, saturation and hue, the output range and coring of
 *          OFORM, and the three-state control of the pixel port. The
 *          luma and chroma filters (notch, comb, peaking, decimation and
 *          the vertical filter taps), AGC, white crush, closed caption
 *          slicing and VBI frame output (OFORM VBI_FRAME) are not
 *          modeled: the decoded host picture has no analog signal for
 *          them to act on. VBI line output (VTC VBIEN) is modeled with
 *          lines at blanking level, since the host picture carries no
 *          VBI data.
 *
 *          The identity is the Bt829A's, PART_ID 1110b with revision 0
 *          as the IDCODE bit diagram gives it. The AIW boards fit a
 *          Bt829B; no Bt829B data sheet is at hand, so its revision code
 *          is not modeled.
 *
 * Authors: skiretic
 *
 *          Copyright 2026 skiretic.
 */
#include <math.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>

#include <86box/i2c.h>
#include <86box/vid_bt829.h>

#ifndef M_PI
#    define M_PI 3.14159265358979323846
#endif

/* STATUS bits (Bt829A datasheet, pp. 79-80). */
#define STATUS_PRES  0x80u
#define STATUS_HLOC  0x40u
#define STATUS_FIELD 0x20u
#define STATUS_NUML  0x10u
#define STATUS_CSEL  0x08u
#define STATUS_LOF   0x02u
#define STATUS_COF   0x01u

/* ADC bits (Bt829A datasheet, p. 108). */
#define ADC_CLK_SLEEP 0x08u
#define ADC_Y_SLEEP   0x04u
#define ADC_C_SLEEP   0x02u

/* OFORM bits (Bt829A datasheet, pp. 99-100). */
#define OFORM_RANGE 0x80u
#define OFORM_VBI_FRAME 0x10u
#define OFORM_CODE  0x08u
#define OFORM_LEN   0x04u

/* VTC VBIEN (Bt829A datasheet, p. 109). */
#define VTC_VBIEN 0x10u

/* The sample a VBI line carries at blanking level. The A/D clamps the
   luma input to ground in the sync tip, code 0, and the AGC sets the
   reference until the back porch digitizes to code 0x38 (Bt829A
   datasheet, p. 44). */
#define VBI_BLANK 0x38u

/* With no video present (STATUS PRES 0) the decoder puts out YCrCb data
   that makes a flat blue field (Bt829A datasheet, p. 37). The sheet
   gives no code values; the field is modeled as the ITU-R BT.601 blue
   primary, Y 41, Cb 240, Cr 110, at the same codes in every OFORM mode
   and untouched by the picture controls, since it is generated rather
   than decoded (modeled). */
#define NOSIG_Y  0x29u
#define NOSIG_CB 0xf0u
#define NOSIG_CR 0x6eu

/* CONTROL bits (Bt829A datasheet, p. 91). */
#define CONTROL_COMP    0x40u
#define CONTROL_CBSENSE 0x10u

/* The read-only registers and the writable part of CC_STATUS. */
#define IDCODE_BT829A    0xe0u
#define TEST_READ        0x01u
#define CC_STATUS_RW     0x70u

/* Table 13 lists VDELAY 16h for every full-height format, NTSC and PAL
   alike (Bt829A datasheet, pp. 77-78), and VDELAY counts half lines from
   VRESET to active video (p. 84). The model takes 16h as the delay that
   puts the first line of the host picture at the top of the window
   (modeled). That line is line 22 of a 525-line field and line 23 of a
   625-line field (modeled). */
#define VDELAY_FIRST_ACTIVE 0x16
#define FIRST_LINE_525      22
#define FIRST_LINE_625      23

/* Thirty-two consecutive fields with the other line count flip NUML
   (Bt829A datasheet, p. 79). */
#define NUML_FIELDS 32u

/* Reset values from the register pages (Bt829A datasheet, pp. 79-116).
   Table 13 (pp. 77-78) disagrees on two: it lists IDCODE 70h, where the
   IDCODE page gives E0h, PART_ID 1110b for the Bt829A (p. 105); and
   CC_STATUS 00h, where the CC_STATUS page shows CCVALID_EN set (p. 111).
   The model follows the register pages. CC_DATA has no reset
   value (its bits depend on the incoming caption data); with no caption
   data it reads 00h as Table 13 lists. */
static const uint8_t bt829_defaults[BT829_NREGS] = {
    [BT829_STATUS]     = 0x00,
    [BT829_IFORM]      = 0x58,
    [BT829_TDEC]       = 0x00,
    [BT829_CROP]       = 0x12,
    [BT829_VDELAY_LO]  = 0x16,
    [BT829_VACTIVE_LO] = 0xe0,
    [BT829_HDELAY_LO]  = 0x78,
    [BT829_HACTIVE_LO] = 0x80,
    [BT829_HSCALE_HI]  = 0x02,
    [BT829_HSCALE_LO]  = 0xac,
    [BT829_BRIGHT]     = 0x00,
    [BT829_CONTROL]    = 0x20,
    [BT829_CONTRAST]   = 0xd8,
    [BT829_SAT_U_LO]   = 0xfe,
    [BT829_SAT_V_LO]   = 0xb4,
    [BT829_HUE]        = 0x00,
    [BT829_SCLOOP]     = 0x00,
    [BT829_WC_UP]      = 0xcf,
    [BT829_OFORM]      = 0x06,
    [BT829_VSCALE_HI]  = 0x60,
    [BT829_VSCALE_LO]  = 0x00,
    [BT829_TEST]       = TEST_READ,
    [BT829_VPOLE]      = 0x00,
    [BT829_IDCODE]     = IDCODE_BT829A,
    [BT829_ADELAY]     = 0x68,
    [BT829_BDELAY]     = 0x5d,
    [BT829_ADC]        = 0x82,
    [BT829_VTC]        = 0x00,
    [BT829_CC_STATUS]  = 0x40,
    [BT829_CC_DATA]    = 0x00,
    [BT829_WC_DN]      = 0x7f,
    [BT829_P_IO]       = 0x00,
};

/* Subaddresses that hold a register: 00h-1Fh and P_IO at 3Fh. */
static bool
bt829_mapped(uint8_t sub)
{
    return sub <= BT829_SRESET || sub == BT829_P_IO;
}

void
bt829_reset(bt829_t *bt)
{
    memcpy(bt->regs, bt829_defaults, sizeof(bt->regs));
    /* STATUS resets to no video and FIELD 0, the odd field (Bt829A
       datasheet, p. 79). */
    bt->signal         = false;
    bt->odd            = true;
    bt->numl           = false;
    bt->numl_count     = 0;
    bt->dec_started    = false;
    bt->dec_drop_frame = false;
    bt->dec_acc        = 0;
}

void
bt829_init(bt829_t *bt)
{
    memset(bt, 0, sizeof(*bt));
    bt829_reset(bt);
}

void
bt829_set_output(bt829_t *bt, const bt829_output_t *out, void *priv)
{
    bt->out      = out;
    bt->out_priv = priv;
}

unsigned
bt829_mux(const bt829_t *bt)
{
    /* MUXSEL 00 selects MUX3, 01 MUX2, 10 MUX0, 11 MUX1 (Bt829A
       datasheet, p. 81). */
    static const uint8_t pin[4] = { 3, 2, 0, 1 };

    return pin[(bt->regs[BT829_IFORM] >> 5) & 3u];
}

uint8_t
bt829_pio_out(const bt829_t *bt)
{
    return (bt->regs[BT829_OFORM] & OFORM_LEN) ? 0u : (bt->regs[BT829_P_IO] & 0x0fu);
}

/* 625-line timing for the programmed FORMAT, or the detected line count
   when FORMAT is 000, auto detect (Bt829A datasheet, p. 81). */
static bool
bt829_format_50hz(const bt829_t *bt)
{
    switch (bt->regs[BT829_IFORM] & 7u) {
        case 0:
            return bt->numl;
        case 3: /* PAL B, D, G, H, I */
        case 5: /* PAL N */
        case 6: /* SECAM */
        case 7: /* PAL N combination */
            return true;
        default: /* NTSC M, NTSC without pedestal, PAL M */
            return false;
    }
}

static uint8_t
bt829_status(const bt829_t *bt)
{
    const uint8_t adc   = bt->regs[BT829_ADC];
    uint8_t       ret   = 0;
    const uint8_t xtsel = (bt->regs[BT829_IFORM] >> 3) & 3u;

    /* The decoded source has a perfectly stable line timing, so H-lock
       holds whenever video is present. */
    if (bt->signal)
        ret |= STATUS_PRES | STATUS_HLOC;
    if (!bt->odd)
        ret |= STATUS_FIELD;
    if (bt->numl)
        ret |= STATUS_NUML;
    /* CSEL follows NUML under auto crystal select, else XTSEL's choice
       (Bt829A datasheet, pp. 80-81). XTSEL 00 is reserved and modeled as
       XT0. */
    if ((xtsel == 3u) ? bt->numl : (xtsel == 2u))
        ret |= STATUS_CSEL;
    /* An ADC in sleep mode reports overflow (Bt829A datasheet, p. 80).
       ADC resets with the chroma ADC asleep (p. 108), so STATUS reads 01h
       after reset: the specific sleep rule overrides the "initialized to
       0x00" of p. 79. A digital source never overflows an ADC, so nothing
       else sets LOF or COF, and CCVALID stays 0 with no caption data. */
    if (adc & ADC_Y_SLEEP)
        ret |= STATUS_LOF;
    if (adc & ADC_C_SLEEP)
        ret |= STATUS_COF;
    return ret;
}

static uint8_t
bt829_reg_read(const bt829_t *bt, uint8_t sub)
{
    switch (sub) {
        case BT829_STATUS:
            return bt829_status(bt);
        case BT829_SRESET:
            /* The read value is undefined (Bt829A datasheet, p. 115);
               modeled as the released bus. */
            return 0xffu;
        case BT829_P_IO:
            /* IN[3:0] reads VD[7:4]; OUT[3:0] reads back only in 8-bit
               mode, where the register is accessible (Bt829A datasheet,
               p. 116). */
            return (uint8_t) (((bt->vd_in & 0x0fu) << 4) | bt829_pio_out(bt));
        default:
            /* Unassigned subaddresses are not documented; modeled as the
               released bus. */
            return bt829_mapped(sub) ? bt->regs[sub] : 0xffu;
    }
}

static void
bt829_reg_write(bt829_t *bt, uint8_t sub, uint8_t val)
{
    switch (sub) {
        case BT829_STATUS:
            /* Writing clears the held COF, LOF and CCVALID bits; the
               others are live status (Bt829A datasheet, pp. 79-80). The
               model holds none of them, see bt829_status. */
            break;
        case BT829_TEST:
            /* Only a write of 01h is permitted and the register always
               reads 01h (Bt829A datasheet, p. 103). */
            break;
        case BT829_IDCODE:
        case BT829_CC_DATA:
            /* Read only (Bt829A datasheet, pp. 105 and 113). */
            break;
        case BT829_CC_STATUS:
            /* PARITY_ERR, OR, DA, CC_EDS and LO_HI are read-only status
               (Bt829A datasheet, pp. 111-112). */
            bt->regs[sub] = (uint8_t) ((bt->regs[sub] & ~CC_STATUS_RW) | (val & CC_STATUS_RW));
            break;
        case BT829_TDEC:
            /* A write of 00h resets the decimation counter, so the next
               value starts a fresh sequence (Bt829A datasheet, p. 30). */
            bt->regs[sub] = val;
            if (!val) {
                bt->dec_started    = false;
                bt->dec_drop_frame = false;
                bt->dec_acc        = 0;
            }
            break;
        case BT829_SRESET:
            /* Any value resets the device (Bt829A datasheet, p. 115). */
            bt829_reset(bt);
            break;
        case BT829_P_IO:
            /* IN[3:0] are inputs; OUT[3:0] are writable only in the 8-bit
               mode (Bt829A datasheet, p. 116). */
            if (!(bt->regs[BT829_OFORM] & OFORM_LEN))
                bt->regs[sub] = val & 0x0fu;
            break;
        default:
            if (sub <= BT829_SRESET)
                bt->regs[sub] = val;
            /* Leaving 8-bit mode zeroes OUT[3:0] (Bt829A datasheet,
               p. 116). */
            if (sub == BT829_OFORM && (val & OFORM_LEN))
                bt->regs[BT829_P_IO] = 0;
            break;
    }
}

void
bt829_start(bt829_t *bt, bool read)
{
    /* A write cycle starts with the address register byte. A read cycle
       starts from wherever the address register points (Bt829A
       datasheet, p. 59). */
    bt->sub_pending = !read;
}

void
bt829_stop(bt829_t *bt)
{
    bt->sub_pending = false;
}

bool
bt829_write(bt829_t *bt, uint8_t byte)
{
    if (bt->sub_pending) {
        bt->sub         = byte;
        bt->sub_pending = false;
        return true;
    }
    bt829_reg_write(bt, bt->sub, byte);
    /* The address register is 8 bits wide in the model; the data sheet
       does not say where the increment wraps. */
    bt->sub++;
    return true;
}

uint8_t
bt829_read(bt829_t *bt)
{
    const uint8_t ret = bt829_reg_read(bt, bt->sub);

    bt->sub++;
    return ret;
}

static uint8_t
bt829_i2c_start(void *bus, uint8_t addr, uint8_t read, void *priv)
{
    (void) bus;
    (void) addr;
    bt829_start((bt829_t *) priv, read != 0);
    return 1;
}

static uint8_t
bt829_i2c_read(void *bus, uint8_t addr, void *priv)
{
    (void) bus;
    (void) addr;
    return bt829_read((bt829_t *) priv);
}

static uint8_t
bt829_i2c_write(void *bus, uint8_t addr, uint8_t data, void *priv)
{
    (void) bus;
    (void) addr;
    return bt829_write((bt829_t *) priv, data) ? 1 : 0;
}

static void
bt829_i2c_stop(void *bus, uint8_t addr, void *priv)
{
    (void) bus;
    (void) addr;
    bt829_stop((bt829_t *) priv);
}

void
bt829_i2c_attach(void *i2c_bus, uint8_t addr7, bt829_t *bt)
{
    if (!i2c_bus || !bt)
        return;
    i2c_sethandler(i2c_bus, addr7, 1, bt829_i2c_start, bt829_i2c_read,
                   bt829_i2c_write, bt829_i2c_stop, bt);
}

void
bt829_i2c_detach(void *i2c_bus, uint8_t addr7, bt829_t *bt)
{
    if (!i2c_bus || !bt)
        return;
    i2c_removehandler(i2c_bus, addr7, 1, bt829_i2c_start, bt829_i2c_read,
                      bt829_i2c_write, bt829_i2c_stop, bt);
}

/* The cropping and scaling window (Bt829A datasheet, pp. 23-29). */
typedef struct bt829_window_t {
    unsigned hactive; /* output pixels, counted in scaled pixels */
    unsigned hdelay;  /* scaled pixels from HRESET to the first active pixel */
    unsigned hscale;
    unsigned vactive; /* frame lines fed to the vertical scaler */
    unsigned vdelay;  /* half lines from VRESET to the first active line */
    unsigned vstep;   /* 512 + the VSCALE step: input lines per output line, x512 */
} bt829_window_t;

static void
bt829_window(const bt829_t *bt, bt829_window_t *w)
{
    const uint8_t crop = bt->regs[BT829_CROP];
    unsigned      vscale;

    /* Each 10-bit value takes its two MSBs from CROP (Bt829A datasheet,
       p. 83). */
    w->hactive = bt->regs[BT829_HACTIVE_LO] | ((crop & 0x03u) << 8);
    w->hdelay  = bt->regs[BT829_HDELAY_LO] | ((crop & 0x0cu) << 6);
    w->vactive = bt->regs[BT829_VACTIVE_LO] | ((crop & 0x30u) << 4);
    w->vdelay  = bt->regs[BT829_VDELAY_LO] | ((crop & 0xc0u) << 2);
    w->hscale  = ((unsigned) bt->regs[BT829_HSCALE_HI] << 8) | bt->regs[BT829_HSCALE_LO];
    /* VSCALE is the 13-bit two's complement of (ratio - 1) * 512, so
       (2000h - VSCALE) & 1FFFh recovers (ratio - 1) * 512 (Bt829A
       datasheet, p. 24). */
    vscale     = ((bt->regs[BT829_VSCALE_HI] & 0x1fu) << 8) | bt->regs[BT829_VSCALE_LO];
    w->vstep   = 512u + ((0x2000u - vscale) & 0x1fffu);
}

/* Field lines the window starts below the first line of the host picture.
   VDELAY counts half lines, so the window moves one field line per two
   counts (Bt829A datasheet, p. 56, Figure 36). */
static int
bt829_voff(const bt829_window_t *w)
{
    const int d = (int) w->vdelay - VDELAY_FIRST_ACTIVE;

    return (d >= 0) ? d / 2 : -((1 - d) / 2);
}

void
bt829_geometry(const bt829_t *bt, bool is_50hz, bt829_field_info_t *info)
{
    bt829_window_t w;

    bt829_window(bt, &w);
    memset(info, 0, sizeof(*info));
    info->is_50hz    = is_50hz;
    /* 50 fields/s for 625 lines, 60/1.001 for 525 lines. */
    info->period_us  = is_50hz ? 20000.0 : (1001000.0 / 60.0);
    info->first_line = (is_50hz ? FIRST_LINE_625 : FIRST_LINE_525) + bt829_voff(&w);
    info->len16   = (bt->regs[BT829_OFORM] & OFORM_LEN) != 0;
    info->code    = (bt->regs[BT829_OFORM] & OFORM_CODE) != 0;
    info->pixels  = w.hactive;
    info->bytes   = w.hactive * 2u;
    /* VACTIVE counts the lines of a frame before scaling; each field
       carries half of them, and the scaler outputs one line per VSCALE
       step (Bt829A datasheet, p. 29). A step that does not divide the
       field evenly still outputs the line the last partial step starts
       (modeled). */
    info->lines = ((w.vactive / 2u) * 512u + w.vstep - 1u) / w.vstep;

    /* VBI line output sends the lines from the trailing edge of VRESET
       to the leading edge of VACTIVE as unfiltered 8*Fsc samples, 1690
       a line at 525 lines and 2140 at 625; VDELAY sets where that region
       ends (Bt829A datasheet, pp. 34-35). VDELAY counts half lines from
       VRESET, so VRESET ends VDELAY_FIRST_ACTIVE / 2 lines above the
       first active line of the reset window, and the VBI lines are the
       ones from there down to the first active line (modeled numbering,
       as for first_line). Both fields get the same count (modeled): in
       a 525-line frame the even field's VRESET falls mid-line, so its VBI
       region starts on the following line and holds one line fewer
       (p. 35; Figure 16, p. 32), which is not modeled, as the half line
       is not for first_line either. VBI frame output takes precedence
       over line output (p. 99). */
    info->vbi_frame = (bt->regs[BT829_OFORM] & OFORM_VBI_FRAME) != 0;
    info->vbi_first_line = (is_50hz ? FIRST_LINE_625 : FIRST_LINE_525) - VDELAY_FIRST_ACTIVE / 2;
    if (!info->vbi_frame && (bt->regs[BT829_VTC] & VTC_VBIEN)
        && info->first_line > info->vbi_first_line) {
        info->vbi_lines = (unsigned) (info->first_line - info->vbi_first_line);
        info->vbi_bytes = is_50hz ? BT829_VBI_BYTES_625 : BT829_VBI_BYTES_525;
    }
}

/* Temporal decimation (Bt829A datasheet, pp. 29-30 and 82): DEC_RAT of
   every 60 (525-line) or 50 (625-line) fields or frames are dropped,
   spread evenly.
   Frames: the sequence starts on an odd field, the first of a frame, and
   follows the TDEC 02h example of p. 30: frames 1-29 are output and the
   30th is dropped.
   Fields: the sequence starts on the field FLDALIGN names, and that field
   is the first dropped, as the FLDALIGN text on pp. 30 and 82 gives it.
   The TDEC 9Eh example on p. 30 says the opposite (odd fields output with
   FLDALIGN 0); the phase follows the register text (modeled).
   Returns true when the field is dropped. */
static bool
bt829_decimate(bt829_t *bt, bool odd, bool is_50hz)
{
    const uint8_t  tdec   = bt->regs[BT829_TDEC];
    const bool     fields = (tdec & 0x80u) != 0;
    const unsigned rate   = tdec & 0x3fu;
    const unsigned total  = is_50hz ? 50u : 60u;
    const bool     align  = fields ? ((tdec & 0x40u) ? !odd : odd) : odd;

    if (!rate)
        return false;
    if (!bt->dec_started) {
        if (!align)
            return false;
        bt->dec_started = true;
        bt->dec_acc     = (uint8_t) ((fields && rate < total) ? total - rate : 0u);
    }
    /* Frame decimation decides on the odd field and drops its even field
       with it. */
    if (!fields && !odd)
        return bt->dec_drop_frame;

    unsigned acc = bt->dec_acc + rate;
    bool     drop = false;

    if (acc >= total) {
        acc -= total;
        drop = true;
    }
    if (acc > 0xffu)
        acc = 0xffu;
    bt->dec_acc = (uint8_t) acc;
    if (!fields)
        bt->dec_drop_frame = drop;
    return drop;
}

/* The pixel adjustments, with constants for one field. */
typedef struct bt829_pix_t {
    int  contrast; /* 216 is 100% (Bt829A datasheet, p. 92) */
    int  bright;   /* two's complement LSBs (p. 90) */
    int  sat_u;    /* 254 is 100% (p. 93) */
    int  sat_v;    /* 180 is 100% (p. 94) */
    int  hue_cos;  /* 1.14 fixed point */
    int  hue_sin;
    int  core;     /* coring limit above black */
    int  y_lo;
    int  y_hi;
    bool full;
    bool no_chroma;
} bt829_pix_t;

static int
bt829_clamp(int v, int lo, int hi)
{
    return (v < lo) ? lo : ((v > hi) ? hi : v);
}

static void
bt829_pix_setup(const bt829_t *bt, bt829_pix_t *p)
{
    const uint8_t control = bt->regs[BT829_CONTROL];
    const uint8_t oform   = bt->regs[BT829_OFORM];
    /* HUE adds 0.7 degrees per LSB to the demodulating subcarrier phase,
       which turns the resulting hue the other way (Bt829A datasheet,
       p. 95). */
    const double  hue     = -(double) (int8_t) bt->regs[BT829_HUE] * (90.0 / 128.0) * (M_PI / 180.0);
    static const int core[4] = { 0, 8, 16, 32 };

    /* CON_MSB, SAT_U_MSB and SAT_V_MSB live in CONTROL (Bt829A
       datasheet, p. 91). */
    p->contrast = bt->regs[BT829_CONTRAST] | ((control & 0x04) << 6);
    p->sat_u    = bt->regs[BT829_SAT_U_LO] | ((control & 0x02) << 7);
    p->sat_v    = bt->regs[BT829_SAT_V_LO] | ((control & 0x01) << 8);
    p->bright   = (int8_t) bt->regs[BT829_BRIGHT];
    p->hue_cos  = (int) lrint(cos(hue) * 16384.0);
    p->hue_sin  = (int) lrint(sin(hue) * 16384.0);
    p->core     = core[(oform >> 5) & 3u];
    p->full     = (oform & OFORM_RANGE) != 0;
    /* Normal range is luma 16-253, full range 0-255 (Bt829A datasheet,
       p. 99). With control codes on the port, luma 0-15 are the codes, so
       luma stays at 16 and above (p. 54). */
    p->y_lo = (p->full && !(oform & OFORM_CODE)) ? 0 : 16;
    p->y_hi = (p->full && !(oform & OFORM_CODE)) ? 255 : 253;
    /* Y/C input with the chroma ADC asleep has no chroma (Bt829A
       datasheet, pp. 91 and 108). */
    p->no_chroma = (control & CONTROL_COMP) && (bt->regs[BT829_ADC] & ADC_C_SLEEP);
}

static uint8_t
bt829_out_y(const bt829_pix_t *p, int y)
{
    int l = ((y - 16) * p->contrast) / 216 + p->bright;

    /* Coring truncates luma below the limit to black (Bt829A datasheet,
       p. 99). */
    if (p->core && l < p->core)
        l = 0;
    if (p->full)
        l = (l * 255) / 219;
    else
        l += 16;
    return (uint8_t) bt829_clamp(l, p->y_lo, p->y_hi);
}

static void
bt829_out_c(const bt829_pix_t *p, int u, int v, uint8_t *cb, uint8_t *cr)
{
    int a;
    int b;

    if (p->no_chroma) {
        *cb = *cr = 128;
        return;
    }
    a = ((u - 128) * p->sat_u) / 254;
    b = ((v - 128) * p->sat_v) / 180;
    /* Chroma is saturated to 2-253 in every mode (Bt829A datasheet,
       p. 57, Table 9). */
    *cb = (uint8_t) bt829_clamp(((a * p->hue_cos - b * p->hue_sin) >> 14) + 128, 2, 253);
    *cr = (uint8_t) bt829_clamp(((a * p->hue_sin + b * p->hue_cos) >> 14) + 128, 2, 253);
}

/* Source column of each output pixel: the scaled pixel's position in
   CLKx1 samples after HRESET, mapped onto the host picture, which covers
   the unscaled active line. -1 is outside the picture. */
static void
bt829_xmap(const bt829_window_t *w, bool fsc_ntsc, unsigned src_width, int *xmap)
{
    /* Unscaled HDELAY and HACTIVE in CLKx1 samples (Bt829A datasheet,
       p. 28). The sample clock is 4 x Fsc, so the 3.58 MHz subcarrier
       standards (NTSC, PAL M, PAL N combination) use the NTSC counts
       (p. 24, Table 6 notes). */
    const int64_t hd_nom = fsc_ntsc ? 135 : 186;
    const int64_t ha_nom = fsc_ntsc ? 754 : 922;

    for (unsigned k = 0; k < w->hactive; k++) {
        /* HSCALE = (unscaled / scaled - 1) * 4096 (p. 23). */
        const int64_t clk = ((int64_t) (w->hdelay + k) * (4096 + w->hscale)) / 4096;
        const int64_t x   = ((clk - hd_nom) * (int64_t) src_width) / ha_nom;

        xmap[k] = (clk < hd_nom || x >= (int64_t) src_width) ? -1 : (int) x;
    }
}

static bool
bt829_fsc_ntsc(video_input_standard_t standard)
{
    switch (standard) {
        case VIDEO_INPUT_NTSC_M:
        case VIDEO_INPUT_NTSC_M_JP:
        case VIDEO_INPUT_NTSC_KR:
        case VIDEO_INPUT_PAL_M:
        case VIDEO_INPUT_PAL_NC:
            return true;
        default:
            return false;
    }
}

static void
bt829_emit_field(bt829_t *bt, const video_input_frame_t *frame, const bt829_field_info_t *info)
{
    const bt829_output_t *out     = bt->out;
    const bool            cbsense = (bt->regs[BT829_CONTROL] & CONTROL_CBSENSE) != 0;
    const bool            odd     = info->odd;
    const bool            fsc     = frame ? bt829_fsc_ntsc(frame->standard) : !info->is_50hz;
    const unsigned        src_w   = frame ? (frame->width & ~1u) : 0u;
    const unsigned        src_h   = frame ? frame->height / 2u : 0u;
    bt829_window_t        w;
    bt829_pix_t           p;
    int                   xmap[BT829_MAX_PIXELS + 1];
    int                   voff;

    bt829_window(bt, &w);
    bt829_pix_setup(bt, &p);
    bt829_xmap(&w, fsc, src_w, xmap);
    voff = bt829_voff(&w);

    if (out->field_begin)
        out->field_begin(bt->out_priv, info);
    /* Each VBI line samples the input from about the color burst to past
       the leading edge of the next horizontal sync (Bt829A datasheet,
       p. 35). The host picture carries no VBI data, so the whole line is
       at blanking level; the burst and the sync edge at the ends of a
       real line are not modeled. VBIFMT swaps the samples of each pair
       (p. 37), which leaves such a line as it is. */
    if (info->vbi_lines && out->vbi_line) {
        memset(bt->vbi_buf, VBI_BLANK, info->vbi_bytes);
        for (unsigned j = 0; j < info->vbi_lines; j++)
            out->vbi_line(bt->out_priv, j, bt->vbi_buf, info->vbi_bytes);
    }
    for (unsigned j = 0; j < info->lines; j++) {
        const int      sl  = voff + (int) ((j * w.vstep) / 512u);
        const uint8_t *src = NULL;
        uint8_t       *dst = bt->line_buf;

        if (frame && sl >= 0 && (unsigned) sl < src_h)
            src = frame->data + ((size_t) sl * 2u + (odd ? 1u : 0u)) * frame->stride;
        for (unsigned k = 0; k < info->pixels; k += 2) {
            int     y0 = 16;
            int     y1 = 16;
            int     u  = 128;
            int     v  = 128;
            uint8_t cb = NOSIG_CB;
            uint8_t cr = NOSIG_CR;
            uint8_t oy0 = NOSIG_Y;
            uint8_t oy1 = NOSIG_Y;

            /* Host pixels are UYVY; each output pair takes the chroma of
               its first pixel's source pair. */
            if (src && xmap[k] >= 0) {
                const unsigned x = (unsigned) xmap[k];

                y0 = src[x * 2u + 1u];
                u  = src[(x & ~1u) * 2u];
                v  = src[(x & ~1u) * 2u + 2u];
            }
            if (src && k + 1u < info->pixels && xmap[k + 1u] >= 0)
                y1 = src[(unsigned) xmap[k + 1u] * 2u + 1u];
            /* Without a source the pair keeps the blue field's codes.
               Within a source, window pixels outside the picture are at
               blanking level and pass through the picture controls. */
            if (frame) {
                bt829_out_c(&p, u, v, &cb, &cr);
                oy0 = bt829_out_y(&p, y0);
                oy1 = bt829_out_y(&p, y1);
            }
            /* CBSENSE swaps which chroma sample comes first on the line
               (Bt829A datasheet, p. 91). */
            dst[k * 2u]      = cbsense ? cr : cb;
            dst[k * 2u + 1u] = oy0;
            if (k + 1u < info->pixels) {
                dst[k * 2u + 2u] = cbsense ? cb : cr;
                dst[k * 2u + 3u] = oy1;
            }
        }
        if (out->line)
            out->line(bt->out_priv, j, bt->line_buf, info->bytes);
    }
    if (out->field_end)
        out->field_end(bt->out_priv, info);
}

/* VPOLE OUT_EN three-states the port; pin 85 sets its sense (Bt829A
   datasheet, p. 104). Every OES choice includes the data pins (p. 100).
   The asynchronous OE pin (p. 8) is taken as tied asserted (modeled). */
static bool
bt829_port_enabled(const bt829_t *bt)
{
    const bool out_en = (bt->regs[BT829_VPOLE] & 0x80u) != 0;

    return bt->oe_pin_high ? out_en : !out_en;
}

bool
bt829_field(bt829_t *bt, const video_input_frame_t *frame, bool odd, bt829_field_info_t *info_out)
{
    const uint8_t      adc = bt->regs[BT829_ADC];
    bool               is_50hz;
    bt829_field_info_t info;

    /* With the system clock powered down nothing is decoded (Bt829A
       datasheet, p. 108). */
    if (adc & ADC_CLK_SLEEP) {
        bt->signal = false;
        if (info_out) {
            bt829_geometry(bt, bt829_format_50hz(bt), info_out);
            info_out->odd = odd;
        }
        return false;
    }
    if (frame && (!frame->has_signal || !frame->data || frame->width < 2u || frame->height < 2u))
        frame = NULL;
    /* Sync is found on the luma ADC; asleep, it finds none. */
    if (adc & ADC_Y_SLEEP)
        frame = NULL;

    bt->signal = frame != NULL;
    bt->odd    = odd;
    if (frame) {
        const bool src_50hz = video_input_standard_is_50hz(frame->standard);

        if (src_50hz != bt->numl) {
            if (++bt->numl_count >= NUML_FIELDS) {
                bt->numl       = src_50hz;
                bt->numl_count = 0;
            }
        } else
            bt->numl_count = 0;
        is_50hz = src_50hz;
    } else
        is_50hz = bt829_format_50hz(bt);

    bt829_geometry(bt, is_50hz, &info);
    info.odd       = odd;
    info.signal    = bt->signal;
    info.decimated = bt829_decimate(bt, odd, is_50hz);
    /* VBI output needs a video signal on the input (Bt829A datasheet,
       p. 37). VBI frame output would put the composite samples of the
       whole picture on the port, which the decoded host picture does
       not have, so the port sends no field in that mode (not modeled). */
    if (!bt->signal)
        info.vbi_lines = 0;
    info.output    = !info.decimated && !info.vbi_frame && bt->out && bt829_port_enabled(bt);
    /* With no source the decoder free-runs and fills the window with
       the flat blue field (Bt829A datasheet, p. 37). */
    if (info.output)
        bt829_emit_field(bt, frame, &info);
    if (info_out)
        *info_out = info;
    return info.output;
}
