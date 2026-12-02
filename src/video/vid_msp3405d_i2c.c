/* SPDX-License-Identifier: GPL-2.0-or-later
 * 86Box I2C adapter for the MSP 3405D sound processor model.
 */
#include <stddef.h>
#include <stdint.h>
#include <stdbool.h>

#include <86box/86box.h>
#include <86box/i2c.h>
#include <86box/vid_video_input.h>
#include <86box/vid_msp3405d.h>

static uint8_t
msp3405d_i2c_start(void *bus, uint8_t addr, uint8_t read, void *priv)
{
    msp3405d_t *msp = (msp3405d_t *) priv;

    (void) bus;
    (void) addr;
    /* The tuner's sound carrier follows the VM-wide video input. */
    msp3405d_set_input(msp, video_input_mode != VIDEO_INPUT_OFF, video_input_is_pal());
    msp3405d_start(msp, read != 0u);
    return 1;
}

static uint8_t
msp3405d_i2c_read(void *bus, uint8_t addr, void *priv)
{
    (void) bus;
    (void) addr;
    return msp3405d_read((msp3405d_t *) priv);
}

static uint8_t
msp3405d_i2c_write(void *bus, uint8_t addr, uint8_t byte, void *priv)
{
    (void) bus;
    (void) addr;
    return msp3405d_write((msp3405d_t *) priv, byte) ? 1u : 0u;
}

static void
msp3405d_i2c_stop(void *bus, uint8_t addr, void *priv)
{
    (void) bus;
    (void) addr;
    msp3405d_stop((msp3405d_t *) priv);
}

void
msp3405d_i2c_attach(void *i2c_bus, uint8_t addr7, msp3405d_t *msp)
{
    if (!i2c_bus || !msp)
        return;
    i2c_sethandler(i2c_bus, addr7, 1,
                   msp3405d_i2c_start, msp3405d_i2c_read,
                   msp3405d_i2c_write, msp3405d_i2c_stop, msp);
}

void
msp3405d_i2c_detach(void *i2c_bus, uint8_t addr7, msp3405d_t *msp)
{
    if (!i2c_bus || !msp)
        return;
    i2c_removehandler(i2c_bus, addr7, 1,
                      msp3405d_i2c_start, msp3405d_i2c_read,
                      msp3405d_i2c_write, msp3405d_i2c_stop, msp);
}
