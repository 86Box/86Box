/*
 * 86Box    A hypervisor and IBM PC system emulator that specializes in
 *          running old operating systems and software designed for IBM
 *          PC systems and compatibles from 1981 through fairly recent
 *          system designs based on the PCI bus.
 *
 *          This file is part of the 86Box distribution.
 *
 *          The images of a multi-disk set, in order.
 *
 *          A series is a list of paths and the position in it. It knows
 *          nothing about drives or path prefixes ("wp://" and the like);
 *          media.c keeps one for each drive.
 *
 *          The set is found from numbered file names: "Disk 1 of 3.img"
 *          belongs with "Disk 2 of 3.img" and "Disk 3 of 3.img". The
 *          digits in the name are tried from the right, without those in
 *          the extension, and the first number that has a neighbour one
 *          higher or lower in an otherwise equal name counts. The set is
 *          the unbroken run of numbers around the file. ASCII letters
 *          match in either case.
 *
 * Authors: David Hrdlička, <hrdlickadavid@outlook.com>
 *
 *          Copyright 2026 David Hrdlička.
 */
#ifndef EMU_MEDIA_SERIES_H
#define EMU_MEDIA_SERIES_H

#ifdef __cplusplus
extern "C" {
#endif

/**
 * @brief A list of images and the position in it.
 *
 * All zero is an empty series.
 */
typedef struct {
    char **paths; /**< The paths, in order. */
    int    count; /**< Number of paths; 0 for an empty series. */
    int    index; /**< The current one, 0 to count - 1. */
} media_series_t;

/**
 * @brief Makes the series of a file from the names in its directory.
 *
 * The series always has the file itself as its current entry, with the path
 * as given. It is the only entry if the name has no neighbours or isn't one
 * of the names. The other paths get the directory part of path.
 *
 * @param series Receives the series; what it had is not freed.
 * @param path   Path of the file, without any prefix.
 * @param names  File names, without directory, in any order.
 * @param count  Number of names.
 * @return Non-zero if the file's own name is one of the names. Zero if it
 *         isn't, or if out of memory; only then the series is empty.
 */
extern int media_series_from_names(media_series_t *series, const char *path, char *const *names, int count);

/**
 * @brief Makes the series of a file from the directory it is in.
 *
 * @param series Receives the series, as from media_series_from_names().
 * @param path   Path of the file, without any prefix.
 * @return Non-zero if the directory could be read and has the file.
 */
extern int media_series_from_directory(media_series_t *series, const char *path);

/**
 * @brief The entry before or after the current one.
 *
 * @param series The series.
 * @param dir    Positive for the next entry, negative for the previous one.
 * @return Its path, owned by the series; NULL at the end, or if dir is 0.
 */
extern const char *media_series_peek(const media_series_t *series, int dir);

/**
 * @brief Makes the entry before or after the current one the current one.
 *
 * @param series The series.
 * @param dir    Positive for the next entry, negative for the previous one.
 * @return Its path, owned by the series; NULL if there is none, without any
 *         change.
 */
extern const char *media_series_move(media_series_t *series, int dir);

/**
 * @brief Frees the paths and leaves an empty series.
 *
 * @param series The series.
 */
extern void media_series_free(media_series_t *series);

#ifdef __cplusplus
}
#endif

#endif /*EMU_MEDIA_SERIES_H*/
