/*
 * 86Box    A hypervisor and IBM PC system emulator that specializes in
 *          running old operating systems and software designed for IBM
 *          PC systems and compatibles from 1981 through fairly recent
 *          system designs based on the PCI bus.
 *
 *          This file is part of the 86Box distribution.
 *
 *          ESS Maestro-2E (ES1978) PCI audio, in two forms:
 *
 *          - ESS's reference design (subsystem 125D:1978), for ESS's own
 *            Maestro-2E drivers, which install Sensaura 3D on every
 *            Maestro-2E;
 *          - the Diamond Monster Sound MX400 (subsystem 1092:4000), whose
 *            "Canyon3D" ES1970 is a Maestro-2E as far as every driver can
 *            tell: same PCI ID, chip told apart only by the revision.
 *
 *          This file connects the chip model (snd_maestro_core.c) to
 *          86Box: PCI identity and the I/O BAR, bus-master reads, the
 *          interrupt line, the Bob timer, the AC'97 codec, the host's
 *          audio input and the sound output, and the chip's legacy
 *          devices: the Sound Blaster Pro (86Box's SB Pro DSP and mixer),
 *          FM (an OPL3 standing in for the DSP's FM program) and the
 *          MPU-401.
 *
 *          The on-chip DSP runs the programs the drivers upload, in an
 *          interpreter (snd_maestro_dsp.c), or, selectably, through a
 *          high-level stand-in for the rate converter that Windows system
 *          sounds and recording depend on. Sensaura's 3D positioning runs
 *          on the host in the Windows drivers. The MX400's rear outputs
 *          can be mixed into the stereo output.
 *
 *          Not modelled: the game port, S/PDIF and the second AC'97 codec.
 *
 * Authors: Z2k Retro and contributors.
 *
 *          Copyright 2026 Z2k Retro.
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
#include "cpu.h"
#include <86box/device.h>
#include <86box/dma.h>
#include <86box/io.h>
#include <86box/mem.h>
#include <86box/pci.h>
#include <86box/timer.h>
#include <86box/sound.h>
#include <86box/snd_ac97.h>
#include <86box/snd_opl.h>
#include <86box/snd_mpu401.h>
#include <86box/snd_sb.h>
#include <86box/pic.h>
#include <86box/plat_unused.h>
#include <86box/plat.h>
#include <86box/path.h>

#include "snd_maestro_core.h"

#define SPK_HOLD     1024 /* PC speaker hold filter delay, samples */

#define MST_VENDOR   0x125d
#define MST_DEVICE   0x1978
#define MST_REVISION 0x10 /* as read from a real MX400 */

enum {
    MST_MODEL_ESS   = 0,
    MST_MODEL_MX400 = 1
};

typedef struct maestro_t {
    mst_chip_t   *chip;
    ac97_codec_t *codec;
    int           model;
    int           rear_mix;

    uint8_t  pci_regs[256];
    uint8_t  pci_slot;
    uint8_t  irq_state;
    uint16_t bar0;
    uint16_t io_mapped;

    pc_timer_t block_timer;
    double     spk_line[2][SPK_HOLD]; /* PC speaker hold filter: delay line */
    double     spk_last[2], spk_base[2];
    int        spk_pos[2], spk_run[2];
    pc_timer_t bob_timer;
    uint64_t   block_latch;
    uint64_t   bob_period;
    uint32_t   frames;

#ifdef ENABLE_MAESTRO_LOG
    FILE *logf;   /* diagnostic log */
    FILE *tracef; /* register trace */
#endif

    /* the host's audio input (Line In / Mic), as sound.c hands it over */
#define IN_RING 32768
    int16_t           in_ring[IN_RING * 2];
    volatile uint32_t in_wr, in_rd;
    double            in_frac;
    int               in_rate, in_primed, in_started, in_idle;

    /* legacy DOS audio (config 40h/50h) */
    int      dos_fm; /* option: legacy FM through 86Box's OPL3 */
    fm_drv_t opl;
    int      fm_io; /* 388h-38Bh claimed */
    mpu_t   *mpu;
    uint16_t mpu_io; /* MPU-401 base in use, 0 = off */
    sb_t    *sb;     /* Sound Blaster Pro (DSP + CT1345 mixer), NULL if the option is off */
    uint16_t sb_io;  /* its base in use, 0 = off */
    int      sb_irq, sb_dma;

    float   out[MST_BLOCK * 4];
    int16_t ring[MST_BLOCK * 8 * 2];
    int     ring_rd, ring_n;
    int16_t last[2];

    int32_t    buffer[SOUNDBUFLEN * 2];
    void      *src_snd;   /* the card's output stream */
    const int *clock;     /* its sample clock */
    void      *src_music; /* the OPL3 stand-in's stream */
    int        pos;
} maestro_t;

/* ------------------------------------------------------------------ */
/* Host side of the chip model                                         */
/* ------------------------------------------------------------------ */

static void
host_mem_read(void *priv, uint32_t addr, uint8_t *buf, uint32_t len)
{
    const maestro_t *dev = (maestro_t *) priv;

    if (dev->pci_regs[0x04] & PCI_COMMAND_L_BM)
        dma_bm_read(addr, buf, len, 4);
    else
        memset(buf, 0, len);
}

static void
host_mem_write(void *priv, uint32_t addr, const uint8_t *buf, uint32_t len)
{
    const maestro_t *dev = (maestro_t *) priv;

    if (dev->pci_regs[0x04] & PCI_COMMAND_L_BM)
        dma_bm_write(addr, buf, len, 4);
}

/* Sound Blaster interrupt. On the chip it is status bit 0 of 1Ah and goes
   out on INTA# when 18h bit 0 is set. Under Windows, ESMGR's INTA# handler
   (ESMGR.VXD 19414h) reads 1Ah and 18h, clears 18h bit 0 and hands the
   Sound Blaster event to its DOS-box virtualisation, which raises the
   IRQ in the DOS box. In plain DOS, MX400.COM also sets 18h bit 0 and
   AECU.SYS steers the chipset so the game sees its ISA IRQ; 86Box's
   chipsets don't do that, so the ISA IRQ is raised directly while no
   Windows driver is present (18h has none of the DirectSound / ASSP /
   hardware volume enables 04h, 10h, 40h that the Windows driver sets). */
static void
maestro_sb_irq(void *priv, int set)
{
    maestro_t *dev = (maestro_t *) priv;
    sb_dsp_t  *dsp = &dev->sb->dsp;
    int        win = !!(mst_io_read(dev->chip, 0x18, 2) & 0x54);

    if (set && !win)
        picint(1 << dsp->sb_irqnum);
    else
        picintc(1 << dsp->sb_irqnum);
    mst_ext_irq(dev->chip, 0x01, set);
}

static void
host_set_irq(void *priv, int level)
{
    maestro_t *dev = (maestro_t *) priv;

    if (level)
        pci_set_irq(dev->pci_slot, PCI_INTA, &dev->irq_state);
    else
        pci_clear_irq(dev->pci_slot, PCI_INTA, &dev->irq_state);
}

/* frames of the next block already elapsed since the last one ran */
static double
host_subframes(void *priv)
{
    const maestro_t *dev = (const maestro_t *) priv;
    if (!dev->block_latch || !timer_is_on((pc_timer_t *) &dev->block_timer))
        return 0.0;
    uint64_t rem = timer_get_remaining_u64((pc_timer_t *) &dev->block_timer);
    if (rem > dev->block_latch)
        rem = dev->block_latch;
    return (double) (dev->block_latch - rem) * MST_BLOCK / (double) dev->block_latch;
}

static void
host_timer_arm(void *priv, double period_us)
{
    maestro_t *dev = (maestro_t *) priv;

    timer_disable(&dev->bob_timer);
    dev->bob_period = (period_us > 0.0) ? (uint64_t) ((double) TIMER_USEC * period_us) : 0;
    if (dev->bob_period)
        timer_set_delay_u64(&dev->bob_timer, dev->bob_period);
}

static uint16_t
host_codec_read(void *priv, int codec, uint8_t reg)
{
    const maestro_t *dev = (maestro_t *) priv;

    /* No second codec yet: the secondary AC-link reads as unconnected. */
    if (codec || !dev->codec)
        return 0xffff;
    return ac97_codec_readw(dev->codec, reg);
}

static void
host_codec_write(void *priv, int codec, uint8_t reg, uint16_t val)
{
    const maestro_t *dev = (maestro_t *) priv;

#ifdef ENABLE_MAESTRO_LOG
    if (dev->logf) {
        fprintf(dev->logf, "Maestro: [%9.3f] codec%d %02x <- %04x\n", (double) dev->frames / MST_RATE, codec, reg, val);
        fflush(dev->logf);
    }
#endif
    if (!codec && dev->codec)
        ac97_codec_writew(dev->codec, reg, val);
}

#ifdef ENABLE_MAESTRO_LOG
static void
host_log(void *priv, const char *msg)
{
    const maestro_t *dev = (maestro_t *) priv;

    if (dev->logf) {
        fputs(msg, dev->logf);
        fflush(dev->logf);
    }
}
#endif

static void
maestro_bob_timer(void *priv)
{
    maestro_t *dev = (maestro_t *) priv;

    if (dev->bob_period)
        timer_advance_u64(&dev->bob_timer, dev->bob_period);
    mst_timer_expired(dev->chip);
}

/* ------------------------------------------------------------------ */
/* Sound output                                                        */
/* ------------------------------------------------------------------ */

static inline int16_t
to_s16(float v)
{
    int s = (int) lrintf(v * 32768.0f);
    return (s > 32767) ? 32767 : ((s < -32768) ? -32768 : s);
}

static void
maestro_update(maestro_t *dev)
{
    const int clk = SOUND_CLOCK(dev->clock, sound_pos_global);

    for (; dev->pos < clk; dev->pos++) {
        if (dev->ring_n > 0) {
            dev->last[0] = dev->ring[dev->ring_rd * 2];
            dev->last[1] = dev->ring[dev->ring_rd * 2 + 1];
            dev->ring_rd = (dev->ring_rd + 1) % (MST_BLOCK * 8);
            dev->ring_n--;
        }
        dev->buffer[dev->pos * 2]     = dev->last[0];
        dev->buffer[dev->pos * 2 + 1] = dev->last[1];
    }
}

/* The host's input, as sound.c hands it over. Kept within a quarter
   second of the ADC. */
static void
maestro_in_put_buffer(int16_t *buffer, int len, void *priv)
{
    maestro_t *dev      = (maestro_t *) priv;
    const int  cap_rate = sound_backend_input_get_rate();

    if (!dev->in_started)
        return;
    dev->in_rate = (cap_rate > 0) ? cap_rate : SOUND_FREQ;
    for (int c = 0; c < len; c++) {
        const uint32_t i = dev->in_wr % IN_RING;

        dev->in_ring[i * 2]     = buffer[c * 2];
        dev->in_ring[i * 2 + 1] = buffer[c * 2 + 1];
        dev->in_wr++;
    }
    uint32_t keep = (uint32_t) (dev->in_rate / 4);
    if (keep > IN_RING / 2)
        keep = IN_RING / 2;
    if (dev->in_wr - dev->in_rd > keep) {
        dev->in_rd   = dev->in_wr - keep / 2;
        dev->in_frac = 0.0;
    }
}

/* One frame of the host's input at 48 kHz (linear interpolation; silence
   until 40 ms is in hand, as the host's input arrives in 20 ms blocks). */
static void
maestro_in_frame(maestro_t *dev, float *l, float *r)
{
    const uint32_t avail = dev->in_wr - dev->in_rd;

    if (!dev->in_started) {
        *l = *r = 0.0f;
        return;
    }
    if (!dev->in_primed && dev->in_rate && avail >= (uint32_t) (dev->in_rate / 25))
        dev->in_primed = 1;
    if (!dev->in_primed || avail < 2) {
        dev->in_primed = 0;
        *l = *r = 0.0f;
        return;
    }
    const uint32_t i0 = dev->in_rd % IN_RING, i1 = (dev->in_rd + 1) % IN_RING;
    const float    f = (float) dev->in_frac;

    *l = (dev->in_ring[i0 * 2] + (dev->in_ring[i1 * 2] - dev->in_ring[i0 * 2]) * f) / 32768.0f;
    *r = (dev->in_ring[i0 * 2 + 1] + (dev->in_ring[i1 * 2 + 1] - dev->in_ring[i0 * 2 + 1]) * f) / 32768.0f;
    dev->in_frac += (double) dev->in_rate / 48000.0;
    while (dev->in_frac >= 1.0 && dev->in_wr - dev->in_rd > 1) {
        dev->in_frac -= 1.0;
        dev->in_rd++;
    }
    if (dev->in_frac >= 1.0)
        dev->in_frac = 0.0;
}

/* Open the host's input while the chip records with the record select on
   Mic (0) or Line In (4), and close it half a second after that stops, so
   a driver that restarts recording does not reopen the device each time. */
static void
maestro_in_update(maestro_t *dev)
{
    uint16_t sel  = dev->codec ? ac97_codec_readw(dev->codec, 0x1a) : 0x0101;
    int      want = mst_capture_active(dev->chip)
        && (((sel >> 8) & 7) == 0 || ((sel >> 8) & 7) == 4 || (sel & 7) == 0 || (sel & 7) == 4);

    if (want) {
        dev->in_idle = 0;
        if (!dev->in_started) {
            dev->in_wr = dev->in_rd = 0;
            dev->in_frac            = 0.0;
            dev->in_primed          = 0;
            sound_in_start_input();
            dev->in_started = 1;
        }
    } else if (dev->in_started && ++dev->in_idle >= 48000 / MST_BLOCK / 2) {
        sound_in_stop_input();
        dev->in_started = 0;
    }
}

/* The codec's ADC for one block: record select (1Ah) per channel, record
   gain (1Ch: 1.5 dB steps from 0 dB, bit 15 mutes). The host's input is
   Line In (source 4) and, mono with the 20 dB boost of 0Eh bit 6, the
   microphone (source 0). Other sources (CD, video, aux, the mixes, phone)
   record silence. The driver records Line In with 1Ah = 0404h and
   1Ch = 0404h (+6 dB). */
static void
host_codec_adc(void *priv, float *l, float *r, int n)
{
    maestro_t *dev = (maestro_t *) priv;
    uint16_t   sel = dev->codec ? ac97_codec_readw(dev->codec, 0x1a) : 0;
    uint16_t   rg  = dev->codec ? ac97_codec_readw(dev->codec, 0x1c) : 0x8000;
    int        sl = (sel >> 8) & 7, sr = sel & 7;
    float      rgl = (rg & 0x8000) ? 0.0f : powf(10.0f, ((rg >> 8) & 15) * 1.5f / 20.0f);
    float      rgr = (rg & 0x8000) ? 0.0f : powf(10.0f, (rg & 15) * 1.5f / 20.0f);
    float      mb  = (dev->codec && (ac97_codec_readw(dev->codec, 0x0e) & 0x0040)) ? 10.0f : 1.0f;

    for (int i = 0; i < n; i++) {
        float hl, hr;
        maestro_in_frame(dev, &hl, &hr);
        float mic = (hl + hr) * 0.5f * mb;
        l[i]      = (sl == 0 ? mic : sl == 4 ? hl
                                             : 0.0f)
            * rgl;
        r[i] = (sr == 0 ? mic : sr == 4 ? hr
                                        : 0.0f)
            * rgr;
    }
}

static void
maestro_block(void *priv)
{
    maestro_t *dev = (maestro_t *) priv;
    int        ml = 32767, mr = 32767, pl = 32767, pr = 32767;

    timer_advance_u64(&dev->block_timer, dev->block_latch);

    maestro_update(dev);
    maestro_in_update(dev);
    mst_run_block(dev->chip, dev->out);
    dev->frames += MST_BLOCK;

    if (dev->codec) {
        ac97_codec_getattn(dev->codec, 0x02, &ml, &mr);
        ac97_codec_getattn(dev->codec, 0x18, &pl, &pr);
    }
    float gl = (float) ml * (float) pl / (32768.0f * 32768.0f);
    float gr = (float) mr * (float) pr / (32768.0f * 32768.0f);
    /* The MX400's rear jacks come from a separate DAC fed digitally, not
       through the AC'97 codec; only the master volume is applied to them
       here, an approximation. */
    float rl = dev->rear_mix ? (float) ml / 32768.0f : 0.0f;
    float rr = dev->rear_mix ? (float) mr / 32768.0f : 0.0f;

    for (int n = 0; n < MST_BLOCK; n++) {
        float l = dev->out[n * 4 + 0], r = dev->out[n * 4 + 1];
        l = ((l > 1.0f) ? 1.0f : ((l < -1.0f) ? -1.0f : l)) * gl;
        r = ((r > 1.0f) ? 1.0f : ((r < -1.0f) ? -1.0f : r)) * gr;
        if (dev->rear_mix) {
            /* rear pair summed in after each output saturates on its own;
               in four-speaker mode Sensaura sends rear-hemisphere sounds to
               the rear pair rather than duplicating the front */
            float bl = dev->out[n * 4 + 2], br = dev->out[n * 4 + 3];
            bl = (bl > 1.0f) ? 1.0f : ((bl < -1.0f) ? -1.0f : bl);
            br = (br > 1.0f) ? 1.0f : ((br < -1.0f) ? -1.0f : br);
            l += bl * rl;
            r += br * rr;
        }
        int w = (dev->ring_rd + dev->ring_n) % (MST_BLOCK * 8);
        if (dev->ring_n >= MST_BLOCK * 8) { /* consumer stalled: drop the oldest */
            dev->ring_rd = (dev->ring_rd + 1) % (MST_BLOCK * 8);
            dev->ring_n--;
            w = (dev->ring_rd + dev->ring_n) % (MST_BLOCK * 8);
        }
        dev->ring[w * 2]     = to_s16(l);
        dev->ring[w * 2 + 1] = to_s16(r);
        dev->ring_n++;
    }
}

static void
maestro_get_buffer(int32_t *buffer, uint16_t len, void *priv)
{
    maestro_t *dev = (maestro_t *) priv;

    maestro_update(dev);
    for (int c = 0; c < (int) len * 2; c++)
        buffer[c] += dev->buffer[c];
    dev->pos = 0;
}

/* PC speaker: remove levels that are only held, not sounded.  ES197X
   writes 02h to port 61h when DirectSound opens, and 86Box then outputs
   a constant level until something clears the bit; the step into and out
   of that level pops (dxdiag, pause, exit), and a high-pass filter only
   removes the level, not the step.  So the speaker is delayed by
   SPK_HOLD samples (about 21 ms), and once the input has not changed for
   that long, the held level becomes the new zero: every sample of it
   still in the delay line then comes out as zero, so the step never
   reaches the output.  Beeps and digitized speaker sound change level
   far more often and pass unchanged (tones below about 23 Hz would be
   flattened). */
static void
maestro_filter_pc_speaker(int channel, double *buffer, void *priv)
{
    maestro_t *dev = (maestro_t *) priv;
    double     x   = *buffer;
    int        i   = dev->spk_pos[channel];
    double     out = dev->spk_line[channel][i];

    dev->spk_line[channel][i] = x;
    dev->spk_pos[channel]     = (i + 1) % SPK_HOLD;
    if (x == dev->spk_last[channel]) {
        if (dev->spk_run[channel] <= SPK_HOLD)
            dev->spk_run[channel]++;
    } else {
        dev->spk_last[channel] = x;
        dev->spk_run[channel]  = 1;
    }
    /* The line and the sample leaving it (one older) are all x. */
    if (dev->spk_run[channel] > SPK_HOLD)
        dev->spk_base[channel] = x;
    *buffer = out - dev->spk_base[channel];
}

/* CD audio comes into the codec's analog CD input and is mixed there:
   the codec's CD (0x12) and master (0x02) volumes apply. */
static void
maestro_filter_cd_audio(int channel, double *buffer, void *priv)
{
    const maestro_t *dev = (const maestro_t *) priv;
    int              cl = 0, cr = 0, ml = 0, mr = 0;

    if (!dev->codec) {
        *buffer = 0.0;
        return;
    }
    ac97_codec_getattn(dev->codec, 0x12, &cl, &cr);
    ac97_codec_getattn(dev->codec, 0x02, &ml, &mr);
    *buffer *= channel ? ((double) cr * mr / (32768.0 * 32768.0)) : ((double) cl * ml / (32768.0 * 32768.0));
}

/* ------------------------------------------------------------------ */
/* I/O BAR                                                             */
/* ------------------------------------------------------------------ */

#ifdef ENABLE_MAESTRO_LOG
static double
trace_time(const maestro_t *dev)
{
    return (double) dev->frames / MST_RATE;
}
#endif

static uint32_t
tr_read(maestro_t *dev, uint16_t port, int len)
{
    uint32_t v = mst_io_read(dev->chip, port - dev->io_mapped, len);

#ifdef ENABLE_MAESTRO_LOG
    if (dev->tracef)
        fprintf(dev->tracef, "%11.6f  R%d +%02x %0*x\n", trace_time(dev), len, port - dev->io_mapped, len * 2, v);
#endif
    return v;
}

static void
tr_write(maestro_t *dev, uint16_t port, uint32_t val, int len)
{
#ifdef ENABLE_MAESTRO_LOG
    if (dev->tracef)
        fprintf(dev->tracef, "%11.6f  W%d +%02x %0*x\n", trace_time(dev), len, port - dev->io_mapped, len * 2, val);
#endif
    mst_io_write(dev->chip, port - dev->io_mapped, val, len);
}

static uint8_t
maestro_inb(uint16_t p, void *priv)
{
    return tr_read((maestro_t *) priv, p, 1);
}
static uint16_t
maestro_inw(uint16_t p, void *priv)
{
    return tr_read((maestro_t *) priv, p, 2);
}
static uint32_t
maestro_inl(uint16_t p, void *priv)
{
    return tr_read((maestro_t *) priv, p, 4);
}
static void
maestro_outb(uint16_t p, uint8_t v, void *priv)
{
    tr_write((maestro_t *) priv, p, v, 1);
}
static void
maestro_outw(uint16_t p, uint16_t v, void *priv)
{
    tr_write((maestro_t *) priv, p, v, 2);
}
static void
maestro_outl(uint16_t p, uint32_t v, void *priv)
{
    tr_write((maestro_t *) priv, p, v, 4);
}

static void
maestro_remap(maestro_t *dev)
{
    if (dev->io_mapped) {
        io_removehandler(dev->io_mapped, MST_IO_SIZE,
                         maestro_inb, maestro_inw, maestro_inl,
                         maestro_outb, maestro_outw, maestro_outl, dev);
        dev->io_mapped = 0;
    }
    if ((dev->pci_regs[0x04] & PCI_COMMAND_IO) && dev->bar0) {
        io_sethandler(dev->bar0, MST_IO_SIZE,
                      maestro_inb, maestro_inw, maestro_inl,
                      maestro_outb, maestro_outw, maestro_outl, dev);
        dev->io_mapped = dev->bar0;
    }
}

/* ------------------------------------------------------------------ */
/* Legacy DOS audio                                                    */
/* ------------------------------------------------------------------ */

/* FM, 388h-38Bh. On the real chip the FM registers are latched and handed
   to the DSP as interrupt 1, and a DOS FM program (MX400.COM's, or the one
   ESMGR loads for a DOS box) synthesizes them onto channels 56/57; the FM
   status/timers answer in hardware (measured: AdLib detection passes with
   no DSP program loaded). That DSP program is not decoded yet, so 86Box's
   OPL3 stands in for the synthesis; the writes still reach the DSP. */
static uint8_t
maestro_fm_read(uint16_t port, void *priv)
{
    maestro_t *dev = (maestro_t *) priv;

    return dev->opl.read(port, dev->opl.priv);
}

static void
maestro_fm_write(uint16_t port, uint8_t val, void *priv)
{
    maestro_t *dev = (maestro_t *) priv;

#ifdef ENABLE_MAESTRO_LOG
    if (dev->tracef)
        fprintf(dev->tracef, "%11.6f  FM %03x %02x\n", trace_time(dev), port, val);
#endif
    mst_fm_write(dev->chip, port & 3, val);
    if (dev->dos_fm)
        dev->opl.write(port, val, dev->opl.priv);
}

static void
maestro_get_music(int32_t *buffer, uint16_t len, void *priv)
{
    maestro_t     *dev = (maestro_t *) priv;
    const int32_t *opl_buf;
    int            pl = 32768, pr = 32768, ml = 32768, mr = 32768;
    double         gl, gr;

    if (!dev->dos_fm)
        return;
    opl_buf = dev->opl.update(dev->opl.priv);
    if (dev->fm_io) {
        /* through the chip's mixer: the codec's PCM and master volumes */
        if (dev->codec) {
            ac97_codec_getattn(dev->codec, 0x18, &pl, &pr);
            ac97_codec_getattn(dev->codec, 0x02, &ml, &mr);
        }
        gl = (double) pl * ml / (32768.0 * 32768.0);
        gr = (double) pr * mr / (32768.0 * 32768.0);
        for (int c = 0; c < (int) len * 2; c += 2) {
            buffer[c] += (int32_t) (opl_buf[c] * gl);
            buffer[c + 1] += (int32_t) (opl_buf[c + 1] * gr);
        }
    }
    dev->opl.reset_buffer(dev->opl.priv);
}

/* Config 40h (legacy audio control): bit 15 legacy audio disable, bit 3
   MPU-401 I/O, bit 1 FM, bit 0 Sound Blaster. Config 50h bits 4:3 pick the
   MPU-401 base (00 330h, 01 300h, 10 320h, 11 340h; measured: MX400.COM's
   9A84015Ch answers at 340h, 9A840144h at 330h). Bit 0 enables the Sound
   Blaster Pro at 220h, or 240h with 50h bit 2; 40h bits 10:8 pick its IRQ
   (5, 7, 9, 10) and bits 7:6 its DMA channel (0, 1, 3).

   The chip's Sound Blaster Pro is hardware (data sheet: "full DOS game
   compatibility through three hardware implementations: PC/PCI, DDMA and
   TDMA", the ways a PCI card can emulate ISA DMA; MX400.COM only sets the
   card up and keeps nothing resident but a re-initialisation hook). Its
   ports never reached the card on the X79 test machine, which most likely
   does not deliver 220h-24Fh to the PCI slot, so it could not be measured:
   86Box's Sound Blaster Pro (DSP 3.02 assumed, CT1345 mixer) stands in,
   with plain ISA DMA and IRQ in place of the chipset mechanisms. */
static void
maestro_sb_io(maestro_t *dev, uint16_t base, int on)
{
    sb_dsp_setaddr(&dev->sb->dsp, on ? base : 0);
    /* the FM registers at the SB base too (2x0h-2x3h, 2x8h-2x9h), as on a
       Sound Blaster Pro 2; the same OPL3 as 388h */
    if (on) {
        io_sethandler(base + 4, 2, sb_ct1345_mixer_read, NULL, NULL, sb_ct1345_mixer_write, NULL, NULL, dev->sb);
        if (dev->dos_fm) {
            io_sethandler(base, 4, maestro_fm_read, NULL, NULL, maestro_fm_write, NULL, NULL, dev);
            io_sethandler(base + 8, 2, maestro_fm_read, NULL, NULL, maestro_fm_write, NULL, NULL, dev);
        }
    } else {
        io_removehandler(base + 4, 2, sb_ct1345_mixer_read, NULL, NULL, sb_ct1345_mixer_write, NULL, NULL, dev->sb);
        if (dev->dos_fm) {
            io_removehandler(base, 4, maestro_fm_read, NULL, NULL, maestro_fm_write, NULL, NULL, dev);
            io_removehandler(base + 8, 2, maestro_fm_read, NULL, NULL, maestro_fm_write, NULL, NULL, dev);
        }
    }
}

static void
maestro_legacy_update(maestro_t *dev)
{
    static const uint16_t mpu_base[4] = { 0x330, 0x300, 0x320, 0x340 };
    static const int      sb_irqs[8]  = { 5, 7, 9, 10, 5, 5, 5, 5 };
    static const int      sb_dmas[4]  = { 0, 1, 1, 3 };
    uint16_t              lac         = dev->pci_regs[0x40] | (dev->pci_regs[0x41] << 8);
    int                   on          = !(lac & 0x8000);
    int                   fm          = on && (lac & 0x0002);
    uint16_t              mpu         = (on && (lac & 0x0008)) ? mpu_base[(dev->pci_regs[0x50] >> 3) & 3] : 0;

    if (fm != dev->fm_io) {
        if (fm)
            io_sethandler(0x0388, 4, maestro_fm_read, NULL, NULL, maestro_fm_write, NULL, NULL, dev);
        else
            io_removehandler(0x0388, 4, maestro_fm_read, NULL, NULL, maestro_fm_write, NULL, NULL, dev);
        dev->fm_io = fm;
    }
    if (dev->mpu && mpu != dev->mpu_io) {
        mpu401_change_addr(dev->mpu, mpu);
        dev->mpu_io = mpu;
    }
    if (dev->sb) {
        uint16_t sbb = (on && (lac & 0x0001)) ? ((dev->pci_regs[0x50] & 0x04) ? 0x240 : 0x220) : 0;
        int      irq = sb_irqs[(lac >> 8) & 7];
        int      dma = sb_dmas[(lac >> 6) & 3];

        if (sbb != dev->sb_io) {
            if (dev->sb_io)
                maestro_sb_io(dev, dev->sb_io, 0);
            if (sbb)
                maestro_sb_io(dev, sbb, 1);
            dev->sb_io = sbb;
        }
        if (irq != dev->sb_irq) {
            sb_dsp_setirq(&dev->sb->dsp, irq);
            dev->sb_irq = irq;
        }
        if (dma != dev->sb_dma) {
            sb_dsp_setdma8(&dev->sb->dsp, dma);
            dev->sb_dma = dma;
        }
    }
#ifdef ENABLE_MAESTRO_LOG
    if (dev->logf) {
        fprintf(dev->logf, "Maestro: legacy 40h=%04X 50h=%02X: FM %s, MPU-401 %03X, Sound Blaster %03X IRQ %d DMA %d\n",
                lac, dev->pci_regs[0x50], fm ? "on" : "off", mpu, dev->sb_io, dev->sb_irq, dev->sb_dma);
        fflush(dev->logf);
    }
#endif
}

/* ------------------------------------------------------------------ */
/* PCI configuration                                                   */
/* ------------------------------------------------------------------ */

static uint8_t
maestro_pci_read(int func, int addr, UNUSED(int len), void *priv)
{
    const maestro_t *dev = (maestro_t *) priv;

    if (func)
        return 0xff;

    switch (addr) {
        case 0x10 ... 0x13:
            return (uint8_t) (((uint32_t) dev->bar0 | 1) >> ((addr & 3) * 8));
        default:
            return dev->pci_regs[addr & 0xff];
    }
}

static void
maestro_pci_write(int func, int addr, UNUSED(int len), uint8_t val, void *priv)
{
    maestro_t *dev = (maestro_t *) priv;
    uint32_t   sh  = (addr & 3) * 8;

    if (func)
        return;

    switch (addr) {
        case 0x04:
            dev->pci_regs[0x04] = val & (PCI_COMMAND_IO | PCI_COMMAND_L_BM | 0x40);
            maestro_remap(dev);
            break;
        case 0x05:
            dev->pci_regs[0x05] = val & 0x01;
            break;
        case 0x07:
            dev->pci_regs[0x07] &= ~(val & 0xf9);
            break;
        case 0x0c:
        case 0x0d:
        case 0x3c:
            dev->pci_regs[addr] = val;
            break;
        case 0x10 ... 0x11:
            dev->bar0 = (dev->bar0 & ~(0xffu << sh)) | ((uint32_t) val << sh);
            dev->bar0 &= ~(MST_IO_SIZE - 1);
            maestro_remap(dev);
            break;
        case 0x2c ... 0x2f:
            /* subsystem IDs: writable while Configuration A bit 0 is set */
            if (dev->pci_regs[0x50] & 0x01)
                dev->pci_regs[addr] = val;
            break;
        case 0x40 ... 0x41: /* legacy audio control */
        case 0x50 ... 0x53: /* configuration A, B */
            dev->pci_regs[addr] = val;
            maestro_legacy_update(dev);
            break;
        case 0x54 ... 0x57: /* ACPI control A, B */
        case 0x58 ... 0x59: /* user configuration A */
        case 0x60 ... 0x61: /* distributed DMA */
            dev->pci_regs[addr] = val;
            break;
        case 0xc4: /* power state */
            if (((dev->pci_regs[0xc4] & 3) == 3) && !(val & 3))
                mst_reset(dev->chip);
            dev->pci_regs[0xc4] = val & 0x03;
            break;
        default:
            break;
    }
}

static void
maestro_pci_init_regs(maestro_t *dev)
{
    uint16_t sv = (dev->model == MST_MODEL_MX400) ? 0x1092 : MST_VENDOR;
    uint16_t sd = (dev->model == MST_MODEL_MX400) ? 0x4000 : MST_DEVICE;

    memset(dev->pci_regs, 0, sizeof(dev->pci_regs));
    dev->pci_regs[0x00] = MST_VENDOR & 0xff;
    dev->pci_regs[0x01] = MST_VENDOR >> 8;
    dev->pci_regs[0x02] = MST_DEVICE & 0xff;
    dev->pci_regs[0x03] = MST_DEVICE >> 8;
    dev->pci_regs[0x06] = 0x10; /* capability list */
    dev->pci_regs[0x07] = 0x02; /* DEVSEL medium */
    dev->pci_regs[0x08] = MST_REVISION;
    dev->pci_regs[0x0a] = 0x01; /* multimedia audio */
    dev->pci_regs[0x0b] = 0x04;
    dev->pci_regs[0x2c] = sv & 0xff;
    dev->pci_regs[0x2d] = sv >> 8;
    dev->pci_regs[0x2e] = sd & 0xff;
    dev->pci_regs[0x2f] = sd >> 8;
    dev->pci_regs[0x34] = 0xc0;
    dev->pci_regs[0x3d] = PCI_INTA;
    dev->pci_regs[0x3e] = 0x02; /* MIN_GNT */
    dev->pci_regs[0x3f] = 0x18; /* MAX_LAT */
    /* legacy audio control: legacy audio disabled, every decode enabled,
       SB IRQ 5, DMA 1, MIDI IRQ field 010 (data sheet defaults) */
    dev->pci_regs[0x40] = 0x7f;
    dev->pci_regs[0x41] = 0x90;
    /* power management capability, PCI PM 1.0 (C2h = 7622h) */
    dev->pci_regs[0xc0] = 0x01;
    dev->pci_regs[0xc1] = 0x00;
    dev->pci_regs[0xc2] = 0x22;
    dev->pci_regs[0xc3] = 0x76;
    dev->bar0           = 0;
}

/* ------------------------------------------------------------------ */
/* Device                                                              */
/* ------------------------------------------------------------------ */

static void
maestro_speed_changed(void *priv)
{
    maestro_t *dev = (maestro_t *) priv;

    dev->block_latch = (uint64_t) ((double) TIMER_USEC * (1000000.0 * MST_BLOCK / (double) MST_RATE));
    if (dev->sb)
        sb_speed_changed(dev->sb);
}

static void
maestro_reset(void *priv)
{
    maestro_t *dev = (maestro_t *) priv;

    mst_reset(dev->chip);
    if (dev->codec)
        ac97_codec_reset(dev->codec);
    dev->pci_regs[0x40] = 0x7f;
    dev->pci_regs[0x41] = 0x90;
    memset(&dev->pci_regs[0x50], 0, 4);
    maestro_legacy_update(dev);
}

static void *
maestro_init(const device_t *info)
{
    maestro_t *dev  = calloc(1, sizeof(maestro_t));
    mst_host_t host = { 0 };

    dev->model    = info->local;
    dev->rear_mix = device_get_config_int("rear_mix");
    if (device_get_config_int("spk_dcblock"))
        sound_set_pc_speaker_filter(maestro_filter_pc_speaker, dev);

#ifdef ENABLE_MAESTRO_LOG
    if (device_get_config_int("log")) {
        char fn[1024];
        path_append_filename(fn, usr_path, "maestro.log");
        dev->logf = plat_fopen(fn, "w");
        if (dev->logf) {
            fprintf(dev->logf, "Maestro: %s added, diagnostic log on\n", info->name);
            fflush(dev->logf);
        }
    }
    if (device_get_config_int("trace")) {
        char fn[1024];
        path_append_filename(fn, usr_path, "maestro-trace.txt");
        dev->tracef = plat_fopen(fn, "w");
    }
#endif

    memset(&host, 0, sizeof(host));
    host.priv        = dev;
    host.mem_read    = host_mem_read;
    host.mem_write   = host_mem_write;
    host.set_irq     = host_set_irq;
    host.timer_arm   = host_timer_arm;
    host.codec_read  = host_codec_read;
    host.codec_write = host_codec_write;
#ifdef ENABLE_MAESTRO_LOG
    host.log = host_log;
#endif
    host.subframes = host_subframes;
    host.adc       = host_codec_adc;

    timer_add(&dev->bob_timer, maestro_bob_timer, dev, 0);

    dev->chip = mst_create(&host);
    /* There is no "off": Windows does not boot without a DSP that answers. */
    int dsp_mode = device_get_config_int("dsp_ack");
    mst_set_dsp_mode(dev->chip, dsp_mode ? dsp_mode : 1);

    maestro_pci_init_regs(dev);
    pci_add_card(PCI_ADD_NORMAL, maestro_pci_read, maestro_pci_write, dev, &dev->pci_slot);

    /* ESS's reference design carries its own ES1918 codec, which 86Box
       does not have; the AK4540 that ESS also paired with the Maestro-2
       stands in. The MX400 carries an ESS ES1921S, which identifies itself
       as a SigmaTel STAC9721/23 (vendor ID 83847609h, read from a real
       card), so the STAC9721 model is the real thing there. */
    ac97_codec       = &dev->codec;
    ac97_codec_count = 1;
    ac97_codec_id    = 0;
    device_add((dev->model == MST_MODEL_MX400) ? &stac9721_device : &ak4540_device);

    dev->src_snd = sound_source_add_stream(I_NORMAL, maestro_get_buffer, dev);
    sound_source_set_label(dev->src_snd, (info->local == MST_MODEL_MX400) ? "MX400" : "Maestro-2E");
    dev->clock = sound_source_get_pos_ptr(dev->src_snd);
    sound_in_add_handler(maestro_in_put_buffer, dev);
    sound_set_cd_audio_filter(maestro_filter_cd_audio, dev);

    /* legacy DOS audio: off until config 40h enables it (as MX400.COM and
       ESMGR do) */
    dev->dos_fm = device_get_config_int("dos_fm");
    mst_set_fm_stub(dev->chip, dev->dos_fm);
    if (dev->dos_fm) {
        fm_driver_get(FM_YMF262, &dev->opl);
        dev->src_music = sound_source_add_stream(I_MUSIC, maestro_get_music, dev);
        sound_source_set_label(dev->src_music, "FM");
        if (dev->opl.set_clock != NULL)
            dev->opl.set_clock(dev->opl.priv, sound_source_get_pos_ptr(dev->src_music));
    }
    if (device_get_config_int("sbpro")) {
        dev->sb                = calloc(1, sizeof(sb_t));
        dev->sb->opl_enabled   = 0; /* FM is the card's own (above) */
        dev->sb->mixer_enabled = 1;
        sb_dsp_set_real_opl(&dev->sb->dsp, 1);
        sb_dsp_init(&dev->sb->dsp, SBPRO_DSP_302, SB_SUBTYPE_DEFAULT, dev->sb);
        sb_dsp_irq_attach(&dev->sb->dsp, maestro_sb_irq, dev);
        sb_ct1345_mixer_reset(dev->sb);
        dev->sb->src_snd = sound_source_add_stream(I_NORMAL, sb_get_buffer_sbpro, dev->sb);
        sound_source_set_label(dev->sb->src_snd, "Sound Blaster");
        dev->sb->dsp.clock = sound_source_get_pos_ptr(dev->sb->src_snd);
        dev->sb_irq = dev->sb_dma = -1;
    }
    dev->mpu = calloc(1, sizeof(mpu_t));
    mpu401_init(dev->mpu, 0, 0, M_UART, device_get_config_int("receive_input"));
    maestro_legacy_update(dev);

    maestro_speed_changed(dev);
    timer_add(&dev->block_timer, maestro_block, dev, 1);
    timer_set_delay_u64(&dev->block_timer, dev->block_latch);

    return dev;
}

static void
maestro_close(void *priv)
{
    maestro_t *dev = (maestro_t *) priv;

    sound_source_remove(dev->src_snd);
    if (dev->src_music)
        sound_source_remove(dev->src_music);
    if (dev->sb)
        sound_source_remove(dev->sb->src_snd);
    sound_in_remove_handler(maestro_in_put_buffer, dev);
    if (dev->in_started)
        sound_in_stop_input();
    mst_destroy(dev->chip);
    if (dev->mpu)
        free(dev->mpu);
    if (dev->sb) {
        sb_dsp_close(&dev->sb->dsp);
        free(dev->sb);
    }
#ifdef ENABLE_MAESTRO_LOG
    if (dev->logf)
        fclose(dev->logf);
    if (dev->tracef)
        fclose(dev->tracef);
#endif
    free(dev);
}

static const device_config_t maestro_config[] = {
    // clang-format off
    {
        .name           = "dsp_ack",
        .description    = "DSP (system sounds and recording)",
        .type           = CONFIG_SELECTION,
        .default_string = NULL,
        .default_int    = 2,
        .file_filter    = NULL,
        .spinner        = { 0 },
        .selection      = {
            { .description = "High-level stand-in (fallback)",       .value = 1 },
            { .description = "Emulated (runs the driver's programs)", .value = 2 },
            { .description = ""                                           }
        },
        .bios           = { { 0 } }
    },
    {
        .name           = "dos_fm",
        .description    = "DOS FM synthesis (OPL3 stand-in for the DSP's FM program)",
        .type           = CONFIG_BINARY,
        .default_string = NULL,
        .default_int    = 1,
        .file_filter    = NULL,
        .spinner        = { 0 },
        .selection      = { { 0 } },
        .bios           = { { 0 } }
    },
    {
        .name           = "sbpro",
        .description    = "Sound Blaster Pro (DOS)",
        .type           = CONFIG_BINARY,
        .default_string = NULL,
        .default_int    = 1,
        .file_filter    = NULL,
        .spinner        = { 0 },
        .selection      = { { 0 } },
        .bios           = { { 0 } }
    },
    {
        .name           = "receive_input",
        .description    = "Receive MIDI input (MPU-401)",
        .type           = CONFIG_BINARY,
        .default_string = NULL,
        .default_int    = 0,
        .file_filter    = NULL,
        .spinner        = { 0 },
        .selection      = { { 0 } },
        .bios           = { { 0 } }
    },
    {
        .name           = "spk_dcblock",
        .description    = "Suppress PC speaker pops",
        .type           = CONFIG_BINARY,
        .default_string = NULL,
        .default_int    = 1,
        .file_filter    = NULL,
        .spinner        = { 0 },
        .selection      = { { 0 } }
    },
    {
        .name           = "rear_mix",
        .description    = "Mix rear channels into the stereo output",
        .type           = CONFIG_BINARY,
        .default_string = NULL,
        .default_int    = 1,
        .file_filter    = NULL,
        .spinner        = { 0 },
        .selection      = { { 0 } },
        .bios           = { { 0 } }
    },
#ifdef ENABLE_MAESTRO_LOG
    {
        .name           = "log",
        .description    = "Write diagnostic log (maestro.log in the machine folder)",
        .type           = CONFIG_BINARY,
        .default_string = NULL,
        .default_int    = 0,
        .file_filter    = NULL,
        .spinner        = { 0 },
        .selection      = { { 0 } },
        .bios           = { { 0 } }
    },
    {
        .name           = "trace",
        .description    = "Write register trace (maestro-trace.txt; large)",
        .type           = CONFIG_BINARY,
        .default_string = NULL,
        .default_int    = 0,
        .file_filter    = NULL,
        .spinner        = { 0 },
        .selection      = { { 0 } },
        .bios           = { { 0 } }
    },
#endif
    { .name = "", .description = "", .type = CONFIG_END }
    // clang-format on
};

const device_t ess_maestro2e_device = {
    .name          = "ESS Maestro-2E (ES1978)",
    .internal_name = "ess_maestro2e",
    .flags         = DEVICE_PCI,
    .local         = MST_MODEL_ESS,
    .init          = maestro_init,
    .close         = maestro_close,
    .reset         = maestro_reset,
    .available     = NULL,
    .speed_changed = maestro_speed_changed,
    .force_redraw  = NULL,
    .config        = maestro_config
};

const device_t mx400_device = {
    .name          = "Diamond Monster Sound MX400 (ESS Canyon3D)",
    .internal_name = "mx400",
    .flags         = DEVICE_PCI,
    .local         = MST_MODEL_MX400,
    .init          = maestro_init,
    .close         = maestro_close,
    .reset         = maestro_reset,
    .available     = NULL,
    .speed_changed = maestro_speed_changed,
    .force_redraw  = NULL,
    .config        = maestro_config
};
