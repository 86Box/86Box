/*
 * 86Box    A hypervisor and IBM PC system emulator that specializes in
 *          running old operating systems and software designed for IBM
 *          PC systems and compatibles from 1981 through fairly recent
 *          system designs based on the PCI bus.
 *
 *          This file is part of the 86Box distribution.
 *
 *          Implementation of the PCjr/PC JX cartridge emulation.
 *
 * Authors: Miran Grca, <mgrca8@gmail.com>
 *
 *          Copyright 2021 Miran Grca.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
#include <stdarg.h>
#define HAVE_STDARG_H
#include <86box/86box.h>
#include <86box/plat.h>
#include <86box/mem.h>
#include <86box/machine.h>
#include <86box/cartridge.h>

#ifdef ENABLE_CART_PCJR_LOG
int cart_pcjr_do_log = ENABLE_CART_PCJR_LOG;

static void
cart_pcjr_log(const char *fmt, ...)
{
    va_list ap;

    if (cart_pcjr_do_log) {
        va_start(ap, fmt);
        pclog_ex(fmt, ap);
        va_end(ap);
    }
}
#else
#    define cart_pcjr_log(fmt, ...)
#endif

typedef struct cart_t {
    uint8_t *buf;
    uint32_t base;
    uint32_t size;
} cart_t;

static cart_t carts[CART_NUM];

static mem_mapping_t cart_mappings[CART_NUM];
static uint8_t       cart_mapping_registered[CART_NUM];

static uint8_t
cart_read(uint32_t addr, void *priv)
{
    const cart_t *dev = (cart_t *) priv;

    return (addr >= dev->base && addr - dev->base < dev->size) ? dev->buf[addr - dev->base] : 0xff;
}

static int
cart_pcjr_read_resource(uint32_t address, uint8_t *value)
{
    for (unsigned int i = 0; i < CART_NUM; i++) {
        const cart_t *dev = &carts[i];

        if (dev->buf && address >= dev->base && address - dev->base < dev->size) {
            *value = dev->buf[address - dev->base];
            return 1;
        }
    }

    *value = 0xff;
    return 0;
}

static void
cart_pcjr_close(int drive)
{
    if (cart_mapping_registered[drive])
        mem_mapping_disable(&cart_mappings[drive]);

    free(carts[drive].buf);
    memset(&carts[drive], 0, sizeof(carts[drive]));
}

static int
cart_pcjr_load(int drive, const char *fn)
{
    FILE         *fp;
    uint8_t      *buf = NULL;
    uint8_t       header[512];
    uint32_t      size;
    uint32_t      base;
    long          length;
    const cart_t *other = &carts[drive ^ 1];

    cart_pcjr_close(drive);

    fp = plat_fopen(fn, "rb");
    if (!fp)
        goto fail;
    if (fseek(fp, 0, SEEK_END) != 0)
        goto fail;
    length = ftell(fp);
    if (length < 0x1200 || length > 0x100200 || fseek(fp, 0, SEEK_SET) != 0)
        goto fail;

    size = (uint32_t) length;
    if ((size & 0xfff) == 0x200) {
        if (fread(header, 1, sizeof(header), fp) != sizeof(header))
            goto fail;
        size -= sizeof(header);
        base = ((uint32_t) header[0x1ce] | ((uint32_t) header[0x1cf] << 8)) << 4;
    } else if (!(size & 0xfff)) {
        base = drive ? 0xe0000 : 0xd0000;
        if (size == 0x8000)
            base += 0x8000;
    } else
        goto fail;

    if (base >= 0x100000 || size > 0x100000 - base)
        goto fail;
    if (other->buf && base < other->base + other->size && other->base < base + size)
        goto fail;

    buf = malloc(size);
    if (!buf || fread(buf, 1, size, fp) != size || fgetc(fp) != EOF || ferror(fp))
        goto fail;
    if (fclose(fp) != 0) {
        fp = NULL;
        goto fail;
    }

    cart_pcjr_log("cart_image_load(): %s at %08X-%08X\n", fn, base, base + size - 1);
    carts[drive].buf  = buf;
    carts[drive].base = base;
    carts[drive].size = size;
    if (cart_mapping_registered[drive]) {
        mem_mapping_set_addr(&cart_mappings[drive], base, size);
        mem_mapping_set_exec(&cart_mappings[drive], buf);
        mem_mapping_set_p(&cart_mappings[drive], &carts[drive]);
    }
    return 1;

fail:
    if (fp)
        fclose(fp);
    free(buf);
    return 0;
}

static void
cart_pcjr_reset(void)
{
    /* mem_reset has already discarded the previous machine's mappings. */
    memset(cart_mapping_registered, 0, sizeof(cart_mapping_registered));
    for (int i = 0; i < CART_NUM; i++)
        cart_pcjr_close(i);
}

static void
cart_pcjr_attach(void)
{
    if (!machine_is_pcjx(machine)) {
        for (unsigned int i = 0; i < CART_NUM; i++) {
            mem_mapping_add(&cart_mappings[i], 0xd0000, 0x2000, cart_read, NULL, NULL,
                            NULL, NULL, NULL, NULL, MEM_MAPPING_EXTERNAL, &carts[i]);
            mem_mapping_disable(&cart_mappings[i]);
            cart_mapping_registered[i] = 1;
        }
    }
}

const cart_backend_t cart_pcjr_backend = {
    .load          = cart_pcjr_load,
    .close         = cart_pcjr_close,
    .reset         = cart_pcjr_reset,
    .attach        = cart_pcjr_attach,
    .read_resource = cart_pcjr_read_resource,
};
