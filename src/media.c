/*
 * 86Box    A hypervisor and IBM PC system emulator that specializes in
 *          running old operating systems and software designed for IBM
 *          PC systems and compatibles from 1981 through fairly recent
 *          system designs based on the PCI bus.
 *
 *          This file is part of the 86Box distribution.
 *
 *          Removable media: the layer between every caller and the
 *          drivers' mount, eject and reload entrypoints. See media.h.
 *
 * Authors: David Hrdlička, <hrdlickadavid@outlook.com>
 *
 *          Copyright 2026 David Hrdlička.
 */
#include <stdatomic.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <86box/86box.h>
#include <86box/config.h>
#include <86box/fat_image.h>
#include <86box/ui.h>
#include <86box/indicator.h>
#include <86box/media.h>
#include <86box/media_series.h>
#include <86box/thread.h>

_Static_assert((int) MEDIA_CASSETTE == (int) IND_CASSETTE, "media_kind_t must match indicator_kind_t");
_Static_assert((int) MEDIA_CARTRIDGE == (int) IND_CARTRIDGE, "media_kind_t must match indicator_kind_t");
_Static_assert((int) MEDIA_FLOPPY == (int) IND_FLOPPY, "media_kind_t must match indicator_kind_t");
_Static_assert((int) MEDIA_CDROM == (int) IND_CDROM, "media_kind_t must match indicator_kind_t");
_Static_assert((int) MEDIA_RDISK == (int) IND_RDISK, "media_kind_t must match indicator_kind_t");
_Static_assert((int) MEDIA_MO == (int) IND_MO, "media_kind_t must match indicator_kind_t");
_Static_assert((int) MEDIA_TAPE == (int) IND_TAPE, "media_kind_t must match indicator_kind_t");
_Static_assert((int) MEDIA_MD == (int) IND_MD, "media_kind_t must match indicator_kind_t");

static const media_ops_t *const media_ops[MEDIA_KIND_MAX] = {
    [MEDIA_CASSETTE]  = &cassette_media_ops,
    [MEDIA_CARTRIDGE] = &cartridge_media_ops,
    [MEDIA_FLOPPY]    = &fdd_media_ops,
    [MEDIA_CDROM]     = &cdrom_media_ops,
    [MEDIA_RDISK]     = &rdisk_media_ops,
    [MEDIA_MO]        = &mo_media_ops,
    [MEDIA_TAPE]      = &tape_media_ops,
    [MEDIA_MD]        = &md_media_ops,
};

/* Drives changed since the frontend last looked, one bit per drive. */
static atomic_uint changed[MEDIA_KIND_MAX][MEDIA_CHANGE_WORDS];

/* The set of images a drive goes through with media_step(). */
typedef struct {
    media_series_t series;
    char           prefix[16]; /* the schemes the mount was asked for with, for every image of the set */
    int            wp;         /* likewise the write protection */
    char          *source;     /* the path of the image first mounted from a numbered set, as media_get_source()
                                  returns it; NULL until the first step, as it is the current image till then */
    unsigned       serial;     /* counts the changes of any of the above, other than a refresh */
} drive_series_t;

/* Guarded by series_lock(), which is never held while a driver is called or a directory is read. */
static drive_series_t drive_series[MEDIA_KIND_MAX][MEDIA_MAX_DRIVES];

static _Atomic(mutex_t *) series_mutex;

/* The driver of a kind, or NULL for an unknown kind or an id out of range. */
static const media_ops_t *
ops(media_kind_t kind, int id)
{
    if ((id < 0) || (id >= media_drive_count(kind)))
        return NULL;

    return media_ops[kind];
}

static void
series_lock(void)
{
    mutex_t *mutex = atomic_load(&series_mutex);

    /* Nothing initializes this module, so the first one here makes the mutex. */
    if (mutex == NULL) {
        mutex_t *made = thread_create_mutex();

        if (atomic_compare_exchange_strong(&series_mutex, &mutex, made))
            mutex = made;
        else
            thread_close_mutex(made);
    }
    thread_wait_mutex(mutex);
}

static void
series_unlock(void)
{
    thread_release_mutex(atomic_load(&series_mutex));
}

static void
series_free(drive_series_t *ds)
{
    media_series_free(&ds->series);
    free(ds->source);
    ds->source = NULL;
}

/* The part of a requested path after the schemes. */
static const char *
skip_schemes(const char *request)
{
    static const char *const schemes[] = { "wp://", "hsf://", "udf://" };
    const char              *path      = request;

    for (size_t i = 0; i < (sizeof(schemes) / sizeof(schemes[0])); i++) {
        const size_t len = strlen(schemes[i]);

        if (!strncmp(path, schemes[i], len) && (((size_t) (path - request) + len) < sizeof(((drive_series_t *) 0)->prefix)))
            path += len;
    }
    return path;
}

/* Writes a path of a series, or of its playlist, in the form in which the image history and the configuration
   have paths: with the schemes, with write protection as one of them, and with slashes. */
static void
series_full_path(const media_ops_t *o, const drive_series_t *ds, const char *path, char *buf, size_t size)
{
    const int wp = ds->wp && (o->is_write_protected != NULL) && strncmp(ds->prefix, "wp://", 5);

    if (size == 0)
        return;
    snprintf(buf, size, "%s%s%s", wp ? "wp://" : "", ds->prefix, path);
#ifdef _WIN32
    for (; *buf != '\0'; buf++) {
        if (*buf == '\\')
            *buf = '/';
    }
#endif
}

/* Makes the series for a requested path. Returns whether the image was found in its directory; if not, it
   is alone in the series. A host drive has none, and neither has a playlist that can't be used. */
static int
series_make(drive_series_t *ds, const char *request, int wp)
{
    const char *path = skip_schemes(request);

    memset(ds, 0, sizeof(*ds));
    ds->wp = wp;
    memcpy(ds->prefix, request, (size_t) (path - request));

    if ((path[0] == '\0') || !strncmp(path, "ioctl://", 8))
        return 0;
    if (media_series_is_m3u(path))
        return media_series_from_m3u(&ds->series, path);
    return media_series_from_directory(&ds->series, path);
}

/* Puts *ds in place and leaves what was there in it, if the series is still the one with the serial.
   Returns the new serial, or the same one if it isn't. Called with the lock held. */
static unsigned
series_swap(drive_series_t *current, drive_series_t *ds, unsigned serial)
{
    const drive_series_t old = *current;

    if (old.serial != serial)
        return serial;

    *current        = *ds;
    current->serial = serial + 1;
    *ds             = old;
    return current->serial;
}

int
media_drive_count(media_kind_t kind)
{
    if ((kind < 0) || (kind >= MEDIA_KIND_MAX))
        return 0;

    const int count = media_ops[kind]->count;
    return (count < MEDIA_MAX_DRIVES) ? count : MEDIA_MAX_DRIVES;
}

int
media_is_present(media_kind_t kind, int id)
{
    const media_ops_t *o = ops(kind, id);

    return (o != NULL) && o->is_present(id);
}

int
media_is_empty(media_kind_t kind, int id)
{
    const media_ops_t *o = ops(kind, id);

    return (o == NULL) || o->is_empty(id);
}

int
media_is_write_protected(media_kind_t kind, int id)
{
    const media_ops_t *o = ops(kind, id);

    if ((o == NULL) || (o->is_write_protected == NULL) || o->is_empty(id))
        return 0;

    return o->is_write_protected(id);
}

char *
media_get_path(media_kind_t kind, int id, char *buf, size_t size)
{
    const media_ops_t *o = ops(kind, id);

    if (size > 0)
        snprintf(buf, size, "%s", (o != NULL) ? o->get_path(id) : "");
    return buf;
}

char *
media_get_source(media_kind_t kind, int id, char *buf, size_t size)
{
    const media_ops_t *o = ops(kind, id);
    char               image[MAX_IMAGE_PATH_LEN];

    media_get_path(kind, id, image, sizeof(image));
    if (size > 0)
        snprintf(buf, size, "%s", image);
    if (image[0] == '\0')
        return buf;

    /* An image that isn't in the series was put in by the driver on its own, and is its own source. */
    series_lock();
    const drive_series_t *ds = &drive_series[kind][id];
    if (((ds->series.playlist != NULL) || (ds->source != NULL)) &&
        (media_series_find(&ds->series, skip_schemes(image)) >= 0)) {
        if (ds->series.playlist != NULL)
            series_full_path(o, ds, ds->series.playlist, buf, size);
        else if (size > 0)
            snprintf(buf, size, "%s", ds->source);
    }
    series_unlock();

    return buf;
}

/* Tells the frontend to look at a drive. */
static void
announce(media_kind_t kind, int id)
{
    atomic_fetch_or(&changed[kind][id / 32], 1u << (id % 32));
    ui_notify(UI_NOTIFY_MEDIA);
}

void
media_changed(media_kind_t kind, int id)
{
    if (ops(kind, id) == NULL)
        return;

    indicator_set((indicator_kind_t) kind, id, IND_EMPTY, media_is_empty(kind, id));
    indicator_set((indicator_kind_t) kind, id, IND_WRITE_PROTECT, media_is_write_protected(kind, id));

    config_save();

    announce(kind, id);
}

media_changes_t
media_take_changed(media_kind_t kind)
{
    media_changes_t changes = { 0 };

    if ((kind < 0) || (kind >= MEDIA_KIND_MAX))
        return changes;

    for (int i = 0; i < MEDIA_CHANGE_WORDS; i++)
        changes.bits[i] = atomic_exchange(&changed[kind][i], 0);

    return changes;
}

/* The driver of an attached drive, or why there is none. */
static media_result_t
check(media_kind_t kind, int id, const media_ops_t **o)
{
    *o = ops(kind, id);

    if (*o == NULL)
        return MEDIA_ERR_INVALID;
    if (!(*o)->is_present(id))
        return MEDIA_ERR_NO_DEVICE;
    return MEDIA_OK;
}

void
media_refresh_series(media_kind_t kind, int id)
{
    drive_series_t *current;
    drive_series_t  fresh = { 0 };
    char            path[MAX_IMAGE_PATH_LEN];
    unsigned        serial;
    int             first;
    int             playlist;
    int             found;

    if (ops(kind, id) == NULL)
        return;
    current = &drive_series[kind][id];

    /* From the current entry and not from the image in the drive: after an eject or a failed load there is
       none, or it is another one. */
    series_lock();
    serial   = current->serial;
    first    = (current->series.count == 0);
    playlist = (current->series.playlist != NULL);
    if (!first)
        snprintf(path, sizeof(path), "%s", current->series.paths[current->series.index]);
    series_unlock();

    /* Read once, when it was mounted. */
    if (playlist)
        return;

    if (first) {
        media_get_path(kind, id, path, sizeof(path));
        (void) series_make(&fresh, path, 0);
        found = (fresh.series.count > 0);
    } else
        found = media_series_from_directory(&fresh.series, path);

    if (found) {
        series_lock();
        if (first)
            (void) series_swap(current, &fresh, serial);
        else if (current->serial == serial) {
            const media_series_t old = current->series;

            current->series = fresh.series;
            fresh.series    = old;
        }
        series_unlock();
    }
    series_free(&fresh);
}

/* Makes the series of an image that was loaded from the configuration, if that wasn't done yet. */
static void
series_need(media_kind_t kind, int id)
{
    int count;

    series_lock();
    count = drive_series[kind][id].series.count;
    series_unlock();

    if (count == 0)
        media_refresh_series(kind, id);
}

/* Mounts an image in a drive that was checked, whatever its series. The driver reports every outcome with
   media_changed(), a folder that can't be built included, so the frontend also sees the series as it is
   now: the caller changes it before, not after. */
static media_result_t
mount_image(const media_ops_t *o, int id, const char *path, int wp, media_status_t *st)
{
    st->fat_result = o->mount(id, path, wp, &st->left_out);
    if (st->fat_result != FAT_IMAGE_OK)
        return MEDIA_ERR_FOLDER;
    return o->is_empty(id) ? MEDIA_ERR_LOAD : MEDIA_OK;
}

media_result_t
media_mount(media_kind_t kind, int id, const char *path, int wp, media_status_t *status)
{
    media_status_t     st = { FAT_IMAGE_OK, 0 };
    const media_ops_t *o;
    media_result_t     ret = check(kind, id, &o);

    if (ret == MEDIA_OK) {
        if ((path == NULL) || (path[0] == '\0'))
            ret = media_eject(kind, id);
        else {
            drive_series_t *current = &drive_series[kind][id];
            drive_series_t  other; /* the new series, then the previous one */
            char            first[MAX_IMAGE_PATH_LEN];
            unsigned        serial;
            int             restored = 0;

            (void) series_make(&other, path, wp);
            if (media_series_is_m3u(skip_schemes(path))) {
                if (other.series.count == 0) {
                    if (status)
                        *status = st;
                    return MEDIA_ERR_PLAYLIST;
                }
                snprintf(first, sizeof(first), "%s%s", other.prefix, other.series.paths[0]);
                path = first;
            }

            series_lock();
            serial = series_swap(current, &other, current->serial);
            series_unlock();

            ret = mount_image(o, id, path, wp, &st);

            /* The previous disk stayed in the drive, and so does its series. */
            if ((ret == MEDIA_ERR_FOLDER) && !o->is_empty(id)) {
                series_lock();
                restored = series_swap(current, &other, serial) != serial;
                series_unlock();
            }
            series_free(&other);

            /* The driver's own report came while the new series was there. */
            if (restored)
                announce(kind, id);
        }
    }

    if (status)
        *status = st;
    return ret;
}

int
media_get_adjacent(media_kind_t kind, int id, int dir, char *buf, size_t size)
{
    const char *path;

    if (size > 0)
        buf[0] = '\0';
    if (ops(kind, id) == NULL)
        return 0;

    series_need(kind, id);

    series_lock();
    path = media_series_peek(&drive_series[kind][id].series, dir);
    if ((path != NULL) && (size > 0))
        snprintf(buf, size, "%s", path);
    series_unlock();

    return path != NULL;
}

void
media_reset_series(media_kind_t kind, int id)
{
    drive_series_t *current;

    if (ops(kind, id) == NULL)
        return;
    current = &drive_series[kind][id];

    series_lock();
    series_free(current);
    current->serial++;
    series_unlock();
}

int
media_prepare(media_kind_t kind, int id, const char *path, char *buf, size_t size)
{
    drive_series_t fresh = { 0 };

    if (ops(kind, id) == NULL)
        return 0;

    /* The series of anything else is made when it is first needed. */
    if (media_series_is_m3u(skip_schemes(path))) {
        if (!series_make(&fresh, path, 0))
            return 0;
        snprintf(buf, size, "%s%s", fresh.prefix, fresh.series.paths[0]);
    } else
        snprintf(buf, size, "%s", path);

    series_lock();
    (void) series_swap(&drive_series[kind][id], &fresh, drive_series[kind][id].serial);
    series_unlock();
    series_free(&fresh);
    return 1;
}

int
media_get_playlist(media_kind_t kind, int id, char *buf, size_t size, int *index)
{
    const media_ops_t    *o = ops(kind, id);
    const drive_series_t *ds;
    int                   ret;

    if (size > 0)
        buf[0] = '\0';
    if (o == NULL)
        return 0;
    ds = &drive_series[kind][id];

    series_lock();
    ret = (ds->series.playlist != NULL);
    if (ret) {
        series_full_path(o, ds, ds->series.playlist, buf, size);
        *index = ds->series.index;
    }
    series_unlock();

    return ret;
}

void
media_set_playlist(media_kind_t kind, int id, const char *path, int index)
{
    drive_series_t fresh = { 0 };
    char           image[MAX_IMAGE_PATH_LEN];

    if (ops(kind, id) == NULL)
        return;

    if ((path != NULL) && media_series_is_m3u(skip_schemes(path)) && series_make(&fresh, path, 0)) {
        fresh.series.index = index;
        media_get_path(kind, id, image, sizeof(image));
        if (image[0] != '\0')
            fresh.series.index = media_series_find(&fresh.series, skip_schemes(image));
        if ((fresh.series.index < 0) || (fresh.series.index >= fresh.series.count))
            series_free(&fresh);
    }

    series_lock();
    (void) series_swap(&drive_series[kind][id], &fresh, drive_series[kind][id].serial);
    series_unlock();
    series_free(&fresh);
}

media_result_t
media_step(media_kind_t kind, int id, int dir, media_status_t *status)
{
    media_status_t     st = { FAT_IMAGE_OK, 0 };
    const media_ops_t *o;
    media_result_t     ret = check(kind, id, &o);

    if (ret == MEDIA_OK) {
        drive_series_t *current = &drive_series[kind][id];
        char            path[MAX_IMAGE_PATH_LEN];
        const char     *target;
        int             wp = 0;

        media_refresh_series(kind, id);

        series_lock();
        if ((current->source == NULL) && (current->series.playlist == NULL) &&
            (media_series_peek(&current->series, dir) != NULL)) {
            series_full_path(o, current, current->series.paths[current->series.index], path, sizeof(path));
            current->source = strdup(path);
        }
        target = media_series_move(&current->series, dir);
        if (target != NULL) {
            snprintf(path, sizeof(path), "%s%s", current->prefix, target);
            wp = current->wp;
            current->serial++;
        }
        series_unlock();

        /* If the mount fails, the position stays on the image that failed, so that the next step goes past
           it. A floppy keeps its disk when a folder or archive can't be built: next and previous are then
           relative to the image that failed and not to the disk in the drive. */
        if (target != NULL)
            ret = mount_image(o, id, path, wp, &st);
        else
            ret = MEDIA_ERR_NO_ADJACENT;
    }

    if (status)
        *status = st;
    return ret;
}

media_result_t
media_eject(media_kind_t kind, int id)
{
    const media_ops_t   *o;
    const media_result_t ret = check(kind, id, &o);

    if (ret == MEDIA_OK) {
        /* The last chance to see what is in the drive. */
        series_need(kind, id);
        o->eject(id);
    }

    return ret;
}

media_result_t
media_reload(media_kind_t kind, int id)
{
    const media_ops_t *o;
    media_result_t     ret = check(kind, id, &o);

    if (ret != MEDIA_OK)
        return ret;
    if (o->reload == NULL)
        return MEDIA_ERR_UNSUPPORTED;

    o->reload(id);
    return o->is_empty(id) ? MEDIA_ERR_LOAD : MEDIA_OK;
}
