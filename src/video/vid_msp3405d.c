/* SPDX-License-Identifier: GPL-2.0-or-later
 * Micronas MSP 3405D multistandard sound processor, register model.
 *
 * Implements the I2C protocol of the MSP 34x5D data sheet (section 5):
 *   <80 00 hi lo>             CONTROL (bit 15 = software reset)
 *   <80 10 aa aa dd dd>       write demodulator register
 *   <80 12 aa aa dd dd>       write DSP register
 *   <80 11 aa aa <81 dd dd>   read demodulator register
 *   <80 13 aa aa <81 dd dd>   read DSP register
 * Register state is stored and the identification and status registers
 * return values for a B3 part. A present video signal stands in for a
 * detected FM mono carrier.
 *
 * Audio: msp3405d_render() runs the source's audio through the SCART1
 * output path (section 7.3: source select, channel matrix, SCART prescale,
 * SCART1 volume), the output the 3dfx 3500 TV drivers program for the
 * board's audio out. The source is taken as a 1 Vrms line signal on a
 * SCART input (2 Vrms = digital full scale), and the output's 2 Vrms as
 * full scale of the sound card's line in.
 */
#include <stddef.h>
#include <stdint.h>
#include <stdbool.h>
#include <string.h>
#include <math.h>

#include <86box/vid_msp3405d.h>

#define CONTROL_RESET 0x8000u

/* Short-programming codes (table 6-3) and autodetect results (table 6-13). */
#define STD_AUTODETECT 0x0001u
#define STD_M_DUAL_FM  0x0002u
#define STD_BG_DUAL_FM 0x0003u
#define STD_L_NICAM_AM 0x0009u
#define STD_I_NICAM_FM 0x000au
#define STD_LAST       0x000bu

/* Identification mode (DSP 0015h low byte). */
#define IDENT_BG 0x00u
#define IDENT_M  0x01u

static void
msp3405d_reset_regs(msp3405d_t *msp)
{
    memset(msp->dem, 0, sizeof(msp->dem));
    memset(msp->dsp, 0, sizeof(msp->dsp));
    /* Table 7-1 reset values; everything else resets to zero (volume MUTE,
     * balance 100 %/100 %, sources FM/AM, matrices SOUNDA, deemphasis 50 us,
     * identification mode B/G). */
    msp->dsp[0x12] = 0x1000u; /* prescale I2S2: 0 dB */
    msp->dsp[0x16] = 0x1000u; /* prescale I2S1: 0 dB */
    msp->autodetect = 0x0000u;
}

void
msp3405d_reset(msp3405d_t *msp)
{
    const bool carrier  = msp->carrier;
    const uint8_t sound_if = msp->sound_if;
    const bool attached = msp->audio_attached;
    bool     (*input_enabled)(void *) = msp->input_enabled;
    void      *input_priv             = msp->input_priv;
    struct fm_radio_receiver_t *(*radio)(void *) = msp->radio;
    const bool radio_carrier = msp->radio_carrier;
    const bool radio_stereo  = msp->radio_stereo;
    struct video_input_consumer_t *source = msp->source;

    memset(msp, 0, sizeof(*msp));
    msp->carrier        = carrier;
    msp->sound_if       = sound_if;
    msp->audio_attached = attached;
    msp->input_enabled  = input_enabled;
    msp->input_priv     = input_priv;
    msp->radio          = radio;
    msp->radio_carrier  = radio_carrier;
    msp->radio_stereo   = radio_stereo;
    msp->source         = source;
    msp3405d_reset_regs(msp);
}

/* SCART1 volume (DSP 0007h), Q16. Linear mode (bit 0 = 0): high byte
 * 40h = 0 dB, 7Fh = +6 dB, 00h = off. Logarithmic mode (1): high byte 73h =
 * 0 dB in 1 dB steps (7Fh = +12 dB) plus bits 7:5 in 1/8 dB, below 01h =
 * mute. 3dfxV3TV.sys also sets bits 1 and 3 (7303h in FM radio mode); they
 * do not change the scale. */
static uint32_t
msp_scart1_volume(uint16_t reg)
{
    const unsigned high = reg >> 8;
    if (!(reg & 0x01u))
        return (uint32_t) high << 10; /* high / 40h, Q16 */
    if (high < 0x01u)
        return 0;
    /* 10^(dB/20) for dB = (high - 73h) + ((reg >> 5) & 7) / 8. */
    const int eighths = ((int) high - 0x73) * 8 + (int) ((reg >> 5) & 7u);
    return (uint32_t) (pow(10.0, eighths / 160.0) * 65536.0 + 0.5);
}

void
msp3405d_render(const msp3405d_t *msp, int16_t *samples, unsigned frames)
{
    const uint16_t source = msp->dsp[0x0a];
    const unsigned src    = source >> 8;
    const unsigned matrix = (source >> 4) & 3u;
    /* The SCART inputs go through the SCART prescale (0Dh high byte, 19h =
     * 0 dB); the demodulator paths (FM/AM, NICAM) carry the same audio here
     * at line level. The I2S inputs have nothing connected. */
    uint64_t gain = msp_scart1_volume(msp->dsp[0x07]) / 2u; /* 1 Vrms source */
    if (src == 0x02u)
        gain = gain * (msp->dsp[0x0d] >> 8) / 0x19u;
    else if (src == 0x05u || src == 0x06u)
        gain = 0;
    if (msp3405d_in_reset(msp))
        gain = 0;

    for (unsigned i = 0; i < frames; ++i) {
        int32_t l = samples[2u * i];
        int32_t r = samples[2u * i + 1u];
        switch (matrix) {
            case 0u: /* SOUNDA / left */
                r = l;
                break;
            case 1u: /* SOUNDB / right */
                l = r;
                break;
            case 3u: /* MONO */
                l = r = (l + r) / 2;
                break;
            default: /* STEREO */
                break;
        }
        int64_t ol = ((int64_t) l * (int64_t) gain) >> 16;
        int64_t orr = ((int64_t) r * (int64_t) gain) >> 16;
        samples[2u * i]      = (int16_t) (ol > 32767 ? 32767 : ol < -32768 ? -32768 : ol);
        samples[2u * i + 1u] = (int16_t) (orr > 32767 ? 32767 : orr < -32768 ? -32768 : orr);
    }
}

void
msp3405d_set_input(msp3405d_t *msp, bool carrier, msp3405d_sound_if_t sound_if)
{
    msp->carrier  = carrier;
    msp->sound_if = (uint8_t) sound_if;
}

void
msp3405d_set_radio(msp3405d_t *msp, bool carrier, bool stereo)
{
    msp->radio_carrier = carrier;
    msp->radio_stereo  = carrier && stereo;
}

bool
msp3405d_in_reset(const msp3405d_t *msp)
{
    return (msp->control & CONTROL_RESET) != 0u;
}

static void
msp3405d_short_program(msp3405d_t *msp, uint16_t code)
{
    if (code == STD_AUTODETECT) {
        /* Detection takes under 0.5 s on the chip; the result is ready at
         * once here. Only the FM mono carrier is found (no NICAM on 3405D,
         * no stereo pilot from the host source). A 6.5 MHz carrier reads
         * as L-AM (table 6-13); for D/K the driver decides by the video
         * standard. On the MSP 3405D the NICAM standards are FM/AM mono. */
        static const uint16_t detected[] = {
            [MSP3405D_SIF_4_5] = STD_M_DUAL_FM,
            [MSP3405D_SIF_5_5] = STD_BG_DUAL_FM,
            [MSP3405D_SIF_6_0] = STD_I_NICAM_FM,
            [MSP3405D_SIF_6_5] = STD_L_NICAM_AM
        };

        /* Autodetection does not find FM radio (10.7 MHz); drivers program
         * standard 0040h for it. */
        if (!msp->carrier || msp->sound_if > MSP3405D_SIF_6_5)
            code = 0x0000u;
        else
            code = detected[msp->sound_if];
        msp->autodetect = code;
    } else if ((code & 0x00ffu) == MSP3405D_STD_FM_RADIO) {
        msp->autodetect = code;
    }

    msp->dem[MSP3405D_DEM_STANDARD] = code;
    /* Short programming and autodetection reset and set the identification
     * mode (sections 6.4.1 and 6.6.1). */
    if (code >= STD_M_DUAL_FM && code <= STD_LAST)
        msp->dsp[MSP3405D_DSP_IDENT_MODE] = (msp->dsp[MSP3405D_DSP_IDENT_MODE] & 0xff00u) |
                                            (code == STD_M_DUAL_FM ? IDENT_M : IDENT_BG);
}

void
msp3405d_write_dem(msp3405d_t *msp, uint16_t addr, uint16_t val)
{
    if (msp3405d_in_reset(msp))
        return;
    if (addr == MSP3405D_DEM_STANDARD) {
        msp3405d_short_program(msp, val);
        return;
    }
    /* Demodulator data have 8 or 12 significant bits. FIR1/FIR2 take a
     * stream of coefficient writes; only the last is kept. */
    if (addr < MSP3405D_DEM_REGS)
        msp->dem[addr] = val & 0x0fffu;
}

void
msp3405d_write_dsp(msp3405d_t *msp, uint16_t addr, uint16_t val)
{
    if (msp3405d_in_reset(msp))
        return;
    if (addr < MSP3405D_DSP_REGS && (addr < MSP3405D_DSP_STEREO_DET || addr > MSP3405D_DSP_PRODUCT))
        msp->dsp[addr] = val;
}

uint16_t
msp3405d_read_dem(const msp3405d_t *msp, uint16_t addr)
{
    switch (addr) {
        case MSP3405D_DEM_AUTODET:
            return msp->autodetect;
        case MSP3405D_DEM_STATUS:
            /* Bit 6: stereo, bit 8: bilingual (Linux msp3400). The only
             * stereo here is an FM radio station's pilot; 3dfxV3TV.sys
             * polls this bit after tuning to tell a station is there. */
            return msp->radio_stereo ? 0x0040u : 0x0000u;
        case MSP3405D_DEM_AGC_GAIN:
            return 0x0014u; /* reset value */
        case MSP3405D_DEM_PLL_CAPS:
            return 0x0056u; /* reset value */
        default:
            /* C_AD_BITS, ADD_BITS, CIB_BITS, ERROR_RATE, CONC_CT and
             * FAWCT_IST are NICAM registers: always 0 on the MSP 3405D.
             * Demodulator write registers are not readable. */
            return 0x0000u;
    }
}

uint16_t
msp3405d_read_dsp(const msp3405d_t *msp, uint16_t addr)
{
    switch (addr) {
        case MSP3405D_DSP_STEREO_DET:
            /* FM radio: the pilot's level, high byte (7Fh: full). Otherwise
             * the ID level near zero: mono. */
            if (msp->dem[MSP3405D_DEM_STANDARD] == MSP3405D_STD_FM_RADIO && msp->radio_stereo)
                return 0x7f00u;
            return 0x0000u;
        case 0x0019u: /* quasi-peak left */
        case 0x001au: /* quasi-peak right */
        case 0x001bu: /* DC level FM1 */
        case 0x001cu: /* DC level FM2 */
            return 0x0000u;
        case MSP3405D_DSP_VERSION:
            return MSP3405D_VERSION_CODE;
        case MSP3405D_DSP_PRODUCT:
            return MSP3405D_PRODUCT_CODE;
        default:
            /* All DSP write registers are readable. */
            return addr < MSP3405D_DSP_REGS ? msp->dsp[addr] : 0x0000u;
    }
}

void
msp3405d_start(msp3405d_t *msp, bool read)
{
    if (read) {
        /* Repeated start after <daw 11/13 aa aa>: latch the addressed word. */
        msp->reading = true;
        if (msp->subaddress == MSP3405D_SUB_RD_DEM && msp->byte_index >= 3u)
            msp->read_word = msp3405d_read_dem(msp, msp->read_addr);
        else if (msp->subaddress == MSP3405D_SUB_RD_DSP && msp->byte_index >= 3u)
            msp->read_word = msp3405d_read_dsp(msp, msp->read_addr);
        else
            msp->read_word = 0xffffu;
        msp->byte_index = 0u;
        return;
    }
    msp->reading    = false;
    msp->byte_index = 0u;
}

static void
msp3405d_control(msp3405d_t *msp, uint16_t val)
{
    /* RESET resets every device with this address; the part stays inactive
     * until the bit is cleared again (section 5.2.4 example). */
    if (val & CONTROL_RESET) {
        msp3405d_reset_regs(msp);
        msp->control = CONTROL_RESET;
    } else
        msp->control = 0x0000u;
}

bool
msp3405d_write(msp3405d_t *msp, uint8_t byte)
{
    if (msp->reading)
        return false;

    if (msp->byte_index == 0u) {
        msp->subaddress = byte;
        msp->byte_index = 1u;
        return true;
    }

    const uint8_t pos = msp->byte_index;
    if (pos <= 4u)
        msp->data[pos - 1u] = byte;
    if (msp->byte_index < 0xffu)
        msp->byte_index++;

    switch (msp->subaddress) {
        case MSP3405D_SUB_CONTROL:
            if (pos == 2u)
                msp3405d_control(msp, (uint16_t) ((msp->data[0] << 8) | msp->data[1]));
            break;

        case MSP3405D_SUB_TEST:
            /* Internal use only: accepted and ignored. */
            break;

        case MSP3405D_SUB_WR_DEM:
        case MSP3405D_SUB_WR_DSP:
            if (pos == 4u) {
                const uint16_t addr = (uint16_t) ((msp->data[0] << 8) | msp->data[1]);
                const uint16_t val  = (uint16_t) ((msp->data[2] << 8) | msp->data[3]);
                if (msp->subaddress == MSP3405D_SUB_WR_DEM)
                    msp3405d_write_dem(msp, addr, val);
                else
                    msp3405d_write_dsp(msp, addr, val);
            }
            break;

        case MSP3405D_SUB_RD_DEM:
        case MSP3405D_SUB_RD_DSP:
            if (pos == 2u)
                msp->read_addr = (uint16_t) ((msp->data[0] << 8) | msp->data[1]);
            break;

        default:
            break;
    }
    return true;
}

uint8_t
msp3405d_read(msp3405d_t *msp)
{
    if (!msp->reading)
        return 0xffu;

    uint8_t val;
    switch (msp->byte_index) {
        case 0u:
            val = (uint8_t) (msp->read_word >> 8);
            break;
        case 1u:
            val = (uint8_t) msp->read_word;
            break;
        default:
            val = 0xffu;
            break;
    }
    if (msp->byte_index < 0xffu)
        msp->byte_index++;
    return val;
}

void
msp3405d_stop(msp3405d_t *msp)
{
    msp->reading    = false;
    msp->byte_index = 0u;
}
