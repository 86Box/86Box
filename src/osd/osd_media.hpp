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
#ifndef OSD_MEDIA_HPP
#define OSD_MEDIA_HPP

#include <string>

#include <86box/media.h>

/* The images a kind of drive takes, for OsdExplorerConfig. */
const char *const *osd_media_extensions(media_kind_t kind);

/* Can archives and folders be mounted as an image in a kind of drive? */
bool osd_media_takes_archives(media_kind_t kind);
bool osd_media_takes_folders(media_kind_t kind);

/* The recent images of a drive, newest first and possibly with gaps:
   MAX_PREV_IMAGES pointers, any of which can be null. */
char **osd_media_history(media_kind_t kind, int id);

/* The path without markers like wp:// in front of it. */
const char *osd_media_strip_prefix(const char *path);

/* Can a drive take a path this long, with a marker in front of it? */
bool osd_media_path_fits(const std::string &path);

/* Is the file or folder of an image path still there? */
bool osd_media_exists(const char *path);

/* Where to start looking for an image, or for a folder to mount: where the one
   in the drive is, the last one picked, or a recent one. Empty without any. */
std::string osd_media_initial_path(media_kind_t kind, int id, bool folder);

/* Remember what was picked, for osd_media_initial_path(). */
void osd_media_set_last_picked(media_kind_t kind, bool folder, const char *path);

#endif /* OSD_MEDIA_HPP */
