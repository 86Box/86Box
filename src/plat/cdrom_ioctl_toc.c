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
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <86box/86box.h>
#include <86box/cdrom.h>
#include <86box/cdrom_ioctl_toc.h>

static int
is_track(const raw_track_info_t *t)
{
    /* With ADR 5, points 1 to 40 are skip intervals and not tracks. */
    return (t->point >= 1) && (t->point <= 99) && ((t->adr_ctl >> 4) != 5);
}

static int64_t
entry_lba(const raw_track_info_t *t)
{
    return (int64_t) MSFtoLBA(t->pm, t->ps, t->pf) - 150;
}

static int
find_point(const ioctl_toc_t *toc, const uint8_t session, const uint8_t point)
{
    for (int i = 0; i < toc->num; i++)
        if ((toc->rti[i].session == session) && (toc->rti[i].point == point) &&
            ((point > 99) || is_track(&toc->rti[i])))
            return i;

    return -1;
}

/* Check that each track has a lead-out, and set has_audio and has_data. */
static int
toc_finish(ioctl_toc_t *toc)
{
    int tracks = 0;

    for (int i = 0; i < toc->num; i++) {
        const raw_track_info_t *t = &toc->rti[i];

        if (!is_track(t))
            continue;

        if (find_point(toc, t->session, 0xa2) == -1) {
            tracks = 0;
            break;
        }

        tracks++;
        if (t->adr_ctl & 0x04)
            toc->has_data = 1;
        else
            toc->has_audio = 1;
    }

    if (tracks == 0)
        memset(toc, 0x00, sizeof(ioctl_toc_t));

    return tracks > 0;
}

/* Number of descriptors, or 0 if the list is not complete. */
static int
toc_count(const uint8_t *buf, const size_t received, const size_t entry_size)
{
    if (received < 4)
        return 0;

    /* The length does not include its own 2 bytes. */
    const size_t total = (size_t) ((buf[0] << 8) | buf[1]) + 2;

    if ((total <= 4) || (total > received) || (((total - 4) % entry_size) != 0))
        return 0;

    return (int) ((total - 4) / entry_size);
}

int
ioctl_toc_parse_full(ioctl_toc_t *toc, const uint8_t *buf, const size_t received)
{
    const int num = toc_count(buf, received, sizeof(raw_track_info_t));

    memset(toc, 0x00, sizeof(ioctl_toc_t));

    if ((num == 0) || (num > IOCTL_TOC_MAX_ENTRIES))
        return 0;

    memcpy(toc->rti, &buf[4], (size_t) num * sizeof(raw_track_info_t));
    toc->num = num;

    return toc_finish(toc);
}

int
ioctl_toc_parse_normal(ioctl_toc_t *toc, const uint8_t *buf, const size_t received)
{
    const int      num  = toc_count(buf, received, 8);
    const uint8_t *lead = NULL;
    int            out  = 3;

    memset(toc, 0x00, sizeof(ioctl_toc_t));

    /* At most 99 tracks and the lead-out. */
    if ((num < 2) || (num > 100))
        return 0;

    for (int i = 0; i < num; i++) {
        const uint8_t    *d = &buf[4 + (i * 8)];
        raw_track_info_t *t;

        if (d[2] == 0xaa) {
            lead = d;
            continue;
        }

        t = &toc->rti[out++];

        /* This format has no session numbers, so everything is session 1. */
        t->session = 1;
        t->adr_ctl = (d[1] & 0xf0) ? d[1] : (d[1] | 0x10);
        t->point   = d[2];
        t->pm      = d[5];
        t->ps      = d[6];
        t->pf      = d[7];
    }

    if (lead != NULL) {
        for (int i = 0; i < 3; i++) {
            toc->rti[i].session = 1;
            toc->rti[i].adr_ctl = (lead[1] & 0xf0) ? lead[1] : (lead[1] | 0x10);
            toc->rti[i].point   = 0xa0 + i;
        }

        toc->rti[0].pm = buf[2]; /* First track */
        toc->rti[1].pm = buf[3]; /* Last track */
        toc->rti[2].pm = lead[5];
        toc->rti[2].ps = lead[6];
        toc->rti[2].pf = lead[7];

        toc->num = out;
    }

    return toc_finish(toc);
}

int
ioctl_toc_find_track(const ioctl_toc_t *toc, const uint32_t lba)
{
    int64_t best = INT64_MIN;
    int     ret  = -1;

    for (int i = 0; i < toc->num; i++) {
        const int64_t start = entry_lba(&toc->rti[i]);

        if (is_track(&toc->rti[i]) && (start <= (int64_t) lba) && (start > best)) {
            best = start;
            ret  = i;
        }
    }

    if (ret != -1) {
        const int lead_out = find_point(toc, toc->rti[ret].session, 0xa2);

        if ((lead_out == -1) || ((int64_t) lba >= entry_lba(&toc->rti[lead_out])))
            ret = -1;
    }

    return ret;
}

int
ioctl_toc_get_track_info(const ioctl_toc_t *toc, const uint32_t track, const int end,
                         track_info_t *ti)
{
    const raw_track_info_t *t   = NULL;
    const raw_track_info_t *pos = NULL;

    /* Some emulated controllers get the end of the disc from the lead-out. */
    if (track == 0xa2) {
        for (int i = 0; i < toc->num; i++)
            if ((toc->rti[i].point == 0xa2) && ((t == NULL) || (entry_lba(&toc->rti[i]) > entry_lba(t))))
                t = &toc->rti[i];
    } else if ((track >= 1) && (track <= 99))
        for (int i = 0; i < toc->num; i++)
            if (is_track(&toc->rti[i]) && (toc->rti[i].point == track)) {
                t = &toc->rti[i];
                break;
            }

    if (t == NULL)
        return 0;

    pos = t;
    if (end && (track != 0xa2)) {
        int next = (track < 99) ? find_point(toc, t->session, (uint8_t) (track + 1)) : -1;

        if (next == -1)
            next = find_point(toc, t->session, 0xa2);
        if (next == -1)
            return 0;

        pos = &toc->rti[next];
    }

    ti->number = t->point;
    ti->attr   = t->adr_ctl;
    ti->m      = pos->pm;
    ti->s      = pos->ps;
    ti->f      = pos->pf;

    return 1;
}

uint8_t
ioctl_toc_get_track_type(const ioctl_toc_t *toc, const uint32_t lba)
{
    const int track = ioctl_toc_find_track(toc, lba);

    if (track == -1)
        return CD_TRACK_NORMAL;

    if (!(toc->rti[track].adr_ctl & 0x04))
        return CD_TRACK_AUDIO;

    /* The disc type (CD-ROM, CD-i or XA) is in the PSEC field of point A0. */
    const int first = find_point(toc, toc->rti[track].session, 0xa0);

    return (first == -1) ? CD_TRACK_NORMAL : toc->rti[first].ps;
}

uint32_t
ioctl_toc_get_last_block(const ioctl_toc_t *toc)
{
    int64_t last = 0;

    if (toc->media != IOCTL_MEDIA_CD)
        return toc->last_block;

    for (int i = 0; i < toc->num; i++)
        if ((toc->rti[i].point == 0xa2) && (entry_lba(&toc->rti[i]) - 1 > last))
            last = entry_lba(&toc->rti[i]) - 1;

    return (uint32_t) last;
}

int
ioctl_toc_make_single(ioctl_toc_t *toc, const int media, const uint32_t last_block)
{
    /* The fields hold a maximum of 255:59:74. Real drives report this for large discs. */
    const uint32_t max = (256 * 60 * 75) - 1;
    const uint32_t end = (last_block >= (max - 150)) ? max : (last_block + 1 + 150);

    memset(toc, 0x00, sizeof(ioctl_toc_t));

    if (last_block == 0)
        return 0;

    toc->num        = 4;
    toc->media      = media;
    toc->last_block = last_block;
    toc->has_data   = 1;

    for (int i = 0; i < toc->num; i++) {
        toc->rti[i].session = 1;
        toc->rti[i].adr_ctl = 0x14;
    }

    toc->rti[0].point = 0xa0;
    toc->rti[0].pm    = 1;
    toc->rti[1].point = 0xa1;
    toc->rti[1].pm    = 1;
    toc->rti[2].point = 0xa2;
    toc->rti[2].pm    = (uint8_t) (end / (60 * 75));
    toc->rti[2].ps    = (uint8_t) ((end / 75) % 60);
    toc->rti[2].pf    = (uint8_t) (end % 75);
    toc->rti[3].point = 1;
    toc->rti[3].ps    = 2;

    return 1;
}

int
ioctl_media_from_profile(const int profile)
{
    if ((profile >= 0x10) && (profile <= 0x2b))
        return IOCTL_MEDIA_DVD;
    if ((profile >= 0x40) && (profile <= 0x43))
        return IOCTL_MEDIA_BLURAY;
    if ((profile >= 0x50) && (profile <= 0x5a))
        return IOCTL_MEDIA_HDDVD;

    return IOCTL_MEDIA_CD;
}

/* DVDs have more minutes than 2 BCD digits hold, so the minutes start at 0 again. */
static void
put_msf(uint8_t *dst, const uint32_t frames)
{
    dst[0] = (uint8_t) bin2bcd((int) ((frames / (60 * 75)) % 100));
    dst[1] = (uint8_t) bin2bcd((int) ((frames / 75) % 60));
    dst[2] = (uint8_t) bin2bcd((int) (frames % 75));
}

void
ioctl_q_make(const ioctl_toc_t *toc, const int32_t lba, uint8_t *q)
{
    const int32_t frame = (lba < -150) ? 0 : (lba + 150);
    int           track = (lba < 0) ? -1 : ioctl_toc_find_track(toc, (uint32_t) lba);
    uint16_t      crc   = 0;

    memset(q, 0x00, 12);

    /* Before the first track, and after the limit of the table for large discs. */
    for (int i = 0; (track == -1) && (i < toc->num); i++)
        if (is_track(&toc->rti[i]))
            track = i;

    if (track != -1) {
        const raw_track_info_t *t     = &toc->rti[track];
        const int32_t           start = (int32_t) entry_lba(t) + 150;

        q[0] = (uint8_t) (((t->adr_ctl & 0x0f) << 4) | (t->adr_ctl >> 4));
        q[1] = (uint8_t) bin2bcd(t->point);
        q[2] = (frame >= start) ? 1 : 0;
        /* In the pause before a track, this time decreases to 0. */
        put_msf(&q[3], (uint32_t) ((frame >= start) ? (frame - start) : (start - frame - 1)));
    }
    put_msf(&q[7], (uint32_t) frame);

    for (int i = 0; i < 10; i++) {
        crc ^= (uint16_t) (q[i] << 8);
        for (int j = 0; j < 8; j++)
            crc = (uint16_t) ((crc & 0x8000) ? ((crc << 1) ^ 0x1021) : (crc << 1));
    }
    crc   = (uint16_t) ~crc;
    q[10] = (uint8_t) (crc >> 8);
    q[11] = (uint8_t) crc;
}

void
ioctl_make_header(uint8_t *dst, const uint32_t lba)
{
    dst[0] = 0x00;
    memset(&dst[1], 0xff, 10);
    dst[11] = 0x00;
    put_msf(&dst[12], lba + 150);
    dst[15] = 0x01;
}

void
ioctl_q_expand(uint8_t *dst, const uint8_t *q)
{
    for (int i = 0; i < 12; i++)
        for (int j = 0; j < 8; j++)
            dst[(i * 8) + j] = ((q[i] >> (7 - j)) & 0x01) << 6;
}

void
ioctl_id_trim(char *s)
{
    const size_t start = strspn(s, " ");
    size_t       len   = strlen(s + start);

    memmove(s, s + start, len + 1);
    while ((len > 0) && (s[len - 1] == ' '))
        s[--len] = '\0';
}

/* Append a string, percent-encoded if "raw" is 0. Return 0 if it does not fit. */
static int
id_append(char *path, const size_t len, const char *s, const int raw)
{
    static const char safe[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789-._~";
    size_t            pos    = strlen(path);

    for (; *s != '\0'; s++) {
        const int    plain = raw || (strchr(safe, *s) != NULL);
        const size_t need  = plain ? 1 : 3;

        if ((pos + need) >= len)
            return 0;

        if (plain)
            path[pos] = *s;
        else
            snprintf(&path[pos], len - pos, "%%%02X", (unsigned char) *s);

        pos += need;
        path[pos] = '\0';
    }

    return 1;
}

int
ioctl_id_encode(const ioctl_drive_id_t *id, char *path, const size_t len)
{
    const char *part[4] = { id->id1, id->id2, id->serial, id->name };
    char        temp[128];
    int         ret;

    if (len == 0)
        return 0;

    path[0] = '\0';
    ret     = id_append(path, len, IOCTL_OPTICAL_PREFIX, 1) &&
              id_append(path, len, id->is_usb ? "usb" : "dev", 1);

    for (int i = 0; ret && (i < 4); i++) {
        snprintf(temp, sizeof(temp), "%s", part[i]);
        ioctl_id_trim(temp);
        ret = id_append(path, len, ":", 1) && id_append(path, len, temp, 0);
    }

    if (ret && (id->instance > 1)) {
        snprintf(temp, sizeof(temp), "#%i", id->instance);
        ret = id_append(path, len, temp, 1);
    }

    if (!ret)
        path[0] = '\0';

    return ret;
}

static int
hex_digit(const char c)
{
    if ((c >= '0') && (c <= '9'))
        return c - '0';
    if ((c >= 'A') && (c <= 'F'))
        return c - 'A' + 10;
    if ((c >= 'a') && (c <= 'f'))
        return c - 'a' + 10;

    return -1;
}

/* Decode up to one of the characters in "stop", and return its position. */
static const char *
id_decode_part(const char *s, const char *stop, char *dst, const size_t len)
{
    size_t pos = 0;

    while ((*s != '\0') && (strchr(stop, *s) == NULL)) {
        char c = *s++;

        if (c == '%') {
            const int hi = hex_digit(s[0]);
            const int lo = (hi < 0) ? -1 : hex_digit(s[1]);

            if ((lo < 0) || ((hi | lo) == 0))
                return NULL;

            c = (char) ((hi << 4) | lo);
            s += 2;
        }

        if ((pos + 1) >= len)
            return NULL;
        dst[pos++] = c;
    }

    dst[pos] = '\0';

    return s;
}

int
ioctl_id_decode(const char *path, ioctl_drive_id_t *id)
{
    const char *s = path;

    memset(id, 0x00, sizeof(ioctl_drive_id_t));
    id->instance = 1;

    if (strncmp(s, IOCTL_OPTICAL_PREFIX, strlen(IOCTL_OPTICAL_PREFIX)) != 0)
        return 0;
    s += strlen(IOCTL_OPTICAL_PREFIX);

    if (strncmp(s, "usb:", 4) == 0)
        id->is_usb = 1;
    else if (strncmp(s, "dev:", 4) != 0)
        return 0;
    s += 4;

    if (((s = id_decode_part(s, ":#", id->id1, sizeof(id->id1))) == NULL) || (*s++ != ':'))
        return 0;
    if (((s = id_decode_part(s, ":#", id->id2, sizeof(id->id2))) == NULL) || (*s++ != ':'))
        return 0;
    if (((s = id_decode_part(s, ":#", id->serial, sizeof(id->serial))) == NULL) || (*s++ != ':'))
        return 0;
    if ((s = id_decode_part(s, ":#", id->name, sizeof(id->name))) == NULL)
        return 0;

    if (*s == '#') {
        char      *end;
        const long n = strtol(s + 1, &end, 10);

        if ((end == (s + 1)) || (*end != '\0') || (n < 2) || (n > 99))
            return 0;
        id->instance = (int) n;
    } else if (*s != '\0')
        return 0;

    return 1;
}

int
ioctl_id_equal(const ioctl_drive_id_t *a, const ioctl_drive_id_t *b, const int instance)
{
    return (a->is_usb == b->is_usb) && !strcmp(a->id1, b->id1) && !strcmp(a->id2, b->id2) &&
           !strcmp(a->serial, b->serial) && (!instance || (a->instance == b->instance));
}
