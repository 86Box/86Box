/*
 * 86Box    A hypervisor and IBM PC system emulator that specializes in
 *          running old operating systems and software designed for IBM
 *          PC systems and compatibles.
 *
 * T98-Next NFD (revision 0 and 1) floppy image loader.
 *
 * Revision 0 holds 26 sector ID slots of 16 bytes for each of 163 tracks
 * (C*2+H, unused slots start with 0xff), followed by the sector data in slot
 * order.  Revision 1 has a table of track offsets; each track is a 16-byte
 * header (sector and special read counts), the sector IDs, then the special
 * read headers.  The data follows the header in that same order, with each
 * sector's retry copies after it and each special read's data after the
 * sectors of its track.  Only the first copy of a sector is used and special
 * reads are skipped.
 *
 * Tracks are synthesized into the D86F core like the D88 loader does.
 */
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <86box/86box.h>
#include <86box/plat.h>
#include <86box/fdd.h>
#include <86box/fdd_86f.h>
#include <86box/fdd_nfd.h>
#include <86box/fdd_img.h>

#define NFD_TRACKS       164
#define NFD_R0_TRACKS    163
#define NFD_R0_SLOTS     26u
#define NFD_HEADER_SIZE  0x120u
#define NFD_R1_HEAD_SIZE 0x3c0u
#define NFD_ID_SIZE      16u
#define NFD_MAX_SECTORS  256u

/* Sector ID byte offsets. */
#define NFD_ID_C      0
#define NFD_ID_H      1
#define NFD_ID_R      2
#define NFD_ID_N      3
#define NFD_ID_MFM    4
#define NFD_ID_DDAM   5
#define NFD_ID_ST0    7
#define NFD_ID_ST1    8
#define NFD_ID_ST2    9
#define NFD_ID_PDA_R0 10 /* revision 0 has no retry byte */
#define NFD_ID_RETRY  10 /* revision 1 */
#define NFD_ID_PDA_R1 11

typedef struct nfd_sector_t {
    uint8_t  c, h, r, n;
    uint8_t  mfm;
    uint8_t  ddam;
    uint8_t  st1;
    uint8_t  st2;
    uint8_t  pda;
    uint16_t size;
    uint32_t offset;
    uint8_t *data;
} nfd_sector_t;

typedef struct nfd_track_t {
    uint32_t      first;
    uint16_t      count;
    uint8_t       present;
} nfd_track_t;

typedef struct nfd_t {
    FILE         *fp;
    uint8_t      *image;
    size_t        file_size;
    nfd_sector_t *sectors;
    uint32_t      sector_count;
    uint8_t       sides;
    uint8_t       writable;
    uint8_t       dirty;
    uint8_t       building;
    uint8_t       build_side;
    int           track;
    int           track_width;
    uint16_t      disk_flags;
    uint16_t      current_side_flags[2];
    nfd_sector_t *current_sector[2];
    nfd_track_t   tracks[NFD_TRACKS];
} nfd_t;

static uint16_t
rd16(const uint8_t *p)
{
    return (uint16_t) p[0] | ((uint16_t) p[1] << 8);
}

static uint32_t
rd32(const uint8_t *p)
{
    return (uint32_t) p[0] | ((uint32_t) p[1] << 8) | ((uint32_t) p[2] << 16) | ((uint32_t) p[3] << 24);
}

static void
nfd_fill_sector(nfd_sector_t *sec, const uint8_t *id, const int rev, const uint32_t offset,
                uint8_t *image)
{
    sec->c      = id[NFD_ID_C];
    sec->h      = id[NFD_ID_H];
    sec->r      = id[NFD_ID_R];
    sec->n      = id[NFD_ID_N];
    sec->mfm    = id[NFD_ID_MFM];
    sec->ddam   = id[NFD_ID_DDAM];
    sec->st1    = id[NFD_ID_ST1];
    sec->st2    = id[NFD_ID_ST2];
    sec->pda    = id[rev ? NFD_ID_PDA_R1 : NFD_ID_PDA_R0];
    sec->size   = (uint16_t) (128u << sec->n);
    sec->offset = offset;
    sec->data   = image + offset;
}

/* Walk the header, filling the sector list in file order.  Returns 0 for a
 * malformed image. */
static int
nfd_parse(nfd_t *dev)
{
    const uint8_t *raw  = dev->image;
    const size_t   rsz  = dev->file_size;
    int            rev;
    uint32_t       head;
    uint32_t       data;
    uint32_t       cap  = 0;
    int            saw_side1 = 0;

    if (rsz < NFD_HEADER_SIZE)
        return 0;
    if (!memcmp(raw, "T98FDDIMAGE.R0", 15))
        rev = 0;
    else if (!memcmp(raw, "T98FDDIMAGE.R1", 15))
        rev = 1;
    else
        return 0;
    if (rev && (rsz < NFD_R1_HEAD_SIZE))
        return 0;

    head = rd32(raw + 0x110);
    if ((head < NFD_HEADER_SIZE) || (head > rsz))
        return 0;
    data = head;

    dev->writable = (raw[0x114] == 0);

    for (uint32_t t = 0; t < (rev ? NFD_TRACKS : NFD_R0_TRACKS); t++) {
        uint32_t       ids;
        uint16_t       nsec;
        uint16_t       ndiag = 0;
        const uint8_t *diag  = NULL;
        nfd_track_t   *trk   = &dev->tracks[t];

        if (rev) {
            const uint32_t tp = rd32(raw + NFD_HEADER_SIZE + (t * 4));

            if (!tp)
                continue;
            if ((tp < NFD_R1_HEAD_SIZE) || (tp > head) || ((head - tp) < NFD_ID_SIZE))
                return 0;
            nsec  = rd16(raw + tp);
            ndiag = rd16(raw + tp + 2);
            if ((nsec > NFD_MAX_SECTORS) ||
                (((uint64_t) head - tp - NFD_ID_SIZE) < ((uint64_t) (nsec + ndiag) * NFD_ID_SIZE)))
                return 0;
            ids  = tp + NFD_ID_SIZE;
            diag = raw + ids + ((uint32_t) nsec * NFD_ID_SIZE);
        } else {
            nsec = NFD_R0_SLOTS;
            ids  = NFD_HEADER_SIZE + (t * NFD_R0_SLOTS * NFD_ID_SIZE);
            if ((ids + (NFD_R0_SLOTS * NFD_ID_SIZE)) > head)
                return 0;
        }

        trk->first = dev->sector_count;

        for (uint16_t i = 0; i < nsec; i++) {
            const uint8_t *id = raw + ids + (i * NFD_ID_SIZE);
            uint32_t       sz;
            uint32_t       retry;

            if (!rev && (id[NFD_ID_C] == 0xff))
                continue;
            if (id[NFD_ID_N] > 7)
                return 0;
            retry = rev ? id[NFD_ID_RETRY] : 0;
            sz    = 128u << id[NFD_ID_N];
            if (((uint64_t) data + ((uint64_t) sz * (1u + retry))) > rsz)
                return 0;

            if (dev->sector_count == cap) {
                nfd_sector_t *ns;

                cap += 256;
                ns = (nfd_sector_t *) realloc(dev->sectors, cap * sizeof(nfd_sector_t));
                if (ns == NULL)
                    return 0;
                dev->sectors = ns;
            }
            nfd_fill_sector(&dev->sectors[dev->sector_count], id, rev, data, dev->image);
            if (id[NFD_ID_H] & 1)
                saw_side1 = 1;
            dev->sector_count++;
            trk->count++;
            data += sz * (1u + retry);
        }

        for (uint16_t i = 0; i < ndiag; i++) {
            const uint8_t *dg  = diag + (i * NFD_ID_SIZE);
            const uint64_t len = (uint64_t) rd32(dg + 10) * (1u + dg[9]);

            if (((uint64_t) data + len) > rsz)
                return 0;
            data += (uint32_t) len;
        }

        if (trk->count)
            trk->present = 1;
    }

    if (!dev->sector_count)
        return 0;

    /* The sector list may have been reallocated while data pointers were being
     * set, but they point into the image, not the list, so they are valid. */
    dev->sides       = (raw[0x115] == 2 || saw_side1) ? 2 : 1;
    dev->track_width = 0;
    for (int t = NFD_TRACKS - 1; t >= 0; t--)
        if (dev->tracks[t].present) {
            dev->track_width = ((t >> 1) > 43) ? 1 : 0;
            break;
        }

    return 1;
}

static const nfd_sector_t *
nfd_track_sector(const nfd_t *dev, const nfd_track_t *trk, const uint16_t i)
{
    return &dev->sectors[trk->first + i];
}

/* The PDA byte tells the media: 0x90 is 1.2 MB, 0x30 is 1.44 MB and 0x10 is
 * 640 KB.  Revision 1 allows 0, meaning to guess from the sector size. */
static uint16_t
nfd_flags_for_track(const nfd_t *dev, const int logical_track)
{
    const nfd_track_t  *trk;
    const nfd_sector_t *sec;
    uint16_t            flags;

    if ((logical_track < 0) || (logical_track >= NFD_TRACKS) ||
        !dev->tracks[logical_track].present)
        return 0x28;

    trk = &dev->tracks[logical_track];
    sec = nfd_track_sector(dev, trk, 0);

    switch (sec->pda & 0xf0) {
        case 0x10:
            flags = 0x0a; /* 640 KB: 250 kbps, 300 rpm */
            break;
        case 0x30:
            flags = 0x08; /* 1.44 MB: 500 kbps, 300 rpm */
            break;
        case 0x90:
            flags = 0x28; /* 1.2 MB: 500 kbps, 360 rpm */
            break;
        default:
            /* An unflagged MFM track holding more sectors than fit at 500 kbps
             * and 360 rpm was recorded at 300 rpm. */
            flags = (trk->count > img_max_sectors_per_track(sec->n & 7, IMG_RATE_CLASS_500K_360RPM)) ? 0x08 : 0x28;
            break;
    }

    if (!sec->mfm)
        flags &= ~0x08u;
    else
        flags |= 0x08u;

    return flags;
}

static uint16_t
disk_flags(void *priv)
{
    fdd_drive_t *drv = (fdd_drive_t *) priv;
    const nfd_t *dev = drv->local;

    return dev ? dev->disk_flags : 0;
}

static uint16_t
side_flags(void *priv)
{
    fdd_drive_t *drv = (fdd_drive_t *) priv;
    const nfd_t *dev = drv->local;
    int          side;

    if (dev == NULL)
        return 0x0a;
    side = dev->building ? dev->build_side : fdd_get_head(drv);
    side &= 1;
    return dev->current_side_flags[side];
}

static int
sector_flags(const nfd_sector_t *sec)
{
    int flags = 0;

    if (sec->ddam)
        flags |= SECTOR_DELETED_DATA;

    if (sec->st1 & 0x20)
        flags |= (sec->st2 & 0x20) ? SECTOR_CRC_ERROR : SECTOR_ID_CRC_ERROR;
    else if (sec->st2 & 0x01)
        flags |= SECTOR_NO_DATA;
    else if (sec->st1 & 0x01)
        flags |= SECTOR_NO_ID | SECTOR_NO_DATA;

    return flags;
}

static int
nfd_gap3_for_track(void *priv, int side, const nfd_t *dev, const nfd_track_t *trk,
                   const uint16_t sflags, const uint16_t *raw_len)
{
    fdd_drive_t *drv = (fdd_drive_t *) priv;
    uint32_t     raw_bytes;
    uint32_t     used;
    uint32_t     remaining;
    int          mfm;
    int          gap;

    (void) dev;
    if (!trk->count)
        return 24;

    raw_bytes = common_get_raw_size(drv, side) >> 4;
    mfm       = (sflags & 0x08) != 0;
    used      = mfm ? 146u : 73u; /* GAP0 + sync/IAM + GAP1 */

    for (uint16_t i = 0; i < trk->count; i++)
        used += (mfm ? 62u : 44u) + raw_len[i];

    if (raw_bytes <= used + (uint32_t) trk->count * 8u)
        return 8;

    remaining = raw_bytes - used;
    gap       = (int) (remaining / trk->count);
    /* Leave a modest GAP4 before index and avoid absurd gaps in sparse or
     * partially imaged tracks. */
    if (gap > 16)
        gap -= 8;
    if (gap < 8)
        gap = 8;
    if (gap > 255)
        gap = 255;
    return gap;
}

/* Copy-protected tracks can hold more sector data than a physical track can.
 * Written end to end they wrap around the index and wipe the first sectors,
 * so the largest data fields are cut short until all of them fit, as the TD0,
 * IMD and D88 loaders do.  Reads are still served from the image. */
static void
nfd_raw_lengths(void *priv, int side, const nfd_t *dev, const nfd_track_t *trk,
                const uint16_t sflags, uint16_t *raw_len)
{
    fdd_drive_t *drv = (fdd_drive_t *) priv;
    uint32_t     raw_bytes;
    uint32_t     used;
    const uint32_t per_sector = (sflags & 0x08) ? 62u : 44u;

    for (uint16_t i = 0; i < trk->count; i++)
        raw_len[i] = nfd_track_sector(dev, trk, i)->size;

    raw_bytes = common_get_raw_size(drv, side) >> 4;

    for (;;) {
        uint16_t big = 0;

        used = ((sflags & 0x08) ? 146u : 73u) + ((uint32_t) trk->count * (per_sector + 8u));
        for (uint16_t i = 0; i < trk->count; i++) {
            used += raw_len[i];
            if (raw_len[i] > raw_len[big])
                big = i;
        }
        if ((used <= raw_bytes) || (raw_len[big] <= 3))
            return;
        raw_len[big] = 3;
    }
}

static void
nfd_build_side(void *priv, int side)
{
    fdd_drive_t *drv     = (fdd_drive_t *) priv;
    nfd_t       *dev     = drv->local;
    int          logical = (dev->track << 1) | side;
    nfd_track_t *trk;
    uint16_t     pos;
    int          gap2;
    int          gap3;
    uint16_t     raw_len[NFD_MAX_SECTORS];

    if ((logical < 0) || (logical >= NFD_TRACKS))
        return;
    trk = &dev->tracks[logical];
    if (!trk->present)
        return;

    dev->building   = 1;
    dev->build_side = (uint8_t) side;

    pos  = d86f_prepare_pretrack(drv, side, 0);
    gap2 = (dev->current_side_flags[side] & 0x08) ? 22 : 11;
    nfd_raw_lengths(drv, side, dev, trk, dev->current_side_flags[side], raw_len);
    gap3 = nfd_gap3_for_track(drv, side, dev, trk, dev->current_side_flags[side], raw_len);

    for (uint16_t i = 0; i < trk->count; i++) {
        const nfd_sector_t *sec   = nfd_track_sector(dev, trk, i);
        uint8_t             id[4] = { sec->c, sec->h, sec->r, sec->n };

        pos = d86f_prepare_sector(drv, side, pos, id, sec->data, raw_len[i],
                                  gap2, gap3, sector_flags(sec));
    }

    dev->building = 0;
}

static void
nfd_seek(void *priv, int track)
{
    fdd_drive_t *drv = (fdd_drive_t *) priv;
    nfd_t       *dev = drv->local;

    if (dev == NULL)
        return;

    /* 40-track media in an 80-track double-step drive uses every other
     * physical cylinder, like the IMG/IMD loaders. */
    if (!dev->track_width && fdd_doublestep_40(drv))
        track /= 2;
    if (track < 0)
        track = 0;

    dev->track = track;
    d86f_set_cur_track(drv, track);

    for (int side = 0; side < 2; side++)
        dev->current_side_flags[side] = nfd_flags_for_track(dev, (track << 1) | side);

    d86f_zero_track(drv);
    for (int side = 0; side < dev->sides; side++)
        nfd_build_side(drv, side);

    dev->building          = 0;
    dev->current_sector[0] = dev->current_sector[1] = NULL;
}

static void
nfd_set_sector(void *priv, int side, uint8_t c, uint8_t h, uint8_t r, uint8_t n)
{
    fdd_drive_t *drv = (fdd_drive_t *) priv;
    nfd_t       *dev = drv->local;
    int          logical;
    nfd_track_t *trk;

    if ((dev == NULL) || (side < 0) || (side > 1))
        return;
    dev->current_sector[side] = NULL;
    logical                   = (dev->track << 1) | side;
    if ((logical < 0) || (logical >= NFD_TRACKS))
        return;
    trk = &dev->tracks[logical];
    if (!trk->present)
        return;

    for (uint16_t i = 0; i < trk->count; i++) {
        nfd_sector_t *sec = &dev->sectors[trk->first + i];

        if ((sec->c == c) && (sec->h == h) && (sec->r == r) && (sec->n == n)) {
            dev->current_sector[side] = sec;
            return;
        }
    }
}

static uint8_t
nfd_read_data(void *priv, int side, uint16_t pos)
{
    fdd_drive_t        *drv = (fdd_drive_t *) priv;
    const nfd_t        *dev = drv->local;
    const nfd_sector_t *sec;

    if ((dev == NULL) || (side < 0) || (side > 1))
        return 0xf6;
    sec = dev->current_sector[side];
    if ((sec == NULL) || (pos >= sec->size))
        return 0xf6;
    return sec->data[pos];
}

/* A sector cut short on the raw track has no matching CRC there, so the
 * image's own status decides. */
static int
nfd_data_crc_ok(void *priv, int side)
{
    fdd_drive_t        *drv = (fdd_drive_t *) priv;
    const nfd_t        *dev = drv->local;
    const nfd_sector_t *sec;

    if ((dev == NULL) || (side < 0) || (side > 1))
        return -1;
    sec = dev->current_sector[side];
    if (sec == NULL)
        return -1;
    return (sector_flags(sec) & SECTOR_CRC_ERROR) ? 0 : 1;
}

static void
nfd_write_data(void *priv, int side, uint16_t pos, uint8_t data)
{
    fdd_drive_t  *drv = (fdd_drive_t *) priv;
    nfd_t        *dev = drv->local;
    nfd_sector_t *sec;

    if ((dev == NULL) || !dev->writable || drv->writeprot || (side < 0) || (side > 1))
        return;
    sec = dev->current_sector[side];
    if ((sec == NULL) || (pos >= sec->size))
        return;
    sec->data[pos] = data;
    dev->dirty     = 1;
}

static void
nfd_writeback(void *priv)
{
    fdd_drive_t *drv = (fdd_drive_t *) priv;
    nfd_t       *dev = drv->local;
    int          ok  = 1;

    if ((dev == NULL) || !dev->dirty || !dev->writable || (dev->fp == NULL) || drv->writeprot)
        return;

    for (uint32_t i = 0; i < dev->sector_count; i++) {
        const nfd_sector_t *sec = &dev->sectors[i];

        if ((fseek(dev->fp, (long) sec->offset, SEEK_SET) != 0) ||
            (fwrite(sec->data, 1, sec->size, dev->fp) != sec->size))
            ok = 0;
    }

    if (ok && (fflush(dev->fp) == 0))
        dev->dirty = 0;
    else
        pclog("[PC98-NFD] Failed to save floppy image; retaining dirty state\n");
}

static int
nfd_format_track(UNUSED(void *priv), UNUSED(int side),
                 UNUSED(const d86f_format_id_t *ids), UNUSED(uint16_t count),
                 UNUSED(uint8_t fill))
{
    /* Formatting would resize tracks and move every later sector. */
    return 0;
}

static int
nfd_format_conditions(UNUSED(void *priv))
{
    return 0;
}

static uint32_t
nfd_index_hole_pos(UNUSED(void *priv), UNUSED(int side))
{
    return 0;
}

static int
nfd_open_image(nfd_t *dev, const char *fn)
{
    long size;

    dev->fp = plat_fopen(fn, "rb+");
    if (dev->fp != NULL)
        dev->writable = 1;
    else {
        dev->fp       = plat_fopen(fn, "rb");
        dev->writable = 0;
    }
    if (dev->fp == NULL)
        return 0;

    if (fseek(dev->fp, 0, SEEK_END) != 0)
        return 0;
    size = ftell(dev->fp);
    if (size < 0 || (uint64_t) size > SIZE_MAX)
        return 0;
    if (fseek(dev->fp, 0, SEEK_SET) != 0)
        return 0;

    dev->file_size = (size_t) size;
    dev->image     = (uint8_t *) malloc(dev->file_size ? dev->file_size : 1);
    if (dev->image == NULL)
        return 0;
    if (fread(dev->image, 1, dev->file_size, dev->fp) != dev->file_size)
        return 0;
    return 1;
}

static void
nfd_free(nfd_t *dev)
{
    free(dev->sectors);
    free(dev->image);
    if (dev->fp != NULL)
        fclose(dev->fp);
    free(dev);
}

void
nfd_load(void *priv, char *fn)
{
    fdd_drive_t *drv = (fdd_drive_t *) priv;
    nfd_t       *dev;
    int          first = -1;
    uint8_t      writable;

    d86f_unregister(drv);

    dev = (nfd_t *) calloc(1, sizeof(nfd_t));
    if (dev == NULL)
        goto fail;

    if (!nfd_open_image(dev, fn))
        goto fail_dev;
    writable = dev->writable;
    if (!nfd_parse(dev))
        goto fail_dev;
    /* The header's write protect and a read-only file both win. */
    dev->writable = writable && dev->writable && !drv->read_only;
    drv->writeprot = dev->writable ? 0 : 1;

    for (int t = 0; t < NFD_TRACKS; t++)
        if (dev->tracks[t].present) {
            first = t;
            break;
        }

    dev->disk_flags = (dev->sides == 2) ? 0x08 : 0x00;
    if ((first < 0) || ((dev->sectors[dev->tracks[first].first].pda & 0xf0) != 0x10))
        dev->disk_flags |= 0x02; /* HD density hole. */
    if (drv->writeprot)
        dev->disk_flags |= 0x10;

    drv->local = dev;

    dev->current_side_flags[0] = nfd_flags_for_track(dev, first < 0 ? 0 : first);
    dev->current_side_flags[1] = dev->current_side_flags[0];

    drv->d86f_handler.disk_flags        = disk_flags;
    drv->d86f_handler.side_flags        = side_flags;
    drv->d86f_handler.writeback         = nfd_writeback;
    drv->d86f_handler.set_sector        = nfd_set_sector;
    drv->d86f_handler.format_track      = nfd_format_track;
    drv->d86f_handler.read_data         = nfd_read_data;
    drv->d86f_handler.write_data        = nfd_write_data;
    drv->d86f_handler.data_crc_ok       = nfd_data_crc_ok;
    drv->d86f_handler.format_conditions = nfd_format_conditions;
    drv->d86f_handler.extra_bit_cells   = null_extra_bit_cells;
    drv->d86f_handler.encoded_data      = common_encoded_data;
    drv->d86f_handler.read_revolution   = common_read_revolution;
    drv->d86f_handler.index_hole_pos    = nfd_index_hole_pos;
    drv->d86f_handler.get_raw_size      = common_get_raw_size;
    drv->d86f_handler.check_crc         = 1;
    d86f_set_version(drv, D86FVER);
    d86f_common_handlers(drv);

    const fdd_format_t ops = {
        .seek        = nfd_seek,
        .readaddress = NULL
    };

    fdd_format_set(drv, &ops);

    /* Populate the first track immediately, matching the other sector-image
     * loaders and avoiding a blank revolution before the first seek. */
    nfd_seek(drv, 0);
    return;

fail_dev:
    nfd_free(dev);
fail:
    memset(drv->image_path, 0, sizeof(drv->image_path));
    drv->empty = 1;
}

void
nfd_close(void *priv)
{
    fdd_drive_t *drv = (fdd_drive_t *) priv;
    nfd_t       *dev = drv->local;

    if (dev == NULL)
        return;

    nfd_writeback(drv);
    d86f_unregister(drv);
    drv->fmt.seek = NULL;

    nfd_free(dev);
    drv->local = NULL;
}
