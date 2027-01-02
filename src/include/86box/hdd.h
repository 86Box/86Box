/*
 * 86Box    A hypervisor and IBM PC system emulator that specializes in
 *          running old operating systems and software designed for IBM
 *          PC systems and compatibles from 1981 through fairly recent
 *          system designs based on the PCI bus.
 *
 *          This file is part of the 86Box distribution.
 *
 *          Definitions for the hard disk image handler.
 *
 * Authors: Miran Grca, <mgrca8@gmail.com>
 *          Fred N. van Kempen, <decwiz@yahoo.com>
 *
 *          Copyright 2016-2018 Miran Grca.
 *          Copyright 2017-2018 Fred N. van Kempen.
 */
#ifndef EMU_HDD_H
#define EMU_HDD_H

#include <stddef.h>
#include <stdio.h>
#include <86box/media.h>

#define IMG_FMT_RAW         0
#define IMG_FMT_HDI         1
#define IMG_FMT_HDX         2
#define IMG_FMT_VHD_FIXED   3
#define IMG_FMT_VHD_DYNAMIC 4
#define IMG_FMT_VHD_DIFF    5
#define IMG_FMT_NHD         6
#define IMG_FMT_QCOW2       7
#define IMG_FMT_QCOW2_DIFF  8

#define HDD_IMAGE_RAW       0
#define HDD_IMAGE_HDI       1
#define HDD_IMAGE_HDX       2
#define HDD_IMAGE_VHD       3
#define HDD_IMAGE_NHD       4
#define HDD_IMAGE_QCOW2     5
#define HDD_IMAGE_THD       6 /* T98: 256-byte header, fixed 33x8 SASI geometry */
#define HDD_IMAGE_SLH       7 /* SL9821 */
#define HDD_IMAGE_V98       8 /* Virtual98 (.hdd) */
#define HDD_IMAGE_86H       9

/* A PC-98 container: a header with the geometry, then flat sectors. */
#define HDD_IMAGE_IS_PC98_NATIVE(t) (((t) == HDD_IMAGE_HDI) || ((t) == HDD_IMAGE_NHD) || ((t) == HDD_IMAGE_THD) || \
                                     ((t) == HDD_IMAGE_SLH) || ((t) == HDD_IMAGE_V98))

#define HDD_VHD_BLOCK_LARGE 4096
#define HDD_VHD_BLOCK_SMALL 1024

#define HDD_NUM             88 /* total of 88 images supported */
/*
   Slots after the configured ones, one per removable disk drive (RDISK_NUM).
   A removable drive on the IDE (ATA) bus uses its slot for the geometry and
   timing the IDE code reads from hdd[], while hdd_image_read() and friends
   pass sector I/O on that slot to the cartridge image (rdisk_ata_*()). They
   are never configured, saved or listed as hard disks.
 */
#define HDD_RDISK_SLOTS     MEDIA_MAX_DRIVES
/*
   Slots after those, one per CD-ROM drive (CDROM_NUM): a DVD-RAM disc in
   the drive is kept in a hard disk image and loaded into its drive's slot.
   They are never configured, saved or listed as hard disks either.
 */
#define HDD_DVDRAM_SLOTS    MEDIA_MAX_DRIVES
#define HDD_DVDRAM_SLOT(n)  (HDD_NUM + HDD_RDISK_SLOTS + (n))
#define HDD_SLOTS           (HDD_NUM + HDD_RDISK_SLOTS + HDD_DVDRAM_SLOTS)
#define HDD_IS_RDISK_SLOT(id) (((id) >= HDD_NUM) && ((id) < (HDD_NUM + HDD_RDISK_SLOTS)))

/* Hard Disk bus types. */
#if 0
/* Bit 4 = DMA supported (0 = no, 1 yes) - used for IDE and ATAPI only;
   Bit 5 = Removable (0 = no, 1 yes). */

enum {
    BUS_DISABLED            = 0x00,

    BUS_MFM                 = 0x01,    /* These four are for hard disk only. */
    BUS_XIDE                = 0x02,
    BUS_XTA                 = 0x03,
    BUS_ESDI                = 0x04,

    BUS_PANASONIC           = 0x21,    / These four are for CD-ROM only. */
    BUS_PHILIPS             = 0x22,
    BUS_SONY                = 0x23,
    BUS_MITSUMI             = 0x24,

    BUS_IDE_PIO_ONLY        = 0x05,
    BUS_IDE_PIO_AND_DMA     = 0x15,
    BUS_IDE_R_PIO_ONLY      = 0x25,
    BUS_IDE_R_PIO_AND_DMA   = 0x35,

    BUS_ATAPI_PIO_ONLY      = 0x06,
    BUS_ATAPI_PIO_AND_DMA   = 0x16,
    BUS_ATAPI_R_PIO_ONLY    = 0x26,
    BUS_ATAPI_R_PIO_AND_DMA = 0x36,

    BUS_SASI                = 0x07,
    BUS_SASI_R              = 0x27,

    BUS_SCSI                = 0x08,
    BUS_SCSI_R              = 0x28,

    BUS_USB                 = 0x09,
    BUS_USB_R               = 0x29
};
#else
enum {
    HDD_BUS_DISABLED = 0,
    HDD_BUS_MFM      = 1,
    HDD_BUS_XTA      = 2,
    HDD_BUS_ESDI     = 3,
    HDD_BUS_LPT      = 6,
    HDD_BUS_IDE      = 7,
    HDD_BUS_ATAPI    = 8,
    HDD_BUS_SCSI     = 9,
    HDD_BUS_USB      = 10,
    HDD_BUS_SASI     = 16, /* Shared storage UI IDs 12..15 belong to CD-ROM buses. */
    HDD_BUS_MAX      = HDD_BUS_SASI + 1
};
#endif

/* The bridge of a hard disk on bus LPT. */
enum {
    HDD_LPT_ON26 = 0, /* OnSpec 90c26 */
    HDD_LPT_EPAT = 1, /* Shuttle EPAT */
    HDD_LPT_EPIA = 2, /* Shuttle EPIA */
    HDD_LPT_BPCK = 3, /* MicroSolutions BackPack */
    HDD_LPT_FRPW = 4, /* Freecom Power */
    HDD_LPT_FRIQ = 5, /* Freecom IQ */
    HDD_LPT_BRIDGES
};

enum {
    HDD_OP_SEEK  = 0,
    HDD_OP_READ  = 2,
    HDD_OP_WRITE = 3
};

#define HDD_OVERHEAD_TIME 50.0
#define HDD_MAX_ZONES     16
#define HDD_MAX_CACHE_SEG 16

typedef struct hdd_preset_t {
    const char *name;
    const char *internal_name;
    const char *vendor;
    const char *model;
    const char *version;
    uint8_t     generic;  /* Accept user-supplied drive identity. */
    uint8_t     scsi_std; /* SCSI standard, 0 for non-SCSI presets. */
    uint32_t    tracks;   /* Default image geometry; 0 = unknown. */
    uint32_t    hpc;
    uint32_t    spt;
    uint32_t    zones;
    uint32_t    avg_spt;
    uint32_t    heads;
    uint32_t    rpm;
    uint32_t    rcache_num_seg;
    uint32_t    rcache_seg_size;
    uint32_t    max_multiple;
    double      full_stroke_ms;
    double      track_seek_ms;
    const char *mechanism; /* Matching physical drive profile, NULL for generic. */
} hdd_preset_t;

typedef struct hdd_cache_seg_t {
    uint32_t id;
    uint32_t lba_addr;
    uint32_t ra_addr;
    uint32_t host_addr;
    uint8_t  lru;
    uint8_t  valid;
} hdd_cache_seg_t;

typedef struct hdd_cache_t {
    // Read cache
    hdd_cache_seg_t segments[HDD_MAX_CACHE_SEG];
    uint32_t        num_segments;
    uint32_t        segment_size;
    uint32_t        ra_segment;
    uint8_t         ra_ongoing;
    uint64_t        ra_start_time;

    // Write cache
    uint32_t write_addr;
    uint32_t write_pending;
    uint32_t write_size;
    uint64_t write_start_time;
} hdd_cache_t;

typedef struct hdd_zone_t {
    uint32_t cylinders;
    uint32_t sectors_per_track;
    double   sector_time_usec;
    uint32_t start_sector;
    uint32_t end_sector;
    uint32_t start_track;
} hdd_zone_t;

/* Define the virtual Hard Disk. */
typedef struct hard_disk_t {
    uint8_t           id;

    union {
        /* Needed for Settings to reduce the number of if's */
        uint8_t           channel;

        uint8_t           mfm_channel;
        uint8_t           sasi_channel;
        uint8_t           esdi_channel;
        uint8_t           xta_channel;
        uint8_t           ide_channel;
        uint8_t           scsi_id;
    };

    uint8_t            bus_type;
    uint8_t            bus_mode;     /* Bit 0 = PIO suported;
                                        Bit 1 = DMA supportd. */
    uint8_t            wp;           /* Disk has been mounted
                                        READ-ONLY */
    uint8_t            raw_device;   /* Path is a raw block device
                                        (e.g. /dev/sdX, /dev/diskN) */
    uint8_t            lpt_bridge;   /* Bus LPT: HDD_LPT_* */
    uint8_t            safe_writes;  /* QCOW2: sync points between write steps */
    uint8_t            create_86d; /* Allow a new magnetic state sidecar */

    void              *priv;

    char               fn[MAX_IMAGE_PATH_LEN];     /* Name of current image file */
    /* Differential VHD parent file */
    char               vhd_parent[1280];
    /* QCOW2 external data file the user allowed outside the image's directory */
    char               qcow2_data_file[MAX_IMAGE_PATH_LEN];

    uint32_t           seek_pos;
    uint32_t           seek_len;
    uint32_t           base;
    uint32_t           spt;          /* Physical geometry parameters */
    uint32_t           hpc;
    uint32_t           tracks;
    uint32_t           speed_preset;
    uint32_t           audio_profile;

    uint32_t           num_zones;
    uint32_t           phy_cyl;
    uint32_t           phy_heads;
    uint32_t           rpm;
    uint32_t           cur_cylinder;
    uint32_t           cur_track;
    uint32_t           cur_addr;
    uint32_t           vhd_blocksize;

    uint8_t            max_multiple_block;
    uint8_t            pad1[3];

    const char        *vendor;

    const char        *model;

    const char        *version;

    char               custom_vendor[9];
    char               custom_model[41];
    char               custom_version[5];

    hdd_zone_t         zones[HDD_MAX_ZONES];

    hdd_cache_t        cache;

    double             avg_rotation_lat_usec;
    double             full_stroke_usec;
    double             head_switch_usec;
    double             cyl_switch_usec;
} hard_disk_t;

#ifdef EMU_DEVICE_H
extern const device_t *hdd_lpt_bridge_device(int bridge);
#endif
extern const char *hdd_lpt_bridge_get_internal_name(int bridge);
extern int         hdd_lpt_bridge_get_from_internal_name(const char *s);
extern const char *hdd_lpt_bridge_get_name(int bridge);
extern int         cdrom_lpt_bridge_valid(int bridge);

extern hard_disk_t  hdd[HDD_SLOTS];
#define HDD_TABLE_COUNT 134
extern unsigned int hdd_table[HDD_TABLE_COUNT + 1][3];
extern hdd_preset_t hdd_speed_presets[];
extern const int    hdd_speed_presets_num;

extern int   hdd_init(void);
extern int   hdd_string_to_bus(char *str, int cdrom);
extern char *hdd_bus_to_string(int bus, int cdrom);
extern int   hdd_is_valid(int c);

typedef enum hdd_image_result_t {
    HDD_IMAGE_OK                = 0,
    HDD_IMAGE_ERR_INVALID_PARAM = -1,
    HDD_IMAGE_ERR_OPEN          = -2,
    HDD_IMAGE_ERR_IO            = -3,
    HDD_IMAGE_ERR_TOO_LARGE     = -4,
    HDD_IMAGE_ERR_UNSUPPORTED   = -5,
    HDD_IMAGE_ERR_TRUNCATED     = -6,
    HDD_IMAGE_ERR_VHD_TIMESTAMP = -7,
    HDD_IMAGE_ERR_VHD           = -8,
    HDD_IMAGE_ERR_EXISTS        = -9,
    HDD_IMAGE_ERR_BACKING       = -10  /* The parent (backing) image is missing or unreadable. */
} hdd_image_result_t;

typedef void (*hdd_image_progress_cb_t)(int percent, void *priv);

/* How the data area of a raw, HDI, HDX or NHD image is allocated. */
#define HDD_IMAGE_ALLOC_DEFAULT  0 /* Sparse on Unix hosts, written with zeros elsewhere. */
#define HDD_IMAGE_ALLOC_SPARSE   1 /* Only the size is set; the host allocates on write. */
#define HDD_IMAGE_ALLOC_ZERO     2 /* Every byte is written with zeros. */
#define HDD_IMAGE_ALLOC_PREALLOC 3 /* The host reserves the space without writing it. */

typedef struct hdd_image_create_params_t {
    const char             *path;
    int                     format;
    uint32_t                cylinders;
    uint32_t                heads;
    uint32_t                spt;
    uint32_t                sector_size;
    uint32_t                vhd_blocksize;
    const char             *vhd_parent;         /* Also the backing file of IMG_FMT_QCOW2_DIFF. */
    uint32_t                qcow2_cluster_size; /* 0: 64 KiB. */
    int                     raw_alloc;          /* HDD_IMAGE_ALLOC_*. */
    int                     exclusive;
    hdd_image_progress_cb_t progress_cb;
    void                   *progress_priv;
} hdd_image_create_params_t;

typedef struct hdd_image_info_t {
    uint8_t  type;
    uint8_t  is_block_device;
    uint8_t  read_only;
    uint32_t base;
    uint32_t sector_size;
    uint32_t cylinders;
    uint32_t heads;
    uint32_t spt;
    uint32_t vhd_blocksize;
    uint64_t size_bytes;
} hdd_image_info_t;

enum {
    HDD_LOAD_PC98_IDE_256B = 1 /* Allow 256-byte PC-98 images on IDE, addressed as 512-byte sectors */
};

extern void     hdd_image_init(void);
extern int      hdd_image_load(int id);
extern int      hdd_image_load_ex(int id, uint32_t flags);
extern int      hdd_image_load_with_preset(int id);
extern int      hdd_image_seek(int id, uint32_t sector);
extern int      hdd_image_read(int id, uint32_t sector, uint32_t count, uint8_t *buffer);
/* Async IDE workers issue only backend I/O. The emulation thread finishes
   the physical read against the synchronized head and spindle state. */
extern int      hdd_image_read_backend(int id, uint32_t sector, uint32_t count, uint8_t *buffer);
extern int      hdd_image_finish_read(int id, uint32_t sector, uint32_t count, uint8_t *buffer);
extern int      hdd_image_track_active(uint8_t id);
extern int      hdd_image_track_error(uint8_t id);
extern void     hdd_image_track_attempt(uint8_t id,unsigned attempt);
extern int      hdd_image_track_bad_id(uint8_t id);
extern void     hdd_image_track_long(uint8_t id,uint8_t *check,int write);
extern int      hdd_image_track_corrected(uint8_t id);
extern int      hdd_image_track_precomp(uint8_t id,int cylinder);
extern int      hdd_image_format_track(uint8_t id,uint32_t first,uint32_t count,const uint8_t *table);
extern double   hdd_image_index_delay(uint8_t id,uint32_t lba,double after_us);
extern int      hdd_image_read_ex(int id, uint32_t sector, uint32_t count, uint8_t *buffer);
extern int      hdd_image_write(int id, uint32_t sector, uint32_t count, uint8_t *buffer);
extern int      hdd_image_write_ex(int id, uint32_t sector, uint32_t count, uint8_t *buffer);
extern int      hdd_image_zero(int id, uint32_t sector, uint32_t count);
extern int      hdd_image_zero_ex(int id, uint32_t sector, uint32_t count);

/* Positioned I/O on a raw image file that bypasses the stdio buffer, so writes
   need no fflush(). Once used on a stream, do not also access its data with
   fread()/fwrite(). Return 0 if all len bytes were transferred, else -1. */
extern int      hdd_file_pread(FILE *f, void *buf, size_t len, uint64_t off);
extern int      hdd_file_pwrite(FILE *f, const void *buf, size_t len, uint64_t off);
extern uint32_t hdd_image_get_last_sector(int id);
extern uint32_t hdd_image_get_pos(int id);
extern uint8_t  hdd_image_get_type(int id);
extern uint32_t hdd_image_get_sector_size(int id);
extern int      hdd_image_is_read_only(int id);
extern int      hdd_image_is_loaded(int id);
extern uint32_t hdd_image_sasi_blocks(int id, uint32_t bios_spt);
extern int      hdd_image_sasi_read(int id, uint32_t lba, uint32_t count, uint32_t bios_spt, uint8_t *buffer);
extern int      hdd_image_sasi_write(int id, uint32_t lba, uint32_t count, uint32_t bios_spt, const uint8_t *buffer);
extern void     hdd_image_unload(int id, int fn_preserve);
extern void     hdd_image_close(int id);
extern void     hdd_image_sync(int id);
extern void     hdd_image_sync_all(void);
extern void     hdd_image_calc_chs(uint32_t *c, uint32_t *h, uint32_t *s, uint32_t size);
extern int      hdd_image_header_is_sane(uint8_t type, uint32_t base, uint32_t sector_size, uint32_t cylinders, uint32_t heads, uint32_t spt, uint64_t file_size);
extern int      hdd_image_probe(const char *path, hdd_image_info_t *info);
extern int      hdd_image_fix_vhd_timestamp(const char *path);
extern int      hdd_image_create(hdd_image_create_params_t *params);
/* Hands the image's buffered writes on (guest cache flushes). */
extern int      hdd_image_flush(int id);
/* Releases sectors the guest no longer uses, where the format can. */
extern int      hdd_image_discard(int id, uint32_t sector, uint32_t count);
/* A short description of an image for tooltips; 0 if there is nothing
   to add to the file name. */
extern int      hdd_image_describe(const char *path, char *buf, size_t size);
/* The parent of a QCOW2 image as stored in it, even if it is missing. */
extern int      hdd_image_qcow2_backing_name(const char *path, char *buf, size_t size);
/* Points a QCOW2 image at another parent image. */
extern int      hdd_image_qcow2_relink(const char *path, const char *new_parent);

/* Sector I/O of a removable drive's slot, implemented in rdisk.c. */
extern int      rdisk_ata_read(int slot, uint32_t sector, uint32_t count, uint8_t *buffer);
extern int      rdisk_ata_write(int slot, uint32_t sector, uint32_t count, const uint8_t *buffer);
extern int      rdisk_ata_zero(int slot, uint32_t sector, uint32_t count);
extern uint32_t rdisk_ata_last_sector(int slot);
extern int      rdisk_ata_media_present(int slot);
extern int      rdisk_ata_write_protected(int slot);
extern int      rdisk_ata_take_media_change(int slot); /* 1 once after a change */
extern void     rdisk_ata_lock(int slot, int lock);
extern int      rdisk_ata_eject(int slot);             /* -1 while locked */
extern int      rdisk_ata_soft_protect(int slot, uint8_t subcommand); /* -1: unsupported */

extern int image_is_hdi(const char *s);
extern int image_is_hdx(const char *s, int check_signature);
extern int image_is_vhd(const char *s, int check_signature);
extern int image_is_nhd(const char *s, int check_signature);
extern int image_is_qcow2(const char *s, int check_signature);
extern int image_is_thd(const char *s);
extern int image_is_slh(const char *s);
extern int image_is_v98(const char *s, int check_signature);
extern int image_is_pc98_native(const char *s);

#ifdef PHYSICAL_STORAGE
extern double      hdd_timing_surface(hard_disk_t *drive, uint32_t addr, uint32_t len, int format);
#endif
extern double      hdd_timing_write(hard_disk_t *hdd, uint32_t addr, uint32_t len);
extern double      hdd_timing_read(hard_disk_t *hdd, uint32_t addr, uint32_t len);
extern double      hdd_timing(int id, uint32_t lba, unsigned sectors, uint8_t operation, uint8_t continuous);
extern double      hdd_seek_get_time(hard_disk_t *hdd, uint32_t dst_addr, uint8_t operation, uint8_t continuous, double max_seek_time);
extern const hdd_preset_t *hdd_preset_get(int preset);
int                hdd_preset_get_num(void);
const char        *hdd_preset_getname(int preset);
extern const char *hdd_preset_get_internal_name(int preset);
extern int         hdd_preset_is_generic(int preset);
extern uint32_t    hdd_preset_get_rpm(int preset);
extern uint32_t    hdd_preset_get_tracks(int preset);
extern uint32_t    hdd_preset_get_hpc(int preset);
extern uint32_t    hdd_preset_get_spt(int preset);
extern int         hdd_preset_get_from_internal_name(const char *s);
extern int         hdd_preset_is_nec_scsi1(int preset);
extern int         hdd_preset_default_nec_scsi1(void);
extern int         hdd_scsi_controller_requires_nec_scsi1(const char *controller_internal_name);
extern int         hdd_scsi_controller_prefers_nec_scsi1(const char *controller_internal_name);
extern int         hdd_preset_allowed_for_scsi_controller(int preset, const char *controller_internal_name);
extern int         hdd_preset_resolve_for_scsi_controller(int preset, const char *controller_internal_name);
extern void        hdd_preset_apply(int hdd_id);
extern void        hdd_preset_apply_for_scsi_controller(int hdd_id, const char *controller_internal_name);

#endif /*EMU_HDD_H*/
