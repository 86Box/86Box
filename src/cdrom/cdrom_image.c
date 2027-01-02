/*
 * 86Box    A hypervisor and IBM PC system emulator that specializes in
 *          running old operating systems and software designed for IBM
 *          PC systems and compatibles from 1981 through fairly recent
 *          system designs based on the PCI bus.
 *
 *          This file is part of the 86Box distribution.
 *
 *          CD-ROM image file handling module.
 *
 * Authors: Miran Grca, <mgrca8@gmail.com>
 *          RichardG, <richardg867@gmail.com>
 *          Cacodemon345
 *
 *          Copyright 2016-2025 Miran Grca.
 *          Copyright 2016-2025 RichardG.
 *          Copyright 2024-2025 Cacodemon345.
 */
#define __STDC_FORMAT_MACROS
#include <ctype.h>
#include <inttypes.h>
#ifdef ENABLE_IMAGE_LOG
#include <stdarg.h>
#endif
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <stdbool.h>
#include <string.h>
#include <wchar.h>
#include <zlib.h>
#include <sys/stat.h>
#include <stdalign.h>
#ifndef _WIN32
#    include <dirent.h>
#    include <libgen.h>
#endif
#include <86box/86box.h>
#ifndef IS_TEST
#include <86box/log.h>
#endif
#include <86box/nvr.h>
#include <86box/path.h>
#include <86box/plat.h>
#include <86box/bswap.h>
#include <86box/ini.h>
#include <86box/cdrom.h>
#include <86box/cdrom_image.h>
#include <86box/cdrom_image_viso.h>
#include <86box/fs_name.h>
#include <86box/media_archive.h>
#ifdef PHYSICAL_STORAGE
#    include "../storage/physical/ps_optical_media.h"
#    include "../storage/physical/ps_leadin.h"
#endif

#include <sndfile.h>

#ifdef ENABLE_IMAGE_LOG
#define LOG_VAR(a) size_t a =
#else
#define LOG_VAR(a)
#endif

#define NO_CHIPHER_IDS_ENUM
#include "../utils/mds.h"

#define MAX_LINE_LENGTH     512
#define MAX_FILENAME_LENGTH 256
#define CROSS_LEN           512

static char temp_keyword[1024];
#ifndef IS_TEST
static char temp_file[260]     = { 0 };
#endif

#pragma pack(push, 1)
struct sbi_replacement_ent
{
  uint8_t m, s, f; // all in BCD.
  uint8_t type;
  uint8_t q[10]; // Q-subchannel data.
};
typedef struct sbi_replacement_ent sbi_replacement_ent;
#pragma pack(pop)

#define INDEX_SPECIAL -2 /* Track A0h onwards. */
#define INDEX_NONE    -1 /* Empty block. */
#define INDEX_ZERO     0 /* Block not in the file, return all 0x00's. */
#define INDEX_NORMAL   1 /* Block in the file. */

typedef struct track_index_t {
    /*
       Is the current block in the file? If not, return all 0x00's. -1 means not
       yet loaded.
    */
    int32_t       type;
    /* The amount of bytes to skip at the beginning of each sector. */
    int64_t       skip;
    /*
       Starting and ending sector LBA - negative in order to accomodate LBA -150 to -1
       to read the pregap of track 1.
     */
    uint64_t      start;
    uint64_t      length;
    uint64_t      file_start;
    uint64_t      file_length;
    track_file_t *file;
} track_index_t;

typedef struct track_t {
    uint8_t       session;
    uint8_t       attr;
    uint8_t       tno;
    uint8_t       point;
    uint8_t       extra[4];
    uint8_t       mode;
    uint8_t       form;
    uint8_t       subch_type;
    uint64_t      skip;
    uint8_t       max_index;
    uint32_t      sector_size;
    track_index_t idx[100];
} track_t;

/*
   MDS for DVD has the disc structure table - 4 byte pointer to BCA,
   followed by the copyright, DMI, and layer pages.
*/
#pragma pack(push, 1)
typedef struct
{
    uint8_t  f1[4];
    uint8_t  f4[2048];
    uint8_t  f0[2048];
} layer_t;

typedef struct
{
    layer_t  layers[2];
} mds_disc_struct_t;
#pragma pack(pop)

#define dstruct_t mds_disc_struct_t

typedef struct blindwrite_block_t {
    int64_t       start;
    int64_t       end;
    uint64_t      offset;
    uint32_t      stride;
    track_file_t *file;
} blindwrite_block_t;

typedef struct cd_image_writable_t {
    cdrom_t      *dev;
    void         *log;
    int           is_dvd;
    int           cd_media_type; /**< CDROM_MEDIA_CD_R or _CD_RW for images of recordable CDs. */
    int           has_audio;
    int           has_data;
    int           has_dstruct;
    int           data_tracks_scrambled;
    uint8_t       mcn[14];
    int32_t       tracks_num;
    uint32_t      bad_sectors_num;
    track_t      *tracks;
    uint32_t     *bad_sectors;
    mds_dpm_t     dpm;
    dstruct_t     dstruct;

    sbi_replacement_ent* sector_subs;
    uint64_t sector_subs_size;

    FILE *subs_file;

    blindwrite_block_t *blindwrite_blocks;
    uint32_t            blindwrite_block_count;
#ifdef PHYSICAL_STORAGE
    ps_86o             *optical; /* borrowed from the track files */
#endif
} cd_image_t;

typedef enum
{
    CD          = 0x00,    /* CD-ROM */
    CD_R        = 0x01,    /* CD-R */
    CD_RW       = 0x02,    /* CD-RW */
    DVD         = 0x10,    /* DVD-ROM */
    DVD_MINUS_R = 0x12     /* DVD-R */
} mds_medium_type_t;

typedef enum
{
    UNKNOWN     = 0x00,
    AUDIO       = 0xa9,    /* sector size = 2352 */
    MODE1       = 0xaa,    /* sector size = 2048 */
    MODE2       = 0xab,    /* sector size = 2336 */
    MODE2_FORM1 = 0xac,    /* sector size = 2048 */
    MODE2_FORM2 = 0xad     /* sector size = 2324 (+4) */
} mds_trk_mode_t;

#pragma pack(push, 1)
typedef struct
{
    uint8_t  file_sig[16];
    uint8_t  file_ver[2];
    uint16_t medium_type;
    uint16_t sess_num;
    uint16_t pad[2];
    uint16_t bca_data_len;
    uint32_t pad0[2];
    uint32_t bca_data_offs_offs;
    uint32_t pad1[6];
    uint32_t disc_struct_offs;
    uint32_t pad2[3];
    uint32_t sess_blocks_offs;
    uint32_t dpm_blocks_offs;
} mds_hdr_t;    /* 88 bytes */

typedef struct
{
    int32_t  sess_start;
    int32_t  sess_end;
    uint16_t sess_id;
    uint8_t  all_blocks_num;
    uint8_t  non_track_blocks_num;
    uint16_t first_trk;
    uint16_t last_trk;
    uint32_t pad;
    uint32_t trk_blocks_offs;
} mds_sess_block_t;    /* 24 bytes */

/* MDF v2.01 session block. */
typedef struct
{
    int64_t  sess_start;
    uint16_t sess_id;
    uint8_t  all_blocks_num;
    uint8_t  non_track_blocks_num;
    uint16_t first_trk;
    uint16_t last_trk;
    uint32_t pad;
    uint32_t trk_blocks_offs;
    int64_t  sess_end;
} mds_v2_sess_block_t;    /* 24 bytes */

typedef struct
{
    uint8_t  trk_mode;
    /* DiscImageCreator says this is the number of subchannels. */
    uint8_t  subch_mode;
    uint8_t  adr_ctl;
    uint8_t  track_id;
    uint8_t  point;
    uint8_t  m;
    uint8_t  s;
    uint8_t  f;
    uint8_t  zero;
    uint8_t  pm;
    uint8_t  ps;
    uint8_t  pf;
    /* DiscImageCreator calls this the index offset. */
    uint32_t ex_offs;
    uint16_t sector_len;
    /* DiscImageCreator says unknown1 followed by 17x zero. */
    uint8_t  pad0[18];
    uint32_t start_sect;
    uint64_t start_offs;
    uint32_t files_num;
    uint32_t footer_offs;
    union {
        uint8_t  pad1[24];
        struct {
            uint64_t start_sect_v2;
            uint8_t  pad2[16];
        };
    };        
} mds_trk_block_t;    /* 80 bytes */

/*
   DiscImageCreator's interpretation here makes sense and essentially
   matches libmirage's - Index 0 sectors followed by Index 1 sectors.
 */
typedef struct
{
    uint32_t pregap;
    uint32_t trk_sectors;
} mds_trk_ex_block_t;    /* 8 bytes */

typedef struct
{
    uint32_t fn_offs;
    uint32_t fn_is_wide;
    uint32_t pad;
    uint32_t pad0;
} mds_footer_t;    /* 16 bytes */

/* MDF v2.01 track footer block. */
typedef struct
{
    uint32_t fn_offs;
    uint32_t pad;     /* Always wide */
    uint32_t pad0;
    uint32_t pad1;
    uint64_t trk_sectors;
    uint64_t pad2;
} mds_v2_footer_t;    /* 16 bytes */

typedef struct
{
    uint32_t type;
    uint32_t start;
    uint32_t resolution;
    uint32_t entries;
} mds_dpm_block_t;
#pragma pack(pop)

#ifdef ENABLE_IMAGE_LOG
int image_do_log = ENABLE_IMAGE_LOG;

void
image_log(void *priv, const char *fmt, ...)
{
    va_list ap;

    if (image_do_log) {
        va_start(ap, fmt);
        log_out(priv, fmt, ap);
        va_end(ap);
    }
}

static char   *cit[4]   = { "SPECIAL", "NONE", "ZERO", "NORMAL" };
#else
#    define image_log(priv, fmt, ...)
#endif

typedef struct audio_file_t {
    SNDFILE *file;
    SF_INFO  info;
} audio_file_t;

/* Audio file functions */
static int
audio_read(void *priv, uint8_t *buffer, const uint64_t seek, const size_t count)
{
    const track_file_t *tf            = (track_file_t *) priv;
    const audio_file_t *audio         = (audio_file_t *) tf->priv;
    const uint64_t      samples_seek  = seek / 4;
    const uint64_t      samples_count = count / 4;

    if ((seek & 3) || (count & 3)) {
        image_log(tf->log, "CD Audio file: Reading on non-4-aligned boundaries.\n");
    }

    const sf_count_t res = sf_seek(audio->file, samples_seek, SEEK_SET);

    if (res == -1)
        return 0;

    return !!sf_readf_short(audio->file, (short *) buffer, samples_count);
}

static uint64_t
audio_get_length(void *priv)
{
    const track_file_t *tf    = (track_file_t *) priv;
    const audio_file_t *audio = (audio_file_t *) tf->priv;

    /* Assume 16-bit audio, 2 channel. */
    return audio->info.frames * 4ull;
}

static void
audio_close(void *priv)
{
    track_file_t *tf    = (track_file_t *) priv;
    audio_file_t *audio = (audio_file_t *) tf->priv;

    memset(tf->fn, 0x00, sizeof(tf->fn));
    if (audio && audio->file)
        sf_close(audio->file);
    free(audio);
    free(tf);
}

static track_file_t *
audio_init(const uint8_t id, const char *filename, UNUSED(int bom), int *error)
{
    track_file_t *tf    = (track_file_t *) calloc(sizeof(track_file_t), 1);
    audio_file_t *audio = (audio_file_t *) calloc(sizeof(audio_file_t), 1);

    if (tf == NULL || audio == NULL) {
        goto cleanup_error;
    }

    char n[1024]        = { 0 };

    sprintf(n, "CD-ROM %i Audio", id + 1);
#ifndef IS_TEST
    tf->log          = log_open(n);
#endif

    memset(tf->fn, 0x00, sizeof(tf->fn));
    strncpy(tf->fn, filename, sizeof(tf->fn) - 1);
#ifdef _WIN32
    /* Compromise solution for handling both CP1252 and UTF-8 BOM encoded cuesheets. */
    if (!bom) {
        wchar_t filename_w[4096];
        mbstowcs(filename_w, filename, (sizeof(filename_w) / sizeof(filename_w[0])) - 1);
        audio->file = sf_wchar_open(filename_w, SFM_READ, &audio->info);
    } else
#endif
        audio->file = sf_open(filename, SFM_READ, &audio->info);

    if (audio->file == NULL) {
        image_log(tf->log, "Audio file open error: %s\n", sf_strerror(audio->file));
        goto cleanup_error;
    }

    if (audio->info.channels != 2 || audio->info.samplerate != 44100 || !audio->info.seekable) {
        image_log(tf->log, "Audio file not seekable or in non-CD format!\n");
        sf_close(audio->file);
        goto cleanup_error;
    }

    *error         = 0;

    tf->priv       = audio;
    tf->fp         = NULL;
    tf->close      = audio_close;
    tf->get_length = audio_get_length;
    tf->read       = audio_read;

    return tf;
cleanup_error:
    free(tf);
    free(audio);
    *error = 1;
    return NULL;
}

/* Binary file functions. */
static int
bin_read(void *priv, uint8_t *buffer, const uint64_t seek, const size_t count)
{
    const track_file_t *tf = (track_file_t *) priv;

    if (tf->fp == NULL)
        return 0;

    image_log(tf->log, "binary_read(%08lx, pos=%" PRIu64 " count=%lu)\n",
                    tf->fp, seek, count);

    if (fseeko64(tf->fp, seek, SEEK_SET) == -1) {
        image_log(tf->log, "binary_read failed during seek!\n");

        return -1;
    }

    if (fread(buffer, count, 1, tf->fp) != 1) {
        image_log(tf->log, "binary_read failed during read!\n");

        return -1;
    }

    if (UNLIKELY(tf->motorola)) {
        for (uint64_t i = 0; i < count; i += 2) {
            const uint8_t buffer0 = buffer[i];
            const uint8_t buffer1 = buffer[i + 1];
            buffer[i] = buffer1;
            buffer[i + 1] = buffer0;
        }
    }

    return 1;
}

static uint64_t
bin_get_length(void *priv)
{
    const track_file_t *tf = (track_file_t *) priv;

    if (tf->fp == NULL)
        return 0;

    fseeko64(tf->fp, 0, SEEK_END);
    const off64_t len = ftello64(tf->fp);
    image_log(tf->log, "binary_length(%08lx) = %" PRIu64 "\n", tf->fp, len);

    return len;
}

static void
bin_close(void *priv)
{
    track_file_t *tf = (track_file_t *) priv;

    if (tf == NULL)
        return;

    if (tf->fp != NULL) {
        fclose(tf->fp);
        tf->fp = NULL;
    }

    memset(tf->fn, 0x00, sizeof(tf->fn));

#ifndef IS_TEST
    log_close(tf->log);
#endif
    tf->log = NULL;

    free(priv);
}

static track_file_t *
bin_init(const uint8_t id, const char *filename, int *error)
{
    track_file_t *tf = (track_file_t *) calloc(1, sizeof(track_file_t));
    struct stat   stats;

    if (tf == NULL) {
        *error = 1;
        return NULL;
    }

    char n[1024]        = { 0 };

    sprintf(n, "CD-ROM %i Bin  ", id + 1);
#ifndef IS_TEST
    tf->log          = log_open(n);
#endif

    memset(tf->fn, 0x00, sizeof(tf->fn));
    strncpy(tf->fn, filename, sizeof(tf->fn) - 1);
#ifdef _WIN32
    tf->fp = plat_fopen64(tf->fn, "rbS");
#else
    tf->fp = plat_fopen64(tf->fn, "rb");
#endif
    image_log(tf->log, "binary_open(%s) = %08lx\n", tf->fn, tf->fp);

    if (stat(tf->fn, &stats) != 0) {
        /* Use a blank structure if stat failed. */
        memset(&stats, 0, sizeof(struct stat));
    }
    *error = ((tf->fp == NULL) || ((stats.st_mode & S_IFMT) == S_IFDIR));

    /* Set the function pointers. */
    if (!*error) {
        tf->read       = bin_read;
        tf->get_length = bin_get_length;
        tf->close      = bin_close;
    } else {
        /* From the check above, error may still be non-zero if opening a directory.
         * The error is set for viso to try and open the directory following this function.
         * However, we need to make sure the descriptor is closed. */
        if ((tf->fp != NULL) && ((stats.st_mode & S_IFMT) == S_IFDIR)) {
            /* tf is freed by bin_close */
            bin_close(tf);
        } else {
#ifndef IS_TEST
            log_close(tf->log);
#endif
            tf->log = NULL;

            free(tf);
        }
        tf = NULL;
    }

    return tf;
}

static track_file_t *
index_file_init(const uint8_t id, const char *filename, int *error, int *is_viso)
{
    track_file_t *tf = NULL;

    *is_viso = 0;

#ifndef IS_TEST
    if ((strstr(filename, "hsf://") == filename) ||
        (strstr(filename, "udf://") == filename) ||
        media_archive_is_archive(filename)) {
        tf = viso_init(id, filename, error);
        *is_viso = !*error;
        return tf;
    }
#endif

    /* Current we only support .BIN files, either combined or one per
       track. In the future, more is planned. */
    tf = bin_init(id, filename, error);

    if (*error) {
        if ((tf != NULL) && (tf->close != NULL)) {
            tf->close(tf);
            tf = NULL;
        }

#ifndef IS_TEST
        tf  = viso_init(id, filename, error);

        if (!*error)
            *is_viso = 1;
#endif
    }

    return tf;
}

static void
index_file_close(track_index_t *idx)
{
    if ((idx == NULL) || (idx->file == NULL))
        return;

    image_log(idx->file->log, "Log closed\n");

    if (idx->file->log != NULL) {
#ifndef IS_TEST
        log_close(idx->file->log);
#endif
        idx->file->log = NULL;
    }

    if (idx->file->close != NULL)
        idx->file->close(idx->file);

    idx->file = NULL;
}

/* Internal functions. */

/*
   Sector sizes a track may be stored with. Reads go into buffers of 2448
   bytes (and a cooked data sector gets up to 24 header bytes in front), so
   a size taken from an image file must be one of these.
 */
static int
image_sector_size_valid(const uint32_t sector_size)
{
    switch (sector_size) {
        case COOKED_SECTOR_SIZE:
        case 2324:
        case 2328:
        case 2332:
        case 2336:
        case RAW_SECTOR_SIZE:
        case 2368:
        case 2448:
            return 1;
        default:
            return 0;
    }
}

/* Absolute frame just past the last index of a track that has any sectors. */
static uint64_t
image_track_end(const track_t *ct)
{
    for (int j = ct->max_index; j >= 1; j--)
        if (ct->idx[j].length != 0ULL)
            return ct->idx[j].start + ct->idx[j].length;

    return ct->idx[1].start;
}

static int
image_get_track(const cd_image_t *img, const uint32_t sector)
{
    int ret = -1;

    for (int i = 0; i < img->tracks_num; i++) {
        track_t *ct = &(img->tracks[i]);
        for (int j = 0; j <= ct->max_index; j++) {
            const track_index_t *ci = &(ct->idx[j]);
            if ((ci->type >= INDEX_ZERO) && (ci->length != 0ULL) &&
                ((sector + 150) >= ci->start) && ((sector + 150) <= (ci->start + ci->length - 1))) {
                ret = i;
                break;
            }
        }
    }

    return ret;
}

static void
image_get_track_and_index(const cd_image_t *img, const uint32_t sector,
                          int *track, int *index)
{
    *track = -1;
    *index = -1;

    for (int i = 0; i < img->tracks_num; i++) {
        track_t *ct = &(img->tracks[i]);
        if ((ct->point >= 1) && (ct->point <= 99))  for (int j = 0; j <= ct->max_index; j++) {
            track_index_t *ci = &(ct->idx[j]);
            if ((ci->type >= INDEX_ZERO) && (ci->length != 0ULL) &&
                ((sector + 150) >= ci->start) && ((sector + 150) <= (ci->start + ci->length - 1))) {
                *track = i;
                *index = j;
                break;
            }
        }
    }
}

static int
image_is_sector_bad(const cd_image_t *img, const uint32_t sector)
{
    int ret = 0;

    if (img->bad_sectors_num > 0)  for (int i = 0; i < img->bad_sectors_num; i++)
        if (img->bad_sectors[i] == sector) {
            ret = 1;
            break;
        }

    return ret;
}

static int
image_is_track_audio(const cd_image_t *img, const uint32_t pos)
{
    int ret   = 0;

    if (img->has_audio) {
        const int track = image_get_track(img, pos);

        if (track >= 0) {
            const track_t *trk = &(img->tracks[track]);

            ret = (trk->mode == 0);
        }
    }

    return ret;
}

static int
image_can_read_pvd(track_file_t *file, const uint64_t start,
                   const uint64_t sector_size, const int xa)
{
    uint8_t  buf[2448] = { 0 };
    /* First VD is located at sector 16. */
    uint64_t seek = start + (16ULL * sector_size);
    uint8_t *pvd  = (uint8_t *) buf;

    if (sector_size >= RAW_SECTOR_SIZE) {
        if (xa)
            pvd = &(buf[24]);
        else
            pvd = &(buf[16]);
    } else if (sector_size >= 2332) {
        if (xa)
            pvd = &(buf[8]);
    }

    file->read(file, buf, seek, sector_size);

    int ret = (((pvd[0] == 1) &&
                !strncmp((char *) &(pvd[1]), "CD001", 5) &&
                (pvd[6] == 1)) ||
               ((pvd[8] == 1) &&
                !strncmp((char *) &(pvd[9]), "CDROM", 5) &&
                (pvd[14] == 1)) ||
               ((pvd[0] == 0) &&
                !strncmp((char *) &(pvd[1]), "BEA01", 5) &&
                (pvd[6] == 1)));

    if (ret) {
        if (sector_size >= RAW_SECTOR_SIZE) {
            if (xa)
                /* Mode 2 XA, Form from the sub-header. */
                ret = 0x20 | (((buf[18] & 0x20) >> 5) + 1);
            else
                /* Mode from header. */
                ret = buf[15] << 4;
        } else if (sector_size >= 2332) {
            if (xa)
                /* Mode 2 XA, Form from the sub-header. */
                ret = 0x20 | (((buf[2] & 0x20) >> 5) + 1);
            else
                /* Mode 2 non-XA. */
                ret = 0x20;
        } else if (sector_size >= 2324)
            /* Mode 2 XA Form 2. */
            ret = 0x22;
        else if (!strncmp((char *) &(pvd[0x400]), "CD-XA001", 8))
            /* Mode 2 XA Form 1. */
            ret = 0x21;
        else
            /* Mode 1. */
            ret = 0x10;
    }

    return ret;
}

static int
image_cue_get_buffer(char *str, size_t str_size, char **line, const int up)
{
    char *s     = *line;
    char *p     = str;
    char *end;
    int   quote = 0;
    int   done  = 0;
    int   space = 1;

    if (str_size == 0)
        return 0;
    end = str + str_size - 1;

    /* Copy to local buffer until we have end of string or whitespace. */
    while (!done) {
        switch (*s) {
            case '\0':
                if (quote) {
                    /* Ouch, unterminated string.. */
                    return 0;
                }
                done = 1;
                break;

            case '\"':
                quote ^= 1;
                break;

            case ' ':
            case '\t':
                if (space)
                    break;

                if (!quote) {
                    done = 1;
                    break;
                }
                fallthrough;

            default:
                if (p >= end)
                    return 0;
                if (up && islower((int) *s))
                    *p++ = toupper((int) *s);
                else
                    *p++ = *s;
                space = 0;
                break;
        }

        if (!done)
            s++;
    }
    *p = '\0';

    *line = s;

    return 1;
}

static int
image_cue_get_keyword(char **dest, char **line)
{
    const int success = image_cue_get_buffer(temp_keyword, sizeof(temp_keyword), line, 1);

    if (success)
        *dest = temp_keyword;

    return success;
}

/* Get a string from the input line, handling quotes properly. */
static uint64_t
image_cue_get_number(char **line)
{
    char     temp[128];
    uint64_t num;

    if (!image_cue_get_buffer(temp, sizeof(temp), line, 0))
        return 0;

    if (sscanf(temp, "%" PRIu64, &num) != 1)
        return 0;

    return num;
}

static int
image_cue_get_frame(uint64_t *frames, char **line)
{
    char temp[128];
    int  min = 0;
    int  sec = 0;
    int  fr  = 0;

    int  success = image_cue_get_buffer(temp, sizeof(temp), line, 0);
    if (!success)
        return 0;

    success = sscanf(temp, "%d:%d:%d", &min, &sec, &fr) == 3;
    if (!success)
        return 0;

    *frames = MSF_TO_FRAMES(min, sec, fr);

    return 1;
}

static int
image_cue_get_flags(track_t *cur, char **line)
{
    char temp[128];
    char temp2[128];

    int success = image_cue_get_buffer(temp, sizeof(temp), line, 0);
    if (!success)
        return 0;

    memset(temp2, 0x00, sizeof(temp2));
    success = sscanf(temp, "%s", temp2) == 1;
    if (!success)
        return 0;

    if (strstr(temp2, "PRE") != NULL)
        cur->attr |= 0x01;
    if (strstr(temp2, "DCP") != NULL)
        cur->attr |= 0x02;
    if (strstr(temp2, "4CH") != NULL)
        cur->attr |= 0x08;

    return 1;
}

static track_t *
image_insert_track(cd_image_t *img, const uint8_t session, const uint8_t point)
{
    track_t       *ct      = NULL;

    img->tracks_num++;
    if (img->tracks == NULL) {
        img->tracks = calloc(1, sizeof(track_t));
        ct          = &(img->tracks[0]);
    } else {
        img->tracks = realloc(img->tracks, img->tracks_num * sizeof(track_t));
        ct          = &(img->tracks[img->tracks_num - 1]);
    }

    image_log(img->log, "    [TRACK   ] Insert %02X: img->tracks[%2i]\n",
              point, img->tracks_num - 1);

    memset(ct, 0x00, sizeof(track_t));

    ct->max_index = 2;

    ct->session   = session;
    ct->point     = point;

    for (int i = 0; i < 3; i++)
        ct->idx[i].type = (point > 99) ? INDEX_SPECIAL : INDEX_NONE;

     if (point >= 0xb0)
         ct->attr = 0x50;

    return ct;
}

static void
image_process(cd_image_t *img)
{
    track_t       *ct       = NULL;
    track_t       *lt       = NULL;
    track_index_t *ci       = NULL;
    track_file_t  *tf       = NULL;
    uint64_t       tf_len   = 0ULL;
    uint64_t       cur_pos  = 0ULL;
    int            pos      = 0;
    int            ls       = 0;
    int            map[256] = { 0 };
    int            lead[3]  = { 0 };
    uint64_t       spg[256] = { 0ULL };
    track_t       *lo[256]  = { 0 };

    /*
       Pass 2 - adjusting pre-gaps of the first track of every session and creating the
       map so we can map from <A0/A1/A2> <01-99> <B0/C0> to <01-99> <A0/A1/A2> <B0/C0>
       so that their times and length can be adjusted correctly in the third and fourth
       passes - especially important for multi-session Cue files.

       We have to do that because Cue sheets do not explicitly indicate those pre-gaps
       but they are required so we have the correct frames - the first track of each
       session always has a pre-gap of at least 0:02:00. We do not adjust it if it is
       already present.
     */
    image_log(img->log, "Pass 2 (adjusting pre-gaps and preparing map)...\n");

    /* Pre-gap of the first track of the first session. */
    ct = &(img->tracks[3]);
    ci = &(ct->idx[0]);

    if (ci->type == INDEX_NONE) {
        ci->type   = INDEX_ZERO;
        ci->start  = 0ULL;
        ci->length = 150ULL;
    }

    image_log(img->log, "    [PREGAP  ] Adjusted pre-gap of track %02X (first in "
                    "session %i)\n", ct->point, ct->session);

    /* The other pre-gaps and the preparation of the map. */   
    for (int i = 0; i < img->tracks_num; i++) {
        ct = &(img->tracks[i]);
        if (((ct->point >= 1) && (ct->point <= 99)) || (ct->point >= 0xb0)) {
            if (ct->point == 0xb0) {
                /* The first track of a session always has a pre-gap of at least 0:02:00. */
                track_t *ft = &(img->tracks[i + (ct->session == 1) + 4]);
                ci          = &(ft->idx[0]);

                if (ci->type == INDEX_NONE) {
                    if (ft->idx[1].type == INDEX_NORMAL) {
                        ci->type       = INDEX_NORMAL;
                        ci->file       = ft->idx[1].file;
                        ci->file_start = ft->idx[1].file_start - 150ULL;
                    } else {
                        ci->type       = INDEX_ZERO;
                        ci->start      = 0ULL;
                        ci->length     = 150ULL;
                    }
                }

                image_log(img->log, "    [PREGAP  ] Adjusted pre-gap of track %02X "
                          "(first in session %i)\n", ft->point, ct->session);

                /* Point B0h found, add the previous three lead tracks. */
                for (int j = 0; j < 3; j++) {
                    map[pos] = lead[j];
                    image_log(img->log, "    [REMAP   ] Remap %3i to %3i (%02X)\n", pos,
                              map[pos], 0xa0 + j);
                    pos++;
                }
            }

            /* Add the current track. */
            map[pos] = i;
            image_log(img->log, "    [NORMAL  ] Remap %3i to %3i\n", pos, map[pos]);
            pos++;
        } else if ((ct->point >= 0xa0) && (ct->point <= 0xa2)) {
            /*
               Collect lead track (A0 = first track in session, A1 = last track in session,
               A2 = lead out).
             */
            lead[ct->point & 0x03] = i;

            image_log(img->log, "    [LEAD    ] Lead %i = %3i (%02X)\n", ct->point & 0x03, i,
                      ct->point);
        }
    }

    /* Add the last three lead tracks. */
    for (int i = 0; i < 3; i++) {
         map[pos] = lead[i];
         image_log(img->log, "    [REMAP   ] Remap %3i to %3i (%02X)\n", pos, map[pos],
                   0xa0 + i);
         pos++;
    }

    /*
       If these two mismatch, it is a fatal condition since it means something
       has gone wrong enough that the Cue sheet processing has been messed up.
     */
    if (pos != img->tracks_num)
#ifdef IS_TEST
        exit(-1);
#else
        log_fatal(img->log, "Something has gone wrong and we have remappped %3i tracks "
                  "instead of the expected %3i\n", pos, img->tracks_num);
#endif

    /*
       Pass 3 - adjusting the time lengths of each index of track according to the
       files.

       We have to do that because Cue sheets do not explicitly indicate the lengths
       of track, so we have to deduce them from what the combination of the Cue sheet
       and the various files give us.
     */
    image_log(img->log, "Pass 3 (adjusting track file lengths according to the files)...\n");
    for (int i = (img->tracks_num - 1); i >= 0; i--) {
        ct = &(img->tracks[map[i]]);
        if (ct->idx[1].type != INDEX_SPECIAL) {
            for (int j = ct->max_index; j >= 0; j--) {
                ci = &(ct->idx[j]);

                /*
                   If the file is not NULL and is different from the previous file,
                   open it and read its length.
                 */
                if ((ci->file != NULL) && (ci->file != tf)) {
                    tf     = ci->file;
                    if (tf != NULL) {
                        tf_len = tf->get_length(tf) / ct->sector_size;
                        image_log(img->log, "    [FILE    ] File length: %016"
                                  PRIX64 " sectors\n", tf_len);
                    }
                }

                if ((ci->type == INDEX_NORMAL) && (((int64_t) ci->file_start) < 0LL)) {
                    ci->type        = INDEX_ZERO;
                    ci->length      = 150;
                    ci->file_start  = 0ULL;
                    ci->file_length = 0ULL;
                }

                if ((ci->type < INDEX_SPECIAL) || (ci->type > INDEX_NORMAL)) {
                    image_log(img->log, "    [TRACK   ] %02X, INDEX %02X, ATTR %02X,\n",
                              ci->type, j,
                              ct->attr);
#ifdef IS_TEST
                    exit(-1);
#else
                    log_fatal(img->log, "               Unrecognized index type during "
                              "Pass 3: %2i\n",
                              ci->type);
#endif
                } else if (ci->type == INDEX_NORMAL) {
                    /* Index was in the cue sheet and is present in the file. */
                    ci->file_length = tf_len - ci->file_start;
                    tf_len -= ci->file_length;
                } else {
                    /* Index was not in the cue sheet or is not present in the file,
                       keep its length at zero. */
                    ci->file_start = tf_len;
                }

                image_log(img->log, "    [TRACK   ] %02X/%02X, INDEX %02X, ATTR %02X, "
                          "MODE %02X/%02X, %8s,\n",
                          ct->session,
                          ct->point, j,
                          ct->attr,
                          ct->mode, ct->form,
                          cit[ci->type + 2]);
                image_log(img->log, "               file_start   = %016"
                          PRIX64 " (%2i:%02i:%02i),\n",
                          ci->file_start,
                          (int) ((ci->file_start / 75) / 60),
                          (int) ((ci->file_start / 75) % 60),
                          (int) (ci->file_start % 75));
                image_log(img->log, "               file_length  = %016"
                          PRIX64 " (%2i:%02i:%02i),\n",
                          ci->file_length,
                          (int) ((ci->file_length / 75) / 60),
                          (int) ((ci->file_length / 75) % 60),
                          (int) (ci->file_length % 75));
                image_log(img->log, "               remaining    = %016"
                          PRIX64 " (%2i:%02i:%02i)\n",
                          tf_len,
                          (int) ((tf_len / 75) / 60),
                          (int) ((tf_len / 75) % 60),
                          (int) (tf_len % 75));
            }
        }
    }

    /*
       Pass 4 - calculating the actual track starts and lengths for the TOC.
     */
    image_log(img->log, "Pass 4 (calculating the actual track starts "
              "and lengths for the TOC)...\n");
    for (int i = 0; i < img->tracks_num; i++) {
        ct = &(img->tracks[map[i]]);
        if (ct->idx[1].type != INDEX_SPECIAL) {
            int session_changed = 0;

            /*
               If the session has changed, store the last session
               and mark that it has changed.
             */
            if (ct->session != ls) {
                ls              = ct->session;
                session_changed = 1;
            }

            for (int j = 0; j <= ct->max_index; j++) {
                ci = &(ct->idx[j]);

                if ((ci->type < INDEX_SPECIAL) || (ci->type > INDEX_NORMAL)) {
                    image_log(img->log, "    [TRACK   ] %02X, INDEX %02X, ATTR %02X,\n",
                              ci->type, j,
                              ct->attr);
#ifdef IS_TEST
                    exit(-1);
#else
                    log_fatal(img->log, "               Unrecognized index type during "
                              "Pass 4: %2i\n",
                              ci->type);
#endif
                } else if (ci->type <= INDEX_NONE)
                    /* Index was not in the cue sheet, keep its length at zero. */
                    ci->start   = cur_pos;
                else if (ci->type == INDEX_ZERO) {
                    /* Index was in the cue sheet and is not present in the file. */
                    ci->start   = cur_pos;
                    cur_pos    += ci->length;
                } else if (ci->type == INDEX_NORMAL) {
                    /* Index was in the cue sheet and is present in the file. */
                    ci->start   = cur_pos;
                    ci->length  = ci->file_length;
                    cur_pos    += ci->file_length;
                }

                image_log(img->log, "    [TRACK   ] %02X/%02X, INDEX %02X, ATTR %02X, "
                          "MODE %02X/%02X, %8s,\n",
                          ct->session,
                          ct->point, j,
                          ct->attr,
                          ct->mode, ct->form,
                          cit[ci->type + 2]);
                image_log(img->log, "               start       = %016"
                         PRIX64 " (%2i:%02i:%02i),\n",
                          ci->start,
                          (int) ((ci->start / 75) / 60),
                          (int) ((ci->start / 75) % 60),
                          (int) (ci->start % 75));
                image_log(img->log, "               length      = %016"
                          PRIX64 " (%2i:%02i:%02i),\n",
                          ci->length,
                          (int) ((ci->length / 75) / 60),
                          (int) ((ci->length / 75) % 60),
                          (int) (ci->length % 75));
                image_log(img->log, "               cur_pos     = %016"
                          PRIX64 " (%2i:%02i:%02i)\n",
                          cur_pos,
                          (int) ((cur_pos / 75) / 60),
                          (int) ((cur_pos / 75) % 60),
                          (int) (cur_pos % 75));

                /* Set the pre-gap of the first track of this session. */
                if (session_changed)
                    spg[ct->session] = ct->idx[0].start;
            }
        }
    }

    /*
       Pass 5 - setting the lead out starts for all sessions.
     */
    image_log(img->log, "Pass 5 (setting the lead out starts for all sessions)...\n");
    for (int i = 0; i <= ls; i++) {
        lo[i] = NULL;
        for (int j = (img->tracks_num - 1); j >= 0; j--) {
            const track_t *jt = &(img->tracks[j]);
            if ((jt->session == i)  && (jt->point >= 1) && (jt->point <= 99)) {
                lo[i] = &(img->tracks[j]);
                image_log(img->log, "    [TRACK   ] %02X/%02X, INDEX %02X, ATTR %02X, "
                          "MODE %02X/%02X, %8s,\n",
                          ct->session,
                          ct->point, j,
                          ct->attr,
                          ct->mode, ct->form,
                          cit[ci->type + 2]);
                image_log(img->log, "               using to calculate the start of session "
                          "%02X lead out\n",
                          ct->session);
                break;
            }
        }
    }

    /*
       Pass 6 - refinining modes and forms, and finalizing all the special tracks.
     */
    image_log(img->log, "Pass 6 (refinining modes and forms, and finalizing "
              "all the special tracks)...\n");
    for (int i = 0; i < img->tracks_num; i++) {
        ct = &(img->tracks[i]);
        lt = NULL;
        switch (ct->point) {
            default:
                break;
            case 1 ... 99:
                ci = &(ct->idx[1]);

                if ((ci->type == INDEX_NORMAL) && (ct->mode >= 1)) {
                    image_log(img->log, "    [TRACK   ] %02X/01, INDEX %02X, ATTR %02X, "
                              "MODE %02X/%02X, %8s,\n",
                              ct->session,
                              ct->point,
                              ct->attr,
                              ct->mode, ct->form,
                              cit[ct->idx[1].type + 2]);

                    /* Override the loaded modes with that we determine here. */
                    int can_read_pvd = image_can_read_pvd(ci->file,
                                                          ci->file_start * ct->sector_size,
                                                          ct->sector_size, 0);
                    ct->skip         = 0;
                    if (can_read_pvd) {
                        ct->mode = can_read_pvd >> 4;
                        ct->form = can_read_pvd & 0xf;
                        if (((ct->sector_size == 2332) || (ct->sector_size == 2336)) &&
                            (ct->form >= 1))
                            ct->skip = 8;
                    } else if (ct->sector_size >= 2332) {
                        can_read_pvd = image_can_read_pvd(ci->file,
                                                          ci->file_start * ct->sector_size,
                                                          ct->sector_size, 1);
                        if (can_read_pvd) {
                            ct->mode = can_read_pvd >> 4;
                            ct->form = can_read_pvd & 0xf;
                            if (((ct->sector_size == 2332) || (ct->sector_size == 2336)) &&
                                (ct->form >= 1))
                                ct->skip = 8;
                        }
                    }

                    image_log(img->log, "             NEW MODE: %02X/%02X\n",
                              ct->mode, ct->form);
                }
                break;
            case 0xa0:
                for (int j = 0; j < img->tracks_num; j++) {
                    track_t *jt = &(img->tracks[j]);
                    if ((jt->session == ct->session)  &&
                        (jt->point >= 1) && (jt->point <= 99)) {
                        lt = jt;
                        break;
                    }
                }

                if (lt != NULL) {
                    int disc_type = 0x00;

                    ct->attr = lt->attr;

                    ct->mode = lt->mode;
                    ct->form = lt->form;

                    if (lt->mode == 2)
                        disc_type = 0x20;

                    for (int j = 0; j <= ct->max_index; j++) {
                        ci = &(ct->idx[j]);
                        ci->type   = INDEX_ZERO;
                        ci->start  = (lt->point * 60 * 75) + (disc_type * 75);
                        ci->length = 0;

                        image_log(img->log, "    [TRACK   ] %02X/%02X, INDEX %02X, "
                                  "ATTR %02X, MODE %02X/%02X, %8s,\n",
                                  ct->session,
                                  ct->point, j,
                                  ct->attr,
                                  ct->mode, ct->form,
                                  cit[ci->type + 2]);
                        image_log(img->log, "               first track = %02X, "
                                  "disc type = %02X\n",
                                  lt->point, disc_type);
                    }
                }
                break;
            case 0xa1:
                for (int j = (img->tracks_num - 1); j >= 0; j--) {
                    track_t *jt = &(img->tracks[j]);
                    if ((jt->session == ct->session)  && (jt->point >= 1) && (jt->point <= 99)) {
                        lt = jt;
                        break;
                    }
                }

                if (lt != NULL) {
                    ct->attr = lt->attr;

                    ct->mode = lt->mode;
                    ct->form = lt->form;

                    for (int j = 0; j <= ct->max_index; j++) {
                        ci = &(ct->idx[j]);
                        ci->type   = INDEX_ZERO;
                        ci->start  = (lt->point * 60 * 75);
                        ci->length = 0;

                        image_log(img->log, "    [TRACK   ] %02X/%02X, INDEX %02X, "
                                  "ATTR %02X, MODE %02X/%02X, %8s,\n",
                                  ct->session,
                                  ct->point, j,
                                  ct->attr,
                                  ct->mode, ct->form,
                                  cit[ci->type + 2]);
                        image_log(img->log, "               last track  = %02X\n",
                                  lt->point);
                    }
                }
                break;
            case 0xa2:
                if (lo[ct->session] != NULL) {
                    /*
                       We have a track to use for the calculation, first adjust the track's
                       attribute (ADR/Ctrl), mode, and form to match the last non-special track.
                     */
                    lt = lo[ct->session];

                    ct->attr = lt->attr;

                    ct->mode = lt->mode;
                    ct->form = lt->form;

                    if (ct->idx[1].type != INDEX_NORMAL) {
                        /*
                           Index not normal, therefore, this is not a lead out track from a
                           second or afterwards session of a multi-session Cue sheet, calculate
                           the starting time and update all the indexes accordingly.
                         */
                        const track_index_t *li = &(lt->idx[lt->max_index]);

                        for (int j = 0; j <= ct->max_index; j++) {
                            image_log(img->log, "    [TRACK   ] %02X/%02X, INDEX %02X, "
                                      "ATTR %02X, MODE %02X/%02X, %8s,\n",
                                      ct->session,
                                      ct->point, j,
                                      ct->attr,
                                      ct->mode, ct->form,
                                      cit[ci->type + 2]);

                            ci = &(ct->idx[j]);
                            ci->type   = INDEX_ZERO;
                            ci->start  = li->start + li->length;
                            ci->length = 0;

                            image_log(img->log, "               start       = %016" PRIX64
                                      " (%2i:%02i:%02i)\n",
                                      ci->start,
                                      (int) ((ci->start / 75) / 60),
                                      (int) ((ci->start / 75) % 60),
                                      (int) (ci->start % 75));
                        }
                    }
#ifdef ENABLE_IMAGE_LOG
                    else
                        image_log(img->log, "               no start calculation done, "
                                  "already specified\n");
#endif
                }
#ifdef ENABLE_IMAGE_LOG
                else
                    image_log(img->log, "               nothing done, no suitable last track "
                              "found\n");
#endif
                break;
            case 0xb0:
                /*
                   B0: MSF points to the beginning of the pre-gap
                   of the following session's first track.
                 */
                ct->extra[0] = (spg[ct->session + 1] / 75) / 60;
                ct->extra[1] = (spg[ct->session + 1] / 75) % 60;
                ct->extra[2] = spg[ct->session + 1] % 75;

                image_log(img->log, "    [TRACK   ] %02X/%02X, INDEX 01, "
                          "ATTR %02X, MODE %02X/%02X, %8s,\n",
                          ct->session,
                          ct->point,
                          ct->attr,
                          ct->mode, ct->form,
                          cit[ct->idx[1].type + 2]);
                image_log(img->log, "               %02X:%02X:%02X, %02X,\n",
                          ct->extra[0], ct->extra[1], ct->extra[2], ct->extra[3]);

                /*
                   B0 PMSF points to the start of the lead out track
                   of the last session.
                 */
                if (lo[ls] != NULL) {
                    lt                      = lo[ls];
                    const track_index_t *li = &(lt->idx[2]);

                    ct->idx[1].start  = li->start + li->length;

                    image_log(img->log, "               start       = %016" PRIX64
                              " (%2i:%02i:%02i)\n",
                              ct->idx[1].start,
                              (int) ((ct->idx[1].start / 75) / 60),
                              (int) ((ct->idx[1].start / 75) % 60),
                              (int) (ct->idx[1].start % 75));
                }
#ifdef ENABLE_IMAGE_LOG
                else
                    image_log(img->log, "               no start calculation done, "
                              "no suitable last track found\n");
#endif
                break;
        }
    }

#ifdef ENABLE_IMAGE_LOG
    image_log(img->log, "Final tracks list:\n");
    for (int i = 0; i < img->tracks_num; i++) {
        ct = &(img->tracks[i]);
        for (int j = 0; j <= ct->max_index; j++) {
            ci = &(ct->idx[j]);
            image_log(img->log, "    [TRACK   ] %02X INDEX %02X: [%8s, %016" PRIX64 "]\n",
                      ct->point, j,
                      cit[ci->type + 2], ci->file_start * ct->sector_size);
            image_log(img->log, "               TOC data: %02X %02X %02X "
                      "%02X %02X %02X %02X %02X %02X %02X %02X\n",
                      ct->session, ct->attr, ct->tno, ct->point,
                      ct->extra[0], ct->extra[1], ct->extra[2], ct->extra[3],
                      (uint32_t) ((ci->start / 75) / 60),
                      (uint32_t) ((ci->start / 75) % 60),
                      (uint32_t) (ci->start % 75));
        }
    }
#endif
}

static void
image_set_track_subch_type(track_t *ct)
{
    if (ct->sector_size == 2448)
        ct->subch_type = 0x08;
    else if (ct->sector_size == 2368)
        ct->subch_type = 0x10;
    else
        ct->subch_type = 0x00;
}

#ifdef PHYSICAL_STORAGE
/* One track_file view per INDEX 01, sharing one physical image and
   block cache. The existing CD backend handles TOC, CD-DA and subcode. */
typedef struct optical_file {
    track_file_t file;
    ps_86o      *image;
    uint32_t     start, count, size;
    int          full;
    struct optical_file *owner;
    unsigned     refs;
} optical_file;

static int
optical_read(void *priv, uint8_t *buffer, uint64_t seek, size_t count)
{
    const optical_file *f = priv;
    if (count != f->size || seek % f->size || seek / f->size >= f->count)
        return -1;
    const uint32_t lba = f->start + (uint32_t) (seek / f->size);
    return ps_86o_readback(f->image, lba, f->full, buffer, f->size) == f->size ? 1 : -1;
}

static uint64_t
optical_length(void *priv)
{
    const optical_file *f = priv;
    return (uint64_t) f->count * f->size;
}

static void
optical_close(void *priv)
{
    optical_file *owner = ((optical_file *) priv)->owner;
    if (!--owner->refs) {
        ps_86o_close(owner->image);
        free(owner);
    }
}

static int
image_load_86o(cd_image_t *img, const char *path)
{
    ps_86o *disc = ps_86o_open(path);
    if (!disc)
        return 0;
    const unsigned count = ps_86o_tracks(disc);
    const int dvd = ps_86o_kind(disc) == PS_DVD;
    ps_86o_track tracks[PS_86O_MAX_TRACKS];
    if (!count || count > PS_86O_MAX_TRACKS)
        goto fail;
    /* Rebuild the table from repeated lead-in Q points when MSF fits.
       Preserve support for oversized images outside standard geometry. */
    const int use_q = !dvd && ps_86o_sectors(disc) <= 449849u;
    if (use_q && ps_86o_toc_read(disc, tracks, PS_86O_MAX_TRACKS) != count)
        goto fail;
    if (dvd && ps_86o_sectors(disc) <= 2295104u) {
        uint8_t pfi[2048];
        if (!ps_86o_dvd_pfi(disc, pfi) ||
            ((pfi[9] << 16) | (pfi[10] << 8) | pfi[11]) != 0x30000u + ps_86o_sectors(disc) - 1)
            goto fail;
    }
    /* Check every view before handing ownership to image_clear_tracks.
       A pregap belongs to the next track but precedes its INDEX 01. */
    for (unsigned i = 0; i < count; ++i) {
        ps_86o_track *t = &tracks[i];
        if ((!use_q && !ps_86o_track_get(disc, i, t)) || !t->sectors || t->session != 1 ||
            (dvd && t->sector_size != 2048) ||
            (!(t->control & 4) && t->sector_size == 2048) ||
            (i && t->pregap && (t->pregap >= tracks[i-1].sectors ||
                                t->sector_size != tracks[i-1].sector_size)))
            goto fail;
    }
    optical_file *views = calloc(count, sizeof(*views));
    if (!views)
        goto fail;
    const char *mode = getenv("86BOX_STORAGE_MODE");
    views->refs = count;
    img->is_dvd = dvd;
    for (int i = 0; i < 3; ++i)
        image_insert_track(img, 1, 0xa0 + i);
    for (unsigned i = 0; i < count; ++i) {
        const ps_86o_track *t = &tracks[i];
        const uint32_t pre = i ? t->pregap : 0;
        const uint32_t next = i + 1 < count ? tracks[i+1].pregap : 0;
        optical_file *v = &views[i];
        v->owner = views;
        v->image = disc;
        v->size = t->sector_size;
        v->start = t->first_lba - pre;
        v->count = t->sectors + pre - next;
        v->full = mode && !stricmp(mode, "detailed");
        v->file.read = optical_read;
        v->file.get_length = optical_length;
        v->file.close = optical_close;
        track_t *ct = image_insert_track(img, 1, t->number);
        ct->sector_size = t->sector_size;
        ct->attr = 0x10 | t->control;
        if (ct->attr & 4) {
            ct->mode = 1;
            img->has_data = 1;
        } else
            img->has_audio = 1;
        if (pre) {
            ct->idx[0].type = INDEX_NORMAL;
            ct->idx[0].file = &v->file;
        }
        ct->idx[1].type = INDEX_NORMAL;
        ct->idx[1].file_start = pre;
        ct->idx[1].file = ct->idx[2].file = &v->file;
        image_set_track_subch_type(ct);
    }
    img->optical = disc;
    image_process(img);
    return 1;
fail:
    ps_86o_close(disc);
    return 0;
}
#endif

static int
image_load_iso(cd_image_t *img, const char *filename)
{
    track_t       *ct              = NULL;
    track_index_t *ci              = NULL;
    track_file_t  *tf              = NULL;
    int            success         = 1;
    int            error           = 1;
    int            is_viso         = 0;
    int            sector_sizes[8] = { 2448, 2368, RAW_SECTOR_SIZE, 2336,
                                       2332, 2328, 2324,            COOKED_SECTOR_SIZE };

    img->has_data   = 1;
    img->tracks     = NULL;
    /*
       Pass 1 - loading the ISO image.
     */
    image_log(img->log, "Pass 1 (loading the ISO image)...\n");
    img->tracks_num = 0;

    image_insert_track(img, 1, 0xa0);
    image_insert_track(img, 1, 0xa1);
    image_insert_track(img, 1, 0xa2);

    /* Data track (shouldn't there be a lead in track?). */
    tf = index_file_init(img->dev->id, filename, &error, &is_viso);

    if (error) {
        if (tf != NULL) {
            tf->close(tf);
            tf = NULL;
        }

        success = 0;
    } else if (is_viso)
        success = 3;
 
    if (success) {
        ct = image_insert_track(img, 1, 1);
        ci = &(ct->idx[1]);

        ct->form         = 0;
        ct->mode         = 0;

        for (int i = 0; i < 3; i++)
            ct->idx[i].type = INDEX_NONE;

        ct->attr         = DATA_TRACK;

        /* Try to detect ISO type. */
        ct->mode         = 1;
        ct->form         = 0;

        ci->type         = INDEX_NORMAL;
        ci->file_start   = 0ULL;
        ci->start        = 150ULL;
        ci->file         = tf;

        for (int i = 0; i < 8; i++) {
            ct->sector_size  = sector_sizes[i];
            int can_read_pvd = image_can_read_pvd(ci->file, 0, ct->sector_size, 0);
            if (can_read_pvd) {
                ct->mode = can_read_pvd >> 4;
                ct->form = can_read_pvd & 0xf;
                if (((ct->sector_size == 2332) || (ct->sector_size == 2336)) &&
                    (ct->form >= 1))
                    ct->skip = 8;
                break;
            } else if (ct->sector_size >= 2332) {
                can_read_pvd = image_can_read_pvd(ci->file, 0, ct->sector_size, 1);
                if (can_read_pvd) {
                    ct->mode = can_read_pvd >> 4;
                    ct->form = can_read_pvd & 0xf;
                    if (((ct->sector_size == 2332) || (ct->sector_size == 2336)) &&
                        (ct->form >= 1))
                        ct->skip = 8;
                    break;
                }
            }
        }

        image_set_track_subch_type(ct);

        image_log(img->log, "    [TRACK   ] %02X/%02X, ATTR %02X, MODE %02X/%02X,\n",
                  ct->session,
                  ct->point,
                  ct->attr,
                  ct->mode, ct->form);
        image_log(img->log, "               %02X:%02X:%02X, %02X, %i\n",
                  ct->sector_size);
    }

    if (success)  for (int i = 2; i >= 0; i--) {
        if (ct->idx[i].file == NULL)
            ct->idx[i].file = tf;
        else
            break;
    }

    tf = NULL;

    if (success)
        image_process(img);
    else {
#ifndef IS_TEST
#ifdef ENABLE_IMAGE_LOG
        log_warning(img->log, "Unable to open image or folder \"%s\"\n",
                    filename);
#else
        warning(plat_get_string(STRING_CDROM_OPEN_ISO_ERROR), filename);
#endif
#endif
        return 0;
    }

    return success;
}

#ifndef IS_TEST
static int compare_points(const void* a, const void* b)
{
    int arg1 = ((raw_track_info_t*)a)->point;
    int arg2 = ((raw_track_info_t*)b)->point;

    if (arg1 < arg2) return -1;
    if (arg1 > arg2) return 1;
    return 0;
}
#endif

/*
   Nero Burning ROM (.nrg) images.

   The layout follows Aaru's Nero reader (Aaru.Images/Nero): the image data is
   followed by a chain of big-endian chunks, located through a footer at the
   end of the file. Old images ("NERO") use 32-bit offsets, Nero 5.5 and later
   ("NER5") use 64-bit offsets. Disc-at-once sessions are described by a DAOI
   or DAOX chunk plus a CUES or CUEX cue sheet, track-at-once sessions by a
   TINF, ETNF or ETN2 chunk. SINF gives the number of tracks of each session.
 */
#define NRG_MAX_TRACKS   99
#define NRG_MAX_CHUNK    (1U << 20)

#define NRG_ID(a, b, c, d) ((((uint32_t) (a)) << 24) | (((uint32_t) (b)) << 16) | \
                            (((uint32_t) (c)) << 8) | ((uint32_t) (d)))

enum nrg_mode {
    NRG_DATA           = 0x00, /* Mode 1, 2048 bytes. */
    NRG_DATA_M2F1      = 0x02, /* Mode 2 Form 1, 2048 bytes. */
    NRG_DATA_M2F2      = 0x03, /* Mode 2, 2336 bytes. */
    NRG_DATA_RAW       = 0x05, /* Mode 1, 2352 bytes. */
    NRG_DATA_M2_RAW    = 0x06, /* Mode 2, 2352 bytes. */
    NRG_AUDIO          = 0x07, /* Audio, 2352 bytes. */
    NRG_AUDIO_ALT      = 0x08, /* Audio, 2352 bytes. */
    NRG_DATA_RAW_SUB   = 0x0f, /* Mode 1, 2352 bytes plus 96 bytes of subchannel. */
    NRG_AUDIO_SUB      = 0x10, /* Audio, 2352 bytes plus 96 bytes of subchannel. */
    NRG_DATA_M2_RAWSUB = 0x11  /* Mode 2, 2352 bytes plus 96 bytes of subchannel. */
};

typedef struct nrg_track_t {
    uint64_t offset;      /* File offset of the first sector (index 0 if stored). */
    uint64_t length;      /* Bytes from offset to the end of the track. */
    uint64_t pregap;      /* DAO: bytes from offset to index 1. */
    uint32_t mode;
    uint32_t sector_size;
    int64_t  start_lba;   /* TAO: where the track starts on the disc. */
    int      tao;
} nrg_track_t;

typedef struct nrg_cue_t {
    uint8_t ctl_adr;
    uint8_t track;
    uint8_t index;
    int32_t lba;
} nrg_cue_t;

typedef struct nrg_t {
    nrg_track_t tracks[NRG_MAX_TRACKS];
    int         tracks_num;
    nrg_cue_t  *cues;
    int         cues_num;
    uint32_t    session_tracks[NRG_MAX_TRACKS];
    int         sessions_num;
    int         disc_type;
    uint8_t     upc[14];
    uint64_t    data_end;
} nrg_t;

static uint16_t
nrg_be16(const uint8_t *p)
{
    return (p[0] << 8) | p[1];
}

static uint32_t
nrg_be32(const uint8_t *p)
{
    return (((uint32_t) p[0]) << 24) | (((uint32_t) p[1]) << 16) |
           (((uint32_t) p[2]) << 8) | ((uint32_t) p[3]);
}

static uint64_t
nrg_be64(const uint8_t *p)
{
    return (((uint64_t) nrg_be32(p)) << 32) | nrg_be32(p + 4);
}

static uint8_t
nrg_bcd(const uint8_t x)
{
    return ((x >> 4) * 10) + (x & 0x0f);
}

static uint32_t
nrg_mode_sector_size(const uint32_t mode)
{
    switch (mode) {
        case NRG_DATA:
        case NRG_DATA_M2F1:
            return COOKED_SECTOR_SIZE;
        case NRG_DATA_M2F2:
            return 2336;
        case NRG_DATA_RAW_SUB:
        case NRG_AUDIO_SUB:
        case NRG_DATA_M2_RAWSUB:
            return 2448;
        default:
            return RAW_SECTOR_SIZE;
    }
}

static int
nrg_mode_is_audio(const uint32_t mode)
{
    return (mode == NRG_AUDIO) || (mode == NRG_AUDIO_ALT) || (mode == NRG_AUDIO_SUB);
}

static int
nrg_add_track(nrg_t *nrg, const nrg_track_t *trk)
{
    if (nrg->tracks_num >= NRG_MAX_TRACKS)
        return 0;

    nrg->tracks[nrg->tracks_num++] = *trk;
    return 1;
}

static int
nrg_add_cue(nrg_t *nrg, const uint8_t ctl_adr, const uint8_t track, const uint8_t index,
            const int32_t lba)
{
    nrg_cue_t *cues = realloc(nrg->cues, (nrg->cues_num + 1) * sizeof(nrg_cue_t));

    if (cues == NULL)
        return 0;

    nrg->cues                = cues;
    nrg->cues[nrg->cues_num] = (nrg_cue_t) { ctl_adr, nrg_bcd(track), nrg_bcd(index), lba };
    nrg->cues_num++;
    return 1;
}

/* DAOI (32-bit offsets) and DAOX (64-bit offsets). */
static int
nrg_parse_dao(nrg_t *nrg, const uint8_t *data, const uint32_t size, const int v2)
{
    const uint32_t entry_size = v2 ? 42 : 30;

    if (size < 22)
        return 0;

    if (!nrg->upc[0])
        memcpy(nrg->upc, data + 4, 13);

    for (uint32_t i = 22; (i + entry_size) <= size; i += entry_size) {
        const uint8_t *e   = data + i;
        nrg_track_t    trk = { 0 };
        uint64_t       index0;
        uint64_t       index1;
        uint64_t       end;

        trk.sector_size = nrg_be16(e + 12);
        trk.mode        = e[14];
        if (v2) {
            index0 = nrg_be64(e + 18);
            index1 = nrg_be64(e + 26);
            end    = nrg_be64(e + 34);
        } else {
            index0 = nrg_be32(e + 18);
            index1 = nrg_be32(e + 22);
            end    = nrg_be32(e + 26);
        }

        /* MagicISO writes cooked modes for raw tracks. */
        if (trk.sector_size == RAW_SECTOR_SIZE) {
            if (trk.mode == NRG_DATA)
                trk.mode = NRG_DATA_RAW;
            else if ((trk.mode == NRG_DATA_M2F1) || (trk.mode == NRG_DATA_M2F2))
                trk.mode = NRG_DATA_M2_RAW;
        }

        if (trk.sector_size == 0)
            trk.sector_size = nrg_mode_sector_size(trk.mode);

        if (!image_sector_size_valid(trk.sector_size))
            return 0;

        if ((index1 < index0) || (end < index1))
            return 0;

        trk.offset = index0;
        trk.length = end - index0;
        trk.pregap = index1 - index0;

        if (!nrg_add_track(nrg, &trk))
            return 0;
    }

    return 1;
}

/* TINF (Nero 4), ETNF (32-bit offsets) and ETN2 (64-bit offsets). */
static int
nrg_parse_tao(nrg_t *nrg, const uint8_t *data, const uint32_t size, const int version)
{
    const uint32_t entry_size = (version == 0) ? 12 : ((version == 1) ? 20 : 32);
    /* TINF has no start addresses, Nero puts the tracks one after another. */
    int64_t        lba        = -150;

    for (uint32_t i = 0; (i + entry_size) <= size; i += entry_size) {
        const uint8_t *e   = data + i;
        nrg_track_t    trk = { .tao = 1 };

        if (version == 2) {
            trk.offset    = nrg_be64(e);
            trk.length    = nrg_be64(e + 8);
            trk.mode      = nrg_be32(e + 16);
            trk.start_lba = nrg_be32(e + 20);
        } else {
            trk.offset = nrg_be32(e);
            trk.length = nrg_be32(e + 4);
            trk.mode   = nrg_be32(e + 8);
            if (version == 1)
                trk.start_lba = nrg_be32(e + 12);
            else
                trk.start_lba = (lba > 0) ? lba : 0;
        }

        trk.sector_size = nrg_mode_sector_size(trk.mode);

        if (version == 2) {
            /*
               ETN2 points to index 1, move it to index 0 to include
               the 150 sectors of pre-gap that Nero always writes.
             */
            if ((trk.start_lba >= 150) && (trk.offset >= (150ULL * trk.sector_size))) {
                trk.start_lba -= 150;
                trk.offset    -= 150ULL * trk.sector_size;
                trk.length    += 150ULL * trk.sector_size;
            }
        } else if (version == 0)
            lba += trk.length / trk.sector_size;

        if (!nrg_add_track(nrg, &trk))
            return 0;
    }

    return 1;
}

static int
nrg_parse_chunks(nrg_t *nrg, FILE *fp)
{
    uint8_t  footer[12];
    uint64_t pos;

    if (fseeko64(fp, 0, SEEK_END) != 0)
        return 0;

    const uint64_t file_len = ftello64(fp);

    if ((file_len < 12) || (fseeko64(fp, -12LL, SEEK_END) != 0) ||
        (fread(footer, 1, 12, fp) != 12))
        return 0;

    if ((nrg_be32(footer + 4) == NRG_ID('N', 'E', 'R', 'O')) &&
        (nrg_be32(footer + 8) < file_len)) {
        pos = nrg_be32(footer + 8);
    } else if ((nrg_be32(footer) == NRG_ID('N', 'E', 'R', '5')) &&
               (nrg_be64(footer + 4) < file_len)) {
        pos = nrg_be64(footer + 4);
    } else
        return 0;

    nrg->data_end = pos;

    while ((pos + 8) <= file_len) {
        uint8_t hdr[8];

        if ((fseeko64(fp, pos, SEEK_SET) != 0) || (fread(hdr, 1, 8, fp) != 8))
            return 0;

        const uint32_t id   = nrg_be32(hdr);
        const uint32_t size = nrg_be32(hdr + 4);

        if (id == NRG_ID('E', 'N', 'D', '!'))
            break;

        if (size > (file_len - pos - 8))
            return 0;

        uint8_t *data = NULL;

        switch (id) {
            default:
                /* CDTX, DINF, MTYP, RELO and anything unknown is skipped. */
                break;
            case NRG_ID('C', 'U', 'E', 'S'):
            case NRG_ID('C', 'U', 'E', 'X'):
            case NRG_ID('D', 'A', 'O', 'I'):
            case NRG_ID('D', 'A', 'O', 'X'):
            case NRG_ID('T', 'I', 'N', 'F'):
            case NRG_ID('E', 'T', 'N', 'F'):
            case NRG_ID('E', 'T', 'N', '2'):
            case NRG_ID('S', 'I', 'N', 'F'):
            case NRG_ID('T', 'O', 'C', 'T'):
                if (size > NRG_MAX_CHUNK)
                    return 0;
                data = malloc(size + 1);
                if ((data == NULL) || (fread(data, 1, size, fp) != size)) {
                    free(data);
                    return 0;
                }
                break;
        }

        int ok = 1;

        switch (id) {
            default:
                break;
            case NRG_ID('C', 'U', 'E', 'S'):
                /* Mode, track, index, two zero bytes, then MSF, all in BCD. */
                for (uint32_t i = 0; ok && ((i + 8) <= size); i += 8) {
                    const uint8_t *e = data + i;
                    ok = nrg_add_cue(nrg, e[0], e[1], e[2],
                                     (int32_t) MSFtoLBA(nrg_bcd(e[5]), nrg_bcd(e[6]),
                                                        nrg_bcd(e[7])) - 150);
                }
                break;
            case NRG_ID('C', 'U', 'E', 'X'):
                /* Mode, track and index in BCD, a zero byte, then a signed LBA. */
                for (uint32_t i = 0; ok && ((i + 8) <= size); i += 8) {
                    const uint8_t *e = data + i;
                    ok = nrg_add_cue(nrg, e[0], e[1], e[2], (int32_t) nrg_be32(e + 4));
                }
                break;
            case NRG_ID('D', 'A', 'O', 'I'):
                ok = nrg_parse_dao(nrg, data, size, 0);
                break;
            case NRG_ID('D', 'A', 'O', 'X'):
                ok = nrg_parse_dao(nrg, data, size, 1);
                break;
            case NRG_ID('T', 'I', 'N', 'F'):
                ok = nrg_parse_tao(nrg, data, size, 0);
                break;
            case NRG_ID('E', 'T', 'N', 'F'):
                ok = nrg_parse_tao(nrg, data, size, 1);
                break;
            case NRG_ID('E', 'T', 'N', '2'):
                ok = nrg_parse_tao(nrg, data, size, 2);
                break;
            case NRG_ID('S', 'I', 'N', 'F'):
                if ((size >= 4) && (nrg->sessions_num < NRG_MAX_TRACKS))
                    nrg->session_tracks[nrg->sessions_num++] = nrg_be32(data);
                break;
            case NRG_ID('T', 'O', 'C', 'T'):
                /* The first byte is the disc type: 00h CD-DA/CD-ROM, 10h CD-I, 20h CD-ROM XA. */
                if (size >= 1)
                    nrg->disc_type = data[0];
                break;
        }

        free(data);

        if (!ok)
            return 0;

        pos += 8ULL + size;
    }

    return 1;
}

/* Find the mode and form of a data track from its first sector. */
static void
nrg_detect_data_mode(track_t *ct, track_file_t *tf, const uint64_t pos)
{
    static const uint8_t sync[12] = { 0x00, 0xff, 0xff, 0xff, 0xff, 0xff,
                                      0xff, 0xff, 0xff, 0xff, 0xff, 0x00 };
    uint8_t              buf[2448];

    if (tf->read(tf, buf, pos, ct->sector_size) <= 0)
        return;

    if (ct->sector_size >= RAW_SECTOR_SIZE) {
        if (!memcmp(buf, sync, 12) && ((buf[15] == 1) || (buf[15] == 2))) {
            ct->mode = buf[15];
            ct->form = (ct->mode == 2) ? (((buf[18] & 0x20) >> 5) + 1) : 0;
        }
    } else if (ct->sector_size == 2336) {
        /* XA sectors start with the sub-header, which is stored twice. */
        if (!memcmp(buf, buf + 4, 4)) {
            ct->form  = ((buf[2] & 0x20) >> 5) + 1;
            ct->skip += 8;
        } else
            ct->form = 0;
    }
}

/* Fill in A0, A1 and A2 of a session from its tracks. */
static void
nrg_finish_session(cd_image_t *img, const int toc, const int disc_type)
{
    const track_t *ft    = &(img->tracks[toc + 3]);
    const track_t *lt    = ft;
    int            mode2 = 0;

    for (int i = toc + 3; (i < img->tracks_num) && (img->tracks[i].session == ft->session); i++) {
        lt     = &(img->tracks[i]);
        mode2 |= (lt->mode == 2);
    }

    for (int j = 0; j < 3; j++) {
        track_t *ct   = &(img->tracks[toc + j]);
        ct->attr      = lt->attr;
        ct->mode      = j ? lt->mode : ft->mode;
        ct->form      = j ? lt->form : ft->form;
        ct->max_index = 1;
    }

    img->tracks[toc].idx[1].start     = (ft->point * 60 * 75) +
                                        (((disc_type >= 0) ? disc_type : (mode2 ? 0x20 : 0x00)) * 75);
    img->tracks[toc + 1].idx[1].start = lt->point * 60 * 75;
    img->tracks[toc + 2].idx[1].start = image_track_end(lt);
}

/*
   Insert B0 and C0 after all but the last session: B0 gives the start of the
   next session's program area and the lead-out of the last session.
 */
static int
nrg_add_session_pointers(cd_image_t *img)
{
    const int      last_session = img->tracks[img->tracks_num - 1].session;
    const uint64_t lead_out     = image_track_end(&(img->tracks[img->tracks_num - 1]));

    for (int s = 1; s < last_session; s++) {
        int      at       = -1;
        uint64_t next_pos = 0;

        for (int j = 0; j < img->tracks_num; j++) {
            const track_t *jt = &(img->tracks[j]);
            if (jt->session != (s + 1))
                continue;
            if (at < 0)
                at = j;
            if ((jt->point >= 1) && (jt->point <= 99)) {
                next_pos = jt->idx[0].length ? jt->idx[0].start : jt->idx[1].start;
                break;
            }
        }

        if (at < 0)
            continue;

        const int count  = (s == 1) ? 2 : 1;
        track_t  *tracks = realloc(img->tracks, (img->tracks_num + count) * sizeof(track_t));

        if (tracks == NULL)
            return 0;

        img->tracks = tracks;
        memmove(&(img->tracks[at + count]), &(img->tracks[at]),
                (img->tracks_num - at) * sizeof(track_t));
        img->tracks_num += count;

        for (int j = 0; j < count; j++) {
            track_t *bt = &(img->tracks[at + j]);
            memset(bt, 0x00, sizeof(track_t));
            bt->session   = s;
            bt->point     = j ? 0xc0 : 0xb0;
            bt->attr      = 0x50;
            bt->max_index = 1;
            for (int k = 0; k < 3; k++)
                bt->idx[k].type = INDEX_SPECIAL;
        }

        track_t *b0      = &(img->tracks[at]);
        b0->extra[0]     = (next_pos / 75) / 60;
        b0->extra[1]     = (next_pos / 75) % 60;
        b0->extra[2]     = next_pos % 75;
        b0->extra[3]     = count;
        b0->idx[1].start = lead_out;

        if (count == 2)
            img->tracks[at + 1].idx[1].start = 0x5f * 75 * 60;
    }

    return 1;
}

static void
nrg_set_track_mode(track_t *ct, const uint32_t mode)
{
    switch (mode) {
        case NRG_AUDIO:
        case NRG_AUDIO_ALT:
        case NRG_AUDIO_SUB:
            ct->mode = 0;
            ct->form = 0;
            break;
        case NRG_DATA_M2F1:
            ct->mode = 2;
            ct->form = 1;
            break;
        case NRG_DATA_M2F2:
        case NRG_DATA_M2_RAW:
        case NRG_DATA_M2_RAWSUB:
            ct->mode = 2;
            ct->form = 0;
            break;
        default:
            ct->mode = 1;
            ct->form = 0;
            break;
    }
}

static track_t *
nrg_insert_track(cd_image_t *img, track_file_t *tf, const uint8_t session, const uint8_t point,
                 const nrg_track_t *nt, const int ctl, const uint64_t offset,
                 const int64_t first_lba, const int64_t index1, const int64_t sectors,
                 const int64_t *cue, const uint8_t *has_cue)
{
    int64_t   bounds[100];
    int       last  = 1;
    track_t  *ct    = image_insert_track(img, session, point);
    const int audio = nrg_mode_is_audio(nt->mode);

    ct->attr        = 0x10 | (((ctl >= 0) ? ctl : 0x00) & 0x0b) | (audio ? 0x00 : 0x04);
    ct->sector_size = nt->sector_size;
    ct->subch_type  = (nt->sector_size == 2448) ? 0x08 : 0x00;
    ct->skip        = offset;
    nrg_set_track_mode(ct, nt->mode);

    /*
       Index 0 is the pre-gap and index 1 the track start. Further indexes
       come from the cue sheet and are kept if they are in order and inside
       the track; each index runs up to the next one that is kept.
     */
    bounds[0] = first_lba;
    bounds[1] = index1;
    for (int j = 2; j < 100; j++) {
        bounds[j] = -1;
        if ((cue != NULL) && has_cue[j] && (cue[j] > bounds[last]) &&
            (cue[j] < (first_lba + sectors))) {
            bounds[j] = cue[j];
            last      = j;
        }
    }
    ct->max_index = last;

    for (int j = 0; j <= last; j++) {
        track_index_t *ci    = &(ct->idx[j]);
        const int64_t  start = bounds[j];
        int64_t        end   = first_lba + sectors;

        if ((j >= 2) && (start < 0))
            continue;

        for (int k = j + 1; k <= last; k++)
            if ((k < 2) || (bounds[k] >= 0)) {
                end = bounds[k];
                break;
            }

        if (end <= start)
            continue;

        ci->type        = INDEX_NORMAL;
        ci->file        = tf;
        ci->start       = start + 150;
        ci->length      = end - start;
        ci->file_start  = start - first_lba;
        ci->file_length = ci->length;
    }

    if (audio)
        img->has_audio = 1;
    else {
        img->has_data = 1;
        if (nt->sector_size != COOKED_SECTOR_SIZE)
            nrg_detect_data_mode(ct, tf, offset + (uint64_t) (index1 - first_lba) * nt->sector_size);
    }

    return ct;
}

static int
image_load_nrg(cd_image_t *img, const char *nrgfile)
{
    nrg_t        *nrg      = calloc(1, sizeof(nrg_t));
    track_file_t *tf       = NULL;
    FILE         *fp       = plat_fopen(nrgfile, "rb");
    int           error    = 0;
    int           ok;
    int           built    = 0;
    int           toc      = -1;
    int64_t       next_lba = 0;
    uint8_t       sess_of[NRG_MAX_TRACKS];

    if ((nrg == NULL) || (fp == NULL)) {
        if (fp != NULL)
            fclose(fp);
        free(nrg);
        return 0;
    }

    nrg->disc_type = -1;
    ok             = nrg_parse_chunks(nrg, fp);
    fclose(fp);

    if (ok && (nrg->tracks_num > 0))
        tf = bin_init(0, nrgfile, &error);

    ok = ok && (tf != NULL);

    /*
       Session boundaries come from SINF. Without one, or with only one (which
       MagicISO writes for discs with more than 15 tracks), all tracks are in
       the first session. Tracks beyond the last SINF go to the last session.
     */
    if (ok) {
        int session = 1;
        int sinf    = 0;
        int left    = (nrg->sessions_num > 1) ? (int) nrg->session_tracks[0] : nrg->tracks_num;

        for (int i = 0; i < nrg->tracks_num; i++) {
            if (left <= 0) {
                while (((sinf + 1) < nrg->sessions_num) && (left <= 0))
                    left = nrg->session_tracks[++sinf];
                if ((left > 0) && (i > 0))
                    session++;
                else
                    left = nrg->tracks_num;
            }
            sess_of[i] = session;
            left--;
        }
    }

    img->tracks_num = 0;
    img->tracks     = NULL;

    for (int i = 0; ok && (i < nrg->tracks_num); i++) {
        const nrg_track_t *nt         = &(nrg->tracks[i]);
        const uint8_t      session    = sess_of[i];
        const int          sess_first = (i == 0) || (sess_of[i - 1] != session);
        const int          seq        = i + 1;
        const uint64_t     ss         = nt->sector_size;
        int64_t            cue[100];
        uint8_t            has_cue[100] = { 0 };
        int                ctl        = -1;
        uint64_t           offset     = nt->offset;
        uint64_t           length     = nt->length;
        int64_t            first_lba;
        int64_t            index1;

        for (int j = 0; j < nrg->cues_num; j++) {
            const nrg_cue_t *c = &(nrg->cues[j]);
            if ((c->track == seq) && (c->index <= 99)) {
                cue[c->index]     = c->lba;
                has_cue[c->index] = 1;
                ctl               = c->ctl_adr >> 4;
            }
        }

        /*
           Where the track would start without a cue sheet: right after the
           previous one, or after the lead-out and lead-in for a new session.
         */
        if (sess_first && (session > 1))
            next_lba += ((session == 2) ? 6750 : 2250) + 4500;

        if (!nt->tao) {
            const int64_t pregap = nt->pregap / ss;

            if (has_cue[1])
                index1 = cue[1];
            else
                index1 = ((session == 1) && sess_first) ? 0 : (next_lba + pregap);
            first_lba = index1 - pregap;
        } else if (has_cue[1]) {
            index1    = cue[1];
            first_lba = has_cue[0] ? cue[0] : index1;
        } else if (sess_first) {
            /* Nero writes 150 sectors of pre-gap before the first track of a session. */
            const uint64_t pregap = MIN(150ULL, offset / ss);

            index1     = nt->start_lba;
            first_lba  = index1 - (int64_t) pregap;
            offset    -= pregap * ss;
            length    += pregap * ss;
        } else {
            first_lba = nt->start_lba;
            index1    = first_lba + 150;
        }

        /* Only keep as much of a pre-gap before LBA 0 as fits before the disc starts. */
        if (first_lba < -150) {
            const uint64_t skip = (uint64_t) (-150 - first_lba) * ss;
            if (skip >= length)
                break;
            offset   += skip;
            length   -= skip;
            first_lba = -150;
        }

        /* Hidden track: let the first track start at LBA 0. */
        if ((seq == 1) && (first_lba > 0) && (offset >= ((uint64_t) first_lba * ss))) {
            offset   -= (uint64_t) first_lba * ss;
            length   += (uint64_t) first_lba * ss;
            first_lba = 0;
        }

        /* The track data has to be before the chunks. */
        if (offset >= nrg->data_end)
            break;
        if ((offset + length) > nrg->data_end)
            length = nrg->data_end - offset;

        const int64_t sectors = length / ss;

        if (index1 < first_lba)
            index1 = first_lba;
        if ((sectors <= 0) || (index1 >= (first_lba + sectors)) || (index1 < 0))
            break;

        if (sess_first) {
            if (toc >= 0)
                nrg_finish_session(img, toc, nrg->disc_type);
            toc = img->tracks_num;
            for (int j = 0; j < 3; j++)
                image_insert_track(img, session, 0xa0 + j);
        }

        nrg_insert_track(img, tf, session, seq, nt, ctl, offset, first_lba, index1, sectors,
                         cue, has_cue);

        next_lba = first_lba + sectors;
        built++;
    }

    /*
       MagicISO writes DVD images with a single track whose offsets point past
       the data: the track then covers everything after the 150 sectors of
       pre-gap up to the chunks.
     */
    if (ok && !built && (nrg->tracks_num == 1) &&
        !(nrg->data_end % nrg->tracks[0].sector_size) &&
        ((nrg->data_end / nrg->tracks[0].sector_size) > 150)) {
        const nrg_track_t *nt = &(nrg->tracks[0]);

        img->tracks_num = 0;
        toc             = 0;
        for (int j = 0; j < 3; j++)
            image_insert_track(img, 1, 0xa0 + j);
        nrg_insert_track(img, tf, 1, 1, nt, -1, 150ULL * nt->sector_size, 0, 0,
                         (nrg->data_end / nt->sector_size) - 150, NULL, NULL);
        built = 1;
    }

    if (ok && built) {
        nrg_finish_session(img, toc, nrg->disc_type);
        ok = nrg_add_session_pointers(img);

        /* Media catalog number, if the DAO chunk has one. */
        if (strspn((const char *) nrg->upc, "0123456789") >= 13)
            memcpy(img->mcn, nrg->upc, 13);
    }

    free(nrg->cues);
    free(nrg);

    if (!ok || !built) {
        free(img->tracks);
        img->tracks     = NULL;
        img->tracks_num = 0;
        if (tf != NULL)
            tf->close(tf);
        return 0;
    }

    return 1 + !img->has_audio;
}

#ifndef IS_TEST
static int
image_load_ccd(cd_image_t *img, const char *ccdfile)
{
    track_file_t     *tf               = NULL;
    raw_track_info_t *rtis             = NULL;
    raw_track_info_t *rtis_sorted      = NULL;
    char             *img_path         = strdup(ccdfile);
    int               error            = 0;

    img_path[strlen(img_path) - 1] = 'g';
    img_path[strlen(img_path) - 2] = 'm';
    img_path[strlen(img_path) - 3] = 'i';
    tf                             = bin_init(0, img_path, &error);
    if (error) {
        img_path[strlen(img_path) - 1] = 'G';
        img_path[strlen(img_path) - 2] = 'M';
        img_path[strlen(img_path) - 3] = 'I';
        tf                             = bin_init(0, img_path, &error);
    }

    if (error) {
        free(img_path);
        return 0;
    }

    img_path[strlen(img_path) - 1] = 'b';
    img_path[strlen(img_path) - 2] = 'u';
    img_path[strlen(img_path) - 3] = 's';
    img->subs_file                 = plat_fopen(img_path, "rb");
    if (!img->subs_file) {
        img_path[strlen(img_path) - 1] = 'B';
        img_path[strlen(img_path) - 2] = 'U';
        img_path[strlen(img_path) - 3] = 'S';
        img->subs_file                 = plat_fopen(img_path, "rb");
    }

    uint64_t length = bin_get_length(tf);
    fseeko64(tf->fp, 0, SEEK_SET);
    uint64_t length_sect = length / (uint64_t) 2352;

    if (img->subs_file) {
        fseek(img->subs_file, 0, SEEK_END);
        long sub_size = ftell(img->subs_file) / 96;
        fseek(img->subs_file, 0, SEEK_SET);
        if (!sub_size) {
            fclose(img->subs_file);
            img->subs_file = NULL;
        }
    }

    ini_t ccd_ini = ini_read(ccdfile);
    if (ccd_ini) {
        img->data_tracks_scrambled = !!ini_get_uint(ccd_ini, "CloneCD", "DataTracksScrambled", 0);
        ini_section_t sec          = ini_find_section(ccd_ini, "Disc");
        if (sec) {
            uint32_t toc_entries = ini_section_get_uint(sec, "TocEntries", 0);
            rtis                 = calloc(sizeof(raw_track_info_t), toc_entries);
            rtis_sorted          = calloc(sizeof(raw_track_info_t), toc_entries); // for length calculation.
            // We just parse the TOC entries here to generate a full TOC.

            for (uint32_t i = 0; i < toc_entries; i++) {
                char sec_name[256] = { 0 };
                snprintf(sec_name, sizeof(sec_name) - 1, "Entry %d", i);
                sec = ini_find_section(ccd_ini, sec_name);
                if (sec) {
                    raw_track_info_t *rti = rtis + i;
                    rti->session          = ini_section_get_uint(sec, "Session", 1);

                    rti->adr_ctl = ini_section_get_uint(sec, "ADR", 1) << 4;
                    rti->adr_ctl |= ini_section_get_uint(sec, "Control", 1) & 0xf;

                    rti->tno   = 0;
                    rti->point = ini_section_get_uint(sec, "Point", 0);
                    rti->m     = ini_section_get_uint(sec, "AMin", 0);
                    rti->s     = ini_section_get_uint(sec, "ASec", 0);
                    rti->f     = ini_section_get_uint(sec, "AFrame", 0);
                    rti->zero  = ini_section_get_uint(sec, "Zero", 0);
                    rti->pm    = ini_section_get_uint(sec, "PMin", 0);
                    rti->ps    = ini_section_get_uint(sec, "PSec", 0);
                    rti->pf    = ini_section_get_uint(sec, "PFrame", 0);
                }
            }

            memcpy(rtis_sorted, rtis, (uint64_t) toc_entries * sizeof(raw_track_info_t));
            for (uint32_t i = 0; i < toc_entries; i++) {
                if ((rtis_sorted[i].adr_ctl >> 4) == 0x5)
                    // Make sure these appear last.
                    rtis_sorted[i].point |= 0xF0;
                else if ((rtis_sorted[i].adr_ctl >> 4) == 0x1)
                    img->has_data |= !!(rtis_sorted[i].adr_ctl & 0x04);
            }
            qsort(rtis_sorted, toc_entries, sizeof(raw_track_info_t), compare_points);

            // Step 1: Insert all CloneCD tracks.
            for (uint32_t i = 0; i < toc_entries; i++) {
                image_insert_track(img, rtis[i].session, rtis[i].point);
                track_t *current_track = &img->tracks[img->tracks_num - 1];
                bool     special_track = (rtis[i].point > 99) || ((rtis[i].adr_ctl >> 4) == 0x5);
                char sect_name[256] = { };

                current_track->attr        = rtis[i].adr_ctl;
                current_track->tno         = 0;
                current_track->extra[0]    = rtis[i].m;
                current_track->extra[1]    = rtis[i].s;
                current_track->extra[2]    = rtis[i].f;
                current_track->extra[3]    = rtis[i].zero;
                current_track->sector_size = RAW_SECTOR_SIZE;
                current_track->mode        = (!special_track && !(rtis[i].adr_ctl & 0x4)) ? 0 : 1;
                current_track->form        = 1;
                current_track->subch_type  = 0x00;
                current_track->skip        = 0x00;
                current_track->max_index   = 1;

                img->has_audio = img->has_audio || (!special_track && !(rtis[i].adr_ctl & 0x4));
                img->has_data  = img->has_data || (!special_track && (rtis[i].adr_ctl & 0x4));

                current_track->idx[0].file        = NULL;
                current_track->idx[0].file_length = 0;
                current_track->idx[0].file_start  = 0;
                current_track->idx[0].skip        = 0;
                current_track->idx[0].length      = 0;
                current_track->idx[0].start       = 0;
                current_track->idx[0].type        = INDEX_NONE;

                current_track->idx[1].file        = tf;
                current_track->idx[1].file_length = 0;
                current_track->idx[1].file_start  = (special_track ? 0 : (MSFtoLBA(rtis[i].pm, rtis[i].ps, rtis[i].pf) - 150));
                current_track->idx[1].skip        = 0;
                current_track->idx[1].length      = 0;
                current_track->idx[1].start       = MSFtoLBA(rtis[i].pm, rtis[i].ps, rtis[i].pf);
                current_track->idx[1].type        = special_track ? INDEX_SPECIAL : INDEX_NORMAL;

                snprintf(sect_name, sizeof(sect_name) - 1, "TRACK %d", current_track->point);

                ini_section_t section = ini_find_section(ccd_ini, sect_name);

                if (section) {
                    if (ini_has_entry(section, "INDEX 0")) {
                        uint64_t lba_idx0                 = ini_section_get_uint(section, "INDEX 0", 0);
                        current_track->idx[0].file        = tf;
                        current_track->idx[0].start       = lba_idx0 + 150;
                        current_track->idx[0].file_start  = lba_idx0;
                        current_track->idx[0].file_length = current_track->idx[0].length = ABS((int64_t)(current_track->idx[1].start - current_track->idx[0].start));
                        current_track->idx[0].type        = INDEX_NORMAL;
                    }
                }
            }

            // Step 2: Calculate track lengths.
            for (uint32_t i = 0; i < toc_entries; i++) {
                if (rtis_sorted[i].point > 99)
                    break;
                uint64_t track_length = 0;
                if ((i + 1 >= toc_entries) || rtis_sorted[i + 1].point > 99) {
                    /* The file starts at the first track's position minus the 2-second offset. */
                    track_length = length_sect - (MSFtoLBA(rtis_sorted[i].pm, rtis_sorted[i].ps, rtis_sorted[i].pf) - 150);
                } else {
                    track_length = MSFtoLBA(rtis_sorted[i + 1].pm, rtis_sorted[i + 1].ps, rtis_sorted[i + 1].pf) - MSFtoLBA(rtis_sorted[i].pm, rtis_sorted[i].ps, rtis_sorted[i].pf);
                }
                track_t *target_track = NULL;
                for (int j = 0; j < img->tracks_num; j++) {
                    target_track = &img->tracks[j];
                    if (target_track->point == rtis_sorted[i].point) {
                        target_track->idx[1].length = target_track->idx[1].file_length = track_length;
                        break;
                    }
                }
            }

            // Step 3: Generate pregap indices.
            for (int i = 1;; i++) {
                int session_found = 0;
                for (int j = 0; j < img->tracks_num; j++) {
                    if (img->tracks[j].session == i && img->tracks[j].point < 99) {
                        session_found         = 1;
                        if (img->tracks[j].idx[0].file)
                            break;
                        img->tracks[j].idx[0] = img->tracks[j].idx[1];

                        img->tracks[j].idx[0].start -= 150;
                        img->tracks[j].idx[0].length = 150;
                        if (j == 1) {
                            img->tracks[j].idx[0].file        = NULL;
                            img->tracks[j].idx[0].file_length = 0;
                            img->tracks[j].idx[0].file_start  = 0;
                            img->tracks[j].idx[0].type        = INDEX_ZERO;
                        } else {
                            img->tracks[j].idx[0].file_length = img->tracks[j].idx[0].length;
                            img->tracks[j].idx[0].file_start -= img->tracks[j].idx[0].start - 150;

                            // Reduce the track length of the preceding session track.
                            uint8_t prev_point = img->tracks[j].point - 1;
                            for (int k = 0; k < img->tracks_num; k++) {
                                if (img->tracks[k].point == prev_point) {
                                    img->tracks[k].idx[1].file_length -= 150;
                                    img->tracks[k].idx[1].length -= 150;
                                    break;
                                }
                            }
                        }
                        break;
                    }
                }
                if (!session_found)
                    break;
            }
            free(rtis);
            free(rtis_sorted);
        }
        ini_close(ccd_ini);
        free(img_path);
        img_path = NULL;
        if (img->tracks_num > 0)
            return 1;
    }
    if (img->subs_file != NULL) {
        fclose(img->subs_file);
        img->subs_file = NULL;
    }
    if (tf != NULL)
        tf->close(tf);
    free(img_path);
    return 0;
}
#endif

typedef struct toc_track_t {
    char     filename[MAX_FILENAME_LENGTH];
    char     file_type[9];
    char     cue_type[16];
    uint64_t offset;
    uint64_t start;
    uint64_t pregap;
    uint8_t  flags;
} toc_track_t;

static int image_load_cue_fp(cd_image_t *img, const char *cuefile, FILE *fp);

/* Convert a cdrdao length or position to frames.  MM:SS:FF is already in
   frames; a bare number counts units of unit_size bytes (4-byte samples for
   audio positions, single bytes for DATAFILE lengths). */
static uint64_t
image_toc_get_frame(char **line, const uint32_t unit_size, const uint32_t sector_size)
{
    char value[64] = { 0 };
    unsigned int m, s, f;
    uint64_t count;

    if (!image_cue_get_buffer(value, sizeof(value), line, 0))
        return 0;
    if (sscanf(value, "%u:%u:%u", &m, &s, &f) == 3)
        return ((uint64_t) m * 60 + s) * 75 + f;
    if (sscanf(value, "%" SCNu64, &count) == 1)
        return sector_size ? (count * unit_size) / sector_size : 0;
    return 0;
}

/* Parse the arguments after the file name of a TOC file directive:
       DATAFILE "file" [#byte-offset] [length]
       FILE|AUDIOFILE "file" [#byte-offset] start [length]
   and return the position of the track's first sector in the file. The
   length is not needed, the CUE loader ends each track at the next index in
   the same file or at the end of the file. */
static int
image_toc_get_file_start(char **line, const int is_data, const uint32_t sector_size,
                         uint64_t *start)
{
    char     value[64] = { 0 };
    char    *next      = *line;
    uint64_t offset    = 0;
    uint64_t bytes;
    char     extra;

    *start = 0;
    if (image_cue_get_buffer(value, sizeof(value), &next, 0) && (value[0] == '#')) {
        /* The CUE model addresses files in whole sectors, a byte offset
           that splits a sector cannot be represented. */
        if ((sscanf(value + 1, "%" SCNu64 "%c", &bytes, &extra) != 1) ||
            (sector_size == 0) || (bytes % sector_size))
            return 0;
        offset = bytes / sector_size;
        *line  = next;
    }
    /* A DATAFILE's only positional argument is its length. */
    if (!is_data)
        *start = image_toc_get_frame(line, 4, 2352);
    *start += offset;
    return 1;
}

/* Read the cdrdao TOC format and feed its normalized layout to the CUE
   loader.  Both formats describe the same track/index model, but put FILE
   directives on opposite sides of TRACK directives. */
static int
image_load_toc(cd_image_t *img, const char *tocfile)
{
    FILE        *in = plat_fopen(tocfile, "r");
    FILE        *cue = NULL;
    toc_track_t  tracks[99] = { 0 };
    toc_track_t *track = NULL;
    char         buf[MAX_LINE_LENGTH];
    int          tracks_num = 0;
    int          success = 1;

    if (in == NULL)
        return 0;

    while (success && fgets(buf, sizeof(buf), in) != NULL) {
        char *comment = strstr(buf, "//");
        char *line = buf;
        char *command;
        char *type;
        if (comment != NULL)
            *comment = '\0';
        /* The tokenizer only splits on blanks, keep line ends out of the
           last argument. */
        buf[strcspn(buf, "\r\n")] = '\0';
        if (!image_cue_get_keyword(&command, &line)) {
            success = 0;
            break;
        }
        if (!strcmp(command, "TRACK")) {
            if (tracks_num == 99 || !image_cue_get_keyword(&type, &line)) {
                success = 0;
                break;
            }
            track = &tracks[tracks_num++];
            strcpy(track->file_type, "BINARY");
            if (!strcmp(type, "AUDIO"))
                strcpy(track->cue_type, "AUDIO");
            else if (!strcmp(type, "MODE1") || !strcmp(type, "MODE1_RAW")) {
                strcpy(track->cue_type, !strcmp(type, "MODE1") ? "MODE1/2048" : "MODE1/2352");
                img->has_data |= 1;
            } else if (!strcmp(type, "MODE2") || !strcmp(type, "MODE2_FORM_MIX") ||
                     !strcmp(type, "MODE2_RAW")) {
                strcpy(track->cue_type, !strcmp(type, "MODE2_RAW") ? "MODE2/2352" : "MODE2/2336");
                img->has_data |= 1;
            } else if (!strcmp(type, "MODE2_FORM1")) {
                strcpy(track->cue_type, "MODE2/2048");
                img->has_data |= 1;
            } else if (!strcmp(type, "MODE2_FORM2")) {
                strcpy(track->cue_type, "MODE2/2324");
                img->has_data |= 1;
            } else
                success = 0;
        } else if (!strcmp(command, "FILE") || !strcmp(command, "DATAFILE") ||
                   !strcmp(command, "AUDIOFILE")) {
            if (track == NULL || !image_cue_get_buffer(track->filename, sizeof(track->filename), &line, 0)) {
                success = 0;
                break;
            }
            if (!strcmp(command, "AUDIOFILE"))
                strcpy(track->file_type, "WAVE");
            uint32_t sector_size = !strcmp(track->cue_type, "AUDIO") ? 2352 :
                                   (strrchr(track->cue_type, '/') ? atoi(strrchr(track->cue_type, '/') + 1) : 2352);
            if (!image_toc_get_file_start(&line, !strcmp(command, "DATAFILE"), sector_size,
                                          &track->offset)) {
                success = 0;
                break;
            }
        } else if (!strcmp(command, "START")) {
            if (track != NULL)
                track->start = image_toc_get_frame(&line, 4, 2352);
        } else if (!strcmp(command, "PREGAP") || !strcmp(command, "SILENCE") ||
                   !strcmp(command, "ZERO")) {
            if (track != NULL)
                track->pregap += image_toc_get_frame(&line, 4, 2352);
        } else if (!strcmp(command, "COPY")) {
            if (track != NULL)
                track->flags |= 1;
        } else if (!strcmp(command, "PRE_EMPHASIS")) {
            if (track != NULL)
                track->flags |= 2;
        } else if (!strcmp(command, "FOUR_CHANNEL_AUDIO")) {
            if (track != NULL)
                track->flags |= 4;
        }
        /* Disc type, CD-TEXT, catalog, ISRC and negative flags do not alter
           the sector layout and are intentionally ignored. */
    }
    fclose(in);

    if (!success || tracks_num == 0)
        return 0;
    cue = tmpfile();
    if (cue == NULL)
        return 0;

    char previous_file[MAX_FILENAME_LENGTH] = { 0 };
    for (int i = 0; i < tracks_num; i++) {
        track = &tracks[i];
        if (!track->filename[0]) {
            success = 0;
            break;
        }
        if (strcmp(previous_file, track->filename)) {
            fprintf(cue, "FILE \"%s\" %s\n", track->filename, track->file_type);
            memcpy(previous_file, track->filename, sizeof(previous_file));
        }
        fprintf(cue, "  TRACK %02d %s\n", i + 1, track->cue_type);
        if (track->flags) {
            fprintf(cue, "    FLAGS %s%s%s\n", (track->flags & 1) ? "DCP" : "",
                    (track->flags & 2) ? "PRE" : "", (track->flags & 4) ? "4CH" : "");
        }
        if (track->pregap)
            fprintf(cue, "    PREGAP %02" PRIu64 ":%02" PRIu64 ":%02" PRIu64 "\n",
                    track->pregap / 4500, (track->pregap / 75) % 60, track->pregap % 75);
        if (track->start) {
            fprintf(cue, "    INDEX 00 %02" PRIu64 ":%02" PRIu64 ":%02" PRIu64 "\n",
                    track->offset / 4500, (track->offset / 75) % 60, track->offset % 75);
        }
        const uint64_t index = track->offset + track->start;
        fprintf(cue, "    INDEX 01 %02" PRIu64 ":%02" PRIu64 ":%02" PRIu64 "\n",
                index / 4500, (index / 75) % 60, index % 75);
    }
    rewind(cue);
    const int ret = success ? image_load_cue_fp(img, tocfile, cue) : 0;
    fclose(cue);
    return ret;
}

static int
image_load_cue_fp(cd_image_t *img, const char *cuefile, FILE *fp)
{
    track_t       *ct                            = NULL;
    track_index_t *ci                            = NULL;
    track_file_t  *tf                            = NULL;
    uint64_t       frame                         = 0ULL;
    uint64_t       last                          = 0ULL;
    uint8_t        session                       = 1;
    int            last_t                        = -1;
    int            is_viso                       = 0;
    int            lo_cmd                        = 0;
    int            lead[3]                       = { 0 };
    int            error;
    char           pathname[MAX_FILENAME_LENGTH];
    char           buf[MAX_LINE_LENGTH];
    char          *line;
    char          *command;
    char          *type;
    char           temp;

    img->tracks     = NULL;
    img->tracks_num = 0;

    /* Get a copy of the filename into pathname, we need it later. */
    memset(pathname, 0, MAX_FILENAME_LENGTH * sizeof(char));
    path_get_dirname(pathname, cuefile);

    /* Skip the UTF-8 BOM, if any. */
    int bom = (fread(buf, 1, 3, fp) >= 3) &&
              ((uint8_t) buf[0] == 0xef) && ((uint8_t) buf[1] == 0xbb) && ((uint8_t) buf[2] == 0xbf);
    if (!bom)
        rewind(fp);

    int            success = 0;

    /*
       Pass 1 - loading the Cue sheet.
     */
    image_log(img->log, "Pass 1 (loading the Cue sheet)...\n");
    img->tracks_num = 0;

    for (int i = 0; i < 3; i++) {
        lead[i] = img->tracks_num;
        (void) image_insert_track(img, session, 0xa0 + i);
    }

    while (1) {
        line = buf;

        /* Read a line from the cuesheet file. */
        if (feof(fp) || (fgets(buf, sizeof(buf), fp) == NULL) || ferror(fp))
            break;

        /* Do two iterations to make sure to nuke even if it's \r\n or \n\r,
           but do checks to make sure we're not nuking other bytes. */
        for (uint8_t i = 0; i < 2; i++) {
            if (strlen(buf) > 0) {
                if (buf[strlen(buf) - 1] == '\n')
                    buf[strlen(buf) - 1] = '\0';
                /* nuke trailing newline */
                else if (buf[strlen(buf) - 1] == '\r')
                    buf[strlen(buf) - 1] = '\0';
                /* nuke trailing newline */
            }
        }
        image_log(img->log, "    [LINE    ] \"%s\"\n", line);

        (void) image_cue_get_keyword(&command, &line);

        if (!strcmp(command, "FILE")) {
            /* The file for the track. */
            char filename[MAX_FILENAME_LENGTH];
            char ansi[MAX_FILENAME_LENGTH];

            tf = NULL;

            memset(ansi, 0, MAX_FILENAME_LENGTH * sizeof(char));
            memset(filename, 0, MAX_FILENAME_LENGTH * sizeof(char));

            success = image_cue_get_buffer(ansi, sizeof(ansi), &line, 0);
            if (!success)
                break;
            success = image_cue_get_keyword(&type, &line);
            if (!success)
                break;

            error    = 1;
            is_viso  = 0;

            if (!strcmp(type, "BINARY") || !strcmp(type, "MOTOROLA")) {
                if (!path_abs(ansi))
                    path_append_filename(filename, pathname, ansi);
                else
                    strcpy(filename, ansi);

                tf = index_file_init(img->dev->id, filename, &error, &is_viso);
                
                if (tf)
                    tf->motorola = !strcmp(type, "MOTOROLA");
            } else if (!strcmp(type, "WAVE") || !strcmp(type, "AIFF") ||
                       !strcmp(type, "MP3")) {
                if (!path_abs(ansi))
                    path_append_filename(filename, pathname, ansi);
                else
                    strcpy(filename, ansi);
                tf = audio_init(img->dev->id, filename, bom, &error);
            }
            if (error) {
                if (tf != NULL) {
                    tf->close(tf);
                    tf = NULL;
                }
                success = 0;
            } else if (is_viso)
                success = 3;

#ifdef ENABLE_IMAGE_LOG
            if (!success)
                image_log(img->log, "    [FILE    ] Unable to open file \"%s\" "
                          "specified in cue sheet\n", filename);
#endif
        } else if (!strcmp(command, "TRACK")) {
            int t            = image_cue_get_number(&line);
            success          = image_cue_get_keyword(&type, &line);

            if (!success)
                break;

            if (last_t != -1) {
                /*
                   Important: This has to be done like this because pointers
                              change due to realloc.
                 */
                ct = &(img->tracks[img->tracks_num - 1]);

                for (int i = ct->max_index; i >= 0; i--) {
                    if (ct->idx[i].file == NULL)
                        ct->idx[i].file = tf;
                    else
                        break;
                }
            } else if ((t == 0) && (line[strlen(line) - 2] == ' ') &&
                       (line[strlen(line) - 1] == '0'))
                t = 1;

            last_t           = t;
            ct               = image_insert_track(img, session, t);

            for (int i = 2; i >= 0; i--)
                ct->idx[i].type = INDEX_NONE;

            ct->form         = 0;
            ct->mode         = 0;

            if (!strcmp(type, "AUDIO")) {
                ct->sector_size = RAW_SECTOR_SIZE;
                ct->attr        = AUDIO_TRACK;
            } else if (!memcmp(type, "MODE", 4)) {
                uint32_t mode;
                ct->attr        = DATA_TRACK;
                sscanf(type, "MODE%" PRIu32 "/%" PRIu32,
                       &mode, &(ct->sector_size));
                ct->mode = mode;
                if (ct->mode == 2)  switch(ct->sector_size) {
                    default:
                        break;
                    case 2324: case 2328:
                        ct->form = 2;
                        break;
                    case 2048: case 2332: case 2336: case 2352: case 2368: case 2448:
                        ct->form = 1;
                        break;
                }
                if (((ct->sector_size == 2336) || (ct->sector_size == 2332)) && (ct->mode == 2) && (ct->form == 1))
                    ct->skip        = 8;
                img->has_data |= 1;
            } else if (!memcmp(type, "CD", 2)) {
                ct->attr        = DATA_TRACK;
                ct->mode        = 2;
                sscanf(type, "CD%c/%i", &temp, &(ct->sector_size));
            } else
                success = 0;

            if (success) {
                image_set_track_subch_type(ct);

                last = ct->sector_size;

                image_log(img->log, "    [TRACK   ] %02X/%02X, ATTR %02X, MODE %02X/%02X,\n",
                          ct->session,
                          ct->point,
                          ct->attr,
                          ct->mode, ct->form);
                image_log(img->log, "               %i\n",
                          ct->sector_size);
            }
#ifdef ENABLE_IMAGE_LOG
            else
                image_log(img->log, "    [TRACK   ] Unable to initialize track %02X "
                          "specified in Cue sheet\n", t);
#endif
        } else if (!strcmp(command, "INDEX")) {
            int t            = image_cue_get_number(&line);
            ci               = &(ct->idx[t]);

            if (t > ct->max_index)
                ct->max_index    = t;

            ci->type         = INDEX_NORMAL;
            ci->file         = tf;
            success          = image_cue_get_frame(&frame, &line);
            ci->file_start   = frame;

            image_log(img->log, "    [INDEX   ] %02X (%8s): Initialization %s\n",
                      t, cit[ci->type + 2], success ? "successful" : "failed");
        } else if (!strcmp(command, "PREGAP")) {
            ci               = &(ct->idx[0]);

            ci->type         = INDEX_ZERO;
            ci->file         = tf;
            success          = image_cue_get_frame(&frame, &line);
            ci->length       = frame;

            image_log(img->log, "    [INDEX   ] 00 (%8s): Initialization %s\n",
                      cit[ci->type + 2], success ? "successful" : "failed");
        } else if (!strcmp(command, "PAUSE") || !strcmp(command, "ZERO")) {
            ci               = &(ct->idx[1]);

            ci->type         = INDEX_ZERO;
            ci->file         = tf;
            success          = image_cue_get_frame(&frame, &line);
            ci->length       = frame;

            image_log(img->log, "    [INDEX   ] 01 (%8s): Initialization %s\n",
                      cit[ci->type + 2], success ? "successful" : "failed");
        } else if (!strcmp(command, "POSTGAP")) {
            ci               = &(ct->idx[2]);

            ci->type         = INDEX_ZERO;
            ci->file         = tf;
            success          = image_cue_get_frame(&frame, &line);
            ci->length       = frame;

            image_log(img->log, "    [INDEX   ] 02 (%8s): Initialization %s\n",
                      cit[ci->type + 2], success ? "successful" : "failed");
        } else if (!strcmp(command, "FLAGS")) {
            success = image_cue_get_flags(ct, &line);

            image_log(img->log, "    [FLAGS   ] Initialization %s\n",
                      success ? "successful" : "failed");
        } else if (!strcmp(command, "REM")) {
            success = 1;
            char *space = strstr(line, " ");
            if (space != NULL) {
                space++;
                if (space < (line + strlen(line))) {
                    (void) image_cue_get_keyword(&command, &space);
                    if (!strcmp(command, "LEAD-OUT")) {
                        lo_cmd               = 1;
                        ct                   = &(img->tracks[lead[2]]);
                        /*
                           Mark it this way so file pointers on it are not
                           going to be adjusted.
                         */
                        last_t               = -1;
                        ct->sector_size      = last;
                        ci                   = &(ct->idx[1]);
                        ci->type             = INDEX_NORMAL;
                        ci->file             = tf;
                        success              = image_cue_get_frame(&frame, &space);
                        ci->file_start       = frame;

                        image_log(img->log, "    [LEAD-OUT] Initialization %s\n",
                                  success ? "successful" : "failed");
                    } else if (!strcmp(command, "SESSION")) {
                        session              = image_cue_get_number(&space);

                        if (session > 1) {
                            if (!lo_cmd) {
                                ct                   = &(img->tracks[lead[2]]);
                                /*
                                   Mark it this way so file pointers on it are not
                                   going to be adjusted.
                                 */
                                last_t               = -1;
                                ct->sector_size      = last;
                                ci                   = &(ct->idx[1]);
                                ci->type             = INDEX_ZERO;
                                ci->file             = tf;
                                ci->file_start       = 0;
                                ci->file_length      = 0;
                                ci->length           = (2 * 60 * 75) + (30 * 75);

                                image_log(img->log, "    [LEAD-OUT] Initialization successful\n");
                            }

                            ct = image_insert_track(img, session - 1, 0xb0);
                            /*
                               Mark it this way so file pointers on it are not
                               going to be adjusted.
                             */
                            last_t               = -1;
                            ci                   = &(ct->idx[1]);
                            ci->start            = (0x40 * 60 * 75) + (0x02 * 75);

                            if (session == 2) {
                                ct->extra[3]         = 0x02;

                                /*
                                   00:00:00 on Wembley, C0:00:00 in the spec.
                                   And what's in PMSF?
                                 */
                                ct = image_insert_track(img, session - 1, 0xc0);
                                /*
                                   Mark it this way so file pointers on it are not
                                   going to be adjusted.
                                 */
                                last_t               = -1;
                                ci                   = &(ct->idx[1]);
                                /* Queen - Live at Wembley '86 CD 1. */
                                ci->start            = (0x5f * 75 * 60);
                                /* Optimum recording power. */
                                ct->extra[0]         = 0x00;
                            } else
                                ct->extra[3]         = 0x01;

                            for (int i = 0; i < 3; i++) {
                                lead[i] = img->tracks_num;
                                (void) image_insert_track(img, session, 0xa0 + i);
                            }
                        }

                        lo_cmd               = 0;

                        image_log(img->log, "    [SESSION ] Initialization successful\n");
                    } else if (!strcmp(command, "TAOGAP")) {
                        ci               = &(ct->idx[2]);

                        ci->type         = INDEX_ZERO;
                        ci->file         = tf;
                        success          = image_cue_get_frame(&frame, &line);
                        ci->length        = frame;

                        image_log(img->log, "    [INDEX   ] 02 (%8s): Initialization %s\n",
                                  cit[ci->type + 2], success ? "successful" : "failed");
                    }
                }
            }
        } else if (!strcmp(command, "CATALOG")) {
            char catalog[MAX_LINE_LENGTH];

            success = image_cue_get_buffer(catalog, sizeof(catalog), &line, 0);
            if (!success || (strlen(catalog) != 13) ||
                (strspn(catalog, "0123456789") != 13)) {
                success = 0;
                break;
            }
            memcpy(img->mcn, catalog, 14);
        } else if (!strcmp(command, "CDTEXTFILE") ||
                   !strcmp(command, "ISRC") || !strcmp(command, "PERFORMER") ||
                   !strcmp(command, "SONGWRITER") || !strcmp(command, "TITLE") ||
                   !strcmp(command, "COMPOSER") || !strcmp(command, "")) {
            /* Ignored commands. */
            image_log(img->log, "    [CUE   ] Ignored command \"%s\" in Cue sheet\n",
                      command);
            success = 1;
        } else {
            image_log(img->log, "    [CUE   ] Unsupported command \"%s\" in Cue sheet\n",
                      command);
            success = 0;
        }

        if (!success)
            break;
    }

    if (success && (ct != NULL))  for (int i = ct->max_index; i >= 0; i--) {
        if (ct->idx[i].file == NULL)
            ct->idx[i].file = tf;
        else
            break;
    }

    tf = NULL;

    if (success)
        image_process(img);
#ifndef IS_TEST
    else
#ifdef ENABLE_IMAGE_LOG
        log_warning(img->log, "    [CUE   ] Unable to open Cue sheet \"%s\"\n", cuefile);
#else
        warning(plat_get_string(STRING_CDROM_OPEN_CUE_ERROR), cuefile);
#endif
#endif

    if (success) {
        char ident[4] = { 0, 0, 0, 0 };
        // Look for .SBI sidecar files.
        char* sbifile = strdup(cuefile);
        sbifile[strlen(sbifile) - 3] = 's';
        sbifile[strlen(sbifile) - 2] = 'b';
        sbifile[strlen(sbifile) - 1] = 'i';

        FILE* sbi_handle = plat_fopen(sbifile, "rb");

        if (sbi_handle == NULL) {
            sbifile[strlen(sbifile) - 3] = 'S';
            sbifile[strlen(sbifile) - 2] = 'B';
            sbifile[strlen(sbifile) - 1] = 'I';

            sbi_handle = plat_fopen(sbifile, "rb");
        }

        if (sbi_handle != NULL) {
            (void) !fread(ident, 1, 4, sbi_handle);
            if (!memcmp(ident, "SBI", 4)) {
                /* Null character is implicit. */
                fseek(sbi_handle, 0, SEEK_END);
                long len = ftell(sbi_handle);
                fseek(sbi_handle, 4, SEEK_SET);
                if (!((len - 4) % sizeof(sbi_replacement_ent))) {
                    img->sector_subs = (sbi_replacement_ent*)calloc(1, len - 4);
                    if (!fread(img->sector_subs, 1, len - 4, sbi_handle)) {
                        free(img->sector_subs);
                        img->sector_subs = NULL;
                    } else
                        img->sector_subs_size = (len - 4) / sizeof(sbi_replacement_ent);
                }
            }
        }

        if (sbi_handle != NULL)
            fclose(sbi_handle);

        free(sbifile);
    }

    return success;
}

static int
image_load_cue(cd_image_t *img, const char *cuefile)
{
    FILE *fp = plat_fopen(cuefile, "r");
    if (fp == NULL)
        return 0;

    const int ret = image_load_cue_fp(img, cuefile, fp);
    fclose(fp);
    return ret;
}

/*
   BlindWrite 5/6 descriptor layout ported from rust-dos (src/cdrom/b6t.rs
   and src/cdrom/image.rs), based on Rok Mandeljc's libMirage B6T parser.
 */
static const char blindwrite_signature[] = "BWT5 STREAM SIGN";

typedef struct blindwrite_cursor_t {
    const uint8_t *data;
    size_t         remaining;
} blindwrite_cursor_t;

static const uint8_t *
blindwrite_take(blindwrite_cursor_t *cursor, uint64_t size)
{
    if (size > cursor->remaining)
        return NULL;

    const uint8_t *data = cursor->data;
    cursor->data += size;
    cursor->remaining -= size;
    return data;
}

static uint16_t
blindwrite_u16(const uint8_t *data)
{
    return data[0] | (data[1] << 8);
}

static uint32_t
blindwrite_u32(const uint8_t *data)
{
    return blindwrite_u16(data) | ((uint32_t) blindwrite_u16(data + 2) << 16);
}

static int
blindwrite_data_size(uint32_t stride)
{
    return (stride == 2368 || stride == 2448) ? RAW_SECTOR_SIZE : stride;
}

static int
blindwrite_compare_blocks(const void *a, const void *b)
{
    const blindwrite_block_t *left  = a;
    const blindwrite_block_t *right = b;

    return (left->start > right->start) - (left->start < right->start);
}

/* Resolve a path component case-insensitively on case-sensitive hosts. */
static int
blindwrite_append_component(char *path, size_t size, const char *name, int directory)
{
    const size_t prefix = strlen(path);
    struct stat  info;

    if (strlen(name) >= size - prefix)
        return 0;
    strcpy(path + prefix, name);
    const int type = directory ? S_IFDIR : S_IFREG;
    if (!stat(path, &info) && (info.st_mode & S_IFMT) == type)
        return 1;

#ifndef _WIN32
    path[prefix] = '\0';
    DIR *dir = opendir(prefix ? path : ".");
    if (dir != NULL) {
        struct dirent *entry;
        while ((entry = readdir(dir)) != NULL) {
            if (!strcasecmp(entry->d_name, name) && strlen(entry->d_name) < size - prefix) {
                strcpy(path + prefix, entry->d_name);
                if (!stat(path, &info) && (info.st_mode & S_IFMT) == type) {
                    closedir(dir);
                    return 1;
                }
            }
        }
        closedir(dir);
    }
#endif
    return 0;
}

static track_file_t *
blindwrite_open_data(cd_image_t *img, const char *descriptor, char *name)
{
    char path[sizeof(((track_file_t *) 0)->fn)];
    char *base = name;
    size_t prefix = 0;
    int relative = name[0] != '/' && name[0] != '\\' && strchr(name, ':') == NULL;
    int error;

    for (const char *p = descriptor; *p; p++)
        if (*p == '/' || *p == '\\')
            prefix = p - descriptor + 1;
    if (prefix >= sizeof(path))
        return NULL;

    for (char *p = name; *p; p++) {
        if (*p == '\\')
            *p = '/';
        if (*p == '/') {
            if (p - base == 2 && base[0] == '.' && base[1] == '.')
                relative = 0;
            base = p + 1;
        }
    }
    if (!*base || !strcmp(base, ".") || !strcmp(base, ".."))
        return NULL;

    memcpy(path, descriptor, prefix);
    path[prefix] = '\0';
    if (relative && base != name) {
        char *part = name;
        while (part < base) {
            char *slash = strchr(part, '/');
            *slash = '\0';
            const int found = !*part || blindwrite_append_component(path, sizeof(path) - 1, part, 1);
            *slash = '/';
            if (!found)
                break;
            if (strlen(path) && path[strlen(path) - 1] != '/')
                strcat(path, "/");
            part = slash + 1;
        }
        if (part == base && blindwrite_append_component(path, sizeof(path), base, 0))
            return bin_init(img->dev->id, path, &error);
    }

    /* Absolute names and missing relative paths fall back to the descriptor's folder. */
    path[prefix] = '\0';
    if (!blindwrite_append_component(path, sizeof(path), base, 0))
        return NULL;
    return bin_init(img->dev->id, path, &error);
}

static int
blindwrite_load_blocks(cd_image_t *img, blindwrite_cursor_t *cursor, const char *path)
{
    const uint8_t *header = blindwrite_take(cursor, 8);
    if (header == NULL || !blindwrite_take(cursor, blindwrite_u32(header + 4)))
        return 0;

    const uint32_t count = blindwrite_u32(header);
    if (!count || count > cursor->remaining / 58)
        return 0;

    img->blindwrite_blocks = calloc(count, sizeof(blindwrite_block_t));
    if (img->blindwrite_blocks == NULL)
        return 0;
    img->blindwrite_block_count = count;

    for (uint32_t i = 0; i < count; i++) {
        blindwrite_block_t *block = &img->blindwrite_blocks[i];
        const uint8_t *entry = blindwrite_take(cursor, 52);
        if (entry == NULL)
            return 0;

        const uint32_t bytes = blindwrite_u32(entry + 4);
        const int32_t sectors = (int32_t) blindwrite_u32(entry + 44);
        const uint32_t name_bytes = blindwrite_u32(entry + 48);
        const uint8_t *name = blindwrite_take(cursor, name_bytes);
        uint16_t units[1024];
        char filename[sizeof(units) * 2];

        if (sectors <= 0 || name == NULL || !name_bytes || (name_bytes & 1) ||
            name_bytes > sizeof(units) || !blindwrite_take(cursor, 4))
            return 0;

        block->stride = bytes / sectors;
        if (block->stride != 2048 && block->stride != 2336 && block->stride != 2352 &&
            block->stride != 2368 && block->stride != 2448)
            return 0;

        block->start = (int32_t) blindwrite_u32(entry + 40);
        block->end = block->start + sectors;
        block->offset = blindwrite_u32(entry + 24);

        size_t length = name_bytes / 2;
        for (size_t j = 0; j < length; j++)
            units[j] = blindwrite_u16(name + 2 * j);
        while (length && units[length - 1] == 0)
            length--;
        for (size_t j = 0; j < length; j++)
            if (units[j] == 0)
                return 0;
        if (!length || (fs_utf16_to_utf8(filename, sizeof(filename), units, length) < 0))
            return 0;

        block->file = blindwrite_open_data(img, path, filename);
        if (block->file == NULL ||
            block->offset + (uint64_t) sectors * block->stride > block->file->get_length(block->file))
            return 0;
    }

    qsort(img->blindwrite_blocks, count, sizeof(blindwrite_block_t), blindwrite_compare_blocks);
    return 1;
}

static const blindwrite_block_t *
blindwrite_find_block(const cd_image_t *img, int64_t lba)
{
    for (uint32_t i = 0; i < img->blindwrite_block_count; i++) {
        const blindwrite_block_t *block = &img->blindwrite_blocks[i];
        if (block->start > lba)
            break;
        if (lba < block->end)
            return block;
    }
    return NULL;
}

static int
blindwrite_add_track(cd_image_t *img, const uint8_t *entry, uint8_t session)
{
    const uint8_t kind = entry[0];
    const int64_t start = (int32_t) blindwrite_u32(entry + 42);
    const int32_t length = (int32_t) blindwrite_u32(entry + 46);
    const uint32_t pregap = blindwrite_u32(entry + 22);
    const int64_t index1 = start + pregap;
    const int64_t end = start + length;
    int size = 0;

    if (start < -150 || length <= 0 || pregap >= (uint32_t) length ||
        index1 < 0 || end > INT32_MAX)
        return 0;

    /* Match the track to every data block it intersects, including split files. */
    for (uint32_t i = 0; i < img->blindwrite_block_count; i++) {
        const blindwrite_block_t *block = &img->blindwrite_blocks[i];
        if (block->start >= end)
            break;
        if (block->end <= start || block->end <= 0)
            continue;
        const int block_size = blindwrite_data_size(block->stride);
        if (size && size != block_size)
            return 0;
        size = block_size;
    }

    const int mode2 = kind >= 3 && kind <= 5;
    if ((size == 2048 && kind != 2 && kind != 4 && kind != 6) ||
        (size == 2336 && !mode2) || !size)
        return 0;

    track_t *track = image_insert_track(img, session, entry[12]);
    track->attr = 0x10 | (entry[10] & 0x0f) | (kind != 1 ? 0x04 : 0);
    track->mode = kind == 1 ? 0 : (mode2 && size != 2048 ? 2 : 1);
    track->sector_size = size;
    track->idx[0].type = INDEX_ZERO;
    track->idx[0].start = start + 150;
    track->idx[0].length = pregap;
    track->idx[1].type = INDEX_ZERO;
    track->idx[1].start = index1 + 150;
    track->idx[1].length = length - pregap;

    img->has_audio |= kind == 1;
    img->has_data |= kind != 1;
    img->is_dvd |= kind == 6;
    return 1;
}

static int
blindwrite_load_sessions(cd_image_t *img, blindwrite_cursor_t *cursor, uint16_t sessions)
{
    uint8_t previous_track = 0;
    uint8_t previous_session = 0;

    for (uint16_t i = 0; i < sessions; i++) {
        const uint8_t *header = blindwrite_take(cursor, 16);
        if (header == NULL)
            return 0;

        const uint16_t session = blindwrite_u16(header);
        const uint8_t entries = header[2];
        uint64_t lead_out = 0;
        int mode2 = 0;

        if (session <= previous_session || session > UINT8_MAX)
            return 0;
        previous_session = session;

        const int toc = img->tracks_num;
        for (unsigned j = 0; j < 3; j++)
            image_insert_track(img, session, 0xa0 + j);
        const int first = img->tracks_num;

        for (unsigned j = 0; j < entries; j++) {
            const uint8_t *entry = blindwrite_take(cursor, 64);
            if (entry == NULL || entry[0] > 6)
                return 0;
            if (entry[0] == 0)
                continue;
            if (entry[0] != 6 && !blindwrite_take(cursor, 8))
                return 0;
            if (entry[12] < 1 || entry[12] > 99)
                continue;
            if (entry[12] <= previous_track || !blindwrite_add_track(img, entry, session))
                return 0;
            previous_track = entry[12];

            const track_t *track = &img->tracks[img->tracks_num - 1];
            lead_out = track->idx[1].start + track->idx[1].length;
            mode2 |= track->mode == 2;
        }
        if (first == img->tracks_num)
            return 0;

        const uint64_t first_track = img->tracks[first].point;
        const uint8_t attr = img->tracks[img->tracks_num - 1].attr;
        const uint64_t toc_frames[] = {
            first_track * 60 * 75 + (mode2 ? 0x20 * 75 : 0),
            previous_track * 60 * 75,
            lead_out
        };
        for (unsigned j = 0; j < 3; j++) {
            track_t *track = &img->tracks[toc + j];
            track->attr = attr;
            track->idx[1].start = toc_frames[j];
        }
    }
    return previous_track != 0;
}

/*
   DPM data: u32 start sector, resolution and count, then count angles in
   1/256 turn, as Alcohol 120% stores them. It is at byte 32 of the
   descriptor's DPM block and at byte 12 of a .bwa file.
 */
static int
blindwrite_parse_dpm(mds_dpm_t *dpm, const uint8_t *data, size_t size, size_t at)
{
    if (at > size || (size - at) / 4 < 3)
        return 0;

    data += at;
    size -= at;
    const uint32_t start = blindwrite_u32(data);
    const uint32_t resolution = blindwrite_u32(data + 4);
    const uint32_t count = blindwrite_u32(data + 8);
    if (!resolution || !count || count > (size - 12) / 4)
        return 0;

    uint32_t *angles = malloc((size_t) count * sizeof(uint32_t));
    if (angles == NULL)
        return 0;
    for (uint32_t i = 0; i < count; i++) {
        angles[i] = blindwrite_u32(data + 12 + 4 * (size_t) i);
        /* Angles that go back are not a measurement. */
        if (i && angles[i] < angles[i - 1]) {
            free(angles);
            return 0;
        }
    }

    free(dpm->data);
    dpm->start = start;
    dpm->resolution = resolution;
    dpm->count = count;
    dpm->data = angles;
    return 1;
}

static int
blindwrite_load_bwa(cd_image_t *img, const char *descriptor)
{
    char path[1024];
    const char *name = descriptor;
    for (const char *p = descriptor; *p; p++)
        if (*p == '/' || *p == '\\')
            name = p + 1;

    const char *dot = strrchr(name, '.');
    const size_t stem = dot ? (size_t) (dot - name) : strlen(name);
    const size_t prefix = name - descriptor;
    if (prefix + stem + 5 > sizeof(path))
        return 0;

    char bwa[sizeof(path)];
    memcpy(bwa, name, stem);
    strcpy(bwa + stem, ".bwa");
    memcpy(path, descriptor, prefix);
    path[prefix] = '\0';
    if (!blindwrite_append_component(path, sizeof(path), bwa, 0))
        return 0;

    FILE *fp = plat_fopen(path, "rb");
    if (fp == NULL)
        return 0;

    int result = 0;
    if (!fseeko64(fp, 0, SEEK_END)) {
        const off64_t size = ftello64(fp);
        /* 16 MB is far more angles than any disc has sectors. */
        if (size >= 24 && size <= (16 << 20) && !fseeko64(fp, 0, SEEK_SET)) {
            uint8_t *data = malloc(size);
            if (data != NULL && fread(data, 1, size, fp) == (size_t) size)
                result = blindwrite_parse_dpm(&img->dpm, data, size, 12);
            free(data);
        }
    }
    fclose(fp);
    return result;
}

static int
blindwrite_parse(cd_image_t *img, const uint8_t *data, size_t size, const char *path)
{
    blindwrite_cursor_t cursor = { data, size };
    const uint8_t *header = blindwrite_take(&cursor, 260);
    if (header == NULL || memcmp(header, blindwrite_signature, sizeof(blindwrite_signature) - 1))
        return 0;

    const uint16_t profile = blindwrite_u16(header + 48);
    const int cd = (profile >= 0x08 && profile <= 0x0a) ||
                   (profile >= 0x20 && profile <= 0x22) ||
                   (profile >= 0x80 && profile <= 0x82);
    const uint64_t metadata = (uint64_t) blindwrite_u32(header + 240) + blindwrite_u32(header + 244) +
                              blindwrite_u16(header + 96) + blindwrite_u16(header + 98) +
                              blindwrite_u16(header + 100) + blindwrite_u32(header + 104) +
                              blindwrite_u32(header + 120) +
                              (cd ? blindwrite_u16(header + 102) : blindwrite_u32(header + 124));
    const uint32_t dpm_length = blindwrite_u32(header + 256);
    const uint8_t *dpm = NULL;
    if (!blindwrite_take(&cursor, metadata) ||
        !blindwrite_load_blocks(img, &cursor, path) ||
        !blindwrite_load_sessions(img, &cursor, blindwrite_u16(header + 50)) ||
        (dpm = blindwrite_take(&cursor, dpm_length)) == NULL ||
        !blindwrite_take(&cursor, 4))
        return 0;

    const uint8_t *footer = blindwrite_take(&cursor, 16);
    if (footer == NULL || memcmp(footer, "BWT5 STREAM FOOT", 16))
        return 0;

    if (header[64]) {
        unsigned i = 0;
        while (i < 13 && header[65 + i] >= '0' && header[65 + i] <= '9')
            i++;
        if (i == 13)
            memcpy(img->mcn, header + 65, 13);
    }

    /* The .bwa file beside the descriptor has the whole table; the descriptor
       usually keeps only its start. */
    if (!blindwrite_load_bwa(img, path))
        blindwrite_parse_dpm(&img->dpm, dpm, dpm_length, 32);
    return 1;
}

static int
blindwrite_has_signature(const char *path)
{
    FILE *fp = plat_fopen(path, "rb");
    if (fp == NULL)
        return 0;

    char signature[sizeof(blindwrite_signature) - 1];
    const int match = fread(signature, 1, sizeof(signature), fp) == sizeof(signature) &&
                      !memcmp(signature, blindwrite_signature, sizeof(signature));
    fclose(fp);
    return match;
}

static int
image_load_blindwrite(cd_image_t *img, const char *path)
{
    FILE *fp = plat_fopen(path, "rb");
    if (fp == NULL)
        return 0;

    uint8_t *data = NULL;
    int result = 0;
    if (!fseeko64(fp, 0, SEEK_END)) {
        const off64_t size = ftello64(fp);
        if (size >= 280 && (uint64_t) size <= SIZE_MAX && !fseeko64(fp, 0, SEEK_SET)) {
            data = malloc(size);
            if (data != NULL && fread(data, 1, size, fp) == (size_t) size)
                result = blindwrite_parse(img, data, size, path);
        }
    }
    free(data);
    fclose(fp);
    return result;
}

#ifndef IS_TEST
static int
mds_decrypt_error(cd_image_t *img, const char *mdsfile, FILE **fp)
{
#ifdef ENABLE_IMAGE_LOG
    log_warning(img->log, "    [MDS   ] Error reading \"%s\"\n",
                mdsfile);
#else
    warning("Error reading \"%s\"\n", mdsfile);
#endif
    fclose(*fp);
    *fp = NULL;
    return 0;
}

static int
mds_decrypt_track_data(cd_image_t *img, const char *mdsfile, FILE **fp)
{
    int      is_mdx     = 0;
    int      ret        = 0;

    uint64_t mdx_offset = 0ULL;
    uint64_t mdx_size_1 = 0ULL;

    if (*fp == NULL) {
#ifdef ENABLE_IMAGE_LOG
        log_warning(img->log, "    [MDS   ] \"%s\" is not open\n",
                    mdsfile);
#else
        warning("\"%s\" is not open\n", mdsfile);
#endif
        return 0;
    }

    image_log(img->log, "mds_decrypt_track_data(): Decrypting MDS...\n");

    fseeko64(*fp, 0, SEEK_END);
    const uint64_t file_size = ftello64(*fp);

    /*
       If we are here, them we have already determined in
       image_load_mds() that the version is 2.x.
     */
    fseek(*fp, 0x2c, SEEK_SET);

    uint64_t offset = 0ULL;
    ret = fread(&offset, 1, 4, *fp);
    if (ret != 4)
        return mds_decrypt_error(img, mdsfile, fp);

    image_log(img->log, "mds_decrypt_track_data(): Offset is %016" PRIX64 "\n", offset);

    if (offset == 0xffffffff) {
        image_log(img->log, "mds_decrypt_track_data(): File is MDX\n");
        is_mdx = 1;

        ret = fread(&mdx_offset, 1, 8, *fp);
        if (ret != 8)
            return mds_decrypt_error(img, mdsfile, fp);

        ret = fread(&mdx_size_1, 1, 8, *fp);
        if (ret != 8)
            return mds_decrypt_error(img, mdsfile, fp);

        image_log(img->log, "mds_decrypt_track_data(): MDX footer is %" PRIi64 " bytes at offset %016" PRIX64 "\n", mdx_size_1, mdx_offset);

        if ((mdx_size_1 < 0x40) || (mdx_size_1 > file_size) || (mdx_offset > (file_size - mdx_size_1)))
            return mds_decrypt_error(img, mdsfile, fp);

        offset = mdx_offset + (mdx_size_1 - 0x40);
        image_log(img->log, "mds_decrypt_track_data(): MDX offset is %016" PRIX64 "\n", offset);
    } else if ((offset <= 0x30) || (offset > file_size))
        return mds_decrypt_error(img, mdsfile, fp);

    fseek(*fp, offset, SEEK_SET);

    uint8_t data1[0x200];

    ret = fread(data1, 1, 0x200, *fp);
    if (ret != 0x200)
        return mds_decrypt_error(img, mdsfile, fp);
    image_log(img->log, "mds_decrypt_track_data(): Read the first data buffer\n");

    PCRYPTO_INFO ci = NULL;
    if ((decode1(data1, NULL, &ci) != 0) || (ci == NULL))
        return mds_decrypt_error(img, mdsfile, fp);
    image_log(img->log, "data1: %02X %02X %02X %02X\n", data1[0], data1[1], data1[2], data1[3]);
    image_log(img->log, "mds_decrypt_track_data(): Decoded the first data buffer\n");

    /* Compressed size at 0x150? */
    uint32_t decSize = getU32(data1 + 0x154);    /* Decompressed size? */
    image_log(img->log, "mds_decrypt_track_data(): Decompressed size is %i bytes\n", decSize);

    uint64_t data2Offset = 0x30;                         /* For MDS v2. */
    uint64_t data2Size = offset - 0x30;                  /* For MDS v2. */

    if (is_mdx) {
        data2Offset = mdx_offset;
        data2Size = mdx_size_1 - 0x40;
    }
    image_log(img->log, "mds_decrypt_track_data(): Second data buffer is %" PRIi64 " bytes at offset %016" PRIX64 "\n", data2Size, data2Offset);

    fseek(*fp, data2Offset, SEEK_SET);

    u8 *data2 = (u8 *) calloc(1, data2Size);
    if (data2 == NULL)
        return mds_decrypt_error(img, mdsfile, fp);
    ret = fread(data2, 1, data2Size, *fp);
    if (ret != data2Size) {
        free(data2);
        return mds_decrypt_error(img, mdsfile, fp);
    }
    image_log(img->log, "mds_decrypt_track_data(): Read the second data buffer\n");

    DecryptBlock(data2, data2Size, 0, 0, 4, ci);
    image_log(img->log, "mds_decrypt_track_data(): Decoded the second data buffer\n");

    u8 *mdxHeader = (u8 *) calloc(1, (size_t) decSize + 0x12);
    if (mdxHeader == NULL) {
        free(data2);
        return mds_decrypt_error(img, mdsfile, fp);
    }

    z_stream infstream;
    infstream.zalloc = Z_NULL;
    infstream.zfree = Z_NULL;
    infstream.opaque = Z_NULL;
    infstream.avail_in = data2Size;
    infstream.next_in = data2;
    infstream.avail_out = decSize;
    infstream.next_out = mdxHeader + 0x12;

    inflateInit(&infstream);

    inflate(&infstream, Z_NO_FLUSH);
    inflateEnd(&infstream);
    free(data2);

    fseek(*fp, 0, SEEK_SET);
    ret = fread(mdxHeader, 1, 0x12, *fp);
    if (ret != 0x12) {
        free(mdxHeader);
        return mds_decrypt_error(img, mdsfile, fp);
    }

    u8 medium_type = getU8(mdxHeader + offsetof(MDX_Header, medium_type));
    int isDVD = 1;

    if (medium_type < 3) // 0, 1, 2
        isDVD = 0;

    Decoder encryptInfo;
    encryptInfo.mode = -1;
    encryptInfo.ctr = 1;

    u32 keyBlockOff = getU32(mdxHeader + offsetof(MDX_Header, encryption_block_offset));

    /* decode1() works on a 512-byte block. */
    if (keyBlockOff && (((uint64_t) keyBlockOff + 0x200) > ((uint64_t) decSize + 0x12))) {
        free(mdxHeader);
        return mds_decrypt_error(img, mdsfile, fp);
    }

    if (keyBlockOff) {
        image_log(img->log, "Encryption detected\n");

        const char *password = NULL;

        image_log(img->log, "Trying without password\n");

        PCRYPTO_INFO ci2;
#ifdef ENABLE_IMAGE_LOG
        if (decode1(mdxHeader + keyBlockOff, password, &ci2) == 0) {
            if (password)
                image_log(img->log, "Password \"%s\": OK\n", password);
            else
                image_log(img->log, "It's encrypted with NULL password. OK!\n");
        } else {
            if (password)
                image_log(img->log, "Password \"%s\": WRONG\n", password);
            else
                image_log(img->log, "Please specify password. Seems it's necessery.\n");

            image_log(img->log, "But we save header_not_decrypted.out with encrypted key block\n");
#else
        if (decode1(mdxHeader + keyBlockOff, password, &ci2) != 0) {
#endif

#if 0
            FILE *b = fopen("header_not_decrypted.out", "wb");
            fwrite(mdxHeader, 1, decSize + 0x12, b);
            fclose(b);
#else
#ifdef ENABLE_IMAGE_LOG
            log_warning(img->log, "    [MDS   ] \"%s\" is an unsupported password-protected file\n",
                        mdsfile);
#else
            warning("\"%s\" is an unsupported password-protected file\n", mdsfile);
#endif
            fclose(*fp);
            *fp = NULL;
#endif

            free(mdxHeader);
            return 0;
        }

        /*
           Seems it's always use one mode AES 256 with GF. */
        encryptInfo.bsize = 32;
        encryptInfo.mode = 2;

        u8 *keyblock = mdxHeader + keyBlockOff;
        memcpy(encryptInfo.dg, keyblock + 0x50, 0x20);
        Gf128Tab64Init(keyblock + 0x50, &encryptInfo.gf_ctx);
        aes_encrypt_key(keyblock + 0x70, encryptInfo.bsize, &encryptInfo.encr);
        aes_decrypt_key(keyblock + 0x70, encryptInfo.bsize, &encryptInfo.decr);
    } else
        image_log(img->log, "No encryption detected\n");

    fclose(*fp);
    *fp = NULL;

    /* Dump mdxHeader */
    plat_tempfile(temp_file, "mds_v2", ".tmp");
    image_log(img->log, "\nDumping header into %s... ", nvr_path(temp_file));

    *fp = plat_fopen64(nvr_path(temp_file), "wb");
    if (*fp == NULL) {
        free(mdxHeader);
        return 0;
    }
    fwrite(mdxHeader, 1, (size_t) decSize + 0x12, *fp);
    free(mdxHeader);

    fclose(*fp);
    *fp = NULL;

    *fp = plat_fopen64(nvr_path(temp_file), "rb");

    image_log(img->log, "Done\n");
    return isDVD + 1;
}

/*
   DPM blocks are a u32 count and a u32 offset per block; each block is an
   mds_dpm_block_t header and entries u32 values. Type 1 is the angle table,
   type 2 the bad sector list; the first block of each type is used.
 */
int
mds_load_dpm_blocks(FILE *fp, const uint32_t offs, mds_dpm_t *dpm,
                    uint32_t **bad_sectors, uint32_t *bad_sectors_num)
{
    mds_dpm_block_t block      = { 0 };
    uint32_t        blocks_num = 0x00000000;
    uint32_t        block_offs = 0x00000000;
    size_t          read_size;

    fseek(fp, offs, SEEK_SET);
    if (fread(&blocks_num, 1, sizeof(uint32_t), fp) != sizeof(uint32_t))
        return 0;

    for (uint32_t b = 0; b < blocks_num; b++) {
        /* A damaged block after the bad sector list does not fail the image. */
        fseek(fp, offs + 4 + (b * 4), SEEK_SET);
        if (fread(&block_offs, 1, sizeof(uint32_t), fp) != sizeof(uint32_t))
            return (*bad_sectors != NULL);

        fseek(fp, block_offs, SEEK_SET);
        if (fread(&block, 1, sizeof(mds_dpm_block_t), fp) != sizeof(mds_dpm_block_t))
            return (*bad_sectors != NULL);

        read_size = (size_t) block.entries * sizeof(uint32_t);

        if ((block.type == 0x00000001) && (dpm->data == NULL) && (block.resolution != 0) && (block.entries != 0)) {
            dpm->data = (uint32_t *) malloc(read_size);
            /* The table only affects timing, the image stays usable without it. */
            if ((dpm->data == NULL) || (fread(dpm->data, 1, read_size, fp) != read_size))
                mds_dpm_free(dpm);
            else {
                dpm->start      = block.start;
                dpm->resolution = block.resolution;
                dpm->count      = block.entries;
            }
        } else if ((block.type == 0x00000002) && (*bad_sectors == NULL)) {
            *bad_sectors_num = block.entries;
            *bad_sectors     = (uint32_t *) calloc(*bad_sectors_num, sizeof(uint32_t));
            if ((read_size != 0) &&
                ((*bad_sectors == NULL) || (fread(*bad_sectors, 1, read_size, fp) != read_size)))
                return 0;
        }
    }

    return 1;
}

/* Angle in turns from the table start and density in turns per sector. */
int
mds_dpm_get(const mds_dpm_t *dpm, const uint32_t sector, double *angle, double *density)
{
    const int64_t rel = (int64_t) sector - (int64_t) dpm->start;
    uint32_t      lo;
    uint32_t      diff;
    int64_t       i;

    if ((dpm->data == NULL) || (rel < 0) ||
        (rel >= (((int64_t) dpm->count + 1) * dpm->resolution)))
        return 0;

    i = rel / dpm->resolution;

    if (i >= dpm->count) {
        /* Past the last value, the last interval continues. */
        i    = dpm->count;
        lo   = dpm->data[dpm->count - 1];
        diff = (dpm->count > 1) ? (lo - dpm->data[dpm->count - 2]) : lo;
    } else {
        lo   = (i == 0) ? 0 : dpm->data[i - 1];
        diff = dpm->data[i] - lo;
    }

    const double d = ((double) diff) / 256.0 / (double) dpm->resolution;

    if (density != NULL)
        *density = d;
    if (angle != NULL)
        *angle = (((double) lo) / 256.0) + (((double) (rel - (i * dpm->resolution))) * d);

    return 1;
}

void
mds_dpm_free(mds_dpm_t *dpm)
{
    if (dpm->data != NULL)
        free(dpm->data);

    memset(dpm, 0x00, sizeof(mds_dpm_t));
}

static int
image_load_mds(cd_image_t *img, const char *mdsfile)
{
    track_t       *ct                            = NULL;
    track_index_t *ci                            = NULL;
    track_file_t  *tf                            = NULL;
    int            is_viso                       = 0;
    int            version                       = 1;
    int            last_t                        = -1;
    int            error;
    char           pathname[MAX_FILENAME_LENGTH];
    char           ofn[2048]                     = { 0 };

    mds_hdr_t             mds_hdr             = { 0 };
    mds_sess_block_t      mds_sess_block      = { 0 };
    mds_v2_sess_block_t   mds_v2_sess_block   = { 0 };
    mds_trk_block_t       mds_trk_block       = { 0 };
    mds_trk_ex_block_t    mds_trk_ex_block    = { 0 };
    mds_footer_t          mds_footer          = { 0 };
    mds_v2_footer_t       mds_v2_footer       = { 0 };

    img->tracks     = NULL;
    img->tracks_num = 0;

    /* Get a copy of the filename into pathname, we need it later. */
    memset(pathname, 0, MAX_FILENAME_LENGTH * sizeof(char));
    path_get_dirname(pathname, mdsfile);

    /* Open the file. */
    FILE          *fp = plat_fopen(mdsfile, "rb");
    if (fp == NULL)
        return 0;

    int            success = 0;

    /*
       Pass 1 - loading the MDS sheet.
     */
    image_log(img->log, "Pass 1 (loading the Media Descriptor Sheet)...\n");
    img->tracks_num = 0;
    success = 2;

    fseek(fp, 0, SEEK_SET);
    if (fread(&mds_hdr, 1, sizeof(mds_hdr_t), fp) != sizeof(mds_hdr_t))
        return 0;

    if (memcmp(mds_hdr.file_sig, "MEDIA DESCRIPTOR", 16)) {
#ifdef ENABLE_IMAGE_LOG
        log_warning(img->log, "    [MDS   ] \"%s\" is not an actual MDF file\n",
                    mdsfile);
#else
        warning("\"%s\" is not an actual MDF file\n", mdsfile);
#endif
        fclose(fp);
        return 0;
    }

#ifdef IS_TEST
    if (mds_hdr.file_ver[0] == 0x02) {
        if (fp != NULL)
            fclose(fp);
        return 0;
#else
    if (mds_hdr.file_ver[0] == 0x02) {
        int mdsx = mdsx_init();
        if (!mdsx) {
#ifdef ENABLE_IMAGE_LOG
            log_warning(img->log, "    [MDS   ] Error initializing dynamic library %s\n", mdsfile);
#else
            warning(plat_get_string(STRING_CDROM_LOAD_MDSX_ERROR), mdsfile);
#endif
            if (fp != NULL)
                fclose(fp);
            return 0;
        }

        image_log(img->log, "Pass 1.5 (decrypting the Media Descriptor Sheet)...\n");

        fseek(fp, 0, SEEK_SET);
        int ret = mds_decrypt_track_data(img, mdsfile, &fp);

        mdsx_close();

        if (ret == 0) {
#ifdef ENABLE_IMAGE_LOG
            log_warning(img->log, "    [MDS   ] Error decrypting \"%s\"\n",
                        mdsfile);
#else
            warning("Error decrypting \"%s\"\n", mdsfile);
#endif
            if (fp != NULL)
                fclose(fp);
            return 0;
        } else {
            img->is_dvd = ret - 1;
            version     = 2;

            fseek(fp, 0, SEEK_SET);
            if (fread(&mds_hdr, 1, sizeof(mds_hdr_t), fp) != sizeof(mds_hdr_t)) {
                if (fp != NULL)
                    fclose(fp);
                return 0;
            }
        }
        image_log(img->log, "ret = %i\n", ret);
#endif
    } else
        img->is_dvd = (mds_hdr.medium_type >= 0x10);

    if (!img->is_dvd && (mds_hdr.medium_type == CD_R))
        img->cd_media_type = CDROM_MEDIA_CD_R;
    else if (!img->is_dvd && (mds_hdr.medium_type == CD_RW))
        img->cd_media_type = CDROM_MEDIA_CD_RW;

    if (img->is_dvd) {
        if (mds_hdr.disc_struct_offs != 0x00) {
            fseek(fp, mds_hdr.disc_struct_offs, SEEK_SET);
            if (fread(&(img->dstruct.layers[0]), 1, sizeof(layer_t), fp) != sizeof(layer_t)) {
                if (fp != NULL)
                    fclose(fp);
                return 0;
            }
            img->has_dstruct = 1;

            /* PFI byte 2, bits 6-5: number of layers minus one. The second layer follows the first. */
            if (((img->dstruct.layers[0].f0[2] & 0x60) >> 5) == 0x01) {
                if (fread(&(img->dstruct.layers[1]), 1, sizeof(layer_t), fp) != sizeof(layer_t)) {
                    if (fp != NULL)
                        fclose(fp);
                    return 0;
                }
                img->has_dstruct++;
            }
        }

        for (int t = 0; t < 3; t++) {
            ct = image_insert_track(img, 1, 0xa0 + t);

            ct->attr        = DATA_TRACK;
            ct->mode        = 0;
            ct->form        = 0;
            ct->tno         = 0;
            ct->subch_type  = 0;
            memset(ct->extra, 0x00, 4);

            for (int i = 0; i < 3; i++) {
                ci = &(ct->idx[i]);
                ci->type = INDEX_NONE;
                ci->start = 0;
                ci->length = 0;
                ci->file_start = 0;
                ci->file_length = 0;
                ci->file = NULL;
            }

            ci = &(ct->idx[1]);

            if (t < 2)
                ci->start = (0x01 * 60 * 75) + (0 * 75) + 0;
        }
    }

    if ((mds_hdr.dpm_blocks_offs != 0x00) &&
        !mds_load_dpm_blocks(fp, mds_hdr.dpm_blocks_offs, &img->dpm,
                             &img->bad_sectors, &img->bad_sectors_num)) {
        image_log(img->log, "Unable to read the DPM blocks\n");
        if (fp != NULL)
            fclose(fp);
        return 0;
    }

    for (int s = 0; s < mds_hdr.sess_num; s++) {
        if (version == 2) {
            fseek(fp, mds_hdr.sess_blocks_offs + (s * sizeof(mds_v2_sess_block_t)), SEEK_SET);
            if (LOG_VAR(hret) fread(&mds_v2_sess_block, 1, sizeof(mds_v2_sess_block_t), fp) != sizeof(mds_v2_sess_block_t)) {
                image_log(img->log, "hret = %i (expected: %i)\n", (int) hret, (int) sizeof(mds_v2_sess_block_t));
                if (fp != NULL)
                    fclose(fp);
                return 0;
            }
            memcpy(&mds_sess_block, &mds_v2_sess_block, sizeof(mds_sess_block_t));
            mds_sess_block.sess_start = (int32_t) mds_v2_sess_block.sess_start;
            mds_sess_block.sess_end   = (int32_t) mds_v2_sess_block.sess_end;
        } else {
            fseek(fp, mds_hdr.sess_blocks_offs + (s * sizeof(mds_sess_block_t)), SEEK_SET);
            if (LOG_VAR(hret2) fread(&mds_sess_block, 1, sizeof(mds_sess_block_t), fp) != sizeof(mds_sess_block_t)) {
                image_log(img->log, "hret2 = %i (expected: %i)\n", (int) hret2, (int) sizeof(mds_sess_block_t));
                if (fp != NULL)
                    fclose(fp);
                return 0;
            }
        }

        for (int t = 0; t < mds_sess_block.all_blocks_num; t++) {
            fseek(fp, mds_sess_block.trk_blocks_offs + (t * sizeof(mds_trk_block_t)), SEEK_SET);
            if (LOG_VAR(tbret) fread(&mds_trk_block, 1, sizeof(mds_trk_block_t), fp) != sizeof(mds_trk_block_t)) {
                image_log(img->log, "tbret = %i (expected: %i)\n", (int) tbret, (int) sizeof(mds_trk_block));
                if (fp != NULL)
                    fclose(fp);
                return 0;
            }

            if (version == 2) {
                image_log(img->log, "Start sector V2: %016" PRIX64 "\n", mds_trk_block.start_sect_v2);
                mds_trk_block.start_sect = (uint32_t) mds_trk_block.start_sect_v2;
            }

            if (last_t != -1) {
                /*
                   Important: This has to be done like this because pointers
                              change due to realloc.
                 */
                ct = &(img->tracks[img->tracks_num - 1]);

                for (int i = 2; i >= 0; i--) {
                    if (ct->idx[i].file == NULL)
                        ct->idx[i].file = tf;
                    else
                        break;
                }
            }

            last_t           = mds_trk_block.point;
            ct               = image_insert_track(img, mds_sess_block.sess_id, mds_trk_block.point);

            if (img->is_dvd) {
                /* DVD images have no extra block - the extra block offset is the track length. */
                memset(&mds_trk_ex_block, 0x00, sizeof(mds_trk_ex_block_t));
                mds_trk_ex_block.pregap = 0x00000000;
                mds_trk_ex_block.trk_sectors = mds_trk_block.ex_offs;
            } else if (mds_trk_block.ex_offs != 0ULL) {
                fseek(fp, mds_trk_block.ex_offs, SEEK_SET);
                if (LOG_VAR(tret) fread(&mds_trk_ex_block, 1, sizeof(mds_trk_ex_block), fp) != sizeof(mds_trk_ex_block)) {
                    image_log(img->log, "tret = %i (expected: %i)\n", (int) tret, (int) sizeof(mds_trk_ex_block));
                    if (fp != NULL)
                        fclose(fp);
                    return 0;
                }
            }

            uint32_t astart = mds_trk_block.start_sect - mds_trk_ex_block.pregap;
            uint32_t aend = astart + mds_trk_ex_block.pregap;
            uint32_t aend2 = aend + mds_trk_ex_block.trk_sectors;
            uint32_t astart2 = mds_trk_block.start_sect + mds_trk_ex_block.trk_sectors;

            ct->skip = 0;

            if (mds_trk_block.footer_offs != 0ULL)  for (uint32_t ff = 0; ff < mds_trk_block.files_num; ff++) {
                if (version == 2) {
                    fseek(fp, mds_trk_block.footer_offs + (ff * sizeof(mds_v2_footer_t)), SEEK_SET);
                    if (LOG_VAR(fret) fread(&mds_v2_footer, 1, sizeof(mds_v2_footer_t), fp) != sizeof(mds_v2_footer_t)) {
                        image_log(img->log, "fret = %i (expected: %i)\n", (int) fret, (int) sizeof(mds_v2_footer_t));
                        if (fp != NULL)
                            fclose(fp);
                        return 0;
                    } 
                    memcpy(&mds_footer, &mds_v2_footer, sizeof(mds_footer));
                    mds_footer.fn_is_wide = 1;
                } else {
                    fseek(fp, mds_trk_block.footer_offs + (ff * sizeof(mds_footer_t)), SEEK_SET);
                    if (LOG_VAR(fret2) fread(&mds_footer, 1, sizeof(mds_footer_t), fp) != sizeof(mds_footer_t)) {
                        image_log(img->log, "fret2 = %i (expected: %i)\n", (int) fret2, (int) sizeof(mds_footer_t));
                        if (fp != NULL)
                            fclose(fp);
                        return 0;
                    }
                }

                uint16_t wfn[2048] = { 0 };
                char     fn[2048] = { 0 };

                if (mds_footer.fn_offs == 0x00000000) {
                    /* This is in MDX files - the file name string is empty. */
                    strcpy(fn, mdsfile);
                    ct->skip = 0x40;
                } else {
                    fseek(fp, mds_footer.fn_offs, SEEK_SET);
                    if (mds_footer.fn_is_wide) {
                        for (int i = 0; i < 256; i++) {
                            if (LOG_VAR(fnret) fread(&(wfn[i]), 1, 2, fp) != 2) {
                                image_log(img->log, "fnret = %i (expected: %i)\n", (int) fnret, (int) 2);
                                if (fp != NULL)
                                    fclose(fp);
                                return 0;
                            }
                            if (wfn[i] == 0x0000)
                                break;
                        }
                        size_t wlen = 0;
                        while (wfn[wlen])
                            wlen++;
                        (void) fs_utf16_to_utf8(fn, sizeof(fn), wfn, wlen);
                    } else  for (int i = 0; i < 512; i++) {
                        if (LOG_VAR(fnret2) fread(&fn[i], 1, 1, fp) != 1) {
                            image_log(img->log, "fnret2 = %i (expected: %i)\n", (int) fnret2, (int) 1);
                            if (fp != NULL)
                                fclose(fp);
                            return 0;
                        }
                        if (fn[i] == 0x00)
                            break;
                    }

                    if (!stricmp(fn, "*.mdf")) {
                        strcpy(fn, mdsfile);
                        fn[strlen(mdsfile) - 3] = 'm';
                        fn[strlen(mdsfile) - 2] = 'd';
                        fn[strlen(mdsfile) - 1] = 'f';
                    }
                }
                image_log(img->log, "fn = \"%s\"\n", fn);

                char    filename[2048] = { 0 };
                if (!path_abs(fn))
                    path_append_filename(filename, pathname, fn);
                else
                    strcpy(filename, fn);

                if (strcmp(ofn, filename) != 0) {
                    tf = index_file_init(img->dev->id, filename, &error, &is_viso);
                    if (error) {
                        image_log(img->log, "Unable to open track file \"%s\"\n", filename);
                        if (tf != NULL)
                            tf->close(tf);
                        if (fp != NULL)
                            fclose(fp);
                        return 0;
                    }
                    strcpy(ofn, filename);
                }
            }

            ct->sector_size = mds_trk_block.sector_len;
            ct->form        = 0;
            ct->tno         = mds_trk_block.track_id;
            ct->subch_type  = mds_trk_block.subch_mode;
            ct->extra[0]    = mds_trk_block.m;
            ct->extra[1]    = mds_trk_block.s;
            ct->extra[2]    = mds_trk_block.f;
            ct->extra[3]    = mds_trk_block.zero;
            /*
                Note from DiscImageCreator:

                I hexedited the track mode field with various values and fed it to Alchohol;
                it seemed that high part of byte had no effect at all; only the lower one
                affected the mode, in the following manner:
                00: Mode 2, 01: Audio, 02: Mode 1, 03: Mode 2, 04: Mode 2 Form 1,
                05: Mode 2 Form 2, 06: UKNONOWN, 07: Mode 2
                08: Mode 2, 09: Audio, 0A: Mode 1, 0B: Mode 2, 0C: Mode 2 Form 1,
                0D: Mode 2 Form 2, 0E: UKNONOWN, 0F: Mode 2
             */
            ct->attr        = ((mds_trk_block.trk_mode & 0x07) == 0x01) ?
                                  AUDIO_TRACK : DATA_TRACK;
            ct->mode        = 0;
            ct->form        = 0;
            if (((mds_trk_block.trk_mode & 0x07) != 0x01) && 
                ((mds_trk_block.trk_mode & 0x07) != 0x06))
                ct->mode        = ((mds_trk_block.trk_mode & 0x07) != 0x02) + 1;
            if ((mds_trk_block.trk_mode & 0x06) == 0x04)
                ct->form        = (mds_trk_block.trk_mode & 0x07) - 0x03;
            if (ct->attr == AUDIO_TRACK)
                success         = 1;
            if  (ct->attr == DATA_TRACK)
                img->has_data  |= 1;

            if (((ct->sector_size == 2336) || (ct->sector_size == 2332)) && (ct->mode == 2) && (ct->form == 1))
                ct->skip       += 8;

            ci = &(ct->idx[0]);
            if (ct->point < 0xa0) {
                ci->start = astart + 150;
                ci->length = mds_trk_ex_block.pregap;
            }
            ci->type = (ci->length > 0) ? INDEX_ZERO : INDEX_NONE;
            ci->file_start = 0;
            ci->file_length = 0;
            ci->file = NULL;

            ci = &(ct->idx[1]);
            if ((mds_trk_block.point >= 1) && (mds_trk_block.point <= 99)) {
                if (tf == NULL) {
                    image_log(img->log, "Track %02X has no track file\n", mds_trk_block.point);
                    if (fp != NULL)
                        fclose(fp);
                    return 0;
                }

                if (!image_sector_size_valid(ct->sector_size)) {
                    image_log(img->log, "Track %02X has an invalid sector size of %i bytes\n",
                              mds_trk_block.point, ct->sector_size);
                    if (fp != NULL)
                        fclose(fp);
                    return 0;
                }

                ci->start = aend + 150;
                ci->length = mds_trk_ex_block.trk_sectors;
                ci->type = INDEX_NORMAL;
                ci->file_start = (mds_trk_block.start_offs - (ct->skip & 0x40)) / ct->sector_size;
                ci->file_length = ci->length;
                ci->file = tf;
            } else {
                ci->start = (mds_trk_block.pm * 60 * 75) + (mds_trk_block.ps * 75) + mds_trk_block.pf;
                ci->type = INDEX_NONE;
                ci->file_start = 0;
                ci->file_length = 0;
                ci->file = NULL;
            }

            ci = &(ct->idx[2]);
            if (ct->point < 0xa0) {
                ci->start = aend2 + 150;
                ci->length = astart2 - aend2;
            }
            ci->type = (ci->length > 0) ? INDEX_ZERO : INDEX_NONE;
            ci->file_start = 0;
            ci->file_length = 0;
            ci->file = NULL;

            if (img->is_dvd) {
                ci = &(ct->idx[1]);
                uint32_t total = ci->start + ci->length;

                ci = &(img->tracks[2].idx[1]);
                ci->start = total;
            }
        }

        for (int i = 2; i >= 0; i--) {
            if (ct->point >= 0xa0)
                ci->type = INDEX_SPECIAL;

            if (ct->idx[i].file == NULL)
                ct->idx[i].file = tf;
            else
                break;
        }
    }

    tf = NULL;

    fclose(fp);

    if (success) {
#ifdef ENABLE_IMAGE_LOG
        image_log(img->log, "Final tracks list:\n");
        for (int i = 0; i < img->tracks_num; i++) {
            ct = &(img->tracks[i]);
            for (int j = 0; j <= ct->max_index; j++) {
                ci = &(ct->idx[j]);
                    image_log(img->log, "    [TRACK   ] %02X INDEX %02X: [%8s, %016" PRIX64 "]\n",
                          ct->point, j,
                          cit[ci->type + 2], ci->file_start * ct->sector_size);
                image_log(img->log, "               TOC data: %02X %02X %02X "
                          "%02X %02X %02X %02X %02X %02X %02X %02X\n",
                          ct->session, ct->attr, ct->tno, ct->point,
                          ct->extra[0], ct->extra[1], ct->extra[2], ct->extra[3],
                          (uint32_t) ((ci->start / 75) / 60),
                          (uint32_t) ((ci->start / 75) % 60),
                          (uint32_t) (ci->start % 75));
            }
        }
#endif
    }
#ifndef IS_TEST
    else
#ifdef ENABLE_IMAGE_LOG
        log_warning(img->log, "    [MDS   ] Unable to open MDS sheet \"%s\"\n", mdsfile);
#else
        warning(plat_get_string(STRING_CDROM_OPEN_MDS_ERROR), mdsfile);
#endif
#endif

    return success;
}
#endif

/* Root functions. */
static void
image_clear_tracks(cd_image_t *img)
{
    const track_file_t *last = NULL;
    track_t            *cur  = NULL;
    track_index_t      *idx  = NULL;

    if ((img->tracks != NULL) && (img->tracks_num > 0)) {
        for (int i = 0; i < img->tracks_num; i++) {
            cur = &img->tracks[i];

            if (((cur->point >= 1) && (cur->point <= 99)) ||
                (cur->point == 0xa2))  for (int j = 0; j <= cur->max_index; j++) {
                    idx = &(cur->idx[j]);
                    /* Make sure we do not attempt to close a NULL file. */
                    if ((idx->file != NULL) && (idx->type == INDEX_NORMAL)) {
                        if (idx->file != last) {
                            last = idx->file;
                            index_file_close(idx);
                        } else
                            idx->file = NULL;
                    }
                }
        }

        /* Now free the array. */
        free(img->tracks);
        img->tracks = NULL;

        /* Mark that there's no tracks. */
        img->tracks_num = 0;
    }
}

/* Shared functions. */
static int
image_get_track_info(const void *local, const uint32_t track,
                     const int end, track_info_t *ti)
{
    const cd_image_t *img = (const cd_image_t *) local;
    const track_t    *ct  = NULL;
    int               ret = 0;

    for (int i = 0; i < img->tracks_num; i++) {
         ct = &(img->tracks[i]);
         if (ct->point == track)
             break;
    }

    if (ct != NULL) {
        const uint32_t pos = end ? image_track_end(ct) : ct->idx[1].start;

        ti->number = ct->point;
        ti->attr   = ct->attr;
        ti->m      = (pos / 75) / 60;
        ti->s      = (pos / 75) % 60;
        ti->f      = pos % 75;

        ret        = 1;
    }

    return ret;
}

static void
image_get_raw_track_info(const void *local, int *num, uint8_t *buffer)
{
    const cd_image_t *img = (const cd_image_t *) local;
    int               len = 0;

    image_log(img->log, "img->tracks_num = %i\n", img->tracks_num);

    for (int i = 0; i < img->tracks_num; i++) {
        const track_t *ct = &(img->tracks[i]);
#ifdef ENABLE_IMAGE_LOG
        int old_len = len;
#endif
        buffer[len++] = ct->session;                  /* Session number. */
        buffer[len++] = ct->attr;                     /* Track ADR and Control. */
        buffer[len++] = ct->tno;                      /* TNO (always 0). */
        buffer[len++] = ct->point;                    /* Point (track number). */
        for (int j = 0; j < 4; j++)
            buffer[len++] = ct->extra[j];
        buffer[len++] = (ct->idx[1].start / 75) / 60;
        buffer[len++] = (ct->idx[1].start / 75) % 60;
        buffer[len++] = ct->idx[1].start % 75;
        image_log(img->log, "%i: %02X %02X %02X %02X %02X %02X %02X\n", i,
                  buffer[old_len], buffer[old_len + 1],
                  buffer[old_len + 2], buffer[old_len + 3],
                  buffer[old_len + 8], buffer[old_len + 9],
                  buffer[old_len + 10]);
    }

    *num = img->tracks_num;
}

static int
image_read_sector(const void *local, uint8_t *buffer,
                  const uint32_t sector)
{
    const cd_image_t *img    = (const cd_image_t *) local;
    cdrom_t          *dev    = (cdrom_t *) img->dev;
    int               m      = 0;
    int               s      = 0;
    int               f      = 0;
    int               ret    = 0;
    uint32_t          lba    = sector;
    int               track;
    int               index;
    uint8_t           q[16]  = { 0x00 };
    uint8_t          *buf    = buffer;

    if (sector == 0xffffffff)
        lba = img->dev->seek_pos;

    const uint64_t sect   = (uint64_t) lba;

    image_get_track_and_index(img, lba, &track, &index);
    if (track < 0)
        return 0;

    const track_t       *trk          = &(img->tracks[track]);
    const track_index_t *idx          = &(trk->idx[index]);
    int                   stored       = idx->type >= INDEX_NORMAL;
    uint8_t               subch_type   = trk->subch_type;
    const blindwrite_block_t *block    = NULL;
    if (img->blindwrite_blocks != NULL) {
        block = blindwrite_find_block(img, (int32_t) lba);
        stored = ((block != NULL) && (blindwrite_data_size(block->stride) == trk->sector_size));
        if (!stored && index != 0)
            return 0;
        if (stored)
            subch_type = block->stride == 2448 ? 0x08 : (block->stride == 2368 ? 0x10 : 0);
    }
    const int            track_is_raw = ((trk->sector_size == RAW_SECTOR_SIZE) ||
                                         (trk->sector_size == 2448));
    const uint64_t       seek         = ((((sect + 150) - idx->start) + idx->file_start) *
                                         trk->sector_size) + trk->skip;

    if (track >= 0) {
        /* Signal CIRC error to the guest if sector is bad. */
        ret = image_is_sector_bad(img, lba) ? -1 : 1;

        if (ret > 0) {
            uint64_t       offset = 0ULL;

            image_log(img->log, "cdrom_read_sector(%08X): track %02X, index %02X, %016"
                      PRIX64 ", %i, %i, %i, %i, 0x%llX\n",
                      lba, track, index, idx->start, trk->sector_size, track_is_raw,
                      trk->mode, trk->form, seek);

            memset(buffer, 0x00, 2448);

            if ((trk->attr & 0x04) && (!stored || !track_is_raw)) {
                offset += 16ULL;

                /* Construct the header. */
                memset(buffer + 1, 0xff, 10);
                buffer += 12;
                FRAMES_TO_MSF(lba + 150, &m, &s, &f);
                /* These have to be BCD. */
                buffer[0] = bin2bcd(m & 0xff);
                buffer[1] = bin2bcd(s & 0xff);
                buffer[2] = bin2bcd(f & 0xff);
                /* Data, should reflect the actual sector type. */
                buffer[3] = trk->mode;
                buffer += 4;
                if (trk->form >= 1 && trk->mode == 2) {
                    offset += 8ULL;

                    /* Construct the CD-I/XA sub-header. */
                    buffer[2] = buffer[6] = (trk->form - 1) << 5;
                    buffer += 8;
                }
            }

            if (stored && block != NULL) {
                const uint64_t pos = block->offset + ((int32_t) lba - block->start) * block->stride;
                ret = block->file->read(block->file, buffer, pos, block->stride);
                if (ret > 0 && block->stride == 2448) {
                    uint8_t linear[96];
                    memcpy(linear, buf + 2352, sizeof(linear));
                    cdrom_interleave_subch(buf + 2352, linear);
                }
            } else if (stored)
                /* Read the data from the file. */
                ret = idx->file->read(idx->file, buffer, seek, trk->sector_size);
            else
                /* Index is not in the file, no read to fail here. */
                ret = 1;

            if ((ret > 0) && (trk->attr & 0x04) && (!stored || !track_is_raw) &&
                !(stored && block != NULL && trk->sector_size == 2336)) {
                uint32_t crc;

                if ((trk->mode == 1) && !img->data_tracks_scrambled) {
                    /* cdrom.c adds EDC/ECC only when a read needs it. */
                    ret = 2;
                } else if ((trk->mode == 2) && (trk->form == 1)) {
                    crc = cdrom_crc32(0xffffffff, &(buf[16]), 2056) ^ 0xffffffff;
                    memcpy(&(buf[2072]), &crc, 4);
                } else if ((trk->mode == 2) && (trk->form == 2)) {
                    crc = cdrom_crc32(0xffffffff, &(buf[16]), 2332) ^ 0xffffffff;
                    memcpy(&(buf[2348]), &crc, 4);
                } else {
                    crc = cdrom_crc32(0xffffffff, buf, 2064) ^ 0xffffffff;
                    memcpy(&(buf[2064]), &crc, 4);
                }

                int m2f1 = (trk->mode == 2) && (trk->form == 1);

                if (((trk->mode == 1) && (ret == 1)) || m2f1) {
                    /* Compute ECC P code. */
                    cdrom_compute_ecc_block(dev, &(buf[2076]), &(buf[12]), 86, 24, 2, 86, m2f1);

                    /* Compute ECC Q code. */
                    cdrom_compute_ecc_block(dev, &(buf[2248]), &(buf[12]), 52, 43, 86, 88, m2f1);
                }
            }

            if ((ret > 0) && (!stored || subch_type != 0x08)) {
                buffer -= offset;

                if (subch_type == 0x10)
                    memcpy(q, &(buffer[2352]), 12);
                else {
                    /* Construct Q. */
                    q[0] = (trk->attr >> 4) | ((trk->attr & 0xf) << 4);
                    q[1] = bin2bcd(trk->point);
                    q[2] = bin2bcd(index);
                    const uint64_t track_start = trk->idx[1].start;
                    const uint64_t frame = (uint32_t) (lba + 150);
                    /* Track-relative time counts down through index 00 and up from index 01. */
                    const int32_t relative = (index == 0) ? (track_start - frame - 1) :
                                                           (frame - track_start);
                    FRAMES_TO_MSF(relative, &m, &s, &f);
                    q[3] = bin2bcd(m & 0xff);
                    q[4] = bin2bcd(s & 0xff);
                    q[5] = bin2bcd(f & 0xff);
                    FRAMES_TO_MSF(lba + 150, &m, &s, &f);
                    q[7] = bin2bcd(m & 0xff);
                    q[8] = bin2bcd(s & 0xff);
                    q[9] = bin2bcd(f & 0xff);

                    *(uint16_t*)(&q[10]) = bswap16(cdrom_crc16(0xffff, q, 10));
                }

                /* Construct raw subchannel data from Q only. */
                for (int i = 0; i < 12; i++)
                     for (int j = 0; j < 8; j++)
                          buffer[2352 + (i << 3) + j] = ((q[i] >> (7 - j)) & 0x01) << 6;
            }

            if (img->data_tracks_scrambled && (trk->attr & 0x4)) {
                for (int i = 0; i < 2352; i++) {
                    buffer[i] ^= cdrom_scramble_table[i];
                }
            }
        }

        if (img->sector_subs) {
            uint8_t deinterleaved_subch[96] = {};
            FRAMES_TO_MSF(lba + 150, &m, &s, &f);
            cdrom_deinterleave_subch(deinterleaved_subch, &buffer[2352]);

            for (int i = 0; i < img->sector_subs_size; i++) {
                if (img->sector_subs[i].m == bin2bcd(m)
                && img->sector_subs[i].s == bin2bcd(s)
                && img->sector_subs[i].f == bin2bcd(f)
                && img->sector_subs[i].type == 0x01) {
                    memcpy(&deinterleaved_subch[12], img->sector_subs[i].q, 10);

                    *(uint16_t*)(&deinterleaved_subch[12 + 10]) = bswap16(cdrom_crc16(0xffff, img->sector_subs[i].q, 10) ^ 0x8001);
                    cdrom_interleave_subch(&buffer[2352], deinterleaved_subch);
                    break;
                }
            }
        }

        if (img->subs_file) {
            if (!fseek(img->subs_file, lba * 96, SEEK_SET)) {
                uint8_t deinterleaved_subch[96] = { };
                if (fread(deinterleaved_subch, 1, 96, img->subs_file))
                    cdrom_interleave_subch(&buffer[2352], deinterleaved_subch);
            }
        }
    }

    return ret;
}

static uint8_t
image_get_track_type(const void *local, const uint32_t sector)
{
    const cd_image_t *img   = (cd_image_t *) local;
    const int         track = image_get_track(img, sector);
    const track_t *   trk   = &(img->tracks[track]);
    int               ret   = 0x00;

    if (image_is_track_audio(img, sector))
        ret = CD_TRACK_AUDIO;
    else if (track >= 0)  for (int i = 0; i < img->tracks_num; i++) {
        const track_t *ct = &(img->tracks[i]);
        const track_t *nt = &(img->tracks[i + 1]);

        if (ct->point == 0xa0) {
            const uint8_t first = (ct->idx[1].start / 75 / 60);
            const uint8_t last  = (nt->idx[1].start / 75 / 60);

            if ((trk->point >= first) && (trk->point <= last)) {
                ret = (ct->idx[1].start / 75) % 60;
                break;
            }
        }
    }

    return ret;
}

static uint32_t
image_get_last_block(const void *local)
{
    const cd_image_t *img = (const cd_image_t *) local;
    uint32_t          lb  = 0x00000000;

    if (img != NULL) {
        const track_t    *lo  = NULL;

        for (int i = (img->tracks_num - 1); i >= 0; i--) {
            if (img->tracks[i].point == 0xa2) {
                lo = &(img->tracks[i]);
                break;
            }
        }

        if (lo != NULL)
            /* Track starts are absolute CD frames (LBA + 150), while the
               get_last_block contract uses a zero-based logical block. */
            if (lo->idx[1].start > 150)
                lb = lo->idx[1].start - 151;
    }

    return lb;
}

static int
image_read_dvd_structure(const void *local, const uint8_t layer, const uint8_t format,
                         uint8_t *buffer, uint32_t *info)
{
    const cd_image_t *img = (const cd_image_t *) local;
    int               ret = 0;

    if (layer < img->has_dstruct) {
        switch (format) {
            case 0x00: /* Physical Format Information (PFI). */
                memcpy(buffer + 4, img->dstruct.layers[layer].f0, 2048);
                ret = 2048 + 2;
                break;
            case 0x01: /* DVD copyright information */
                memcpy(buffer + 4, img->dstruct.layers[layer].f1, 4);
                ret = 4 + 2;
                break;
            case 0x04: /* DVD disc manufacturing information. */
                memcpy(buffer + 4, img->dstruct.layers[layer].f4, 2048);
                ret = 2048 + 2;
                break;
        }
    }

    return ret;
}

static int
image_is_dvd(const void *local)
{
    const cd_image_t *img = (const cd_image_t *) local;

    return img->is_dvd;
}

static int
image_has_data(const void *local)
{
    const cd_image_t *img = (const cd_image_t *) local;

    return img->has_data;
}

static int
image_has_audio(const void *local)
{
    const cd_image_t *img = (const cd_image_t *) local;

    return img->has_audio;
}

static int
image_get_dpm(const void *local, const uint32_t sector, double *angle, double *density)
{
    const cd_image_t *img = (const cd_image_t *) local;

    if (img->dpm.data == NULL)
        return -1;

    return mds_dpm_get(&img->dpm, sector, angle, density);
}

static void
image_close(void *local)
{
    cd_image_t *img = (cd_image_t *) local;

    if (img != NULL) {
        image_clear_tracks(img);

        for (uint32_t i = 0; i < img->blindwrite_block_count; i++)
            bin_close(img->blindwrite_blocks[i].file);
        free(img->blindwrite_blocks);

        if (img->subs_file != NULL) {
            fclose(img->subs_file);
            img->subs_file = NULL;
        }

        image_log(img->log, "Log closed\n");

#ifndef IS_TEST
        log_close(img->log);
#endif
        img->log = NULL;

        if (img->bad_sectors != NULL)
            free(img->bad_sectors);

        mds_dpm_free(&img->dpm);

        free(img);

#ifndef IS_TEST
        if (temp_file[0] != 0x00) {
            remove(nvr_path(temp_file));
            temp_file[0] = 0x00;
        }
#endif
    }
}

static int
image_get_mcn(const void *local, uint8_t *mcn)
{
    const cd_image_t *img = (const cd_image_t *) local;

    /* An all-zero MCN means that no catalog number was supplied. */
    if (!img->mcn[0] || (strspn((const char *) img->mcn, "0") == 13))
        return 0;

    memcpy(mcn, img->mcn, 13);
    return 1;
}

static int
image_get_cd_media_type(const void *local)
{
    const cd_image_t *img = (const cd_image_t *) local;

    return img->cd_media_type;
}

static const cdrom_ops_t image_ops = {
    image_get_track_info,
    image_get_raw_track_info,
    image_read_sector,
    image_get_track_type,
    image_get_last_block,
    image_read_dvd_structure,
    image_is_dvd,
    image_has_audio,
    image_has_data,
    NULL,
    NULL,
    NULL,
    NULL,
    image_close,
    NULL,
    image_get_mcn,
    NULL,
    NULL,
    NULL,
    NULL,
    NULL,
    NULL,
    NULL,
    image_get_dpm,
    NULL,
    image_get_cd_media_type
};

#ifdef PHYSICAL_STORAGE
/* Emulation thread only. No handle or borrowed bytes reach the worker. */
ps_86o *cdrom_image_optics(unsigned id)
{
    if (id >= CDROM_NUM || cdrom[id].ops != &image_ops || !cdrom[id].local)
        return NULL;
    return ((cd_image_t *) cdrom[id].local)->optical;
}
#endif

/* Public functions. */
void *
image_open(cdrom_t *dev, const char *path)
{
    const char       *dot = strrchr(path, '.');
    const uintptr_t   ext = dot ? (uintptr_t) (path + strlen(path) - dot) : 0;
    cd_image_t      *img = (cd_image_t *) calloc(1, sizeof(cd_image_t));

    if (img != NULL) {
        int       ret;
        const int is_blindwrite = (dot && (!stricmp(dot, ".b5t") || !stricmp(dot, ".b6t")));
#ifndef IS_TEST
        const int is_ccd  = ((ext == 4) && !stricmp(path + strlen(path) - ext + 1, "CCD"));
#endif
        const int is_cue  = ((ext == 4) && !stricmp(path + strlen(path) - ext + 1, "CUE"));
        const int is_toc  = ((ext == 4) && !stricmp(path + strlen(path) - ext + 1, "TOC"));
        const int is_nrg  = ((ext == 4) && !stricmp(path + strlen(path) - ext + 1, "NRG"));
#ifndef IS_TEST
        const int is_mds  = ((ext == 4) && (!stricmp(path + strlen(path) - ext + 1, "MDS") ||
                                            !stricmp(path + strlen(path) - ext + 1, "MDX")));
#endif
        char      n[1024] = { 0 };

        sprintf(n, "CD-ROM %i Image", dev->id + 1);
#ifndef IS_TEST
        img->log          = log_open(n);
#endif

        img->dev          = dev;
        img->has_data     = 0;

        if ((strstr(path, "hsf://") == path) || (strstr(path, "udf://") == path)) {
            ret = image_load_iso(img, path);
#ifdef PHYSICAL_STORAGE
        } else if (dot && !stricmp(dot, ".86o")) {
            ret = image_load_86o(img, path);
#endif
        } else if (is_blindwrite || blindwrite_has_signature(path)) {
            ret = image_load_blindwrite(img, path);
#ifndef IS_TEST
        } else if (is_ccd) {
            ret = image_load_ccd(img, path);

            if (ret >= 1)
                img->is_dvd = 2;
#endif
        } else if (is_toc) {
            ret = image_load_toc(img, path);

            if (ret >= 2)
                img->has_audio = 0;
            else if (ret)
                img->has_audio = 1;

            if (ret >= 1)
                img->is_dvd = 2;
#ifndef IS_TEST
        } else if (is_mds) {
            ret = image_load_mds(img, path);

            if (ret >= 2)
                img->has_audio = 0;
            else if (ret)
                img->has_audio = 1;
#endif
        } else if (is_cue) {
            ret = image_load_cue(img, path);

            if (ret >= 2)
                img->has_audio = 0;
            else if (ret)
                img->has_audio = 1;

            if (ret >= 1)
                img->is_dvd = 2;
        } else if (is_nrg) {
            ret = image_load_nrg(img, path);

            if (ret >= 2)
                img->has_audio = 0;
            else if (ret)
                img->has_audio = 1;

            if (ret >= 1)
                img->is_dvd = 2;
        } else {
            ret = image_load_iso(img, path);

            if (ret) {
                img->has_audio = 0;
                img->is_dvd = 2;
            }
        }

        if (ret > 0) {
            if (img->is_dvd == 2) {
                uint32_t lb = image_get_last_block(img);
                if (lb < CD_MAX_SECTORS) img->is_dvd = 0;
                else if (lb < DVD_MAX_SECTORS) img->is_dvd = 1;
                else {
                    /* Blu-ray unless the drive reads HD DVD alone. */
                    if (cdrom_is_hd_dvd(dev->type) && !cdrom_is_bd(dev->type))
                        img->is_dvd = 2;
                    else
                        img->is_dvd = 3;   /* Blu-ray */
                }
            }

            dev->ops = &image_ops;
        } else {
#ifndef IS_TEST
#ifdef ENABLE_IMAGE_LOG
            log_warning(img->log, "Unable to load CD-ROM image: %s\n", path);
#else
            warning(plat_get_string(STRING_CDROM_LOAD_IMAGE_ERROR), path);
#endif
#endif

            image_close(img);
            img = NULL;
        }
    }

    return img;
}
