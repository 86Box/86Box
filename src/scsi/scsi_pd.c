/*
 * 86Box    A hypervisor and IBM PC system emulator that specializes in
 *          running old operating systems and software designed for IBM
 *          PC systems and compatibles from 1981 through fairly recent
 *          system designs based on the PCI bus.
 *
 *          This file is part of the 86Box distribution.
 *
 *          Phase-change Dual (PD) drive rewritable LUN implementation,
 *          cloned/adapted from the removable disk (RDISK) SCSI/ATAPI engine.
 *          Keeps the 512-byte rewritable PD LUN separate from scsi_cdrom.c.
 *
 * Authors: Cacodemon345
 *
 *          Copyright 2026 Cacodemon345.
 */
#ifdef ENABLE_SCSI_PD_LOG
#include <stdarg.h>
#endif
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <86box/86box.h>
#include <86box/timer.h>
#include <86box/cdrom.h>
#include <86box/device.h>
#include <86box/log.h>
#include <86box/path.h>
#include <86box/plat.h>
#include <86box/scsi.h>
#include <86box/scsi_device.h>
#include <86box/hdc_ide.h>
#include <86box/hdd.h>
#include <86box/scsi_cdrom.h>
#include <86box/scsi_pd.h>
#include <86box/ui.h>

#ifdef _WIN32
#    include <windows.h>
#    include <io.h>
#else
#    include <unistd.h>
#endif

#define PD_SENSE_DATA_PROTECT   0x07
#define PD_ASC_WRITE_PROTECTED  0x27
#define PD_ASC_MEDIUM_REMOVAL   0x53

#define PD_MS_PAGE_RBAC         0x1b
#define PD_MS_PAGE_TIMER_PROT   0x1c
#define PD_MS_PAGE_OP_MODE      0x20

typedef struct scsi_pd_t {
    scsi_cdrom_t      *parent;
    void              *log;
    FILE              *fp;

    uint32_t           medium_size; /* Total 512-byte sectors */
    uint8_t            read_only;   /* Hardware WP tab or read-only file */
    uint8_t            soft_wp;     /* Software WP (Mode Page 0x1C SWPP) */
    uint8_t            prevent;     /* Tray lock state for PD LUN */
    uint8_t            cd_lun;      /* 0 for ATAPI, 1 for SCSI TWO-LUN */
    uint8_t            pd_lun;      /* 1 for ATAPI, 0 for SCSI TWO-LUN */
    uint8_t            pd_pdt;      /* 0x07 Optical Memory Device */

    uint8_t            sense[256];
    mode_sense_pages_t ms_pages_saved;

    int                unit_attention;
    int                transition;

    uint32_t           sector_pos;
    uint32_t           sector_len;
    int                requested_blocks;
} scsi_pd_t;

#define pd_sense_error pd->sense[0]
#define pd_sense_key   pd->sense[2]
#define pd_sense_asc   pd->sense[12]
#define pd_sense_ascq  pd->sense[13]

#ifdef ENABLE_SCSI_PD_LOG
int scsi_pd_do_log = ENABLE_SCSI_PD_LOG;

static void
pd_log(void *priv, const char *fmt, ...)
{
    if (scsi_pd_do_log) {
        va_list ap;
        va_start(ap, fmt);
        log_out(priv, fmt, ap);
        va_end(ap);
    }
}
#else
#    define pd_log(priv, fmt, ...)
#endif

static const uint8_t pd_command_flags[0x100] = {
    [0x00]          = IMPLEMENTED | CHECK_READY,
    [0x01]          = IMPLEMENTED | ALLOW_UA | SCSI_ONLY,
    [0x03]          = IMPLEMENTED | ALLOW_UA,
    [0x04]          = IMPLEMENTED | CHECK_READY,
    [0x08]          = IMPLEMENTED | CHECK_READY,
    [0x0a ... 0x0b] = IMPLEMENTED | CHECK_READY,
    [0x12]          = IMPLEMENTED | ALLOW_UA,
    [0x13]          = IMPLEMENTED | CHECK_READY,
    [0x15]          = IMPLEMENTED,
    [0x16 ... 0x17] = IMPLEMENTED | SCSI_ONLY,
    [0x1a]          = IMPLEMENTED,
    [0x1b]          = IMPLEMENTED,
    [0x1d]          = IMPLEMENTED,
    [0x1e]          = IMPLEMENTED,
    [0x23]          = IMPLEMENTED,
    [0x25]          = IMPLEMENTED | CHECK_READY,
    [0x28]          = IMPLEMENTED | CHECK_READY,
    [0x2a ... 0x2b] = IMPLEMENTED | CHECK_READY,
    [0x2e ... 0x2f] = IMPLEMENTED | CHECK_READY,
    [0x35]          = IMPLEMENTED | CHECK_READY,
    [0x55]          = IMPLEMENTED,
    [0x5a]          = IMPLEMENTED,
    [0xa8]          = IMPLEMENTED | CHECK_READY,
    [0xaa]          = IMPLEMENTED | CHECK_READY,
    [0xae ... 0xaf] = IMPLEMENTED | CHECK_READY,
    [0xbd]          = IMPLEMENTED
};

static const uint64_t pd_ms_page_flags = (GPMODEP_R_W_ERROR_PAGE | GPMODEP_FLEXIBLE_DISK_PAGE |
                                          (1ULL << PD_MS_PAGE_RBAC) | (1ULL << PD_MS_PAGE_TIMER_PROT) |
                                          (1ULL << PD_MS_PAGE_OP_MODE) | GPMODEP_ALL_PAGES);

static const mode_sense_pages_t pd_ms_pages_default = {
    {
        [0x01] = { GPMODE_R_W_ERROR_PAGE,     0x0a, 0xc0, 0x05, 0x00, 0x00, 0x00, 0x00,
                   0x05,                      0x00, 0x00, 0x00 },
        [0x05] = { GPMODE_FLEXIBLE_DISK_PAGE, 0x1e, 0x13, 0x88, 0x40, 0x20, 0x02, 0x00,
                   0x02,                      0x76, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
                   0x00,                      0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
                   0x00,                      0x00, 0x00, 0x00, 0x0b, 0xb8, 0x00, 0x00 },
        [0x1b] = { PD_MS_PAGE_RBAC,           0x0a, 0x00, 0xc2, 0x00, 0x00, 0x00, 0x00,
                   0x00,                      0x00, 0x00, 0x00 },
        [0x1c] = { PD_MS_PAGE_TIMER_PROT,     0x06, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00 },
        [0x20] = { PD_MS_PAGE_OP_MODE,        0x12, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
                   0x00,                      0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
                   0x00,                      0x00, 0x00, 0x00 }
    }
};

static const mode_sense_pages_t pd_ms_pages_changeable = {
    {
        [0x01] = { GPMODE_R_W_ERROR_PAGE,     0x0a, 0xff, 0xff, 0x00, 0x00, 0x00, 0x00,
                   0xff,                      0x00, 0x00, 0x00 },
        [0x05] = { GPMODE_FLEXIBLE_DISK_PAGE, 0x1e, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
                   0x00,                      0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
                   0x00,                      0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
                   0x00,                      0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00 },
        [0x1b] = { PD_MS_PAGE_RBAC,           0x0a, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
                   0x00,                      0x00, 0x00, 0x00 },
        [0x1c] = { PD_MS_PAGE_TIMER_PROT,     0x06, 0x00, 0x0f, 0x03, 0x00, 0x00, 0x00 },
        [0x20] = { PD_MS_PAGE_OP_MODE,        0x12, 0x01, 0x00, 0x00, 0x00, 0x00, 0x00,
                   0x00,                      0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
                   0x00,                      0x00, 0x00, 0x00 }
    }
};

static const char *
pd_strip_wp(const char *fn, int *force_wp)
{
    if (force_wp != NULL)
        *force_wp = 0;

    if ((fn != NULL) && (strstr(fn, "wp://") == fn)) {
        if (force_wp != NULL)
            *force_wp = 1;
        return fn + 5;
    }

    return fn;
}

int
cdrom_image_is_pd(const char *fn)
{
    const char *path = pd_strip_wp(fn, NULL);
    const char *ext;

    if ((path == NULL) || (path[0] == '\0'))
        return 0;

    if ((strstr(path, "ioctl://") == path) ||
        (strstr(path, "hsf://") == path) ||
        (strstr(path, "udf://") == path))
        return 0;

    ext = path_get_extension((char *) path);
    if (!strcasecmp(ext, "pd") || !strcasecmp(ext, "pdi"))
        return 1;

    if (!strcasecmp(ext, "img")) {
        FILE   *fp = plat_fopen64(path, "rb");
        int64_t sz;
        uint8_t hdr[16];

        if (fp == NULL)
            return 0;

        if (fseeko64(fp, 0, SEEK_END) != 0) {
            fclose(fp);
            return 0;
        }
        sz = ftello64(fp);
        if ((sz < PD_SECTOR_SIZE) || ((sz % PD_SECTOR_SIZE) != 0) ||
            ((uint64_t) sz > (uint64_t) PD_MAX_SECTORS * PD_SECTOR_SIZE)) {
            fclose(fp);
            return 0;
        }

        /* Reject raw 2352-byte CD sync header. */
        if ((fseeko64(fp, 0, SEEK_SET) == 0) && (fread(hdr, 1, 12, fp) == 12)) {
            static const uint8_t sync[12] = { 0x00, 0xff, 0xff, 0xff, 0xff, 0xff,
                                              0xff, 0xff, 0xff, 0xff, 0xff, 0x00 };
            if (memcmp(hdr, sync, 12) == 0) {
                fclose(fp);
                return 0;
            }
        }

        /* Reject ISO 9660 / High Sierra / UDF optical images. */
        if ((sz >= (int64_t) (17 * COOKED_SECTOR_SIZE)) &&
            (fseeko64(fp, (int64_t) (16 * COOKED_SECTOR_SIZE), SEEK_SET) == 0) &&
            (fread(hdr, 1, 16, fp) == 16)) {
            if (((hdr[0] == 1) && (memcmp(&hdr[1], "CD001", 5) == 0)) ||
                ((hdr[8] == 1) && (memcmp(&hdr[9], "CDROM", 5) == 0)) ||
                ((hdr[0] == 0) && (memcmp(&hdr[1], "BEA01", 5) == 0))) {
                fclose(fp);
                return 0;
            }
        }

        fclose(fp);
        return 1;
    }

    return 0;
}

int
cdrom_create_pd(const char *fn, const uint32_t sectors)
{
    const uint32_t num  = sectors ? sectors : PD_650MB_SECTORS;
    const uint64_t size = (uint64_t) num * PD_SECTOR_SIZE;
    FILE          *fp;
    int            ret = 1;

    if ((fn == NULL) || (fn[0] == '\0'))
        return 1;

    fp = plat_fopen64(fn, "wb");
    if (fp != NULL) {
        const uint8_t zero = 0x00;

        if ((fseeko64(fp, (int64_t) (size - 1), SEEK_SET) == 0) &&
            (fwrite(&zero, 1, 1, fp) == 1))
            ret = 0;

        if (fclose(fp) != 0)
            ret = 1;
    }

    return ret;
}

static void
pd_set_callback(scsi_cdrom_t *dev)
{
    if ((dev->drv->bus_type == CDROM_BUS_ATAPI) ||
        ((dev->drv->bus_type == CDROM_BUS_LPT) && (dev->drv->lpt_bridge != HDD_LPT_BPCK))) {
        const int ch = (dev->drv->bus_type == CDROM_BUS_LPT) ?
                       ide_lpt_channel(dev->drv->res & (PARALLEL_MAX - 1)) :
                       dev->drv->ide_channel;
        ide_set_callback(ide_get_drive(ch), dev->callback);
    }
}

static void
pd_set_phase(scsi_cdrom_t *dev, const uint8_t phase)
{
    if (dev->drv->bus_type == CDROM_BUS_SCSI) {
        const uint8_t bus = (dev->drv->scsi_device_id >> 4) & 0x0f;
        const uint8_t id  = dev->drv->scsi_device_id & 0x0f;
        scsi_devices[bus][id].phase = phase;
    }
}

/* Returns 0 if the buffer could not be made at least len bytes long. */
static int
pd_buf_alloc(scsi_cdrom_t *dev, const uint32_t len)
{
    if (dev->buffer == NULL) {
        dev->buffer    = (uint8_t *) calloc(1, len);
        dev->buffer_sz = (dev->buffer != NULL) ? len : 0;
    } else if (len > dev->buffer_sz) {
        uint8_t *nb = (uint8_t *) realloc(dev->buffer, len);
        if (nb == NULL)
            return 0;
        memset(nb + dev->buffer_sz, 0x00, len - dev->buffer_sz);
        dev->buffer    = nb;
        dev->buffer_sz = len;
    }

    return (dev->buffer != NULL) && (dev->buffer_sz >= len);
}

static void
pd_buf_free(scsi_cdrom_t *dev)
{
    if (dev->buffer != NULL) {
        free(dev->buffer);
        dev->buffer    = NULL;
        dev->buffer_sz = 0;
    }
}

static void
pd_set_buf_len(scsi_cdrom_t *dev, int32_t *BufLen, int32_t *src_len)
{
    if (dev->drv->bus_type == CDROM_BUS_SCSI) {
        if (*BufLen == -1)
            *BufLen = *src_len;
        else {
            *BufLen  = MIN(*src_len, *BufLen);
            *src_len = *BufLen;
        }
    }
}

static void
pd_sense_clear(scsi_pd_t *pd)
{
    pd_sense_key  = SENSE_NONE;
    pd_sense_asc  = 0;
    pd_sense_ascq = 0;
}

static void
pd_cmd_error_key(scsi_pd_t *pd, const uint8_t key)
{
    scsi_cdrom_t *dev = pd->parent;

    pd_set_phase(dev, SCSI_PHASE_STATUS);
    dev->tf->error     = ((key & 0x0f) << 4) | ABRT_ERR;
    dev->tf->status    = READY_STAT | ERR_STAT;
    dev->tf->phase     = 3;
    dev->tf->pos       = 0;
    dev->packet_status = PHASE_ERROR;
    dev->callback      = 50.0 * CDROM_TIME;
    pd_set_callback(dev);
    ui_sb_update_icon(SB_CDROM | dev->id, 0);
}

static void
pd_cmd_error(scsi_pd_t *pd)
{
    pd_cmd_error_key(pd, pd_sense_key);
}

static void
pd_update_request_length(scsi_cdrom_t *dev, int len, const int block_len)
{
    int min_len = 0;

    dev->max_transfer_len = dev->tf->request_length;

    switch (dev->current_cdb[0]) {
        case GPCMD_READ_6:
        case GPCMD_READ_10:
        case GPCMD_READ_12:
        case GPCMD_WRITE_6:
        case GPCMD_WRITE_10:
        case GPCMD_WRITE_12:
        case GPCMD_WRITE_AND_VERIFY_10:
        case GPCMD_WRITE_AND_VERIFY_12:
            if (block_len > 0) {
                dev->max_transfer_len = (dev->max_transfer_len / block_len) * block_len;
                int bt                = dev->requested_blocks * block_len;
                if (len > bt)
                    len = bt;
                min_len = block_len;
                if ((len <= block_len) && (dev->max_transfer_len < block_len)) {
                    dev->max_transfer_len = block_len;
                    dev->packet_len       = block_len;
                    break;
                }
            }
            fallthrough;
        default:
            dev->packet_len = len;
            break;
    }

    if ((dev->max_transfer_len & 1) && (dev->max_transfer_len < len))
        dev->max_transfer_len &= 0xfffe;

    if (!dev->max_transfer_len)
        dev->max_transfer_len = 65534;

    if ((len <= dev->max_transfer_len) && (len >= min_len))
        dev->tf->request_length = dev->max_transfer_len = len;
    else if (len > dev->max_transfer_len)
        dev->tf->request_length = dev->max_transfer_len;
}

static void
pd_command_common(scsi_pd_t *pd)
{
    scsi_cdrom_t *dev = pd->parent;

    dev->tf->status = BUSY_STAT;
    dev->tf->phase  = 1;
    dev->tf->pos    = 0;

    if (dev->packet_status == PHASE_COMPLETE) {
        dev->callback = 0.0;
    } else if (dev->drv->bus_type == CDROM_BUS_SCSI) {
        dev->callback = -1.0;
    } else {
        const int ch = (dev->drv->bus_type == CDROM_BUS_LPT) ?
                       ide_lpt_channel(dev->drv->res & (PARALLEL_MAX - 1)) :
                       dev->drv->ide_channel;
        double period = ide_atapi_get_period(ch);
        if (period <= 0.0)
            dev->callback = 20.0 * CDROM_TIME;
        else
            dev->callback = period * (double) dev->packet_len;
    }

    pd_set_callback(dev);
}

static void
pd_cmd_complete(scsi_pd_t *pd)
{
    scsi_cdrom_t *dev = pd->parent;

    pd_set_phase(dev, SCSI_PHASE_STATUS);
    dev->packet_status = PHASE_COMPLETE;
    pd_command_common(pd);
    ui_sb_update_icon(SB_CDROM | dev->id, 0);
}

static void
pd_data_finish(scsi_pd_t *pd, int len, const int block_len, const int alloc_len, const int direction)
{
    scsi_cdrom_t *dev = pd->parent;

    dev->tf->pos   = 0;
    dev->block_len = 0; /* Transfer whole buffer like RDISK (do not invoke scsi_cdrom_read/write). */

    if ((alloc_len >= 0) && (alloc_len < len))
        len = alloc_len;

    if (len == 0) {
        if (dev->drv->bus_type != CDROM_BUS_SCSI)
            dev->packet_len = 0;
        pd_cmd_complete(pd);
        return;
    }

    if ((dev->drv->bus_type == CDROM_BUS_ATAPI) && (dev->tf->features & 1) && (dev->drv->bus_mode & 2)) {
        dev->packet_len    = len;
        pd_set_phase(dev, direction ? SCSI_PHASE_DATA_OUT : SCSI_PHASE_DATA_IN);
        dev->packet_status = direction ? PHASE_DATA_OUT_DMA : PHASE_DATA_IN_DMA;
        pd_command_common(pd);
    } else {
        pd_update_request_length(dev, len, block_len);
        if ((dev->drv->bus_type != CDROM_BUS_SCSI) && (dev->tf->request_length == 0)) {
            pd_cmd_complete(pd);
        } else {
            pd_set_phase(dev, direction ? SCSI_PHASE_DATA_OUT : SCSI_PHASE_DATA_IN);
            dev->packet_status = direction ? PHASE_DATA_OUT : PHASE_DATA_IN;
            pd_command_common(pd);
        }
    }
}

static void
pd_set_sense(scsi_pd_t *pd, const uint8_t key, const uint8_t asc, const uint8_t ascq)
{
    pd_sense_error = 0x70;
    pd_sense_key   = key;
    pd_sense_asc   = asc;
    pd_sense_ascq  = ascq;
    pd_cmd_error(pd);
}

static void
pd_not_ready(scsi_pd_t *pd)
{
    pd_set_sense(pd, SENSE_NOT_READY, ASC_MEDIUM_NOT_PRESENT, 0x00);
}

static void
pd_unit_attention(scsi_pd_t *pd)
{
    pd_set_sense(pd, SENSE_UNIT_ATTENTION, ASC_MEDIUM_MAY_HAVE_CHANGED, 0x00);
}

static void
pd_illegal_opcode(scsi_pd_t *pd)
{
    pd_set_sense(pd, SENSE_ILLEGAL_REQUEST, ASC_ILLEGAL_OPCODE, 0x00);
}

static void
pd_invalid_field(scsi_pd_t *pd)
{
    pd_set_sense(pd, SENSE_ILLEGAL_REQUEST, ASC_INV_FIELD_IN_CMD_PACKET, 0x00);
}

static void
pd_invalid_field_pl(scsi_pd_t *pd)
{
    pd_set_sense(pd, SENSE_ILLEGAL_REQUEST, ASC_INV_FIELD_IN_PARAMETER_LIST, 0x00);
}

static void
pd_lba_out_of_range(scsi_pd_t *pd)
{
    pd_set_sense(pd, SENSE_ILLEGAL_REQUEST, ASC_LBA_OUT_OF_RANGE, 0x00);
}

static void
pd_write_protected(scsi_pd_t *pd)
{
    pd_set_sense(pd, PD_SENSE_DATA_PROTECT, PD_ASC_WRITE_PROTECTED, 0x00);
}

/* The transfer buffer could not be allocated: fail the command instead of overrunning it. */
static void
pd_no_buffer(scsi_pd_t *pd)
{
    pd_set_sense(pd, SENSE_ILLEGAL_REQUEST, ASC_INV_FIELD_IN_CMD_PACKET, 0x00);
}

static void
pd_update_mode_pages(scsi_pd_t *pd)
{
    uint32_t sectors = pd->medium_size ? pd->medium_size : PD_650MB_SECTORS;
    uint16_t cyls    = (uint16_t) MIN(sectors / (64 * 32), 65535u);
    uint8_t *p5      = pd->ms_pages_saved.pages[GPMODE_FLEXIBLE_DISK_PAGE];
    uint8_t *p1b     = pd->ms_pages_saved.pages[PD_MS_PAGE_RBAC];
    uint8_t *p1c     = pd->ms_pages_saved.pages[PD_MS_PAGE_TIMER_PROT];
    uint8_t *p20     = pd->ms_pages_saved.pages[PD_MS_PAGE_OP_MODE];

    /* Page 0x05: Flexible Disk geometry (64 heads, 32 SPT, 512 bytes/sector). */
    p5[4] = 64;
    p5[5] = 32;
    p5[6] = (PD_SECTOR_SIZE >> 8) & 0xff;
    p5[7] = PD_SECTOR_SIZE & 0xff;
    p5[8] = (cyls >> 8) & 0xff;
    p5[9] = cyls & 0xff;

    /* Page 0x1B: RBAC — NCD=1 (0x80), SML=1 (0x40), TLUN=1 or 2. */
    p1b[3] = 0xc0 | (pd->parent->drv->pd_one_lun ? 0x01 : 0x02);

    /* Page 0x1C: Timer & Protect — SWPP bit 0. */
    p1c[4] = (p1c[4] & ~0x01) | (pd->soft_wp ? 0x01 : 0x00);

    /* Page 0x20: Drive Operation Mode — bit 0 = ONE-LUN mode. */
    p20[2] = pd->parent->drv->pd_one_lun ? 0x01 : 0x00;
}

static void
pd_request_sense(scsi_pd_t *pd, uint8_t *buffer, uint8_t alloc_length)
{
    if (pd->transition) {
        pd->transition     = 0;
        pd->unit_attention = 1;
        pd_sense_key       = SENSE_NOT_READY;
        pd_sense_asc       = ASC_MEDIUM_NOT_PRESENT;
        pd_sense_ascq      = 0x00;
    } else if (pd->unit_attention == 1) {
        pd->unit_attention = 0;
        pd_sense_key       = SENSE_UNIT_ATTENTION;
        pd_sense_asc       = ASC_MEDIUM_MAY_HAVE_CHANGED;
        pd_sense_ascq      = 0x00;
    }

    pd->sense[0] = 0x70;
    pd->sense[7] = 10;

    memset(buffer, 0x00, alloc_length);
    memcpy(buffer, pd->sense, MIN((size_t) alloc_length, 18));

    pd_sense_clear(pd);
}

static int
pd_blocks(scsi_pd_t *pd, int32_t *len, const int out)
{
    scsi_cdrom_t *dev = pd->parent;
    uint32_t      blocks;
    size_t        bytes;

    if (pd->fp == NULL) {
        pd_not_ready(pd);
        return 0;
    }

    if ((pd->sector_pos >= pd->medium_size) ||
        ((uint64_t) pd->sector_pos + pd->sector_len > pd->medium_size)) {
        pd_lba_out_of_range(pd);
        return 0;
    }

    blocks = pd->sector_len;
    bytes  = (size_t) blocks * PD_SECTOR_SIZE;

    if ((dev->buffer == NULL) || (dev->buffer_sz < bytes)) {
        pd_no_buffer(pd);
        return 0;
    }

    if (fseeko64(pd->fp, (int64_t) pd->sector_pos * PD_SECTOR_SIZE, SEEK_SET) != 0) {
        pd_set_sense(pd, SENSE_MEDIUM_ERROR, out ? ASC_WRITE_ERROR : ASC_UNRECOVERED_READ_ERROR, 0x00);
        return 0;
    }

    if (out) {
        if (fwrite(dev->buffer, 1, bytes, pd->fp) != bytes) {
            pd_set_sense(pd, SENSE_MEDIUM_ERROR, ASC_WRITE_ERROR, 0x00);
            return 0;
        }
        fflush(pd->fp);
    } else {
        if (fread(dev->buffer, 1, bytes, pd->fp) != bytes) {
            pd_set_sense(pd, SENSE_MEDIUM_ERROR, ASC_UNRECOVERED_READ_ERROR, 0x00);
            return 0;
        }
    }

    pd->sector_pos += blocks;
    pd->sector_len -= blocks;
    if (len != NULL)
        *len = (int32_t) bytes;

    return 1;
}

static int
pd_mode_sense_page(scsi_pd_t *pd, uint8_t *buf, const int page, const int pc)
{
    const mode_sense_pages_t *src;
    int                       len;

    if (!(pd_ms_page_flags & (1ULL << page)))
        return 0;

    pd_update_mode_pages(pd);

    if (pc == 1)
        src = &pd_ms_pages_changeable;
    else if (pc == 2)
        src = &pd_ms_pages_default;
    else
        src = &pd->ms_pages_saved;

    len = src->pages[page][1] + 2;
    memcpy(buf, src->pages[page], len);
    return len;
}

static int
pd_mode_sense(scsi_pd_t *pd, uint8_t *buf, const uint8_t *cdb, const int is_10)
{
    const int     dbd  = (cdb[1] & 0x08) != 0;
    const int     pc   = (cdb[2] >> 6) & 0x03;
    const int     page = cdb[2] & 0x3f;
    const uint8_t wp   = (pd->read_only || pd->soft_wp) ? 0x80 : 0x00;
    int           pos;
    int           bd_len = 0;

    if (is_10) {
        memset(buf, 0x00, 8);
        buf[2] = (pd->fp != NULL) ? 0x00 : 0x70; /* Medium type */
        buf[3] = wp;
        pos    = 8;
    } else {
        memset(buf, 0x00, 4);
        buf[1] = (pd->fp != NULL) ? 0x00 : 0x70;
        buf[2] = wp;
        pos    = 4;
    }

    if (!dbd && (pd->parent->drv->bus_type == CDROM_BUS_SCSI)) {
        uint32_t blocks = pd->fp ? pd->medium_size : 0;
        bd_len          = 8;
        buf[pos + 0]    = 0x00;
        buf[pos + 1]    = (blocks >> 16) & 0xff;
        buf[pos + 2]    = (blocks >> 8) & 0xff;
        buf[pos + 3]    = blocks & 0xff;
        buf[pos + 4]    = 0x00;
        buf[pos + 5]    = (PD_SECTOR_SIZE >> 16) & 0xff;
        buf[pos + 6]    = (PD_SECTOR_SIZE >> 8) & 0xff;
        buf[pos + 7]    = PD_SECTOR_SIZE & 0xff;
        pos            += 8;
    }

    if (page == GPMODE_ALL_PAGES) {
        static const uint8_t pages[] = { 0x01, 0x05, 0x1b, 0x1c, 0x20 };
        for (size_t i = 0; i < sizeof(pages); i++)
            pos += pd_mode_sense_page(pd, buf + pos, pages[i], pc);
    } else {
        int plen = pd_mode_sense_page(pd, buf + pos, page, pc);
        if (plen == 0)
            return -1;
        pos += plen;
    }

    if (is_10) {
        uint16_t dlen = (uint16_t) (pos - 2);
        buf[0]        = (dlen >> 8) & 0xff;
        buf[1]        = dlen & 0xff;
        buf[6]        = (bd_len >> 8) & 0xff;
        buf[7]        = bd_len & 0xff;
    } else {
        buf[0] = (uint8_t) (pos - 1);
        buf[3] = (uint8_t) bd_len;
    }

    return pos;
}

/*
 * Blank the cartridge by cutting the image to nothing and growing it back,
 * as mo.c does: the host file system then reads the space back as zeroes,
 * without 86Box writing 650 MB of them on the emulation thread.
 */
static int
pd_format_medium(scsi_pd_t *pd)
{
    const int64_t size = (int64_t) pd->medium_size * PD_SECTOR_SIZE;
    int           ok;

    if (pd->fp == NULL) {
        pd_not_ready(pd);
        return 0;
    }
    if (pd->read_only || pd->soft_wp) {
        pd_write_protected(pd);
        return 0;
    }

    fflush(pd->fp);

#ifdef _WIN32
    {
        const HANDLE  fh = (HANDLE) _get_osfhandle(_fileno(pd->fp));
        LARGE_INTEGER li;

        li.QuadPart = 0;
        ok          = SetFilePointerEx(fh, li, NULL, FILE_BEGIN) && SetEndOfFile(fh);
        if (ok) {
            li.QuadPart = size;
            ok          = SetFilePointerEx(fh, li, NULL, FILE_BEGIN) && SetEndOfFile(fh);
        }
    }
#else
    ok = (ftruncate(fileno(pd->fp), 0) == 0) && (ftruncate(fileno(pd->fp), (off_t) size) == 0);
#endif

    /* Resynchronise the stdio stream with the new file. */
    fseeko64(pd->fp, 0, SEEK_SET);

    if (!ok) {
        pd_set_sense(pd, SENSE_MEDIUM_ERROR, ASC_WRITE_ERROR, 0x00);
        return 0;
    }

    return 1;
}

void
scsi_pd_set_one_lun(scsi_cdrom_t *parent, uint8_t one_lun)
{
    if ((parent == NULL) || (parent->drv == NULL))
        return;

    parent->drv->pd_one_lun = one_lun ? 1 : 0;

    if (parent->drv->bus_type == CDROM_BUS_SCSI) {
        const uint8_t bus = (parent->drv->scsi_device_id >> 4) & 0x0f;
        const uint8_t id  = parent->drv->scsi_device_id & 0x0f;
        if ((bus < SCSI_BUS_MAX) && (id < SCSI_ID_MAX))
            scsi_devices[bus][id].lun_mask = parent->drv->pd_one_lun ? 0x01 : 0x03;
    }
}

void *
scsi_pd_init(scsi_cdrom_t *parent)
{
    scsi_pd_t *pd;
    char       n[64];

    if (parent == NULL)
        return NULL;

    pd = (scsi_pd_t *) parent->pd;
    if (pd == NULL) {
        pd = (scsi_pd_t *) calloc(1, sizeof(scsi_pd_t));
        if (pd == NULL)
            return NULL;
        snprintf(n, sizeof(n), "CD-ROM %i PD", parent->id + 1);
        pd->log = log_open(n);
    }

    pd->parent = parent;
    pd->pd_pdt = 0x07; /* Optical Memory Device */

    if (parent->drv->bus_type == CDROM_BUS_SCSI) {
        /* SCSI-2 LF-1000 profile: LUN 0 = PD, LUN 1 = CD-ROM. */
        pd->pd_lun = 0;
        pd->cd_lun = 1;
    } else {
        /* ATAPI profile (TEAC PD-518E, LF-1195C, Compaq PD-1): LUN 0 = CD-ROM, LUN 1 = PD. */
        pd->cd_lun = 0;
        pd->pd_lun = 1;
    }

    pd->ms_pages_saved = pd_ms_pages_default;
    pd_update_mode_pages(pd);
    pd_sense_clear(pd);

    return pd;
}

void
scsi_pd_reset(void *priv)
{
    scsi_pd_t *pd = (scsi_pd_t *) priv;

    if (pd == NULL)
        return;

    pd->prevent        = 0;
    pd->soft_wp        = 0;
    pd->unit_attention = 0;
    pd->transition     = 0;
    pd->ms_pages_saved = pd_ms_pages_default;
    pd_update_mode_pages(pd);
    pd_sense_clear(pd);
}

void
scsi_pd_close(void *priv)
{
    scsi_pd_t *pd = (scsi_pd_t *) priv;

    if (pd == NULL)
        return;

    if (pd->fp != NULL) {
        fclose(pd->fp);
        pd->fp = NULL;
    }
    if (pd->log != NULL) {
        log_close(pd->log);
        pd->log = NULL;
    }
    free(pd);
}

int
scsi_pd_is_prevented(void *priv)
{
    const scsi_pd_t *pd = (const scsi_pd_t *) priv;
    return (pd != NULL) ? pd->prevent : 0;
}

int
scsi_pd_resolve_role(scsi_cdrom_t *parent, const uint8_t *cdb)
{
    const scsi_pd_t *pd = (const scsi_pd_t *) parent->pd;
    uint8_t          lun;

    if (pd == NULL)
        return PD_ROLE_CD;

    lun = (parent->cur_lun != SCSI_LUN_USE_CDB) ? (parent->cur_lun & 0x07) : ((cdb[1] >> 5) & 0x07);

    if (parent->drv->pd_one_lun) {
        if (lun != 0)
            return PD_ROLE_INVALID;
        return (parent->drv->pd_slot == CDROM_PD_SLOT_PD) ? PD_ROLE_PD : PD_ROLE_CD;
    }

    if (lun == pd->cd_lun)
        return PD_ROLE_CD;
    if (lun == pd->pd_lun)
        return PD_ROLE_PD;

    return PD_ROLE_INVALID;
}

void
scsi_pd_handle_invalid_lun(scsi_cdrom_t *parent, const uint8_t *cdb, int32_t *BufLen)
{
    scsi_pd_t *pd = (scsi_pd_t *) parent->pd;

    if (cdb[0] == GPCMD_INQUIRY) {
        int32_t max_len = ((int32_t) cdb[3] << 8) | cdb[4];
        int32_t len     = 36;

        if (!pd_buf_alloc(parent, 64)) {
            pd_cmd_error_key(pd, SENSE_ILLEGAL_REQUEST);
            return;
        }
        memset(parent->buffer, 0x00, 36);
        /* Clean: PQ=3, PDT=0x1F (0x7F); LF-1195C quirk: PQ=0, PDT=0x1F (0x1F). */
        parent->buffer[0] = parent->drv->pd_lun_1f_quirk ? 0x1f : 0x7f;
        parent->buffer[1] = 0x80;
        parent->buffer[4] = 31;

        len = MIN(len, max_len);
        pd_set_buf_len(parent, BufLen, &max_len);
        pd_data_finish(pd, len, len, max_len, 0);
        return;
    }

    if (cdb[0] == GPCMD_REQUEST_SENSE) {
        int32_t max_len = cdb[4];

        if (max_len == 0) {
            pd_cmd_complete(pd);
            return;
        }
        if (!pd_buf_alloc(parent, 32)) {
            pd_cmd_error_key(pd, SENSE_ILLEGAL_REQUEST);
            return;
        }
        memset(parent->buffer, 0x00, 32);
        parent->buffer[0]  = 0x70;
        parent->buffer[2]  = SENSE_ILLEGAL_REQUEST;
        parent->buffer[7]  = 10;
        parent->buffer[12] = ASC_INV_LUN;
        pd_set_buf_len(parent, BufLen, &max_len);
        pd_data_finish(pd, MIN(18, max_len), MIN(18, max_len), max_len, 0);
        return;
    }

    /* Leave the PD LUN's own sense alone: the invalid LUN's sense is synthesised
       by scsi_pd_request_sense_for_scsi() while active_lun is PD_ROLE_INVALID. */
    pd_cmd_error_key(pd, SENSE_ILLEGAL_REQUEST);
}

void
scsi_pd_command(scsi_cdrom_t *parent, const uint8_t *cdb, int32_t *BufLen)
{
    scsi_pd_t *pd    = (scsi_pd_t *) parent->pd;
    uint8_t    flags = pd_command_flags[cdb[0]];
    int32_t    max_len;
    int32_t    len;
    char       model[64];

    if (pd == NULL)
        return;

    pd_log(pd->log, "PD CMD %02X %02X %02X %02X %02X %02X (fp=%d ua=%d)\n",
           cdb[0], cdb[1], cdb[2], cdb[3], cdb[4], cdb[5], pd->fp != NULL, pd->unit_attention);

    if (!(flags & IMPLEMENTED)) {
        pd_illegal_opcode(pd);
        return;
    }

    if ((parent->drv->bus_type < CDROM_BUS_SCSI) && (flags & SCSI_ONLY)) {
        pd_illegal_opcode(pd);
        return;
    }

    if ((parent->drv->bus_type == CDROM_BUS_SCSI) && (flags & ATAPI_ONLY)) {
        pd_illegal_opcode(pd);
        return;
    }

    /* Handle media transition & unit attention. */
    if (!(flags & ALLOW_UA)) {
        if (pd->transition) {
            pd->transition     = 0;
            pd->unit_attention = 1;
            pd_not_ready(pd);
            return;
        }
        if (pd->unit_attention == 1) {
            pd->unit_attention = 0;
            pd_unit_attention(pd);
            return;
        }
    }

    if (cdb[0] != GPCMD_REQUEST_SENSE)
        pd_sense_clear(pd);

    if ((flags & CHECK_READY) && (pd->fp == NULL)) {
        pd_not_ready(pd);
        return;
    }

    switch (cdb[0]) {
        case GPCMD_TEST_UNIT_READY:
        case GPCMD_REZERO_UNIT:
        case GPCMD_SCSI_RESERVE:
        case GPCMD_SCSI_RELEASE:
            pd_cmd_complete(pd);
            break;

        case GPCMD_REQUEST_SENSE:
            max_len = cdb[4];
            if (max_len == 0) {
                pd_cmd_complete(pd);
                break;
            }
            if (!pd_buf_alloc(parent, 256)) {
                pd_no_buffer(pd);
                break;
            }
            pd_set_buf_len(parent, BufLen, &max_len);
            pd_request_sense(pd, parent->buffer, (uint8_t) max_len);
            pd_data_finish(pd, 18, 18, max_len, 0);
            break;

        case GPCMD_INQUIRY:
            max_len = ((int32_t) cdb[3] << 8) | cdb[4];
            if (!pd_buf_alloc(parent, 256)) {
                pd_no_buffer(pd);
                break;
            }
            memset(parent->buffer, 0x00, 96);

            if (cdb[1] & 1) {
                parent->buffer[0] = pd->pd_pdt;
                parent->buffer[1] = cdb[2];
                if (cdb[2] == 0x00) {
                    parent->buffer[3] = 2;
                    parent->buffer[4] = 0x00;
                    parent->buffer[5] = 0x83;
                    len               = 6;
                } else {
                    pd_invalid_field(pd);
                    break;
                }
            } else {
                parent->buffer[0] = pd->pd_pdt; /* 0x07 Optical Memory Device */
                parent->buffer[1] = 0x80;       /* RMB = 1 */
                parent->buffer[2] = (parent->drv->bus_type == CDROM_BUS_SCSI) ?
                                    cdrom_get_scsi_std(parent->drv->type) : 0x00;
                parent->buffer[3] = (parent->drv->bus_type == CDROM_BUS_SCSI) ? 0x02 : 0x21;
                parent->buffer[4] = 31;

                ide_padstr8(parent->buffer + 8, 8, cdrom_get_inquiry_vendor(parent->drv->type));
                cdrom_get_inquiry_model(parent->drv->type, model, parent->id);
                ide_padstr8(parent->buffer + 16, 16, model);
                ide_padstr8(parent->buffer + 32, 4, cdrom_get_revision(parent->drv->type));
                len = 36;
            }

            len = MIN(len, max_len);
            pd_set_buf_len(parent, BufLen, &max_len);
            pd_data_finish(pd, len, len, max_len, 0);
            break;

        case GPCMD_READ_CDROM_CAPACITY: /* READ CAPACITY (10) */
            max_len = 8;
            if (!pd_buf_alloc(parent, 16)) {
                pd_no_buffer(pd);
                break;
            }
            memset(parent->buffer, 0x00, 8);
            {
                uint32_t last_lba = pd->medium_size ? (pd->medium_size - 1) : 0;
                parent->buffer[0] = (last_lba >> 24) & 0xff;
                parent->buffer[1] = (last_lba >> 16) & 0xff;
                parent->buffer[2] = (last_lba >> 8) & 0xff;
                parent->buffer[3] = last_lba & 0xff;
                parent->buffer[4] = 0x00;
                parent->buffer[5] = 0x00;
                parent->buffer[6] = (PD_SECTOR_SIZE >> 8) & 0xff;
                parent->buffer[7] = PD_SECTOR_SIZE & 0xff;
            }
            pd_set_buf_len(parent, BufLen, &max_len);
            pd_data_finish(pd, 8, 8, max_len, 0);
            break;

        case GPCMD_READ_FORMAT_CAPACITIES:
            max_len = ((int32_t) cdb[7] << 8) | cdb[8];
            if (!pd_buf_alloc(parent, 64)) {
                pd_no_buffer(pd);
                break;
            }
            memset(parent->buffer, 0x00, 20);
            {
                uint32_t cur_blocks = pd->fp ? pd->medium_size : PD_650MB_SECTORS;
                /* Capacity List Header */
                parent->buffer[3]  = 16; /* 2 descriptors x 8 bytes */
                /* Current/Maximum Capacity Descriptor */
                parent->buffer[4]  = (cur_blocks >> 24) & 0xff;
                parent->buffer[5]  = (cur_blocks >> 16) & 0xff;
                parent->buffer[6]  = (cur_blocks >> 8) & 0xff;
                parent->buffer[7]  = cur_blocks & 0xff;
                parent->buffer[8]  = pd->fp ? 0x02 : 0x03; /* 2=Formatted, 3=No media */
                parent->buffer[9]  = 0x00;
                parent->buffer[10] = (PD_SECTOR_SIZE >> 8) & 0xff;
                parent->buffer[11] = PD_SECTOR_SIZE & 0xff;
                /* Formattable Capacity Descriptor (650 MB PD) */
                parent->buffer[12] = (PD_650MB_SECTORS >> 24) & 0xff;
                parent->buffer[13] = (PD_650MB_SECTORS >> 16) & 0xff;
                parent->buffer[14] = (PD_650MB_SECTORS >> 8) & 0xff;
                parent->buffer[15] = PD_650MB_SECTORS & 0xff;
                parent->buffer[16] = 0x00;
                parent->buffer[17] = 0x00;
                parent->buffer[18] = (PD_SECTOR_SIZE >> 8) & 0xff;
                parent->buffer[19] = PD_SECTOR_SIZE & 0xff;
            }
            len = MIN(20, max_len);
            pd_set_buf_len(parent, BufLen, &max_len);
            pd_data_finish(pd, len, len, max_len, 0);
            break;

        case GPCMD_READ_6:
        case GPCMD_READ_10:
        case GPCMD_READ_12:
            if (cdb[0] == GPCMD_READ_6) {
                pd->sector_pos = ((uint32_t) (cdb[1] & 0x1f) << 16) | ((uint32_t) cdb[2] << 8) | cdb[3];
                pd->sector_len = cdb[4] ? cdb[4] : 256;
            } else if (cdb[0] == GPCMD_READ_10) {
                pd->sector_pos = ((uint32_t) cdb[2] << 24) | ((uint32_t) cdb[3] << 16) |
                                 ((uint32_t) cdb[4] << 8) | cdb[5];
                pd->sector_len = ((uint32_t) cdb[7] << 8) | cdb[8];
            } else {
                pd->sector_pos = ((uint32_t) cdb[2] << 24) | ((uint32_t) cdb[3] << 16) |
                                 ((uint32_t) cdb[4] << 8) | cdb[5];
                pd->sector_len = ((uint32_t) cdb[6] << 24) | ((uint32_t) cdb[7] << 16) |
                                 ((uint32_t) cdb[8] << 8) | cdb[9];
            }

            if (pd->sector_len == 0) {
                pd_cmd_complete(pd);
                break;
            }

            if ((pd->sector_pos >= pd->medium_size) ||
                ((uint64_t) pd->sector_pos + pd->sector_len > pd->medium_size)) {
                pd_lba_out_of_range(pd);
                break;
            }

            ui_sb_update_icon(SB_CDROM | parent->id, 1);
            parent->requested_blocks = pd->sector_len;
            len = (int32_t) (pd->sector_len * PD_SECTOR_SIZE);
            if (!pd_buf_alloc(parent, (uint32_t) len)) {
                pd_no_buffer(pd);
                break;
            }
            if (!pd_blocks(pd, &len, 0))
                break;
            pd_set_buf_len(parent, BufLen, &len);
            pd_data_finish(pd, len, PD_SECTOR_SIZE, len, 0);
            break;

        case GPCMD_WRITE_6:
        case GPCMD_WRITE_10:
        case GPCMD_WRITE_12:
        case GPCMD_WRITE_AND_VERIFY_10:
        case GPCMD_WRITE_AND_VERIFY_12:
            if (pd->read_only || pd->soft_wp) {
                pd_write_protected(pd);
                break;
            }

            if (cdb[0] == GPCMD_WRITE_6) {
                pd->sector_pos = ((uint32_t) (cdb[1] & 0x1f) << 16) | ((uint32_t) cdb[2] << 8) | cdb[3];
                pd->sector_len = cdb[4] ? cdb[4] : 256;
            } else if ((cdb[0] == GPCMD_WRITE_10) || (cdb[0] == GPCMD_WRITE_AND_VERIFY_10)) {
                pd->sector_pos = ((uint32_t) cdb[2] << 24) | ((uint32_t) cdb[3] << 16) |
                                 ((uint32_t) cdb[4] << 8) | cdb[5];
                pd->sector_len = ((uint32_t) cdb[7] << 8) | cdb[8];
            } else {
                pd->sector_pos = ((uint32_t) cdb[2] << 24) | ((uint32_t) cdb[3] << 16) |
                                 ((uint32_t) cdb[4] << 8) | cdb[5];
                pd->sector_len = ((uint32_t) cdb[6] << 24) | ((uint32_t) cdb[7] << 16) |
                                 ((uint32_t) cdb[8] << 8) | cdb[9];
            }

            if (pd->sector_len == 0) {
                pd_cmd_complete(pd);
                break;
            }

            if ((pd->sector_pos >= pd->medium_size) ||
                ((uint64_t) pd->sector_pos + pd->sector_len > pd->medium_size)) {
                pd_lba_out_of_range(pd);
                break;
            }

            ui_sb_update_icon_write(SB_CDROM | parent->id, 1);
            parent->requested_blocks = pd->sector_len;
            len = (int32_t) (pd->sector_len * PD_SECTOR_SIZE);
            if (!pd_buf_alloc(parent, (uint32_t) len)) {
                pd_no_buffer(pd);
                break;
            }
            pd_set_buf_len(parent, BufLen, &len);
            pd_data_finish(pd, len, PD_SECTOR_SIZE, len, 1);
            break;

        case GPCMD_VERIFY_6:
        case GPCMD_VERIFY_10:
        case GPCMD_VERIFY_12:
            if (cdb[0] == GPCMD_VERIFY_6) {
                pd->sector_pos = ((uint32_t) (cdb[1] & 0x1f) << 16) | ((uint32_t) cdb[2] << 8) | cdb[3];
                pd->sector_len = cdb[4];
            } else if (cdb[0] == GPCMD_VERIFY_10) {
                pd->sector_pos = ((uint32_t) cdb[2] << 24) | ((uint32_t) cdb[3] << 16) |
                                 ((uint32_t) cdb[4] << 8) | cdb[5];
                pd->sector_len = ((uint32_t) cdb[7] << 8) | cdb[8];
            } else {
                pd->sector_pos = ((uint32_t) cdb[2] << 24) | ((uint32_t) cdb[3] << 16) |
                                 ((uint32_t) cdb[4] << 8) | cdb[5];
                pd->sector_len = ((uint32_t) cdb[6] << 24) | ((uint32_t) cdb[7] << 16) |
                                 ((uint32_t) cdb[8] << 8) | cdb[9];
            }

            if ((pd->sector_len > 0) &&
                ((pd->sector_pos >= pd->medium_size) ||
                 ((uint64_t) pd->sector_pos + pd->sector_len > pd->medium_size))) {
                pd_lba_out_of_range(pd);
                break;
            }

            if ((cdb[1] & 0x02) && (pd->sector_len > 0)) {
                /* BYTCHK: accept data-out and complete. */
                len = (int32_t) (pd->sector_len * PD_SECTOR_SIZE);
                if (!pd_buf_alloc(parent, (uint32_t) len)) {
                    pd_no_buffer(pd);
                    break;
                }
                pd_set_buf_len(parent, BufLen, &len);
                pd_data_finish(pd, len, len, len, 1);
            } else {
                pd_cmd_complete(pd);
            }
            break;

        case GPCMD_FORMAT_UNIT:
            if (pd->read_only || pd->soft_wp) {
                pd_write_protected(pd);
                break;
            }
            if (cdb[1] & 0x10) {
                /* FMTDATA=1: receive 12-byte format parameter list (4B header + 8B descriptor). */
                len = 12;
                if (!pd_buf_alloc(parent, 64)) {
                    pd_no_buffer(pd);
                    break;
                }
                pd_set_buf_len(parent, BufLen, &len);
                pd_data_finish(pd, len, len, len, 1);
            } else {
                if (pd_format_medium(pd))
                    pd_cmd_complete(pd);
            }
            break;

        case GPCMD_SEEK_6:
        case GPCMD_SEEK_10:
            if (cdb[0] == GPCMD_SEEK_6)
                pd->sector_pos = ((uint32_t) (cdb[1] & 0x1f) << 16) | ((uint32_t) cdb[2] << 8) | cdb[3];
            else
                pd->sector_pos = ((uint32_t) cdb[2] << 24) | ((uint32_t) cdb[3] << 16) |
                                 ((uint32_t) cdb[4] << 8) | cdb[5];
            if (pd->sector_pos >= pd->medium_size) {
                pd_lba_out_of_range(pd);
                break;
            }
            pd_cmd_complete(pd);
            break;

        case GPCMD_SYNCHRONIZE_CACHE:
            if (pd->fp != NULL)
                fflush(pd->fp);
            pd_cmd_complete(pd);
            break;

        case GPCMD_MODE_SENSE_6:
        case GPCMD_MODE_SENSE_10:
            max_len = (cdb[0] == GPCMD_MODE_SENSE_10) ? (((int32_t) cdb[7] << 8) | cdb[8]) : cdb[4];
            if (!pd_buf_alloc(parent, 256)) {
                pd_no_buffer(pd);
                break;
            }
            len = pd_mode_sense(pd, parent->buffer, cdb, cdb[0] == GPCMD_MODE_SENSE_10);
            if (len < 0) {
                pd_invalid_field(pd);
                break;
            }
            len = MIN(len, max_len);
            pd_set_buf_len(parent, BufLen, &max_len);
            pd_data_finish(pd, len, len, max_len, 0);
            break;

        case GPCMD_MODE_SELECT_6:
        case GPCMD_MODE_SELECT_10:
            len = (cdb[0] == GPCMD_MODE_SELECT_10) ? (((int32_t) cdb[7] << 8) | cdb[8]) : cdb[4];
            if (len == 0) {
                pd_cmd_complete(pd);
                break;
            }
            if (!pd_buf_alloc(parent, (uint32_t) MAX(len, 256))) {
                pd_no_buffer(pd);
                break;
            }
            pd_set_buf_len(parent, BufLen, &len);
            pd_data_finish(pd, len, len, len, 1);
            break;

        case GPCMD_START_STOP_UNIT:
            switch (cdb[4] & 0x03) {
                case 0x00: /* Stop */
                case 0x01: /* Start */
                    pd_cmd_complete(pd);
                    break;
                case 0x02: /* Eject */
                    if (pd->prevent || parent->cd_prevent) {
                        pd_set_sense(pd, SENSE_ILLEGAL_REQUEST, PD_ASC_MEDIUM_REMOVAL, 0x02);
                        break;
                    }
                    cdrom_eject(parent->id);
                    pd_cmd_complete(pd);
                    break;
                case 0x03: /* Load */
                    cdrom_reload(parent->id);
                    pd_cmd_complete(pd);
                    break;
                default:
                    break;
            }
            break;

        case GPCMD_PREVENT_REMOVAL:
            pd->prevent = cdb[4] & 0x01;
            pd_cmd_complete(pd);
            break;

        case GPCMD_SEND_DIAGNOSTIC:
            if (!(cdb[1] & 0x04)) {
                pd_invalid_field(pd);
                break;
            }
            pd_cmd_complete(pd);
            break;

        case GPCMD_MECHANISM_STATUS:
            max_len = ((int32_t) cdb[8] << 8) | cdb[9];
            if (!pd_buf_alloc(parent, 16)) {
                pd_no_buffer(pd);
                break;
            }
            memset(parent->buffer, 0x00, 8);
            parent->buffer[5] = 1;
            len               = MIN(8, max_len);
            pd_set_buf_len(parent, BufLen, &max_len);
            pd_data_finish(pd, len, len, max_len, 0);
            break;

        default:
            pd_illegal_opcode(pd);
            break;
    }

    if ((parent->packet_status == PHASE_COMPLETE) || (parent->packet_status == PHASE_ERROR))
        pd_buf_free(parent);
}

uint8_t
scsi_pd_phase_data_out(scsi_cdrom_t *parent)
{
    scsi_pd_t *pd  = (scsi_pd_t *) parent->pd;
    uint8_t    cmd = parent->current_cdb[0];
    int32_t    len = 0;

    if (pd == NULL)
        return 0;

    switch (cmd) {
        case GPCMD_WRITE_6:
        case GPCMD_WRITE_10:
        case GPCMD_WRITE_12:
        case GPCMD_WRITE_AND_VERIFY_10:
        case GPCMD_WRITE_AND_VERIFY_12:
            if (pd_blocks(pd, &len, 1))
                pd_cmd_complete(pd);
            break;

        case GPCMD_VERIFY_6:
        case GPCMD_VERIFY_10:
        case GPCMD_VERIFY_12:
            pd_cmd_complete(pd);
            break;

        case GPCMD_FORMAT_UNIT:
            if (pd_format_medium(pd))
                pd_cmd_complete(pd);
            break;

        case GPCMD_MODE_SELECT_6:
        case GPCMD_MODE_SELECT_10:
            {
                const int is_10   = (cmd == GPCMD_MODE_SELECT_10);
                const int hdr_len = is_10 ? 8 : 4;
                int       bd_len;
                int       pos;
                int       total   = (int) parent->packet_len;

                if (total < hdr_len) {
                    pd_invalid_field_pl(pd);
                    break;
                }

                bd_len = is_10 ? (((int) parent->buffer[6] << 8) | parent->buffer[7]) : parent->buffer[3];
                pos    = hdr_len + bd_len;

                while ((pos + 2) <= total) {
                    uint8_t page = parent->buffer[pos] & 0x3f;
                    uint8_t plen = parent->buffer[pos + 1];

                    if ((pos + 2 + plen) > total) {
                        pd_invalid_field_pl(pd);
                        goto done;
                    }

                    if (page == PD_MS_PAGE_TIMER_PROT) {
                        if (plen >= 3)
                            pd->soft_wp = (parent->buffer[pos + 4] & 0x01) ? 1 : 0;
                    } else if (page == PD_MS_PAGE_OP_MODE) {
                        if (plen >= 1)
                            scsi_pd_set_one_lun(parent, parent->buffer[pos + 2] & 0x01);
                    } else if ((page == GPMODE_R_W_ERROR_PAGE) || (page == GPMODE_FLEXIBLE_DISK_PAGE)) {
                        int copy_len = MIN((int) plen + 2, (int) sizeof(pd->ms_pages_saved.pages[page]));
                        memcpy(pd->ms_pages_saved.pages[page], parent->buffer + pos, copy_len);
                    }

                    pos += 2 + plen;
                }

                pd_update_mode_pages(pd);
                pd_cmd_complete(pd);
            }
            break;

        default:
            pd_cmd_complete(pd);
            break;
    }

done:
    pd_buf_free(parent);
    return (parent->packet_status == PHASE_COMPLETE) ? 1 : 0;
}

void
scsi_pd_command_stop(scsi_cdrom_t *parent)
{
    scsi_pd_t *pd = (scsi_pd_t *) parent->pd;

    if (pd == NULL)
        return;

    pd_cmd_complete(pd);
    pd_buf_free(parent);
}

void
scsi_pd_request_sense_for_scsi(scsi_cdrom_t *parent, uint8_t *buffer, uint8_t alloc_length)
{
    scsi_pd_t *pd = (scsi_pd_t *) parent->pd;

    if (pd == NULL)
        return;

    if (parent->active_lun == PD_ROLE_INVALID) {
        memset(buffer, 0x00, alloc_length);
        if (alloc_length > 0)
            buffer[0] = 0x70;
        if (alloc_length > 2)
            buffer[2] = SENSE_ILLEGAL_REQUEST;
        if (alloc_length > 7)
            buffer[7] = 10;
        if (alloc_length > 12)
            buffer[12] = ASC_INV_LUN;
        return;
    }

    pd_request_sense(pd, buffer, alloc_length);
}

void
scsi_pd_bus_master_error(scsi_cdrom_t *parent)
{
    scsi_pd_t *pd = (scsi_pd_t *) parent->pd;

    if (pd == NULL)
        return;

    pd_buf_free(parent);
    pd_set_sense(pd, SENSE_MEDIUM_ERROR, ASC_UNRECOVERED_READ_ERROR, 0x00);
}

int
scsi_pd_load_drive(cdrom_t *drv, const char *fn)
{
    scsi_cdrom_t *sc;
    scsi_pd_t    *pd;
    int           force_wp = 0;
    const char   *path;
    FILE         *fp;
    int64_t       sz;
    int           was_loaded;

    if ((drv == NULL) || (drv->priv == NULL))
        return 0;

    sc = (scsi_cdrom_t *) drv->priv;
    pd = (scsi_pd_t *) sc->pd;
    if (pd == NULL)
        return 0;

    was_loaded = (pd->fp != NULL);
    if (pd->fp != NULL) {
        fclose(pd->fp);
        pd->fp = NULL;
    }

    path = pd_strip_wp(fn, &force_wp);
    if ((path == NULL) || (path[0] == '\0'))
        return 0;

    pd->read_only = force_wp ? 1 : 0;
    fp            = plat_fopen64(path, pd->read_only ? "rb" : "rb+");
    if ((fp == NULL) && !pd->read_only) {
        fp            = plat_fopen64(path, "rb");
        pd->read_only = 1;
    }
    if (fp == NULL)
        return 0;

    if (fseeko64(fp, 0, SEEK_END) != 0) {
        fclose(fp);
        return 0;
    }
    sz = ftello64(fp);
    if ((sz < PD_SECTOR_SIZE) || ((sz % PD_SECTOR_SIZE) != 0) ||
        ((uint64_t) sz > (uint64_t) PD_MAX_SECTORS * PD_SECTOR_SIZE)) {
        fclose(fp);
        return 0;
    }

    pd->fp           = fp;
    pd->medium_size  = (uint32_t) (sz / PD_SECTOR_SIZE);
    drv->pd_slot     = CDROM_PD_SLOT_PD;
    drv->pd_wp       = pd->read_only;

    if (was_loaded) {
        pd->transition     = 1;
        pd->unit_attention = 0;
    } else {
        pd->transition     = 0;
        pd->unit_attention = 1;
    }

    pd_update_mode_pages(pd);
    pd_log(pd->log, "Loaded PD cartridge \"%s\": %u sectors%s\n",
           path, pd->medium_size, pd->read_only ? " (WP)" : "");

    return 1;
}

void
scsi_pd_unload_drive(cdrom_t *drv)
{
    scsi_cdrom_t *sc;
    scsi_pd_t    *pd;

    if ((drv == NULL) || (drv->priv == NULL))
        return;

    sc = (scsi_cdrom_t *) drv->priv;
    pd = (scsi_pd_t *) sc->pd;
    if (pd == NULL)
        return;

    if (pd->fp != NULL) {
        fclose(pd->fp);
        pd->fp             = NULL;
        pd->medium_size    = 0;
        pd->read_only      = 0;
        pd->transition     = 0;
        pd->unit_attention = 1;
    }

    drv->pd_wp = 0;
    if (drv->pd_slot == CDROM_PD_SLOT_PD)
        drv->pd_slot = CDROM_PD_SLOT_EMPTY;
}
