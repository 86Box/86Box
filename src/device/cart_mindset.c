/*
 * 86Box    A hypervisor and IBM PC system emulator that specializes in
 *          running old operating systems and software designed for IBM
 *          PC systems and compatibles from 1981 through fairly recent
 *          system designs based on the PCI bus.
 *
 *          This file is part of the 86Box distribution.
 *
 *          Implementation of the Mindset cartridge emulation.
 */
#include <stdio.h>
#include <stdint.h>
#include <string.h>
#include <stdlib.h>
#include <stdarg.h>
#define HAVE_STDARG_H
#include <86box/86box.h>
#include <86box/mem.h>
#include <86box/hdd.h>
#include <86box/plat.h>
#include <86box/plat_dir.h>
#include <86box/cartridge.h>
#include <86box/pc98_sasi.h>

#ifdef ENABLE_CART_MINDSET_LOG
int cart_mindset_do_log = ENABLE_CART_MINDSET_LOG;

static void
cart_mindset_log(const char *fmt, ...)
{
    va_list ap;

    if (cart_mindset_do_log) {
        va_start(ap, fmt);
        pclog_ex(fmt, ap);
        va_end(ap);
    }
}
#else
#    define cart_mindset_log(fmt, ...)
#endif

#define CART_MINDSET_HD_BASE      0x00080000
#define CART_MINDSET_HD_SIZE      0x00004000
#define CART_MINDSET_VT_BASE      0x000c0000
#define CART_MINDSET_VT_SIZE      0x00020000
#define CART_MINDSET_ROM_8K       0x00002000
#define CART_MINDSET_ROM_16K      0x00004000
#define CART_MINDSET_ROM_32K      0x00008000
#define CART_MINDSET_ROM_64K      0x00010000
#define CART_MINDSET_ROM_128K     0x00020000

typedef struct cart_mindset_t {
    uint8_t *buf;
    uint32_t base;
    uint32_t size;
} cart_mindset_t;

static cart_mindset_t carts[CART_NUM];

static mem_mapping_t  cart_mappings[CART_NUM];
static uint8_t        cart_mapping_registered[CART_NUM];

static uint8_t
cart_mindset_read(uint32_t addr, void *priv)
{
    const cart_mindset_t *dev = (cart_mindset_t *) priv;

    return (dev->buf && (addr >= dev->base) && (addr - dev->base < dev->size)) ? dev->buf[addr - dev->base] : 0xff;
}

static int
cart_mindset_read_resource(uint32_t address, uint8_t *value)
{
    for (unsigned int i = 0; i < CART_NUM; i++) {
        const cart_mindset_t *dev = &carts[i];

        if (dev->buf && (address >= dev->base) && (address - dev->base < dev->size)) {
            *value = dev->buf[address - dev->base];
            return 1;
        }
    }

    *value = 0xff;
    return 0;
}

static void
cart_mindset_close(int drive)
{
    if (cart_mapping_registered[drive])
        mem_mapping_disable(&cart_mappings[drive]);

    free(carts[drive].buf);
    memset(&carts[drive], 0, sizeof(carts[drive]));
}

static int
cart_mindset_read_file(const char *fn, uint8_t **buf, uint32_t *size)
{
    FILE    *fp;
    long     length;
    uint8_t *data = NULL;

    *buf  = NULL;
    *size = 0;

    fp = plat_fopen(fn, "rb");
    if (fp == NULL)
        return 0;
    if (fseek(fp, 0, SEEK_END) != 0)
        goto fail;
    length = ftell(fp);
    if ((length <= 0) || (length > CART_MINDSET_ROM_128K) || (fseek(fp, 0, SEEK_SET) != 0))
        goto fail;

    data = malloc((size_t) length);
    if ((data == NULL) || (fread(data, 1, (size_t) length, fp) != (size_t) length) ||
        (fgetc(fp) != EOF) || ferror(fp))
        goto fail;
    if (fclose(fp) != 0) {
        fp = NULL;
        goto fail;
    }

    *buf  = data;
    *size = (uint32_t) length;
    return 1;

fail:
    if (fp != NULL)
        fclose(fp);
    free(data);
    return 0;
}

static int
cart_mindset_valid_image(const uint8_t *buf, uint32_t check_size)
{
    uint32_t sum = 0;

    if ((buf == NULL) || (check_size < 8) || ((check_size & 1) != 0))
        return 0;
    if ((buf[0] != 0x41) || (buf[1] != 0x44))
        return 0;

    for (uint32_t i = 0; i < check_size; i += 2)
        sum += (uint32_t) buf[i] | ((uint32_t) buf[i + 1] << 8);

    return ((sum & 0xffff) == 0);
}

static void
cart_mindset_interleave(uint8_t *out, const uint8_t *low, const uint8_t *high, uint32_t size)
{
    for (uint32_t i = 0; i < size; i++) {
        out[i * 2]     = low[i];
        out[i * 2 + 1] = high[i];
    }
}

static int
cart_mindset_same_name(const char *a, const char *b)
{
    while (*a && *b) {
        char ca = *a;
        char cb = *b;

        if ((ca >= 'A') && (ca <= 'Z'))
            ca = (char) (ca - 'A' + 'a');
        if ((cb >= 'A') && (cb <= 'Z'))
            cb = (char) (cb - 'A' + 'a');
        if (ca != cb)
            return 0;
        a++;
        b++;
    }

    return (*a == '\0') && (*b == '\0');
}

static void
cart_mindset_dirname(const char *fn, char *dir, size_t dir_size)
{
    const char *last = NULL;

    dir[0] = '\0';
    for (const char *p = fn; *p; p++) {
        if ((*p == '/') || (*p == '\\'))
            last = p;
    }
    if (last == NULL)
        return;

    const size_t len = (size_t) (last - fn) + 1;
    if (len >= dir_size)
        return;
    memcpy(dir, fn, len);
    dir[len] = '\0';
}

static const char *
cart_mindset_basename(const char *fn)
{
    const char *base = fn;

    for (const char *p = fn; *p; p++) {
        if ((*p == '/') || (*p == '\\'))
            base = p + 1;
    }

    return base;
}

static void
cart_mindset_join_path(char *out, size_t out_size, const char *dir, const char *name)
{
    if (dir[0] != '\0')
        snprintf(out, out_size, "%s%s", dir, name);
    else
        snprintf(out, out_size, "%s", name);
}

static int
cart_mindset_rom_number(const char *name)
{
    for (const char *p = name; *p; p++) {
        if (((p[0] == 'r') || (p[0] == 'R')) && ((p[1] == 'o') || (p[1] == 'O')) &&
            ((p[2] == 'm') || (p[2] == 'M')) && (p[3] >= '1') && (p[3] <= '4')) {
            if (!((p[4] >= '0') && (p[4] <= '9')))
                return p[3] - '0';
        }
    }

    return 0;
}

static int
cart_mindset_store(int drive, uint8_t *buf, uint32_t size, uint32_t base)
{
    carts[drive].buf  = buf;
    carts[drive].base = base;
    carts[drive].size = size;

    if (cart_mapping_registered[drive]) {
        mem_mapping_set_addr(&cart_mappings[drive], base, size);
        mem_mapping_set_exec(&cart_mappings[drive], buf);
        mem_mapping_set_p(&cart_mappings[drive], &carts[drive]);
    }

    cart_mindset_log("cart_mindset_load(): slot %d at %08X-%08X\n", drive, base, base + size - 1);
    return 1;
}

static int
cart_mindset_complete_size(uint32_t size)
{
    return (size == CART_MINDSET_ROM_8K) || (size == CART_MINDSET_ROM_16K) ||
           (size == CART_MINDSET_ROM_32K) || (size == CART_MINDSET_ROM_64K) ||
           (size == CART_MINDSET_ROM_128K);
}

typedef enum cart_mindset_hd_rom_t {
    CART_MINDSET_HD_ROM_UNKNOWN = 0,
    CART_MINDSET_HD_ROM_X127,
    CART_MINDSET_HD_ROM_V102,
} cart_mindset_hd_rom_t;

typedef struct cart_mindset_geom_t {
    uint16_t cylinders;
    uint8_t  heads;
    uint8_t  spt;
} cart_mindset_geom_t;

/* Geometries provided by each Hard Disk cartridge ROM version; keep these in
   sync with the drive type tables in src/disk/hdc_mindset_sasi.c. */
static const cart_mindset_geom_t cart_mindset_hd_x127_geoms[] = {
    { 306, 4, 17 },
    { 306, 8, 17 },
    { 306, 12, 17 },
};

static const cart_mindset_geom_t cart_mindset_hd_v102_geoms[] = {
    { 306, 4, 17 },
    { 612, 4, 17 },
    { 841, 8, 17 },
};

static int
cart_mindset_image_contains(const uint8_t *buf, uint32_t size, const char *text)
{
    const size_t len = strlen(text);

    if ((len == 0) || (size < len))
        return 0;
    for (uint32_t i = 0; i <= (size - (uint32_t) len); i++) {
        if (memcmp(buf + i, text, len) == 0)
            return 1;
    }
    return 0;
}

static cart_mindset_hd_rom_t
cart_mindset_hd_rom_version(const uint8_t *buf, uint32_t size)
{
    if (cart_mindset_image_contains(buf, size, "Version x1.27"))
        return CART_MINDSET_HD_ROM_X127;
    if (cart_mindset_image_contains(buf, size, "Version 1.02"))
        return CART_MINDSET_HD_ROM_V102;
    return CART_MINDSET_HD_ROM_UNKNOWN;
}

static int
cart_mindset_hd_geom_matches(const cart_mindset_geom_t *geom, uint32_t tracks, uint32_t heads, uint32_t spt)
{
    return (tracks >= geom->cylinders) && (heads == geom->heads) && (spt == geom->spt);
}

static int
cart_mindset_hd_geometry_supported(cart_mindset_hd_rom_t version, uint32_t tracks, uint32_t heads, uint32_t spt)
{
    const cart_mindset_geom_t *geoms;
    size_t                     count;

    if (version == CART_MINDSET_HD_ROM_UNKNOWN)
        return 1;

    if (version == CART_MINDSET_HD_ROM_X127) {
        geoms = cart_mindset_hd_x127_geoms;
        count = sizeof(cart_mindset_hd_x127_geoms) / sizeof(cart_mindset_hd_x127_geoms[0]);
    } else {
        geoms = cart_mindset_hd_v102_geoms;
        count = sizeof(cart_mindset_hd_v102_geoms) / sizeof(cart_mindset_hd_v102_geoms[0]);
    }

    for (size_t i = 0; i < count; i++) {
        if (cart_mindset_hd_geom_matches(&geoms[i], tracks, heads, spt))
            return 1;
    }
    return 0;
}

static int
cart_mindset_hd_geometry_ok(cart_mindset_hd_rom_t version)
{
    if (version == CART_MINDSET_HD_ROM_UNKNOWN)
        return 1;

    for (int i = 0; i < HDD_NUM; i++) {
        const hard_disk_t *disk = &hdd[i];

        if ((disk->bus_type != HDD_BUS_SASI) || (disk->sasi_channel >= PC98_SASI_MAX_UNITS))
            continue;
        if ((disk->tracks == 0) || (disk->hpc == 0) || (disk->spt == 0))
            continue;
        if (!cart_mindset_hd_geometry_supported(version, disk->tracks, disk->hpc, disk->spt))
            return 0;
    }
    return 1;
}

static int
cart_mindset_load_generic(int drive, const uint8_t *data, uint32_t size)
{
    uint8_t *image;
    uint32_t check_size;

    if (!cart_mindset_complete_size(size))
        return 0;

    check_size = (size > CART_MINDSET_ROM_64K) ? CART_MINDSET_ROM_64K : size;
    if (!cart_mindset_valid_image(data, check_size))
        return 0;

    image = malloc(size);
    if (image == NULL)
        return 0;
    memcpy(image, data, size);
    return cart_mindset_store(drive, image, size, (drive == 0) ? CART_MINDSET_HD_BASE : CART_MINDSET_VT_BASE);
}

static int
cart_mindset_load_hd(int drive, const char *fn, const uint8_t *data, uint32_t size, const char *dir)
{
    uint8_t    *candidate = NULL;
    uint32_t    candidate_size = 0;
    uint8_t    *image = NULL;
    uint8_t    *result = NULL;
    char       **names = NULL;
    int         count;
    int         version_mismatch = 0;
    char        path[MAX_IMAGE_PATH_LEN];
    const char *selected_name = cart_mindset_basename(fn);


    if (size != CART_MINDSET_ROM_8K)
        return 0;

    count = plat_dir_list_files((dir[0] != '\0') ? dir : ".", &names);
    if (count < 0)
        return 0;

    for (int i = 0; i < count; i++) {
        if (cart_mindset_same_name(names[i], selected_name))
            continue;

        cart_mindset_join_path(path, sizeof(path), dir, names[i]);
        if (!cart_mindset_read_file(path, &candidate, &candidate_size))
            continue;
        if (candidate_size != CART_MINDSET_ROM_8K) {
            free(candidate);
            candidate = NULL;
            continue;
        }

        image = malloc(CART_MINDSET_ROM_16K);
        if (image == NULL) {
            free(candidate);
            candidate = NULL;
            continue;
        }

        cart_mindset_interleave(image, data, candidate, CART_MINDSET_ROM_8K);
        if (!cart_mindset_valid_image(image, CART_MINDSET_ROM_16K)) {
            cart_mindset_interleave(image, candidate, data, CART_MINDSET_ROM_8K);
            if (!cart_mindset_valid_image(image, CART_MINDSET_ROM_16K)) {
                free(image);
                image = NULL;
            }
        }
        if (image != NULL) {
            const cart_mindset_hd_rom_t version = cart_mindset_hd_rom_version(image, CART_MINDSET_ROM_16K);

            if (!cart_mindset_hd_geometry_ok(version)) {
                cart_mindset_log("cart_mindset_load_hd(): cartridge ROM version %d does not support the SASI disk geometry\n",
                                 (int) version);
                free(image);
                image            = NULL;
                version_mismatch = 1;
            } else
                result = image;
        }

        free(candidate);
        candidate = NULL;
        if ((result != NULL) || version_mismatch)
            break;
    }

    if (names != NULL)
        plat_dir_free_list(names, count);

    if (result != NULL)
        return cart_mindset_store(drive, result, CART_MINDSET_ROM_16K, CART_MINDSET_HD_BASE);

    return 0;
}

static int
cart_mindset_load_vt(int drive, const char *fn, const uint8_t *data, uint32_t size, const char *dir)
{
    uint8_t    *roms[4] = { NULL, NULL, NULL, NULL };
    uint8_t    *image = NULL;
    uint8_t    *candidate = NULL;
    uint32_t    candidate_size = 0;
    char       **names = NULL;
    int         count;
    char        path[MAX_IMAGE_PATH_LEN];
    const char *selected_name = cart_mindset_basename(fn);
    const int   selected_rom = cart_mindset_rom_number(selected_name);

    if ((size != CART_MINDSET_ROM_32K) || (selected_rom == 0))
        return 0;

    count = plat_dir_list_files((dir[0] != '\0') ? dir : ".", &names);
    if (count < 0)
        return 0;

    for (int i = 0; i < count; i++) {
        const int rom = cart_mindset_rom_number(names[i]);

        if ((rom < 1) || (rom > 4) || (roms[rom - 1] != NULL))
            continue;

        cart_mindset_join_path(path, sizeof(path), dir, names[i]);
        if (!cart_mindset_read_file(path, &candidate, &candidate_size))
            continue;
        if (candidate_size != CART_MINDSET_ROM_32K) {
            free(candidate);
            candidate = NULL;
            continue;
        }
        roms[rom - 1] = candidate;
        candidate     = NULL;
    }

    for (int i = 0; i < 4; i++) {
        if (roms[i] == NULL)
            goto fail;
    }

    image = malloc(CART_MINDSET_VT_SIZE);
    if (image == NULL)
        goto fail;

    cart_mindset_interleave(image, roms[1], roms[3], CART_MINDSET_ROM_32K);
    cart_mindset_interleave(image + (CART_MINDSET_VT_SIZE / 2), roms[0], roms[2], CART_MINDSET_ROM_32K);

    if (!cart_mindset_valid_image(image, CART_MINDSET_VT_SIZE / 2)) {
        free(image);
        image = NULL;
        goto fail;
    }

    for (int i = 0; i < 4; i++)
        free(roms[i]);
    plat_dir_free_list(names, count);
    return cart_mindset_store(drive, image, CART_MINDSET_VT_SIZE, CART_MINDSET_VT_BASE);

fail:
    for (int i = 0; i < 4; i++)
        free(roms[i]);
    free(candidate);
    plat_dir_free_list(names, count);
    return 0;
}

static int
cart_mindset_load(int drive, const char *fn)
{
    char        dir[MAX_IMAGE_PATH_LEN];
    uint8_t    *data = NULL;
    uint32_t    size = 0;
    int         ret;

    cart_mindset_close(drive);

    if (!cart_mindset_read_file(fn, &data, &size))
        return 0;

    cart_mindset_dirname(fn, dir, sizeof(dir));

    if (cart_mindset_load_generic(drive, data, size))
        ret = 1;
    else if (drive == 0)
        ret = cart_mindset_load_hd(drive, fn, data, size, dir);
    else
        ret = cart_mindset_load_vt(drive, fn, data, size, dir);

    if (!ret)
        cart_mindset_log("cart_mindset_load(): failed for slot %d: '%s'\n", drive, fn);
    free(data);
    return ret;
}

static void
cart_mindset_reset(void)
{
    /* mem_reset has already discarded the previous machine's mappings. */
    memset(cart_mapping_registered, 0, sizeof(cart_mapping_registered));
    for (int i = 0; i < CART_NUM; i++)
        cart_mindset_close(i);
}

static void
cart_mindset_attach(void)
{
    mem_mapping_add(&cart_mappings[0], CART_MINDSET_HD_BASE, CART_MINDSET_HD_SIZE, cart_mindset_read, NULL, NULL,
                    NULL, NULL, NULL, NULL, MEM_MAPPING_EXTERNAL, &carts[0]);
    mem_mapping_disable(&cart_mappings[0]);
    cart_mapping_registered[0] = 1;

    mem_mapping_add(&cart_mappings[1], CART_MINDSET_VT_BASE, CART_MINDSET_VT_SIZE, cart_mindset_read, NULL, NULL,
                    NULL, NULL, NULL, NULL, MEM_MAPPING_EXTERNAL, &carts[1]);
    mem_mapping_disable(&cart_mappings[1]);
    cart_mapping_registered[1] = 1;
}

const cart_backend_t cart_mindset_backend = {
    .load          = cart_mindset_load,
    .close         = cart_mindset_close,
    .reset         = cart_mindset_reset,
    .attach        = cart_mindset_attach,
    .read_resource = cart_mindset_read_resource,
};
