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
 * return values for a B3 part. No audio is produced: the board's audio
 * path is analogue and the VM-wide video input carries no sound, so a
 * present video signal only stands in for a detected FM mono carrier.
 */
#include <stddef.h>
#include <stdint.h>
#include <stdbool.h>
#include <string.h>

#include <86box/vid_msp3405d.h>

#define CONTROL_RESET 0x8000u

/* Short-programming codes (table 6-3) and autodetect results (table 6-13). */
#define STD_AUTODETECT 0x0001u
#define STD_M_DUAL_FM  0x0002u
#define STD_BG_DUAL_FM 0x0003u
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
    const bool carrier = msp->carrier;
    const bool pal     = msp->pal;

    memset(msp, 0, sizeof(*msp));
    msp->carrier = carrier;
    msp->pal     = pal;
    msp3405d_reset_regs(msp);
}

void
msp3405d_set_input(msp3405d_t *msp, bool carrier, bool pal)
{
    msp->carrier = carrier;
    msp->pal     = pal;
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
         * no stereo pilot from the host source). */
        if (!msp->carrier)
            code = 0x0000u;
        else
            code = msp->pal ? STD_BG_DUAL_FM : STD_M_DUAL_FM;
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
            /* ID level near zero: mono. */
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
