/*
 * 86Box    A hypervisor and IBM PC system emulator that specializes in
 *          running old operating systems and software designed for IBM
 *          PC systems and compatibles from 1981 through fairly recent
 *          system designs based on the PCI bus.
 *
 *          This file is part of the 86Box distribution.
 *
 *          ESS Maestro-2E (ES1978) chip model: the I/O register file, the
 *          wave processor's 64 channels ("APUs") as sample players, the
 *          WaveCache address mapping, the "Bob" interrupt timer, the AC'97
 *          link and the ASSP's memory ports.
 *
 *          Sources: the Maestro-2 and Maestro-2E data sheets; ESS's own
 *          Maestro-2 bring-up program (APU.C, WAVCACHE.C, PTPLAY.C,
 *          PTSBINIT.C), which gives the channel register fields; and the
 *          Linux es1968 driver.
 *
 *          Modelled: the 8- and 16-bit mono and stereo players, the
 *          delay-line and input-mixer channels that read the submix buses,
 *          amplitude ramps, the ADC/record path, the ASSP's memory ports,
 *          DMA and interrupts (the DSP itself is in snd_maestro_dsp.c),
 *          with a high-level stand-in for the drivers' 22.05 kHz rate
 *          converter as a fallback, and the legacy FM ports and interrupt
 *          status. Not modelled: the wavetable, filter and envelope
 *          channel modes (unused by the drivers tested), the second codec
 *          and S/PDIF.
 *
 *          Calibrated against a real MX400: amplitude steps of 1/16 octave,
 *          square-root pan law, linear interpolation (also what the Windows
 *          DirectSound path uses). Amplitude FFh is unity, inferred from
 *          the delay-line measurement (see apu_gain).
 *
 * Authors: Z2k Retro and contributors.
 *
 *          Copyright 2026 Z2k Retro.
 */
#include <math.h>
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "snd_maestro_core.h"
#include "snd_maestro_dsp.h"

/* I/O register offsets */
#define IO_IDR_DATA      0x00
#define IO_IDR_INDEX     0x02
#define IO_WP_IRQ        0x04 /* "DSP interrupt status": bit 0 = wave processor timer */
#define IO_SAMPLE_COUNT  0x06
#define IO_WC_INDEX      0x10
#define IO_WC_DATA       0x12
#define IO_WC_CONTROL    0x14
#define IO_HOST_IRQ_CTRL 0x18
#define IO_HOST_IRQ_STAT 0x1a
#define IO_AC97_CMD      0x30
#define IO_AC97_DATA     0x32
#define IO_RB_DEST       0x34
#define IO_RB_CTRL_A     0x36
#define IO_RB_CTRL_B     0x38
#define IO_SDO_DEST      0x3a
#define IO_SDI_DEST      0x3c
#define IO_GPIO_DATA     0x60
#define IO_GPIO_MASK     0x64
#define IO_GPIO_DIR      0x68
#define IO_ASSP_INDEX    0x80
#define IO_ASSP_MEMSEL   0x82
#define IO_ASSP_DATA     0x84
#define IO_ASSP_CTRL_A   0xa2
#define IO_ASSP_CTRL_B   0xa4
#define IO_ASSP_CTRL_C   0xa6
#define IO_ASSP_HOSTW_IX 0xa8
#define IO_ASSP_HOSTW_DA 0xaa
#define IO_ASSP_HOST_IRQ 0xac

/* Host interrupt control (0x18) and status (0x1a) */
#define HIRQ_RESET_MAESTRO 0x8000
#define HIRQ_RESET_DS      0x4000
#define HIRQ_SOURCES       0x57 /* SB, MPU-401, DirectSound, ASSP, HW volume */
#define HSTAT_DS           0x04
#define HSTAT_ASSP         0x10

/* Indexed data registers (IDR) behind 0x02/0x00 */
#define IDR_APU_DATA  0x00
#define IDR_CRAM_PTR  0x01
#define IDR_TIMER     0x06
#define IDR_BOB_EN    0x11
#define IDR_BOB_START 0x17
#define NR_IDRS       0x20

/* APU modes (register 0 bits 7-4) */
#define APU_OFF           0x0
#define APU_16BIT_LINEAR  0x1
#define APU_16BIT_STEREO  0x2
#define APU_8BIT_LINEAR   0x3
#define APU_8BIT_STEREO   0x4
#define APU_DIGITAL_DELAY 0x6
#define APU_INPUT_MIXER   0x9
#define APU_DMA_ENABLE    0x4000

/* WaveCache indexed registers */
#define WC_REGS      0x200
#define WC_WTBAR(n)  (0x1f0 + (n)) /* wavetable base address 0-11 */
#define WC_PCMBAR(n) (0x1fc + (n)) /* PCM base address 0-3 */
#define WC_CH_8BIT   0x0004
#define WC_CH_STEREO 0x0002
#define WC_CH_DECR   0x0001

/* ASSP memory spaces as selected by index bits 17-16 */
#define ASSP_SPACE_PROG 2
#define ASSP_SPACE_DATA 3

#define CACHE_LINE      64

/* Wave processor data buses (submix "registers"), numbered as the Windows
   driver's source/sink names and measured on a real MX400 by writing the
   registers from the host. Submix group g owns buses 4g..4g+3, which a player reaches
   through its polar pan: 4g front right, 4g+1 front left, 4g+2 rear right,
   4g+3 rear left. 04h/05h ("DAC Out R/L") are group 1's front pair and feed
   the front DAC; group 7's buses feed the rear outputs (1Dh rear left, 1Fh
   rear right on the MX400). 20h-23h main outs, 24h-27h effect sends and
   28h-2Fh inputs are not produced yet. */
#define NR_BUSES    64
#define BUS_DAC_R   0x04
#define BUS_DAC_L   0x05
#define BUS_REAR_L  0x1d
#define BUS_REAR_R  0x1f
#define BUS_FX_SEND 0x24

/* Bus readers (delay lines, input mixers): measured on the MX400, a delay APU
   at amplitude D0h with the 6 dB bit copies its source bus 12.5 dB down
   (flat 50 Hz-20 kHz) and 6 samples late, whatever its buffer registers say
   (loop length, reg 8 low byte and reg 1 changed nothing). The driver runs
   its copies at F0h, i.e. about unity. One frame of the latency comes from
   the bus double buffer. With FFh as unity amplitude (see apu_gain), the
   bus read itself is -0.85 dB. */
#define BUS_READ_GAIN  0.907f
#define BUS_READ_DELAY 5

typedef struct apu_rt_t {
    uint32_t frac; /* position fraction, 16 bits */
    int      running;
    float    atfp_acc; /* samples towards the next amplitude ramp step */
    float    dly[8];   /* bus readers: fixed pipeline latency */
    int      dly_pos;
    uint32_t line_addr; /* guest address of the first cached line */
    int      line_valid;
    uint8_t  line[2][CACHE_LINE]; /* the line being read and the next */
    uint8_t  prev[CACHE_LINE];    /* the line before: interpolation still
                                     reads its last sample */
    int      prev_valid;
    uint32_t wrap_addr; /* the loop's first two lines, fetched ahead of the wrap */
    int      wrap_valid;
    uint8_t  wrap[2][CACHE_LINE];
} apu_rt_t;

struct mst_chip_t {
    mst_host_t host;

    uint8_t  io[MST_IO_SIZE]; /* plain storage for registers without behaviour */
    uint16_t idr[NR_IDRS];
    uint16_t idr_index;
    uint16_t apu[MST_NR_APUS][16];
    apu_rt_t rt[MST_NR_APUS];

    uint16_t wc[WC_REGS];
    uint16_t wc_index;
    uint16_t wc_control;

    uint16_t host_irq_ctrl;
    uint8_t  host_irq_stat;
    uint16_t wp_irq;
    uint16_t sample_count;
    int      irq_level;

    uint16_t ac97_data;

    uint16_t gpio_data, gpio_mask, gpio_dir;

    uint32_t assp_index; /* word address in bits 15-0, space in bits 17-16 */
    uint8_t  assp_host_irq;

    /* The DSP (ASSP). Its memory is the host's view through 80h-84h in
       every mode; it only executes in MST_DSP_EMULATED. */
    mdsp_t   dsp;
    int      dsp_mode;
    int      dsp_on;         /* control B bit 0 as last seen */
    uint16_t fm_line[3][16]; /* DSP-fed channel pairs 56/57, 58/59, 60/61: line being played */
    int      fm_pos[3];
    uint32_t fm_frac[3]; /* their step accumulated (8.16); DOS FM plays at 0.25 */

    /* Legacy FM (388h-38Bh). The chip latches the register index and data
       and raises DSP interrupt 1 ("ASSP FM", datasheet table 10); the DOS
       FM kernels read them from DSP I/O 0000h (index, bit 8 = second bank)
       and 0001h (data). */
    uint16_t fm_index;
    uint8_t  fm_data;
    int      fm_stub; /* host synthesizes FM: mute the DSP's FM output */

    double bob_period_us;

    float bus[2][NR_BUSES]; /* submix buses: [cur ^ 1] holds the last frame */
    int   bus_cur;

    /* high-level stand-in for the DSP's rate-converter overlay (src_frame) */
    int      src_on;
    uint32_t assp_hle_pos; /* byte address of the next source frame */
    uint32_t src_frac;     /* 16.16 position between src_s[0] and src_s[1] */
    float    src_s[2][2];
    float    src_out[2];

    /* Recording. Windows records through the DSP: the driver points the
       ADC at the DSP over the ring bus (34h bits 15:12 = Dh, stereo to
       "ASSP input"), the kernel's interrupt 5 (ring-bus input) handler
       takes one frame per 48 kHz sample from DSP I/O 2000h/2004h and
       pushes it into the blocks listed at 1050h (the driver lists the
       capture block's page, 21h, there), and ESMGR's rate converter (the
       playback one, run the other way with its block at 1080h) filters it
       down and DMAs it to a 16-bit stereo ring in host memory. */
    float    adc_l[MST_BLOCK], adc_r[MST_BLOCK];
    int16_t  adc_cur[2];
    int      cap_on;
    double   cap_phase;
    float    cap_prev[2];
    int16_t  cap_buf[16];
    int      cap_n;
    uint32_t cap_pos;
};

static void
mst_log(mst_chip_t *c, const char *fmt, ...)
{
    char    buf[512];
    va_list ap;

    if (!c->host.log)
        return;
    va_start(ap, fmt);
    vsnprintf(buf, sizeof(buf), fmt, ap);
    va_end(ap);
    c->host.log(c->host.priv, buf);
}

/* ------------------------------------------------------------------ */
/* Interrupts and the Bob timer                                        */
/* ------------------------------------------------------------------ */

static void
update_irq(mst_chip_t *c)
{
    int level = !!(c->host_irq_stat & c->host_irq_ctrl & HIRQ_SOURCES);

    if (level != c->irq_level) {
        c->irq_level = level;
        if (c->host.set_irq)
            c->host.set_irq(c->host.priv, level);
    }
}

/* IDR 6: bits 9-5 prescaler, bits 4-0 divider; rate = 49.152 MHz >>
   (prescaler + 9) / (divider + 1). Runs while IDR 0x17 bit 0 is set. Linux
   es1968 also sets IDR 0x11 bit 0, but the MX400's Windows 9x driver never
   writes IDR 0x11 (it writes only IDR 6 = 80F7h and IDR 0x17 = 1) and the
   real card still interrupts at 31.2 Hz, so IDR 0x11 is not required. */
static void
update_bob(mst_chip_t *c)
{
    double period = 0.0;

    if (c->idr[IDR_BOB_START] & 1) {
        int    prescale = (c->idr[IDR_TIMER] >> 5) & 0x1f;
        int    divide   = c->idr[IDR_TIMER] & 0x1f;
        double rate     = (49152000.0 / (double) (1u << (prescale + 9))) / (double) (divide + 1);
        if (rate > 0.0)
            period = 1000000.0 / rate;
    }
    if (period != c->bob_period_us) {
        c->bob_period_us = period;
        if (c->host.timer_arm)
            c->host.timer_arm(c->host.priv, period);
        mst_log(c, "Maestro: Bob timer %s (IDR6 %04x, %.1f Hz)\n",
                period > 0.0 ? "on" : "off", c->idr[IDR_TIMER], period > 0.0 ? 1000000.0 / period : 0.0);
    }
}

void
mst_timer_expired(mst_chip_t *c)
{
    /* The status bit is set whether or not the interrupt is enabled; the
       enable in 0x18 only gates the line. The MX400 driver's handler reads
       0x1A (04h), clears the enable, and acknowledges by writing 1 to port
       4, never to 0x1A, so the status bit follows port 4 bit 0. */
    c->wp_irq |= 1;
    c->host_irq_stat |= HSTAT_DS;
    update_irq(c);
}

void
mst_ext_irq(mst_chip_t *c, uint8_t bits, int set)
{
    if (set)
        c->host_irq_stat |= bits;
    else
        c->host_irq_stat &= ~bits;
    update_irq(c);
}

/* ------------------------------------------------------------------ */
/* APUs                                                                */
/* ------------------------------------------------------------------ */

static void
apu_stop_all(mst_chip_t *c)
{
    for (int i = 0; i < MST_NR_APUS; i++) {
        c->rt[i].running    = 0;
        c->rt[i].line_valid = 0;
        c->rt[i].wrap_valid = 0;
        memset(c->rt[i].dly, 0, sizeof(c->rt[i].dly));
        c->rt[i].dly_pos = 0;
    }
    memset(c->bus, 0, sizeof(c->bus));
    c->bus_cur = 0;
}

/* ATFP ramp (amplitude / tremolo / filter / pan; Linux es1968 names):
   register 0 bits 9-8 pick the parameter, bits 11-10 are the state
   (0 off, 1 wait, 2 done, 3 in process). Measured on a real MX400 under
   DOS MIDI playback, amplitude only (the only type used):
   writing state 1 starts a ramp of "amplitude now" (register 9 bits 15-8)
   towards the target (bits 7-0). Equal values: the state reads 0 at once.
   Otherwise it reads 3 while the amplitude moves one step at a time, then
   2. One step every 4 x 2^(r/16) samples, r = register 8 bits 15-8 (fits
   21 rates from 10h to 87h within 5%: 5,800 steps/s at 10h, 727 at 40h,
   35 at 87h). The driver releases notes this way and polls the amplitude
   and state to free voices. */
#define ATFP_OFF  0
#define ATFP_WAIT 1
#define ATFP_DONE 2
#define ATFP_BUSY 3

static void
atfp_set_state(mst_chip_t *c, int ch, int st)
{
    c->apu[ch][0] = (uint16_t) ((c->apu[ch][0] & ~0x0c00) | (st << 10));
}

static void
atfp_start(mst_chip_t *c, int ch)
{
    c->rt[ch].atfp_acc = 0.0f;
}

/* The wait state is resolved at the next sample frame, not at the write:
   ES197X reads every APU write back and retries until it matches, and the
   real chip still shows state 1 that soon (its install-time 046Fh pulse on
   APU 0 reads back 006Fh only some microseconds later). */
static void
atfp_frame(mst_chip_t *c, int ch)
{
    int st = (c->apu[ch][0] >> 10) & 3;
    if (st == ATFP_WAIT) {
        int type = (c->apu[ch][0] >> 8) & 3;
        int now = c->apu[ch][9] >> 8, tgt = c->apu[ch][9] & 0xff;
        /* Types 1-3 do not ramp the amplitude: on the real card type 3
           (47xxh) read back as done (4Bxxh) at once with register 9
           unchanged, and ESMGR's DOS MIDI waits for that before it starts
           the release (Doom II left notes hanging when it read 43xxh). */
        if (type != 0)
            atfp_set_state(c, ch, ATFP_DONE);
        else
            atfp_set_state(c, ch, now == tgt ? ATFP_OFF : ATFP_BUSY);
        return;
    }
    if (st != ATFP_BUSY)
        return;
    float period = 4.0f * exp2f((float) (c->apu[ch][8] >> 8) / 16.0f);
    c->rt[ch].atfp_acc += 1.0f;
    while (c->rt[ch].atfp_acc >= period) {
        int now = c->apu[ch][9] >> 8, tgt = c->apu[ch][9] & 0xff;
        c->rt[ch].atfp_acc -= period;
        if (now == tgt)
            break;
        now += (tgt > now) ? 1 : -1;
        c->apu[ch][9] = (uint16_t) ((now << 8) | tgt);
        if (now == tgt)
            break;
    }
    if ((c->apu[ch][9] >> 8) == (c->apu[ch][9] & 0xff))
        atfp_set_state(c, ch, ATFP_DONE);
}

static void
apu_write(mst_chip_t *c, int ch, int reg, uint16_t val)
{
    uint16_t old = c->apu[ch][reg];

    c->apu[ch][reg] = val;
    if (reg == 0) {
        int om = (old >> 4) & 0xf, nm = (val >> 4) & 0xf;
        if (nm != om) {
            c->rt[ch].frac       = 0;
            c->rt[ch].line_valid = 0;
            c->rt[ch].wrap_valid = 0;
            c->rt[ch].running    = (nm != APU_OFF);
        }
        if (((val >> 10) & 3) == ATFP_WAIT)
            atfp_start(c, ch);
    } else if (reg == 4 || reg == 5) {
        c->rt[ch].line_valid = 0;
        c->rt[ch].wrap_valid = 0;
    }
}

/* WaveCache: wave processor word address (24 bits) to guest byte address.
   Bit 22 set: system memory through the four PCM base registers, selected
   by bits 22-21, 21-bit word offset (data sheet table 6). Otherwise the
   wavetable through the twelve wavetable base registers (table 5). */
static uint32_t
wc_map(const mst_chip_t *c, uint32_t wa)
{
    if (wa & 0x400000) {
        uint32_t bar = c->wc[WC_PCMBAR((wa >> 21) & 3)];
        return (((uint32_t) bar << 12) + ((wa & 0x1fffff) << 1)) & 0x0fffffff;
    } else {
        int      m   = 14 + ((c->wc_control >> 5) & 3);
        uint32_t top = (wa >> (m + 1)) & 0xf;
        uint32_t bar;
        /* The whole wave address is added to the base, not just the bits
           below the top channel bits: ES197X programs base n as the
           physical address of its piece of the table minus n x 256 KB
           (n < 8) or minus (n - 4) x 512 KB (n >= 8), which only lands on
           its piece that way. With the bits masked off, every piece but
           the first read samples from the wrong place (garbled DOS
           MIDI). */
        if (top < 8)
            bar = c->wc[WC_WTBAR(top)];
        else
            bar = c->wc[WC_WTBAR(8 + ((top >> 1) & 3))];
        return (((uint32_t) bar << 12) + ((wa & 0x3fffff) << 1)) & 0x0fffffff;
    }
}

/* Sample data comes through a two-line cache per channel: the line being
   read and the one after it, fetched as soon as reading enters the line
   before, and near the end of a loop the loop's first two lines as well.
   The chip reads ahead the same way. Windows' wave/DirectSound path
   refills its ring right up to the play position it reads, and between
   blocks that position runs up to a block (about 29 samples at 44.1 kHz)
   past the last sample the APU has rendered. With one line cached, a
   refill that reached past it before the APU did spliced samples from a
   lap later into the stream (clicks at each refill, every 64 ms with
   ES197X). Two 64-byte lines always cover a block.
   The line before is kept too: interpolating reads the next sample before
   the current one, and without it the cache went back and forth at every
   line boundary, refetching both lines from memory each time. */
static void
fetch_line(mst_chip_t *c, uint32_t addr, uint8_t *dst)
{
    if (c->host.mem_read)
        c->host.mem_read(c->host.priv, addr, dst, CACHE_LINE);
    else
        memset(dst, 0, CACHE_LINE);
}

static uint8_t
fetch_byte(mst_chip_t *c, int ch, uint32_t addr)
{
    apu_rt_t *rt   = &c->rt[ch];
    uint32_t  line = addr & ~(uint32_t) (CACHE_LINE - 1);

    if (rt->line_valid && line == rt->line_addr)
        return rt->line[0][addr & (CACHE_LINE - 1)];
    if (rt->line_valid && rt->prev_valid && line == rt->line_addr - CACHE_LINE)
        return rt->prev[addr & (CACHE_LINE - 1)];
    if (rt->wrap_valid && (line == rt->wrap_addr || line == rt->wrap_addr + CACHE_LINE)) {
        /* reading wrapped to the loop start fetched beforehand */
        memcpy(rt->line, rt->wrap, sizeof(rt->line));
        rt->line_addr  = rt->wrap_addr;
        rt->line_valid = 1;
        rt->wrap_valid = 0;
        rt->prev_valid = 0;
        if (line == rt->line_addr)
            return rt->line[0][addr & (CACHE_LINE - 1)];
    }
    if (rt->line_valid && line == rt->line_addr + CACHE_LINE) {
        memcpy(rt->prev, rt->line[0], CACHE_LINE);
        memcpy(rt->line[0], rt->line[1], CACHE_LINE);
        rt->line_addr  = line;
        rt->prev_valid = 1;
    } else {
        fetch_line(c, line, rt->line[0]);
        rt->line_addr  = line;
        rt->line_valid = 1;
        rt->prev_valid = 0;
    }
    fetch_line(c, line + CACHE_LINE, rt->line[1]);
    return rt->line[0][addr & (CACHE_LINE - 1)];
}

/* One sample of channel ch at wave address wa (APU address units), as a
   float in -1..1. */
static int
sample_addr(mst_chip_t *c, int mode, uint32_t wa, int sub, uint32_t *addr)
{
    int right = (wa >> 23) & 1;

    switch (mode) {
        case APU_16BIT_LINEAR:
            *addr = wc_map(c, wa & 0x7fffff);
            return 1;
        case APU_16BIT_STEREO:
            {
                /* addresses count frames; the WaveCache doubles them, after
                   which bit 22 is the system-memory bit and bit 23 marks the
                   paired right channel, which takes the second word (the driver
                   shifts its word address right by one: Linux es1968) */
                uint32_t eff = (wa << 1) & 0xffffff;
                right        = (eff >> 23) & 1;
                *addr        = wc_map(c, eff & 0x7fffff) + (right ? 2 : 0);
                return 1;
            }
        case APU_8BIT_LINEAR:
            /* addresses count words, two samples each */
            *addr = wc_map(c, wa & 0x7fffff) + (sub & 1);
            return 1;
        case APU_8BIT_STEREO:
            *addr = wc_map(c, wa & 0x7fffff) + right;
            return 1;
        default:
            return 0;
    }
}

static float
fetch_sample(mst_chip_t *c, int ch, int mode, uint32_t wa, int sub)
{
    uint16_t wcc = c->wc[(ch << 3) & (WC_REGS - 1)];
    uint32_t addr;

    if (!sample_addr(c, mode, wa, sub, &addr))
        return 0.0f;

    if (mode == APU_8BIT_LINEAR || mode == APU_8BIT_STEREO) {
        uint8_t b = fetch_byte(c, ch, addr);
        if (wcc & WC_CH_8BIT)
            b ^= 0x80; /* unsigned samples: the MSB is toggled */
        return (float) (int8_t) b / 128.0f;
    } else {
        uint16_t w = fetch_byte(c, ch, addr) | (fetch_byte(c, ch, addr + 1) << 8);
        return (float) (int16_t) w / 32768.0f;
    }
}

/* Near the end of a loop, fetch the loop's first two lines so that a
   refill reaching across the wrap cannot overtake the APU either. */
#define WRAP_AHEAD 48

static void
prefetch_wrap(mst_chip_t *c, int ch, int mode, uint32_t a)
{
    apu_rt_t *rt  = &c->rt[ch];
    uint16_t  end = c->apu[ch][6], loop = c->apu[ch][7];
    uint32_t  addr, line;

    if (!loop || ((end - (a & 0xffff)) & 0xffff) > WRAP_AHEAD)
        return;
    uint32_t off0  = ((a & 0xffff) - ((end - loop) & 0xffff)) & 0xffff;
    uint32_t start = ((a & ~(uint32_t) 0xffffff) | ((a - off0) & 0xffffff));
    if (!sample_addr(c, mode, start, 0, &addr))
        return;
    line = addr & ~(uint32_t) (CACHE_LINE - 1);
    if (rt->wrap_valid && rt->wrap_addr == line)
        return;
    fetch_line(c, line, rt->wrap[0]);
    fetch_line(c, line + CACHE_LINE, rt->wrap[1]);
    rt->wrap_addr  = line;
    rt->wrap_valid = 1;
}

/* Gain from the channel's "amplitude now" (register 9 bits 15-8) and the
   6 dB bit (register 2 bit 4). Measured on a real MX400 (the Windows
   driver stepping DirectSound volume): each step is 1/16 of an octave
   (0.376 dB). DD/D1/C1/AB/8E gave 0/-4.5/-10.5/-18.6/-27.4 dB.
   Absolute level: FFh without the 6 dB bit is taken as unity. A delay APU
   at D0h with the 6 dB bit re-plays its source bus 12.5 dB down; with FFh
   as unity the amplitude accounts for 11.6 dB of that, so bus reads are
   close to unity, and the driver's F0h + 6 dB graph copies come out at
   +0.4 dB, i.e. the unity copies it intends. (An earlier build took D0h +
   6 dB as unity, after ESS's test program, which put the driver's F0h +
   6 dB DirectSound streams 12 dB too hot and distorted everything.) */
static float
apu_gain(const mst_chip_t *c, int ch)
{
    int   amp = c->apu[ch][9] >> 8;
    float g   = exp2f((float) (amp - 0xff) / 16.0f);

    if (c->apu[ch][2] & 0x0010)
        g *= 2.0f;
    return g;
}

/* Polar pan (register 10 bits 5-0) is an angle round the listener in 64
   steps: 00h front right, 08h front centre, 10h front left, 18h left, 20h
   rear left, 28h rear centre, 30h rear right, 38h right. Measured on a real
   MX400 by writing the registers from the host.

   Direct output (submix off) folds the circle onto two speakers: the left
   weight rises 00h-10h, stays 1 to 20h, falls to 0 at 30h. Square-root
   (constant power) law: centre -2.8 dB per side, 0Ch/04h -1.2 and -6.2 dB.

   Submix mode pans between the four buses of the group, each at its own
   angle (front right 00h, front left 10h, rear left 20h, rear right 30h),
   with the same law between neighbours: 08h feeds both front buses at
   -3 dB, 18h front left and rear left at -3 dB, 28h both rear buses. */
static void
apu_pan_direct(const mst_chip_t *c, int ch, float *l, float *r)
{
    int   p = c->apu[ch][10] & 0x3f;
    float w;

    if (p <= 0x10)
        w = (float) p / 16.0f;
    else if (p <= 0x20)
        w = 1.0f;
    else if (p <= 0x30)
        w = 1.0f - (float) (p - 0x20) / 16.0f;
    else
        w = 0.0f;
    *l = sqrtf(w);
    *r = sqrtf(1.0f - w);
}

/* gains for buses 4g + {0: front right, 1: front left, 2: rear right, 3: rear left} */
static void
apu_pan_submix(const mst_chip_t *c, int ch, float g[4])
{
    static const int spk_bus[4] = { 0, 1, 3, 2 }; /* speakers at 00h, 10h, 20h, 30h */
    int              p          = c->apu[ch][10] & 0x3f;
    int              seg        = p >> 4;
    float            x          = (float) (p & 15) / 16.0f;

    g[0] = g[1] = g[2] = g[3] = 0.0f;
    g[spk_bus[seg]]           = sqrtf(1.0f - x);
    g[spk_bus[(seg + 1) & 3]] = sqrtf(x);
}

/* Advance a channel by one address unit, looping at the end register:
   address (24 bits: register 4 bits 15-8, register 5) runs up to the end
   (register 6, low 16 bits) and then steps back by the loop length
   (register 7). */
static uint32_t
apu_addr(const mst_chip_t *c, int ch)
{
    return ((uint32_t) (c->apu[ch][4] >> 8) << 16) | c->apu[ch][5];
}

static void
apu_set_addr(mst_chip_t *c, int ch, uint32_t a)
{
    c->apu[ch][4] = (c->apu[ch][4] & 0x00ff) | (((a >> 16) & 0xff) << 8);
    c->apu[ch][5] = a & 0xffff;
}

static uint32_t
apu_next(const mst_chip_t *c, int ch, uint32_t a)
{
    a = (a + 1) & 0xffffff;
    if ((a & 0xffff) == c->apu[ch][6])
        a = (a - c->apu[ch][7]) & 0xffffff;
    return a;
}

/* One output sample of channel ch, before gain and routing; advances it. */
/* Channels fed by the DSP. Under Windows ESMGR plays the output of the
   DSP's rate converter on APUs 58/59 (16-bit mono, page 85h, i.e. address
   bit 23 set, 48 kHz, pans 10h/00h); the DOS TSR does the same with its FM
   program. Those addresses never refer to memory anyone has written: on
   the real card the DSP supplies the samples through the WaveCache (its
   kernel has interrupt vectors for channels 57/59/61). Since the DSP is
   not emulated, such channels play the rate-converter stand-in below, or
   silence, instead of stale memory (which came out as a drone).
   The page is not a reliable marker: ESMGR starts 58/59 about half a second
   before giving them page 85h, with 59 still at page 0 (reg 4 = 0080h), and
   that half second droned on the left. On the real card the driver only
   ever runs these channels as 16-bit mono (401Fh) DSP players,
   never as DirectSound voices, so the channel number and mode decide. */
static float fm_sample(mst_chip_t *c, int ch);

/* A DOS FM kernel (MX400.COM's, or the one ESMGR loads for a DOS box) has
   a real handler behind interrupt vector 1 (FM): a jump whose target starts
   by reading the FM register index (AF06 0000 = IN [06h], I/O 0000h). The
   Windows kernel's vector 1 is also a jump, to a bare return (02E3h: BE3Ah),
   so the jump alone is not enough. */
static int
dos_fm_loaded(const mst_chip_t *c)
{
    uint16_t t = c->dsp.prog[3];

    return c->dsp.prog[2] == 0x7980 && t < MDSP_PROG_WORDS - 1
        && (c->dsp.prog[t] & 0xff00) == 0xaf00 && c->dsp.prog[t + 1] == 0x0000;
}

static int
dsp_fed(const mst_chip_t *c, int ch, int mode)
{
    (void) c;
    return ch >= 56 && ch <= 61 && mode == APU_16BIT_LINEAR;
}

static float
src_read(mst_chip_t *c, uint32_t addr)
{
    uint8_t b[2] = { 0, 0 };

    if (c->host.mem_read)
        c->host.mem_read(c->host.priv, addr, b, 2);
    return (float) (int16_t) (b[0] | (b[1] << 8)) / 32768.0f;
}

/* High-level stand-in for ESMGR's rate-converter overlay (gawSRCCode0800),
   run once per output frame. ESMGR uses it for every waveOut/MME sound
   with one fixed set of parameters (identical in every real-card capture):
   - data 2001h/2002h: host ring start (low/high word), 03BC0000h
   - data 2003h/2004h: ring end, 03BC2C00h (11264 bytes = 2 x 64 ms)
   - data 2005h/2006h: the DSP's read position, which ESMGR polls
   - data 2000h = 1 while running; program 0800h loaded, data 1020h = 0800h
   The ring holds 16-bit stereo at 22050 Hz: on the real card the read
   position advances about 5630 bytes per 64 ms, in 32-byte DMA steps.
   Output is 48 kHz, left on the even channel (58), right on the odd (59).
   The real program filters with a 780-word polyphase table; the stand-in
   interpolates linearly (the emulated DSP runs the real program). */
#define SRC_STEP ((uint32_t) (22050.0 * 65536.0 / MST_RATE + 0.5))

static void
src_frame(mst_chip_t *c)
{
    const uint16_t *d   = c->dsp.data;
    int             run = c->dsp_mode == MST_DSP_HLE && (c->io[IO_ASSP_CTRL_B] & 1) && d[0x1020] == 0x0800 && d[0x2000] == 1;

    if (!run) {
        c->src_on     = 0;
        c->src_out[0] = c->src_out[1] = 0.0f;
        return;
    }
    uint32_t base = ((uint32_t) d[0x2002] << 16) | d[0x2001];
    uint32_t end  = ((uint32_t) d[0x2004] << 16) | d[0x2003];
    uint32_t cur  = ((uint32_t) d[0x2006] << 16) | d[0x2005];
    if (end <= base || end - base > 0x100000)
        return;
    if (!c->src_on) {
        c->src_on   = 1;
        c->src_frac = 0;
        memset(c->src_s, 0, sizeof(c->src_s));
        c->assp_hle_pos = base;
    }
    if (cur < base || cur >= end) /* driver moved the ring: restart */
        c->assp_hle_pos = base;

    float f       = (float) c->src_frac / 65536.0f;
    c->src_out[0] = c->src_s[0][0] + (c->src_s[1][0] - c->src_s[0][0]) * f;
    c->src_out[1] = c->src_s[0][1] + (c->src_s[1][1] - c->src_s[0][1]) * f;

    c->src_frac += SRC_STEP;
    while (c->src_frac >= 0x10000) {
        uint32_t p = c->assp_hle_pos;
        c->src_frac -= 0x10000;
        c->src_s[0][0] = c->src_s[1][0];
        c->src_s[0][1] = c->src_s[1][1];
        c->src_s[1][0] = src_read(c, p);
        c->src_s[1][1] = src_read(c, p + 2);
        p += 4;
        if (p >= end)
            p = base;
        c->assp_hle_pos = p;
        /* the position the driver polls moves in 32-byte DMA steps */
        uint32_t rep        = p & ~(uint32_t) 0x1f;
        c->dsp.data[0x2005] = rep & 0xffff;
        c->dsp.data[0x2006] = rep >> 16;
    }
}

/* High-level stand-in for the converter in the capture direction. Block
   at 1080h (page 21h), as ESMGR sets it for Sound Recorder (measured on a
   real MX400):
   - 1080h = 1 while running; program 0800h loaded, 1020h = 0800h
   - 1081h/1082h ring start, 1083h/1084h ring end (03BC0000h-03BC3400h at
     22 kHz, -03BC5600h at 44 kHz), 1085h/1086h the DSP's write position,
     which ESMGR polls; it advances in 32-byte steps
   - 1092h = 4130h (DMA word: bit 14, DSP to host)
   - 1094h/1095h: output/input frames per filter cycle, 000Ch/001Ah
     (48000 x 12/26 = 22154 Hz) and 0016h/0018h (48000 x 22/24 = 44000 Hz);
     the same fields hold 001Ah/000Ch for playback (22050 x 26/12)
   The ring holds 16-bit stereo (the 22 kHz write position moved 5216 bytes
   per 58.6 ms poll). The real program filters with a 6x52 or 11x48 tap
   table; this interpolates linearly. */
static void
cap_frame(mst_chip_t *c, float l, float r)
{
    uint16_t *d   = c->dsp.data;
    int       run = c->dsp_mode == MST_DSP_HLE && (c->io[IO_ASSP_CTRL_B] & 1) && d[0x1020] == 0x0800 && d[0x1080] == 1
        && d[0x1094] && d[0x1095] && d[0x1094] < d[0x1095];

    if (!run) {
        c->cap_on = 0;
        return;
    }
    uint32_t base = ((uint32_t) d[0x1082] << 16) | d[0x1081];
    uint32_t end  = ((uint32_t) d[0x1084] << 16) | d[0x1083];
    if (end <= base || end - base > 0x100000 || ((end - base) & 0x1f))
        return;
    if (!c->cap_on) {
        c->cap_on      = 1;
        c->cap_phase   = 0.0;
        c->cap_n       = 0;
        c->cap_pos     = base;
        c->cap_prev[0] = c->cap_prev[1] = 0.0f;
    }
    double step = (double) d[0x1094] / (double) d[0x1095];
    double ph   = c->cap_phase + step;
    while (ph >= 1.0) {
        ph -= 1.0;
        /* the output instant lies ph/step of an input frame before this one */
        float f                = (float) (1.0 - ph / step);
        float ol               = c->cap_prev[0] + (l - c->cap_prev[0]) * f;
        float or_              = c->cap_prev[1] + (r - c->cap_prev[1]) * f;
        c->cap_buf[c->cap_n++] = (int16_t) (ol >= 1.0f ? 32767 : ol <= -1.0f ? -32768
                                                                             : ol * 32767.0f);
        c->cap_buf[c->cap_n++] = (int16_t) (or_ >= 1.0f ? 32767 : or_ <= -1.0f ? -32768
                                                                               : or_ * 32767.0f);
        if (c->cap_n == 16) {
            uint8_t b[32];
            for (int i = 0; i < 16; i++) {
                b[i * 2]     = (uint8_t) c->cap_buf[i];
                b[i * 2 + 1] = (uint8_t) ((uint16_t) c->cap_buf[i] >> 8);
            }
            if (c->cap_pos < base || c->cap_pos + 32 > end)
                c->cap_pos = base;
            if (c->host.mem_write)
                c->host.mem_write(c->host.priv, c->cap_pos, b, 32);
            c->cap_pos += 32;
            if (c->cap_pos >= end)
                c->cap_pos = base;
            d[0x1085] = c->cap_pos & 0xffff;
            d[0x1086] = c->cap_pos >> 16;
            c->cap_n  = 0;
        }
    }
    c->cap_phase   = ph;
    c->cap_prev[0] = l;
    c->cap_prev[1] = r;
}

static float
apu_sample(mst_chip_t *c, int ch, const float *prev)
{
    apu_rt_t *rt   = &c->rt[ch];
    int       mode = (c->apu[ch][0] >> 4) & 0xf;

    if (mode == APU_DIGITAL_DELAY || mode == APU_INPUT_MIXER) {
        float in = prev[c->apu[ch][11] & 0x3f];
        if (mode == APU_INPUT_MIXER)
            in += prev[(c->apu[ch][11] >> 8) & 0x3f];
        float out            = rt->dly[rt->dly_pos];
        rt->dly[rt->dly_pos] = in * BUS_READ_GAIN;
        rt->dly_pos          = (rt->dly_pos + 1) % BUS_READ_DELAY;
        return out;
    }

    if (!(c->apu[ch][0] & APU_DMA_ENABLE))
        return 0.0f;
    if (mode < APU_16BIT_LINEAR || mode > APU_8BIT_STEREO)
        return 0.0f;
    if (dsp_fed(c, ch, mode)) {
        /* The address still counts on, as on any channel (real card,
           dxdiag DirectSound: ESMGR writes a small value into 58's
           address every 32 ms and reads back about 600h, i.e. the frames
           elapsed; 59's address keeps cycling through its 256-word loop).
           ESMGR times its streams by it. */
        {
            uint32_t st = ((uint32_t) c->apu[ch][3] << 8) | (c->apu[ch][2] >> 8);
            uint32_t a  = apu_addr(c, ch);
            rt->frac += st;
            for (uint32_t k = rt->frac >> 16; k; k--)
                a = apu_next(c, ch, a);
            rt->frac &= 0xffff;
            apu_set_addr(c, ch, a);
        }
        if (c->fm_stub && dos_fm_loaded(c))
            return 0.0f;
        if (c->dsp_mode == MST_DSP_EMULATED)
            return fm_sample(c, ch);
        return c->src_out[ch & 1];
    }

    uint32_t step = ((uint32_t) c->apu[ch][3] << 8) | (c->apu[ch][2] >> 8); /* 8.16 */
    uint32_t a    = apu_addr(c, ch);
    float    s0, s1, f;

    if (mode == APU_8BIT_LINEAR) {
        /* two samples per address unit: sample position = 2 * address */
        uint32_t half = rt->frac >> 15; /* which byte of the word */
        uint32_t a1   = half ? apu_next(c, ch, a) : a;
        s0            = fetch_sample(c, ch, mode, a, (int) half);
        s1            = fetch_sample(c, ch, mode, a1, (int) !half);
        f             = (float) (rt->frac & 0x7fff) / 32768.0f;
    } else {
        s0 = fetch_sample(c, ch, mode, a, 0);
        s1 = fetch_sample(c, ch, mode, apu_next(c, ch, a), 0);
        f  = (float) rt->frac / 65536.0f;
    }

    rt->frac += step;
    for (uint32_t k = rt->frac >> 16; k; k--) {
        /* A one-shot (loop length 0) stops at its end: register 0 reads
           0000h afterwards (real card, DOS-box MIDI: a 441Fh note of 1,142
           words at step 0.6 read 0000h after 41 ms). */
        if (c->apu[ch][7] == 0 && ((a + 1) & 0xffff) == c->apu[ch][6]) {
            apu_set_addr(c, ch, a);
            c->apu[ch][0] = 0;
            rt->running   = 0;
            rt->frac      = 0;
            return s0 + (s1 - s0) * f;
        }
        a = apu_next(c, ch, a);
    }
    rt->frac &= 0xffff;
    apu_set_addr(c, ch, a);
    prefetch_wrap(c, ch, mode, a);

    return s0 + (s1 - s0) * f;
}

/* DSP-fed channels with the emulated DSP.
   The kernel's interrupts 8/9/10 ("FM channel 57/59/61", datasheet table 10)
   refill channel pairs 56/57, 58/59 and 60/61: each handler mixes 16 words
   and copies them into the pair's WaveCache words (DSP data 05C0h/05D0h/
   05E0h = WaveCache 1C0h/1D0h/1E0h). GUESS (not measured): the 16 words are
   8 interleaved frames, even words for the even channel, and the pair asks
   for the next 16 every 8 frames. The line is taken over when the request
   goes out, so the DSP has 8 frames to refill it. */
#define FM_FRAMES   8
#define FM_IRQ_BASE 8

static float
fm_sample(mst_chip_t *c, int ch)
{
    int p = (ch - 56) >> 1;
    return (float) (int16_t) c->fm_line[p][c->fm_pos[p] * 2 + (ch & 1)] / 32768.0f;
}

static void
fm_frame(mst_chip_t *c)
{
    for (int p = 0; p < 3; p++) {
        int a = 56 + p * 2, b = a + 1;
        int ma = (c->apu[a][0] >> 4) & 0xf, mb = (c->apu[b][0] >> 4) & 0xf;
        int on_a = c->rt[a].running && dsp_fed(c, a, ma);
        if (!(on_a || (c->rt[b].running && dsp_fed(c, b, mb))))
            continue;
        /* Advance at the channels' own rate: the Windows rate converter's
           pair runs at step 1.0, the DOS FM pair at 0.25 (12 kHz), as the
           real card's refills come at the channel rate. */
        int      ch   = on_a ? a : b;
        uint32_t step = ((uint32_t) c->apu[ch][3] << 8) | (c->apu[ch][2] >> 8);
        c->fm_frac[p] += step ? step : 0x10000;
        if (c->fm_frac[p] < 0x10000)
            continue;
        c->fm_frac[p] -= 0x10000;
        if (c->fm_frac[p] >= 0x10000)
            c->fm_frac[p] &= 0xffff;
        if (++c->fm_pos[p] >= FM_FRAMES) {
            c->fm_pos[p] = 0;
            memcpy(c->fm_line[p], &c->wc[0x1c0 + p * 16], sizeof(c->fm_line[p]));
            mdsp_irq(&c->dsp, FM_IRQ_BASE + p);
        }
    }
}

/* about 19 million DSP instructions a second (measured on an MX400) */
#define DSP_STEPS_PER_FRAME 398

static void
dsp_frame(mst_chip_t *c, int adc)
{
    if (c->dsp_mode != MST_DSP_EMULATED || !(c->io[IO_ASSP_CTRL_B] & 1))
        return;
    fm_frame(c);
    if (adc)
        mdsp_irq(&c->dsp, 5); /* ring-bus input: one frame per interrupt */
    mdsp_run(&c->dsp, DSP_STEPS_PER_FRAME);
}

static uint16_t
dsp_io_in(void *priv, uint16_t port)
{
    const mst_chip_t *c = priv;
    if ((port & 0xf000) == 0x0000) /* table 8: FM; 0000h index, 0001h data */
        return (port & 1) ? c->fm_data : c->fm_index;
    if ((port & 0xf000) == 0x2000) /* table 8: ring-bus input; 2000h left, 2004h right */
        return (uint16_t) c->adc_cur[(port & 4) ? 1 : 0];
    return 0; /* ring bus, ADC, I2S, S/PDIF inputs: nothing connected */
}

static void
dsp_io_out(void *priv, uint16_t port, uint16_t val)
{
    mst_chip_t *c = priv;
    if ((port & 0xf000) == 0x5000) { /* table 8: ASSP-to-host IRQ */
        c->assp_host_irq |= val & 0xff;
        if (c->assp_host_irq)
            mst_ext_irq(c, HSTAT_ASSP, 1);
    }
    /* ring bus out, S/PDIF, DSP serial, stop clock: not modelled */
}

static void
dsp_dma_read(void *priv, uint32_t addr, uint8_t *buf, int n)
{
    mst_chip_t *c = priv;
    if (c->host.mem_read)
        c->host.mem_read(c->host.priv, addr, buf, n);
}

static void
dsp_dma_write(void *priv, uint32_t addr, const uint8_t *buf, int n)
{
    mst_chip_t *c = priv;
    if (c->host.mem_write)
        c->host.mem_write(c->host.priv, addr, buf, n);
}

static void
dsp_log(void *priv, const char *msg)
{
    mst_log((mst_chip_t *) priv, "%s", msg);
}

/* Ring bus destination (0x34): bits 6-4 DirectSound destination, 2-0 ASSP
   destination; 1 = DAC (data sheet; Linux writes 0xc090). */
#define RB_DEST_DAC 1

/* ADC destination (34h bits 14:12): 5 = ASSP input */
#define RB_DEST_ASSP 5

int
mst_capture_active(const mst_chip_t *c)
{
    uint16_t rbdest = c->io[IO_RB_DEST] | (c->io[IO_RB_DEST + 1] << 8);
    return ((rbdest >> 12) & 7) == RB_DEST_ASSP && c->dsp_mode != MST_DSP_OFF && (c->io[IO_ASSP_CTRL_B] & 1);
}

void
mst_run_block(mst_chip_t *c, float *out)
{
    uint16_t rbdest    = c->io[IO_RB_DEST] | (c->io[IO_RB_DEST + 1] << 8);
    int      ds_to_dac = ((rbdest >> 4) & 7) == RB_DEST_DAC;
    int      active[MST_NR_APUS], nact = 0;
    int      adc = mst_capture_active(c);

    if (adc) {
        if (c->host.adc)
            c->host.adc(c->host.priv, c->adc_l, c->adc_r, MST_BLOCK);
        else
            memset(c->adc_l, 0, sizeof(c->adc_l)), memset(c->adc_r, 0, sizeof(c->adc_r));
    }

    for (int ch = 0; ch < MST_NR_APUS; ch++)
        if (c->rt[ch].running)
            active[nact++] = ch;

    for (int i = 0; i < MST_BLOCK; i++) {
        const float *prev = c->bus[c->bus_cur ^ 1];
        float       *bus  = c->bus[c->bus_cur];
        float        dl = 0.0f, dr = 0.0f;

        memset(bus, 0, sizeof(c->bus[0]));
        src_frame(c);
        if (adc) {
            float al = c->adc_l[i], ar = c->adc_r[i];
            c->adc_cur[0] = (int16_t) (al >= 1.0f ? 32767 : al <= -1.0f ? -32768
                                                                        : al * 32767.0f);
            c->adc_cur[1] = (int16_t) (ar >= 1.0f ? 32767 : ar <= -1.0f ? -32768
                                                                        : ar * 32767.0f);
            cap_frame(c, al, ar);
        } else
            c->cap_on = 0;
        dsp_frame(c, adc);
        for (int k = 0; k < nact; k++) {
            int ch = active[k];
            atfp_frame(c, ch);
            float s = apu_sample(c, ch, prev);
            if (s == 0.0f)
                continue;
            s *= apu_gain(c, ch);
            /* Effect sends (measured): reg 2 bits 7-6 pick send bus 24h-27h,
               bit 5 also feeds the next one (27h wraps to 24h). Mono, after
               the amplitude, about unity at the driver's reg 8 low byte (00h,
               ESS's "effect gain"; its scale is not measured yet). */
            {
                int e = (c->apu[ch][2] >> 6) & 3;
                bus[BUS_FX_SEND + e] += s;
                if (c->apu[ch][2] & 0x0020)
                    bus[BUS_FX_SEND + ((e + 1) & 3)] += s;
            }
            if (c->apu[ch][2] & 0x0008) {
                float g[4];
                int   b = (c->apu[ch][2] & 7) << 2;
                apu_pan_submix(c, ch, g);
                for (int j = 0; j < 4; j++)
                    bus[b + j] += s * g[j];
            } else {
                float pl, pr;
                apu_pan_direct(c, ch, &pl, &pr);
                dl += s * pl;
                dr += s * pr;
            }
        }
        out[i * 4 + 0] = ds_to_dac ? dl + bus[BUS_DAC_L] : 0.0f;
        out[i * 4 + 1] = ds_to_dac ? dr + bus[BUS_DAC_R] : 0.0f;
        out[i * 4 + 2] = bus[BUS_REAR_L];
        out[i * 4 + 3] = bus[BUS_REAR_R];
        c->bus_cur ^= 1;
    }
    c->sample_count += MST_BLOCK;
}

/* ------------------------------------------------------------------ */
/* Indexed data registers                                              */
/* ------------------------------------------------------------------ */

static uint16_t
idr_read(mst_chip_t *c, int idx)
{
    idx &= NR_IDRS - 1;
    if (idx == IDR_APU_DATA) {
        int p = c->idr[IDR_CRAM_PTR], ch = (p >> 4) & 0x3f;
        /* registers 4 and 5 read the current address as it stands between
           blocks; register 4's low byte reads its fraction while the
           channel plays (real card, dxdiag DirectSound: 4056h, 4174h,
           20B2h... where 4000h/2000h was written) */
        if (((p & 0xf) == 4 || (p & 0xf) == 5) && c->rt[ch].running) {
            int      mode = (c->apu[ch][0] >> 4) & 0xf;
            uint32_t a    = apu_addr(c, ch);
            uint32_t fr   = c->rt[ch].frac & 0xffff;
            if (c->host.subframes && mode >= APU_16BIT_LINEAR && mode <= APU_8BIT_STEREO
                && (c->apu[ch][0] & APU_DMA_ENABLE)) {
                double   sub = c->host.subframes(c->host.priv);
                uint32_t st  = ((uint32_t) c->apu[ch][3] << 8) | (c->apu[ch][2] >> 8);
                uint64_t f   = (uint64_t) fr + (uint64_t) (st * sub);
                for (uint64_t k = f >> 16; k; k--)
                    a = apu_next(c, ch, a);
                fr = (uint32_t) (f & 0xffff);
            }
            if ((p & 0xf) == 5)
                return a & 0xffff;
            return ((a >> 8) & 0xff00) | ((fr >> 8) & 0xff);
        }
        return c->apu[ch][p & 0xf];
    }
    return c->idr[idx];
}

static void
idr_write(mst_chip_t *c, int idx, uint16_t val)
{
    idx &= NR_IDRS - 1;
    if (idx == IDR_APU_DATA) {
        /* while IDR 2 is non-zero, each data write steps the pointer down
           one register: ESMGR sets IDR 2 = 001Fh (its channel 58/59/62/63
           set-up) or FFFFh (DOS-box MIDI notes), points at register 13 and
           writes 13 or 14 words, ending with register 0 (as traced on a real
           card). With IDR 2 = 0 the pointer stays put: ES197X's
           write-and-verify loop and its double register-0 writes rely on
           that. */
        int p = c->idr[IDR_CRAM_PTR];
        apu_write(c, (p >> 4) & 0x3f, p & 0xf, val);
        if (c->idr[2])
            c->idr[IDR_CRAM_PTR] = (uint16_t) ((p & ~0x3ff) | ((p - 1) & 0x3ff));
        return;
    }
    c->idr[idx] = val;
    if (idx == IDR_TIMER || idx == IDR_BOB_EN || idx == IDR_BOB_START)
        update_bob(c);
}

/* ------------------------------------------------------------------ */
/* ASSP memory ports                                                   */
/* ------------------------------------------------------------------ */

static uint16_t
assp_rd(mst_chip_t *c)
{
    int space = (c->assp_index >> 16) & 3;
    return mdsp_host_read(&c->dsp, space == ASSP_SPACE_PROG ? 2 : 3, c->assp_index & 0xffff);
}

static void
assp_wr(mst_chip_t *c, uint16_t v)
{
    int space = (c->assp_index >> 16) & 3;
    mdsp_host_write(&c->dsp, space == ASSP_SPACE_PROG ? 2 : 3, c->assp_index & 0xffff, v);
}

static void
assp_advance(mst_chip_t *c)
{
    c->assp_index = (c->assp_index & 0x30000) | ((c->assp_index + 1) & 0xffff);
}

/* ------------------------------------------------------------------ */
/* Resets                                                              */
/* ------------------------------------------------------------------ */

static void
reset_ds(mst_chip_t *c)
{
    apu_stop_all(c);
    memset(c->apu, 0, sizeof(c->apu));
    c->wp_irq = 0;
}

static void
reset_chip(mst_chip_t *c)
{
    reset_ds(c);
    memset(c->io, 0, sizeof(c->io));
    memset(c->idr, 0, sizeof(c->idr));
    c->idr_index     = 0;
    c->wc_index      = 0;
    c->wc_control    = 0;
    c->host_irq_stat = 0;
    c->sample_count  = 0;
    c->ac97_data     = 0;
    c->gpio_data = c->gpio_mask = c->gpio_dir = 0;
    c->assp_index                             = 0;
    c->assp_host_irq                          = 0;
    c->dsp_on                                 = 0;
    c->dsp.running                            = 0;
    update_bob(c);
    update_irq(c);
}

void
mst_reset(mst_chip_t *c)
{
    reset_chip(c);
    memset(c->wc, 0, sizeof(c->wc));
    c->host_irq_ctrl = 0;
    update_irq(c);
}

/* ------------------------------------------------------------------ */
/* I/O BAR                                                             */
/* ------------------------------------------------------------------ */

static uint16_t
io_read16(mst_chip_t *c, uint32_t a)
{
    switch (a) {
        case IO_IDR_DATA:
            return idr_read(c, c->idr_index);
        case IO_IDR_INDEX:
            return c->idr_index;
        case IO_WP_IRQ:
            return c->wp_irq;
        case IO_SAMPLE_COUNT:
            return (uint16_t) (c->sample_count + (c->host.subframes ? (int) c->host.subframes(c->host.priv) : 0));
        case IO_WC_INDEX:
            return c->wc_index;
        case IO_WC_DATA:
            return c->wc[c->wc_index & (WC_REGS - 1)];
        case IO_WC_CONTROL:
            return c->wc_control;
        case IO_HOST_IRQ_CTRL:
            return c->host_irq_ctrl;
        case IO_HOST_IRQ_STAT:
            return c->host_irq_stat | (c->io[IO_HOST_IRQ_STAT + 1] << 8);
        case IO_AC97_CMD:
            return 0x0000; /* never busy */
        case IO_ASSP_HOST_IRQ:
            return c->assp_host_irq | (c->io[IO_ASSP_HOST_IRQ + 1] << 8);
        case IO_AC97_DATA:
            return c->ac97_data;
        case IO_GPIO_DATA:
            /* bit 15 docking status (0: not docked); bits 14-12 read 1 on
               a real MX400 (77F4h after the Linux driver set it up) */
            return 0x7000 | (c->gpio_data & 0x0fff);
        case IO_GPIO_MASK:
            return c->gpio_mask;
        case IO_GPIO_DIR:
            return c->gpio_dir;
        case IO_ASSP_INDEX:
            return c->assp_index & 0xffff;
        case IO_ASSP_MEMSEL:
            return (c->assp_index >> 16) & 3;
        default:
            return c->io[a] | (c->io[a + 1] << 8);
    }
}

static uint8_t
io_read8(mst_chip_t *c, uint32_t a)
{
    switch (a) {
        case IO_HOST_IRQ_STAT:
            return c->host_irq_stat;
        case IO_AC97_CMD:
            return 0x00; /* never busy */
        case IO_ASSP_HOST_IRQ:
            return c->assp_host_irq;
        case IO_HOST_IRQ_STAT + 1: /* 0x1b: hardware volume control */
        default:
            break;
    }
    uint16_t w = io_read16(c, a & ~1u);
    return (a & 1) ? (w >> 8) : (w & 0xff);
}

static void
io_write16(mst_chip_t *c, uint32_t a, uint16_t v)
{
    switch (a) {
        case IO_IDR_DATA:
            idr_write(c, c->idr_index, v);
            return;
        case IO_IDR_INDEX:
            c->idr_index = v;
            return;
        case IO_WP_IRQ:
            c->wp_irq &= ~v; /* write 1 to clear */
            if (!(c->wp_irq & 1)) {
                c->host_irq_stat &= ~HSTAT_DS;
                update_irq(c);
            }
            return;
        case IO_SAMPLE_COUNT:
            return;
        case IO_WC_INDEX:
            c->wc_index = v & 0x1ff;
            return;
        case IO_WC_DATA:
            /* ES197X rewrites the WaveCache bases on every interrupt with
               the same values; dropping the APU caches then would lose the
               read-ahead the chip keeps. Only a change moves the data. */
            if (c->wc[c->wc_index & (WC_REGS - 1)] != v) {
                c->wc[c->wc_index & (WC_REGS - 1)] = v;
                for (int i = 0; i < MST_NR_APUS; i++) {
                    c->rt[i].line_valid = 0;
                    c->rt[i].wrap_valid = 0;
                }
            }
            return;
        case IO_WC_CONTROL:
            c->wc_control = v;
            return;
        case IO_HOST_IRQ_CTRL:
            if ((v & HIRQ_RESET_MAESTRO) && !(c->host_irq_ctrl & HIRQ_RESET_MAESTRO))
                reset_chip(c);
            else if ((v & HIRQ_RESET_DS) && !(c->host_irq_ctrl & HIRQ_RESET_DS))
                reset_ds(c);
            c->host_irq_ctrl = v;
            update_irq(c);
            return;
        case IO_AC97_DATA:
            c->ac97_data = v;
            return;
        case IO_GPIO_DATA:
            c->gpio_data = (c->gpio_data & c->gpio_mask) | (v & ~c->gpio_mask);
            return;
        case IO_GPIO_MASK:
            c->gpio_mask = v;
            return;
        case IO_GPIO_DIR:
            c->gpio_dir = v;
            return;
        case IO_ASSP_INDEX:
            c->assp_index = (c->assp_index & 0x30000) | v;
            return;
        case IO_ASSP_MEMSEL:
            c->assp_index = (c->assp_index & 0xffff) | ((uint32_t) (v & 3) << 16);
            return;
        default:
            c->io[a]     = v & 0xff;
            c->io[a + 1] = v >> 8;
            return;
    }
}

static void
io_write8(mst_chip_t *c, uint32_t a, uint8_t v)
{
    switch (a) {
        case IO_HOST_IRQ_STAT:
            c->host_irq_stat &= ~v; /* write 1 to clear */
            if (v & HSTAT_DS)
                c->wp_irq &= ~1;
            update_irq(c);
            return;
        case IO_AC97_CMD:
            {
                int codec = ((c->io[IO_SDO_DEST] & 3) == 1) ? 1 : 0;
                if (v & 0x80)
                    c->ac97_data = c->host.codec_read ? c->host.codec_read(c->host.priv, codec, v & 0x7e) : 0xffff;
                else if (c->host.codec_write)
                    c->host.codec_write(c->host.priv, codec, v & 0x7e, c->ac97_data);
                return;
            }
        case IO_ASSP_HOST_IRQ:
            c->assp_host_irq &= ~v;
            if (!c->assp_host_irq)
                mst_ext_irq(c, HSTAT_ASSP, 0);
            return;
        case IO_ASSP_HOSTW_DA:
            /* Datasheet: interrupts the ASSP. Test programs on a real MX400
               saw no DSP interrupt from it; ESMGR does not use it. */
            c->io[a] = v;
            return;
        case IO_ASSP_CTRL_B:
            c->io[a] = v;
            if ((v & 1) && !c->dsp_on)
                mdsp_reset(&c->dsp); /* start at 0000h */
            c->dsp_on = v & 1;
            return;
        default:
            break;
    }
    /* registers whose byte halves are independent */
    if (a >= 0x1b && a <= 0x1f) {
        c->io[a] = v;
        return;
    }
    if (a >= 0x90 || a == IO_ASSP_HOSTW_IX || (a >= IO_RB_DEST && a < IO_RB_DEST + 0x0c)) {
        c->io[a] = v;
        return;
    }
    uint16_t w = io_read16(c, a & ~1u);
    if (a & 1)
        w = (w & 0x00ff) | (v << 8);
    else
        w = (w & 0xff00) | v;
    io_write16(c, a & ~1u, w);
}

void
mst_fm_write(mst_chip_t *c, int port, uint8_t val)
{
    switch (port & 3) {
        case 0:
            c->fm_index = val;
            break;
        case 2:
            c->fm_index = 0x100 | val;
            break;
        default:
            c->fm_data = val;
            if (c->dsp_mode == MST_DSP_EMULATED && (c->io[IO_ASSP_CTRL_B] & 1))
                mdsp_irq(&c->dsp, 1);
            break;
    }
}

void
mst_set_fm_stub(mst_chip_t *c, int on)
{
    c->fm_stub = on;
}

int
mst_dos_fm_loaded(const mst_chip_t *c)
{
    return dos_fm_loaded(c);
}

void
mst_set_dsp_mode(mst_chip_t *c, int mode)
{
    c->dsp_mode = mode;
}

uint32_t
mst_io_read(mst_chip_t *c, uint32_t addr, int len)
{
    addr &= MST_IO_SIZE - 1;

    if (addr == IO_ASSP_DATA) {
        uint32_t v = assp_rd(c);
        /* With the high-level stand-in, the words that ESMGR reads back from
           the running kernel as "done" flags (data 1039h/103Bh/103Dh, 1 on a
           real MX400 every time) read as 1 while the DSP is out of reset
           (control B bit 0). The emulated DSP sets them itself. */
        if (c->dsp_mode == MST_DSP_HLE && ((c->assp_index >> 16) & 3) == ASSP_SPACE_DATA && (c->io[IO_ASSP_CTRL_B] & 1)) {
            uint16_t a = c->assp_index & 0xffff;
            if (a == 0x1039 || a == 0x103b || a == 0x103d)
                v = 1;
        }
        assp_advance(c);
        return v;
    }
    if (addr == IO_ASSP_INDEX && len == 4)
        return c->assp_index;
    switch (len) {
        case 1:
            return io_read8(c, addr);
        case 2:
            if (addr & 1)
                return io_read8(c, addr) | (io_read8(c, addr + 1) << 8);
            return io_read16(c, addr);
        default:
            return mst_io_read(c, addr, 2) | (mst_io_read(c, (addr + 2) & 0xff, 2) << 16);
    }
}

void
mst_io_write(mst_chip_t *c, uint32_t addr, uint32_t val, int len)
{
    addr &= MST_IO_SIZE - 1;

    if (addr == IO_ASSP_DATA) {
        assp_wr(c, val & 0xffff);
        assp_advance(c);
        return;
    }
    if (addr == IO_ASSP_INDEX && len == 4) {
        c->assp_index = val & 0x3ffff;
        return;
    }
    switch (len) {
        case 1:
            io_write8(c, addr, val);
            return;
        case 2:
            if (addr & 1) {
                io_write8(c, addr, val & 0xff);
                io_write8(c, addr + 1, val >> 8);
            } else if (addr == IO_HOST_IRQ_STAT || addr == IO_AC97_CMD) {
                /* the MX400 9x driver issues AC'97 commands as 16-bit
                   writes to 30h (e.g. 0018h = write register 18h) */
                io_write8(c, addr, val & 0xff);
                io_write8(c, addr + 1, val >> 8);
            } else
                io_write16(c, addr, val);
            return;
        default:
            if (addr == IO_AC97_CMD) { /* data (32h) before the command */
                mst_io_write(c, IO_AC97_DATA, val >> 16, 2);
                mst_io_write(c, IO_AC97_CMD, val & 0xffff, 2);
                return;
            }
            mst_io_write(c, addr, val & 0xffff, 2);
            mst_io_write(c, (addr + 2) & 0xff, val >> 16, 2);
            return;
    }
}

/* ------------------------------------------------------------------ */

mst_chip_t *
mst_create(const mst_host_t *host)
{
    mst_chip_t *c = calloc(1, sizeof(mst_chip_t));

    c->host       = *host;
    c->dsp.pshift = 1; /* GUESS: power-on product shift; with it ESMGR's rate converter has the
                           unity gain measured on the real card */
    c->dsp.host.priv      = c;
    c->dsp.host.io_in     = dsp_io_in;
    c->dsp.host.io_out    = dsp_io_out;
    c->dsp.host.dma_read  = dsp_dma_read;
    c->dsp.host.dma_write = dsp_dma_write;
    c->dsp.host.log       = dsp_log;
    c->dsp.wcache         = c->wc;
    mst_reset(c);
    return c;
}

void
mst_destroy(mst_chip_t *c)
{
    free(c);
}

int
mst_debug_active_apus(const mst_chip_t *c)
{
    int n = 0;

    for (int i = 0; i < MST_NR_APUS; i++)
        n += !!c->rt[i].running;
    return n;
}

uint16_t
mst_debug_apu_reg(const mst_chip_t *c, int apu, int reg)
{
    return c->apu[apu & 0x3f][reg & 0xf];
}

uint16_t
mst_debug_assp_word(const mst_chip_t *c, int space, uint32_t addr)
{
    return mdsp_host_read((mdsp_t *) &c->dsp, space == ASSP_SPACE_PROG ? 2 : 3, addr & 0xffff);
}

void *
mst_debug_dsp(mst_chip_t *c)
{
    return &c->dsp;
}
