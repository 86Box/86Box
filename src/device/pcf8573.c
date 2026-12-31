/*
 * 86Box    A hypervisor and IBM PC system emulator that specializes in
 *          running old operating systems and software designed for IBM
 *          PC systems and compatibles from 1981 through fairly recent
 *          system designs based on the PCI bus.
 *
 *          This file is part of the 86Box distribution.
 *
 *          Emulation of the Philips PCF8573 I2C Clock and Calendar.
 *
 * Authors: Cacodemon345
 *
 *          Copyright 2026 Cacodemon345.
 */
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <wchar.h>
#define HAVE_STDARG_H
#include <86box/86box.h>
#include <86box/timer.h>
#include <86box/nvr.h>
#include <86box/i2c.h>
#include <86box/plat_unused.h>

#define PCF8573_REG_HOURS        0x00
#define PCF8573_REG_MINUTES      0x01
#define PCF8573_REG_DAYS         0x02
#define PCF8573_REG_MONTHS       0x03
#define PCF8573_REG_ALARM_HOURS  0x04
#define PCF8573_REG_ALARM_MINUTES 0x05
#define PCF8573_REG_ALARM_DAYS   0x06
#define PCF8573_REG_ALARM_MONTHS 0x07

#define PCF8573_STATUS_COMP      0x02
#define PCF8573_STATUS_NODA      0x04
#define PCF8573_STATUS_SEC       0x08
#define PCF8573_STATUS_MIN       0x10

typedef struct pcf8573_t {
    void   *i2c;
    uint8_t addr;
    uint8_t mode;
    uint8_t reg_addr;
    uint8_t got_mode;
    uint8_t status;
    int     last_min;
    nvr_t   nvr;
} pcf8573_t;

static int
pcf8573_bcd_valid(uint8_t val)
{
    return ((val & 0x0f) <= 9) && (((val >> 4) & 0x0f) <= 9);
}

static void
pcf8573_time_get(const nvr_t *nvr, struct tm *tm)
{
    uint8_t raw;
    int     val;
    int     year;

    nvr_time_get(tm);
    year = tm->tm_year + 1900;

    raw = nvr->regs[PCF8573_REG_HOURS] & 0x3f;
    if (pcf8573_bcd_valid(raw)) {
        val = RTC_DCB(raw);
        if (val <= 23)
            tm->tm_hour = val;
    }

    raw = nvr->regs[PCF8573_REG_MINUTES] & 0x7f;
    if (pcf8573_bcd_valid(raw)) {
        val = RTC_DCB(raw);
        if (val <= 59)
            tm->tm_min = val;
    }

    raw = nvr->regs[PCF8573_REG_MONTHS] & 0x1f;
    if (pcf8573_bcd_valid(raw)) {
        val = RTC_DCB(raw);
        if ((val >= 1) && (val <= 12))
            tm->tm_mon = val - 1;
    }

    raw = nvr->regs[PCF8573_REG_DAYS] & 0x3f;
    if (pcf8573_bcd_valid(raw)) {
        val = RTC_DCB(raw);
        if ((val >= 1) && (val <= nvr_get_days(tm->tm_mon + 1, year)))
            tm->tm_mday = val;
    }
}

static void
pcf8573_time_set(nvr_t *nvr, const struct tm *tm)
{
    nvr->regs[PCF8573_REG_HOURS]   = RTC_BCD(tm->tm_hour);
    nvr->regs[PCF8573_REG_MINUTES] = RTC_BCD(tm->tm_min);
    nvr->regs[PCF8573_REG_DAYS]    = RTC_BCD(tm->tm_mday);
    nvr->regs[PCF8573_REG_MONTHS]  = RTC_BCD(tm->tm_mon + 1);
}

static void
pcf8573_nvr_start(nvr_t *nvr)
{
    pcf8573_t *dev = (pcf8573_t *) nvr->data;
    struct tm  tm;

    if (time_sync & TIME_SYNC_ENABLED) {
        if (time_keep_date) {
            pcf8573_time_get(nvr, &tm);
            nvr_time_set_date(&tm);
        }
        nvr_time_get(&tm);
        pcf8573_time_set(nvr, &tm);
    } else {
        pcf8573_time_get(nvr, &tm);
        nvr_time_set(&tm);
    }

    dev->last_min = tm.tm_min;
}

static void
pcf8573_nvr_tick(nvr_t *nvr)
{
    pcf8573_t *dev = (pcf8573_t *) nvr->data;
    struct tm  tm;

    nvr_time_get(&tm);
    pcf8573_time_set(nvr, &tm);

    dev->status ^= PCF8573_STATUS_SEC;

    if (tm.tm_min != dev->last_min) {
        dev->last_min = tm.tm_min;
        dev->status ^= PCF8573_STATUS_MIN;

        if ((nvr->regs[PCF8573_REG_HOURS] == nvr->regs[PCF8573_REG_ALARM_HOURS]) &&
            (nvr->regs[PCF8573_REG_MINUTES] == nvr->regs[PCF8573_REG_ALARM_MINUTES]) &&
            ((dev->status & PCF8573_STATUS_NODA) ||
             ((nvr->regs[PCF8573_REG_DAYS] == nvr->regs[PCF8573_REG_ALARM_DAYS]) &&
              (nvr->regs[PCF8573_REG_MONTHS] == nvr->regs[PCF8573_REG_ALARM_MONTHS]))))
            dev->status |= PCF8573_STATUS_COMP;
    }
}

static void
pcf8573_apply_time_reg(pcf8573_t *dev, uint8_t reg, uint8_t val)
{
    struct tm tm;
    uint8_t   masked;
    int       num;

    nvr_time_get(&tm);

    switch (reg) {
        case PCF8573_REG_HOURS:
            masked = val & 0x3f;
            if (!pcf8573_bcd_valid(masked))
                return;
            num = RTC_DCB(masked);
            if (num > 23)
                return;
            tm.tm_hour = num;
            break;

        case PCF8573_REG_MINUTES:
            masked = val & 0x7f;
            if (!pcf8573_bcd_valid(masked))
                return;
            num = RTC_DCB(masked);
            if (num > 59)
                return;
            tm.tm_min     = num;
            dev->last_min = num;
            break;

        case PCF8573_REG_DAYS:
            masked = val & 0x3f;
            if (!pcf8573_bcd_valid(masked))
                return;
            num = RTC_DCB(masked);
            if ((num < 1) || (num > 31))
                return;
            if (num > nvr_get_days(tm.tm_mon + 1, tm.tm_year + 1900))
                return;
            tm.tm_mday = num;
            break;

        case PCF8573_REG_MONTHS:
            masked = val & 0x1f;
            if (!pcf8573_bcd_valid(masked))
                return;
            num = RTC_DCB(masked);
            if ((num < 1) || (num > 12))
                return;
            tm.tm_mon = num - 1;
            if (tm.tm_mday > nvr_get_days(num, tm.tm_year + 1900))
                tm.tm_mday = nvr_get_days(num, tm.tm_year + 1900);
            break;

        default:
            return;
    }

    nvr_time_set(&tm);
}

static uint8_t
pcf8573_i2c_start(UNUSED(void *bus), UNUSED(uint8_t addr), uint8_t read, void *priv)
{
    pcf8573_t *dev = (pcf8573_t *) priv;

    if (!read)
        dev->got_mode = 0;

    return 1;
}

static uint8_t
pcf8573_i2c_read(UNUSED(void *bus), UNUSED(uint8_t addr), void *priv)
{
    pcf8573_t *dev = (pcf8573_t *) priv;
    uint8_t    ret = 0xff;

    switch (dev->mode) {
        case 0x00:
            ret           = dev->nvr.regs[dev->reg_addr];
            dev->reg_addr = (dev->reg_addr & 0x04) | ((dev->reg_addr + 1) & 0x03);
            break;

        case 0x10:
            ret = dev->status;
            break;

        default:
            break;
    }

    return ret;
}

static uint8_t
pcf8573_i2c_write(UNUSED(void *bus), UNUSED(uint8_t addr), uint8_t data, void *priv)
{
    pcf8573_t *dev = (pcf8573_t *) priv;
    struct tm  tm;

    if (!dev->got_mode) {
        dev->mode     = data & 0x70;
        dev->got_mode = 1;

        switch (dev->mode) {
            case 0x00:
                dev->reg_addr = data & 0x07;
                break;

            case 0x20: /* reset prescaler */
                nvr_time_get(&tm);
                tm.tm_sec = 0;
                nvr_time_set(&tm);
                break;

            case 0x30: /* time adjust */
                nvr_time_get(&tm);
                if (tm.tm_sec >= 30) {
                    tm.tm_sec = 0;
                    nvr_time_set(&tm);
                    pcf8573_nvr_tick(&dev->nvr);
                } else {
                    tm.tm_sec = 0;
                    nvr_time_set(&tm);
                }
                break;

            case 0x40: /* reset NODA */
                dev->status &= ~PCF8573_STATUS_NODA;
                break;

            case 0x50: /* set NODA */
                dev->status |= PCF8573_STATUS_NODA;
                break;

            case 0x60: /* reset COMP */
                dev->status &= ~PCF8573_STATUS_COMP;
                break;

            default:
                break;
        }

        return 1;
    }

    if (dev->mode == 0x00) {
        /* Store all 8 bits verbatim: Philips CLOCK.COM stores YYYY BCD digits
           and rollover tracking flags (bit 5) in alarm registers 0x04..0x07. */
        dev->nvr.regs[dev->reg_addr] = data;
        if (dev->reg_addr < 4)
            pcf8573_apply_time_reg(dev, dev->reg_addr, data);
        dev->reg_addr = (dev->reg_addr & 0x04) | ((dev->reg_addr + 1) & 0x03);
        nvr_dosave    = 1;
    }

    return 1;
}

int
pcf8573_is_new(const void *priv)
{
    const pcf8573_t *dev = (const pcf8573_t *) priv;

    return dev->nvr.is_new;
}

void
pcf8573_set_reg(void *priv, uint8_t reg, uint8_t val)
{
    pcf8573_t *dev = (pcf8573_t *) priv;

    if (reg < 8) {
        dev->nvr.regs[reg] = val;
        nvr_dosave         = 1;
    }
}

void *
pcf8573_init(void *i2c, uint8_t addr)
{
    pcf8573_t *dev = (pcf8573_t *) calloc(1, sizeof(pcf8573_t));

    dev->i2c       = i2c;
    dev->addr      = addr;
    dev->nvr.data  = dev;
    dev->nvr.size  = 8;
    dev->nvr.irq   = -1;
    dev->nvr.reset = NULL;
    dev->nvr.start = pcf8573_nvr_start;
    dev->nvr.tick  = pcf8573_nvr_tick;

    nvr_init(&dev->nvr);

    i2c_sethandler(i2c, addr, 1,
                   pcf8573_i2c_start, pcf8573_i2c_read, pcf8573_i2c_write, NULL,
                   dev);

    return dev;
}

void
pcf8573_close(void *priv)
{
    pcf8573_t *dev = (pcf8573_t *) priv;

    if (dev == NULL)
        return;

    i2c_removehandler(dev->i2c, dev->addr, 1,
                      pcf8573_i2c_start, pcf8573_i2c_read, pcf8573_i2c_write, NULL,
                      dev);
    nvr_close();
    free(dev->nvr.fn);
    free(dev);
}
