/*
 * 86Box    A hypervisor and IBM PC system emulator that specializes in
 *          running old operating systems and software designed for IBM
 *          PC systems and compatibles from 1981 through fairly recent
 *          system designs based on the PCI bus.
 *
 *          This file is part of the 86Box distribution.
 *
 *          ATI Rage 128 Pro -- video capture port: how a video decoder on
 *          the board hands fields to the chip's capture engine
 *          (vid_ati_rage128_cap.c).
 *
 * Authors: skiretic.
 *
 *          Copyright 2026 skiretic.
 */
#ifndef VIDEO_ATI_RAGE128_CAP_H
#define VIDEO_ATI_RAGE128_CAP_H

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

struct rage128_t;

/* The capture port's data pins. In 8-bit mode the low byte, the pdata
   port, usually feeds capture unit 0 and the high byte unit 1, and
   either unit can take either byte through PORT_BYTE_USED (Video
   Capture: Capture port mode control). */
#define RAGE128_VCAP_LANE_LOW  0
#define RAGE128_VCAP_LANE_HIGH 1

/* The pad a decoder's pixel clock is wired to, in FCP_CNTL source-select
   codes (RRG: FCP_CNTL, p. 3-105 / PDF 123). Usually the low-byte
   decoder clocks PCLK and the high-byte one HREF, but a board may wire
   them the other way (Video Capture: Video capture clock control). */
#define RAGE128_VCAP_CLK_PCLK 1
#define RAGE128_VCAP_CLK_HREF 3

/* One field as a decoder sends it on its byte lane, after sync decoding:
   rows of active-video bytes in port order, Cb Y Cr Y, the order of
   both 8-bit stream formats. first_line is the capture unit's line
   number of row 0, counted from the field's vertical sync the way
   CAPx_V_WINDOW counts lines, so a decoder that sends no vertical
   blanking lines starts at the first active line (line 22 of an NTSC
   field in the supplement's own windows, Video Capture: Synchronization
   between video capture and video overlay). A decoder that also sends
   the vertical blanking interval as raw samples, such as the Bt829 in
   VBI line output mode, gives those lines as a second block of rows,
   vbi_lines rows of vbi_line_bytes from line vbi_first_line, above the
   picture rows. The engine writes a field to memory when the field
   ends, just before it asks for the next one, so the decoder keeps the
   bytes unchanged until its next call. */
typedef struct rage128_vcap_field_t {
    double         period_us;  /* duration of this field; always set */
    int            odd;        /* 1 = odd field, 0 = even field */
    int            format;     /* stream format sent, as CAPx_STREAM_FORMAT:
                                  0 Brooktree ByteStream, 1 CCIR 656; a
                                  decoder whose port carries neither (no
                                  sync codes, or a 16-bit stream) returns 0
                                  from its source call instead */
    int            first_line; /* capture line number of row 0 */
    int            lines;      /* rows in data */
    int            line_bytes; /* bytes per row */
    int            stride;     /* bytes from one row to the next in data */
    const uint8_t *data;       /* row 0; NULL when lines is 0 */
    int            vbi_first_line; /* capture line number of VBI row 0 */
    int            vbi_lines;      /* VBI rows in vbi_data, 0 for none */
    int            vbi_line_bytes; /* bytes per VBI row */
    int            vbi_stride;     /* bytes from one VBI row to the next */
    const uint8_t *vbi_data;       /* VBI row 0; NULL when vbi_lines is 0 */
} rage128_vcap_field_t;

/* The decoder's half of the port. The engine calls it once at the start
   of every field, from the lane's field timer on the emulator's CPU
   thread. It fills in the field now starting and returns 1, or returns
   0 when the decoder sends no field (no picture locked), with only
   period_us set: the engine asks again that much later. want_data is 0
   when no enabled capture unit listens to the lane, and then the
   decoder may skip building rows and send lines 0. */
typedef int (*rage128_vcap_source_t)(void *priv, int want_data, rage128_vcap_field_t *field);

/* Wire a decoder to a byte lane, with its clock on clk_pad, and start
   the lane's field timer. A board calls this once per lane, at init; to
   wire another decoder to a lane it detaches the first. The wiring
   survives a chip reset. Detach stops the timer and drops any field in
   progress from the lane. */
extern void rage128_vcap_attach(struct rage128_t *dev, int lane, int clk_pad,
                                rage128_vcap_source_t source, void *priv);
extern void rage128_vcap_detach(struct rage128_t *dev, int lane);

/* The body of the lane's field timer: completes the field in progress,
   asks the decoder for the next one and schedules itself again after
   that field's period. A host that does not run the timer loop, such as
   an offline test harness, calls it directly once per field. */
extern void rage128_vcap_field_tick(struct rage128_t *dev, int lane);

#ifdef __cplusplus
}
#endif

#endif /*VIDEO_ATI_RAGE128_CAP_H*/
