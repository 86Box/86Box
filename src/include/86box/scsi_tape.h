/*
 * 86Box    A hypervisor and IBM PC system emulator that specializes in
 *          running old operating systems and software designed for IBM
 *          PC systems and compatibles from 1981 through fairly recent
 *          system designs based on the PCI bus.
 *
 *          This file is part of the 86Box distribution.
 *
 *          Implementation of a generic SCSI QIC Tape drive
 *          commands, for SCSI usage.
 *
 * Authors: Plamen Ivanov
 *
 *          Copyright 2025-2026 Plamen Ivanov.
 */
#ifndef EMU_SCSI_TAPE_H
#define EMU_SCSI_TAPE_H

#include <86box/media.h>

#define TAPE_NUM           MEDIA_MAX_DRIVES
#define TAPE_BUF_SIZE      65536
#define TAPE_MAX_TRANSFER  0x00ffffffU
#define TAPE_TIME          10.0
#define TAPE_IMAGE_HISTORY 10

/* SIMH tape image record markers. */
#define TAPE_SIMH_FILEMARK 0x00000000
#define TAPE_SIMH_EOD      0xFFFFFFFF
#define TAPE_SIMH_GAP      0xFFFFFFFE
#define TAPE_SIMH_BAD_REC  0xFFFF0000

enum {
    TAPE_BUS_DISABLED = 0,
    TAPE_BUS_LPT      = 6,  /* coincides with HDD_BUS_LPT/CDROM_BUS_LPT for config strings */
    TAPE_BUS_ATAPI    = 8,  /* coincides with HDD_BUS_ATAPI */
    TAPE_BUS_SCSI     = 9,  /* coincides with HDD_BUS_SCSI */
    TAPE_BUS_FDC      = 11  /* no HDD_BUS counterpart */
};

#define TAPE_DRIVE_TYPE_LPT        TAPE_BUS_LPT
#define TAPE_DRIVE_TYPE_ATAPI      TAPE_BUS_ATAPI
#define TAPE_DRIVE_TYPE_SCSI       TAPE_BUS_SCSI
#define TAPE_DRIVE_TYPE_FDC        TAPE_BUS_FDC
#define TAPE_DRIVE_TYPE_SCSI_ATAPI (-2)
#define TAPE_DRIVE_TYPE_NONE       (-1)

/* Tape media type definitions. */
typedef struct tape_type_t {
    const char *name;
    uint64_t    capacity_bytes;
    uint16_t    default_block_size;
    uint8_t     density_code;
} tape_type_t;

// TODO: Find other tape types
#define KNOWN_TAPE_TYPES 20
static const tape_type_t tape_types[KNOWN_TAPE_TYPES] = {
    { "QIC-150",                      157286400ULL, 512, 0x10 },
    { "QIC-525",                      549978112ULL, 512, 0x11 },
    { "QIC-1000",                    1073741824ULL, 512, 0x12 },
    { "DDS-3",                      12000000000ULL, 512, 0x25 },
    { "DDS-4",                      20000000000ULL, 512, 0x26 },
    { "DAT-72",                     36000000000ULL, 512, 0x47 },
    { "DDS-2",                       4000000000ULL, 512, 0x24 },
    { "Ditto 2 GB",                  1184366592ULL, 512, 0    },
    { "Ditto 3 GB",                  1776549888ULL, 512, 0    }, // Max
#if 0
    // Not yet checked/correct
    { "Ditto 3.7 GB",                2368733184ULL, 512, 0    },
#endif
    { "Ditto 5 GB",                  2963275776ULL, 512, 0    }, // Max
    { "Ditto Max 7 GB",              4147642368ULL, 512, 0    },
#if 0
    // Not yet checked/correct
    { "Ditto Max 10 GB",             5921832960ULL, 512, 0    },
#endif
    { "QIC-80, DC-2080 (205 ft)",      91750400ULL, 512, 0    },
    { "QIC-80, DC-2120 (307.5 ft)",   137625600ULL, 512, 0    },
    { "QIC-80, 425 ft",               189923328ULL, 512, 0    },
    { "QIC-80, 1100 ft",              492699648ULL, 512, 0    },
// QIC-3000
    { "QIC-3010 (255 MB)",            281804800ULL, 512, 0    },
    { "QIC-3020 (500 MB)",            553123840ULL, 512, 0    },
    { "Travan TR-1 (400 MB)",         431751168ULL, 512, 0    },
    { "Travan TR-2 (800 MB)",         707788800ULL, 512, 0    },
    { "Travan TR-3 (1.6 GB)",        1389363200ULL, 512, 0    },
#if 0
    // Not yet checked/correct
    { "Travan TR-4 (4 GB)",          4000000000ULL, 512, 0    },
    { "Travan TR-5 / NS20 (10 GB)", 10000000000ULL, 512, 0    },
    { "Travan TR-7 (20 GB)",        20000000000ULL, 512, 0    },
#endif
};

/* Tape drive type definitions. */
typedef struct tape_drive_type_t {
    const char *vendor;
    const char *model;
    const char *revision;
    uint8_t     default_media;
    int         drive_type;
    int8_t      supported_media[KNOWN_TAPE_TYPES];
} tape_drive_type_t;

#define KNOWN_TAPE_DRIVE_TYPES 9
static const tape_drive_type_t tape_drive_types[KNOWN_TAPE_DRIVE_TYPES] = {
    { "86BOX",   "TAPE",             "1.00", 0, TAPE_DRIVE_TYPE_SCSI_ATAPI, { 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1 } },
    { "ARCHIVE", "VIPER 150 21247",  "2.10", 0, TAPE_DRIVE_TYPE_SCSI_ATAPI, { 1, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0 } },
    { "86Box",   "DAT-72",           "1.00", 5, TAPE_DRIVE_TYPE_SCSI_ATAPI, { 0, 0, 0, 1, 1, 1, 1, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0 } },
    { "ARCHIVE", "Python 04687-XXX", "4.CM", 6, TAPE_DRIVE_TYPE_SCSI_ATAPI, { 0, 0, 0, 0, 0, 0, 1, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0 } },
    { "Colorado", "250",             "",    11, TAPE_DRIVE_TYPE_FDC,        { 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 1, 1, 1, 1, 0, 0, 1, 0, 0 } },
    { "Iomega",  "Ditto 2GB",        "",     7, TAPE_DRIVE_TYPE_LPT,        { 0, 0, 0, 0, 0, 0, 0, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1 } },
    { "Iomega",  "Ditto Max",        "",    10, TAPE_DRIVE_TYPE_LPT,        { 0, 0, 0, 0, 0, 0, 0, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1 } },
    { "Iomega",  "QIC-3020",         "",    15, TAPE_DRIVE_TYPE_LPT,        { 0, 0, 0, 0, 0, 0, 0, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1 } },
    /* The real Sun StorEdge DDS-4 tape drive is an OEM'd HP C5683A mechanism -
       Sun rebadged the case/part number but not the drive's own SCSI identity,
       so "HP"/"C5683A" (not "SUN") is what it genuinely reports via INQUIRY.
       Confirmed via illumos's st_conf.c device-matching table and HP's own
       "hp dds drives technical reference manual, volume 5: unix configuration
       guide" (Edition 9, 2003), which quotes Sun's own st.conf tape-config-list
       entry ("HP      C5683A") verbatim and states the LUN 0 Product ID is
       exactly "C5683A". Firmware revision "9905" is an unconfirmed placeholder
       in HP's real YYWW-style revision format (confirmed by that same manual's
       "firmware revision 9503 or later" example for a sibling autoloader), not
       a confirmed real C5683A revision string. Supports DDS-2/DDS-3 media in
       addition to native DDS-4, per standard one-generation-back DDS
       compatibility (same pattern as the existing DAT-72 entry above). */
    { "HP",      "C5683A",           "9905", 4, TAPE_DRIVE_TYPE_SCSI_ATAPI, { 0, 0, 0, 1, 1, 0, 1, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0 } },
};

typedef struct tape_drive_t {
    uint8_t            id;

    union {
        uint8_t            res;
        /* Reserved for other ID's. */
        uint8_t            res0;
        uint8_t            res1;
        uint8_t            ide_channel;
        uint8_t            scsi_device_id;
        uint8_t            fdd_unit;
        uint8_t            lpt_port;
    };

    uint8_t            bus_type;
    uint8_t            bus_mode;
    uint8_t            read_only;
    uint8_t            pad;
    uint8_t            pad0;

    FILE              *fp;
    void              *priv;

    char               image_path[MAX_IMAGE_PATH_LEN];
    char               prev_image_path[MAX_IMAGE_PATH_LEN + 256];

    char              *image_history[TAPE_IMAGE_HISTORY];

    uint32_t           type;
    uint32_t           medium_type;
} tape_drive_t;

typedef struct tape_t {
    mode_sense_pages_t ms_pages_saved;

    tape_drive_t      *drv;
#ifdef EMU_IDE_H
    ide_tf_t          *tf;
#else
    void              *tf;
#endif

    void              *log;

    uint8_t           *buffer;
    size_t             buffer_sz;
    uint8_t            pad_cdb[16]; /* Pad for scsi_common_t alignment */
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

    /* Tape-specific state. */
    uint64_t           tape_pos;       /* Current byte position in the .tap file. */
    uint64_t           data_pos;       /* Logical data bytes before tape_pos. */
    uint32_t           block_size;     /* Current fixed block size (0 = variable block mode). */
    uint32_t           num_blocks;     /* Current logical block number. */
    uint64_t           tape_length;    /* File size of the .tap image. */
    int                eot;            /* End-of-tape reached. */
    int                bot;            /* Beginning-of-tape. */
    int                filemark_pending; /* A filemark was just encountered. */
    uint8_t            check_after_data; /* Finish the data phase with CHECK CONDITION. */
    uint8_t            active_partition; /* Selected logical partition. */
    uint8_t            aux_filemark;     /* Filemark follows auxiliary data. */
    uint8_t            aux_filemark_seen; /* Current position is past that mark. */
    uint8_t           *aux_buf;          /* Virtual auxiliary partition data. */
    uint32_t           aux_buf_size;     /* Allocated auxiliary buffer size. */
    uint32_t           aux_data_len;     /* Bytes of valid auxiliary data. */
    uint32_t           aux_pos;          /* Byte position in auxiliary data. */

    /* Read-ahead buffer for re-blocking: when a SIMH record is larger than
       the requested fixed block size, the unconsumed remainder is stored here
       so the next READ can pick up where we left off. */
    uint8_t           *rec_buf;        /* Residual record data. */
    uint32_t           rec_buf_size;   /* Allocated size of rec_buf. */
    uint32_t           rec_remaining;  /* Bytes remaining in rec_buf. */
    uint32_t           rec_offset;     /* Current read offset in rec_buf. */
} tape_t;

extern tape_drive_t tape_drives[TAPE_NUM];

#define tape_sense_error dev->sense[0]
#define tape_sense_key   dev->sense[2]
#define tape_info        *(uint32_t *) &(dev->sense[3])
#define tape_asc         dev->sense[12]
#define tape_ascq        dev->sense[13]

#ifdef __cplusplus
extern "C" {
#endif

extern void tape_disk_close(const tape_t *dev);
extern void tape_disk_reload(const tape_t *dev);
extern void tape_insert(tape_t *dev);

extern void tape_global_init(void);
extern void tape_hard_reset(void);

/**
 * @brief Mounts an image in a tape drive on any bus (SCSI, ATAPI, FDC or LPT)
 *        and signals it to the machine.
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
 * @return FAT_IMAGE_OK. A failed load leaves the drive empty.
 */
extern int  tape_mount(const uint8_t id, const char *path, int wp, int *left_out);
/**
 * @brief Ejects the tape from a tape drive on any bus.
 *
 * Reports the change through media_changed().
 *
 * @param id Drive number.
 */
extern void tape_eject(const uint8_t id);
/**
 * @brief Re-mounts a tape: the previously ejected image on a SCSI or ATAPI
 *        drive, the configured image on an FDC or LPT drive.
 *
 * Reports the change through media_changed().
 *
 * @param id Drive number.
 */
extern void tape_reload(const uint8_t id);

extern void tape_reset(scsi_common_t *sc);
extern int  tape_is_empty(const uint8_t id);
extern void tape_load(const tape_t *dev, const char *fn, const int skip_insert);
extern void tape_close(void);

#ifdef __cplusplus
}
#endif

#endif /*EMU_SCSI_TAPE_H*/
