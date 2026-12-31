/*
 * 86Box    A hypervisor and IBM PC system emulator that specializes in
 *          running old operating systems and software designed for IBM
 *          PC systems and compatibles from 1981 through fairly recent
 *          system designs based on the PCI bus.
 *
 *          This file is part of the 86Box distribution.
 *
 *          What picking an image for a drive needs to know, shared by the
 *          on-screen display and the SDL frontend's media menu.
 *
 * Authors: David Hrdlička, <hrdlickadavid@outlook.com>
 *
 *          Copyright 2026 David Hrdlička.
 */
#include <cstdarg>
#include <cstdint>
#include <cstdio>
#include <cstring>

#include <86box/86box.h>
#include <86box/timer.h>
#include <86box/device.h>
#include <86box/scsi_device.h>
#include <86box/cartridge.h>
#include <86box/cassette.h>
#include <86box/cdrom.h>
#include <86box/fdd.h>
#include <86box/md.h>
#include <86box/mo.h>
#include <86box/path.h>
#include <86box/plat.h>
#include <86box/rdisk.h>
#include <86box/scsi_tape.h>

#include "osd_media.hpp"

static const char *const cassette_exts[] = {
    ".pcm", ".raw", ".wav", ".cas", nullptr
};

static const char *const cart_exts[] = {
    ".a", ".b", ".jrc", nullptr
};

static const char *const floppy_exts[] = {
    ".0??", ".1??", ".??0",
    ".86f", ".cq?", ".ddi", ".dsk",
    ".fdf", ".fdi", ".flp", ".hdm", ".im?", ".json", ".mfm", ".pfi", ".pri", ".psi", ".raw", ".scp",
    ".td0", ".vfd", ".xdf", ".m3u",
    nullptr
};

/* .ccd/.nrg/.mdf not supported by backend; .mdx is encrypted MDS. */
static const char *const cd_exts[] = {
    ".iso", ".cue", ".toc", ".ccd", ".mds", ".mdx", ".b5t", ".b6t", ".nrg", ".aaruf", ".aaruformat", ".aif", ".chd",
    ".m3u", nullptr
};

static const char *const rdisk_exts[] = {
    ".im?", ".rdi", ".sdi", ".zdi", nullptr
};

static const char *const mo_exts[] = {
    ".im?", ".mdi", nullptr
};

static const char *const tape_exts[] = {
    ".tap", nullptr
};

static const char *const md_exts[] = {
    ".img", nullptr
};

/* Last path picked for each kind of drive: images, and folders. */
static std::string last_picked[MEDIA_KIND_MAX][2];

const char *const *
osd_media_extensions(media_kind_t kind)
{
    switch (kind) {
        case MEDIA_CASSETTE:
            return cassette_exts;
        case MEDIA_CARTRIDGE:
            return cart_exts;
        case MEDIA_FLOPPY:
            return floppy_exts;
        case MEDIA_CDROM:
            return cd_exts;
        case MEDIA_RDISK:
            return rdisk_exts;
        case MEDIA_MO:
            return mo_exts;
        case MEDIA_TAPE:
            return tape_exts;
        case MEDIA_MD:
            return md_exts;
        default:
            return nullptr;
    }
}

bool
osd_media_takes_archives(media_kind_t kind)
{
    /* They mount as a FAT disk, or as a virtual ISO on a CD. */
    return (kind == MEDIA_FLOPPY) || (kind == MEDIA_CDROM) || (kind == MEDIA_RDISK) || (kind == MEDIA_MO);
}

bool
osd_media_takes_folders(media_kind_t kind)
{
    return osd_media_takes_archives(kind);
}

char **
osd_media_history(media_kind_t kind, int id)
{
    if ((id < 0) || (id >= media_drive_count(kind)))
        return nullptr;

    switch (kind) {
        case MEDIA_CASSETTE:
            return cassette_image_history;
        case MEDIA_CARTRIDGE:
            return cart_image_history[id];
        case MEDIA_FLOPPY:
            return drives[id].image_history;
        case MEDIA_CDROM:
            return cdrom[id].image_history;
        case MEDIA_RDISK:
            return rdisk_drives[id].image_history;
        case MEDIA_MO:
            return mo_drives[id].image_history;
        case MEDIA_TAPE:
            return tape_drives[id].image_history;
        case MEDIA_MD:
            return md_drives[id].image_history;
        default:
            return nullptr;
    }
}

const char *
osd_media_strip_prefix(const char *path)
{
    static const char *const prefixes[] = { "wp://", "hsf://", "udf://" };

    for (const char *prefix : prefixes) {
        if (std::strncmp(path, prefix, std::strlen(prefix)) == 0)
            return path + std::strlen(prefix);
    }

    return path;
}

/* Images can be relative to the folder of the machine. */
static std::string
full_path(const char *path)
{
    std::string file = osd_media_strip_prefix(path);

    if (!file.empty() && !path_abs(&file[0]))
        file = std::string(usr_path) + path_get_slash(usr_path) + file;

    return file;
}

bool
osd_media_path_fits(const std::string &path)
{
    return (path.size() + strlen("wp://")) < MAX_IMAGE_PATH_LEN;
}

bool
osd_media_exists(const char *path)
{
    /* Not a file; a drive of the host's may be back later. */
    if (std::strncmp(path, "ioctl://", 8) == 0)
        return true;

    std::string file = full_path(path);
    return !file.empty() && (plat_file_check(file.c_str()) || plat_dir_check(&file[0]));
}

std::string
osd_media_initial_path(media_kind_t kind, int id, bool folder)
{
    char mounted[MAX_IMAGE_PATH_LEN];

    const auto usable = [folder](const char *path, std::string *file) {
        if ((path == nullptr) || (path[0] == '\0'))
            return false;
        *file = full_path(path);
        return folder ? (plat_dir_check(&(*file)[0]) != 0) : (plat_file_check(file->c_str()) != 0);
    };

    std::string file;
    if (usable(media_get_path(kind, id, mounted, sizeof(mounted)), &file)
        || usable(last_picked[kind][folder].c_str(), &file))
        return file;

    if (char **history = osd_media_history(kind, id)) {
        for (int i = 0; i < MAX_PREV_IMAGES; i++) {
            if (usable(history[i], &file))
                return file;
        }
    }

    return std::string();
}

void
osd_media_set_last_picked(media_kind_t kind, bool folder, const char *path)
{
    last_picked[kind][folder] = path;
}
