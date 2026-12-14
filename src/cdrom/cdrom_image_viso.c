/*
 * 86Box    A hypervisor and IBM PC system emulator that specializes in
 *          running old operating systems and software designed for IBM
 *          PC systems and compatibles from 1981 through fairly recent
 *          system designs based on the PCI bus.
 *
 *          This file is part of the 86Box distribution.
 *
 *          Virtual ISO CD-ROM image back-end.
 *
 * Authors: RichardG, <richardg867@gmail.com>
 *
 *          Copyright 2022 RichardG.
 */
#ifndef _LARGEFILE_SOURCE
#    define _LARGEFILE_SOURCE
#endif
#ifndef _LARGEFILE64_SOURCE
#    define _LARGEFILE64_SOURCE
#endif
#define __STDC_FORMAT_MACROS
#include <ctype.h>
#include <inttypes.h>
#ifdef IMAGE_VISO_LOG
#include <stdarg.h>
#endif
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/types.h>
#include <time.h>
#include <86box/86box.h>
#include <86box/cdrom.h>
#include <86box/cdrom_image.h>
#include <86box/cdrom_image_viso.h>
#include <86box/log.h>
#include <86box/path.h>
#include <86box/plat.h>
#include <86box/plat_dir.h>
#include <86box/bswap.h>
#include <86box/version.h>
#include <86box/nvr.h>
#include <86box/crc.h>

#include <86box/media_archive.h>
#include <86box/fs_name.h>
#include <86box/civil_time.h>

#define VISO_SKIP(p, n)         \
    {                           \
        memset((p), 0x00, (n)); \
        (p) += (n);             \
    }
#define VISO_TIME_VALID(t) ((t) > 0)

/* ISO 9660 defines "both endian" data formats, which
   are stored as little endian followed by big endian. */
#define VISO_LBE_16(p, x)                \
    {                                    \
        AS_U16(p[0]) = cpu_to_le16((x)); \
        AS_U16(p[2]) = cpu_to_be16((x)); \
        (p) += 4;                        \
    }
#define VISO_LBE_32(p, x)                \
    {                                    \
        AS_U32(p[0]) = cpu_to_le32((x)); \
        AS_U32(p[4]) = cpu_to_be32((x)); \
        (p) += 8;                        \
    }

#define VISO_SECTOR_SIZE COOKED_SECTOR_SIZE
#define VISO_OPEN_FILES  32

enum {
    VISO_CHARSET_D = 0,
    VISO_CHARSET_A,
    VISO_CHARSET_FN,
    VISO_CHARSET_ANY
};

enum {
    VISO_DIR_CURRENT = 0,
    VISO_DIR_CURRENT_ROOT,
    VISO_DIR_PARENT,
    VISO_DIR_REGULAR,
    VISO_DIR_JOLIET
};

/* Format flags are defined in cdrom_image_viso.h (VISO_FORMAT_*). */

typedef struct _viso_entry_ {
    union { /* save some memory */
        uint64_t pt_offsets[4];
        FILE    *file;
    };
    union {
        char     name_short[13];
        uint64_t dr_offsets[2];
        uint64_t data_offset;
    };
    uint16_t pt_idx;
    uint8_t  joliet_len;
    uint16_t *name_joliet;
    const media_archive_entry_t *archive_entry;

    struct {
        uint8_t  is_dir : 1;
        uint64_t size;
#ifdef PLAT_DIR_HAS_BIRTHTIME
        int64_t  birthtime;
#endif
        int64_t  mtime;
        int64_t  atime;
        int64_t  ctime;
    } stats;

    uint32_t udf_fe_lbn;
    uint32_t udf_subdir_count;
    uint64_t udf_fe_offset;
    uint64_t udf_uid;

    struct _viso_entry_ *parent, *next, *next_dir, *first_child;

    char *basename, path[];
} viso_entry_t;

typedef struct {
    uint64_t vol_size_offsets[2];
    uint64_t pt_meta_offsets[2];
    int      format;
    uint8_t  use_version_suffix : 1;
    size_t   metadata_sectors, tail_sectors, all_sectors, entry_map_size, sector_size, file_fifo_pos;
    uint8_t *metadata;
    uint8_t *tail_metadata;

    track_file_t   tf;
    viso_entry_t  *root_dir;
    viso_entry_t **entry_map;
    viso_entry_t  *file_fifo[VISO_OPEN_FILES];

    media_archive_t *archive; /* when mounting an archive */
} viso_t;

static const char rr_eid[]   = "RRIP_1991A"; /* identifiers used in ER field for Rock Ridge */
static const char rr_edesc[] = "THE ROCK RIDGE INTERCHANGE PROTOCOL PROVIDES SUPPORT FOR POSIX FILE SYSTEM SEMANTICS.";
static int        tz_offset_sec = 0;
static int8_t     tz_offset_iso = 0;

#ifdef IMAGE_VISO_LOG
int image_viso_do_log = IMAGE_VISO_LOG;

void
image_viso_log(void *priv, const char *fmt, ...)
{
    va_list ap;

    if (image_viso_do_log) {
        va_start(ap, fmt);
        log_out(priv, fmt, ap);
        va_end(ap);
    }
}
#else
#    define image_viso_log(priv, fmt, ...)
#endif

static size_t
viso_pread(void *ptr, const uint64_t offset, const size_t size,
           const size_t count, FILE *fp)
{
    const uint64_t cur_pos = ftello64(fp);
    size_t         ret     = 0;
    if (fseeko64(fp, offset, SEEK_SET) != -1)
        ret = fread(ptr, size, count, fp);
    fseeko64(fp, cur_pos, SEEK_SET);
    return ret;
}

static size_t
viso_pwrite(const void *ptr, const uint64_t offset, const size_t size,
            const size_t count, FILE *fp)
{
    const uint64_t cur_pos = ftello64(fp);
    size_t         ret     = 0;
    if (fseeko64(fp, offset, SEEK_SET) != -1)
        ret = fwrite(ptr, size, count, fp);
    fseeko64(fp, cur_pos, SEEK_SET);
    return ret;
}

#define VISO_WRITE_STR_FUNC(func, dst_type, src_type, converter)                    \
    static void                                                                     \
    func(dst_type *dest, const src_type *src, ssize_t buf_size, int charset)        \
    {                                                                               \
        src_type c;                                                                 \
        while (buf_size-- > 0) {                                                    \
            /* Interpret source codepoint. */                                       \
            c = *src++;                                                             \
            switch (c) {                                                            \
                case 0x00:                                                          \
                    /* Terminator, apply space padding. */                          \
                    while (buf_size-- >= 0)                                         \
                        *dest++ = converter(' ');                                   \
                    return;                                                         \
                                                                                    \
                case 'A' ... 'Z':                                                   \
                case '0' ... '9':                                                   \
                case '_':                                                           \
                    /* Valid on all sets. */                                        \
                    break;                                                          \
                                                                                    \
                case 'a' ... 'z':                                                   \
                    /* Convert to uppercase on D and A. */                          \
                    if (charset <= VISO_CHARSET_A)                                  \
                        c -= 'a' - 'A';                                             \
                    break;                                                          \
                                                                                    \
                case '!':                                                           \
                case '#':                                                           \
                case '$':                                                           \
                case '%':                                                           \
                case '&':                                                           \
                case '\'':                                                          \
                case '(':                                                           \
                case ')':                                                           \
                case '-':                                                           \
                case '@':                                                           \
                case '^':                                                           \
                case '`':                                                           \
                case '{':                                                           \
                case '}':                                                           \
                case '~':                                                           \
                    /* Valid on all sets (non-complying DOS characters). */         \
                    break;                                                          \
                                                                                    \
                case ' ':                                                           \
                case '"':                                                           \
                case '+':                                                           \
                case ',':                                                           \
                case '.':                                                           \
                case '<':                                                           \
                case '=':                                                           \
                case '>':                                                           \
                    /* Valid for A and filenames but not for D. */                  \
                    if (charset < VISO_CHARSET_A)                                   \
                        c = '_';                                                    \
                    break;                                                          \
                                                                                    \
                case '*':                                                           \
                case '/':                                                           \
                case ':':                                                           \
                case ';':                                                           \
                case '?':                                                           \
                    /* Valid for A but not for filenames or D. */                   \
                    if ((charset < VISO_CHARSET_A) || (charset == VISO_CHARSET_FN)) \
                        c = '_';                                                    \
                    break;                                                          \
                                                                                    \
                case 0x01 ... 0x1f:                                                 \
                case '\\':                                                          \
                    /* Not valid for D, A or filenames. */                          \
                    if (charset <= VISO_CHARSET_FN)                                 \
                        c = '_';                                                    \
                    break;                                                          \
                                                                                    \
                default:                                                            \
                    /* Not valid for D or A, but valid for filenames. */            \
                    if (charset < VISO_CHARSET_FN)                                  \
                        c = '_';                                                    \
                    break;                                                          \
            }                                                                       \
                                                                                    \
            /* Write destination codepoint with conversion function applied. */     \
            *dest++ = converter(c);                                                 \
        }                                                                           \
    }
VISO_WRITE_STR_FUNC(viso_write_string, uint8_t, char, )
VISO_WRITE_STR_FUNC(viso_write_wstring, uint16_t, uint16_t, cpu_to_be16)

static int
viso_fill_fn_short(char *data, const viso_entry_t *entry, viso_entry_t **entries)
{
    /* Trim leading dots. */
    const char *basename = entry->basename;
    while (basename[0] == '.')
        basename++;

    /* Collapse each UTF-8 sequence to one byte, which becomes one replacement character. */
    size_t   size = strlen(basename) + 1;
    uint32_t chars[size];
    char     collapsed[size];
    size_t   collapsed_len = fs_utf8_decode(chars, size, basename);
    for (size_t i = 0; i < collapsed_len; i++)
        collapsed[i] = (chars[i] < 0x80) ? chars[i] : 0x80;
    collapsed[collapsed_len] = '\0';
    int dots_trimmed         = basename != entry->basename;
    basename                 = collapsed;

    /* Get name and extension length. */
    const char *ext_pos = strrchr(basename, '.');
    size_t      name_len;
    size_t      ext_len;
    if (ext_pos) {
        name_len = ext_pos - basename;
        ext_len  = strlen(ext_pos);
    } else {
        name_len = strlen(basename);
        ext_len  = 0;
    }

    /* Copy name. */
    int name_copy_len = MIN(8, name_len);
    viso_write_string((uint8_t *) data, basename, name_copy_len, VISO_CHARSET_D);
    data[name_copy_len] = '\0';

    /* Copy extension to temporary buffer. */
    char ext[5]     = { 0 };
    int  force_tail = (name_len > 8) || (ext_len == 1) || dots_trimmed;
    if (ext_len > 1) {
        ext[0] = '.';
        if (ext_len > 4) {
            ext_len    = 4;
            force_tail = 1;
        }
        viso_write_string((uint8_t *) &ext[1], &ext_pos[1], ext_len - 1, VISO_CHARSET_D);
    }

    /* Check if this filename is unique, and add a tail if required, while also adding the extension. */
    char tail[16];
    for (int i = force_tail; i <= 999999; i++) {
        /* Add tail to the filename if this is not the first run. */
        int tail_len = -1;
        if (i) {
            tail_len = snprintf(tail, sizeof(tail), "~%d", i);
            memcpy(&data[MIN(name_copy_len, 8 - tail_len)], tail, (size_t) tail_len + 1);
        }

        /* Add extension to the filename if present. */
        if (ext[0])
            memcpy(&data[strlen(data)], ext, strlen(ext) + 1);

        /* Go through files in this directory to make sure this filename is unique. */
        for (size_t j = 0; entries[j] != entry; j++) {
            /* Flag and stop if this filename was seen. */
            if (!strcmp(data, entries[j]->name_short)) {
                tail_len = 0;
                break;
            }
        }

        /* Stop if this is an unique name. */
        if (tail_len)
            return 0;
    }
    return 1;
}

static size_t
viso_fill_fn_rr(uint8_t *data, const viso_entry_t *entry, size_t max_len)
{
    /* Trim filename to max_len if required. */
    size_t len = strlen(entry->basename);
    if (len <= max_len) {
        viso_write_string(data, entry->basename, len, VISO_CHARSET_FN);
        return len;
    }

    /* Relocate extension if the original name exceeds the maximum length. */
    const char *ext     = entry->stats.is_dir ? NULL : strrchr(entry->basename, '.'); /* do this on files only */
    size_t      ext_len = 0;
    if (ext > entry->basename) {
        ext_len = strlen(ext);
        if (ext_len >= max_len)
            ext_len = max_len - 1; /* don't create a dotfile where there isn't one */
        ext_len = fs_utf8_fit(ext, ext_len);
    }
    size_t stem = fs_utf8_fit(entry->basename, max_len - ext_len);
    if (!stem) {
        ext_len = 0;
        stem    = fs_utf8_fit(entry->basename, max_len);
    }

    viso_write_string(data, entry->basename, stem, VISO_CHARSET_FN);
    if (ext_len)
        viso_write_string(data + stem, ext, ext_len, VISO_CHARSET_FN);
    return stem + ext_len;
}

/* Joliet names fill the directory record, which can't be longer than 255 bytes. */
#define VISO_JOLIET_MAX_LEN ((254 - 33) / 2)

static const fs_long_name_rules_t viso_joliet_rules[2] = {
    { .forbidden = "*/:;?\\", .max = VISO_JOLIET_MAX_LEN, .keep_ext = 1 }, /* files */
    { .forbidden = "*/:;?\\", .max = VISO_JOLIET_MAX_LEN, .keep_ext = 0 }  /* directories */
};

/* Gives every entry of a directory a Joliet name, numbering names that only differ by case,
   as Windows can't tell them apart. */
static int
viso_name_joliet(viso_entry_t **entries, size_t count)
{
    fs_name_set_t set;
    int           ret = 0;

    if (!fs_name_set_init(&set, count))
        return 0;
    for (size_t i = 0; i < count; i++) {
        const fs_long_name_rules_t *rules = &viso_joliet_rules[entries[i]->stats.is_dir];
        int                         len   = 0;
        entries[i]->name_joliet           = fs_long_name(entries[i]->basename, rules, &len);
        if (!entries[i]->name_joliet || !fs_name_set_add_unique(&set, &entries[i]->name_joliet, &len, rules))
            goto end;
        entries[i]->joliet_len = len;
    }
    ret = 1;
end:
    fs_name_set_free(&set);
    return ret;
}

static size_t
viso_fill_fn_joliet(uint16_t *data, const viso_entry_t *entry) /* note: returns a byte size */
{
    for (int i = 0; i < entry->joliet_len; i++)
        data[i] = cpu_to_be16(entry->name_joliet[i]);
    return entry->joliet_len * 2;
}

static int
viso_fill_time(uint8_t *data, int64_t time, int format, int longform)
{
    civil_time_t civil;
    civil_time_from_seconds(time + tz_offset_sec, &civil);
    int64_t year = civil.year;
    int     mon  = civil.month;
    int     day  = civil.day;
    int     hour = civil.hour;
    int     min  = civil.minute;
    int     sec  = civil.second;
    int     csec = 0;

    /* Clamp to supported ranges. */
    if (UNLIKELY(year < (UNLIKELY(longform) ? 0 : 1900))) {
        year = UNLIKELY(longform) ? 0 : 1900;
        mon  = day = 1;
        hour = min = sec = 0;
    } else if (UNLIKELY(year > (UNLIKELY(longform) ? 9999 : 2155))) {
        year = UNLIKELY(longform) ? 9999 : 2155;
        mon  = 12;
        day  = 31;
        hour = 23;
        min  = sec = 59;
        csec = 99;
    }

    /* Generate timestamp. */
    uint8_t *p = data;
    if (UNLIKELY(longform)) {
        p += 16;
        snprintf((char *) data, p - data + 1, "%04u%02u%02u%02u%02u%02u%02u",
                 (unsigned) year, mon, day, hour, min, sec, csec);
    } else {
        *p++ = (uint8_t) (year - 1900); /* year since 1900 */
        *p++ = (uint8_t) mon;           /* month */
        *p++ = (uint8_t) day;           /* day */
        *p++ = (uint8_t) hour;          /* hour */
        *p++ = (uint8_t) min;           /* minute */
        *p++ = (uint8_t) sec;           /* second */
    }
    if (LIKELY(format & VISO_FORMAT_ISO))
        *p++ = tz_offset_iso; /* timezone (ISO only) */

    return p - data;
}

static int
viso_fill_dir_record(uint8_t *data, viso_entry_t *entry, viso_t *viso, int type)
{
    uint8_t *p = data;
    uint8_t *q;
    uint8_t *r;

    *p++ = 0;                             /* size (filled in later) */
    *p++ = 0;                             /* extended attribute length */
    VISO_SKIP(p, 8);                      /* sector offset */
    VISO_LBE_32(p, (uint32_t) MIN(entry->stats.size, (uint64_t) UINT32_MAX)); /* size (filled in later if this is a directory) */
    p += viso_fill_time(p, entry->stats.mtime, viso->format, 0); /* time */
    *p++ = entry->stats.is_dir ? 0x02 : 0x00;                    /* flags */

    VISO_SKIP(p, 2 + !(viso->format & VISO_FORMAT_ISO)); /* file unit size (reserved on HSF), interleave gap size (HSF/ISO) and skip factor (HSF only) */
    VISO_LBE_16(p, 1);                                   /* volume sequence number */

    switch (type) {
        case VISO_DIR_CURRENT:
        case VISO_DIR_CURRENT_ROOT:
        case VISO_DIR_PARENT:
            *p++ = 1;                                 /* file ID length */
            *p++ = (type == VISO_DIR_PARENT) ? 1 : 0; /* magic value corresponding to . or .. */

            /* Fill Rock Ridge Extension Record for the root directory's . entry. */
            if ((type == VISO_DIR_CURRENT_ROOT) && (viso->format & VISO_FORMAT_RR)) {
                *p++ = 'E';
                *p++ = 'R';
                *p++ = 8 + (sizeof(rr_eid) - 1) + (sizeof(rr_edesc) - 1); /* length */
                *p++ = 1;                                                 /* version */

                *p++ = sizeof(rr_eid) - 1;   /* ID length */
                *p++ = sizeof(rr_edesc) - 1; /* description length */
                *p++ = 0;                    /* source length (source is recommended but won't fit here) */
                *p++ = 1;                    /* extension version */

                memcpy(p, rr_eid, sizeof(rr_eid) - 1); /* ID */
                p += sizeof(rr_eid) - 1;
                memcpy(p, rr_edesc, sizeof(rr_edesc) - 1); /* description */
                p += sizeof(rr_edesc) - 1;

                goto pad_susp;
            }
            break;

        case VISO_DIR_REGULAR:
            q = p++; /* save file ID length location for later */

            *q = strlen(entry->name_short);
            memcpy(p, entry->name_short, *q); /* file ID */
            p += *q;
            if (viso->use_version_suffix && !entry->stats.is_dir) {
                *p++ = ';'; /* version suffix for files (ISO only, except for Windows NT SETUPLDR.BIN El Torito hack) */
                *p++ = '1';
                *q += 2;
            }

            if (!(*q & 1)) /* padding for even file ID lengths */
                *p++ = 0;

            /* Fill Rock Ridge data. */
            if (viso->format & VISO_FORMAT_RR) {
                *p++ = 'R'; /* RR = present Rock Ridge entries (only documented by RRIP revision 1.09!) */
                *p++ = 'R';
                *p++ = 5; /* length */
                *p++ = 1; /* version */

                q = p++; /* save Rock Ridge flags location for later */

                int times =
#ifdef PLAT_DIR_HAS_BIRTHTIME
                    (VISO_TIME_VALID(entry->stats.birthtime) << 0) | /* creation */
#endif
                    (VISO_TIME_VALID(entry->stats.mtime) << 1) | /* modify */
                    (VISO_TIME_VALID(entry->stats.atime) << 2) | /* access */
                    (VISO_TIME_VALID(entry->stats.ctime) << 3);  /* attributes */
                if (times) {
                    *q |= 0x80; /* TF = timestamps */
                    *p++ = 'T';
                    *p++ = 'F';
                    r    = p; /* save length location for later */
                    *p++ = 2; /* length (added to later) */
                    *p++ = 1; /* version */

                    *p++ = times; /* flags (implementation note: longform times are broken in Linux <6.16) */
#ifdef PLAT_DIR_HAS_BIRTHTIME
                    if (times & (1 << 0))
                        p += viso_fill_time(p, entry->stats.birthtime, viso->format, 0); /* creation */
#endif
                    if (times & (1 << 1))
                        p += viso_fill_time(p, entry->stats.mtime, viso->format, 0); /* modify */
                    if (times & (1 << 2))
                        p += viso_fill_time(p, entry->stats.atime, viso->format, 0); /* access */
                    if (times & (1 << 3))
                        p += viso_fill_time(p, entry->stats.ctime, viso->format, 0); /* attributes */

                    *r += p - r; /* add to length */
                }

                *q |= 0x08; /* NM = alternate name */
                *p++ = 'N';
                *p++ = 'M';
                r    = p; /* save length location for later */
                *p++ = 2; /* length (added to later) */
                *p++ = 1; /* version */

                *p++ = 0;                                         /* flags */
                p += viso_fill_fn_rr(p, entry, 254 - (p - data)); /* name */

                *r += p - r; /* add to length */
pad_susp:
                if ((p - data) & 1) /* padding for odd SUSP section lengths */
                    *p++ = 0;
            }
            break;

        case VISO_DIR_JOLIET:
            q = p++; /* save file ID length location for later */

            *q = viso_fill_fn_joliet((uint16_t *) p, entry);
            p += *q;

            if (!(*q & 1)) /* padding for even file ID lengths */
                *p++ = 0;
            break;

        default:
            break;
    }

    if (UNLIKELY((p - data) > 255))
#ifdef IMAGE_VISO_LOG
        fatal("VISO: Directory record overflow (%" PRIuPTR ") on entry %08" PRIXPTR "\n", (uintptr_t) (p - data), (uintptr_t) entry);
#else
        data[0] = 255;
#endif
    else
        data[0] = p - data; /* length */
    return data[0];
}

static void
viso_fill_stats(viso_entry_t *entry, plat_dir_t *context, int format)
{
    if (plat_dir_is_dir(context)) {
        entry->stats.is_dir = 1;
    } else {
        uint64_t size = plat_dir_get_size(context);
        entry->stats.size = (format & VISO_FORMAT_UDF) ? size : MIN(size, (uint64_t) UINT32_MAX);
    }
    entry->stats.mtime = plat_dir_get_mtime(context);
    if (LIKELY(format & VISO_FORMAT_RR)) {
        entry->stats.atime = plat_dir_get_atime(context);
        entry->stats.ctime = plat_dir_get_ctime(context);
#ifdef PLAT_DIR_HAS_BIRTHTIME
        entry->stats.birthtime = plat_dir_get_birthtime(context);
#endif
    }
}

static int
viso_compare_entries(const void *a, const void *b)
{
    return strcmp((*((viso_entry_t **) a))->name_short, (*((viso_entry_t **) b))->name_short);
}

/* Archives are extracted to a temporary file, as most formats can't seek inside their files. */
static int
viso_archive_open(viso_t *viso, const char *filename)
{
    viso->archive = media_archive_open(filename);
    return viso->archive && media_archive_extract_all(viso->archive);
}

int
viso_read(void *priv, uint8_t *buffer, uint64_t seek, size_t count)
{
    track_file_t *tf   = (track_file_t *) priv;
    viso_t       *viso = (viso_t *) tf->priv;
    const uint64_t length = viso_get_length(priv);
    if (seek > length || count > length - seek)
        return -1;

    /* Handle reads in a sector by sector basis. */
    while (count > 0) {
        /* Determine the current sector, offset and remainder. */
        size_t sector        = seek / viso->sector_size;
        size_t sector_offset = seek % viso->sector_size;
        size_t sector_remain = MIN(count, viso->sector_size - sector_offset);

        /* Handle sector. */
        if (sector < viso->metadata_sectors) {
            /* Copy metadata. */
            memcpy(buffer, viso->metadata + seek, sector_remain);
        } else if (viso->tail_sectors && (sector >= (viso->all_sectors - viso->tail_sectors))) {
            /* Copy trailing metadata (e.g. UDF backup AVDP). */
            size_t tail_idx = sector - (viso->all_sectors - viso->tail_sectors);
            memcpy(buffer, viso->tail_metadata + (tail_idx * viso->sector_size) + sector_offset, sector_remain);
        } else {
            size_t read = 0;

            /* Get the file entry corresponding to this sector. */
            viso_entry_t *entry = viso->entry_map[sector - viso->metadata_sectors];
            if (entry && entry->archive_entry) {
                const uint64_t offset = seek - entry->data_offset;
                if (offset < entry->stats.size)
                    read = MIN(sector_remain, entry->stats.size - offset);
                if (!media_archive_read(viso->archive, entry->archive_entry, offset, buffer, read))
                    return -1;
            } else if (entry) {
                /* Open file if it's not already open. */
                if (!entry->file) {
                    /* Close any existing FIFO entry's file. */
                    viso_entry_t *other_entry = viso->file_fifo[viso->file_fifo_pos];
                    if (other_entry && other_entry->file) {
                        image_viso_log(viso->tf.log, "Closing [%s]...\n", other_entry->path);
                        fclose(other_entry->file);
                        other_entry->file = NULL;
                        image_viso_log(viso->tf.log, "Done\n");
                    }

                    /* Open file. */
                    image_viso_log(viso->tf.log, "Opening [%s]...\n", entry->path);
                    if ((entry->file = fopen(entry->path, "rb"))) {
                        image_viso_log(viso->tf.log, "Done\n");

                        /* Add this entry to the FIFO. */
                        viso->file_fifo[viso->file_fifo_pos++] = entry;
                        viso->file_fifo_pos &= (sizeof(viso->file_fifo) / sizeof(viso->file_fifo[0])) - 1;
                    } else {
                        image_viso_log(viso->tf.log, "Failed\n");

                        /* Clear any existing FIFO entry. */
                        viso->file_fifo[viso->file_fifo_pos] = NULL;
                    }
                }

                /* Read data. */
                if (!entry->file || (fseeko64(entry->file, seek - entry->data_offset, SEEK_SET) == -1))
                    return -1;
                read = fread(buffer, 1, sector_remain, entry->file);
                if (sector_remain && !read)
                    return -1;
            }

            /* Fill remainder with 00 bytes if required. */
            if (read < sector_remain)
                memset(buffer + read, 0x00, sector_remain - read);
        }

        /* Move on to the next sector. */
        buffer += sector_remain;
        seek += sector_remain;
        count -= sector_remain;
    }

    return 1;
}

uint64_t
viso_get_length(void *priv)
{
    track_file_t       *tf   = (track_file_t *) priv;
    const viso_t       *viso = (viso_t *) tf->priv;

    return ((uint64_t) viso->all_sectors) * viso->sector_size;
}

void
viso_close(void *priv)
{
    track_file_t *tf   = (track_file_t *) priv;
    viso_t       *viso = (viso_t *) tf->priv;

    if (viso == NULL)
        return;

    image_viso_log(viso->tf.log, "close()\n");

    /* De-allocate everything. */
    if (tf->fp) {
        fclose(tf->fp);
#ifdef IMAGE_VISO_LOG
        if (stricmp(path_get_extension(viso->tf.fn), "iso"))
#endif
            remove(nvr_path(viso->tf.fn));
    }

    for (size_t i = 0; i < VISO_OPEN_FILES; i++) {
        if (viso->file_fifo[i] && viso->file_fifo[i]->file)
            fclose(viso->file_fifo[i]->file);
    }

    viso_entry_t *entry = viso->root_dir;
    viso_entry_t *next_entry;
    while (entry) {
        next_entry = entry->next;
        free(entry->name_joliet);
        free(entry);
        entry = next_entry;
    }

    if (viso->metadata)
        free(viso->metadata);
    if (viso->tail_metadata)
        free(viso->tail_metadata);
    if (viso->entry_map)
        free(viso->entry_map);

    media_archive_close(viso->archive);

    if (tf->log != NULL)
        log_close(tf->log);

    free(viso);
}

const char *
viso_strip_prefix(const char *path, int *format_out)
{
    /* UDF is opt-in (udf://): NT 5+ guests read it in preference to Joliet. */
    int fmt = VISO_FORMAT_ISO | VISO_FORMAT_JOLIET | VISO_FORMAT_RR;

    if (path != NULL) {
        if (strstr(path, "hsf://") == path) {
            fmt  = VISO_FORMAT_HSF;
            path += 6;
        } else if (strstr(path, "udf://") == path) {
            fmt  = VISO_FORMAT_UDF;
            path += 6;
        }
    }

    if (format_out != NULL)
        *format_out = fmt;

    return path;
}

/* ==================== ECMA-167 / OSTA UDF 1.02 Helpers ==================== */

#define UDF_MVDS_LBA       32u
#define UDF_RVDS_LBA       48u
#define UDF_VDS_SECTORS    16u
#define UDF_LVID_LBA       64u
#define UDF_AVDP_LBA       256u
#define UDF_MAX_EXTENT_LEN 0x3ffff800u /* Max length in one short_ad (1 GiB - 2048) */

static uint16_t udf_crc_table[256];
static int      udf_crc_ready = 0;

static uint16_t
udf_crc16(const uint8_t *data, size_t len)
{
    crc_t crc;

    if (!udf_crc_ready) {
        crc16_setup(udf_crc_table, 0x1021);
        udf_crc_ready = 1;
    }

    crc.word = 0x0000;
    for (size_t i = 0; i < len; i++)
        crc16_calc(udf_crc_table, data[i], &crc);

    return crc.word;
}

static void
udf_write_tag(uint8_t *buf, const uint16_t tag_id, const uint32_t tag_loc, const uint16_t crc_len)
{
    uint16_t crc = udf_crc16(buf + 16, crc_len);
    uint8_t  sum = 0;

    AS_U16(buf[0])  = cpu_to_le16(tag_id);
    AS_U16(buf[2])  = cpu_to_le16(2);       /* Descriptor Version = 2 (UDF 1.02) */
    buf[4]          = 0;                    /* Tag Checksum (computed below) */
    buf[5]          = 0;                    /* Reserved */
    AS_U16(buf[6])  = cpu_to_le16(1);       /* Tag Serial Number */
    AS_U16(buf[8])  = cpu_to_le16(crc);     /* Descriptor CRC */
    AS_U16(buf[10]) = cpu_to_le16(crc_len); /* Descriptor CRC Length */
    AS_U32(buf[12]) = cpu_to_le32(tag_loc); /* Tag Location */

    for (int i = 0; i < 16; i++) {
        if (i != 4)
            sum = (uint8_t) (sum + buf[i]);
    }
    buf[4] = sum;
}

static void
udf_write_timestamp(uint8_t *buf, const int64_t ts)
{
    civil_time_t ct;
    int          tz_min = tz_offset_sec / 60;
    uint16_t     type_tz;

    if (tz_min < -1440 || tz_min > 1440)
        tz_min = 0;

    civil_time_from_seconds(ts + tz_offset_sec, &ct);
    type_tz = (uint16_t) ((1 << 12) | ((uint16_t) tz_min & 0x0fff));

    AS_U16(buf[0]) = cpu_to_le16(type_tz);
    AS_U16(buf[2]) = cpu_to_le16((uint16_t) ct.year);
    buf[4]         = (uint8_t) ct.month;
    buf[5]         = (uint8_t) ct.day;
    buf[6]         = (uint8_t) ct.hour;
    buf[7]         = (uint8_t) ct.minute;
    buf[8]         = (uint8_t) ct.second;
    buf[9]         = 0;
    buf[10]        = 0;
    buf[11]        = 0;
}

static void
udf_write_charspec(uint8_t *buf)
{
    memset(buf, 0x00, 64);
    buf[0] = 0x00; /* CS0 */
    memcpy(buf + 1, "OSTA Compressed Unicode", 23);
}

static void
udf_write_regid(uint8_t *buf, const uint8_t flags, const char *id,
                const uint8_t *suffix, const size_t suffix_len)
{
    size_t id_len = strlen(id);

    memset(buf, 0x00, 32);
    buf[0] = flags;
    if (id_len > 23)
        id_len = 23;
    memcpy(buf + 1, id, id_len);
    if ((suffix != NULL) && (suffix_len > 0))
        memcpy(buf + 24, suffix, MIN(suffix_len, (size_t) 8));
}

static size_t
udf_encode_cs0(uint8_t *out, const size_t max_bytes, const char *utf8)
{
    uint32_t u32[256];
    size_t   n;
    int      need_16 = 0;

    if ((utf8 == NULL) || (utf8[0] == '\0') || (max_bytes < 2))
        return 0;

    n = fs_utf8_decode(u32, 255, utf8);
    for (size_t i = 0; i < n; i++) {
        if (u32[i] > 0xffff)
            u32[i] = '_';
        if (u32[i] > 0xff)
            need_16 = 1;
    }

    if (need_16) {
        size_t max_chars = (max_bytes - 1) / 2;
        if (n > max_chars)
            n = max_chars;
        out[0] = 0x10;
        for (size_t i = 0; i < n; i++) {
            out[1 + i * 2]     = (uint8_t) (u32[i] >> 8);
            out[1 + i * 2 + 1] = (uint8_t) (u32[i] & 0xff);
        }
        return 1 + n * 2;
    } else {
        size_t max_chars = max_bytes - 1;
        if (n > max_chars)
            n = max_chars;
        out[0] = 0x08;
        for (size_t i = 0; i < n; i++)
            out[1 + i] = (uint8_t) u32[i];
        return 1 + n;
    }
}

static void
udf_write_dstring(uint8_t *buf, const size_t field_len, const char *utf8)
{
    memset(buf, 0x00, field_len);
    if (field_len < 2)
        return;

    size_t enc = udf_encode_cs0(buf, field_len - 1, utf8);
    if (enc > 0)
        buf[field_len - 1] = (uint8_t) enc;
}

static void
udf_write_vds(FILE *fp, const uint32_t vds_start, const char *vol_id, const int64_t now,
              const uint32_t part_start, const uint32_t part_len, const uint32_t lvid_lba)
{
    uint8_t        sec[VISO_SECTOR_SIZE];
    const uint8_t  udf102_domain[3] = { 0x02, 0x01, 0x03 }; /* rev 1.02, hard+soft WP */
    const uint8_t  udf102_lvinfo[2] = { 0x02, 0x01 };
    const uint8_t  udf_app_id[2]    = { 0x00, 0x00 };
    uint32_t       loc              = vds_start;

    /* 0: Primary Volume Descriptor (Tag 1) */
    memset(sec, 0x00, sizeof(sec));
    AS_U32(sec[16]) = cpu_to_le32(0); /* VolumeDescriptorSequenceNumber */
    AS_U32(sec[20]) = cpu_to_le32(0); /* PrimaryVolumeDescriptorNumber */
    udf_write_dstring(sec + 24, 32, vol_id);
    AS_U16(sec[56]) = cpu_to_le16(1); /* VolumeSequenceNumber */
    AS_U16(sec[58]) = cpu_to_le16(1); /* MaximumVolumeSequenceNumber */
    AS_U16(sec[60]) = cpu_to_le16(2); /* InterchangeLevel */
    AS_U16(sec[62]) = cpu_to_le16(2); /* MaximumInterchangeLevel */
    AS_U32(sec[64]) = cpu_to_le32(1); /* CharacterSetList */
    AS_U32(sec[68]) = cpu_to_le32(1); /* MaximumCharacterSetList */
    udf_write_dstring(sec + 72, 128, vol_id); /* VolumeSetIdentifier */
    udf_write_charspec(sec + 200);            /* DescriptorCharacterSet */
    udf_write_charspec(sec + 264);            /* ExplanatoryCharacterSet */
    udf_write_regid(sec + 344, 0, "*" EMU_NAME, udf_app_id, sizeof(udf_app_id));
    udf_write_timestamp(sec + 376, now);
    udf_write_regid(sec + 388, 0, "*" EMU_NAME " VISO", udf_app_id, sizeof(udf_app_id));
    udf_write_tag(sec, 1, loc, 512 - 16);
    viso_pwrite(sec, (uint64_t) loc * VISO_SECTOR_SIZE, VISO_SECTOR_SIZE, 1, fp);
    loc++;

    /* 1: Implementation Use Volume Descriptor (Tag 4) */
    memset(sec, 0x00, sizeof(sec));
    AS_U32(sec[16]) = cpu_to_le32(1);
    udf_write_regid(sec + 20, 0, "*UDF LV Info", udf102_lvinfo, sizeof(udf102_lvinfo));
    udf_write_charspec(sec + 52);                /* LVICharset */
    udf_write_dstring(sec + 116, 128, vol_id);   /* LogicalVolumeIdentifier */
    udf_write_regid(sec + 352, 0, "*" EMU_NAME " VISO", udf_app_id, sizeof(udf_app_id));
    udf_write_tag(sec, 4, loc, 512 - 16);
    viso_pwrite(sec, (uint64_t) loc * VISO_SECTOR_SIZE, VISO_SECTOR_SIZE, 1, fp);
    loc++;

    /* 2: Partition Descriptor (Tag 5) */
    memset(sec, 0x00, sizeof(sec));
    AS_U32(sec[16]) = cpu_to_le32(2);
    AS_U16(sec[20]) = cpu_to_le16(1); /* PartitionFlags: bit 0 = allocated */
    AS_U16(sec[22]) = cpu_to_le16(0); /* PartitionNumber = 0 */
    udf_write_regid(sec + 24, 0x02, "+NSR02", NULL, 0); /* PartitionContents */
    AS_U32(sec[184]) = cpu_to_le32(1);          /* AccessType = 1 (Read-Only) */
    AS_U32(sec[188]) = cpu_to_le32(part_start); /* PartitionStartingLocation */
    AS_U32(sec[192]) = cpu_to_le32(part_len);   /* PartitionLength */
    udf_write_regid(sec + 196, 0, "*" EMU_NAME " VISO", udf_app_id, sizeof(udf_app_id));
    udf_write_tag(sec, 5, loc, 512 - 16);
    viso_pwrite(sec, (uint64_t) loc * VISO_SECTOR_SIZE, VISO_SECTOR_SIZE, 1, fp);
    loc++;

    /* 3: Logical Volume Descriptor (Tag 6) */
    memset(sec, 0x00, sizeof(sec));
    AS_U32(sec[16]) = cpu_to_le32(3);
    udf_write_charspec(sec + 20);
    udf_write_dstring(sec + 84, 128, vol_id);
    AS_U32(sec[212]) = cpu_to_le32(VISO_SECTOR_SIZE); /* LogicalBlockSize */
    udf_write_regid(sec + 216, 0, "*OSTA UDF Compliant", udf102_domain, sizeof(udf102_domain));
    /* LogicalVolumeContentsUse (long_ad pointing to FSD at partition block 0, len 4096) */
    AS_U32(sec[248]) = cpu_to_le32(2 * VISO_SECTOR_SIZE);
    AS_U32(sec[252]) = cpu_to_le32(0); /* LBN 0 */
    AS_U16(sec[256]) = cpu_to_le16(0); /* Partition 0 */
    AS_U32(sec[264]) = cpu_to_le32(6); /* MapTableLength = 6 (1 Type 1 map) */
    AS_U32(sec[268]) = cpu_to_le32(1); /* NumberOfPartitionMaps = 1 */
    udf_write_regid(sec + 272, 0, "*" EMU_NAME " VISO", udf_app_id, sizeof(udf_app_id));
    /* IntegritySequenceExtent (extent_ad: len=4096, loc=lvid_lba) */
    AS_U32(sec[432]) = cpu_to_le32(2 * VISO_SECTOR_SIZE);
    AS_U32(sec[436]) = cpu_to_le32(lvid_lba);
    /* Partition Map #0: Type 1 (6 bytes at offset 440) */
    sec[440]         = 1;              /* PartitionMapType = 1 */
    sec[441]         = 6;              /* PartitionMapLength = 6 */
    AS_U16(sec[442]) = cpu_to_le16(1); /* VolumeSequenceNumber = 1 */
    AS_U16(sec[444]) = cpu_to_le16(0); /* PartitionNumber = 0 */
    udf_write_tag(sec, 6, loc, 446 - 16);
    viso_pwrite(sec, (uint64_t) loc * VISO_SECTOR_SIZE, VISO_SECTOR_SIZE, 1, fp);
    loc++;

    /* 4: Unallocated Space Descriptor (Tag 7) */
    memset(sec, 0x00, sizeof(sec));
    AS_U32(sec[16]) = cpu_to_le32(4);
    AS_U32(sec[20]) = cpu_to_le32(0); /* NumberOfAllocationDescriptors = 0 */
    udf_write_tag(sec, 7, loc, 24 - 16);
    viso_pwrite(sec, (uint64_t) loc * VISO_SECTOR_SIZE, VISO_SECTOR_SIZE, 1, fp);
    loc++;

    /* 5: Terminating Descriptor (Tag 8) */
    memset(sec, 0x00, sizeof(sec));
    udf_write_tag(sec, 8, loc, 512 - 16);
    viso_pwrite(sec, (uint64_t) loc * VISO_SECTOR_SIZE, VISO_SECTOR_SIZE, 1, fp);
}

static void
udf_write_lvid(FILE *fp, const uint32_t lvid_lba, const int64_t now,
               const uint32_t part_len, const uint32_t num_files,
               const uint32_t num_dirs, const uint64_t next_uid)
{
    uint8_t       sec[VISO_SECTOR_SIZE];
    const uint8_t udf_app_id[2] = { 0x00, 0x00 };

    memset(sec, 0x00, sizeof(sec));
    udf_write_timestamp(sec + 16, now);
    AS_U32(sec[28]) = cpu_to_le32(1); /* IntegrityType = 1 (Close) */
    /* LogicalVolumeHeaderDescriptor (32 bytes at offset 40): UniqueID */
    AS_U64(sec[40]) = cpu_to_le64(next_uid);
    AS_U32(sec[72]) = cpu_to_le32(1);  /* NumberOfPartitions = 1 */
    AS_U32(sec[76]) = cpu_to_le32(46); /* LengthOfImplementationUse = 46 */
    AS_U32(sec[80]) = cpu_to_le32(0);  /* FreeSpaceTable[0] = 0 (read-only) */
    AS_U32(sec[84]) = cpu_to_le32(part_len); /* SizeTable[0] */
    /* ImplementationUse at offset 88 (46 bytes) */
    udf_write_regid(sec + 88, 0, "*" EMU_NAME " VISO", udf_app_id, sizeof(udf_app_id));
    AS_U32(sec[120]) = cpu_to_le32(num_files);
    AS_U32(sec[124]) = cpu_to_le32(num_dirs);
    AS_U16(sec[128]) = cpu_to_le16(0x0102); /* MinimumUDFReadRevision */
    AS_U16(sec[130]) = cpu_to_le16(0x0102); /* MinimumUDFWriteRevision */
    AS_U16(sec[132]) = cpu_to_le16(0x0102); /* MaximumUDFWriteRevision */
    udf_write_tag(sec, 9, lvid_lba, 134 - 16);
    viso_pwrite(sec, (uint64_t) lvid_lba * VISO_SECTOR_SIZE, VISO_SECTOR_SIZE, 1, fp);

    /* Terminating Descriptor at lvid_lba + 1 */
    memset(sec, 0x00, sizeof(sec));
    udf_write_tag(sec, 8, lvid_lba + 1, 512 - 16);
    viso_pwrite(sec, (uint64_t) (lvid_lba + 1) * VISO_SECTOR_SIZE, VISO_SECTOR_SIZE, 1, fp);
}

static void
udf_write_avdp(uint8_t *sec, const uint32_t tag_loc, const uint32_t mvds_lba, const uint32_t rvds_lba)
{
    memset(sec, 0x00, VISO_SECTOR_SIZE);
    AS_U32(sec[16]) = cpu_to_le32(UDF_VDS_SECTORS * VISO_SECTOR_SIZE);
    AS_U32(sec[20]) = cpu_to_le32(mvds_lba);
    AS_U32(sec[24]) = cpu_to_le32(UDF_VDS_SECTORS * VISO_SECTOR_SIZE);
    AS_U32(sec[28]) = cpu_to_le32(rvds_lba);
    udf_write_tag(sec, 2, tag_loc, 512 - 16);
}

static void
udf_write_fe(uint8_t *sec, const uint32_t fe_lbn, const int is_dir,
             const uint64_t size, const uint32_t link_count, const uint64_t uid,
             const int64_t mtime, const int64_t atime, const int64_t ctime,
             const uint32_t data_lbn)
{
    const uint8_t udf_app_id[2] = { 0x00, 0x00 };
    uint64_t      blocks        = (size + VISO_SECTOR_SIZE - 1) / VISO_SECTOR_SIZE;
    uint32_t      l_ad          = 0;

    memset(sec, 0x00, VISO_SECTOR_SIZE);

    /* icbtag (20 bytes at offset 16) */
    AS_U16(sec[20]) = cpu_to_le16(4);             /* StrategyType = 4 */
    AS_U16(sec[24]) = cpu_to_le16(1);             /* MaximumNumberOfEntries = 1 */
    sec[27]         = is_dir ? 4 : 5;             /* FileType: 4=Directory, 5=File */
    AS_U16(sec[34]) = cpu_to_le16(0x0000);        /* Flags: 0 = short_ad */

    AS_U32(sec[36]) = cpu_to_le32(0xffffffffu);   /* Uid */
    AS_U32(sec[40]) = cpu_to_le32(0xffffffffu);   /* Gid */
    AS_U32(sec[44]) = cpu_to_le32(is_dir ? 0x14a5u : 0x1084u); /* Permissions (r-x / r--) */
    AS_U16(sec[48]) = cpu_to_le16((uint16_t) MIN(link_count, 65535u));
    sec[50]         = 0;                          /* RecordFormat */
    sec[51]         = 0;                          /* RecordDisplayAttributes */
    AS_U32(sec[52]) = cpu_to_le32(0);             /* RecordLength */
    AS_U64(sec[56]) = cpu_to_le64(size);          /* InformationLength */
    AS_U64(sec[64]) = cpu_to_le64(blocks);        /* LogicalBlocksRecorded */
    udf_write_timestamp(sec + 72, atime ? atime : mtime);
    udf_write_timestamp(sec + 84, mtime);
    udf_write_timestamp(sec + 96, ctime ? ctime : mtime);
    AS_U32(sec[108]) = cpu_to_le32(1);            /* Checkpoint */
    udf_write_regid(sec + 128, 0, "*" EMU_NAME " VISO", udf_app_id, sizeof(udf_app_id));
    AS_U64(sec[160]) = cpu_to_le64(uid);          /* UniqueID */
    AS_U32(sec[168]) = cpu_to_le32(0);            /* LengthOfExtendedAttributes */

    /* Write short_ad allocation descriptors starting at offset 176. */
    if (size > 0) {
        uint64_t rem = size;
        uint32_t cur_lbn = data_lbn;
        uint8_t *adp = sec + 176;

        while ((rem > 0) && ((176 + l_ad + 8) <= VISO_SECTOR_SIZE)) {
            uint32_t ext_len = (rem > UDF_MAX_EXTENT_LEN) ? UDF_MAX_EXTENT_LEN : (uint32_t) rem;
            AS_U32(adp[0])   = cpu_to_le32(ext_len);
            AS_U32(adp[4])   = cpu_to_le32(cur_lbn);
            adp             += 8;
            l_ad            += 8;
            cur_lbn         += (ext_len + VISO_SECTOR_SIZE - 1) / VISO_SECTOR_SIZE;
            rem             -= ext_len;
        }
    }

    AS_U32(sec[172]) = cpu_to_le32(l_ad); /* LengthOfAllocationDescriptors */
    udf_write_tag(sec, 261, fe_lbn, (uint16_t) (176 + l_ad - 16));
}

track_file_t *
viso_init(const uint8_t id, const char *dirname, int *error)
{
    /* Initialize our data structure. */
    viso_t  *viso = (viso_t *) calloc(1, sizeof(viso_t));
    uint8_t *data = NULL;
    uint8_t *p;
    plat_dir_t context = PLAT_DIR_INIT;
    viso_entry_t **dir_entries = NULL;
    size_t pending_entries = 0;
    int    req_format = 0;
    *error        = 1;

    if (viso == NULL)
        goto end;

    dirname = viso_strip_prefix(dirname, &req_format);
    if ((dirname == NULL) || (dirname[0] == '\0'))
        goto end;

    if (!plat_dir_check((char *) dirname) && media_archive_is_archive(dirname) &&
        !viso_archive_open(viso, dirname))
        goto end;

    char n[1024]        = { 0 };

    snprintf(n, sizeof(n), "CD-ROM %i VISO ", id + 1);
    viso->tf.log        = log_open(n);

    image_viso_log(viso->tf.log, "init() format=0x%x\n", req_format);

    viso->sector_size        = VISO_SECTOR_SIZE;
    viso->format             = req_format;
    viso->use_version_suffix = (viso->format & VISO_FORMAT_ISO) ? 1 : 0;

    /* Prepare temporary data buffers. */
    data = calloc(2, viso->sector_size);
    if (!data)
        goto end;

    /* Open temporary file. */
#ifdef IMAGE_VISO_LOG
    if (image_viso_do_log) {
        memcpy(viso->tf.fn, "viso-debug.iso", sizeof("viso-debug.iso"));
    } else {
        plat_tempfile(viso->tf.fn, "viso", ".tmp");
    }
#else
    plat_tempfile(viso->tf.fn, "viso", ".tmp");
#endif
    viso->tf.fp = plat_fopen64(nvr_path(viso->tf.fn), "w+b");
    if (!viso->tf.fp)
        goto end;

    /* Set up directory traversal. */
    image_viso_log(viso->tf.log, "Traversing directories:\n");
    viso_entry_t        *entry;
    viso_entry_t        *last_entry;
    viso_entry_t        *dir;
    viso_entry_t        *last_dir;
    const viso_entry_t  *eltorito_dir = NULL;
    const viso_entry_t  *eltorito_entry = NULL;
    int                  len;
    int                  eltorito_others_present = 0;
    uint64_t             eltorito_offset = 0;
    uint8_t              eltorito_type   = 0;

    /* Fill root directory entry. */
    size_t dir_path_buf_size = strlen(dirname) + 1;
    last_entry = dir = last_dir = viso->root_dir = (viso_entry_t *) calloc(1, sizeof(viso_entry_t) + dir_path_buf_size);
    if (!dir)
        goto end;
    memcpy(dir->path, dirname, dir_path_buf_size);
    dir->parent = dir; /* for the root's path table and .. entries */
    dir->archive_entry = viso->archive ? media_archive_root(viso->archive) : NULL;
    image_viso_log(viso->tf.log, "[%08X] %s => [root]\n", dir, dir->path);

    /* Traverse directories, starting with the root. */
    size_t         dir_entries_len = 0;
    while (LIKELY(dir)) {
        /* Open directory for listing. */
        int    have_dir       = dir->archive_entry || plat_dir_open(&context, dir->path);
        const media_archive_entry_t *archive_child = dir->archive_entry ? dir->archive_entry->children : NULL;
        size_t children_count = 2; /* include . and .. (terminator is the +1 when allocating) */
        if (UNLIKELY(dir == viso->root_dir)) {
            /* Handle root directory. */
            if (dir->archive_entry) {
                dir->stats.is_dir = 1;
                dir->stats.mtime  = time(NULL);
            } else if (have_dir && plat_dir_is_dir(&context)) {
                viso_fill_stats(dir, &context, viso->format); /* populate stats */
            } else {
                goto end; /* not a directory */
            }
        }
        if (have_dir && !dir->archive_entry) {
            /* Determine the entry array size. */
            children_count += plat_dir_count_children(&context);
        }

        /* Grow array if required. */
        if (children_count > dir_entries_len) {
            viso_entry_t **new_dir_entries = (viso_entry_t **) malloc((children_count + 1) * sizeof(viso_entry_t *));
            if (LIKELY(new_dir_entries)) {
                if (LIKELY(dir_entries))
                    free(dir_entries);
                dir_entries     = new_dir_entries;
                dir_entries_len = children_count;
            } else {
                goto end;
            }
        }

        /* Add . and .. pseudo-directories. */
        for (children_count = 0; children_count < 2; children_count++) {
            entry = dir_entries[children_count] = (viso_entry_t *) calloc(1, sizeof(viso_entry_t) + 1);
            if (!entry)
                goto end;
            pending_entries++;
            entry->parent = dir;
            if (!children_count)
                dir->first_child = entry;

            /* Copy stats from the current directory or parent directory. */
            memcpy(&entry->stats, !children_count ? &dir->stats : &dir->parent->stats, sizeof(entry->stats));

            /* Set basename. */
            entry->name_short[0] = '.';
            if (children_count)
                entry->name_short[1] = '.';

            image_viso_log(viso->tf.log, "[%08X] %s => %s\n", entry,
                           dir->path, entry->name_short);
        }

        /* Iterate through this directory's children again, making the entries. */
        if (LIKELY(have_dir)) {
            while (dir->archive_entry ? archive_child != NULL : plat_dir_read(&context)) {
                /* Grow array if the original size is inaccurate. */
                if (UNLIKELY(children_count >= dir_entries_len)) {
                    size_t         new_entries_len = dir_entries_len * 2;
                    viso_entry_t **new_dir_entries = (viso_entry_t **) realloc(dir_entries, (new_entries_len + 1) * sizeof(viso_entry_t *));
                    if (LIKELY(new_dir_entries)) {
                        dir_entries     = new_dir_entries;
                        dir_entries_len = new_entries_len;
                    } else {
                        goto end;
                    }
                }

                /* Add and fill entry. */
                const char *path = archive_child ? archive_child->name : plat_dir_get_path(&context);
                size_t path_buf_size = strlen(path) + 1;
                /* Names stored decomposed (on macOS) are composed for the disc; the path keeps the host's form. */
                char  *composed      = archive_child ? NULL : fs_utf8_compose(&path[context.path_dir_len + 1]);
                size_t composed_size = composed ? (strlen(composed) + 1) : 0;
                entry = dir_entries[children_count] =
                    (viso_entry_t *) calloc(1, sizeof(viso_entry_t) + path_buf_size + composed_size);
                if (entry == NULL) {
                    free(composed);
                    goto end;
                }
                entry->parent = dir;
                memcpy(entry->path, path, path_buf_size);
                if (archive_child) {
                    entry->archive_entry = archive_child;
                    entry->basename      = entry->path;
                    entry->stats.is_dir  = archive_child->is_dir;
                    entry->stats.size    = MIN(archive_child->size, UINT32_MAX);
                    entry->stats.mtime   = archive_child->has_header ? archive_child->mtime : time(NULL);
                    archive_child        = archive_child->next;
                } else {
                    if (composed) {
                        memcpy(&entry->path[path_buf_size], composed, composed_size);
                        entry->basename = &entry->path[path_buf_size];
                    } else {
                        entry->basename = &entry->path[context.path_dir_len + 1];
                    }
                    viso_fill_stats(entry, &context, viso->format);
                }
                free(composed);

                /* Set short filename and skip this file if it couldn't be disambiguated. */
                if (viso_fill_fn_short(entry->name_short, entry, dir_entries)) {
                    free(entry);
                    continue;
                }

                /* Handle file size and El Torito boot code. */
                if (!entry->stats.is_dir) {
                    /* Increase entry map size. */
                    viso->entry_map_size += entry->stats.size / viso->sector_size;
                    if (entry->stats.size % viso->sector_size)
                        viso->entry_map_size++; /* round up to the next sector */

                    /* Detect El Torito boot code file and set it accordingly. */
                    if (dir == eltorito_dir) {
                        if (!stricmp(entry->basename, "Boot-NoEmul.img")) {
                            eltorito_type = 0x00;
have_eltorito_entry:
                            if (eltorito_entry)
                                eltorito_others_present = 1; /* flag that the boot code directory contains other files */
                            eltorito_entry = entry;
                        } else if (!stricmp(entry->basename, "Boot-1.2M.img")) {
                            eltorito_type = 0x01;
                            goto have_eltorito_entry;
                        } else if (!stricmp(entry->basename, "Boot-1.44M.img")) {
                            eltorito_type = 0x02;
                            goto have_eltorito_entry;
                        } else if (!stricmp(entry->basename, "Boot-2.88M.img")) {
                            eltorito_type = 0x03;
                            goto have_eltorito_entry;
                        } else if (!stricmp(entry->basename, "Boot-HardDisk.img")) {
                            eltorito_type = 0x04;
                            goto have_eltorito_entry;
                        } else {
                            eltorito_others_present = 1; /* flag that the boot code directory contains other files */
                        }
                    } else {
                        /* Disable version suffixes if this structure appears to contain the Windows NT
                           El Torito boot code, which is known not to tolerate suffixed file names. */
                        if (eltorito_dir &&                            /* El Torito directory present? */
                            (eltorito_type == 0x00) &&                 /* El Torito directory not checked yet, or confirmed to contain non-emulation boot code? */
                            (dir->parent == viso->root_dir) &&         /* one subdirectory deep? (I386 for instance) */
                            !stricmp(entry->basename, "SETUPLDR.BIN")) /* SETUPLDR.BIN present? */
                            viso->use_version_suffix = 0;
                    }
                } else if ((viso->format & VISO_FORMAT_ISO) && (dir == viso->root_dir) && !stricmp(entry->basename, "[BOOT]")) {
                    /* Set this as the directory containing El Torito boot code. */
                    eltorito_dir            = entry;
                    eltorito_others_present = 0;
                }

                children_count++;
                pending_entries++;
                image_viso_log(viso->tf.log, "[%08X] %s => [%-12s] %s\n", entry,
                               dir->path, entry->name_short, entry->basename);
            }
        } else {
            image_viso_log(viso->tf.log, "Failed to enumerate [%s], will be empty\n",
                           dir->path);
        }

        /* Add terminator. */
        dir_entries[children_count] = NULL;

        /* Sort directory entries and create the linked list. */
        qsort(&dir_entries[2], children_count - 2, sizeof(viso_entry_t *), viso_compare_entries);
        for (size_t i = 0; dir_entries[i]; i++) {
            /* Add link. */
            last_entry->next = dir_entries[i];
            last_entry       = dir_entries[i];

            /* If this is a directory, add it to the traversal list. */
            if ((i >= 2) && dir_entries[i]->stats.is_dir) {
                last_dir->next_dir = dir_entries[i];
                last_dir           = dir_entries[i];
            }
        }

        pending_entries = 0;

        /* Joliet names, once the entries are linked and freed with the rest on failure. */
        if ((viso->format & VISO_FORMAT_JOLIET) && !viso_name_joliet(&dir_entries[2], children_count - 2))
            goto end;

        /* Move on to the next directory. */
        dir = dir->next_dir;
    }
    plat_dir_close(&context);
    context = (plat_dir_t) PLAT_DIR_INIT;
    free(dir_entries);
    dir_entries = NULL;

    /* Write 16 blank sectors. */
    for (int i = 0; i < 16; i++)
        fwrite(data, viso->sector_size, 1, viso->tf.fp);

    /* Get current time for the volume descriptors, and calculate
       the timezone offset for descriptors and file times to use. */
    tzset();
    time_t now = time(NULL);
    if (viso->format & (VISO_FORMAT_ISO | VISO_FORMAT_UDF)) { /* timezones are ISO/UDF only */
        tz_offset_sec = civil_time_local_offset(now, 0);
        tz_offset_iso = tz_offset_sec / 900; /* 15-minute interval */
    } else {
        tz_offset_sec = 0;
        tz_offset_iso = 0;
    }

    /* Get root directory basename for the volume ID. */
    char  *volume_path    = viso->root_dir->path;
    size_t path_len       = strlen(volume_path);
    while ((path_len > 0) && ((volume_path[path_len - 1] == '/') || (volume_path[path_len - 1] == '\\')))
        path_len--;
    char saved_trailer    = volume_path[path_len];
    volume_path[path_len] = '\0';
    const char *basename  = path_get_filename(volume_path);
    /* Drop the extension of an archive, including the .tar of a .tar.gz. */
    char *archive_extension = (viso->archive && basename && basename[0]) ? strrchr(basename + 1, '.') : NULL;
    if (archive_extension) {
        if (((archive_extension - basename) > 4) && !strncasecmp(archive_extension - 4, ".tar", 4))
            archive_extension -= 4;
        *archive_extension = '\0';
    }
    if (!basename || !basename[0])
        basename = EMU_NAME;

    /* Determine whether or not we're working with 2 volume descriptors
       (as well as 2 directory trees and 4 path tables) for Joliet. */
    const int has_iso_or_hsf = ((viso->format & VISO_FORMAT_ISO) || !(viso->format & VISO_FORMAT_UDF));
    const int has_udf        = (viso->format & VISO_FORMAT_UDF) != 0;
    int       max_vd         = (has_iso_or_hsf && (viso->format & VISO_FORMAT_JOLIET)) ? 1 : 0;
    char      udf_vol_id[128];

    snprintf(udf_vol_id, sizeof(udf_vol_id), "%s", basename);

    /* Write ISO 9660 / High Sierra volume descriptors (if enabled). */
    if (has_iso_or_hsf) for (int i = 0; i <= max_vd; i++) {
        /* Fill volume descriptor. */
        p = data;
        if (!(viso->format & VISO_FORMAT_ISO))
            VISO_LBE_32(p, ftello64(viso->tf.fp) / viso->sector_size);      /* sector offset (HSF only) */
        *p++ = 1 + i;                                                       /* type */
        memcpy(p, (viso->format & VISO_FORMAT_ISO) ? "CD001" : "CDROM", 5); /* standard ID */
        p += 5;
        *p++ = 1; /* version */
        *p++ = 0; /* unused */

        if (i) {
            uint16_t wtemp[16];
            fs_utf8_to_utf16(wtemp, 16, EMU_NAME);
            viso_write_wstring((uint16_t *) p, wtemp, 16, VISO_CHARSET_A); /* system ID */
            p += 32;
            fs_utf8_to_utf16(wtemp, 16, basename);
            viso_write_wstring((uint16_t *) p, wtemp, 16, VISO_CHARSET_D); /* volume ID */
            p += 32;
        } else {
            viso_write_string(p, EMU_NAME, 32, VISO_CHARSET_A); /* system ID */
            p += 32;
            viso_write_string(p, basename, 32, VISO_CHARSET_D); /* volume ID */
            p += 32;
        }

        VISO_SKIP(p, 8); /* unused */

        viso->vol_size_offsets[i] = ftello64(viso->tf.fp) + (p - data);
        VISO_LBE_32(p, 0); /* volume space size (filled in later) */

        if (i) {
            *p++ = 0x25; /* escape sequence (indicates our Joliet names are UCS-2 Level 3) */
            *p++ = 0x2f;
            *p++ = 0x45;
            VISO_SKIP(p, 32 - 3); /* unused */
        } else {
            VISO_SKIP(p, 32); /* unused */
        }

        VISO_LBE_16(p, 1);                 /* volume set size */
        VISO_LBE_16(p, 1);                 /* volume sequence number */
        VISO_LBE_16(p, viso->sector_size); /* logical block size */

        /* Path table metadata is filled in later. */
        viso->pt_meta_offsets[i] = ftello64(viso->tf.fp) + (p - data);
        VISO_SKIP(p, 24 + (16 * !(viso->format & VISO_FORMAT_ISO))); /* PT size, LE PT offset, optional LE PT offset (three on HSF), BE PT offset, optional BE PT offset (three on HSF) */

        viso->root_dir->dr_offsets[i] = ftello64(viso->tf.fp) + (p - data);
        p += viso_fill_dir_record(p, viso->root_dir, viso, VISO_DIR_CURRENT); /* root directory */

        int copyright_abstract_len = (viso->format & VISO_FORMAT_ISO) ? 37 : 32;
        if (i) {
            uint16_t wtemp[64];
            wtemp[0] = '\0';
            viso_write_wstring((uint16_t *) p, wtemp, 64, VISO_CHARSET_D); /* volume set ID */
            p += 128;
            viso_write_wstring((uint16_t *) p, wtemp, 64, VISO_CHARSET_A); /* publisher ID */
            p += 128;
            viso_write_wstring((uint16_t *) p, wtemp, 64, VISO_CHARSET_A); /* data preparer ID */
            p += 128;
            fs_utf8_to_utf16(wtemp, 64, EMU_NAME " " EMU_VERSION " VIRTUAL ISO");
            viso_write_wstring((uint16_t *) p, wtemp, 64, VISO_CHARSET_A); /* application ID */
            p += 128;
            wtemp[0] = '\0';
            viso_write_wstring((uint16_t *) p, wtemp, copyright_abstract_len >> 1, VISO_CHARSET_D); /* copyright file ID */
            p += copyright_abstract_len;
            viso_write_wstring((uint16_t *) p, wtemp, copyright_abstract_len >> 1, VISO_CHARSET_D); /* abstract file ID */
            p += copyright_abstract_len;
            if (viso->format & VISO_FORMAT_ISO) {
                viso_write_wstring((uint16_t *) p, wtemp, 18, VISO_CHARSET_D); /* bibliography file ID (ISO only) */
                p += 37;
            }
        } else {
            viso_write_string(p, "", 128, VISO_CHARSET_D); /* volume set ID */
            p += 128;
            viso_write_string(p, "", 128, VISO_CHARSET_A); /* publisher ID */
            p += 128;
            viso_write_string(p, "", 128, VISO_CHARSET_A); /* data preparer ID */
            p += 128;
            viso_write_string(p, EMU_NAME " " EMU_VERSION " VIRTUAL ISO", 128, VISO_CHARSET_A); /* application ID */
            p += 128;
            viso_write_string(p, "", copyright_abstract_len, VISO_CHARSET_D); /* copyright file ID */
            p += copyright_abstract_len;
            viso_write_string(p, "", copyright_abstract_len, VISO_CHARSET_D); /* abstract file ID */
            p += copyright_abstract_len;
            if (viso->format & VISO_FORMAT_ISO) {
                viso_write_string(p, "", 37, VISO_CHARSET_D); /* bibliography file ID (ISO only) */
                p += 37;
            }
        }

        len = viso_fill_time(p, now, viso->format, 1); /* volume created */
        memcpy(&p[len], p, len);                       /* volume modified */
        p += len * 2;
        VISO_SKIP(p, len * 2); /* volume expires/effective */

        *p++ = 1; /* file structure version */
        *p++ = 0; /* unused */

        /* Blank the rest of the working sector. */
        memset(p, 0x00, viso->sector_size - (p - data));

        /* Write volume descriptor. */
        fwrite(data, viso->sector_size, 1, viso->tf.fp);

        /* Write El Torito boot descriptor. This is an awkward spot for
           that, but the spec requires it to be the second descriptor. */
        if (!i && eltorito_entry) {
            image_viso_log(viso->tf.log, "Writing El Torito boot descriptor for "
                           "entry [%08X]\n", eltorito_entry);

            p = data;
            if (!(viso->format & VISO_FORMAT_ISO))
                /* Sector offset (HSF only). */
                VISO_LBE_32(p, ftello64(viso->tf.fp) / viso->sector_size);
            /* Type. */
            *p++ = 0;
            /* Standard ID. */
            memcpy(p, (viso->format & VISO_FORMAT_ISO) ? "CD001" : "CDROM", 5);
            p += 5;
            *p++ = 1; /* version */

            memcpy(p, "EL TORITO SPECIFICATION", 24); /* identifier */
            p += 24;
            VISO_SKIP(p, 40);

            /* Save the boot catalog pointer's offset for later. */
            eltorito_offset = ftello64(viso->tf.fp) + (p - data);

            /* Blank the rest of the working sector. */
            memset(p, 0x00, viso->sector_size - (p - data));

            /* Write boot descriptor. */
            fwrite(data, viso->sector_size, 1, viso->tf.fp);
        }
    }
    if (archive_extension)
        *archive_extension = '.';
    volume_path[path_len] = saved_trailer;

    /* Fill ISO/HSF terminator (if enabled). */
    if (has_iso_or_hsf) {
        p = data;
        if (!(viso->format & VISO_FORMAT_ISO))
            VISO_LBE_32(p, ftello64(viso->tf.fp) / viso->sector_size);      /* sector offset (HSF only) */
        *p++ = 0xff;                                                        /* type */
        memcpy(p, (viso->format & VISO_FORMAT_ISO) ? "CD001" : "CDROM", 5); /* standard ID */
        p += 5;
        *p++ = 1; /* version */

        /* Blank the rest of the working sector. */
        memset(p, 0x00, viso->sector_size - (p - data));

        /* Write terminator. */
        fwrite(data, viso->sector_size, 1, viso->tf.fp);
    }

    /* Write UDF Volume Recognition Sequence (BEA01, NSR02, TEA01) immediately after VDST (or at sector 16). */
    if (has_udf) {
        static const char *const vrs_ids[3] = { "BEA01", "NSR02", "TEA01" };
        for (int i = 0; i < 3; i++) {
            memset(data, 0x00, viso->sector_size);
            data[0] = 0x00;
            memcpy(data + 1, vrs_ids[i], 5);
            data[6] = 0x01;
            fwrite(data, viso->sector_size, 1, viso->tf.fp);
        }
    }

    /* We start seeing a pattern of padding to even sectors here.
       mkisofs does this, presumably for a very good reason... */
    int write = ftello64(viso->tf.fp) % (viso->sector_size * 2);
    if (write) {
        write = (viso->sector_size * 2) - write;
        memset(data, 0x00, write);
        fwrite(data, write, 1, viso->tf.fp);
    }

    /* Handle El Torito boot catalog. */
    if (eltorito_entry) {
        /* Write a pointer to this boot catalog to the boot descriptor. */
        AS_U32(data[0]) = cpu_to_le32(ftello64(viso->tf.fp) / viso->sector_size);
        viso_pwrite(data, eltorito_offset, 4, 1, viso->tf.fp);

        /* Fill boot catalog validation entry. */
        p    = data;
        *p++ = 0x01; /* header ID */
        *p++ = 0x00; /* platform */
        *p++ = 0x00; /* reserved */
        *p++ = 0x00;
        viso_write_string(p, EMU_NAME, 24, VISO_CHARSET_ANY); /* ID string */
        p += 24;
        *p++ = 0x00; /* checksum */
        *p++ = 0x00;
        *p++ = 0x55; /* key bytes */
        *p++ = 0xaa;

        /* Calculate checksum. */
        uint16_t eltorito_checksum = 0;
        for (int i = 0; i < (p - data); i += 2)
            eltorito_checksum -= le16_to_cpu(AS_U16(data[i]));
        AS_U16(data[28]) = cpu_to_le16(eltorito_checksum);

        /* Now fill the default boot entry. */
        *p++ = 0x88;          /* bootable flag */
        *p++ = eltorito_type; /* boot media type */
        *p++ = 0x00;          /* load segment */
        *p++ = 0x00;
        *p++ = 0x00; /* system type (is this even relevant?) */
        *p++ = 0x00; /* reserved */

        /* Save offsets to the boot catalog entry's offset and size fields for later. */
        eltorito_offset = ftello64(viso->tf.fp) + (p - data);

        /* Blank the rest of the working sector. This includes the sector count,
           ISO sector offset and 20-byte selection criteria fields at the end. */
        memset(p, 0x00, viso->sector_size - (p - data));

        /* Write boot catalog. */
        fwrite(data, viso->sector_size, 1, viso->tf.fp);

        /* Pad to the next even sector. */
        write = ftello64(viso->tf.fp) % (viso->sector_size * 2);
        if (write) {
            write = (viso->sector_size * 2) - write;
            memset(data, 0x00, write);
            fwrite(data, write, 1, viso->tf.fp);
        }

        /* Flag that we shouldn't hide the boot code directory if it contains other files. */
        if (eltorito_others_present)
            eltorito_dir = NULL;
    }

    /* Reserve fixed UDF sectors 32..256 (MVDS, RVDS, LVID, Primary AVDP) before ISO PT/DR so
       arbitrarily large ISO directory trees never collide with AVDP at sector 256. */
    if (has_udf) {
        memset(data, 0x00, viso->sector_size);
        while ((uint64_t) ftello64(viso->tf.fp) < (uint64_t) (UDF_AVDP_LBA + 1) * viso->sector_size)
            fwrite(data, viso->sector_size, 1, viso->tf.fp);
    }

    /* Write each path table (ISO 9660 / High Sierra). */
    if (has_iso_or_hsf) for (int i = 0; i <= ((max_vd << 1) | 1); i++) {
        image_viso_log(viso->tf.log, "Generating path table #%d:\n", i);

        /* Save this path table's start offset. */
        uint64_t pt_start = ftello64(viso->tf.fp);

        /* Write this table's sector offset to the corresponding volume descriptor. */
        uint32_t pt_temp = pt_start / viso->sector_size;
        AS_U32(data[0])  = (i & 1) ? cpu_to_be32(pt_temp) : cpu_to_le32(pt_temp);
        viso_pwrite(data, viso->pt_meta_offsets[i >> 1] + 8 + (((viso->format & VISO_FORMAT_ISO) ? 8 : 16) * (i & 1)), 4, 1, viso->tf.fp);

        /* Go through directories. */
        dir             = viso->root_dir;
        uint16_t pt_idx = 1;
        while (LIKELY(dir)) {
            /* Ignore . and .. pseudo-directories, and hide the El Torito
               boot code directory if no other files are present in it. */
            if ((dir->name_short[0] == '.' && (dir->name_short[1] == '\0' || (dir->name_short[1] == '.' && dir->name_short[2] == '\0'))) || (dir == eltorito_dir)) {
                dir = dir->next_dir;
                continue;
            }

            image_viso_log(viso->tf.log, "[%08X] %s => %s\n", dir,
                           dir->path, ((i & 2) || (dir == viso->root_dir)) ? dir->basename :
                           dir->name_short);

            /* Save this directory's path table index and offset. */
            dir->pt_idx        = pt_idx;
            dir->pt_offsets[i] = ftello64(viso->tf.fp);

            /* Fill path table entry. */
            p = data;
            if (!(viso->format & VISO_FORMAT_ISO)) {
                AS_U32(p[0]) = 0; /* extent location (filled in later) */
                p += 4;
                *p++ = 0; /* extended attribute length */
                p++;      /* skip ID length for now */
            } else {
                p++;      /* skip ID length for now */
                *p++ = 0; /* extended attribute length */
                dir->pt_offsets[i] += p - data;
                AS_U32(p[0]) = 0; /* extent location (filled in later) */
                p += 4;
            }

            AS_U16(p[0]) = (i & 1) ? cpu_to_be16(dir->parent->pt_idx) : cpu_to_le16(dir->parent->pt_idx); /* parent directory number */
            p += 2;

            pt_temp = 5 * !(viso->format & VISO_FORMAT_ISO); /* directory ID length at offset 0 for ISO, 5 for HSF */
            if (dir == viso->root_dir) {                     /* directory ID length then ID for root... */
                data[pt_temp] = 1;
                *p            = 0x00;
            } else if (i & 2) { /* ...or Joliet... */
                data[pt_temp] = viso_fill_fn_joliet((uint16_t *) p, dir);
            } else { /* ...or short name */
                data[pt_temp] = strlen(dir->name_short);
                memcpy(p, dir->name_short, data[pt_temp]);
            }
            p += data[pt_temp];

            if ((p - data) & 1) /* padding for odd directory ID lengths */
                *p++ = 0x00;

            /* Write path table entry. */
            fwrite(data, p - data, 1, viso->tf.fp);

            /* Increment path table index and stop if it overflows. */
            if (++pt_idx == 0)
                break;

            /* Move on to the next directory. */
            dir = dir->next_dir;
        }

        /* Write this table's size to the corresponding volume descriptor. */
        pt_temp = ftello64(viso->tf.fp) - pt_start;
        p       = data;
        VISO_LBE_32(p, pt_temp);
        viso_pwrite(data, viso->pt_meta_offsets[i >> 1], 8, 1, viso->tf.fp);

        /* Pad to the next even sector. */
        write = ftello64(viso->tf.fp) % (viso->sector_size * 2);
        if (write) {
            write = (viso->sector_size * 2) - write;
            memset(data, 0x00, write);
            fwrite(data, write, 1, viso->tf.fp);
        }
    }

    /* Write directory records for each type (ISO 9660 / High Sierra). */
    int dir_type = VISO_DIR_CURRENT_ROOT;
    if (has_iso_or_hsf) for (int i = 0; i <= max_vd; i++) {
        image_viso_log(viso->tf.log, "Generating directory record set #%d:\n", i);

        /* Go through directories. */
        dir = viso->root_dir;
        while (LIKELY(dir)) {
            /* Hide the El Torito boot code directory if no other files are present in it. */
            if (UNLIKELY(dir == eltorito_dir)) {
                dir = dir->next_dir;
                continue;
            }

            /* Pad to the next sector if required. */
            write = ftello64(viso->tf.fp) % viso->sector_size;
            if (write) {
                write = viso->sector_size - write;
                memset(data, 0x00, write);
                fwrite(data, write, 1, viso->tf.fp);
            }

            /* Save this directory's child record array's start offset. */
            uint64_t dir_start = ftello64(viso->tf.fp);

            /* Write this directory's child record array's sector offset to its record... */
            uint32_t dir_temp = dir_start / viso->sector_size;
            p                 = data;
            VISO_LBE_32(p, dir_temp);
            viso_pwrite(data, dir->dr_offsets[i] + 2, 8, 1, viso->tf.fp);

            /* ...and to its path table entries. */
            viso_pwrite(data, dir->pt_offsets[i << 1], 4, 1, viso->tf.fp);           /* little endian */
            viso_pwrite(data + 4, dir->pt_offsets[(i << 1) | 1], 4, 1, viso->tf.fp); /* big endian */

            if (i == max_vd) /* overwrite pt_offsets in the union if we no longer need them */
                dir->file = NULL;

            /* Go through entries in this directory. */
            entry = dir->first_child;
            while (LIKELY(entry)) {
                /* Skip the El Torito boot code entry if present, or hide the
                   boot code directory if no other files are present in it. */
                if (UNLIKELY((entry == eltorito_entry) || (entry == eltorito_dir)))
                    goto next_entry;

                image_viso_log(viso->tf.log, "[%08X] %s => %s\n", entry, dir->path,
                               ((dir_type == VISO_DIR_PARENT) ? ".." :
                               ((dir_type < VISO_DIR_PARENT) ? "." :
                                (i ? entry->basename : entry->name_short))));

                /* Fill directory record. */
                viso_fill_dir_record(data, entry, viso, dir_type);

                /* Entries cannot cross sector boundaries, so pad to the next sector if required. */
                write = viso->sector_size - (ftello64(viso->tf.fp) % viso->sector_size);
                if (write < data[0]) {
                    p = data + (viso->sector_size * 2) - write;
                    memset(p, 0x00, write);
                    fwrite(p, write, 1, viso->tf.fp);
                }

                /* Save this entry's record's offset. This overwrites name_short in the union. */
                entry->dr_offsets[i] = ftello64(viso->tf.fp);

                /* Write data related to the . and .. pseudo-subdirectories,
                   while advancing the current directory type. */
                if (dir_type < VISO_DIR_PARENT) {
                    /* Write a self-referential pointer to this entry. */
                    p = data + 2;
                    VISO_LBE_32(p, dir_temp);

                    dir_type = VISO_DIR_PARENT;
                } else if (dir_type == VISO_DIR_PARENT) {
                    /* Copy the parent directory's offset and size. The root directory's
                       parent size is a special, self-referential case handled later. */
                    viso_pread(data + 2, dir->parent->dr_offsets[i] + 2, 16, 1, viso->tf.fp);

                    dir_type = i ? VISO_DIR_JOLIET : VISO_DIR_REGULAR;
                }

                /* Write entry. */
                fwrite(data, data[0], 1, viso->tf.fp);
next_entry:
                /* Move on to the next entry, and stop if the end of this directory was reached. */
                entry = entry->next;
                if (entry && (entry->parent != dir))
                    break;
            }

            /* Write this directory's child record array's size to its parent and . records. */
            dir_temp = ftello64(viso->tf.fp) - dir_start;
            p        = data;
            VISO_LBE_32(p, dir_temp);
            viso_pwrite(data, dir->dr_offsets[i] + 10, 8, 1, viso->tf.fp);
            viso_pwrite(data, dir->first_child->dr_offsets[i] + 10, 8, 1, viso->tf.fp);
            if (dir->parent == dir) /* write size to .. on root directory as well */
                viso_pwrite(data, dir->first_child->next->dr_offsets[i] + 10, 8, 1, viso->tf.fp);

            /* Move on to the next directory. */
            dir_type = VISO_DIR_CURRENT;
            dir      = dir->next_dir;
        }

        /* Pad to the next even sector. */
        write = ftello64(viso->tf.fp) % (viso->sector_size * 2);
        if (write) {
            write = (viso->sector_size * 2) - write;
            memset(data, 0x00, write);
            fwrite(data, write, 1, viso->tf.fp);
        }
    }

    /* ==================== UDF 1.02 Partition Metadata ==================== */
    uint32_t udf_part_start = 0;
    uint32_t udf_num_files  = 0;
    uint32_t udf_num_dirs   = 0;
    uint64_t udf_next_uid   = 16;

    if (has_udf) {
        /* Align to sector boundary for UDF Partition start. */
        write = ftello64(viso->tf.fp) % viso->sector_size;
        if (write) {
            write = viso->sector_size - write;
            memset(data, 0x00, write);
            fwrite(data, write, 1, viso->tf.fp);
        }
        udf_part_start = (uint32_t) (ftello64(viso->tf.fp) / viso->sector_size);

        /* Pass A: Assign partition-relative FE LBNs, UniqueIDs, and subdir counts. */
        uint32_t next_lbn = 2; /* 0 = FSD, 1 = TD */
        dir               = viso->root_dir;
        while (dir != NULL) {
            if (dir == eltorito_dir) {
                dir = dir->next_dir;
                continue;
            }
            dir->udf_fe_lbn       = next_lbn++;
            dir->udf_uid          = (dir == viso->root_dir) ? 0 : udf_next_uid++;
            dir->udf_subdir_count = 0;
            udf_num_dirs++;

            /* Compute FID extent byte length for this directory (parent FID + child FIDs). */
            uint32_t fid_bytes = 40; /* Parent FID: 38 bytes padded to 4-byte multiple = 40 */
            entry              = dir->first_child;
            while (entry != NULL) {
                if ((entry != eltorito_entry) && (entry != eltorito_dir) && (entry->basename != NULL)) {
                    uint8_t tmp_cs0[256];
                    size_t  l_fi = udf_encode_cs0(tmp_cs0, sizeof(tmp_cs0), entry->basename);
                    uint32_t rlen = (uint32_t) ((38 + l_fi + 3) & ~3u);
                    fid_bytes += rlen;
                    if (entry->stats.is_dir)
                        dir->udf_subdir_count++;
                }
                entry = entry->next;
                if (entry && (entry->parent != dir))
                    break;
            }
            next_lbn += (fid_bytes + VISO_SECTOR_SIZE - 1) / VISO_SECTOR_SIZE;
            dir = dir->next_dir;
        }

        /* Assign FE LBNs and UniqueIDs to regular files. */
        entry = viso->root_dir->next;
        while (entry != NULL) {
            if (!entry->stats.is_dir && (entry != eltorito_entry)) {
                entry->udf_fe_lbn = next_lbn++;
                entry->udf_uid    = udf_next_uid++;
                udf_num_files++;
            }
            entry = entry->next;
        }

        /* Write Block 0: File Set Descriptor (Tag 256). */
        const uint8_t udf102_domain[3] = { 0x02, 0x01, 0x03 };
        memset(data, 0x00, VISO_SECTOR_SIZE);
        udf_write_timestamp(data + 16, now);
        AS_U16(data[28]) = cpu_to_le16(3); /* InterchangeLevel */
        AS_U16(data[30]) = cpu_to_le16(3); /* MaximumInterchangeLevel */
        AS_U32(data[32]) = cpu_to_le32(1); /* CharacterSetList */
        AS_U32(data[36]) = cpu_to_le32(1); /* MaximumCharacterSetList */
        AS_U32(data[40]) = cpu_to_le32(0); /* FileSetNumber */
        AS_U32(data[44]) = cpu_to_le32(0); /* FileSetDescriptorNumber */
        udf_write_charspec(data + 48);
        udf_write_dstring(data + 112, 128, udf_vol_id);
        udf_write_charspec(data + 240);
        udf_write_dstring(data + 304, 32, udf_vol_id);
        /* RootDirectoryICB (long_ad at offset 400: len=2048, lbn=root_dir->udf_fe_lbn, part=0) */
        AS_U32(data[400]) = cpu_to_le32(VISO_SECTOR_SIZE);
        AS_U32(data[404]) = cpu_to_le32(viso->root_dir->udf_fe_lbn);
        AS_U16(data[408]) = cpu_to_le16(0);
        udf_write_regid(data + 416, 0, "*OSTA UDF Compliant", udf102_domain, sizeof(udf102_domain));
        udf_write_tag(data, 256, 0, 512 - 16);
        fwrite(data, VISO_SECTOR_SIZE, 1, viso->tf.fp);

        /* Write Block 1: Terminating Descriptor (Tag 8). */
        memset(data, 0x00, VISO_SECTOR_SIZE);
        udf_write_tag(data, 8, 1, 512 - 16);
        fwrite(data, VISO_SECTOR_SIZE, 1, viso->tf.fp);

        /* Pass B: Write Directory FEs and FID extents. */
        dir = viso->root_dir;
        while (dir != NULL) {
            if (dir == eltorito_dir) {
                dir = dir->next_dir;
                continue;
            }
            uint32_t fid_lbn   = dir->udf_fe_lbn + 1;
            uint32_t fid_cap   = VISO_SECTOR_SIZE * 2;
            uint32_t fid_len   = 0;
            uint8_t *fid_buf   = (uint8_t *) calloc(1, fid_cap);
            if (fid_buf == NULL)
                goto end;

            /* Helper lambda-style macro to append one FID into fid_buf. */
            {
                /* Parent FID (FileCharacteristics = 0x0A: Directory | Parent, L_FI = 0). */
                uint8_t *f = fid_buf;
                AS_U16(f[16]) = cpu_to_le16(1); /* FileVersionNumber */
                f[18]         = 0x0a;           /* Directory | Parent */
                f[19]         = 0;              /* L_FI = 0 */
                AS_U32(f[20]) = cpu_to_le32(VISO_SECTOR_SIZE);
                AS_U32(f[24]) = cpu_to_le32(dir->parent->udf_fe_lbn);
                AS_U16(f[28]) = cpu_to_le16(0);
                AS_U32(f[32]) = cpu_to_le32((uint32_t) dir->parent->udf_uid);
                AS_U16(f[36]) = cpu_to_le16(0); /* L_IU = 0 */
                udf_write_tag(f, 257, fid_lbn, 40 - 16);
                fid_len = 40;
            }

            entry = dir->first_child;
            while (entry != NULL) {
                if ((entry != eltorito_entry) && (entry != eltorito_dir) && (entry->basename != NULL)) {
                    uint8_t  cs0[256];
                    size_t   l_fi = udf_encode_cs0(cs0, sizeof(cs0), entry->basename);
                    uint32_t rlen = (uint32_t) ((38 + l_fi + 3) & ~3u);

                    if ((fid_len + rlen) > fid_cap) {
                        uint32_t new_cap = MAX(fid_cap * 2, fid_len + rlen + VISO_SECTOR_SIZE);
                        uint8_t *nb      = (uint8_t *) realloc(fid_buf, new_cap);
                        if (nb == NULL) {
                            free(fid_buf);
                            goto end;
                        }
                        memset(nb + fid_cap, 0x00, new_cap - fid_cap);
                        fid_buf = nb;
                        fid_cap = new_cap;
                    }

                    uint8_t *f = fid_buf + fid_len;
                    memset(f, 0x00, rlen);
                    AS_U16(f[16]) = cpu_to_le16(1);
                    f[18]         = entry->stats.is_dir ? 0x02 : 0x00;
                    f[19]         = (uint8_t) l_fi;
                    AS_U32(f[20]) = cpu_to_le32(VISO_SECTOR_SIZE);
                    AS_U32(f[24]) = cpu_to_le32(entry->udf_fe_lbn);
                    AS_U16(f[28]) = cpu_to_le16(0);
                    AS_U32(f[32]) = cpu_to_le32((uint32_t) entry->udf_uid);
                    AS_U16(f[36]) = cpu_to_le16(0);
                    memcpy(f + 38, cs0, l_fi);
                    udf_write_tag(f, 257, fid_lbn + (fid_len / VISO_SECTOR_SIZE), (uint16_t) (rlen - 16));
                    fid_len += rlen;
                }
                entry = entry->next;
                if (entry && (entry->parent != dir))
                    break;
            }

            /* Write Directory FE (Tag 261). */
            udf_write_fe(data, dir->udf_fe_lbn, 1, fid_len, 1 + dir->udf_subdir_count,
                         dir->udf_uid, dir->stats.mtime, dir->stats.atime, dir->stats.ctime, fid_lbn);
            fwrite(data, VISO_SECTOR_SIZE, 1, viso->tf.fp);

            /* Write FID extent padded to sector boundary. */
            uint32_t fid_sectors = (fid_len + VISO_SECTOR_SIZE - 1) / VISO_SECTOR_SIZE;
            uint32_t fid_padded  = fid_sectors * VISO_SECTOR_SIZE;
            if (fid_padded > fid_cap) {
                uint8_t *nb = (uint8_t *) realloc(fid_buf, fid_padded);
                if (nb == NULL) {
                    free(fid_buf);
                    goto end;
                }
                memset(nb + fid_cap, 0x00, fid_padded - fid_cap);
                fid_buf = nb;
            }
            fwrite(fid_buf, fid_padded, 1, viso->tf.fp);
            free(fid_buf);

            dir = dir->next_dir;
        }

        /* Pass C: Write placeholder File Entries (Tag 261) for regular files (patched once data LBA assigned). */
        entry = viso->root_dir->next;
        while (entry != NULL) {
            if (!entry->stats.is_dir && (entry != eltorito_entry)) {
                entry->udf_fe_offset = ftello64(viso->tf.fp);
                udf_write_fe(data, entry->udf_fe_lbn, 0, entry->stats.size, 1,
                             entry->udf_uid, entry->stats.mtime, entry->stats.atime, entry->stats.ctime, 0);
                fwrite(data, VISO_SECTOR_SIZE, 1, viso->tf.fp);
            }
            entry = entry->next;
        }
    }

    /* Allocate entry map for sector->file lookups. */
    size_t orig_sector_size = viso->sector_size;
    while (1) {
        image_viso_log(viso->tf.log, "Allocating entry map for %zu %zu-byte sectors\n",
                       viso->entry_map_size, viso->sector_size);
        viso->entry_map = calloc(MAX(1, viso->entry_map_size), sizeof(viso_entry_t *));
        if (viso->entry_map) {
            /* Successfully allocated. */
            break;
        } else {
            /* Blank data buffer for padding if this is the first run. */
            if (orig_sector_size == viso->sector_size)
                memset(data, 0x00, orig_sector_size);

            /* If we don't have enough memory, double the sector size. */
            viso->sector_size *= 2;
            if ((viso->sector_size < VISO_SECTOR_SIZE) || (viso->sector_size > (1 << 30))) /* give up if sectors become too large */
                goto end;

            /* Go through files, recalculating the entry map size. */
            size_t orig_entry_map_size = viso->entry_map_size;
            viso->entry_map_size       = 0;
            entry                      = viso->root_dir;
            while (LIKELY(entry)) {
                if (!entry->stats.is_dir) {
                    viso->entry_map_size += entry->stats.size / viso->sector_size;
                    if (entry->stats.size % viso->sector_size)
                        viso->entry_map_size++; /* round up to the next sector */
                }
                entry = entry->next;
            }
            if (viso->entry_map_size == orig_entry_map_size) /* give up if there was no change in map size */
                goto end;

            /* Pad metadata to the new size's next sector. */
            while (ftello64(viso->tf.fp) % viso->sector_size)
                fwrite(data, orig_sector_size, 1, viso->tf.fp);
        }
    }

    /* Start sector counts. */
    viso->metadata_sectors = ftello64(viso->tf.fp) / viso->sector_size;
    viso->all_sectors      = viso->metadata_sectors;

    /* Go through files, assigning sectors to them. */
    image_viso_log(viso->tf.log, "Assigning sectors to files:\n");
    size_t        base_factor  = viso->sector_size / orig_sector_size;
    viso_entry_t *prev_entry   = viso->root_dir;
    viso_entry_t **entry_map_p = viso->entry_map;
    entry                      = prev_entry->next;
    while (LIKELY(entry)) {
        /* Skip this entry if it corresponds to a directory. */
        if (entry->stats.is_dir) {
            /* Deallocate directory entries to save some memory. */
            prev_entry->next = entry->next;
            free(entry->name_joliet);
            free(entry);
            entry = prev_entry->next;
            continue;
        }

        /* Write this file's base sector offset to its directory
           entries, unless this is the El Torito boot code entry,
           in which case, write offset and size to the boot entry. */
        if (entry == eltorito_entry) {
            /* Load the entire file if not emulating, or just the first virtual
               sector (which usually contains all the boot code) if emulating. */
            if (eltorito_type == 0x00) { /* non-emulation */
                uint32_t boot_size = entry->stats.size;
                if (boot_size % 512) /* round up */
                    boot_size += 512 - (boot_size % 512);
                AS_U16(data[0]) = cpu_to_le16(boot_size / 512);
            } else { /* emulation */
                AS_U16(data[0]) = cpu_to_le16(1);
            }
            AS_U32(data[2]) = cpu_to_le32(viso->all_sectors * base_factor);
            viso_pwrite(data, eltorito_offset, 6, 1, viso->tf.fp);
        } else {
            if (has_iso_or_hsf) {
                p = data;
                VISO_LBE_32(p, viso->all_sectors * base_factor);
                for (int i = 0; i <= max_vd; i++)
                    viso_pwrite(data, entry->dr_offsets[i] + 2, 8, 1, viso->tf.fp);
            }
            if (has_udf && (entry->stats.size > 0)) {
                uint32_t rel_lbn = (uint32_t) ((viso->all_sectors * base_factor) - udf_part_start);
                udf_write_fe(data, entry->udf_fe_lbn, 0, entry->stats.size, 1,
                             entry->udf_uid, entry->stats.mtime, entry->stats.atime, entry->stats.ctime, rel_lbn);
                viso_pwrite(data, entry->udf_fe_offset, VISO_SECTOR_SIZE, 1, viso->tf.fp);
            }
        }

        /* Save this file's base offset. This overwrites dr_offsets in the union. */
        entry->data_offset = ((uint64_t) viso->all_sectors) * viso->sector_size;

        /* Determine how many sectors this file will take. */
        size_t size = entry->stats.size / viso->sector_size;
        if (entry->stats.size % viso->sector_size)
            size++; /* round up to the next sector */
        image_viso_log(viso->tf.log, "[%08X] %s => %zu + %zu sectors\n", entry,
                       entry->path, viso->all_sectors, size);

        /* Allocate sectors to this file. */
        viso->all_sectors += size;
        while (size-- > 0)
            *entry_map_p++ = entry;

        /* Move on to the next entry. */
        prev_entry = entry;
        entry      = entry->next;
    }

    /* Finalize UDF VDS, LVID, Primary AVDP (sector 256), and Trailing Backup AVDP (sector N). */
    if (has_udf) {
        uint32_t backup_avdp_lba = (uint32_t) (viso->all_sectors * base_factor);
        uint32_t udf_part_len    = backup_avdp_lba - udf_part_start;

        viso->tail_sectors  = 1;
        /* One whole (possibly enlarged) VISO sector: viso_read() indexes it by viso->sector_size. */
        viso->tail_metadata = (uint8_t *) calloc(1, viso->sector_size);
        if (viso->tail_metadata == NULL)
            goto end;
        udf_write_avdp(viso->tail_metadata, backup_avdp_lba, UDF_MVDS_LBA, UDF_RVDS_LBA);
        viso->all_sectors += viso->tail_sectors;

        udf_write_vds(viso->tf.fp, UDF_MVDS_LBA, udf_vol_id, now, udf_part_start, udf_part_len, UDF_LVID_LBA);
        udf_write_vds(viso->tf.fp, UDF_RVDS_LBA, udf_vol_id, now, udf_part_start, udf_part_len, UDF_LVID_LBA);
        udf_write_lvid(viso->tf.fp, UDF_LVID_LBA, now, udf_part_len, udf_num_files, udf_num_dirs, udf_next_uid);
        udf_write_avdp(data, UDF_AVDP_LBA, UDF_MVDS_LBA, UDF_RVDS_LBA);
        viso_pwrite(data, (uint64_t) UDF_AVDP_LBA * VISO_SECTOR_SIZE, VISO_SECTOR_SIZE, 1, viso->tf.fp);
    }

    /* Write final volume size to all ISO/HSF volume descriptors. */
    if (has_iso_or_hsf) {
        p = data;
        VISO_LBE_32(p, viso->all_sectors * base_factor);
        for (int i = 0; i <= max_vd; i++) {
            if (viso->vol_size_offsets[i])
                viso_pwrite(data, viso->vol_size_offsets[i], 8, 1, viso->tf.fp);
        }
    }

    /* Metadata processing is finished, read it back to memory. */
    image_viso_log(viso->tf.log, "Reading back %zu %zu-byte sectors of metadata\n",
                   viso->metadata_sectors, viso->sector_size);
    viso->metadata = (uint8_t *) calloc(viso->metadata_sectors, viso->sector_size);
    if (viso->metadata == NULL)
        goto end;
    size_t metadata_size = viso->metadata_sectors * viso->sector_size;
    if (fseeko64(viso->tf.fp, 0, SEEK_SET) ||
        fread(viso->metadata, 1, metadata_size, viso->tf.fp) != metadata_size)
        goto end;

    /* We no longer need the temporary file; close and delete it. */
    fclose(viso->tf.fp);
    viso->tf.fp = NULL;
#ifdef IMAGE_VISO_LOG
    if (stricmp(path_get_extension(viso->tf.fn), "iso"))
#endif
        remove(nvr_path(viso->tf.fn));

    /* All good. */
    *error = 0;

end:
    plat_dir_close(&context);
    for (size_t i = 0; i < pending_entries; i++)
        free(dir_entries[i]);
    free(dir_entries);
    free(data);
    if (!viso)
        return NULL;

    /* Set the function pointers. */
    viso->tf.priv = viso;
    if (!*error) {
        image_viso_log(viso->tf.log, "Initialized\n");

        viso->tf.read       = viso_read;
        viso->tf.get_length = viso_get_length;
        viso->tf.close      = viso_close;

        return &viso->tf;
    }
    image_viso_log(viso->tf.log, "Initialization failed\n");
    viso_close(&viso->tf);
    return NULL;
}
