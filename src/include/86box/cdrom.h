/*
 * 86Box    A hypervisor and IBM PC system emulator that specializes in
 *          running old operating systems and software designed for IBM
 *          PC systems and compatibles from 1981 through fairly recent
 *          system designs based on the PCI bus.
 *
 *          This file is part of the 86Box distribution.
 *
 *          Generic CD-ROM drive core header.
 *
 * Authors: Miran Grca, <mgrca8@gmail.com>
 *          Nat Portillo, <claunia@claunia.com>
 *
 *          Copyright 2016-2019 Miran Grca.
 *          Copyright 2025 Nat Portillo.
 */
#ifndef EMU_CDROM_H
#define EMU_CDROM_H

#ifndef EMU_VERSION_H
#include <86box/version.h>
#endif

#ifndef SCSI_DEVICE_H
#define EMU_VERSION_EX    "3.50" /* frozen due to IDE re-detection behavior on Windows */
#endif

#include <86box/media.h>

#define CDROM_NUM                   MEDIA_MAX_DRIVES

struct _device_;

#define CD_STATUS_EMPTY              0
#define CD_STATUS_DATA_ONLY          1
#define CD_STATUS_DVD                2
#define CD_STATUS_HDDVD              3
#define CD_STATUS_BLURAY             4
#define CD_STATUS_PAUSED             8
#define CD_STATUS_PLAYING            9
#define CD_STATUS_STOPPED           10
#define CD_STATUS_PLAYING_COMPLETED 11
#define CD_STATUS_HOLD              12
#define CD_STATUS_DVD_REJECTED      16
#define CD_STATUS_HDDVD_REJECTED    17
#define CD_STATUS_BLURAY_REJECTED   18
#define CD_STATUS_HAS_AUDIO          8
#define CD_STATUS_MASK              0x3f
/* A CD that has audio, playing or not: PAUSED to HOLD. */
#define CD_STATUS_IS_AUDIO(status)  (((status) & CD_STATUS_MASK) >= CD_STATUS_PAUSED && \
                                     ((status) & CD_STATUS_MASK) <= CD_STATUS_HOLD)

#define CD_BLANK_NOT 0x00
#define CD_BLANK_CDR 0x01
#define CD_BLANK_CDRW 0x02

/* Approximate sector limits (2048-byte sectors) for capacity clamping and media heuristics. */
#define CD_MAX_SECTORS      445500      /* 99-minute CD-R, largest practical CD */
#define DVD_MAX_SECTORS     4150000     /* ~8.5 GB */
#define HDDVD_MAX_SECTORS   15000000    /* ~30 GB */
#define BD_MAX_SECTORS      25000000    /* ~50 GB (dual-layer, no BDXL) */

#define CD_SECTOR_FLAG_SCRAMBLED    0x80000000

/* Medium changed flag. */
#define CD_STATUS_TRANSITION     0x40
#define CD_STATUS_MEDIUM_CHANGED 0x80

#define CD_TRACK_UNK_DATA        0x04
#define CD_TRACK_NORMAL          0x00
#define CD_TRACK_AUDIO           0x08
#define CD_TRACK_CDI             0x10
#define CD_TRACK_XA              0x20
#define CD_TRACK_MODE_MASK       0x30
#define CD_TRACK_MODE2           0x04
#define CD_TRACK_MODE2_MASK      0x07

#define CD_TOC_NORMAL            0
#define CD_TOC_SESSION           1
#define CD_TOC_RAW               2

#define CD_IMAGE_HISTORY         10

#define CDROM_IMAGE              200

/* This is so that if/when this is changed to something else,
   changing this one define will be enough. */
#define CDROM_EMPTY              !dev->host_drive

#define DVD_LAYER_0_SECTORS      0x00210558ULL

/* What ops->read_dvd_structure() returns to end the command with an error. */
#define CDROM_DVD_STRUCTURE_ERROR(key, asc) (-0x1000000 + ((key) << 16) + ((asc) << 8))

#define RAW_SECTOR_SIZE          2352
#define COOKED_SECTOR_SIZE       2048

#define CD_BUF_SIZE              (16 * RAW_SECTOR_SIZE)

#define DATA_TRACK               0x14
#define AUDIO_TRACK              0x10

#define CD_FPS                   75

#define _LUT_SIZE                0x100

#define FRAMES_TO_MSF(f, M, S, F)                 \
    {                                             \
        uint64_t value = f;                       \
        *(F)           = (value % CD_FPS) & 0xff; \
        value /= CD_FPS;                          \
        *(S) = (value % 60) & 0xff;               \
        value /= 60;                              \
        *(M) = value & 0xff;                      \
    }
#define MSF_TO_FRAMES(M, S, F) ((M) *60 * CD_FPS + (S) *CD_FPS + (F))

typedef struct SMSF {
    uint16_t min;
    uint8_t  sec;
    uint8_t  fr;
} TMSF;

#ifdef __cplusplus
extern "C" {
#endif

enum {
    CDROM_BUS_DISABLED =  0,
    CDROM_BUS_PHILIPS  = 13, /* 1 conflicts with MFM in shared storage settings. */
    CDROM_BUS_MKE      =  4,
    CDROM_BUS_MITSUMI  =  5,
    CDROM_BUS_LPT      =  6,
    CDROM_BUS_ATAPI    =  8,
    CDROM_BUS_SCSI     =  9,
    CDROM_BUS_USB      = 10,
    CDROM_BUS_HITACHI  = 12, /* Shared settings bus IDs: 3 is ESDI, 11 is FDC. */
    CDROM_BUS_CM100    = 14,
    CDROM_BUS_SONY     = 15
};

/* Legacy Mitsumi configurations have no model and report D10. */
#define CDROM_MITSUMI_DEFAULT "mitsumi_fx001d"

#define BUS_TYPE_PHILIPS            CDROM_BUS_PHILIPS
#define BUS_TYPE_HITACHI            CDROM_BUS_HITACHI
#define BUS_TYPE_MITSUMI            CDROM_BUS_MITSUMI
#define BUS_TYPE_MKE                CDROM_BUS_MKE
#define BUS_TYPE_IDE                CDROM_BUS_ATAPI
#define BUS_TYPE_SCSI               CDROM_BUS_SCSI
#define BUS_TYPE_CM100              CDROM_BUS_CM100
#define BUS_TYPE_SONY               CDROM_BUS_SONY
#define BUS_TYPE_BOTH              -2
#define BUS_TYPE_NONE              -1

#define CDV                         EMU_VERSION_EX

/**
 * @brief Disc types: one per MMC profile, and PD.
 *
 * Recordable discs are told apart from pressed ones because drives read and
 * write them at different speeds, or not at all.
 */
enum {
    CDROM_MEDIA_CD_ROM,    /**< Pressed CD of any content: CD-DA, CD-ROM, mixed mode, VCD, ... */
    CDROM_MEDIA_CD_R,      /**< Finalized or not. */
    CDROM_MEDIA_CD_RW,
    CDROM_MEDIA_DVD_ROM,   /**< Pressed DVD of any content. */
    CDROM_MEDIA_DVD_RAM,
    CDROM_MEDIA_HDDVD_ROM,
    CDROM_MEDIA_BD_ROM,
    CDROM_MEDIA_PD,        /**< PD (Phase-change Dual) cartridge: no MMC profile, as PD drives serve it on a LUN of its own. */
    CDROM_MEDIA_COUNT
};

/** @name PD drive slot contents
 * @{ */
#define CDROM_PD_SLOT_EMPTY         0
#define CDROM_PD_SLOT_CD            1
#define CDROM_PD_SLOT_PD            2

/* NEC MultiSpin 4X4 (CDR-251) physical slots. */
#define NEC_CHANGER_SLOTS 4
/** @} */

/** @brief A drive's speeds for one disc type: 0 if not supported, -1 if the user picks it. */
typedef struct cdrom_media_speed_t {
    int8_t read;
    int8_t write;
} cdrom_media_speed_t;

/** @brief The drive models, in cdrom_table.c; the last one has an empty internal name. */
extern const struct cdrom_drive_types_s {
    const char   *vendor;
    const char   *model;
    const char   *revision;
    const char   *bios_name;
    const char   *internal_name;
    const int     bus_type;
    /* SCSI standard for SCSI (or both) devices, early for IDE. */
    const int     scsi_std;
    const int     inquiry_len;
    const int     caddy;
    const int     transfer_max[4];
    /* Optional protocol identity overrides. NULL preserves the existing generated identity. */
    const char   *identify_model;
    const char   *inquiry_vendor;
    const char   *inquiry_model;
    const cdrom_media_speed_t media[CDROM_MEDIA_COUNT]; /**< Indexed by CDROM_MEDIA_*. */
    const uint8_t single_sector_pio; /**< One logical block per DRQ for ATAPI PIO reads. */
    const uint8_t audio_hold; /**< Repeat the last spiral turn in position reports after CD-DA playback. */
    const uint8_t legacy_atapi; /**< Pre-ATAPI-standard behaviour: zero signature, packet-style IDENTIFY PACKET DEVICE, zero completion interrupt reason. */
    double      (*volume_gain)(uint8_t volume); /**< Optional CD-DA gain curve for the drive's attenuator. */
} cdrom_drive_types[];

/* To shut up the GCC compilers. */
struct cdrom;

typedef struct subchannel_t {
    uint8_t attr;
    uint8_t track;
    uint8_t index;
    uint8_t rel_m;
    uint8_t rel_s;
    uint8_t rel_f;
    uint8_t reserved;
    uint8_t abs_m;
    uint8_t abs_s;
    uint8_t abs_f;
} subchannel_t;

typedef struct track_info_t {
    int     number;
    uint8_t attr;
    uint8_t m;
    uint8_t s;
    uint8_t f;
} track_info_t;

typedef struct raw_track_info_t {
    uint8_t  session;
    uint8_t  adr_ctl;
    uint8_t  tno;
    uint8_t  point;
    uint8_t  m;
    uint8_t  s;
    uint8_t  f;
    uint8_t  zero;
    uint8_t  pm;
    uint8_t  ps;
    uint8_t  pf;
} raw_track_info_t;

/* State of a recordable disc, as reported by the get_write_info op. */
#define CD_WSTATE_BLANK       0
#define CD_WSTATE_APPENDABLE  1
#define CD_WSTATE_CLOSED      2

/* Special track values for the write_to_toc op; 1 to 99 close that track. */
#define CD_WTOC_ABORT         0x00    /* Drop a test write's cue sheet. */
#define CD_WTOC_CLOSE_DISC    0xa2    /* Close the session, no further sessions. */
#define CD_WTOC_CLOSE_SESSION 0xb0    /* Close the session, allow another one. */

typedef struct cdrom_write_info_t {
    int      state;           /* CD_WSTATE_* */
    int      session_open;    /* The last session is incomplete. */
    int      sessions;        /* Sessions on the disc, including the invisible one. */
    int      ls_first_track;  /* First track in the last session. */
    int      next_track;      /* Number of the invisible or incomplete track. */
    uint32_t track_start;     /* Start of that track. */
    uint32_t nwa;             /* Next writable address. */
    uint32_t free_blocks;
    uint32_t lead_in_start;   /* Lead-in of the next session, as an LBA + 150 frame. */
    int      track_packet;    /* The incomplete track is an incremental one. */
    uint32_t fixed_packet;    /* Packet size of a formatted disc, 0 if it is not one. */
    uint32_t after_reserved;  /* NWA of the track after a reservation, 0 if none */
    uint32_t after_free;
} cdrom_write_info_t;

/* Define the various CD-ROM drive operations (ops). */
typedef struct cdrom_ops_t {
    int      (*get_track_info)(const void *local, const uint32_t track,
                               const int end, track_info_t *ti);
    void     (*get_raw_track_info)(const void *local, int *num,
                                   uint8_t *rti);
    int      (*read_sector)(const void *local, uint8_t *buffer,
                            const uint32_t sector);
    uint8_t  (*get_track_type)(const void *local, const uint32_t sector);
    uint32_t (*get_last_block)(const void *local);
    int      (*read_dvd_structure)(const void *local, const uint8_t layer,
                                   const uint8_t format, uint8_t *buffer,
                                   uint32_t *info);
    int      (*is_dvd)(const void *local);
    int      (*has_audio)(const void *local);
    int      (*has_data)(const void *local);
    int      (*is_empty)(const void *local);
    int      (*send_cuesheet)(const void *local, const uint8_t *buffer,
                              int len);
    /* The buffer holds a full 2352-byte sector, mode is 0 for audio. */
    int      (*write_sector)(const void *local, const uint8_t *buffer,
                             const int32_t sector, const int write_type,
                             const int mode, const int ctl);
    int      (*write_to_toc)(const void *local, const uint8_t track);
    void     (*close)(void *local);
    void     (*load)(const void *local);
    /* Return 13 ASCII MCN digits and nonzero if a catalog number is present. */
    int      (*get_mcn)(const void *local, uint8_t *mcn);
    /* Recordable media only, NULL for everything else. */
    void     (*get_write_info)(const void *local, cdrom_write_info_t *wi);
    /* Data block type the cue sheet assigns to a sector, nonzero if it has none. */
    int      (*get_sao_block_type)(const void *local, const int32_t sector, int *data_block_type);
    /* SYNCHRONIZE CACHE, which is what ends a session-at-once recording. */
    int      (*flush)(const void *local, const int multi_session);
    /* Takes the full sector, and the Q sub-channel that says where it belongs. */
    int      (*write_raw)(const void *local, const uint8_t *buffer, const uint8_t *q,
                          const int32_t sector);
    int      (*blank)(const void *local, const int type, const uint32_t lba);
    int      (*format)(const void *local, const uint32_t blocks, const uint32_t packet_size,
                       const int grow);
    int      (*reserve_track)(const void *local, const uint32_t size);
    /* DPM angle in turns and density in turns per sector; -1 without DPM, 0 outside the table. */
    int      (*get_dpm)(const void *local, const uint32_t sector,
                        double *angle, double *density);
    /* Random-writable (DVD-RAM) media only: writes one 2048-byte user block. */
    int      (*write_block)(const void *local, const uint8_t *buffer, const uint32_t sector);
    /** CDROM_MEDIA_CD_R or CDROM_MEDIA_CD_RW for images of recordable CDs; NULL if pressed CDs only. */
    int      (*get_cd_media_type)(const void *local);
    /** Optional: called once when cdrom_load() is complete. The backend may call the core only after this. */
    void     (*activate)(void *local);
} cdrom_ops_t;

typedef struct cdrom {
    uint8_t           id;

    union {
        uint8_t           res;
        uint8_t           res0;      /* Reserved for other ID's. */
        uint8_t           hitachi_channel;
        uint8_t           mke_channel;
        uint8_t           ide_channel;
        uint8_t           scsi_device_id;
    };

    uint8_t            bus_type;     /* 0 = ATAPI, 1 = SCSI */
    uint8_t            lpt_bridge;   /* bus LPT: the bridge, HDD_LPT_* */
    uint8_t            bus_mode;     /* Bit 0 = PIO suported;
                                        Bit 1 = DMA supportd. */
    uint8_t            cd_status;    /* Struct variable reserved for
                                        media status. */
    uint8_t            blank_media;
    uint8_t            speed;
    uint8_t            dvd_speed;   /* user-selected DVD speed for generic 86B_DVD */
    uint8_t            hd_speed;    /* user-selected HD (HD DVD/BD) speed for generics */
    uint8_t            restricted_capacity; /* 1 = enforce media size limits (default) */
    uint8_t            cur_speed;   /* in CD speeds */
    uint8_t            disc_speed;  /* the speed the host set for the DVD, HD DVD or Blu-ray disc in
                                       the drive, counted in that disc's own 1x; 0 = as fast as it goes */

    void              *priv;

    char               image_path[MAX_IMAGE_PATH_LEN];
    char               prev_image_path[MAX_IMAGE_PATH_LEN + 256];
    /* Independent backing images for the NEC four-disc ATAPI changer. */
    char               changer_images[NEC_CHANGER_SLOTS][MAX_IMAGE_PATH_LEN];
    uint8_t            changer_slot;
    uint8_t            changer_loaded;
    uint8_t            changer_changed[NEC_CHANGER_SLOTS];

    uint32_t           sound_on;
    uint32_t           cdrom_capacity;
    uint32_t           seek_pos;
    uint32_t           seek_diff;
    uint32_t           cd_end;
    uint32_t           type;
    uint32_t           sector_size;

    uint32_t           inv_field;
    int32_t            cached_sector;
    int32_t            cd_buflen;
    int32_t            sony_msf;
    int32_t            real_speed;
    int32_t            is_early;
    int32_t            is_nec;
    int32_t            is_bcd;

    int32_t            cdrom_sector_size;

    const cdrom_ops_t *ops;

    char              *image_history[CD_IMAGE_HISTORY];

    void              *local;
    void              *log;

    void               (*insert)(void *priv);
    void               (*close)(void *priv);
    void               (*insert_blank)(void *priv);
    uint32_t           (*get_volume)(void *p, int channel);
    uint32_t           (*get_channel)(void *p, int channel);

    int16_t            cd_buffer[CD_BUF_SIZE];

    uint8_t            subch_buffer[96];

    /* Needs some extra breathing space in case of overflows. */
    uint8_t            raw_buffer[2][4096];
    uint8_t            extra_buffer[296];

    int32_t            is_chinon;
    int32_t            is_philips;
    int32_t            is_pioneer;
    int32_t            is_plextor;
    int32_t            is_sony;
    int32_t            is_toshiba;

    int32_t            c2_first;
    int32_t            cur_buf;

    /* Only used on Windows hosts for disc change notifications. */
    uint8_t            host_letter;
    uint8_t            mode2;

    uint8_t            write_speed;
    uint8_t            cur_write_speed;

    int                no_check;

    uint8_t            _F_LUT[_LUT_SIZE];
    uint8_t            _B_LUT[_LUT_SIZE];

    uint8_t            p_parity[172];
    uint8_t            q_parity[104];

    subchannel_t      cached_subc;
    int               subc_sector;
    uint8_t           pos_q[10];     /* Raw Q of the last ADR 1 (position) frame read. */
    uint32_t          pos_q_lba;     /* Its sector. */
    int               pos_q_valid;

    /* CD audio playback. The emulation side owns the play position: it hands
       the audio thread one sector per sector of emulated time, and the thread
       only reads and plays it, publishing its position Q frame back. */
    uint32_t          audio_sector;  /* Last sector handed to the audio thread, */
    int               audio_handed;  /* if any since playback started or moved. */
    uint32_t          audio_gen;     /* Bumped when playback starts or moves. */
    uint32_t          audio_failed;  /* audio_gen + 1 of a sector the thread could not read, or 0. */
    uint8_t           audio_raw[4096];  /* The audio thread's sector buffer. */
    uint8_t           audio_q_lock;  /* Spinlock over audio_q*, taken with __atomic builtins. */
    uint8_t           audio_q[10];   /* Raw Q of the last ADR 1 frame the audio thread played, */
    uint32_t          audio_q_lba;   /* its sector */
    uint32_t          audio_q_gen;   /* and audio_gen. */
    int               audio_q_valid;

    int               audio_read;
    int               formed_mode2;
    /* The cached sector is a Mode 1 sector built by us, EDC/ECC not filled in yet. */
    int               edc_missing;

    uint8_t           media_type;    /**< The disc's CDROM_MEDIA_*, valid while cd_status says a disc is in. */
    uint8_t           dvd_ram;       /* The disc is a DVD-RAM (random-writable, ops->write_block). */
    uint8_t           dvd_ram_wp;    /* Its write-protect tab is set, or the image is read-only. */
    uint8_t           swapped;       /* The disc went in for another, the drive never empty in between. */

    double            dpm_angle;     /* DPM angle in turns under the head at dpm_time, < 0 = unknown. */
    double            dpm_time;      /* Emulated time in us of the last DPM seek. */

    uint8_t           pd_slot;         /* CDROM_PD_SLOT_EMPTY / CD / PD */
    uint8_t           pd_one_lun;      /* 0 = TWO-LUN (default), 1 = ONE-LUN ("DOS mode") */
    uint8_t           pd_lun_1f_quirk; /* 0 = clean 0x7F on LUNs 2-7, 1 = LF-1195C 0x1F quirk */
    uint8_t           pd_wp;           /* 1 = PD cartridge write-protected */

    const struct _device_ *interface_owner; /* Private interface owning this drive, or NULL. */
    int               interface_owner_instance;
} cdrom_t;

extern cdrom_t cdrom[CDROM_NUM];

#define MSFtoLBA(m, s, f)  (((((m) * 60) + (s)) * 75) + (f))

static __inline int
bin2bcd(int x)
{
    return (x % 10) | ((x / 10) << 4);
}

static __inline int
bcd2bin(int x)
{
    return (x >> 4) * 10 + (x & 0x0f);
}

extern char           *cdrom_get_vendor(const int type);
extern void            cdrom_get_model(const int type, char *name, const int id);
extern char           *cdrom_get_inquiry_vendor(const int type);
extern void            cdrom_get_inquiry_model(const int type, char *name, const int id);
extern char           *cdrom_get_revision(const int type);
extern int             cdrom_get_scsi_std(const int type);
extern int             cdrom_is_early(const int type);
extern int             cdrom_is_legacy_atapi(const int type);
extern int             cdrom_reads_media(const int type, const int media);
extern int             cdrom_writes_media(const int type, const int media);
extern int             cdrom_is_dvd(const int type);
extern int             cdrom_is_bd(const int type);
extern int             cdrom_is_hd_dvd(const int type);
extern int             cdrom_is_cdr(const int type);
extern int             cdrom_is_cdrw(const int type);
extern int             cdrom_is_writable(const int type);
extern int             cdrom_is_dvdram(const int type);
extern int             cdrom_is_pd(const int type);
extern int             cdrom_is_generic(const int type);
extern int             cdrom_is_caddy(const int type);
extern int             cdrom_get_speed(const int type);
extern int             cdrom_get_dvd_speed(const int type);
extern int             cdrom_get_hd_speed(const int type);
extern int             cdrom_get_write_speed(const int type);
extern int             cdrom_media_is_cd(const cdrom_t *dev);
extern int             cdrom_get_full_speed(const cdrom_t *dev);
extern int             cdrom_get_active_speed(const cdrom_t *dev);
extern int             cdrom_get_active_write_speed(const cdrom_t *dev);
extern int             cdrom_get_inquiry_len(const int type);
extern int             cdrom_has_dma(const int type);
extern int             cdrom_get_transfer_max(const int type, const int mode);
extern int             cdrom_get_type_count(void);
extern void            cdrom_generate_name_mke(const int type, char *name);
extern void            cdrom_get_identify_model(const int type, char *name, const int id);
extern void            cdrom_get_name(const int type, char *name);
extern char           *cdrom_get_internal_name(const int type);
extern int             cdrom_get_from_internal_name(const char *s);
/* TODO: Configuration migration, remove when no longer needed. */
extern int             cdrom_get_from_config(const char *name, int *speed);
extern int             cdrom_get_from_name(const char *s);
extern void            cdrom_set_type(const int model, const int type);
extern int             cdrom_get_type(const int model);

extern int             cdrom_lba_to_msf_accurate(const int lba);
extern void            cdrom_interleave_subch(uint8_t *d, const uint8_t *s);
extern void            cdrom_deinterleave_subch(uint8_t *d, const uint8_t *s);
extern int             cdrom_has_dpm(const cdrom_t *dev);
extern double          cdrom_dpm_period(cdrom_t *dev, const int num);
extern double          cdrom_seek_time(const cdrom_t *dev);
extern double          cdrom_seek_time_to(cdrom_t *dev, const uint32_t lba);
extern void            cdrom_stop(cdrom_t *dev);
extern void            cdrom_seek(cdrom_t *dev, const uint32_t pos, const uint8_t vendor_type);
extern int             cdrom_has_data(cdrom_t *dev);
extern int             cdrom_is_pre(const cdrom_t *dev, const uint32_t lba);

extern int             cdrom_audio_callback(cdrom_t *dev, int16_t *output, const int len);
extern int32_t         cdrom_audio_advance(cdrom_t *dev, uint32_t *gen);
extern int             cdrom_position_cached(const cdrom_t *dev);
extern int             cdrom_audio_render(cdrom_t *dev, const int32_t lba, const uint32_t gen,
                                          int16_t *output);
extern uint8_t         cdrom_audio_play(cdrom_t *dev, const uint32_t pos, const uint32_t len, const int ismsf);
extern uint8_t         cdrom_audio_track_search(cdrom_t *dev, const uint32_t pos,
                                                const int type, const uint8_t playbit);
extern uint8_t         cdrom_audio_track_search_pioneer(cdrom_t *dev, const uint32_t pos,
                                                const int type, const uint8_t playbit);
extern uint8_t         cdrom_audio_play_pioneer(cdrom_t *dev, const uint32_t pos);
extern uint8_t         cdrom_audio_play_toshiba(cdrom_t *dev, const uint32_t pos, const int type);
extern uint8_t         cdrom_audio_scan(cdrom_t *dev, const uint32_t pos);
extern void            cdrom_audio_pause_resume(cdrom_t *dev, const uint8_t resume);

extern uint8_t         cdrom_get_current_status(const cdrom_t *dev);
extern void            cdrom_get_current_subchannel(cdrom_t *dev, uint8_t *b, const int msf);
extern void            cdrom_get_current_subchannel_sony(cdrom_t *dev, uint8_t *b, const int msf);
extern uint8_t         cdrom_get_audio_status_pioneer(cdrom_t *dev, uint8_t *b);
extern uint8_t         cdrom_get_audio_status_sony(cdrom_t *dev, uint8_t *b, const int msf);
extern void            cdrom_get_current_subcodeq(cdrom_t *dev, uint8_t *b, int nec);
extern uint8_t         cdrom_get_current_subcodeq_playstatus(cdrom_t *dev, uint8_t *b, int nec);
extern int             cdrom_read_toc(const cdrom_t *dev, uint8_t *b, const int type,
                                      const uint8_t start_track, const int msf, const int max_len);
extern int             cdrom_read_pma(const cdrom_t *dev, uint8_t *b, const int max_len);
extern int             cdrom_read_atip(const cdrom_t *dev, uint8_t *b, const int max_len);
extern int             cdrom_read_toc_sony(const cdrom_t *dev, uint8_t *b, const uint8_t start_track,
                                           const int msf, const int max_len);
extern void            cdrom_get_track_buffer(cdrom_t *dev, uint8_t *buf);
extern int             cdrom_get_q(cdrom_t *dev, uint8_t *buf, int curtoctrk, uint8_t mode);
extern uint8_t         cdrom_read_disc_info_toc(cdrom_t *dev, uint8_t *b,
                                                const uint8_t track, const int type);
extern uint8_t         cdrom_read_toc_nec(cdrom_t *dev, uint8_t *b,
                                                const uint8_t track, const int type, const int len);
extern uint8_t         cdrom_read_toc_pioneer(cdrom_t *dev, uint8_t *b,
                                                const uint8_t track, const int type);
extern int             cdrom_is_track_audio(cdrom_t *dev, const int sector, const int ismsf,
                                            int cdrom_sector_type, const uint8_t vendor_type);
extern int             cdrom_readsector_raw(cdrom_t *dev, uint8_t *buffer, const int sector, const int ismsf,
                                            int cdrom_sector_type, const int cdrom_sector_flags,
                                            int *len, const uint8_t vendor_type);
extern int             cdrom_read_dvd_structure(const cdrom_t *dev, const uint8_t layer, const uint8_t format,
                                                uint8_t *buffer, uint32_t *info);
extern void            cdrom_generate_scramble_lut(uint8_t *b);
extern void            cdrom_read_disc_information(const cdrom_t *dev, uint8_t *buffer);
extern int             cdrom_read_track_information(cdrom_t *dev, const uint8_t *cdb, uint8_t *buffer);
extern uint8_t         cdrom_get_current_mode(cdrom_t *dev);
extern void            cdrom_set_empty(cdrom_t *dev);
extern void            cdrom_update_status(cdrom_t *dev);
extern int             cdrom_load(cdrom_t *dev, const char *fn, const int skip_insert);

extern void            cdrom_global_init(void);
extern void            cdrom_hard_reset(void);
/* Forward declared: cdrom.h is included where scsi_device.h is not. */
struct scsi_device_t;
extern struct scsi_device_t *cdrom_get_lpt_device(const uint8_t port);
extern void            cdrom_close(void);
extern void            cdrom_insert(const uint8_t id);
extern int             cdrom_is_nec_changer(const cdrom_t *dev);
extern int             cdrom_changer_select(const uint8_t id, const uint8_t slot);
extern void            cdrom_changer_unload(const uint8_t id);
extern int             cdrom_changer_set_image(const uint8_t id, const uint8_t slot,
                                               const char *path);
extern void            cdrom_exit(const uint8_t id);
extern int             cdrom_is_empty(const uint8_t id);
extern int             cdrom_is_playing(const uint8_t id);
extern int             cdrom_is_paused(const uint8_t id);
/**
 * @brief Mounts an image, a folder or an ioctl:// host drive in a CD-ROM drive.
 *
 * Signals the change to the emulated machine and reports it
 * (media_changed()).
 *
 * @param id       Drive number.
 * @param path     Image path; NULL or an empty string ejects.
 * @param wp       Unused.
 * @param left_out If not NULL, set to 0.
 * @return 0. A failed load leaves the drive empty.
 */
extern int             cdrom_mount(const uint8_t id, const char *path, int wp, int *left_out);
/**
 * @brief Ejects the disc from a CD-ROM drive and reports the change.
 *
 * Does nothing if the drive is empty.
 *
 * @param id Drive number.
 */
extern void            cdrom_eject(const uint8_t id);
/**
 * @brief Reloads the previous image into an empty CD-ROM drive (tray close)
 *        and reports the change.
 *
 * Does nothing if the drive has a disc or no different previous image.
 *
 * @param id Drive number.
 */
extern void            cdrom_reload(const uint8_t id);
/**
 * @brief Inserts a blank recordable disc (CD_BLANK_CDR or CD_BLANK_CDRW) and
 *        reports the change.
 *
 * The guest burns the disc to fn when it closes a session.
 *
 * @param dev  The drive; it must be empty.
 * @param fn   The image the disc is written to.
 * @param type CD_BLANK_CDR or CD_BLANK_CDRW.
 * @return 0, or non-zero if the disc could not be created (the drive is left
 *         empty).
 */
extern int             cdrom_insert_blank(cdrom_t *dev, const char *fn, const int type);
extern int             cdrom_blank(cdrom_t *dev, const int type, const uint32_t lba);
extern int             cdrom_format(cdrom_t *dev, const uint32_t blocks, const uint32_t packet_size,
                                    const int grow);
extern int             cdrom_reserve_track(cdrom_t *dev, const uint32_t size);
extern int             cdrom_get_format_capacities(const cdrom_t *dev, uint8_t *b);
extern int             cdrom_is_blank(const cdrom_t *dev);
/**
 * @brief Creates an empty DVD-RAM disc image.
 *
 * The format follows the extension: .vhd makes a dynamic VHD, .qcow2 a
 * QCOW2 image, and anything else a raw image of 2048-byte sectors.
 *
 * @param fn     The image to create; an existing file is overwritten.
 * @param blocks Number of 2048-byte user blocks, 0 for a 4.7 GB disc.
 * @return 0, or non-zero if the image could not be created.
 */
extern int             cdrom_create_dvdram(const char *fn, const uint32_t blocks);
/* Non-zero if the image is a DVD-RAM disc kept in a hard disk image format. */
extern int             cdrom_image_is_dvdram(const char *fn);
extern int             cdrom_image_is_dvdram_iso(const char *fn);
extern int             cdrom_image_is_pd(const char *fn);
extern int             cdrom_create_pd(const char *fn, const uint32_t sectors);

extern void            cdrom_compute_ecc_block(cdrom_t *dev, uint8_t *parity, const uint8_t *data,
                                               uint32_t major_count, uint32_t minor_count,
                                               uint32_t major_mult, uint32_t minor_inc, int m2f1);
extern unsigned long   cdrom_crc32(unsigned long crc, const unsigned char *buf,
                                   size_t len);
extern int             cdrom_send_cuesheet(cdrom_t *dev, const uint8_t *buffer, int len);
extern int             cdrom_read_buffer_capacity(cdrom_t *dev, uint8_t *buffer, int block);
extern int             cdrom_write_to_toc(cdrom_t *dev, const uint8_t track);
extern int             cdrom_writesector(cdrom_t *dev, const uint8_t *buffer, int sector,
                                         int write_type, int data_block_type, int ctl);
extern int             cdrom_get_write_block_size(const cdrom_t *dev, int sector, int write_type,
                                                  int data_block_type);
extern int             cdrom_flush_writes(cdrom_t *dev, const int multi_session);
extern void            cdrom_build_raw_sector(cdrom_t *dev, uint8_t *b, const int lba, const int mode,
                                              const int form, const int sub_header);
extern unsigned short  cdrom_crc16(unsigned short crc, const unsigned char *buf,
                                   size_t len);

extern int             cdrom_image_is_aaru(const char *fn);
extern int             cdrom_image_is_chd(const char *fn);
extern int             cdrom_image_is_ccd(const char *fn);

extern int             cdrom_assigned_letters;

extern uint8_t __attribute__((aligned(16))) cdrom_scramble_table[2352];

#ifdef __cplusplus
}
#endif

#endif /*EMU_CDROM_H*/
