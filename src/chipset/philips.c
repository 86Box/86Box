/*
 * 86Box    A hypervisor and IBM PC system emulator that specializes in
 *          running old operating systems and software designed for IBM
 *          PC systems and compatibles from 1981 through fairly recent
 *          system designs based on the PCI bus.
 *
 *          This file is part of the 86Box distribution.
 *
 *          Emulation of the Philips XT-compatible machines.
 *
 * Authors: EngiNerd <webmaster.crrc@yahoo.it>
 *
 *          Copyright 2020-2025 EngiNerd.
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
#include <86box/nmi.h>
#include "cpu.h"
#include <86box/timer.h>
#include <86box/pit.h>
#include <86box/mem.h>
#include <86box/device.h>
#include <86box/fdd.h>
#include <86box/fdc.h>
#include <86box/fdc_ext.h>
#include <86box/hdc.h>
#include <86box/gameport.h>
#include <86box/ibm_5161.h>
#include <86box/i2c.h>
#include <86box/keyboard.h>
#include <86box/nvr.h>
#include <86box/rom.h>
#include <86box/machine.h>
#include <86box/chipset.h>
#include <86box/io.h>
#include <86box/video.h>
#include <86box/plat_unused.h>

#define PHILIPS_EXT_RAM_BASE 0x000d0000
#define PHILIPS_EXT_RAM_SIZE 0x00020000
#define PHILIPS_EXT_RAM_OFF  0x000a0000
#define PHILIPS_PCF8573_ADDR 0x68

typedef struct philips_t {
    uint8_t       reg;
    uint8_t       is_p3120;
    uint8_t       ram_ext_enabled;
    void         *i2c_gpio;
    void         *rtc;
    mem_mapping_t ram_ext_mapping;
} philips_t;

#ifdef ENABLE_PHILIPS_LOG
int philips_do_log = ENABLE_PHILIPS_LOG;
static void
philips_log(const char *fmt, ...)
{
    va_list ap;

    if (philips_do_log) {
        va_start(ap, fmt);
        pclog_ex(fmt, ap);
        va_end(ap);
    }
}
#else
#    define philips_log(fmt, ...)
#endif

static uint8_t
philips_ram_readb(uint32_t addr, UNUSED(void *priv))
{
    return ram[PHILIPS_EXT_RAM_OFF + (addr - PHILIPS_EXT_RAM_BASE)];
}

static uint16_t
philips_ram_readw(uint32_t addr, UNUSED(void *priv))
{
    return *(const uint16_t *) &ram[PHILIPS_EXT_RAM_OFF + (addr - PHILIPS_EXT_RAM_BASE)];
}

static uint32_t
philips_ram_readl(uint32_t addr, UNUSED(void *priv))
{
    return *(const uint32_t *) &ram[PHILIPS_EXT_RAM_OFF + (addr - PHILIPS_EXT_RAM_BASE)];
}

static void
philips_ram_writeb(uint32_t addr, uint8_t val, UNUSED(void *priv))
{
    ram[PHILIPS_EXT_RAM_OFF + (addr - PHILIPS_EXT_RAM_BASE)] = val;
}

static void
philips_ram_writew(uint32_t addr, uint16_t val, UNUSED(void *priv))
{
    *(uint16_t *) &ram[PHILIPS_EXT_RAM_OFF + (addr - PHILIPS_EXT_RAM_BASE)] = val;
}

static void
philips_ram_writel(uint32_t addr, uint32_t val, UNUSED(void *priv))
{
    *(uint32_t *) &ram[PHILIPS_EXT_RAM_OFF + (addr - PHILIPS_EXT_RAM_BASE)] = val;
}

static void
philips_update_ram(philips_t *dev)
{
    uint8_t enable;

    if (dev->is_p3120 || (mem_size < 768))
        return;

    enable = !!(dev->reg & 0x40);
    if (enable == dev->ram_ext_enabled)
        return;

    dev->ram_ext_enabled = enable;
    if (enable) {
        mem_mapping_enable(&dev->ram_ext_mapping);
        mem_set_mem_state_both(PHILIPS_EXT_RAM_BASE, PHILIPS_EXT_RAM_SIZE,
                               MEM_READ_INTERNAL | MEM_WRITE_INTERNAL);
    } else {
        mem_mapping_disable(&dev->ram_ext_mapping);
        mem_set_mem_state_both(PHILIPS_EXT_RAM_BASE, PHILIPS_EXT_RAM_SIZE,
                               MEM_READ_EXTANY | MEM_WRITE_EXTANY);
    }
}

static uint8_t
philips_p3120_jumpers(void)
{
    uint8_t ret       = 0x40; /* bit 6 = 1: normal boot (0 enters factory diagnostics) */
    uint8_t fdd_count = 0;

    for (uint8_t i = 0; i < 4; i++) {
        if (fdd_get_flags(&drives[i]))
            fdd_count++;
    }
    if (fdd_count > 1)
        ret |= 0x02;

    if (!video_is_mda())
        ret |= 0x08;

    return ret;
}

static void
philips_write(uint16_t port, uint8_t val, void *priv)
{
    philips_t *dev = (philips_t *) priv;

    switch (port) {
        /* port 0xc0
         * bit 7: turbo (P3105 only; P3120 uses GC100A port 0xc3 bit 0)
         * bit 6: P3105 = 128 KB RAM window enable at D0000-EFFFF
         *        P3120 = boot jumper (1 = normal boot, 0 = factory diagnostics)
         * bit 5: PCF8573T I2C SDA
         * bit 4: PCF8573T I2C SCL
         * bit 3: P3120 color/mono video jumper
         * bit 2: parity disabled
         * bit 1: P3120 FDD count jumper
         * bit 0: status/error LED
         */
        case 0xc0:
            if (dev->is_p3120) {
                dev->reg = (val & ~0x4a) | philips_p3120_jumpers();
            } else {
                dev->reg = val;
                if (val & 0x80)
                    cpu_dynamic_switch(cpu);
                else
                    cpu_dynamic_switch(0);
                philips_update_ram(dev);
            }
            i2c_gpio_set(dev->i2c_gpio, !!(val & 0x10), !!(val & 0x20));
            break;

        default:
            break;
    }

    philips_log("Philips XT Mainboard: Write %02x at %02x\n", val, port);
}

static uint8_t
philips_read(uint16_t port, void *priv)
{
    const philips_t *dev = (philips_t *) priv;
    uint8_t          ret = 0xff;

    switch (port) {
        case 0xc0:
            ret = dev->reg & ~0x30;
            if (dev->is_p3120)
                ret = (ret & ~0x4a) | philips_p3120_jumpers();
            if (i2c_gpio_get_scl(dev->i2c_gpio))
                ret |= 0x10;
            if (i2c_gpio_get_sda(dev->i2c_gpio))
                ret |= 0x20;
            break;

        default:
            break;
    }

    philips_log("Philips XT Mainboard: Read %02x at %02x\n", ret, port);

    return ret;
}

static void
philips_reset(void *priv)
{
    philips_t *dev = (philips_t *) priv;

    if (dev->is_p3120) {
        dev->reg = 0x30 | philips_p3120_jumpers();
    } else {
        dev->reg = 0x30;
        cpu_dynamic_switch(0);
        philips_update_ram(dev);
    }

    i2c_gpio_set(dev->i2c_gpio, 1, 1);
}

static void
philips_close(void *priv)
{
    philips_t *dev = (philips_t *) priv;

    pcf8573_close(dev->rtc);
    i2c_gpio_close(dev->i2c_gpio);
    free(dev);
}

static void *
philips_init(const device_t *info)
{
    philips_t *dev = (philips_t *) calloc(1, sizeof(philips_t));
    struct tm  tm;
    int        year;

    dev->is_p3120 = (uint8_t) info->local;
    dev->reg      = dev->is_p3120 ? (0x30 | philips_p3120_jumpers()) : 0x30;

    dev->i2c_gpio = i2c_gpio_init("i2c_philips_rtc");
    dev->rtc      = pcf8573_init(i2c_gpio_get_bus(dev->i2c_gpio), PHILIPS_PCF8573_ADDR);

    /* Seed the PCF8573T alarm registers with the year format expected by
       Philips CLOCK.COM (one BCD digit of YYYY per byte, plus bit 5 = month > 6). */
    if (pcf8573_is_new(dev->rtc)) {
        nvr_time_get(&tm);
        year = tm.tm_year + 1900;
        pcf8573_set_reg(dev->rtc, 4, ((year / 1000) % 10) | ((tm.tm_mon >= 6) ? 0x20 : 0x00));
        pcf8573_set_reg(dev->rtc, 5, (year / 100) % 10);
        pcf8573_set_reg(dev->rtc, 6, (year / 10) % 10);
        pcf8573_set_reg(dev->rtc, 7, year % 10);
    }

    if (!dev->is_p3120 && (mem_size >= 768)) {
        mem_mapping_add(&dev->ram_ext_mapping,
                        PHILIPS_EXT_RAM_BASE, PHILIPS_EXT_RAM_SIZE,
                        philips_ram_readb, philips_ram_readw, philips_ram_readl,
                        philips_ram_writeb, philips_ram_writew, philips_ram_writel,
                        ram + PHILIPS_EXT_RAM_OFF, MEM_MAPPING_INTERNAL, dev);
        mem_mapping_disable(&dev->ram_ext_mapping);
    }

    io_sethandler(0x0c0, 0x01, philips_read, NULL, NULL, philips_write, NULL, NULL, dev);

    return dev;
}

const device_t philips_device = {
    .name          = "Philips XT Mainboard",
    .internal_name = "philips",
    .flags         = 0,
    .local         = 0,
    .init          = philips_init,
    .close         = philips_close,
    .reset         = philips_reset,
    .available     = NULL,
    .speed_changed = NULL,
    .force_redraw  = NULL,
    .config        = NULL
};

const device_t philips_p3120_device = {
    .name          = "Philips P3120 Mainboard",
    .internal_name = "philips_p3120",
    .flags         = 0,
    .local         = 1,
    .init          = philips_init,
    .close         = philips_close,
    .reset         = philips_reset,
    .available     = NULL,
    .speed_changed = NULL,
    .force_redraw  = NULL,
    .config        = NULL
};
