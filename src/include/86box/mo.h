/*
 * 86Box    A hypervisor and IBM PC system emulator that specializes in
 *          running old operating systems and software designed for IBM
 *          PC systems and compatibles from 1981 through fairly recent
 *          system designs based on the PCI bus.
 *
 *          This file is part of the 86Box distribution.
 *
 *          Implementation of a generic Magneto-Optical Disk drive
 *          commands, for both ATAPI and SCSI usage.
 *
 * Authors: Natalia Portillo <claunia@claunia.com>
 *          Miran Grca, <mgrca8@gmail.com>
 *          Fred N. van Kempen, <decwiz@yahoo.com>
 *
 *          Copyright 2020-2025 Natalia Portillo.
 *          Copyright 2020-2025 Miran Grca.
 *          Copyright 2020-2025 Fred N. van Kempen
 */
#ifndef EMU_MO_H
#define EMU_MO_H

#include <86box/media.h>

#define MO_NUM   MEDIA_MAX_DRIVES

#define BUF_SIZE 32768

#define MO_TIME  10.0

#define MO_IMAGE_HISTORY 10

typedef struct mo_type_t {
    const char *name;
    uint32_t    sectors;
    uint16_t    bytes_per_sector;
    uint8_t     medium_type_code; /* In the mode parameter header. */
} mo_type_t;

#define KNOWN_MO_TYPES 14
/* The M.O. disks come first in the table; the rest are Hi-MD discs. */
#define KNOWN_MO_DISK_TYPES 10
static const mo_type_t mo_types[KNOWN_MO_TYPES] = {
  // 3.5" standard M.O. disks
    { "3.5\" 128 MB (ISO 10090)", 248826,   512 },
    { "3.5\" 230 MB (ISO 13963)", 446325,   512 },
    { "3.5\" 540 MB (ISO 15498)", 1041500,  512 },
    { "3.5\" 640 MB (ISO 15498)", 310352,  2048 },
    { "3.5\" 1.3 GB (GigaMO)",    605846,  2048 },
    { "3.5\" 2.3 GB (GigaMO 2)",  1063146, 2048 },
  // 5.25" M.O. disks
    { "5.25\" 600 MB",            573624,   512 },
    { "5.25\" 650 MB",            314568,  1024 },
    { "5.25\" 1 GB",              904995,   512 },
    { "5.25\" 1.3 GB",            637041,  1024 },
  /* Hi-MD: the 1 GB disc and standard discs in Hi-MD format */
    { "Hi-MD 1 GB",               494023,  2048, 0x44 },
    { "Hi-MD on MDW-60",          112311,  2048, 0x00 },
    { "Hi-MD on MDW-74",          138363,  2048, 0x00 },
    { "Hi-MD on MDW-80",          149373,  2048, 0x00 },
};

enum {
    MO_BUS_DISABLED =  0,
    MO_BUS_LPT      =  6,
    MO_BUS_ATAPI    =  8,
    MO_BUS_SCSI     =  9,
    MO_BUS_USB      = 10
};

#define MO_DRIVE_TYPE_LPT            MO_BUS_LPT
#define MO_DRIVE_TYPE_ATAPI          MO_BUS_ATAPI
#define MO_DRIVE_TYPE_SCSI           MO_BUS_SCSI
#define MO_DRIVE_TYPE_SCSI_ATAPI     (-2)
#define MO_DRIVE_TYPE_NONE           (-1)
#define MO_DRIVE_TYPE_ATAPI_LPT      (-3)
#define MO_DRIVE_TYPE_SCSI_ATAPI_LPT (-4)

typedef struct mo_drive_type_t {
    const char *vendor;
    const char *model;
    const char *revision;
    uint8_t     default_media;
    int8_t      drive_type;
    int8_t      supported_media[KNOWN_MO_TYPES];
} mo_drive_type_t;

/* The number of a drive type is saved in configuration files, so new types go at the end of the table. */
#define MO_TYPE_SONY_HIMD   28

#define KNOWN_MO_DRIVE_TYPES 29
static const mo_drive_type_t mo_drive_types[KNOWN_MO_DRIVE_TYPES] = {
    { "86BOX",    "MAGNETO OPTICAL", "1.00", 0, MO_DRIVE_TYPE_SCSI_ATAPI, { 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1 }},
    { "FUJITSU",  "M2512A",          "1314", 0, MO_DRIVE_TYPE_SCSI,       { 1, 1, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0 }},
    { "FUJITSU",  "M25-MCC3064AP",   "0051", 0, MO_DRIVE_TYPE_ATAPI,      { 1, 1, 1, 1, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0 }}, /* ATAPI */
    { "FUJITSU",  "M2513-MCC3064SS", "1.00", 0, MO_DRIVE_TYPE_SCSI,       { 1, 1, 1, 1, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0 }},
    { "FUJITSU",  "MCE3130AP",       "0011", 0, MO_DRIVE_TYPE_ATAPI,      { 1, 1, 1, 1, 1, 0, 0, 0, 0, 0, 0, 0, 0, 0 }}, /* ATAPI */
    { "FUJITSU",  "MCE3130SS",       "0070", 0, MO_DRIVE_TYPE_SCSI,       { 1, 1, 1, 1, 1, 0, 0, 0, 0, 0, 0, 0, 0, 0 }},
    { "FUJITSU",  "MCF3064AP",       "0030", 0, MO_DRIVE_TYPE_ATAPI,      { 1, 1, 1, 1, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0 }}, /* ATAPI */
    { "FUJITSU",  "MCF3064SS",       "0030", 0, MO_DRIVE_TYPE_SCSI,       { 1, 1, 1, 1, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0 }},
    { "FUJITSU",  "MCF3064UB",       "0030", 0, MO_DRIVE_TYPE_SCSI,       { 1, 1, 1, 1, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0 }}, /* USB */
    { "FUJITSU",  "MCJ3230AP-S",     "0030", 0, MO_DRIVE_TYPE_ATAPI,      { 1, 1, 1, 1, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0 }}, /* ATAPI */
    { "FUJITSU",  "MCJ3230SS-S",     "0030", 0, MO_DRIVE_TYPE_SCSI,       { 1, 1, 1, 1, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0 }},
    { "FUJITSU",  "MCJ3230UB-S",     "0040", 0, MO_DRIVE_TYPE_SCSI,       { 1, 1, 1, 1, 1, 1, 0, 0, 0, 0, 0, 0, 0, 0 }}, /* USB */
    { "HP",       "S6300.65",        "1.00", 6, MO_DRIVE_TYPE_SCSI,       { 0, 0, 0, 0, 0, 0, 1, 1, 0, 0, 0, 0, 0, 0 }},
    { "HP",       "C1716C",          "1.00", 6, MO_DRIVE_TYPE_SCSI,       { 0, 0, 0, 0, 0, 0, 1, 1, 0, 1, 0, 0, 0, 0 }},
    { "IBM",      "0632AAA",         "1.00", 6, MO_DRIVE_TYPE_SCSI,       { 0, 0, 0, 0, 0, 0, 1, 1, 0, 0, 0, 0, 0, 0 }},
    { "IBM",      "0632CHC",         "1.00", 6, MO_DRIVE_TYPE_SCSI,       { 0, 0, 0, 0, 0, 0, 1, 1, 0, 1, 0, 0, 0, 0 }},
    { "IBM",      "0632CHX",         "1.00", 6, MO_DRIVE_TYPE_SCSI,       { 0, 0, 0, 0, 0, 0, 1, 1, 0, 1, 0, 0, 0, 0 }},
    { "IBM",      "MD3125A",         "1.00", 0, MO_DRIVE_TYPE_SCSI,       { 1, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0 }},
    { "IBM",      "MD3125B",         "1.00", 0, MO_DRIVE_TYPE_SCSI,       { 1, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0 }},
    { "IBM",      "MTA-3127",        "1.00", 0, MO_DRIVE_TYPE_SCSI,       { 1, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0 }},
    { "IBM",      "MTA-3230",        "1.00", 0, MO_DRIVE_TYPE_SCSI,       { 1, 1, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0 }},
    { "MATSHITA", "LF-3000",         "1.00", 0, MO_DRIVE_TYPE_SCSI,       { 1, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0 }},
    { "MOST",     "RMD-5100",        "1.00", 0, MO_DRIVE_TYPE_SCSI,       { 1, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0 }},
    { "RICOH",    "RO-5031E",        "1.00", 6, MO_DRIVE_TYPE_SCSI,       { 0, 0, 0, 0, 0, 0, 1, 1, 0, 0, 0, 0, 0, 0 }},
    { "SONY",     "SMO-C301",        "1.00", 0, MO_DRIVE_TYPE_SCSI,       { 1, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0 }},
    { "SONY",     "SMO-C501",        "1.00", 0, MO_DRIVE_TYPE_SCSI,       { 0, 0, 0, 0, 0, 0, 1, 1, 0, 0, 0, 0, 0, 0 }},
    { "TEAC",     "OD-3000",         "1.00", 0, MO_DRIVE_TYPE_SCSI,       { 1, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0 }},
    { "TOSHIBA",  "OD-D300",         "1.00", 0, MO_DRIVE_TYPE_SCSI,       { 1, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0 }},
    /* SONY Hi-MD: Aaru device report 173, a USB Walkman, kept here as SCSI like the other USB drives. The MD DATA
       drives are not M.O. drives, see md.h. */
    { "SONY",     "Hi-MD WALKMAN",   "1000", 10, MO_DRIVE_TYPE_SCSI,      { 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 1, 1, 1, 1 }},
};

typedef struct mo_drive_t {
    uint8_t            id;

    union {
        uint8_t            res;
        /* Reserved for other ID's. */
        uint8_t            res0;
        uint8_t            res1;
        uint8_t            ide_channel;
        uint8_t            scsi_device_id;
    };

    uint8_t            bus_type;  /* 0 = ATAPI, 1 = SCSI */
    uint8_t            bus_mode;  /* Bit 0 = PIO suported;
                                     Bit 1 = DMA supportd. */
    uint8_t            read_only; /* Struct variable reserved for
                                     media status. */
    uint8_t            pad;
    uint8_t            folder_image; /* the medium was built from a folder or an archive */

    FILE              *fp;
    void              *priv;

    char               image_path[MAX_IMAGE_PATH_LEN];
    char               prev_image_path[MAX_IMAGE_PATH_LEN + 256];

    char              *image_history[MO_IMAGE_HISTORY];

    uint32_t           type;
    uint32_t           medium_size;
    uint32_t           base;
    uint16_t           sector_size;

    int                supported;

    uint32_t           medium_type;
} mo_drive_t;

typedef struct mo_t {
    mode_sense_pages_t ms_pages_saved;

    mo_drive_t        *drv;
#ifdef EMU_IDE_H
    ide_tf_t          *tf;
#else
    void              *tf;
#endif

    void *             log;

    uint8_t           *buffer;
    size_t             buffer_sz;
    uint8_t            atapi_cdb[16];
    uint8_t            current_cdb[16];
    uint8_t            sense[256];

    uint8_t            id;
    uint8_t            cur_lun;
    uint8_t            pad0;
    uint8_t            pad1;

    uint16_t           max_transfer_len;
    uint16_t           pad2;

    int                requested_blocks;
    int                packet_status;
    int                total_length;
    int                do_page_save;
    int                unit_attention;
    int                request_pos;
    int                old_len;
    int                transition;

    uint32_t           sector_pos;
    uint32_t           sector_len;
    uint32_t           packet_len;
    uint32_t           block_len;

    double             callback;

    uint8_t            (*ven_cmd)(void *sc, uint8_t *cdb, int32_t *BufLen);
} mo_t;

extern mo_drive_t  mo_drives[MO_NUM];

#define mo_sense_error dev->sense[0]
#define mo_sense_key   dev->sense[2]
#define mo_info        *(uint32_t *) &(dev->sense[3])
#define mo_asc         dev->sense[12]
#define mo_ascq        dev->sense[13]

#ifdef __cplusplus
extern "C" {
#endif

extern void mo_disk_close(const mo_t *dev);
extern void mo_disk_reload(const mo_t *dev);
extern void mo_insert(mo_t *dev);

extern void mo_global_init(void);
extern void mo_hard_reset(void);

extern void mo_reset(scsi_common_t *sc);
extern int  mo_is_empty(const uint8_t id);
extern void mo_load(const mo_t *dev, const char *fn, const int skip_insert);
/* Mounts a folder or an archive and returns a fat_image_result_t; if left_out isn't NULL, it gets the
   FAT_IMAGE_LEFT_OUT_* flags of what didn't fit. */
extern int  mo_mount_folder(mo_t *dev, const char *fn, const int skip_insert, int *left_out);
extern void mo_close(void);

/**
 * @brief Mounts an image, a folder or an archive in a magneto-optical drive
 *        and signals it to the machine. The CPU is paused around folder work.
 *
 * Reports the change through media_changed().
 *
 * @param id       Drive number.
 * @param path     Image path, optionally prefixed with "wp://"; NULL or an
 *                 empty string ejects.
 * @param wp       Non-zero to mount write-protected; a "wp://" prefix has the
 *                 same effect.
 * @param left_out If not NULL, receives the FAT_IMAGE_LEFT_OUT_* flags of the
 *                 files that did not fit into a folder image.
 * @return FAT_IMAGE_OK, or the fat_image_result_t of a folder or archive that
 *         could not be built. A failed mount of either kind leaves the drive
 *         empty. Does nothing if the drive has no device.
 */
extern int  mo_mount(const uint8_t id, const char *path, int wp, int *left_out);
/**
 * @brief Ejects the medium from a magneto-optical drive and signals it to the machine.
 *
 * Reports the change through media_changed().
 *
 * @param id Drive number.
 */
extern void mo_eject(const uint8_t id);
/**
 * @brief Re-mounts the previously ejected image in a magneto-optical drive.
 *
 * Reports the change through media_changed().
 *
 * @param id Drive number.
 */
extern void mo_reload(const uint8_t id);

#ifdef __cplusplus
}
#endif

#endif /*EMU_MO_H*/
