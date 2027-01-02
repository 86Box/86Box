/*
 * 86Box    A hypervisor and IBM PC system emulator that specializes in
 *          running old operating systems and software designed for IBM
 *          PC systems and compatibles from 1981 through fairly recent
 *          system designs based on the PCI bus.
 *
 *          This file is part of the 86Box distribution.
 *
 *          Brooktree Bt848/848A/849A and Conexant Fusion 878A PCI video
 *          capture chips (Hauppauge WinTV, ATI TV Wonder, PixelView...),
 *          from Brooktree's Bt848/848A/849A data sheet (L848A_A, 1997) and
 *          Conexant's Fusion 878A data sheet (100600B, 1999-12-03).
 *
 *          The picture comes from the video input source (vid_video_input.c:
 *          colour bars or a raw YUYV file), or the chip's own colour bars
 *          (COLOR_CTL bit 6); with no source an untuned RF input delivers
 *          snow with a drifting hum bar while disconnected Composite/S-Video
 *          delivers black, and retuning or switching inputs disturbs the
 *          picture for 18 fields as it locks in. Each field is cropped and scaled as HDELAY,
 *          HACTIVE, HSCALE, VDELAY, VACTIVE and VSCALE say, given the
 *          brightness, contrast, saturation and hue, converted to the
 *          field's colour format (RGB32/24/16/15, YUY2, BtYUV, Y8, RGB8,
 *          planar 4:2:2 / 4:1:1, raw 8x), byte/word swapped, and put into
 *          the FIFO as lines bounded by the FIFO status codes (FM1/FM3 at
 *          the start, SOL..EOL per line) -- a whole field at a time, at
 *          the end of its active video; VRO/VRE follow a vertical
 *          blanking interval later, as FIELD changes. VBI line capture
 *          gives blank raw lines. Temporal decimation drops fields or
 *          frames.
 *
 *          The DMA controller is the RISC engine of the data sheets: the
 *          program in host memory (WRITE, WRITEC, SKIP, WRITE123,
 *          WRITE1S23, SKIP123, SYNC, JUMP) moves the FIFO's lines into
 *          memory, with the resynchronization rules of the data sheet
 *          (early or late EOL, early or late end of field: FDSR), RISC
 *          status bits and RISCI interrupts, RIPERR on a bad opcode or
 *          SYNC code. It runs as far as the FIFO's data lets it and waits
 *          there for the next field.
 *
 *          The I2C master works in both its software (SCL/SDA) and
 *          hardware modes (the 878A's NOSTART/NOSTOP too); on the bus is
 *          a 256-byte 24C02 at A0h, as the boards' ID EEPROM, which the
 *          878A reads its subsystem IDs from at reset, and a Philips
 *          tuner wired to IFORM MUXSEL 2. The 24-bit GPIO port has output
 *          enables; its inputs carry the Pinnacle boards' tuner ID strap
 *          (GPIO[15:10]) and otherwise read zero. The "Tuner" option selects
 *          an explicit Philips model, or Automatic for the generic tuner. An
 *          explicit model determines FM radio support; the "FM radio" option
 *          only applies to Automatic.
 *
 *          The 878A's "Board" option: Generic leaves the EEPROM blank
 *          (subsystem 0000:0000, so AVerMedia's INF installs its no-tuner
 *          driver); AVerMedia AVerTV GO gives it AVerMedia's subsystem IDs
 *          and tuner bytes (41h/42h), and drops the Pinnacle straps. With
 *          the "FM radio" option it is the AVerTV GO with FM (1461:0007,
 *          an FM1236 MK2: AVerTV's radio tunes it in FM mode), without it
 *          the plain AVerTV GO (1461:0008, an FI1236 MK2). Pinnacle PCTV
 *          gives the EEPROM Pinnacle's subsystem IDs (11BD:0012) and keeps
 *          the Pinnacle straps, so that drivers which pick the card by its
 *          subsystem (BtWDM) find a Pinnacle board.
 *
 *          Audio: as on the boards, the source's audio leaves the card on
 *          its audio out, cabled to the sound card's line in; with the
 *          audio multiplexer not modelled (nothing on the GPIO port), the
 *          audio follows the selected video input.
 *
 *          FM radio (the "FM radio" option, a board such as the Pinnacle
 *          PCTV Pro): GPIO 5 is tied low, which the drivers read as the
 *          radio being fitted (on the AVerTV GO, the EEPROM says it), and
 *          the tuner, an FM model as its ID strap or EEPROM says (an FM1236
 *          or a 38.9 MHz IF FM tuner), receives the VM's
 *          virtual FM stations (fm_radio.h) in FM mode (port P2 set, low
 *          band, 10.7 MHz IF); its status byte reports the field strength
 *          (P0 clear) or the AFC (P0 set). While the tuner is in FM mode
 *          the audio out carries the station instead of the video input's
 *          audio, as the boards' audio multiplexer does when a radio
 *          application selects the radio. The 878A's audio A/D does not
 *          hear the radio.
 *
 *          The 878A's function 1 is its audio DMA. The A/D path digitizes
 *          the source's audio (A_SEL 0, the board's TV audio; the other
 *          inputs have nothing connected), mono, at 1792 kHz / DA_SDR
 *          (halved by DA_ES2), as signed 16-bit little-endian samples or
 *          signed 8-bit ones (DA_SBR), silent while A_PWRDN; the packets
 *          (ALP_LEN bytes per line, AFP_LEN lines per field) go to the
 *          audio RISC program. A_GAIN/A_G2X are not modelled (unity gain).
 *          The digital audio input has nothing connected and delivers
 *          nothing.
 *
 *          Not emulated: the digital video input (SPI, DVSIF, timing
 *          generator), the PLL (always locked), luma/chroma filters and
 *          combs, error diffusion, the complex FIFO latency behaviour.
 *
 * Authors: Xeon3D.
 *
 *          Copyright 2026 Xeon3D.
 */
#include <math.h>
#include <stdarg.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <wchar.h>

#define HAVE_STDARG_H
#include <86box/86box.h>
#include <86box/device.h>
#include <86box/timer.h>
#include <86box/dma.h>
#include <86box/i2c.h>
#include <86box/mem.h>
#include <86box/pci.h>
#include <86box/plat_unused.h>
#include <86box/sound.h>
#include <86box/fm_radio.h>
#include <86box/vid_capture.h>
#include <86box/vid_philips_tuner.h>
#include <86box/vid_video_input.h>

#ifndef M_PI
#    define M_PI 3.14159265358979323846
#endif

#define BT_BT848  0
#define BT_BT848A 1
#define BT_BT849A 2
#define BT_878A   3

/* FIFO status codes (Table 9) */
#define ST_PXV 0x0
#define ST_SOL 0x2
#define ST_VRE 0x4
#define ST_FM1 0x6
#define ST_VRO 0xc
#define ST_FM3 0xe

/* RISC opcodes (Table 11) */
#define OP_WRITE     0x1
#define OP_SKIP      0x2
#define OP_WRITEC    0x5
#define OP_JUMP      0x7
#define OP_SYNC      0x8
#define OP_WRITE123  0x9
#define OP_SKIP123   0xa
#define OP_WRITE1S23 0xb

/* INT_STAT */
#define INT_FMTCHG  (1u << 0)
#define INT_VSYNC   (1u << 1)
#define INT_HSYNC   (1u << 2)
#define INT_OFLOW   (1u << 3)
#define INT_HLOCK   (1u << 4)
#define INT_VPRES   (1u << 5)
#define INT_I2CDONE (1u << 8)
#define INT_GPINT   (1u << 9)
#define INT_RISCI   (1u << 11)
#define INT_FBUS    (1u << 12)
#define INT_FTRGT   (1u << 13)
#define INT_FDSR    (1u << 14)
#define INT_PPERR   (1u << 15)
#define INT_RIPERR  (1u << 16)
#define INT_PABORT  (1u << 17)
#define INT_OCERR   (1u << 18)
#define INT_SCERR   (1u << 19)
#define INT_FIELD   (1u << 24)
#define INT_RACK    (1u << 25)
#define INT_RISC_EN (1u << 27)

/* GPIO_DMA_CTL */
#define DMA_FIFO_ENABLE (1u << 0)
#define DMA_RISC_ENABLE (1u << 1)
#define DMA_ACAP_EN     (1u << 4) /* 878A function 1 */
#define DMA_DA_ES2      (1u << 13)
#define DMA_DA_SBR      (1u << 14)
#define DMA_A_SEL_SHIFT 24
#define DMA_A_PWRDN     (1u << 26)

#define BT_AUDIO_BUF 16384 /* A/D bytes waiting for a packet */

#define BT_QUEUE      4096 /* tokens: a field of lines and its markers, with room */
#define BT_RISC_STEPS 65536

#define BT_EEPROM_ADDR 0x50 /* A0h */
#define BT_TUNER_ADDR  0x61 /* C2h/C3h, Philips AS pin floating */
#define BT_TUNER_MUX   2

/* The 878A's boards (its "Board" option) */
#define BT_BOARD_GENERIC  0 /* blank EEPROM, Pinnacle tuner ID strap */
#define BT_BOARD_AVERTV   1 /* AVerMedia AVerTV GO, 1461:0007 (FM) or 0008 */
#define BT_BOARD_PINNACLE 2 /* Pinnacle PCTV, 11BD:0012, Pinnacle tuner ID strap */

typedef struct bt_tok_t {
    uint8_t  line; /* 1: a line of data; 0: a status marker */
    uint8_t  code; /* the marker's FIFO status code */
    uint16_t len[3];
    uint16_t pos[3];
    uint8_t *buf; /* the line's planes, one after another */
} bt_tok_t;

struct bt848_t;

/* A DMA controller: the video one (function 0) or the 878A's audio one. */
typedef struct bt_risc_t {
    struct bt848_t *dev;
    int             func;

    uint32_t int_stat;
    uint32_t int_mask;
    uint32_t dma_ctl;
    uint32_t start;
    uint32_t pc;
    uint32_t target; /* the target address counter (WRITEC) */
    uint8_t  riscs;
    int      halted;

    int line_open;  /* a line taken by SOL, not yet ended by EOL */
    int line_short; /* the line ran out: instructions skipped up to its EOL */
    int abort_sync; /* the field ended early: instructions skipped up to a SYNC */
    int field_open; /* a field is in the FIFO, without its VRO/VRE yet */

    bt_tok_t q[BT_QUEUE];
    int      qhead;
    int      qcount;
} bt_risc_t;

typedef struct bt848_t {
    int     type;
    uint8_t pci_slot;
    uint8_t irq_state;
    uint8_t pci[2][256];

    mem_mapping_t mmio[2];

    uint8_t  r8[0x40]; /* the decoder/scaler registers, 000h-0FCh */
    uint32_t gpio_out;
    uint32_t gpio_oe;
    uint32_t gpio_inp;
    uint32_t i2c;
    uint8_t  i2c_rw;   /* 878A: the R/W bit kept for NOSTART transactions */
    uint8_t  i2c_addr; /* the slave last addressed */
    int      i2c_ack;
    int      i2c_busy;

    void            *i2c_gpio;
    void            *eeprom;
    uint8_t          eeprom_data[256];
    philips_tuner_t *tuner;
    bool             fm_radio; /* the board has the FM radio (PCTV Pro) */
    int              board;    /* BT_BOARD_*: the 878A's board, its subsystem IDs */

    bt_risc_t video;
    bt_risc_t audio;

    video_input_field_t input;
    int        field;    /* 0 odd, 1 even: the field now being decoded */
    int        blanking; /* in the vertical blanking after the field */
    int        dec_acc;
    int        dec_drop;
    pc_timer_t field_timer;
    pc_timer_t i2c_timer;
    pc_timer_t audio_timer;

    /* 878A audio packetizer */
    uint32_t audio_lens;    /* ALP_LEN, AFP_LEN */
    double   audio_samples; /* A/D samples due, fractional */
    uint32_t audio_pkt;     /* lines of the current audio field sent */
    int      audio_running;
    uint8_t  audio_buf[BT_AUDIO_BUF];
    uint32_t audio_buf_len;

    video_input_audio_reader_t adc_in;  /* the A/D's source audio */
    video_input_audio_reader_t line_in; /* the audio out cable's */

    uint8_t bars[720 * 2];
    uint8_t black[720 * 2];
    uint8_t gamma[2][256];

    uint32_t noise_rng;
    uint32_t last_tune_gen;
    uint16_t snow_bar_y;
    uint8_t  last_mux;
    uint8_t  had_capture;
    uint8_t  trouble_fields;
    uint8_t  trouble_total;
} bt848_t;

#ifdef ENABLE_BT848_LOG
int bt848_do_log = ENABLE_BT848_LOG;

static void
bt848_log(const char *fmt, ...)
{
    va_list ap;

    if (bt848_do_log) {
        va_start(ap, fmt);
        pclog_ex(fmt, ap);
        va_end(ap);
    }
}
#else
#    define bt848_log(fmt, ...)
#endif

#define R8(a) dev->r8[((a) >> 2) & 0x3f]

static void bt_risc_run(bt_risc_t *r);

static int
bt_is878(const bt848_t *dev)
{
    return dev->type == BT_878A;
}

/* --- Interrupts ---------------------------------------------------------- */

static void
bt_update_irq(bt848_t *dev)
{
    int level = (dev->video.int_stat & dev->video.int_mask & 0x00ffffff) != 0;

    if (bt_is878(dev))
        level |= (dev->audio.int_stat & dev->audio.int_mask & 0x00ffffff) != 0;

    if (level)
        pci_set_irq(dev->pci_slot, PCI_INTA, &dev->irq_state);
    else
        pci_clear_irq(dev->pci_slot, PCI_INTA, &dev->irq_state);
}

/* --- The FIFO: lines and status markers --------------------------------- */

static bt_tok_t *
bt_q_head(bt_risc_t *r)
{
    return r->qcount ? &r->q[r->qhead] : NULL;
}

static void
bt_q_pop(bt_risc_t *r)
{
    bt_tok_t *t = bt_q_head(r);

    if (!t)
        return;
    free(t->buf);
    t->buf   = NULL;
    r->qhead = (r->qhead + 1) % BT_QUEUE;
    r->qcount--;
}

static void
bt_q_flush(bt_risc_t *r)
{
    while (r->qcount)
        bt_q_pop(r);
    r->line_open  = 0;
    r->line_short = 0;
    r->field_open = 0;
}

static void
bt_q_mark(bt_risc_t *r, uint8_t code)
{
    bt_tok_t *t;

    if (r->qcount >= BT_QUEUE)
        return;
    t       = &r->q[(r->qhead + r->qcount) % BT_QUEUE];
    t->line = 0;
    t->code = code;
    t->buf  = NULL;
    r->qcount++;
}

/* Queues a line of up to three planes; returns its buffer to fill, NULL if
   the FIFO overflowed. */
static uint8_t *
bt_q_line(bt_risc_t *r, int len0, int len1, int len2)
{
    bt_tok_t *t;

    if (r->qcount >= BT_QUEUE)
        return NULL;
    t         = &r->q[(r->qhead + r->qcount) % BT_QUEUE];
    t->line   = 1;
    t->code   = ST_PXV;
    t->len[0] = len0;
    t->len[1] = len1;
    t->len[2] = len2;
    t->pos[0] = t->pos[1] = t->pos[2] = 0;
    t->buf    = calloc(1, len0 + len1 + len2 + 4);
    r->qcount++;
    return t->buf;
}

static int
bt_tok_left(const bt_tok_t *t)
{
    return (t->len[0] - t->pos[0]) + (t->len[1] - t->pos[1]) + (t->len[2] - t->pos[2]);
}

/* --- The RISC engine ------------------------------------------------------ */

static int
bt_risc_active(bt_risc_t *r)
{
    const bt848_t *dev = r->dev;

    return (r->dma_ctl & DMA_RISC_ENABLE) && !r->halted && (dev->pci[r->func][0x04] & 0x04);
}

/* What the FIFO now holds goes to the program, or is lost. */
static void
bt_risc_feed(bt_risc_t *r)
{
    if (bt_risc_active(r))
        bt_risc_run(r);
    else
        bt_q_flush(r);
}

/* Bits 19:16 set the RISC status bits and bits 23:20 reset them. The bits
   given both count instead: the Conexant reference WDM driver (cxvcap, as in
   AVerMedia's Bt848.sys) ends every field with set and reset both 0Fh and
   reads RISCS as a field counter, after starting it at 0Fh with set alone. */
static void
bt_risc_status(bt_risc_t *r, uint32_t ins)
{
    const uint8_t set   = (ins >> 16) & 0x0f;
    const uint8_t reset = (ins >> 20) & 0x0f;
    const uint8_t count = set & reset;
    uint8_t       s     = r->riscs;

    if (count)
        s = (s & ~count) | ((((s | ~count) & 0x0f) + 1) & count);
    r->riscs = (s & ~(reset & ~count)) | (set & ~count);
    if (ins & (1u << 24))
        r->int_stat |= INT_RISCI;
}

/* Moves up to count bytes of plane p of the line to addr (or drops them);
   returns 1 if the line had fewer. */
static int
bt_risc_xfer(bt_tok_t *t, int p, uint32_t count, uint32_t addr, int write)
{
    const uint32_t avail = t->len[p] - t->pos[p];
    const uint32_t n     = (count < avail) ? count : avail;
    uint32_t       off   = t->pos[p];

    for (int i = 0; i < p; i++)
        off += t->len[i];
    if (write && n)
        dma_bm_write(addr, t->buf + off, n, 4);
    t->pos[p] += n;

    return count > avail;
}

static int
bt_op_dwords(int op)
{
    switch (op) {
        case OP_WRITE:
        case OP_JUMP:
        case OP_SYNC:
        case OP_SKIP123:
            return 2;
        case OP_WRITE123:
            return 5;
        case OP_WRITE1S23:
            return 3;
        case OP_WRITEC:
        case OP_SKIP:
            return 1;
        default:
            return 1;
    }
}

static void
bt_risc_error(bt_risc_t *r)
{
    bt848_log("Bt848: RISC %i: bad instruction at %08X\n", r->func, r->pc);
    r->int_stat |= INT_RIPERR;
    r->halted = 1;
}

static void
bt_risc_run(bt_risc_t *r)
{
    uint32_t ins[5];

    for (int steps = 0; steps < BT_RISC_STEPS; steps++) {
        bt_tok_t *t;
        int       op;
        int       n;

        ins[0] = mem_readl_phys(r->pc);
        op     = ins[0] >> 28;
        n      = bt_op_dwords(op);
        for (int i = 1; i < n; i++)
            ins[i] = mem_readl_phys(r->pc + (i << 2));
        bt848_log("Bt848: RISC %i %08X: %08X %08X %08X (q %i, line %i)\n", r->func, r->pc, ins[0], (n > 1) ? ins[1] : 0,
                  (n > 2) ? ins[2] : 0, r->qcount, r->line_open);

        switch (op) {
            case OP_JUMP:
                bt_risc_status(r, ins[0]);
                r->pc = ins[1] & ~3;
                continue;

            case OP_SYNC: {
                const uint8_t status = ins[0] & 0x0f;
                const int     resync = (ins[0] >> 15) & 1;

                if ((status != ST_FM1) && (status != ST_FM3) && (status != ST_VRE) && (status != ST_VRO)) {
                    bt_risc_error(r);
                    return;
                }
                r->abort_sync = 0;
                if (r->line_open) {
                    bt_q_pop(r);
                    r->line_open  = 0;
                    r->line_short = 0;
                    if (!resync)
                        r->int_stat |= INT_FDSR;
                }
                /* everything up to the code it waits for is skipped */
                for (;;) {
                    t = bt_q_head(r);
                    if (!t)
                        return;
                    if (!t->line && (t->code == status))
                        break;
                    /* a mode code between fields is no loss */
                    if (!resync && (t->line || ((t->code != ST_FM1) && (t->code != ST_FM3))))
                        r->int_stat |= INT_FDSR;
                    bt_q_pop(r);
                }
                bt_q_pop(r);
                bt_risc_status(r, ins[0]);
                r->pc += 8;
                continue;
            }

            case OP_WRITE:
            case OP_WRITEC:
            case OP_SKIP:
            case OP_WRITE123:
            case OP_WRITE1S23:
            case OP_SKIP123: {
                const int      sol = (ins[0] >> 27) & 1;
                const int      eol = (ins[0] >> 26) & 1;
                const uint32_t c1  = ins[0] & 0xfff;
                const uint32_t c2  = ins[1] & 0xfff;
                const uint32_t c3  = (ins[1] >> 16) & 0xfff;
                int            shrt = 0;

                if (r->abort_sync) {
                    r->pc += n << 2;
                    continue;
                }
                if (sol || !r->line_open) {
                    if (r->line_open) {
                        bt_q_pop(r);
                        r->line_open = 0;
                        r->int_stat |= INT_FDSR;
                    }
                    r->line_short = 0;
                    /* mode codes between lines (VBI, then the picture) */
                    while ((t = bt_q_head(r)) && !t->line && ((t->code == ST_FM1) || (t->code == ST_FM3)))
                        bt_q_pop(r);
                    if (!t)
                        return; /* waits for the data */
                    if (!t->line) {
                        /* the field ended before the program: on to its SYNC */
                        r->int_stat |= INT_FDSR;
                        r->abort_sync = 1;
                        r->pc += n << 2;
                        continue;
                    }
                    r->line_open = 1;
                    if (!sol)
                        r->int_stat |= INT_FDSR;
                }
                t = bt_q_head(r);
                if (r->line_short) {
                    if (eol) {
                        bt_q_pop(r);
                        r->line_open  = 0;
                        r->line_short = 0;
                    }
                    r->pc += n << 2;
                    continue;
                }

                switch (op) {
                    case OP_WRITE:
                        shrt |= bt_risc_xfer(t, 0, c1, ins[1], 1);
                        r->target = ins[1] + c1;
                        break;
                    case OP_WRITEC:
                        shrt |= bt_risc_xfer(t, 0, c1, r->target, 1);
                        r->target += c1;
                        break;
                    case OP_SKIP:
                        shrt |= bt_risc_xfer(t, 0, c1, 0, 0);
                        r->target += c1;
                        break;
                    case OP_WRITE123:
                        shrt |= bt_risc_xfer(t, 0, c1, ins[2], 1);
                        shrt |= bt_risc_xfer(t, 1, c2, ins[3], 1);
                        shrt |= bt_risc_xfer(t, 2, c3, ins[4], 1);
                        r->target = ins[2] + c1;
                        break;
                    case OP_WRITE1S23:
                        shrt |= bt_risc_xfer(t, 0, c1, ins[2], 1);
                        shrt |= bt_risc_xfer(t, 1, c2, 0, 0);
                        shrt |= bt_risc_xfer(t, 2, c3, 0, 0);
                        r->target = ins[2] + c1;
                        break;
                    case OP_SKIP123:
                        shrt |= bt_risc_xfer(t, 0, c1, 0, 0);
                        shrt |= bt_risc_xfer(t, 1, c2, 0, 0);
                        shrt |= bt_risc_xfer(t, 2, c3, 0, 0);
                        r->target += c1;
                        break;
                    default:
                        break;
                }
                bt_risc_status(r, ins[0]);

                if (eol) {
                    /* a line longer than the program's is cut */
                    if (shrt || bt_tok_left(t))
                        r->int_stat |= INT_FDSR;
                    bt_q_pop(r);
                    r->line_open = 0;
                } else if (shrt) {
                    r->line_short = 1;
                    r->int_stat |= INT_FDSR;
                }
                r->pc += n << 2;
                continue;
            }

            default:
                bt_risc_error(r);
                return;
        }
    }
}

static void
bt_risc_dma_ctl(bt_risc_t *r, uint32_t val)
{
    const uint32_t old = r->dma_ctl;

    r->dma_ctl = val;
    if (!(val & DMA_FIFO_ENABLE))
        bt_q_flush(r);
    if ((val & DMA_RISC_ENABLE) && !(old & DMA_RISC_ENABLE)) {
        /* the program counter is loaded at the rising edge */
        r->pc         = r->start & ~3;
        r->halted     = 0;
        r->abort_sync = 0;
        bt_q_flush(r);
        bt848_log("Bt848: RISC %i started at %08X\n", r->func, r->pc);
        if (bt_risc_active(r))
            bt_risc_run(r);
    } else if (!(val & DMA_RISC_ENABLE) && (old & DMA_RISC_ENABLE))
        bt_q_flush(r);
}

static uint32_t
bt_risc_int_stat(const bt_risc_t *r)
{
    uint32_t ret = r->int_stat & 0x00ffffff;

    ret |= (uint32_t) r->riscs << 28;
    if ((r->dma_ctl & DMA_RISC_ENABLE) && !r->halted)
        ret |= INT_RISC_EN;

    return ret;
}

/* --- The decoder and scaler ---------------------------------------------- */

static const uint8_t bt_reg_defaults[0x40] = {
    /* 000 */ 0x00, 0x58, 0x00, 0x12, 0x16, 0xe0, 0x78, 0x80,
    /* 020 */ 0x02, 0xac, 0x00, 0x20, 0xd8, 0xfe, 0xb4, 0x00,
    /* 040 */ 0x00, 0xcf, 0x00, 0x60, 0x00, 0x01, 0x00, 0x00,
    /* 060 */ 0x68, 0x5d, 0x82, 0x00, 0x00, 0x00, 0x7f, 0x00,
    /* 080 */ 0x00, 0x00, 0x00, 0x12, 0x16, 0xe0, 0x78, 0x80,
    /* 0A0 */ 0x02, 0xac, 0x00, 0x20, 0x00, 0x00, 0x00, 0x00,
    /* 0C0 */ 0x00, 0x00, 0x00, 0x60, 0x00, 0x00, 0x00, 0x00,
    /* 0E0 */ 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00
};

static void
bt_decoder_reset(bt848_t *dev)
{
    memcpy(dev->r8, bt_reg_defaults, sizeof(dev->r8));
    dev->dec_acc  = 0;
    dev->dec_drop = 0;
}

static bool
bt_video_input_enabled(const bt848_t *dev)
{
    return philips_tuner_select(dev->tuner, ((R8(0x004) >> 5) & 3) == BT_TUNER_MUX);
}

/* The standard the decoder runs: the source's, or as IFORM chooses. */
static int
bt_is_50hz(const bt848_t *dev)
{
    const int fmt = R8(0x004) & 0x07;

    if (fmt == 0)
        return video_input_is_50hz();

    return (fmt == 3) || (fmt == 5) || (fmt == 6) || (fmt == 7);
}

static double
bt_field_period(const bt848_t *dev)
{
    return video_input_field_period(bt_is_50hz(dev));
}

typedef struct bt_geo_t {
    int hactive;
    int hdelay;
    int hscale;
    int vactive;
    int vdelay;
    int vscale;
    int control;
    int fmt;
} bt_geo_t;

static void
bt_geometry(const bt848_t *dev, int odd, bt_geo_t *g)
{
    const int o    = odd ? 0x80 : 0x00;
    const int crop = R8(0x00c + o);

    g->hactive = R8(0x01c + o) | ((crop & 0x03) << 8);
    g->hdelay  = R8(0x018 + o) | ((crop & 0x0c) << 6);
    g->vactive = R8(0x014 + o) | ((crop & 0x30) << 4);
    /* VDELAY's addresses are the other field's (the data sheets' note) */
    g->vdelay  = R8(0x090 - o) | ((R8(0x08c - o) & 0xc0) << 2);
    g->hscale  = (R8(0x020 + o) << 8) | R8(0x024 + o);
    g->vscale  = ((R8(0x04c + o) & 0x1f) << 8) | R8(0x050 + o);
    g->control = R8(0x02c + o);
    g->fmt     = odd ? (R8(0x0d4) >> 4) : (R8(0x0d4) & 0x0f);
}

static int
bt_fmt_planar(int fmt)
{
    return (fmt == 0x8) || (fmt == 0x9);
}

/* Bytes per line of plane p in format fmt. */
static int
bt_fmt_len(int fmt, int w, int p)
{
    switch (fmt) {
        case 0x0: /* RGB32 */
            return p ? 0 : (w * 4);
        case 0x1: /* RGB24 */
            return p ? 0 : (w * 3);
        case 0x2: /* RGB16 */
        case 0x3: /* RGB15 */
        case 0x4: /* YUY2 */
            return p ? 0 : (w * 2);
        case 0x5: /* BtYUV 4:1:1, 12 bytes per 8 pixels */
            return p ? 0 : ((w * 3) / 2);
        case 0x6: /* Y8 */
        case 0x7: /* RGB8 */
            return p ? 0 : w;
        case 0x8: /* YCrCb 4:2:2 planar */
            return p ? (w / 2) : w;
        case 0x9: /* YCrCb 4:1:1 planar */
            return p ? (w / 4) : w;
        case 0xe: /* raw 8x data */
            return p ? 0 : (w * 2);
        default:
            return p ? 0 : (w * 2);
    }
}

typedef struct bt_pix_t {
    int contrast; /* 216 = 100% */
    int bright;
    int sat_u;    /* 254 = 100% */
    int sat_v;    /* 180 = 100% */
    int hue_cos;  /* 1.14 */
    int hue_sin;
    int full;     /* OFORM RANGE */
    int core;
    int gamma;    /* gamma removal: 0 off, 1 NTSC (2.2), 2 PAL (2.8) */
    int cbsense;
} bt_pix_t;

static inline int
bt_clamp(int v, int lo, int hi)
{
    return (v < lo) ? lo : ((v > hi) ? hi : v);
}

/* One pixel through the decoder's adjustments: luma in 0-219 steps above
   black (yl), chroma about 0. */
static inline void
bt_adjust(const bt_pix_t *p, int y, int u, int v, int *yl, int *cb, int *cr)
{
    int l = ((y - 16) * p->contrast) / 216 + p->bright;
    int a = u - 128;
    int b = v - 128;

    if ((p->core > 0) && (l < p->core))
        l = 0;
    *yl = l;
    a   = (a * p->sat_u) / 254;
    b   = (b * p->sat_v) / 180;
    *cb = (a * p->hue_cos - b * p->hue_sin) >> 14;
    *cr = (a * p->hue_sin + b * p->hue_cos) >> 14;
}

static inline void
bt_rgb(const bt848_t *dev, const bt_pix_t *p, int yl, int cb, int cr, int *r, int *g, int *b)
{
    const int y = yl * 1192;

    *r = bt_clamp((y + cr * 1634 + 512) >> 10, 0, 255);
    *g = bt_clamp((y - cb * 401 - cr * 833 + 512) >> 10, 0, 255);
    *b = bt_clamp((y + cb * 2065 + 512) >> 10, 0, 255);
    if (p->gamma) {
        *r = dev->gamma[p->gamma - 1][*r];
        *g = dev->gamma[p->gamma - 1][*g];
        *b = dev->gamma[p->gamma - 1][*b];
    }
}

static inline uint8_t
bt_out_y(const bt_pix_t *p, int yl)
{
    return p->full ? bt_clamp((yl * 255) / 219, 0, 255) : bt_clamp(yl + 16, 16, 253);
}

static inline uint8_t
bt_out_c(int c)
{
    return bt_clamp(c + 128, 2, 253);
}

/* Converts one source line (720 YUYV pixels) into the field's format. */
static void
bt_convert_line(bt848_t *dev, const bt_pix_t *p, const int *xmap, int w, int fmt,
                const uint8_t *src, uint8_t *out0, uint8_t *out1, uint8_t *out2)
{
    for (int k = 0; k < w; k++) {
        const int x = xmap[k];
        int       yl;
        int       cb;
        int       cr;
        int       r;
        int       g;
        int       b;
        uint16_t  v16;

        if (x < 0)
            bt_adjust(p, 16, 128, 128, &yl, &cb, &cr);
        else
            bt_adjust(p, src[x * 2], src[(x & ~1) * 2 + 1], src[(x & ~1) * 2 + 3], &yl, &cb, &cr);
        if (p->cbsense) {
            const int t = cb;
            cb          = cr;
            cr          = t;
        }

        switch (fmt) {
            case 0x0:
                bt_rgb(dev, p, yl, cb, cr, &r, &g, &b);
                out0[k * 4]     = b;
                out0[k * 4 + 1] = g;
                out0[k * 4 + 2] = r;
                out0[k * 4 + 3] = 0;
                break;
            case 0x1:
                bt_rgb(dev, p, yl, cb, cr, &r, &g, &b);
                out0[k * 3]     = b;
                out0[k * 3 + 1] = g;
                out0[k * 3 + 2] = r;
                break;
            case 0x2:
                bt_rgb(dev, p, yl, cb, cr, &r, &g, &b);
                v16             = ((r >> 3) << 11) | ((g >> 2) << 5) | (b >> 3);
                out0[k * 2]     = v16 & 0xff;
                out0[k * 2 + 1] = v16 >> 8;
                break;
            case 0x3:
                bt_rgb(dev, p, yl, cb, cr, &r, &g, &b);
                v16             = ((r >> 3) << 10) | ((g >> 3) << 5) | (b >> 3);
                out0[k * 2]     = v16 & 0xff;
                out0[k * 2 + 1] = v16 >> 8;
                break;
            case 0x5:
                /* BtYUV: U0 Y0 V0 Y1 U4 Y2 V4 Y3 Y4 Y5 Y6 Y7 */
                {
                    uint8_t  *o = out0 + (k / 8) * 12;
                    const int i = k & 7;

                    if (i < 4)
                        o[i * 2 + 1] = bt_out_y(p, yl);
                    else
                        o[8 + (i - 4)] = bt_out_y(p, yl);
                    if (i == 0) {
                        o[0] = bt_out_c(cb);
                        o[2] = bt_out_c(cr);
                    } else if (i == 4) {
                        o[4] = bt_out_c(cb);
                        o[6] = bt_out_c(cr);
                    }
                }
                break;
            case 0x6:
                out0[k] = bt_out_y(p, yl);
                break;
            case 0x7:
                bt_rgb(dev, p, yl, cb, cr, &r, &g, &b);
                out0[k] = (r & 0xe0) | ((g >> 3) & 0x1c) | (b >> 6);
                break;
            case 0x8:
                out0[k] = bt_out_y(p, yl);
                if (!(k & 1)) {
                    out1[k >> 1] = bt_out_c(cb);
                    out2[k >> 1] = bt_out_c(cr);
                }
                break;
            case 0x9:
                out0[k] = bt_out_y(p, yl);
                if (!(k & 3)) {
                    out1[k >> 2] = bt_out_c(cb);
                    out2[k >> 2] = bt_out_c(cr);
                }
                break;
            case 0xe:
                /* raw samples, two per pixel: the luma */
                out0[k * 2] = out0[k * 2 + 1] = bt_clamp(yl + 60, 0, 255);
                break;
            case 0x4:
            default:
                out0[k * 2] = bt_out_y(p, yl);
                out0[k * 2 + 1] = bt_out_c((k & 1) ? cr : cb);
                break;
        }
    }
}

static void
bt_swap(uint8_t *buf, int len, int bswap, int wswap)
{
    for (int i = 0; (i + 3) < len; i += 4) {
        uint8_t t;

        if (bswap) {
            t          = buf[i];
            buf[i]     = buf[i + 1];
            buf[i + 1] = t;
            t          = buf[i + 2];
            buf[i + 2] = buf[i + 3];
            buf[i + 3] = t;
        }
        if (wswap) {
            t          = buf[i];
            buf[i]     = buf[i + 2];
            buf[i + 2] = t;
            t          = buf[i + 1];
            buf[i + 1] = buf[i + 3];
            buf[i + 3] = t;
        }
    }
}

/* Decimation (TDEC): is this field dropped? */
static int
bt_decimate(bt848_t *dev, int odd)
{
    const uint8_t tdec = R8(0x008);
    const int     rat  = tdec & 0x3f;
    const int     base = bt_is_50hz(dev) ? 50 : 60;

    if (!rat)
        return 0;

    if (tdec & 0x80) {
        /* fields */
        dev->dec_acc += rat;
        if (dev->dec_acc >= base) {
            dev->dec_acc -= base;
            return 1;
        }
        return 0;
    }

    /* frames: decided at the frame's first (odd) field */
    if (odd) {
        dev->dec_acc += rat;
        dev->dec_drop = 0;
        if (dev->dec_acc >= base) {
            dev->dec_acc -= base;
            dev->dec_drop = 1;
        }
    }
    return dev->dec_drop;
}

static uint32_t
bt_noise_rng(bt848_t *dev)
{
    uint32_t x = dev->noise_rng;

    if (!x)
        x = 0x13579bdfu;
    x ^= x << 13;
    x ^= x >> 17;
    x ^= x << 5;
    dev->noise_rng = x;
    return x;
}

/* Untuned RF static: 2-pixel YUYV snow with a drifting horizontal hum bar. */
static void
bt_fill_snow_line(bt848_t *dev, uint8_t *dst, unsigned line_y, unsigned field_h)
{
    video_input_fill_snow_line(&dev->noise_rng, dst, VIDEO_INPUT_RAW_WIDTH,
                               line_y, field_h, dev->snow_bar_y, 9u, true);
}

/* Lock-in disturbance on a live YUYV line: sync bar, horizontal AFC jitter,
   chroma pull-in, and decaying snow (matching the Voodoo3 TV decoder). */
static void
bt_apply_trouble_line(bt848_t *dev, uint8_t *line, unsigned sev_q8, bool sync_band)
{
    const unsigned pairs = VIDEO_INPUT_RAW_WIDTH / 2u;

    if (sync_band) {
        for (unsigned p = 0; p < pairs; p++) {
            const uint32_t r = bt_noise_rng(dev);

            line[p * 4u + 0] = (uint8_t) (18u + (r & 0x0fu));
            line[p * 4u + 1] = 0x80u;
            line[p * 4u + 2] = (uint8_t) (18u + ((r >> 8) & 0x0fu));
            line[p * 4u + 3] = 0x80u;
        }
        return;
    }

    const unsigned snow_q8    = (sev_q8 * sev_q8) >> 8;
    const unsigned chroma_q8  = (sev_q8 > 100u) ? (256u - ((sev_q8 - 100u) * 256u) / 156u) : 256u;
    const int      max_jitter = (int) ((sev_q8 * 8u) >> 8);
    int            x_shift    = 0;
    uint8_t        orig[VIDEO_INPUT_RAW_WIDTH * 2];

    if (max_jitter > 0) {
        const uint32_t r = bt_noise_rng(dev);

        x_shift = (int) (r % (unsigned) (max_jitter * 2 + 1)) - max_jitter;
    }
    const uint8_t *base = x_shift ? orig : line;
    if (x_shift)
        memcpy(orig, line, sizeof(orig));

    for (unsigned p = 0; p < pairs; p++) {
        int src_p = (int) p + x_shift;
        if (src_p < 0)
            src_p += (int) pairs;
        else if (src_p >= (int) pairs)
            src_p -= (int) pairs;

        const uint8_t *sp = base + (size_t) src_p * 4u;
        int            y0 = sp[0];
        int            u  = 128 + ((((int) sp[1] - 128) * (int) chroma_q8) >> 8);
        int            y1 = sp[2];
        int            v  = 128 + ((((int) sp[3] - 128) * (int) chroma_q8) >> 8);

        if (snow_q8 > 8u) {
            const uint32_t r = bt_noise_rng(dev);

            if ((r & 0xffu) < snow_q8) {
                const int n0 = 36 + (int) ((r >> 8) & 0xbfu);
                const int n1 = 36 + (int) ((r >> 16) & 0xbfu);

                y0 = ((y0 * (int) (256u - snow_q8)) + (n0 * (int) snow_q8)) >> 8;
                y1 = ((y1 * (int) (256u - snow_q8)) + (n1 * (int) snow_q8)) >> 8;
                u  = ((u * (int) (256u - snow_q8)) + (128 * (int) snow_q8)) >> 8;
                v  = ((v * (int) (256u - snow_q8)) + (128 * (int) snow_q8)) >> 8;
            }
        }

        line[p * 4u + 0] = (uint8_t) y0;
        line[p * 4u + 1] = (uint8_t) u;
        line[p * 4u + 2] = (uint8_t) y1;
        line[p * 4u + 3] = (uint8_t) v;
    }
}

/* The field just decoded goes into the FIFO and to the program. */
static void
bt_capture_field(bt848_t *dev, int odd)
{
    bt_risc_t     *r     = &dev->video;
    const uint8_t  cap   = R8(0x0dc);
    const int      img   = cap & (odd ? 0x02 : 0x01);
    const int      vbi   = cap & (odd ? 0x08 : 0x04);
    const int      pal   = bt_is_50hz(dev);
    const uint8_t  cctl  = R8(0x0d8);
    const int      bswap = cctl & (odd ? 0x02 : 0x01);
    const int      wswap = cctl & (odd ? 0x08 : 0x04);
    bt_geo_t       g;
    bt_pix_t       p;
    double         hue;
    int            n_in;
    int            n_out;
    int            sr;

    if (!(r->dma_ctl & DMA_FIFO_ENABLE) || (!img && !vbi))
        return;
    if (bt_decimate(dev, odd))
        return;

    bt_geometry(dev, odd, &g);

    /* VBI line capture: raw samples of the lines before the picture */
    if (vbi) {
        const int pkt   = R8(0x0e0) | ((R8(0x0e4) & 0x01) << 8);
        const int lines = g.vdelay >> 1;

        bt_q_mark(r, ST_FM1);
        for (int l = 0; (l < lines) && pkt; l++) {
            uint8_t *b = bt_q_line(r, pkt * 4, 0, 0);

            if (b)
                memset(b, 0x3c, pkt * 4);
        }
    }

    if (img && g.hactive) {
        const int planar = bt_fmt_planar(g.fmt);
        const int hd_nom = pal ? 186 : 135;
        const int ha_nom = pal ? 922 : 754;
        const int vd_nom = pal ? 0x20 : 0x1a; /* the drivers' usual VDELAY */

        p.contrast = R8(0x030) | ((g.control & 0x04) << 6);
        p.sat_u    = R8(0x034) | ((g.control & 0x02) << 7);
        p.sat_v    = R8(0x038) | ((g.control & 0x01) << 8);
        p.bright   = (int8_t) R8(0x028);
        hue        = -((int8_t) R8(0x03c)) * (90.0 / 128.0) * (M_PI / 180.0);
        p.hue_cos  = (int) (cos(hue) * 16384.0);
        p.hue_sin  = (int) (sin(hue) * 16384.0);
        p.full     = !!(R8(0x048) & 0x80);
        p.core     = (R8(0x048) & 0x60) ? (4 << ((R8(0x048) >> 5) & 3)) : 0;
        p.gamma    = (cctl & 0x10) ? 0 : (pal ? 2 : 1);
        p.cbsense  = !!(g.control & 0x10);
        if ((g.fmt >= 0x4) && (g.fmt != 0x7))
            p.gamma = 0; /* gamma removal is for the RGB formats */

        int xmap[1024]; /* HACTIVE is 10 bits. */
        for (int k = 0; k < g.hactive; k++) {
            const int64_t clk = ((int64_t) (g.hdelay + k) * (4096 + g.hscale)) / 4096;
            const int     x   = (int) (((clk - hd_nom) * 720) / ha_nom);

            xmap[k] = ((x < 0) || (x >= 720)) ? -1 : x;
        }

        /* VACTIVE lines per frame, half of them per field, VSCALE's ratio */
        sr    = (0x2000 - g.vscale) & 0x1fff;
        n_in  = g.vactive >> 1;
        n_out = (n_in * 512 + (512 + sr) - 1) / (512 + sr);
        uint8_t        source_line[VIDEO_INPUT_RAW_WIDTH * 2];
        const uint8_t  mux      = (R8(0x004) >> 5) & 3;
        const bool     rf_mode  = (mux == BT_TUNER_MUX);
        const uint32_t tune_gen = philips_tuner_tune_generation(dev->tuner);
        const unsigned field_h  = pal ? (VIDEO_INPUT_PAL_HEIGHT / 2u) : (VIDEO_INPUT_NTSC_HEIGHT / 2u);

        if (!dev->had_capture) {
            dev->had_capture = 1;
            dev->last_mux    = mux;
            if (tune_gen != dev->last_tune_gen) {
                dev->last_tune_gen  = tune_gen;
                dev->trouble_total  = 18;
                dev->trouble_fields = 18;
            }
        } else if (tune_gen != dev->last_tune_gen || mux != dev->last_mux) {
            dev->last_tune_gen  = tune_gen;
            dev->last_mux       = mux;
            dev->trouble_total  = 18;
            dev->trouble_fields = 18;
        }

        const unsigned total   = dev->trouble_total ? dev->trouble_total : 1u;
        const unsigned rem     = dev->trouble_fields;
        const unsigned sev_q8  = rem ? (rem * 256u) / total : 0u;
        const unsigned roll_y  = (sev_q8 > 24u) ? ((field_h * sev_q8) / 512u) : 0u;
        const bool     has_sig = dev->input.frame.has_signal && dev->input.frame.data != NULL;
        const int      src_h   = (has_sig && dev->input.frame.height >= 2) ? (int) (dev->input.frame.height / 2) : 0;

        dev->snow_bar_y = (uint16_t) ((dev->snow_bar_y + 4u) % field_h);

        bt_q_mark(r, planar ? ST_FM3 : ST_FM1);
        for (int j = 0; j < n_out; j++) {
            const int      l0     = bt_fmt_len(g.fmt, g.hactive, 0);
            const int      l1     = bt_fmt_len(g.fmt, g.hactive, 1);
            const int      sl     = ((g.vdelay - vd_nom) >> 1) + (j * (512 + sr)) / 512;
            const unsigned line_y = (unsigned) j % field_h;
            const uint8_t *src    = dev->black;
            uint8_t       *b;

            if (cctl & 0x40) {
                src = dev->bars;
            } else if (!has_sig) {
                if (rf_mode) {
                    bt_fill_snow_line(dev, source_line, line_y, field_h);
                    src = source_line;
                } else if (sev_q8 > 64u && ((line_y + field_h - dev->snow_bar_y) % field_h) < 5u) {
                    for (unsigned p = 0; p < (VIDEO_INPUT_RAW_WIDTH / 2u); p++) {
                        source_line[p * 4u + 0] = 0x18u;
                        source_line[p * 4u + 1] = 0x80u;
                        source_line[p * 4u + 2] = 0x18u;
                        source_line[p * 4u + 3] = 0x80u;
                    }
                    src = source_line;
                }
            } else if (sl >= 0) {
                const int fetch_sl = (rem && src_h > 0) ? ((sl + (int) roll_y) % src_h) : sl;

                if (video_input_field_yuyv_line(&dev->input, (unsigned) fetch_sl, source_line, VIDEO_INPUT_RAW_WIDTH)) {
                    if (rem) {
                        const unsigned rolled_y  = ((unsigned) sl + roll_y) % field_h;
                        const bool     sync_band = (sev_q8 > 64u) && (rolled_y < 5u);

                        bt_apply_trouble_line(dev, source_line, sev_q8, sync_band);
                    }
                    src = source_line;
                }
            }

            b = bt_q_line(r, l0, l1, l1);
            if (!b)
                break;
            bt_convert_line(dev, &p, xmap, g.hactive, g.fmt, src, b, b + l0, b + l0 + l1);
            if (bswap || wswap) {
                bt_swap(b, l0, bswap, wswap);
                bt_swap(b + l0, l1, bswap, wswap);
                bt_swap(b + l0 + l1, l1, bswap, wswap);
            }
        }
        if (dev->trouble_fields > 0)
            dev->trouble_fields--;
    }

    r->field_open = 1;
    bt_risc_feed(r);
}

/* Vertical blanking: the lines after a field's active video before FIELD
   changes (and the next field's VRESET). */
static double
bt_vblank_period(const bt848_t *dev)
{
    return bt_is_50hz(dev) ? (25 * 64.0) : (21 * 63.556);
}

/* Two phases a field: at the end of its active video the field goes into the
   FIFO and to the program (FIELD still says this field, as the ISR reading
   it then would see); a blanking interval later the next field begins, and
   VRO/VRE go into the FIFO with FIELD's edge (Table 9). Until then the
   program waits at its SYNC: Linux's bttv takes the interrupt at the end of
   a frame and links the next buffer in that time, and drops the frame if the
   program is already in a buffer again. */
static void
bt_field_timer(void *priv)
{
    bt848_t  *dev = (bt848_t *) priv;
    const int odd = !dev->field;

    if (!dev->blanking) {
        /* the field's active video ends */
        dev->blanking = 1;
        timer_on_auto(&dev->field_timer, bt_vblank_period(dev));
        if (!(R8(0x068) & 0x08)) { /* CLK_SLEEP stops the decoder */
            dev->input.odd = odd;
            video_input_consumer_acquire_frame(dev->input.consumer, odd, &dev->input.frame);
            dev->input.frame.has_signal &= bt_video_input_enabled(dev);
            bt_capture_field(dev, odd);
        }
        bt_update_irq(dev);
        return;
    }

    /* the next one */
    dev->blanking = 0;
    timer_on_auto(&dev->field_timer, bt_field_period(dev) - bt_vblank_period(dev));
    dev->field = !dev->field;
    if (dev->video.field_open) {
        dev->video.field_open = 0;
        bt_q_mark(&dev->video, odd ? ST_VRO : ST_VRE);
        bt_risc_feed(&dev->video);
    }
    if (R8(0x0dc) & 0x0f)
        R8(0x0e8)++;
    dev->video.int_stat |= INT_VSYNC | INT_HSYNC;
    bt_update_irq(dev);
}

/* --- I2C ---------------------------------------------------------------- */

static int
bt_i2c_hw_mode(const bt848_t *dev, uint32_t val)
{
    if (bt_is878(dev))
        return !!(val & 0x80);

    return (val & 0xf0) != 0; /* I2CDIV: 0 is software mode */
}

static void
bt_i2c_done(void *priv)
{
    bt848_t *dev = (bt848_t *) priv;

    dev->i2c_busy = 0;
    dev->video.int_stat |= INT_I2CDONE;
    bt_update_irq(dev);
}

static void
bt_i2c_write(bt848_t *dev, uint32_t val)
{
    void     *bus = i2c_gpio_get_bus(dev->i2c_gpio);
    const int nostart = bt_is878(dev) && (val & 0x10);
    const int nostop  = bt_is878(dev) && (val & 0x20);
    int       bytes   = 0;
    int       ack     = 1;
    uint8_t   db0     = val >> 24;
    uint8_t   db1     = (val >> 16) & 0xff;
    uint8_t   db2     = (val >> 8) & 0xff;
    int       rw;

    dev->i2c = val;

    if (!bt_i2c_hw_mode(dev, val)) {
        i2c_gpio_set(dev->i2c_gpio, !!(val & 0x02), !!(val & 0x01));
        return;
    }

    /* hardware mode: the transaction, then I2CDONE (and RACK) */
    if (nostart)
        rw = dev->i2c_rw;
    else {
        rw            = db0 & 1;
        dev->i2c_rw   = rw;
        dev->i2c_addr = db0 >> 1;
        ack           = i2c_start(bus, dev->i2c_addr, rw);
        bytes++;
    }
    if (rw) {
        if (ack) {
            db2 = i2c_read(bus, dev->i2c_addr);
            bytes++;
        }
    } else if (nostart) {
        ack = i2c_write(bus, dev->i2c_addr, db0);
        bytes++;
    } else {
        if (ack) {
            ack = i2c_write(bus, dev->i2c_addr, db1);
            bytes++;
        }
        if (ack && (val & 0x04)) {
            ack = i2c_write(bus, dev->i2c_addr, db2);
            bytes++;
        }
    }
    if (!nostop)
        i2c_stop(bus, dev->i2c_addr);

    dev->i2c     = (dev->i2c & ~0x0000ff00) | ((uint32_t) db2 << 8);
    dev->i2c_ack = ack;
    dev->video.int_stat &= ~INT_I2CDONE;
    dev->i2c_busy = 1;
    /* 9 bits a byte, at 99.2 or 396.8 kHz */
    timer_on_auto(&dev->i2c_timer, (bytes * 9 + 2) * ((bt_is878(dev) && (val & 0x40)) ? 2.52 : 10.08));
    bt848_log("Bt848: I2C %s %02X %02X %02X ack %i\n", rw ? "read" : "write", db0, db1, db2, ack);
}

static uint32_t
bt_i2c_read(bt848_t *dev)
{
    uint32_t ret = dev->i2c & 0xfffffffc;

    ret |= i2c_gpio_get_scl(dev->i2c_gpio) ? 0x02 : 0x00;
    ret |= i2c_gpio_get_sda(dev->i2c_gpio) ? 0x01 : 0x00;

    return ret;
}

/* --- The 878A's audio packetizer (function 1) --------------------------- */

/* A/D samples per second; 0 when the A/D path is not the one selected. */
static double
bt_audio_rate(const bt848_t *dev)
{
    const uint32_t ctl = dev->audio.dma_ctl;
    int            sdr = (ctl >> 8) & 0x0f;
    double         rate;

    /* only the A/D path: the digital audio input has no clock */
    if (((ctl >> 6) & 0x03) != 0x00)
        return 0.0;
    if (sdr < 4)
        sdr = 4;
    rate = 1792000.0 / sdr;
    if (ctl & DMA_DA_ES2)
        rate /= 2.0;

    return rate;
}

/* n samples of the A/D, appended to the packet buffer */
static void
bt_audio_digitize(bt848_t *dev, uint32_t n, double rate)
{
    const uint32_t ctl   = dev->audio.dma_ctl;
    const int      bytes = (ctl & DMA_DA_SBR) ? 1 : 2;
    const bool     adc   = !(ctl & DMA_A_PWRDN) && ((ctl >> DMA_A_SEL_SHIFT) & 0x03) == 0;
    /* The audio multiplexer gives the radio to the audio out, not the A/D. */
    const bool     live  = !philips_tuner_radio_receiver(dev->tuner) && bt_video_input_enabled(dev);
    int16_t        in[256 * 2];

    /* The n samples are the last n sample periods' worth of input. */
    const double   period_us = 1000000.0 / rate;
    while (n) {
        const uint32_t chunk = (n > 256) ? 256 : n;
        const int64_t  lead  = -(int64_t) (n * period_us + 0.5);
        uint8_t       *out;

        if ((dev->audio_buf_len + chunk * bytes) > BT_AUDIO_BUF)
            return; /* overflowed: the rest is lost */
        out = &dev->audio_buf[dev->audio_buf_len];
        const size_t got = adc ? video_input_consumer_audio_read(dev->input.consumer, &dev->adc_in, in, chunk,
                                                                 (uint32_t) (rate + 0.5), lead) : 0;
        if (!got || !live)
            memset(in, 0, chunk * 2 * sizeof(int16_t));
        for (uint32_t i = 0; i < chunk; i++) {
            const int16_t m = (int16_t) (((int32_t) in[i * 2] + in[i * 2 + 1]) / 2);

            if (bytes == 1)
                *out++ = (uint8_t) (m >> 8);
            else {
                *out++ = (uint8_t) (m & 0xff);
                *out++ = (uint8_t) (m >> 8);
            }
        }
        dev->audio_buf_len += chunk * bytes;
        n -= chunk;
    }
}

static void
bt_audio_timer(void *priv)
{
    bt848_t       *dev = (bt848_t *) priv;
    bt_risc_t     *r   = &dev->audio;
    const uint32_t alp = dev->audio_lens & 0xfff;
    const uint32_t afp = (dev->audio_lens >> 16) & 0xff;
    uint32_t       n;
    uint32_t       used = 0;
    double         rate;

    timer_on_auto(&dev->audio_timer, 1000.0);

    if (!dev->audio_running || !alp || !afp)
        return;
    rate = bt_audio_rate(dev);
    if (rate <= 0.0)
        return;

    dev->audio_samples += rate / 1000.0;
    n = (uint32_t) dev->audio_samples;
    dev->audio_samples -= n;
    bt_audio_digitize(dev, n, rate);

    /* a field: FM1, AFP_LEN lines of ALP_LEN bytes, VRO */
    while (((dev->audio_buf_len - used) >= alp) && (r->qcount < (BT_QUEUE - 4))) {
        uint8_t *buf;

        if (!dev->audio_pkt)
            bt_q_mark(r, ST_FM1);
        buf = bt_q_line(r, alp, 0, 0);
        if (buf)
            memcpy(buf, &dev->audio_buf[used], alp);
        used += alp;
        if (++dev->audio_pkt >= afp) {
            bt_q_mark(r, ST_VRO);
            dev->audio_pkt = 0;
        }
    }
    if ((dev->audio_buf_len - used) >= alp)
        used = dev->audio_buf_len; /* the FIFO overflowed */
    memmove(dev->audio_buf, &dev->audio_buf[used], dev->audio_buf_len - used);
    dev->audio_buf_len -= used;
    bt_risc_feed(r);
    bt_update_irq(dev);
}

/* The audio out, cabled to the sound cards' line in. While the tuner is in
   FM mode it carries the radio station the tuner receives. */
static void
bt_line_out_mix(int16_t *buffer, int frames, int rate, void *priv)
{
    bt848_t *dev = (bt848_t *) priv;
    int16_t  in[256 * 2];

    if ((frames <= 0) || (rate <= 0) || (dev->pci_slot == PCI_CARD_INVALID))
        return;
    fm_radio_receiver_t *rx   = philips_tuner_radio_receiver(dev->tuner);
    const bool           live = rx || bt_video_input_enabled(dev);
    for (int done = 0; done < frames;) {
        const int n = ((frames - done) > 256) ? 256 : (frames - done);

        if (rx)
            fm_radio_receiver_read(rx, in, (size_t) n, (uint32_t) rate);
        else {
            /* heard when the sound core plays this part of its line-in block */
            const int64_t lead = sound_in_line_lead_us() + ((int64_t) done * 1000000) / rate;

            if (!video_input_consumer_audio_read(dev->input.consumer, &dev->line_in, in, n, (uint32_t) rate, lead))
                return;
        }
        if (live) {
            for (int i = 0; i < n * 2; i++) {
                const int32_t m = buffer[done * 2 + i] + in[i];

                buffer[done * 2 + i] = (int16_t) ((m > 32767) ? 32767 : ((m < -32768) ? -32768 : m));
            }
        }
        done += n;
    }
}

/* --- Registers ----------------------------------------------------------- */

/* The GPIO inputs: GPIO[15:10] strapped with the tuner ID of the Pinnacle
   and miro boards, which their drivers read with the pins as inputs (the
   Pinnacle Studio PCTV drivers; bttv's miro_pinnacle_gpio). The ID picks
   the tuner's I2C address, band switching and IF, and among the FM tuners
   at C2h with Philips band switching are 17, for a 38.9 MHz IF, and 19, an
   FM1236 at 45.75 MHz: the board's tuner for the VM's video standard.
   GPIO 5 is the radio strap: tied to ground on a board with the FM radio,
   so that it reads low even when driven high (Pinnacle PCTVHW.DLL
   pctvReadRadioCode drives it high and reads it back; bttv reads it as an
   input), and pulled up otherwise. The other inputs read zero. */
static uint32_t
bt_gpio_strap(const bt848_t *dev)
{
    const uint32_t radio = dev->fm_radio ? 0x00 : 0x20;

    /* AVerMedia boards keep the tuner type in the EEPROM: nothing is
       strapped (GPIO 16, the remote control's key down, stays low) */
    if (dev->board == BT_BOARD_AVERTV)
        return 0;

    switch (video_input_standard) {
        case VIDEO_INPUT_NTSC_M:
        case VIDEO_INPUT_NTSC_M_JP:
        case VIDEO_INPUT_NTSC_KR:
        case VIDEO_INPUT_PAL_M:
        case VIDEO_INPUT_PAL_N:
        case VIDEO_INPUT_PAL_NC:
            return (19 << 10) | radio;
        default:
            return (17 << 10) | radio;
    }
}

static uint32_t
bt_gpio_read(const bt848_t *dev)
{
    uint32_t ret = (dev->gpio_out & dev->gpio_oe) | (bt_gpio_strap(dev) & ~dev->gpio_oe);

    /* the grounded radio strap wins over the pin's output (Pinnacle) */
    if (dev->fm_radio && (dev->board != BT_BOARD_AVERTV))
        ret &= ~0x20;
    return ret & 0x00ffffff;
}

static uint32_t
bt_video_read(bt848_t *dev, uint32_t addr)
{
    addr &= 0xffc;

    if (addr < 0x100) {
        switch (addr) {
            case 0x000:
                {
                    uint8_t ret = R8(0x000) & 0x03;

                    if (bt_video_input_enabled(dev) && video_input_consumer_has_signal(dev->input.consumer))
                        ret |= 0xc0 | (video_input_is_50hz() ? 0x10 : 0x00);
                    if (dev->field)
                        ret |= 0x20;
                    if (((R8(0x004) >> 3) & 0x03) == 0x02)
                        ret |= 0x08;
                    return ret;
                }
            case 0x054:
                return 0x01;
            case 0x07c:
                return 0x00;
            default:
                return R8(addr);
        }
    }

    switch (addr) {
        case 0x100:
            {
                uint32_t ret = bt_risc_int_stat(&dev->video);

                if (dev->field)
                    ret |= INT_FIELD;
                if (dev->i2c_ack)
                    ret |= INT_RACK;
                return ret;
            }
        case 0x104:
            return dev->video.int_mask;
        case 0x10c:
            return dev->video.dma_ctl;
        case 0x110:
            return bt_i2c_read(dev);
        case 0x114:
            return dev->video.start;
        case 0x118:
            return dev->gpio_oe;
        case 0x11c:
            return dev->gpio_inp;
        case 0x120:
            return dev->video.pc;
        default:
            break;
    }
    if ((addr >= 0x200) && (addr < 0x300))
        return bt_gpio_read(dev);

    return 0;
}

static void
bt_video_write(bt848_t *dev, uint32_t addr, uint32_t val, uint32_t mask)
{
    addr &= 0xffc;

    if (addr < 0x100) {
        if (!(mask & 0xff))
            return;
        val &= 0xff;
        switch (addr) {
            case 0x000:
                /* COF and LOF clear when written */
                R8(0x000) = 0;
                break;
            case 0x008:
                R8(0x008)    = val;
                dev->dec_acc = 0;
                break;
            case 0x054:
                break;
            case 0x07c:
                bt_decoder_reset(dev);
                break;
            case 0x0e8:
                R8(0x0e8) = 0;
                break;
            default:
                R8(addr) = val;
                break;
        }
        return;
    }

    switch (addr) {
        case 0x100:
            dev->video.int_stat &= ~(val & mask & 0x00ffffff);
            break;
        case 0x104:
            dev->video.int_mask = ((dev->video.int_mask & ~mask) | (val & mask)) & 0x00ffffff;
            break;
        case 0x10c:
            bt_risc_dma_ctl(&dev->video, ((dev->video.dma_ctl & ~mask) | (val & mask)) & 0xffff);
            break;
        case 0x110:
            bt_i2c_write(dev, (dev->i2c & ~mask) | (val & mask));
            break;
        case 0x114:
            dev->video.start = (dev->video.start & ~mask) | (val & mask);
            break;
        case 0x118:
            dev->gpio_oe = ((dev->gpio_oe & ~mask) | (val & mask)) & 0x00ffffff;
            break;
        case 0x11c:
            dev->gpio_inp = ((dev->gpio_inp & ~mask) | (val & mask)) & 0x00ffffff;
            break;
        default:
            if ((addr >= 0x200) && (addr < 0x300))
                dev->gpio_out = ((dev->gpio_out & ~mask) | (val & mask)) & 0x00ffffff;
            break;
    }
    bt_update_irq(dev);
}

static uint32_t
bt_audio_read(bt848_t *dev, uint32_t addr)
{
    switch (addr & 0xffc) {
        case 0x100:
            return bt_risc_int_stat(&dev->audio);
        case 0x104:
            return dev->audio.int_mask;
        case 0x10c:
            return dev->audio.dma_ctl;
        case 0x110:
            return dev->audio_lens;
        case 0x114:
            return dev->audio.start;
        case 0x120:
            return dev->audio.pc;
        default:
            return 0;
    }
}

static void
bt_audio_write(bt848_t *dev, uint32_t addr, uint32_t val, uint32_t mask)
{
    switch (addr & 0xffc) {
        case 0x100:
            dev->audio.int_stat &= ~(val & mask & 0x00ffffff);
            break;
        case 0x104:
            dev->audio.int_mask = ((dev->audio.int_mask & ~mask) | (val & mask)) & 0x00ffffff;
            break;
        case 0x10c:
            {
                const uint32_t nv  = (dev->audio.dma_ctl & ~mask) | (val & mask);
                const int      run = (nv & DMA_ACAP_EN) && (nv & DMA_FIFO_ENABLE);

                bt_risc_dma_ctl(&dev->audio, nv);
                if (run && !dev->audio_running) {
                    /* capture starts with a field, from the source as it is now */
                    dev->audio_samples = 0.0;
                    dev->audio_pkt     = 0;
                    dev->audio_buf_len = 0;
                    video_input_audio_reader_reset(&dev->adc_in);
                }
                dev->audio_running = run;
            }
            break;
        case 0x110:
            dev->audio_lens = ((dev->audio_lens & ~mask) | (val & mask)) & 0x00ff0fff;
            break;
        case 0x114:
            dev->audio.start = (dev->audio.start & ~mask) | (val & mask);
            break;
        default:
            break;
    }
    bt_update_irq(dev);
}

static uint32_t
bt_mmio_readl_f(bt848_t *dev, int func, uint32_t addr)
{
    const uint32_t ret = func ? bt_audio_read(dev, addr) : bt_video_read(dev, addr);

    bt848_log("Bt848: %i read  %03X = %08X\n", func, addr & 0xfff, ret);
    return ret;
}

static void
bt_mmio_write_f(bt848_t *dev, int func, uint32_t addr, uint32_t val, uint32_t mask)
{
    bt848_log("Bt848: %i write %03X = %08X (%08X)\n", func, addr & 0xfff, val, mask);
    if (func)
        bt_audio_write(dev, addr, val, mask);
    else
        bt_video_write(dev, addr, val, mask);
}

#define BT_MMIO_HANDLERS(f)                                                        \
    static uint8_t bt_mmio##f##_readb(uint32_t addr, void *priv)                   \
    {                                                                              \
        return bt_mmio_readl_f((bt848_t *) priv, f, addr) >> ((addr & 3) << 3);    \
    }                                                                              \
    static uint16_t bt_mmio##f##_readw(uint32_t addr, void *priv)                  \
    {                                                                              \
        return bt_mmio_readl_f((bt848_t *) priv, f, addr) >> ((addr & 2) << 3);    \
    }                                                                              \
    static uint32_t bt_mmio##f##_readl(uint32_t addr, void *priv)                  \
    {                                                                              \
        return bt_mmio_readl_f((bt848_t *) priv, f, addr);                         \
    }                                                                              \
    static void bt_mmio##f##_writeb(uint32_t addr, uint8_t val, void *priv)        \
    {                                                                              \
        const int s = (addr & 3) << 3;                                             \
        bt_mmio_write_f((bt848_t *) priv, f, addr, (uint32_t) val << s, 0xffu << s); \
    }                                                                              \
    static void bt_mmio##f##_writew(uint32_t addr, uint16_t val, void *priv)       \
    {                                                                              \
        const int s = (addr & 2) << 3;                                             \
        bt_mmio_write_f((bt848_t *) priv, f, addr, (uint32_t) val << s, 0xffffu << s); \
    }                                                                              \
    static void bt_mmio##f##_writel(uint32_t addr, uint32_t val, void *priv)       \
    {                                                                              \
        bt_mmio_write_f((bt848_t *) priv, f, addr, val, 0xffffffffu);              \
    }

BT_MMIO_HANDLERS(0)
BT_MMIO_HANDLERS(1)

/* --- PCI configuration --------------------------------------------------- */

static void
bt_remap(bt848_t *dev, int func)
{
    const uint32_t base = ((uint32_t) dev->pci[func][0x11] << 8) | ((uint32_t) dev->pci[func][0x12] << 16) |
                          ((uint32_t) dev->pci[func][0x13] << 24);

    mem_mapping_disable(&dev->mmio[func]);
    if ((dev->pci[func][0x04] & 0x02) && (base & 0xfffff000))
        mem_mapping_set_addr(&dev->mmio[func], base & 0xfffff000, 0x1000);
}

static int
bt_funcs(const bt848_t *dev)
{
    return bt_is878(dev) ? 2 : 1;
}

static uint8_t
bt_pci_read(int func, int addr, UNUSED(int len), void *priv)
{
    bt848_t *dev = (bt848_t *) priv;

    if (func >= bt_funcs(dev))
        return 0xff;

    /* the 878A's VPD data: the EEPROM, a byte at a time */
    if (bt_is878(dev) && (addr >= 0x48) && (addr < 0x4c))
        return dev->eeprom_data[(dev->pci[0][0x46] + (addr & 3)) & 0xff];

    return dev->pci[func][addr & 0xff];
}

static void
bt_pci_write(int func, int addr, UNUSED(int len), uint8_t val, void *priv)
{
    bt848_t *dev = (bt848_t *) priv;
    uint8_t *p;

    if (func >= bt_funcs(dev))
        return;
    p = dev->pci[func];
    bt848_log("Bt848: PCI %i write %02X = %02X\n", func, addr, val);

    switch (addr) {
        case 0x04:
            p[0x04] = val & 0x46;
            bt_remap(dev, func);
            break;
        case 0x05:
            p[0x05] = val & 0x01;
            break;
        case 0x07:
            /* the status bits clear when written with 1 */
            p[0x07] &= ~(val & 0xf9);
            break;
        case 0x0d:
            p[0x0d] = val;
            break;
        case 0x11:
            p[0x11] = val & 0xf0;
            bt_remap(dev, func);
            break;
        case 0x12:
        case 0x13:
            p[addr] = val;
            bt_remap(dev, func);
            break;
        case 0x2c:
        case 0x2d:
        case 0x2e:
        case 0x2f:
            /* the 878A's subsystem IDs, writable while SVIDS_EN is set */
            if (bt_is878(dev) && (dev->pci[0][0x40] & 0x01))
                p[addr] = val;
            break;
        case 0x3c:
            p[0x3c] = val;
            break;
        case 0x40:
            if (bt_is878(dev)) {
                dev->pci[0][0x40] = val & 0x07;
                dev->pci[1][0x40] = val & 0x07;
            }
            break;
        case 0x46:
            if (bt_is878(dev))
                dev->pci[0][0x46] = dev->pci[1][0x46] = val;
            break;
        case 0x47:
            if (bt_is878(dev)) {
                /* VPD: the transfer is done at once; a write flags itself done (0) */
                if (val & 0x80) {
                    for (int i = 0; i < 4; i++)
                        dev->eeprom_data[(p[0x46] + i) & 0xff] = p[0x48 + i];
                    val &= 0x7f;
                } else
                    val |= 0x80;
                dev->pci[0][0x47] = dev->pci[1][0x47] = val;
            }
            break;
        case 0x48:
        case 0x49:
        case 0x4a:
        case 0x4b:
            if (bt_is878(dev))
                dev->pci[0][addr] = dev->pci[1][addr] = val;
            break;
        case 0x50:
            if (bt_is878(dev) && (((val & 0x03) == 0x00) || ((val & 0x03) == 0x03)))
                p[0x50] = val & 0x03;
            break;
        default:
            break;
    }
}

static void
bt_pci_init(bt848_t *dev)
{
    static const uint16_t ids[] = { 0x0350, 0x0350, 0x0351, 0x036e };
    static const uint8_t  revs[] = { 0x11, 0x12, 0x12, 0x11 };

    for (int f = 0; f < bt_funcs(dev); f++) {
        uint8_t *p = dev->pci[f];

        memset(p, 0, 256);
        p[0x00] = 0x9e;
        p[0x01] = 0x10;
        p[0x02] = (f ? 0x0878 : ids[dev->type]) & 0xff;
        p[0x03] = (f ? 0x0878 : ids[dev->type]) >> 8;
        p[0x06] = 0x80;          /* fast back-to-back capable */
        p[0x07] = 0x02;          /* medium DEVSEL */
        p[0x08] = revs[dev->type];
        p[0x0a] = f ? 0x80 : 0x00; /* multimedia video / other */
        p[0x0b] = 0x04;
        p[0x10] = 0x08;          /* 4 KB memory, prefetchable */
        p[0x3d] = 0x01;          /* INTA */
        p[0x3e] = f ? 0x04 : 0x10;
        p[0x3f] = f ? 0xff : 0x28;

        if (bt_is878(dev)) {
            p[0x06] |= 0x10;     /* capabilities list */
            p[0x0e] = 0x80;      /* multi-function */
            p[0x34] = 0x44;
            p[0x44] = 0x03;      /* VPD */
            p[0x45] = 0x4c;
            p[0x4c] = 0x01;      /* power management, version 1.1 */
            p[0x4e] = 0x02;
            /* the subsystem IDs uploaded from the EEPROM (FCh-FFh) */
            p[0x2c] = dev->eeprom_data[0xff];
            p[0x2d] = dev->eeprom_data[0xfe];
            p[0x2e] = dev->eeprom_data[0xfd];
            p[0x2f] = dev->eeprom_data[0xfc];
        }
    }
}

/* --- The device ---------------------------------------------------------- */

static void
bt_reset(void *priv)
{
    bt848_t *dev = (bt848_t *) priv;

    bt_q_flush(&dev->video);
    bt_q_flush(&dev->audio);
    memset(&dev->video.int_stat, 0, offsetof(bt_risc_t, q) - offsetof(bt_risc_t, int_stat));
    memset(&dev->audio.int_stat, 0, offsetof(bt_risc_t, q) - offsetof(bt_risc_t, int_stat));
    dev->video.qhead = dev->video.qcount = 0;
    dev->audio.qhead = dev->audio.qcount = 0;

    bt_decoder_reset(dev);
    philips_tuner_reset(dev->tuner);
    dev->noise_rng      = 0x13579bdfu;
    dev->last_tune_gen  = 0;
    dev->snow_bar_y     = 0;
    dev->last_mux       = (R8(0x004) >> 5) & 3;
    dev->had_capture    = 0;
    dev->trouble_fields = 0;
    dev->trouble_total  = 0;
    dev->gpio_out       = 0;
    dev->gpio_oe       = 0;
    dev->gpio_inp      = 0;
    dev->i2c           = 0x00000003;
    dev->i2c_ack       = 0;
    dev->i2c_busy      = 0;
    dev->audio_lens    = 0;
    dev->audio_pkt     = 0;
    dev->audio_running = 0;
    dev->audio_samples = 0.0;
    dev->audio_buf_len = 0;

    bt_pci_init(dev);
    mem_mapping_disable(&dev->mmio[0]);
    mem_mapping_disable(&dev->mmio[1]);
    bt_update_irq(dev);
}

static void
bt_make_bars(bt848_t *dev)
{
    /* 100% bars: white, yellow, cyan, green, magenta, red, blue, black */
    static const uint8_t yuv[8][3] = {
        { 235, 128, 128 }, { 210, 16, 146 }, { 170, 166, 16 }, { 145, 54, 34 },
        { 106, 202, 222 }, { 81, 90, 240 },  { 41, 240, 110 }, { 16, 128, 128 }
    };

    for (int x = 0; x < 720; x += 2) {
        const int b = (x * 8) / 720;

        dev->bars[x * 2]     = yuv[b][0];
        dev->bars[x * 2 + 1] = yuv[b][1];
        dev->bars[x * 2 + 2] = yuv[b][0];
        dev->bars[x * 2 + 3] = yuv[b][2];
        dev->black[x * 2]     = 16;
        dev->black[x * 2 + 1] = 128;
        dev->black[x * 2 + 2] = 16;
        dev->black[x * 2 + 3] = 128;
    }
}

static void *
bt_init(const device_t *info)
{
    bt848_t *dev = calloc(1, sizeof(bt848_t));
    int      tuner_model = device_get_config_int("tuner");

    if (tuner_model < PHILIPS_TUNER_AUTO || tuner_model > PHILIPS_TUNER_FM1216)
        tuner_model = PHILIPS_TUNER_AUTO;

    dev->pci_slot   = PCI_CARD_INVALID;
    dev->type       = info->local;
    dev->video.dev  = dev;
    dev->video.func = 0;
    dev->audio.dev  = dev;
    dev->audio.func = 1;
    dev->input.consumer = video_input_consumer_attach(NULL, NULL);

    for (int i = 0; i < 256; i++) {
        dev->gamma[0][i] = (uint8_t) (pow(i / 255.0, 2.2) * 255.0 + 0.5);
        dev->gamma[1][i] = (uint8_t) (pow(i / 255.0, 2.8) * 255.0 + 0.5);
    }
    bt_make_bars(dev);

    /* the board's ID EEPROM, blank */
    dev->i2c_gpio = i2c_gpio_init("bt848_i2c");
    void *bus = i2c_gpio_get_bus(dev->i2c_gpio);
    memset(dev->eeprom_data, 0x00, sizeof(dev->eeprom_data));
    dev->board    = bt_is878(dev) ? device_get_config_int("board") : BT_BOARD_GENERIC;
    dev->fm_radio = !!device_get_config_int("fm_radio");
    if ((philips_tuner_model_t) tuner_model != PHILIPS_TUNER_AUTO)
        dev->fm_radio = philips_tuner_model_has_fm((philips_tuner_model_t) tuner_model);
    if (dev->board == BT_BOARD_AVERTV) {
        /* AVerTV GO with FM (1461:0007) or without (1461:0008); the
           subsystem IDs at FCh-FFh are uploaded at reset. The tuner bytes:
           41h is the brand (bits 2:0, 0 = Philips), a version (bits 4:3, 1
           = the FM model) and a family (bits 6:5, 2 = MK2); 42h bits 7:4
           the system (0 = NTSC). averapi.dll reads 48h as the FM1236 MK2
           and tunes its radio (C2h, 50 kHz steps, port P2); Bt848.sys
           takes both as a Philips (bands A0h/90h/30h, control CEh). */
        dev->eeprom_data[0x41] = dev->fm_radio ? 0x48 : 0x40;
        dev->eeprom_data[0x42] = 0x00;
        dev->eeprom_data[0xfc] = 0x00;
        dev->eeprom_data[0xfd] = dev->fm_radio ? 0x07 : 0x08;
        dev->eeprom_data[0xfe] = 0x14;
        dev->eeprom_data[0xff] = 0x61;
    } else if (dev->board == BT_BOARD_PINNACLE) {
        /* Pinnacle PCTV, 11BD:0012: Pinnacle's INF lists it next to the
           byte-swapped BD11:1200 and an erased EEPROM (FFFF:FFFF), all for
           the same install; its drivers take the tuner from the GPIO strap.
           BtWDM recognizes it as its card 39 (Pinnacle PCTV Studio/Rave). */
        dev->eeprom_data[0xfc] = 0x00;
        dev->eeprom_data[0xfd] = 0x12;
        dev->eeprom_data[0xfe] = 0x11;
        dev->eeprom_data[0xff] = 0xbd;
    }
    dev->eeprom = i2c_eeprom_init(bus, BT_EEPROM_ADDR, dev->eeprom_data, sizeof(dev->eeprom_data), 1);
    dev->tuner  = philips_tuner_init(bus, BT_TUNER_ADDR, (philips_tuner_model_t) tuner_model,
                                     dev->input.consumer, dev->fm_radio);

    mem_mapping_add(&dev->mmio[0], 0, 0, bt_mmio0_readb, bt_mmio0_readw, bt_mmio0_readl,
                    bt_mmio0_writeb, bt_mmio0_writew, bt_mmio0_writel, NULL, MEM_MAPPING_EXTERNAL, dev);
    mem_mapping_add(&dev->mmio[1], 0, 0, bt_mmio1_readb, bt_mmio1_readw, bt_mmio1_readl,
                    bt_mmio1_writeb, bt_mmio1_writew, bt_mmio1_writel, NULL, MEM_MAPPING_EXTERNAL, dev);

    pci_add_card(PCI_ADD_NORMAL, bt_pci_read, bt_pci_write, dev, &dev->pci_slot);

    timer_add(&dev->field_timer, bt_field_timer, dev, 0);
    timer_add(&dev->i2c_timer, bt_i2c_done, dev, 0);
    timer_add(&dev->audio_timer, bt_audio_timer, dev, 0);

    bt_reset(dev);

    timer_on_auto(&dev->field_timer, bt_field_period(dev) - bt_vblank_period(dev));
    if (bt_is878(dev))
        timer_on_auto(&dev->audio_timer, 1000.0);

    sound_in_add_source(bt_line_out_mix, dev);

    return dev;
}

static void
bt_close(void *priv)
{
    bt848_t *dev = (bt848_t *) priv;

    sound_in_remove_source(bt_line_out_mix, dev);
    bt_q_flush(&dev->video);
    bt_q_flush(&dev->audio);
    philips_tuner_close(dev->tuner);
    i2c_eeprom_close(dev->eeprom);
    i2c_gpio_close(dev->i2c_gpio);
    timer_disable(&dev->field_timer);
    timer_disable(&dev->i2c_timer);
    timer_disable(&dev->audio_timer);
    video_input_consumer_detach(dev->input.consumer);
    free(dev);
}

static const device_config_t bt_config[] = {
    // clang-format off
    {
        .name           = "tuner",
        .description    = "Tuner",
        .type           = CONFIG_SELECTION,
        .default_string = NULL,
        .default_int    = PHILIPS_TUNER_AUTO,
        .file_filter    = NULL,
        .spinner        = { 0 },
        .selection      = {
            { .description = "Automatic",                    .value = PHILIPS_TUNER_AUTO   },
            { .description = "Philips FI1216 (TV only)",     .value = PHILIPS_TUNER_FI1216 },
            { .description = "Philips FM1216 (TV + FM)",     .value = PHILIPS_TUNER_FM1216 },
            { .description = "Philips FM1236 (TV + FM)",     .value = PHILIPS_TUNER_FM1236 },
            { .description = "Philips FI1236 (TV only)",     .value = PHILIPS_TUNER_FI1236 },
            { .description = ""                                                           }
        },
        .bios           = { { 0 } }
    },
    {
        .name           = "fm_radio",
        .description    = "FM radio",
        .type           = CONFIG_BINARY,
        .default_string = NULL,
        .default_int    = 1,
        .file_filter    = NULL,
        .spinner        = { 0 },
        .selection      = { { 0 } },
        .bios           = { { 0 } }
    },
    { .name = "", .description = "", .type = CONFIG_END }
    // clang-format on
};

static const device_config_t bt878_config[] = {
    // clang-format off
    {
        .name           = "board",
        .description    = "Board",
        .type           = CONFIG_SELECTION,
        .default_string = NULL,
        .default_int    = BT_BOARD_GENERIC,
        .file_filter    = NULL,
        .spinner        = { 0 },
        .selection      = {
            { .description = "Generic",             .value = BT_BOARD_GENERIC },
            { .description = "AVerMedia AVerTV GO", .value = BT_BOARD_AVERTV  },
            { .description = "Pinnacle PCTV",       .value = BT_BOARD_PINNACLE },
            { .description = ""                                               }
        },
        .bios           = { { 0 } }
    },
    {
        .name           = "tuner",
        .description    = "Tuner",
        .type           = CONFIG_SELECTION,
        .default_string = NULL,
        .default_int    = PHILIPS_TUNER_AUTO,
        .file_filter    = NULL,
        .spinner        = { 0 },
        .selection      = {
            { .description = "Automatic",                    .value = PHILIPS_TUNER_AUTO   },
            { .description = "Philips FI1216 (TV only)",     .value = PHILIPS_TUNER_FI1216 },
            { .description = "Philips FM1216 (TV + FM)",     .value = PHILIPS_TUNER_FM1216 },
            { .description = "Philips FM1236 (TV + FM)",     .value = PHILIPS_TUNER_FM1236 },
            { .description = "Philips FI1236 (TV only)",     .value = PHILIPS_TUNER_FI1236 },
            { .description = ""                                                           }
        },
        .bios           = { { 0 } }
    },
    {
        .name           = "fm_radio",
        .description    = "FM radio",
        .type           = CONFIG_BINARY,
        .default_string = NULL,
        .default_int    = 1,
        .file_filter    = NULL,
        .spinner        = { 0 },
        .selection      = { { 0 } },
        .bios           = { { 0 } }
    },
    { .name = "", .description = "", .type = CONFIG_END }
    // clang-format on
};

#define BT_DEVICE(dev_name, full_name, int_name, loc, cfg) \
    const device_t dev_name = {                          \
        .name          = full_name,                      \
        .internal_name = int_name,                       \
        .flags         = DEVICE_PCI,                     \
        .local         = (loc),                          \
        .init          = bt_init,                        \
        .close         = bt_close,                       \
        .reset         = bt_reset,                       \
        .available     = NULL,                           \
        .speed_changed = NULL,                           \
        .force_redraw  = NULL,                           \
        .config        = (cfg)                           \
    }

BT_DEVICE(bt848_device, "Brooktree Bt848", "bt848", BT_BT848, bt_config);
BT_DEVICE(bt848a_device, "Brooktree Bt848A", "bt848a", BT_BT848A, bt_config);
BT_DEVICE(bt849a_device, "Brooktree Bt849A", "bt849a", BT_BT849A, bt_config);
BT_DEVICE(cx878a_device, "Conexant Fusion 878A", "cx878a", BT_878A, bt878_config);
