/*
 * 86Box    A hypervisor and IBM PC system emulator that specializes in
 *          running old operating systems and software designed for IBM
 *          PC systems and compatibles from 1981 through fairly recent
 *          system designs based on the PCI bus.
 *
 *          This file is part of the 86Box distribution.
 *
 *          Floppy/CD-ROM devices configuration UI module.
 *
 * Authors: Joakim L. Gilje <jgilje@jgilje.net>
 *          Cacodemon345
 *
 *          Copyright 2021-2022 Cacodemon345
 *          Copyright 2021 Joakim L. Gilje
 */
#include <cstdint>
#include <algorithm>
#include <QSignalBlocker>
#include <QFormLayout>
#include <QLabel>
#include <QStringBuilder>

extern "C" {
#include <inttypes.h>
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <stdlib.h>
#include <wchar.h>
#define HAVE_STDARG_H
#include <86box/86box.h>
#include <86box/device.h>
#include <86box/machine.h>
#include <86box/timer.h>
#include <86box/fdd.h>
#include <86box/cdrom.h>
#include <86box/hdd.h>
#include <86box/scsi_device.h>
#include <86box/scsi_tape.h>
#include <86box/fdd_audio.h>
}

#include "qt_settings_completer.hpp"

#include "qt_settingsfloppycdrom.hpp"
#include "ui_qt_settingsfloppycdrom.h"

#include "qt_models_common.hpp"
#include "qt_harddrive_common.hpp"
#include "qt_drive_list.hpp"
#include "qt_drivetreeview.hpp"
#include "qt_settings_bus_tracking.hpp"
#include "qt_preferences.hpp"
#include "qt_defs.hpp"

uint64_t               ifa[FDD_NUM] = { 0 };
int                    inc[CDROM_NUM] = { 0 };

/** @brief The type of a floppy drive, on column 0. */
static const int DataFloppyType = Qt::UserRole + 2;
/** @brief Whether a floppy drive has turbo timings, on column 0. */
static const int DataFloppyTurbo = Qt::UserRole + 3;
/** @brief Whether a floppy drive checks the BPB, on column 0. */
static const int DataFloppyCheckBpb = Qt::UserRole + 4;

/** @brief The type of an optical drive, an index in cdrom_drive_types[], on column 0. */
static const int DataCDROMType = Qt::UserRole + 2;

void
SettingsFloppyCDROM::setFloppyType(QAbstractItemModel *model, const QModelIndex &idx, int type)
{
    QIcon icon;
    if (type == 0)
        icon = floppy_disabled_icon;
    else if (fdd_type_is_525(type))
        icon = floppy_525_icon;
    else
        icon = floppy_35_icon;

    model->setData(idx.siblingAtColumn(1), QObject::tr(fdd_getname(type)));
    model->setData(idx.siblingAtColumn(0), type, DataFloppyType);
    model->setData(idx.siblingAtColumn(0), icon, Qt::DecorationRole);
}

/**
 * @brief Adds the row of a floppy drive; regroup() places it.
 *
 * Its bus is the FDC and its channel the drive line, which is its slot.
 */
QModelIndex
SettingsFloppyCDROM::addFloppy(int slot, int type, bool turbo, bool checkBpb)
{
    auto      *model = ui->treeViewFloppy->model();
    const auto idx   = ui->treeViewFloppy->addDrive(slot);

    model->setData(idx, Harddrives::channelName(TAPE_BUS_FDC, slot));
    model->setData(idx, TAPE_BUS_FDC, DriveTreeView::DataBus);
    model->setData(idx, slot, DriveTreeView::DataChannel);
    setFloppyType(model, idx, type);
    model->setData(idx, turbo, DataFloppyTurbo);
    model->setData(idx, checkBpb, DataFloppyCheckBpb);

    return idx;
}

/* What the bus tracking counts: on bus LPT only the port. */
static int
cdromTrackChannel(int bus, int channel)
{
    return (bus == CDROM_BUS_LPT) ? (channel & 3) : channel;
}

static uint8_t
cdromListChannel(const cdrom_t *drv)
{
    return (drv->bus_type == CDROM_BUS_LPT) ? (uint8_t) (drv->res | (drv->lpt_bridge << 2)) : drv->res;
}

void
SettingsFloppyCDROM::setCDROMBus(QAbstractItemModel *model, const QModelIndex &idx, uint8_t bus, uint32_t type, uint8_t channel)
{
    QIcon icon;

    switch (bus) {
        case CDROM_BUS_DISABLED:
            icon = cdrom_disabled_icon;
            break;
        case CDROM_BUS_ATAPI:
        case CDROM_BUS_SCSI:
        case CDROM_BUS_MITSUMI:
        case CDROM_BUS_PHILIPS:
        case CDROM_BUS_SONY:
        case CDROM_BUS_CM100:
        case CDROM_BUS_HITACHI:
        case CDROM_BUS_MKE:
        case CDROM_BUS_LPT:
            if (cdrom_is_bd(type))
                icon = bdrom_icon;
            else if (cdrom_is_hd_dvd(type))
                icon = hd_dvdrom_icon;
            else if (cdrom_is_dvdram(type))
                icon = dvdram_icon;
            else if (cdrom_is_dvd(type))
                icon = dvdrom_icon;
            else if (cdrom_is_pd(type))
                icon = pd_icon;
            else if (cdrom_is_cdrw(type))
                icon = cdrw_icon;
            else if (cdrom_is_cdr(type))
                icon = cdr_icon;
            else
                icon = cdrom_icon;
            break;
    }

    /* The controller, or the bridge on bus LPT, is named on the group row. */
    auto i = idx.siblingAtColumn(0);
    model->setData(i, Harddrives::channelName(bus, channel));
    model->setData(i, bus, Qt::UserRole);
    model->setData(i, channel, Qt::UserRole + 1);
    model->setData(i, icon, Qt::DecorationRole);
}

/** @brief Keeps the CD read speed picked for a drive; on column 1, with the other speeds. */
static void
setCDROMSpeed(QAbstractItemModel *model, const QModelIndex &idx, uint8_t speed)
{
    if (!speed)
        speed = 8;
    model->setData(idx.siblingAtColumn(1), speed, Qt::UserRole);
}

/**
 * @brief The media families a drive takes, each by the most it does with them.
 *
 * A drive reads the families below its top one, so a lower family is only
 * named for the media it writes: "CD-RW, DVD-ROM", but "DVD-ROM".
 */
static QString
cdromMedia(int type)
{
    const bool  hdDvd = cdrom_is_hd_dvd(type);
    const bool  bd    = cdrom_is_bd(type);
    const bool  dvd   = cdrom_is_dvd(type);
    QStringList media;
    if (cdrom_is_cdrw(type))
        media << QStringLiteral("CD-RW");
    else if (cdrom_is_cdr(type))
        media << QStringLiteral("CD-R");
    else if (!dvd && !hdDvd && !bd)
        media << QStringLiteral("CD-ROM");
    if (cdrom_is_pd(type))
        media << QStringLiteral("PD");
    if (cdrom_is_dvdram(type))
        media << QStringLiteral("DVD-RAM");
    else if (dvd && !hdDvd && !bd)
        media << QStringLiteral("DVD-ROM");
    if (hdDvd)
        media << QStringLiteral("HD DVD-ROM");
    if (bd)
        media << QStringLiteral("BD-ROM");
    return media.join(QStringLiteral(", "));
}

/** @brief Speeds the tooltip has no figure for: one not known, and the unlimited one. */
static const int SpeedUnknown   = 0;
static const int SpeedUnlimited = -1;

/**
 * @brief The speed a drive reads a medium at.
 *
 * @param fixed    The drive's speed; -1 if the user picks it, 0 if unknown.
 * @param selected The speed picked; above max is unlimited.
 * @return The speed, SpeedUnknown or SpeedUnlimited.
 */
static int
driveSpeed(int fixed, int selected, int max)
{
    if (fixed > 0)
        return fixed;
    if (fixed == 0)
        return SpeedUnknown;
    return (selected > max) ? SpeedUnlimited : selected;
}

/**
 * @brief A medium's speeds for the tooltip: the read speed alone, one speed
 *        for both if the drive writes as fast as it reads, else both apart.
 *
 * @param read   The read speed, from driveSpeed().
 * @param writes Whether the drive writes the medium.
 * @param write  The write speed, or SpeedUnknown.
 */
static QString
mediumSpeeds(int read, bool writes, int write = SpeedUnknown)
{
    if (writes && (write == read)) {
        if (read == SpeedUnlimited)
            return SettingsFloppyCDROM::tr("unlimited read/write");
        if (read == SpeedUnknown)
            return SettingsFloppyCDROM::tr("read/write");
        return SettingsFloppyCDROM::tr("%1x read/write").arg(read);
    }

    QString text;
    if (read == SpeedUnlimited)
        text = SettingsFloppyCDROM::tr("unlimited read");
    else if (read == SpeedUnknown)
        text = SettingsFloppyCDROM::tr("read");
    else
        text = SettingsFloppyCDROM::tr("%1x read").arg(read);
    if (writes)
        text += QStringLiteral(", ") %
                ((write > 0) ? SettingsFloppyCDROM::tr("%1x write").arg(write) : SettingsFloppyCDROM::tr("write"));
    return text;
}

/* The NEC MultiSpin mechanism has a fixed maximum rating, but its emulated
 * transfer speed can be limited in Settings just like a generic CD drive.
 */
static bool
isNecMultiSpinType(int type)
{
    const char *name = cdrom_get_internal_name(type);
    return !strcmp(name, "nec_251") || !strcmp(name, "nec_4300a");
}

/** @brief An optical drive's tooltip: its model, then its speeds by medium. */
static QString
cdromToolTip(const QModelIndex &idx)
{
    const auto speeds  = idx.siblingAtColumn(1);
    const int  type    = idx.data(DataCDROMType).toInt();
    QStringList lines;

    char name[512];
    cdrom_get_name(type, name);
    lines << SettingsFloppyCDROM::tr("Model: %1").arg(QObject::tr(name));

    const auto   &drive   = cdrom_drive_types[type];
    /* The speed of a medium, by the field the user picks it in if the drive says -1. */
    const auto    cd      = [&](int fixed) {
        return driveSpeed(isNecMultiSpinType(type) ? -1 : fixed,
                          speeds.data(Qt::UserRole).toInt(),
                          isNecMultiSpinType(type) ? cdrom_get_speed(type) : 72);
    };
    const auto    dvd     = [&](int fixed) { return driveSpeed(fixed, speeds.data(Qt::UserRole + 2).toInt(), 16); };
    const auto    hd      = [&](int fixed) { return driveSpeed(fixed, speeds.data(Qt::UserRole + 3).toInt(), 2); };
    const auto    wr      = [](int fixed) { return (fixed > 0) ? fixed : SpeedUnknown; };
    const auto   &pressed = drive.media[CDROM_MEDIA_CD_ROM];
    const auto   &cdr     = drive.media[CDROM_MEDIA_CD_R];
    const auto   &cdrw    = drive.media[CDROM_MEDIA_CD_RW];

    /* One CD line while CD-R and CD-RW go as fast as each other, else one for each. */
    if ((cdr.read == pressed.read) && (cdrw.read == pressed.read) && (!cdr.write || !cdrw.write || (cdr.write == cdrw.write)))
        lines << QStringLiteral("CD: ") %
                 mediumSpeeds(cd(pressed.read), cdr.write || cdrw.write, wr(cdr.write ? cdr.write : cdrw.write));
    else {
        lines << QStringLiteral("CD: ") % mediumSpeeds(cd(pressed.read), false);
        if (cdr.read || cdr.write)
            lines << QStringLiteral("CD-R: ") % mediumSpeeds(cd(cdr.read), cdr.write, wr(cdr.write));
        if (cdrw.read || cdrw.write)
            lines << QStringLiteral("CD-RW: ") % mediumSpeeds(cd(cdrw.read), cdrw.write, wr(cdrw.write));
    }

    if (cdrom_is_dvd(type))
        lines << QStringLiteral("DVD: ") % mediumSpeeds(dvd(drive.media[CDROM_MEDIA_DVD_ROM].read), false);
    if (cdrom_is_dvdram(type)) {
        const auto &dvdram = drive.media[CDROM_MEDIA_DVD_RAM];
        lines << QStringLiteral("DVD-RAM: ") %
                 mediumSpeeds(dvd(dvdram.read), true, (dvdram.write == -1) ? dvd(dvdram.write) : wr(dvdram.write));
    }

    if (cdrom_is_hd_dvd(type))
        lines << QStringLiteral("HD DVD: ") % mediumSpeeds(hd(drive.media[CDROM_MEDIA_HDDVD_ROM].read), false);
    if (cdrom_is_bd(type))
        lines << QStringLiteral("BD: ") % mediumSpeeds(hd(drive.media[CDROM_MEDIA_BD_ROM].read), false);
    if (cdrom_is_pd(type)) {
        const auto &pd = drive.media[CDROM_MEDIA_PD];
        lines << QStringLiteral("PD: ") % mediumSpeeds(wr(pd.read), true, wr(pd.write));
    }
    return lines.join(QLatin1Char('\n'));
}

static QString
CDROMName(int type)
{
    char temp[512];
    cdrom_get_name(type, temp);
    QString name = QObject::tr((const char *) temp);
    int cd   = cdrom_get_speed(type);
    int cdr  = cdrom_is_cdr(type);
    int cdrw = cdrom_is_cdrw(type);
    int dvd  = cdrom_get_dvd_speed(type);
    QStringList parts;
    if (cd > 0 && cd != -1)
        parts << QString((dvd != 0) ? "%1x CD" : "%1x").arg(cd);

    if (cdrw)
        parts << QString("CD-RW");
    else if (cdr)
        parts << QString("CD-R");

    if (dvd > 0 && dvd != -1)
        parts << QString("%1x DVD").arg(dvd);
    else if (dvd == -1)
        parts << QString("DVD");

    const int hddvd = cdrom_drive_types[type].media[CDROM_MEDIA_HDDVD_ROM].read;
    const int bd    = cdrom_drive_types[type].media[CDROM_MEDIA_BD_ROM].read;
    if (hddvd > 0)
        parts << QString("%1x HD").arg(hddvd);
    else if (hddvd == -1)
        parts << QString("HD");
    if (bd > 0)
        parts << QString("%1x BD").arg(bd);
    else if (bd == -1)
        parts << QString("BD");
    if (!parts.isEmpty())
        name += " (" + parts.join("/") + ")";
    return name;
}

static bool
cdromTypeFits(int bus, int type)
{
    const int supported = cdrom_drive_types[type].bus_type;
    if (bus == CDROM_BUS_DISABLED)
        return false;
    if (bus == CDROM_BUS_LPT)
        bus = CDROM_BUS_ATAPI;
    return supported == bus || (supported == BUS_TYPE_BOTH && (bus == CDROM_BUS_ATAPI || bus == CDROM_BUS_SCSI));
}

/* Sort the displayed CD-ROM models without reordering cdrom_drive_types[]:
 * its original indices are persisted as the selected model's user data. */
static QVector<QPair<QString, int>>
sortedCDROMTypes(int bus)
{
    QVector<QPair<QString, int>> entries;
    for (int i = 0; cdrom_drive_types[i].bus_type != BUS_TYPE_NONE; ++i)
        if (cdromTypeFits(bus, i))
            entries.append({ CDROMName(i), i });

    std::stable_sort(entries.begin(), entries.end(), [](const auto &a, const auto &b) {
        return Models::NameLess(a.first, b.first);
    });
    return entries;
}

static void
setCDROMType(QAbstractItemModel *model, const QModelIndex &idx, int type)
{
    const uint32_t bus = idx.siblingAtColumn(0).data(Qt::UserRole).toUInt();
    auto           i   = idx.siblingAtColumn(1);
    if (bus == CDROM_BUS_DISABLED)
        model->setData(i, QCoreApplication::translate("", "None"));
    else
        model->setData(i, cdromMedia(type));
    model->setData(idx.siblingAtColumn(0), type, DataCDROMType);
}

SettingsFloppyCDROM::SettingsFloppyCDROM(QWidget *parent)
    : QWidget(parent)
    , ui(new Ui::SettingsFloppyCDROM)
{
    ui->setupUi(this);
    Harddrives::widenPopup(ui->comboBoxChannel);

    scFloppyType                    = new SettingsCompleter(ui->comboBoxFloppyType, nullptr);
    scCDROMType                     = new SettingsCompleter(ui->comboBoxCDROMType, nullptr);
    connect(ui->comboBoxCDROMType, qOverload<int>(&QComboBox::currentIndexChanged), this,
            &SettingsFloppyCDROM::changeCDROMType);
    connect(ui->comboBoxCDROMType, &QComboBox::currentTextChanged,
            ui->comboBoxCDROMType, &QComboBox::setToolTip);

    floppy_disabled_icon = QIcon(":/settings/qt/icons/floppy_disabled.ico");
    floppy_525_icon      = QIcon(":/settings/qt/icons/floppy_525.ico");
    floppy_35_icon       = QIcon(":/settings/qt/icons/floppy_35.ico");

    auto *model = ui->comboBoxFloppyType->model();
    int   i     = 1;
    {
        Models::Batch floppyTypeRows(model);
        while (true) {
            QString name = tr(fdd_getname(i));
            if (name.isEmpty())
                break;

            floppyTypeRows.add(name, i);
            scFloppyType->addDevice(nullptr, name);
            ++i;
        }
    }

    model = new QStandardItemModel(0, 2, this);
    ui->treeViewFloppy->setModel(model);
    model->setHeaderData(0, Qt::Horizontal, tr("Channel"));
    model->setHeaderData(1, Qt::Horizontal, tr("Type"));

    /* Floppy drives category: a row for each drive, by its slot in drives[]. */
    for (int i = 0; i < FDD_NUM; i++) {
        int type = fdd_get_type(&drives[i]);
        if (type != 0)
            addFloppy(i, type, fdd_get_turbo(&drives[i]) > 0, fdd_get_check_bpb(&drives[i]) > 0);

#ifndef DISABLE_FDD_AUDIO
        ifa[i] = fdd_get_audio_profile(&drives[i]);
#else
        ifa[i] = 0;
#endif
        Harddrives::busTrackClass->device_track(fdd_get_type(&drives[i]) ? 1 : 0, DEV_FDD, TAPE_BUS_FDC, i);
    }

    for (int i = 0; i < model->columnCount(); i++)
        ui->treeViewFloppy->resizeColumnToContents(i);

    connect(ui->treeViewFloppy, &DriveTreeView::currentDriveChanged,
            this, &SettingsFloppyCDROM::onFloppyRowChanged);

#ifndef DISABLE_FDD_AUDIO
    ui->comboBoxFloppyAudio->setVisible(true);
    int profile_count = fdd_audio_get_profile_count();
    if (!profile_count) {
        /* If no profiles found, add "None" and disable the combobox */
        ui->comboBoxFloppyAudio->addItem(tr("None"), 0);
        ui->comboBoxFloppyAudio->setEnabled(false);
    } else
        for (int i = 0; i < profile_count; i++) {
            const char *name = fdd_audio_get_profile_name(i);
                ui->comboBoxFloppyAudio->addItem(tr(name), i);
        }
    ui->comboBoxFloppyAudio->setSizeAdjustPolicy(QComboBox::AdjustToContents);
#else
    ui->comboBoxFloppyAudio->setEnabled(false);
    ui->comboBoxFloppyAudio->setVisible(false);
#endif

    floppyList = new Harddrives::DriveList(ui->treeViewFloppy, ui->floppyControls, tr("Add a new floppy drive"),
        DEV_FDD, FDD_NUM, nullptr, [this](QComboBox &types, int) {
        auto *source = ui->comboBoxFloppyType;
        for (int i = 0; i < source->count(); ++i)
            types.addItem(source->itemText(i), source->itemData(i));
        const int standard = types.findData(fdd_get_from_internal_name((char *) "35_2hd"));
        if (standard >= 0)
            types.setCurrentIndex(standard);
    }, [this](const QModelIndex &idx, int, int channel, int type) {
        /* A new drive starts with the default options. */
        auto *model = ui->treeViewFloppy->model();
        model->setData(idx, Harddrives::channelName(TAPE_BUS_FDC, channel));
        model->setData(idx, TAPE_BUS_FDC, DriveTreeView::DataBus);
        model->setData(idx, channel, DriveTreeView::DataChannel);
        setFloppyType(model, idx, type);
        model->setData(idx, false, DataFloppyTurbo);
        model->setData(idx, true, DataFloppyCheckBpb);
        ifa[channel] = 0;
    });
    floppyList->snapshot = [](int slot) { return [slot, value = ifa[slot]] { ifa[slot] = value; }; };
    floppyList->changed = [this] { emit floppyChannelChanged(); };

    cdrom_disabled_icon = QIcon(":/settings/qt/icons/cdrom_disabled.ico");
    cdrom_icon          = QIcon(":/settings/qt/icons/cdrom.ico");
    cdr_icon            = QIcon(":/settings/qt/icons/cdr.ico");
    cdrw_icon           = QIcon(":/settings/qt/icons/cdrw.ico");
    dvdrom_icon         = QIcon(":/settings/qt/icons/dvdrom.ico");
    dvdram_icon         = QIcon(":/settings/qt/icons/dvdram.ico");
    pd_icon             = QIcon(":/settings/qt/icons/pd.ico");
    hd_dvdrom_icon      = QIcon(":/settings/qt/icons/hd_dvdrom.ico");
    bdrom_icon          = QIcon(":/settings/qt/icons/bdrom.ico");

    Harddrives::populateCDROMBuses(ui->comboBoxBus->model());

    model = new QStandardItemModel(0, 2, this);
    ui->treeViewCDROM->setModel(model);
    ui->treeViewCDROM->setRowToolTip(cdromToolTip);
    model->setHeaderData(0, Qt::Horizontal, tr("Channel"));
    model->setHeaderData(1, Qt::Horizontal, tr("Media"));
    /* A row for each drive, by its slot in cdrom[]. */
    for (int i = 0; i < CDROM_NUM; i++) {
        inc[i] = cdrom[i].no_check;
        if (cdrom[i].bus_type == CDROM_BUS_DISABLED)
            continue;
        auto idx  = ui->treeViewCDROM->addDrive(i);
        int  type = cdrom_get_type(i);
        setCDROMBus(model, idx, cdrom[i].bus_type, type, cdromListChannel(&cdrom[i]));
        setCDROMType(model, idx, type);
        int speed = cdrom_get_speed(type);
        if (isNecMultiSpinType(type))
            setCDROMSpeed(model, idx.siblingAtColumn(1),
                          qBound(1, (int) cdrom[i].speed, speed));
        else if (speed == -1)
            setCDROMSpeed(model, idx.siblingAtColumn(1), cdrom[i].speed);
        else
            setCDROMSpeed(model, idx.siblingAtColumn(1), speed);
        model->setData(idx.siblingAtColumn(1), cdrom[i].dvd_speed, Qt::UserRole + 2);
        model->setData(idx.siblingAtColumn(1), cdrom[i].hd_speed, Qt::UserRole + 3);
        model->setData(idx.siblingAtColumn(1), cdrom[i].restricted_capacity, Qt::UserRole + 4);
        if (cdrom[i].bus_type == CDROM_BUS_HITACHI)
            Harddrives::busTrackClass->device_track(1, DEV_CDROM, cdrom[i].bus_type, cdrom[i].hitachi_channel);
        else if (cdrom[i].bus_type == CDROM_BUS_MKE)
            Harddrives::busTrackClass->device_track(1, DEV_CDROM, cdrom[i].bus_type, cdrom[i].mke_channel);
        else if (cdrom[i].bus_type == CDROM_BUS_ATAPI)
            Harddrives::busTrackClass->device_track(1, DEV_CDROM, cdrom[i].bus_type, cdrom[i].ide_channel);
        else if (cdrom[i].bus_type == CDROM_BUS_SCSI)
            Harddrives::busTrackClass->device_track(1, DEV_CDROM, cdrom[i].bus_type, cdrom[i].scsi_device_id);
        else if ((cdrom[i].bus_type == CDROM_BUS_MITSUMI) || (cdrom[i].bus_type == CDROM_BUS_PHILIPS) || (cdrom[i].bus_type == CDROM_BUS_CM100) || (cdrom[i].bus_type == CDROM_BUS_SONY))
            Harddrives::busTrackClass->device_track(1, DEV_CDROM, cdrom[i].bus_type, 0);
        else if (cdrom[i].bus_type == CDROM_BUS_LPT)
            Harddrives::busTrackClass->device_track(1, DEV_CDROM, cdrom[i].bus_type, cdrom[i].res);
    }
    for (int i = 0; i < model->columnCount(); i++)
        ui->treeViewCDROM->resizeColumnToContents(i);

    connect(ui->treeViewCDROM, &DriveTreeView::currentDriveChanged,
            this, &SettingsFloppyCDROM::onCDROMRowChanged);
    connect(ui->checkBoxUnlimitedCapacity, &QCheckBox::clicked, this, [this](bool unlimited) {
        const auto idx = ui->treeViewCDROM->currentDrive();
        if (idx.isValid())
            ui->treeViewCDROM->model()->setData(idx.siblingAtColumn(1), !unlimited, Qt::UserRole + 4);
    });
    connect(ui->checkBoxErrorCheck, &QCheckBox::clicked, this, [this](bool checked) {
        const auto idx = ui->treeViewCDROM->currentDrive();
        if (idx.isValid())
            inc[idx.data(DriveTreeView::DataSlot).toInt()] = !checked;
    });
    auto *optical = new Harddrives::DriveList(ui->treeViewCDROM, ui->cdControls, tr("Add a new CD-ROM drive"),
        DEV_CDROM, CDROM_NUM, ui->comboBoxBus, [](QComboBox &types, int bus) {
        for (const auto &entry : sortedCDROMTypes(bus))
            types.addItem(entry.first, entry.second);
    }, [this](const QModelIndex &idx, int bus, int channel, int type) {
        auto *model = ui->treeViewCDROM->model();
        setCDROMBus(model, idx, bus, type, channel);
        setCDROMType(model, idx, type);
        const int speed = cdrom_get_speed(type);
        setCDROMSpeed(model, idx, speed > 0 ? speed : 8);
        model->setData(idx.siblingAtColumn(1), qMax(1, (int) cdrom_get_dvd_speed(type)), Qt::UserRole + 2);
        model->setData(idx.siblingAtColumn(1), qMax(1, (int) cdrom_get_hd_speed(type)), Qt::UserRole + 3);
        /* A new drive starts with the default options. */
        model->setData(idx.siblingAtColumn(1), 1, Qt::UserRole + 4);
        inc[idx.data(DriveTreeView::DataSlot).toInt()] = 0;
    });
    optical->snapshot = [](int slot) { return [slot, value = inc[slot]] { inc[slot] = value; }; };
    optical->changed = [this] { emit cdromChannelChanged(); };
    onCurrentMachineChanged(machine);
}

SettingsFloppyCDROM::~SettingsFloppyCDROM()
{
    delete scCDROMType;
    delete scFloppyType;

    delete ui;
}

void
SettingsFloppyCDROM::onCurrentMachineChanged(int machineId)
{
    const auto init = machines[machineId].init;
    auto layout = FloppyLayout::Configurable;
    if (init == machine_ibm5140_init)
        layout = FloppyLayout::Convertible;
    else if (init == machine_at_tandy_vis_init)
        layout = FloppyLayout::NoDrives;

    if (layout != floppyLayout) {
        const bool configurable = layout == FloppyLayout::Configurable;
        const bool noDrives     = layout == FloppyLayout::NoDrives;
        const bool hadNoDrives  = floppyLayout == FloppyLayout::NoDrives;
        auto      *view         = ui->treeViewFloppy;
        auto      *model        = view->model();

        /* Keep the drives set up by hand for when they can be again. */
        if (floppyLayout == FloppyLayout::Configurable) {
            pendingFloppies.clear();
            for (const auto &idx : view->drives()) {
                const int slot = idx.data(DriveTreeView::DataSlot).toInt();
                pendingFloppies.append({ slot, idx.data(DataFloppyType).toInt(), idx.data(DataFloppyTurbo).toBool(),
                                         idx.data(DataFloppyCheckBpb).toBool(), ifa[slot] });
            }
        }

        QVector<FloppySettings> next;
        if (configurable)
            next = pendingFloppies;
        else if (!noDrives) {
            /* Two fixed 3.5" double density drives, with the options kept. */
            const int fixedType = fdd_get_from_internal_name((char *) "35_2dd");
            for (int slot = 0; slot < 2; slot++) {
                FloppySettings drive = { slot, fixedType, false, true, 0 };
                for (const auto &pending : pendingFloppies) {
                    if (pending.slot == slot) {
                        drive.checkBpb = pending.checkBpb;
                        if (pending.type == fixedType)
                            drive.audioProfile = pending.audioProfile;
                    }
                }
                next.append(drive);
            }
        }

        {
            const QSignalBlocker selectionSignals(view);
            for (const auto &idx : view->drives())
                Harddrives::busTrackClass->device_track(0, DEV_FDD, TAPE_BUS_FDC, idx.data(DriveTreeView::DataSlot).toInt());
            model->removeRows(0, model->rowCount());
            for (int i = 0; i < FDD_NUM; i++)
                ifa[i] = 0;
            for (const auto &drive : next) {
                addFloppy(drive.slot, drive.type, drive.turbo, drive.checkBpb);
                ifa[drive.slot] = drive.audioProfile;
                Harddrives::busTrackClass->device_track(1, DEV_FDD, TAPE_BUS_FDC, drive.slot);
            }
            view->regroup();
            const auto all = view->drives();
            view->setCurrentDrive(all.isEmpty() ? QModelIndex() : all.first());
        }

        floppyList->refresh(configurable);
        if (configurable)
            pendingFloppies.clear();

        ui->comboBoxFloppyType->setEnabled(configurable);
        ui->checkBoxTurboTimings->setEnabled(configurable);
        if (noDrives != hadNoDrives) {
            auto *tabs = ui->tabWidgetFloppyCDROM;
#if QT_VERSION >= QT_VERSION_CHECK(5, 15, 0)
            tabs->setTabVisible(tabs->indexOf(ui->tabFloppy), !noDrives);
#else
            if (noDrives)
                tabs->removeTab(tabs->indexOf(ui->tabFloppy));
            else
                tabs->insertTab(0, ui->tabFloppy, QIcon(":/settings/qt/icons/floppy_tab.ico"), tr("Floppy drives"));
#endif
        }
        floppyLayout = layout;
        emit floppyChannelChanged();
    }
    /* The rows were rebuilt without signals: bring the form and the
       Properties and Remove buttons up to date. */
    ui->treeViewFloppy->refreshCurrent();
}

int
SettingsFloppyCDROM::changed()
{
    int has_changed  = 0;
    int soft_changed = 0;

    /* Each slot against its drive, wherever the drive is shown. */
    for (int i = 0; i < FDD_NUM; i++) {
        const auto idx = ui->treeViewFloppy->driveInSlot(i);
        has_changed |= (fdd_get_type(&drives[i]) != (idx.isValid() ? idx.data(DataFloppyType).toInt() : 0));
        if (!idx.isValid())
            continue;
        has_changed  |= (fdd_get_turbo(&drives[i])         != (idx.data(DataFloppyTurbo).toBool() ? 1 : 0));
        has_changed  |= (fdd_get_check_bpb(&drives[i])     != (idx.data(DataFloppyCheckBpb).toBool() ? 1 : 0));
#ifndef DISABLE_FDD_AUDIO
        has_changed  |= (fdd_get_audio_profile(&drives[i]) != (int) (uint32_t) ifa[i]);
#endif
    }

    /* Removable devices category */
    for (int i = 0; i < CDROM_NUM; i++) {
        const auto idx = ui->treeViewCDROM->driveInSlot(i);
        soft_changed |= (cdrom[i].no_check != inc[i]);
        if (!idx.isValid()) {
            has_changed |= (cdrom[i].bus_type != CDROM_BUS_DISABLED);
            continue;
        }
        has_changed  |= (cdrom[i].bus_type        != idx.data(Qt::UserRole).toUInt());
        has_changed  |= (cdromListChannel(&cdrom[i]) != idx.data(Qt::UserRole + 1).toUInt());
        has_changed  |= cdrom[i].speed && (cdrom[i].speed != idx.siblingAtColumn(1).data(Qt::UserRole).toUInt());
        has_changed  |= (cdrom[i].dvd_speed != idx.siblingAtColumn(1).data(Qt::UserRole + 2).toUInt());
        has_changed  |= (cdrom[i].hd_speed != idx.siblingAtColumn(1).data(Qt::UserRole + 3).toUInt());
        has_changed  |= (cdrom_get_type(i)        != idx.data(DataCDROMType).toInt());
        has_changed  |= (cdrom[i].restricted_capacity != idx.siblingAtColumn(1).data(Qt::UserRole + 4).toUInt());
    }

    return has_changed ? (SETTINGS_CHANGED | SETTINGS_REQUIRE_HARD_RESET) :
                         (soft_changed ? SETTINGS_CHANGED : 0);
}

void
SettingsFloppyCDROM::restore()
{
}

void
SettingsFloppyCDROM::save(int soft)
{
    if (soft) {
        for (int i = 0; i < CDROM_NUM; i++)
            cdrom[i].no_check = inc[i];
        return;
    }

    /* By slot, so that the grouping does not renumber the drives. */
    for (int i = 0; i < FDD_NUM; i++) {
        const auto idx = ui->treeViewFloppy->driveInSlot(i);
        if (!idx.isValid()) {
            fdd_set_type(&drives[i], 0);
            continue;
        }
        fdd_set_type(&drives[i], idx.data(DataFloppyType).toInt());
        fdd_set_turbo(&drives[i], idx.data(DataFloppyTurbo).toBool() ? 1 : 0);
        fdd_set_check_bpb(&drives[i], idx.data(DataFloppyCheckBpb).toBool() ? 1 : 0);
#ifndef DISABLE_FDD_AUDIO
        fdd_set_audio_profile(&drives[i], ifa[i]);
#endif
    }

    /* Removable devices category */
    for (int i = 0; i < CDROM_NUM; i++) {
        const auto idx = ui->treeViewCDROM->driveInSlot(i);
        cdrom[i].priv        = NULL;
        cdrom[i].ops         = NULL;
        cdrom[i].local       = NULL;
        cdrom[i].insert      = NULL;
        cdrom[i].close       = NULL;
        cdrom[i].get_volume  = NULL;
        cdrom[i].get_channel = NULL;
        cdrom[i].no_check    = inc[i];
        if (!idx.isValid()) {
            /* A drive removed leaves its slot empty. */
            if (cdrom[i].bus_type != CDROM_BUS_DISABLED) {
                cdrom[i].bus_type   = CDROM_BUS_DISABLED;
                cdrom[i].res        = 0;
                cdrom[i].lpt_bridge = HDD_LPT_BPCK;
                cdrom_set_type(i, 0);
            }
            continue;
        }
        cdrom[i].bus_type    = idx.data(Qt::UserRole).toUInt();
        cdrom[i].res         = idx.data(Qt::UserRole + 1).toUInt();
        if (cdrom[i].bus_type == CDROM_BUS_LPT) {
            cdrom[i].lpt_bridge = cdrom[i].res >> 2;
            cdrom[i].res &= 3;
        } else
            cdrom[i].lpt_bridge = HDD_LPT_BPCK;
        cdrom[i].speed       = idx.siblingAtColumn(1).data(Qt::UserRole).toUInt();
        cdrom[i].dvd_speed   = idx.siblingAtColumn(1).data(Qt::UserRole + 2).toUInt();
        cdrom[i].hd_speed    = idx.siblingAtColumn(1).data(Qt::UserRole + 3).toUInt();
        cdrom[i].restricted_capacity = idx.siblingAtColumn(1).data(Qt::UserRole + 4).toUInt();
        cdrom_set_type(i, idx.data(DataCDROMType).toInt());
    }

#ifdef DISABLE_FDD_AUDIO
    fdd_sounds_enabled = 0;
#else
    fdd_sounds_enabled = 1;
#endif
}

void
SettingsFloppyCDROM::onFloppyRowChanged(const QModelIndex &current)
{
    if (!current.isValid())
        return;

    const int slot = current.siblingAtColumn(0).data(DriveTreeView::DataSlot).toInt();
    int       type = current.siblingAtColumn(0).data(DataFloppyType).toInt();
    ui->comboBoxFloppyType->setCurrentIndex(ui->comboBoxFloppyType->findData(type));
    ui->checkBoxTurboTimings->setChecked(current.siblingAtColumn(0).data(DataFloppyTurbo).toBool());
    ui->checkBoxCheckBPB->setChecked(current.siblingAtColumn(0).data(DataFloppyCheckBpb).toBool());

    int prof = ifa[slot];

#ifndef DISABLE_FDD_AUDIO
    // Rebuild audio profile combo box based on drive type
    ui->comboBoxFloppyAudio->clear();

    int profile_count = fdd_audio_get_profile_count();
    if ((!profile_count) || (type == 0)) {
        ui->comboBoxFloppyAudio->addItem(tr("None"), 0);
        ui->comboBoxFloppyAudio->setCurrentIndex(0);
        ui->comboBoxFloppyAudio->setEnabled(false);

        // Update the model to reflect "None" profile
        ifa[slot] = 0;
        return;
    }

    ui->comboBoxFloppyAudio->setEnabled(true);

    // Get drive type's track count to determine 40-track vs 80-track
    int  drive_max_tracks = fdd_get_type_max_track(type);
    bool is_40_track      = (drive_max_tracks <= 43);

    int currentProfileIndex = -1;
    int comboIndex          = 0;

    for (int i = 0; i < profile_count; i++) {
        const char *name = fdd_audio_get_profile_name(i);
        if (name) {
            const fdd_audio_profile_config_t *profile = fdd_audio_get_profile(i);
            if (profile) {
                // Only show profiles that match the drive type's track count
                if (profile->total_tracks == 0 || 
                    (is_40_track && profile->total_tracks == 40) || 
                    (!is_40_track && profile->total_tracks == 80)) {
                    ui->comboBoxFloppyAudio->addItem(tr(name), i);
                    if (i == prof) {
                        currentProfileIndex = comboIndex;
                    }
                    comboIndex++;
                }
            }
        }
    }

    // If current profile is not compatible, select "None" (profile 0)
    if (currentProfileIndex == -1) {
        currentProfileIndex = ui->comboBoxFloppyAudio->findData(0);
        ifa[slot] = 0;
    }

    ui->comboBoxFloppyAudio->setCurrentIndex(currentProfileIndex);
#else
    int comboIndex = ui->comboBoxFloppyAudio->findData(prof);
    ui->comboBoxFloppyAudio->setCurrentIndex(comboIndex);
#endif
}

void
SettingsFloppyCDROM::onCDROMRowChanged(const QModelIndex &current)
{
    if (!current.isValid())
        return;
    uint8_t  bus     = current.siblingAtColumn(0).data(Qt::UserRole).toUInt();
    uint8_t  channel = current.siblingAtColumn(0).data(Qt::UserRole + 1).toUInt();
    uint32_t type    = current.siblingAtColumn(0).data(DataCDROMType).toUInt();

    ui->comboBoxBus->setCurrentIndex(-1);
    const int busIndex = ui->comboBoxBus->findData(bus);
    if (busIndex >= 0)
        ui->comboBoxBus->setCurrentIndex(busIndex);

    {
        /* A drive whose channel is not listed shows none. */
        const QSignalBlocker channelBlocker(ui->comboBoxChannel);
        ui->comboBoxChannel->setCurrentIndex(ui->comboBoxChannel->findData(channel));
    }

    const QSignalBlocker populating(ui->comboBoxCDROMType);
    auto *modelType  = ui->comboBoxCDROMType->model();
    int   removeRows = modelType->rowCount();

    const auto sortedTypes = sortedCDROMTypes(bus);
    scCDROMType->removeRows();
    Models::Batch typeRows(modelType);
    for (const auto &entry : sortedTypes) {
        typeRows.add(entry.first, entry.second);
        scCDROMType->addDevice(nullptr, entry.first);
    }
    typeRows.commit();
    modelType->removeRows(0, removeRows);
    ui->comboBoxCDROMType->setEnabled(sortedTypes.size() > 1);
    const int selectedTypeRow = ui->comboBoxCDROMType->findData(type);
    ui->comboBoxCDROMType->setCurrentIndex(-1);
    ui->comboBoxCDROMType->setCurrentIndex(selectedTypeRow >= 0 ? selectedTypeRow : 0);
    ui->comboBoxCDROMType->setToolTip(ui->comboBoxCDROMType->currentText());
    refreshOpticalSpeeds();


    enableCurrentlySelectedChannel();
}

void
SettingsFloppyCDROM::on_checkBoxTurboTimings_stateChanged(int arg1)
{
    auto idx = ui->treeViewFloppy->currentDrive();
    if (idx.isValid())
        ui->treeViewFloppy->model()->setData(idx, arg1 == Qt::Checked, DataFloppyTurbo);
}

void
SettingsFloppyCDROM::on_checkBoxCheckBPB_stateChanged(int arg1)
{
    auto idx = ui->treeViewFloppy->currentDrive();
    if (idx.isValid())
        ui->treeViewFloppy->model()->setData(idx, arg1 == Qt::Checked, DataFloppyCheckBpb);
}

void
SettingsFloppyCDROM::on_comboBoxFloppyType_activated(int index)
{
    auto currentIndex = ui->treeViewFloppy->currentDrive();
    index = ui->comboBoxFloppyType->itemData(index).toInt();
    if (!currentIndex.isValid() || !index)
        return;
    /* The drive keeps its drive line. */
    setFloppyType(ui->treeViewFloppy->model(), currentIndex, index);
    ui->treeViewFloppy->resizeColumnToContents(1);

    // Trigger row changed to rebuild audio profile list
    onFloppyRowChanged(currentIndex);
}

void
SettingsFloppyCDROM::on_comboBoxFloppyAudio_activated(int)
{
#ifndef DISABLE_FDD_AUDIO
    const auto idx = ui->treeViewFloppy->currentDrive();
    if (idx.isValid())
        ifa[idx.data(DriveTreeView::DataSlot).toInt()] = ui->comboBoxFloppyAudio->currentData().toInt();
#endif
}

/* The machine, controllers, sound cards and ports chosen on other pages
   decide who owns each channel: bring the groups up to date. */
void
SettingsFloppyCDROM::showEvent(QShowEvent *event)
{
    ui->treeViewFloppy->regroup();
    ui->treeViewCDROM->regroup();
    reloadBusChannels();
    QWidget::showEvent(event);
}

void
SettingsFloppyCDROM::reloadBusChannels()
{
    auto selected = ui->comboBoxChannel->currentIndex();
    Harddrives::populateBusChannels(ui->comboBoxChannel->model(), ui->comboBoxBus->currentData().toInt(), Harddrives::busTrackClass, Harddrives::LptBridgesCdrom);
    ui->comboBoxChannel->setCurrentIndex(selected);
    enableCurrentlySelectedChannel();
}

void
SettingsFloppyCDROM::on_comboBoxBus_currentIndexChanged(int index)
{
    if (index >= 0) {
        int  bus     = ui->comboBoxBus->currentData().toInt();
        bool enabled = (bus != CDROM_BUS_DISABLED);
        ui->comboBoxChannel->setEnabled(((bus == CDROM_BUS_MITSUMI) || (bus == CDROM_BUS_PHILIPS) || (bus == CDROM_BUS_CM100) || (bus == CDROM_BUS_SONY)) ? 0 : enabled);
        ui->comboBoxCDROMType->setEnabled(enabled);

        Harddrives::populateBusChannels(ui->comboBoxChannel->model(), bus, Harddrives::busTrackClass, Harddrives::LptBridgesCdrom);
    }
}

void
SettingsFloppyCDROM::on_comboBoxBus_activated(int)
{
    const auto idx = ui->treeViewCDROM->currentDrive();
    const int bus = ui->comboBoxBus->currentData().toInt();
    const int oldBus = idx.data(Qt::UserRole).toInt();
    if (!idx.isValid())
        return;
    if (bus == oldBus || !Harddrives::selectFreeChannel(ui->comboBoxChannel, bus)) {
        onCDROMRowChanged(idx);
        return;
    }
    int type = idx.data(DataCDROMType).toInt();
    if (!cdromTypeFits(bus, type)) {
        type = 0;
        while (cdrom_drive_types[type].bus_type != BUS_TYPE_NONE && !cdromTypeFits(bus, type))
            ++type;
        if (cdrom_drive_types[type].bus_type == BUS_TYPE_NONE) {
            onCDROMRowChanged(idx);
            return;
        }
    }
    const int channel = ui->comboBoxChannel->currentData().toInt();
    Harddrives::busTrackClass->device_track(0, DEV_CDROM, oldBus, cdromTrackChannel(oldBus, idx.data(Qt::UserRole + 1).toInt()));
    Harddrives::busTrackClass->device_track(1, DEV_CDROM, bus, cdromTrackChannel(bus, channel));
    auto *model = ui->treeViewCDROM->model();
    setCDROMBus(model, idx, bus, type, channel);
    setCDROMType(model, idx, type);
    const int speed = cdrom_get_speed(type);
    if (speed > 0)
        setCDROMSpeed(model, idx, speed);
    /* On another bus, the drive may be another controller's. */
    ui->treeViewCDROM->regroup();
    onCDROMRowChanged(ui->treeViewCDROM->currentDrive());
    ui->treeViewCDROM->resizeColumnToContents(0);
    emit cdromChannelChanged();
}

void
SettingsFloppyCDROM::enableCurrentlySelectedChannel()
{
    const auto *item_model = qobject_cast<QStandardItemModel *>(ui->comboBoxChannel->model());
    const auto  index      = ui->comboBoxChannel->currentIndex();
    auto       *item       = item_model->item(index);
    if (item)
        item->setEnabled(true);

    /* On bus LPT the drive may change its bridge and keep its port. */
    if ((index >= 0) && (ui->comboBoxBus->currentData().toInt() == CDROM_BUS_LPT)) {
        const int first = index - (index % HDD_LPT_BRIDGES);

        for (int i = first; i < (first + HDD_LPT_BRIDGES); i++) {
            auto *other = item_model->item(i);
            if (other && Harddrives::lptPortEnabled(first / HDD_LPT_BRIDGES) &&
                cdrom_lpt_bridge_valid(i % HDD_LPT_BRIDGES))
                other->setEnabled(true);
        }
    }
}

void
SettingsFloppyCDROM::on_comboBoxChannel_activated(int)
{
    int  type = ui->comboBoxCDROMType->currentData().toUInt();
    auto i    = ui->treeViewCDROM->currentDrive();
    if (!i.isValid() || (ui->comboBoxChannel->currentIndex() < 0))
        return;
    auto *model = ui->treeViewCDROM->model();
    Harddrives::busTrackClass->device_track(0, DEV_CDROM, model->data(i, Qt::UserRole).toInt(), cdromTrackChannel(model->data(i, Qt::UserRole).toInt(), model->data(i, Qt::UserRole + 1).toInt()));
    setCDROMBus(model, i, ui->comboBoxBus->currentData().toUInt(), type, ui->comboBoxChannel->currentData().toUInt());
    Harddrives::busTrackClass->device_track(1, DEV_CDROM, model->data(i, Qt::UserRole).toInt(), cdromTrackChannel(model->data(i, Qt::UserRole).toInt(), model->data(i, Qt::UserRole + 1).toInt()));
    ui->treeViewCDROM->regroup();
    ui->treeViewCDROM->resizeColumnToContents(0);
    emit cdromChannelChanged();
}

void
SettingsFloppyCDROM::changeCDROMType(int index)
{
    if (index < 0 || !ui->treeViewCDROM->currentDrive().isValid())
        return;
    const int type = ui->comboBoxCDROMType->currentData().toInt();
    auto *model = ui->treeViewCDROM->model();
    const auto idx = ui->treeViewCDROM->currentDrive();
    setCDROMType(model, idx, type);
    setCDROMBus(model, idx, idx.data(Qt::UserRole).toInt(), type, idx.data(Qt::UserRole + 1).toInt());
    const auto speeds = idx.siblingAtColumn(1);
    if (cdrom_get_speed(type) > 0)
        setCDROMSpeed(model, idx, cdrom_get_speed(type));
    if (cdrom_get_dvd_speed(type) > 0)
        model->setData(speeds, cdrom_get_dvd_speed(type), Qt::UserRole + 2);
    if (cdrom_get_hd_speed(type) > 0)
        model->setData(speeds, cdrom_get_hd_speed(type), Qt::UserRole + 3);
    refreshOpticalSpeeds();
}

void
SettingsFloppyCDROM::refreshOpticalSpeeds()
{
    auto *form = ui->opticalSpeeds;
    while (form->rowCount())
        form->removeRow(0);

    const auto idx = ui->treeViewCDROM->currentDrive();
    if (!idx.isValid())
        return;

    /* The row may move to another group while the boxes are shown: keep
       its item, not its index. */
    const auto speeds     = idx.siblingAtColumn(1);
    auto      *speedsItem = ui->treeViewCDROM->driveModel()->itemFromIndex(speeds);
    const int type = idx.data(DataCDROMType).toInt();
    ui->checkBoxUnlimitedCapacity->setChecked(!speeds.data(Qt::UserRole + 4).toBool());
    ui->checkBoxErrorCheck->setChecked(!inc[idx.data(DriveTreeView::DataSlot).toInt()]);
    auto speedField = [&](const QString &label, int fixed, int role, int max, bool turbo = true) {
        if (fixed == 0)
            return;
        if (fixed > 0) {
            form->addRow(label, new QLabel(tr("%1x").arg(fixed), ui->cdControls));
            return;
        }
        auto *box = new QComboBox(ui->cdControls);
        for (int i = 1; i <= max; ++i)
            box->addItem(tr("%1x").arg(i), i);
        if (turbo)
            box->addItem(tr("Turbo"), max + 1);
        box->setCurrentIndex(qBound(1, speeds.data(role).toInt(), max + (turbo ? 1 : 0)) - 1);
        connect(box, qOverload<int>(&QComboBox::activated), this, [this, box, role, speedsItem](int) {
            auto      *model  = ui->treeViewCDROM->model();
            const auto speeds = speedsItem->index();
            if (role == Qt::UserRole)
                setCDROMSpeed(model, speeds, box->currentData().toInt());
            else
                model->setData(speeds, box->currentData(), role);
        });
        form->addRow(label, box);
    };
    const bool multiSpin = isNecMultiSpinType(type);
    const int nominalSpeed = cdrom_get_speed(type);
    /* A 4x4 offers 1x-4x and a 6x4 offers 1x-6x; no impossible Turbo. */
    speedField(tr("CD speed:"), multiSpin ? -1 : nominalSpeed, Qt::UserRole,
               multiSpin ? nominalSpeed : 72, !multiSpin);
    speedField(tr("DVD speed:"), cdrom_get_dvd_speed(type), Qt::UserRole + 2, 16);
    speedField(tr("HD/BD speed:"), cdrom_get_hd_speed(type), Qt::UserRole + 3, 2);
}
