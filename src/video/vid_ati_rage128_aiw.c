/*
 * 86Box    A hypervisor and IBM PC system emulator that specializes in
 *          running old operating systems and software designed for IBM
 *          PC systems and compatibles from 1981 through fairly recent
 *          system designs based on the PCI bus.
 *
 *          This file is part of the 86Box distribution.
 *
 *          ATI Rage 128 Pro -- the All-In-Wonder 128 board's TV parts:
 *          the Bt829A video decoder, the FI1236 MK2 tuner, the TDA9850
 *          stereo decoder, the audio source switch and the ImpacTV2 TV
 *          encoder, and how they are wired to the chip.
 *
 *          The three parts sit on the bus of the chip's hardware I2C
 *          master (vid_ati_rage128_i2c.c). The decoder's 8-bit pixel port
 *          feeds the low byte of the capture port, clocked from the PCLK
 *          pad, so the capture engine (vid_ati_rage128_cap.c) takes its
 *          fields from the decoder. Two video input consumers stand for
 *          the board's two kinds of input: the tuner's output, which
 *          receives the station the tuner is tuned to, and the composite,
 *          S-Video and audio-in connectors, which receive the VM's video
 *          input. The decoder's input multiplexer picks which picture it
 *          decodes; the decoder's output port bits pick which sound
 *          reaches the board's audio out, which is cabled to the sound
 *          cards' line in. The TV encoder (vid_ati_impactv2.c) sits on
 *          the chip's MPP port (vid_ati_rage128_mpp.c).
 *
 *          Relevant literature:
 *
 *          [1] Rockwell, Bt829A/827A VideoStream II decoder data sheet,
 *              Advance Information. Cited as "Bt829A datasheet, p. N"
 *              with the printed page number.
 *
 *          [2] Philips, FI1236 MK2 tuner module data sheet. Cited as
 *              "FI1236 MK2 datasheet, p. N".
 *
 *          [3] Philips Semiconductors, "TDA9850 I2C-bus controlled BTSC
 *              stereo/SAP decoder". Cited as "TDA9850 datasheet, p. N".
 *
 *          [4] ATI Technologies, "RAGE 128 Programmer's Guide
 *              Supplement, Video Capture", 1999. Cited as "Video
 *              Capture: <section title>".
 *
 *          The board wiring is not in any ATI document. It comes from
 *          ATI's own capture drivers for the board, from the open-source
 *          GATOS driver for the Rage 128 (xf86-video-ati r128_video.c),
 *          and, where neither says, is marked modeled.
 *
 * Authors: skiretic.
 *
 *          Copyright 2026 skiretic.
 */
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <86box/86box.h>
#include <86box/device.h>
#include <86box/mem.h>
#include <86box/thread.h>
#include <86box/timer.h>
#include <86box/sound.h>
#include <86box/video.h>
#include <86box/vid_svga.h>
#include <86box/vid_video_input.h>
#include <86box/vid_bt829.h>
#include <86box/vid_philips_tuner.h>
#include <86box/vid_tda9850.h>
#include <86box/vid_ati_impactv2.h>
#include <86box/vid_ati_rage128.h>
#include <86box/vid_ati_rage128_cap.h>

/* 7-bit addresses on the chip's I2C bus. ATI's Windows capture drivers
   address the decoder at 8Ah and the tuner at C6h on every board whose
   video BIOS has a multimedia table, and on this board, whose table
   names product 5, the audio decoder at B4h (RE: ativbtxx.sys @0x16098).
   The decoder's INF gives the same 8Ah. 8Ah is the Bt829A with its I2CCS
   pin high (Bt829A datasheet, p. 59, Table 10), C6h the FI1236 MK2 with
   both address pins high (FI1236 MK2 datasheet, p. 12) and B4h the
   TDA9850 with pin MAD grounded (TDA9850 datasheet, Table 1, p. 15). */
#define AIW_TUNER_ADDR 0x63u

/* The decoder's input pins on ATI boards, as GATOS names them: MUX0 the
   tuner, MUX1 the S-Video connector, MUX2 the composite connector (X.Org
   server i2c bt829.h, the multiplexer values). The decoder
   resets to MUX0 (Bt829A datasheet, p. 81), which GATOS calls the
   hardware default. MUX3 is named nowhere and is modeled as
   unconnected. */
#define AIW_MUX_TUNER     0u
#define AIW_MUX_SVIDEO    1u
#define AIW_MUX_COMPOSITE 2u

/* The longest field the decoder can send: VACTIVE is a 10-bit count of
   frame lines (Bt829A datasheet, p. 83), half of them in each field.
   The VBI lines are bounded the same way: VDELAY, which ends them, is a
   10-bit count of half lines. */
#define AIW_MAX_LINES 512u

typedef struct rage128_aiw_t {
    rage128_t *dev;

    bt829_t          bt;
    philips_tuner_t *tuner;
    tda9850_t       *tda;
    impactv2_t      *itv;

    /* The tuner's output, and the connectors. */
    video_input_consumer_t    *tuner_vin;
    video_input_consumer_t    *line_vin;
    video_input_audio_reader_t line_reader;

    bool odd; /* parity of the next field */

    /* The field the decoder sent last, kept for the capture engine until
       its next field tick: the picture lines, and the VBI lines before
       them. */
    uint8_t *field;
    unsigned lines;
    unsigned line_bytes;
    uint8_t *vbi;
    unsigned vbi_lines;
    unsigned vbi_bytes;
} rage128_aiw_t;

/* The decoder pushes a field one line at a time and its line data is
   valid only during the call; the capture engine reads the whole field
   after the source call returns, so each line is copied into the board's
   field buffer. */
static void
aiw_line(void *priv, unsigned line, const uint8_t *data, unsigned bytes)
{
    rage128_aiw_t *aiw = (rage128_aiw_t *) priv;

    if (line >= AIW_MAX_LINES || bytes > BT829_MAX_PIXELS * 2u)
        return;
    memcpy(aiw->field + (size_t) line * BT829_MAX_PIXELS * 2u, data, bytes);
    if (line + 1u > aiw->lines)
        aiw->lines = line + 1u;
    aiw->line_bytes = bytes;
}

static void
aiw_vbi_line(void *priv, unsigned line, const uint8_t *data, unsigned bytes)
{
    rage128_aiw_t *aiw = (rage128_aiw_t *) priv;

    if (line >= AIW_MAX_LINES || bytes > BT829_VBI_BYTES_625)
        return;
    memcpy(aiw->vbi + (size_t) line * BT829_VBI_BYTES_625, data, bytes);
    if (line + 1u > aiw->vbi_lines)
        aiw->vbi_lines = line + 1u;
    aiw->vbi_bytes = bytes;
}

static const bt829_output_t aiw_output = {
    .field_begin = NULL,
    .line        = aiw_line,
    .field_end   = NULL,
    .vbi_line    = aiw_vbi_line,
};

/* The capture port's source for the decoder's byte lane, called by the
   engine at every field boundary. The decoder runs one field on every
   call, whether or not a capture unit listens, because its status
   register, field toggle and temporal decimation advance per field. With
   no unit listening the decoder's output is left unconnected, so it
   builds no lines.

   The engine recognizes a field on an 8-bit lane by the control codes in
   the stream. The decoder sends them only in 8-bit mode with its SPI
   mode 2 codes enabled (Bt829A datasheet, p. 54), and then its stream is
   the Brooktree ByteStream format. In 16-bit mode, or with the codes
   off, the 8-bit unit sees no stream it can lock to, so no field is
   sent; only the field period is reported. */
static int
aiw_vcap_source(void *priv, int want_data, rage128_vcap_field_t *f)
{
    rage128_aiw_t          *aiw = (rage128_aiw_t *) priv;
    const bool              odd = aiw->odd;
    const unsigned          mux = bt829_mux(&aiw->bt);
    video_input_consumer_t *vin = NULL;
    video_input_frame_t     frame;
    bt829_field_info_t      info;
    bool                    have = false;
    bool                    out;

    aiw->odd = !odd;

    /* The tuner's output follows its programmed frequency. */
    philips_tuner_select(aiw->tuner, true);
    if (mux == AIW_MUX_TUNER)
        vin = aiw->tuner_vin;
    else if (mux == AIW_MUX_COMPOSITE || mux == AIW_MUX_SVIDEO)
        vin = aiw->line_vin;
    if (vin)
        have = video_input_consumer_acquire_frame(vin, odd, &frame);

    aiw->lines      = 0;
    aiw->line_bytes = 0;
    aiw->vbi_lines  = 0;
    aiw->vbi_bytes  = 0;
    bt829_set_output(&aiw->bt, want_data ? &aiw_output : NULL, aiw);
    out = bt829_field(&aiw->bt, have ? &frame : NULL, odd, &info);

    f->period_us = info.period_us;
    if (!out || info.len16 || !info.code)
        return 0;
    f->odd        = info.odd;
    f->format     = 0; /* Brooktree ByteStream */
    f->first_line = info.first_line;
    f->lines      = (int) aiw->lines;
    f->line_bytes = (int) aiw->line_bytes;
    f->stride     = (int) (BT829_MAX_PIXELS * 2u);
    f->data       = aiw->lines ? aiw->field : NULL;
    f->vbi_first_line = info.vbi_first_line;
    f->vbi_lines      = (int) aiw->vbi_lines;
    f->vbi_line_bytes = (int) aiw->vbi_bytes;
    f->vbi_stride     = (int) BT829_VBI_BYTES_625;
    f->vbi_data       = aiw->vbi_lines ? aiw->vbi : NULL;
    return 1;
}

/* The board's audio source switch. ATI's capture driver picks the sound
   by writing 2, 1 or 0 to bits 1:0 of the decoder's general-purpose
   output port, register 3Fh, for its sources 0, 1 and 2 (RE:
   ativbtxx.sys @0x16a80). GATOS writes 2 to mute, 1 with the tuner
   input selected and 0 with the composite or S-Video input
   (xf86-video-ati r128_video.c R128MuteAudio). So OUT[1:0] 1 passes the
   tuner's sound, decoded by the TDA9850, 0 the audio-in connector, and
   2 nothing; 3 is used by neither and is modeled as nothing. The switch
   itself is not documented (modeled). The output pins are driven only
   in 8-bit mode (Bt829A datasheet, p. 116); in 16-bit mode they read 0
   here, the audio-in connector. */
int
rage128_aiw_audio_input(const rage128_t *dev)
{
    const rage128_aiw_t *aiw = dev->aiw;

    if (!aiw)
        return RAGE128_AIW_AUDIO_NONE;
    switch (bt829_pio_out(&aiw->bt) & 3u) {
        case 0:
            return RAGE128_AIW_AUDIO_LINE;
        case 1:
            return RAGE128_AIW_AUDIO_TUNER;
        default:
            return RAGE128_AIW_AUDIO_NONE;
    }
}

/* The TDA9850 decodes the tuner's sound; the switch after it decides
   whether that reaches the audio out. */
static bool
aiw_tuner_audio(void *priv)
{
    const rage128_aiw_t *aiw = (const rage128_aiw_t *) priv;

    return rage128_aiw_audio_input(aiw->dev) == RAGE128_AIW_AUDIO_TUNER;
}

/* The audio-in connector through the switch to the sound cards' line in,
   at the rate the sound cards take input at. */
#define AIW_MIX_CHUNK 1024

static void
aiw_line_audio(int16_t *buffer, int frames, int rate, void *priv)
{
    rage128_aiw_t *aiw = (rage128_aiw_t *) priv;
    int16_t        in[AIW_MIX_CHUNK * 2];

    if (frames <= 0 || rate <= 0)
        return;
    if (rage128_aiw_audio_input(aiw->dev) != RAGE128_AIW_AUDIO_LINE) {
        video_input_audio_reader_reset(&aiw->line_reader);
        return;
    }
    for (int done = 0; done < frames;) {
        const int n = (frames - done) > AIW_MIX_CHUNK ? AIW_MIX_CHUNK : (frames - done);
        /* heard when the sound core plays this part of its line-in block */
        const int64_t lead = sound_in_line_lead_us() + ((int64_t) done * 1000000) / rate;
        const size_t  got  = video_input_consumer_audio_read(aiw->line_vin, &aiw->line_reader, in,
                                                             (size_t) n, (uint32_t) rate, lead);

        if (!got)
            return;
        for (int i = 0; i < n * 2; i++) {
            const int32_t s = buffer[done * 2 + i] + in[i];

            buffer[done * 2 + i] = (int16_t) (s > 32767 ? 32767 : s < -32768 ? -32768 : s);
        }
        done += n;
    }
}

void
rage128_aiw_init(rage128_t *dev)
{
    rage128_aiw_t *aiw = calloc(1, sizeof(rage128_aiw_t));

    aiw->dev   = dev;
    aiw->field = calloc(AIW_MAX_LINES, BT829_MAX_PIXELS * 2u);
    aiw->vbi   = calloc(AIW_MAX_LINES, BT829_VBI_BYTES_625);
    if (!aiw->field || !aiw->vbi)
        fatal("All-In-Wonder 128: could not allocate the capture field buffer\n");
    dev->aiw = aiw;

    aiw->tuner_vin = video_input_consumer_attach(NULL, NULL);
    aiw->line_vin  = video_input_consumer_attach(NULL, NULL);

    /* The decoder's OEPOLE pin, which sets the sense of the VPOLE output
       enable bit (Bt829A datasheet, pp. 9 and 104), is tied high: ATI's
       driver INF gives the board an output enable polarity of 1, and
       both ATI's drivers and GATOS write the bit as 1 to put the decoder
       on the port. Its asynchronous output enable pin is taken as
       asserted, and the VD[7:4] lines that its output port's inputs read
       as low (modeled). */
    bt829_init(&aiw->bt);
    aiw->bt.oe_pin_high = true;
    bt829_i2c_attach(dev->mm_i2c, BT829_I2C_ADDR_CS_HIGH, &aiw->bt);

    aiw->tuner = philips_tuner_init(dev->mm_i2c, AIW_TUNER_ADDR, PHILIPS_TUNER_FI1236, aiw->tuner_vin, false);

    aiw->tda = tda9850_init(dev->mm_i2c, TDA9850_ADDR_MAD_GND, aiw_tuner_audio, aiw);
    tda9850_set_video_source(aiw->tda, aiw->tuner_vin);
    tda9850_set_audio_id(aiw->tda, "ati_aiw128_pci");
    sound_in_add_source(aiw_line_audio, aiw);
    sound_in_set_source_id(aiw_line_audio, aiw, "ati_aiw128_pci");

    /* The decoder on the low byte of the capture port, clocked from PCLK:
       the supplement's usual wiring for an 8-bit decoder (Video Capture:
       Video capture clock control), and the setup GATOS programs for the
       board's Bt829, CAP0_PORT_MODE_CNTL 0 and FCP_CNTL 101h
       (xf86-video-ati r128_video.c R128PutVideo). */
    rage128_vcap_attach(dev, RAGE128_VCAP_LANE_LOW, RAGE128_VCAP_CLK_PCLK, aiw_vcap_source, aiw);

    /* The ImpacTV2 TV encoder on the chip's MPP port. ATI's display
       driver and the board's video BIOS find it there by its chip ID at
       port 0Bh (RE: ATI2I9AA.DLL 4.11 @1080:7a46;
       RE: Rage128gl_aiw128pci_zerostate.VBI @c000:9f9d). */
    aiw->itv = impactv2_init();
    rage128_mpp_attach(dev, impactv2_mpp_read, impactv2_mpp_write, aiw->itv);
}

void
rage128_aiw_close(rage128_t *dev)
{
    rage128_aiw_t *aiw = dev->aiw;

    if (!aiw)
        return;
    rage128_mpp_detach(dev);
    impactv2_close(aiw->itv);
    rage128_vcap_detach(dev, RAGE128_VCAP_LANE_LOW);
    sound_in_remove_source(aiw_line_audio, aiw);
    tda9850_close(aiw->tda);
    philips_tuner_close(aiw->tuner);
    bt829_i2c_detach(dev->mm_i2c, BT829_I2C_ADDR_CS_HIGH, &aiw->bt);
    video_input_consumer_detach(aiw->line_vin);
    video_input_consumer_detach(aiw->tuner_vin);
    free(aiw->field);
    free(aiw->vbi);
    free(aiw);
    dev->aiw = NULL;
}
