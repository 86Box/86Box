/*
 * 86Box    A hypervisor and IBM PC system emulator that specializes in
 *          running old operating systems and software designed for IBM
 *          PC systems and compatibles from 1981 through fairly recent
 *          system designs based on the PCI bus.
 *
 *          This file is part of the 86Box distribution.
 *
 *          Media menu UI module.
 *
 * Authors: Joakim L. Gilje <jgilje@jgilje.net>
 *          Cacodemon345
 *          Teemu Korhonen
 *
 *          Copyright 2021 Joakim L. Gilje
 *          Copyright 2021-2022 Cacodemon345
 *          Copyright 2021-2022 Teemu Korhonen
 */
#include "qt_preferences.hpp"
#include "qt_machinestatus.hpp"

#include <QMenu>
#include <QDir>
#include <QFile>
#include <QFileDialog>
#include <QMessageBox>
#include <QStringBuilder>
#include <QApplication>
#include <QStyle>
#include <QDirIterator>
#include <QTextStream>
#include <QFileInfo>

extern "C" {
#ifdef Q_OS_WINDOWS
#    define BITMAP WINDOWS_BITMAP
#    include <windows.h>
#    include <windowsx.h>
#    undef BITMAP
#endif
#include <inttypes.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdint.h>
#include <string.h>
#include <stdlib.h>
#include <wchar.h>
#define HAVE_STDARG_H
#include <86box/86box.h>
#include <86box/config.h>
#include <86box/device.h>
#include <86box/timer.h>
#include <86box/plat.h>
#include <86box/cassette.h>
#include <86box/machine.h>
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
#include <86box/sound.h>
#include <86box/ui.h>
#include <86box/runctl.h>
#include <86box/thread.h>
#include <86box/network.h>
#include <86box/mem.h>
#include <86box/usb.h>
#include <86box/pcmcia.h>
#include <86box/plat_floppy_ioctl.h>
#include <86box/plat_cdrom_ioctl.h>
#include <86box/media.h>
#include <86box/media_series.h>
};

#include "qt_newfloppydialog.hpp"
#include "qt_newflashdialog.hpp"
#include "qt_util.hpp"
#include "qt_deviceconfig.hpp"
#include "qt_mediahistorymanager.hpp"
#include "qt_mediamenu.hpp"
#include "qt_iconindicators.hpp"

std::shared_ptr<MediaMenu> MediaMenu::ptr;

static QSize pixmap_size(16, 16);

/* The icon of a drive or device on its submenu, grayed when the drive is
   empty or the device disconnected, as on the status bar. */
static QIcon
submenuIcon(const QString &name, bool empty)
{
    return getIconWithIndicator(getMediaIcon(name, MediaIcon::Drive), pixmap_size, empty ? QIcon::Disabled : QIcon::Normal, None);
}

/* Archives that media can be mounted from, as libarchive reads them. */
static const QStringList archive_extensions = {
    "7z", "cab", "cpio", "lha", "lzh", "rar", "tar", "taz", "tb2", "tbz", "tbz2", "tgz", "tlz", "txz", "tz2", "tzst", "xar", "zip",
    "tar.bz2", "tar.gz", "tar.lz", "tar.lzma", "tar.xz", "tar.z", "tar.zst"
};

#ifdef Q_OS_MACOS
/* The path of a host drive is an identifier, so show the name from it. */
static QString
hostDriveName(const QString &path)
{
    char name[256];

    ioctl_get_drive_name(path.toUtf8().constData(), name, sizeof(name));
    return QString::fromUtf8(name);
}
#endif

/* Explains why a folder or an archive could not be mounted. */
static QString
folderMountError(int result)
{
    switch (result) {
        case FAT_IMAGE_UNSUPPORTED:
            return MediaMenu::tr("The selected drive does not support folder mounting.");
        case FAT_IMAGE_FULL:
            return MediaMenu::tr("The contents don't fit on any medium the drive takes, or a file is 4 GB or larger.");
        case FAT_IMAGE_ROOT_FULL:
            return MediaMenu::tr("There are too many files in the top folder for the root directory of the medium.");
        case FAT_IMAGE_WRITE_ERROR:
            return MediaMenu::tr("The temporary image could not be written.");
        case FAT_IMAGE_NO_MEMORY:
            return MediaMenu::tr("There is not enough memory to build the image.");
        default:
            return MediaMenu::tr("The folder or archive could not be read.");
    }
}

/* Explains why files were left out of a folder or an archive that was mounted anyway. */
static QString
folderLeftOutWarning(int left_out, const QString &space)
{
    QStringList reasons;
    if (left_out & FAT_IMAGE_LEFT_OUT_SPACE)
        reasons << space;
    if (left_out & FAT_IMAGE_LEFT_OUT_ROOT)
        reasons << folderMountError(FAT_IMAGE_ROOT_FULL);
    if (left_out & FAT_IMAGE_LEFT_OUT_READ)
        reasons << MediaMenu::tr("Unable to read file");
    return reasons.join("\n\n");
}


/* The names of the icons for each drive, see getMediaIcon(). */
static QString
floppyIconName(fdd_drive_t *drv)
{
    return fdd_is_525(drv) ? QStringLiteral("floppy_525") : QStringLiteral("floppy_35");
}

static QString
opticalIconName(int type)
{
    if (cdrom_is_bd(type))
        return QStringLiteral("bdrom");
    if (cdrom_is_hd_dvd(type))
        return QStringLiteral("hd_dvdrom");
    if (cdrom_is_dvdram(type))
        return QStringLiteral("dvdram");
    if (cdrom_is_dvd(type))
        return QStringLiteral("dvdrom");
    if (cdrom_is_pd(type))
        return QStringLiteral("pd");
    if (cdrom_is_cdrw(type))
        return QStringLiteral("cdrw");
    if (cdrom_is_cdr(type))
        return QStringLiteral("cdr");
    return QStringLiteral("cdrom");
}

static QString
rdiskIconName(int type)
{
    switch (type) {
        case RDISK_TYPE_ZIP_100:
        case RDISK_TYPE_ZIP_100_PLUS:
        case RDISK_TYPE_ZIP_250:
        case RDISK_TYPE_ZIP_750:
            return QStringLiteral("zip");
        case RDISK_TYPE_JAZ_1GB:
        case RDISK_TYPE_JAZ_2GB:
            return QStringLiteral("jaz");
        case RDISK_TYPE_SYJET_1_5GB:
        case RDISK_TYPE_SYJET_S:
        case RDISK_TYPE_SPARQ_1GB:
        case RDISK_TYPE_SQ5200C:
        case RDISK_TYPE_SQ3105S:
        case RDISK_TYPE_EZ230S:
        case RDISK_TYPE_EZ135A:
        case RDISK_TYPE_EZ230A:
        case RDISK_TYPE_SQ3105A:
        case RDISK_TYPE_SQ3270A:
        case RDISK_TYPE_EZ135S:
        case RDISK_TYPE_SQ3270S:
        case RDISK_TYPE_SQ5110C:
        case RDISK_TYPE_SQ555:
            return QStringLiteral("syquest");
        default:
            return QStringLiteral("rdisk");
    }
}

MediaMenu::MediaMenu(QWidget *parent)
    : QObject(parent)
{
    parentWidget = parent;
    snapshotPaths();
}

/* Reports a playlist that can't be used, a failed folder mount, or the files a folder mount left out. capacity
   words FAT_IMAGE_FULL. */
void
MediaMenu::reportMount(media_result_t result, const media_status_t &status, const QString &capacity)
{
    if (result == MEDIA_ERR_PLAYLIST)
        QMessageBox::critical(parentWidget, tr("Unable to read file"), tr("The playlist could not be read, or it lists no images."));
    else if (result == MEDIA_ERR_FOLDER)
        QMessageBox::critical(parentWidget, tr("Unable to mount folder or archive"),
                              (status.fat_result == FAT_IMAGE_FULL) ? capacity : folderMountError(status.fat_result));
    else if ((result == MEDIA_OK) && status.left_out)
        QMessageBox::warning(parentWidget, tr("Warning"), folderLeftOutWarning(status.left_out, capacity));
}

static ui::MediaType
historyType(media_kind_t kind)
{
    switch (kind) {
        case MEDIA_CASSETTE:
            return ui::MediaType::Cassette;
        case MEDIA_CARTRIDGE:
            return ui::MediaType::Cartridge;
        case MEDIA_FLOPPY:
        default:
            return ui::MediaType::Floppy;
        case MEDIA_CDROM:
            return ui::MediaType::Optical;
        case MEDIA_RDISK:
            return ui::MediaType::RDisk;
        case MEDIA_MO:
            return ui::MediaType::Mo;
        case MEDIA_TAPE:
            return ui::MediaType::Tape;
        case MEDIA_MD:
            return ui::MediaType::Md;
    }
}

static int
statusTag(media_kind_t kind, int id)
{
    switch (kind) {
        case MEDIA_CASSETTE:
            return SB_CASSETTE;
        case MEDIA_CARTRIDGE:
            return SB_CARTRIDGE | id;
        case MEDIA_FLOPPY:
        default:
            return SB_FLOPPY | id;
        case MEDIA_CDROM:
            return SB_CDROM | id;
        case MEDIA_RDISK:
            return SB_RDISK | id;
        case MEDIA_MO:
            return SB_MO | id;
        case MEDIA_TAPE:
            return SB_TAPE | id;
        case MEDIA_MD:
            return SB_MD | id;
    }
}

static QString
currentPath(media_kind_t kind, int id)
{
    char buf[MAX_IMAGE_PATH_LEN];

    return QString::fromUtf8(media_get_path(kind, id, buf, sizeof(buf)));
}

static QString
currentSource(media_kind_t kind, int id)
{
    char buf[MAX_IMAGE_PATH_LEN];

    return QString::fromUtf8(media_get_source(kind, id, buf, sizeof(buf)));
}

void
MediaMenu::snapshotPaths()
{
    for (int k = 0; k < MEDIA_KIND_MAX; k++) {
        const auto kind = static_cast<media_kind_t>(k);
        for (int id = 0; id < media_drive_count(kind); id++) {
            lastPaths[k][id]   = currentPath(kind, id);
            lastSources[k][id] = currentSource(kind, id);
        }
    }
}

/* The image history records what a drive had before each change, wherever the change came from. A set of images
   counts as what was mounted to get it, so going through it adds nothing. */
void
MediaMenu::recordHistory(media_kind_t kind, int id)
{
    const QString current = currentSource(kind, id);
    QString      &last    = lastSources[kind][id];

    lastPaths[kind][id] = currentPath(kind, id);
    if (current != last) {
        mhm.addImageToHistory(id, historyType(kind), last, current);
        last = current;
    }
}

void
MediaMenu::updateMenu(media_kind_t kind, int id)
{
    switch (kind) {
        case MEDIA_CASSETTE:
            if (cassetteMenu)
                cassetteUpdateMenu();
            break;
        case MEDIA_CARTRIDGE:
            if (cartridgeMenus.contains(id))
                cartridgeUpdateMenu(id);
            break;
        case MEDIA_FLOPPY:
            floppyUpdateMenu(id);
            break;
        case MEDIA_CDROM:
            cdromUpdateMenu(id);
            break;
        case MEDIA_RDISK:
            rdiskUpdateMenu(id);
            break;
        case MEDIA_MO:
            moUpdateMenu(id);
            break;
        case MEDIA_TAPE:
            tapeUpdateMenu(id);
            break;
        case MEDIA_MD:
            mdUpdateMenu(id);
            break;
        default:
            break;
    }
}

/* Adds the group of entries that go through a multi-disk set. The set is read again each time the menu opens, as
   files may have come or gone. */
void
MediaMenu::addStepActions(QMenu *menu, media_kind_t kind, int id, const QIcon &icon)
{
    nextActions[kind][id]     = menu->addAction(icon, QString(), [this, kind, id]() { stepImage(kind, id, 1); });
    previousActions[kind][id] = menu->addAction(icon, QString(), [this, kind, id]() { stepImage(kind, id, -1); });
    menu->addSeparator();
    connect(menu, &QMenu::aboutToShow, this, [this, kind, id] {
        media_refresh_series(kind, id);
        updateStepActions(kind, id);
    });
}

void
MediaMenu::updateStepActions(media_kind_t kind, int id)
{
    const bool disc   = (kind == MEDIA_CDROM);
    const auto update = [kind, id](QAction *action, int dir, QString text) {
        char path[MAX_IMAGE_PATH_LEN];

        if (action == nullptr)
            return;
        const bool found = media_get_adjacent(kind, id, dir, path, sizeof(path));
        if (found)
            text += QStringLiteral(" (%1)").arg(QFileInfo(QString::fromUtf8(path)).fileName().replace('&', "&&"));
        action->setEnabled(found);
        action->setText(text);
    };

    update(nextActions[kind].value(id), 1, disc ? tr("Nex&t disc") : tr("Nex&t disk"));
    update(previousActions[kind].value(id), -1, disc ? tr("Pre&vious disc") : tr("Pre&vious disk"));

    if (kind == MEDIA_FLOPPY) {
        char       playlist[MAX_IMAGE_PATH_LEN];
        int        playlist_index = 0;
        const bool is_playlist    = media_get_playlist(kind, id, playlist, sizeof(playlist), &playlist_index) != 0;
        const QIcon step_icon     = getMediaIcon(floppyIconName(&drives[id]), is_playlist ? MediaIcon::Playlist : MediaIcon::Image);
        const QPixmap icon_pixmap = getIconWithIndicator(step_icon, pixmap_size, QIcon::Normal, Browse);
        if (QAction *next = nextActions[kind].value(id))
            next->setIcon(icon_pixmap);
        if (QAction *prev = previousActions[kind].value(id))
            prev->setIcon(icon_pixmap);
    }
}

void
MediaMenu::stepImage(media_kind_t kind, int id, int dir)
{
    media_status_t       status;
    const media_result_t result = media_step(kind, id, dir, &status);

    /* Nothing was mounted, so nothing was announced; the file went away while the menu was open. */
    if (result == MEDIA_ERR_NO_ADJACENT)
        updateStepActions(kind, id);

    /* As the other mounts of each kind do. */
    if (kind == MEDIA_FLOPPY)
        reportMount(result, status, tr("The contents exceed the capacity of the configured floppy drive."));
}

void
MediaMenu::mediaChanged()
{
    for (int k = 0; k < MEDIA_KIND_MAX; k++) {
        const auto kind    = static_cast<media_kind_t>(k);
        const auto changes = media_take_changed(kind);

        for (int id = 0, count = media_drive_count(kind); id < count; id++) {
            if (!media_was_changed(&changes, id))
                continue;
            recordHistory(kind, id);
            updateMenu(kind, id);
            ui_sb_update_tip(statusTag(kind, id));
        }
    }
}

void
MediaMenu::refresh(QMenu *parentMenu)
{
    /* Record the changes still queued while the old menus exist; the new menus show the rest. A settings
       change replaces the drives' images without being a media change, so start the history over from
       what is in the drives now. The set of images a drive goes through starts over too if it has another
       image; a drive that was emptied keeps it, as after an eject. */
    for (int k = 0; k < MEDIA_KIND_MAX; k++) {
        const auto kind    = static_cast<media_kind_t>(k);
        const auto changes = media_take_changed(kind);

        for (int id = 0, count = media_drive_count(kind); id < count; id++) {
            if (media_was_changed(&changes, id))
                recordHistory(kind, id);

            /* The drivers and the configuration don't agree on the separators. */
            const QString current = QDir::fromNativeSeparators(currentPath(kind, id));
            if (!current.isEmpty() && (current != QDir::fromNativeSeparators(lastPaths[kind][id])))
                media_reset_series(kind, id);
        }
        nextActions[k].clear();
        previousActions[k].clear();
    }
    snapshotPaths();

    parentMenu->clear();
    cassetteMenu = nullptr;

    if (MachineStatus::hasCassette()) {
        cassetteMenu   = parentMenu->addMenu("");
        QIcon img_icon = getMediaIcon(QStringLiteral("cassette"), MediaIcon::Image);
        cassetteMenu->addAction(getIconWithIndicator(img_icon, pixmap_size, QIcon::Normal, New), tr("&New image…"), [this]() { cassetteNewImage(); });
        cassetteMenu->addSeparator();
        cassetteMenu->addAction(getIconWithIndicator(img_icon, pixmap_size, QIcon::Normal, Browse), tr("&Existing image…"), [this]() { cassetteSelectImage(false); });
        cassetteMenu->addAction(getIconWithIndicator(img_icon, pixmap_size, QIcon::Normal, WriteProtectedBrowse), tr("Existing image (&Write-protected)…"), [this]() { cassetteSelectImage(true); });
        cassetteMenu->addSeparator();
        for (int slot = 0; slot < MAX_PREV_IMAGES; slot++) {
            cassetteImageHistoryPos[slot] = cassetteMenu->children().count();
            cassetteMenu->addAction(img_icon, tr("Image %1").arg(slot), [this, slot]() { cassetteMenuSelect(slot); })->setCheckable(false);
        }
        cassetteMenu->addSeparator();
        cassetteRecordPos = cassetteMenu->children().count();
        cassetteMenu->addAction(QIcon(":/settings/qt/icons/record.ico"), tr("&Record"), [this] { pc_cas_set_mode(cassette, 1); cassetteUpdateMenu(); })->setCheckable(true);
        cassettePlayPos = cassetteMenu->children().count();
        cassetteMenu->addAction(QIcon(":/menuicons/qt/icons/run.ico"), tr("&Play"), [this] { pc_cas_set_mode(cassette, 0); cassetteUpdateMenu(); })->setCheckable(true);
        cassetteRewindPos = cassetteMenu->children().count();
        cassetteMenu->addAction(QIcon(":/settings/qt/icons/rewind.ico"), tr("&Rewind to the beginning"), [] { pc_cas_rewind(cassette); });
        cassetteFastFwdPos = cassetteMenu->children().count();
        cassetteMenu->addAction(QIcon(":/settings/qt/icons/fast_forward.ico"), tr("&Fast forward to the end"), [] { pc_cas_append(cassette); });
        cassetteMenu->addSeparator();
        cassetteEjectPos = cassetteMenu->children().count();
        cassetteMenu->addAction(getIconWithIndicator(img_icon, pixmap_size, QIcon::Normal, Eject), tr("E&ject"), [this]() { cassetteEject(); });
        cassetteUpdateMenu();
    }

    cartridgeMenus.clear();
    if (machine_has_cartridge(machine)) {
        for (int i = 0; i < CART_NUM; i++) {
            auto *menu     = parentMenu->addMenu("");
            QIcon img_icon = getMediaIcon(QStringLiteral("cartridge"), MediaIcon::Image);
            menu->addAction(getIconWithIndicator(img_icon, pixmap_size, QIcon::Normal, Browse), tr("&Image…"), [this, i]() { cartridgeSelectImage(i); });
            menu->addSeparator();
            for (int slot = 0; slot < MAX_PREV_IMAGES; slot++) {
                cartridgeImageHistoryPos[i][slot] = menu->children().count();
                menu->addAction(img_icon, tr("Image %1").arg(slot), [this, i, slot]() { cartridgeMenuSelect(i, slot); })->setCheckable(false);
            }
            menu->addSeparator();
            cartridgeEjectPos[i] = menu->children().count();
            menu->addAction(getIconWithIndicator(img_icon, pixmap_size, QIcon::Normal, Eject), tr("E&ject"), [this, i]() { cartridgeEject(i); });
            cartridgeMenus[i] = menu;
            cartridgeUpdateMenu(i);
        }
    }

    floppyMenus.clear();
    MachineStatus::iterateFDD([this, parentMenu](int i) {
        auto      *menu        = parentMenu->addMenu("");
        const QString icon_name = floppyIconName(&drives[i]);
        QIcon      img_icon    = getMediaIcon(icon_name, MediaIcon::Image);
        QIcon      folder_icon = getMediaIcon(icon_name, MediaIcon::Folder);
        QIcon      host_icon   = getMediaIcon(icon_name, MediaIcon::Host);
        menu->addAction(getIconWithIndicator(img_icon, pixmap_size, QIcon::Normal, New), tr("&New image…"), [this, i]() { floppyNewImage(i); });
        menu->addSeparator();
        menu->addAction(getIconWithIndicator(img_icon, pixmap_size, QIcon::Normal, Browse), tr("&Existing image…"), [this, i]() { floppySelectImage(i, false); });
        menu->addAction(getIconWithIndicator(img_icon, pixmap_size, QIcon::Normal, WriteProtectedBrowse), tr("Existing image (&Write-protected)…"), [this, i]() { floppySelectImage(i, true); });
        menu->addAction(getIconWithIndicator(folder_icon, pixmap_size, QIcon::Normal, Browse), tr("Mount &folder…"), [this, i]() {
            const auto path = QFileDialog::getExistingDirectory(parentWidget, tr("Mount folder as a temporary floppy"), getMediaOpenDirectory());
            if (!path.isEmpty())
                floppyMount(i, path, false);
        });
        menu->addSeparator();
        for (int slot = 0; slot < MAX_PREV_IMAGES; slot++) {
            floppyImageHistoryPos[slot] = menu->children().count();
            menu->addAction(img_icon, tr("Image %1").arg(slot), [this, i, slot]() { floppyMenuSelect(i, slot); })->setCheckable(false);
        }
        menu->addSeparator();
        const char *hostDevice = fdd_get_host_device(&drives[i]);
        if (hostDevice && hostDevice[0] != '\0') {
            menu->addAction(host_icon, tr("&Use Host Floppy Drive"), [this, i, hostDevice] {
                floppyMount(i, QString("ioctl://%1").arg(QString::fromUtf8(hostDevice)), false);
            })->setCheckable(false);
            menu->addSeparator();
        }
        floppyExportPos = menu->children().count();
        menu->addAction(getIconWithIndicator(img_icon, pixmap_size, QIcon::Normal, Export), tr("E&xport to 86F…"), [this, i]() { floppyExportTo86f(i); });
        menu->addSeparator();
        addStepActions(menu, MEDIA_FLOPPY, i, getIconWithIndicator(img_icon, pixmap_size, QIcon::Normal, Browse));
        floppyEjectPos = menu->children().count();
        menu->addAction(getIconWithIndicator(img_icon, pixmap_size, QIcon::Normal, Eject), tr("E&ject"), [this, i]() { floppyEject(i); });
        floppyMenus[i] = menu;
        floppyUpdateMenu(i);
    });

    cdromMenus.clear();
    for (auto &slotMenus : cdromChangerSlotMenus)
        slotMenus.clear();
    for (auto &ejectActions : cdromChangerEjectActions)
        ejectActions.clear();
#ifdef Q_OS_MACOS
    QVector<ioctl_host_drive_t> hostDrives(16);
    hostDrives.resize(ioctl_get_host_drives(hostDrives.data(), hostDrives.size()));
#endif
    MachineStatus::iterateCDROM([&](int i) {
        auto *menu        = parentMenu->addMenu("");
        int   t           = cdrom[i].type;

        const QString icon_name   = opticalIconName(t);
        const QIcon   img_icon    = getMediaIcon(icon_name, MediaIcon::Image);
        const QIcon   folder_icon = getMediaIcon(icon_name, MediaIcon::Folder);
        const QIcon   host_icon   = getMediaIcon(icon_name, MediaIcon::Host);

        cdromMutePos[i] = menu->children().count();
        menu->addAction(QIcon(":/settings/qt/icons/cdrom_mute.ico"), tr("&Mute"), [this, i]() { cdromMute(i); })->setCheckable(true);
        if (cdrom_is_writable(t) || cdrom_is_dvdram(t) || cdrom_is_pd(t))
            menu->addSeparator();
        if (cdrom_is_cdr(t))
            menu->addAction(getIconWithIndicator(getMediaIcon(QStringLiteral("cdr"), MediaIcon::Image), pixmap_size, QIcon::Normal, New), tr("&New CD-R image…"), [this, i]() { cdromInsertBlank(i, CD_BLANK_CDR); })->setCheckable(false);
        if (cdrom_is_cdrw(t))
            menu->addAction(getIconWithIndicator(getMediaIcon(QStringLiteral("cdrw"), MediaIcon::Image), pixmap_size, QIcon::Normal, New), tr("New CD-R&W image…"), [this, i]() { cdromInsertBlank(i, CD_BLANK_CDRW); })->setCheckable(false);
        if (cdrom_is_dvd(t) && cdrom_is_dvdram(t))
            menu->addAction(getIconWithIndicator(getMediaIcon(QStringLiteral("dvdram"), MediaIcon::Image), pixmap_size, QIcon::Normal, New), tr("New &DVD-RAM image…"), [this, i]() { cdromNewDvdRam(i); })->setCheckable(false);
        if (cdrom_is_pd(t))
            menu->addAction(getIconWithIndicator(getMediaIcon(QStringLiteral("pd"), MediaIcon::Image), pixmap_size, QIcon::Normal, New), tr("New &PD cartridge image…"), [this, i]() { cdromNewPd(i); })->setCheckable(false);
        menu->addSeparator();
        if (cdrom_is_nec_changer(&cdrom[i])) {
            // One changer icon. Its popup lists all four physical slots directly.
            for (int slot = 0; slot < NEC_CHANGER_SLOTS; slot++) {
                QMenu *slotMenu = menu->addMenu(tr("Slot %1").arg(slot + 1));
                cdromChangerSlotMenus[slot][i] = slotMenu;
                // Mirror the normal CD-ROM mounting commands for each slot.
                slotMenu->addAction(getIconWithIndicator(img_icon, pixmap_size, QIcon::Normal, Browse),
                                    tr("&Image…"),
                                    [this, i, slot]() { cdromChangerMount(i, slot, 0, QString()); });
                slotMenu->addAction(getIconWithIndicator(folder_icon, pixmap_size, QIcon::Normal, Browse),
                                    tr("Mount &folder…"),
                                    [this, i, slot]() { cdromChangerMount(i, slot, 1, QString()); });
                slotMenu->addAction(getIconWithIndicator(folder_icon, pixmap_size, QIcon::Normal, Browse),
                                    tr("Mount folder (&High Sierra)…"),
                                    [this, i, slot]() { cdromChangerMount(i, slot, 3, QString()); });
                slotMenu->addAction(getIconWithIndicator(folder_icon, pixmap_size, QIcon::Normal, Browse),
                                    tr("Mount folder (&UDF only)…"),
                                    [this, i, slot]() { cdromChangerMount(i, slot, 4, QString()); });

                // Host CD/DVD drives, using the same list as a regular CD-ROM.
                bool hostAdded = false;
                const auto addHost = [this, slotMenu, i, slot, &hostAdded, &host_icon]
                    (const QString &description, const QString &hostPath, int mode) {
                    if (!hostAdded) {
                        slotMenu->addSeparator();
                        hostAdded = true;
                    }
                    slotMenu->addAction(host_icon,
                        tr("&Host CD/DVD Drive (%1)").arg(description),
                        [this, i, slot, hostPath, mode]() {
                            cdromChangerMount(i, slot, mode, hostPath);
                        });
                };
#ifdef Q_OS_WINDOWS
                uint32_t drives = GetLogicalDrives();
                int letterIdx = 0;
                while (drives) {
                    if (drives & 1) {
                        const auto letter = driveLetters.at(letterIdx);
                        const QString drive = QString("%1:\\").arg(letter);
                        if (GetDriveTypeA(drive.toUtf8().constData()) == DRIVE_CDROM)
                            addHost(QString(letter).append(':'),
                                    QString(R"(\\.\%1:)").arg(letter), 2);
                    }
                    drives >>= 1;
                    letterIdx++;
                }
#elif defined(Q_OS_LINUX)
                QDirIterator it("/sys/class/block", QDir::Dirs | QDir::NoDotAndDotDot);
                while (it.hasNext()) {
                    const auto dev = it.next();
                    QFile file(QString("%1/device/type").arg(dev));
                    if (file.open(QIODevice::ReadOnly | QIODevice::Text)) {
                        QTextStream ts(&file);
                        if (ts.readLine() == "5") {
                            const QString devName = it.fileName();
                            const QString devPath = QString("/dev/%1").arg(devName);
                            if (QFile::exists(devPath))
                                addHost(devName, devPath, 2);
                        }
                    }
                }
#elif defined(Q_OS_MACOS)
                for (const auto &drive : hostDrives) {
                    const QString path = QString::fromUtf8(drive.path);
                    addHost(QString::fromUtf8(drive.name), path, 5);
                }
#endif
                slotMenu->addSeparator();
                cdromChangerEjectActions[slot][i] =
                    slotMenu->addAction(getIconWithIndicator(img_icon, pixmap_size, QIcon::Normal, Eject),
                                        tr("E&ject"),
                                        [this, i, slot]() { cdromChangerEject(i, slot); });
            }
            // Each slot now carries the normal mounting, host-drive and eject commands.
            // Do not append redundant single-disc controls at the changer level.
            cdromMenus[i] = menu;
            cdromUpdateMenu(i);
            return;
        }
        menu->addAction(getIconWithIndicator(img_icon, pixmap_size, QIcon::Normal, Browse), tr("&Image…"), [this, i]() { cdromMount(i, 0, nullptr); })->setCheckable(false);
        menu->addAction(getIconWithIndicator(folder_icon, pixmap_size, QIcon::Normal, Browse), tr("Mount &folder…"), [this, i]() { cdromMount(i, 1, nullptr); })->setCheckable(false);
        menu->addAction(getIconWithIndicator(folder_icon, pixmap_size, QIcon::Normal, Browse), tr("Mount folder (&High Sierra)…"), [this, i]() { cdromMount(i, 3, nullptr); })->setCheckable(false);
        menu->addAction(getIconWithIndicator(folder_icon, pixmap_size, QIcon::Normal, Browse), tr("Mount folder (&UDF only)…"), [this, i]() { cdromMount(i, 4, nullptr); })->setCheckable(false);
        menu->addSeparator();
        for (int slot = 0; slot < MAX_PREV_IMAGES; slot++) {
            cdromImageHistoryPos[i][slot] = menu->children().count();
            menu->addAction(tr("Image %1").arg(slot), [this, i, slot]() { cdromReload(i, slot); })->setCheckable(false);
        }
        menu->addSeparator();
#ifdef Q_OS_WINDOWS
        /* Go through all active drive letters. */
        uint32_t drives = GetLogicalDrives();
        int letterIdx = 0;
        while (drives) {
            if (drives & 1) {
                auto letter = driveLetters.at(letterIdx);
                auto drive = QString("%1:\\").arg(letter);
                /* Check if the letter is a CD-ROM drive. */
                if (GetDriveTypeA(drive.toUtf8().constData()) == DRIVE_CDROM)
                    menu->addAction(host_icon, tr("&Host CD/DVD Drive (%1)").arg(QString(letter).append(':')), [this, i, letter] { cdromMount(i, 2, QString(R"(\\.\%1:)").arg(letter)); })->setCheckable(false);
            }
            drives >>= 1;
            letterIdx++;
        }
        menu->addSeparator();
#elif defined(Q_OS_LINUX)
        /* Go through all active block devices. */
        QDirIterator it("/sys/class/block", QDir::Dirs | QDir::NoDotAndDotDot);
        while (it.hasNext()) {
            auto dev = it.next();
            /* Check if the device is a CD-ROM drive. */
            QFile file(QString("%1/device/type").arg(dev));
            if (file.open(QIODevice::ReadOnly | QIODevice::Text)) {
                QTextStream textStream(&file);
                if (textStream.readLine() == "5") {
                    auto devName = it.fileName();
                    auto devPath = QString("/dev/%1").arg(devName);
                    if (QFile::exists(devPath))
                        menu->addAction(host_icon, tr("&Host CD/DVD Drive (%1)").arg(devName), [this, i, devPath] { cdromMount(i, 2, devPath); })->setCheckable(false);
                }
                file.close();
            }
        }
        menu->addSeparator();
#elif defined(Q_OS_MACOS)
        for (const auto &drive : hostDrives) {
            const QString path = QString::fromUtf8(drive.path);
            /* The path already starts with ioctl://, so do not use dir = 2. */
            menu->addAction(host_icon, tr("&Host CD/DVD Drive (%1)").arg(QString::fromUtf8(drive.name)), [this, i, path] { cdromMount(i, path); })->setCheckable(false);
        }
        menu->addSeparator();
#endif
        addStepActions(menu, MEDIA_CDROM, i, getIconWithIndicator(img_icon, pixmap_size, QIcon::Normal, Browse));
        cdromEjectPos[i] = menu->children().count();
        menu->addAction(tr("E&ject"), [this, i]() { cdromEject(i); })->setCheckable(false);
        cdromMenus[i] = menu;
        cdromUpdateMenu(i);
    });

    rdiskMenus.clear();
    MachineStatus::iterateRDisk([this, parentMenu](int i) {
        auto *menu = parentMenu->addMenu("");
        const QString icon_name   = rdiskIconName(rdisk_drives[i].type);
        const QIcon   img_icon    = getMediaIcon(icon_name, MediaIcon::Image);
        const QIcon   folder_icon = getMediaIcon(icon_name, MediaIcon::Folder);
        menu->addAction(getIconWithIndicator(img_icon, pixmap_size, QIcon::Normal, New), tr("&New image…"), [this, i]() { rdiskNewImage(i); });
        menu->addSeparator();
        menu->addAction(getIconWithIndicator(img_icon, pixmap_size, QIcon::Normal, Browse), tr("&Existing image…"), [this, i]() { rdiskSelectImage(i, false); });
        menu->addAction(getIconWithIndicator(img_icon, pixmap_size, QIcon::Normal, WriteProtectedBrowse), tr("Existing image (&Write-protected)…"), [this, i]() { rdiskSelectImage(i, true); });
        menu->addAction(getIconWithIndicator(folder_icon, pixmap_size, QIcon::Normal, Browse), tr("Mount &folder…"), [this, i]() {
            const auto path = QFileDialog::getExistingDirectory(parentWidget, tr("Mount folder as a temporary removable disk"), getMediaOpenDirectory());
            if (!path.isEmpty())
                rdiskMount(i, path, false);
        });
        menu->addSeparator();
        for (int slot = 0; slot < MAX_PREV_IMAGES; slot++) {
            rdiskImageHistoryPos[slot] = menu->children().count();
            menu->addAction(img_icon, tr("Image %1").arg(slot), [this, i, slot]() { rdiskReload(i, slot); })->setCheckable(false);
        }
        menu->addSeparator();
        rdiskEjectPos = menu->children().count();
        menu->addAction(getIconWithIndicator(img_icon, pixmap_size, QIcon::Normal, Eject), tr("E&ject"), [this, i]() { rdiskEject(i); });
        rdiskMenus[i] = menu;
        rdiskUpdateMenu(i);
    });

    moMenus.clear();
    MachineStatus::iterateMO([this, parentMenu](int i) {
        auto *menu        = parentMenu->addMenu("");
        QIcon img_icon    = getMediaIcon(QStringLiteral("mo"), MediaIcon::Image);
        QIcon folder_icon = getMediaIcon(QStringLiteral("mo"), MediaIcon::Folder);
        menu->addAction(getIconWithIndicator(img_icon, pixmap_size, QIcon::Normal, New), tr("&New image…"), [this, i]() { moNewImage(i); });
        menu->addSeparator();
        menu->addAction(getIconWithIndicator(img_icon, pixmap_size, QIcon::Normal, Browse), tr("&Existing image…"), [this, i]() { moSelectImage(i, false); });
        menu->addAction(getIconWithIndicator(img_icon, pixmap_size, QIcon::Normal, WriteProtectedBrowse), tr("Existing image (&Write-protected)…"), [this, i]() { moSelectImage(i, true); });
        menu->addAction(getIconWithIndicator(folder_icon, pixmap_size, QIcon::Normal, Browse), tr("Mount &folder…"), [this, i]() {
            const auto path = QFileDialog::getExistingDirectory(parentWidget, tr("Mount folder as a temporary removable disk"), getMediaOpenDirectory());
            if (!path.isEmpty())
                moMount(i, path, false);
        });
        menu->addSeparator();
        for (int slot = 0; slot < MAX_PREV_IMAGES; slot++) {
            moImageHistoryPos[slot] = menu->children().count();
            menu->addAction(img_icon, tr("Image %1").arg(slot), [this, i, slot]() { moReload(i, slot); })->setCheckable(false);
        }
        menu->addSeparator();
        moEjectPos = menu->children().count();
        menu->addAction(getIconWithIndicator(img_icon, pixmap_size, QIcon::Normal, Eject), tr("E&ject"), [this, i]() { moEject(i); });
        moMenus[i] = menu;
        moUpdateMenu(i);
    });

    tapeMenus.clear();
    MachineStatus::iterateTape([this, parentMenu](int i) {
        auto *menu     = parentMenu->addMenu("");
        QIcon img_icon = getMediaIcon(QStringLiteral("tape"), MediaIcon::Image);
        menu->addAction(getIconWithIndicator(img_icon, pixmap_size, QIcon::Normal, New), tr("&New image…"), [this, i]() { tapeNewImage(i); });
        menu->addSeparator();
        menu->addAction(getIconWithIndicator(img_icon, pixmap_size, QIcon::Normal, Browse), tr("&Existing image…"), [this, i]() { tapeSelectImage(i, false); });
        menu->addAction(getIconWithIndicator(img_icon, pixmap_size, QIcon::Normal, WriteProtectedBrowse), tr("Existing image (&Write-protected)…"), [this, i]() { tapeSelectImage(i, true); });
        menu->addSeparator();
        for (int slot = 0; slot < MAX_PREV_IMAGES; slot++) {
            tapeImageHistoryPos[slot] = menu->children().count();
            menu->addAction(img_icon, tr("Image %1").arg(slot), [this, i, slot]() { tapeReload(i, slot); })->setCheckable(false);
        }
        menu->addSeparator();
        tapeEjectPos = menu->children().count();
        menu->addAction(getIconWithIndicator(img_icon, pixmap_size, QIcon::Normal, Eject), tr("E&ject"), [this, i]() { tapeEject(i); });
        tapeMenus[i] = menu;
        tapeUpdateMenu(i);
    });

    mdMenus.clear();
    MachineStatus::iterateMD([this, parentMenu](int i) {
        auto *menu     = parentMenu->addMenu("");
        QIcon img_icon = getMediaIcon(QStringLiteral("md"), MediaIcon::Image);
        menu->addAction(getIconWithIndicator(img_icon, pixmap_size, QIcon::Normal, New), tr("&New image…"), [this, i]() { mdNewImage(i); });
        menu->addSeparator();
        menu->addAction(getIconWithIndicator(img_icon, pixmap_size, QIcon::Normal, Browse), tr("&Existing image…"), [this, i]() { mdSelectImage(i, false); });
        menu->addAction(getIconWithIndicator(img_icon, pixmap_size, QIcon::Normal, WriteProtectedBrowse), tr("Existing image (&Write-protected)…"), [this, i]() { mdSelectImage(i, true); });
        menu->addSeparator();
        for (int slot = 0; slot < MAX_PREV_IMAGES; slot++) {
            mdImageHistoryPos[slot] = menu->children().count();
            menu->addAction(img_icon, tr("Image %1").arg(slot), [this, i, slot]() { mdReload(i, slot); })->setCheckable(false);
        }
        menu->addSeparator();
        mdEjectPos = menu->children().count();
        menu->addAction(getIconWithIndicator(img_icon, pixmap_size, QIcon::Normal, Eject), tr("E&ject"), [this, i]() { mdEject(i); });
        mdMenus[i] = menu;
        mdUpdateMenu(i);
    });

    parentMenu->addSeparator();

    /* One submenu per USB device the machine has. The plug or unplug is
       made on the emulation thread, so the check mark is read again each
       time the submenu opens: the request while it is pending, else the
       device's state. */
    usbMenus.clear();
    for (int slot = 0; slot < USB_SLOTS; slot++) {
        if (usb_slot_device(slot) == nullptr)
            continue;
        auto *menu   = parentMenu->addMenu("");
        auto *action = menu->addAction(tr("&Connected"), [this, slot] { usbToggle(slot); });
        action->setCheckable(true);
        connect(menu, &QMenu::aboutToShow, this, [this, slot] { usbUpdateMenu(slot); });
        usbMenus[slot] = menu;
        usbUpdateMenu(slot);
    }

    /* One submenu per USB port, as for each CD-ROM drive: a flash drive
       image goes into a port from here. The ports are known once the
       machine has started; the items are made again each time the submenu
       opens, from what is in the port then. */
    usbPortMenus.clear();
    usbPortParent  = parentMenu;
    usbPortsBefore = parentMenu->addSeparator();
    {
        static usb_port_info_t ports[USB_PORTS_MAX];

        usbPortMenusFollow(usb_ports_get(ports, USB_PORTS_MAX));
    }

    netMenus.clear();
    MachineStatus::iterateNIC([this, parentMenu](int i) {
        auto *menu    = parentMenu->addMenu("");
        netDisconnPos = menu->children().count();
        auto *action  = menu->addAction(tr("&Connected"), [this, i] { network_is_connected(i) ? nicDisconnect(i) : nicConnect(i); });
        action->setCheckable(true);
        /* The automation socket can change the link, too. */
        connect(menu, &QMenu::aboutToShow, this, [this, i] { nicUpdateMenu(i); });
        netMenus[i] = menu;
        nicUpdateMenu(i);
    });

    parentMenu->addSeparator();
    parentMenu->addAction(tr("Clear image &history"), [this]() { clearImageHistory(); });
    updateSeparators();
}

/* A separator shows only when the group before it has a visible entry. Qt
   would hide the others by itself, but not on macOS, where that is off. */
void
MediaMenu::updateSeparators()
{
    if (usbPortParent == nullptr)
        return;

    bool shown = false;
    for (auto *action : usbPortParent->actions()) {
        if (action->isSeparator()) {
            action->setVisible(shown);
            shown = false;
        } else
            shown = shown || action->isVisible();
    }
}

/* Ports can appear after the menus were made: a hub that was unplugged at
   the start, with no port saved for it, lists its ports only once it is
   plugged in. Each port up to n gets its submenu, made when it is first
   needed; a submenu past n (its hub went away) is hidden. */
void
MediaMenu::usbPortMenusFollow(int n)
{
    if ((usbPortParent == nullptr) || (usbPortsBefore == nullptr))
        return;

    for (int k = 0; (k < n) && (k < USB_PORTS_MAX); k++) {
        if (usbPortMenus.contains(k))
            continue;
        auto *menu = new QMenu(usbPortParent);
        usbPortParent->insertMenu(usbPortsBefore, menu);
        connect(menu, &QMenu::aboutToShow, this, [this, k] { usbPortUpdateMenu(k); });
        usbPortMenus[k] = menu;
        usbPortUpdateMenu(k);
    }
    for (auto it = usbPortMenus.begin(); it != usbPortMenus.end(); ++it) {
        if (it.key() >= n)
            it.value()->menuAction()->setVisible(false);
    }
}

void
MediaMenu::cassetteNewImage()
{
    auto      filename = QFileDialog::getSaveFileName(parentWidget, tr("Create…"));
    QFileInfo fileinfo(filename);
    if (fileinfo.suffix().isEmpty()) {
        filename.append(".cas");
    }
    if (!filename.isNull()) {
        if (filename.isEmpty())
            cassetteEject();
        else
            cassetteMount(filename, false);
    }
}

void
MediaMenu::cassetteSelectImage(bool wp)
{
    auto filename = QFileDialog::getOpenFileName(parentWidget,
                                                 QString(),
                                                 getMediaOpenDirectory(),
                                                 tr("Cassette images") % util::DlgFilter({ "pcm", "raw", "wav", "cas" }) % tr("All files") % util::DlgFilter({ "*" }, true));

    if (!filename.isEmpty())
        cassetteMount(filename, wp);
}

void
MediaMenu::cassetteMenuSelect(int slot)
{
    QString filename = mhm.getImageForSlot(0, slot, ui::MediaType::Cassette);
    cassetteMount(filename, 0);
}

void
MediaMenu::cassetteMount(const QString &filename, bool wp)
{
    media_mount(MEDIA_CASSETTE, 0, filename.toUtf8().constData(), wp, nullptr);
}

void
MediaMenu::cassetteEject()
{
    media_eject(MEDIA_CASSETTE, 0);
}

void
MediaMenu::cassetteUpdateMenu()
{
    QString       name = cassette_fname;
    QFileInfo     fi(cassette_fname);
    const QString mode        = cassette_mode;
    auto          childs      = cassetteMenu->children();
    auto         *recordMenu  = dynamic_cast<QAction *>(childs[cassetteRecordPos]);
    auto         *playMenu    = dynamic_cast<QAction *>(childs[cassettePlayPos]);
    auto         *rewindMenu  = dynamic_cast<QAction *>(childs[cassetteRewindPos]);
    auto         *fastFwdMenu = dynamic_cast<QAction *>(childs[cassetteFastFwdPos]);
    auto         *ejectMenu   = dynamic_cast<QAction *>(childs[cassetteEjectPos]);

    recordMenu->setEnabled(!name.isEmpty());
    playMenu->setEnabled(!name.isEmpty());
    rewindMenu->setEnabled(!name.isEmpty());
    fastFwdMenu->setEnabled(!name.isEmpty());
    ejectMenu->setEnabled(!name.isEmpty());
    ejectMenu->setText(name.isEmpty() ? tr("E&ject") : tr("E&ject %1").arg(fi.fileName()));

    const bool isSaving = (mode == QStringLiteral("save"));
    recordMenu->setChecked(isSaving);
    playMenu->setChecked(!isSaving);

    cassetteMenu->setIcon(submenuIcon(QStringLiteral("cassette"), name.isEmpty()));
    cassetteMenu->setTitle(tr("C&assette: %1").arg(name.isEmpty() ? tr("(empty)") : name));
    cassetteMenu->setToolTip(tr("Cassette: %1").arg(name.isEmpty() ? tr("(empty)") : name));

    for (int slot = 0; slot < MAX_PREV_IMAGES; slot++) {
        updateImageHistory(0, slot, ui::MediaType::Cassette);
    }
}

void
MediaMenu::cartridgeMount(int i, const QString &filename)
{
    const QByteArray path = filename.toUtf8();
    if (media_mount(MEDIA_CARTRIDGE, i, path.constData(), 0, nullptr) == MEDIA_ERR_LOAD)
        QMessageBox::critical(parentWidget, tr("Unable to load cartridge"),
                              tr("The cartridge image could not be loaded. Check the file format, ROM checksum, or the matching ROM files are in the same folder."));
}

void
MediaMenu::cartridgeSelectImage(int i)
{
    const QStringList extensions = machine_is_mindset(machine)
        ? QStringList({ "bin", "rom" })
        : QStringList({ "a", "b", "jrc" });
    const auto filename = QFileDialog::getOpenFileName(
        parentWidget,
        tr("Select cartridge image"),
        getMediaOpenDirectory(),
        tr("Cartridge images") % util::DlgFilter(extensions) % tr("All files") % util::DlgFilter({ "*" }, true));

    if (filename.isEmpty()) {
        return;
    }
    cartridgeMount(i, filename);
}

void
MediaMenu::cartridgeMenuSelect(int index, int slot)
{
    QString filename = mhm.getImageForSlot(index, slot, ui::MediaType::Cartridge);
    cartridgeMount(index, filename);
}

void
MediaMenu::cartridgeEject(int i)
{
    media_eject(MEDIA_CARTRIDGE, i);
}

void
MediaMenu::cartridgeUpdateMenu(int i)
{
    const QString name = cart_fns[i];
    QFileInfo     fi(cart_fns[i]);
    auto         *menu      = cartridgeMenus[i];
    auto          childs    = menu->children();
    auto         *ejectMenu = dynamic_cast<QAction *>(childs[cartridgeEjectPos[i]]);
    ejectMenu->setEnabled(!name.isEmpty());
    ejectMenu->setText(name.isEmpty() ? tr("E&ject") : tr("E&ject %1").arg(fi.fileName()));
    menu->setIcon(submenuIcon(QStringLiteral("cartridge"), name.isEmpty()));
    const QString shown     = name.isEmpty() ? tr("(empty)") : name;
    const QString slot_name = !machine_is_mindset(machine) ? QString()
                                                          : ((i == 0) ? tr("Hard Disk ROM") : tr("Video Titler ROM"));
    if (slot_name.isEmpty()) {
        menu->setTitle(tr("Car&tridge %1: %2").arg(QString::number(i + 1), shown));
        menu->setToolTip(tr("Cartridge %1: %2").arg(QString::number(i + 1), shown));
    } else {
        menu->setTitle(tr("Car&tridge %1 (%2): %3").arg(QString::number(i + 1), slot_name, shown));
        menu->setToolTip(tr("Cartridge %1 (%2): %3").arg(QString::number(i + 1), slot_name, shown));
    }

    for (int slot = 0; slot < MAX_PREV_IMAGES; slot++) {
        updateImageHistory(i, slot, ui::MediaType::Cartridge);
    }
}

void
MediaMenu::floppyNewImage(int i)
{
    NewFloppyDialog dialog(NewFloppyDialog::MediaType::Floppy, parentWidget);
    switch (dialog.exec()) {
        default:
            break;
        case QDialog::Accepted:
            const QByteArray filename = dialog.fileName().toUtf8();
            floppyMount(i, filename, false);
            break;
    }
}

void
MediaMenu::floppySelectImage(int i, bool wp)
{
    auto filename = QFileDialog::getOpenFileName(
        parentWidget,
        QString(),
        getMediaOpenDirectory(),
        tr("All images") %
        util::DlgFilter(QStringList({ "0??","1??","??0","86f","bin","cq?","d??","flp","hdm","im?","json","pfi","pri","psi","raw","scp","td0","*fd?","mfm","xdf","m3u" }) + archive_extensions) %
        tr("Advanced sector images") %
        util::DlgFilter({ "imd","json","psi","td0" }) %
        tr("Basic sector images") %
        util::DlgFilter({ "0??","1??","??0","bin","cq?","d??","flp","hdm","im?","xdf","*fd?" }) %
        tr("Flux images") %
        util::DlgFilter({ "fdi","pfi","raw","scp" }) %
        tr("Surface images") %
        util::DlgFilter({ "86f","mfm","pri" }) %
        tr("Archives") %
        util::DlgFilter(archive_extensions) %
        tr("Playlists") %
        util::DlgFilter({ "m3u" }) %
        tr("All files") %
        util::DlgFilter({ "*" }, true));

    if (!filename.isEmpty())
        floppyMount(i, filename, wp);
}

void
MediaMenu::floppyMount(int i, const QString &filename, bool wp)
{
    media_status_t       status;
    const media_result_t result = media_mount(MEDIA_FLOPPY, i, filename.toUtf8().constData(), wp, &status);

    reportMount(result, status, tr("The contents exceed the capacity of the configured floppy drive."));
}

void
MediaMenu::floppyEject(int i)
{
    media_eject(MEDIA_FLOPPY, i);
}

void
MediaMenu::floppyExportTo86f(int i)
{
    auto filename = QFileDialog::getSaveFileName(parentWidget, QString(), QString(), tr("Surface images") % util::DlgFilter({ "86f" }, true));
    if (!filename.isEmpty()) {
        QByteArray filenameBytes = filename.toUtf8();
        runctl_sync_pause();
        if (d86f_export(&drives[i], filenameBytes.data()) == 0) {
            QMessageBox::critical(parentWidget, tr("Unable to write file"), tr("Make sure the file is being saved to a writable directory."));
        }
        runctl_sync_resume();
    }
}

void
MediaMenu::floppyUpdateMenu(int i)
{
    fdd_drive_t *drv = &drives[i];

    QString   name = drv->image_path;
    QFileInfo fi(drv->image_path);

    if (!floppyMenus.contains(i))
        return;

    auto *menu   = floppyMenus[i];
    auto  childs = menu->children();

    auto *ejectMenu  = dynamic_cast<QAction *>(childs[floppyEjectPos]);
    auto *exportMenu = dynamic_cast<QAction *>(childs[floppyExportPos]);
    const QString icon_name = floppyIconName(drv);
    QIcon         menu_icon;
    if (name.isEmpty())
        menu_icon = getMediaIcon(icon_name, MediaIcon::Drive);
    else if (name.left(8) == "ioctl://")
        menu_icon = getMediaIcon(icon_name, MediaIcon::Host);
    else {
        const QString real_name = (name.left(5) == "wp://") ? name.mid(5) : name;
        menu_icon = getMediaIcon(icon_name, QFileInfo(real_name).isDir() ? MediaIcon::Folder : MediaIcon::Image);
    }
    ejectMenu->setIcon(getIconWithIndicator(menu_icon, pixmap_size, QIcon::Normal, Eject));
    ejectMenu->setEnabled(!name.isEmpty());
    ejectMenu->setText(name.isEmpty() ? tr("E&ject") : tr("E&ject %1").arg(fi.fileName()));
    exportMenu->setEnabled(!name.isEmpty() && !drv->folder_image);
    updateStepActions(MEDIA_FLOPPY, i);

    for (int slot = 0; slot < MAX_PREV_IMAGES; slot++) {
        updateImageHistory(i, slot, ui::MediaType::Floppy);
    }

    int type = fdd_get_type(&drives[i]);
    floppyMenus[i]->setIcon(submenuIcon(icon_name, name.isEmpty()));
    floppyMenus[i]->setTitle(tr("&Floppy %1 (%2): %3").arg(QString::number(i + 1), fdd_getname(type), name.isEmpty() ? tr("(empty)") : name));
    floppyMenus[i]->setToolTip(tr("Floppy %1 (%2): %3").arg(QString::number(i + 1), fdd_getname(type), name.isEmpty() ? tr("(empty)") : name));
}

void
MediaMenu::floppyMenuSelect(int index, int slot)
{
    QString filename = mhm.getImageForSlot(index, slot, ui::MediaType::Floppy);
    floppyMount(index, filename, false);
}

void
MediaMenu::cdromMute(int i)
{
    cdrom[i].sound_on ^= 1;
    config_save();
    cdromUpdateMenu(i);
    sound_cd_thread_reset();
}

/* Mount media in a particular NEC changer slot without changing which physical
 * slot the guest is accessing. The next guest slot selection loads its image.
 */
void
MediaMenu::cdromChangerMount(int i, int slot, int dir, const QString &arg)
{
    QString filename;

    if (dir == 2)
        filename = QString::asprintf(R"(ioctl://%s)", arg.toUtf8().data());
    else if (dir == 5)
        filename = arg; /* macOS host path already includes ioctl://. */
    else if ((dir == 1) || (dir == 3) || (dir == 4)) {
        QFileDialog::Options options = QFileDialog::ShowDirsOnly;
#ifdef Q_OS_LINUX
        options |= QFileDialog::DontUseNativeDialog;
#endif
        filename = QFileDialog::getExistingDirectory(parentWidget, QString(),
                                                      getMediaOpenDirectory(), options);
        if (!filename.isEmpty()) {
            if (dir == 3)
                filename = QStringLiteral("hsf://") + filename;
            else if (dir == 4)
                filename = QStringLiteral("udf://") + filename;
        }
    } else {
        const QString filter = tr("CD-ROM images") %
            util::DlgFilter(QStringList({ "iso", "cue", "toc", "ccd", "mds", "mdx",
                                         "b5t", "b6t", "nrg", "aaruf", "aaruformat", "aif", "chd" })) %
            tr("All files") % util::DlgFilter({ "*" }, true);
        filename = QFileDialog::getOpenFileName(parentWidget, QString(),
                                                getMediaOpenDirectory(), filter);
    }

    if (filename.isEmpty())
        return;

    runctl_sync_pause();
    const int result = cdrom_changer_set_image(i, slot, filename.toUtf8().constData());
    runctl_sync_resume();
    if (result != 0) {
        QMessageBox::warning(parentWidget, tr("Unable to mount disc"),
                             tr("The selected image or path could not be assigned to slot %1.")
                                 .arg(slot + 1));
        return;
    }
    config_save();
    cdromUpdateMenu(i);
}

void
MediaMenu::cdromChangerEject(int i, int slot)
{
    runctl_sync_pause();
    const int result = cdrom_changer_set_image(i, slot, "");
    runctl_sync_resume();
    if (result != 0)
        return;
    config_save();
    cdromUpdateMenu(i);
}

void
MediaMenu::cdromMount(int i, const QString &filename)
{
    media_status_t       status;
    const media_result_t result = media_mount(MEDIA_CDROM, i, filename.toUtf8().constData(), 0, &status);

    /* No folder is turned into an image here, so there is no capacity to exceed. */
    reportMount(result, status, QString());
}

void
MediaMenu::cdromMount(int i, int dir, const QString &arg)
{
    QString   filename;
    QFileInfo fi(cdrom[i].image_path);

    if (dir == 2)
        filename = QString::asprintf(R"(ioctl://%s)", arg.toUtf8().data());
    else if ((dir == 1) || (dir == 3) || (dir == 4)) {
        QFileDialog::Options options = QFileDialog::ShowDirsOnly;
#ifdef Q_OS_LINUX
        options |= QFileDialog::DontUseNativeDialog;
#endif
        filename = QFileDialog::getExistingDirectory(parentWidget, QString(), getMediaOpenDirectory(), options);
        if (!filename.isEmpty()) {
            if (dir == 3)
                filename = QStringLiteral("hsf://") + filename;
            else if (dir == 4)
                filename = QStringLiteral("udf://") + filename;
        }
    }
    else {
        QString filter = tr("CD-ROM images") % util::DlgFilter(QStringList({ "iso", "cue", "toc", "ccd", "mds", "mdx", "b5t", "b6t", "nrg", "aaruf", "aaruformat", "aif", "chd", "m3u" }));
        if (cdrom_is_dvd(cdrom[i].type))
            filter += tr("DVD-RAM images") % util::DlgFilter({ "dvdram", "iso", "vhd", "qcow2" });
        if (cdrom_is_pd(cdrom[i].type))
            filter += tr("PD cartridge images") % util::DlgFilter({ "pd", "pdi", "img" });
        filter += tr("Archives") % util::DlgFilter(archive_extensions) % tr("Playlists") % util::DlgFilter({ "m3u" }) % tr("All files") % util::DlgFilter({ "*" }, true);

        filename = QFileDialog::getOpenFileName(parentWidget, QString(),
                                                getMediaOpenDirectory(), filter);
    }

    if (filename.isEmpty())
        return;

    cdromMount(i, filename);
}

void
MediaMenu::cdromInsertBlank(int i, int type)
{
    // Check if drive is empty
    if (!media_is_empty(MEDIA_CDROM, i)) {
        QMessageBox::information(parentWidget, tr("Drive not empty"), tr("The drive must be empty to add a blank disc."));
        return;
    }

    QFileDialog::Options options;
#ifdef Q_OS_LINUX
    options |= QFileDialog::DontUseNativeDialog;
#endif
    // The burned disc is written to this file when the guest closes a session
    QString fileName = QFileDialog::getSaveFileName(parentWidget, (type == CD_BLANK_CDRW) ? tr("CD-RW image") : tr("CD-R image"),
                                                    getMediaOpenDirectory(),
                                                    tr("Aaru images") % util::DlgFilter({ "aaruf" }, true),
                                                    nullptr, options);
    if (fileName.isEmpty())
        return;

    if (!fileName.endsWith(".aaruf", Qt::CaseInsensitive))
        fileName += ".aaruf";

    // Add a blank disc; the drive reports the change
    cdrom_insert_blank(&cdrom[i], fileName.toUtf8().constData(), type);
}

void
MediaMenu::cdromNewDvdRam(int i)
{
    QFileDialog::Options options;
#ifdef Q_OS_LINUX
    options |= QFileDialog::DontUseNativeDialog;
#endif
    const QString vhdFilter   = tr("Dynamic VHD images") % util::DlgFilter({ "vhd" });
    const QString qcow2Filter = tr("QCOW2 images") % util::DlgFilter({ "qcow2" });
    const QString isoFilter   = tr("ISO DVD-RAM images") % util::DlgFilter({ "iso" });
    const QString rawFilter   = tr("Raw DVD-RAM images") % util::DlgFilter({ "dvdram" }, true);
    QString       selected    = vhdFilter.left(vhdFilter.length() - 2);

    // A blank 4.7 GB disc, in a hard disk image format
    QString fileName = QFileDialog::getSaveFileName(parentWidget, tr("DVD-RAM image"),
                                                    getMediaOpenDirectory(),
                                                    vhdFilter % qcow2Filter % isoFilter % rawFilter,
                                                    &selected, options);
    if (fileName.isEmpty())
        return;

    if (!cdrom_image_is_dvdram(fileName.toUtf8().constData()) &&
        !fileName.endsWith(".iso", Qt::CaseInsensitive)) {
        if (selected.startsWith(qcow2Filter.left(qcow2Filter.length() - 2)))
            fileName += ".qcow2";
        else if (selected.startsWith(isoFilter.left(isoFilter.length() - 2)))
            fileName += ".iso";
        else if (selected.startsWith(rawFilter))
            fileName += ".dvdram";
        else
            fileName += ".vhd";
    }

    QApplication::setOverrideCursor(Qt::WaitCursor);
    const int ret = cdrom_create_dvdram(fileName.toUtf8().constData(), 0);
    QApplication::restoreOverrideCursor();

    if (ret) {
        QMessageBox::critical(parentWidget, tr("Unable to create image"),
                              tr("The DVD-RAM image could not be created:\n%1").arg(fileName));
        return;
    }

    cdromMount(i, fileName);
}

void
MediaMenu::cdromNewPd(int i)
{
    QFileDialog::Options options;
#ifdef Q_OS_LINUX
    options |= QFileDialog::DontUseNativeDialog;
#endif
    const QString pdFilter = tr("PD cartridge images") % util::DlgFilter({ "pd" }, true);
    QString       fileName = QFileDialog::getSaveFileName(parentWidget, tr("PD cartridge image"),
                                                          getMediaOpenDirectory(),
                                                          pdFilter,
                                                          nullptr, options);
    if (fileName.isEmpty())
        return;

    if (!fileName.endsWith(".pd", Qt::CaseInsensitive) &&
        !fileName.endsWith(".pdi", Qt::CaseInsensitive))
        fileName += ".pd";

    QApplication::setOverrideCursor(Qt::WaitCursor);
    const int ret = cdrom_create_pd(fileName.toUtf8().constData(), 0);
    QApplication::restoreOverrideCursor();

    if (ret) {
        QMessageBox::critical(parentWidget, tr("Unable to create image"),
                              tr("The PD cartridge image could not be created:\n%1").arg(fileName));
        return;
    }

    cdromMount(i, fileName);
}

void
MediaMenu::cdromEject(int i)
{
    media_eject(MEDIA_CDROM, i);
}

void
MediaMenu::cdromReload(int index, int slot)
{
    const QString filename = mhm.getImageForSlot(index, slot, ui::MediaType::Optical);
    cdromMount(index, filename);
}

void
MediaMenu::updateImageHistory(int index, int slot, ui::MediaType type)
{
    QMenu      *menu;
    QAction    *imageHistoryUpdatePos;
    QObjectList children;
    QFileInfo   fi;
    QIcon       menu_icon;
    const auto  fn = mhm.getImageForSlot(index, slot, type);

    QString menu_item_name;

    switch (type) {
        default:
            menu_item_name = fi.fileName().isEmpty() ? tr("Reload previous image") : fn;
            return;
        case ui::MediaType::Cassette:
            if (!MachineStatus::hasCassette())
                return;
            menu                  = cassetteMenu;
            children              = menu->children();
            imageHistoryUpdatePos = dynamic_cast<QAction *>(children[cassetteImageHistoryPos[slot]]);
            menu_icon             = getMediaIcon(QStringLiteral("cassette"), MediaIcon::Image);
            if (fn.left(5) == "wp://")
                fi.setFile(fn.right(fn.length() - 5));
            else
                fi.setFile(fn);
            if (!fi.fileName().isEmpty() && (fn.left(5) == "wp://")) {
                menu_item_name = fi.fileName().isEmpty() ? tr("Reload previous image") : "🔒 " + fn.right(fn.length() - 5);
                imageHistoryUpdatePos->setIcon(getIconWithIndicator(menu_icon, pixmap_size, QIcon::Normal, WriteProtected));
            } else {
                menu_item_name = fi.fileName().isEmpty() ? tr("Reload previous image") : fn;
                imageHistoryUpdatePos->setIcon(menu_icon);
            }
            break;
        case ui::MediaType::Cartridge:
            if (!machine_has_cartridge(machine))
                return;
            menu                  = cartridgeMenus[index];
            children              = menu->children();
            imageHistoryUpdatePos = dynamic_cast<QAction *>(children[cartridgeImageHistoryPos[index][slot]]);
            fi.setFile(fn);
            menu_item_name = fi.fileName().isEmpty() ? tr("Reload previous image") : fn;
            break;
        case ui::MediaType::Floppy: {
            if (!floppyMenus.contains(index))
                return;
            const QString icon_name = floppyIconName(&drives[index]);
            menu                  = floppyMenus[index];
            children              = menu->children();
            imageHistoryUpdatePos = dynamic_cast<QAction *>(children[floppyImageHistoryPos[slot]]);
            if (fn.left(8) == "ioctl://") {
                fi.setFile(fn);
                menu_icon      = getMediaIcon(icon_name, MediaIcon::Host);
                menu_item_name = fn;
                imageHistoryUpdatePos->setIcon(menu_icon);
            } else {
                const bool    wp      = (fn.left(5) == "wp://");
                const QString real_fn = wp ? fn.right(fn.length() - 5) : fn;
                fi.setFile(real_fn);
                if (media_series_is_m3u(real_fn.toUtf8().constData()))
                    menu_icon = getMediaIcon(icon_name, MediaIcon::Playlist);
                else if (fi.isDir())
                    menu_icon = getMediaIcon(icon_name, MediaIcon::Folder);
                else
                    menu_icon = getMediaIcon(icon_name, MediaIcon::Image);
                if (!fi.fileName().isEmpty() && wp) {
                    menu_item_name = "🔒 " + real_fn;
                    imageHistoryUpdatePos->setIcon(getIconWithIndicator(menu_icon, pixmap_size, QIcon::Normal, WriteProtected));
                } else {
                    menu_item_name = fi.fileName().isEmpty() ? tr("Reload previous image") : fn;
                    imageHistoryUpdatePos->setIcon(menu_icon);
                }
            }
            break;
        }
        case ui::MediaType::Optical: {
            if (!cdromMenus.contains(index) || cdrom_is_nec_changer(&cdrom[index]))
                return;
            const QString icon_name = opticalIconName(cdrom[index].type);
            menu                  = cdromMenus[index];
            children              = menu->children();
            imageHistoryUpdatePos = dynamic_cast<QAction *>(children[cdromImageHistoryPos[index][slot]]);
            if (fn.left(8) == "ioctl://") {
                menu_icon = getMediaIcon(icon_name, MediaIcon::Host);
#ifdef Q_OS_WINDOWS
                menu_item_name = tr("Host CD/DVD Drive (%1)").arg(fn.right(2));
#elif defined(Q_OS_MACOS)
                menu_item_name = tr("Host CD/DVD Drive (%1)").arg(hostDriveName(fn));
#else
                menu_item_name = tr("Host CD/DVD Drive (%1)").arg(fn.right(fn.length() - 8));
#endif
            } else {
                QString real_fn = fn;
                QString tag;
                if (real_fn.left(6) == "hsf://") {
                    real_fn = real_fn.mid(6);
                    tag     = tr("[High Sierra] ");
                } else if (real_fn.left(6) == "udf://") {
                    real_fn = real_fn.mid(6);
                    tag     = tr("[UDF] ");
                } else if (real_fn.left(5) == "wp://") {
                    real_fn = real_fn.mid(5);
                    tag     = QStringLiteral("🔒 ");
                }
                fi.setFile(real_fn);
                menu_icon      = getMediaIcon(icon_name, fi.isDir() ? MediaIcon::Folder : MediaIcon::Image);
                menu_item_name = fn.isEmpty() ? tr("Reload previous image") : (tag + real_fn);
            }
            imageHistoryUpdatePos->setIcon(menu_icon);
            break;
        } case ui::MediaType::RDisk: {
            if (!rdiskMenus.contains(index))
                return;
            const QString icon_name = rdiskIconName(rdisk_drives[index].type);
            menu                  = rdiskMenus[index];
            children              = menu->children();
            imageHistoryUpdatePos = dynamic_cast<QAction *>(children[rdiskImageHistoryPos[slot]]);
            const bool    wp      = (fn.left(5) == "wp://");
            const QString real_fn = wp ? fn.right(fn.length() - 5) : fn;
            fi.setFile(real_fn);
            menu_icon = getMediaIcon(icon_name, fi.isDir() ? MediaIcon::Folder : MediaIcon::Image);
            if (!fi.fileName().isEmpty() && wp) {
                menu_item_name = "🔒 " + real_fn;
                imageHistoryUpdatePos->setIcon(getIconWithIndicator(menu_icon, pixmap_size, QIcon::Normal, WriteProtected));
            } else {
                menu_item_name = fi.fileName().isEmpty() ? tr("Reload previous image") : fn;
                imageHistoryUpdatePos->setIcon(menu_icon);
            }
            break;
        }
        case ui::MediaType::Mo: {
            if (!moMenus.contains(index))
                return;
            menu                  = moMenus[index];
            children              = menu->children();
            imageHistoryUpdatePos = dynamic_cast<QAction *>(children[moImageHistoryPos[slot]]);
            const bool    wp      = (fn.left(5) == "wp://");
            const QString real_fn = wp ? fn.right(fn.length() - 5) : fn;
            fi.setFile(real_fn);
            menu_icon = getMediaIcon(QStringLiteral("mo"), fi.isDir() ? MediaIcon::Folder : MediaIcon::Image);
            if (!fi.fileName().isEmpty() && wp) {
                menu_item_name = "🔒 " + real_fn;
                imageHistoryUpdatePos->setIcon(getIconWithIndicator(menu_icon, pixmap_size, QIcon::Normal, WriteProtected));
            } else {
                menu_item_name = fi.fileName().isEmpty() ? tr("Reload previous image") : fn;
                imageHistoryUpdatePos->setIcon(menu_icon);
            }
            break;
        }
        case ui::MediaType::Tape:
            if (!tapeMenus.contains(index))
                return;
            menu                  = tapeMenus[index];
            children              = menu->children();
            imageHistoryUpdatePos = dynamic_cast<QAction *>(children[tapeImageHistoryPos[slot]]);
            menu_icon             = getMediaIcon(QStringLiteral("tape"), MediaIcon::Image);
            if (fn.left(5) == "wp://")
                fi.setFile(fn.right(fn.length() - 5));
            else
                fi.setFile(fn);
            if (!fi.fileName().isEmpty() && (fn.left(5) == "wp://")) {
                menu_item_name = fi.fileName().isEmpty() ? tr("Reload previous image") : "🔒 " + fn.right(fn.length() - 5);
                imageHistoryUpdatePos->setIcon(getIconWithIndicator(menu_icon, pixmap_size, QIcon::Normal, WriteProtected));
            } else {
                menu_item_name = fi.fileName().isEmpty() ? tr("Reload previous image") : fn;
                imageHistoryUpdatePos->setIcon(menu_icon);
            }
            break;
        case ui::MediaType::Md:
            if (!mdMenus.contains(index))
                return;
            menu                  = mdMenus[index];
            children              = menu->children();
            imageHistoryUpdatePos = dynamic_cast<QAction *>(children[mdImageHistoryPos[slot]]);
            menu_icon             = getMediaIcon(QStringLiteral("md"), MediaIcon::Image);
            if (fn.left(5) == "wp://")
                fi.setFile(fn.right(fn.length() - 5));
            else
                fi.setFile(fn);
            if (!fi.fileName().isEmpty() && (fn.left(5) == "wp://")) {
                menu_item_name = fi.fileName().isEmpty() ? tr("Reload previous image") : "🔒 " + fn.right(fn.length() - 5);
                imageHistoryUpdatePos->setIcon(getIconWithIndicator(menu_icon, pixmap_size, QIcon::Normal, WriteProtected));
            } else {
                menu_item_name = fi.fileName().isEmpty() ? tr("Reload previous image") : fn;
                imageHistoryUpdatePos->setIcon(menu_icon);
            }
            break;
    }

#ifndef Q_OS_MACOS
    if ((slot >= 0) && (slot <= 9))
        imageHistoryUpdatePos->setText(menu_item_name.prepend("&%1 ").arg((slot == 9) ? 0 : (slot + 1)));
    else
#endif
        imageHistoryUpdatePos->setText(menu_item_name);

    if (fn.left(8) == "ioctl://")
        imageHistoryUpdatePos->setVisible(true);
    else
        imageHistoryUpdatePos->setVisible(!fn.isEmpty() && fi.exists());
}

void
MediaMenu::clearImageHistory()
{
    mhm.clearImageHistory();
    /* The USB flash drives keep their own recent list. */
    usb_flash_history_clear();
    pcmcia_cf_history_clear();
    /* A drive that was emptied keeps the set of images it went through, as after an eject; forget it with the history. */
    for (int k = 0; k < MEDIA_KIND_MAX; k++) {
        const auto kind = static_cast<media_kind_t>(k);
        for (int id = 0; id < media_drive_count(kind); id++) {
            if (currentPath(kind, id).isEmpty())
                media_reset_series(kind, id);
            updateStepActions(kind, id);
        }
    }
    ui_sb_update_panes();
}

void
MediaMenu::cdromUpdateMenu(int i)
{
    QString name = cdrom[i].image_path;
    QString name2;
    QIcon   menu_icon;

    if (!cdromMenus.contains(i))
        return;
    auto *menu   = cdromMenus[i];
    auto  childs = menu->children();

    const QString icon_name = opticalIconName(cdrom[i].type);

    auto *muteMenu = dynamic_cast<QAction *>(childs[cdromMutePos[i]]);
    muteMenu->setIcon((cdrom[i].sound_on == 0) ? getMediaIcon(icon_name, MediaIcon::Unmute)
                                               : QIcon(":/settings/qt/icons/cdrom_mute.ico"));
    muteMenu->setText((cdrom[i].sound_on == 0) ? tr("&Unmute") : tr("&Mute"));

    if (cdrom_is_nec_changer(&cdrom[i])) {
        bool anyDisc = false;
        for (int slot = 0; slot < NEC_CHANGER_SLOTS; slot++) {
            QMenu *slotMenu = cdromChangerSlotMenus[slot].value(i, nullptr);
            if (!slotMenu)
                continue;
            const QString path = QString::fromUtf8(cdrom[i].changer_images[slot]);
            const bool occupied = !path.isEmpty();
            const bool active = cdrom[i].changer_loaded && cdrom[i].changer_slot == slot;
            anyDisc |= occupied;

            // Display a short name; retain the full path in the tooltip.
            QString basename;
            if (path.startsWith(QStringLiteral("ioctl://"))) {
#ifdef Q_OS_WINDOWS
                basename = tr("Host CD/DVD Drive (%1)").arg(path.right(2));
#elif defined(Q_OS_MACOS)
                basename = tr("Host CD/DVD Drive (%1)").arg(hostDriveName(path));
#else
                basename = tr("Host CD/DVD Drive (%1)").arg(path.mid(8));
#endif
            } else {
                QString actual = path;
                if (actual.startsWith(QStringLiteral("hsf://")) ||
                    actual.startsWith(QStringLiteral("udf://")))
                    actual = actual.mid(6);
                basename = occupied ? QFileInfo(actual).fileName() : tr("(empty)");
            }
            const QString shortName = slotMenu->fontMetrics().elidedText(basename, Qt::ElideMiddle, 280);
            slotMenu->setTitle(tr("Slot %1: %2%3")
                                   .arg(slot + 1)
                                   .arg(shortName)
                                   .arg(active ? tr(" [active]") : QString()));
            slotMenu->setToolTip(occupied ? path : tr("No image in this slot"));
            slotMenu->setIcon(getMediaIcon(icon_name,
                                          occupied ? MediaIcon::Image : MediaIcon::Drive));
            if (QAction *ejectAction = cdromChangerEjectActions[slot].value(i, nullptr)) {
                ejectAction->setEnabled(occupied);
                ejectAction->setText(occupied ? tr("E&ject %1").arg(basename) : tr("E&ject"));
                ejectAction->setIcon(getIconWithIndicator(
                    getMediaIcon(icon_name, occupied ? MediaIcon::Image : MediaIcon::Drive),
                    pixmap_size, QIcon::Normal, Eject));
            }
        }
        menu->setIcon(submenuIcon(icon_name, !anyDisc));
        const int speed = cdrom_get_speed(cdrom[i].type);
        menu->setTitle(tr("&CD-ROM %1 (NEC MultiSpin %2X4)").arg(i + 1).arg(speed));
        menu->setToolTip(tr("CD-ROM %1 (ATAPI NEC MultiSpin %2X4)").arg(i + 1).arg(speed));
        return;
    }

    auto *ejectMenu = dynamic_cast<QAction *>(childs[cdromEjectPos[i]]);
    ejectMenu->setEnabled(!name.isEmpty());
    QString menu_item_name;
    if (name.left(8) == "ioctl://") {
#ifdef Q_OS_WINDOWS
        menu_item_name = tr("Host CD/DVD Drive (%1)").arg(name.right(2));
#elif defined(Q_OS_MACOS)
        menu_item_name = tr("Host CD/DVD Drive (%1)").arg(hostDriveName(name));
#else
        menu_item_name = tr("Host CD/DVD Drive (%1)").arg(name.right(name.length() - 8));
#endif
        name2     = menu_item_name;
        menu_icon = getMediaIcon(icon_name, MediaIcon::Host);
    } else {
        QString real_name = name;
        QString tag;
        if (real_name.left(6) == "hsf://") {
            real_name = real_name.mid(6);
            tag       = tr("[High Sierra] ");
        } else if (real_name.left(6) == "udf://") {
            real_name = real_name.mid(6);
            tag       = tr("[UDF] ");
        } else if (real_name.left(5) == "wp://") {
            real_name = real_name.mid(5);
            tag       = QStringLiteral("🔒 ");
        }
        QFileInfo fi(real_name);

        menu_item_name = name.isEmpty() ? QString() : (tag + fi.fileName());
        name2          = name.isEmpty() ? QString() : (tag + real_name);
        if (name.isEmpty())
            menu_icon = getMediaIcon(icon_name, MediaIcon::Drive);
        else
            menu_icon = getMediaIcon(icon_name, fi.isDir() ? MediaIcon::Folder : MediaIcon::Image);
    }
    ejectMenu->setIcon(getIconWithIndicator(menu_icon, pixmap_size, QIcon::Normal, Eject));
    ejectMenu->setText(name.isEmpty() ? tr("E&ject") : tr("E&ject %1").arg(menu_item_name));
    updateStepActions(MEDIA_CDROM, i);

    for (int slot = 0; slot < MAX_PREV_IMAGES; slot++)
        updateImageHistory(i, slot, ui::MediaType::Optical);

    QString busName = tr("Unknown Bus");
    switch (cdrom[i].bus_type) {
        default:
            break;
        case CDROM_BUS_ATAPI:
            busName = "ATAPI";
            break;
        case CDROM_BUS_SCSI:
            busName = "SCSI";
            break;
        case CDROM_BUS_MITSUMI:
            busName = "Mitsumi";
            break;
        case CDROM_BUS_PHILIPS:
            busName = "Philips/LMS";
            break;
        case CDROM_BUS_SONY:
            busName = "Sony";
            break;
        case CDROM_BUS_CM100:
            busName = "Philips CM-100/CM-153";
            break;
        case CDROM_BUS_HITACHI:
            busName = "Hitachi";
            break;
        case CDROM_BUS_MKE:
            busName = "Panasonic/MKE";
            break;
        case CDROM_BUS_LPT:
            busName = "LPT";
            break;
    }

    menu->setIcon(submenuIcon(icon_name, name.isEmpty()));
    menu->setTitle(tr("&CD-ROM %1 (%2): %3").arg(QString::number(i + 1), busName, name.isEmpty() ? tr("(empty)") : name2));
    menu->setToolTip(tr("CD-ROM %1 (%2): %3").arg(QString::number(i + 1), busName, name.isEmpty() ? tr("(empty)") : name2));
}

void
MediaMenu::rdiskNewImage(int i)
{
    NewFloppyDialog dialog(NewFloppyDialog::MediaType::RDisk, parentWidget, rdisk_drives[i].type);
    switch (dialog.exec()) {
        default:
            break;
        case QDialog::Accepted:
            QByteArray filename = dialog.fileName().toUtf8();
            rdisk_drives[i].medium_type = dialog.mediaTypeIndex();
            rdiskMount(i, filename, false);
            break;
    }
}

void
MediaMenu::rdiskSelectImage(int i, bool wp)
{
    const auto filename = QFileDialog::getOpenFileName(
        parentWidget,
        QString(),
        QString(),
        tr("All images") % util::DlgFilter(QStringList({ "im?", "rdi", "sdi", "zdi" }) + archive_extensions) %
        tr("Removable disk images") % util::DlgFilter({ "im?", "rdi", "sdi", "zdi" }) %
        tr("Archives") % util::DlgFilter(archive_extensions) %
        tr("All files") % util::DlgFilter({ "*" }, true));

    if (!filename.isEmpty())
        rdiskMount(i, filename, wp);
}

void
MediaMenu::rdiskMount(int i, const QString &filename, bool wp)
{
    media_status_t       status;
    const media_result_t result = media_mount(MEDIA_RDISK, i, filename.toUtf8().constData(), wp, &status);

    reportMount(result, status, folderMountError(FAT_IMAGE_FULL));
}

void
MediaMenu::rdiskEject(int i)
{
    media_eject(MEDIA_RDISK, i);
}

void
MediaMenu::rdiskReload(int index, int slot)
{
    const QString filename = mhm.getImageForSlot(index, slot, ui::MediaType::RDisk);
    rdiskMount(index, filename, rdisk_drives[index].read_only);
}

void
MediaMenu::moUpdateMenu(int i)
{
    QString   name      = mo_drives[i].image_path;
    QString   prev_name = mo_drives[i].prev_image_path;
    QFileInfo fi(mo_drives[i].image_path);
    if (!moMenus.contains(i))
        return;
    auto *menu   = moMenus[i];
    auto  childs = menu->children();

    auto *ejectMenu = dynamic_cast<QAction *>(childs[moEjectPos]);
    QIcon menu_icon;
    if (name.isEmpty())
        menu_icon = QIcon(":/settings/qt/icons/mo.ico");
    else {
        const QString real_name = (name.left(5) == "wp://") ? name.mid(5) : name;
        menu_icon = getMediaIcon(QStringLiteral("mo"), QFileInfo(real_name).isDir() ? MediaIcon::Folder : MediaIcon::Image);
    }
    ejectMenu->setIcon(getIconWithIndicator(menu_icon, pixmap_size, QIcon::Normal, Eject));
    ejectMenu->setEnabled(!name.isEmpty());
    ejectMenu->setText(name.isEmpty() ? tr("E&ject") : tr("E&ject %1").arg(fi.fileName()));

    QString busName = tr("Unknown Bus");
    switch (mo_drives[i].bus_type) {
        default:
            break;
        case MO_BUS_ATAPI:
            busName = "ATAPI";
            break;
        case MO_BUS_SCSI:
            busName = "SCSI";
            break;
    }

    menu->setIcon(submenuIcon(QStringLiteral("mo"), name.isEmpty()));
    menu->setTitle(tr("&MO %1 (%2): %3").arg(QString::number(i + 1), busName, name.isEmpty() ? tr("(empty)") : name));
    menu->setToolTip(tr("MO %1 (%2): %3").arg(QString::number(i + 1), busName, name.isEmpty() ? tr("(empty)") : name));

    for (int slot = 0; slot < MAX_PREV_IMAGES; slot++)
        updateImageHistory(i, slot, ui::MediaType::Mo);
}

void
MediaMenu::rdiskUpdateMenu(int i)
{
    const QString name      = rdisk_drives[i].image_path;
    const QString prev_name = rdisk_drives[i].prev_image_path;
    QFileInfo     fi(rdisk_drives[i].image_path);
    if (!rdiskMenus.contains(i))
        return;
    auto *menu   = rdiskMenus[i];
    auto  childs = menu->children();

    auto *ejectMenu = dynamic_cast<QAction *>(childs[rdiskEjectPos]);
    const QString icon_name = rdiskIconName(rdisk_drives[i].type);
    QIcon         menu_icon;
    if (name.isEmpty())
        menu_icon = getMediaIcon(icon_name, MediaIcon::Drive);
    else {
        const QString real_name = (name.left(5) == "wp://") ? name.mid(5) : name;
        menu_icon = getMediaIcon(icon_name, QFileInfo(real_name).isDir() ? MediaIcon::Folder : MediaIcon::Image);
    }
    ejectMenu->setIcon(getIconWithIndicator(menu_icon, pixmap_size, QIcon::Normal, Eject));
    ejectMenu->setEnabled(!name.isEmpty());
    ejectMenu->setText(name.isEmpty() ? tr("E&ject") : tr("E&ject %1").arg(fi.fileName()));

    QString busName = tr("Unknown Bus");
    switch (rdisk_drives[i].bus_type) {
        default:
            break;
        case RDISK_BUS_IDE:
            busName = "IDE";
            break;
        case RDISK_BUS_ATAPI:
            busName = "ATAPI";
            break;
        case RDISK_BUS_SCSI:
            busName = "SCSI";
            break;
        case RDISK_BUS_LPT:
            busName = "LPT";
            break;
    }

    menu->setIcon(submenuIcon(icon_name, name.isEmpty()));
    menu->setTitle(tr("&Removable disk %1 (%2): %3").arg(QString::number(i + 1), busName, name.isEmpty() ? tr("(empty)") : name));
    menu->setToolTip(tr("Removable disk %1 (%2): %3").arg(QString::number(i + 1), busName, name.isEmpty() ? tr("(empty)") : name));

    for (int slot = 0; slot < MAX_PREV_IMAGES; slot++)
        updateImageHistory(i, slot, ui::MediaType::RDisk);
}

void
MediaMenu::moNewImage(int i)
{
    NewFloppyDialog dialog(NewFloppyDialog::MediaType::Mo, parentWidget, mo_drives[i].type);
    switch (dialog.exec()) {
        default:
            break;
        case QDialog::Accepted:
            QByteArray filename = dialog.fileName().toUtf8();
            mo_drives[i].medium_type = dialog.mediaTypeIndex();
            moMount(i, filename, false);
            break;
    }
}

void
MediaMenu::moSelectImage(int i, bool wp)
{
    const auto filename = QFileDialog::getOpenFileName(
        parentWidget,
        QString(),
        getMediaOpenDirectory(),
        tr("MO images") % util::DlgFilter({ "im?", "mdi" }) % tr("Archives") % util::DlgFilter(archive_extensions) %
        tr("All files") % util::DlgFilter({ "*" }, true));

    if (!filename.isEmpty())
        moMount(i, filename, wp);
}

void
MediaMenu::moMount(int i, const QString &filename, bool wp)
{
    media_status_t       status;
    const media_result_t result = media_mount(MEDIA_MO, i, filename.toUtf8().constData(), wp, &status);

    reportMount(result, status, folderMountError(FAT_IMAGE_FULL));
}

void
MediaMenu::moEject(int i)
{
    media_eject(MEDIA_MO, i);
}

void
MediaMenu::moReload(int index, int slot)
{
    const QString filename = mhm.getImageForSlot(index, slot, ui::MediaType::Mo);
    moMount(index, filename, false);
}

void
MediaMenu::tapeNewImage(int i)
{
    NewFloppyDialog dialog(NewFloppyDialog::MediaType::Tape, parentWidget, tape_drives[i].type);
    switch (dialog.exec()) {
        default:
            break;
        case QDialog::Accepted:
            QByteArray filename = dialog.fileName().toUtf8();
            tape_drives[i].medium_type = dialog.mediaTypeIndex();
            tapeMount(i, filename, false);
            break;
    }
}

void
MediaMenu::tapeSelectImage(int i, bool wp)
{
    const auto filename = QFileDialog::getOpenFileName(
        parentWidget,
        QString(),
        getMediaOpenDirectory(),
        tr("Tape images") % util::DlgFilter({ "tap" }) % tr("All files") % util::DlgFilter({ "*" }, true));

    if (!filename.isEmpty())
        tapeMount(i, filename, wp);
}

void
MediaMenu::tapeMount(int i, const QString &filename, bool wp)
{
    media_mount(MEDIA_TAPE, i, filename.toUtf8().constData(), wp, nullptr);
}

void
MediaMenu::tapeEject(int i)
{
    media_eject(MEDIA_TAPE, i);
}

void
MediaMenu::tapeReload(int index, int slot)
{
    const QString filename = mhm.getImageForSlot(index, slot, ui::MediaType::Tape);
    tapeMount(index, filename, false);
}

void
MediaMenu::tapeUpdateMenu(int i)
{
    QString   name = tape_drives[i].image_path;
    QFileInfo fi(tape_drives[i].image_path);
    if (!tapeMenus.contains(i))
        return;
    auto *menu   = tapeMenus[i];
    auto  childs = menu->children();

    auto *ejectMenu = dynamic_cast<QAction *>(childs[tapeEjectPos]);
    ejectMenu->setEnabled(!name.isEmpty());
    ejectMenu->setText(name.isEmpty() ? tr("E&ject") : tr("E&ject %1").arg(fi.fileName()));

    QString busName = tr("Unknown Bus");
    switch (tape_drives[i].bus_type) {
        default:
            break;
        case TAPE_BUS_ATAPI:
            busName = "ATAPI";
            break;
        case TAPE_BUS_SCSI:
            busName = "SCSI";
            break;
        case TAPE_BUS_FDC:
            busName = "FDC";
            break;
        case TAPE_BUS_LPT:
            busName = "LPT";
            break;
    }

    menu->setIcon(submenuIcon(QStringLiteral("tape"), name.isEmpty()));
    menu->setTitle(tr("&Tape %1 (%2): %3").arg(QString::number(i + 1), busName, name.isEmpty() ? tr("(empty)") : name));
    menu->setToolTip(tr("Tape %1 (%2): %3").arg(QString::number(i + 1), busName, name.isEmpty() ? tr("(empty)") : name));

    for (int slot = 0; slot < MAX_PREV_IMAGES; slot++)
        updateImageHistory(i, slot, ui::MediaType::Tape);
}

void
MediaMenu::mdNewImage(int i)
{
    const QString filename = QFileDialog::getSaveFileName(parentWidget, tr("Create…"), getMediaOpenDirectory(),
                                                          tr("MD DATA images") % util::DlgFilter({ "img" }));

    if (filename.isEmpty())
        return;

    if (md_create_image(filename.toUtf8().constData()) != 0) {
        QMessageBox::critical(parentWidget, tr("Unable to create image"), filename);
        return;
    }

    mdMount(i, filename, false);
}

void
MediaMenu::mdSelectImage(int i, bool wp)
{
    const auto filename = QFileDialog::getOpenFileName(
        parentWidget,
        QString(),
        getMediaOpenDirectory(),
        tr("MD DATA images") % util::DlgFilter({ "img" }) % tr("All files") % util::DlgFilter({ "*" }, true));

    if (!filename.isEmpty())
        mdMount(i, filename, wp);
}

void
MediaMenu::mdMount(int i, const QString &filename, bool wp)
{
    media_mount(MEDIA_MD, i, filename.toUtf8().constData(), wp, nullptr);
}

void
MediaMenu::mdEject(int i)
{
    /* Without a device media_eject() does nothing, and the drive keeps showing its configured image. */
    media_eject(MEDIA_MD, i);
}

void
MediaMenu::mdReload(int index, int slot)
{
    const QString filename = mhm.getImageForSlot(index, slot, ui::MediaType::Md);
    mdMount(index, filename, false);
}

void
MediaMenu::mdUpdateMenu(int i)
{
    QString   name = md_drives[i].image_path;
    QFileInfo fi(md_drives[i].image_path);
    if (!mdMenus.contains(i))
        return;
    auto *menu   = mdMenus[i];
    auto  childs = menu->children();

    auto *ejectMenu = dynamic_cast<QAction *>(childs[mdEjectPos]);
    QIcon menu_icon = name.isEmpty() ? QIcon(":/settings/qt/icons/md.ico") : getMediaIcon(QStringLiteral("md"), MediaIcon::Image);
    ejectMenu->setIcon(getIconWithIndicator(menu_icon, pixmap_size, QIcon::Normal, Eject));
    ejectMenu->setEnabled(!name.isEmpty());
    ejectMenu->setText(name.isEmpty() ? tr("E&ject") : tr("E&ject %1").arg(fi.fileName()));

    menu->setIcon(submenuIcon(QStringLiteral("md"), name.isEmpty()));
    menu->setTitle(tr("&MD DATA %1 (%2): %3").arg(QString::number(i + 1), "SCSI", name.isEmpty() ? tr("(empty)") : name));
    menu->setToolTip(tr("MD DATA %1 (%2): %3").arg(QString::number(i + 1), "SCSI", name.isEmpty() ? tr("(empty)") : name));

    for (int slot = 0; slot < MAX_PREV_IMAGES; slot++)
        updateImageHistory(i, slot, ui::MediaType::Md);
}

void
MediaMenu::nicConnect(int i)
{
    network_connect(i, 1);
    ui_sb_update_icon_state(SB_NETWORK | i, 0);
    nicUpdateMenu(i);
    config_save();
}

void
MediaMenu::nicDisconnect(int i)
{
    network_connect(i, 0);
    ui_sb_update_icon_state(SB_NETWORK | i, 1);
    nicUpdateMenu(i);
    config_save();
}

void
MediaMenu::nicUpdateMenu(int i)
{
    if (!netMenus.contains(i))
        return;

    /* A PC network card (pcmcia.c): its socket's link and the card in it. */
    const bool pccard = (i >= NET_CARD_MAX);
    const int  socket = i - NET_CARD_MAX;

    QString netType;
    switch (net_cards_conf[i].net_type) {
        default:
            netType = tr("Null Driver");
            break;
        case NET_TYPE_SLIRP:
            netType = "SLiRP";
            break;
        case NET_TYPE_PCAP:
            netType = "PCAP";
            break;
        case NET_TYPE_VDE:
            netType = "VDE";
            break;
        case NET_TYPE_TAP:
            netType = "TAP";
            break;
        case NET_TYPE_NLSWITCH:
            netType = tr("Local Switch");
            break;
        case NET_TYPE_NRSWITCH:
            netType = tr("Remote Switch");
            break;
    }

    QString devName = pccard ? QString::fromUtf8(pcmcia_card_get_name(pcmcia_card_type[socket])) :
                               DeviceConfig::DeviceName(network_card_getdevice(net_cards_conf[i].device_num), network_card_get_internal_name(net_cards_conf[i].device_num), 1);

    auto *menu            = netMenus[i];
    auto  childs          = menu->children();
    auto *connectedAction = dynamic_cast<QAction *>(childs[netDisconnPos]);
    connectedAction->setChecked(network_is_connected(i));

    menu->setIcon(submenuIcon(QStringLiteral("network"), !network_is_connected(i)));
    if (pccard) {
        menu->setTitle(tr("PC Card &%1 (%2) %3").arg(QChar('A' + socket), netType, devName));
        menu->setToolTip(tr("PC Card %1 (%2) %3").arg(QChar('A' + socket), netType, devName));
    } else {
        menu->setTitle(tr("&NIC %1 (%2) %3").arg(QString::number(i + 1), netType, devName));
        menu->setToolTip(tr("NIC %1 (%2) %3").arg(QString::number(i + 1), netType, devName));
    }
}

void
MediaMenu::usbToggle(int slot)
{
    usb_slot_want(slot, !usb_slot_requested(slot));
    config_save();
}

static QString
usbSlotName(int slot, const device_t *dev)
{
    const char *own  = usb_slot_name(slot);
    QString     name = (own != nullptr) ? MediaMenu::tr(own) : DeviceConfig::DeviceName(dev, dev->internal_name, 0);

    if (usb_slot_is_hub(slot))
        name = MediaMenu::tr("%1 %2").arg(name).arg(slot + 1);
    return name;
}

void
MediaMenu::usbUpdateMenu(int slot)
{
    if (!usbMenus.contains(slot))
        return;

    const device_t *dev = usb_slot_device(slot);
    if (dev == nullptr)
        return;

    auto *menu            = usbMenus[slot];
    auto *connectedAction = menu->actions().value(0);
    if (connectedAction != nullptr)
        connectedAction->setChecked(usb_slot_requested(slot));

    const QString name = usbSlotName(slot, dev);
    menu->setIcon(QIcon(QStringLiteral(":/settings/qt/icons/%1.ico").arg(usb_slot_is_hub(slot) ? "usb_hub_4port" : usb_slot_internal_name(slot))));
    menu->setTitle(name);
    menu->setToolTip(name);
}

QString
MediaMenu::usbPortTitle(const usb_port_info_t &p)
{
    QString what;

    switch (p.state) {
        case USB_PORT_FLASH:
            what = QFileInfo(QString::fromUtf8(p.image)).fileName();
            if (p.wp)
                what = tr("%1 (write-protected)").arg(what);
            break;
        case USB_PORT_DEVICE:
            what = tr(p.name);
            break;
        case USB_PORT_OFF:
            what = tr("(not available)");
            break;
        default:
            what = tr("(empty)");
            break;
    }

    return tr("%1: %2").arg(usbPortName(p), what);
}

/* A port's number and where it is, so a card's ports can be told from the
   board's. */
QString
MediaMenu::usbPortName(const usb_port_info_t &p)
{
    QString where;

    switch (p.where) {
        case USB_PORT_ON_CARD:
            where = tr("PCI card");
            break;
        case USB_PORT_ON_HUB:
            where = tr("hub");
            break;
        default:
            where = tr("board");
            break;
    }

    return tr("USB port %1 (%2)").arg(QString::fromUtf8(p.label), where);
}

/* An empty port, or one with a flash drive, takes a new or existing image,
   or a recent one; a flash drive can be unplugged. A port with another
   device can unplug that device; it comes back from its own entry above. */
void
MediaMenu::usbPortUpdateMenu(int port)
{
    static usb_port_info_t ports[USB_PORTS_MAX];
    const int              n = usb_ports_get(ports, USB_PORTS_MAX);

    if (!usbPortMenus.contains(port))
        return;

    auto *menu = usbPortMenus[port];
    menu->clear();
    if (port >= n) {
        menu->setTitle(tr("USB port"));
        menu->addAction(tr("(not available)"))->setEnabled(false);
        return;
    }

    const usb_port_info_t &p     = ports[port];
    const QString          label = QString::fromUtf8(p.label);
    const QString          title = usbPortTitle(p);
    const QString          icon_name   = QStringLiteral("usb_flash");
    const QIcon            img_icon    = getMediaIcon(icon_name, MediaIcon::Image);
    const QIcon            folder_icon = getMediaIcon(icon_name, MediaIcon::Folder);

    menu->setTitle(title);
    menu->setToolTip(title);
    /* A port the chipset has switched off is hidden; the status bar timer
       shows it again if it is turned on. */
    menu->menuAction()->setVisible(p.state != USB_PORT_OFF);

    if (p.state == USB_PORT_OFF) {
        menu->addAction(tr("(not available)"))->setEnabled(false);
        return;
    }

    if (p.state == USB_PORT_DEVICE) {
        const int     slot = p.slot;
        const bool    hub  = (slot >= 0) && usb_slot_is_hub(slot);
        const QString name = tr(p.name);
        QAction      *a    = menu->addAction(tr("&Unplug %1").arg(name), [slot] {
            usb_slot_want(slot, 0);
            config_save();
        });
        a->setEnabled(slot >= 0);

        /* Every other working port is listed; one in use is grayed out with
           what is in it. The hub goes on root ports only. */
        auto *move = menu->addMenu(tr("&Move %1 to").arg(name));
        move->setEnabled(slot >= 0);
        for (int k = 0; (k < n) && (slot >= 0); k++) {
            const usb_port_info_t &q = ports[k];

            if ((k == port) || (q.state == USB_PORT_OFF) || (hub && (q.where == USB_PORT_ON_HUB)))
                continue;
            const QString to = QString::fromUtf8(q.label);
            auto         *t  = move->addAction((q.state == USB_PORT_EMPTY) ? usbPortName(q) : usbPortTitle(q), [slot, to] {
                usb_slot_move(slot, to.toUtf8().constData());
                config_save();
            });
            t->setEnabled((q.state == USB_PORT_EMPTY) && (!hub || !usb_hub_port_reserved(slot, q.label)));
        }
        return;
    }

    menu->addAction(getIconWithIndicator(img_icon, pixmap_size, QIcon::Normal, New), tr("&New USB flash drive…"), [this, label] { usbPortNewImage(label); });
    menu->addSeparator();
    menu->addAction(getIconWithIndicator(img_icon, pixmap_size, QIcon::Normal, Browse), tr("&Existing image…"), [this, label] { usbPortSelectImage(label, false); });
    menu->addAction(getIconWithIndicator(img_icon, pixmap_size, QIcon::Normal, WriteProtectedBrowse), tr("Existing image (&Write-protected)…"), [this, label] { usbPortSelectImage(label, true); });
    menu->addAction(getIconWithIndicator(folder_icon, pixmap_size, QIcon::Normal, Browse), tr("Mount &folder…"), [this, label] {
        const auto path = QFileDialog::getExistingDirectory(parentWidget, tr("Mount folder as a temporary removable disk"), getMediaOpenDirectory());
        if (!path.isEmpty())
            usbPortPlug(label, path, false);
    });
    menu->addSeparator();

    /* An empty port takes any of the machine's USB devices: one in another
       port moves here, one that was unplugged is plugged in here. The hub
       cannot go on a hub port. */
    if (p.state == USB_PORT_EMPTY) {
        bool any = false;

        for (int slot = 0; slot < USB_SLOTS; slot++) {
            const device_t *dev = usb_slot_device(slot);
            QString         now = tr("unplugged");

            if ((dev == nullptr) || (usb_slot_is_hub(slot) && (p.where == USB_PORT_ON_HUB)))
                continue;
            for (int k = 0; k < n; k++) {
                if ((ports[k].state == USB_PORT_DEVICE) && (ports[k].slot == slot))
                    now = tr("now in port %1").arg(QString::fromUtf8(ports[k].label));
            }
            auto *action = menu->addAction(tr("Plug in %1 (%2)").arg(usbSlotName(slot, dev), now), [slot, label] {
                usb_slot_move(slot, label.toUtf8().constData());
                config_save();
            });
            action->setEnabled(!usb_slot_is_hub(slot) || !usb_hub_port_reserved(slot, p.label));
            any = true;
        }
        if (any)
            menu->addSeparator();
    }

    for (int i = 0; i < MAX_PREV_IMAGES; i++) {
        char recent[MAX_IMAGE_PATH_LEN];

        if (!usb_flash_history_get(i, recent, sizeof(recent)))
            continue;
        const QString fn = QString::fromUtf8(recent);

        if (fn.isEmpty())
            continue;
        const QFileInfo fi(fn);
        auto           *a = menu->addAction(fi.isDir() ? folder_icon : img_icon, fi.fileName(), [this, label, fn] { usbPortPlug(label, fn, false); });
        a->setToolTip(fn);
        a->setCheckable(true);
        a->setChecked((p.state == USB_PORT_FLASH) && (fn == QString::fromUtf8(p.image)));
    }
    menu->addSeparator();

    if (p.state == USB_PORT_FLASH) {
        const QFileInfo fi(QString::fromUtf8(p.image));
        menu->addAction(getIconWithIndicator(fi.isDir() ? folder_icon : img_icon, pixmap_size, QIcon::Normal, Eject),
                        tr("&Unplug %1").arg(fi.fileName()),
                        [label] {
                            usb_port_flash_want(label.toUtf8().constData(), nullptr, 0);
                            config_save();
                        });
    } else
        menu->addAction(getIconWithIndicator(getMediaIcon(icon_name, MediaIcon::Drive), pixmap_size, QIcon::Normal, Eject), tr("&Unplug"))->setEnabled(false);
}

/* The image must be a disk image, a folder or an archive; it may already be in another port, and
   then it moves here. */
void
MediaMenu::usbPortPlug(const QString &label, const QString &fn, bool wp)
{
    QFileInfo        fi(fn);
    const QByteArray source = fn.toUtf8();

    if (fat_image_is_source(source.constData())) {
        int left_out = 0;
        int result   = usb_flash_prepare_folder(source.constData(), &left_out);
        if (result != FAT_IMAGE_OK) {
            QMessageBox::critical(parentWidget, tr("Unable to mount folder or archive"), folderMountError(result));
            return;
        }
        usb_port_flash_want(label.toUtf8().constData(), source.constData(), wp ? 1 : 0);
        config_save();
        if (left_out)
            QMessageBox::warning(parentWidget, tr("Warning"), folderLeftOutWarning(left_out, folderMountError(FAT_IMAGE_FULL)));
        return;
    }

    if (!fi.exists() || (fi.size() < 512)) {
        QMessageBox::warning(parentWidget, tr("USB flash drive"), tr("%1 is not a disk image.").arg(fn));
        return;
    }

    usb_port_flash_want(label.toUtf8().constData(), fn.toUtf8().constData(), wp ? 1 : 0);
    config_save();
}

void
MediaMenu::usbPortNewImage(const QString &label)
{
    NewFlashDialog dialog(parentWidget);

    if (dialog.exec() == QDialog::Accepted)
        usbPortPlug(label, dialog.fileName(), false);
}

void
MediaMenu::usbPortSelectImage(const QString &label, bool wp)
{
    const QString fn = QFileDialog::getOpenFileName(parentWidget, QString(), getMediaOpenDirectory(),
                                                    tr("Flash drive images") % util::DlgFilter({ "img", "ima", "bin", "raw" }) %
                                                    tr("Archives") % util::DlgFilter(archive_extensions) %
                                                    tr("All files") % util::DlgFilter({ "*" }, true));

    if (!fn.isEmpty())
        usbPortPlug(label, fn, wp);
}

QString
MediaMenu::getMediaOpenDirectory()
{
    static bool firstCall = true;
    QString     openDirectory;

    if (open_dir_usr_path > 0 && firstCall) {
        openDirectory = QString::fromUtf8(usr_path);
        firstCall     = false;
    }

    return openDirectory;
}
