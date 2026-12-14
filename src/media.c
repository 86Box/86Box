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
#include <86box/86box.h>
#include <86box/config.h>
#include <86box/fat_image.h>
#include <86box/ui.h>
#include <86box/indicator.h>
#include <86box/media.h>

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

/* Drives changed since the frontend last looked, one mask per kind (one bit per drive, so at most 32). */
static atomic_uint changed[MEDIA_KIND_MAX];

/* The driver of a kind, or NULL for an unknown kind or an id out of range. */
static const media_ops_t *
ops(media_kind_t kind, int id)
{
    if ((kind < 0) || (kind >= MEDIA_KIND_MAX) || (id < 0) || (id >= media_ops[kind]->count) || (id >= 32))
        return NULL;

    return media_ops[kind];
}

int
media_drive_count(media_kind_t kind)
{
    if ((kind < 0) || (kind >= MEDIA_KIND_MAX))
        return 0;

    return media_ops[kind]->count;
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

void
media_changed(media_kind_t kind, int id)
{
    if (ops(kind, id) == NULL)
        return;

    indicator_set((indicator_kind_t) kind, id, IND_EMPTY, media_is_empty(kind, id));
    indicator_set((indicator_kind_t) kind, id, IND_WRITE_PROTECT, media_is_write_protected(kind, id));

    config_save();

    atomic_fetch_or(&changed[kind], 1u << id);
    ui_notify(UI_NOTIFY_MEDIA);
}

uint32_t
media_take_changed(media_kind_t kind)
{
    if ((kind < 0) || (kind >= MEDIA_KIND_MAX))
        return 0;

    return atomic_exchange(&changed[kind], 0);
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

media_result_t
media_mount(media_kind_t kind, int id, const char *path, int wp, media_status_t *status)
{
    media_status_t     st = { FAT_IMAGE_OK, 0 };
    const media_ops_t *o;
    media_result_t     ret = check(kind, id, &o);

    if (ret == MEDIA_OK) {
        if ((path == NULL) || (path[0] == '\0'))
            o->eject(id);
        else {
            st.fat_result = o->mount(id, path, wp, &st.left_out);
            if (st.fat_result != FAT_IMAGE_OK)
                ret = MEDIA_ERR_FOLDER;
            else if (o->is_empty(id))
                ret = MEDIA_ERR_LOAD;
        }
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

    if (ret == MEDIA_OK)
        o->eject(id);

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
