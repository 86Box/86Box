/* SPDX-License-Identifier: GPL-2.0-or-later
 * MSP 3405D register model: I2C telegrams of data sheet section 5.2,
 * identification registers, reset, short programming and autodetection.
 */
#undef NDEBUG
#include <assert.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>

#include <86box/vid_msp3405d.h>

/* Byte-level telegrams, as the 86Box I2C bus delivers them. */
static void
tg_write(msp3405d_t *msp, uint8_t sub, uint16_t addr, uint16_t val)
{
    msp3405d_start(msp, false);
    assert(msp3405d_write(msp, sub));
    assert(msp3405d_write(msp, (uint8_t) (addr >> 8)));
    assert(msp3405d_write(msp, (uint8_t) addr));
    assert(msp3405d_write(msp, (uint8_t) (val >> 8)));
    assert(msp3405d_write(msp, (uint8_t) val));
    msp3405d_stop(msp);
}

static void
tg_control(msp3405d_t *msp, uint16_t val)
{
    msp3405d_start(msp, false);
    assert(msp3405d_write(msp, MSP3405D_SUB_CONTROL));
    assert(msp3405d_write(msp, (uint8_t) (val >> 8)));
    assert(msp3405d_write(msp, (uint8_t) val));
    msp3405d_stop(msp);
}

static uint16_t
tg_read(msp3405d_t *msp, uint8_t sub, uint16_t addr)
{
    msp3405d_start(msp, false);
    assert(msp3405d_write(msp, sub));
    assert(msp3405d_write(msp, (uint8_t) (addr >> 8)));
    assert(msp3405d_write(msp, (uint8_t) addr));
    msp3405d_start(msp, true); /* repeated start, no stop */
    const uint8_t hi = msp3405d_read(msp);
    const uint8_t lo = msp3405d_read(msp);
    msp3405d_stop(msp);
    return (uint16_t) ((hi << 8) | lo);
}

static void
test_identification(void)
{
    msp3405d_t msp;
    msp3405d_reset(&msp);

    /* Hardware B3 (02h), revision 04h, product 3405D (05h), ROM 23h. */
    assert(tg_read(&msp, MSP3405D_SUB_RD_DSP, MSP3405D_DSP_VERSION) == 0x0204u);
    assert(tg_read(&msp, MSP3405D_SUB_RD_DSP, MSP3405D_DSP_PRODUCT) == 0x0523u);
    /* Read-only: writes to the identification registers are ignored. */
    tg_write(&msp, MSP3405D_SUB_WR_DSP, MSP3405D_DSP_PRODUCT, 0x0f22u);
    assert(tg_read(&msp, MSP3405D_SUB_RD_DSP, MSP3405D_DSP_PRODUCT) == 0x0523u);
    /* Stereo detection: mono; NICAM registers are 0 on the 3405D. */
    assert(tg_read(&msp, MSP3405D_SUB_RD_DSP, MSP3405D_DSP_STEREO_DET) == 0x0000u);
    assert(tg_read(&msp, MSP3405D_SUB_RD_DEM, MSP3405D_DEM_C_AD_BITS) == 0x0000u);
    assert(tg_read(&msp, MSP3405D_SUB_RD_DEM, 0x0057u) == 0x0000u);
    printf("test_identification: PASSED\n");
}

static void
test_dsp_registers(void)
{
    msp3405d_t msp;
    msp3405d_reset(&msp);

    /* Table 7-1 reset values. */
    assert(tg_read(&msp, MSP3405D_SUB_RD_DSP, MSP3405D_DSP_VOLUME) == 0x0000u); /* MUTE */
    assert(tg_read(&msp, MSP3405D_SUB_RD_DSP, 0x0012u) == 0x1000u);
    assert(tg_read(&msp, MSP3405D_SUB_RD_DSP, 0x0016u) == 0x1000u);

    /* Data sheet example <80 12 00 08 01 20>: loudspeaker source NICAM,
     * matrix STEREO. All DSP write registers read back. */
    tg_write(&msp, MSP3405D_SUB_WR_DSP, 0x0008u, 0x0120u);
    tg_write(&msp, MSP3405D_SUB_WR_DSP, MSP3405D_DSP_VOLUME, 0x7300u);
    tg_write(&msp, MSP3405D_SUB_WR_DSP, 0x000eu, 0x2401u);
    assert(tg_read(&msp, MSP3405D_SUB_RD_DSP, 0x0008u) == 0x0120u);
    assert(tg_read(&msp, MSP3405D_SUB_RD_DSP, MSP3405D_DSP_VOLUME) == 0x7300u);
    assert(tg_read(&msp, MSP3405D_SUB_RD_DSP, 0x000eu) == 0x2401u);

    /* Reads past the two data bytes float high. */
    msp3405d_start(&msp, false);
    assert(msp3405d_write(&msp, MSP3405D_SUB_RD_DSP));
    assert(msp3405d_write(&msp, 0x00u));
    assert(msp3405d_write(&msp, 0x08u));
    msp3405d_start(&msp, true);
    assert(msp3405d_read(&msp) == 0x01u);
    assert(msp3405d_read(&msp) == 0x20u);
    assert(msp3405d_read(&msp) == 0xffu);
    msp3405d_stop(&msp);

    /* A read with no register addressed returns FFFFh. */
    msp3405d_start(&msp, true);
    assert(msp3405d_read(&msp) == 0xffu);
    assert(msp3405d_read(&msp) == 0xffu);
    msp3405d_stop(&msp);

    /* Writes are not accepted during a read transfer. */
    msp3405d_start(&msp, true);
    assert(!msp3405d_write(&msp, 0x12u));
    msp3405d_stop(&msp);
    printf("test_dsp_registers: PASSED\n");
}

static void
test_reset(void)
{
    msp3405d_t msp;
    msp3405d_reset(&msp);

    tg_write(&msp, MSP3405D_SUB_WR_DSP, MSP3405D_DSP_VOLUME, 0x7300u);
    tg_write(&msp, MSP3405D_SUB_WR_DEM, 0x00bbu, 0x0d0u);

    /* <80 00 80 00>: reset; registers return to their reset values. */
    tg_control(&msp, 0x8000u);
    assert(msp3405d_in_reset(&msp));
    assert(tg_read(&msp, MSP3405D_SUB_RD_DSP, MSP3405D_DSP_VOLUME) == 0x0000u);
    assert(msp.dem[0x00bb] == 0u);
    /* Held in reset: register writes are dropped, identification reads. */
    tg_write(&msp, MSP3405D_SUB_WR_DSP, MSP3405D_DSP_VOLUME, 0x7300u);
    assert(tg_read(&msp, MSP3405D_SUB_RD_DSP, MSP3405D_DSP_VOLUME) == 0x0000u);
    assert(tg_read(&msp, MSP3405D_SUB_RD_DSP, MSP3405D_DSP_PRODUCT) == 0x0523u);

    /* <80 00 00 00>: clear reset. */
    tg_control(&msp, 0x0000u);
    assert(!msp3405d_in_reset(&msp));
    tg_write(&msp, MSP3405D_SUB_WR_DSP, MSP3405D_DSP_VOLUME, 0x7300u);
    assert(tg_read(&msp, MSP3405D_SUB_RD_DSP, MSP3405D_DSP_VOLUME) == 0x7300u);

    /* The TEST subaddress is acknowledged and has no effect. */
    msp3405d_start(&msp, false);
    assert(msp3405d_write(&msp, MSP3405D_SUB_TEST));
    assert(msp3405d_write(&msp, 0x12u));
    assert(msp3405d_write(&msp, 0x34u));
    msp3405d_stop(&msp);
    assert(!msp3405d_in_reset(&msp));
    assert(tg_read(&msp, MSP3405D_SUB_RD_DSP, MSP3405D_DSP_VOLUME) == 0x7300u);
    printf("test_reset: PASSED\n");
}

static void
test_demodulator(void)
{
    msp3405d_t msp;
    msp3405d_reset(&msp);

    /* Demodulator write registers keep 12 significant bits and are not
     * readable through RD_DEM. */
    tg_write(&msp, MSP3405D_SUB_WR_DEM, 0x0083u, 0xf3c0u);
    assert(msp.dem[0x0083] == 0x03c0u);
    assert(tg_read(&msp, MSP3405D_SUB_RD_DEM, 0x0083u) == 0x0000u);
    assert(tg_read(&msp, MSP3405D_SUB_RD_DEM, MSP3405D_DEM_AGC_GAIN) == 0x0014u);

    /* No carrier: autodetect finds nothing. */
    msp3405d_set_input(&msp, false, false);
    tg_write(&msp, MSP3405D_SUB_WR_DEM, MSP3405D_DEM_STANDARD, 0x0001u);
    assert(tg_read(&msp, MSP3405D_SUB_RD_DEM, MSP3405D_DEM_AUTODET) == 0x0000u);

    /* NTSC input: M Dual-FM, identification mode M. */
    msp3405d_set_input(&msp, true, false);
    tg_write(&msp, MSP3405D_SUB_WR_DEM, MSP3405D_DEM_STANDARD, 0x0001u);
    assert(tg_read(&msp, MSP3405D_SUB_RD_DEM, MSP3405D_DEM_AUTODET) == 0x0002u);
    assert(tg_read(&msp, MSP3405D_SUB_RD_DSP, MSP3405D_DSP_IDENT_MODE) == 0x0001u);

    /* PAL input: B/G Dual-FM, identification mode B/G. */
    msp3405d_set_input(&msp, true, true);
    tg_write(&msp, MSP3405D_SUB_WR_DEM, MSP3405D_DEM_STANDARD, 0x0001u);
    assert(tg_read(&msp, MSP3405D_SUB_RD_DEM, MSP3405D_DEM_AUTODET) == 0x0003u);
    assert(tg_read(&msp, MSP3405D_SUB_RD_DSP, MSP3405D_DSP_IDENT_MODE) == 0x0000u);

    /* Direct short programming sets the identification mode too and leaves
     * the last autodetect result alone. */
    tg_write(&msp, MSP3405D_SUB_WR_DEM, MSP3405D_DEM_STANDARD, 0x0002u);
    assert(msp.dem[MSP3405D_DEM_STANDARD] == 0x0002u);
    assert(tg_read(&msp, MSP3405D_SUB_RD_DSP, MSP3405D_DSP_IDENT_MODE) == 0x0001u);
    assert(tg_read(&msp, MSP3405D_SUB_RD_DEM, MSP3405D_DEM_AUTODET) == 0x0003u);
    printf("test_demodulator: PASSED\n");
}

int
main(void)
{
    test_identification();
    test_dsp_registers();
    test_reset();
    test_demodulator();
    return 0;
}
