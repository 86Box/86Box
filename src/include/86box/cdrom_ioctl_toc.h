/*
 * 86Box    A hypervisor and IBM PC system emulator that specializes in
 *          running old operating systems and software designed for IBM
 *          PC systems and compatibles from 1981 through fairly recent
 *          system designs based on the PCI bus.
 *
 *          This file is part of the 86Box distribution.
 *
 *          Table of contents, Q sub-channel and drive identifier helpers
 *          for host optical drives. Nothing here talks to a drive.
 *
 * Authors: Arjan Vlek,
 *          Claude (Opus 5.5)
 *
 *          Copyright 2026 Arjan Vlek.
 */
#ifndef CDROM_IOCTL_TOC_H
#define CDROM_IOCTL_TOC_H

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* Allocation length of READ TOC, and the most descriptors that fit in it. */
#define IOCTL_TOC_BUF_SIZE    8192
#define IOCTL_TOC_MAX_ENTRIES ((IOCTL_TOC_BUF_SIZE - 4) / 11)

/* The values of is_dvd() in cdrom_ops_t. */
#define IOCTL_MEDIA_CD        0
#define IOCTL_MEDIA_DVD       1
#define IOCTL_MEDIA_HDDVD     2
#define IOCTL_MEDIA_BLURAY    3

typedef struct ioctl_toc_t {
    int              num; /* 0 if there is no valid table of contents. */
    int              media;
    uint32_t         last_block; /* Not for CDs. */
    int              has_audio;
    int              has_data;
    raw_track_info_t rti[IOCTL_TOC_MAX_ENTRIES];
} ioctl_toc_t;

/*
 * Parse the response to READ TOC format 2 (full) or 0 (normal, MSF). "received"
 * is the number of bytes the drive really sent. Return 1 if the list is complete
 * and usable; otherwise return 0 and leave the table empty.
 */
extern int ioctl_toc_parse_full(ioctl_toc_t *toc, const uint8_t *buf, size_t received);
extern int ioctl_toc_parse_normal(ioctl_toc_t *toc, const uint8_t *buf, size_t received);

/*
 * Make a table with one data track, for discs that are not CDs. "last_block" is the last
 * LBA from READ CAPACITY. Return 0 if the disc has no data.
 */
extern int ioctl_toc_make_single(ioctl_toc_t *toc, int media, uint32_t last_block);

/* Type of disc for a profile from GET CONFIGURATION. */
extern int ioctl_media_from_profile(int profile);

/* Index of the track that holds an LBA; -1 before the first track and in a lead-out. */
extern int      ioctl_toc_find_track(const ioctl_toc_t *toc, uint32_t lba);
extern int      ioctl_toc_get_track_info(const ioctl_toc_t *toc, uint32_t track, int end,
                                         track_info_t *ti);
extern uint8_t  ioctl_toc_get_track_type(const ioctl_toc_t *toc, uint32_t lba);
/* The last readable LBA. For a CD: the lead-out of the last session - 1. */
extern uint32_t ioctl_toc_get_last_block(const ioctl_toc_t *toc);

/* Expand 12 bytes of Q to the 96-byte layout of the core, which has Q in bit 6. */
extern void ioctl_q_expand(uint8_t *dst, const uint8_t *q);
/* Make 12 bytes of Q for an LBA. The 150 sectors before the disc data are negative. */
extern void ioctl_q_make(const ioctl_toc_t *toc, int32_t lba, uint8_t *q);
/* Make the sync bytes and the header of a mode 1 sector (16 bytes). */
extern void ioctl_make_header(uint8_t *dst, uint32_t lba);

/*
 * Drive identifiers, "ioctl://optical/<bus>:<id 1>:<id 2>:<serial>:<name>", with
 * "#<n>" at the end for the second and later identical drives. Each part is
 * trimmed and percent-encoded. The name is for display only.
 */
#define IOCTL_OPTICAL_PREFIX "ioctl://optical/"

typedef struct ioctl_drive_id_t {
    int  is_usb;
    char id1[64]; /* USB: vendor ID, decimal. Otherwise: vendor name. */
    char id2[64]; /* USB: product ID, decimal. Otherwise: product name. */
    char serial[128];
    char name[128];
    int  instance; /* 1 for the first drive with this identifier. */
} ioctl_drive_id_t;

/* Return 1 on success, 0 if the path is not valid or does not fit. */
extern int ioctl_id_encode(const ioctl_drive_id_t *id, char *path, size_t len);
extern int ioctl_id_decode(const char *path, ioctl_drive_id_t *id);
/* Compare everything except the name, and the instance only if asked. */
extern int ioctl_id_equal(const ioctl_drive_id_t *a, const ioctl_drive_id_t *b, int instance);
/* Remove spaces at the start and the end. */
extern void ioctl_id_trim(char *s);

#ifdef __cplusplus
}
#endif

#endif /* CDROM_IOCTL_TOC_H */
