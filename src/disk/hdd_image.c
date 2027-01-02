/*
 * 86Box    A hypervisor and IBM PC system emulator that specializes in
 *          running old operating systems and software designed for IBM
 *          PC systems and compatibles from 1981 through fairly recent
 *          system designs based on the PCI bus.
 *
 *          This file is part of the 86Box distribution.
 *
 *          Handling of hard disk image files.
 *
 * Authors: Miran Grca, <mgrca8@gmail.com>
 *          Fred N. van Kempen, <decwiz@yahoo.com>
 *
 *          Copyright 2016-2018 Miran Grca.
 *          Copyright 2017-2018 Fred N. van Kempen.
 */
#define _GNU_SOURCE
#include <stdarg.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <stdlib.h>
#include <limits.h>
#include <time.h>
#include <wchar.h>
#include <errno.h>
#if defined(__unix__) || defined(__APPLE__)
#include <fcntl.h>
#include <unistd.h>
#endif
#ifdef _WIN32
#include <io.h>
#include <windows.h>
#include <winioctl.h>
#define fsync(fd) _commit(fd)
#endif
#define HAVE_STDARG_H
#include <86box/86box.h>
#include <86box/path.h>
#include <86box/plat.h>
#include <86box/random.h>
#include <86box/hdd.h>
#if defined(PHYSICAL_STORAGE) && !defined(IS_TEST)
#    include <86box/storage_physics.h>
#endif
#include <86box/qcow2.h>
#ifndef IS_TEST
#    include <86box/ui.h>
#endif
#include "minivhd/minivhd.h"
#include "minivhd/internal.h"

#define NHD_SIGNATURE        "T98HDDIMAGE.R0"
#define NHD_SIGNATURE_LEN    14u
#define HDX_SIGNATURE        0xD778A82044445459ULL
#define THD_HEADER_SIZE      0x100u /* T98: cylinder count, then padding */
#define SLH_SIGNATURE        "HDIM"
#define SLH_SIGNATURE_LEN    4u
#define SLH_HEADER_SIZE      0x200u
#define V98_SIGNATURE        "VHD1."
#define V98_SIGNATURE_LEN    5u
#define V98_HEADER_SIZE      0xdcu
#define HDD_MAX_IMAGE_BYTES  0x1FFFFFFE00ULL
#define HDI_MAX_IMAGE_BYTES  0x100000000ULL

typedef struct hdd_image_t {
    FILE     *file;  /* Used for HDD_IMAGE_RAW, HDD_IMAGE_HDI, HDD_IMAGE_NHD, and HDD_IMAGE_HDX. */
    MVHDMeta *vhd;   /* Used for HDD_IMAGE_VHD. */
    qcow2_t  *qcow2; /* Used for HDD_IMAGE_QCOW2. */
    uint32_t  base;
    uint32_t  pos;
    uint32_t  last_sector;
    uint32_t  sector_size;
    uint32_t  spt;
    uint32_t  hpc;
    uint32_t  cylinders;
    uint8_t   type; /* HDD_IMAGE_RAW, HDD_IMAGE_HDI, HDD_IMAGE_HDX, HDD_IMAGE_VHD, HDD_IMAGE_NHD, or HDD_IMAGE_QCOW2 */
    uint8_t   loaded;
    uint8_t   is_block_device; /* 1 if this is a raw block device (e.g., /dev/disk4s1) */
    uint8_t   read_only;
    uint8_t   sasi_padded; /* 17x512 container with 33x256 SASI track layout */
    plat_device_vol_locked_t *locked_drives;
} hdd_image_t;

hdd_image_t hdd_images[HDD_SLOTS];

static char  empty_sector[4096];
#ifndef __unix__
static char *empty_sector_1mb;
#endif

#ifdef ENABLE_HDD_IMAGE_LOG
int hdd_image_do_log = ENABLE_HDD_IMAGE_LOG;

static void
hdd_image_log(const char *fmt, ...)
{
    va_list ap;

    if (hdd_image_do_log) {
        va_start(ap, fmt);
        pclog_ex(fmt, ap);
        va_end(ap);
    }
}
#else
#    define hdd_image_log(fmt, ...) ((void) 0)
#endif

static uint16_t
rd16(const uint8_t *p)
{
    return (uint16_t) ((uint16_t) p[0] | ((uint16_t) p[1] << 8));
}

static uint32_t
rd32(const uint8_t *p)
{
    return (uint32_t) p[0] | ((uint32_t) p[1] << 8) | ((uint32_t) p[2] << 16) | ((uint32_t) p[3] << 24);
}

static uint64_t
rd64(const uint8_t *p)
{
    return (uint64_t) rd32(p) | ((uint64_t) rd32(p + 4) << 32);
}

static void
wr16(uint8_t *p, uint16_t v)
{
    p[0] = (uint8_t) (v & 0xffu);
    p[1] = (uint8_t) ((v >> 8) & 0xffu);
}

static void
wr32(uint8_t *p, uint32_t v)
{
    wr16(p, (uint16_t) (v & 0xffffu));
    wr16(p + 2, (uint16_t) (v >> 16));
}

static void
wr64(uint8_t *p, uint64_t v)
{
    wr32(p, (uint32_t) (v & 0xffffffffu));
    wr32(p + 4, (uint32_t) (v >> 32));
}

static const uint8_t zero_block[65536];

/* Read or write len bytes at byte offset off of a non-VHD image.

   Image files are accessed with positioned I/O, which bypasses the stdio
   buffer: every write reaches the OS at once, so no per-write fflush() is
   needed, and nothing goes through the stream's file position. Raw block
   devices keep buffered stdio, because they may need sector-aligned access,
   which the stdio buffer provides. */
static int
hdd_image_file_read(int id, uint64_t off, void *buf, size_t len)
{
    FILE *f = hdd_images[id].file;

    if (!f)
        return -1;

    if (hdd_images[id].is_block_device) {
        if (fseeko64(f, (int64_t) off, SEEK_SET) == -1)
            return -1;
        return (fread(buf, 1, len, f) == len) ? 0 : -1;
    }

    return hdd_file_pread(f, buf, len, off);
}

static int
hdd_image_file_write(int id, uint64_t off, const void *buf, size_t len)
{
    FILE *f = hdd_images[id].file;

    if (!f)
        return -1;

    if (hdd_images[id].is_block_device) {
        if (fseeko64(f, (int64_t) off, SEEK_SET) == -1)
            return -1;
        return ((fwrite(buf, 1, len, f) == len) && (fflush(f) == 0)) ? 0 : -1;
    }

    return hdd_file_pwrite(f, buf, len, off);
}

static uint32_t
hdd_image_sector_bytes(int id)
{
    return hdd_images[id].sector_size ? hdd_images[id].sector_size : 512u;
}

static int image_is_86h(const char *s)
{
    return s && !strcasecmp(path_get_extension((char *) s), "86h");
}

static uint32_t h86_word(const uint8_t *p)
{
    return p[0] | (p[1] << 8) | (p[2] << 16) | ((uint32_t) p[3] << 24);
}

int
image_is_hdi(const char *s)
{
    if (!strcasecmp(path_get_extension((char *) s), "HDI"))
        return 1;
    else
        return 0;
}

int
image_is_nhd(const char *s, int check_signature)
{
    FILE   *fp;
    uint8_t sig[NHD_SIGNATURE_LEN];

    if (!strcasecmp(path_get_extension((char *) s), "NHD")) {
        if (check_signature) {
            fp = plat_fopen(s, "rb");
            if (!fp)
                return 0;
            size_t n = fread(sig, 1, sizeof(sig), fp);
            fclose(fp);
            if ((n != sizeof(sig)) || (memcmp(sig, NHD_SIGNATURE, NHD_SIGNATURE_LEN) != 0))
                return 0;
        }
        return 1;
    }
    return 0;
}

/* T98 has no signature; it is known by its extension alone. */
int
image_is_thd(const char *s)
{
    return !strcasecmp(path_get_extension((char *) s), "THD");
}

int
image_is_slh(const char *s)
{
    return !strcasecmp(path_get_extension((char *) s), "SLH");
}

/* .hdd is also a common name for a raw image, so a Virtual98 image is
   told apart from one only by its signature. */
int
image_is_v98(const char *s, int check_signature)
{
    FILE   *fp;
    uint8_t sig[V98_SIGNATURE_LEN];

    if (strcasecmp(path_get_extension((char *) s), "HDD"))
        return 0;
    if (!check_signature)
        return 1;

    fp = plat_fopen(s, "rb");
    if (!fp)
        return 0;
    const size_t n = fread(sig, 1, sizeof(sig), fp);
    fclose(fp);
    return (n == sizeof(sig)) && !memcmp(sig, V98_SIGNATURE, V98_SIGNATURE_LEN);
}

/* Whether a path names a PC-98 container with a geometry header. */
int
image_is_pc98_native(const char *s)
{
    return image_is_hdi(s) || image_is_nhd(s, 0) || image_is_thd(s) || image_is_slh(s) || image_is_v98(s, 1);
}

int
image_is_hdx(const char *s, int check_signature)
{
    FILE    *fp;
    uint64_t filelen;
    uint64_t signature;

    if (!strcasecmp(path_get_extension((char *) s), "HDX")) {
        if (check_signature) {
            fp = plat_fopen(s, "rb");
            if (!fp)
                return 0;
            if (fseeko64(fp, 0, SEEK_END))
                fatal("image_is_hdx(): Error while seeking");
            filelen = ftello64(fp);
            if (fseeko64(fp, 0, SEEK_SET))
                fatal("image_is_hdx(): Error while seeking");
            if (filelen < 44) {
                if (fp != NULL)
                    fclose(fp);
                return 0;
            }
            if (fread(&signature, 1, 8, fp) != 8)
                fatal("image_is_hdx(): Error reading signature\n");
            fclose(fp);
            if (signature == HDX_SIGNATURE)
                return 1;
            else
                return 0;
        } else
            return 1;
    } else
        return 0;
}

int
image_is_vhd(const char *s, int check_signature)
{
    FILE *fp;

    if (!strcasecmp(path_get_extension((char *) s), "VHD")) {
        if (check_signature) {
            fp = plat_fopen(s, "rb");
            if (!fp)
                return 0;

            bool is_vhd = mvhd_file_is_vhd(fp);
            fclose(fp);
            return is_vhd ? 1 : 0;
        } else
            return 1;
    } else
        return 0;
}

/* QCOW2 images are recognized by extension and signature, never by
   signature alone: a guest could write a QCOW2 header, naming any host
   file as its backing file, into the first sector of a raw image. */
int
image_is_qcow2(const char *s, int check_signature)
{
    const char *ext = path_get_extension((char *) s);

    if (strcasecmp(ext, "QCOW2") && strcasecmp(ext, "QCOW"))
        return 0;

    return check_signature ? qcow2_file_is_qcow2(s) : 1;
}

/* A QCOW2 image may ask whether its external data file may be used when
   it lies outside the image's directory. The answer is remembered per
   disk. */
#ifndef IS_TEST
static int
qcow2_allow_data_file(void *opaque, const char *image, const char *data_file)
{
    const int id = (int) (intptr_t) opaque;
    char      message[2 * MAX_IMAGE_PATH_LEN + 512];

    if ((id >= 0) && (id < HDD_NUM) && !strcmp(hdd[id].qcow2_data_file, data_file))
        return 1;

    snprintf(message, sizeof(message),
             "The QCOW2 image\n%s\nkeeps its data in a file outside its own directory:\n%s\n\n"
             "86Box will write to that file. Only allow this if you trust the image.\n\nAllow it?",
             image, data_file);
    if (ui_msgbox_header(MBX_WARNING | MBX_QUESTION_YN, "QCOW2 data file", message) != 1)
        return 0;
    if ((id >= 0) && (id < HDD_NUM)) {
        strncpy(hdd[id].qcow2_data_file, data_file, sizeof(hdd[id].qcow2_data_file) - 1);
        hdd[id].qcow2_data_file[sizeof(hdd[id].qcow2_data_file) - 1] = '\0';
    }
    return 1;
}
#endif

/* Looking at an image that no disk uses, read-only (probing, describing
   it), reads only its header and metadata: nothing in its data file is
   written or reaches a guest, so there is nothing to ask. The question
   comes when the image is attached, and its answer is remembered then. */
static int
qcow2_allow_data_file_to_inspect(void *opaque, const char *image, const char *data_file)
{
    (void) opaque;
    (void) image;
    (void) data_file;
    return 1;
}

/* Open options for a disk slot, or -1 for an image not attached yet. */
static qcow2_open_options_t
qcow2_options(int id, int read_only)
{
    qcow2_open_options_t options;

    memset(&options, 0, sizeof(options));
    options.read_only   = read_only;
    options.safe_writes = ((id >= 0) && (id < HDD_NUM)) ? hdd[id].safe_writes : 0;
    options.opaque      = (void *) (intptr_t) id;
    if ((id < 0) && read_only)
        options.allow_data_file = qcow2_allow_data_file_to_inspect;
#ifndef IS_TEST
    else
        options.allow_data_file = qcow2_allow_data_file;
#endif
    return options;
}

static int
qcow2_result_to_hdd(int res)
{
    switch (res) {
        case QCOW2_OK:
            return HDD_IMAGE_OK;
        case QCOW2_ERR_INVALID_PARAM:
            return HDD_IMAGE_ERR_INVALID_PARAM;
        case QCOW2_ERR_OPEN:
        case QCOW2_ERR_DATA_FILE:
            return HDD_IMAGE_ERR_OPEN;
        case QCOW2_ERR_BACKING:
            return HDD_IMAGE_ERR_BACKING;
        case QCOW2_ERR_TOO_LARGE:
            return HDD_IMAGE_ERR_TOO_LARGE;
        case QCOW2_ERR_EXISTS:
            return HDD_IMAGE_ERR_EXISTS;
        case QCOW2_ERR_NOT_QCOW2:
        case QCOW2_ERR_UNSUPPORTED:
        case QCOW2_ERR_CORRUPT:
            return HDD_IMAGE_ERR_UNSUPPORTED;
        default:
            return HDD_IMAGE_ERR_IO;
    }
}

void
hdd_image_calc_chs(uint32_t *c, uint32_t *h, uint32_t *s, uint32_t size)
{
    /* Calculate the geometry from size (in MB), using the algorithm provided in
    "Virtual Hard Disk Image Format Specification, Appendix: CHS Calculation" */
    uint64_t ts = ((uint64_t) size) << 11LL;
    uint32_t spt;
    uint32_t heads;
    uint32_t cyl;
    uint32_t cth;

    if (ts > 65535 * 16 * 255)
        ts = 65535 * 16 * 255;

    if (ts >= 65535 * 16 * 63) {
        spt   = 255;
        heads = 16;
        cth   = (uint32_t) (ts / spt);
    } else {
        spt   = 17;
        cth   = (uint32_t) (ts / spt);
        heads = (cth + 1023) / 1024;
        if (heads < 4)
            heads = 4;
        if ((cth >= (heads * 1024)) || (heads > 16)) {
            spt   = 31;
            heads = 16;
            cth   = (uint32_t) (ts / spt);
        }
        if (cth >= (heads * 1024)) {
            spt   = 63;
            heads = 16;
            cth   = (uint32_t) (ts / spt);
        }
    }
    cyl = cth / heads;
    *c  = cyl;
    *h  = heads;
    *s  = spt;
}

int
hdd_image_header_is_sane(uint8_t type, uint32_t base, uint32_t sector_size,
                         uint32_t cylinders, uint32_t heads, uint32_t spt,
                         uint64_t file_size)
{
    uint32_t min_header;

    if ((sector_size < 256u) || (sector_size > 4096u) || (sector_size & (sector_size - 1u)))
        return 0;

    if (!spt || !heads || !cylinders)
        return 0;

    if ((spt > 0x10000u) || (heads > 0x100u) || (cylinders > 0x10000u))
        return 0;

    if ((uint64_t) spt * heads * cylinders > UINT32_MAX)
        return 0;

    switch (type) {
        case HDD_IMAGE_NHD:
            min_header = 0x120u;
            break;
        case HDD_IMAGE_HDI:
            min_header = 0x20u;
            break;
        case HDD_IMAGE_HDX:
            min_header = 0x28u;
            break;
        case HDD_IMAGE_THD:
            min_header = THD_HEADER_SIZE;
            break;
        case HDD_IMAGE_SLH:
            min_header = SLH_HEADER_SIZE;
            break;
        case HDD_IMAGE_V98:
            min_header = V98_HEADER_SIZE;
            break;
        default:
            min_header = 0u;
            break;
    }
    if (base < min_header)
        return 0;

    if (file_size <= (uint64_t) base)
        return 0;

    const uint64_t geometry = (uint64_t) spt * heads * cylinders * sector_size;
    const uint64_t payload  = file_size - (uint64_t) base;
    if (geometry > payload)
        return 0;

    return 1;
}

static void
adjust_86box_geometry_for_vhd(uint32_t *cyl, uint32_t *heads, uint32_t *spt, MVHDGeom *vhd_geometry)
{
    if (*cyl <= 65535u) {
        vhd_geometry->cyl   = (uint16_t) *cyl;
        vhd_geometry->heads = (uint8_t) *heads;
        vhd_geometry->spt   = (uint8_t) *spt;
        return;
    }

    uint64_t desired_sectors = (uint64_t) (*cyl) * (*heads) * (*spt);
    if (desired_sectors > 267321600ULL)
        desired_sectors = 267321600ULL;

    uint64_t remainder = desired_sectors % 85680ULL;
    if (remainder > 0)
        desired_sectors += (85680ULL - remainder);

    *cyl   = (uint32_t) (desired_sectors / (16ULL * 63ULL));
    *heads = 16u;
    *spt   = 63u;

    vhd_geometry->cyl   = (uint16_t) (desired_sectors / (16ULL * 255ULL));
    vhd_geometry->heads = 16u;
    vhd_geometry->spt   = 255u;
}

static void
adjust_vhd_geometry_for_86box(const MVHDGeom *vhd_geometry, uint32_t *cyl, uint32_t *heads, uint32_t *spt)
{
    if (vhd_geometry->spt <= 63u) {
        *cyl   = vhd_geometry->cyl;
        *heads = vhd_geometry->heads;
        *spt   = vhd_geometry->spt;
        return;
    }

    uint64_t desired_sectors = (uint64_t) vhd_geometry->cyl * vhd_geometry->heads * vhd_geometry->spt;
    if (desired_sectors > 267321600ULL)
        desired_sectors = 267321600ULL;

    uint64_t remainder = desired_sectors % 85680ULL;
    if (remainder > 0)
        desired_sectors -= remainder;

    *cyl   = (uint32_t) (desired_sectors / (16ULL * 63ULL));
    *heads = 16u;
    *spt   = 63u;
}

static void
calc_raw_chs(uint64_t size, uint32_t *cyl, uint32_t *heads, uint32_t *spt)
{
    uint32_t h = 16u;
    uint32_t s = 63u;

    if (((size % 17ULL) == 0ULL) && (size <= 142606336ULL)) {
        s = 17u;
        if (size <= 26738688ULL)
            h = 4u;
        else if (((size % 3072ULL) == 0ULL) && (size <= 53477376ULL))
            h = 6u;
        else {
            uint32_t i;
            for (i = 5u; i < 16u; i++) {
                if (((size % ((uint64_t) i << 9)) == 0ULL) && (size <= (((uint64_t) i * 17ULL) << 19)))
                    break;
                if (i == 5u)
                    i++;
            }
            h = i;
        }
    }

    *heads = h;
    *spt   = s;
    *cyl   = (uint32_t) (((size >> 9) / h) / s);
}

static int
parse_nhd_header(FILE *fp, uint64_t file_size, hdd_image_info_t *info)
{
    uint8_t hdr[0x120];

    if (fseeko64(fp, 0, SEEK_SET) != 0)
        return HDD_IMAGE_ERR_IO;
    if (fread(hdr, 1, sizeof(hdr), fp) != sizeof(hdr))
        return HDD_IMAGE_ERR_TRUNCATED;
    if (memcmp(hdr, NHD_SIGNATURE, NHD_SIGNATURE_LEN) != 0)
        return HDD_IMAGE_ERR_UNSUPPORTED;

    const uint32_t base        = rd32(hdr + 0x110);
    const uint32_t cylinders   = rd32(hdr + 0x114);
    const uint32_t heads       = rd16(hdr + 0x118);
    const uint32_t spt         = rd16(hdr + 0x11a);
    const uint32_t sector_size = rd16(hdr + 0x11c);

    if (!hdd_image_header_is_sane(HDD_IMAGE_NHD, base, sector_size, cylinders, heads, spt, file_size))
        return (file_size < (uint64_t) base + (uint64_t) cylinders * heads * spt * sector_size)
            ? HDD_IMAGE_ERR_TRUNCATED
            : HDD_IMAGE_ERR_UNSUPPORTED;

    info->type        = HDD_IMAGE_NHD;
    info->base        = base;
    info->sector_size = sector_size;
    info->cylinders   = cylinders;
    info->heads       = heads;
    info->spt         = spt;
    info->size_bytes  = (uint64_t) cylinders * heads * spt * sector_size;
    return HDD_IMAGE_OK;
}

static int
parse_hdi_header(FILE *fp, uint64_t file_size, hdd_image_info_t *info)
{
    uint8_t hdr[0x20];

    if (fseeko64(fp, 0, SEEK_SET) != 0)
        return HDD_IMAGE_ERR_IO;
    if (fread(hdr, 1, sizeof(hdr), fp) != sizeof(hdr))
        return HDD_IMAGE_ERR_TRUNCATED;

    const uint32_t base        = rd32(hdr + 0x08);
    const uint32_t sector_size = rd32(hdr + 0x10);
    const uint32_t spt         = rd32(hdr + 0x14);
    const uint32_t heads       = rd32(hdr + 0x18);
    const uint32_t cylinders   = rd32(hdr + 0x1c);

    if (!hdd_image_header_is_sane(HDD_IMAGE_HDI, base, sector_size, cylinders, heads, spt, file_size))
        return (file_size < (uint64_t) base + (uint64_t) cylinders * heads * spt * sector_size)
            ? HDD_IMAGE_ERR_TRUNCATED
            : HDD_IMAGE_ERR_UNSUPPORTED;

    info->type        = HDD_IMAGE_HDI;
    info->base        = base;
    info->sector_size = sector_size;
    info->cylinders   = cylinders;
    info->heads       = heads;
    info->spt         = spt;
    info->size_bytes  = (uint64_t) cylinders * heads * spt * sector_size;
    return HDD_IMAGE_OK;
}

static int
parse_hdx_header(FILE *fp, uint64_t file_size, hdd_image_info_t *info)
{
    uint8_t hdr[0x28];

    if (fseeko64(fp, 0, SEEK_SET) != 0)
        return HDD_IMAGE_ERR_IO;
    if (fread(hdr, 1, sizeof(hdr), fp) != sizeof(hdr))
        return HDD_IMAGE_ERR_TRUNCATED;
    if (rd64(hdr) != HDX_SIGNATURE)
        return HDD_IMAGE_ERR_UNSUPPORTED;

    const uint64_t full_size   = rd64(hdr + 0x08);
    const uint32_t sector_size = rd32(hdr + 0x10);
    const uint32_t spt         = rd32(hdr + 0x14);
    const uint32_t heads       = rd32(hdr + 0x18);
    const uint32_t cylinders   = rd32(hdr + 0x1c);

    if (sector_size != 512u || !hdd_image_header_is_sane(HDD_IMAGE_HDX, 0x28u, sector_size, cylinders, heads, spt, file_size))
        return HDD_IMAGE_ERR_UNSUPPORTED;

    info->type        = HDD_IMAGE_HDX;
    info->base        = 0x28u;
    info->sector_size = sector_size;
    info->cylinders   = cylinders;
    info->heads       = heads;
    info->spt         = spt;
    info->size_bytes  = full_size ? full_size : (uint64_t) cylinders * heads * spt * sector_size;
    return HDD_IMAGE_OK;
}

static int
fill_pc98_info(hdd_image_info_t *info, uint8_t type, uint32_t base, uint32_t sector_size,
               uint32_t cylinders, uint32_t heads, uint32_t spt, uint64_t file_size)
{
    if (!hdd_image_header_is_sane(type, base, sector_size, cylinders, heads, spt, file_size))
        return (file_size < (uint64_t) base + (uint64_t) cylinders * heads * spt * sector_size)
            ? HDD_IMAGE_ERR_TRUNCATED
            : HDD_IMAGE_ERR_UNSUPPORTED;

    info->type        = type;
    info->base        = base;
    info->sector_size = sector_size;
    info->cylinders   = cylinders;
    info->heads       = heads;
    info->spt         = spt;
    info->size_bytes  = (uint64_t) cylinders * heads * spt * sector_size;
    return HDD_IMAGE_OK;
}

/* T98 (.thd): a 16-bit cylinder count at the start of a 256-byte header.
   Every image has the SASI layout of 8 heads, 33 sectors of 256 bytes. */
static int
parse_thd_header(FILE *fp, uint64_t file_size, hdd_image_info_t *info)
{
    uint8_t hdr[2];

    if (fseeko64(fp, 0, SEEK_SET) != 0)
        return HDD_IMAGE_ERR_IO;
    if (fread(hdr, 1, sizeof(hdr), fp) != sizeof(hdr))
        return HDD_IMAGE_ERR_TRUNCATED;

    return fill_pc98_info(info, HDD_IMAGE_THD, THD_HEADER_SIZE, 256u, rd16(hdr), 8u, 33u, file_size);
}

/* SL9821 (.slh): "HDIM", a 64-bit drive size, then 32-bit sector size,
   cylinders, heads and sectors; the data starts at 512. */
static int
parse_slh_header(FILE *fp, uint64_t file_size, hdd_image_info_t *info)
{
    uint8_t hdr[0x1c];

    if (fseeko64(fp, 0, SEEK_SET) != 0)
        return HDD_IMAGE_ERR_IO;
    if (fread(hdr, 1, sizeof(hdr), fp) != sizeof(hdr))
        return HDD_IMAGE_ERR_TRUNCATED;
    if (memcmp(hdr, SLH_SIGNATURE, SLH_SIGNATURE_LEN) != 0)
        return HDD_IMAGE_ERR_UNSUPPORTED;

    return fill_pc98_info(info, HDD_IMAGE_SLH, SLH_HEADER_SIZE,
                          rd32(hdr + 0x0c), rd32(hdr + 0x10), rd32(hdr + 0x14), rd32(hdr + 0x18), file_size);
}

/* Virtual98 (.hdd): "VHD1.00", a comment, then the geometry at 0x8e; the
   data follows the 220-byte header. Its own total-sector count may cover
   less than the full geometry, and the image then ends with it. */
static int
parse_v98_header(FILE *fp, uint64_t file_size, hdd_image_info_t *info)
{
    uint8_t hdr[0x98];

    if (fseeko64(fp, 0, SEEK_SET) != 0)
        return HDD_IMAGE_ERR_IO;
    if (fread(hdr, 1, sizeof(hdr), fp) != sizeof(hdr))
        return HDD_IMAGE_ERR_TRUNCATED;
    if (memcmp(hdr, V98_SIGNATURE, V98_SIGNATURE_LEN) != 0)
        return HDD_IMAGE_ERR_UNSUPPORTED;

    const uint32_t sector_size = rd16(hdr + 0x8e);
    const uint32_t spt         = hdr[0x90];
    const uint32_t heads       = hdr[0x91];
    const uint32_t cylinders   = rd16(hdr + 0x92);
    const uint32_t totals      = rd32(hdr + 0x94);
    const uint64_t chs         = (uint64_t) cylinders * heads * spt;

    if (totals && (totals < chs)) {
        /* Check the fields as if the image held the full geometry, then
           that it holds its own extent. */
        if (!hdd_image_header_is_sane(HDD_IMAGE_V98, V98_HEADER_SIZE, sector_size, cylinders, heads, spt,
                                      V98_HEADER_SIZE + chs * sector_size))
            return HDD_IMAGE_ERR_UNSUPPORTED;
        if (file_size < (uint64_t) V98_HEADER_SIZE + (uint64_t) totals * sector_size)
            return HDD_IMAGE_ERR_TRUNCATED;

        info->type        = HDD_IMAGE_V98;
        info->base        = V98_HEADER_SIZE;
        info->sector_size = sector_size;
        info->cylinders   = cylinders;
        info->heads       = heads;
        info->spt         = spt;
        info->size_bytes  = (uint64_t) totals * sector_size;
        return HDD_IMAGE_OK;
    }

    return fill_pc98_info(info, HDD_IMAGE_V98, V98_HEADER_SIZE, sector_size, cylinders, heads, spt, file_size);
}

/* Parse the header of a PC-98 container named by path (see
   image_is_pc98_native()). */
static int
parse_pc98_header(FILE *fp, const char *path, uint64_t file_size, hdd_image_info_t *info)
{
    if (image_is_thd(path))
        return parse_thd_header(fp, file_size, info);
    if (image_is_slh(path))
        return parse_slh_header(fp, file_size, info);
    if (image_is_v98(path, 0))
        return parse_v98_header(fp, file_size, info);

    /* NHD has an unambiguous signature; some collections rename it .hdi. */
    const int res = parse_nhd_header(fp, file_size, info);
    if ((res == HDD_IMAGE_OK) || image_is_nhd(path, 0))
        return res;
    return parse_hdi_header(fp, file_size, info);
}

int
hdd_image_probe(const char *path, hdd_image_info_t *info)
{
    if (!path || !*path || !info)
        return HDD_IMAGE_ERR_INVALID_PARAM;

    memset(info, 0, sizeof(*info));

    if (plat_is_block_device(path)) {
        const int64_t dev_size = plat_get_block_device_size(path);
        if (dev_size <= 0)
            return HDD_IMAGE_ERR_OPEN;

        const uint64_t size = (uint64_t) dev_size;
        info->type            = HDD_IMAGE_RAW;
        info->is_block_device = 1;
        info->sector_size     = 512u;
        info->spt             = 63u;
        info->heads           = 16u;
        info->cylinders       = (uint32_t) (((size >> 9) / info->heads) / info->spt);
        info->size_bytes      = size;
        return HDD_IMAGE_OK;
    }

    FILE *fp = plat_fopen(path, "rb");
    if (!fp)
        return HDD_IMAGE_ERR_OPEN;

    if (fseeko64(fp, 0, SEEK_END) != 0) {
        fclose(fp);
        return HDD_IMAGE_ERR_IO;
    }
    const int64_t end = ftello64(fp);
    if (end < 0) {
        fclose(fp);
        return HDD_IMAGE_ERR_IO;
    }
    const uint64_t file_size = (uint64_t) end;

    if (image_is_86h(path)) {
        uint8_t hdr[128];
        int ok = !fseeko64(fp, 0, SEEK_SET) && fread(hdr, 1, sizeof(hdr), fp) == sizeof(hdr);
        fclose(fp);
        if (!ok || memcmp(hdr, "86BH\1\0\200\0", 8))
            return HDD_IMAGE_ERR_UNSUPPORTED;
        uint32_t digest = 2166136261u;
        for (unsigned i = 0; i < 124; i++)
            digest = (digest ^ hdr[i]) * 16777619u;
        uint32_t flags = h86_word(hdr + 8);
        if (digest != h86_word(hdr + 124) || !(flags & 4) || !(flags & 3) ||
            (h86_word(hdr + 40) | ((uint64_t) h86_word(hdr + 44) << 32)) > file_size)
            return HDD_IMAGE_ERR_UNSUPPORTED;
        info->type = HDD_IMAGE_86H;
        info->cylinders = h86_word(hdr + 12);
        info->heads = h86_word(hdr + 16);
        info->spt = h86_word(hdr + 20);
        if (!info->cylinders || info->cylinders > 65536 || !info->heads || info->heads > 256 ||
            !info->spt || info->spt > 64)
            return HDD_IMAGE_ERR_UNSUPPORTED;
        info->sector_size = 512;
        info->size_bytes = (uint64_t) info->cylinders * info->heads * info->spt * 512;
        return HDD_IMAGE_OK;
    }

    if (image_is_pc98_native(path)) {
        const int res = parse_pc98_header(fp, path, file_size, info);
        fclose(fp);
        return res;
    }

    if (image_is_hdx(path, 1)) {
        const int res = parse_hdx_header(fp, file_size, info);
        fclose(fp);
        return res;
    }

    if (image_is_qcow2(path, 1)) {
        fclose(fp);
        int                        qcow2_error = 0;
        const qcow2_open_options_t options     = qcow2_options(-1, 1);
        qcow2_t                   *q           = qcow2_open_ex(path, &options, &qcow2_error);
        if (!q)
            return qcow2_result_to_hdd(qcow2_error);

        info->type        = HDD_IMAGE_QCOW2;
        info->sector_size = 512u;
        info->size_bytes  = qcow2_get_size(q) & ~511ULL;
        calc_raw_chs(info->size_bytes, &info->cylinders, &info->heads, &info->spt);
        qcow2_close(q);
        return HDD_IMAGE_OK;
    }

    if (image_is_vhd(path, 1)) {
        fclose(fp);
        int       vhd_error = 0;
        MVHDMeta *vhd       = mvhd_open(path, false, &vhd_error);
        if (!vhd)
            return (vhd_error == MVHD_ERR_TIMESTAMP) ? HDD_IMAGE_ERR_VHD_TIMESTAMP : HDD_IMAGE_ERR_OPEN;

        const MVHDGeom vhd_geom = mvhd_get_geometry(vhd);
        adjust_vhd_geometry_for_86box(&vhd_geom, &info->cylinders, &info->heads, &info->spt);
        info->type          = HDD_IMAGE_VHD;
        info->sector_size   = 512u;
        info->vhd_blocksize = (vhd->footer.disk_type == MVHD_TYPE_FIXED) ? 0u : (vhd->sparse.block_sz / MVHD_SECTOR_SIZE);
        info->size_bytes    = (uint64_t) info->cylinders * info->heads * info->spt * 512ULL;
        mvhd_close(vhd);
        return HDD_IMAGE_OK;
    }

    fclose(fp);
    info->type        = HDD_IMAGE_RAW;
    info->sector_size = 512u;
    info->size_bytes  = file_size;
    calc_raw_chs(file_size, &info->cylinders, &info->heads, &info->spt);
    return HDD_IMAGE_OK;
}

int
hdd_image_fix_vhd_timestamp(const char *path)
{
    int       vhd_error = 0;
    MVHDMeta *vhd;

    if (!path || !*path)
        return HDD_IMAGE_ERR_INVALID_PARAM;

    vhd = mvhd_open(path, false, &vhd_error);
    if (!vhd)
        return HDD_IMAGE_ERR_OPEN;

    const int ts_res = mvhd_diff_update_par_timestamp(vhd, &vhd_error);
    mvhd_close(vhd);
    return (ts_res == 0) ? HDD_IMAGE_OK : HDD_IMAGE_ERR_VHD;
}

typedef struct vhd_progress_ctx_t {
    hdd_image_progress_cb_t cb;
    void                   *priv;
} vhd_progress_ctx_t;

static vhd_progress_ctx_t vhd_progress_ctx;

static void
vhd_fixed_progress_cb(uint32_t current_sector, uint32_t total_sectors)
{
    if (vhd_progress_ctx.cb && total_sectors)
        vhd_progress_ctx.cb((int) (((uint64_t) current_sector * 100ULL) / total_sectors), vhd_progress_ctx.priv);
}

static const char *
path_last_component(const char *path)
{
    const char *name = path;

    for (const char *p = path; *p; p++) {
        if ((*p == '/') || (*p == '\\'))
            name = p + 1;
    }
    return name;
}

/* A backing file next to the new image is stored by name only, so that
   the pair can be moved together. */
static const char *
qcow2_backing_reference(const char *image, const char *parent)
{
    const char  *image_name  = path_last_component(image);
    const char  *parent_name = path_last_component(parent);
    const size_t dir_len     = (size_t) (image_name - image);

    if (dir_len && (dir_len == (size_t) (parent_name - parent)) && !strncmp(image, parent, dir_len))
        return parent_name;
    return parent;
}

/* A QCOW2 image can sit on top of another QCOW2 image, a VHD or a plain raw
   image; other containers with their own header would be read as raw data. */
static int
qcow2_parent_supported(const char *parent)
{
    if (image_is_qcow2(parent, 1))
        return 1;
    if (qcow2_file_is_qcow2(parent) || image_is_vhd(parent, 1))
        return 1;
    return !image_is_pc98_native(parent) && !image_is_hdx(parent, 0) && !image_is_vhd(parent, 0);
}

static int
hdd_image_create_qcow2(hdd_image_create_params_t *params, uint32_t sector_size)
{
    qcow2_create_params_t qparams = { 0 };

    if (sector_size != 512u)
        return HDD_IMAGE_ERR_UNSUPPORTED;

    qparams.path         = params->path;
    qparams.cluster_size = params->qcow2_cluster_size;
    qparams.exclusive    = params->exclusive;

    if (params->format == IMG_FMT_QCOW2_DIFF) {
        if (!params->vhd_parent || !params->vhd_parent[0])
            return HDD_IMAGE_ERR_INVALID_PARAM;
        if (!qcow2_parent_supported(params->vhd_parent))
            return HDD_IMAGE_ERR_UNSUPPORTED;
        qparams.backing_file = qcow2_backing_reference(params->path, params->vhd_parent);
    } else {
        if (!params->cylinders || !params->heads || !params->spt)
            return HDD_IMAGE_ERR_INVALID_PARAM;
        qparams.size = (uint64_t) params->cylinders * params->heads * params->spt * 512ULL;
        if (qparams.size > HDD_MAX_IMAGE_BYTES)
            return HDD_IMAGE_ERR_TOO_LARGE;
    }

    const int res = qcow2_create(&qparams);
    if (res != QCOW2_OK) {
        hdd_image_log("QCOW2: Could not create '%s': %s\n", params->path, qcow2_strerror(res));
        return qcow2_result_to_hdd(res);
    }

    if (params->format == IMG_FMT_QCOW2_DIFF) {
        /* The new image takes the size of its backing file. */
        int      qcow2_error = 0;
        qcow2_t *q           = qcow2_open(params->path, 1, &qcow2_error);
        if (!q)
            return qcow2_result_to_hdd(qcow2_error);
        calc_raw_chs(qcow2_get_size(q) & ~511ULL, &params->cylinders, &params->heads, &params->spt);
        qcow2_close(q);
    }

    if (params->progress_cb)
        params->progress_cb(100, params->progress_priv);
    return HDD_IMAGE_OK;
}

/* Sets the size of a new image without writing its data area. A sparse
   Windows file is marked as such first, as NTFS would otherwise allocate
   all of it. The CRT's _chsize_s() is avoided: it grows a file by writing
   zeros. */
static int
hdd_image_set_size(FILE *fp, uint64_t length, int sparse)
{
    if (fflush(fp) != 0)
        return 0;
#ifdef _WIN32
    HANDLE        handle = (HANDLE) _get_osfhandle(_fileno(fp));
    LARGE_INTEGER pos;
    DWORD         bytes;

    if (handle == INVALID_HANDLE_VALUE)
        return 0;
    if (sparse)
        (void) DeviceIoControl(handle, FSCTL_SET_SPARSE, NULL, 0, NULL, 0, &bytes, NULL);
    pos.QuadPart = (LONGLONG) length;
    return SetFilePointerEx(handle, pos, NULL, FILE_BEGIN) && SetEndOfFile(handle);
#else
    (void) sparse;
    return ftruncate(fileno(fp), (off_t) length) == 0;
#endif
}

/* Reserves the space of a new image on the host without writing it, as
   fallocate() does: reads return zeros, and later writes cannot run out of
   space. Returns 0 where the host or file system cannot do that. */
static int
hdd_image_preallocate(FILE *fp, uint64_t length)
{
    if (fflush(fp) != 0)
        return 0;
#if defined(_WIN32)
    HANDLE               handle = (HANDLE) _get_osfhandle(_fileno(fp));
    FILE_ALLOCATION_INFO info;

    if (handle == INVALID_HANDLE_VALUE)
        return 0;
    info.AllocationSize.QuadPart = (LONGLONG) length;
    if (!SetFileInformationByHandle(handle, FileAllocationInfo, &info, sizeof(info)))
        return 0;
    return hdd_image_set_size(fp, length, 0);
#elif defined(__APPLE__)
    fstore_t store = { F_ALLOCATECONTIG | F_ALLOCATEALL, F_PEOFPOSMODE, 0, (off_t) length, 0 };

    if (fcntl(fileno(fp), F_PREALLOCATE, &store) != 0) {
        store.fst_flags = F_ALLOCATEALL;
        if (fcntl(fileno(fp), F_PREALLOCATE, &store) != 0)
            return 0;
    }
    return ftruncate(fileno(fp), (off_t) length) == 0;
#elif defined(__unix__)
    return posix_fallocate(fileno(fp), 0, (off_t) length) == 0;
#else
    (void) length;
    return 0;
#endif
}

static int
hdd_image_write_zeros(FILE *fp, uint64_t size, hdd_image_progress_cb_t progress_cb, void *progress_priv)
{
    uint8_t *zero_buf = (uint8_t *) calloc(1, 1048576);
    int      io_ok    = 1;

    if (!zero_buf)
        return 0;

    const uint64_t mib_blocks = size >> 20;
    const size_t   rest_bytes = (size_t) (size & 0xfffffULL);

    if (rest_bytes)
        io_ok = (fwrite(zero_buf, 1, rest_bytes, fp) == rest_bytes);

    for (uint64_t i = 0; io_ok && (i < mib_blocks); i++) {
        if (fwrite(zero_buf, 1, 1048576, fp) != 1048576)
            io_ok = 0;
        else if (progress_cb)
            progress_cb((int) ((i * 100ULL) / mib_blocks), progress_priv);
    }
    free(zero_buf);
    return io_ok;
}

int
hdd_image_create(hdd_image_create_params_t *params)
{
    if (!params || !params->path || !*params->path)
        return HDD_IMAGE_ERR_INVALID_PARAM;

    const uint32_t sector_size = params->sector_size ? params->sector_size : 512u;

    if ((params->format == IMG_FMT_QCOW2) || (params->format == IMG_FMT_QCOW2_DIFF))
        return hdd_image_create_qcow2(params, sector_size);

    if (params->format >= IMG_FMT_VHD_FIXED && params->format <= IMG_FMT_VHD_DIFF) {
        if (sector_size != 512u)
            return HDD_IMAGE_ERR_UNSUPPORTED;

        int                 vhd_error = 0;
        MVHDMeta           *vhd       = NULL;
        MVHDGeom            vhd_geom  = { 0 };
        MVHDCreationOptions options   = { 0 };

        if (params->format != IMG_FMT_VHD_DIFF) {
            if (!params->cylinders || !params->heads || !params->spt)
                return HDD_IMAGE_ERR_INVALID_PARAM;
            const uint64_t size = (uint64_t) params->cylinders * params->heads * params->spt * 512ULL;
            if (size > HDD_MAX_IMAGE_BYTES)
                return HDD_IMAGE_ERR_TOO_LARGE;

            adjust_86box_geometry_for_vhd(&params->cylinders, &params->heads, &params->spt, &vhd_geom);
        }

        switch (params->format) {
            case IMG_FMT_VHD_FIXED:
                vhd_progress_ctx.cb   = params->progress_cb;
                vhd_progress_ctx.priv = params->progress_priv;
                vhd                   = mvhd_create_fixed(params->path, vhd_geom, &vhd_error,
                                                          params->progress_cb ? vhd_fixed_progress_cb : NULL);
                vhd_progress_ctx.cb   = NULL;
                vhd_progress_ctx.priv = NULL;
                break;

            case IMG_FMT_VHD_DYNAMIC:
                options.block_size_in_sectors = params->vhd_blocksize ? params->vhd_blocksize : HDD_VHD_BLOCK_LARGE;
                options.path                  = (char *) params->path;
                options.size_in_bytes         = 0;
                options.geometry              = vhd_geom;
                options.type                  = MVHD_TYPE_DYNAMIC;
                vhd                           = mvhd_create_ex(options, &vhd_error);
                break;

            case IMG_FMT_VHD_DIFF:
                if (!params->vhd_parent || !params->vhd_parent[0])
                    return HDD_IMAGE_ERR_INVALID_PARAM;
                options.block_size_in_sectors = params->vhd_blocksize ? params->vhd_blocksize : HDD_VHD_BLOCK_LARGE;
                options.path                  = (char *) params->path;
                options.parent_path           = (char *) params->vhd_parent;
                options.type                  = MVHD_TYPE_DIFF;
                vhd                           = mvhd_create_ex(options, &vhd_error);
                if (vhd) {
                    const MVHDGeom g = mvhd_get_geometry(vhd);
                    adjust_vhd_geometry_for_86box(&g, &params->cylinders, &params->heads, &params->spt);
                }
                break;
        }

        if (!vhd)
            return HDD_IMAGE_ERR_VHD;

        mvhd_close(vhd);
        return HDD_IMAGE_OK;
    }

    if (params->format != IMG_FMT_RAW && params->format != IMG_FMT_HDI && params->format != IMG_FMT_HDX && params->format != IMG_FMT_NHD)
        return HDD_IMAGE_ERR_INVALID_PARAM;

    if ((params->format == IMG_FMT_HDI || params->format == IMG_FMT_NHD)
            ? (sector_size != 256u && sector_size != 512u)
            : (sector_size != 512u))
        return HDD_IMAGE_ERR_UNSUPPORTED;

    if (!params->cylinders || !params->heads || !params->spt)
        return HDD_IMAGE_ERR_INVALID_PARAM;

    const uint64_t size = (uint64_t) params->cylinders * params->heads * params->spt * sector_size;
    if (size > HDD_MAX_IMAGE_BYTES)
        return HDD_IMAGE_ERR_TOO_LARGE;
    if (params->format == IMG_FMT_HDI && size >= HDI_MAX_IMAGE_BYTES)
        return HDD_IMAGE_ERR_TOO_LARGE;

    FILE *fp = plat_fopen(params->path, params->exclusive ? "w+bx" : "wb+");
    if (!fp)
        return (params->exclusive && errno == EEXIST) ? HDD_IMAGE_ERR_EXISTS : HDD_IMAGE_ERR_OPEN;

    uint32_t base = 0;
    int      io_ok = 1;

    if (params->format == IMG_FMT_HDI) {
        uint8_t hdr[0x1000] = { 0 };
        base                = 0x1000u;
        wr32(hdr + 0x08, base);
        wr32(hdr + 0x0c, (uint32_t) size);
        wr32(hdr + 0x10, sector_size);
        wr32(hdr + 0x14, params->spt);
        wr32(hdr + 0x18, params->heads);
        wr32(hdr + 0x1c, params->cylinders);
        io_ok = (fwrite(hdr, 1, sizeof(hdr), fp) == sizeof(hdr));
    } else if (params->format == IMG_FMT_NHD) {
        uint8_t hdr[0x120] = { 0 };
        base               = 0x120u;
        memcpy(hdr, NHD_SIGNATURE, NHD_SIGNATURE_LEN);
        wr32(hdr + 0x110, base);
        wr32(hdr + 0x114, params->cylinders);
        wr16(hdr + 0x118, (uint16_t) params->heads);
        wr16(hdr + 0x11a, (uint16_t) params->spt);
        wr16(hdr + 0x11c, (uint16_t) sector_size);
        io_ok = (fwrite(hdr, 1, sizeof(hdr), fp) == sizeof(hdr));
    } else if (params->format == IMG_FMT_HDX) {
        uint8_t hdr[0x28] = { 0 };
        base              = 0x28u;
        wr64(hdr + 0x00, HDX_SIGNATURE);
        wr64(hdr + 0x08, size);
        wr32(hdr + 0x10, sector_size);
        wr32(hdr + 0x14, params->spt);
        wr32(hdr + 0x18, params->heads);
        wr32(hdr + 0x1c, params->cylinders);
        io_ok = (fwrite(hdr, 1, sizeof(hdr), fp) == sizeof(hdr));
    }

    if (io_ok) {
        int alloc = params->raw_alloc;
        if (alloc == HDD_IMAGE_ALLOC_DEFAULT)
#ifdef __unix__
            alloc = HDD_IMAGE_ALLOC_SPARSE;
#else
            alloc = HDD_IMAGE_ALLOC_ZERO;
#endif
        if (alloc == HDD_IMAGE_ALLOC_SPARSE)
            io_ok = hdd_image_set_size(fp, base + size, 1);
        else if ((alloc != HDD_IMAGE_ALLOC_PREALLOC) || !hdd_image_preallocate(fp, base + size))
            /* Also where the host cannot reserve space without writing it. */
            io_ok = hdd_image_write_zeros(fp, size, params->progress_cb, params->progress_priv);
        if (io_ok && params->progress_cb)
            params->progress_cb(100, params->progress_priv);
    }

    if (fflush(fp) != 0)
        io_ok = 0;
    if (fclose(fp) != 0)
        io_ok = 0;

    return io_ok ? HDD_IMAGE_OK : HDD_IMAGE_ERR_IO;
}

static int
prepare_new_hard_disk(int id, uint64_t full_size)
{
    const uint32_t ss = hdd_image_sector_bytes(id);

    if (!hdd_images[id].file)
        return -1;

    /* Skip file creation/expansion for block devices */
    if (hdd_images[id].is_block_device) {
        hdd_images[id].last_sector = (uint32_t) (full_size / ss) - 1;
        hdd_images[id].loaded      = 1;
        return 1;
    }

#ifndef __unix__
    uint64_t target_size = (full_size + hdd_images[id].base) - ftello64(hdd_images[id].file);
    uint32_t size;
    uint32_t t;

    t    = (uint32_t) (target_size >> 20);     /* Amount of 1 MB blocks. */
    size = (uint32_t) (target_size & 0xfffff); /* 1 MB mask. */

    empty_sector_1mb = (char *) calloc(1, 1048576);

    /* Temporarily switch off suppression of seen messages so that the
       progress gets displayed. */
    pclog_toggle_suppr();
    pclog("Writing image sectors: [");

    /* First, write all the 1 MB blocks. */
    if (t > 0) {
        for (uint32_t i = 0; i < t; i++) {
            fseek(hdd_images[id].file, 0, SEEK_END);
            fwrite(empty_sector_1mb, 1, 1048576, hdd_images[id].file);
            pclog("#");
        }
    }

    /* Then, write the remainder. */
    if (size > 0) {
        fseek(hdd_images[id].file, 0, SEEK_END);
        fwrite(empty_sector_1mb, 1, size, hdd_images[id].file);
        pclog("#");
    }
    pclog("]\n");
    /* Switch the suppression of seen messages back on. */
    pclog_toggle_suppr();

    free(empty_sector_1mb);
#else
    pclog("Creating hard disk image: ");
    int ret = ftruncate(fileno(hdd_images[id].file), (off_t) (full_size + hdd_images[id].base));

    if (ret) {
        pclog("failed\n");
        fatal("Could not create hard disk image\n");
    }
    pclog("OK!\n");
#endif
    hdd_images[id].last_sector = (uint32_t) (full_size / ss) - 1;

    hdd_images[id].loaded = 1;

    return 1;
}

static int
sasi_detect_padded_512(FILE *fp, uint32_t base, uint32_t spt, uint32_t sector_size)
{
    uint8_t  table[256];
    int      native_table   = 0;
    int      physical_table = 0;

    if (sector_size != 512u || spt != 17u)
        return 0;

    if ((fseeko64(fp, (int64_t) base + 256LL, SEEK_SET) == 0) && (fread(table, 1, sizeof(table), fp) == sizeof(table))) {
        for (unsigned i = 0; i < 8; i++) {
            const uint8_t *e = table + i * 32u;
            native_table |= ((e[0] & 0x80u) && (e[1] & 0x80u)) || ((e[0] & 0x7fu) == 0x21u && (e[1] & 0x7fu) == 0x01u);
        }
    }
    if ((fseeko64(fp, (int64_t) base + 512LL, SEEK_SET) == 0) && (fread(table, 1, sizeof(table), fp) == sizeof(table))) {
        for (unsigned i = 0; i < 8; i++)
            physical_table |= (table[i * 32] != 0 || table[i * 32 + 1] != 0);
    }

    return native_table || !physical_table;
}

/* Address a 256-byte PC-98 native image as 512-byte sectors for the
 * PC-9821Ap2/An onboard IDE BIOS (which maps 256-byte logical LBAs
 * linearly via LBA >> 1 and classifies drives by total 512-byte sectors >> 16):
 *   < 32 MiB (65536 sectors): 4 heads x 17 SPT
 *  >= 32 MiB                : 8 heads x 17 SPT. */
static int
pc98_ide_256b_geometry(hdd_image_info_t *info)
{
    enum {
        PC98_IDE_256B_PHYS_SPT     = 17,
        PC98_IDE_256B_SMALL_HEADS  = 4,
        PC98_IDE_256B_LARGE_HEADS  = 8,
        PC98_IDE_256B_LARGE_THRESH = 65536
    };

    const uint64_t sectors_512 = info->size_bytes / 512u;
    const uint32_t phys_heads  = (sectors_512 < PC98_IDE_256B_LARGE_THRESH)
        ? PC98_IDE_256B_SMALL_HEADS
        : PC98_IDE_256B_LARGE_HEADS;
    const uint32_t phys_track  = PC98_IDE_256B_PHYS_SPT * phys_heads;
    uint64_t       phys_cyls   = sectors_512 / phys_track;

    if ((sectors_512 >= PC98_IDE_256B_LARGE_THRESH) && ((phys_cyls * phys_track) < PC98_IDE_256B_LARGE_THRESH))
        phys_cyls++;

    if ((phys_cyls == 0u) || (phys_cyls > UINT32_MAX))
        return 0;

    info->sector_size = 512u;
    info->spt         = PC98_IDE_256B_PHYS_SPT;
    info->heads       = phys_heads;
    info->cylinders   = (uint32_t) phys_cyls;
    info->size_bytes  = sectors_512 * 512u;
    return 1;
}

static void
hdd_image_close_backend(int id)
{
    if (hdd_images[id].file != NULL) {
        fclose(hdd_images[id].file);
        hdd_images[id].file = NULL;
    }
    if (hdd_images[id].vhd != NULL) {
        mvhd_close(hdd_images[id].vhd);
        hdd_images[id].vhd = NULL;
    }
    if (hdd_images[id].qcow2 != NULL) {
        qcow2_close(hdd_images[id].qcow2);
        hdd_images[id].qcow2 = NULL;
    }
}

static int
hdd_image_load_qcow2(int id, const char *fn)
{
    int                        qcow2_error = 0;
    const qcow2_open_options_t options     = qcow2_options(id, hdd_images[id].read_only);
    qcow2_t                   *q           = qcow2_open_ex(fn, &options, &qcow2_error);

    if (!q) {
        pclog("hdd_image_load(): QCOW2: Cannot open '%s': %s\n", fn, qcow2_strerror(qcow2_error));
#ifndef IS_TEST
        char message[MAX_IMAGE_PATH_LEN + 256];
        snprintf(message, sizeof(message), "The hard disk image could not be opened:\n%s\n\n%s.",
                 fn, qcow2_strerror(qcow2_error));
        ui_msgbox(MBX_ERROR, message);
#endif
        return 0;
    }

    if (qcow2_get_read_only_reason(q) & ~QCOW2_RO_REQUESTED) {
        pclog("hdd_image_load(): QCOW2: '%s' is attached read-only\n", fn);
        hdd_images[id].read_only = 1;
#ifndef IS_TEST
        if (qcow2_get_read_only_reason(q) & (QCOW2_RO_CORRUPT | QCOW2_RO_DIRTY)) {
            char message[MAX_IMAGE_PATH_LEN + 256];
            snprintf(message, sizeof(message),
                     "The hard disk image\n%s\nis damaged and has been attached read-only.\n\n"
                     "'qemu-img check -r all' can repair it.", fn);
            ui_msgbox(MBX_WARNING, message);
        }
#endif
    }

    /* Remember the backing file, as for differencing VHDs, so that a
       missing image is recreated on top of it. */
    if (qcow2_get_backing_path(q)) {
        strncpy(hdd[id].vhd_parent, qcow2_get_backing_path(q), sizeof(hdd[id].vhd_parent) - 1);
        hdd[id].vhd_parent[sizeof(hdd[id].vhd_parent) - 1] = '\0';
    }

    /* A QCOW2 image stores no geometry. Keep the configured one if it fits
       and grow the image if it does not; otherwise derive one. */
    const uint64_t image_size = qcow2_get_size(q) & ~511ULL;
    uint64_t       full_size  = ((uint64_t) hdd[id].spt) * ((uint64_t) hdd[id].hpc) * ((uint64_t) hdd[id].tracks) << 9LL;

    if (full_size > image_size) {
        int res = QCOW2_ERR_READ_ONLY;

        if (!hdd_images[id].read_only && (full_size <= HDD_MAX_IMAGE_BYTES))
            res = qcow2_grow(q, full_size);
        if (res != QCOW2_OK) {
            hdd_image_log("QCOW2: Cannot grow '%s' to %llu bytes: %s\n", fn, (unsigned long long) full_size, qcow2_strerror(res));
            full_size = 0;
        }
    }
    if (!full_size) {
        calc_raw_chs(image_size, &hdd[id].tracks, &hdd[id].hpc, &hdd[id].spt);
        full_size = ((uint64_t) hdd[id].spt) * ((uint64_t) hdd[id].hpc) * ((uint64_t) hdd[id].tracks) << 9LL;
    }
    if (!full_size || ((full_size >> 9) - 1) > UINT32_MAX) {
        pclog("hdd_image_load(): QCOW2: '%s' has an unusable size\n", fn);
        qcow2_close(q);
        return 0;
    }

    hdd_images[id].qcow2       = q;
    hdd_images[id].type        = HDD_IMAGE_QCOW2;
    hdd_images[id].sector_size = 512u;
    hdd_images[id].spt         = hdd[id].spt;
    hdd_images[id].hpc         = hdd[id].hpc;
    hdd_images[id].cylinders   = hdd[id].tracks;
    hdd_images[id].last_sector = (uint32_t) ((full_size >> 9) - 1);
    hdd_images[id].loaded      = 1;
    return 1;
}

void
hdd_image_init(void)
{
    for (uint8_t i = 0; i < HDD_NUM; i++)
        memset(&hdd_images[i], 0, sizeof(hdd_image_t));
}

int
hdd_image_load_ex(int id, uint32_t flags)
{
    uint64_t full_size = 0;
    int      ret;
    uint64_t s         = 0;
    char    *fn        = hdd[id].fn;
    int      is_hdx[2] = { 0, 0 };
    int      is_vhd[2] = { 0, 0 };
    int      is_qcow2[2] = { 0, 0 };
    int      vhd_error = 0;

    if (id > 0) {
        for (int i = 0; i < id; i++) {
            if (strcmp(hdd[id].fn, hdd[i].fn) == 0) {
                fatal("Image already loaded: %s\n", hdd[i].fn);
                return 0;
            }
        }
    }

    memset(empty_sector, 0, sizeof(empty_sector));
    if (fn) {
        path_normalize(fn);
    }

    hdd_images[id].base            = 0;
    hdd_images[id].sector_size     = 512u;
    hdd_images[id].is_block_device = 0;
    hdd_images[id].read_only       = hdd[id].wp ? 1 : 0;
    hdd_images[id].sasi_padded     = 0;

    if (hdd_images[id].loaded) {
        hdd_image_close_backend(id);
        hdd_images[id].loaded = 0;
    }

    /* Never pass an 86H file to raw image creation, resize or write paths.
       The track port owns the file and transactional sector mirror. */
    if (image_is_86h(fn)) {
#if defined(PHYSICAL_STORAGE) && !defined(IS_TEST)
        hdd_image_info_t info;
        if (hdd[id].bus_type == HDD_BUS_MFM && !hdd[id].raw_device && storage_track_mode() &&
            hdd_image_probe(fn, &info) == HDD_IMAGE_OK && info.type == HDD_IMAGE_86H &&
            hdd[id].hpc == info.heads && hdd[id].spt == info.spt && hdd[id].tracks == info.cylinders) {
            hdd_images[id].type = HDD_IMAGE_86H;
            hdd_images[id].spt = info.spt;
            hdd_images[id].hpc = info.heads;
            hdd_images[id].cylinders = info.cylinders;
            hdd_images[id].last_sector = (uint32_t) (info.size_bytes / 512) - 1;
            hdd_images[id].loaded = 1;
            return 1;
        }
        always_log("Cannot attach 86H image. Check MFM bus, track mode and geometry.\n");
#endif
        return 0;
    }

    if (hdd[id].raw_device || plat_is_block_device(fn)) {
        int64_t dev_size = plat_get_block_device_size(fn);
        if (dev_size <= 0) {
            hdd_image_log("Block device: Unable to get size\n");
            goto fail_raw;
        }

        hdd_images[id].file = plat_fopen(fn, hdd[id].wp ? "rb" : "rb+");
        if (hdd_images[id].file == NULL) {
            hdd_image_log("Block device: Unable to open\n");
            goto fail_raw;
        }

        hdd_images[id].locked_drives   = plat_lock_volumes(hdd_images[id].file);
        hdd_images[id].is_block_device = 1;
        hdd_images[id].type            = HDD_IMAGE_RAW;
        hdd_images[id].base            = 0;
        hdd_images[id].pos             = 0;
        hdd_images[id].sector_size     = 512u;

        if (hdd[id].spt && hdd[id].hpc && hdd[id].tracks) {
            full_size = ((uint64_t) hdd[id].spt) * ((uint64_t) hdd[id].hpc) * ((uint64_t) hdd[id].tracks) << 9LL;
        } else {
            full_size = (uint64_t) dev_size;
            hdd_image_calc_chs(&hdd[id].tracks, &hdd[id].hpc, &hdd[id].spt, (uint32_t) (full_size >> 20));
            full_size = ((uint64_t) hdd[id].spt) * ((uint64_t) hdd[id].hpc) * ((uint64_t) hdd[id].tracks) << 9LL;
        }

        hdd_images[id].spt         = hdd[id].spt;
        hdd_images[id].hpc         = hdd[id].hpc;
        hdd_images[id].cylinders   = hdd[id].tracks;
        hdd_images[id].last_sector = (uint32_t) (full_size >> 9) - 1;
        hdd_images[id].loaded      = 1;

        hdd_image_log("Block device: %s, size=%llu, C=%u H=%u S=%u\n",
                      fn, (unsigned long long) full_size, hdd[id].tracks, hdd[id].hpc, hdd[id].spt);
        return 1;
    }

    is_hdx[0] = image_is_hdx(fn, 0);
    is_hdx[1] = image_is_hdx(fn, 1);

    is_vhd[0] = image_is_vhd(fn, 0);
    is_vhd[1] = image_is_vhd(fn, 1);

    is_qcow2[0] = image_is_qcow2(fn, 0);
    is_qcow2[1] = image_is_qcow2(fn, 1);

    hdd_images[id].pos = 0;

    if (fn[0] == '.') {
        hdd_image_log("File name starts with .\n");
        goto fail_image_path;
    }

    hdd_images[id].file = plat_fopen(fn, hdd[id].wp ? "rb" : "rb+");
    if (hdd_images[id].file == NULL && !hdd[id].wp && errno != ENOENT) {
        hdd_images[id].file = plat_fopen(fn, "rb");
        if (hdd_images[id].file != NULL)
            hdd_images[id].read_only = 1;
    }

    if (hdd_images[id].file == NULL) {
        if (errno == ENOENT) {
            if (hdd[id].wp) {
                hdd_image_log("A write-protected image must exist\n");
                goto fail_image_path;
            }
            if (image_is_thd(fn) || image_is_slh(fn)) {
                hdd_image_log("THD and SLH images can be opened, not created\n");
                goto fail_image_path;
            }

            hdd_image_create_params_t params = { 0 };
            params.path          = fn;
            params.cylinders     = hdd[id].tracks;
            params.heads         = hdd[id].hpc;
            params.spt           = hdd[id].spt;
            params.vhd_blocksize = hdd[id].vhd_blocksize;
            params.vhd_parent    = hdd[id].vhd_parent[0] ? hdd[id].vhd_parent : NULL;

            if (image_is_hdi(fn)) {
                params.format      = IMG_FMT_HDI;
                params.sector_size = (hdd[id].bus_type == HDD_BUS_SASI) ? 256u : 512u;
            } else if (image_is_nhd(fn, 0)) {
                params.format      = IMG_FMT_NHD;
                params.sector_size = (hdd[id].bus_type == HDD_BUS_SASI) ? 256u : 512u;
            } else if (is_hdx[0]) {
                params.format      = IMG_FMT_HDX;
                params.sector_size = 512u;
            } else if (is_qcow2[0]) {
                params.format      = hdd[id].vhd_parent[0] ? IMG_FMT_QCOW2_DIFF : IMG_FMT_QCOW2;
                params.sector_size = 512u;
            } else if (is_vhd[0]) {
                if (hdd[id].vhd_parent[0])
                    params.format = IMG_FMT_VHD_DIFF;
                else if (hdd[id].vhd_blocksize)
                    params.format = IMG_FMT_VHD_DYNAMIC;
                else
                    params.format = IMG_FMT_VHD_FIXED;
                params.sector_size = 512u;
            } else {
                params.format      = IMG_FMT_RAW;
                params.sector_size = 512u;
            }

            int create_res = hdd_image_create(&params);
            if (create_res != HDD_IMAGE_OK && (is_vhd[0] || is_qcow2[0]) && hdd[id].vhd_parent[0]) {
                hdd[id].vhd_parent[0] = '\0';
                params.format         = is_qcow2[0] ? IMG_FMT_QCOW2 : IMG_FMT_VHD_DYNAMIC;
                params.vhd_parent     = NULL;
                create_res            = hdd_image_create(&params);
            }
            if (create_res != HDD_IMAGE_OK) {
                if (is_vhd[0])
                    fatal("hdd_image_load(): VHD: Could not create VHD\n");
                hdd_image_log("Unable to create image (%d)\n", create_res);
                goto fail_raw;
            }

            if (is_vhd[0]) {
                hdd_images[id].vhd = mvhd_open(fn, false, &vhd_error);
                if (hdd_images[id].vhd == NULL)
                    fatal("hdd_image_load(): VHD: Could not open created VHD : %s\n", mvhd_strerr(vhd_error));
                hdd[id].tracks             = hdd_images[id].vhd->footer.geom.cyl;
                hdd[id].hpc                = hdd_images[id].vhd->footer.geom.heads;
                hdd[id].spt                = hdd_images[id].vhd->footer.geom.spt;
                full_size                  = ((uint64_t) hdd[id].spt) * ((uint64_t) hdd[id].hpc) * ((uint64_t) hdd[id].tracks) << 9LL;
                hdd_images[id].type        = HDD_IMAGE_VHD;
                hdd_images[id].sector_size = 512u;
                hdd_images[id].spt         = hdd[id].spt;
                hdd_images[id].hpc         = hdd[id].hpc;
                hdd_images[id].cylinders   = hdd[id].tracks;
                hdd_images[id].last_sector = (uint32_t) (full_size >> 9) - 1;
                hdd_images[id].loaded      = 1;
                return 1;
            }

            if (is_qcow2[0])
                is_qcow2[1] = image_is_qcow2(fn, 1);

            hdd_images[id].file = plat_fopen(fn, "rb+");
            if (hdd_images[id].file == NULL) {
                hdd_image_log("Unable to reopen created image\n");
                goto fail_raw;
            }
        } else {
            hdd_image_log("Failed for another reason\n");
            goto fail_raw;
        }
    }

    if (fseeko64(hdd_images[id].file, 0, SEEK_END) == -1)
        fatal("hdd_image_load(): Error seeking to the end of file\n");
    s = (uint64_t) ftello64(hdd_images[id].file);

    if (image_is_pc98_native(fn)) {
        hdd_image_info_t info = { 0 };
        const int        res  = parse_pc98_header(hdd_images[id].file, fn, s, &info);

        if (res != HDD_IMAGE_OK) {
            hdd_image_log("PC-98 image: Invalid header or truncated image\n");
            fclose(hdd_images[id].file);
            hdd_images[id].file = NULL;
            goto fail_image_path;
        }

        if (info.sector_size != 512u) {
            const int native_256b = (hdd[id].bus_type == HDD_BUS_SASI) || (hdd[id].bus_type == HDD_BUS_SCSI);
            const int ide_256b    = (hdd[id].bus_type == HDD_BUS_IDE) && (flags & HDD_LOAD_PC98_IDE_256B);

            if ((info.sector_size != 256u) || !(native_256b || ide_256b)) {
                hdd_image_log("PC-98 image: Unsupported sector size %u\n", info.sector_size);
                fclose(hdd_images[id].file);
                hdd_images[id].file = NULL;
                goto fail_image_path;
            }
            if (ide_256b && !pc98_ide_256b_geometry(&info)) {
                hdd_image_log("PC-98 image: 256-byte IDE image geometry out of range\n");
                fclose(hdd_images[id].file);
                hdd_images[id].file = NULL;
                goto fail_image_path;
            }
        }

        hdd_images[id].base        = info.base;
        hdd_images[id].sector_size = info.sector_size;
        hdd_images[id].spt         = info.spt;
        hdd_images[id].hpc         = info.heads;
        hdd_images[id].cylinders   = info.cylinders;
        hdd_images[id].type        = info.type;
        if (hdd[id].bus_type == HDD_BUS_SASI)
            hdd_images[id].sasi_padded = (uint8_t) sasi_detect_padded_512(hdd_images[id].file, info.base, info.spt, info.sector_size);

        hdd[id].spt    = info.spt;
        hdd[id].hpc    = info.heads;
        hdd[id].tracks = info.cylinders;
        full_size      = info.size_bytes;
    } else if (is_hdx[1]) {
        hdd_image_info_t info = { 0 };
        if (parse_hdx_header(hdd_images[id].file, s, &info) != HDD_IMAGE_OK) {
            hdd_image_log("HDX: Sector size is not 512 or invalid header\n");
            fclose(hdd_images[id].file);
            hdd_images[id].file = NULL;
            goto fail_image_path;
        }
        hdd_images[id].base        = info.base;
        hdd_images[id].sector_size = info.sector_size;
        hdd_images[id].spt         = info.spt;
        hdd_images[id].hpc         = info.heads;
        hdd_images[id].cylinders   = info.cylinders;
        hdd_images[id].type        = HDD_IMAGE_HDX;
        hdd[id].spt                = info.spt;
        hdd[id].hpc                = info.heads;
        hdd[id].tracks             = info.cylinders;
        full_size                  = info.size_bytes;
    } else if (is_qcow2[1]) {
        fclose(hdd_images[id].file);
        hdd_images[id].file = NULL;
        if (!hdd_image_load_qcow2(id, fn))
            goto fail_image_path;
        return 1;
    } else if (is_vhd[1]) {
        fclose(hdd_images[id].file);
        hdd_images[id].file = NULL;
        hdd_images[id].vhd  = mvhd_open(fn, (bool) 0, &vhd_error);
        if (hdd_images[id].vhd == NULL) {
            if (vhd_error == MVHD_ERR_FILE)
                fatal("hdd_image_load(): VHD: Error opening VHD file '%s': %s\n", fn, strerror(mvhd_errno));
            else
                fatal("hdd_image_load(): VHD: Error opening VHD file '%s': %s\n", fn, mvhd_strerr(vhd_error));
        } else if (vhd_error == MVHD_ERR_TIMESTAMP) {
            pclog("hdd_image_load(): VHD: Parent/child timestamp mismatch for VHD file '%s'\n", fn);
        }

        hdd[id].tracks        = hdd_images[id].vhd->footer.geom.cyl;
        hdd[id].hpc           = hdd_images[id].vhd->footer.geom.heads;
        hdd[id].spt           = hdd_images[id].vhd->footer.geom.spt;
        hdd[id].vhd_blocksize = (hdd_images[id].vhd->footer.disk_type == MVHD_TYPE_FIXED) ? 0 : (hdd_images[id].vhd->sparse.block_sz / MVHD_SECTOR_SIZE);
        if (hdd_images[id].vhd->parent && hdd_images[id].vhd->parent->filename[0])
            strncpy(hdd[id].vhd_parent, hdd_images[id].vhd->parent->filename, sizeof(hdd[id].vhd_parent) - 1);
        full_size                  = ((uint64_t) hdd[id].spt) * ((uint64_t) hdd[id].hpc) * ((uint64_t) hdd[id].tracks) << 9LL;
        hdd_images[id].type        = HDD_IMAGE_VHD;
        hdd_images[id].sector_size = 512u;
        hdd_images[id].spt         = hdd[id].spt;
        hdd_images[id].hpc         = hdd[id].hpc;
        hdd_images[id].cylinders   = hdd[id].tracks;
        hdd_images[id].last_sector = (uint32_t) (full_size >> 9) - 1;
        hdd_images[id].loaded      = 1;
        return 1;
    } else {
        full_size                  = ((uint64_t) hdd[id].spt) * ((uint64_t) hdd[id].hpc) * ((uint64_t) hdd[id].tracks) << 9LL;
        hdd_images[id].type        = HDD_IMAGE_RAW;
        hdd_images[id].sector_size = 512u;
        hdd_images[id].spt         = hdd[id].spt;
        hdd_images[id].hpc         = hdd[id].hpc;
        hdd_images[id].cylinders   = hdd[id].tracks;
    }

    if (s < (full_size + hdd_images[id].base))
        ret = prepare_new_hard_disk(id, full_size);
    else {
        const uint32_t ss          = hdd_image_sector_bytes(id);
        hdd_images[id].last_sector = (uint32_t) (full_size / ss) - 1;
        hdd_images[id].loaded      = 1;
        ret                        = 1;
    }

    /* From here on, data goes through positioned I/O (hdd_image_file_read/write());
       push out anything still in the stream's buffer first. */
    if (hdd_images[id].file && fflush(hdd_images[id].file) != 0)
        hdd_image_log("hdd_image_load(): Error flushing the image\n");

    return ret;

fail_image_path:
    if (hdd[id].bus_type != HDD_BUS_SASI)
        memset(hdd[id].fn, 0, sizeof(hdd[id].fn));

fail_raw:
    /* SASI requires accessible backing media. Keep its configured path so
       settings can still show the attachment and retry it on the next open. */
    if (hdd[id].bus_type == HDD_BUS_SASI)
        return 0;

    hdd_images[id].type        = HDD_IMAGE_RAW;
    hdd_images[id].sector_size = 512u;
    hdd_images[id].last_sector = (uint32_t) (((uint64_t) hdd[id].spt) * ((uint64_t) hdd[id].hpc) * ((uint64_t) hdd[id].tracks)) - 1;
    return 1;
}

int
hdd_image_load(int id)
{
    return hdd_image_load_ex(id, 0);
}

int
hdd_image_seek(int id, uint32_t sector)
{
    const uint32_t ss   = hdd_image_sector_bytes(id);
    const uint64_t addr = (uint64_t) sector * ss;

    hdd_images[id].pos = sector;
    if (hdd_images[id].type == HDD_IMAGE_86H)
        return sector <= hdd_images[id].last_sector ? 0 : -1;
    if ((hdd_images[id].type != HDD_IMAGE_VHD) && (hdd_images[id].type != HDD_IMAGE_QCOW2)) {
        if (!hdd_images[id].file || (fseeko64(hdd_images[id].file, (int64_t) (addr + hdd_images[id].base), SEEK_SET) == -1)) {
            hdd_image_log("hdd_image_seek(): Error seeking\n");
            return -1;
        }
    }

    return 0;
}

#if defined(PHYSICAL_STORAGE) && !defined(IS_TEST)
static int
magnetic_sectors(int id,uint32_t sector,uint32_t count,uint8_t *buffer,int write)
{
    if(id<0 || id>=HDD_NUM || hdd_image_sector_bytes(id)!=512 ||
       (hdd[id].bus_type!=HDD_BUS_MFM && hdd[id].bus_type!=HDD_BUS_IDE))return 0;
    return storage_physics_sectors(id,hdd[id].hpc,hdd[id].spt,hdd[id].tracks,sector,count,buffer,write,
        hdd[id].bus_type != HDD_BUS_MFM || hdd_images[id].is_block_device || hdd[id].raw_device ? NULL : hdd[id].fn,
        hdd_images[id].read_only || hdd[id].wp, hdd[id].create_86d);
}

static int track_requested(int id)
{
    return storage_track_mode() && id>=0 && id<HDD_NUM && hdd[id].bus_type==HDD_BUS_MFM &&
           !hdd[id].raw_device && !hdd_images[id].is_block_device && hdd_image_sector_bytes(id)==512;
}

int hdd_image_track_active(uint8_t id)
{
    if(!track_requested(id))return 0;
    if(!storage_track_attached(id))magnetic_sectors(id,0,1,NULL,1);
    return storage_track_attached(id);
}
int hdd_image_track_error(uint8_t id){return storage_track_fault(id);}
int hdd_image_track_precomp(uint8_t id,int cylinder)
{
    if(!hdd_image_track_active(id))return 0;
    storage_track_controller(id,cylinder);return 1;
}
double hdd_image_index_delay(uint8_t id,uint32_t lba,double after_us)
{
    return hdd_image_track_active(id)?storage_track_delay(id,lba,after_us):0;
}
#endif

int
hdd_image_read_backend(int id, uint32_t sector, uint32_t count, uint8_t *buffer)
{
    int            non_transferred_sectors;
    const uint32_t ss = hdd_image_sector_bytes(id);

#ifndef IS_TEST
    if (HDD_IS_RDISK_SLOT(id))
        return rdisk_ata_read(id - HDD_NUM, sector, count, buffer);
#endif

    if (hdd_images[id].type == HDD_IMAGE_QCOW2) {
        const int res = qcow2_read(hdd_images[id].qcow2, (uint64_t) sector << 9, buffer, (size_t) count << 9);
        hdd_images[id].pos = (res == QCOW2_OK) ? (sector + count) : sector;
        if (res != QCOW2_OK) {
            hdd_image_log("Hard disk image %i: QCOW2 read error: %s\n", id, qcow2_strerror(res));
            return -1;
        }
    } else if (hdd_images[id].type == HDD_IMAGE_VHD) {
        hdd_images[id].vhd->error = 0;
        non_transferred_sectors   = mvhd_read_sectors(hdd_images[id].vhd, sector, count, buffer);
        hdd_images[id].pos        = sector + count - non_transferred_sectors - 1;
        if (hdd_images[id].vhd->error || non_transferred_sectors)
            return -1;
    } else {
        if (hdd_image_file_read(id, ((uint64_t) sector * ss) + hdd_images[id].base, buffer,
                                (size_t) count * ss) < 0) {
            hdd_image_log("Hard disk image %i: Read error\n", id);
            return -1;
        }

        hdd_images[id].pos = sector + count;
    }

    return 0;
}

int
hdd_image_finish_read(int id, uint32_t sector, uint32_t count, uint8_t *buffer)
{
#if defined(PHYSICAL_STORAGE) && !defined(IS_TEST)
    if (magnetic_sectors(id, sector, count, buffer, 0) < 0) {
        /* No raw image data may escape through a failed device transfer. */
        memset(buffer, 0, (size_t) count * 512);
        return -1;
    }
#else
    (void) id;
    (void) sector;
    (void) count;
    (void) buffer;
#endif
    return 0;
}

int
hdd_image_read(int id, uint32_t sector, uint32_t count, uint8_t *buffer)
{
#if defined(PHYSICAL_STORAGE) && !defined(IS_TEST)
    if(track_requested(id)){
        if(!hdd_image_track_active(id))return -1;
        int rc=magnetic_sectors(id,sector,count,buffer,0);
        if(!rc)hdd_images[id].pos=sector+count;
        return rc;
    }
#endif
    int ret = hdd_image_read_backend(id, sector, count, buffer);
    return ret ? ret : hdd_image_finish_read(id, sector, count, buffer);
}

uint32_t
hdd_image_get_last_sector(int id)
{
#ifndef IS_TEST
    if (HDD_IS_RDISK_SLOT(id))
        return rdisk_ata_last_sector(id - HDD_NUM);
#endif

    return hdd_images[id].last_sector;
}

static uint32_t
hdd_image_transfer_count(int id, uint32_t sector, uint32_t count)
{
    /* last_sector is an inclusive LBA.  Use 64 bits so a full 32-bit
     * address space can be represented without wrapping the capacity. */
    const uint64_t sectors = (uint64_t) hdd_image_get_last_sector(id) + 1u;
    if (sector >= sectors)
        return 0;
    return (sectors - sector < count) ? (uint32_t) (sectors - sector) : count;
}

int
hdd_image_read_ex(int id, uint32_t sector, uint32_t count, uint8_t *buffer)
{
    const uint32_t transfer_sectors = hdd_image_transfer_count(id, sector, count);

    if (transfer_sectors && hdd_image_read(id, sector, transfer_sectors, buffer) < 0)
        return -1;

    if (count != transfer_sectors)
        return 1;
    return 0;
}

/* A QCOW2 image that found corruption, or failed a metadata update, takes
   no more writes; the disk follows it and the user is told once. */
static void
hdd_image_qcow2_failed(int id)
{
    const int reason = qcow2_get_read_only_reason(hdd_images[id].qcow2);

    if (hdd_images[id].read_only || !(reason & ~QCOW2_RO_REQUESTED))
        return;
    hdd_images[id].read_only = 1;
    pclog("Hard disk image %i: QCOW2 image is now read-only\n", id);
#ifndef IS_TEST
    {
        char message[MAX_IMAGE_PATH_LEN + 256];

        snprintf(message, sizeof(message),
                 (reason & QCOW2_RO_CORRUPT)
                     ? "The hard disk image\n%s\nis corrupt and has been made read-only to protect its data.\n\n"
                       "'qemu-img check -r all' can repair it."
                     : "Writing to the hard disk image\n%s\nfailed; it has been made read-only for this session.",
                 hdd[id].fn);
        ui_msgbox(MBX_ERROR, message);
    }
#endif
}

static int
write_backend(int id, uint32_t sector, uint32_t count, uint8_t *buffer)
{
    int            non_transferred_sectors;
    const uint32_t ss = hdd_image_sector_bytes(id);

#ifndef IS_TEST
    if (HDD_IS_RDISK_SLOT(id))
        return rdisk_ata_write(id - HDD_NUM, sector, count, buffer);
#endif

    if (hdd_images[id].read_only || hdd[id].wp)
        return -1;

#if defined(PHYSICAL_STORAGE) && !defined(IS_TEST)
    if (magnetic_sectors(id,sector,count,NULL,1)<0)return -1;
#endif
    if (hdd_images[id].type == HDD_IMAGE_QCOW2) {
        int res = qcow2_write(hdd_images[id].qcow2, (uint64_t) sector << 9, buffer, (size_t) count << 9);
        if (res == QCOW2_OK)
            res = qcow2_flush(hdd_images[id].qcow2);
        hdd_images[id].pos = (res == QCOW2_OK) ? (sector + count) : sector;
        if (res != QCOW2_OK) {
            hdd_image_log("Hard disk image %i: QCOW2 write error: %s\n", id, qcow2_strerror(res));
            hdd_image_qcow2_failed(id);
            return -1;
        }
    } else if (hdd_images[id].type == HDD_IMAGE_VHD) {
        hdd_images[id].vhd->error = 0;
        non_transferred_sectors   = mvhd_write_sectors(hdd_images[id].vhd, sector, count, buffer);
        hdd_images[id].pos        = sector + count - non_transferred_sectors - 1;
        if (hdd_images[id].vhd->error || non_transferred_sectors)
            return -1;
    } else {
        if (hdd_image_file_write(id, ((uint64_t) sector * ss) + hdd_images[id].base, buffer,
                                 (size_t) count * ss) < 0) {
            hdd_image_log("Hard disk image %i: Write error\n", id);
            return -1;
        }

        hdd_images[id].pos = sector + count;
    }

    return 0;
}

#if defined(PHYSICAL_STORAGE) && !defined(IS_TEST)
int hdd_image_track_mirror(void *user,uint32_t first,unsigned count,const uint8_t *data)
{
    uint8_t id=(uint8_t)(uintptr_t)user;
    return id<HDD_NUM && write_backend(id,first,count,(uint8_t *)data)==0 && !hdd_image_flush(id);
}
#endif

int
hdd_image_write(int id, uint32_t sector, uint32_t count, uint8_t *buffer)
{
#if defined(PHYSICAL_STORAGE) && !defined(IS_TEST)
    if(track_requested(id)){
        if(hdd_images[id].read_only||hdd[id].wp||!hdd_image_track_active(id)||
           magnetic_sectors(id,sector,count,buffer,1)<0)return -1;
        return 0; /* Mirrored and flushed by the track commit callback. */
    }
#endif
    int rc=write_backend(id,sector,count,buffer);
#if defined(PHYSICAL_STORAGE) && !defined(IS_TEST)
    if(!rc)return magnetic_sectors(id,sector,count,buffer,1);
#endif
    return rc;
}

#if defined(PHYSICAL_STORAGE) && !defined(IS_TEST)
int hdd_image_format_track(uint8_t id,uint32_t first,uint32_t count,const uint8_t *table)
{
    if(!track_requested(id))return hdd_image_zero(id,first,count);
    if(!hdd_image_track_active(id)||hdd_images[id].read_only||hdd[id].wp||
       !count||count!=hdd[id].spt||count>64||!table)return -1;
    if(magnetic_sectors(id,first,count,(uint8_t *)table,2)<0)return -1;
    return 0;
}
#endif

int
hdd_image_write_ex(int id, uint32_t sector, uint32_t count, uint8_t *buffer)
{
    const uint32_t transfer_sectors = hdd_image_transfer_count(id, sector, count);

    if (transfer_sectors && hdd_image_write(id, sector, transfer_sectors, buffer) < 0)
        return -1;

    if (count != transfer_sectors)
        return 1;
    return 0;
}

int
hdd_image_zero(int id, uint32_t sector, uint32_t count)
{
    const uint32_t ss = hdd_image_sector_bytes(id);

#ifndef IS_TEST
    if (HDD_IS_RDISK_SLOT(id))
        return rdisk_ata_zero(id - HDD_NUM, sector, count);
#endif

    if (hdd_images[id].read_only || hdd[id].wp)
        return -1;

#if defined(PHYSICAL_STORAGE) && !defined(IS_TEST)
    if(track_requested(id)){
        if(!hdd[id].spt||hdd[id].spt>64)return -1;
        uint8_t order[128]={0};
        for(unsigned j=0;j<hdd[id].spt;j++)order[2*j+1]=j+1;
        while(count){
            unsigned n=1;
            if(!(sector%hdd[id].spt)&&count>=hdd[id].spt){
                n=hdd[id].spt;
                if(hdd_image_format_track(id,sector,n,order)<0)return -1;
            }else if(hdd_image_write(id,sector,1,(uint8_t *)zero_block)<0)return -1;
            sector+=n;count-=n;
        }
        return 0;
    }
    if (magnetic_sectors(id,sector,count,NULL,1)<0)return -1;
#endif
    if (hdd_images[id].type == HDD_IMAGE_QCOW2) {
        int res = qcow2_write_zeroes(hdd_images[id].qcow2, (uint64_t) sector << 9, (uint64_t) count << 9);
        if (res == QCOW2_OK)
            res = qcow2_flush(hdd_images[id].qcow2);
        hdd_images[id].pos = (res == QCOW2_OK) ? (sector + count) : sector;
        if (res != QCOW2_OK) {
            hdd_image_log("Hard disk image %i: QCOW2 zero error: %s\n", id, qcow2_strerror(res));
            hdd_image_qcow2_failed(id);
            return -1;
        }
    } else if (hdd_images[id].type == HDD_IMAGE_VHD) {
        hdd_images[id].vhd->error   = 0;
        int non_transferred_sectors = mvhd_format_sectors(hdd_images[id].vhd, sector, count);
        hdd_images[id].pos          = sector + count - non_transferred_sectors - 1;
        if (hdd_images[id].vhd->error || non_transferred_sectors)
            return -1;
    } else {
        uint64_t off  = ((uint64_t) sector * ss) + hdd_images[id].base;
        uint64_t left = (uint64_t) count * ss;

        while (left) {
            const size_t chunk = (left > sizeof(zero_block)) ? sizeof(zero_block) : (size_t) left;

            if (hdd_image_file_write(id, off, zero_block, chunk) < 0) {
                hdd_image_log("Hard disk image %i: Zero error\n", id);
                return -1;
            }
            off += chunk;
            left -= chunk;
        }

        hdd_images[id].pos = sector + count;
    }

#if defined(PHYSICAL_STORAGE) && !defined(IS_TEST)
    while(count){
        uint32_t n=count>128?128:count;
        if(magnetic_sectors(id,sector,n,(uint8_t *)zero_block,1)<0)return -1;
        sector+=n;count-=n;
    }
#endif
    return 0;
}

int
hdd_image_zero_ex(int id, uint32_t sector, uint32_t count)
{
    const uint32_t transfer_sectors = hdd_image_transfer_count(id, sector, count);

    if (transfer_sectors && hdd_image_zero(id, sector, transfer_sectors) < 0)
        return -1;

    if (count != transfer_sectors)
        return 1;
    return 0;
}

uint32_t
hdd_image_get_pos(int id)
{
    return hdd_images[id].pos;
}

uint8_t
hdd_image_get_type(int id)
{
    return hdd_images[id].type;
}

uint32_t
hdd_image_get_sector_size(int id)
{
    return hdd_image_sector_bytes(id);
}

int
hdd_image_is_loaded(int id)
{
    return hdd_images[id].loaded;
}

int
hdd_image_is_read_only(int id)
{
    return hdd_images[id].read_only ? 1 : 0;
}

uint32_t
hdd_image_sasi_blocks(int id, uint32_t bios_spt)
{
    if (!hdd_images[id].loaded || !bios_spt)
        return 0u;

    const uint32_t ss     = hdd_image_sector_bytes(id);
    const uint64_t blocks = (uint64_t) hdd_images[id].last_sector + 1u;

    if (ss == 256u)
        return blocks <= UINT32_MAX ? (uint32_t) blocks : 0u;

    if (ss != 512u)
        return 0u;

    if (hdd_images[id].sasi_padded) {
        const uint32_t spt = hdd_images[id].spt;
        if (!spt || (blocks % spt) != 0u || ((uint64_t) spt * ss) < ((uint64_t) bios_spt * 256u))
            return 0u;
        const uint64_t tracks       = blocks / spt;
        const uint64_t sasi_blocks  = tracks * bios_spt;
        return sasi_blocks <= UINT32_MAX ? (uint32_t) sasi_blocks : 0u;
    }

    const uint64_t blocks256 = blocks * 2u;
    return blocks256 <= UINT32_MAX ? (uint32_t) blocks256 : 0u;
}

int
hdd_image_sasi_read(int id, uint32_t lba, uint32_t count, uint32_t bios_spt, uint8_t *buffer)
{
    if (!hdd_images[id].loaded || !count || !buffer)
        return 0;

    const uint32_t ss = hdd_image_sector_bytes(id);
    if (ss == 256u) {
        const uint32_t blocks = hdd_image_sasi_blocks(id, bios_spt);
        if (!blocks || lba >= blocks || count > blocks - lba)
            return 0;
        return hdd_image_read(id, lba, count, buffer) == 0;
    }

    if (ss != 512u)
        return 0;

    const uint32_t blocks = hdd_image_sasi_blocks(id, bios_spt);
    if (!blocks || lba >= blocks || count > blocks - lba)
        return 0;

    if (hdd_images[id].sasi_padded) {
        if (!hdd_images[id].file)
            return 0;
        while (count) {
            const uint32_t track = lba / bios_spt;
            const uint32_t slot  = lba % bios_spt;
            uint32_t       chunk = bios_spt - slot;
            if (chunk > count)
                chunk = count;

            const uint64_t off = (uint64_t) hdd_images[id].base +
                                 (uint64_t) track * hdd_images[id].spt * 512ULL +
                                 (uint64_t) slot * 256ULL;
            if (hdd_image_file_read(id, off, buffer, (size_t) chunk * 256u) < 0)
                return 0;

            lba += chunk;
            count -= chunk;
            buffer += (size_t) chunk * 256u;
        }
        return 1;
    }

    uint8_t sec512[512];
    while (count) {
        const uint32_t sector = lba >> 1;
        if (hdd_image_read(id, sector, 1u, sec512) < 0)
            return 0;

        if ((lba & 1u) == 0u && count >= 2u) {
            memcpy(buffer, sec512, 512u);
            lba += 2u;
            count -= 2u;
            buffer += 512u;
        } else {
            memcpy(buffer, sec512 + ((lba & 1u) * 256u), 256u);
            lba += 1u;
            count -= 1u;
            buffer += 256u;
        }
    }
    return 1;
}

int
hdd_image_sasi_write(int id, uint32_t lba, uint32_t count, uint32_t bios_spt, const uint8_t *buffer)
{
    if (!hdd_images[id].loaded || !count || !buffer || hdd_images[id].read_only || hdd[id].wp)
        return 0;

    const uint32_t ss = hdd_image_sector_bytes(id);
    if (ss == 256u) {
        const uint32_t blocks = hdd_image_sasi_blocks(id, bios_spt);
        if (!blocks || lba >= blocks || count > blocks - lba)
            return 0;
        return hdd_image_write(id, lba, count, (uint8_t *) buffer) == 0;
    }

    if (ss != 512u)
        return 0;

    const uint32_t blocks = hdd_image_sasi_blocks(id, bios_spt);
    if (!blocks || lba >= blocks || count > blocks - lba)
        return 0;

    if (hdd_images[id].sasi_padded) {
        if (!hdd_images[id].file)
            return 0;
        while (count) {
            const uint32_t track = lba / bios_spt;
            const uint32_t slot  = lba % bios_spt;
            uint32_t       chunk = bios_spt - slot;
            if (chunk > count)
                chunk = count;

            const uint64_t off = (uint64_t) hdd_images[id].base +
                                 (uint64_t) track * hdd_images[id].spt * 512ULL +
                                 (uint64_t) slot * 256ULL;
            if (hdd_image_file_write(id, off, buffer, (size_t) chunk * 256u) < 0)
                return 0;

            lba += chunk;
            count -= chunk;
            buffer += (size_t) chunk * 256u;
        }
        return 1;
    }

    uint8_t sec512[512];
    while (count) {
        const uint32_t sector = lba >> 1;
        if ((lba & 1u) == 0u && count >= 2u) {
            memcpy(sec512, buffer, 512u);
            if (hdd_image_write(id, sector, 1u, sec512) < 0)
                return 0;
            lba += 2u;
            count -= 2u;
            buffer += 512u;
        } else {
            if (hdd_image_read(id, sector, 1u, sec512) < 0)
                return 0;
            memcpy(sec512 + ((lba & 1u) * 256u), buffer, 256u);
            if (hdd_image_write(id, sector, 1u, sec512) < 0)
                return 0;
            lba += 1u;
            count -= 1u;
            buffer += 256u;
        }
    }
    return 1;
}

void
hdd_image_unload(int id, UNUSED(int fn_preserve))
{
    if (strlen(hdd[id].fn) == 0)
        return;

    if (hdd_images[id].loaded) {
        hdd_image_close_backend(id);
        hdd_images[id].loaded = 0;
    }

    hdd_images[id].last_sector = -1;

    memset(hdd[id].fn, 0, sizeof(hdd[id].fn));
}

void
hdd_image_close(int id)
{
#if defined(PHYSICAL_STORAGE) && !defined(IS_TEST)
    storage_physics_unmount(id);
#endif
    hdd_image_log("hdd_image_close(%i)\n", id);

    if (!hdd_images[id].loaded)
        return;

    if (hdd_images[id].locked_drives) {
        plat_unlock_volumes(hdd_images[id].locked_drives);
        hdd_images[id].locked_drives = NULL;
    }

    hdd_image_close_backend(id);

    memset(&hdd_images[id], 0, sizeof(hdd_image_t));
    hdd_images[id].loaded = 0;
}

void
hdd_image_sync(int id)
{
    if (!hdd_images[id].loaded)
        return;

    if (hdd_images[id].file != NULL)
        fflush(hdd_images[id].file);
    else if (hdd_images[id].qcow2 != NULL)
        qcow2_flush(hdd_images[id].qcow2);
}

/* The guest's FLUSH CACHE or SYNCHRONIZE CACHE: the buffered writes go to
   the operating system, which outlives a crash of the emulator but not of
   the host. A disk with safe writes takes a full sync point, which would
   also wait for the host disk if sync points did (qcow2_file_sync()); for
   now none does. */
int
hdd_image_flush(int id)
{
    const int durable = (id < HDD_NUM) && hdd[id].safe_writes;
    int       ret     = QCOW2_OK;

    if ((id >= HDD_NUM) || !hdd_images[id].loaded || hdd_images[id].read_only)
        return 0;

    if (hdd_images[id].qcow2 != NULL)
        ret = durable ? qcow2_sync(hdd_images[id].qcow2) : qcow2_flush(hdd_images[id].qcow2);
    else {
        FILE *fp = (hdd_images[id].vhd != NULL) ? hdd_images[id].vhd->f : hdd_images[id].file;

        if (fp != NULL)
            ret = durable ? qcow2_sync_stream(fp) : ((fflush(fp) == 0) ? QCOW2_OK : QCOW2_ERR_IO);
    }
    return (ret == QCOW2_OK) ? 0 : -1;
}

int
hdd_image_discard(int id, uint32_t sector, uint32_t count)
{
    int res;

    if ((id >= HDD_NUM) || !hdd_images[id].loaded || hdd_images[id].read_only || hdd[id].wp)
        return -1;
    if (hdd_images[id].type != HDD_IMAGE_QCOW2)
        return 0; /* Nothing to release; the data stays. */

    res = qcow2_discard(hdd_images[id].qcow2, (uint64_t) sector << 9, (uint64_t) count << 9);
    if (res == QCOW2_OK)
        res = qcow2_flush(hdd_images[id].qcow2);
    if (res != QCOW2_OK) {
        hdd_image_qcow2_failed(id);
        return -1;
    }
    return 0;
}

static void
append(char *buf, size_t size, const char *fmt, ...)
{
    const size_t len = strlen(buf);
    va_list      ap;

    if (len + 1 >= size)
        return;
    va_start(ap, fmt);
    vsnprintf(buf + len, size - len, fmt, ap);
    va_end(ap);
}

int
hdd_image_describe(const char *path, char *buf, size_t size)
{
    qcow2_open_options_t options;
    qcow2_info_t         info;
    qcow2_t             *q;
    int                  error = 0;

    if (!buf || !size)
        return 0;
    buf[0] = '\0';
    if (!path || !image_is_qcow2(path, 1))
        return 0;

    /* No questions here. */
    options = qcow2_options(-1, 1);
    q       = qcow2_open_ex(path, &options, &error);
    if (!q) {
        options.skip_backing = 1;
        if ((error == QCOW2_ERR_BACKING) && ((q = qcow2_open_ex(path, &options, &error)) != NULL)) {
            snprintf(buf, size, "QCOW2; parent image missing: %s", qcow2_get_backing_name(q));
            qcow2_close(q);
        } else
            snprintf(buf, size, "QCOW2; cannot be opened: %s", qcow2_strerror(error));
        return 1;
    }

    qcow2_get_info(q, &info);
    snprintf(buf, size, "QCOW2 version %i, %u KiB clusters%s, %i-bit reference counts", info.version,
             (unsigned) (info.cluster_size >> 10), info.extended_l2 ? " with subclusters" : "", info.refcount_bits);
    if (info.compression_type == 1)
        append(buf, size, ", zstd");
    if (info.data_file)
        append(buf, size, "\nData file: %s%s", info.data_file, info.data_file_raw ? " (raw)" : "");
    if (info.snapshots)
        append(buf, size, "\n%u snapshot%s", (unsigned) info.snapshots, (info.snapshots == 1) ? "" : "s");
    if (info.bitmaps)
        append(buf, size, "\n%u dirty bitmap%s", (unsigned) info.bitmaps, (info.bitmaps == 1) ? "" : "s");

    /* The backing chain, as far as it is QCOW2. */
    for (const qcow2_t *link = q; link; link = qcow2_get_backing(link)) {
        qcow2_info_t li;

        qcow2_get_info(link, &li);
        if (li.backing_path)
            append(buf, size, "\n%s %s (%s)", (link == q) ? "Parent:" : "  then", li.backing_path,
                   li.backing_format ? li.backing_format : "?");
    }

    qcow2_close(q);
    return 1;
}

int
hdd_image_qcow2_backing_name(const char *path, char *buf, size_t size)
{
    qcow2_open_options_t options;
    qcow2_t             *q;
    int                  error = 0;

    memset(&options, 0, sizeof(options));
    options.read_only    = 1;
    options.skip_backing = 1;
    q                    = qcow2_open_ex(path, &options, &error);
    if (!q)
        return qcow2_result_to_hdd(error);
    snprintf(buf, size, "%s", qcow2_get_backing_name(q) ? qcow2_get_backing_name(q) : "");
    qcow2_close(q);
    return HDD_IMAGE_OK;
}

int
hdd_image_qcow2_relink(const char *path, const char *new_parent)
{
    qcow2_open_options_t options = qcow2_options(-1, 0);
    qcow2_t             *q;
    int                  error = 0;
    int                  res;

    if (!path || !new_parent || !*new_parent)
        return HDD_IMAGE_ERR_INVALID_PARAM;
    if (!qcow2_parent_supported(new_parent))
        return HDD_IMAGE_ERR_UNSUPPORTED;

    options.skip_backing = 1;
    q                    = qcow2_open_ex(path, &options, &error);
    if (!q)
        return qcow2_result_to_hdd(error);
    res = qcow2_set_backing(q, qcow2_backing_reference(path, new_parent), NULL);
    qcow2_close(q);
    if (res != QCOW2_OK) {
        hdd_image_log("QCOW2: Could not relink '%s' to '%s': %s\n", path, new_parent, qcow2_strerror(res));
    }
    return qcow2_result_to_hdd(res);
}

void
hdd_image_sync_all(void)
{
    hdd_image_log("hdd_image_sync_all: syncing all disk images\n");
    for (uint8_t i = 0; i < HDD_NUM; i++) {
        if (hdd_images[i].loaded)
            hdd_image_sync(i);
    }
}
