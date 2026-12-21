/* SPDX-License-Identifier: GPL-2.0-or-later
 * Exercise the real ISA/SMBus register paths, including secondary LM75s.
 * No storage DLL, audio worker or active emulator is needed.
 */
#include <stdio.h>
#include <stdint.h>
#include <stdlib.h>
#include <86box/86box.h>
#include <86box/device.h>
#include <86box/io.h>
#include <86box/timer.h>
#include <86box/i2c.h>
#include <86box/hwm.h>
#include "cpu.h"

#define CHECK(x) do { if (!(x)) { fprintf(stderr, "%d: %s\n", __LINE__, #x); exit(1); } } while (0)

CPU *cpu_s;
uint64_t tsc, TIMER_USEC;
int machine;
static void *sensors[2];

const char *machine_get_nvr_name_ex(int m) { (void)m; return "test"; }
FILE *nvr_fopen(char *path, char *mode) { (void)path; (void)mode; return NULL; }
void resetx86(void) { abort(); }
void pc_reset_hard(void) { abort(); }
void timer_enable(pc_timer_t *timer) { (void)timer; abort(); }
void timer_add(pc_timer_t *timer, void (*callback)(void *), void *priv, int start)
{
    (void)timer; (void)callback; (void)priv;
    CHECK(!start);
}

void *
device_add_inst_params(const device_t *dev, int inst, void *params)
{
    CHECK(dev == &lm75_w83781d_device && inst >= 1 && inst <= 2);
    device_t copy = *dev;
    copy.local = (uintptr_t)params;
    return sensors[inst - 1] = copy.init(&copy);
}

#define IO_STUB(name) \
    void name(uint16_t base, uint16_t size, \
              uint8_t (*inb)(uint16_t, void *), uint16_t (*inw)(uint16_t, void *), \
              uint32_t (*inl)(uint16_t, void *), void (*outb)(uint16_t, uint8_t, void *), \
              void (*outw)(uint16_t, uint16_t, void *), void (*outl)(uint16_t, uint32_t, void *), void *priv) \
    { \
        CHECK(base == 0x290 && size == 8 && priv); \
        CHECK(inb == lm78_isa_read && outb == lm78_isa_write); \
        CHECK(!inw && !inl && !outw && !outl); \
    }
IO_STUB(io_sethandler)
IO_STUB(io_removehandler)

static void
close_chip(const device_t *info, void *dev)
{
    info->close(dev);
    for (unsigned i = 0; i < 2; ++i)
        lm75_w83781d_device.close(sensors[i]);
    i2c_removebus(i2c_smbus);
    i2c_smbus = NULL;
}

static void
isa_write(void *dev, uint8_t reg, uint8_t val)
{
    lm78_isa_write(0x295, reg, dev);
    lm78_isa_write(0x296, val, dev);
}

static uint8_t
isa_read(void *dev, uint8_t reg)
{
    lm78_isa_write(0x295, reg, dev);
    return lm78_isa_read(0x296, dev);
}

static void
smb_write(uint8_t reg, uint8_t val)
{
    CHECK(i2c_start(i2c_smbus, 0x2d, 0));
    CHECK(i2c_write(i2c_smbus, 0x2d, reg));
    CHECK(i2c_write(i2c_smbus, 0x2d, val));
    i2c_stop(i2c_smbus, 0x2d);
}

static unsigned
smb_read(uint8_t reg, int word)
{
    CHECK(i2c_start(i2c_smbus, 0x2d, 0));
    CHECK(i2c_write(i2c_smbus, 0x2d, reg));
    CHECK(i2c_start(i2c_smbus, 0x2d, 1));
    unsigned val = i2c_read(i2c_smbus, 0x2d);
    if (word)
        val = (val << 8) | i2c_read(i2c_smbus, 0x2d);
    i2c_stop(i2c_smbus, 0x2d);
    return val;
}

int
main(void)
{
    uint16_t rpm[] = { 4500, 3000, 5400 };
    uint8_t duty[3] = {0};
    CHECK(!hwm_fan_update(7, 61, rpm, duty));

    i2c_smbus = i2c_addbus("W83782D");
    void *dev = w83782d_device.init(&w83782d_device);
    lm78_fan_wiring(dev, 1, HWM_FAN_CASE, HWM_FAN_PSU, HWM_FAN_CPU);
    CHECK(isa_read(dev, 0x5b) == 255 && isa_read(dev, 0x5a) == 255);
    CHECK(isa_read(dev, 0x5c) == 0x11);
    CHECK(!hwm_fan_update(7, 61, rpm, duty));
    CHECK(isa_read(dev, 0x28) == 125 && isa_read(dev, 0x29) == 225);
    CHECK(isa_read(dev, 0x2a) == 150 && isa_read(dev, 0x6a) == 150);
    isa_write(dev, 0x5d, 0x80);
    CHECK(isa_read(dev, 0x2a) == 9);
    isa_write(dev, 0x4e, 1);
    CHECK(isa_read(dev, 0x50) == 61);
    isa_write(dev, 0x5b, 0);
    CHECK(!hwm_fan_update(7, 61, rpm, duty));
    isa_write(dev, 0x4e, 4);
    CHECK(isa_read(dev, 0x5c) == 0x11);
    isa_write(dev, 0x5c, 0xff);
    CHECK(isa_read(dev, 0x5c) == 0x77);
    isa_write(dev, 0x5b, 0);
    isa_write(dev, 0x4e, 0);
    CHECK(isa_read(dev, 0x5c) == 0x11 && isa_read(dev, 0x5b) == 255);
    CHECK(!hwm_fan_update(7, 61, rpm, duty));
    isa_write(dev, 0x5b, 255);
    CHECK(hwm_fan_update(7, 61, rpm, duty) == 1 && duty[0] == 255);
    smb_write(0x5b, 0);
    rpm[0] = 0;
    CHECK(hwm_fan_update(7, 61, rpm, duty) == 1 && duty[0] == 0);
    CHECK(isa_read(dev, 0x2a) == 255);
    rpm[0] = 4500;
    isa_write(dev, 0x5a, 83);
    isa_write(dev, 0x5c, 0x19);
    CHECK(hwm_fan_update(7, 61, rpm, duty) == 1);
    isa_write(dev, 0x4d, 0x05);
    CHECK(hwm_fan_update(7, 61, rpm, duty) == 5 && duty[2] == 83);
    CHECK(isa_read(dev, 0x2a) == 255);
    isa_write(dev, 0x4d, 0x15);
    CHECK(hwm_fan_update(7, 61, rpm, duty) == 1);
    isa_write(dev, 0x40, 0x80);
    CHECK(!hwm_fan_update(7, 61, rpm, duty));
    CHECK(isa_read(dev, 0x5b) == 255);
    CHECK(!hwm_fan_update(0, 0, NULL, NULL));
    CHECK(hwm_values.temperatures[1] == 30 && hwm_values.fans[2] == 3000);
    close_chip(&w83782d_device, dev);

    /* BP6 CPU2 and the spare header are disconnected. The case PWM
     * pin must not drive an unrelated rotor when no such header exists. */
    i2c_smbus = i2c_addbus("BP6");
    dev = w83782d_device.init(&w83782d_device);
    lm78_fan_wiring(dev, 1, HWM_FAN_NONE, HWM_FAN_CPU, HWM_FAN_NONE);
    hwm_values.fans[0] = 0;
    isa_write(dev, 0x5a, 83);
    isa_write(dev, 0x5c, 0x19);
    isa_write(dev, 0x4d, 0x05);
    CHECK(!hwm_fan_update(7, 55, rpm, duty));
    CHECK(!hwm_values.fans[0] && hwm_values.fans[1] == 4500);
    close_chip(&w83782d_device, dev);

    /* P3B-F uses the third temperature channel and a different tach order. */
    i2c_smbus = i2c_addbus("AS99127F");
    dev = as99127f_device.init(&as99127f_device);
    lm78_fan_wiring(dev, 2, HWM_FAN_CASE, HWM_FAN_CPU, HWM_FAN_PSU);
    CHECK(!hwm_fan_update(7, 53, rpm, duty));
    CHECK(hwm_values.temperatures[2] == 53 && hwm_values.fans[1] == 4500);
    smb_write(0x59, 0x88);
    smb_write(0x5a, 0x8f);
    CHECK(hwm_fan_capabilities() == 1);
    CHECK(hwm_fan_update(7, 53, rpm, duty) == 1 && duty[0] == 149);
    smb_write(0x59, 0x8f);
    CHECK(hwm_fan_update(7, 53, rpm, duty) == 1 && duty[0] == 255);
    smb_write(0x59, 0x80);
    CHECK(hwm_fan_update(1, 53, rpm, duty) == 1 && duty[0] == 0);
    CHECK(hwm_values.fans[0] == 3000);
    close_chip(&as99127f_device, dev);
    CHECK(!hwm_fan_update(7, 53, rpm, duty));
    CHECK(!hwm_fan_capabilities());

    /* W83781D GPIO, not the PWM registers of its successor. */
    i2c_smbus = i2c_addbus("W83781D");
    dev = w83781d_device.init(&w83781d_device);
    lm78_fan_wiring(dev, 2, HWM_FAN_CASE, HWM_FAN_CPU, HWM_FAN_PSU);
    CHECK(hwm_fan_capabilities() == 5);
    isa_write(dev, 0x5b, 128);
    CHECK(!hwm_fan_update(7, 53, rpm, duty));
    isa_write(dev, 0x4d, 0x1a);
    CHECK(hwm_fan_update(7, 53, rpm, duty) == 5 && duty[0] == 255 && !duty[2]);
    isa_write(dev, 0x4d, 0x10);
    CHECK(hwm_fan_update(7, 53, rpm, duty) == 5 && !duty[0] && duty[2] == 255);
    isa_write(dev, 0x4d, 0x15);
    CHECK(!hwm_fan_update(7, 53, rpm, duty));
    close_chip(&w83781d_device, dev);

    /* A GL518SM can switch FAN1 according to its thermistor. */
    i2c_smbus = i2c_addbus("GL518SM");
    dev = gl518sm_2d_device.init(&gl518sm_2d_device);
    gl518sm_fan_wiring(dev, HWM_FAN_CASE, HWM_FAN_CPU);
    CHECK(hwm_fan_capabilities() == 4);
    CHECK(!hwm_fan_update(7, 20, rpm, duty));
    CHECK(smb_read(0x07, 1) == ((88 << 8) | 106));
    smb_write(0x03, 0x10);
    CHECK(smb_read(0x07, 1) == (88 << 8));
    smb_write(0x0f, 8);
    CHECK(hwm_fan_update(7, 24, rpm, duty) == 4 && !duty[2]);
    CHECK(hwm_fan_update(7, 30, rpm, duty) == 4 && !duty[2]);
    CHECK(hwm_fan_update(7, 31, rpm, duty) == 4 && duty[2] == 255);
    CHECK(hwm_fan_update(7, 25, rpm, duty) == 4 && duty[2] == 255);
    smb_write(0x0f, 0);
    CHECK(hwm_fan_update(7, 20, rpm, duty) == 4 && duty[2] == 255);
    smb_write(0x03, 0x80);
    CHECK(!hwm_fan_update(7, 20, rpm, duty));
    gl518sm_2d_device.close(dev);
    i2c_removebus(i2c_smbus);
    CHECK(!hwm_fan_capabilities());

    /* GL520SM fan1_off affects only CPU on mapped boards. */
    i2c_smbus = i2c_addbus("GL520SM");
    dev = gl520sm_2d_device.init(&gl520sm_2d_device);
    gl518sm_fan_wiring(dev, HWM_FAN_CPU, HWM_FAN_CASE);
    CHECK(hwm_fan_capabilities() == 1);
    CHECK(!hwm_fan_update(7, 45, rpm, duty));
    CHECK(smb_read(0x0e, 0) == 175);
    smb_write(0x0f, 0x54);
    CHECK(smb_read(0x0f, 0) == 0x54);
    CHECK(smb_read(0x07, 1) == ((53 << 8) | 44));
    CHECK(hwm_fan_update(7, 45, rpm, duty) == 1 && !duty[0]);
    smb_write(0x0f, 0x50);
    CHECK(hwm_fan_update(7, 45, rpm, duty) == 1 && duty[0] == 255);
    smb_write(0x0f, 8);
    CHECK(!hwm_fan_update(7, 45, rpm, duty));
    gl520sm_2d_device.close(dev);
    i2c_removebus(i2c_smbus);
    CHECK(!hwm_fan_capabilities());
    return 0;
}
