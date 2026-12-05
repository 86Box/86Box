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
#include <string.h>
#include <wchar.h>
#include <86box/86box.h>
#include <86box/timer.h>
#include <86box/device.h>
#include <86box/config.h>
#include <86box/machine.h>
#include <86box/cassette.h>
#include <86box/cartridge.h>
#include <86box/fdd.h>
#include <86box/fdd_86f.h>
#include <86box/fat_image.h>
#include <86box/cdrom.h>
#include <86box/scsi_device.h>
#include <86box/rdisk.h>
#include <86box/mo.h>
#include <86box/scsi_tape.h>
#include <86box/md.h>
#include <86box/runctl.h>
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

/* The changed masks have one bit per drive. */
_Static_assert((CART_NUM <= 32) && (FDD_NUM <= 32) && (CDROM_NUM <= 32) && (RDISK_NUM <= 32) &&
               (MO_NUM <= 32) && (TAPE_NUM <= 32) && (MD_NUM <= 32), "too many drives for a changed mask");

/* Drives changed since the frontend last looked, one mask per kind. */
static atomic_uint changed[MEDIA_KIND_MAX];

int
media_drive_count(media_kind_t kind)
{
    switch (kind) {
        case MEDIA_CASSETTE:
            return 1;
        case MEDIA_CARTRIDGE:
            return CART_NUM;
        case MEDIA_FLOPPY:
            return FDD_NUM;
        case MEDIA_CDROM:
            return CDROM_NUM;
        case MEDIA_RDISK:
            return RDISK_NUM;
        case MEDIA_MO:
            return MO_NUM;
        case MEDIA_TAPE:
            return TAPE_NUM;
        case MEDIA_MD:
            return MD_NUM;
        default:
            return 0;
    }
}

static int
valid(media_kind_t kind, int id)
{
    return (id >= 0) && (id < media_drive_count(kind));
}

static int
tape_is_bridged(int id)
{
    return (tape_drives[id].bus_type == TAPE_BUS_FDC) || (tape_drives[id].bus_type == TAPE_BUS_LPT);
}

int
media_is_present(media_kind_t kind, int id)
{
    if (!valid(kind, id))
        return 0;

    switch (kind) {
        case MEDIA_CASSETTE:
            return cassette != NULL;
        case MEDIA_CARTRIDGE:
            return machine_has_cartridge(machine) != 0;
        case MEDIA_FLOPPY:
            return drives[id].type != 0;
        case MEDIA_CDROM:
            return cdrom[id].bus_type != CDROM_BUS_DISABLED;
        case MEDIA_RDISK:
            return rdisk_drives[id].priv != NULL;
        case MEDIA_MO:
            return mo_drives[id].priv != NULL;
        case MEDIA_TAPE:
            return tape_is_bridged(id) || (tape_drives[id].priv != NULL);
        case MEDIA_MD:
            return md_drives[id].priv != NULL;
        default:
            return 0;
    }
}

int
media_is_empty(media_kind_t kind, int id)
{
    if (!valid(kind, id))
        return 1;

    switch (kind) {
        case MEDIA_CASSETTE:
            return (cassette == NULL) || (cassette->fname == NULL);
        case MEDIA_CARTRIDGE:
            return cart_fns[id][0] == '\0';
        case MEDIA_FLOPPY:
            return drives[id].image_path[0] == '\0';
        case MEDIA_CDROM:
            return cdrom[id].image_path[0] == '\0';
        case MEDIA_RDISK:
            return rdisk_drives[id].fp == NULL;
        case MEDIA_MO:
            return mo_drives[id].fp == NULL;
        case MEDIA_TAPE:
            /* A failed SCSI/ATAPI load can leave a stale image_path behind; the open file is what counts.
               The FDC and LPT tapes keep their file elsewhere. */
            if (tape_is_bridged(id))
                return tape_drives[id].image_path[0] == '\0';
            return tape_drives[id].fp == NULL;
        case MEDIA_MD:
            return md_drives[id].fp == NULL;
        default:
            return 1;
    }
}

int
media_is_write_protected(media_kind_t kind, int id)
{
    if (media_is_empty(kind, id))
        return 0;

    switch (kind) {
        case MEDIA_CASSETTE:
            return !!cassette_ui_writeprot;
        case MEDIA_FLOPPY:
            return !!drives[id].writeprot;
        case MEDIA_RDISK:
            /* The driver may make an image read-only on its own (e.g. a ZIP 100 disk in a ZIP 750). */
            return !!rdisk_drives[id].read_only;
        case MEDIA_MO:
            return !!mo_drives[id].read_only;
        case MEDIA_TAPE:
            return !!tape_drives[id].read_only;
        case MEDIA_MD:
            return !!md_drives[id].read_only;
        default:
            return 0;
    }
}

char *
media_get_path(media_kind_t kind, int id, char *buf, size_t size)
{
    const char *path = "";

    if (valid(kind, id)) {
        switch (kind) {
            case MEDIA_CASSETTE:
                path = cassette_fname;
                break;
            case MEDIA_CARTRIDGE:
                path = cart_fns[id];
                break;
            case MEDIA_FLOPPY:
                path = drives[id].image_path;
                break;
            case MEDIA_CDROM:
                path = cdrom[id].image_path;
                break;
            case MEDIA_RDISK:
                path = rdisk_drives[id].image_path;
                break;
            case MEDIA_MO:
                path = mo_drives[id].image_path;
                break;
            case MEDIA_TAPE:
                path = tape_drives[id].image_path;
                break;
            case MEDIA_MD:
                path = md_drives[id].image_path;
                break;
            default:
                break;
        }
    }

    if (size > 0)
        snprintf(buf, size, "%s", path);
    return buf;
}

/* The follow-up of every change, whoever made it. */
static void
announce(media_kind_t kind, int id)
{
    indicator_set((indicator_kind_t) kind, id, IND_EMPTY, media_is_empty(kind, id));
    indicator_set((indicator_kind_t) kind, id, IND_WRITE_PROTECT, media_is_write_protected(kind, id));

    config_save();

    atomic_fetch_or(&changed[kind], 1u << id);
    ui_notify(UI_NOTIFY_MEDIA);
}

void
media_changed(media_kind_t kind, int id)
{
    if (valid(kind, id))
        announce(kind, id);
}

uint32_t
media_take_changed(media_kind_t kind)
{
    if ((kind < 0) || (kind >= MEDIA_KIND_MAX))
        return 0;

    return atomic_exchange(&changed[kind], 0);
}

static media_result_t
check(media_kind_t kind, int id)
{
    if (!valid(kind, id))
        return MEDIA_ERR_INVALID;
    if (!media_is_present(kind, id))
        return MEDIA_ERR_NO_DEVICE;
    return MEDIA_OK;
}

static void
drive_eject(media_kind_t kind, int id)
{
    switch (kind) {
        case MEDIA_CASSETTE:
            cassette_drive_eject(id);
            break;
        case MEDIA_CARTRIDGE:
            cartridge_drive_eject(id);
            break;
        case MEDIA_FLOPPY:
            fdd_drive_eject(id);
            break;
        case MEDIA_CDROM:
            cdrom_drive_eject(id);
            break;
        case MEDIA_RDISK:
            rdisk_drive_eject(id);
            break;
        case MEDIA_MO:
            mo_drive_eject(id);
            break;
        case MEDIA_TAPE:
            tape_drive_eject(id);
            break;
        case MEDIA_MD:
            md_drive_eject(id);
            break;
        default:
            break;
    }
}

static int
drive_mount(media_kind_t kind, int id, const char *path, int wp, int *left_out)
{
    switch (kind) {
        case MEDIA_CASSETTE:
            return cassette_drive_mount(id, path, wp, left_out);
        case MEDIA_CARTRIDGE:
            return cartridge_drive_mount(id, path, wp, left_out);
        case MEDIA_FLOPPY:
            return fdd_drive_mount(id, path, wp, left_out);
        case MEDIA_CDROM:
            return cdrom_drive_mount(id, path, wp, left_out);
        case MEDIA_RDISK:
            return rdisk_drive_mount(id, path, wp, left_out);
        case MEDIA_MO:
            return mo_drive_mount(id, path, wp, left_out);
        case MEDIA_TAPE:
            return tape_drive_mount(id, path, wp, left_out);
        case MEDIA_MD:
            return md_drive_mount(id, path, wp, left_out);
        default:
            return FAT_IMAGE_OK;
    }
}

media_result_t
media_mount(media_kind_t kind, int id, const char *path, int wp, media_status_t *status)
{
    media_status_t st  = { FAT_IMAGE_OK, 0 };
    media_result_t ret = check(kind, id);

    if (ret == MEDIA_OK) {
        if ((path == NULL) || (path[0] == '\0'))
            drive_eject(kind, id);
        else {
            st.fat_result = drive_mount(kind, id, path, wp, &st.left_out);
            if (st.fat_result != FAT_IMAGE_OK)
                ret = MEDIA_ERR_FOLDER;
            else if (media_is_empty(kind, id))
                ret = MEDIA_ERR_LOAD;
        }

        announce(kind, id);
    }

    if (status)
        *status = st;
    return ret;
}

media_result_t
media_eject(media_kind_t kind, int id)
{
    const media_result_t ret = check(kind, id);

    if (ret == MEDIA_OK) {
        drive_eject(kind, id);
        announce(kind, id);
    }

    return ret;
}

media_result_t
media_reload(media_kind_t kind, int id)
{
    media_result_t ret = check(kind, id);

    if (ret != MEDIA_OK)
        return ret;

    switch (kind) {
        case MEDIA_CDROM:
            cdrom_drive_reload(id);
            break;
        case MEDIA_RDISK:
            rdisk_drive_reload(id);
            break;
        case MEDIA_MO:
            mo_drive_reload(id);
            break;
        case MEDIA_TAPE:
            tape_drive_reload(id);
            break;
        case MEDIA_MD:
            md_drive_reload(id);
            break;
        default:
            return MEDIA_ERR_UNSUPPORTED;
    }

    announce(kind, id);
    return media_is_empty(kind, id) ? MEDIA_ERR_LOAD : MEDIA_OK;
}

media_result_t
media_cdrom_insert_blank(int id, const char *path, int type)
{
    media_result_t ret = check(MEDIA_CDROM, id);

    if (ret != MEDIA_OK)
        return ret;
    if (!media_is_empty(MEDIA_CDROM, id))
        return MEDIA_ERR_NOT_EMPTY;

    if (cdrom_insert_blank(&cdrom[id], path, type) != 0)
        ret = MEDIA_ERR_LOAD;

    announce(MEDIA_CDROM, id);
    return ret;
}

media_result_t
media_floppy_export_86f(int id, const char *path)
{
    char fn[MAX_IMAGE_PATH_LEN];
    int  ok;

    if (!valid(MEDIA_FLOPPY, id) || (path == NULL))
        return MEDIA_ERR_INVALID;
    if (media_is_empty(MEDIA_FLOPPY, id))
        return MEDIA_ERR_LOAD;

    snprintf(fn, sizeof(fn), "%s", path);

    /* The CPU thread may be writing to the disk. */
    runctl_sync_pause();
    ok = d86f_export(&drives[id], fn);
    runctl_sync_resume();

    return ok ? MEDIA_OK : MEDIA_ERR_WRITE;
}
