/*
 * 86Box    A hypervisor and IBM PC system emulator that specializes in
 *          running old operating systems and software designed for IBM
 *          PC systems and compatibles from 1981 through fairly recent
 *          system designs based on the PCI bus.
 *
 *          This file is part of the 86Box distribution.
 *
 *          Removable media: mounting, ejecting and reloading images in
 *          every kind of removable drive, for every caller.
 *
 *          Frontends and automation go through this layer instead of
 *          calling the drivers directly. It checks the drive, calls the
 *          driver through its media_ops_t, and turns the outcome into a
 *          media_result_t.
 *
 *          The drivers report every change of their own, whoever asked
 *          for it, with media_changed(): it does the non-visual
 *          follow-up, the status indicators (indicator.h), saving the
 *          configuration and telling the frontend which drives changed.
 *
 *          A change is announced with ui_notify(UI_NOTIFY_MEDIA). The
 *          frontend handles it on its UI thread: it drains the changed
 *          drives of each kind with media_take_changed() and refreshes
 *          its menus, tooltips and image history for them. Changes made
 *          close together may arrive as one notification.
 *
 *          Every function is synchronous and may be called from any
 *          thread, the CPU thread included; the drivers pause the
 *          emulation where they need to (runctl_sync_pause()). Nothing
 *          here shows UI.
 *
 *          Paths are passed through as they are, "wp://" and "ioctl://"
 *          prefixes included.
 *
 *          Each drive has a series, the images of the multi-disk set its
 *          image belongs to (media_series.h), for media_step() to go
 *          through. It is made when an image is mounted with
 *          media_mount(), or when it is first needed for one that was
 *          loaded from the configuration. A playlist (.m3u) is mounted
 *          like an image: its first entry goes into the drive, and the
 *          playlist is the series. Ejects and images that fail to
 *          load leave it as it is, so the next or previous disk can still
 *          be put in. It does not follow a driver that puts an earlier
 *          image back on its own (a tray reload).
 *
 * Authors: David Hrdlička, <hrdlickadavid@outlook.com>
 *
 *          Copyright 2026 David Hrdlička.
 */
#ifndef EMU_MEDIA_H
#define EMU_MEDIA_H

#include <stddef.h>
#include <stdint.h>

#define MEDIA_MAX_DRIVES   88
#define MEDIA_CHANGE_WORDS ((MEDIA_MAX_DRIVES + 31) / 32)

#ifdef __cplusplus
extern "C" {
#endif

/**
 * @brief A kind of removable drive.
 *
 * In the same order as the first values of indicator_kind_t, so a kind can
 * be used as an indicator kind.
 */
typedef enum {
    MEDIA_CASSETTE = 0, /**< Cassette deck; id 0 only. */
    MEDIA_CARTRIDGE,    /**< Cartridge slot. */
    MEDIA_FLOPPY,       /**< Floppy drive. */
    MEDIA_CDROM,        /**< CD-ROM drive. */
    MEDIA_RDISK,        /**< Removable disk drive. */
    MEDIA_MO,           /**< Magneto-optical drive. */
    MEDIA_TAPE,         /**< Tape drive. */
    MEDIA_MD,           /**< MD DATA (MiniDisc) drive. */
    MEDIA_KIND_MAX
} media_kind_t;

/**
 * @brief The outcome of media_mount(), media_eject(), media_reload() or media_step().
 */
typedef enum {
    MEDIA_OK = 0,          /**< Done. */
    MEDIA_ERR_INVALID,     /**< Unknown kind, or id out of range. Nothing changed. */
    MEDIA_ERR_NO_DEVICE,   /**< The drive is not attached to the machine. Nothing changed. */
    MEDIA_ERR_UNSUPPORTED, /**< The drive kind doesn't support this operation. Nothing changed. */
    MEDIA_ERR_FOLDER,      /**< A folder or archive could not be built into an image;
                                media_status_t.fat_result says why. */
    MEDIA_ERR_LOAD,        /**< The image could not be opened; the drive is now empty. */
    MEDIA_ERR_NO_ADJACENT, /**< The series of the drive has no next or previous image.
                                Nothing changed. */
    MEDIA_ERR_PLAYLIST     /**< A playlist could not be read or lists no images.
                                Nothing changed. */
} media_result_t;

/**
 * @brief Details of a mount, for the caller to word its own messages.
 */
typedef struct {
    int fat_result; /**< FAT_IMAGE_OK, or the fat_image_result_t of a folder or archive
                         that could not be built (with MEDIA_ERR_FOLDER). */
    int left_out;   /**< FAT_IMAGE_LEFT_OUT_* flags of the files that didn't fit into a
                         folder image that was mounted anyway. */
} media_status_t;

/**
 * @brief Number of drives (or slots) of a kind.
 *
 * Valid ids are 0 to this minus one. Not every one of them has to be
 * attached; see media_is_present().
 *
 * @param kind Drive kind.
 * @return The count; 0 for an unknown kind.
 */
extern int media_drive_count(media_kind_t kind);

/**
 * @brief Whether a drive is attached to the emulated machine.
 *
 * media_mount(), media_eject() and media_reload() return
 * MEDIA_ERR_NO_DEVICE for a drive that isn't.
 *
 * @param kind Drive kind.
 * @param id   Drive number.
 * @return Non-zero if attached; zero for an unknown kind or id.
 */
extern int media_is_present(media_kind_t kind, int id);

/**
 * @brief Mounts an image, a folder, an archive or the first image of a
 *        playlist in a drive.
 *
 * Calls the driver's mount, which reports the change (media_changed()).
 * A NULL or empty path ejects.
 *
 * Starts a new series, unless the drive kept its previous disk.
 *
 * @param kind   Drive kind.
 * @param id     Drive number.
 * @param path   Image or .m3u path, optionally with a "wp://" (or, for a
 *               CD-ROM, "ioctl://") prefix. The prefix of a playlist goes
 *               for every image in it, and so does wp.
 * @param wp     Non-zero to mount write-protected, where the drive supports
 *               it; a "wp://" prefix has the same effect.
 * @param status If not NULL, receives the folder build result and the
 *               left-out flags. Zeroed when nothing was attempted.
 * @return MEDIA_OK; MEDIA_ERR_FOLDER if a folder or archive could not be
 *         built (a floppy keeps its previous disk, other drives are left
 *         empty); MEDIA_ERR_LOAD if the image could not be opened; or
 *         MEDIA_ERR_INVALID / MEDIA_ERR_NO_DEVICE / MEDIA_ERR_PLAYLIST
 *         without any change.
 */
extern media_result_t media_mount(media_kind_t kind, int id, const char *path, int wp,
                                  media_status_t *status);

/**
 * @brief Ejects the medium from a drive.
 *
 * Calls the driver's eject, which reports the change.
 *
 * @param kind Drive kind.
 * @param id   Drive number.
 * @return MEDIA_OK, MEDIA_ERR_INVALID or MEDIA_ERR_NO_DEVICE.
 */
extern media_result_t media_eject(media_kind_t kind, int id);

/**
 * @brief Reloads the image that was in a drive before its last eject.
 *
 * What a tray close does. Supported by CD-ROM, removable disk, MO, tape
 * and MD drives.
 *
 * @param kind Drive kind.
 * @param id   Drive number.
 * @return MEDIA_OK; MEDIA_ERR_LOAD if the drive is still empty afterwards
 *         (there was no previous image, or it could not be opened);
 *         MEDIA_ERR_UNSUPPORTED for the other kinds; MEDIA_ERR_INVALID or
 *         MEDIA_ERR_NO_DEVICE.
 */
extern media_result_t media_reload(media_kind_t kind, int id);

/**
 * @brief Mounts the next or previous image of a drive's series.
 *
 * With the prefix and write protection the series was mounted with. Reads
 * the directory again first (media_refresh_series()).
 *
 * The position in the series moves even if the image can't be mounted, so
 * that the next call goes past it.
 *
 * @param kind   Drive kind.
 * @param id     Drive number.
 * @param dir    Positive for the next image, negative for the previous one.
 * @param status As for media_mount().
 * @return As for media_mount(), or MEDIA_ERR_NO_ADJACENT if there is no such
 *         image.
 */
extern media_result_t media_step(media_kind_t kind, int id, int dir, media_status_t *status);

/**
 * @brief Copies the path of the image media_step() would mount.
 *
 * From the series as it was last read; media_refresh_series() reads it
 * again.
 *
 * @param kind Drive kind.
 * @param id   Drive number.
 * @param dir  Positive for the next image, negative for the previous one.
 * @param buf  Receives the path, without any prefix and always terminated;
 *             empty if there is none.
 * @param size Size of buf; MAX_IMAGE_PATH_LEN is always enough.
 * @return Non-zero if there is one.
 */
extern int media_get_adjacent(media_kind_t kind, int id, int dir, char *buf, size_t size);

/**
 * @brief Reads the series of a drive again from the directory.
 *
 * Finds images that were added, removed or renamed. Only the series
 * changes: nothing is mounted or announced. It stays as it is if the
 * directory can't be read or the image at the current position is gone, and
 * if it is from a playlist, which is only read when it is mounted.
 *
 * @param kind Drive kind.
 * @param id   Drive number.
 */
extern void media_refresh_series(media_kind_t kind, int id);

/**
 * @brief Forgets the series of a drive.
 *
 * For when the image was replaced without media_mount(). The next use makes
 * a new one from the image that is in the drive then.
 *
 * @param kind Drive kind.
 * @param id   Drive number.
 */
extern void media_reset_series(media_kind_t kind, int id);

/**
 * @brief Finds the image to load for a path, before the drives are set up.
 *
 * For the command line: the caller puts the image into the drive's settings,
 * from which the driver loads it later. Starts a new series, as
 * media_mount() does. Nothing is mounted or announced.
 *
 * @param kind Drive kind.
 * @param id   Drive number.
 * @param path Image or .m3u path, as for media_mount().
 * @param buf  Receives the image path, with any prefix: the first entry of a
 *             playlist, otherwise path itself. May be the drive's own.
 * @param size Size of buf.
 * @return Non-zero if done; zero, without any change, if a playlist can't be
 *         read or lists no images, or for an unknown kind or id.
 */
extern int media_prepare(media_kind_t kind, int id, const char *path, char *buf, size_t size);

/**
 * @brief Copies the playlist of a drive, for the configuration.
 *
 * Never reads a file, so it can be called while a driver reports a change;
 * the position is then the new one already.
 *
 * @param kind  Drive kind.
 * @param id    Drive number.
 * @param buf   Receives the path, with any prefix and always terminated;
 *              empty if the series isn't from a playlist.
 * @param size  Size of buf; MAX_IMAGE_PATH_LEN is always enough.
 * @param index Receives the position, from 0; unchanged if there is none.
 * @return Non-zero if there is one.
 */
extern int media_get_playlist(media_kind_t kind, int id, char *buf, size_t size, int *index);

/**
 * @brief Restores the playlist of a drive from the configuration.
 *
 * Only the series changes: nothing is mounted or announced. Call it after
 * the image path was loaded. If there is an image, its place in the playlist
 * counts and not the index, and the playlist is dropped if the image isn't
 * in it; if several places have it, index chooses. If the drive is empty, the
 * playlist is dropped if the index is out of range. So is one that can't be
 * read.
 *
 * @param kind  Drive kind.
 * @param id    Drive number.
 * @param path  Path of the playlist, with any prefix; NULL or empty to forget
 *              the series.
 * @param index Position in it, from 0.
 */
extern void media_set_playlist(media_kind_t kind, int id, const char *path, int index);

/**
 * @brief Copies the path of what was mounted to get the image in a drive.
 *
 * The playlist, or the image that was first mounted from a numbered set, in
 * the form media_mount() takes it, so it stays the same through
 * media_step(). Otherwise, and for an image that the driver put in on its own
 * and that isn't in the series, the path of the image. For an image that was
 * loaded from the configuration it is the restored playlist or that image.
 *
 * @param kind Drive kind.
 * @param id   Drive number.
 * @param buf  Receives the path, always terminated; empty when the drive is
 *             empty or doesn't exist.
 * @param size Size of buf; MAX_IMAGE_PATH_LEN is always enough.
 * @return buf.
 */
extern char *media_get_source(media_kind_t kind, int id, char *buf, size_t size);

/**
 * @brief Copies the path of the image in a drive.
 *
 * As the drive stores it, with any "wp://" or "ioctl://" prefix. Empty when
 * the drive is empty or doesn't exist.
 *
 * @param kind Drive kind.
 * @param id   Drive number.
 * @param buf  Receives the path, always terminated.
 * @param size Size of buf; MAX_IMAGE_PATH_LEN is always enough.
 * @return buf.
 */
extern char *media_get_path(media_kind_t kind, int id, char *buf, size_t size);

/**
 * @brief Whether a drive has no medium.
 *
 * @param kind Drive kind.
 * @param id   Drive number.
 * @return Non-zero if empty, and for a drive that doesn't exist.
 */
extern int media_is_empty(media_kind_t kind, int id);

/**
 * @brief Whether the medium in a drive is write-protected.
 *
 * @param kind Drive kind.
 * @param id   Drive number.
 * @return Non-zero if write-protected; zero for an empty drive and for
 *         kinds that are never writable (CD-ROM, cartridge).
 */
extern int media_is_write_protected(media_kind_t kind, int id);

/**
 * @brief Reports a change of the medium in a drive.
 *
 * For drivers: called after every change, whether media_mount() asked for
 * it or the driver made it on its own (a guest eject, a tray reload, an
 * image it rejected). Updates the indicators, saves the configuration and
 * announces the change. Never calls back into the driver. Ignores an
 * unknown kind or id.
 *
 * @param kind Drive kind.
 * @param id   Drive number.
 */
extern void media_changed(media_kind_t kind, int id);

typedef struct {
    uint32_t bits[MEDIA_CHANGE_WORDS];
} media_changes_t;

/**
 * @brief Takes the drives of a kind that changed since the last call.
 *
 * For frontends, on UI_NOTIFY_MEDIA. Each word is read and cleared
 * atomically so concurrent changes are not lost.
 *
 * @param kind Drive kind.
 * @return The set of drives to check with media_was_changed().
 */
extern media_changes_t media_take_changed(media_kind_t kind);

static inline int
media_was_changed(const media_changes_t *changes, int id)
{
    return (id >= 0) && (id < MEDIA_MAX_DRIVES) && (changes->bits[id / 32] & (1u << (id % 32)));
}

/**
 * @brief What media.c needs from the driver of a kind of drive.
 *
 * Each driver defines one, <driver>_media_ops. media.c checks the kind and
 * the id (0 to count - 1, so it fits a uint8_t) before calling any of them;
 * a driver needn't.
 */
typedef struct media_ops_t {
    int count; /**< Number of drives (or slots). */

    int (*is_present)(uint8_t id);         /**< The drive is attached to the machine. */
    int (*is_empty)(uint8_t id);           /**< The drive has no medium. */
    int (*is_write_protected)(uint8_t id); /**< The medium is write-protected; NULL if it never is.
                                                Only asked when the drive isn't empty. */
    const char *(*get_path)(uint8_t id);   /**< The image path as stored, prefixes included. */

    /**
     * Mounts an image and reports the change.
     *
     * @param id       Drive number.
     * @param path     Image path, never empty; prefixes as media_mount() got them.
     * @param wp       Non-zero to mount write-protected.
     * @param left_out Receives the FAT_IMAGE_LEFT_OUT_* flags; may be NULL.
     * @return FAT_IMAGE_OK, or why a folder or archive could not be built.
     */
    int (*mount)(uint8_t id, const char *path, int wp, int *left_out);
    void (*eject)(uint8_t id);  /**< Ejects and reports the change. */
    void (*reload)(uint8_t id); /**< Reloads the previous image and reports the change; NULL if unsupported. */
} media_ops_t;

extern const media_ops_t cassette_media_ops;
extern const media_ops_t cartridge_media_ops;
extern const media_ops_t fdd_media_ops;
extern const media_ops_t cdrom_media_ops;
extern const media_ops_t rdisk_media_ops;
extern const media_ops_t mo_media_ops;
extern const media_ops_t tape_media_ops;
extern const media_ops_t md_media_ops;

#ifdef __cplusplus
}
#endif

#endif /*EMU_MEDIA_H*/
