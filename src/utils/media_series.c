/*
 * 86Box    A hypervisor and IBM PC system emulator that specializes in
 *          running old operating systems and software designed for IBM
 *          PC systems and compatibles from 1981 through fairly recent
 *          system designs based on the PCI bus.
 *
 *          This file is part of the 86Box distribution.
 *
 *          The images of a multi-disk set, in order. See media_series.h.
 *
 * Authors: David Hrdlička, <hrdlickadavid@outlook.com>
 *
 *          Copyright 2026 David Hrdlička.
 */
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <86box/86box.h>
#include <86box/path.h>
#include <86box/plat.h>
#include <86box/plat_dir.h>
#include <86box/media_series.h>

/* Longer playlists are something else with the wrong extension. */
#define M3U_MAX_SIZE (1024 * 1024)

/* A file name that differs from the wanted one only in its number. The number is compared as a string, as
   it can have any length. */
typedef struct {
    const char *name;
    const char *digits; /* without leading zeros, so none at all for zero */
    size_t      len;    /* of digits */
    size_t      width;  /* with leading zeros */
    int         rank;   /* which to prefer of several with the same number, lowest first */
} candidate_t;

static int
is_digit(char c)
{
    return (c >= '0') && (c <= '9');
}

static char
fold(char c)
{
    return ((c >= 'A') && (c <= 'Z')) ? (char) (c - 'A' + 'a') : c;
}

/* Whether the first len characters are the same but for case; stops at a terminator. */
static int
same(const char *a, const char *b, size_t len)
{
    for (size_t i = 0; i < len; i++) {
        if (fold(a[i]) != fold(b[i]))
            return 0;
        if (a[i] == '\0')
            break;
    }
    return 1;
}

static int
is_separator(char c)
{
#ifdef _WIN32
    return (c == '/') || (c == '\\');
#else
    return c == '/';
#endif
}

/* Where the file name in a path starts. */
static size_t
name_offset(const char *path)
{
    size_t offset = 0;

    for (size_t i = 0; path[i] != '\0'; i++) {
        if (is_separator(path[i]))
            offset = i + 1;
    }
    return offset;
}

/* A path in the form in which equal ones compare equal, or NULL if out of memory. A path that went through the
   configuration comes back with other separators and without some of its "..". */
static char *
canonical(const char *path)
{
    char  *out = (char *) malloc(strlen(path) + 2);
    size_t len = 0;

    if (out == NULL)
        return NULL;

    /* Every part goes into out with a slash after it. */
    while (*path != '\0') {
        const size_t start = len;
        size_t       last  = len; /* where the part before this one starts */

        while ((*path != '\0') && !is_separator(*path)) {
#ifdef _WIN32
            out[len++] = fold(*path++);
#else
            out[len++] = *path++;
#endif
        }
        if (*path != '\0')
            path++;

        while ((last > 0) && ((last == start) || (out[last - 1] != '/')))
            last--;

        const size_t size = len - start;
        const size_t prev = (start > last) ? (start - last - 1) : 0;
        if (((size == 0) && (start > 1)) || ((size == 1) && (out[start] == '.')))
            len = start;
        else if ((size == 2) && !memcmp(&out[start], "..", 2) && (prev > 0) && (out[start - 2] != ':')
                 && ((prev != 2) || memcmp(&out[last], "..", 2)))
            len = last;
        else
            out[len++] = '/';
    }
    out[len] = '\0';
    return out;
}

/* Reads the name as the model with another number in place of its digits at start to end. */
static int
candidate_parse(candidate_t *c, const char *name, const char *model, size_t start, size_t end)
{
    size_t pos = start;

    if (!same(name, model, start))
        return 0;
    while (is_digit(name[pos]))
        pos++;
    if ((pos == start) || !same(&name[pos], &model[end], strlen(&model[end]) + 1))
        return 0;

    c->name  = name;
    c->width = pos - start;
    while ((start < pos) && (name[start] == '0'))
        start++;
    c->digits = &name[start];
    c->len    = pos - start;
    return 1;
}

static int
number_compare(const candidate_t *a, const candidate_t *b)
{
    if (a->len != b->len)
        return (a->len < b->len) ? -1 : 1;
    return memcmp(a->digits, b->digits, a->len);
}

static int
candidate_compare(const void *va, const void *vb)
{
    const candidate_t *a   = (const candidate_t *) va;
    const candidate_t *b   = (const candidate_t *) vb;
    int                ret = number_compare(a, b);

    if (ret == 0)
        ret = a->rank - b->rank;
    if ((ret == 0) && (a->width != b->width))
        ret = (a->width < b->width) ? -1 : 1;
    /* Names that differ only in case: any order, but always the same one. */
    return ret ? ret : strcmp(a->name, b->name);
}

/* Whether b is one higher than a. */
static int
is_successor(const candidate_t *a, const candidate_t *b)
{
    int carry = 1;

    if (b->len < a->len)
        return 0;
    for (size_t i = 1; i <= b->len; i++) {
        const int digit = ((i <= a->len) ? (a->digits[a->len - i] - '0') : 0) + carry;

        if ((b->digits[b->len - i] - '0') != (digit % 10))
            return 0;
        carry = digit / 10;
    }
    return !carry;
}

/* Makes the list of one unbroken run. The current entry gets the path as it is, the others its directory. */
static int
series_fill(media_series_t *series, const char *path, size_t dir_len, const candidate_t *run, int count, int index)
{
    memset(series, 0, sizeof(*series));
    series->paths = (char **) calloc((size_t) count, sizeof(char *));
    if (series->paths == NULL)
        return 0;
    series->count = count;
    series->index = index;

    for (int i = 0; i < count; i++) {
        const char  *name = (i == index) ? &path[dir_len] : run[i].name;
        const size_t len  = strlen(name) + 1;

        series->paths[i] = (char *) malloc(dir_len + len);
        if (series->paths[i] == NULL) {
            media_series_free(series);
            return 0;
        }
        memcpy(series->paths[i], path, dir_len);
        memcpy(&series->paths[i][dir_len], name, len);
    }
    return 1;
}

/* Tries the digits at start to end of the name; returns whether they have a neighbour, with the series
   filled (or empty, if out of memory). */
static int
series_from_run(media_series_t *series, const char *path, size_t dir_len, size_t start, size_t end,
                char *const *names, int count, candidate_t *found)
{
    const char *model = &path[dir_len];
    candidate_t current;
    int         num  = 0;
    int         kept = 0;
    int         index = 0;

    if (!candidate_parse(&current, model, model, start, end))
        return 0;
    current.rank = 0;
    found[num++] = current;

    for (int i = 0; i < count; i++) {
        candidate_t *c = &found[num];

        /* The file itself stands for its number, whatever else has the same one. */
        if (!candidate_parse(c, names[i], model, start, end) || (number_compare(c, &current) == 0))
            continue;
        /* 10 fits after both 9 and 09, 010 only after 009. */
        c->rank = (c->width == ((c->len > current.width) ? c->len : current.width)) ? 0 : 1;
        num++;
    }
    qsort(found, (size_t) num, sizeof(*found), candidate_compare);

    /* One of each number. */
    for (int i = 0; i < num; i++) {
        if (kept && (number_compare(&found[kept - 1], &found[i]) == 0))
            continue;
        if (found[i].name == model)
            index = kept;
        found[kept++] = found[i];
    }

    int first = index;
    int last  = index;
    while ((first > 0) && is_successor(&found[first - 1], &found[first]))
        first--;
    while ((last < (kept - 1)) && is_successor(&found[last], &found[last + 1]))
        last++;
    if (first == last)
        return 0;

    (void) series_fill(series, path, dir_len, &found[first], last - first + 1, index - first);
    return 1;
}

int
media_series_from_names(media_series_t *series, const char *path, char *const *names, int count)
{
    const size_t dir_len = name_offset(path);
    const char  *name    = &path[dir_len];
    const char  *dot     = strrchr(name, '.');
    size_t       end     = (dot != NULL) ? (size_t) (dot - name) : strlen(name);
    int          listed  = 0;

    memset(series, 0, sizeof(*series));

    for (int i = 0; (i < count) && !listed; i++)
        listed = same(names[i], name, strlen(name) + 1);

    if (listed) {
        /* One more for the file itself. */
        candidate_t *found = (candidate_t *) malloc(((size_t) count + 1) * sizeof(candidate_t));
        if (found == NULL)
            return 0;

        while (end > 0) {
            size_t start;

            while ((end > 0) && !is_digit(name[end - 1]))
                end--;
            for (start = end; (start > 0) && is_digit(name[start - 1]); start--)
                ;
            if ((start < end) && series_from_run(series, path, dir_len, start, end, names, count, found)) {
                free(found);
                return series->count > 0;
            }
            end = start;
        }
        free(found);
    }

    return series_fill(series, path, dir_len, NULL, 1, 0) && listed;
}

int
media_series_from_directory(media_series_t *series, const char *path)
{
    const size_t dir_len = name_offset(path);
    char       **names   = NULL;
    char        *dir     = (char *) malloc(dir_len + 2);
    int          count   = -1;

    if (dir != NULL) {
        /* With the separator, which a root directory needs; the current directory has none. */
        memcpy(dir, path, dir_len);
        strcpy(&dir[dir_len], dir_len ? "" : ".");
        count = plat_dir_list_files(dir, &names);
        free(dir);
    }

    const int ret = media_series_from_names(series, path, names, (count > 0) ? count : 0);
    if (count >= 0)
        plat_dir_free_list(names, count);
    return ret;
}

int
media_series_is_m3u(const char *path)
{
    const size_t len = strlen(path);

    return (len > 4) && same(&path[len - 4], ".m3u", 4) && strncmp(path, "ioctl://", 8);
}

/* The contents of a playlist with a terminator after them, or NULL. */
static char *
m3u_read(const char *path)
{
    FILE  *fp  = plat_fopen(path, "rb");
    char  *buf = NULL;
    size_t len = 0;

    if (fp == NULL)
        return NULL;

    buf = (char *) malloc(M3U_MAX_SIZE + 1);
    if (buf != NULL)
        len = fread(buf, 1, M3U_MAX_SIZE + 1, fp);
    if (ferror(fp) || (len > M3U_MAX_SIZE)) {
        free(buf);
        buf = NULL;
    }
    fclose(fp);

    if (buf != NULL)
        buf[len] = '\0';
    return buf;
}

int
media_series_from_m3u(media_series_t *series, const char *path)
{
    const size_t dir_len  = name_offset(path);
    char        *text     = m3u_read(path);
    char        *next     = text;
    int          capacity = 0;

    memset(series, 0, sizeof(*series));
    if (text == NULL)
        return 0;
    series->playlist = strdup(path);

    if (!strncmp(next, "\xEF\xBB\xBF", 3))
        next += 3;

    while ((series->playlist != NULL) && (*next != '\0')) {
        char *line = next;

        next += strcspn(next, "\r\n");
        if (*next != '\0')
            *next++ = '\0';

        if ((line[strspn(line, " \t")] == '\0') || (line[0] == '#') || media_series_is_m3u(line) ||
            !strncmp(line, "ioctl://", 8))
            continue;

        const size_t prefix = path_abs(line) ? 0 : dir_len;
        const size_t len    = strlen(line) + 1;
        if ((prefix + len) > MEDIA_SERIES_PATH_MAX)
            continue;

        if (series->count == capacity) {
            char **grown = (char **) realloc(series->paths, (size_t) (capacity + 16) * sizeof(char *));
            if (grown == NULL)
                goto no_memory;
            series->paths = grown;
            capacity += 16;
        }
        char *entry = (char *) malloc(prefix + len);
        if (entry == NULL)
            goto no_memory;
        memcpy(entry, path, prefix);
        memcpy(&entry[prefix], line, len);
        series->paths[series->count++] = entry;
    }

    free(text);
    if (series->count == 0)
        media_series_free(series);
    return series->count > 0;

no_memory:
    free(text);
    media_series_free(series);
    return 0;
}

int
media_series_find(const media_series_t *series, const char *path)
{
    char *wanted = canonical(path);
    int   found  = -1;

    /* The current one first, as a playlist may have an image more than once. */
    for (int i = -1; (wanted != NULL) && (i < series->count) && (found < 0); i++) {
        const int index = (i < 0) ? series->index : i;

        if ((index < 0) || (index >= series->count))
            continue;

        char *entry = canonical(series->paths[index]);
        if ((entry != NULL) && !strcmp(entry, wanted))
            found = index;
        free(entry);
    }
    free(wanted);
    return found;
}

const char *
media_series_peek(const media_series_t *series, int dir)
{
    const int index = series->index + (dir > 0) - (dir < 0);

    if ((dir == 0) || (index < 0) || (index >= series->count))
        return NULL;
    return series->paths[index];
}

const char *
media_series_move(media_series_t *series, int dir)
{
    const char *path = media_series_peek(series, dir);

    if (path != NULL)
        series->index += (dir > 0) ? 1 : -1;
    return path;
}

void
media_series_free(media_series_t *series)
{
    for (int i = 0; i < series->count; i++)
        free(series->paths[i]);
    free(series->paths);
    free(series->playlist);
    memset(series, 0, sizeof(*series));
}
