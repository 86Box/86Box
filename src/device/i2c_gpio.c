/*
 * 86Box    A hypervisor and IBM PC system emulator that specializes in
 *          running old operating systems and software designed for IBM
 *          PC systems and compatibles from 1981 through fairly recent
 *          system designs based on the PCI bus.
 *
 *          This file is part of the 86Box distribution.
 *
 *          Emulation of a GPIO-based I2C host controller.
 *
 * Authors: RichardG, <richardg867@gmail.com>
 *
 *          Copyright 2020 RichardG.
 */
#include <stdarg.h>
#include <stdio.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#define HAVE_STDARG_H
#include <wchar.h>
#include <86box/86box.h>
#include <86box/i2c.h>

typedef struct i2c_gpio_t {
    char   *bus_name;
    void   *i2c;
    uint8_t prev_scl;
    uint8_t prev_sda;
    uint8_t slave_sda;
    uint8_t started;
    uint8_t slave_addr_received;
    uint8_t slave_addr;
    uint8_t slave_read;
    uint8_t pos;
    uint8_t byte;
    uint8_t ack; /* SDA as the slave will drive it for the 9th clock (0 = ACK) */
} i2c_gpio_t;

#ifdef ENABLE_I2C_GPIO_LOG
int i2c_gpio_do_log = ENABLE_I2C_GPIO_LOG;

static void
i2c_gpio_log(int level, const char *fmt, ...)
{
    va_list ap;

    if (i2c_gpio_do_log >= level) {
        va_start(ap, fmt);
        pclog_ex(fmt, ap);
        va_end(ap);
    }
}
#else
#    define i2c_gpio_log(fmt, ...)
#endif

void *
i2c_gpio_init(char *bus_name)
{
    i2c_gpio_t *dev = (i2c_gpio_t *) calloc(1, sizeof(i2c_gpio_t));

    i2c_gpio_log(1, "I2C GPIO %s: init()\n", bus_name);

    dev->bus_name = bus_name;
    dev->i2c      = i2c_addbus(dev->bus_name);
    dev->prev_scl = dev->prev_sda = dev->slave_sda = dev->ack = 1;
    dev->slave_addr                                = 0xff;

    return dev;
}

void
i2c_gpio_close(void *dev_handle)
{
    i2c_gpio_t *dev = (i2c_gpio_t *) dev_handle;

    i2c_gpio_log(1, "I2C GPIO %s: close()\n", dev->bus_name);

    i2c_removebus(dev->i2c);

    free(dev);
}

void
i2c_gpio_set(void *dev_handle, uint8_t scl, uint8_t sda)
{
    i2c_gpio_t *dev = (i2c_gpio_t *) dev_handle;

    i2c_gpio_log(3, "I2C GPIO %s: write scl=%d->%d sda=%d->%d read=%d\n", dev->bus_name, dev->prev_scl, scl, dev->prev_sda, sda, dev->slave_read);

    if (dev->prev_scl && scl) {
        if (dev->prev_sda && !sda) {
            i2c_gpio_log(2, "I2C GPIO %s: Start condition\n", dev->bus_name);
            dev->started    = 1;
            dev->pos        = 0;
            dev->slave_addr = 0xff;
            dev->slave_read = 2; /* start with address transfer */
            dev->slave_sda  = 1;
            dev->ack        = 1;
        } else if (!dev->prev_sda && sda) {
            i2c_gpio_log(2, "I2C GPIO %s: Stop condition\n", dev->bus_name);
            dev->started = 0;
            if (dev->slave_addr != 0xff)
                i2c_stop(dev->i2c, dev->slave_addr);
            dev->slave_addr = 0xff;
            dev->slave_sda  = 1;
            dev->ack        = 1;
        }
    } else if (!dev->prev_scl && scl && dev->started) {
        if (dev->pos++ < 8) {
            if ((dev->slave_read == 0) || (dev->slave_read == 2)) {
                dev->byte <<= 1;
                dev->byte |= sda;
            }

            i2c_gpio_log(2, "I2C GPIO %s: Bit %d = %d\n", dev->bus_name, 8 - dev->pos, (dev->slave_read == 1) ? dev->slave_sda : sda);
        }

        if (dev->pos == 8) {
            i2c_gpio_log(2, "I2C GPIO %s: Byte = %02X\n", dev->bus_name, dev->byte);

            /* (N)ACKing here instead of at the 9th bit may sound odd, but is required by the Matrox Mystique Windows drivers.
               The (N)ACK is known here, but it changes SDA only when SCL falls (below), so a master that reads back the
               last bit it sends doesn't find it pulled low, and one that looks for the ACK before it raises SCL for the
               9th clock still finds it. */
            dev->ack = 1;
            switch (dev->slave_read) {
                case 2: /* address transfer */
                    dev->slave_addr = dev->byte >> 1;
                    dev->slave_read = dev->byte & 1;

                    /* slave ACKs? */
                    dev->ack = !i2c_start(dev->i2c, dev->slave_addr, dev->slave_read);
                    i2c_gpio_log(2, "I2C GPIO %s: Slave %02X %s %sACK\n", dev->bus_name, dev->slave_addr, dev->slave_read ? "read" : "write", dev->ack ? "N" : "");

                    if (!dev->ack && dev->slave_read) /* read first byte on an ACKed read transfer */
                        dev->byte = i2c_read(dev->i2c, dev->slave_addr);

                    if (dev->ack)
                        dev->slave_read = 0x83; /* NACKed address: transition to idle (3) after 9th clock */
                    else
                        dev->slave_read |= 0x80; /* slave_read was overwritten; stop the master ACK read logic from running at the 9th bit if we're reading */
                    break;

                case 0: /* write transfer */
                    dev->ack = !i2c_write(dev->i2c, dev->slave_addr, dev->byte);
                    i2c_gpio_log(2, "I2C GPIO %s: Write %02X %sACK\n", dev->bus_name, dev->byte, dev->ack ? "N" : "");
                    break;
                
                default:
                    break;
            }
        } else if (dev->pos == 9) {
            switch (dev->slave_read) {
                case 1:       /* read transfer (unless we're in an address transfer) */
                    if (!sda) /* master ACKs? */
                        dev->byte = i2c_read(dev->i2c, dev->slave_addr);
                    else
                        dev->slave_read = 3; /* master NACKs: release bus so master can STOP */
                    i2c_gpio_log(2, "I2C GPIO %s: Read %02X %sACK\n", dev->bus_name, dev->byte, sda ? "N" : "");
                    break;

                default:
                    dev->slave_read &= 0x7f; /* if we're in an address transfer, clear it */
            }
            dev->pos = 0; /* start over */
        }
    } else if (dev->prev_scl && !scl) {
        if (dev->started && (dev->slave_read == 1) && (dev->pos < 8)) {
            /* Place each read bit on SDA on SCL's falling edge so it is valid both
               before SCL rises (e.g. Cirrus PXI2C.DLL) and while SCL is high. */
            dev->slave_sda = !!(dev->byte & 0x80);
            dev->byte <<= 1;
        } else if ((dev->pos != 8) || (dev->slave_read == 1)) {
            /* Release SDA after the 8th read bit so the master can ACK/NACK, and
               between bytes. */
            dev->slave_sda = 1;
        } else {
            dev->slave_sda = dev->ack; /* the 9th clock's (N)ACK, worked out at the 8th */
        }
    }

    dev->prev_scl = scl;
    dev->prev_sda = sda;
}

uint8_t
i2c_gpio_get_scl(void *dev_handle)
{
    const i2c_gpio_t *dev = (i2c_gpio_t *) dev_handle;

    return dev->prev_scl;
}

uint8_t
i2c_gpio_get_sda(void *dev_handle)
{
    const i2c_gpio_t *dev = (i2c_gpio_t *) dev_handle;

    i2c_gpio_log(3, "I2C GPIO %s: read myscl=%d mysda=%d slavesda=%d\n", dev->bus_name, dev->prev_scl, dev->prev_sda, dev->slave_sda);
    return dev->prev_sda && dev->slave_sda;
}

void *
i2c_gpio_get_bus(void *dev_handle)
{
    i2c_gpio_t *dev = (i2c_gpio_t *) dev_handle;
    return dev->i2c;
}
