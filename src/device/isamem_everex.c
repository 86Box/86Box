/*
 * 86Box    A hypervisor and IBM PC system emulator that specializes in
 *          running old operating systems and software designed for IBM
 *          PC systems and compatibles from 1981 through fairly recent
 *          system designs based on the PCI bus.
 *
 *          This file is part of the 86Box distribution.
 *
 *          Emulation of the Everex EV-158A and EV-178 ISA memory boards.
 *
 *          EV-158A: up to 10 MB, with up to 8 MB of EMS. Each 2 MB of
 *          EMS has its own gen-1 register set at consecutive I/O addresses
 *          from the table 208/218/258/268/2A8/2B8/2E8h.
 *
 *          EV-178: indexed translation table at 32A0h-3FA0h, with four
 *          16 MB address spaces and 16 KB pages.
 *
 *          Register layouts are from the Everex EMM.SYS 4.01-4.05 drivers.
 *
 * Authors: Jasmine Iwanek, <jriwanek@gmail.com>
 *
 *          Copyright 2026 Jasmine Iwanek.
 */
#include <stdarg.h>
#include <stdio.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <wchar.h>
#define HAVE_STDARG_H
#include <86box/86box.h>
#include <86box/device.h>
#include <86box/io.h>
#include <86box/mem.h>
#include <86box/log.h>
#include <86box/isamem.h>
#include <stdbool.h>
#include <86box/nmc93cxx.h>
#include <86box/plat_unused.h>
#include "cpu.h"

#define EV_PG          0x4000u /* 16 KB */
#define EV158_SETS     4       /* gen-1 register sets (2 MB each) */
#define EV178_WINDOWS  1024    /* 16 KB windows over 0-16 MB */
#define EV178_TABLE    (4 * EV178_WINDOWS)

#ifdef ENABLE_ISAMEM_EVEREX_LOG
int isamem_everex_do_log = ENABLE_ISAMEM_EVEREX_LOG;

static void
everex_log(void *priv, const char *fmt, ...)
{
    va_list ap;

    if (isamem_everex_do_log) {
        va_start(ap, fmt);
        log_out(priv, fmt, ap);
        va_end(ap);
    }
}
#else
#    define everex_log(priv, fmt, ...)
#endif

static const uint16_t ev_ports[7] = { 0x208, 0x218, 0x258, 0x268, 0x2a8, 0x2b8, 0x2e8 };

/* One 16 KB window, or a linear block (conventional fill / extended). */
typedef struct ev_win_t {
    uint32_t      addr;
    uint8_t      *ptr;    /* NULL = not decoded */
    uint32_t      size;
    int           active;
    mem_mapping_t mapping;
} ev_win_t;

typedef struct ev158_set_t {
    uint16_t base;
    uint8_t  reg[4];   /* raw mapping register, bit 7 enable, bits 6:0 page */
    uint8_t  latch;    /* frame latch bits 0-2 */
    uint32_t frame;
    ev_win_t win[4];
} ev158_set_t;

typedef struct everex_t {
    int       type;
    int       wide;
    uint8_t  *ram;
    uint32_t  ram_size;
    uint32_t  pages;

    ev_win_t  conv;
    ev_win_t  ext;

    /* EV-158A */
    int         nsets;
    uint32_t    ems_page_offset;
    ev158_set_t set[EV158_SETS];

    /* EV-178 */
    uint16_t  base;
    uint16_t  index;
    uint8_t   bank;
    uint8_t   mode;
    uint8_t   attr_idx;
    uint8_t   attr[8];
    uint16_t  map[EV178_TABLE];
    ev_win_t  win[EV178_WINDOWS];
    uint8_t   first_ems;
    uint8_t   first_addr;

    nmc93cxx_eeprom_t *eeprom;

    void     *log;
} everex_t;

enum {
    EV_158A = 0,
    EV_178  = 1
};

/* ---------------------------------------------------------------- */
/* Memory                                                           */
/* ---------------------------------------------------------------- */
static uint8_t
ev_readb(uint32_t addr, void *priv)
{
    const ev_win_t *w = (ev_win_t *) priv;

    return w->ptr ? w->ptr[addr - w->addr] : 0xff;
}

static uint16_t
ev_readw(uint32_t addr, void *priv)
{
    const ev_win_t *w = (ev_win_t *) priv;

    return w->ptr ? *(uint16_t *) &w->ptr[addr - w->addr] : 0xffff;
}

static void
ev_writeb(uint32_t addr, uint8_t val, void *priv)
{
    const ev_win_t *w = (ev_win_t *) priv;

    if (w->ptr)
        w->ptr[addr - w->addr] = val;
}

static void
ev_writew(uint32_t addr, uint16_t val, void *priv)
{
    const ev_win_t *w = (ev_win_t *) priv;

    if (w->ptr)
        *(uint16_t *) &w->ptr[addr - w->addr] = val;
}

static void
ev_win_add(everex_t *dev, ev_win_t *w, uint32_t addr, uint32_t size)
{
    w->addr = addr;
    w->size = size;
    mem_mapping_add(&w->mapping, addr, size,
                    ev_readb, dev->wide ? ev_readw : NULL, NULL,
                    ev_writeb, dev->wide ? ev_writew : NULL, NULL,
                    NULL, MEM_MAPPING_EXTERNAL, w);
    mem_mapping_disable(&w->mapping);
}

/* Point a window at board RAM (or at nothing) and keep the mapping and the
   memory state in step. Conventional memory the board supplies replaces any
   system-board RAM decoded there. */
static void
ev_win_set(ev_win_t *w, uint32_t addr, uint8_t *ptr)
{
    if (w->active && (addr != w->addr)) {
        mem_mapping_disable(&w->mapping);
        if (w->addr < (mem_size << 10))
            mem_set_mem_state(w->addr, w->size, MEM_READ_INTERNAL | MEM_WRITE_INTERNAL);
        w->active = 0;
    }

    w->ptr = ptr;
    if (ptr != NULL) {
        if (!w->active || (addr != w->addr)) {
            w->addr = addr;
            mem_mapping_set_addr(&w->mapping, addr, w->size);
            mem_set_mem_state(addr, w->size, MEM_READ_EXTERNAL | MEM_WRITE_EXTERNAL);
        }
        mem_mapping_set_exec(&w->mapping, ptr);
        w->active = 1;
    } else if (w->active) {
        mem_mapping_disable(&w->mapping);
        if (w->addr < (mem_size << 10))
            mem_set_mem_state(w->addr, w->size, MEM_READ_INTERNAL | MEM_WRITE_INTERNAL);
        w->active = 0;
    }
    if (ptr == NULL)
        w->addr = addr;
}

static uint8_t *
ev_page(everex_t *dev, uint32_t page)
{
    return (page < dev->pages) ? dev->ram + (page * EV_PG) : NULL;
}

/* ---------------------------------------------------------------- */
/* EV-158A (gen-1 register sets)                                    */
/* ---------------------------------------------------------------- */

/* Register p drives the window of the frame whose A15:A14 equal p. */
static uint32_t
ev158_window_addr(uint32_t frame, int p)
{
    return frame + ((uint32_t) ((p - (int) (frame >> 14)) & 3) << 14);
}

static void
ev158_update(everex_t *dev, int s)
{
    ev158_set_t *set = &dev->set[s];

    for (int p = 0; p < 4; p++) {
        uint8_t  v   = set->reg[p];
        uint8_t *ptr = (v & 0x80) ? ev_page(dev, dev->ems_page_offset + (uint32_t) s * 128 + (v & 0x7f)) : NULL;

        ev_win_set(&set->win[p], ev158_window_addr(set->frame, p), ptr);
    }
}

static uint8_t
ev158_in(uint16_t port, void *priv)
{
    everex_t *dev = (everex_t *) priv;
    uint8_t   ret = 0xff;

    for (int s = 0; s < dev->nsets; s++) {
        if ((port & 0x3ff) == dev->set[s].base)
            ret = dev->set[s].reg[port >> 14];
    }

    everex_log(dev->log, "EV-158A: in  %04X = %02X\n", port, ret);

    return ret;
}

static void
ev158_out(uint16_t port, uint8_t val, void *priv)
{
    everex_t *dev = (everex_t *) priv;
    int       p   = port >> 14;

    everex_log(dev->log, "EV-158A: out %04X, %02X\n", port, val);

    for (int s = 0; s < dev->nsets; s++) {
        ev158_set_t *set = &dev->set[s];

        if ((port & 0x3ff) == set->base) {
            set->reg[p] = val;
            ev158_update(dev, s);
        } else if (((port & 0x3ff) == (set->base + 1)) && (p < 3)) {
            set->latch = (uint8_t) ((set->latch & ~(1 << p)) | ((val >> 7) << p));
            set->frame = 0xc4000 + ((uint32_t) set->latch << 14);
            ev158_update(dev, s);
        }
    }
}

/* ---------------------------------------------------------------- */
/* EV-178 translation registers                                    */
/* ---------------------------------------------------------------- */
static void
ev178_update(everex_t *dev, int w)
{
    uint16_t v   = dev->map[(dev->bank & 3) * EV178_WINDOWS + w];
    uint8_t *ptr = ((dev->mode & 2) && !(v & 0x800)) ? ev_page(dev, v & 0x7ff) : NULL;

    ev_win_set(&dev->win[w], (uint32_t) w * EV_PG, ptr);
}

static void
ev178_update_all(everex_t *dev)
{
    const int virt = !!(dev->mode & 2);

    if (virt) {
        if (dev->conv.size)
            ev_win_set(&dev->conv, dev->conv.addr, NULL);
        if (dev->ext.size)
            ev_win_set(&dev->ext, dev->ext.addr, NULL);
    }
    for (int w = 0; w < EV178_WINDOWS; w++)
        ev178_update(dev, w);
    if (!virt) {
        if (dev->conv.size)
            ev_win_set(&dev->conv, dev->conv.addr, dev->ram);
        if (dev->ext.size)
            ev_win_set(&dev->ext, dev->ext.addr, dev->ram + dev->conv.size);
    }
}

static uint8_t
ev178_in(uint16_t port, void *priv)
{
    everex_t *dev = (everex_t *) priv;
    uint8_t   ret = 0xff;

    switch (port - dev->base) {
        case 0: ret = dev->index & 0xff; break;
        case 1: ret = dev->index >> 8; break;
        case 2:
        case 4: ret = dev->map[dev->index] & 0xff; break;
        case 3:
        case 5:
            ret = dev->map[dev->index] >> 8;
            if ((port - dev->base) == 5)
                dev->index = (dev->index + 1) & (EV178_TABLE - 1);
            break;
        case 6: ret = dev->bank; break;
        case 7: ret = dev->mode; break;
        case 8: ret = dev->attr[dev->attr_idx]; break;
        case 13: ret = (dev->first_ems & 0xfe) | (nmc93cxx_eeprom_read(dev->eeprom) ? 1 : 0); break;
        case 14: ret = dev->first_addr; break;
    }

    everex_log(dev->log, "EV-178: in  %04X = %02X\n", port, ret);

    return ret;
}

static void
ev178_out(uint16_t port, uint8_t val, void *priv)
{
    everex_t *dev = (everex_t *) priv;
    int       reg = port - dev->base;

    everex_log(dev->log, "EV-178: out %04X, %02X\n", port, val);

    switch (reg) {
        case 0: dev->index = (dev->index & 0xf00) | val; break;
        case 1: dev->index = (dev->index & 0x0ff) | ((val & 0x0f) << 8); break;
        case 2:
        case 3:
        case 4:
        case 5: {
            const uint16_t index = dev->index;

            if (reg & 1)
                dev->map[index] = (dev->map[index] & 0x00ff) | ((val & 0x0f) << 8);
            else
                dev->map[index] = (dev->map[index] & 0x0f00) | val;
            if ((dev->mode & 2) && (index / EV178_WINDOWS == (dev->bank & 3)))
                ev178_update(dev, index % EV178_WINDOWS);
            if (reg == 5)
                dev->index = (index + 1) & (EV178_TABLE - 1);
            break;
        }
        case 6:
            if ((dev->bank & 3) != (val & 3)) {
                dev->bank = val & 0x0f;
                if (dev->mode & 2)
                    ev178_update_all(dev);
            } else
                dev->bank = val & 0x0f;
            break;
        case 7:
            if ((dev->mode ^ val) & 2) {
                dev->mode = val & 0x0f;
                ev178_update_all(dev);
            } else
                dev->mode = val & 0x0f;
            break;
        /* Eight 2-bit registers: +8 selects, +9 writes, +8 reads (the test in the setup utility). */
        case 8: dev->attr_idx = val & 7; break;
        case 9: dev->attr[dev->attr_idx] = val & 3; break;
        case 15: /* configuration EEPROM: bit 0 clock, 1 select, 2 data in */
            nmc93cxx_eeprom_write(dev->eeprom, !!(val & 0x02), !!(val & 0x01), !!(val & 0x04));
            break;
        default: break;
    }
}

/* ---------------------------------------------------------------- */
/* Device                                                           */
/* ---------------------------------------------------------------- */
static void *
everex_init(const device_t *info)
{
    everex_t *dev = (everex_t *) calloc(1, sizeof(everex_t));
    uint32_t  conv_kb;
    uint32_t  ext_kb;
    uint32_t  used;

    dev->log      = log_open("Everex");
    dev->type     = (int) info->local;
    dev->ram_size = (uint32_t) device_get_config_int("size") << 10;
    if ((dev->type == EV_178) && (dev->ram_size > (8192u << 10))) {
        log_warning(dev->log, "EV-178: limiting installed memory to 8192 KB\n");
        dev->ram_size = 8192u << 10;
    }
    dev->wide     = is286 && (device_get_config_int("width") == 16);
    dev->ram      = (uint8_t *) calloc(1, dev->ram_size);
    dev->pages    = dev->ram_size / EV_PG;

    /* Conventional fill from the configured start up to 640 KB, then
       extended memory; both come from the start of board RAM. The EMS
       page numbering covers all board RAM, so the driver's start page
       (or the EV-178 switches) keeps EMS clear of them. */
    conv_kb = (uint32_t) device_get_config_int("conv_start");
    conv_kb = (conv_kb && (conv_kb < 640)) ? (640 - conv_kb) : 0;
    ext_kb  = is286 ? (uint32_t) device_get_config_int("ext_size") : 0;
    if (((conv_kb + ext_kb) << 10) > dev->ram_size)
        ext_kb = (dev->ram_size >> 10) > conv_kb ? (dev->ram_size >> 10) - conv_kb : 0;
    if ((conv_kb << 10) > dev->ram_size)
        conv_kb = dev->ram_size >> 10;
    if ((dev->type == EV_178) && ext_kb) {
        uint32_t ext_start = (uint32_t) device_get_config_int("ext_start");
        uint32_t available = ext_start < 16384 ? 16384 - ext_start : 0;

        if (ext_kb > available) {
            log_warning(dev->log, "EV-178: extended memory truncated at 16 MB\n");
            ext_kb = available;
        }
    }
    used = 0;

    if (conv_kb) {
        ev_win_add(dev, &dev->conv, (640 - conv_kb) << 10, conv_kb << 10);
        ev_win_set(&dev->conv, (640 - conv_kb) << 10, dev->ram);
        isa_mem_size += conv_kb;
        used += conv_kb << 10;
    }
    if (ext_kb) {
        uint32_t ext_start = (uint32_t) device_get_config_int("ext_start") << 10;

        ev_win_add(dev, &dev->ext, ext_start, ext_kb << 10);
        ev_win_set(&dev->ext, ext_start, dev->ram + used);
        isa_mem_size += ext_kb;
        used += ext_kb << 10;
    }

    if (dev->type == EV_158A) {
        uint16_t base  = (uint16_t) device_get_config_hex16("base");
        int      first = 0;
        uint32_t ems_kb = (dev->ram_size - used) >> 10;

        for (int i = 0; i < 7; i++)
            if (ev_ports[i] == base)
                first = i;

        /* Whole 2 MB blocks assigned to linear memory precede EMS port 1.
           The driver skips any remainder using its port,page argument. */
        dev->ems_page_offset = (used / (2048u << 10)) * 128;
        dev->nsets = ems_kb ? (int) (((dev->ram_size - dev->ems_page_offset * EV_PG) +
                                      (2048u << 10) - 1) / (2048u << 10)) : 0;
        if (ems_kb > 8192)
            log_warning(dev->log, "EV-158A: at most 8192 KB can be assigned to EMS\n");
        if (dev->nsets > EV158_SETS)
            dev->nsets = EV158_SETS;
        if ((first + dev->nsets) > 7) {
            log_warning(dev->log, "EV-158A: insufficient consecutive EMS port addresses; some RAM is inaccessible\n");
            dev->nsets = 7 - first;
        }

        for (int s = 0; s < dev->nsets; s++) {
            ev158_set_t *set = &dev->set[s];

            set->base  = ev_ports[first + s];
            set->frame = 0xc4000;
            for (int p = 0; p < 4; p++) {
                ev_win_add(dev, &set->win[p], 0xc4000, EV_PG);
                io_sethandler(set->base + (p << 14), 2, ev158_in, NULL, NULL, ev158_out, NULL, NULL, dev);
            }
            everex_log(dev->log, "EV-158A: register set %d at %03X\n", s, set->base);
        }
    } else {
        /* No linear allocation must not report 640 KB: EMM 4.05 treats that
           boundary as a zero-iteration LOOP and overwrites its own memory. */
        uint32_t first_addr = conv_kb ? 640 - conv_kb :
                              ext_kb ? (uint32_t) device_get_config_int("ext_start") : 1024;
        dev->base = (uint16_t) device_get_config_hex16("base");
        if ((dev->base & 0x00ff) != 0xa0 || (dev->base < 0x32a0) ||
            (dev->base > 0x3fa0) || (dev->base == 0x34a0) ||
            (dev->base == 0x38a0) || (dev->base == 0x3ca0)) {
            log_warning(dev->log, "EV-178: invalid control address %04X; using 33A0\n", dev->base);
            dev->base = 0x33a0;
        }
        if (conv_kb && ext_kb && (dev->ext.addr != 0x100000))
            log_warning(dev->log, "EV-178: EMM expects extended memory at 1024 KB when base memory is filled\n");

        /* AD and AE report counts and addresses in 128 KB units, shifted
           left by one. Bit 0 of AD is the data output of the configuration
           EEPROM, which only stores what the setup utility writes. */
        dev->first_ems  = (uint8_t) (((conv_kb + ext_kb) / 128) << 1);
        dev->first_addr = (uint8_t) ((first_addr / 128) << 1);

        for (int i = 0; i < EV178_TABLE; i++)
            dev->map[i] = 0x800;
        for (int bank = 0; bank < 4; bank++) {
            for (uint32_t page = 0; page < conv_kb / 16; page++)
                dev->map[bank * EV178_WINDOWS + (640 - conv_kb) / 16 + page] = (uint16_t) page;
            for (uint32_t page = 0; page < ext_kb / 16; page++) {
                uint32_t w = (dev->ext.addr / EV_PG) + page;

                if (w < EV178_WINDOWS)
                    dev->map[bank * EV178_WINDOWS + w] = (uint16_t) (conv_kb / 16 + page);
            }
        }

        for (int w = 0; w < EV178_WINDOWS; w++) {
            ev_win_t *win = &dev->win[w];

            win->addr = (uint32_t) w * EV_PG;
            win->size = EV_PG;
            mem_mapping_add(&win->mapping, win->addr, 0,
                            ev_readb, dev->wide ? ev_readw : NULL, NULL,
                            ev_writeb, dev->wide ? ev_writew : NULL, NULL,
                            NULL, MEM_MAPPING_EXTERNAL, win);
            mem_mapping_disable(&win->mapping);
        }
        io_sethandler(dev->base, 16, ev178_in, NULL, NULL, ev178_out, NULL, NULL, dev);

        {
            nmc93cxx_eeprom_params_t params;
            char                     filename[1024] = { 0 };

            snprintf(filename, sizeof(filename), "nmc93cxx_eeprom_%s_%d.nvr",
                     info->internal_name, device_get_instance());
            params.type            = NMC_93C46_x16_64;
            params.default_content = NULL;
            params.filename        = filename;
            dev->eeprom = device_add_inst_params(&nmc93cxx_device, device_get_instance(), &params);

            /* The setup utility reads its defaults from the EEPROM. Word 1 mirrors AD/AE
               (bit 8 marks it as programmed), word 2 is the product number (2, 4, 6 or
               8 MB), and word 3F carries the EV-178 signature. Settings win over the
               stored ones, as the emulation takes its layout from them. */
            uint16_t *words = (uint16_t *) nmc93cxx_eeprom_data(dev->eeprom);
            uint32_t  product = (dev->ram_size >> 20) / 2;

            memset(words, 0x00, 64 * sizeof(uint16_t));
            words[1]    = (uint16_t) ((dev->first_addr << 8) | dev->first_ems | 0x0100);
            words[2]    = (uint16_t) (product ? product - 1 : 0);
            words[0x3f] = 0x0178;

            /* The utility assembles each word from the serial stream low byte first. */
            for (int i = 0; i < 64; i++)
                words[i] = (uint16_t) ((words[i] << 8) | (words[i] >> 8));
        }
    }

    everex_log(dev->log, "%s: %u KB, conventional %u KB, extended %u KB, %u pages\n",
               info->name, dev->ram_size >> 10, conv_kb, ext_kb, dev->pages);

    return dev;
}

static void
everex_close(void *priv)
{
    everex_t *dev = (everex_t *) priv;

    free(dev->ram);
    if (dev->log != NULL) {
        log_close(dev->log);
        dev->log = NULL;
    }
    free(dev);
}

// clang-format off
#define EV_CFG_BASE                                              \
    {                                                            \
        .name           = "base",                                \
        .description    = "Address",                             \
        .type           = CONFIG_HEX16,                          \
        .default_string = NULL,                                  \
        .default_int    = 0x0258,                                \
        .file_filter    = NULL,                                  \
        .spinner        = { 0 },                                 \
        .selection      = {                                      \
            { .description = "208H", .value = 0x0208 },          \
            { .description = "218H", .value = 0x0218 },          \
            { .description = "258H", .value = 0x0258 },          \
            { .description = "268H", .value = 0x0268 },          \
            { .description = "2A8H", .value = 0x02A8 },          \
            { .description = "2B8H", .value = 0x02B8 },          \
            { .description = "2E8H", .value = 0x02E8 },          \
            { .description = ""                      }           \
        },                                                       \
        .bios           = { { 0 } }                              \
    }

#define EV_CFG_SIZE(def, maxkb)                                  \
    {                                                            \
        .name           = "size",                                \
        .description    = "Memory size",                         \
        .type           = CONFIG_SPINNER,                        \
        .default_string = NULL,                                  \
        .default_int    = def,                                   \
        .file_filter    = NULL,                                  \
        .spinner        = { .min = 2048, .max = maxkb, .step = 2048 }, \
        .selection      = { { 0 } },                             \
        .bios           = { { 0 } }                              \
    }

#define EV_CFG_COMMON                                            \
    {                                                            \
        .name           = "conv_start",                          \
        .description    = "Fill base memory from (KB, 0 = no fill)", \
        .type           = CONFIG_SPINNER,                        \
        .default_string = NULL,                                  \
        .default_int    = 0,                                     \
        .file_filter    = NULL,                                  \
        .spinner        = { .min = 0, .max = 512, .step = 128 }, \
        .selection      = { { 0 } },                             \
        .bios           = { { 0 } }                              \
    },                                                           \
    {                                                            \
        .name           = "ext_start",                           \
        .description    = "Extended memory start (KB)",          \
        .type           = CONFIG_SPINNER,                        \
        .default_string = NULL,                                  \
        .default_int    = 1024,                                  \
        .file_filter    = NULL,                                  \
        .spinner        = { .min = 1024, .max = 15360, .step = 128 }, \
        .selection      = { { 0 } },                             \
        .bios           = { { 0 } }                              \
    },                                                           \
    {                                                            \
        .name           = "ext_size",                            \
        .description    = "Extended memory size (KB)",           \
        .type           = CONFIG_SPINNER,                        \
        .default_string = NULL,                                  \
        .default_int    = 0,                                     \
        .file_filter    = NULL,                                  \
        .spinner        = { .min = 0, .max = 15232, .step = 128 }, \
        .selection      = { { 0 } },                             \
        .bios           = { { 0 } }                              \
    },                                                           \
    {                                                            \
        .name           = "width",                               \
        .description    = "EMS transfer width",                  \
        .type           = CONFIG_SELECTION,                      \
        .default_string = NULL,                                  \
        .default_int    = 8,                                     \
        .file_filter    = NULL,                                  \
        .spinner        = { 0 },                                 \
        .selection      = {                                      \
            { .description = "8-bit",  .value =  8 },            \
            { .description = "16-bit", .value = 16 },            \
            { .description = ""                    }             \
        },                                                       \
        .bios           = { { 0 } }                              \
    }

static const device_config_t ev158a_config[] = {
    EV_CFG_SIZE(2048, 10240),
    EV_CFG_BASE,
    EV_CFG_COMMON,
    { .name = "", .description = "", .type = CONFIG_END }
};

static const device_config_t ev178_config[] = {
    EV_CFG_SIZE(2048, 8192),
    {
        .name           = "base",
        .description    = "Board control address",
        .type           = CONFIG_HEX16,
        .default_int    = 0x33a0,
        .selection      = {
            { .description = "32A0H", .value = 0x32a0 },
            { .description = "33A0H", .value = 0x33a0 },
            { .description = "35A0H", .value = 0x35a0 },
            { .description = "36A0H", .value = 0x36a0 },
            { .description = "37A0H", .value = 0x37a0 },
            { .description = "39A0H", .value = 0x39a0 },
            { .description = "3AA0H", .value = 0x3aa0 },
            { .description = "3BA0H", .value = 0x3ba0 },
            { .description = "3DA0H", .value = 0x3da0 },
            { .description = "3EA0H", .value = 0x3ea0 },
            { .description = "3FA0H", .value = 0x3fa0 },
            { .description = "" }
        }
    },
    EV_CFG_COMMON,
    { .name = "", .description = "", .type = CONFIG_END }
};
// clang-format on

const device_t ev158a_device = {
    .name          = "Everex EV-158A",
    .internal_name = "ev158a",
    .flags         = DEVICE_ISA,
    .local         = EV_158A,
    .init          = everex_init,
    .close         = everex_close,
    .reset         = NULL,
    .available     = NULL,
    .speed_changed = NULL,
    .force_redraw  = NULL,
    .config        = ev158a_config
};

const device_t ev178_device = {
    .name          = "Everex EV-178",
    .internal_name = "ev178",
    .flags         = DEVICE_ISA,
    .local         = EV_178,
    .init          = everex_init,
    .close         = everex_close,
    .reset         = NULL,
    .available     = NULL,
    .speed_changed = NULL,
    .force_redraw  = NULL,
    .config        = ev178_config
};
