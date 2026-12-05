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
 *          Frontends, automation and the drivers themselves go through
 *          this layer instead of calling the drivers' *_drive_mount()
 *          entrypoints directly. Besides the driver call it does the
 *          non-visual follow-up of every change: the status indicators
 *          (indicator.h), saving the configuration, and telling the
 *          frontend which drives changed.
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
 * Authors: David Hrdlička, <hrdlickadavid@outlook.com>
 *
 *          Copyright 2026 David Hrdlička.
 */
#ifndef EMU_MEDIA_H
#define EMU_MEDIA_H

#include <stddef.h>
#include <stdint.h>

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
 * @brief The outcome of a media_*() operation.
 */
typedef enum {
    MEDIA_OK = 0,          /**< Done. */
    MEDIA_ERR_INVALID,     /**< Unknown kind, or id out of range. Nothing changed. */
    MEDIA_ERR_NO_DEVICE,   /**< The drive is not attached to the machine. Nothing changed. */
    MEDIA_ERR_UNSUPPORTED, /**< The drive kind doesn't support this operation. Nothing changed. */
    MEDIA_ERR_FOLDER,      /**< A folder or archive could not be built into an image;
                                media_status_t.fat_result says why. */
    MEDIA_ERR_LOAD,        /**< The image could not be opened; the drive is now empty. */
    MEDIA_ERR_NOT_EMPTY,   /**< The drive must be empty for this. Nothing changed. */
    MEDIA_ERR_WRITE        /**< The output file could not be written. */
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
 * @return The count; 0 for an unknown kind.
 */
extern int media_drive_count(media_kind_t kind);

/**
 * @brief Whether a drive is attached to the emulated machine.
 *
 * media_mount(), media_eject() and media_reload() return
 * MEDIA_ERR_NO_DEVICE for a drive that isn't.
 */
extern int media_is_present(media_kind_t kind, int id);

/**
 * @brief Mounts an image, a folder or an archive in a drive.
 *
 * Calls the driver's *_drive_mount() entrypoint, then updates the
 * indicators, saves the configuration and announces the change
 * (ui_notify(UI_NOTIFY_MEDIA)). A NULL or empty path ejects.
 *
 * @param kind   Drive kind.
 * @param id     Drive number.
 * @param path   Image path, optionally with a "wp://" (or, for a CD-ROM,
 *               "ioctl://") prefix.
 * @param wp     Non-zero to mount write-protected, where the drive supports
 *               it; a "wp://" prefix has the same effect.
 * @param status If not NULL, receives the folder build result and the
 *               left-out flags. Zeroed when nothing was attempted.
 * @return MEDIA_OK; MEDIA_ERR_FOLDER if a folder or archive could not be
 *         built (a floppy keeps its previous disk, other drives are left
 *         empty); MEDIA_ERR_LOAD if the image could not be opened; or
 *         MEDIA_ERR_INVALID / MEDIA_ERR_NO_DEVICE without any change.
 */
extern media_result_t media_mount(media_kind_t kind, int id, const char *path, int wp,
                                  media_status_t *status);

/**
 * @brief Ejects the medium from a drive.
 *
 * Like media_mount(), updates the indicators, saves the configuration and
 * announces the change.
 *
 * @return MEDIA_OK, MEDIA_ERR_INVALID or MEDIA_ERR_NO_DEVICE.
 */
extern media_result_t media_eject(media_kind_t kind, int id);

/**
 * @brief Reloads the image that was in a drive before its last eject.
 *
 * What a tray close does. Supported by CD-ROM, removable disk, MO, tape
 * and MD drives.
 *
 * @return MEDIA_OK; MEDIA_ERR_LOAD if the drive is still empty afterwards
 *         (there was no previous image, or it could not be opened);
 *         MEDIA_ERR_UNSUPPORTED for the other kinds; MEDIA_ERR_INVALID or
 *         MEDIA_ERR_NO_DEVICE.
 */
extern media_result_t media_reload(media_kind_t kind, int id);

/**
 * @brief Inserts a blank recordable disc in an empty CD-ROM drive.
 *
 * The guest burns the disc to path when it closes a session.
 *
 * @param id   Drive number.
 * @param path The image the disc is written to.
 * @param type CD_BLANK_CDR or CD_BLANK_CDRW (cdrom.h).
 * @return MEDIA_OK; MEDIA_ERR_NOT_EMPTY if the drive has a disc;
 *         MEDIA_ERR_LOAD if the disc could not be created (the drive is
 *         left empty); MEDIA_ERR_INVALID or MEDIA_ERR_NO_DEVICE.
 */
extern media_result_t media_cdrom_insert_blank(int id, const char *path, int type);

/**
 * @brief Writes the disk in a floppy drive to an 86F surface image.
 *
 * The drive keeps its disk. Pauses the emulation while it writes.
 *
 * @return MEDIA_OK; MEDIA_ERR_LOAD if the drive is empty; MEDIA_ERR_WRITE
 *         if the file could not be written; MEDIA_ERR_INVALID.
 */
extern media_result_t media_floppy_export_86f(int id, const char *path);

/**
 * @brief Copies the path of the image in a drive.
 *
 * As the drive stores it, with any "wp://" or "ioctl://" prefix. Empty when
 * the drive is empty or doesn't exist.
 *
 * @param buf  Receives the path, always terminated.
 * @param size Size of buf; MAX_IMAGE_PATH_LEN is always enough.
 * @return buf.
 */
extern char *media_get_path(media_kind_t kind, int id, char *buf, size_t size);

/**
 * @brief Whether a drive has no medium.
 *
 * Non-zero for a drive that doesn't exist.
 */
extern int media_is_empty(media_kind_t kind, int id);

/**
 * @brief Whether the medium in a drive is write-protected.
 *
 * Zero for an empty drive and for kinds that are never writable (CD-ROM,
 * cartridge).
 */
extern int media_is_write_protected(media_kind_t kind, int id);

/**
 * @brief Reports a change the driver made on its own.
 *
 * For drivers: after a guest eject, a tray reload, or an image the driver
 * rejected, the driver changes its state itself and then calls this. Does
 * the same follow-up as media_mount() (indicators, configuration, notify)
 * and never calls back into the driver.
 */
extern void media_changed(media_kind_t kind, int id);

/**
 * @brief Takes the drives of a kind that changed since the last call.
 *
 * For frontends, on UI_NOTIFY_MEDIA. Reads and clears in one atomic step,
 * so a change made meanwhile is announced again.
 *
 * @return A mask with bit n set if drive n changed.
 */
extern uint32_t media_take_changed(media_kind_t kind);

#ifdef __cplusplus
}
#endif

#endif /*EMU_MEDIA_H*/
