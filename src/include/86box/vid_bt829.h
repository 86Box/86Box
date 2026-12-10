/*
 * 86Box    A hypervisor and IBM PC system emulator that specializes in
 *          running old operating systems and software designed for IBM
 *          PC systems and compatibles from 1981 through fairly recent
 *          system designs based on the PCI bus.
 *
 *          This file is part of the 86Box distribution.
 *
 *          Brooktree Bt829A VideoStream II video decoder: I2C register
 *          model and the decoded field it puts on its YCrCb pixel port.
 *
 *          A board owns one bt829_t, attaches it to its I2C bus with
 *          bt829_i2c_attach(), and tells it which input pin the
 *          multiplexer selects has a picture: once per field it calls
 *          bt829_field() with the host frame on that input (or NULL for
 *          none). The decoder updates its status register and, unless the
 *          field is dropped by temporal decimation or the pixel port is
 *          three-stated, hands the cropped and scaled field to the
 *          consumer registered with bt829_set_output(): field_begin(),
 *          one line() call per output line, field_end(). Each line is
 *          HACTIVE pixels of YCrCb 4:2:2 in the pixel port's order,
 *          Cb0 Y0 Cr0 Y1 (Bt829A datasheet, p. 52). In 8-bit mode that is
 *          the byte sequence on VD[15:8]; in 16-bit mode each little-endian
 *          16-bit word is one VD[15:0] sample (Y high, chroma low). The
 *          coded control events of SPI mode 2 (Bt829A datasheet, p. 54)
 *          are not serialized into the bytes: field_begin and field_end
 *          stand for VRESET, and each line() call is one active line
 *          between the "next pixel is first active" and "last active
 *          pixel" codes. With VBI line output on (VTC VBIEN), the lines
 *          from VRESET to the first active line come first, one
 *          vbi_line() call each, as raw 8*Fsc samples (Bt829A datasheet,
 *          pp. 34-37).
 *
 * Authors: skiretic
 *
 *          Copyright 2026 skiretic.
 */
#ifndef EMU_VID_BT829_H
#define EMU_VID_BT829_H

#include <stdbool.h>
#include <stdint.h>

#include <86box/vid_video_input.h>

/* 7-bit slave addresses (Bt829A datasheet, p. 59, Table 10): I2CCS low
   answers 88h/89h, I2CCS high answers 8Ah/8Bh. */
#define BT829_I2C_ADDR_CS_LOW  0x44u
#define BT829_I2C_ADDR_CS_HIGH 0x45u

/* Register subaddresses (Bt829A datasheet, pp. 77-78, Table 13). */
#define BT829_STATUS     0x00u
#define BT829_IFORM      0x01u
#define BT829_TDEC       0x02u
#define BT829_CROP       0x03u
#define BT829_VDELAY_LO  0x04u
#define BT829_VACTIVE_LO 0x05u
#define BT829_HDELAY_LO  0x06u
#define BT829_HACTIVE_LO 0x07u
#define BT829_HSCALE_HI  0x08u
#define BT829_HSCALE_LO  0x09u
#define BT829_BRIGHT     0x0au
#define BT829_CONTROL    0x0bu
#define BT829_CONTRAST   0x0cu
#define BT829_SAT_U_LO   0x0du
#define BT829_SAT_V_LO   0x0eu
#define BT829_HUE        0x0fu
#define BT829_SCLOOP     0x10u
#define BT829_WC_UP      0x11u
#define BT829_OFORM      0x12u
#define BT829_VSCALE_HI  0x13u
#define BT829_VSCALE_LO  0x14u
#define BT829_TEST       0x15u
#define BT829_VPOLE      0x16u
#define BT829_IDCODE     0x17u
#define BT829_ADELAY     0x18u
#define BT829_BDELAY     0x19u
#define BT829_ADC        0x1au
#define BT829_VTC        0x1bu
#define BT829_CC_STATUS  0x1cu
#define BT829_CC_DATA    0x1du
#define BT829_WC_DN      0x1eu
#define BT829_SRESET     0x1fu
#define BT829_P_IO       0x3fu
#define BT829_NREGS      0x40u

/* HACTIVE is a 10-bit count of output pixels per line. */
#define BT829_MAX_PIXELS 1023u

/* Bytes of one VBI line on the 8-bit port in VBI line output mode:
   1690 samples at 525 lines, 2140 at 625 (Bt829A datasheet, p. 35). */
#define BT829_VBI_BYTES_525 1690u
#define BT829_VBI_BYTES_625 2140u

#ifdef __cplusplus
extern "C" {
#endif

typedef struct bt829_field_info_t {
    bool     odd;     /* the field on the port; STATUS FIELD reads 0 for it */
    bool     is_50hz; /* 625-line timing */
    bool     signal;  /* video present on the selected input */
    bool     len16;   /* OFORM LEN: 16-bit port instead of 8-bit ByteStream */
    bool     code;    /* OFORM CODE: SPI mode 2 control codes enabled */
    unsigned pixels;  /* HACTIVE */
    unsigned bytes;   /* bytes per line, 2 * pixels */
    unsigned lines;   /* output lines in this field */
    int      first_line; /* field line number of output line 0, counted from vsync (modeled) */
    double   period_us;  /* field period of the decoded standard */
    bool     vbi_frame;  /* VBI frame output on: every line raw samples (not modeled) */
    unsigned vbi_lines;  /* VBI line output: lines before line 0, 0 when off */
    unsigned vbi_bytes;  /* bytes per VBI line */
    int      vbi_first_line; /* field line number of VBI line 0 (modeled) */
    bool     decimated;  /* dropped by temporal decimation */
    bool     output;     /* the field went to the port and the consumer */
} bt829_field_info_t;

/* The consumer of the pixel port (the capture engine). Any member may be
   NULL. The line data is valid only during the call. vbi_line() gets VBI
   line n of the field, field line vbi_first_line + n. */
typedef struct bt829_output_t {
    void (*field_begin)(void *priv, const bt829_field_info_t *info);
    void (*line)(void *priv, unsigned line, const uint8_t *data, unsigned bytes);
    void (*field_end)(void *priv, const bt829_field_info_t *info);
    void (*vbi_line)(void *priv, unsigned line, const uint8_t *data, unsigned bytes);
} bt829_output_t;

typedef struct bt829_t {
    uint8_t regs[BT829_NREGS];
    uint8_t sub;         /* the I2C address register */
    bool    sub_pending; /* write cycle: the next byte is the subaddress */

    /* Board wiring. */
    bool    oe_pin_high; /* level of pin 85, which sets the sense of VPOLE OUT_EN */
    uint8_t vd_in;       /* levels on VD[7:4], bit 0 = VD4, that P_IO IN[3:0] reads */

    /* Decoder state behind STATUS. */
    bool    signal;
    bool    odd;
    bool    numl; /* 625 lines detected */
    uint8_t numl_count;

    /* Temporal decimation sequence. */
    bool    dec_started;
    bool    dec_drop_frame;
    uint8_t dec_acc;

    const bt829_output_t *out;
    void                 *out_priv;
    uint8_t               line_buf[BT829_MAX_PIXELS * 2u + 2u];
    uint8_t               vbi_buf[BT829_VBI_BYTES_625];
} bt829_t;

/* Power-on state: the reset values and an address register of 0. Clears
   the board wiring and the output, so a board sets those afterwards. */
void bt829_init(bt829_t *bt);
/* RST pin or a write to SRESET: every control register to its default. */
void bt829_reset(bt829_t *bt);

/* Byte-level I2C slave, as the 86Box I2C bus delivers it. */
void    bt829_start(bt829_t *bt, bool read);
bool    bt829_write(bt829_t *bt, uint8_t byte);
uint8_t bt829_read(bt829_t *bt);
void    bt829_stop(bt829_t *bt);

void bt829_i2c_attach(void *i2c_bus, uint8_t addr7, bt829_t *bt);
void bt829_i2c_detach(void *i2c_bus, uint8_t addr7, bt829_t *bt);

void bt829_set_output(bt829_t *bt, const bt829_output_t *out, void *priv);

/* The input pin IFORM MUXSEL routes to the decoder: 0-3 for MUX0-MUX3. */
unsigned bt829_mux(const bt829_t *bt);
/* P_IO OUT[3:0] as driven on VD[3:0] (zero outside 8-bit mode). */
uint8_t  bt829_pio_out(const bt829_t *bt);
/* The output field size the registers program for a 525- or 625-line source. */
void     bt829_geometry(const bt829_t *bt, bool is_50hz, bt829_field_info_t *info);

/* One field period. frame is the host picture on the selected input (UYVY,
   both fields interleaved) or NULL when that input has no source. info,
   when not NULL, receives the field's description whether or not it was
   output (dropped, three-stated, system clock asleep or no consumer), so a
   consumer that pulls fields still gets the period and the window. The
   consumer owns any copy of the line data it keeps past the line() call.
   Returns true when the field went to the output. */
bool bt829_field(bt829_t *bt, const video_input_frame_t *frame, bool odd, bt829_field_info_t *info);

#ifdef __cplusplus
}
#endif

#endif /* EMU_VID_BT829_H */
