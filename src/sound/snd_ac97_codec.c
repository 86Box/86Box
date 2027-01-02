/*
 * 86Box    A hypervisor and IBM PC system emulator that specializes in
 *          running old operating systems and software designed for IBM
 *          PC systems and compatibles from 1981 through fairly recent
 *          system designs based on the PCI bus.
 *
 *          This file is part of the 86Box distribution.
 *
 *          AC'97 audio codec emulation.
 *
 * Authors: RichardG, <richardg867@gmail.com>
 *
 *          Copyright 2021-2025 RichardG.
 *          Copyright 2026 Xeon3D.
 */
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#define HAVE_STDARG_H

#include <86box/86box.h>
#include <86box/device.h>
#include <86box/io.h>
#include <86box/snd_ac97.h>
#ifdef USE_SOFTMODEM
#    include <86box/modem/modem_softmodem.h>
#endif
#include <86box/plat_fallthrough.h>

static const struct {
    const device_t *device;

    /* Definitions for *_flags and vendor_regs in snd_ac97.h */
    uint32_t min_rate;
    uint32_t max_rate;
    uint32_t misc_flags;
    uint16_t reset_flags;
    uint16_t extid_flags;
    uint8_t  pcsr_mask;  /* register 26 bits [15:8] */
    uint8_t  eascr_mask; /* register 2A bits [14:11] */
    uint8_t  modem_flags;
    uint16_t gpi_mask; /* modem GPIO input-capable bits */
    uint16_t gpo_mask; /* modem GPIO output-capable bits */

    const ac97_vendor_reg_t *vendor_regs;
} ac97_codecs[] = {
  // clang-format off
    {
        /* AC'97 1.03 predecessor of the AD1881: no extended audio ID; the
           sample rates come from the generators at 78h/7Ah, selected by 76h. */
        .device      = &ad1819_device,
        .min_rate    = 7000,
        .max_rate    = 48000,
        .misc_flags  = AC97_AUDIO | AC97_MONOOUT | AC97_PCBEEP | AC97_PHONE | AC97_VIDEO | AC97_AUXIN | AC97_POP | AC97_MS | AC97_LPBK | AC97_AD_SRG,
        .reset_flags = (1 << AC97_3D_SHIFT),
        .pcsr_mask   = 0xbf,
        .vendor_regs = (const ac97_vendor_reg_t[]) {{0, 0x74, 0x0000, 0xff07}, {0, 0x76, 0x0404, 0xdde5}, {0, 0x78, 48000, 0xffff}, {0, 0x7a, 48000, 0xffff}, {0}}
    },
    {
        .device      = &ad1881_device,
        .min_rate    = 7000,
        .max_rate    = 48000,
        .misc_flags  = AC97_AUDIO | AC97_MASTER_6B | AC97_MONOOUT | AC97_PCBEEP | AC97_PHONE | AC97_VIDEO | AC97_AUXIN | AC97_POP | AC97_MS | AC97_LPBK | AC97_AD_SRG,
        .reset_flags = (1 << AC97_3D_SHIFT), /* datasheet contradicts itself on AC97_HPOUT */
        .extid_flags = AC97_VRA,
        .pcsr_mask   = 0xbf,
        .vendor_regs = (const ac97_vendor_reg_t[]) {{0, 0x74, 0x0000, 0xff07}, {0, 0x76, 0x0404, 0xdde5}, {0, 0x78, 48000, 0xffff}, {0, 0x7a, 48000, 0xffff}, {0}}
    },
    {
        .device      = &ak4540_device,
        .misc_flags  = AC97_AUDIO | AC97_MONOOUT | AC97_PCBEEP | AC97_PHONE | AC97_VIDEO | AC97_AUXIN | AC97_MS | AC97_LPBK,
        .pcsr_mask   = 0x1f
    },
    {
        .device      = &alc100_device,
        .misc_flags  = AC97_AUDIO | AC97_AUXOUT | AC97_MONOOUT | AC97_PCBEEP | AC97_PHONE | AC97_VIDEO | AC97_AUXIN | AC97_POP | AC97_MS | AC97_LPBK,
        .reset_flags = (22 << AC97_3D_SHIFT),
        .extid_flags = AC97_AMAP,
        .pcsr_mask   = 0xbf
    },
    {
        .device      = &cs4297_device,
        .misc_flags  = AC97_AUDIO | AC97_MASTER_6B | AC97_AUXOUT | AC97_AUXOUT_6B | AC97_MONOOUT | AC97_MONOOUT_6B | AC97_PCBEEP | AC97_PHONE | AC97_VIDEO | AC97_AUXIN | AC97_MS | AC97_LPBK,
        .reset_flags = AC97_HPOUT | AC97_DAC_18B | AC97_ADC_18B,
        .pcsr_mask   = 0x7f,
        .vendor_regs = (const ac97_vendor_reg_t[]) {{0, 0x5a, 0x0301, 0x0000}, {0}}
    },
    {
        .device      = &cs4297a_device,
        .misc_flags  = AC97_AUDIO | AC97_MASTER_6B | AC97_AUXOUT | AC97_MONOOUT | AC97_PCBEEP | AC97_PHONE | AC97_VIDEO | AC97_AUXIN | AC97_MS | AC97_LPBK,
        .reset_flags = AC97_HPOUT | AC97_DAC_20B | AC97_ADC_18B | (6 << AC97_3D_SHIFT),
        .extid_flags = AC97_AMAP,
        .pcsr_mask   = 0xff,
        .vendor_regs = (const ac97_vendor_reg_t[]) {{0, 0x5e, 0x0000, 0x01b0}, {0, 0x60, 0x0023, 0x0001}, {0, 0x68, 0x0000, 0xdfff}, {0}}
    },
    {
        .device      = &ice1232_device,
        .misc_flags  = AC97_AUDIO | AC97_AUXOUT | AC97_MONOOUT | AC97_PCBEEP | AC97_PHONE | AC97_VIDEO | AC97_AUXIN | AC97_MS | AC97_LPBK,
        .reset_flags = AC97_HPOUT | AC97_DAC_18B | AC97_ADC_18B | (27 << AC97_3D_SHIFT),
        .extid_flags = AC97_VRA | AC97_AMAP,
        .pcsr_mask   = 0xff,
        .vendor_regs = (const ac97_vendor_reg_t[]) {{0, 0x5a, 0x0021, 0x00fd}, {0}}
    },
    {
        .device      = &stac9708_device,
        .misc_flags  = AC97_AUDIO | AC97_AUXOUT | AC97_MONOOUT | AC97_PCBEEP | AC97_PHONE | AC97_VIDEO | AC97_AUXIN | AC97_MS | AC97_LPBK,
        .reset_flags = (26 << AC97_3D_SHIFT) | AC97_DAC_18B | AC97_ADC_18B,
        .extid_flags = AC97_SDAC,
        .pcsr_mask   = 0xff,
        .eascr_mask  = 0x02,
        /* 0x72 reads 0x8000 on a real SQ2500's STAC9708. The Aureal driver checks it: with
           bit 15 clear it applies its "LA4 rear inversion" workaround (writes 0x0007 here and
           negates the Vortex EQ, so front and rear leave the chip in opposite polarity). */
        .vendor_regs = (const ac97_vendor_reg_t[]) {{0, 0x6c, 0x0000, 0x0003}, {0, 0x6e, 0x0000, 0x000f}, {0, 0x72, 0x8000, 0x0007}, {0, 0x74, 0x0000, 0x0003}, {0}}
    },
    {
        .device      = &stac9721_device,
        .misc_flags  = AC97_AUDIO | AC97_AUXOUT | AC97_MONOOUT | AC97_PCBEEP | AC97_PHONE | AC97_VIDEO | AC97_AUXIN | AC97_MS | AC97_LPBK,
        .reset_flags = (26 << AC97_3D_SHIFT) | AC97_DAC_18B | AC97_ADC_18B,
        .extid_flags = AC97_AMAP,
        .pcsr_mask   = 0xff,
        .vendor_regs = (const ac97_vendor_reg_t[]) {{0, 0x6c, 0x0000, 0x0000}, {0, 0x6e, 0x0000, 0x0003}, {0, 0x70, 0x0000, 0xffff}, {0, 0x72, 0x0000, 0x0006}, {0, 0x74, 0x0000, 0x0003}, {0, 0x76, 0x0000, 0xffff}, {0, 0x78, 0x0000, 0x3802}, {0}}
    },
    {
        .device      = &tr28023_device,
        .misc_flags  = AC97_AUDIO | AC97_MASTER_6B | AC97_MONOOUT | AC97_MONOOUT_6B | AC97_PCBEEP | AC97_PHONE | AC97_POP | AC97_MS | AC97_LPBK,
        .pcsr_mask   = 0x3f
    },
    {
        .device      = &w83971d_device,
        .misc_flags  = AC97_AUDIO | AC97_MASTER_6B | AC97_MONOOUT | AC97_MONOOUT_6B | AC97_PCBEEP | AC97_PHONE | AC97_VIDEO | AC97_AUXIN | AC97_MS | AC97_LPBK,
        .reset_flags = (27 << AC97_3D_SHIFT),
        .pcsr_mask   = 0x3f
    },
    {
        .device      = &wm9701a_device,
        .misc_flags  = AC97_AUDIO | AC97_AUXOUT | AC97_MONOOUT | AC97_PCBEEP | AC97_PHONE | AC97_VIDEO | AC97_AUXIN | AC97_MS | AC97_LPBK,
        .reset_flags = AC97_DAC_18B | AC97_ADC_18B,
        .pcsr_mask   = 0x3f
    },
#ifdef USE_SOFTMODEM
    {
        .device      = &si3036_device,
        .misc_flags  = AC97_MODEM | AC97_GAIN_3B,
        .min_rate    = 7200,
        .max_rate    = 13714,
        .modem_flags = AC97_LIN1 | AC97_LIN2,
        .gpi_mask    = 0xe83a,
        .gpo_mask    = 0xfc3f,
        .vendor_regs = (const ac97_vendor_reg_t[]) {{0, 0x5a, 0x0142, 0x0000}, {0, 0x5c, 0xf010, 0xfefd}, {0, 0x5e, 0x004c, 0x0000}, {0, 0x62, 0x2000, 0x01f8}, {0, 0x64, 0x0080, 0x0000}, {0}}
    }
#endif
  // clang-format on
};

#ifdef ENABLE_AC97_CODEC_LOG
int ac97_codec_do_log = ENABLE_AC97_CODEC_LOG;

static void
ac97_codec_log(const char *fmt, ...)
{
    va_list ap;

    if (ac97_codec_do_log) {
        va_start(ap, fmt);
        pclog_ex(fmt, ap);
        va_end(ap);
    }
}
#else
#    define ac97_codec_log(fmt, ...)
#endif

/* AC'97 volume and gain controls step 1.5 dB (master 0 to -94.5 dB, the 5-bit
   gains +12 to -34.5 dB with 08h at 0 dB), not 2 dB as the AK4531 of the
   ES1370 does: 32767 * 10^((n - 63) * 1.5 / 20), index 63 being 0 dB. */
static const int32_t codec_attn[] = {
    // clang-format off
        1,     1,     1,     1,     1,     1,     2,     2,     2,     3,     3,     4,     5,     6,     7,     8,
       10,    12,    14,    16,    20,    23,    28,    33,    39,    46,    55,    65,    78,    92,   110,   130,
      155,   184,   219,   260,   309,   368,   437,   519,   617,   734,   872,  1036,  1232,  1464,  1740,  2067,
     2457,  2920,  3471,  4125,  4903,  5827,  6925,  8231,  9782, 11626, 13818, 16422, 19518, 23197, 27570, 32767,
    38944, 46285, 55009, 65379, 77703, 92350, 109758, 130448
    // clang-format on
};

/* Controllers waiting for codecs, latest on top. A controller that adds its own codec right away
   comes off again, leaving the slots of an earlier one (such as a chipset's AC-link) available to
   codecs added later on as cards. */
#define AC97_CONTROLLERS_MAX 8
static struct {
    ac97_codec_t **slots;
    int            count;
    int            id;
} ac97_controllers[AC97_CONTROLLERS_MAX];
static int ac97_controllers_num = 0;

static void ac97_codec_reset_ex(ac97_codec_t *dev, uint8_t flags);

uint16_t
ac97_codec_readw(ac97_codec_t *dev, uint8_t reg)
{
    /* Redirect a read from extended pages 1+ to the right array. */
    reg &= 0x7e;
    uint16_t ret = dev->regs[0x24 >> 1] & 0x000f;
    if ((ret > 0) && (reg >= 0x60) && (reg < 0x6f)) { /* Extended */
        ret = (ret <= dev->vendor_reg_page_max) ? dev->vendor_reg_pages[(ret << 3) | ((reg & 0x0e) >> 1)] : 0;
    } else if (reg == 0x54) { /* GPIO Status */
        ret  = dev->gpo & ~dev->regs[0x4c >> 1]; /* outputs */
        ret |= dev->gpi & dev->regs[0x4c >> 1] & ~dev->regs[0x50 >> 1]; /* non-sticky inputs */
        ret |= dev->regs[reg >> 1] & dev->regs[0x4c >> 1] & dev->regs[0x50 >> 1]; /* sticky inputs */
    } else {
        ret = dev->regs[reg >> 1];
    }

    ac97_codec_log("AC97 Codec %d: readw(%02X) = %04X\n", dev->codec_id, reg, ret);

    return ret;
}

void
ac97_codec_writew(ac97_codec_t *dev, uint8_t reg, uint16_t val)
{
    ac97_codec_log("AC97 Codec %d: writew(%02X, %04X)\n", dev->codec_id, reg, val);

    reg &= 0x7e;
    uint16_t i    = 0;
    uint16_t prev = dev->regs[reg >> 1];
    int      j;

    /* Initial filtering by codec type. */
    if (!(ac97_codecs[dev->model].misc_flags & AC97_AUDIO) && (reg <= 0x3a))
        return;
    if (!(ac97_codecs[dev->model].misc_flags & AC97_MODEM) && (reg >= 0x3c) && (reg <= 0x58))
        return;

    switch (reg) {
        case 0x00: /* Reset / ID code */
            ac97_codec_reset_ex(dev, AC97_AUDIO);
            return;

        case 0x02: /* Master Volume */
            val &= 0xbf3f;

            /* Convert 1xxxxx to 011111 where unsupported, per specification. */
            if (!(ac97_codecs[dev->model].misc_flags & AC97_MASTER_6B)) {
clamp_5b:
                if (val & 0x2000)
                    val = (val & ~0x2000) | 0x1f00;
clamp_5b_r:
                if (val & 0x0020)
                    val = (val & ~0x0020) | 0x001f;
            }
            break;

        case 0x04: /* Aux Out Volume */
            if (!(ac97_codecs[dev->model].misc_flags & AC97_AUXOUT))
                return;
            val &= 0xbf3f;

            /* Convert 1xxxxx to 011111 where unsupported, per specification. */
            if (!(ac97_codecs[dev->model].misc_flags & AC97_AUXOUT_6B))
                goto clamp_5b;
            break;

        case 0x06: /* Mono Out Volume */
            if (!(ac97_codecs[dev->model].misc_flags & AC97_MONOOUT))
                return;
            val &= 0x803f;

            /* Convert 1xxxxx to 011111 where unsupported, per specification. */
            if (!(ac97_codecs[dev->model].misc_flags & AC97_MONOOUT_6B))
                goto clamp_5b_r;
            break;

        case 0x08: /* Master Tone Control */
            if (!(ac97_codecs[dev->model].reset_flags & AC97_TONECTL))
                return;
            val &= 0x0f0f;
            break;

        case 0x0a: /* PC Beep Volume */
            if (ac97_codecs[dev->model].misc_flags & AC97_PCBEEP)
                i |= 0x801e;
            if (ac97_codecs[dev->model].misc_flags & AC97_PCBEEP_GEN)
                i |= 0x1fe0;
            val &= i;
            break;

        case 0x0c: /* Phone Volume */
            if (!(ac97_codecs[dev->model].misc_flags & AC97_PHONE))
                return;
            val &= 0x801f;
            break;

        case 0x0e: /* Mic Volume */
            val &= 0x805f;
            break;

        case 0x10: /* Line In Volume */
        case 0x12: /* CD Volume */
        case 0x18: /* PCM Out Volume */
line_gain:
            val &= 0x9f1f;
            break;

        case 0x14: /* Video Volume */
            if (!(ac97_codecs[dev->model].misc_flags & AC97_VIDEO))
                return;
            goto line_gain;

        case 0x16: /* Aux In Volume */
            if (!(ac97_codecs[dev->model].misc_flags & AC97_AUXIN))
                return;
            goto line_gain;

        case 0x1a: /* Record Select Control */
            val &= 0x0707;
            break;

        case 0x1c: /* Record Gain */
            val &= (ac97_codecs[dev->model].misc_flags & AC97_GAIN_3B) ? 0x8e0e : 0x8f0f;
            break;

        case 0x1e: /* Record Gain Mic */
            if (!(ac97_codecs[dev->model].reset_flags & AC97_MICPCM))
                return;
            val &= (ac97_codecs[dev->model].misc_flags & AC97_GAIN_3B) ? 0x800e : 0x800f;
            break;

        case 0x20: /* General Purpose */
            i = AC97_MIX | (ac97_codecs[dev->model].misc_flags & (AC97_POP | AC97_MS | AC97_LPBK));
            if (ac97_codecs[dev->model].reset_flags >> AC97_3D_SHIFT)
                i |= AC97_3D;
            if (ac97_codecs[dev->model].reset_flags & AC97_SIMSTEREO)
                i |= AC97_ST;
            if (ac97_codecs[dev->model].reset_flags & AC97_LOUDNESS)
                i |= AC97_LD;
            if (ac97_codecs[dev->model].extid_flags & AC97_DRA)
                i |= AC97_DRSS_MASK;
            val &= i;
            break;

        case 0x22:      /* 3D Control */
            switch (ac97_codecs[dev->model].reset_flags >> AC97_3D_SHIFT) {
                case 1:  /* Analog Devices */
                case 6:  /* Crystal */
                case 27: /* Winbond */
                    val &= 0x000f;
                    break;

                case 22: /* Avance Logic / Realtek */
                    val &= 0x0003;
                    break;

                case 26: /* SigmaTel */
                    i = 0x0003;
                    if (ac97_codecs[dev->model].extid_flags & AC97_SDAC)
                        i |= 0x000c;
                    val &= i;
                    break;

                default:
                    return;
            }
            break;

        case 0x24: /* Audio Interrupt and Paging Mechanism */
            if ((ac97_codecs[dev->model].extid_flags & AC97_REV_MASK) < AC97_REV_2_3)
                return;
            val &= 0x000f;
            break;

        case 0x26: /* Powerdown Control/Status */
            i   = ac97_codecs[dev->model].pcsr_mask << 8;
            val = (val & i) | (prev & ~i);

            /* Update status bits to reflect powerdowns. */
            val = (val & ~0x300f) | (~(val >> 8) & 0x000f); /* also clear write-only PR4 and PR5 */
            if (val & 0x0800) /* PR3 clears both ANL and REF */
                val &= ~0x0004;
            break;

        case 0x28: /* Extended Audio ID */
            if (ac97_codecs[dev->model].misc_flags & AC97_DSA)
                i |= 0x0030;
            val = (val & i) | (prev & ~i);
            break;

        case 0x2a: /* Extended Audio Status/Control */
            i = ac97_codecs[dev->model].extid_flags & (AC97_VRA | AC97_DRA | AC97_SPDIF | AC97_VRM);
            if (ac97_codecs[dev->model].extid_flags & AC97_SPDIF)
                i |= AC97_SPSA_MASK << AC97_SPSA_SHIFT;
            i |= (ac97_codecs[dev->model].eascr_mask << 11) & 0x7800;
            val = (val & i) | (prev & ~i);

            /* Reset DAC and PCM ADC sample rates to 48 KHz (96 KHz with DRA) if VRA is being cleared.
               VRA covers the PCM L/R ADC (32h) too, per AC'97 2.x; VRM only the Mic ADC (34h). */
            if (!(val & AC97_VRA)) {
                for (i = 0x2c; i <= 0x32; i += 2)
                    dev->regs[i >> 1] = 48000;
            }

            /* Reset the Mic ADC sample rate to 48 KHz if VRM is being cleared. */
            if (!(val & AC97_VRM))
                dev->regs[0x34 >> 1] = 48000;
            break;

        case 0x2c: /* PCM Front DAC Rate */
        case 0x32: /* PCM L/R ADC Rate */
rate_vrx:          /* Writable only if VRA/VRM is set. */
            i = (reg >= 0x34) ? AC97_VRM : AC97_VRA;
            if (!(ac97_codecs[dev->model].extid_flags & i))
                return;
rate:
            /* Limit to supported sample rate range. A codec without a range
               of its own (the ICE1232 / VT1611A) takes AC'97's 8 to 48 kHz;
               with none, every rate written became 0. */
            {
                const uint32_t min_rate = ac97_codecs[dev->model].min_rate ? ac97_codecs[dev->model].min_rate : 8000;
                const uint32_t max_rate = ac97_codecs[dev->model].max_rate ? ac97_codecs[dev->model].max_rate : 48000;

                if (val < min_rate)
                    val = min_rate;
                else if (val > max_rate)
                    val = max_rate;
            }
            break;

        case 0x2e: /* PCM Surround DAC Rate */
            if (!(ac97_codecs[dev->model].extid_flags & AC97_SDAC))
                return;
            goto rate_vrx;

        case 0x30: /* PCM LFE DAC Rate */
            if (!(ac97_codecs[dev->model].extid_flags & AC97_LDAC))
                return;
            goto rate_vrx;

        case 0x34: /* Mic ADC Rate */
            if (!(ac97_codecs[dev->model].reset_flags & AC97_MICPCM))
                return;
            goto rate_vrx;

        case 0x36: /* Center/LFE Volume */
            if (ac97_codecs[dev->model].extid_flags & AC97_LDAC)
                i |= 0xbf00;
            if (ac97_codecs[dev->model].extid_flags & AC97_CDAC)
                i |= 0x00bf;
            val &= i;

            /* Convert 1xxxxx to 011111 where unsupported, per specification. */
            if (!(ac97_codecs[dev->model].misc_flags & AC97_LFE_6B) && (val & 0x2000))
                val = (val & ~0x2000) | 0x1f00;
            if (!(ac97_codecs[dev->model].misc_flags & AC97_CENTER_6B))
                goto clamp_5b_r;
            break;

        case 0x38: /* Surround Volume */
            if (!(ac97_codecs[dev->model].extid_flags & AC97_SDAC))
                return;
            val &= 0xbfbf;

            /* Convert 1xxxxx to 011111 where unsupported, per specification. */
            if (!(ac97_codecs[dev->model].misc_flags & AC97_SURR_6B))
                goto clamp_5b;
            break;

        case 0x3a: /* S/PDIF Control */
            if (!(ac97_codecs[dev->model].extid_flags & AC97_SPDIF))
                return;
            break;

        case 0x3c: /* Reset / Extended Modem ID */
            ac97_codec_reset_ex(dev, AC97_MODEM);
            return;

        case 0x3e: /* Extended Modem Control/Status */
            i = 0x0300;
            if (ac97_codecs[dev->model].modem_flags & AC97_LIN1)
                i |= 0x0c00;
            if (ac97_codecs[dev->model].modem_flags & AC97_LIN2)
                i |= 0x3000;
            if (ac97_codecs[dev->model].modem_flags & AC97_HSET)
                i |= 0xc000;
            val &= i;

            /* Update status bits to reflect powerdowns. */
            val |= (~val & i) >> 8;
            break;

        case 0x40: /* Line1 DAC/ADC Rate */
            if (!(ac97_codecs[dev->model].modem_flags & AC97_LIN1))
                return;
            goto rate;

        case 0x42: /* Line2 DAC/ADC Rate */
            if (!(ac97_codecs[dev->model].modem_flags & AC97_LIN2))
                return;
            goto rate;

        case 0x44: /* Handset DAC/ADC Rate */
            if (!(ac97_codecs[dev->model].modem_flags & AC97_HSET))
                return;
            goto rate;

        case 0x46: /* Line 1 DAC/ADC Level */
            if (!(ac97_codecs[dev->model].modem_flags & AC97_LIN1))
                return;
modem_gain:
            val &= (ac97_codecs[dev->model].misc_flags & AC97_GAIN_3B) ? 0x8e8e : 0x8f8f;
            break;

        case 0x48: /* Line 2 DAC/ADC Level */
            if (!(ac97_codecs[dev->model].modem_flags & AC97_LIN2))
                return;
            goto modem_gain;

        case 0x4a: /* Handset DAC/ADC Level */
            if (!(ac97_codecs[dev->model].modem_flags & AC97_HSET))
                return;
            goto modem_gain;

        case 0x56: /* Miscellaneous Modem AFE Status/Control */
            if (ac97_codecs[dev->model].modem_flags & AC97_LIN1)
                i |= 0x0007;
            if (ac97_codecs[dev->model].modem_flags & AC97_LIN2)
                i |= 0x0070;
            if (ac97_codecs[dev->model].modem_flags & AC97_HSET)
                i |= 0x0700;
            val &= i;
            break;

        case 0x4c: /* GPIO Pin Configuration */
            val &= ac97_codecs[dev->model].gpi_mask | ac97_codecs[dev->model].gpo_mask;
            break;

        case 0x4e: /* GPIO Pin Polarity/Type */
            val |= ~(ac97_codecs[dev->model].gpi_mask | ac97_codecs[dev->model].gpo_mask);
            break;

        case 0x50: /* GPIO Pin Sticky */
            dev->regs[0x54 >> 1] &= val; /* clear sticky inputs that are no longer sticky (assumed undefined behavior) */
            fallthrough;

        case 0x52: /* GPIO Pin Wake-up Mask */
            val &= ac97_codecs[dev->model].gpi_mask;
            break;

        case 0x54: /* GPIO Pin Status */
            /* Output-configured pins (reg 4Ch bit = 0) drive GPO directly. */
            ac97_codec_setgpo(dev, (dev->gpo & dev->regs[0x4c >> 1]) | (val & ~dev->regs[0x4c >> 1]));
            val = dev->regs[reg >> 1] & ~(val & dev->regs[0x4c >> 1]); /* clear sticky inputs */
            break;

        case 0x60 ... 0x6e: /* Extended */
            /* Get extended register page. */
            i = dev->regs[0x24 >> 1] & 0x000f;

            /* Redirect a write to page 1+ to the right array, part 1. */
            if (i > 0) {
                /* Don't overflow the pages. */
                if (i > dev->vendor_reg_page_max)
                    return;

                /* Get actual previous value. */
                prev = dev->vendor_reg_pages[(i << 3) | ((reg & 0x0e) >> 1)];
            }
            fallthrough;

        case 0x5a ... 0x5e: /* Vendor Reserved */
        case 0x70 ... 0x7a:
            /* Stop if no vendor-specific registers are defined. */
            if (!ac97_codecs[dev->model].vendor_regs)
                return;

            /* Look for a matching vendor-specific register. */
            for (j = 0; ac97_codecs[dev->model].vendor_regs[j].index; j++) {
                /* If a match was found, inject written bits. */
                if ((ac97_codecs[dev->model].vendor_regs[j].page == i) && (ac97_codecs[dev->model].vendor_regs[j].index == reg)) {
                    val = (val & ac97_codecs[dev->model].vendor_regs[j].write_mask) | (prev & ~ac97_codecs[dev->model].vendor_regs[j].write_mask);
                    break;
                }
            }

            /* No match found. */
            if (!ac97_codecs[dev->model].vendor_regs[j].index)
                return;

            /* Redirect a write to page 1+ to the right array, part 2. */
            if (i > 0) {
                dev->vendor_reg_pages[(i << 3) | ((reg & 0x0e) >> 1)] = val;
                return;
            }

            /* Analog Devices sample rate generators, written with or without VRA
               (the AD1819 has none, and its drivers use these). */
            if ((ac97_codecs[dev->model].misc_flags & AC97_AD_SRG) && ((reg == 0x78) || (reg == 0x7a)))
                goto rate;
            break;

        case 0x7c: /* Vendor ID1 */
        case 0x7e: /* Vendor ID2 */
            return;

        default:
            break;
    }

    dev->regs[reg >> 1] = val;

#ifdef USE_SOFTMODEM
    if ((reg == 0x40) && dev->softmodem)
        softmodem_set_rate((modem_softmodem_t *) dev->softmodem, val);
#endif

    /* Analog Devices: generator 1 (7A) is the DAC rate at 2C, generator 0 (78)
       the ADC rate at 32; 76 says which one each converter runs from. */
    if (ac97_codecs[dev->model].misc_flags & AC97_AD_SRG) {
        if ((reg == 0x2a) || (reg == 0x2c) || (reg == 0x32)) {
            dev->regs[0x7a >> 1] = dev->regs[0x2c >> 1];
            dev->regs[0x78 >> 1] = dev->regs[0x32 >> 1];
        } else if ((reg == 0x78) || (reg == 0x7a)) {
            dev->regs[0x2c >> 1] = dev->regs[0x7a >> 1];
            dev->regs[0x32 >> 1] = dev->regs[0x78 >> 1];
        }
    }
}

void
ac97_codec_reset(void *priv)
{
    ac97_codec_t *dev = (ac97_codec_t *) priv;
    ac97_codec_reset_ex(dev, AC97_AUDIO | AC97_MODEM);
}

static void
ac97_codec_reset_ex(ac97_codec_t *dev, uint8_t flags)
{
    ac97_codec_log("AC97 Codec %d: reset(%02X)\n", dev->codec_id, flags);

    memset(dev->regs, 0, sizeof(dev->regs));

    if ((flags & AC97_AUDIO) && (ac97_codecs[dev->model].misc_flags & AC97_AUDIO)) {
        /* Set default level and gain values. */
        dev->regs[0x02 >> 1] = AC97_MUTE;
        if (ac97_codecs[dev->model].misc_flags & AC97_AUXOUT)
            dev->regs[0x04 >> 1] = AC97_MUTE;
        if (ac97_codecs[dev->model].misc_flags & AC97_MONOOUT)
            dev->regs[0x06 >> 1] = AC97_MUTE;
        if (ac97_codecs[dev->model].misc_flags & AC97_PHONE)
            dev->regs[0x0c >> 1] = AC97_MUTE | 0x0008;
        dev->regs[0x0e >> 1] = AC97_MUTE | 0x0008;                                               /* mic */
        dev->regs[0x10 >> 1] = dev->regs[0x12 >> 1] = dev->regs[0x18 >> 1] = AC97_MUTE | 0x0808; /* line in, CD, PCM out */
        if (ac97_codecs[dev->model].misc_flags & AC97_VIDEO)
            dev->regs[0x14 >> 1] = AC97_MUTE | 0x0808;
        if (ac97_codecs[dev->model].misc_flags & AC97_AUXIN)
            dev->regs[0x16 >> 1] = AC97_MUTE | 0x0808;
        dev->regs[0x18 >> 1] = AC97_MUTE | 0x0808; /* PCM */
        dev->regs[0x1c >> 1] = AC97_MUTE;     /* record gain */
        if (ac97_codecs[dev->model].reset_flags & AC97_MICPCM)
            dev->regs[0x1e >> 1] = AC97_MUTE; /* mic record gain */
        /* The center/LFE and surround volumes reset to 8080h, mute on at
           0 dB (AC '97 Component Specification 2.2, section 5.8.4, p. 61),
           but only for the DACs the codec has: LDAC, CDAC and SDAC in the
           Extended Audio ID register 28h (p. 59). A field with no DAC behind
           it reads 0 (section 4.5.2, p. 39), and a driver detects a 4-channel
           codec from SDAC plus a surround volume that resets to 8080h
           (p. 41). */
        if (ac97_codecs[dev->model].extid_flags & AC97_LDAC)
            dev->regs[0x36 >> 1] = AC97_MUTE_L;
        if (ac97_codecs[dev->model].extid_flags & AC97_CDAC)
            dev->regs[0x36 >> 1] |= AC97_MUTE_R;
        if (ac97_codecs[dev->model].extid_flags & AC97_SDAC)
            dev->regs[0x38 >> 1] = AC97_MUTE_L | AC97_MUTE_R;

        /* Set flags. */
        dev->regs[0x00 >> 1] = ac97_codecs[dev->model].reset_flags;
        dev->regs[0x26 >> 1] = 0x000f;        /* codec ready */
        dev->regs[0x28 >> 1] = (dev->codec_id << 14) | ac97_codecs[dev->model].extid_flags;
        ac97_codec_writew(dev, 0x2a, 0x0000); /* reset variable DAC/ADC sample rates */
        uint16_t i = ac97_codecs[dev->model].extid_flags & (AC97_CDAC | AC97_SDAC | AC97_LDAC);
        dev->regs[0x2a >> 1] |= i | (i << 5); /* any additional DACs are ready but powered down */
        if (ac97_codecs[dev->model].extid_flags & AC97_SPDIF)
            dev->regs[0x2a >> 1] |= AC97_SPCV;
        if (ac97_codecs[dev->model].reset_flags & AC97_MICPCM)
            dev->regs[0x2a >> 1] |= AC97_MADC | AC97_PRL;
    }

    if ((flags & AC97_MODEM) && (ac97_codecs[dev->model].misc_flags & AC97_MODEM)) {
        if (ac97_codecs[dev->model].modem_flags & AC97_LIN1) {
            dev->regs[0x3e >> 1] |= 0x0c00;
            dev->regs[0x40 >> 1] = /*4*/8000;
            dev->regs[0x46 >> 1] = 0x8080;
        }
        if (ac97_codecs[dev->model].modem_flags & AC97_LIN2) {
            dev->regs[0x3e >> 1] |= 0x3000;
            dev->regs[0x42 >> 1] = /*4*/8000;
            dev->regs[0x48 >> 1] = 0x8080;
        }
        if (ac97_codecs[dev->model].modem_flags & AC97_HSET) {
            dev->regs[0x3e >> 1] |= 0xc000;
            dev->regs[0x44 >> 1] = /*4*/8000;
            dev->regs[0x4a >> 1] = 0x8080;
        }
        dev->regs[0x4c >> 1] = ac97_codecs[dev->model].gpi_mask | ac97_codecs[dev->model].gpo_mask;
        dev->regs[0x4e >> 1] = 0xffff;

        /* Set flags. */
        dev->regs[0x3c >> 1] = (dev->codec_id << 14) | (ac97_codecs[dev->model].modem_flags & ~AC97_CIDR);
        if (ac97_codecs[dev->model].modem_flags & AC97_CIDR)
            dev->regs[0x56 >> 1] |= 0x2000;
        if (ac97_codecs[dev->model].modem_flags & AC97_CID1)
            dev->regs[0x56 >> 1] |= 0x4000;
        if (ac97_codecs[dev->model].modem_flags & AC97_CID2)
            dev->regs[0x56 >> 1] |= 0x8000;
    }

    /* Set vendor ID. */
    dev->regs[0x7c >> 1] = dev->vendor_id >> 16;
    dev->regs[0x7e >> 1] = dev->vendor_id;

    /* Set vendor-specific registers. */
    if (ac97_codecs[dev->model].vendor_regs) {
        for (int i = 0; ac97_codecs[dev->model].vendor_regs[i].index; i++) {
            if (ac97_codecs[dev->model].vendor_regs[i].page > 0)
                dev->vendor_reg_pages[(ac97_codecs[dev->model].vendor_regs[i].page << 3) | (ac97_codecs[dev->model].vendor_regs[i].index >> 1)] = ac97_codecs[dev->model].vendor_regs[i].value;
            else
                dev->regs[ac97_codecs[dev->model].vendor_regs[i].index >> 1] = ac97_codecs[dev->model].vendor_regs[i].value;
        }
    }

    if (flags & AC97_MODEM) {
        dev->gpi = dev->gpo = 0;
#ifdef USE_SOFTMODEM
        if (dev->softmodem) {
            dev->line_gpi = 0;
            timer_disable(&dev->ring_timer);
            softmodem_reset((modem_softmodem_t *) dev->softmodem);
            softmodem_set_rate((modem_softmodem_t *) dev->softmodem, dev->regs[0x40 >> 1]);
        }
#endif
    }
}

void
ac97_codec_getattn(void *priv, uint8_t reg, int *l, int *r)
{
    const ac97_codec_t *dev = (ac97_codec_t *) priv;
    uint16_t            val = dev->regs[reg >> 1];

    /* Apply full mute and powerdowns. Each powerdown bit silences only the
       block it names (AC '97 Component Specification 2.2, Table 27, p. 57,
       and section 8, p. 84): PR2 and PR3 (26h bits 10 and 11) power down the
       analog mixer, which every output path crosses, while PR1 (26h bit 9)
       powers down only the front PCM out DACs, behind PCM Out Volume 18h.
       Line In, CD and the other analog inputs keep playing through the mixer
       with PR1 set. The surround, center and LFE DACs have their own
       powerdowns, PRJ, PRI and PRK in 2Ah (p. 60). */
    int      full_mute = (reg < 0x36);
    uint16_t pwrdn     = dev->regs[0x26 >> 1];
    if ((full_mute && (val & AC97_MUTE)) ||                     /* full mute */
        (pwrdn & 0x0c00) ||                                     /* analog mixer powerdown */
        ((reg == 0x18) && (pwrdn & 0x0200)) ||                  /* front PCM DAC powerdown */
        ((reg == 0x38) && (dev->regs[0x2a >> 1] & AC97_PRJ))) { /* surround DAC powerdown */
        *l = 0;
        *r = 0;
    } else { /* per-channel mute */
        /* Determine attenuation value. */
        uint8_t l_val = ((reg == 0x06) || (reg == 0x0c) || (reg == 0x0e)) ? val : (val >> 8); /* mono controls only have the right bits */
        uint8_t r_val = val;
        /* Master, Aux Out and Mono Out (02h to 06h) and the surround,
           center and LFE volumes (36h and 38h) are attenuation-only levels
           where 0 is 0 dB (AC '97 Component Specification 2.2, sections
           5.7.2 and 5.8.4, pp. 51 and 61). The mixer gains between them
           (0Ch to 18h) are 5-bit gains where 08h is 0 dB. A codec without
           the sixth level bit stores 1xxxxx as 011111 on write, so the same
           6-bit lookup serves both widths. */
        if ((reg <= 0x06) || (reg >= 0x36)) { /* 6-bit level */
            *l = codec_attn[0x3f - (l_val & 0x3f)];
            *r = codec_attn[0x3f - (r_val & 0x3f)];
        } else { /* 5-bit gain */
            *l = codec_attn[0x47 - (l_val & 0x1f)];
            *r = codec_attn[0x47 - (r_val & 0x1f)];
        }

        /* Apply per-channel mute and center/LFE powerdowns where applicable. */
        if (!full_mute) {
            if ((val & AC97_MUTE_L) ||                                /* left mute */
                ((reg == 0x36) && (dev->regs[0x2a >> 1] & AC97_PRK))) /* LFE DAC powerdown */
                *l = 0;
            if ((val & AC97_MUTE_R) ||                                /* right mute */
                ((reg == 0x36) && (dev->regs[0x2a >> 1] & AC97_PRI))) /* center DAC powerdown */
                *r = 0;
        }
    }

    ac97_codec_log("AC97 Codec %d: getattn(%02X) = %d %d\n", dev->codec_id, reg, *l, *r);
}

uint32_t
ac97_codec_getrate(void *priv, uint8_t reg)
{
    ac97_codec_t *dev = (ac97_codec_t *) priv;

    /* Get configured sample rate, which is always 48000 if VRA/VRM is not set. */
    uint32_t ret = dev->regs[reg >> 1];

    /* Analog Devices: the DAC runs from generator 1 with DLSR (76 bit 10) set,
       the ADC with ALSR (76 bit 8), else from generator 0. */
    if ((reg == 0x2c) && (ac97_codecs[dev->model].misc_flags & AC97_AD_SRG))
        ret = dev->regs[((dev->regs[0x76 >> 1] & 0x0400) ? 0x7a : 0x78) >> 1];
    else if ((reg == 0x32) && (ac97_codecs[dev->model].misc_flags & AC97_AD_SRG))
        ret = dev->regs[((dev->regs[0x76 >> 1] & 0x0100) ? 0x7a : 0x78) >> 1];

    /* If this is the PCM DAC, double sample rate if DRA is set. */
    if ((reg == 0x2c) && (dev->regs[0x2a >> 1] & AC97_DRA))
        ret <<= 1;

    ac97_codec_log("AC97 Codec %d: getrate(%02X) = %d\n", dev->codec_id, reg, ret);

    return ret;
}

void
ac97_codec_setgpi(void *priv, uint16_t gpi)
{
    ac97_codec_t *dev = (ac97_codec_t *) priv;
    uint16_t      changed;

    ac97_codec_log("AC97 Codec %d: setgpi(%04X)\n", dev->codec_id, gpi);

    /* Set status bits for sticky inputs. */
    gpi &= ac97_codecs[dev->model].gpi_mask;
    changed = dev->gpi ^ gpi;
    dev->regs[0x54 >> 1] |= changed & dev->regs[0x4c >> 1] & dev->regs[0x50 >> 1]; /* set on (transition & input & sticky) */
    dev->gpi = gpi;

    /* Let the controller raise its GPI interrupt. */
    if (changed && dev->gpi_change)
        dev->gpi_change(dev->gpi_change_priv, changed);
}

#ifdef USE_SOFTMODEM
#    define SI3036_GPI_RI   0x0002 /* line 1 ring indicator */
#    define SI3036_RDT_POS  0x0001 /* register 5Eh ring detectors, one for each polarity */
#    define SI3036_RDT_NEG  0x0002
#    define SI3036_RING_HZ  20

/* Follow the ring signal: RI is high on its positive half cycles. Drivers want to
   see both polarities in turn, so a steady ring indicator is no ring to them. */
static void
ac97_codec_ring_poll(void *priv)
{
    ac97_codec_t *dev      = (ac97_codec_t *) priv;
    int           positive = !(dev->gpi & SI3036_GPI_RI);

    timer_advance_u64(&dev->ring_timer, (1000000ULL / (SI3036_RING_HZ * 2)) * TIMER_USEC);

    dev->regs[0x5e >> 1] = (dev->regs[0x5e >> 1] & ~(SI3036_RDT_POS | SI3036_RDT_NEG)) | (positive ? SI3036_RDT_POS : SI3036_RDT_NEG);
    ac97_codec_setgpi(dev, positive ? dev->line_gpi : (dev->line_gpi & ~SI3036_GPI_RI));
}

static void
ac97_codec_line_gpi(void *priv, uint16_t gpi)
{
    ac97_codec_t *dev     = (ac97_codec_t *) priv;
    uint16_t      changed = dev->line_gpi ^ gpi;

    dev->line_gpi = gpi;
    if (!(gpi & SI3036_GPI_RI)) {
        timer_disable(&dev->ring_timer);
        dev->regs[0x5e >> 1] &= ~(SI3036_RDT_POS | SI3036_RDT_NEG);
        ac97_codec_setgpi(dev, gpi);
    } else if (changed & SI3036_GPI_RI) {
        timer_set_delay_u64(&dev->ring_timer, 0);
    } else {
        ac97_codec_setgpi(dev, (gpi & ~SI3036_GPI_RI) | (dev->gpi & SI3036_GPI_RI));
    }
}
#endif

void
ac97_codec_setgpo(void *priv, uint16_t gpo)
{
    ac97_codec_t *dev = (ac97_codec_t *) priv;

    ac97_codec_log("AC97 Codec %d: setgpo(%04X)\n", dev->codec_id, gpo);

    dev->gpo = gpo & ac97_codecs[dev->model].gpo_mask;
#ifdef USE_SOFTMODEM
    if (dev->softmodem)
        softmodem_set_gpo((modem_softmodem_t *) dev->softmodem, dev->gpo);
#endif
}

#ifdef USE_SOFTMODEM
/* Exchange one sample with the line. *aout_tx and *aout_rx are the transmit
   and receive paths of the call progress monitor output (AOUT), which a board
   wires to the Phone input of its audio codec (MONO_PHONE on the AMR riser).
   The Si3036 sets their levels in 5Ch, which the PCTEL and Smart Link drivers
   write to switch the speaker as ATM asks: bits 15:14 for the receive path
   and 13:12 for the transmit path, each 0, -6 or -12 dB or mute (inferred from
   the drivers' writes, matching the AOUT fields of the other Silicon Labs
   DAAs). */
void
ac97_codec_modem_sample(ac97_codec_t *dev, int16_t tx_sample, int16_t *rx_sample,
                        int16_t *aout_tx, int16_t *aout_rx)
{
    if (dev && dev->softmodem) {
        softmodem_sample((modem_softmodem_t *) dev->softmodem, tx_sample, rx_sample);

        uint16_t aout     = dev->regs[0x5c >> 1];
        uint8_t  rx_level = (aout >> 14) & 3;
        uint8_t  tx_level = (aout >> 12) & 3;
        *aout_tx          = (tx_level == 3) ? 0 : (tx_sample >> tx_level);
        *aout_rx          = (rx_level == 3) ? 0 : (*rx_sample >> rx_level);

        /* The ring signal drives the received data to full scale, which
           is what PCTel drivers look at instead of the ring indicator. */
        if (dev->line_gpi & SI3036_GPI_RI)
            *rx_sample = (dev->regs[0x5e >> 1] & SI3036_RDT_POS) ? 32767 : -32768;
    } else {
        *rx_sample = *aout_tx = *aout_rx = 0;
    }
}
#endif

static void *
ac97_codec_init(const device_t *info)
{
    ac97_codec_t *dev = calloc(1, sizeof(ac97_codec_t));

    for (; dev->model < (sizeof(ac97_codecs) / sizeof(ac97_codecs[0])); dev->model++) {
        if (ac97_codecs[dev->model].device->local == info->local)
            break;
    }
    if (dev->model >= (sizeof(ac97_codecs) / sizeof(ac97_codecs[0]))) {
        fatal("AC97 Codec: Unknown ID %c%c%c%02X\n", (uint32_t) ((info->local >> 24) & 0xff), (uint32_t) ((info->local >> 16) & 0xff), (uint32_t) ((info->local >> 8) & 0xff), (uint32_t) (info->local & 0xff));
        free(dev);
        return NULL;
    }
    ac97_codec_log("AC97 Codec: init(%c%c%c%02X)\n",
                   (ac97_codecs[dev->model].device->local >> 24) & 0xff, (ac97_codecs[dev->model].device->local >> 16) & 0xff,
                   (ac97_codecs[dev->model].device->local >> 8) & 0xff, ac97_codecs[dev->model].device->local & 0xff);

    /* Associate this codec to the latest controller with a free slot. */
    if (!ac97_controllers_num) {
        pclog("AC97 Codec: No controller to associate codec\n");
        free(dev);
        return NULL;
    }
    int top = ac97_controllers_num - 1;
    *ac97_controllers[top].slots++ = dev;
    dev->codec_id = ac97_controllers[top].id++;
    if (--ac97_controllers[top].count == 0)
        ac97_controllers_num--;
    dev->vendor_id = info->local;

    /* Allocate vendor-specific register pages if required. */
    if (ac97_codecs[dev->model].vendor_regs) {
        /* Get the highest vendor-specific register page number. */
        for (uint16_t i = 0; ac97_codecs[dev->model].vendor_regs[i].index; i++) {
            if (ac97_codecs[dev->model].vendor_regs[i].page > dev->vendor_reg_page_max)
                dev->vendor_reg_page_max = ac97_codecs[dev->model].vendor_regs[i].page;
        }

        /* Allocate pages 1+. */
        if (dev->vendor_reg_page_max > 0) {
            ac97_codec_log("AC97 Codec %d: Allocating %d vendor-specific register pages\n", dev->codec_id, dev->vendor_reg_page_max);
            int i                 = 16 * dev->vendor_reg_page_max;

            dev->vendor_reg_pages = (uint16_t *) calloc(1, i);
        }
    }

#ifdef USE_SOFTMODEM
    if (info->local == AC97_CODEC_SI3036) {
        /* Drivers insist on the silicon revision they were made for. */
        dev->vendor_id = (dev->vendor_id & ~0xff) | (device_get_config_int("codec_revision") & 0xff);
        timer_add(&dev->ring_timer, ac97_codec_ring_poll, dev, 0);
        dev->softmodem = softmodem_init(ac97_codec_line_gpi, dev);
    }
#endif

    /* Initialize codec registers. */
    ac97_codec_reset(dev);

    return dev;
}

/* Offer a controller's codec slots to the codecs added next. */
void
ac97_codec_attach(ac97_codec_t **slots, int count)
{
    if (count <= 0)
        return;
    if (ac97_controllers_num == AC97_CONTROLLERS_MAX) {
        memmove(&ac97_controllers[0], &ac97_controllers[1], (AC97_CONTROLLERS_MAX - 1) * sizeof(ac97_controllers[0]));
        ac97_controllers_num--;
    }
    ac97_controllers[ac97_controllers_num].slots = slots;
    ac97_controllers[ac97_controllers_num].count = count;
    ac97_controllers[ac97_controllers_num].id    = 0;
    ac97_controllers_num++;
}

/* Forget the controllers of the previous machine on hard reset. */
void
ac97_codec_reset_controllers(void)
{
    ac97_controllers_num = 0;
}

static void
ac97_codec_close(void *priv)
{
    ac97_codec_t *dev = (ac97_codec_t *) priv;
    if (!dev)
        return;

    ac97_codec_log("AC97 Codec %d: close()\n", dev->codec_id);

#ifdef USE_SOFTMODEM
    if (dev->softmodem) {
        softmodem_close((modem_softmodem_t *) dev->softmodem);
        dev->softmodem = NULL;
        timer_disable(&dev->ring_timer);
    }
#endif

    if (dev->vendor_reg_pages)
        free(dev->vendor_reg_pages);
    free(dev);
}

const device_t *
ac97_codec_get(uint32_t id)
{
    for (int i = 0; i < (sizeof(ac97_codecs) / sizeof(ac97_codecs[0])); i++) {
        if (ac97_codecs[i].device->local == id)
            return ac97_codecs[i].device;
    }
    return &tr28023_device; /* fallback */
}

const device_t ad1819_device = {
    .name          = "Analog Devices AD1819",
    .internal_name = "ad1819",
    .flags         = DEVICE_AC97,
    .local         = AC97_CODEC_AD1819,
    .init          = ac97_codec_init,
    .close         = ac97_codec_close,
    .reset         = ac97_codec_reset,
    .available     = NULL,
    .speed_changed = NULL,
    .force_redraw  = NULL,
    .config        = NULL
};

const device_t ad1881_device = {
    .name          = "Analog Devices AD1881",
    .internal_name = "ad1881",
    .flags         = DEVICE_AC97,
    .local         = AC97_CODEC_AD1881,
    .init          = ac97_codec_init,
    .close         = ac97_codec_close,
    .reset         = ac97_codec_reset,
    .available     = NULL,
    .speed_changed = NULL,
    .force_redraw  = NULL,
    .config        = NULL
};

const device_t ak4540_device = {
    .name          = "Asahi Kasei AK4540",
    .internal_name = "ak4540",
    .flags         = DEVICE_AC97,
    .local         = AC97_CODEC_AK4540,
    .init          = ac97_codec_init,
    .close         = ac97_codec_close,
    .reset         = ac97_codec_reset,
    .available     = NULL,
    .speed_changed = NULL,
    .force_redraw  = NULL,
    .config        = NULL
};

const device_t alc100_device = {
    .name          = "Avance Logic ALC100",
    .internal_name = "alc100",
    .flags         = DEVICE_AC97 | DEVICE_AUDIO_IN, /* see ice1232_device */
    .local         = AC97_CODEC_ALC100,
    .init          = ac97_codec_init,
    .close         = ac97_codec_close,
    .reset         = ac97_codec_reset,
    .available     = NULL,
    .speed_changed = NULL,
    .force_redraw  = NULL,
    .config        = NULL
};

const device_t cs4297_device = {
    .name          = "Crystal CS4297",
    .internal_name = "cs4297",
    .flags         = DEVICE_AC97,
    .local         = AC97_CODEC_CS4297,
    .init          = ac97_codec_init,
    .close         = ac97_codec_close,
    .reset         = ac97_codec_reset,
    .available     = NULL,
    .speed_changed = NULL,
    .force_redraw  = NULL,
    .config        = NULL
};

const device_t cs4297a_device = {
    .name          = "Crystal CS4297A",
    .internal_name = "cs4297a",
    .flags         = DEVICE_AC97,
    .local         = AC97_CODEC_CS4297A,
    .init          = ac97_codec_init,
    .close         = ac97_codec_close,
    .reset         = ac97_codec_reset,
    .available     = NULL,
    .speed_changed = NULL,
    .force_redraw  = NULL,
    .config        = NULL
};

const device_t ice1232_device = {
    .name          = "ICEnsemble ICE1232 / VIA VT1611A",
    .internal_name = "ice1232",
    /* audio input -- this, the ALC100 and the WM9701A are the
       on-board sound (snd_device) of the VIA 686 boards, whose AC'97
       controller records through them; Settings enables audio input for
       the machine's internal sound by this flag. */
    .flags         = DEVICE_AC97 | DEVICE_AUDIO_IN,
    .local         = AC97_CODEC_ICE1232,
    .init          = ac97_codec_init,
    .close         = ac97_codec_close,
    .reset         = ac97_codec_reset,
    .available     = NULL,
    .speed_changed = NULL,
    .force_redraw  = NULL,
    .config        = NULL
};

const device_t stac9708_device = {
    .name          = "SigmaTel STAC9708",
    .internal_name = "stac9708",
    .flags         = DEVICE_AC97,
    .local         = AC97_CODEC_STAC9708,
    .init          = ac97_codec_init,
    .close         = ac97_codec_close,
    .reset         = ac97_codec_reset,
    .available     = NULL,
    .speed_changed = NULL,
    .force_redraw  = NULL,
    .config        = NULL
};

const device_t stac9721_device = {
    .name          = "SigmaTel STAC9721",
    .internal_name = "stac9721",
    .flags         = DEVICE_AC97,
    .local         = AC97_CODEC_STAC9721,
    .init          = ac97_codec_init,
    .close         = ac97_codec_close,
    .reset         = ac97_codec_reset,
    .available     = NULL,
    .speed_changed = NULL,
    .force_redraw  = NULL,
    .config        = NULL
};

const device_t tr28023_device = {
    .name          = "TriTech TR28023 / Creative CT1297",
    .internal_name = "tr28023",
    .flags         = DEVICE_AC97,
    .local         = AC97_CODEC_TR28023,
    .init          = ac97_codec_init,
    .close         = ac97_codec_close,
    .reset         = ac97_codec_reset,
    .available     = NULL,
    .speed_changed = NULL,
    .force_redraw  = NULL,
    .config        = NULL
};

const device_t w83971d_device = {
    .name          = "Winbond W83971D",
    .internal_name = "w83971d",
    .flags         = DEVICE_AC97,
    .local         = AC97_CODEC_W83971D,
    .init          = ac97_codec_init,
    .close         = ac97_codec_close,
    .reset         = ac97_codec_reset,
    .available     = NULL,
    .speed_changed = NULL,
    .force_redraw  = NULL,
    .config        = NULL
};

const device_t wm9701a_device = {
    .name          = "Wolfson WM9701A",
    .internal_name = "wm9701a",
    .flags         = DEVICE_AC97 | DEVICE_AUDIO_IN, /* see ice1232_device */
    .local         = AC97_CODEC_WM9701A,
    .init          = ac97_codec_init,
    .close         = ac97_codec_close,
    .reset         = ac97_codec_reset,
    .available     = NULL,
    .speed_changed = NULL,
    .force_redraw  = NULL,
    .config        = NULL
};

#ifdef USE_SOFTMODEM
const device_t si3036_device = {
    .name          = "Silicon Laboratories Si3036 Modem",
    .internal_name = "si3036",
    .flags         = DEVICE_AC97,
    .local         = AC97_CODEC_SI3036,
    .init          = ac97_codec_init,
    .close         = ac97_codec_close,
    .reset         = ac97_codec_reset,
    .available     = NULL,
    .speed_changed = NULL,
    .force_redraw  = NULL,
    .config        = softmodem_config
};
#endif
