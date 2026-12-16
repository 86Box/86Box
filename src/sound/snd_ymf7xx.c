/*
 * 86Box    A hypervisor and IBM PC system emulator that specializes in
 *          running old operating systems and software designed for IBM
 *          PC systems and compatibles from 1981 through fairly recent
 *          system designs based on the PCI bus.
 *
 *          This file is part of the 86Box distribution.
 *
 *          Yamaha YMF7xx (DS-XG: DS-1, DS-1L, DS-1S, DS-1E) PCI audio
 *          controller emulation.
 *
 *          The register interface follows the YMF724/740 datasheets and
 *          the Linux snd-ymfpci driver (sound/pci/ymfpci). The DS-1 runs
 *          microcode the driver uploads; that microcode is not executed
 *          here. Its observable behaviour is reimplemented instead:
 *
 *          - Every frame (256 samples at 48 kHz) the controller walks the
 *            playback control table at PlayCtrlBase. Entry 0 holds the
 *            voice count, entries 1..64 point at each voice's pair of
 *            playback banks. The bank selected by CtrlSelect bit 0 is
 *            processed; at the end of the frame the bank toggles, the
 *            current position is written back to the banks and the frame
 *            interrupt (Status bit 31) fires.
 *          - Capture slots enabled in MapOfRec: REC (bank 0) records the
 *            digital loop mix (voices and codec input through their loop
 *            volumes), ADC (bank 1) the codec input, i.e. the host's
 *            audio input.
 *          - The 96 kHz timer raises IntFlag bit 0.
 *          - AC'97 codec access goes through AC97CmdData/AC97CmdAdr.
 *          - The S/PDIF output (YMF724/724F/744/754) can be listened to
 *            in place of the analog output.
 *          - The S/PDIF input (YMF744/754) reports lock, rate and channel
 *            status; the host's audio input can be connected to it, and
 *            it then reaches the output, the REC loop mix, the YMF754's
 *            direct recording and the S/PDIF output loop.
 *          - The Sound Blaster DMA only gets through on the path SMOD
 *            selects: PC/PCI on boards with an SB-Link header (cable
 *            plugged in), or distributed DMA through the chipset.
 *          - Each voice has its low-pass filter and its effect sends; the
 *            effect slots enabled in MapOfEffect write the effect buses
 *            to host memory, where the driver runs reverb/chorus itself.
 *
 *          Not emulated yet: ZV port and GPIO. AC-3 sent to the S/PDIF
 *          output is not decoded when listening to it.
 *
 * Authors: dob205
 *
 *          Copyright 2026 dob205.
 */
#include <stdarg.h>
#include <stdio.h>
#include <stdint.h>
#include <string.h>
#include <stdlib.h>
#include <math.h>
#define HAVE_STDARG_H
#include <86box/86box.h>
#include <86box/device.h>
#include <86box/dma.h>
#include <86box/ddma.h>
#include <86box/machine.h>
#include <86box/io.h>
#include <86box/mem.h>
#include <86box/pci.h>
#include <86box/pic.h>
#include <86box/timer.h>
#include <86box/sound.h>
#include <86box/snd_ac97.h>
#include <86box/snd_mpu401.h>
#include <86box/snd_sb.h>
#include <86box/snd_sb_dsp.h>
#include <86box/gameport.h>
#include <86box/plat_unused.h>

/* PCI device IDs (vendor 1073h, Yamaha). */
#define YMF724  0x0004 /* DS-1 */
#define YMF724F 0x000d /* DS-1 */
#define YMF740  0x000a /* DS-1L */
#define YMF740C 0x000c /* DS-1L */
#define YMF744  0x0010 /* DS-1S */
#define YMF754  0x0012 /* DS-1E */

#define YMF_HAS_LEGACY_BASES(dev) ((dev)->type >= YMF744)

/* Generic chips (codec chosen in the config) and specific boards. */
typedef struct ymf_board_t {
    uint16_t device_id;
    uint8_t  revision;
    uint16_t subsys_vendor;
    uint16_t subsys_id;
    uint32_t codec; /* 0 = from config */
    uint8_t  spdif;    /* S/PDIF output present (chip has it and the board has the output) */
    uint8_t  spdif_in; /* S/PDIF input present (YMF744/754, and the board has the input) */
} ymf_board_t;

enum {
    BOARD_YMF724 = 0,
    BOARD_YMF724F,
    BOARD_YMF740,
    BOARD_YMF740C,
    BOARD_YMF744,
    BOARD_YMF754,
    BOARD_WAVEFORCE_192XG,
    BOARD_AOPEN_AW744L_II,
    BOARD_AOPEN_AW744_PRO_II
};

static const ymf_board_t ymf_boards[] = {
    /* The original Yamaha YDSXG.VXD (WaveForce CD, 1998) only accepts the
       YMF724 at revisions 01h-04h and fails the PCI Audio CODEC with Code 10
       otherwise; it also accepts the YMF740 at 00h/03h and the 740C at 00h. */
    /* S/PDIF output: Yamaha's reference INFs enable LoadSpdif for the
       YMF724/724F (ydsxg04D.inf) and the YMF744 (YDSXG10.INF), and disable
       both S/PDIF out and in for the YMF740/740C (ydsxg0ac.inf). */
    /* S/PDIF input: the YMF744 receives it on the ZV port pins (one or the
       other), the YMF754 has both. Yamaha's 2001 Win9x and WDM drivers
       (5.12.01.5244) both read the receiver; the May 1999 VxD does not. */
    [BOARD_YMF724]  = { YMF724,  0x03, 0x1073, YMF724,  0, 1, 0 },
    [BOARD_YMF724F] = { YMF724F, 0x00, 0x1073, YMF724F, 0, 1, 0 },
    [BOARD_YMF740]  = { YMF740,  0x00, 0x1073, YMF740,  0, 0, 0 },
    [BOARD_YMF740C] = { YMF740C, 0x00, 0x1073, YMF740C, 0, 0, 0 },
    [BOARD_YMF744]  = { YMF744,  0x02, 0x1073, YMF744,  0, 1, 1 },
    [BOARD_YMF754]  = { YMF754,  0x00, 0x1073, YMF754,  0, 1, 1 },
    /* Yamaha WaveForce 192 XG: YMF724E-V + Analog Devices AD1819. Revision 03h
       as reported for YMF724E cards (PCI\VEN_1073&DEV_0004&REV_03).
       TODO: confirm revision and subsystem from a real card's PCI dump.
       No S/PDIF output (the card's own driver CD sets LoadSpdif to 0). */
    [BOARD_WAVEFORCE_192XG] = { YMF724, 0x03, 0x1073, 0x0004, AC97_CODEC_AD1819, 0, 0 },
    /* AOpen AW744L II: YMF744B + SigmaTel STAC9708T, no S/PDIF output.
       Revision 02h as reported for YMF744B cards (PCI\VEN_1073&DEV_0010&SUBSYS_00101073&REV_02).
       TODO: confirm the subsystem from a real card's PCI dump. */
    [BOARD_AOPEN_AW744L_II] = { YMF744, 0x02, 0x1073, 0x0010, AC97_CODEC_STAC9708, 0, 0 },
    /* AOpen AW744 Pro II (also sold as Acer 90.18610.631/632 and Weitronic
       AW744 Pro 2): YMF744B with a TOSLink S/PDIF output and an S/PDIF input
       header, four-channel analog out, SigmaTel STAC9708T codec.
       AOpen's own AW744 drivers (5.12.01.5244, 09/2001) only match Yamaha's
       generic subsystems for the YMF744 (1073:0010, and 1073:0006 in the
       Win9x INF), so the card keeps Yamaha's.
       TODO: confirm the revision from a real card. */
    [BOARD_AOPEN_AW744_PRO_II] = { YMF744, 0x02, 0x1073, 0x0010, AC97_CODEC_STAC9708, 1, 1 }
};

/* PCI configuration registers. */
#define PCIR_DSXG_LEGACY     0x40
#define PCIR_DSXG_ELEGACY    0x42
#define PCIR_DSXG_DDMA       0x4c /* D-DMA Slave Configuration */
#define PCIR_DSXG_CTRL       0x48
#define PCIR_DSXG_PWRCTRL1   0x4a
#define PCIR_DSXG_PWRCTRL2   0x4e
#define PCIR_DSXG_FMBASE     0x60
#define PCIR_DSXG_SBBASE     0x62
#define PCIR_DSXG_MPU401BASE 0x64
#define PCIR_DSXG_JOYBASE    0x66

/* Legacy Audio Control (40h). */
#define LEGACY_SBEN   0x0001
#define LEGACY_FMEN   0x0002
#define LEGACY_JPEN   0x0004
#define LEGACY_MEN    0x0008
#define LEGACY_MIEN   0x0010
#define LEGACY_IOBITS 0x0020
#define LEGACY_SDMA   0x00c0
#define LEGACY_SBIRQ  0x0700
#define LEGACY_MPUIRQ 0x3800
#define LEGACY_SIEN   0x4000
#define LEGACY_LAD    0x8000

/* Extended Legacy Audio Control (42h). */
#define ELEGACY_FMIO  0x0003
#define ELEGACY_SBIO  0x000c
#define ELEGACY_MPUIO 0x0030
#define ELEGACY_JSIO  0x00c0
#define ELEGACY_MAIM  0x0100
#define ELEGACY_SMOD  0x1800
/* SB DMA mode (SMOD): how the legacy 8237 DMA reaches the PCI bus. */
#define SMOD_PCPCI 0 /* PC/PCI: PCREQ#/PCGNT#, the SB-Link header */
#define SMOD_DDMA  2 /* distributed DMA, slave at PCI 4Ch */
#define DDMA_CE    0x0001 /* 4Ch bit 0: slave channel enable */
#define DDMA_BASE  0xfff0 /* 4Ch bits 15-4: slave base address */
#define ELEGACY_SBVER 0x6000
#define ELEGACY_IMOD  0x8000

/* Native registers (BAR0). */
#define YDSXGR_INTFLAG         0x0004
#define YDSXGR_ACTIVITY        0x0006
#define YDSXGR_GLOBALCTRL      0x0008
#define GLOBALCTRL_DRECSRC     0x0100 /* YMF754: ADC slot records S/PDIF in or ZV */
#define GLOBALCTRL_DRECZV      0x0200 /* ... the ZV port rather than S/PDIF in */
#define YDSXGR_ZVCTRL          0x000a
#define YDSXGR_TIMERCTRL       0x0010
#define YDSXGR_TIMERCOUNT      0x0012
#define YDSXGR_SPDIFOUTCTRL    0x0018
#define YDSXGR_SPDIFOUTSTATUS  0x001c
#define YDSXGR_SPDIFINCTRL     0x0034
#define YDSXGR_SPDIFINSTATUS   0x0038
#define YDSXGR_GPIOINSTATUS    0x0054
#define YDSXGR_AC97CMDDATA     0x0060
#define YDSXGR_AC97CMDADR      0x0062
#define YDSXGR_PRISTATUSDATA   0x0064
#define YDSXGR_PRISTATUSADR    0x0066
#define YDSXGR_SECSTATUSDATA   0x0068
#define YDSXGR_SECSTATUSADR    0x006a
#define YDSXGR_SECCONFIG       0x0070
#define YDSXGR_LEGACYOUTVOL    0x0080
#define YDSXGR_NATIVEDACOUTVOL 0x0084
#define YDSXGR_NATIVEDACLOOPVOL 0x0098
#define YDSXGR_PRIADCLOOPVOL   0x00a4
#define YDSXGR_SPDIFOUTVOL     0x00b8
#define YDSXGR_SPDIFLOOPVOL    0x00bc
#define YDSXGR_ADCSLOTSR       0x00c0
#define YDSXGR_RECSLOTSR       0x00c4
#define YDSXGR_ADCFORMAT       0x00c8
#define YDSXGR_RECFORMAT       0x00cc
#define YDSXGR_STATUS          0x0100
#define YDSXGR_CTRLSELECT      0x0104
#define YDSXGR_MODE            0x0108
#define YDSXGR_SAMPLECOUNT     0x010c
#define YDSXGR_NUMOFSAMPLES    0x0110
#define YDSXGR_CONFIG          0x0114
#define YDSXGR_PLAYCTRLSIZE    0x0140
#define YDSXGR_RECCTRLSIZE     0x0144
#define YDSXGR_EFFCTRLSIZE     0x0148
#define YDSXGR_WORKSIZE        0x014c
#define YDSXGR_MAPOFREC        0x0150
#define YDSXGR_MAPOFEFFECT     0x0154
#define YDSXGR_PLAYCTRLBASE    0x0158
#define YDSXGR_RECCTRLBASE     0x015c
#define YDSXGR_EFFCTRLBASE     0x0160
#define YDSXGR_WORKBASE        0x0164
#define YDSXGR_DSPINSTRAM      0x1000
#define YDSXGR_CTRLINSTRAM     0x4000

#define STATUS_IRQ     0x80000000
#define STATUS_ACTIVE  0x00000002
#define MODE_RUN       0x00000003
#define MODE_IRQREQ    0x00000002
#define MODE_RESET     0x00010000
#define CONFIG_DSPEN   0x00000001
#define INTFLAG_TIMER  0x0001
#define AC97_CMD_READ  0x8000

#define DSXG_MMIO_SIZE 0x8000

/* Bank sizes reported by the chip, in dwords. These match the bank
   structures the drivers use (30, 4 and 4 dwords). */
#define PLAY_BANK_DWORDS 30
#define REC_BANK_DWORDS  4
#define EFF_BANK_DWORDS  4

#define PLAY_VOICES 64
#define REC_VOICES  2
#define EFF_VOICES  5

#define SECCONFIG_4CHEN 0x0010

/* S/PDIF output control (18h), as Linux snd-ymfpci uses it: bit 0 sends the
   digital output mix, bit 1 sends the effect-2/3 buses instead (the "PCM"
   S/PDIF device, used for AC-3 passthrough). */
#define SPDIFOUT_ENABLE 0x0001
#define SPDIFOUT_PCM    0x0002
/* IEC958 channel status byte 0, bit 1: non-audio (e.g. AC-3) data. */
#define SPDIF_STATUS_NONAUDIO 0x0002
/* S/PDIF input control (34h), as the Yamaha WDM driver uses it: bit 0
   enables the input, bit 4 loops it straight to the S/PDIF output, and
   bits 1-2 report what the receiver locked to (read-only). */
#define SPDIFIN_ENABLE    0x0001
#define SPDIFIN_RATE_MASK 0x0006
#define SPDIFIN_RATE_44K  0x0000
#define SPDIFIN_RATE_48K  0x0002
#define SPDIFIN_NO_LOCK   0x0004
#define SPDIFIN_RATE_32K  0x0006
#define SPDIFIN_LOOP      0x0010
/* Channel status sent by the emulated source: consumer PCM, copying
   permitted, no pre-emphasis, general category. */
#define SPDIFIN_SOURCE_STATUS 0x0004

/* Controller frame: 256 samples at 48 kHz (5.33 ms). */
#define FRAME_SAMPLES 256
#define DSXG_RATE     48000
#define TIMER_RATE    96000

/* Playback bank fields (dword index). */
enum {
    PB_FORMAT = 0,
    PB_LOOP_DEFAULT,
    PB_BASE,
    PB_LOOP_START,
    PB_LOOP_END,
    PB_LOOP_FRAC,
    PB_DELTA_END,
    PB_LPFK_END,
    PB_EG_GAIN_END,
    PB_LEFT_GAIN_END,
    PB_RIGHT_GAIN_END,
    PB_EFF1_GAIN_END,
    PB_EFF2_GAIN_END,
    PB_EFF3_GAIN_END,
    PB_LPFQ,
    PB_STATUS,
    PB_NUM_OF_FRAMES,
    PB_LOOP_COUNT,
    PB_START,
    PB_START_FRAC,
    PB_DELTA,
    PB_LPFK,
    PB_EG_GAIN,
    PB_LEFT_GAIN,
    PB_RIGHT_GAIN,
    PB_EFF1_GAIN,
    PB_EFF2_GAIN,
    PB_EFF3_GAIN,
    PB_LPFD1,
    PB_LPFD2
};

/* Capture bank fields (dword index). */
enum {
    CB_BASE = 0,
    CB_LOOP_END,
    CB_START,
    CB_NUM_OF_LOOPS
};

#define PB_FMT_8BIT   0x80000000
#define PB_FMT_SRC441 0x10000000
#define PB_FMT_STEREO 0x00010000
#define PB_FMT_RIGHT  0x00000001

#define CAP_FMT_8BIT   0x01
#define CAP_FMT_STEREO 0x02

#define OUT_RING 8192 /* stereo frames */
#define IN_RING  8192 /* stereo frames */

/* Working state of one playback voice. Like the DS-1, the engine is
   stateless across frames: each frame it reads the voice from the active bank
   and writes the current-state half to the other bank, which the next frame
   reads. Only the filter delay line and the fetch cache live here, keyed by
   bank pair address (the Yamaha WDM driver reshuffles the control table as
   notes start and stop, so table slots mean nothing). */
typedef struct ymf_voice_t {
    int      active;
    uint32_t bank_addr; /* bank pair this state belongs to */
    uint32_t seen;      /* engine frame this voice was last listed in */
#ifdef ENABLE_YMF7XX_LOG
    uint32_t dbg_life;
    uint32_t dbg_skipped;
    double   dbg_peak;
    double   dbg_eg_peak;
    uint32_t dbg_fmt;
    uint32_t dbg_delta;
    uint32_t dbg_loop;
    uint32_t dbg_base;
    uint32_t dbg_changes;
#endif
    uint64_t pos; /* 32.32 frames */
    double   gain_l;
    double   gain_r;
    double   eg;
    double   eff[3];
    double   lpf_k;
    double   lpf_d1;
    double   lpf_d2;
    uint32_t delta;
    uint32_t loop_count;
    uint32_t num_frames;

    /* Single cache line for sample fetches. */
    uint32_t cache_addr;
    uint8_t  cache[64];
    int      cache_valid;
} ymf_voice_t;

typedef struct ymf_capture_t {
    double pos; /* resampler position within the current 48 kHz frame */
} ymf_capture_t;

typedef struct ymf7xx_t {
    const ymf_board_t *board;
    uint16_t           type;
    uint8_t  pci_slot;
    uint8_t  irq_state;
    uint8_t  pci_regs[256];

    uint32_t      bar0;
    uint16_t      bar1;
    uint16_t      bar2;
    mem_mapping_t mmio;
    uint8_t       regs[DSXG_MMIO_SIZE];

    /* Native engine state. */
    int           active_bank;
    uint32_t      status;
    uint16_t      intflag;
    uint32_t      sample_count;
#ifdef ENABLE_YMF7XX_LOG
    uint32_t dbg_frames;
    uint32_t dbg_irqs;
    double   dbg_peak;
    uint32_t dbg_starts;
    uint32_t dbg_stops;
    uint32_t dbg_rd[5]; /* per-second reads of 0004/0100/0104/0108/010C */
#endif
    uint32_t      pb_frame;
    uint32_t      play_ctrl; /* control table latched at the frame boundary */
    ymf_voice_t   voice[PLAY_VOICES];
    ymf_capture_t capture[REC_VOICES];
    pc_timer_t    frame_timer;
    uint64_t      frame_latch;
    pc_timer_t    ds_timer;

    int32_t  out_ring[OUT_RING * 2];
    uint32_t out_rd;
    double   out_frac; /* resampler position between out_rd and out_rd + 1 */
    uint32_t out_wr;

    int16_t  in_ring[IN_RING * 2];
    uint32_t in_wr;
    double   in_rd;
    int      in_started;

    ac97_codec_t *codec;
    int           ac97_pending; /* write command waiting for its data word */

    /* Legacy block. */
    sb_t    *sb;
    int      sblink; /* the SB-Link cable is plugged into the board */
    int (*sb_dma_readb)(void *priv);
    int (*sb_dma_writeb)(void *priv, uint8_t val);
    int (*sb_dma_readw)(void *priv);
    int (*sb_dma_writew)(void *priv, uint16_t val);
    void    *sb_dma_priv;
    int      sb_dma_state;   /* last gate result logged, -1 = none yet */
    uint32_t sb_dma_refused; /* bytes the gate held back since then */
    void    *gameport;
    uint16_t sb_base;
    uint16_t fm_base;
    uint32_t fm_writes;
    uint8_t  sb_mixer_index;
    uint8_t  sb_scan_ctrl;
    uint8_t  fm_index[2];      /* OPL3 register selected per array */
    uint8_t  fm_regs[2][0x100]; /* OPL3 registers as written, for reads */
    int      legacy_inta;
    int      legacy_sb_irq;
    int      legacy_mpu_irq;

    int legacy_preset;
    int spdif_listen; /* host hears the S/PDIF output instead of the analog one */
    int spdif_in_host; /* the host's audio input is wired to the S/PDIF input */

    void *src_out; /* host sound source for the controller's output */
} ymf7xx_t;

static const uint16_t fm_ports[4]  = { 0x388, 0x398, 0x3a0, 0x3a8 };
static const uint16_t sb_ports[4]  = { 0x220, 0x240, 0x260, 0x280 };
static const uint16_t mpu_ports[4] = { 0x330, 0x300, 0x332, 0x334 };
static const uint16_t joy_ports[4] = { 0x201, 0x202, 0x204, 0x205 };
/* Values 5-7 are reserved; fall back to IRQ 5. */
static const uint8_t irqs[8] = { 5, 7, 9, 10, 11, 5, 5, 5 };
/* Value 2 is reserved; treat it as DMA 3. */
static const uint8_t dmas[4] = { 0, 1, 3, 3 };

#ifdef ENABLE_YMF7XX_LOG
int ymf7xx_do_log = ENABLE_YMF7XX_LOG;

static void
ymf7xx_log(const char *fmt, ...)
{
    va_list ap;

    if (ymf7xx_do_log) {
        va_start(ap, fmt);
        pclog_ex(fmt, ap);
        va_end(ap);
    }
}
#else
#    define ymf7xx_log(fmt, ...)
#endif

/* ------------------------------------------------------------------ */
/* Helpers                                                            */
/* ------------------------------------------------------------------ */

static uint16_t
ymf_pci_readw(const ymf7xx_t *dev, int reg)
{
    return dev->pci_regs[reg] | (dev->pci_regs[reg + 1] << 8);
}

static uint32_t
ymf_reg32(const ymf7xx_t *dev, uint32_t off)
{
    return dev->regs[off] | (dev->regs[off + 1] << 8) | (dev->regs[off + 2] << 16) | ((uint32_t) dev->regs[off + 3] << 24);
}

static uint16_t
ymf_reg16(const ymf7xx_t *dev, uint32_t off)
{
    return dev->regs[off] | (dev->regs[off + 1] << 8);
}

static void
ymf_set_reg16(ymf7xx_t *dev, uint32_t off, uint16_t val)
{
    dev->regs[off]     = val & 0xff;
    dev->regs[off + 1] = val >> 8;
}

static uint32_t
mem_rd32(uint32_t addr)
{
    uint8_t b[4];

    dma_bm_read(addr, b, 4, 4);
    return b[0] | (b[1] << 8) | (b[2] << 16) | ((uint32_t) b[3] << 24);
}

static void
mem_wr32(uint32_t addr, uint32_t val)
{
    uint8_t b[4] = { val & 0xff, (val >> 8) & 0xff, (val >> 16) & 0xff, val >> 24 };

    dma_bm_write(addr, b, 4, 4);
}

static int
ymf_dsp_running(const ymf7xx_t *dev)
{
    return (ymf_reg32(dev, YDSXGR_CONFIG) & CONFIG_DSPEN) && (ymf_reg32(dev, YDSXGR_MODE) & MODE_RUN);
}

/* ------------------------------------------------------------------ */
/* Interrupts                                                         */
/* ------------------------------------------------------------------ */

static void
ymf_update_irq(ymf7xx_t *dev)
{
    int level = (dev->status & STATUS_IRQ) || (dev->intflag & INTFLAG_TIMER);

    if (dev->legacy_inta)
        level |= dev->legacy_sb_irq || dev->legacy_mpu_irq;

    if (level)
        pci_set_irq(dev->pci_slot, PCI_INTA, &dev->irq_state);
    else
        pci_clear_irq(dev->pci_slot, PCI_INTA, &dev->irq_state);
}

static void
ymf_sb_irq(void *priv, int set)
{
    ymf7xx_t *dev = (ymf7xx_t *) priv;

    if (dev->legacy_inta) {
        dev->legacy_sb_irq = set;
        ymf_update_irq(dev);
    } else if (set)
        picint(1 << dev->sb->dsp.sb_irqnum);
    else
        picintc(1 << dev->sb->dsp.sb_irqnum);
}

static void
ymf_mpu_irq(void *priv, int set)
{
    ymf7xx_t *dev = (ymf7xx_t *) priv;

    /* In ISA mode the MPU raises its own IRQ line (mpu401_setirq). */
    if (dev->legacy_inta) {
        dev->legacy_mpu_irq = set;
        ymf_update_irq(dev);
    }
}

static int
ymf_mpu_irq_pending(void *priv)
{
    const ymf7xx_t *dev = (ymf7xx_t *) priv;

    return dev->legacy_mpu_irq;
}

/* ------------------------------------------------------------------ */
/* Legacy audio block                                                 */
/* ------------------------------------------------------------------ */

/* Whether the Sound Blaster block's DMA requests reach the 8237. The
   chip has no DMA controller of its own and no ISA DRQ lines; SMOD picks
   how the request crosses the PCI bus (YMF744B manual, PCI 42h):
   - PC/PCI: over PCREQ#/PCGNT#, which only reach a chipset that speaks
     PC/PCI through the SB-Link cable, so the board needs the header and
     the cable must be plugged in.
   - Distributed DMA: the card is a DDMA slave at the base in 4Ch, and the
     chipset's DDMA master must send the SB channel there.
   Anything else (the reserved values, or a path that is missing) leaves
   the DSP waiting for data that never comes, as on the real card. */
static int
ymf_sb_dma_connected(ymf7xx_t *dev)
{
    const uint16_t legacy  = ymf_pci_readw(dev, PCIR_DSXG_LEGACY);
    const uint16_t elegacy = ymf_pci_readw(dev, PCIR_DSXG_ELEGACY);
    const uint16_t ddma    = ymf_pci_readw(dev, PCIR_DSXG_DDMA);

    switch ((elegacy & ELEGACY_SMOD) >> 11) {
        case SMOD_PCPCI:
            return dev->sblink && machine_has_flags_64(machine, MACHINE_SBLINK);
        case SMOD_DDMA:
            return (ddma & DDMA_CE) &&
                   ddma_channel_is_mapped(dmas[(legacy & LEGACY_SDMA) >> 6], ddma & DDMA_BASE);
        default:
            return 0;
    }
}

/* Gate a DSP DMA access, logging each change between connected and not,
   and how many bytes were held back while not connected. */
static int
ymf_sb_dma_gate(ymf7xx_t *dev, const char *what)
{
    const int connected = ymf_sb_dma_connected(dev);

    if (connected != dev->sb_dma_state) {
#ifdef ENABLE_YMF7XX_LOG
        const uint16_t legacy  = ymf_pci_readw(dev, PCIR_DSXG_LEGACY);
        const uint16_t elegacy = ymf_pci_readw(dev, PCIR_DSXG_ELEGACY);
        const uint16_t ddma    = ymf_pci_readw(dev, PCIR_DSXG_DDMA);

        if (dev->sb_dma_refused)
            ymf7xx_log("YMF7xx: SB DMA held back %u bytes while not connected\n", dev->sb_dma_refused);
        ymf7xx_log("YMF7xx: SB DMA %s on channel %d at the first %s: SMOD %d, "
                   "4Ch %04X, cable %d, board SB-Link %d, chipset DDMA mapped %d\n",
                   connected ? "connected" : "NOT connected", dmas[(legacy & LEGACY_SDMA) >> 6], what,
                   (elegacy & ELEGACY_SMOD) >> 11, ddma, dev->sblink,
                   !!machine_has_flags_64(machine, MACHINE_SBLINK),
                   ddma_channel_is_mapped(dmas[(legacy & LEGACY_SDMA) >> 6], ddma & DDMA_BASE));
#endif
        dev->sb_dma_state   = connected;
        dev->sb_dma_refused = 0;
    }

    if (!connected)
        dev->sb_dma_refused++;

    return connected;
}

static int
ymf_sb_dma_readb(void *priv)
{
    ymf7xx_t *dev = (ymf7xx_t *) priv;

    if (!ymf_sb_dma_gate(dev, "read"))
        return DMA_NODATA;

    return dev->sb_dma_readb(dev->sb_dma_priv);
}

static int
ymf_sb_dma_writeb(void *priv, uint8_t val)
{
    ymf7xx_t *dev = (ymf7xx_t *) priv;

    if (!ymf_sb_dma_gate(dev, "write"))
        return 1; /* no data taken */

    return dev->sb_dma_writeb(dev->sb_dma_priv, val);
}

/* The SB Pro DSP never uses 16-bit DMA; pass it through the same gate. */
static int
ymf_sb_dma_readw(void *priv)
{
    ymf7xx_t *dev = (ymf7xx_t *) priv;

    if (!ymf_sb_dma_gate(dev, "word read") || (dev->sb_dma_readw == NULL))
        return DMA_NODATA;

    return dev->sb_dma_readw(dev->sb_dma_priv);
}

static int
ymf_sb_dma_writew(void *priv, uint16_t val)
{
    ymf7xx_t *dev = (ymf7xx_t *) priv;

    if (!ymf_sb_dma_gate(dev, "word write") || (dev->sb_dma_writew == NULL))
        return 1;

    return dev->sb_dma_writew(dev->sb_dma_priv, val);
}

/* Bits each OPL3 register keeps, per the YMF724F datasheet's "OPL3 Data
   Register Array 0/1 (R/W)" tables; registers marked "exist, but do not
   function" still read back. 0 = no register at that address. */
static uint8_t
ymf_fm_reg_mask(uint8_t bank, uint8_t reg)
{
    if (reg <= 0x01)
        return 0xff; /* LSI TEST */
    if (((reg >= 0x20) && (reg <= 0x35)) || ((reg >= 0x40) && (reg <= 0x55)) ||
        ((reg >= 0x60) && (reg <= 0x75)) || ((reg >= 0x80) && (reg <= 0x95)) ||
        ((reg >= 0xa0) && (reg <= 0xa8)) || ((reg >= 0xc0) && (reg <= 0xc8)))
        return 0xff;
    if ((reg >= 0xb0) && (reg <= 0xb8))
        return 0x3f; /* KON, BLOCK, F-NUM (H) */
    if ((reg >= 0xe0) && (reg <= 0xf5))
        return 0x07; /* WS */

    if (bank) {
        switch (reg) {
            case 0x04:
                return 0x3f; /* CONNECTION SEL */
            case 0x05:
                return 0x07; /* NEW, plus two bits that do nothing */
            default:
                return 0x00;
        }
    }

    switch (reg) {
        case 0x02: /* TIMER 1 */
        case 0x03: /* TIMER 2 */
        case 0xbd: /* DAM, DVB, RHY, BD, SD, TOM, TC, HH */
            return 0xff;
        case 0x04:
            return 0x63; /* MT1, MT2, ST2, ST1; RST only clears the flags */
        case 0x08:
            return 0x40; /* NTS */
        default:
            return 0x00;
    }
}

/* The OPL3 behind the FM and SB ports. Unlike a YMF262, the DS-XG's data
   ports are readable (YMF724F datasheet, FMBase+1/+3 "R/W"); Yamaha's
   SETUPDS finds the FM block by writing 00h and FFh to 105h and reading
   back 00h and 07h. With logging on, what FM detection uses is recorded:
   status reads, the timer registers 02h-04h and 105h. */
#ifdef ENABLE_YMF7XX_LOG
static int
ymf_fm_reg_logged(uint8_t bank, uint8_t reg)
{
    return bank ? (reg == 0x05) : ((reg >= 0x02) && (reg <= 0x04));
}
#endif

static uint8_t
ymf_fm_read(uint16_t addr, void *priv)
{
    ymf7xx_t     *dev  = (ymf7xx_t *) priv;
    sb_t         *sb   = dev->sb;
    const uint8_t bank = !!(addr & 2);
    uint8_t       ret;

    if (addr & 1) {
        const uint8_t reg = dev->fm_index[bank];

        ret = dev->fm_regs[bank][reg] & ymf_fm_reg_mask(bank, reg);
#ifdef ENABLE_YMF7XX_LOG
        if (ymf_fm_reg_logged(bank, reg))
            ymf7xx_log("YMF7xx: FM [R] %03X reg %X%02X = %02X\n", addr, bank, reg, ret);
#endif
    } else {
        ret = sb->opl.read(addr, sb->opl.priv);
        ymf7xx_log("YMF7xx: FM [R] %03X status = %02X\n", addr, ret);
    }

    return ret;
}

static void
ymf_fm_write(uint16_t addr, uint8_t val, void *priv)
{
    ymf7xx_t     *dev  = (ymf7xx_t *) priv;
    sb_t         *sb   = dev->sb;
    /* Address/data pairs: +0/+1 are bank 0, +2/+3 bank 1. */
    const uint8_t bank = !!(addr & 2);

    if (!(addr & 1))
        dev->fm_index[bank] = val;
    else {
        dev->fm_regs[bank][dev->fm_index[bank]] = val;
#ifdef ENABLE_YMF7XX_LOG
        if (ymf_fm_reg_logged(bank, dev->fm_index[bank]))
            ymf7xx_log("YMF7xx: FM [W] %03X reg %X%02X = %02X\n", addr, bank, dev->fm_index[bank], val);
        /* Everything else only as a running count, so music doesn't flood the log. */
        else if (!(++dev->fm_writes & 0xff))
            ymf7xx_log("YMF7xx: FM %u data writes so far, last %03X reg %X%02X = %02X\n", dev->fm_writes, addr, bank, dev->fm_index[bank], val);
#endif
    }

    sb->opl.write(addr, val, sb->opl.priv);
}

/* The SB Pro mixer space of the DS-1 adds three registers of its own
   (YMF724F datasheet 2-2-2/2-2-3): F0h scan control, F1h scan data and
   F8h, the read-only interrupt flag with SBI in bit 0. The native
   driver reads F8h from its shared INTA# handler to tell whether the
   SB DSP raised the interrupt, so it must not read back as FFh. */
#define SBMIX_SCANCTRL 0xf0
#define SBMIX_SCANDATA 0xf1
#define SBMIX_IRQFLAG  0xf8
#define SCAN_SBPDR     0x01
#define SCAN_SBPDA     0x80

static void
ymf_sb_mixer_write(uint16_t addr, uint8_t val, void *priv)
{
    ymf7xx_t *dev = (ymf7xx_t *) priv;

    if (!(addr & 1))
        dev->sb_mixer_index = val;
    else {
        ymf7xx_log("YMF7xx: SB mixer [W] %03X reg %02X = %02X\n", addr, dev->sb_mixer_index, val);
        switch (dev->sb_mixer_index) {
            case SBMIX_SCANCTRL:
                dev->sb_scan_ctrl = val & 0x0f;
                return;
            case SBMIX_SCANDATA:
            case SBMIX_IRQFLAG:
                return;
            default:
                break;
        }
    }

    sb_ct1345_mixer_write(addr, val, dev->sb);
}

static uint8_t
ymf_sb_mixer_read(uint16_t addr, void *priv)
{
    const ymf7xx_t *dev = (ymf7xx_t *) priv;
    const sb_t     *sb  = dev->sb;
    uint8_t         ret;

    if (!(addr & 1))
        return sb_ct1345_mixer_read(addr, dev->sb);

    switch (dev->sb_mixer_index) {
        case SBMIX_SCANCTRL:
            /* SBPDA acknowledges a power-down request at once. */
            ret = dev->sb_scan_ctrl | ((dev->sb_scan_ctrl & SCAN_SBPDR) ? SCAN_SBPDA : 0x00);
            break;
        case SBMIX_SCANDATA:
            ret = 0x00;
            break;
        case SBMIX_IRQFLAG:
            ret = (sb->dsp.sb_irq8 || sb->dsp.sb_irq16) ? 0x01 : 0x00;
            /* Polled on every shared interrupt: only log a pending flag. */
            if (ret)
                ymf7xx_log("YMF7xx: SB mixer [R] %03X reg F8 = %02X\n", addr, ret);
            return ret;
        default:
            ret = sb_ct1345_mixer_read(addr, dev->sb);
            break;
    }

    ymf7xx_log("YMF7xx: SB mixer [R] %03X reg %02X = %02X\n", addr, dev->sb_mixer_index, ret);

    return ret;
}
#define YMF_SB_MIXER_HANDLERS ymf_sb_mixer_read, NULL, NULL, ymf_sb_mixer_write, NULL, NULL, dev

static void
ymf_remap_legacy(ymf7xx_t *dev)
{
    sb_t          *sb      = dev->sb;
    const uint16_t legacy  = ymf_pci_readw(dev, PCIR_DSXG_LEGACY);
    const uint16_t elegacy = ymf_pci_readw(dev, PCIR_DSXG_ELEGACY);
    uint16_t       mpu_base;
    uint16_t       joy_base;

    if (dev->sb_base) {
        sb_dsp_setaddr(&sb->dsp, 0);
        io_removehandler(dev->sb_base, 4, ymf_fm_read, NULL, NULL, ymf_fm_write, NULL, NULL, dev);
        io_removehandler(dev->sb_base + 8, 2, ymf_fm_read, NULL, NULL, ymf_fm_write, NULL, NULL, dev);
        io_removehandler(dev->sb_base + 4, 2, YMF_SB_MIXER_HANDLERS);
        dev->sb_base = 0;
    }
    if (dev->fm_base) {
        io_removehandler(dev->fm_base, 4, ymf_fm_read, NULL, NULL, ymf_fm_write, NULL, NULL, dev);
        dev->fm_base = 0;
    }
    mpu401_change_addr(sb->mpu, 0);
    mpu401_setirq(sb->mpu, 0);
    gameport_remap(dev->gameport, 0);

    /* SIEN:IMOD = 0:1 routes the legacy interrupts to INTA#. */
    dev->legacy_inta = !(legacy & LEGACY_SIEN) && (elegacy & ELEGACY_IMOD);
    if (!dev->legacy_inta)
        dev->legacy_sb_irq = dev->legacy_mpu_irq = 0;
    ymf_update_irq(dev);

    /* The legacy block decodes regardless of the PCI command register:
       the YMF724/740 have no I/O BARs, so a BIOS may never set I/O enable. */
    if (legacy & LEGACY_LAD) {
        sb->opl_enabled = 0;
        ymf7xx_log("YMF7xx: legacy audio disabled\n");
        return;
    }

    sb->opl_enabled = !!(legacy & LEGACY_FMEN);
    if (sb->opl_enabled) {
        if (YMF_HAS_LEGACY_BASES(dev))
            dev->fm_base = ymf_pci_readw(dev, PCIR_DSXG_FMBASE) & 0xfffc;
        else
            dev->fm_base = fm_ports[elegacy & ELEGACY_FMIO];
        if (dev->fm_base)
            io_sethandler(dev->fm_base, 4, ymf_fm_read, NULL, NULL, ymf_fm_write, NULL, NULL, dev);
    }

    if (legacy & LEGACY_SBEN) {
        if (YMF_HAS_LEGACY_BASES(dev))
            dev->sb_base = ymf_pci_readw(dev, PCIR_DSXG_SBBASE) & 0xfff0;
        else
            dev->sb_base = sb_ports[(elegacy & ELEGACY_SBIO) >> 2];
        if (dev->sb_base) {
            sb_dsp_setaddr(&sb->dsp, dev->sb_base);
            sb_dsp_setirq(&sb->dsp, irqs[(legacy & LEGACY_SBIRQ) >> 8]);
            sb_dsp_setdma8(&sb->dsp, dmas[(legacy & LEGACY_SDMA) >> 6]);
            if (sb->opl_enabled) {
                io_sethandler(dev->sb_base, 4, ymf_fm_read, NULL, NULL, ymf_fm_write, NULL, NULL, dev);
                io_sethandler(dev->sb_base + 8, 2, ymf_fm_read, NULL, NULL, ymf_fm_write, NULL, NULL, dev);
            }
            io_sethandler(dev->sb_base + 4, 2, YMF_SB_MIXER_HANDLERS);
        }
    }

    if (legacy & LEGACY_MEN) {
        if (YMF_HAS_LEGACY_BASES(dev))
            mpu_base = ymf_pci_readw(dev, PCIR_DSXG_MPU401BASE) & 0xfffe;
        else
            mpu_base = mpu_ports[(elegacy & ELEGACY_MPUIO) >> 4];
        mpu401_change_addr(sb->mpu, mpu_base);
        if ((legacy & LEGACY_MIEN) && !dev->legacy_inta)
            mpu401_setirq(sb->mpu, irqs[(legacy & LEGACY_MPUIRQ) >> 11]);
    }

    if (legacy & LEGACY_JPEN) {
        if (YMF_HAS_LEGACY_BASES(dev))
            joy_base = ymf_pci_readw(dev, PCIR_DSXG_JOYBASE);
        else
            joy_base = joy_ports[(elegacy & ELEGACY_JSIO) >> 6];
        gameport_remap(dev->gameport, joy_base);
    }

    ymf7xx_log("YMF7xx: legacy %04X/%04X: SB %03X FM %03X INTA %d, SB DMA mode %d %s\n", legacy, elegacy, dev->sb_base, dev->fm_base, dev->legacy_inta,
               (elegacy & ELEGACY_SMOD) >> 11, ymf_sb_dma_connected(dev) ? "connected" : "not connected");
}

/* ------------------------------------------------------------------ */
/* Host audio input (for the capture slots)                           */
/* ------------------------------------------------------------------ */

/* What the S/PDIF receiver reports in SPDIFInCtrl bits 1-2. With the
   host's input wired to it, it locks to the rate the host input is opened
   at; otherwise nothing is connected. */
static uint32_t
ymf_spdifin_rate(ymf7xx_t *dev)
{
    int rate;

    if (!dev->spdif_in_host || !sound_input_enabled)
        return SPDIFIN_NO_LOCK;

    rate = sound_backend_input_get_rate();
    if (rate <= 0)
        rate = (sb_input_rate == FREQ_48000) ? FREQ_48000 : FREQ_44100;

    return (rate == FREQ_48000) ? SPDIFIN_RATE_48K : SPDIFIN_RATE_44K;
}

static void
ymf_update_input(ymf7xx_t *dev)
{
    /* Capture needs the host's input, and so does an enabled S/PDIF input
       it is wired to (heard through SPDIFOutVol or looped out). */
    const int on = ymf_dsp_running(dev) &&
                   ((ymf_reg32(dev, YDSXGR_MAPOFREC) & 0x03) ||
                    (dev->spdif_in_host && (ymf_reg16(dev, YDSXGR_SPDIFINCTRL) & SPDIFIN_ENABLE)));

    if (on && !dev->in_started) {
        dev->in_wr = 0;
        dev->in_rd = 0.0;
        memset(dev->in_ring, 0, sizeof(dev->in_ring));
        sound_in_start_input();
        dev->in_started = 1;
    } else if (!on && dev->in_started) {
        sound_in_stop_input();
        dev->in_started = 0;
    }
}

static void
ymf_put_buffer(int16_t *buffer, int len, void *priv)
{
    ymf7xx_t *dev = (ymf7xx_t *) priv;

    if (!dev->in_started)
        return;

    for (int c = 0; c < len; c++) {
        const uint32_t i        = dev->in_wr % IN_RING;
        dev->in_ring[i * 2]     = buffer[c * 2];
        dev->in_ring[i * 2 + 1] = buffer[c * 2 + 1];
        dev->in_wr++;
    }

    /* Keep latency bounded if the guest stops consuming. */
    if (((double) dev->in_wr - dev->in_rd) > (IN_RING / 2))
        dev->in_rd = (double) dev->in_wr - (IN_RING / 4);
}

/* ------------------------------------------------------------------ */
/* Playback engine                                                    */
/* ------------------------------------------------------------------ */

static int16_t
ymf_fetch(ymf_voice_t *v, uint32_t addr, int bits8)
{
    const uint32_t line = addr & ~0x3f;
    const uint32_t off  = addr & 0x3f;

    if (!v->cache_valid || (v->cache_addr != line)) {
        dma_bm_read(line, v->cache, 64, 4);
        v->cache_addr  = line;
        v->cache_valid = 1;
    }

    if (bits8)
        return (int16_t) ((v->cache[off] ^ 0x80) << 8);

    if (off == 0x3f) {
        /* Sample straddles the cache line. */
        uint8_t hi;
        dma_bm_read(addr + 1, &hi, 1, 1);
        return (int16_t) (v->cache[off] | (hi << 8));
    }

    return (int16_t) (v->cache[off] | (v->cache[off + 1] << 8));
}

static inline double
ymf_gain(uint32_t val)
{
    /* 0x40000000 is unity gain. */
    return (double) (int32_t) val / 1073741824.0;
}

/* Inverse of ymf_gain, for writing current values back to the bank. */
static inline uint32_t
ymf_gain_raw(double g)
{
    double r = g * 1073741824.0;

    if (r > 2147483647.0)
        r = 2147483647.0;
    else if (r < -2147483648.0)
        r = -2147483648.0;

    return (uint32_t) (int32_t) r;
}

/* Per-voice low-pass filter. lpfK is a one-pole coefficient (the Linux
   driver's table matches 1 - exp(-2*pi*fc/48000) for fc at half the source
   rate; 1.0 is fully open). Two cascaded stages, with lpfQ < 1.0 feeding a
   little resonance back. The exact DS-1 filter topology is not documented,
   so this is an approximation. */
static inline double
ymf_lpf(ymf_voice_t *v, double in, double k, double res)
{
    v->lpf_d1 += k * (in - v->lpf_d1 + res * (v->lpf_d1 - v->lpf_d2));
    v->lpf_d2 += k * (v->lpf_d1 - v->lpf_d2);

    return v->lpf_d2;
}

static void
ymf_render_voice(ymf_voice_t *v, const uint32_t *bank, double *mix, double *eff_bus)
{
    const uint32_t fmt        = bank[PB_FORMAT];
    const int      bits8      = !!(fmt & PB_FMT_8BIT);
    const int      stereo     = !!(fmt & PB_FMT_STEREO);
    const uint32_t ssize      = bits8 ? 1 : 2;
    const uint32_t fsize      = ssize << stereo;
    const uint32_t chan_off   = (stereo && (fmt & PB_FMT_RIGHT)) ? ssize : 0;
    const uint32_t base       = bank[PB_BASE];
    const uint32_t loop_start = bank[PB_LOOP_START];
    const uint32_t loop_end   = bank[PB_LOOP_END];
    const double   gl_end     = ymf_gain(bank[PB_LEFT_GAIN_END]);
    const double   gr_end     = ymf_gain(bank[PB_RIGHT_GAIN_END]);
    const double   eg_end     = ymf_gain(bank[PB_EG_GAIN_END]);
    const uint32_t delta_end  = bank[PB_DELTA_END];
    const double   lpfk_end   = ymf_gain(bank[PB_LPFK_END]);
    const double   lpf_q      = ymf_gain(bank[PB_LPFQ]);
    double         eff_end[3];
    double         res;

    /* A zero-length loop marks a one-shot sample (the Yamaha XG synth uses
       this for pianos, drums and other decaying sounds): it plays through to
       loop_end once and then stays there, silent. */
    const int oneshot = (loop_end == loop_start);

    if ((loop_end < loop_start) || !loop_end || !base) {
#ifdef ENABLE_YMF7XX_LOG
        v->dbg_skipped++;
#endif
        return;
    }

    eff_end[0] = ymf_gain(bank[PB_EFF1_GAIN_END]);
    eff_end[1] = ymf_gain(bank[PB_EFF2_GAIN_END]);
    eff_end[2] = ymf_gain(bank[PB_EFF3_GAIN_END]);

    /* Resonance from lpfQ: none at 1.0, kept small to stay stable. */
    res = (lpf_q > 0.0) ? ((1.0 / lpf_q) - 1.0) : 0.0;
    if (res < 0.0)
        res = 0.0;
    else if (res > 0.5)
        res = 0.5;

    for (int i = 0; i < FRAME_SAMPLES; i++) {
        /* Parameters glide from the current value to the _end value over the frame. */
        const double   t     = (double) i / FRAME_SAMPLES;
        const double   gl    = v->gain_l + (gl_end - v->gain_l) * t;
        const double   gr    = v->gain_r + (gr_end - v->gain_r) * t;
        const double   eg    = v->eg + (eg_end - v->eg) * t;
        const uint64_t delta = (uint64_t) (v->delta + (int64_t) ((double) ((int64_t) delta_end - (int64_t) v->delta) * t));

        uint32_t idx  = (uint32_t) (v->pos >> 32);
        uint32_t next = idx + 1;
        double   s0;
        double   s1;

        if (oneshot) {
            s0 = (idx < loop_end) ? ymf_fetch(v, base + (idx * fsize) + chan_off, bits8) : 0.0;
            s1 = (next < loop_end) ? ymf_fetch(v, base + (next * fsize) + chan_off, bits8) : 0.0;
        } else {
            if (idx >= loop_end)
                idx = loop_start;
            if (next >= loop_end)
                next = loop_start;
            s0 = ymf_fetch(v, base + (idx * fsize) + chan_off, bits8);
            s1 = ymf_fetch(v, base + (next * fsize) + chan_off, bits8);
        }

        const double frac = (double) (uint32_t) v->pos / 4294967296.0;
        double       s    = s0 + (s1 - s0) * frac;
        const double k    = v->lpf_k + (lpfk_end - v->lpf_k) * t;

        /* Skip the filter when it is fully open. */
        if ((k < 1.0) || (res > 0.0))
            s = ymf_lpf(v, s, (k > 1.0) ? 1.0 : ((k < 0.0) ? 0.0 : k), res);
        else
            v->lpf_d1 = v->lpf_d2 = s;
        s *= eg;

        mix[i * 2] += s * gl;
        mix[i * 2 + 1] += s * gr;
#ifdef ENABLE_YMF7XX_LOG
        if (fabs(s * gl) > v->dbg_peak)
            v->dbg_peak = fabs(s * gl);
        if (fabs(s * gr) > v->dbg_peak)
            v->dbg_peak = fabs(s * gr);
        if (fabs(eg) > v->dbg_eg_peak)
            v->dbg_eg_peak = fabs(eg);
#endif

        /* Effect sends (eff1..eff3) feed the effect buses. */
        for (int e = 0; e < 3; e++)
            eff_bus[(e * FRAME_SAMPLES) + i] += s * (v->eff[e] + (eff_end[e] - v->eff[e]) * t);

        /* delta is 4.28 fixed point; position is 32.32. */
        if (oneshot) {
            if ((v->pos >> 32) < loop_end) {
                v->pos += delta << 4;
                if ((v->pos >> 32) >= loop_end) {
                    /* Ran off the end: park there and count it as a loop. */
                    v->pos = (uint64_t) loop_end << 32;
                    v->loop_count++;
                }
            }
            continue;
        }

        v->pos += delta << 4;
        while ((v->pos >> 32) >= loop_end) {
            v->pos -= (uint64_t) (loop_end - loop_start) << 32;
            v->loop_count++;
        }
    }

    v->gain_l = gl_end;
    v->gain_r = gr_end;
    v->eg     = eg_end;
    v->lpf_k  = lpfk_end;
    for (int e = 0; e < 3; e++)
        v->eff[e] = eff_end[e];
    v->delta = delta_end;
    v->num_frames++;
}

static void
ymf_voice_load(ymf_voice_t *v, const uint32_t *bank)
{
    /* Current state from the bank being played this frame. */
    v->pos         = ((uint64_t) bank[PB_START] << 32) | ((uint64_t) (bank[PB_START_FRAC] & 0x0fffffff) << 4);
    v->gain_l      = ymf_gain(bank[PB_LEFT_GAIN]);
    v->gain_r      = ymf_gain(bank[PB_RIGHT_GAIN]);
    v->eg          = ymf_gain(bank[PB_EG_GAIN]);
    v->eff[0]      = ymf_gain(bank[PB_EFF1_GAIN]);
    v->eff[1]      = ymf_gain(bank[PB_EFF2_GAIN]);
    v->eff[2]      = ymf_gain(bank[PB_EFF3_GAIN]);
    v->lpf_k       = ymf_gain(bank[PB_LPFK]);
    v->delta       = bank[PB_DELTA];
    v->loop_count  = bank[PB_LOOP_COUNT];
    v->num_frames  = bank[PB_NUM_OF_FRAMES];
    v->cache_valid = 0;
}

static void
ymf_voice_store(const ymf_voice_t *v, uint32_t addr)
{
    /* The DS-1 writes the current-state half of the bank back each frame.
       Drivers read it: Linux takes the play position from start, and the
       Yamaha XG synth watches the current envelope gain to see when a
       released note has died out. */
    mem_wr32(addr + (PB_NUM_OF_FRAMES * 4), v->num_frames);
    mem_wr32(addr + (PB_LOOP_COUNT * 4), v->loop_count);
    mem_wr32(addr + (PB_START * 4), (uint32_t) (v->pos >> 32));
    mem_wr32(addr + (PB_START_FRAC * 4), (uint32_t) v->pos >> 4);
    mem_wr32(addr + (PB_DELTA * 4), v->delta);
    mem_wr32(addr + (PB_LPFK * 4), ymf_gain_raw(v->lpf_k));
    mem_wr32(addr + (PB_EG_GAIN * 4), ymf_gain_raw(v->eg));
    mem_wr32(addr + (PB_LEFT_GAIN * 4), ymf_gain_raw(v->gain_l));
    mem_wr32(addr + (PB_RIGHT_GAIN * 4), ymf_gain_raw(v->gain_r));
    mem_wr32(addr + (PB_EFF1_GAIN * 4), ymf_gain_raw(v->eff[0]));
    mem_wr32(addr + (PB_EFF2_GAIN * 4), ymf_gain_raw(v->eff[1]));
    mem_wr32(addr + (PB_EFF3_GAIN * 4), ymf_gain_raw(v->eff[2]));
}

static ymf_voice_t *
ymf_voice_lookup(ymf7xx_t *dev, uint32_t bank_addr, int *found)
{
    ymf_voice_t *free_v = NULL;

    for (int n = 0; n < PLAY_VOICES; n++) {
        ymf_voice_t *v = &dev->voice[n];

        if (v->active && (v->bank_addr == bank_addr)) {
            *found = 1;
            return v;
        }
        if (!v->active && !free_v)
            free_v = v;
    }

    *found = 0;
    return free_v;
}

static void
ymf_process_playback(ymf7xx_t *dev, double *mix, double *eff_bus)
{
    /* The table in use is the one latched at the frame boundary: the WDM
       driver builds the next table in the other of its two buffers while the
       DS-1 plays this one, and new voices first play from the bank it filled
       in, one frame later. */
    const uint32_t ctrl_base = dev->play_ctrl;
    const uint32_t bank_size = PLAY_BANK_DWORDS * 4;
    uint32_t       bank[PLAY_BANK_DWORDS];
    uint8_t        raw[PLAY_BANK_DWORDS * 4];
    uint32_t       count;

    dev->pb_frame++;

    count = ctrl_base ? mem_rd32(ctrl_base) : 0;
    if (count > PLAY_VOICES)
        count = PLAY_VOICES;

    for (uint32_t n = 0; n < count; n++) {
        const uint32_t bank_addr = mem_rd32(ctrl_base + 4 + (n * 4));
        ymf_voice_t   *v;
        int            found;

        if (!bank_addr)
            continue;

        v = ymf_voice_lookup(dev, bank_addr, &found);
        if (!v)
            continue;
        if (found && (v->seen == dev->pb_frame))
            continue; /* listed twice: render once */

        dma_bm_read(bank_addr + (dev->active_bank * bank_size), raw, sizeof(raw), 4);
        for (int i = 0; i < PLAY_BANK_DWORDS; i++)
            bank[i] = raw[i * 4] | (raw[i * 4 + 1] << 8) | (raw[i * 4 + 2] << 16) | ((uint32_t) raw[i * 4 + 3] << 24);

        if (!found) {
            v->active    = 1;
            v->bank_addr = bank_addr;
            v->lpf_d1    = 0.0;
            v->lpf_d2    = 0.0;
#ifdef ENABLE_YMF7XX_LOG
            dev->dbg_starts++;
            v->dbg_life    = 0;
            v->dbg_skipped = 0;
            v->dbg_peak    = 0.0;
            v->dbg_eg_peak = 0.0;
            {
                const uint32_t o = bank_addr + ((dev->active_bank ^ 1) * bank_size);
                ymf7xx_log("YMF7xx: von %08X/%d fmt=%08X def=%08X base=%08X loop=%X-%X(%X) st=%X.%07X d=%08X>%08X "
                           "eg=%08X>%08X l=%08X>%08X r=%08X>%08X k=%08X>%08X q=%08X e=%08X/%08X/%08X n=%u lc=%u | other st=%X base=%08X eg=%08X>%08X | data %08X %08X\n",
                           bank_addr, dev->active_bank, bank[PB_FORMAT], bank[PB_LOOP_DEFAULT], bank[PB_BASE],
                           bank[PB_LOOP_START], bank[PB_LOOP_END], bank[PB_LOOP_FRAC], bank[PB_START], bank[PB_START_FRAC],
                           bank[PB_DELTA], bank[PB_DELTA_END], bank[PB_EG_GAIN], bank[PB_EG_GAIN_END],
                           bank[PB_LEFT_GAIN], bank[PB_LEFT_GAIN_END], bank[PB_RIGHT_GAIN], bank[PB_RIGHT_GAIN_END],
                           bank[PB_LPFK], bank[PB_LPFK_END], bank[PB_LPFQ],
                           bank[PB_EFF1_GAIN_END], bank[PB_EFF2_GAIN_END], bank[PB_EFF3_GAIN_END],
                           bank[PB_NUM_OF_FRAMES], bank[PB_LOOP_COUNT],
                           mem_rd32(o + (PB_START * 4)), mem_rd32(o + (PB_BASE * 4)),
                           mem_rd32(o + (PB_EG_GAIN * 4)), mem_rd32(o + (PB_EG_GAIN_END * 4)),
                           mem_rd32(bank[PB_BASE]), mem_rd32(bank[PB_BASE] + 4));
            }
#endif
        }
#ifdef ENABLE_YMF7XX_LOG
        if (v->dbg_life == 0) {
            const uint32_t o = bank_addr + ((dev->active_bank ^ 1) * bank_size);
            const uint32_t b = bank[PB_BASE];

            ymf7xx_log("YMF7xx: vdat %08X other fmt=%08X d=%08X loop=%X-%X | %08X %08X %08X %08X %08X %08X %08X %08X\n",
                       bank_addr, mem_rd32(o + (PB_FORMAT * 4)), mem_rd32(o + (PB_DELTA_END * 4)),
                       mem_rd32(o + (PB_LOOP_START * 4)), mem_rd32(o + (PB_LOOP_END * 4)),
                       mem_rd32(b), mem_rd32(b + 4), mem_rd32(b + 8), mem_rd32(b + 12),
                       mem_rd32(b + 16), mem_rd32(b + 20), mem_rd32(b + 24), mem_rd32(b + 28));
            v->dbg_changes = 0;
        } else if (((bank[PB_FORMAT] != v->dbg_fmt) || (bank[PB_DELTA_END] != v->dbg_delta) ||
                    (bank[PB_LOOP_END] != v->dbg_loop) || (bank[PB_BASE] != v->dbg_base)) &&
                   (v->dbg_changes++ < 8))
            ymf7xx_log("YMF7xx: vchg %08X/%d frame %u fmt=%08X d=%08X loop=%X base=%08X\n",
                       bank_addr, dev->active_bank, v->dbg_life, bank[PB_FORMAT], bank[PB_DELTA_END],
                       bank[PB_LOOP_END], bank[PB_BASE]);
        v->dbg_fmt   = bank[PB_FORMAT];
        v->dbg_delta = bank[PB_DELTA_END];
        v->dbg_loop  = bank[PB_LOOP_END];
        v->dbg_base  = bank[PB_BASE];
        v->dbg_life++;
#endif
        v->seen = dev->pb_frame;

        ymf_voice_load(v, bank);
        ymf_render_voice(v, bank, mix, eff_bus);
        ymf_voice_store(v, bank_addr + ((dev->active_bank ^ 1) * bank_size));
    }

    /* Forget voices no longer listed. */
    for (int n = 0; n < PLAY_VOICES; n++) {
        ymf_voice_t *v = &dev->voice[n];

        if (v->active && (v->seen != dev->pb_frame)) {
            v->active = 0;
#ifdef ENABLE_YMF7XX_LOG
            dev->dbg_stops++;
            ymf7xx_log("YMF7xx: voff %08X frames=%u skipped=%u peak=%.0f egpeak=%.3f pos=%X lc=%u changes=%u\n",
                       v->bank_addr, v->dbg_life, v->dbg_skipped, v->dbg_peak, v->dbg_eg_peak,
                       (uint32_t) (v->pos >> 32), v->loop_count, v->dbg_changes);
#endif
        }
    }
}

/* ------------------------------------------------------------------ */
/* Capture engine                                                     */
/* ------------------------------------------------------------------ */

/* The host's audio input as one 48 kHz frame: the rate at which the codec
   delivers its ADC over the AC-link, and the rate the S/PDIF receiver's
   sample rate converter turns its input into. */
static void
ymf_fill_host_input(ymf7xx_t *dev, double *adc)
{
    const int    cap_rate = sound_backend_input_get_rate();
    const double step     = (double) ((cap_rate > 0) ? cap_rate : SOUND_FREQ) / (double) DSXG_RATE;
    double       in       = dev->in_rd;

    if (!dev->in_started) {
        memset(adc, 0, FRAME_SAMPLES * 2 * sizeof(double));
        return;
    }

    for (int i = 0; i < FRAME_SAMPLES; i++) {
        const uint32_t ri = ((uint32_t) in) % IN_RING;

        adc[i * 2]     = dev->in_ring[ri * 2];
        adc[i * 2 + 1] = dev->in_ring[ri * 2 + 1];
        in += step;
    }

    /* Never read past what the host has delivered. */
    if (in > (double) dev->in_wr)
        in = (double) dev->in_wr;
    dev->in_rd = in;
}

/* 14-bit digital mixer volume, 0x3fff = unity; left in the low word. */
static double
ymf_mixvol(ymf7xx_t *dev, uint32_t reg, int right)
{
    return (double) ((ymf_reg32(dev, reg) >> (right ? 16 : 0)) & 0x3fff) / 16383.0;
}

/* Capture slots, as in Linux snd-ymfpci:
   - REC (bank 0) records the digital loop mix: every source of the
     digital mixer, each through its loop volume (xxxLOOPVOL). Only the
     native DAC (the voice mix), the primary ADC and the S/PDIF input
     reach it here; the secondary ADC and ZV carry no signal, and the legacy
     SB/FM audio is mixed by 86Box outside the chip. Linux leaves only
     PRIADCLOOPVOL up, which records the codec input.
   - ADC (bank 1) records the AC'97 ADC directly. On the YMF754 Global
     Control bit 8 switches it to "direct recording" of the S/PDIF input
     (bit 9 clear) or the ZV port (bit 9 set, no signal). */
static void
ymf_process_capture(ymf7xx_t *dev, const double *mix, const double *adc, const double *spdif)
{
    const uint32_t map       = ymf_reg32(dev, YDSXGR_MAPOFREC);
    const uint32_t ctrl_base = ymf_reg32(dev, YDSXGR_RECCTRLBASE);
    const uint32_t bank_size = REC_BANK_DWORDS * 4;
    double         loop[FRAME_SAMPLES * 2];

    if (!ctrl_base || !(map & 0x03))
        return;

    if (map & 0x01) {
        const double dac_l = ymf_mixvol(dev, YDSXGR_NATIVEDACLOOPVOL, 0);
        const double dac_r = ymf_mixvol(dev, YDSXGR_NATIVEDACLOOPVOL, 1);
        const double adc_l = ymf_mixvol(dev, YDSXGR_PRIADCLOOPVOL, 0);
        const double adc_r = ymf_mixvol(dev, YDSXGR_PRIADCLOOPVOL, 1);
        const double spd_l = ymf_mixvol(dev, YDSXGR_SPDIFLOOPVOL, 0);
        const double spd_r = ymf_mixvol(dev, YDSXGR_SPDIFLOOPVOL, 1);

        for (int i = 0; i < FRAME_SAMPLES; i++) {
            loop[i * 2]     = (mix[i * 2] * dac_l) + (adc[i * 2] * adc_l) + (spdif[i * 2] * spd_l);
            loop[i * 2 + 1] = (mix[i * 2 + 1] * dac_r) + (adc[i * 2 + 1] * adc_r) + (spdif[i * 2 + 1] * spd_r);
        }
    }

    const uint16_t gctrl     = ymf_reg16(dev, YDSXGR_GLOBALCTRL);
    const double  *adc_src   = adc;
    int            adc_quiet = 0;

    if ((dev->type == YMF754) && (gctrl & GLOBALCTRL_DRECSRC)) {
        if (gctrl & GLOBALCTRL_DRECZV)
            adc_quiet = 1;
        else
            adc_src = spdif;
    }

    for (int s = 0; s < REC_VOICES; s++) {
        if (!(map & (1 << s)))
            continue;

        /* Slot 0 is REC, slot 1 is ADC. */
        const uint32_t fmt  = ymf_reg32(dev, s ? YDSXGR_ADCFORMAT : YDSXGR_RECFORMAT);
        const uint32_t sr   = ymf_reg32(dev, s ? YDSXGR_ADCSLOTSR : YDSXGR_RECSLOTSR) & 0xffff;
        const double   rate = (double) DSXG_RATE * 4096.0 / (double) (sr + 1);
        const uint32_t addr = ctrl_base + (((s * 2) + dev->active_bank) * bank_size);
        const uint32_t base = mem_rd32(addr + (CB_BASE * 4));
        const uint32_t end  = mem_rd32(addr + (CB_LOOP_END * 4));
        uint32_t       pos  = mem_rd32(addr + (CB_START * 4));
        uint32_t       nl   = mem_rd32(addr + (CB_NUM_OF_LOOPS * 4));
        const int      b8   = !!(fmt & CAP_FMT_8BIT);
        const int      st   = !!(fmt & CAP_FMT_STEREO);
        const double  *src  = s ? adc_src : loop;
        ymf_capture_t *cap  = &dev->capture[s];
        const double   step = (double) DSXG_RATE / rate;

        if (!base || !end)
            continue;

        /* Resample the 48 kHz frame to the slot rate. */
        for (; cap->pos < (double) FRAME_SAMPLES; cap->pos += step) {
            const int i = (int) cap->pos;
            double    fl = (s && adc_quiet) ? 0.0 : src[i * 2];
            double    fr = (s && adc_quiet) ? 0.0 : src[i * 2 + 1];
            uint8_t   buf[4];
            uint32_t  len = 0;

            if (!st)
                fl = fr = (fl + fr) / 2.0;
            fl = (fl > 32767.0) ? 32767.0 : ((fl < -32768.0) ? -32768.0 : fl);
            fr = (fr > 32767.0) ? 32767.0 : ((fr < -32768.0) ? -32768.0 : fr);

            const int16_t l = (int16_t) fl;
            const int16_t r = (int16_t) fr;

            if (b8) {
                buf[len++] = (uint8_t) ((l >> 8) ^ 0x80);
                if (st)
                    buf[len++] = (uint8_t) ((r >> 8) ^ 0x80);
            } else {
                buf[len++] = l & 0xff;
                buf[len++] = (l >> 8) & 0xff;
                if (st) {
                    buf[len++] = r & 0xff;
                    buf[len++] = (r >> 8) & 0xff;
                }
            }

            if ((pos + len) > end)
                pos = 0;
            dma_bm_write(base + pos, buf, len, 1);
            pos += len;
            if (pos >= end) {
                pos = 0;
                nl++;
            }
        }
        cap->pos -= (double) FRAME_SAMPLES;

        for (int b = 0; b < 2; b++) {
            const uint32_t baddr = ctrl_base + (((s * 2) + b) * bank_size);

            mem_wr32(baddr + (CB_START * 4), pos);
            mem_wr32(baddr + (CB_NUM_OF_LOOPS * 4), nl);
        }
    }
}

/* ------------------------------------------------------------------ */
/* Effect slots                                                       */
/* ------------------------------------------------------------------ */

/* Effect banks share the capture bank layout (base, loop_end, start, temp).
   Each enabled slot (MapOfEffect bit n) receives one effect bus as a
   16-bit mono ring buffer in host memory, counted in samples (the Linux
   AC-3 setup uses loop_end = 1024 for 2048-byte buffers). The driver runs
   reverb/chorus on that data itself and plays the result back on an
   ordinary voice.

   Bus mapping is assumed: slots 0-2 take the eff1-eff3 sends, slots 3-4
   (AC-3 in Linux) take the eff2/eff3 rear pair. */
static const uint8_t eff_slot_bus[EFF_VOICES] = { 0, 1, 2, 1, 2 };

static void
ymf_process_effects(ymf7xx_t *dev, const double *eff_bus)
{
    const uint32_t map       = ymf_reg32(dev, YDSXGR_MAPOFEFFECT);
    const uint32_t ctrl_base = ymf_reg32(dev, YDSXGR_EFFCTRLBASE);
    const uint32_t bank_size = EFF_BANK_DWORDS * 4;
    uint8_t        buf[FRAME_SAMPLES * 2];

    if (!ctrl_base || !(map & ((1 << EFF_VOICES) - 1)))
        return;

    for (int s = 0; s < EFF_VOICES; s++) {
        if (!(map & (1 << s)))
            continue;

        const uint32_t addr = ctrl_base + (((s * 2) + dev->active_bank) * bank_size);
        const uint32_t base = mem_rd32(addr + (CB_BASE * 4));
        const uint32_t end  = mem_rd32(addr + (CB_LOOP_END * 4));
        uint32_t       pos  = mem_rd32(addr + (CB_START * 4));
        const double  *bus  = &eff_bus[eff_slot_bus[s] * FRAME_SAMPLES];
        int            done = 0;

        if (!base || !end)
            continue;
        if (pos >= end)
            pos = 0;

        /* Write the frame in up to two runs, wrapping at loop_end. */
        while (done < FRAME_SAMPLES) {
            int run = FRAME_SAMPLES - done;

            if ((uint32_t) run > (end - pos))
                run = end - pos;

            for (int i = 0; i < run; i++) {
                double v = bus[done + i];

                if (v > 32767.0)
                    v = 32767.0;
                else if (v < -32768.0)
                    v = -32768.0;
                const int16_t sample = (int16_t) v;
                buf[i * 2]           = sample & 0xff;
                buf[i * 2 + 1]       = (sample >> 8) & 0xff;
            }
            dma_bm_write(base + (pos * 2), buf, run * 2, 2);

            done += run;
            pos += run;
            if (pos >= end)
                pos = 0;
        }

        for (int b = 0; b < 2; b++)
            mem_wr32(ctrl_base + (((s * 2) + b) * bank_size) + (CB_START * 4), pos);
    }
}

/* ------------------------------------------------------------------ */
/* Frame timer and output                                             */
/* ------------------------------------------------------------------ */

static void
ymf_frame(void *priv)
{
    ymf7xx_t *dev = (ymf7xx_t *) priv;
    double    mix[FRAME_SAMPLES * 2];
    double    eff_bus[3 * FRAME_SAMPLES];
    double    adc[FRAME_SAMPLES * 2];
    double    spdif_in[FRAME_SAMPLES * 2];
    int       ml = 32768, mr = 32768, pl = 32768, pr = 32768, sl = 32768, sr = 32768;
    int       rear = 0;

    timer_advance_u64(&dev->frame_timer, dev->frame_latch);

    memset(mix, 0, sizeof(mix));
    memset(eff_bus, 0, sizeof(eff_bus));
    memset(adc, 0, sizeof(adc));
    memset(spdif_in, 0, sizeof(spdif_in));

    if (ymf_dsp_running(dev)) {
        ymf_process_playback(dev, mix, eff_bus);
        ymf_process_effects(dev, eff_bus);
        /* The host's input feeds either the codec's ADC or, if wired so,
           the S/PDIF receiver; the latter only passes audio while it is
           enabled. */
        if (!dev->spdif_in_host)
            ymf_fill_host_input(dev, adc);
        else if (ymf_reg16(dev, YDSXGR_SPDIFINCTRL) & SPDIFIN_ENABLE)
            ymf_fill_host_input(dev, spdif_in);
        ymf_process_capture(dev, mix, adc, spdif_in);

        /* 4-channel mode: eff2/eff3 are the rear pair going to the codec's
           surround DAC. There are no rear speakers, so fold them into the
           front at the codec's surround volume. */
        rear = !!(ymf_reg16(dev, YDSXGR_SECCONFIG) & SECCONFIG_4CHEN);

        /* End of frame: switch banks, latch the control table for the next
           frame, interrupt. */
        dev->active_bank ^= 1;
        dev->sample_count += FRAME_SAMPLES;
        dev->play_ctrl = ymf_reg32(dev, YDSXGR_PLAYCTRLBASE);

        /* Mode bit 1 requests the frame interrupt: the controller clears it
           when it raises the interrupt and the driver sets it again from its
           handler (Linux: ack Status, then Mode |= 2). The Yamaha WDM driver
           polls Mode for bit 1 to drop after starting the DSP. */
        const uint32_t mode = ymf_reg32(dev, YDSXGR_MODE);
        if (mode & MODE_IRQREQ) {
            const uint32_t nm = mode & ~MODE_IRQREQ;

            for (int i = 0; i < 4; i++)
                dev->regs[YDSXGR_MODE + i] = (nm >> (i * 8)) & 0xff;
            dev->status |= STATUS_IRQ;
            ymf_update_irq(dev);
#ifdef ENABLE_YMF7XX_LOG
            dev->dbg_irqs++;
#endif
        }
    }

    /* Native DAC output volume (14-bit, 0x3fff = unity), then the codec's
       master and PCM out attenuation. */
    const uint32_t vol = ymf_reg32(dev, YDSXGR_NATIVEDACOUTVOL);
    if (dev->codec) {
        ac97_codec_getattn(dev->codec, 0x02, &ml, &mr);
        ac97_codec_getattn(dev->codec, 0x18, &pl, &pr);
        if (rear)
            ac97_codec_getattn(dev->codec, 0x38, &sl, &sr);
    }
    const double cl = (double) ml * pl / (32768.0 * 32768.0);
    const double cr = (double) mr * pr / (32768.0 * 32768.0);
    const double vl = ((double) (vol & 0x3fff) / 16383.0) * cl;
    const double vr = ((double) ((vol >> 16) & 0x3fff) / 16383.0) * cr;
    const double rl = rear ? ((double) (vol & 0x3fff) / 16383.0) * ((double) ml * sl / (32768.0 * 32768.0)) : 0.0;
    const double rr = rear ? ((double) ((vol >> 16) & 0x3fff) / 16383.0) * ((double) mr * sr / (32768.0 * 32768.0)) : 0.0;
    /* Average front and rear so a full-scale signal on both does not clip. */
    const double nl = rear ? (1.0 / (1.0 + (rl > 0.0))) : 1.0;
    const double nr = rear ? (1.0 / (1.0 + (rr > 0.0))) : 1.0;

    /* S/PDIF output. It is taken digitally, so the codec's analog volumes
       and mutes do not apply. Bit 0 carries the native DAC output mix (front
       pair only); bit 1 carries the effect-2/3 buses unscaled, with left on
       eff3 and right on eff2 (Linux swaps them for that reason). A receiver
       without a decoder plays nothing for non-audio (AC-3) streams. */
    const uint16_t spdif_ctrl = ymf_reg16(dev, YDSXGR_SPDIFOUTCTRL);
    const int      spdif_on   = dev->spdif_listen && ymf_dsp_running(dev) && (spdif_ctrl & (SPDIFOUT_ENABLE | SPDIFOUT_PCM)) &&
                                !(ymf_reg16(dev, YDSXGR_SPDIFOUTSTATUS) & SPDIF_STATUS_NONAUDIO);
    const int      spdif_pcm  = !!(spdif_ctrl & SPDIFOUT_PCM);
    const int      spdif_loop = dev->board->spdif_in && (ymf_reg16(dev, YDSXGR_SPDIFINCTRL) & SPDIFIN_LOOP);
    const double   dl         = (double) (vol & 0x3fff) / 16383.0;
    const double   dr         = (double) ((vol >> 16) & 0x3fff) / 16383.0;
    /* The S/PDIF input enters the digital mix through SPDIFOutVol. */
    const double   il         = ymf_mixvol(dev, YDSXGR_SPDIFOUTVOL, 0);
    const double   ir         = ymf_mixvol(dev, YDSXGR_SPDIFOUTVOL, 1);

    for (int i = 0; i < FRAME_SAMPLES; i++) {
        double l;
        double r;

        if (dev->spdif_listen) {
            if (spdif_loop) {
                /* Loop: the received stream goes out unchanged. */
                l = spdif_in[i * 2];
                r = spdif_in[i * 2 + 1];
            } else if (!spdif_on)
                l = r = 0.0;
            else if (spdif_pcm) {
                l = eff_bus[(2 * FRAME_SAMPLES) + i];
                r = eff_bus[FRAME_SAMPLES + i];
            } else {
                l = (mix[i * 2] * dl) + (spdif_in[i * 2] * il);
                r = (mix[i * 2 + 1] * dr) + (spdif_in[i * 2 + 1] * ir);
            }
        } else {
            l = ((mix[i * 2] * vl) + (spdif_in[i * 2] * il * cl) + (eff_bus[FRAME_SAMPLES + i] * rl)) * nl;
            r = ((mix[i * 2 + 1] * vr) + (spdif_in[i * 2 + 1] * ir * cr) + (eff_bus[(2 * FRAME_SAMPLES) + i] * rr)) * nr;
        }

        if (l > 32767.0)
            l = 32767.0;
        else if (l < -32768.0)
            l = -32768.0;
        if (r > 32767.0)
            r = 32767.0;
        else if (r < -32768.0)
            r = -32768.0;

        const uint32_t w            = dev->out_wr % OUT_RING;
        dev->out_ring[w * 2]     = (int32_t) l;
        dev->out_ring[w * 2 + 1] = (int32_t) r;
        dev->out_wr++;
    }

#ifdef ENABLE_YMF7XX_LOG
    /* Once a second: engine state, to tell "no voices" from "voices but silent". */
    for (int i = 0; i < FRAME_SAMPLES * 2; i++) {
        const double a = (mix[i] < 0.0) ? -mix[i] : mix[i];
        if (a > dev->dbg_peak)
            dev->dbg_peak = a;
    }
    if (++dev->dbg_frames >= (DSXG_RATE / FRAME_SAMPLES)) {
        int active = 0;
        for (int n = 0; n < PLAY_VOICES; n++)
            active += dev->voice[n].active;
        ymf7xx_log("YMF7xx: engine config=%08X mode=%08X play=%08X voices=%d irqs=%u peak=%.0f dacvol=%08X codec_m=%d/%d codec_pcm=%d/%d starts=%u stops=%u rd=%u/%u/%u/%u/%u\n",
                   ymf_reg32(dev, YDSXGR_CONFIG), ymf_reg32(dev, YDSXGR_MODE), ymf_reg32(dev, YDSXGR_PLAYCTRLBASE),
                   active, dev->dbg_irqs, dev->dbg_peak, vol, ml, mr, pl, pr,
                   dev->dbg_starts, dev->dbg_stops,
                   dev->dbg_rd[0], dev->dbg_rd[1], dev->dbg_rd[2], dev->dbg_rd[3], dev->dbg_rd[4]);
        dev->dbg_frames = 0;
        dev->dbg_irqs   = 0;
        dev->dbg_peak   = 0.0;
        dev->dbg_starts = 0;
        dev->dbg_stops  = 0;
        memset(dev->dbg_rd, 0, sizeof(dev->dbg_rd));
    }
#endif

    /* Drop the oldest audio if the host falls far behind. */
    if ((dev->out_wr - dev->out_rd) > (OUT_RING - FRAME_SAMPLES))
        dev->out_rd = dev->out_wr - (OUT_RING / 2);
}

static void
ymf_get_buffer(int32_t *buffer, uint16_t len, void *priv)
{
    ymf7xx_t    *dev  = (ymf7xx_t *) priv;
    /* The output source is opened at the controller's 48 kHz, so this
       normally steps one sample at a time; it still resamples if the
       source ends up at another rate. */
    const int    rate = sound_source_get_rate(dev->src_out);
    const double step = (double) DSXG_RATE / (double) ((rate > 0) ? rate : DSXG_RATE);

    for (uint16_t c = 0; c < len; c++) {
        if ((dev->out_wr - dev->out_rd) < 2)
            break;

        const uint32_t r0 = dev->out_rd % OUT_RING;
        const uint32_t r1 = (dev->out_rd + 1) % OUT_RING;
        const double   f  = dev->out_frac;

        buffer[c * 2] += (int32_t) (dev->out_ring[r0 * 2] + (dev->out_ring[r1 * 2] - dev->out_ring[r0 * 2]) * f);
        buffer[c * 2 + 1] += (int32_t) (dev->out_ring[r0 * 2 + 1] + (dev->out_ring[r1 * 2 + 1] - dev->out_ring[r0 * 2 + 1]) * f);

        dev->out_frac += step;
        while (dev->out_frac >= 1.0) {
            dev->out_frac -= 1.0;
            dev->out_rd++;
        }
    }
}

/* ------------------------------------------------------------------ */
/* 96 kHz timer                                                       */
/* ------------------------------------------------------------------ */

static void
ymf_ds_timer_set(ymf7xx_t *dev)
{
    const uint16_t count = ymf_reg16(dev, YDSXGR_TIMERCOUNT);

    if (dev->regs[YDSXGR_TIMERCTRL] & 0x01)
        timer_set_delay_u64(&dev->ds_timer, (uint64_t) ((double) TIMER_USEC * (1000000.0 * (count + 1) / TIMER_RATE)));
    else
        timer_disable(&dev->ds_timer);
}

static void
ymf_ds_timer(void *priv)
{
    ymf7xx_t *dev = (ymf7xx_t *) priv;

    dev->intflag |= INTFLAG_TIMER;
    ymf_update_irq(dev);
    ymf_ds_timer_set(dev);
}

/* ------------------------------------------------------------------ */
/* Native register window (BAR0)                                      */
/* ------------------------------------------------------------------ */

static void
ymf_engine_reset(ymf7xx_t *dev)
{
    dev->active_bank = 0;
    dev->play_ctrl   = 0;
    for (int n = 0; n < PLAY_VOICES; n++)
        dev->voice[n].active = 0;
    memset(dev->capture, 0, sizeof(dev->capture));
}

static void
ymf_ac97_command(ymf7xx_t *dev)
{
    const uint16_t adr = ymf_reg16(dev, YDSXGR_AC97CMDADR);
    const uint8_t  reg = adr & 0x7f;

    /* Address bits 9:8 select the codec. Only a primary codec is fitted; the
       Windows 2000 drivers for the YMF744 still program a secondary one for
       the rear channels (e.g. muting its PCM out), which must not reach the
       primary. Reads from it see a floating bus (SECSTATUSDATA). */
    if (adr & 0x0300) {
        ymf7xx_log("YMF7xx: AC97 %s %02X on codec %d ignored (not fitted)\n",
                   (adr & AC97_CMD_READ) ? "read" : "write", reg, (adr >> 8) & 3);
        return;
    }

    if (!dev->codec) {
        ymf_set_reg16(dev, YDSXGR_PRISTATUSDATA, 0xffff);
        ymf_set_reg16(dev, YDSXGR_PRISTATUSADR, reg);
        return;
    }

    if (adr & AC97_CMD_READ) {
        ymf_set_reg16(dev, YDSXGR_PRISTATUSDATA, ac97_codec_readw(dev->codec, reg));
        ymf7xx_log("YMF7xx: AC97 read %02X = %04X\n", reg, ymf_reg16(dev, YDSXGR_PRISTATUSDATA));
    } else {
        ac97_codec_writew(dev->codec, reg, ymf_reg16(dev, YDSXGR_AC97CMDDATA));
        ymf7xx_log("YMF7xx: AC97 write %02X = %04X\n", reg, ymf_reg16(dev, YDSXGR_AC97CMDDATA));
    }

    /* Commands complete instantly; the busy bit (15) stays clear. */
    ymf_set_reg16(dev, YDSXGR_PRISTATUSADR, reg);
}

/* Registers the drivers touch on every frame interrupt; once the DSP runs
   they would drown out everything else in the log. */
static int
ymf_log_hot(const ymf7xx_t *dev, uint32_t off)
{
    if (!ymf_dsp_running(dev))
        return 0;

    switch (off & ~3) {
        case 0x0004: /* INTFLAG / ACTIVITY */
        case 0x000c:
        case YDSXGR_STATUS:
        case YDSXGR_CTRLSELECT:
        case YDSXGR_MODE:
        case YDSXGR_SAMPLECOUNT:
        case YDSXGR_PLAYCTRLBASE:
            return 1;
        default:
            return 0;
    }
}

#ifdef ENABLE_YMF7XX_LOG
/* The playback engine is emulated directly, so the microcode the driver
   uploads is never run. For diagnostics, identify it against the Yamaha
   images shipped in alsa-firmware (ymfpci/hwmcode.c) by FNV-1a hash of the
   instruction RAM contents. Linux loads DS-1E for the 724F, 740C, 744 and 754
   and DS-1 for the rest. The Yamaha Windows 9x WDM driver uploads its own DS-1
   build (1846 words): the alsa DS-1 with a few small insertions (25 words at
   0x32C) and its tail moved to 0x400 with bit 23 set on every word. */
#define MC_CTRL_DS1     0xd8fb1361
#define MC_CTRL_DS1E    0xd45d7e9d
#define MC_CTRL_DS1_WDM 0xc5bc9cf4
static uint32_t
ymf_fnv1a(const uint8_t *p, int len)
{
    uint32_t h = 0x811c9dc5;

    for (int i = 0; i < len; i++)
        h = (h ^ p[i]) * 0x01000193;

    return h;
}

static void
ymf_log_microcode(const ymf7xx_t *dev)
{
    const uint32_t dsp  = ymf_fnv1a(&dev->regs[YDSXGR_DSPINSTRAM], 0x80);
    const uint32_t ctrl = ymf_fnv1a(&dev->regs[YDSXGR_CTRLINSTRAM], 0x3000);
    const int      e    = (dev->type == YMF724F) || (dev->type == YMF740C) || (dev->type == YMF744) || (dev->type == YMF754);
    const char    *name;

    if (ctrl == MC_CTRL_DS1)
        name = "DS-1";
    else if (ctrl == MC_CTRL_DS1E)
        name = "DS-1E";
    else if (ctrl == MC_CTRL_DS1_WDM)
        name = "DS-1, Yamaha WDM build";
    else
        name = "unknown";

    ymf7xx_log("YMF7xx: DSP enabled: dsp microcode %08X (%s), ctrl microcode %08X (%s, expected %s)\n",
               dsp, (dsp == 0x19391ba8) ? "Yamaha" : "unknown", ctrl, name, e ? "DS-1E" : "DS-1");

    /* Dump an unrecognised controller image so it can be diffed offline. */
    if ((ctrl != MC_CTRL_DS1) && (ctrl != MC_CTRL_DS1E) && (ctrl != MC_CTRL_DS1_WDM)) {
        int used = 0x3000 / 4;

        while ((used > 0) && !ymf_reg32(dev, YDSXGR_CTRLINSTRAM + ((used - 1) * 4)))
            used--;
        ymf7xx_log("YMF7xx: ctrl microcode: %d words\n", used);
        for (int w = 0; w < used; w += 8) {
            char line[128];
            int  n = 0;

            for (int i = w; (i < (w + 8)) && (i < used); i++)
                n += snprintf(line + n, sizeof(line) - n, " %06X", ymf_reg32(dev, YDSXGR_CTRLINSTRAM + (i * 4)));
            ymf7xx_log("YMF7xx: mc %03X:%s\n", w, line);
        }
    }
}
#endif

static uint32_t
ymf_read32(ymf7xx_t *dev, uint32_t off)
{
#ifdef ENABLE_YMF7XX_LOG
    switch (off) {
        case 0x0004:
            dev->dbg_rd[0]++;
            break;
        case YDSXGR_STATUS:
            dev->dbg_rd[1]++;
            break;
        case YDSXGR_CTRLSELECT:
            dev->dbg_rd[2]++;
            break;
        case YDSXGR_MODE:
            dev->dbg_rd[3]++;
            break;
        case YDSXGR_SAMPLECOUNT:
            dev->dbg_rd[4]++;
            break;
        default:
            break;
    }
#endif
    switch (off) {
        case 0x0004: /* IntFlag + Activity (Activity not emulated) */
            return dev->intflag | (ymf_reg32(dev, 0x0004) & 0xffff0000);
        case 0x0068: /* no secondary codec */
            return 0x0000ffff;
        case YDSXGR_SPDIFINCTRL:
            return (ymf_reg32(dev, off) & ~SPDIFIN_RATE_MASK) | ymf_spdifin_rate(dev);
        case YDSXGR_SPDIFINSTATUS:
            /* Channel status bits 0-15 of the received stream. */
            return (ymf_spdifin_rate(dev) == SPDIFIN_NO_LOCK) ? 0x00000000 : SPDIFIN_SOURCE_STATUS;
        case YDSXGR_STATUS:
            return dev->status | (ymf_dsp_running(dev) ? STATUS_ACTIVE : 0);
        case YDSXGR_CTRLSELECT:
            return dev->active_bank;
        case YDSXGR_SAMPLECOUNT:
            /* Free-running count of samples processed by the controller (assumed). */
            return dev->sample_count;
        case YDSXGR_PLAYCTRLSIZE:
            return PLAY_BANK_DWORDS;
        case YDSXGR_RECCTRLSIZE:
            return REC_BANK_DWORDS;
        case YDSXGR_EFFCTRLSIZE:
            return EFF_BANK_DWORDS;
        default:
            return ymf_reg32(dev, off);
    }
}

static void
ymf_write32(ymf7xx_t *dev, uint32_t off, uint32_t val, uint32_t mask)
{
    const uint32_t old = ymf_reg32(dev, off);
    const uint32_t nv  = (old & ~mask) | (val & mask);

    switch (off) {
        case 0x0004: /* IntFlag, write 1 to clear */
            dev->intflag &= ~(val & mask & 0xffff);
            ymf_update_irq(dev);
            return;

        case YDSXGR_STATUS: /* write 1 to clear */
            dev->status &= ~(val & mask & STATUS_IRQ);
            ymf_update_irq(dev);
            return;

        case YDSXGR_CTRLSELECT:
        case YDSXGR_SAMPLECOUNT:
        case YDSXGR_PLAYCTRLSIZE:
        case YDSXGR_RECCTRLSIZE:
        case YDSXGR_EFFCTRLSIZE:
            return; /* read-only */

        case 0x0064: /* primary codec status, read-only */
        case 0x0068: /* secondary codec status, read-only */
        case YDSXGR_SPDIFINSTATUS:
            return;

        default:
            break;
    }

    for (int i = 0; i < 4; i++)
        dev->regs[off + i] = (nv >> (i * 8)) & 0xff;

    switch (off) {
        case 0x0010: /* TimerCtrl + TimerCount */
            ymf_ds_timer_set(dev);
            break;

        case YDSXGR_AC97CMDDATA:
            /* Commands are 32-bit (data in 60h, address/read bit in 62h). Linux
               writes both at once; the Yamaha WDM driver writes the address
               word first and the data word second. Reads go out as soon as the
               address is written; a write waits until its data has arrived. */
            if (mask & 0xff000000) {
                if ((nv >> 16) & AC97_CMD_READ) {
                    dev->ac97_pending = 0;
                    ymf_ac97_command(dev);
                } else if ((mask & 0x0000ffff) == 0x0000ffff) {
                    dev->ac97_pending = 0;
                    ymf_ac97_command(dev);
                } else
                    dev->ac97_pending = 1;
            } else if ((mask & 0x0000ffff) && dev->ac97_pending) {
                dev->ac97_pending = 0;
                ymf_ac97_command(dev);
            }
            break;

        case YDSXGR_MODE:
            if ((nv & MODE_RESET) && !(old & MODE_RESET))
                ymf_engine_reset(dev);
            if (!(nv & MODE_RUN))
                ymf_engine_reset(dev);
            ymf_update_input(dev);
            break;

        case YDSXGR_CONFIG:
            if (!(nv & CONFIG_DSPEN))
                ymf_engine_reset(dev);
#ifdef ENABLE_YMF7XX_LOG
            else if (!(old & CONFIG_DSPEN))
                ymf_log_microcode(dev);
#endif
            ymf_update_input(dev);
            break;

        case YDSXGR_MAPOFREC:
        case YDSXGR_SPDIFINCTRL:
            ymf_update_input(dev);
            break;

        default:
            break;
    }

    if ((off < 0x1000) && !ymf_log_hot(dev, off))
        ymf7xx_log("YMF7xx: write %04X = %08X (mask %08X)\n", off, nv, mask);
}

static uint8_t
ymf_mmio_readb(uint32_t addr, void *priv)
{
    ymf7xx_t      *dev = (ymf7xx_t *) priv;
    const uint32_t off = addr & (DSXG_MMIO_SIZE - 1);
    const uint8_t  ret = ymf_read32(dev, off & ~3) >> ((off & 3) * 8);

    /* Polling loops collapse into "*** N repeats ***" in the log. */
    if ((off < 0x1000) && !ymf_log_hot(dev, off))
        ymf7xx_log("YMF7xx: readb %04X = %02X\n", off, ret);
    return ret;
}

static uint16_t
ymf_mmio_readw(uint32_t addr, void *priv)
{
    ymf7xx_t      *dev = (ymf7xx_t *) priv;
    const uint32_t off = addr & (DSXG_MMIO_SIZE - 1);

    uint16_t       ret;

    if ((off & 3) == 3)
        return ymf_mmio_readb(addr, priv) | (ymf_mmio_readb(addr + 1, priv) << 8);

    ret = ymf_read32(dev, off & ~3) >> ((off & 3) * 8);
    if ((off < 0x1000) && !ymf_log_hot(dev, off))
        ymf7xx_log("YMF7xx: readw %04X = %04X\n", off, ret);
    return ret;
}

static uint32_t
ymf_mmio_readl(uint32_t addr, void *priv)
{
    ymf7xx_t      *dev = (ymf7xx_t *) priv;
    const uint32_t off = addr & (DSXG_MMIO_SIZE - 1);

    uint32_t       ret;

    if (off & 3)
        return ymf_mmio_readw(addr, priv) | (ymf_mmio_readw(addr + 2, priv) << 16);

    ret = ymf_read32(dev, off);
    if ((off < 0x1000) && !ymf_log_hot(dev, off))
        ymf7xx_log("YMF7xx: readl %04X = %08X\n", off, ret);
    return ret;
}

static void
ymf_mmio_writeb(uint32_t addr, uint8_t val, void *priv)
{
    ymf7xx_t      *dev   = (ymf7xx_t *) priv;
    const uint32_t off   = addr & (DSXG_MMIO_SIZE - 1);
    const int      shift = (off & 3) * 8;

    ymf_write32(dev, off & ~3, (uint32_t) val << shift, 0xffu << shift);
}

static void
ymf_mmio_writew(uint32_t addr, uint16_t val, void *priv)
{
    ymf7xx_t      *dev   = (ymf7xx_t *) priv;
    const uint32_t off   = addr & (DSXG_MMIO_SIZE - 1);
    const int      shift = (off & 3) * 8;

    if ((off & 3) == 3) {
        ymf_mmio_writeb(addr, val & 0xff, priv);
        ymf_mmio_writeb(addr + 1, val >> 8, priv);
        return;
    }

    ymf_write32(dev, off & ~3, (uint32_t) val << shift, 0xffffu << shift);
}

static void
ymf_mmio_writel(uint32_t addr, uint32_t val, void *priv)
{
    ymf7xx_t      *dev = (ymf7xx_t *) priv;
    const uint32_t off = addr & (DSXG_MMIO_SIZE - 1);

    if (off & 3) {
        ymf_mmio_writew(addr, val & 0xffff, priv);
        ymf_mmio_writew(addr + 2, val >> 16, priv);
        return;
    }

    ymf_write32(dev, off, val, 0xffffffff);
}

static void
ymf_remap_mmio(ymf7xx_t *dev)
{
    mem_mapping_disable(&dev->mmio);
    if ((dev->pci_regs[0x04] & PCI_COMMAND_MEM) && dev->bar0)
        mem_mapping_set_addr(&dev->mmio, dev->bar0, DSXG_MMIO_SIZE);
}

/* ------------------------------------------------------------------ */
/* PCI configuration space                                            */
/* ------------------------------------------------------------------ */

static uint8_t
ymf_pci_read(int func, int addr, UNUSED(int len), void *priv)
{
    const ymf7xx_t *dev = (ymf7xx_t *) priv;
    uint8_t         ret = 0xff;

    if (!func)
        ret = dev->pci_regs[addr & 0xff];

    ymf7xx_log("YMF7xx: pci_read(%d, %02X) = %02X\n", func, addr, ret);
    return ret;
}

static void
ymf_pci_write(int func, int addr, UNUSED(int len), uint8_t val, void *priv)
{
    ymf7xx_t *dev = (ymf7xx_t *) priv;

    if (func)
        return;

    ymf7xx_log("YMF7xx: pci_write(%02X, %02X)\n", addr, val);

    switch (addr) {
        case 0x04:
            dev->pci_regs[addr] = val & 0x07;
            ymf_remap_mmio(dev);
            break;

        case 0x05:
            dev->pci_regs[addr] = val & 0x01;
            break;

        case 0x07:
            dev->pci_regs[addr] &= ~(val & 0xf9);
            break;

        case 0x0d:
        case 0x3c:
            dev->pci_regs[addr] = val;
            break;

        case 0x11:
            /* BAR0: 32 KB memory. */
            dev->pci_regs[addr] = val & 0x80;
            goto bar0;
        case 0x12:
        case 0x13:
            dev->pci_regs[addr] = val;
bar0:
            dev->bar0 = (dev->pci_regs[0x13] << 24) | (dev->pci_regs[0x12] << 16) | (dev->pci_regs[0x11] << 8);
            ymf_remap_mmio(dev);
            break;

        case 0x14:
        case 0x15:
            /* BAR1 (744/754): 64 bytes of I/O for the relocatable legacy block. */
            if (!YMF_HAS_LEGACY_BASES(dev))
                break;
            dev->pci_regs[addr] = (addr == 0x14) ? ((val & 0xc0) | 0x01) : val;
            dev->bar1           = (dev->pci_regs[0x15] << 8) | (dev->pci_regs[0x14] & 0xc0);
            break;

        case 0x18:
        case 0x19:
            /* BAR2 (744/754): 4 bytes of I/O for the joystick. */
            if (!YMF_HAS_LEGACY_BASES(dev))
                break;
            dev->pci_regs[addr] = (addr == 0x18) ? ((val & 0xfc) | 0x01) : val;
            dev->bar2           = (dev->pci_regs[0x19] << 8) | (dev->pci_regs[0x18] & 0xfc);
            break;

        case 0x40 ... 0x43:
            dev->pci_regs[addr] = val;
            ymf_remap_legacy(dev);
            break;

        case PCIR_DSXG_CTRL:
            /* Bits 1:0 pulse the AC-link reset. */
            if ((val & 0x03) && !(dev->pci_regs[addr] & 0x03) && dev->codec)
                ac97_codec_reset(dev->codec);
            dev->pci_regs[addr] = val;
            break;

        case PCIR_DSXG_PWRCTRL1:
        case PCIR_DSXG_PWRCTRL1 + 1:
        case PCIR_DSXG_PWRCTRL2:
        case PCIR_DSXG_PWRCTRL2 + 1:
            dev->pci_regs[addr] = val;
            break;

        case PCIR_DSXG_DDMA:
        case PCIR_DSXG_DDMA + 1:
            /* Transfer size and extended address are hardwired to 0. */
            dev->pci_regs[addr] = (addr == PCIR_DSXG_DDMA) ? (val & 0xf1) : val;
            ymf7xx_log("YMF7xx: D-DMA slave config 4Ch = %04X (base %04X, %sabled)\n",
                       ymf_pci_readw(dev, PCIR_DSXG_DDMA), ymf_pci_readw(dev, PCIR_DSXG_DDMA) & DDMA_BASE,
                       (dev->pci_regs[PCIR_DSXG_DDMA] & DDMA_CE) ? "en" : "dis");
            break;

        case 0x60 ... 0x67:
            dev->pci_regs[addr] = val;
            if (YMF_HAS_LEGACY_BASES(dev))
                ymf_remap_legacy(dev);
            break;

        default:
            /* Keep other vendor-specific registers readable, in case a driver
               writes something it later reads back. */
            if (addr >= 0x40)
                dev->pci_regs[addr] = val;
            break;
    }
}

/* ------------------------------------------------------------------ */
/* Device                                                             */
/* ------------------------------------------------------------------ */

static void
ymf7xx_reset(void *priv)
{
    ymf7xx_t *dev = (ymf7xx_t *) priv;

    memset(dev->pci_regs, 0, sizeof(dev->pci_regs));
    dev->pci_regs[0x00] = 0x73; /* Yamaha */
    dev->pci_regs[0x01] = 0x10;
    dev->pci_regs[0x02] = dev->type & 0xff;
    dev->pci_regs[0x03] = dev->type >> 8;
    dev->pci_regs[0x07] = 0x02; /* DEVSEL medium */
    dev->pci_regs[0x08] = dev->board->revision;
    dev->pci_regs[0x0a] = 0x01; /* audio */
    dev->pci_regs[0x0b] = 0x04; /* multimedia */
    dev->pci_regs[0x10] = 0x00; /* BAR0: 32-bit memory, non-prefetchable */
    if (YMF_HAS_LEGACY_BASES(dev)) {
        dev->pci_regs[0x14] = 0x01; /* BAR1: I/O */
        dev->pci_regs[0x18] = 0x01; /* BAR2: I/O */
    }
    dev->pci_regs[0x2c] = dev->board->subsys_vendor & 0xff;
    dev->pci_regs[0x2d] = dev->board->subsys_vendor >> 8;
    dev->pci_regs[0x2e] = dev->board->subsys_id & 0xff;
    dev->pci_regs[0x2f] = dev->board->subsys_id >> 8;
    dev->pci_regs[0x3d] = 0x01; /* INTA# */
    dev->pci_regs[0x3e] = 0x05;
    dev->pci_regs[0x3f] = 0x19;

    if (dev->legacy_preset) {
        /* SB 220h/IRQ 5/DMA 1, FM 388h, MPU-401 330h, joystick 201h. */
        dev->pci_regs[0x40] = LEGACY_SBEN | LEGACY_FMEN | LEGACY_JPEN | LEGACY_MEN | (1 << 6);
        if (YMF_HAS_LEGACY_BASES(dev)) {
            dev->pci_regs[0x60] = 0x88; /* FM 388h */
            dev->pci_regs[0x61] = 0x03;
            dev->pci_regs[0x62] = 0x20; /* SB 220h */
            dev->pci_regs[0x63] = 0x02;
            dev->pci_regs[0x64] = 0x30; /* MPU 330h */
            dev->pci_regs[0x65] = 0x03;
            dev->pci_regs[0x66] = 0x01; /* joystick 201h */
            dev->pci_regs[0x67] = 0x02;
        }
    }

    dev->bar0 = 0;
    dev->bar1 = 0;
    dev->bar2 = 0;
    memset(dev->regs, 0, sizeof(dev->regs));
    dev->status       = 0;
    dev->intflag      = 0;
    dev->sample_count = 0;
    ymf_engine_reset(dev);
    timer_disable(&dev->ds_timer);
    ymf_update_input(dev);

    dev->legacy_sb_irq  = 0;
    dev->legacy_mpu_irq = 0;
    ymf_update_irq(dev);

    ymf_remap_mmio(dev);
    sb_ct1345_mixer_reset(dev->sb);
    ymf_remap_legacy(dev);
}

static void
ymf7xx_speed_changed(void *priv)
{
    ymf7xx_t *dev = (ymf7xx_t *) priv;

    dev->frame_latch = (uint64_t) ((double) TIMER_USEC * (1000000.0 * FRAME_SAMPLES / DSXG_RATE));
}

static void *
ymf7xx_init(const device_t *info)
{
    ymf7xx_t *dev = calloc(1, sizeof(ymf7xx_t));

    dev->board         = &ymf_boards[info->local];
    dev->type          = dev->board->device_id;
    dev->legacy_preset = device_get_config_int("legacy_preset");
    dev->spdif_listen  = dev->board->spdif && device_get_config_int("spdif_listen");
    dev->spdif_in_host = dev->board->spdif_in && device_get_config_int("spdif_in_host");
    /* Read before adding any sub-device: device_add() keeps only one saved
       context, so after nested adds the options would be read from the
       Sound Blaster device instead. */
    dev->sblink        = device_get_config_int("sblink");
    const uint32_t codec = dev->board->codec ? dev->board->codec : (uint32_t) device_get_config_int("codec");

    /* Legacy SB Pro + OPL3 + MPU-401 core. The compat device registers the
       wave output handler but not the FM one, so add that here. */
    dev->sb = device_add_inst(&sb_pro_compat_device, 1);
    /* sb_pro_compat_init only adds the FM source when OPL is enabled at
       init, which it never is here, so add it as the CS423x does. */
    dev->sb->src_music = sound_source_add_stream(I_MUSIC, sb_get_music_buffer_sbpro, dev->sb);
    if (dev->sb->opl.set_clock != NULL)
        dev->sb->opl.set_clock(dev->sb->opl.priv, sound_source_get_pos_ptr(dev->sb->src_music));
    sound_set_cd_audio_filter(sbpro_filter_cd_audio, dev->sb);
    sb_dsp_irq_attach(&dev->sb->dsp, ymf_sb_irq, dev);
    /* The DSP's 8-bit DMA only gets through on the path SMOD selects. */
    dev->sb_dma_state  = -1;
    dev->sb_dma_readb  = dev->sb->dsp.dma_readb;
    dev->sb_dma_writeb = dev->sb->dsp.dma_writeb;
    dev->sb_dma_readw  = dev->sb->dsp.dma_readw;
    dev->sb_dma_writew = dev->sb->dsp.dma_writew;
    dev->sb_dma_priv   = dev->sb->dsp.dma_priv;
    sb_dsp_dma_attach(&dev->sb->dsp, ymf_sb_dma_readb, ymf_sb_dma_readw,
                      ymf_sb_dma_writeb, ymf_sb_dma_writew, dev);
    mpu401_irq_attach(dev->sb->mpu, ymf_mpu_irq, ymf_mpu_irq_pending, dev);

    dev->gameport = gameport_add(&gameport_pnp_1io_device);

    /* AC'97 codec. */
    ac97_codec       = &dev->codec;
    ac97_codec_count = 1;
    ac97_codec_id    = 0;
    device_add(ac97_codec_get(codec));

    mem_mapping_add(&dev->mmio, 0, 0,
                    ymf_mmio_readb, ymf_mmio_readw, ymf_mmio_readl,
                    ymf_mmio_writeb, ymf_mmio_writew, ymf_mmio_writel,
                    NULL, MEM_MAPPING_EXTERNAL, dev);
    mem_mapping_disable(&dev->mmio);

    timer_add(&dev->ds_timer, ymf_ds_timer, dev, 0);
    timer_add(&dev->frame_timer, ymf_frame, dev, 0);
    ymf7xx_speed_changed(dev);
    timer_set_delay_u64(&dev->frame_timer, dev->frame_latch);

    dev->src_out = sound_source_add(DSXG_RATE, DSXG_RATE / 50, ymf_get_buffer, dev);
    sound_source_set_label(dev->src_out, "DS-XG");
    sound_in_add_handler(ymf_put_buffer, dev);

    pci_add_card(PCI_ADD_NORMAL, ymf_pci_read, ymf_pci_write, dev, &dev->pci_slot);

    ymf7xx_reset(dev);

    return dev;
}

static void
ymf7xx_close(void *priv)
{
    ymf7xx_t *dev = (ymf7xx_t *) priv;

    if (dev->in_started)
        sound_in_stop_input();

    sound_source_remove(dev->src_out);

    free(dev);
}

static const device_config_t ymf7xx_config[] = {
  // clang-format off
    {
        .name           = "codec",
        .description    = "Codec",
        .type           = CONFIG_SELECTION,
        .default_string = NULL,
        .default_int    = AC97_CODEC_AD1881,
        .file_filter    = NULL,
        .spinner        = { 0 },
        .selection      = {
            { .description = "Analog Devices AD1819",             .value = AC97_CODEC_AD1819   },
            { .description = "Analog Devices AD1881",             .value = AC97_CODEC_AD1881   },
            { .description = "Crystal CS4297A",                   .value = AC97_CODEC_CS4297A  },
            { .description = "SigmaTel STAC9708T",                .value = AC97_CODEC_STAC9708 },
            { .description = "SigmaTel STAC9721T",                .value = AC97_CODEC_STAC9721 },
            { .description = "TriTech TR28023 / Creative CT1297", .value = AC97_CODEC_TR28023  },
            { .description = ""                                                                }
        },
        .bios           = { { 0 } }
    },
    {
        .name           = "legacy_preset",
        .description    = "Enable legacy audio at power-on (no DOS driver needed)",
        .type           = CONFIG_BINARY,
        .default_string = NULL,
        .default_int    = 0,
        .file_filter    = NULL,
        .spinner        = { 0 },
        .selection      = { { 0 } },
        .bios           = { { 0 } }
    },
    {
        .name           = "sblink",
        .description    = "SB-Link cable connected (needs a board with an SB-Link header)",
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

/* Chips with an S/PDIF output. */
static const device_config_t ymf7xx_spdif_config[] = {
  // clang-format off
    {
        .name           = "codec",
        .description    = "Codec",
        .type           = CONFIG_SELECTION,
        .default_string = NULL,
        .default_int    = AC97_CODEC_AD1881,
        .file_filter    = NULL,
        .spinner        = { 0 },
        .selection      = {
            { .description = "Analog Devices AD1819",             .value = AC97_CODEC_AD1819   },
            { .description = "Analog Devices AD1881",             .value = AC97_CODEC_AD1881   },
            { .description = "Crystal CS4297A",                   .value = AC97_CODEC_CS4297A  },
            { .description = "SigmaTel STAC9708T",                .value = AC97_CODEC_STAC9708 },
            { .description = "SigmaTel STAC9721T",                .value = AC97_CODEC_STAC9721 },
            { .description = "TriTech TR28023 / Creative CT1297", .value = AC97_CODEC_TR28023  },
            { .description = ""                                                                }
        },
        .bios           = { { 0 } }
    },
    {
        .name           = "legacy_preset",
        .description    = "Enable legacy audio at power-on (no DOS driver needed)",
        .type           = CONFIG_BINARY,
        .default_string = NULL,
        .default_int    = 0,
        .file_filter    = NULL,
        .spinner        = { 0 },
        .selection      = { { 0 } },
        .bios           = { { 0 } }
    },
    {
        .name           = "sblink",
        .description    = "SB-Link cable connected (needs a board with an SB-Link header)",
        .type           = CONFIG_BINARY,
        .default_string = NULL,
        .default_int    = 1,
        .file_filter    = NULL,
        .spinner        = { 0 },
        .selection      = { { 0 } },
        .bios           = { { 0 } }
    },
    {
        .name           = "spdif_listen",
        .description    = "Listen to the S/PDIF output instead of the analog output",
        .type           = CONFIG_BINARY,
        .default_string = NULL,
        .default_int    = 0,
        .file_filter    = NULL,
        .spinner        = { 0 },
        .selection      = { { 0 } },
        .bios           = { { 0 } }
    },
    { .name = "", .description = "", .type = CONFIG_END }
  // clang-format on
};

/* Chips with an S/PDIF output and input. */
static const device_config_t ymf7xx_spdif_in_config[] = {
  // clang-format off
    {
        .name           = "codec",
        .description    = "Codec",
        .type           = CONFIG_SELECTION,
        .default_string = NULL,
        .default_int    = AC97_CODEC_AD1881,
        .file_filter    = NULL,
        .spinner        = { 0 },
        .selection      = {
            { .description = "Analog Devices AD1819",             .value = AC97_CODEC_AD1819   },
            { .description = "Analog Devices AD1881",             .value = AC97_CODEC_AD1881   },
            { .description = "Crystal CS4297A",                   .value = AC97_CODEC_CS4297A  },
            { .description = "SigmaTel STAC9708T",                .value = AC97_CODEC_STAC9708 },
            { .description = "SigmaTel STAC9721T",                .value = AC97_CODEC_STAC9721 },
            { .description = "TriTech TR28023 / Creative CT1297", .value = AC97_CODEC_TR28023  },
            { .description = ""                                                                }
        },
        .bios           = { { 0 } }
    },
    {
        .name           = "legacy_preset",
        .description    = "Enable legacy audio at power-on (no DOS driver needed)",
        .type           = CONFIG_BINARY,
        .default_string = NULL,
        .default_int    = 0,
        .file_filter    = NULL,
        .spinner        = { 0 },
        .selection      = { { 0 } },
        .bios           = { { 0 } }
    },
    {
        .name           = "sblink",
        .description    = "SB-Link cable connected (needs a board with an SB-Link header)",
        .type           = CONFIG_BINARY,
        .default_string = NULL,
        .default_int    = 1,
        .file_filter    = NULL,
        .spinner        = { 0 },
        .selection      = { { 0 } },
        .bios           = { { 0 } }
    },
    {
        .name           = "spdif_listen",
        .description    = "Listen to the S/PDIF output instead of the analog output",
        .type           = CONFIG_BINARY,
        .default_string = NULL,
        .default_int    = 0,
        .file_filter    = NULL,
        .spinner        = { 0 },
        .selection      = { { 0 } },
        .bios           = { { 0 } }
    },
    {
        .name           = "spdif_in_host",
        .description    = "Connect the host's audio input to the S/PDIF input",
        .type           = CONFIG_BINARY,
        .default_string = NULL,
        .default_int    = 0,
        .file_filter    = NULL,
        .spinner        = { 0 },
        .selection      = { { 0 } },
        .bios           = { { 0 } }
    },
    { .name = "", .description = "", .type = CONFIG_END }
  // clang-format on
};

/* Specific boards have a fixed codec. */
static const device_config_t ymf7xx_board_config[] = {
  // clang-format off
    {
        .name           = "legacy_preset",
        .description    = "Enable legacy audio at power-on (no DOS driver needed)",
        .type           = CONFIG_BINARY,
        .default_string = NULL,
        .default_int    = 0,
        .file_filter    = NULL,
        .spinner        = { 0 },
        .selection      = { { 0 } },
        .bios           = { { 0 } }
    },
    {
        .name           = "sblink",
        .description    = "SB-Link cable connected (needs a board with an SB-Link header)",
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

/* Specific boards with an S/PDIF output and input. */
static const device_config_t ymf7xx_board_spdif_in_config[] = {
  // clang-format off
    {
        .name           = "legacy_preset",
        .description    = "Enable legacy audio at power-on (no DOS driver needed)",
        .type           = CONFIG_BINARY,
        .default_string = NULL,
        .default_int    = 0,
        .file_filter    = NULL,
        .spinner        = { 0 },
        .selection      = { { 0 } },
        .bios           = { { 0 } }
    },
    {
        .name           = "sblink",
        .description    = "SB-Link cable connected (needs a board with an SB-Link header)",
        .type           = CONFIG_BINARY,
        .default_string = NULL,
        .default_int    = 1,
        .file_filter    = NULL,
        .spinner        = { 0 },
        .selection      = { { 0 } },
        .bios           = { { 0 } }
    },
    {
        .name           = "spdif_listen",
        .description    = "Listen to the S/PDIF output instead of the analog output",
        .type           = CONFIG_BINARY,
        .default_string = NULL,
        .default_int    = 0,
        .file_filter    = NULL,
        .spinner        = { 0 },
        .selection      = { { 0 } },
        .bios           = { { 0 } }
    },
    {
        .name           = "spdif_in_host",
        .description    = "Connect the host's audio input to the S/PDIF input",
        .type           = CONFIG_BINARY,
        .default_string = NULL,
        .default_int    = 0,
        .file_filter    = NULL,
        .spinner        = { 0 },
        .selection      = { { 0 } },
        .bios           = { { 0 } }
    },
    { .name = "", .description = "", .type = CONFIG_END }
  // clang-format on
};

#define YMF7XX_DEVICE(var, board, dev_name, int_name, cfg) \
    const device_t var = {                                \
        .name          = dev_name,                        \
        .internal_name = int_name,                        \
        .flags         = DEVICE_PCI | DEVICE_AUDIO_IN,    \
        .local         = board,                           \
        .init          = ymf7xx_init,                     \
        .close         = ymf7xx_close,                    \
        .reset         = ymf7xx_reset,                    \
        .available     = NULL,                            \
        .speed_changed = ymf7xx_speed_changed,            \
        .force_redraw  = NULL,                            \
        .config        = cfg                              \
    }

YMF7XX_DEVICE(ymf724_device, BOARD_YMF724, "Yamaha YMF724 (DS-XG)", "ymf724", ymf7xx_spdif_config);
YMF7XX_DEVICE(ymf724f_device, BOARD_YMF724F, "Yamaha YMF724F (DS-XG)", "ymf724f", ymf7xx_spdif_config);
YMF7XX_DEVICE(ymf740_device, BOARD_YMF740, "Yamaha YMF740 (DS-XG)", "ymf740", ymf7xx_config);
YMF7XX_DEVICE(ymf740c_device, BOARD_YMF740C, "Yamaha YMF740C (DS-XG)", "ymf740c", ymf7xx_config);
YMF7XX_DEVICE(ymf744_device, BOARD_YMF744, "Yamaha YMF744 (DS-XG)", "ymf744", ymf7xx_spdif_in_config);
YMF7XX_DEVICE(ymf754_device, BOARD_YMF754, "Yamaha YMF754 (DS-XG)", "ymf754", ymf7xx_spdif_in_config);
YMF7XX_DEVICE(ymf_waveforce192xg_device, BOARD_WAVEFORCE_192XG, "Yamaha WaveForce 192 XG (YMF724)", "waveforce192xg", ymf7xx_board_config);
YMF7XX_DEVICE(ymf_aw744l2_device, BOARD_AOPEN_AW744L_II, "AOpen AW744L II (YMF744)", "aw744l2", ymf7xx_board_config);
YMF7XX_DEVICE(ymf_aw744pro2_device, BOARD_AOPEN_AW744_PRO_II, "AOpen AW744 Pro II (YMF744)", "aw744pro2", ymf7xx_board_spdif_in_config);
